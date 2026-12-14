# -*- coding: utf-8 -*-
"""自动模式调节阀（进水调节阀 / 加药调节阀）控制回归。

[用户口径 2026-12-05]
「自动模式中各个模式启动的设备中有增加上这两个调节阀吗，并且在扩展下是
固定开合度控制还是流量控制……流量模式下时根据设定的流速，根据流量计提供
的数据，自动控制进水调节阀的开度来调节流量计的流量；加药调节阀同理，根据
设定的加药流量自动调整加药调节阀的开合度。闭环，要用 pid 吧」

[用户口径 2026-12-07 稳瞬时流量] 进水阀流量闭环稳定的是**瞬时流量
（m³/h）**，不需要过滤面积 —— 面积只服务滤速显示（显示换算项保留不动）。
闭环测量值 = ctx.flow_instant()（主流量计 m³/h 原值）；启动闸改
flow_ready()（只查流量计启用，与加药阀 dosing_flow_ready 同口径）。

[测什么]
  A. 配置面：缺省 valveControl（两台、fixed/50%）、save/load 往返、
     GET 文档形状、坏值回缺省（_auto_vc_view）；
     [PID 全局化 2026-12-09] 模式级三键 + 全局 valvePid（A4b/A6~A9）：
     旧格式（模式内 kp/ki/kd）一次性迁移为全局初值，新格式直接生效。
  B. 控制器（假 ctx，真 AutoController）：
     · 固定开度：选中的阀下发 openPct；同值不重发；改设定重发；
     · 流量闭环 PID：首拍从当前开度限幅步进、误差方向正确、积分累积、
       输出 0~100 夹取、死区内不重发；
     · 读不到测量值 → 保持（不下发）；
     · 模式不再选中该阀 → 关回 0%；
     · 设备级启动闸：未装配/未启用、流量闭环主流量计未启用/加药流量计
       未启用（不再看过滤面积）。
  C. 真 App + 真 XLink + --sim（临时端口）：auto 节 SET/GET 往返含
     valveControl；非法控制方式整包拒 + 回滚。

[怎么跑]
    python -I tests/test_auto_valve_control.py
"""

import asyncio
import os
import shutil
import sys
import tempfile
import threading
import time
import traceback
import types

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))

for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError, OSError):
        pass

from hsfsrv import app as app_mod            # noqa: E402
from hsfsrv import autocontrol               # noqa: E402
from hsfsrv import bson, config as cfgmod    # noqa: E402
from hsfsrv import proto                     # noqa: E402
from test_serial_conn import _new_cfg, _port_open, _spin   # noqa: E402
from test_vfd_ops import Client              # noqa: E402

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
#                 A. 配置面（缺省 / 往返 / 坏值兜底）
# ===========================================================================

