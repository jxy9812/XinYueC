# -*- coding: utf-8 -*-
"""加药量显示锚定器（主界面加药卡 2026-12-14 用户口径）。

[用户口径四条]
  1. 有加药流量计时，**计量泵启动那刻**锚定：记流量计总累值 M0 与
     最新历史 dosing_total 值 H0；之后显示 = H0 + (总累当前值 - M0)。
  2. 没有加药流量计（停用/未装配/离线）：显示 = 最新历史 dosing_total
     （纯历史口径）；瞬时流量 = 计量泵换算流量（app 侧负责，与本模块
     无关）。
  3. **不逐拍查历史**：历史表在并发写入，逐拍查会重复计数，锚一次用
     到底，下次启动再重锚；历史值由写库路径喂镜像（note_history）。
  4. **停用/未装配流量计期间按估算继续（2026-12-14 用户原话「停流量
     计的时候，加药量是估算的流速×时间，所以还是要写入历史行的」）**：
     每 tick 拍（约 100ms，与遥测同频，与 history_trigger 无关；
     2026-12-15 根修——旧版挂在历史采样拍，板端 history_trigger=auto
     + 手动模式 → 闸恒关 → 加药量冻结）由 app 调
     estimate_tick(now_ms, flow_lpm, unit)——累计 = 上一笔 + 估算流速
     × 时间（按时间戳差分积分，泵停 = 0 平走），镜像同步喂（主界面
     与下一锚定基值共用一条链）；历史采样只**读**累计结果、不驱动
     积分；**启用但掉线不估算**（那是通信故障，估算会在恢复时与仪
     表实测双重计数，维持冻结/NULL 口径）；估算转实测时按估算链重
     锚（H0=估算累计、M0=本拍仪表值，显示连续不跳变）。

[锚定语义（实现要点）]
  - step() 在**运行位上升沿**（本拍 True 且上一拍 False）锚定：把当时
    的历史值快照进锚状态（_anchor_hist），此后 display() 的 H0 固定用
    锚定时刻的值；note_history() 之后只更新 hist_total，**只影响未锚
    定时的纯历史口径**，不改变已锚定的显示基点。服务端刚起、泵已在
    跑：首拍即上升沿，照锚。
  - 负差值守卫：已锚定且总累回退（被「清总累计」0x0122 op=7 清零或
    换表）时 M_now < M0，按公式会出现负差把显示往回拽；此时把 M0
    重锚到当前值（显示不倒退），并置 reanchored=True 一拍（供日志/
    测试）。重锚只动 meter_anchor，不动 _anchor_hist（动它会让显示
    向上跳变）。
  - 泵停后锚点保留：显示冻结在 H0+Δ（泵停则总累不再增长，Δ 不变）；
    运行位再次上升（下次启动）才整体重锚（新 M0/新 H0）。
  - 流量计中途掉线（step/display 收到 None）⇒ 显示冻结在最后一次
    有效差值上（last_meter 兜底），不回拽到 H0；掉线前从未见过总累
    才退纯历史。

纯状态机，无 app 依赖（便于单测直接驱动）。
"""


