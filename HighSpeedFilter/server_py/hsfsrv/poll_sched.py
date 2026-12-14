# -*- coding: utf-8 -*-
"""485 轮询调度（按实测单台轮询耗时 + 采集间隔排序，避免总线踩踏）。

[为什么需要] 每个设备原来各起一个 ``_poll_loop`` 任务，周期相同/相近的
设备会同时醒来，围绕 master 的 ``asyncio.Lock`` 抢事务；一台设备的一次
完整轮询（多组读）会被其他设备的读组**插空**，半双工 485 上就会来回
切换站号、叠加站间间隙（路 B 浊度站1 还有长帧后 200ms 恢复期）⇒ 总线
利用率低、控制帧排队变长。

[口径 —— 2026-12-12 用户定案]
  · **首次采集就按各自配置的采集间隔跑**（不做单独的"预热测量轮"）：
    第一拍 `dev.poll()` 正常执行，顺带记录这一整轮的耗时；
  · 每台设备**一次完整轮询**（poll 返回 = 它这一轮全部读组发完）后，
    把耗时记进本调度器（首拍即有样本）；
  · **全部设备都拿到正常耗时后**，按「采集间隔 + 实测耗时」排序并给每台
    分配相位（首次启动时刻），避免它们再同时到期；总线占用率一并算进
    日志（>95% 明确告警"接近饱和"）；
  · 调度器在**总线（master 实例）**粒度上串行化整轮轮询：同一 485 上的
    两台设备 A/B 不会互相插空；两台 485（路 A/路 B）各跑各的，互不拖累。

[和 master 事务锁的关系] 本类的锁是"整轮 poll"级；master 内部的事务锁
照旧存在 —— 控制帧（priority）仍可在同一轮 poll 的两次事务之间插队
（控制延迟不因本调度变差）。**只挡"另一个设备的轮询"**，不挡控制。

[耗时怎么量] `wait_turn()` 在**拿到整轮锁之后**才返回起点 ⇒ 记录的
``finish - start`` 是这台设备自己占总线的时间，不含等别的设备的排队时间
（排队算在"迟到"里，由下一轮 `next_start = start + period` 自然错开）。

[失败] 失败的一轮**不计入**耗时样本（超时时长会污染调度）；该设备的
下一次到期时间按"失败退避"（max(周期, 1s)）推后，与 ``_poll_loop``
既有退避口径一致。
"""

import asyncio


#: 首拍到齐后给每台设备的相位间隔（ms）——只用于第一次"排好序"的启动，
#: 后续各台按自己的采集间隔自动漂移；不参与稳态节拍。
PLAN_GAP_MS = 10

#: 总线占用率告警阈值（百分比）。超过它说明所有设备的理论耗时之和已经
#: 盖不住各自周期，再排也只能排队——响亮提示现场调大周期/降频。
BUS_LOAD_WARN_PCT = 95.0


class PollTurnClosed(Exception):
    """调度计划已被关闭（restart_polling / stop_polling）⇒ 轮询任务退出。

    不用 asyncio.CancelledError：老任务可能因取消延迟仍卡在 3s 等待窗口
    里，``wait_turn`` 必须能明确区分"计划作废"并立即结束，避免它去用
    新计划的锁（旧计划对象与新计划对象是两套，跨用没有意义）。
    """