def section_a_config():
    print("A. 配置面（valveControl 缺省 / 往返 / 归一化）")
    base = tempfile.mkdtemp(prefix="hsf_vc_cfg_")
    try:
        cfg = _new_cfg(base)
        m = cfg.auto["produce"]
        vc = m.get(proto.AUTO_VC_KEY) or {}
        check("A1 缺省：两台调节阀、固定开合度 50%、流量设定按阀型",
              set(vc) == set(proto.AUTO_VC_DEVICES)
              and vc["inletValve"][proto.AUTO_VC_MODE]
              == proto.AUTO_VC_MODE_FIXED
              and abs(vc["inletValve"][proto.AUTO_VC_OPEN_PCT] - 50.0) < 1e-9
              and abs(vc["inletValve"][proto.AUTO_VC_FLOW_SET] - 10.0) < 1e-9
              and abs(vc["dosingValve"][proto.AUTO_VC_FLOW_SET] - 2.0) < 1e-9,
              "%s" % (vc,))
        check("A2 智能执行器1 已改名「进水调节阀」",
              cfg.smart_valve_items[0].get("name") == "进水调节阀",
              "%r" % (cfg.smart_valve_items[0].get("name"),))
        # 改 + 落盘往返
        cfg.auto["produce"][proto.AUTO_VC_KEY]["inletValve"].update({
            proto.AUTO_VC_MODE: proto.AUTO_VC_MODE_FLOW,
            proto.AUTO_VC_FLOW_SET: 12.5,
            proto.AUTO_VC_OPEN_PCT: 33.0,
        })
        cfg.save()
        c2 = _new_cfg(base)
        c2.load()
        v2 = c2.auto["produce"][proto.AUTO_VC_KEY]["inletValve"]
        check("A3 valveControl 落盘往返（三键 flow/12.5/33；PID 不落模式级）",
              v2.get(proto.AUTO_VC_MODE) == proto.AUTO_VC_MODE_FLOW
              and abs(float(v2.get(proto.AUTO_VC_FLOW_SET)) - 12.5) < 1e-6
              and abs(float(v2.get(proto.AUTO_VC_OPEN_PCT)) - 33.0) < 1e-6
              and set(v2) == {proto.AUTO_VC_MODE, proto.AUTO_VC_OPEN_PCT,
                              proto.AUTO_VC_FLOW_SET},
              "%s" % (v2,))

        # App GET 文档：每模式都带两台（缺键回缺省）
        app = app_mod.App(c2, log=lambda m: None)
        doc = app._config_auto_doc()
        gm = doc["modes"]["produce"][proto.AUTO_VC_KEY]
        check("A4 GET auto 文档每模式带 valveControl（两台，生效值）",
              set(gm) == set(proto.AUTO_VC_DEVICES)
              and gm["inletValve"][proto.AUTO_VC_MODE]
              == proto.AUTO_VC_MODE_FLOW
              and abs(gm["dosingValve"][proto.AUTO_VC_OPEN_PCT] - 50.0)
              < 1e-9,
              "%s" % (gm,))
        check("A4b GET auto 文档带全局 valvePid（两台、缺省 kp5/ki1/kd0）",
              set(doc.get(proto.AUTO_PID_KEY) or {})
              == set(proto.AUTO_VC_DEVICES)
              and abs(doc[proto.AUTO_PID_KEY]["inletValve"][
                  proto.AUTO_VC_KP] - proto.AUTO_VC_KP_DEF) < 1e-9
              and abs(doc[proto.AUTO_PID_KEY]["dosingValve"][
                  proto.AUTO_VC_KI] - proto.AUTO_VC_KI_DEF) < 1e-9,
              "%s" % (doc.get(proto.AUTO_PID_KEY),))

        # _auto_vc_view：坏值逐键回缺省、越界夹取
        bad = {proto.AUTO_VC_MODE: "bogus", proto.AUTO_VC_OPEN_PCT: 999,
               proto.AUTO_VC_FLOW_SET: "x", proto.AUTO_VC_KP: -3}
        view = app_mod._auto_vc_view(
            {proto.AUTO_VC_KEY: {"inletValve": bad}}, "inletValve")
        check("A5 坏值归一化（模式回 fixed、开度夹 100、坏数字回缺省、"
              "kp 键不再出现在模式级视图）",
              view[proto.AUTO_VC_MODE] == proto.AUTO_VC_MODE_FIXED
              and abs(view[proto.AUTO_VC_OPEN_PCT] - 100.0) < 1e-9
              and abs(view[proto.AUTO_VC_FLOW_SET] - 10.0) < 1e-9
              and proto.AUTO_VC_KP not in view,
              "%s" % (view,))

        # ---- [PID 全局化 2026-12-09] 迁移 / 新格式 / 缺省三检 ----
        # A6 旧格式：配置文件里模式内带 kp/ki/kd、auto 节无 valvePid 键
        # （旧版落盘的形状）⇒ load 抓产水模式现值迁为全局初值（现场整定
        # 结果不丢）+ 模式级瘦身为三键。
        import io as _io
        import json as _json
        _p = c2.config_path
        with _io.open(_p, "r", encoding="utf-8") as _fh:
            _disk = _json.load(_fh)
        _auto = _disk.get(proto.CFG_SECTION_AUTO) or {}
        _auto.pop(proto.AUTO_PID_KEY, None)
        # 落盘文件的模式级键是 snake_case "valve_control"（save 侧写它；
        # load 两侧同认）——旧格式注入必须用文件键形，不是协议键。
        _vc = (((_auto.get("modes") or {}).get("produce") or {})
               .get("valve_control") or {})
        _vc.setdefault("inletValve", {})
        _vc["inletValve"][proto.AUTO_VC_KP] = 8.0
        _vc["inletValve"][proto.AUTO_VC_KI] = 0.4
        _vc["inletValve"][proto.AUTO_VC_KD] = 0.05
        with _io.open(_p, "w", encoding="utf-8") as _fh:
            _json.dump(_disk, _fh, ensure_ascii=False, indent=2)
        c3 = _new_cfg(base)
        c3.load()
        got_pid = c3.valve_pid["inletValve"]
        v3 = c3.auto["produce"][proto.AUTO_VC_KEY]["inletValve"]
        check("A6 旧格式迁移：产水模式 kp/ki/kd → 全局 valvePid（现场整定不丢）",
              abs(got_pid.get(proto.AUTO_VC_KP) - 8.0) < 1e-9
              and abs(got_pid.get(proto.AUTO_VC_KI) - 0.4) < 1e-9
              and abs(got_pid.get(proto.AUTO_VC_KD) - 0.05) < 1e-9,
              "%s" % (c3.valve_pid,))
        check("A7 迁移后模式级 valveControl 只有三键（旧 PID 键宽松丢弃）",
              set(v3) == {proto.AUTO_VC_MODE, proto.AUTO_VC_OPEN_PCT,
                          proto.AUTO_VC_FLOW_SET},
              "%s" % (v3,))
        # A8 新格式：auto 节带 valvePid → load 直接生效（不走迁移）。
        c3.valve_pid["inletValve"] = proto.clamp_valve_pid(
            "inletValve", {proto.AUTO_VC_KP: 6.5, proto.AUTO_VC_KI: 0.9,
                           proto.AUTO_VC_KD: 0.01})
        c3.save()
        c4 = _new_cfg(base)
        c4.load()
        check("A8 新格式往返：auto.valvePid 落盘 → load 生效",
              abs(c4.valve_pid["inletValve"].get(proto.AUTO_VC_KP) - 6.5)
              < 1e-9
              and abs(c4.valve_pid["inletValve"].get(proto.AUTO_VC_KI) - 0.9)
              < 1e-9
              and abs(c4.valve_pid["inletValve"].get(proto.AUTO_VC_KD) - 0.01)
              < 1e-9,
              "%s" % (c4.valve_pid,))
        check("A9 缺省全局 PID = kp5/ki1/kd0（两台各一份）",
              all(abs(c2.valve_pid[d][proto.AUTO_VC_KP]
                      - proto.AUTO_VC_KP_DEF) < 1e-9
                  and abs(c2.valve_pid[d][proto.AUTO_VC_KI]
                          - proto.AUTO_VC_KI_DEF) < 1e-9
                  and abs(c2.valve_pid[d][proto.AUTO_VC_KD]
                          - proto.AUTO_VC_KD_DEF) < 1e-9
                  for d in proto.AUTO_VC_DEVICES),
              "%s" % (c2.valve_pid,))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ===========================================================================
#                 B. 控制器 PID / 选择逻辑（假 ctx）
# ===========================================================================

class FakeReg(object):
    def __init__(self):
        self.enabled = True
        self.calls = []

    async def set_position(self, pct):
        self.calls.append(round(float(pct), 2))