class DoseDisplayTracker(object):
    """加药量显示锚定器（2026-12-14 用户口径）。
    有流量计：显示 = H0 + (M_now - M0)，M0/H0 在计量泵启动沿锚定，不逐拍查历史；
    无流量计/流量计不可用：显示 = 最新历史 dosing_total（纯历史）。
    负差值守卫：总累被清（0x0122 op=7）或换表 → M0 重锚到当前值（显示不倒退）。
    流量计中途掉线 → 显示冻结在最后一次有效差值上（last_meter），不回拽到
    H0；掉线前从未见过总累才退纯历史。
    估算模式（2026-12-14 用户定案 / 2026-12-15 tick 拍根修）三条：
      · 停用/未装配：app 每 tick 拍（约 100ms，与遥测同频；历史采样只
        读结果不驱动）调 estimate_tick() 积分（estimate_total = 上一笔
        + 估算流速×时间），display(None) 跟估算继续涨（不再冻结）；
      · 启用但掉线：app 不喂估算拍，estimate_total 恒 None，走既有
        last_meter 冻结（估算会与仪表实测双重计数，所以不估算）；
      · 回切重锚：仪表回来时 step() 按估算链续（H0=估算累计、M0=本拍值），
        估算态清空，显示连续。
    """

    def __init__(self):
        #: 最新历史 dosing_total 镜像（None = 还没见过任何历史行）。
        self.hist_total = None
        #: 最新历史 dosing_total_unit 文本（空串 = 没见过）。
        self.hist_unit = ""
        #: 锚定时的总累值 M0（None = 纯历史锚：启动时没有可用的总累）。
        self.meter_anchor = None
        #: 是否已锚定（首次启动沿置 True，之后保持；泵停不清——显示冻结）。
        self.anchored = False
        #: 上一拍泵运行位（启动沿 = 本拍 True 且上一拍 False 的上升沿）。
        self._was_running = False
        #: 最后一次有效总累（step/display 喂进来的**验证值**；None = 从未
        #: 见过）。K24 通信抖动掉线一拍（step/display 收到 None）时不清——
        #: 保住最后有效值，display 用它兜底，显示不回拽。
        self.last_meter = None
        #: 锚定时刻的历史值 H0（锚定后 display 固定用它，见类注释）。
        self._anchor_hist = None
        #: 本拍发生了重锚（只保持一拍：每次 step() 开头清，负差值守卫
        #: 触发时置 True；供日志/测试，读后不清）。
        self.reanchored = False
        #: 停用估算的累计值（None = 不在估算模式）。流量计停用/未装配
        #: 期间由 estimate_tick() 每 tick 拍（约 100ms，与遥测同频；
        #: 历史采样只读不积分）推进；display() 在本拍拿不到总累时优先
        #: 回它（主界面停用期间跟估算继续涨）。估算转实测（step 回切
        #: 重锚）时清空。
        self.estimate_total = None
        #: 上一估算拍时间戳（None = 首拍：dt=0 从交接值起算，不凭空涨；
        #: 回切时清空，下次停用估算重新首拍交接）。与 estimate_total
        #: 同设同清。
        self._est_last_ms = None

    def reset_anchor(self):
        """加药量清零的锚定态复位（2026-12-15 op=2 清零入口配套）。

        [加药量清零入口：显示与估算链从 0 重新累积] app 清零路径调本方法
        （**不写历史 0 基准行**——2026-12-15 用户口径；显示锚态与 cfg
        runtime dose_total_l=0 才是清零载体）：
          · hist_total 由调用方 note_history(0.0, ...) 置 0（本方法**不清
            它**）；清除锚定/估算/兜底状态（anchored/meter_anchor/
            _anchor_hist/estimate_total/_est_last_ms/last_meter/_was_running/
            reanchored）→ 流量计启用时下次泵启动沿从 0 重锚（H0=0、
            M0=当拍仪表值，显示 = 0 + 仪表增量）；停用估算时下次
            estimate_tick 首拍 base=display(None)=0，同样从 0 起涨。
        [为什么不连 hist_total 一起清] 清零路径先 note_history(0.0) 再调
        本方法——单一写入口（restore/note），避免两处各写一份 0。
        """
        self.anchored = False
        self.meter_anchor = None
        self._anchor_hist = None
        self.estimate_total = None
        self._est_last_ms = None
        self.last_meter = None
        self._was_running = False
        self.reanchored = False

    def note_history(self, total, unit):
        """历史写库路径喂镜像（total=None 时不覆盖）。"""
        if total is None:
            return
        try:
            self.hist_total = float(total)
        except (TypeError, ValueError):
            return
        self.hist_unit = str(unit or "")

    def restore_history(self, total, unit):
        """启动时从库恢复镜像（语义同 note_history，区分仅为了日志/测试）。"""
        self.note_history(total, unit)

    def estimate_tick(self, now_ms, flow_lpm, unit="L"):
        """停用/未装配流量计期间的估算拍（每 tick 拍由 app 调一次）。

        [估算口径 2026-12-14 用户定案「停流量计的时候，加药量是估算的
        流速×时间，所以还是要写入历史行的」] 累计 = 上一笔 + 估算流速
        × 时间：首拍（_est_last_ms None）dt=0，基值取 display(None) 的
        交接值（含镜像/锚定各分支；None 按 0.0），之后按传入时间戳差分
        积分（app 传 tick 单调毫秒；采样周期变化/漂移天然鲁棒，毫秒级
        dt 高频调用下 round(...,6) 精度足够——每秒 10 拍 × 6 秒累计舍入
        误差 < 1e-4）。[2026-12-15 根修] 本拍由
        tick（约 100ms、与主界面推送同频、与 history_trigger 无关）驱
        动，历史采样只读累计结果、不再调本方法。镜像同步喂 note_history
        ——主界面显示与下一锚定基值共用同一条链。flow 非法（None/负/
        非数）按 0.0 处理，积分照走（泵停 = 0 平走，真实语义）。首拍
        此刻 estimate_total 必为 None（它与 _est_last_ms 同设同清），
        display 不会自引用。
        """
        try:
            ts = float(now_ms)
        except (TypeError, ValueError):
            ts = 0.0
        try:
            flow = float(flow_lpm)
        except (TypeError, ValueError):
            flow = 0.0
        if not flow > 0:
            flow = 0.0
        if self._est_last_ms is None:
            # 首拍：dt=0，从交接值起算。
            base = self.display(None)
            self.estimate_total = round(base if base is not None else 0.0, 6)
        else:
            dt_min = max(0.0, (ts - self._est_last_ms) / 60000.0)
            base = (self.estimate_total
                    if self.estimate_total is not None else 0.0)
            self.estimate_total = round(base + dt_min * flow, 6)
        self._est_last_ms = ts
        self.note_history(self.estimate_total, unit)

    def step(self, pump_running, meter_total):
        """每拍推进：启动沿（运行位上升沿）锚定 + 负差值守卫重锚。

        [启动沿 = 运行位上升沿] 泵停时锚点保留（显示冻结在 H0+Δ），
        运行位再次 True（停止 → 启动）才重锚——「锚一次用到底，下次
        启动再重锚」。

        :param pump_running: 计量泵是否在运行（app 侧已并入 enable 开关）。
        :param meter_total: 流量计总累当前值（None = 流量计不可用）。
        """
        self.reanchored = False
        meter = None
        if meter_total is not None:
            try:
                meter = float(meter_total)
            except (TypeError, ValueError):
                meter = None
        # [掉线不清] 只在拿到**有效值**时刷新 last_meter；掉线拍（None）
        # 保住上一次有效值（display 兜底用），从未见过才是 None。
        if meter is not None:
            self.last_meter = meter
        if pump_running and not self._was_running:
            # 启动沿：锚 M0 与 H0（历史镜像此刻的值）。总累拿不到
            # （None）就纯历史锚：显示恒等于锚定时历史值。
            self.anchored = True
            self.meter_anchor = meter
            self._anchor_hist = self.hist_total
        self._was_running = bool(pump_running)
        if not self.anchored:
            return
        # 已锚定：负差值守卫（总累回退 = 清零/换表）→ M0 重锚到当前值。
        # 只在两侧都非 None（真锚在总累上）时判；纯历史锚没有 M0 可比。
        if (meter is not None and self.meter_anchor is not None
                and meter < self.meter_anchor - 1e-9):
            self.meter_anchor = meter
            self.reanchored = True
        # [估算转实测回切重锚 2026-12-14] 停用期间的估算剂量仪表错过了
        # （没流过表），沿用旧 M0 会把这一段丢掉 → 按估算链续：H0=估算
        # 累计、M0=本拍仪表值（显示连续，估算值被信任并入链）。与上面
        # 负差守卫同拍都触发时以本段为准（本段在后，覆盖 M0 并补 H0）；
        # 清估算态（estimate_total/_est_last_ms 置 None），此后回到实测
        # 差值公式，下次停用估算重新首拍交接。
        if (meter is not None and self.estimate_total is not None
                and self.anchored):
            self._anchor_hist = self.estimate_total
            self.meter_anchor = meter
            self.reanchored = True
            self.estimate_total = None
            self._est_last_ms = None

    def display(self, meter_total):
        """当前加药量显示值（float 或 None；None = 没数据，调用方显示 "--"）。

        [停用估算优先 2026-12-14] 流量计停用/未装配期间（estimate_tick
        在生效）本拍拿不到总累时**跟估算继续涨**，且优先于 last_meter
        兜底（否则会冻结在停用前的旧差值上——锚定过的 tracker 必有
        last_meter）；启用但掉线时 estimate_total 是 None（app 不喂估算
        拍），仍走既有冻结分支，语义不变。
        [掉线不回拽] 本拍拿不到总累（meter_total None，K24 通信抖动）→
        用 last_meter（最后一次有效总累）兜底，显示冻结在最后一次有效
        差值上；掉线前从未见过总累（last_meter 也是 None）才退锚定时
        历史值（纯历史锚/纯历史口径）。喂进**有效值**时顺带刷新
        last_meter（与 step 同源，谁后到谁算数）。未锚定或无历史镜像 →
        None；纯历史锚（meter_anchor None）→ 锚定时历史值；否则
        H0 + max(0.0, meter_total - meter_anchor)。
        """
        if meter_total is None and self.estimate_total is not None:
            return self.estimate_total
        if meter_total is None:
            meter_total = self.last_meter
        else:
            try:
                self.last_meter = float(meter_total)
            except (TypeError, ValueError):
                pass
        if not self.anchored or self._anchor_hist is None:
            # 未锚定：纯历史口径（hist_total 可能仍为 None → 上层 "--"）。
            return self.hist_total
        if self.meter_anchor is None:
            return self._anchor_hist
        if meter_total is None:
            return self._anchor_hist
        try:
            delta = float(meter_total) - float(self.meter_anchor)
        except (TypeError, ValueError):
            return self._anchor_hist
        return self._anchor_hist + max(0.0, delta)
