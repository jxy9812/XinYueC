# -*- coding: utf-8 -*-
"""485 轮询调度（poll_sched.PollPlan）回归。

[口径 2026-12-12 用户定案]
  · 首拍就按各自采集间隔正常采，**顺带**记录这一整轮 poll 的耗时；
  · 每台设备拿到正常耗时后计入样本；**全部**设备都有正常样本后才排序；
  · 排序按（采集间隔↑，耗时↓）；排完给各台铺首拍相位；
  · 同一总线（master）上整轮 poll **串行**，不互相插空（防踩踏）；
  · 失败轮不计耗时样本，下次退避 ≥1s；
  · 周期改了 ⇒ 就绪态失效，按新周期重排。

[怎么跑]
    python -I tests/test_poll_sched.py
"""

import asyncio
import os
import sys

for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError, OSError):
        pass

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from hsfsrv.poll_sched import (PollPlan, PollTurnClosed,
                               BUS_LOAD_WARN_PCT)

PASS = 0
FAIL = 0
FAILED = []


def check(name, ok, detail=""):
    global PASS, FAIL
    if ok:
        PASS += 1
        print("  [PASS] %s %s" % (name, detail))
    else:
        FAIL += 1
        FAILED.append(name)
        print("  [FAIL] %s %s" % (name, detail))


class FakeDev(object):
    """假设备：poll 只睡 dur_ms，记录每次成功轮的 [开始,结束]。"""

    def __init__(self, name, dur_ms, fail=False):
        self.name = name
        self.dur_ms = int(dur_ms)
        self.fail = bool(fail)
        self.calls = 0
        self.windows = []          # 成功轮窗口
        self.fail_windows = []     # 失败轮窗口（验证非独占用）

    async def poll(self, now_ms):
        self.calls += 1
        t0 = int(asyncio.get_event_loop().time() * 1000)
        await asyncio.sleep(self.dur_ms / 1000.0)
        t1 = int(asyncio.get_event_loop().time() * 1000)
        if self.fail:
            self.fail_windows.append((t0, t1))
            raise RuntimeError("simulated poll failure")
        self.windows.append((t0, t1))


def _now_ms():
    return int(asyncio.get_event_loop().time() * 1000)


async def _run_worker(plan, dev, period_ms):
    """模拟 app._poll_loop 的计划分支（成功/失败都必须在 finally 记录）。"""
    while True:
        started = await plan.wait_turn(dev, _now_ms)
        ok = False
        try:
            await dev.poll(started)
            ok = True
        except (PollTurnClosed, asyncio.CancelledError):
            raise
        except Exception:                                  # noqa: BLE001
            ok = False
        finally:
            ended = _now_ms()
            # [周期以计划内当前值为准] 与 app._poll_loop 同口径：每拍重读
            # cfg/设备周期（外部 set_period 改过的值不能被旧参数覆盖）。
            p = plan.entry(dev)["period_ms"]
            plan.record(dev, started, ended - started, ok, p, ended)


def _windows_no_overlap(devs):
    """所有成功轮的窗口按开始时间排序，任意相邻两窗不得相交。"""
    wins = []
    for d in devs:
        for (t0, t1) in d.windows:
            wins.append((t0, t1, d.name))
    wins.sort()
    for i in range(1, len(wins)):
        prev_end = wins[i - 1][1]
        cur_start = wins[i][0]
        if cur_start < prev_end:
            return False, wins[i - 1], wins[i]
    return True, None, None


