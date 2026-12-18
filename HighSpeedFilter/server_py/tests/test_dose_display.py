# -*- coding: utf-8 -*-
"""主界面加药量显示锚定（dosedisp.DoseDisplayTracker）+ 互逆公式 + 启动恢复。

[用户口径 2026-12-14]
  1. 有加药流量计：计量泵启动那刻锚定（流量计总累 M0，最新历史
     dosing_total 值 H0），显示 = H0 + (总累当前值 - M0)；**不逐拍查
     历史**（历史在并发写入会重复计数）——锚一次用到底，下次启动再重锚。
  2. 没有加药流量计（停用/未装配/离线）：显示 = 最新历史 dosing_total
     （纯历史口径）；瞬时流量 = 计量泵换算流量（互逆公式，app 停用分支）。
  3. 负差值守卫：总累被清（0x0122 op=7）或换表 → M0 重锚到当前值（显示
     不倒退）。
  4. 停用/未装配流量计期间按估算继续（2026-12-14 用户原话「停流量计
     的时候，加药量是估算的流速×时间，所以还是要写入历史行的」）：
     estimate_tick 按时间戳差分积分；启用但掉线不估算（维持冻结/NULL）；
     估算转实测按估算链重锚（H0=估算累计、M0=本拍值）。

[测什么]
  A. 锚定器状态机（直接驱动，不建 app）：初始/纯历史/启动沿锚定/锚定后
     H0 固定（note_history 不改基点）/无流量计纯历史锚/负差重锚/泵停锚
     点保留。
  B. 互逆公式 dosing_pump_flow_of_raw：与 dosing_pump_freq_raw 严格互逆
     （180,10,180)→10 等四例 + 非法入参 fail-closed 回 0.0。
  C. store.latest_dosing_total：临时库两行不同 dosing_total → 回最新 ts
     行；空库 → (None, "")（app 启动恢复只查这一次的数据源）。
  D. 停用估算（estimate_tick 积分 / display 估算优先于 last_meter 兜底 /
     镜像同步 / 掉线不受污染 / 回切重锚 / 负差守卫与回切共存）。

[怎么跑]
    python -I tests/test_dose_display.py   # 独立可跑，退出码 0/1
"""

import os
import shutil
import sys
import tempfile
from types import SimpleNamespace

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))

# [输出编码] 中文 Windows 默认 cp936，打印「→」会直接 UnicodeEncodeError
# → 整套测试在打印断言时被打断（退出码还是 0，看着像"跑完了"）。
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError, OSError):
        pass

from hsfsrv import autocontrol               # noqa: E402
from hsfsrv import dosedisp                  # noqa: E402
from hsfsrv import store                     # noqa: E402

PASS = 0
FAIL = 0


def check(name, ok, detail=""):
    global PASS, FAIL
    if ok:
        PASS += 1
        print("  [PASS] %s %s" % (name, detail))
    else:
        FAIL += 1
        print("  [FAIL] %s %s" % (name, detail))


# ===========================================================================
#                     A 段：锚定器状态机（直接驱动）
# ===========================================================================