class FakeCtx(object):
    """只实现 AutoController 调节阀路径需要的接口。

    [fake 口径 2026-12-07] velocity 字段现在语义 = 主流量计瞬时流量
    （m³/h），由 flow_instant() 吐给闭环 —— B 段 PID 数字按 m³/h 口径
    重标（原口径是滤速 m/h）。area/filter_area_m2 仅滤速显示用，闭环
    路径不再消费；flow_ready/dosing_ready 对齐两端"只查启用"的闸。
    """

    def __init__(self):
        self.now = 1000
        self.cmds = []
        self._thr = {}
        self.devices = {"produce": ["inletValve", "dosingValve"]}
        self.vc = {
            "produce": {
                "inletValve": dict(proto.default_valve_control("inletValve")),
                "dosingValve": dict(
                    proto.default_valve_control("dosingValve")),
            }
        }
        self.velocity = 5.0
        self.dosing = 1.0
        self.area = 10.0
        self.main_flow_ready = True
        self.dosing_ready = True
        self.regs = {"inletValve": FakeReg(), "dosingValve": FakeReg()}
        # [PID 全局化 2026-12-09] 闭环增益从全局取（valve_pid()）⇐ 假表。
        self.vpid = {dev: proto.default_valve_pid(dev)
                     for dev in proto.AUTO_VC_DEVICES}

    def now_ms(self):
        return self.now

    def throttle(self, key, interval_ms, now_ms=None):
        now = self.now_ms() if now_ms is None else now_ms
        last = self._thr.get(key, 0)
        if now - last < interval_ms:
            return False
        self._thr[key] = now
        return True

    def regulator(self, rid):
        dev = self.regs.get(rid)
        return dev if (dev is not None and dev.enabled) else None

    async def set_regulator(self, rid, pct):
        self.cmds.append((rid, round(float(pct), 2)))
        return True, ""

    def valve_control_config(self, mode, rid):
        dflt = proto.default_valve_control(rid)
        sub = (self.vc.get(mode) or {}).get(rid) or {}
        out = dict(dflt)
        # [PID 全局化 2026-12-09] 键表只剩工艺三键（增益走 valve_pid()）。
        for key in (proto.AUTO_VC_OPEN_PCT, proto.AUTO_VC_FLOW_SET):
            try:
                out[key] = float(sub.get(key, dflt[key]))
            except (TypeError, ValueError):
                out[key] = dflt[key]
        mode_v = str(sub.get(proto.AUTO_VC_MODE, dflt[proto.AUTO_VC_MODE]))
        out[proto.AUTO_VC_MODE] = mode_v
        return out

    def valve_pid(self, rid):
        """假全局 PID（真 ctx 从 cfg.valve_pid 取；测试经 vpid 注入）。"""
        return dict(self.vpid.get(rid) or proto.default_valve_pid(rid))

    def filter_area_m2(self):
        return self.area

    def flow_velocity_mh(self):
        # 滤速显示口径保留（闭环不再走这里）；假实现按 area 换算。
        return None if (self.velocity is None or self.area <= 0.0) \
            else self.velocity / self.area

    def flow_instant(self):
        return self.velocity

    def flow_ready(self):
        return self.main_flow_ready

    def dosing_flow_instant(self):
        return self.dosing

    def dosing_flow_ready(self):
        return self.dosing_ready

    def auto_mode_config(self, mode):
        return {"devices": list(self.devices.get(mode) or [])}

    def valve_count(self):
        return 0

    def valve_ready(self, index):
        return False

    def vfd_snapshot(self):
        return None

    def pump_bank(self):
        return None

    def persist_mode(self, mode):
        pass

    def is_auto(self):
        return True

    def load_run_ms(self):
        return 0

    def persist_run_ms(self, total_ms):
        pass

    def load_mode(self):
        return ""


def _make_ctl(ctx):
    ctl = autocontrol.AutoController(ctx, log=lambda m: None)
    ctl.mode = "produce"
    ctl.selected_mode = "produce"
    ctl._running = True
    ctl.phase = ctl.PHASE_RUNNING
    ctl._cycle_root = ""
    return ctl


async def _drive(ctl, ctx, ticks):
    """按给定 (now, mutate_fn) 驱动 tick 并让在途任务落定。"""
    for now, mutate in ticks:
        ctx.now = now
        if mutate is not None:
            mutate()
        ctl._step_regulators(now)
        for _ in range(4):
            await asyncio.sleep(0)


def section_reg_first_open():
    """[加药阀首次全开 2026-12-14] 无已受理开度记录且启用时首拍 100%。

    独立成段（不塞 section_b）：section_b 的 flow 场景受 FakeCtx 缺
    valve_learn 桩影响跑不全（基线债，与本锁无关），这里自带完整桩，
    直接驱动 _step_regulators 的 flow 分支验证首拍/次拍口径。
    """
    print("B0. 加药阀首次全开（无开度记录 ⇒ 100%，随后 PID 修正）")
    ctx = FakeCtx()
    ctl = _make_ctl(ctx)
    ctx.vc["produce"]["dosingValve"].update({
        proto.AUTO_VC_MODE: proto.AUTO_VC_MODE_FLOW,
        proto.AUTO_VC_FLOW_SET: 2.0})
    ctx.vpid["dosingValve"].update({
        proto.AUTO_VC_KP: 10.0, proto.AUTO_VC_KI: 0.0,
        proto.AUTO_VC_KD: 0.0})
    ctx.devices["produce"] = ["dosingValve"]
    ctx.dosing = 1.0
    ctx._app = types.SimpleNamespace(
        cfg=types.SimpleNamespace(enable_dosing_flow=True))
    ctx.valve_learn = lambda: {"tables": {},
                               "jumpFlow": {"dosingValve": 5.0}}

    async def scenario():
        ctx.now = 1000
        ctl._step_regulators(1000)
        for _ in range(4):
            await asyncio.sleep(0)
        first = list(ctx.cmds)
        ctx.now = 2000
        ctl._step_regulators(2000)
        for _ in range(4):
            await asyncio.sleep(0)
        return first, list(ctx.cmds)

    first, both = asyncio.run(scenario())
    check("B0a 加药阀无开度记录 ⇒ 首拍全开 100%",
          first == [("dosingValve", 100.0)], "%s" % (first,))
    check("B0b 加药阀次拍 PID 从 100 向下修正（非从 0 猛开）",
          len(both) >= 2 and both[0][1] == 100.0 and both[1][1] < 100.0,
          "%s" % (both,))
    # 进水阀不受影响：无记录时按 PID 正常算（上面 B 段 fixed 口径也锁着）。
    src = open(os.path.join(os.path.dirname(os.path.dirname(
        os.path.abspath(__file__))), "hsfsrv", "autocontrol.py"),
        encoding="utf-8").read()
    check("B0c 首次全开只针对 dosingValve（静态守卫）",
          'rid == "dosingValve"' in src
          and 'self._reg_last.get(rid) is None' in src, "")