async def run_main():
    logs = []
    plan = PollPlan("bus-test", log=logs.append)
    a = FakeDev("A", 30)
    b = FakeDev("B", 50)
    plan.register(a, 200, "A", _now_ms())
    plan.register(b, 300, "B", _now_ms())

    # ---- 1) 只有 A 在跑：A 首拍即记耗时；B 无样本 ⇒ 不排序 ----
    t_a = asyncio.ensure_future(_run_worker(plan, a, 200))
    await asyncio.sleep(0.16)
    snap = plan.snapshot()
    check("P1 首拍就记录整轮耗时（无需单独预热轮）",
          a.calls >= 1 and snap["devices"][0]["samples"] >= 1
          and snap["devices"][0]["durMs"] >= 20,
          "calls=%d snap=%s" % (a.calls,
                                [(d["label"], d["samples"], d["durMs"])
                                 for d in snap["devices"]]))
    check("P2 还没全部设备样本 ⇒ 不就绪、不排序",
          snap["ready"] is False,
          "ready=%r devs=%s" % (snap["ready"],
                                [(d["label"], d["samples"])
                                 for d in snap["devices"]]))

    # ---- 2) B 也开跑：全部有样本后可排序 ----
    t_b = asyncio.ensure_future(_run_worker(plan, b, 300))
    await asyncio.sleep(0.55)
    snap = plan.snapshot()
    order = [d["label"] for d in snap["devices"]]
    check("P3 全部设备拿到正常耗时后调度就绪",
          snap["ready"] is True and order == ["A", "B"],
          "ready=%r order=%s" % (snap["ready"], order))
    check("P4 排序口径：周期短的在前（200ms < 300ms）",
          order == ["A", "B"], order)
    check("P4b 重排不提前：nextStart ≥ 本设备上次起点 + 采集间隔",
          all(d["nextStartMs"] >= d["lastStartMs"] + d["periodMs"]
              for d in snap["devices"]),
          "%s" % [(d["label"], d["nextStartMs"] - d["lastStartMs"],
                   d["periodMs"]) for d in snap["devices"]])
    check("P4c 重排后各台相位互不相同（不再同时到期）",
          len({d["nextStartMs"] for d in snap["devices"]})
          == len(snap["devices"]),
          "%s" % [d["nextStartMs"] for d in snap["devices"]])
    check("P5 实测耗时接近真实 poll 时长（30/50ms，EWMA 容差）",
          abs(snap["devices"][0]["durMs"] - 30) <= 15
          and abs(snap["devices"][1]["durMs"] - 50) <= 20,
          "%s" % [(d["label"], d["durMs"]) for d in snap["devices"]])
    load = plan.utilization_pct()
    # [2026-12-13] 期望值必须用**实测 durMs**，不能用名义 30/50：P5 已允许
    # EWMA 容差（重载下实测 40/61ms 也是合法样本），P6 若拿名义值比就是把
    # "测量误差"算成"公式错误"（全量门禁并发跑时实测 40.3% 假红）。公式
    # 本身仍严格校验：theory 必须逐台等于 durMs/periodMs 之和。
    _theory = sum(float(d["durMs"]) / float(d["periodMs"])
                  for d in snap["devices"]) * 100.0
    check("P6 理论占用率 = Σ(实测耗时/周期)",
          abs(load - _theory) < 0.5,
          "%.1f%% vs 期望 %.1f%%（%s）"
          % (load, _theory,
             [(d["label"], d["durMs"], d["periodMs"])
              for d in snap["devices"]]))
    check("P7 同一总线整轮 poll 串行（成功轮窗口两两不相交）",
          _windows_no_overlap([a, b])[0],
          "%s" % (_windows_no_overlap([a, b])[1:],))

    # ---- 3) 周期变更：就绪态失效，按新周期重排 ----
    plan.set_period(b, 500)
    check("P8 采集间隔改了 ⇒ 已排好的就绪态失效",
          plan.snapshot()["ready"] is False,
          "%s" % ([d["periodMs"] for d in plan.snapshot()["devices"]],))
    # 等 B 下一轮 poll 后在 record 里重排（A 的轮也能触发）
    await asyncio.sleep(0.35)
    snap2 = plan.snapshot()
    check("P9 新周期生效并重新就绪（B=500ms）",
          snap2["ready"] is True
          and [d["periodMs"] for d in snap2["devices"]] == [200, 500],
          "%s" % ([(d["label"], d["periodMs"]) for d in snap2["devices"]],))

    for t in (t_a, t_b):
        t.cancel()
    for t in (t_a, t_b):
        try:
            await t
        except (asyncio.CancelledError, Exception):        # noqa: BLE001
            pass

    # ---- 4) 失败轮：不计耗时样本、退避 ≥1s、不挡"全部正常"判定 ----
    logs2 = []
    plan2 = PollPlan("bus-fail", log=logs2.append)
    c = FakeDev("C", 20)
    d = FakeDev("D", 40, fail=True)
    plan2.register(c, 100, "C", _now_ms())
    plan2.register(d, 100, "D", _now_ms())
    tc = asyncio.ensure_future(_run_worker(plan2, c, 100))
    td = asyncio.ensure_future(_run_worker(plan2, d, 100))
    await asyncio.sleep(0.45)
    e_c = plan2.entry(c)
    e_d = plan2.entry(d)
    check("P10 失败轮不计入耗时样本（D.samples=0）",
          e_d["samples"] == 0 and e_d["fail_streak"] >= 1,
          "samples=%r fail=%r" % (e_d["samples"], e_d["fail_streak"]))
    check("P11 失败退避 ≥1s（下一拍到期距现在仍 ≥0.4s）",
          e_d["next_start_ms"] - _now_ms() >= 400,
          "next-now=%rms" % (e_d["next_start_ms"] - _now_ms(),))
    check("P12 只要有一台没正常耗时 ⇒ 不就绪",
          plan2.snapshot()["ready"] is False,
          "ready=%r C.samples=%r" % (plan2.snapshot()["ready"],
                                      e_c["samples"]))
    for t in (tc, td):
        t.cancel()
    for t in (tc, td):
        try:
            await t
        except (asyncio.CancelledError, Exception):        # noqa: BLE001
            pass

    # ---- 5) 关闭计划：老任务在 wait_turn 立即退出 ----
    plan2.close()
    got_closed = False
    try:
        await plan2.wait_turn(c, _now_ms)
    except PollTurnClosed:
        got_closed = True
    check("P13 restart/stop 后计划关闭 ⇒ wait_turn 抛 PollTurnClosed",
          got_closed, "closed=%r" % got_closed)
    check("P14 就绪日志带排序与占用率",
          any("[poll-plan]" in s and "调度就绪" in s for s in logs),
          "%d 条日志" % len(logs))

    # ---- 6) 故障设备不独占整轮锁（避免一条坏线把同总线健康设备饿死）----
    plan3 = PollPlan("bus-failover", log=lambda _m: None)
    e = FakeDev("E", 15)
    f = FakeDev("F", 200, fail=True)     # 失败一轮颇长（模拟超时/重试）
    plan3.register(e, 100, "E", _now_ms())
    plan3.register(f, 100, "F", _now_ms())
    te = asyncio.ensure_future(_run_worker(plan3, e, 100))
    tf = asyncio.ensure_future(_run_worker(plan3, f, 100))
    await asyncio.sleep(1.45)
    # 第二次失败（fail_streak>0 ⇒ wait_turn 不再拿整轮锁）期间，E 的健康轮
    # 必须能插进来（窗口起点落在 F 的失败窗口内）。
    overlap = False
    if len(f.fail_windows) >= 2:
        wf0, wf1 = f.fail_windows[1]
        overlap = any(wf0 <= s <= wf1 for (s, _e) in e.windows)
    check("P15 故障设备第二轮不占整轮锁（健康设备可在其失败窗口内轮询）",
          overlap,
          "fail_windows=%s E=%s" % (f.fail_windows[:2], e.windows[:8]))
    for t in (te, tf):
        t.cancel()
    for t in (te, tf):
        try:
            await t
        except (asyncio.CancelledError, Exception):        # noqa: BLE001
            pass
    plan3.close()


def main():
    print("== 485 轮询调度（PollPlan）==")
    print("  总线占用告警阈值 %.0f%%" % BUS_LOAD_WARN_PCT)
    try:
        asyncio.run(run_main())
    except Exception as exc:                                # noqa: BLE001
        import traceback
        traceback.print_exc()
        check("P0 测试未异常退出", False, str(exc))
    print("\n===== 汇总：PASS %d / FAIL %d / SKIP 0 =====" % (PASS, FAIL))
    if FAILED:
        print("失败项：%s" % FAILED)
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