def section_a_tracker():
    print("A. 锚定器状态机（纯历史 / 启动沿锚定 / 负差重锚 / 泵停保留）")
    # ---- A1 初始：未锚定无历史 → None（上层显示 "--"，不编 0）----
    t = dosedisp.DoseDisplayTracker()
    check("A1 初始 display()=None（未锚定无历史）", t.display(None) is None
          and t.display(123.0) is None,
          "%r" % (t.display(None),))
    # ---- A2 纯历史口径：note_history 后未锚定 display()=hist ----
    t.note_history(50.0, "L")
    check("A2 note_history 后未锚定 display()=hist（纯历史）",
          t.display(None) == 50.0 and t.display(999.0) == 50.0,
          "%r" % (t.display(None),))
    t2 = dosedisp.DoseDisplayTracker()
    t2.restore_history(77.5, "m³")
    check("A3 restore_history 同口径（启动恢复）+ 单位镜像",
          t2.display(None) == 77.5 and t2.hist_unit == "m³",
          "%r/%r" % (t2.display(None), t2.hist_unit))
    # ---- A4 启动沿锚定：H0=50（锚定时刻历史），M0=100 ----
    t.step(True, 100.0)
    check("A4 启动沿锚定：anchored=True 且 M0=100",
          t.anchored and t.meter_anchor == 100.0,
          "%r/%r" % (t.anchored, t.meter_anchor))
    check("A5 display(105)=hist+5 / display(100)=hist / display(110)=hist+10",
          t.display(105.0) == 55.0 and t.display(100.0) == 50.0
          and t.display(110.0) == 60.0,
          "%r/%r/%r" % (t.display(105.0), t.display(100.0), t.display(110.0)))
    # ---- A6 不逐拍查历史语义：锚定后 note_history 不改显示基点 ----
    # 显示用锚定时刻快照的 H0（_anchor_hist），hist_total 镜像只影响
    # 未锚定时的纯历史口径（见 dosedisp 类注释）。
    t.note_history(90.0, "L")            # 历史行继续写（镜像更新）
    check("A6 锚定后 note_history 不改显示基点（H0 固定锚定时刻值）",
          t.display(105.0) == 55.0 and t.display(110.0) == 60.0
          and t.hist_total == 90.0,
          "%r/%r" % (t.display(105.0), t.hist_total))
    # ---- A7 无流量计：纯历史锚（meter_anchor=None）恒定 ----
    t3 = dosedisp.DoseDisplayTracker()
    t3.note_history(70.0, "L")
    t3.step(True, None)                  # 启动但总累拿不到 → 纯历史锚
    check("A7 无流量计启动沿：纯历史锚（meter_anchor=None）",
          t3.anchored and t3.meter_anchor is None,
          "%r/%r" % (t3.anchored, t3.meter_anchor))
    t3.note_history(80.0, "L")           # 之后历史继续走也不改显示
    check("A8 纯历史锚 display(None)=锚定时历史值，恒定",
          t3.display(None) == 70.0 and t3.display(5.0) == 70.0,
          "%r" % (t3.display(None),))
    # ---- A9 负差值守卫：总累回退（清零/换表）→ 重锚到当前值 ----
    t.step(True, 90.0)                   # 100 → 90：回退
    check("A9 负差值触发重锚（meter_anchor=90，reanchored 置一拍）",
          t.meter_anchor == 90.0 and t.reanchored is True,
          "%r/%r" % (t.meter_anchor, t.reanchored))
    check("A10 重锚后 display(95)=hist+5（不出现 hist-10 倒退）",
          t.display(95.0) == 55.0,
          "%r" % (t.display(95.0),))
    t.step(True, 95.0)                   # 下一拍：reanchored 收敛（一拍性）
    check("A11 reanchored 只保持一拍（下一拍 False，不刷屏）",
          t.reanchored is False, "%r" % (t.reanchored,))
    # ---- A12 泵停锚点保留：不重锚不清锚 ----
    t.step(False, 95.0)
    check("A12 泵停：锚点保留（anchored/M0 不动，不置 reanchored）",
          t.anchored and t.meter_anchor == 90.0 and t.reanchored is False,
          "%r/%r/%r" % (t.anchored, t.meter_anchor, t.reanchored))
    # ---- A13 停止后再启动沿 → 重锚（下次启动再重锚口径）----
    t.step(False, 95.0)
    t.step(True, 200.0)
    check("A13 泵停后再启动沿：重锚到新 M0/H0",
          t.meter_anchor == 200.0
          and t.display(205.0) == 90.0 + 5.0,
          "%r/%r" % (t.meter_anchor, t.display(205.0)))
    # ---- A14 掉线兜底：本拍拿不到总累 → 冻结在最后一次有效差值 ----
    # [2026-12-14 缺陷修] 旧行为 None → 退回 H0，丢掉已累计的 Δ（显示
    # 回曳）；现 last_meter 兜底（A13 后最后有效喂入 = 205）→ 90+5=95。
    check("A14 已锚定后 meter_total=None → 冻结最后有效差值（hist+5，不回拽）",
          t.display(None) == 95.0, "%r" % (t.display(None),))
    # ---- A15~A17 流量计中途掉线 → 显示冻结在最后有效差值（不回拽）----
    # [2026-12-14 复核实锅] K24 通信抖动掉线一拍（app 侧 meter_ok=False
    # → 传 None）时 display 不得丢掉已累计的 Δ 掉回 H0。
    t4 = dosedisp.DoseDisplayTracker()
    t4.note_history(50.0, "L")
    t4.step(True, 100.0)
    check("A15 前置：锚定后 display(105)=hist+5",
          t4.display(105.0) == 55.0, "%r" % (t4.display(105.0),))
    t4.step(True, None)                  # 模拟 K24 掉线一拍
    check("A15 掉线一拍 display(None)=hist+5（last_meter 兜底，不回拽）",
          t4.display(None) == 55.0, "%r" % (t4.display(None),))
    t4.step(True, 108.0)                 # 掉线恢复
    check("A16 掉线恢复 display(108)=hist+8（差值续算不跳变）",
          t4.display(108.0) == 58.0, "%r" % (t4.display(108.0),))
    t5 = dosedisp.DoseDisplayTracker()
    t5.note_history(70.0, "L")
    t5.step(True, None)                  # 起来泵就跑、流量计一直不可用
    check("A17 从未见过总累：掉线退锚定时历史值（纯历史锚不回归）",
          t5.display(None) == 70.0 and t5.last_meter is None,
          "%r/%r" % (t5.display(None), t5.last_meter))