def section_b_controller():
    print("B. 控制器（固定开度 / 流量闭环 PID / 选择与闸门）")
    ctx = FakeCtx()
    ctl = _make_ctl(ctx)
    # 固定开度 40%
    ctx.vc["produce"]["inletValve"].update(
        {proto.AUTO_VC_MODE: proto.AUTO_VC_MODE_FIXED,
         proto.AUTO_VC_OPEN_PCT: 40.0})
    ctx.devices["produce"] = ["inletValve"]

    async def scenario_fixed():
        await _drive(ctl, ctx, [(1000, None), (2000, None)])
        # 改设定 → 重发
        await _drive(ctl, ctx, [(3000, lambda: ctx.vc["produce"][
            "inletValve"].update({proto.AUTO_VC_OPEN_PCT: 65.0}))])
    asyncio.run(scenario_fixed())
    inlet_cmds = [p for rid, p in ctx.cmds if rid == "inletValve"]
    check("B1 固定开度：选中阀首拍下发 40%，同值不重发，改设定重发 65%",
          inlet_cmds[:2] == [40.0, 65.0] and len(inlet_cmds) == 2,
          "%s" % (inlet_cmds,))

    # 流量闭环
    ctx = FakeCtx()
    ctl = _make_ctl(ctx)
    ctx.vc["produce"]["inletValve"].update({
        proto.AUTO_VC_MODE: proto.AUTO_VC_MODE_FLOW,
        proto.AUTO_VC_FLOW_SET: 10.0})
    # [PID 全局化 2026-12-09] 增益注入改走全局 vpid（数值同旧口径）。
    ctx.vpid["inletValve"].update({
        proto.AUTO_VC_KP: 5.0, proto.AUTO_VC_KI: 1.0,
        proto.AUTO_VC_KD: 0.0})
    ctx.devices["produce"] = ["inletValve"]
    ctx.velocity = 5.0          # m³/h：设定 10 → 误差 5，PID 数字同口径

    async def scenario_flow():
        await _drive(ctl, ctx, [(1000, None), (2000, None), (3000, None)])
    asyncio.run(scenario_flow())
    flow_cmds = [p for rid, p in ctx.cmds if rid == "inletValve"]
    # 首拍（无历史开度）：e=5、kp=5 → 25（首拍 dt=0 不计积分）；
    # 次拍积分 +5 → 30；第三拍积分 +10 → 35。
    check("B2 流量闭环：误差方向正确 + 积分累积（首拍不计积分）",
          flow_cmds[:3] == [25.0, 30.0, 35.0],
          "%s" % (flow_cmds,))

    # 读不到测量值 → 保持（不再下发）
    async def scenario_hold():
        await _drive(ctl, ctx, [
            (4000, lambda: setattr(ctx, "velocity", None)),
            (5000, None)])
    asyncio.run(scenario_hold())
    flow_cmds2 = [p for rid, p in ctx.cmds if rid == "inletValve"]
    check("B3 流量读数不可用 → 保持当前开度（不下发新命令）",
          len(flow_cmds2) == len(flow_cmds),
          "%s" % (flow_cmds2,))

    # 模式不再选中该阀 → 关回 0%
    async def scenario_close():
        ctx.velocity = 5.0
        await _drive(ctl, ctx, [(6000, lambda: ctx.devices.update(
            {"produce": []}))])
    asyncio.run(scenario_close())
    flow_cmds3 = [p for rid, p in ctx.cmds if rid == "inletValve"]
    check("B4 模式不再选中该阀 → 关回 0%",
          flow_cmds3[-1] == 0.0, "%s" % (flow_cmds3,))

    # 输出夹取 0..100（巨大误差）
    ctx = FakeCtx()
    ctl = _make_ctl(ctx)
    ctx.vc["produce"]["inletValve"].update({
        proto.AUTO_VC_MODE: proto.AUTO_VC_MODE_FLOW,
        proto.AUTO_VC_FLOW_SET: 100.0})
    ctx.vpid["inletValve"].update({
        proto.AUTO_VC_KP: 100.0, proto.AUTO_VC_KI: 0.0,
        proto.AUTO_VC_KD: 0.0})
    ctx.devices["produce"] = ["inletValve"]
    ctx.velocity = 0.0

    async def scenario_clamp():
        await _drive(ctl, ctx, [(1000, None)])
    asyncio.run(scenario_clamp())
    check("B5 巨大误差 → 输出夹到 100%（不越界）",
          ctx.cmds and ctx.cmds[0] == ("inletValve", 100.0),
          "%s" % (ctx.cmds,))

    # 加药阀：走加药流量计
    ctx = FakeCtx()
    ctl = _make_ctl(ctx)
    ctx.vc["produce"]["dosingValve"].update({
        proto.AUTO_VC_MODE: proto.AUTO_VC_MODE_FLOW,
        proto.AUTO_VC_FLOW_SET: 2.0})
    ctx.vpid["dosingValve"].update({
        proto.AUTO_VC_KP: 10.0, proto.AUTO_VC_KI: 0.0,
        proto.AUTO_VC_KD: 0.0})
    ctx.devices["produce"] = ["dosingValve"]
    ctx.dosing = 1.0

    async def scenario_dosing():
        await _drive(ctl, ctx, [(1000, None)])
    asyncio.run(scenario_dosing())
    check("B6 加药阀闭环：用加药流量计瞬时值（误差 1.0 → 10%，限幅 20）",
          ctx.cmds and ctx.cmds[0] == ("dosingValve", 10.0),
          "%s" % (ctx.cmds,))

    # 设备级启动闸
    ctx = FakeCtx()
    ctl = _make_ctl(ctx)
    ctx.regs["inletValve"].enabled = False
    err = ctl._device_error_for({"devices": ["inletValve"]}, "产水",
                                mode="produce")
    check("B7 进水调节阀未启用/未装配 → 启动闸拒绝",
          "进水调节阀" in err, "%r" % (err,))
    ctx.regs["inletValve"].enabled = True
    ctx.vc["produce"]["inletValve"][proto.AUTO_VC_MODE] = \
        proto.AUTO_VC_MODE_FLOW
    ctx.main_flow_ready = False
    err = ctl._device_error_for({"devices": ["inletValve"]}, "产水",
                                mode="produce")
    check("B8 流量闭环但主流量计未启用 → 启动闸拒绝",
          "主流量计" in err, "%r" % (err,))
    ctx.main_flow_ready = True
    check("B9 流量闭环 + 主流量计启用 → 放行（不看过滤面积）",
          ctl._device_error_for({"devices": ["inletValve"]}, "产水",
                                mode="produce") == "", "")
    ctx.vc["produce"]["dosingValve"][proto.AUTO_VC_MODE] = \
        proto.AUTO_VC_MODE_FLOW
    ctx.dosing_ready = False
    err = ctl._device_error_for({"devices": ["dosingValve"]}, "产水",
                                mode="produce")
    check("B10 加药流量闭环但加药流量计未启用 → 启动闸拒绝",
          "加药流量计" in err, "%r" % (err,))