class PollPlan(object):
    """一条总线上的轮询排序/串行化。仅限同一事件循环内使用。"""

    __slots__ = ("name", "_log", "_entries", "_lock", "_closed",
                 "_ready", "_order", "_planned_at_ms", "_phase_gen")

    def __init__(self, name, log=None):
        self.name = str(name or "master")
        self._log = log or (lambda msg: None)
        self._entries = {}          # id(dev) -> entry dict
        self._lock = asyncio.Lock()  # 「一整轮 poll」级（不是事务级）
        self._closed = False
        self._ready = False
        self._order = []            # 就绪后的排序（entry 引用）
        self._planned_at_ms = 0
        #: 相位代次：重排一次 +1。record 用它判断"这一轮 poll 是不是在
        #: 重排之前开跑的"——是则不要用 started+period 覆盖刚排好的相位。
        self._phase_gen = 0

    # ------------------------------------------------------------------
    #                          注册 / 关闭
    # ------------------------------------------------------------------
    def register(self, dev, period_ms, label, now_ms):
        """登记一台设备；首次到期时刻 = 现在（与"首拍按采集间隔"一致）。

        period_ms 只是初值；``set_period`` 每拍按配置重读（远程改周期
        下拍生效，与 app._poll_loop 的 period_attr 口径同源）。
        """
        self._entries[id(dev)] = {
            "dev": dev,
            "label": str(label or getattr(dev, "name", "?")),
            "period_ms": max(20, int(period_ms or 20)),
            "dur_ms": None,          # 实测整轮耗时（EWMA；None=还没正常样本）
            "samples": 0,
            "fail_streak": 0,
            "next_start_ms": int(now_ms),  # 首拍立刻到期（顺带量耗时）
            "turn": False,
            "turn_gen": 0,     # 本轮 wait_turn 时的相位代次（见 _phase_gen）
            "last_start_ms": 0,  # 最近一轮 poll 的实际起点（重排不得提前）
        }

    def close(self):
        """作废本计划（老轮询任务下一拍 wait_turn 立即退出）。"""
        self._closed = True

    def is_closed(self):
        return self._closed

    def entry(self, dev):
        return self._entries.get(id(dev))

    def entries(self):
        return list(self._entries.values())

    # ------------------------------------------------------------------
    #                          周期 / 耗时统计
    # ------------------------------------------------------------------
    def set_period(self, dev, period_ms):
        e = self._entries.get(id(dev))
        if e is None:
            return
        p = max(20, int(period_ms or 20))
        if p != e["period_ms"]:
            e["period_ms"] = p
            # 周期变了 ⇒ 已排好的相位/负载可能不再成立；下一拍按新周期
            # 重排（不在这里立刻改 next_start：可能正在等锁，改了反而
            # 让同一台设备前后两拍打架）。
            if self._ready:
                self._ready = False
                self._order = []

    def utilization_pct(self):
        """理论总线占用率（%）：sum(实测耗时 / 采集间隔)。

        没有正常样本的设备不计（它的周期分母无意义）。
        """
        total = 0.0
        for e in self._entries.values():
            if e["dur_ms"] is not None and e["period_ms"] > 0:
                total += float(e["dur_ms"]) / float(e["period_ms"])
        return total * 100.0

    # ------------------------------------------------------------------
    #                          轮询闸
    # ------------------------------------------------------------------
    async def wait_turn(self, dev, now_ms_fn):
        """等到本设备到期并拿到**整轮总线锁**；返回本轮 poll 的起始 ms。

        起点在拿到锁之后 ⇒ 调用方用 ``finish - start`` 记录的是本设备的
        净总线占用（不混入排队时间）。计划被 close 时抛 PollTurnClosed。
        """
        e = self._entries.get(id(dev))
        if e is None:
            return int(now_ms_fn())
        while True:
            if self._closed:
                raise PollTurnClosed()
            now = int(now_ms_fn())
            delay_ms = int(e["next_start_ms"]) - now
            if delay_ms <= 0:
                break
            # [切片 100ms] 排序就绪/周期变更会改 next_start；长睡会让
            # 新相位最晚一个周期后才生效 ⇒ 小片重查。
            await asyncio.sleep(min(delay_ms / 1000.0, 0.1))
        # [故障设备不占整轮锁] 连续失败中的设备一次 poll 可能拖 2.9~4s
        # （400ms 超时 × 重试 × 读组）：还按整轮独占会把同总线健康设备
        # 全饿死。故障设备走"非独占"（只靠 master 事务锁与健康设备交错，
        # 与优化前同口径）；恢复那一拍成功后重新回到独占。
        if int(e["fail_streak"]) > 0:
            e["turn"] = False
            e["turn_gen"] = self._phase_gen
            return int(now_ms_fn())
        await self._lock.acquire()
        if self._closed:
            self._lock.release()
            raise PollTurnClosed()
        e["turn"] = True
        e["turn_gen"] = self._phase_gen
        return int(now_ms_fn())

    def record(self, dev, started_ms, duration_ms, ok, period_ms,
               now_ms):
        """一轮 poll 结束：记耗时/失败、算下一拍到期、必要时排序。

        调用方必须在 finally 里调用（poll 抛异常也要释放整轮锁）。
        """
        e = self._entries.get(id(dev))
        if e is None:
            return
        exclusive = bool(e["turn"])
        if e["turn"]:
            e["turn"] = False
            if self._lock.locked():
                self._lock.release()
        p = max(20, int(period_ms or e["period_ms"] or 20))
        e["period_ms"] = p
        e["last_start_ms"] = int(started_ms)
        if ok:
            dur = max(0, int(duration_ms))
            e["fail_streak"] = 0
            # [恢复轮在非独占窗口跑] 失败后的第一轮成功是"非独占"的（与
            # 健康设备的轮次交错），wall 时间含排队 ⇒ 不能当耗时样本；
            # 只清失败计数，下一轮恢复独占后再量。否则恢复设备会把一个
            # 虚高的耗时写进 EWMA，排序相位被带偏。
            if exclusive:
                e["samples"] = int(e["samples"]) + 1
                if e["dur_ms"] is None:
                    e["dur_ms"] = dur
                else:
                    # EWMA：设备耗时随机抖动（从站应答快慢/重试成功），单拍
                    # 极值不该把相位带偏；0.3 的权重约 5 拍收敛。
                    e["dur_ms"] = int(float(e["dur_ms"]) * 0.7
                                      + float(dur) * 0.3)
            # [口径] 正常样本才算"拿到时间"；失败轮不参与就绪判定。
            # [相位代次] 若这一轮开跑之后发生过重排（turn_gen 旧），
            # next_start 用重排给的新相位，不用 started+period 覆盖它；
            # 否则按本设备自己的周期自走。
            if int(e.get("turn_gen", 0)) == int(self._phase_gen):
                e["next_start_ms"] = int(started_ms) + p
        else:
            e["fail_streak"] = int(e["fail_streak"]) + 1
            # 失败退避：与 _poll_loop 既有口径一致（至少 1s 再试）。
            backlog = max(p, 1000)
            e["next_start_ms"] = int(started_ms) + backlog
        self._maybe_plan(now_ms)

    # ------------------------------------------------------------------
    #                          排序 / 相位
    # ------------------------------------------------------------------
    def _maybe_plan(self, now_ms):
        if self._closed:
            return
        if not self._entries:
            return
        if any(e["dur_ms"] is None for e in self._entries.values()):
            return
        if self._ready:
            return
        # 排序：采集间隔短的优先（高频设备先拿总线），同周期按耗时长的
        # 优先（重活先排，避免它压着下一拍；耗时相同按名字稳定排序）。
        order = sorted(self._entries.values(),
                       key=lambda e: (e["period_ms"], -int(e["dur_ms"]),
                                      e["label"]))
        self._order = order
        self._ready = True
        self._planned_at_ms = int(now_ms)
        self._phase_gen = int(self._phase_gen) + 1
        # 相位：按排序顺序把首拍往后铺（耗时 + 固定小间隙）；高频设备
        # 拿到最前面的相位，低频设备随后。铺完以后各台按自己的周期自走。
        cursor = int(now_ms) + PLAN_GAP_MS
        for e in order:
            # [不提前、也不抢退避] 各台现有的 next_start（正常轮 = 上次
            # 起点+周期；失败轮 = 起点 + max(周期,1s)）是下限：重排只把
            # 相位往后铺，绝不把任何一台提前到它的周期内或失败退避内。
            e["next_start_ms"] = max(cursor, int(e["next_start_ms"]))
            cursor = int(e["next_start_ms"]) + max(int(e["dur_ms"]), 1) \
                + PLAN_GAP_MS
        load = self.utilization_pct()
        desc = "、".join(
            "%s(耗时%dms/周期%dms)" % (e["label"], int(e["dur_ms"]),
                                      int(e["period_ms"])) for e in order)
        self._log("[poll-plan] 总线 %s 调度就绪：%d 台按"
                  "（周期↑，耗时↓）排序：%s；理论占用 %.1f%%%s"
                  % (self.name, len(order), desc, load,
                     "（接近饱和，建议调大周期或拆分总线）"
                     if load >= BUS_LOAD_WARN_PCT else ""))

    def snapshot(self):
        """诊断用快照（测试/日志）：排序、每台耗时与周期。"""
        order = self._order or list(self._entries.values())
        return {
            "name": self.name,
            "ready": bool(self._ready),
            "loadPct": self.utilization_pct(),
            "devices": [
                {"label": e["label"], "periodMs": int(e["period_ms"]),
                 "durMs": (None if e["dur_ms"] is None else int(e["dur_ms"])),
                 "samples": int(e["samples"]),
                 "nextStartMs": int(e["next_start_ms"]),
                 "lastStartMs": int(e["last_start_ms"])}
                for e in order],
        }