# ===========================================================================
#                  B 段：互逆公式（显示用，fail-closed）
# ===========================================================================

def section_b_flow_of_raw():
    print("B. 互逆公式 dosing_pump_flow_of_raw（返回 L/h，与 freq_raw 互逆）")
    # [2026-12-15] flowSet 改 L/h 后与 maxFlow 同量纲：flow_of_raw 返回
    # L/h（raw/maxFreq×maxFlow）；估算链要 L/min 时由调用点除 60。
    check("B1 (180,10,180)→10 L/h（满标）",
          abs(autocontrol.dosing_pump_flow_of_raw(180, 10, 180) - 10.0) < 1e-9,
          "%r" % autocontrol.dosing_pump_flow_of_raw(180, 10, 180))
    check("B2 (90,10,90)→10 L/h（maxFreq 可配非 180 同口径）",
          abs(autocontrol.dosing_pump_flow_of_raw(90, 10, 90) - 10.0) < 1e-9,
          "%r" % autocontrol.dosing_pump_flow_of_raw(90, 10, 90))
    check("B3 (45,10,90)→5 L/h（半程）",
          abs(autocontrol.dosing_pump_flow_of_raw(45, 10, 90) - 5.0) < 1e-9,
          "%r" % autocontrol.dosing_pump_flow_of_raw(45, 10, 90))
    check("B4 (0,10,180)→0（泵停 = 真实语义 0）",
          autocontrol.dosing_pump_flow_of_raw(0, 10, 180) == 0.0,
          "%r" % autocontrol.dosing_pump_flow_of_raw(0, 10, 180))
    check("B5 非法 max_flow=0 → fail-closed 0.0（不许除零）",
          autocontrol.dosing_pump_flow_of_raw(10, 0, 90) == 0.0,
          "%r" % autocontrol.dosing_pump_flow_of_raw(10, 0, 90))
    # [2026-12-15 同量纲] flow_of_raw 返回 L/h（不除 60，除 60 在估算链）。
    check("B6 与 dosing_pump_freq_raw 互逆（量程内整档 3 L/h 等值）",
          abs(autocontrol.dosing_pump_flow_of_raw(
              autocontrol.dosing_pump_freq_raw(3.0, 10.0, 180),
              10.0, 180) - 3.0) < 1e-9,
          "%r" % autocontrol.dosing_pump_freq_raw(3.0, 10.0, 180))
    _rt = autocontrol.dosing_pump_flow_of_raw(
        autocontrol.dosing_pump_freq_raw(3.3, 10.0, 180), 10.0, 180)
    check("B7 互逆误差 ≤ 半个 LSB（raw 整数量化，3.3 → 误差 ≤ 0.0278）",
          abs(_rt - 3.3) <= 0.5 / 180.0 * 10.0 + 1e-9,
          "%r" % (_rt,))
    # ---- [2026-12-15 规格] 4 检锁死同量纲公式（flowSet 与 maxFlow 同 L/h）----
    check("B8 dosing_pump_freq_raw(10,10,180)==180（同量纲满标）",
          autocontrol.dosing_pump_freq_raw(10.0, 10.0, 180) == 180,
          "%r" % autocontrol.dosing_pump_freq_raw(10.0, 10.0, 180))
    check("B9 dosing_pump_freq_raw(30,10,180)==180（30 L/h 超量程钳满）",
          autocontrol.dosing_pump_freq_raw(30.0, 10.0, 180) == 180,
          "%r" % autocontrol.dosing_pump_freq_raw(30.0, 10.0, 180))
    check("B10 dosing_pump_freq_raw(6,10,180)==108（6 L/h=60%）",
          autocontrol.dosing_pump_freq_raw(6.0, 10.0, 180) == 108,
          "%r" % autocontrol.dosing_pump_freq_raw(6.0, 10.0, 180))
    check("B11 dosing_pump_flow_of_raw(180,10,180)==10.0（L/h 同量纲）",
          abs(autocontrol.dosing_pump_flow_of_raw(180, 10.0, 180)
              - 10.0) < 1e-9,
          "%r" % autocontrol.dosing_pump_flow_of_raw(180, 10.0, 180))


# ===========================================================================
#                C 段：store.latest_dosing_total（启动恢复数据源）
# ===========================================================================