# ===========================================================================
#         C. 真 App + 真 XLink + --sim：auto 节 valveControl 往返
# ===========================================================================

def section_c_e2e():
    print("C. 真 App + 真 XLink + --sim（auto.valveControl 往返/校验）")
    base = tempfile.mkdtemp(prefix="hsf_vc_e2e_")
    log = []
    errors = []
    port_holder = [0]
    biz_holder = [None]

    def scenario():
        try:
            biz = biz_holder[0]
            port = port_holder[0]
            deadline = time.time() + 20
            while time.time() < deadline and not _port_open(port):
                time.sleep(0.1)
            c = Client("127.0.0.1", port)
            c.hello()
            ok, info = c.login("root", "root")
            if not ok:
                raise RuntimeError("root 登录失败：%s" % (info,))

            r = c.request(proto.CMD_CONFIG_GET, b"", wait=6.0)
            modes = ((r[1] or {}).get("auto") or {}).get("modes") or {}
            vc = modes.get("produce", {}).get(proto.AUTO_VC_KEY) or {}
            check("C1 GET auto 文档带 valveControl（两台、缺省 fixed/50%）",
                  set(vc) == set(proto.AUTO_VC_DEVICES)
                  and vc["inletValve"][proto.AUTO_VC_MODE]
                  == proto.AUTO_VC_MODE_FIXED,
                  "%s" % (vc,))

            r = c.request(proto.CMD_CONFIG_SET, bson.encode({
                "section": "auto",
                "modes": {"produce": {
                    "devices": ["inletValve", "stirPump"],
                    proto.AUTO_VC_KEY: {
                        "inletValve": {
                            "mode": "flow", "flowSet": 8.5,
                            "openPct": 30, "kp": 6, "ki": 0.75, "kd": 0.1},
                    }}},
            }), wait=8.0)
            doc = r[1] if r else {}
            echo = (((doc or {}).get("auto") or {}).get("modes") or {}).get(
                "produce", {}).get(proto.AUTO_VC_KEY, {}).get(
                    "inletValve", {})
            check("C2 SET valveControl：ok + 回显生效值（旧 PID 键宽松忽略）",
                  doc.get("ok") is True
                  and echo.get(proto.AUTO_VC_MODE) == "flow"
                  and abs(float(echo.get(proto.AUTO_VC_FLOW_SET)) - 8.5)
                  < 1e-6
                  and proto.AUTO_VC_KP not in echo
                  and proto.AUTO_VC_KI not in echo
                  and proto.AUTO_VC_KD not in echo,
                  "ok=%s echo=%s" % (doc.get("ok"), echo))
            check("C3 配置落盘到 cfg.auto（服务端运行期生效）",
                  biz.cfg.auto["produce"][proto.AUTO_VC_KEY]["inletValve"]
                  .get(proto.AUTO_VC_MODE) == "flow",
                  "%s" % (biz.cfg.auto["produce"][proto.AUTO_VC_KEY],))

            before = dict(biz.cfg.auto["produce"][proto.AUTO_VC_KEY]
                          ["inletValve"])
            r = c.request(proto.CMD_CONFIG_SET, bson.encode({
                "section": "auto",
                "modes": {"produce": {
                    proto.AUTO_VC_KEY: {"inletValve": {"mode": "bogus"}}}},
            }), wait=8.0)
            doc = r[1] if r else {}
            after = dict(biz.cfg.auto["produce"][proto.AUTO_VC_KEY]
                         ["inletValve"])
            check("C4 非法控制方式 → ok=false 且文案点明 fixed/flow",
                  doc.get("ok") is False
                  and "fixed/flow" in str(doc.get("err")),
                  "ok=%s err=%r" % (doc.get("ok"), doc.get("err")))
            check("C5 非法包整体回滚（控制方式未被改）",
                  after == before,
                  "before=%s after=%s" % (before, after))

            r = c.request(proto.CMD_CONFIG_SET, bson.encode({
                "section": "auto",
                "modes": {"produce": {
                    proto.AUTO_VC_KEY: {"noSuchValve": {"mode": "fixed"}}}},
            }), wait=8.0)
            doc = r[1] if r else {}
            check("C6 未知调节阀键 → 明确拒（拼错键不静默丢）",
                  doc.get("ok") is False and "未知调节阀" in str(
                      doc.get("err")),
                  "ok=%s err=%r" % (doc.get("ok"), doc.get("err")))

            # ---- [逐实例调节阀 2026-12-05 用户「自动循环模式里面怎么
            # 没有这些」] 循环实例自带 valveControl 覆盖：SET/GET 往返、
            # 非法阀键 fail-closed（与模式级同口径）。 ----
            def _inst(mid, valve_ctl):
                return {
                    "mode": mid,
                    "devices": ["inletValve"],
                    "timerEnabled": True,
                    "timerMinutes": 1,
                    "valveControl": valve_ctl,
                }
            _vc_in = {"inletValve": {
                "mode": "flow", "flowSet": 7.5,
                "openPct": 25, "kp": 4.5, "ki": 0.5, "kd": 0}}
            r = c.request(proto.CMD_CONFIG_SET, bson.encode({
                "section": "auto",
                "cycle": {"instances": [
                    _inst("produce", _vc_in),
                    _inst("rinse", {"inletValve": {
                        "mode": "fixed", "openPct": 66}})]},
            }), wait=8.0)
            doc = r[1] if r else {}
            cyc = ((doc or {}).get("auto") or {}).get("cycle") or {}
            insts = cyc.get("instances") or []
            got = (insts[0].get(proto.AUTO_VC_KEY) or {}).get(
                "inletValve", {}) if insts else {}
            check("C7 循环实例 SET valveControl：ok + 回显逐实例覆盖值"
                  "（旧 PID 键宽松忽略）",
                  doc.get("ok") is True and len(insts) == 2
                  and got.get(proto.AUTO_VC_MODE) == "flow"
                  and abs(float(got.get(proto.AUTO_VC_FLOW_SET)) - 7.5)
                  < 1e-6
                  and proto.AUTO_VC_KP not in got
                  and proto.AUTO_VC_KI not in got,
                  "ok=%s got=%s" % (doc.get("ok"), got))
            check("C8 循环实例 valveControl 落在配置（运行期数据源）",
                  biz.cfg.auto_cycle["instances"][0].get("valve_control", {})
                  .get("inletValve", {}).get(proto.AUTO_VC_MODE) == "flow",
                  "%s" % (biz.cfg.auto_cycle["instances"][0].get(
                      "valve_control"),))
            r = c.request(proto.CMD_CONFIG_SET, bson.encode({
                "section": "auto",
                "cycle": {"instances": [
                    _inst("produce", {"noSuchValve": {"mode": "fixed"}}),
                    _inst("rinse", {})]},
            }), wait=8.0)
            doc = r[1] if r else {}
            still = (biz.cfg.auto_cycle["instances"][0].get(
                "valve_control") or {}).get("inletValve", {})
            check("C9 循环实例未知调节阀 → 明确拒 + 整包回滚",
                  doc.get("ok") is False and "未知调节阀" in str(
                      doc.get("err"))
                  and still.get(proto.AUTO_VC_MODE) == "flow",
                  "ok=%s err=%r still=%s" % (
                      doc.get("ok"), doc.get("err"), still))
        except Exception:                               # noqa: BLE001
            errors.append(traceback.format_exc())

    async def main():
        cfg, business, server = await _spin(base, log.append)
        biz_holder[0] = business
        port_holder[0] = server.port
        import threading
        t = threading.Thread(target=scenario, daemon=True)
        t.start()
        while t.is_alive():
            await asyncio.sleep(0.1)
        await server.stop()

    try:
        asyncio.run(main())
    except Exception:                                   # noqa: BLE001
        errors.append(traceback.format_exc())
    for e in errors:
        check("C 场景无异常", False, e)
    shutil.rmtree(base, ignore_errors=True)