def section_c_store():
    print("C. store.latest_dosing_total（最新带值行 / 空库）")
    tmp = tempfile.mkdtemp(prefix="hsf_dose_disp_")
    try:
        st = store.Store(tmp, log=lambda _m: None)
        if not st.open_for(""):
            raise RuntimeError("库打不开")
        check("C1 空库 → (None, \"\")", st.latest_dosing_total() == (None, ""),
              "%r" % (st.latest_dosing_total(),))
        st.insert_history({"ts": 1760000000000, "mode": "手动",
                           "vfd_state": "停机",
                           "dosing_total": 111.5, "dosing_total_unit": "L"})
        st.insert_history({"ts": 1760000060000, "mode": "手动",
                           "vfd_state": "停机",
                           "dosing_total": 222.25, "dosing_total_unit": "L"})
        val, unit = st.latest_dosing_total()
        check("C2 两行不同 dosing_total → 回最新 ts 行（ts 主键 DESC）",
              val == 222.25 and unit == "L", "%r/%r" % (val, unit))
        st.insert_history({"ts": 1760000120000, "mode": "手动",
                           "vfd_state": "停机"})     # 不带加药两列（NULL）
        val2, unit2 = st.latest_dosing_total()
        check("C3 最新行无值（NULL）→ 跳过回上一带值行",
              val2 == 222.25 and unit2 == "L", "%r/%r" % (val2, unit2))
        st.close()
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


# ===========================================================================
#        D 段：停用估算（2026-12-14「停流量计加药量按估算继续写入历史」）
# ===========================================================================