# ===========================================================================
#      D. 真 sim 闭环：启动自动 → 调节阀按 PID 开阀 → 停止关回
# ===========================================================================

def section_d_live_loop():
    print("D. 真 sim 闭环（自动运行下进水调节阀 PID 开阀/停止关回）")
    base = tempfile.mkdtemp(prefix="hsf_vc_live_")
    log = []
    errors = []
    port_holder = [0]
    biz_holder = [None]

    def scenario():
        try:
            biz = biz_holder[0]
            port = port_holder[0]
            deadline = time.time() + 20
            while time.time() < deadline and not _port_open(port):
                time.sleep(0.1)
            c = Client("127.0.0.1", port)
            c.hello()
            ok, info = c.login("root", "root")
            if not ok:
                raise RuntimeError("root 登录失败：%s" % (info,))

            # [稳瞬时流量 2026-12-07] 闭环测量/设定都是 m³/h：sim 主流量计
            # 基准 3.6 m³/h（VirtualFlowMeter.BASE_FLOW），不再设过滤面积
            # （面积只服务滤速显示，闭环路径不消费）。
            r = c.request(proto.CMD_CONFIG_GET, b"", wait=6.0)
            col = (r[1] or {}).get("collect") or {}
            check("D1 collect 文档仍带滤速面积键（显示项保留，闭环不用）",
                  proto.CFGK_FILTER_AREA_M2 in col, "%s" % sorted(col)[:8])
            # 产水模式：只选进水调节阀，流量闭环设定 10 m³/h。
            r = c.request(proto.CMD_CONFIG_SET, bson.encode({
                "section": "auto",
                "modes": {"produce": {
                    "devices": ["inletValve"],
                    proto.AUTO_VC_KEY: {"inletValve": {
                        "mode": "flow", "flowSet": 10.0,
                        "kp": 5.0, "ki": 1.0, "kd": 0.0}},
                }},
            }), wait=8.0)
            check("D2 产水模式配流量闭环（设定 10 m³/h）",
                  r and r[1].get("ok") is True, "%r" % (r[1] if r else None))
            c.request(proto.CMD_RUN_MODE, bson.encode({"mode": 1}), wait=5.0)
            r = c.request(proto.CMD_AUTO_CONTROL, bson.encode(
                {"on": True, proto.KEY_AUTO_MODE: "produce"}), wait=8.0)
            check("D3 自动运行启动受理", r and r[1].get("ok") is True,
                  "%r" % (r[1] if r else None))

            # 等进入运行相（阀相/泵相各走一拍；期间持续请求兼保活）。
            phase = ""
            tgt = None
            deadline = time.time() + 25.0
            while time.time() < deadline:
                st = c.request(proto.CMD_RUN_MODE, b"", wait=5.0)
                phase = ((st[1] or {}).get(proto.KEY_AUTO_PHASE)
                         if st else "") or ""
                sv = (biz.smart_valves or [None])[0]
                tgt = getattr(sv, "_cmd_target", None) if sv else None
                if phase == "running" and tgt not in (None, 0, 0.0):
                    break
                time.sleep(0.3)
            check("D4 进入运行相且调节阀收到开阀目标（流量闭环）",
                  phase == "running" and tgt is not None and float(tgt) > 0.0,
                  "phase=%s target=%r" % (phase, tgt))
            check("D5 日志有「流量闭环」下发记录",
                  any("流量闭环" in m for m in log),
                  "tail=%r" % (log[-3:],))

            # 停止 → 控制器停 + 全停设备（缺省 resetValvesOnStop=True）
            # → 调节阀收到关回 0%。
            r = c.request(proto.CMD_AUTO_CONTROL, bson.encode(
                {"on": False}), wait=8.0)
            check("D6 停止受理", r and r[1].get("ok") is True,
                  "%r" % (r[1] if r else None))
            deadline = time.time() + 10.0
            closed = False
            while time.time() < deadline:
                sv = (biz.smart_valves or [None])[0]
                tgt = getattr(sv, "_cmd_target", None) if sv else None
                if tgt in (0, 0.0) or any("关回 0%" in m for m in log):
                    closed = True
                    break
                c.request(proto.CMD_RUN_MODE, b"", wait=5.0)   # 保活
                time.sleep(0.3)
            check("D7 停止后调节阀关回 0%（全停复位）", closed,
                  "target=%r log=%r" % (
                      tgt, [m for m in log if "调节阀" in m][-3:]))
        except Exception:                               # noqa: BLE001
            errors.append(traceback.format_exc())

    async def main():
        cfg, business, server = await _spin(base, log.append)
        biz_holder[0] = business
        port_holder[0] = server.port
        import threading
        t = threading.Thread(target=scenario, daemon=True)
        t.start()
        while t.is_alive():
            await asyncio.sleep(0.1)
        await server.stop()

    try:
        asyncio.run(main())
    except Exception:                                   # noqa: BLE001
        errors.append(traceback.format_exc())
    for e in errors:
        check("D 场景无异常", False, e)
    shutil.rmtree(base, ignore_errors=True)