def section_d_estimate():
    print("D. 停用估算（estimate_tick 积分 / display 估算优先 / 回切重锚）")
    # ---- D1 首拍：dt=0，基值=display(None) 交接值（hist 镜像 40）----
    t = dosedisp.DoseDisplayTracker()
    t.note_history(40.0, "L")
    t.estimate_tick(1000, 2.0, "L")
    check("D1 首拍 estimate_tick：estimate_total=40（dt=0，不凭空涨）",
          t.estimate_total == 40.0, "%r" % (t.estimate_total,))
    # ---- D2 积分：+1min × 2L/min = +2 ----
    t.estimate_tick(1000 + 60000, 2.0, "L")
    check("D2 estimate_tick 积分：40 + 2L/min×1min = 42",
          t.estimate_total == 42.0, "%r" % (t.estimate_total,))
    # ---- D3 半分钟 +1（时间戳差分 /60000，采样周期变化天然鲁棒）----
    t.estimate_tick(1000 + 90000, 2.0)
    check("D3 再过 0.5min：42 + 2×0.5 = 43（按时间戳差分）",
          t.estimate_total == 43.0, "%r" % (t.estimate_total,))
    # ---- D4 泵停平走：flow=0 不涨（真实语义，不编数）----
    t.estimate_tick(1000 + 150000, 0.0)
    check("D4 泵停（flow=0）：积分平走不涨（43）",
          t.estimate_total == 43.0, "%r" % (t.estimate_total,))
    # ---- D5 flow 非法（None/负）按 0.0：积分照走、不涨不炸 ----
    t.estimate_tick(1000 + 180000, None)
    t.estimate_tick(1000 + 210000, -5.0)
    check("D5 flow 非法（None/负）按 0.0：仍平走 43",
          t.estimate_total == 43.0, "%r" % (t.estimate_total,))
    # ---- D6 display 优先级：estimate 生效时 display(None)=估算值 ----
    check("D6 estimate 生效时 display(None)=estimate_total（停用跟估算）",
          t.display(None) == 43.0, "%r" % (t.display(None),))
    # ---- D7 锚定过的 tracker 同样如此（估算优先于 last_meter 兜底）----
    # 锚定过的 tracker 必有 last_meter（停用前喂过总累）；估算分支若排
    # 在 last_meter 兜底之后，display 会冻结在停用前的旧差值上（50）。
    t7 = dosedisp.DoseDisplayTracker()
    t7.note_history(50.0, "L")
    t7.step(True, 100.0)                 # 锚定 M0=100（last_meter=100）
    t7.estimate_tick(2000, 1.0, "L")     # 首拍=50（H0+Δ=50，dt=0）
    t7.estimate_tick(2000 + 60000, 1.0, "L")
    check("D7 锚定过+停用：display(None)=估算 51（不冻结在 50）",
          t7.display(None) == 51.0, "%r" % (t7.display(None),))
    # ---- D8/D9 镜像同步：estimate_tick 喂 note_history（一条链）----
    check("D8 镜像同步：hist_total 跟估算动（51）",
          t7.hist_total == 51.0, "%r" % (t7.hist_total,))
    check("D9 镜像单位同步：hist_unit='L'",
          t7.hist_unit == "L", "%r" % (t7.hist_unit,))
    # ---- D10 掉线不受污染：启用但掉线（app 不调 estimate_tick）----
    # estimate_total 保持 None，display(None) 仍走 last_meter 冻结（既有
    # 口径不回归——估算只属于「停用/未装配」，不属于通信故障）。
    t10 = dosedisp.DoseDisplayTracker()
    t10.note_history(50.0, "L")
    t10.step(True, 100.0)
    t10.display(105.0)                   # 喂过 105（last_meter=105，Δ=5）
    t10.step(True, None)                 # K24 掉线拍（estimate_total 仍 None）
    check("D10 启用但掉线：estimate_total=None 且 display 冻结 last_meter（55）",
          t10.estimate_total is None and t10.display(None) == 55.0,
          "%r/%r" % (t10.estimate_total, t10.display(None)))
    # ---- D11 回切重锚：估算链被信任（H0=估算累计、M0=本拍仪表值）----
    t7.step(True, 101.0)                 # 仪表回来（estimate 生效中）
    check("D11 回切重锚：_anchor_hist=51、M0=101、estimate 清空、reanchored",
          t7._anchor_hist == 51.0 and t7.meter_anchor == 101.0
          and t7.estimate_total is None and t7.reanchored is True,
          "%r/%r/%r/%r" % (t7._anchor_hist, t7.meter_anchor,
                           t7.estimate_total, t7.reanchored))
    check("D12 回切后 display(103)=51+2=53（估算链续算连续不跳变）",
          t7.display(103.0) == 53.0, "%r" % (t7.display(103.0),))
    check("D13 回切后 _est_last_ms 清 None（下次停用重新首拍交接）",
          t7._est_last_ms is None, "%r" % (t7._est_last_ms,))
    # ---- D14 负差守卫与回切共存：同拍以回切为准（本段在后覆盖 M0）----
    t14 = dosedisp.DoseDisplayTracker()
    t14.note_history(40.0, "L")
    t14.step(True, 100.0)                # 锚 M0=100
    t14.estimate_tick(3000, 2.0, "L")    # 估算首拍=40
    t14.estimate_tick(3000 + 60000, 2.0, "L")   # 估算生效中：42
    t14.step(True, 90.0)                 # 仪表回来且回退（90 < 100）
    check("D14 负差+回切同拍：以回切为准（_anchor_hist=42、M0=90）",
          t14._anchor_hist == 42.0 and t14.meter_anchor == 90.0
          and t14.estimate_total is None and t14.reanchored is True,
          "%r/%r/%r" % (t14._anchor_hist, t14.meter_anchor,
                        t14.estimate_total))
    check("D15 回切后 display(92)=42+2=44（不出现 42-10 倒退）",
          t14.display(92.0) == 44.0, "%r" % (t14.display(92.0),))
    # ---- D16 未锚定 tracker 的仪表回归：估算态保留、镜像链连续 ----
    # 回切重锚块只对已锚定 tracker 生效（step 里未锚定早退，启动沿语义
    # 另行接管）；未锚定时 estimate_total 保留，display 走镜像（= 最后一
    # 笔估算值，链不断）。D 段开头的 t 从未 step 过（未锚定），
    # estimate_total=43。
    t.estimate_tick(1000 + 240000, 0.0, "L")
    t.step(False, 200.0)                 # 仪表回来但泵没在跑（不触发启动沿）
    check("D16 未锚定回切：estimate 保留、镜像续链（display(200)=43）",
          t.estimate_total == 43.0 and t.display(200.0) == 43.0
          and t.hist_total == 43.0,
          "%r/%r/%r" % (t.estimate_total, t.display(200.0), t.hist_total))


# ===========================================================================
#        E 段：tick 频率积分（2026-12-15 history_trigger 无关根修）
# ===========================================================================

def section_e_tick_integration():
    print("E. tick 频率积分（与 history_trigger / 采样周期无关）")
    # ---- E1 100ms × 60 拍（6 秒），泵跑 2.0 L/min：首拍交接 40.0 ----
    # [2026-12-15 根修] 积分改在 tick 拍推进（约 100ms，与主界面推送
    # 同频），不再挂在 history 采样拍——板端 history_trigger=auto +
    # 手动模式下采样闸恒关，旧口径加药量冻结在锚定值。
    t = dosedisp.DoseDisplayTracker()
    t.note_history(40.0, "L")
    t.estimate_tick(1000, 2.0, "L")
    check("E1 tick 首拍（t0）交接值 40.0（dt=0 不凭空涨）",
          t.estimate_total == 40.0, "%r" % (t.estimate_total,))
    # 每 100ms 一拍共 60 拍（6 秒）：累计 = 40 + 2 L/min × 0.1 min = 40.2
    for i in range(1, 61):
        t.estimate_tick(1000 + i * 100, 2.0, "L")
    check("E2 tick 100ms×60 拍（6s）累计约 40.2（2 L/min×0.1min）",
          abs(t.estimate_total - 40.2) < 1e-3, "%r" % (t.estimate_total,))
    check("E3 display(None) 跟 tick 估算同步（40.2）",
          abs(t.display(None) - 40.2) < 1e-3, "%r" % (t.display(None),))
    check("E4 镜像 hist_total 跟 tick 估算同步（一条链）",
          abs(t.hist_total - 40.2) < 1e-3, "%r" % (t.hist_total,))

    # ---- E5 同 6 秒分 6 拍（1s 一拍）结果一致（浮点容差内）----
    # 积分按时间戳差分，天然适配高频/低频 tick——与采样周期无关。
    t6 = dosedisp.DoseDisplayTracker()
    t6.note_history(40.0, "L")
    t6.estimate_tick(1000, 2.0, "L")
    for i in range(1, 7):
        t6.estimate_tick(1000 + i * 1000, 2.0, "L")
    check("E5 同 6 秒 6 拍（1s）累计约 40.2",
          abs(t6.estimate_total - 40.2) < 1e-3, "%r" % (t6.estimate_total,))
    check("E6 60 拍 vs 6 拍（1s）结果一致（与采样周期无关）",
          abs(t.estimate_total - t6.estimate_total) < 1e-3,
          "%r/%r" % (t.estimate_total, t6.estimate_total))

    # ---- E7 泵停（flow=0）高频积分仍平走（真实语义，不虚增）----
    t0 = dosedisp.DoseDisplayTracker()
    t0.note_history(40.0, "L")
    t0.estimate_tick(1000, 0.0, "L")
    for i in range(1, 61):
        t0.estimate_tick(1000 + i * 100, 0.0, "L")
    check("E7 泵停 60 拍 flow=0：累计平走不涨（40.0）",
          t0.estimate_total == 40.0, "%r" % (t0.estimate_total,))


def section_f_app_probe():
    print("F. app 层假装配探针（history_trigger=auto + 不跑 history 采样）")
    # [2026-12-15 根修锁] 真缺陷现场：板端 cfg history_trigger=auto +
    # 手动模式 → _history_should_store() 恒 False → _history_snapshot 不跑
    # → 旧版挂在历史快照里的 estimate_tick 不跑 → estimate_total 恒 None
    # → 主界面加药量冻结。本探针直接驱动 tick 里的 _dose_display_step，
    # 全程**不调用** _history_snapshot，验证估算仍推进。
    import asyncio
    import tempfile

    from fake_devices import build_fake_app
    from hsfsrv import config as cfgmod
    from hsfsrv import proto as protomod

    tmp = tempfile.mkdtemp(prefix="hsf_dose_tick_")
    try:
        cfg = cfgmod.Config()
        cfg.resolve_paths(tmp)
        cfg.enable_serial = False
        cfg.storage.history_trigger = protomod.HISTORY_TRIGGER_AUTO
        app = build_fake_app(cfg, log=lambda _m: None)
        # 停用/未装配计量流量计；计量泵以 0.0333 L/min 换算流量跑
        # （最大流量 10 L/h = 10/60 L/min、180 满标频率 → raw=36
        # → 36/180×10/60 ≈ 0.0333 L/min；2026-12-15 L/h 口径）。
        app.dosing_flow = SimpleNamespace(enabled=False, online=False,
                                          grand_total=0.0)
        app.dosing_pump = SimpleNamespace(running=True, freq_raw=36)

        async def _drive():
            # 首拍交接：先喂历史镜像（模拟服务启动从库恢复的 40.0）
            app._dose_tracker.restore_history(40.0, "L")
            # 不跑 _history_snapshot；只驱动 tick 的加药显示步骤。
            for i in range(61):
                await app._dose_display_step(1000 + i * 100)
            return app._dose_tracker.estimate_total

        est = asyncio.run(_drive())
        # 60 拍 × 100ms = 0.1min；0.0333 L/min × 0.1min ≈ 0.00333 L
        # （旧口径 2.0 L/min → 0.2 L，现按 L/h 换算缩小 60 倍）。
        check("F1 auto+手动（不跑 history）连续 tick：estimate_total 推进到约 40.00333",
              est is not None and abs(est - 40.003333) < 1e-4, "%r" % (est,))
        check("F2 history_trigger 确为 auto（前置条件成立）",
              cfg.storage.history_trigger == protomod.HISTORY_TRIGGER_AUTO
              and not app._history_should_store(),
              "%r" % (cfg.storage.history_trigger,))
        check("F3 display(None) 跟估算（40.00333，主界面不再冻结）",
              abs(app._dose_tracker.display(None) - 40.003333) < 1e-4,
              "%r" % (app._dose_tracker.display(None),))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