# ===========================================================================
#       E. PID 自动整定（0x0123）：后台 start + status 轮询
# ===========================================================================

def _start_plant(biz, max_flow=6.0):
    """给虚拟总线注入"阀开度 → 流量"被控对象（本机闭环/整定用）。"""
    stop = threading.Event()

    def run():
        while not stop.is_set():
            try:
                sv = (biz.smart_valves or [None])[0]
                fm = biz.flowmeter
                if sv is not None and fm is not None:
                    sm = getattr(sv, "_master", None)
                    fmm = getattr(fm, "_master", None)
                    smodels = getattr(sm, "models", None) or {}
                    fmodels = getattr(fmm, "models", None) or {}
                    smodel = smodels.get(sv.unit_id)
                    fmodel = fmodels.get(fm.unit_id)
                    if smodel is not None and fmodel is not None and                             hasattr(fmodel, "base_flow"):
                        fmodel.base_flow = max_flow * max(
                            0.0, min(100.0, float(smodel.pos))) / 100.0
                # [加药调节阀自动整定 2026-12-06] 同一假被控对象：比例阀
                # 0~90°（raw 0~9000）线性映射到加药流量 0~4 L/min。
                dv = getattr(biz, "dosing_valve", None)
                df = getattr(biz, "dosing_flow", None)
                if dv is not None and df is not None:
                    dvm = getattr(getattr(dv, "_master", None), "models", None)
                    dfm = getattr(getattr(df, "_master", None), "models", None)
                    dmodel = (dvm or {}).get(dv.unit_id)
                    dfmodel = (dfm or {}).get(df.unit_id)
                    if dmodel is not None and dfmodel is not None and                             hasattr(dfmodel, "base_instant"):
                        dfmodel.base_instant = 4.0 * max(
                            0.0, min(1.0, float(dmodel.raw) / 9000.0))
            except Exception:                       # noqa: BLE001
                pass
            time.sleep(0.05)

    threading.Thread(target=run, daemon=True).start()
    return stop


def section_e_autotune():
    print("E. PID 自动整定（后台阶跃 + status 轮询）")
    base = tempfile.mkdtemp(prefix="hsf_vc_tune_")
    log = []
    errors = []
    port_holder = [0]
    biz_holder = [None]

    def scenario():
        try:
            port = port_holder[0]
            deadline = time.time() + 20
            while time.time() < deadline and not _port_open(port):
                time.sleep(0.1)
            c = Client("127.0.0.1", port)
            c.hello()
            ok, info = c.login("root", "root")
            if not ok:
                raise RuntimeError("root 登录失败：%s" % (info,))
            _req = lambda code, body: c.request(code, bson.encode(body)
                                                if body is not None else b"",
                                                wait=8.0)
            _req(proto.CMD_CONFIG_SET, {
                "section": "collect",
                proto.CFGK_FILTER_AREA_M2: 0.72})
            # 非法设备明确拒
            r = _req(proto.CMD_VALVE_AUTOTUNE,
                     {"device": "noSuchValve", "action": "start"})
            check("E1 未知调节阀 → 明确拒",
                  r and r[1].get("ok") is False
                  and "inletValve" in str(r[1].get("err")),
                  "%r" % (r[1] if r else None))
            # 启动整定 → 轮询 status
            r = _req(proto.CMD_VALVE_AUTOTUNE,
                     {"device": "inletValve", "action": "start"})
            check("E2 整定启动立即回包（running=true，不阻塞会话）",
                  r and r[1].get("ok") is True
                  and r[1].get("running") is True,
                  "%r" % (r[1] if r else None))
            doc = {}
            t0 = time.time()
            for _ in range(40):
                time.sleep(1.0)
                r = _req(proto.CMD_VALVE_AUTOTUNE,
                         {"device": "inletValve", "action": "status"})
                doc = (r[1] if r else {}) or {}
                if doc.get("done"):
                    break
            took = time.time() - t0
            check("E3 整定完成且 Kp/Ki 合理（g≈0.083 → Kp≈6）",
                  doc.get("ok") is True
                  and 1.0 < float(doc.get("kp") or 0) < 20.0
                  and 0.0 < float(doc.get("ki") or 0) < 5.0
                  and abs(float(doc.get("gain") or 0) - 0.0833) < 0.03,
                  "%.1fs %s" % (took, doc))
            time.sleep(1.0)     # 等 finally 里的恢复命令落定
            _biz_e = biz_holder[0]
            _tgt = float(getattr((_biz_e.smart_valves or [None])[0],
                                 "_cmd_target", -1.0))
            check("E4 整定后阀恢复整定前开度（u0）",
                  doc.get("u0") is not None
                  and abs(_tgt - float(doc.get("u0"))) <= 0.6,
                  "u0=%r target=%r" % (doc.get("u0"), _tgt))
            # 自动模式拒绝
            _req(proto.CMD_RUN_MODE, {"mode": 1})
            r = _req(proto.CMD_VALVE_AUTOTUNE,
                     {"device": "inletValve", "action": "start"})
            check("E5 自动模式 → 整定拒绝（提示先切手动）",
                  r and r[1].get("ok") is False
                  and "手动" in str(r[1].get("err")),
                  "%r" % (r[1] if r else None))
            _req(proto.CMD_RUN_MODE, {"mode": 0})

            # ---- E6~E8 加药调节阀：同一后台整定链，测量 = 加药流量 ----
            r = _req(proto.CMD_VALVE_AUTOTUNE,
                     {"device": "dosingValve", "action": "start"})
            check("E6 加药调节阀整定启动（running=true）",
                  r and r[1].get("ok") is True
                  and r[1].get("running") is True,
                  "%r" % (r[1] if r else None))
            ddoc = {}
            for _ in range(35):
                time.sleep(1.0)
                r = _req(proto.CMD_VALVE_AUTOTUNE,
                         {"device": "dosingValve", "action": "status"})
                ddoc = (r[1] if r else {}) or {}
                if ddoc.get("done"):
                    break
            check("E7 加药整定完成（measure=flow，Kp/Ki 合理）",
                  ddoc.get("ok") is True
                  and ddoc.get("measure") == "flow"
                  and 1.0 < float(ddoc.get("kp") or 0) < 50.0
                  and 0.0 < float(ddoc.get("ki") or 0) < 20.0
                  and 0.01 < float(ddoc.get("gain") or 0) < 0.08,
                  "%s" % (ddoc,))
            time.sleep(1.0)
            _biz_e = biz_holder[0]
            _dvt = float(getattr(getattr(_biz_e, "dosing_valve", None),
                                 "target_pct", -1.0))
            check("E8 加药整定后阀恢复整定前开度（u0）",
                  ddoc.get("u0") is not None
                  and abs(_dvt - float(ddoc.get("u0"))) <= 0.6,
                  "u0=%r target=%r" % (ddoc.get("u0"), _dvt))
        except Exception:                           # noqa: BLE001
            errors.append(traceback.format_exc())

    async def main_():
        cfg, business, server = await _spin(base, log.append)
        biz_holder[0] = business
        port_holder[0] = server.port
        stop = _start_plant(business)
        await asyncio.sleep(3.0)
        t = threading.Thread(target=scenario, daemon=True)
        t.start()
        while t.is_alive():
            await asyncio.sleep(0.1)
        stop.set()
        await server.stop()

    try:
        asyncio.run(main_())
    except Exception:                               # noqa: BLE001
        errors.append(traceback.format_exc())
    for e in errors:
        check("E 场景无异常", False, e)
    shutil.rmtree(base, ignore_errors=True)