# ===========================================================================
#      G 段：加药量清零（2026-12-15 用户「板端之前累计的加药量能清零吗」）
# ===========================================================================

def section_g_reset_dose():
    """清零 = tracker 锚定态复位 + cfg dose_total_l=0（**不写历史 0 基准行**）；不动 K24 仪表。

    [方案推演锁] 锚定公式 H0+(M_now-M0) 里 H0/M0 同刻取 → 仪表绝对值被
    M0 抵消：note_history(0) → 显示立即 0；估算模式首拍
    base=display(None)=0 从 0 涨；启用模式下次启动沿 H0=0 重锚。
    """
    print("G. 加药量清零（tracker reset_anchor + op=2 端到端）")
    # ---- 单元：reset_anchor（清零入口：显示与估算链从 0 重新累积）----
    t = dosedisp.DoseDisplayTracker()
    t.note_history(40.0, "L")
    t.step(True, 100.0)                    # 启动沿锚定 M0=100
    t.step(False, 105.0)                   # 泵停：显示冻结在 40+5
    check("G1 前置：锚定后 display(105)=45（hist 40 + 5）",
          abs(t.display(105.0) - 45.0) < 1e-9 and t.anchored is True,
          "disp=%r anchored=%r" % (t.display(105.0), t.anchored))
    t.note_history(0.0, "L")               # 清零入口：镜像置 0（0 基准行）
    t.reset_anchor()
    check("G2 reset 后锚定态全清（anchored/M0/H0/估算/last_meter/运行位）",
          t.anchored is False and t.meter_anchor is None
          and t._anchor_hist is None and t.estimate_total is None
          and t._est_last_ms is None and t.last_meter is None
          and t._was_running is False and t.reanchored is False,
          "")
    check("G3 reset 后 display(None)=0.0（镜像=0 基准行，纯历史口径）",
          t.display(None) == 0.0 and t.hist_total == 0.0,
          "disp=%r hist=%r" % (t.display(None), t.hist_total))
    t.estimate_tick(1000, 0.5)             # 首拍 dt=0：从 0 交接
    t.estimate_tick(61000, 0.5)            # +0.5×1min=0.5
    check("G4 reset 后估算从 0 起涨（0 + 0.5×1min = 0.5）",
          t.estimate_total is not None and abs(t.estimate_total - 0.5) < 1e-6,
          "%r" % (t.estimate_total,))
    t2 = dosedisp.DoseDisplayTracker()
    t2.note_history(77.0, "L")
    t2.step(True, 500.0)
    t2.step(False, 503.0)
    t2.note_history(0.0, "L")
    t2.reset_anchor()
    t2.step(True, 900.0)                   # 新启动沿：M0=0 行后的仪表值
    check("G5 reset 后泵启动沿从 0 重锚（display(905)=5.0，不带回旧 77）",
          t2.anchored is True and t2.meter_anchor == 900.0
          and abs(t2.display(905.0) - 5.0) < 1e-9,
          "M0=%r disp=%r" % (t2.meter_anchor, t2.display(905.0)))

    # ---- app 层端到端（fake app + 真库 + 假会话）----
    import asyncio
    from fake_devices import build_fake_app
    from hsfsrv import bson
    from hsfsrv import config as cfgmod
    from hsfsrv import proto as protomod

    tmp = tempfile.mkdtemp(prefix="hsf_dose_reset_")
    try:
        cfg = cfgmod.Config()
        cfg.resolve_paths(tmp)
        cfg.enable_serial = False
        cfg.storage.enabled = True
        cfg.storage.path = os.path.join(tmp, "hsf_data.db")
        app = build_fake_app(cfg, log=lambda _m: None)
        app.store.open_for(cfg.storage.path)
        # 流量计启用且在线（meter_ok 分支），K24 总累非零（断言清零不动它）
        app.dosing_flow = SimpleNamespace(
            enabled=True, online=True, grand_total=123.5,
            instant=0.0, avg=0.0, dose=0.0, shift_total=0.0, unit_code=3,
            time_unit=0, price=5.0, coefficient=1.0, pulse=0, timestamp=0,
            product="", hardware="", software="")
        # 库里预置一行旧累计（40.0）+ tracker 预置锚定态
        app.store.insert_history({"ts": 1000, "mode": "手动",
                                  "dosing_total": 40.0,
                                  "dosing_total_unit": "L"})
        app._dose_tracker.restore_history(40.0, "L")
        app._dose_tracker.step(True, 100.0)
        check("G6 前置：库最新 40.0、tracker 已锚定 display(102)=42",
              app.store.latest_dosing_total() == (40.0, "L")
              and app._dose_tracker.anchored is True
              and abs(app._dose_tracker.display(102.0) - 42.0) < 1e-9,
              "latest=%r" % (app.store.latest_dosing_total(),))

        class _Sess(object):
            def __init__(self, role):
                self._role = role
                self.auth_user = "tester"
                self.replies = []

            def role(self):
                return self._role

            async def send_response(self, request_id, msg_code, payload):
                self.replies.append(bson.decode(payload))

        async def _drive():
            ro = _Sess(protomod.ROLE_USER)
            await app._h_dosing_pump_params(
                ro, 7, protomod.CMD_DOSING_PUMP_PARAMS,
                bson.encode({"op": protomod.DOSING_PUMP_OP_RESET_DOSE}))
            # 拒绝后**立刻**取证（admin 动作会改库/tracker，不能事后判）
            ro_state = (app.store.latest_dosing_total(),
                        app._dose_tracker.anchored)
            adm = _Sess(protomod.ROLE_ADMIN)
            await app._h_dosing_pump_params(
                adm, 8, protomod.CMD_DOSING_PUMP_PARAMS,
                bson.encode({"op": protomod.DOSING_PUMP_OP_RESET_DOSE}))
            return ro, ro_state, adm

        ro, ro_state, adm = asyncio.run(_drive())
        check("G7 只读账户拒（ok=False + 权限文案），库与 tracker 不动",
              ro.replies and ro.replies[0].get("ok") is False
              and "权限" in str(ro.replies[0].get("err") or "")
              and ro_state == ((40.0, "L"), True),
              "replies=%s state=%r" % (ro.replies[:1], ro_state))
        check("G8 管理员 op=2：ok=True + 应答带快照键面",
              adm.replies and adm.replies[0].get("ok") is True
              and "maxFlowLpm" in adm.replies[0],
              "keys=%s" % (sorted(adm.replies[0])[:8] if adm.replies else None,))
        # [2026-12-15 用户口径变更] 清零**不插历史 0 基准行**（与产水/
        # 清洗量清零同款）；历史由采样循环照常写。镜像由清零路径置 0，
        # 显示立即 0；cfg runtime dose_total_l=0 落盘。
        check("G9 清零后镜像置 0、不写历史 0 基准行、cfg 写 0",
              app._dose_tracker.hist_total == 0.0
              and app.store.latest_dosing_total()[0] != 0.0
              and app.cfg._runtime.get("dose_total_l") == 0.0,
              "latest=%r run=%r" % (app.store.latest_dosing_total(),
                                    app.cfg._runtime.get("dose_total_l")))
        check("G10 清零后 tracker 解锚 + 主卡 doseAmount==0.0（K24 在线）",
              app._dose_tracker.anchored is False
              and app._dose_tracker.display(
                  app.dosing_flow.grand_total) == 0.0
              and bson.decode(app.encode_dosing_flow()).get(
                  protomod.DF_KEY_DOSE_AMOUNT) == 0.0,
              "disp=%r doc=%r" % (
                  app._dose_tracker.display(123.5),
                  bson.decode(app.encode_dosing_flow()).get(
                      protomod.DF_KEY_DOSE_AMOUNT),))
        check("G11 K24 仪表总累不动（grand_total 仍 123.5）",
              app.dosing_flow.grand_total == 123.5,
              "%r" % (app.dosing_flow.grand_total,))
        check("G12 清零后再启动沿从 0 重锚（仪表涨到 126 → 显示 3.0）",
              app._dose_tracker.step(True, 126.0) is None
              and abs(app._dose_tracker.display(126.0) - 0.0) < 1e-9
              and abs(app._dose_tracker.display(129.0) - 3.0) < 1e-9,
              "disp126=%r disp129=%r" % (
                  app._dose_tracker.display(126.0),
                  app._dose_tracker.display(129.0),))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main():
    section_a_tracker()
    section_b_flow_of_raw()
    section_c_store()
    section_d_estimate()
    section_e_tick_integration()
    section_f_app_probe()
    section_g_reset_dose()
    print("\n===== 加药量显示锚定: %d failed（PASS %d / FAIL %d）====="
          % (FAIL, PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