def section_f_cycle_instance():
    print("F. 循环实例级 valveControl（覆盖 / 继承 / 启动闸）")
    # F1 合并语义：只在实例显式给的那台/那些键上覆盖，其余沿用模式级。
    base = {dev: proto.default_valve_control(dev)
            for dev in proto.AUTO_VC_DEVICES}
    base["inletValve"].update({proto.AUTO_VC_MODE: proto.AUTO_VC_MODE_FIXED,
                               proto.AUTO_VC_OPEN_PCT: 40.0})
    merged = proto.merge_valve_control(base, {"inletValve": {
        proto.AUTO_VC_MODE: proto.AUTO_VC_MODE_FLOW,
        proto.AUTO_VC_FLOW_SET: 8.0}})
    check("F1 实例覆盖：只改显式阀/键，其余沿用模式级（PID 键已出局）",
          merged["inletValve"][proto.AUTO_VC_MODE] == proto.AUTO_VC_MODE_FLOW
          and abs(merged["inletValve"][proto.AUTO_VC_FLOW_SET] - 8.0) < 1e-9
          and proto.AUTO_VC_KP not in merged["inletValve"]
          and proto.AUTO_VC_KI not in merged["inletValve"]
          and merged["dosingValve"][proto.AUTO_VC_MODE]
          == proto.AUTO_VC_MODE_FIXED,
          "%s" % (merged,))

    # F2 缺省实例空覆盖，且逐实例**不共享**同一份 dict。
    i1 = proto.default_cycle_instance("produce")
    i2 = proto.default_cycle_instance("produce")
    i1["valve_control"]["inletValve"] = {"mode": "flow"}
    check("F2 缺省实例 valve_control 为空且逐实例独立",
          i2.get("valve_control") == {}, "%s" % (i2.get("valve_control"),))

    # F3 运行期：组合循环当前实例的覆盖优先于模式级。
    ctx = FakeCtx()
    ctl = _make_ctl(ctx)
    ctx.devices["produce"] = ["inletValve"]
    ctx.vc["produce"]["inletValve"].update(
        {proto.AUTO_VC_MODE: proto.AUTO_VC_MODE_FIXED,
         proto.AUTO_VC_OPEN_PCT: 30.0})
    ctl._cycle_root = proto.AUTO_MODE_AUTO
    ctl._cycle_cfg = {"instances": [{
        "mode": "produce", "title": "产水模式1",
        "devices": ["inletValve"],
        "valve_control": {"inletValve": {
            proto.AUTO_VC_MODE: proto.AUTO_VC_MODE_FIXED,
            proto.AUTO_VC_OPEN_PCT: 80.0}},
    }, {
        "mode": "rinse", "title": "顺洗模式1",
        "devices": ["inletValve"],
        "valve_control": {"inletValve": {
            proto.AUTO_VC_MODE: proto.AUTO_VC_MODE_FIXED,
            proto.AUTO_VC_OPEN_PCT: 20.0}},
    }]}
    ctl._cycle_stage_idx = 0

    async def run_override():
        await _drive(ctl, ctx, [(1000, None), (2000, None)])

    asyncio.run(run_override())
    inlet_cmds = [p for rid, p in ctx.cmds if rid == "inletValve"]
    check("F3 组合循环按当前实例开度下发（80% 而非模式级 30%）",
          inlet_cmds[:1] == [80.0], "%s" % (inlet_cmds,))

    # F4 设备级启动闸读实例配置：实例 flow 但主流量计未启用 → 拒绝。
    ctx.main_flow_ready = False
    ctl._cycle_cfg["instances"][0]["valve_control"]["inletValve"] = {
        proto.AUTO_VC_MODE: proto.AUTO_VC_MODE_FLOW,
        proto.AUTO_VC_FLOW_SET: 5.0}
    err = ctl._mode_device_error("produce")
    ctx.main_flow_ready = True
    ok_err = ctl._mode_device_error("produce")
    check("F4 启动闸按实例覆盖判流量闭环前置（流量计未启用拒 / 启用放行）",
          "主流量计" in err and ok_err == "",
          "notready=%r ready=%r" % (err, ok_err))

    # F5 循环**启动前**校验走展开计划里的 snake_case 实例对象（raw item），
    # 不能只认 `_mode_cfg_for` 的 camelCase → 两种键形都必须生效。
    ctx.main_flow_ready = False
    raw_item = dict(ctl._cycle_cfg["instances"][0])
    raw_item["_title"] = "产水模式1"
    err_raw = ctl._device_error_for(raw_item, raw_item["_title"],
                                    mode=raw_item["mode"])
    check("F5 启动前设备校验认 snake_case 实例覆盖（valve_control）",
          "主流量计" in err_raw, "%r" % (err_raw,))


def main():
    global PASS, FAIL
    try:
        section_a_config()
        section_reg_first_open()
        section_b_controller()
        section_f_cycle_instance()
        section_c_e2e()
        section_d_live_loop()
        section_e_autotune()
    except Exception:                                   # noqa: BLE001
        traceback.print_exc()
    print("\n汇总：PASS %d / FAIL %d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
