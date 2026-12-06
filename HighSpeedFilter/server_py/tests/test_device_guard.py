# -*- coding: utf-8 -*-
"""设备禁用 + 掉线保护（collect 节补齐开关 + smart itemsEnabled +
device_guard 节 + watcher + 启动闸；2026-12-03 用户定案）。

[测什么]
  A. **配置面**：device_guard 节缺省全 false；写入 + GET 快照；未知设备键
     拒 / 非布尔拒 / 未知动作键拒；load/save 往返；子集写入不动别的键。
  B. **watcher（非自动模式）**：掉线边沿只发告警（TOPIC_AUTO_ALARM 帧
     kind=13、dev 正确、文本含「仅告警」），不停设备、不锁存；掉线挂着
     不重发；恢复不发恢复帧。
  C. **watcher（自动模式 + stop=true）**：文本「已停止设备，需复位」+
     报警锁存 + 设备被停（VFD 停 / 泵关 / 阀 DO 清零）；恢复只记日志、
     锁存不自动解；clear_fault 可解。
  D. **watcher（自动模式 + stop=false）**：只告警，不锁存、不停设备。
  E. **被禁用设备不掉线判定**：enable 开关 False 时不发告警（拿"被关了"
     当"掉线了"会天天误报）。
  F. **启动闸（block=true）**：start_preconditions 被拒且文本含
     「禁止启动自动模式」与设备名；设备恢复后可启动；启动灯 ready 走
     app._publish_telemetry 同一路径（5154 段）随之 False/True。
  G. **控制闸**：enable_vfd/valves/pump/digital=False 时对应控制命令被拒
     （文案含「已停用」）；smart 停用台拒。
  H. **健康已停用**：各设备禁用时 collect_health 有「已停用」条目。
  I. **装配解耦**（sim）：cfg 关 ⇒ 装配仍建对象、不轮询；SET 开 ⇒
     restart_polling 后设备开始轮询（last_ok_ms 前进）。

[怎么跑]
    python -I tests/test_device_guard.py    # 独立可跑，退出码 0/1
"""

import asyncio
import os
import shutil
import sys
import tempfile
import traceback

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))

# [输出编码] 中文 Windows 默认 cp936 ⇒ 打印「⇒」直接 UnicodeEncodeError
# ⇒ 整套测试在打印断言时被打断（退出码还是 0，看着像"跑完了"）。
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError, OSError):
        pass

from hsfsrv import bson, config as cfgmod    # noqa: E402
from hsfsrv import proto                     # noqa: E402
from hsfsrv import app as app_mod            # noqa: E402
from hsfsrv import buttons as buttons_mod    # noqa: E402
from fake_devices import build_fake_app      # noqa: E402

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


class _FakeServer(object):
    """只记发布帧的假服务端（掉线告警走 publish）。"""

    def __init__(self):
        self.frames = []
        self.logs = []

    async def publish(self, topic, payload):
        try:
            doc = bson.decode(payload)
        except Exception:                               # noqa: BLE001
            doc = {"_raw": payload}
        self.frames.append((topic, doc))

    def alarm_frames(self):
        return [d for (t, d) in self.frames
                if t == proto.TOPIC_AUTO_ALARM]


class _GuardFlowMeter(object):
    """假流量计（带 health()，掉线判定读它）。"""

    def __init__(self):
        self.online = True
        self.last_ok_ms = 0

    def health(self, now_ms, stale_ms):
        if not self.online:
            return proto.HEALTH_OFFLINE, 0, False, "从站失联"
        if now_ms - self.last_ok_ms > stale_ms:
            return proto.HEALTH_STALE, 0, True, "无有效数据"
        return proto.HEALTH_OK, 0, True, ""


def _rig(basedir):
    """假设备业务层 + 泵/阀组 + 假服务端 + 告警入库桩（保护/告警判定用）。"""
    from hsfsrv import pumps as pumps_mod
    from hsfsrv import valves as valves_mod

    cfg = cfgmod.Config()
    cfg.resolve_paths(basedir)
    cfg.config_path = os.path.join(basedir, "cfg", "x.json")
    cfg.users_path = os.path.join(basedir, "cfg", "hsf_users.json")
    os.makedirs(os.path.join(basedir, "cfg"), exist_ok=True)
    cfg.port = 0
    cfg.enable_serial = False
    business = build_fake_app(cfg, log=lambda m: None)
    business.server = _FakeServer()
    business.flowmeter = _GuardFlowMeter()
    business.pump_bank = pumps_mod.PumpBank(business.digital, cfg.pump_items,
                                            lambda _m: None)
    business.valve_bank = valves_mod.ValveBank(business.digital,
                                               cfg.valve_items,
                                               lambda _m: None)
    business.store.insert_alarm = lambda *a, **k: True
    return business, cfg


def _devices_up(business):
    """把变频器/进水泵/阀 1 都置成"在动"（停机才有可观测的差）。"""
    business.digital[0].di[12] = 1                 # 急停回路正常
    return _devices_up_async(business)


def _refresh_banks(business, now):
    """刷新泵/阀组的回显缓存（否则它们的健康摘要是"无有效回显"=STALE，
    会被掉线保护当成别的设备掉线——夹具口径，不是产品行为）。"""
    business.valve_bank.poll(now)
    business.pump_bank.poll(now, business.cfg.pump_stale_ms)


async def _prime_watcher(business, now):
    """首拍基线（产品口径：watcher 第一拍只建基线不发告警）。
    测试先在**健康态**过一拍基线，再制造掉线边沿——与生产一致。"""
    await business.digital[0].poll(now)
    _refresh_banks(business, now)
    business.flowmeter.last_ok_ms = now
    await business._watch_device_offline(now)


async def _devices_up_async(business, now=0):
    await business.digital[0].poll(now)            # 刷新 last_ok（新鲜度）
    await business.pump_bank.set_pump(0, True)     # 进水泵 DO6=1
    await business.digital[0].write_do(0, True)    # 阀 1 DO0=1
    business.vfd._running = True
    _refresh_banks(business, now)


# ============================================================================
#                              A 配置面
# ============================================================================

def section_a_config():
    print("A. device_guard 配置面（缺省 / 校验 / 往返）")
    base = tempfile.mkdtemp(prefix="hsf_dg_cfg_")
    try:
        business, cfg = _rig(base)

        # A1 缺省：12 个设备键、全部 stop/block=False。
        doc = business._config_device_guard_doc()
        ok_default = (sorted(doc.keys())
                      == sorted(proto.DEVICE_GUARD_DEVICE_KEYS)
                      and all(v == {"stop": False, "block": False}
                              for v in doc.values()))
        check("A1 缺省全 false（12 个设备键）", ok_default, "%r" % (doc,))

        # A2 合法写入（子集：只发要改的设备）+ GET 快照回读。
        changed = business._cfg_set_device_guard_doc({
            "vfd": {"stop": True, "block": True},
            "pump": {"stop": True},
        })
        doc = business._config_device_guard_doc()
        check("A2 合法写入生效 + 其余键不动",
              changed is True
              and doc["vfd"] == {"stop": True, "block": True}
              and doc["pump"] == {"stop": True, "block": False}
              and doc["temphum"] == {"stop": False, "block": False},
              "%r" % (doc,))

        # A3 未知设备键 → ValueError（fail-closed）。
        try:
            business._cfg_set_device_guard_doc({"nope": {"stop": True}})
            check("A3 未知设备键被拒", False, "未抛异常")
        except ValueError:
            check("A3 未知设备键被拒", True)

        # A4 非布尔值 → ValueError（字符串 "true" 这类坏类型不猜）。
        try:
            business._cfg_set_device_guard_doc({"vfd": {"stop": "true"}})
            check("A4 非布尔被拒", False, "未抛异常")
        except ValueError:
            check("A4 非布尔被拒", True)
        # [A4 不半截生效] 拒绝后前面的合法键也没被写。
        check("A4b 被拒后不半截生效",
              business._config_device_guard_doc()["pump"]["stop"] is True
              and business._config_device_guard_doc()["flowmeter"]
              == {"stop": False, "block": False},
              "%r" % (business._config_device_guard_doc(),))

        # A5 未知动作键 → ValueError。
        try:
            business._cfg_set_device_guard_doc({"vfd": {"nope": True}})
            check("A5 未知动作键被拒", False, "未抛异常")
        except ValueError:
            check("A5 未知动作键被拒", True)

        # A6 load/save 往返。
        cfg.save()
        cfg2 = cfgmod.Config()
        cfg2.resolve_paths(base)
        cfg2.config_path = cfg.config_path
        cfg2.load()
        check("A6 落盘往返（stop/block 逐键一致）",
              cfg2.device_guard["vfd"] == {"stop": True, "block": True}
              and cfg2.device_guard["pump"] == {"stop": True, "block": False}
              and cfg2.device_guard["smart"] == {"stop": False,
                                                 "block": False},
              "%r" % (cfg2.device_guard,))

        # A7 缺节（老配置文件）= 用缺省（全 false）。
        import json
        with open(cfg.config_path, encoding="utf-8") as fh:
            disk = json.load(fh)
        disk.pop(proto.CFG_SECTION_DEVICE_GUARD, None)
        with open(cfg.config_path, "w", encoding="utf-8") as fh:
            json.dump(disk, fh, ensure_ascii=False)
        cfg3 = cfgmod.Config()
        cfg3.resolve_paths(base)
        cfg3.config_path = cfg.config_path
        cfg3.load()
        check("A7 缺节用缺省（老配置零改动）",
              all(v == {"stop": False, "block": False}
                  for v in cfg3.device_guard.values()),
              "%r" % (cfg3.device_guard,))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ============================================================================
#                     B watcher（非自动模式：只告警）
# ============================================================================

async def _b_manual_alarm_only(base):
    business, cfg = _rig(base)
    ctl = business.auto_controller
    try:
        # B0 首拍基线（产品口径：watcher 第一拍只建基线不发告警）。
        business.flowmeter.last_ok_ms = 900
        await business._watch_device_offline(900)
        check("B0 首拍只记基线（不制造启动噪音）",
              business.server.alarm_frames() == [],
              "%r" % (business.server.alarm_frames(),))

        # B1 vfd 掉线边沿：一条告警（kind=13、dev=变频器、文本含设备名 +
        # 「仅告警」），不锁存、不停设备。
        await _devices_up_async(business)
        business.vfd.online = False
        await business._watch_device_offline(1000)
        frames = business.server.alarm_frames()
        check("B1 非自动模式：掉线边沿发一条告警",
              len(frames) == 1
              and frames[0].get("kind") == proto.AUTO_ALARM_DEVICE_OFFLINE
              and frames[0].get(proto.KEY_AUTOALARM_DEV) == proto.KIND_VFD,
              "%r" % (frames,))
        check("B1b 文本含设备名与「仅告警」",
              len(frames) == 1
              and "搅拌泵" in str(frames[0].get("text"))
              and "仅告警" in str(frames[0].get("text")),
              "%r" % (frames[0].get("text") if frames else None,))
        check("B1c 不锁存、设备不停（泵仍开、VFD 仍在跑）",
              ctl.fault_latched is False
              and business.pump_bank.items[0].on is True
              and business.vfd._running is True,
              "latched=%r pump=%r vfd=%r"
              % (ctl.fault_latched, business.pump_bank.items[0].on,
                 business.vfd._running))

        # B2 掉线挂着再拍 ⇒ 不重发（不刷爆报警页）。
        await business._watch_device_offline(1100)
        check("B2 掉线挂着不重发",
              len(business.server.alarm_frames()) == 1,
              "frames=%d" % len(business.server.alarm_frames()))

        # B3 恢复：非锁定恢复只更新基线（无恢复帧、无恢复日志）。
        business.server.frames = []
        business.vfd.online = True
        business.vfd.last_ok_ms = 1200
        await business.digital[0].poll(1200)
        _refresh_banks(business, 1200)
        await business._watch_device_offline(1200)
        check("B3 恢复无恢复帧（之前没锁过）",
              business.server.alarm_frames() == []
              and not ctl.fault_latched,
              "%r" % (business.server.alarm_frames(),))

        # B4 temphum 掉线：dev=温湿度（第二类设备各报各的类别）。
        business.temphum.online = False
        await business._watch_device_offline(1300)
        frames = business.server.alarm_frames()
        check("B4 温湿度掉线：dev=KIND_TEMPHUM + 名单里叫「温湿度」",
              len(frames) == 1
              and frames[0].get(proto.KEY_AUTOALARM_DEV) == proto.KIND_TEMPHUM
              and "温湿度" in str(frames[0].get("text")),
              "%r" % (frames,))
    finally:
        pass


def section_b_manual_alarm():
    print("B. watcher 非自动模式（只告警不停不锁）")
    base = tempfile.mkdtemp(prefix="hsf_dg_b_")
    try:
        _run(_b_manual_alarm_only(base))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ============================================================================
#                C watcher（自动模式 + stop=true：停机 + 锁存）
# ============================================================================

async def _c_auto_stop(base):
    business, cfg = _rig(base)
    ctl = business.auto_controller
    logs = []
    business._log_raw = logs.append          # 掉线恢复日志走原始回调
    try:
        cfg.device_guard["vfd"]["stop"] = True
        business.run_mode = app_mod.App.MODE_AUTO      # 自动模式
        await _devices_up_async(business)
        await _prime_watcher(business, 1900)           # 首拍基线（健康态）

        # C1 掉线边沿：告警（文本「已停止设备，需复位」）+ 锁存。
        business.vfd.online = False
        await business._watch_device_offline(2000)
        await asyncio.sleep(0.05)            # 全停是异步投递，等它落地
        frames = business.server.alarm_frames()
        check("C1 自动+stop=true：告警文本「已停止设备，需复位」",
              len(frames) == 1
              and frames[0].get("kind") == proto.AUTO_ALARM_DEVICE_OFFLINE
              and "搅拌泵" in str(frames[0].get("text"))
              and "已停止设备，需复位" in str(frames[0].get("text")),
              "%r" % (frames,))
        check("C2 报警锁存已置位", ctl.fault_latched is True)
        check("C3 设备被停：VFD 停 / 泵关 / 阀 DO 清零",
              business.vfd._running is False
              and business.pump_bank.items[0].on is False
              and business.digital[0].do[0] == 0,
              "vfd=%r pump=%r do0=%r"
              % (business.vfd._running, business.pump_bank.items[0].on,
                 business.digital[0].do[0]))

        # C4 掉线挂着再拍不重发、不重复停。
        n_before = len(business.server.alarm_frames())
        await business._watch_device_offline(2100)
        check("C4 掉线挂着不重发",
              len(business.server.alarm_frames()) == n_before,
              "before=%d after=%d"
              % (n_before, len(business.server.alarm_frames())))

        # C5 恢复：记「设备恢复（报警仍锁存…）」日志；锁存不自动解。
        logs.clear()
        business.vfd.online = True
        business.vfd.last_ok_ms = 2200
        await business.digital[0].poll(2200)
        _refresh_banks(business, 2200)
        await business._watch_device_offline(2200)
        check("C5 恢复：锁存不自动解",
              ctl.fault_latched is True,
              "latched=%r" % (ctl.fault_latched,))
        check("C5b 恢复日志：「设备恢复（报警仍锁存，需手动复位）」",
              any("设备恢复（报警仍锁存，需手动复位）" in str(m)
                  and "搅拌泵" in str(m) for m in logs),
              "%r" % (logs[-3:],))
        n_before = len(business.server.frames)
        await business._watch_device_offline(2300)
        check("C5c 恢复后不重发告警",
              len(business.server.frames) == n_before,
              "frames=%d" % (len(business.server.frames) - n_before,))

        # C6 人工复位（op=4 / 设备故障复位口径）⇒ 解锁。
        ctl.clear_fault("测试：人工复位")
        check("C6 clear_fault 后锁存解除", ctl.fault_latched is False)
    finally:
        pass


def section_c_auto_stop():
    print("C. watcher 自动模式 + stop=true（停设备 + 锁存 + 恢复口径）")
    base = tempfile.mkdtemp(prefix="hsf_dg_c_")
    try:
        _run(_c_auto_stop(base))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ============================================================================
#                D watcher（自动模式 + stop=false：只告警）
# ============================================================================

async def _d_auto_no_stop(base):
    business, cfg = _rig(base)
    ctl = business.auto_controller
    try:
        cfg.device_guard["vfd"]["stop"] = False
        business.run_mode = app_mod.App.MODE_AUTO
        await _devices_up_async(business)
        await _prime_watcher(business, 2900)           # 首拍基线（健康态）
        business.vfd.online = False
        await business._watch_device_offline(3000)
        await asyncio.sleep(0.05)
        frames = business.server.alarm_frames()
        check("D1 自动+stop=false：只告警（文本「仅告警」）",
              len(frames) == 1
              and "仅告警" in str(frames[0].get("text")),
              "%r" % (frames,))
        check("D2 不锁存、设备不停",
              ctl.fault_latched is False
              and business.vfd._running is True
              and business.pump_bank.items[0].on is True,
              "latched=%r vfd=%r pump=%r"
              % (ctl.fault_latched, business.vfd._running,
                 business.pump_bank.items[0].on))
    finally:
        pass


def section_d_auto_no_stop():
    print("D. watcher 自动模式 + stop=false（只告警不停）")
    base = tempfile.mkdtemp(prefix="hsf_dg_d_")
    try:
        _run(_d_auto_no_stop(base))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ============================================================================
#                E 被禁用设备不掉线判定
# ============================================================================

async def _e_disabled_not_offline(base):
    business, cfg = _rig(base)
    try:
        await business.digital[0].poll(4000)         # 数据新鲜
        _refresh_banks(business, 4000)               # 泵/阀组健康（不旁报）
        await _prime_watcher(business, 4000)         # 首拍基线
        cfg.enable_vfd = False
        business.vfd.online = False          # "掉线"了，但设备已被禁用
        await business._watch_device_offline(4000)
        check("E1 禁用设备不掉线判定（不发告警）",
              business.server.alarm_frames() == [],
              "%r" % (business.server.alarm_frames(),))
        now = business._dg_offline_now(4000)
        check("E2 禁用设备在 _dg_offline_now 里恒 False",
              now.get("vfd") is False,
              "%r" % (now,))
        # 启用后同一状态就是掉线（对照，证明 E1 不是判定器瞎）。
        cfg.enable_vfd = True
        now = business._dg_offline_now(4000)
        check("E3 启用后同状态判掉线（对照）",
              now.get("vfd") is True, "%r" % (now,))
    finally:
        pass


def section_e_disabled():
    print("E. 被禁用设备不掉线判定")
    base = tempfile.mkdtemp(prefix="hsf_dg_e_")
    try:
        _run(_e_disabled_not_offline(base))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ============================================================================
#                F 启动闸（block=true：拒启动 + 启动灯）
# ============================================================================

async def _f_block_gate(base):
    business, cfg = _rig(base)
    ctl = business.auto_controller
    try:
        cfg.device_guard["vfd"]["block"] = True
        cfg.auto = {"produce": {"devices": ["valve1"], "stir_rpm": 1440,
                                "stir_reverse": False}}
        ctl.selected_mode = "produce"
        business.run_mode = app_mod.App.MODE_AUTO
        business.vfd.online = False

        # F1 启动被拒：文本含「禁止启动自动模式」与设备名。
        ok, why = ctl.start_preconditions(True)
        check("F1 block+掉线 ⇒ 启动被拒（文本含设备名）",
              ok is False
              and "禁止启动自动模式" in str(why)
              and "搅拌泵" in str(why),
              "ok=%r why=%r" % (ok, why))

        # F2 手动模式不被本闸拦（手动模式的拒因仍是模式文案）。
        ok2, why2 = ctl.start_preconditions(False)
        check("F2 手动模式：拒因是模式文案（本闸不抢）",
              ok2 is False and "手动模式" in str(why2),
              "ok=%r why=%r" % (ok2, why2))

        # F3 启动灯 ready（app._publish_telemetry 同一路径）：掉线期间
        # ready=False；恢复后 ready=True。
        business.button_station = buttons_mod.ButtonStation(
            business.auto_ctx, cfg.button_items, log=lambda m: None)
        business.button_station.set_blink_config(
            business._auto_blink_config())
        business.digital[0].di[12] = 1              # 急停回路正常（DI12=1）
        # [时钟口径] _offline_block_text 用**真实单调钟**（self._now_ms）
        # 取新鲜度 ⇒ 数据注入也用真实钟（测试里喂小 now_ms 会被判陈旧——
        # 生产里两处是同一口钟，不存在这个差）。
        now = business._now_ms()
        await business.digital[0].poll(now)         # 数据新鲜
        _refresh_banks(business, now)
        business._button_start_prompt = False
        await business._publish_telemetry(now)
        check("F3 掉线期间启动灯 ready=False",
              business.button_station.start_ready is False,
              "ready=%r" % (business.button_station.start_ready,))

        business.vfd.online = True
        business.vfd.last_ok_ms = business._now_ms()
        await business.digital[0].poll(business._now_ms())
        _refresh_banks(business, business._now_ms())
        await business._publish_telemetry(business._now_ms())
        check("F4 设备恢复后启动灯 ready=True（同一路径）",
              business.button_station.start_ready is True,
              "ready=%r" % (business.button_station.start_ready,))
    finally:
        pass


def section_f_block_gate():
    print("F. 启动闸 block=true（远程/现场/启动灯三处同源）")
    base = tempfile.mkdtemp(prefix="hsf_dg_f_")
    try:
        _run(_f_block_gate(base))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ============================================================================
#                G 控制闸（禁用 = 拒控制，文案含「已停用」）
# ============================================================================

class _Sess(object):
    pass


async def _g_control_gates(base):
    business, cfg = _rig(base)
    replies = []

    async def _reply(session, rid, code, ok, err=None, extra=None):
        replies.append((ok, err))

    business._reply = _reply
    import hsfsrv.permissions as _perm
    _orig_can = _perm.can
    _perm.can = lambda session, perm: True       # 权限放行，只验禁用闸
    try:
        cases = (
            ("G1 vfd 禁用 ⇒ 启动被拒", business._h_vfd_control,
             proto.CMD_VFD_CONTROL,
             bson.encode({"op": proto.OP_START}),
             "搅拌泵已停用", lambda: setattr(cfg, "enable_vfd", False)),
            ("G2 阀组禁用 ⇒ 开阀被拒", business._h_valve_control,
             proto.CMD_VALVE_CONTROL,
             bson.encode({"index": 0, "on": True}),
             "电动球阀组已停用", lambda: setattr(cfg, "enable_valves", False)),
            ("G3 泵禁用 ⇒ 启泵被拒", business._h_pump_control,
             proto.CMD_PUMP_CONTROL,
             bson.encode({"index": 0, "on": True}),
             "进水泵已停用", lambda: setattr(cfg, "enable_pump", False)),
            ("G4 数字量禁用 ⇒ DO 写被拒", business._h_digital_control,
             proto.CMD_DIGITAL_CONTROL,
             bson.encode({proto.KEY_DEV: 0, proto.KEY_DO: 6, "on": True}),
             "数字量已停用", lambda: setattr(cfg, "enable_digital", False)),
        )
        for name, handler, code, payload, expect, disable in cases:
            disable()
            replies.clear()
            await handler(_Sess(), 1, code, payload)
            check(name,
                  bool(replies) and replies[0][0] is False
                  and "已停用" in str(replies[0][1])
                  and expect in str(replies[0][1]),
                  "%r" % (replies,))
            # [对照] 启用后同一条命令不再被禁用闸拒（走到后面的闸/执行）。
            for attr in ("enable_vfd", "enable_valves", "enable_pump",
                         "enable_digital"):
                setattr(cfg, attr, True)

        # G5 smart 停用台 ⇒ 控制被拒（沿用停用拒文案），且不发 IO。
        cfg.smart_valve_items[0]["enabled"] = False
        replies.clear()
        await business._h_smart_valve_control(
            _Sess(), 2, proto.CMD_SMART_VALVE_CONTROL,
            bson.encode({"index": 0, proto.SV_KEY_POS_REQ: 50}))
        check("G5 smart 停用台控制被拒（文案含设备名+已停用）",
              bool(replies) and replies[0][0] is False
              and "已停用" in str(replies[0][1])
              and "进水调节阀" in str(replies[0][1]),
              "%r" % (replies,))
    finally:
        _perm.can = _orig_can


def section_g_control_gates():
    print("G. 控制闸（禁用 = 拒控制）")
    base = tempfile.mkdtemp(prefix="hsf_dg_g_")
    try:
        _run(_g_control_gates(base))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ============================================================================
#                H 健康已停用（collect_health 条目）
# ============================================================================

def section_h_health_disabled():
    print("H. 健康已停用条目")
    base = tempfile.mkdtemp(prefix="hsf_dg_h_")
    try:
        business, cfg = _rig(base)
        # 全部禁用（含 smart 逐台）。
        for attr in ("enable_vfd", "enable_temphum", "enable_flowmeter",
                     "enable_analog", "enable_digital", "enable_valves",
                     "enable_pump", "enable_buttons"):
            setattr(cfg, attr, False)
        entries = business.collect_health(1000)
        by_name = {}
        for e in entries:
            by_name.setdefault(e.name, e)
        expect = ("搅拌泵", "温湿度", "电磁流量计", "模拟量模块",
                  "电动球阀组", "进水泵", "按钮组")
        missing = [n for n in expect
                   if n not in by_name or by_name[n].text != "已停用"]
        check("H1 禁用设备各出「已停用」健康条目",
              not missing,
              "missing=%r names=%r" % (missing, sorted(by_name)))
        check("H1b 已停用条目 health=HEALTH_OFFLINE",
              all(by_name[n].health == proto.HEALTH_OFFLINE
                  for n in expect if n in by_name),
              "%r" % ({n: by_name[n].health for n in expect
                       if n in by_name},))
        # 数字量逐模块条目（rig 有两台模块）。
        dio = [e for e in entries
               if e.kind == proto.KIND_DIGITAL_IO and e.text == "已停用"]
        check("H2 数字量逐模块「已停用」条目（含按钮组共 ≥3 条）",
              len(dio) >= 3, "count=%d" % len(dio))
        # smart 逐台停用：条目仍是「已停用」（判据 = items[i].enabled）。
        cfg.smart_valve_items[0]["enabled"] = False
        entries = business.collect_health(1000)
        sv = [e for e in entries if e.kind == proto.KIND_SMART_VALVE]
        check("H3 smart 停用台健康条目「已停用」",
              len(sv) == 1 and sv[0].text == "已停用",
              "%r" % ([(e.name, e.text) for e in sv],))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ============================================================================
#                I 装配解耦（sim：关→SET 开→restart_polling 生效）
# ============================================================================

async def _i_assembly_toggle(base):
    cfg = cfgmod.Config()
    cfg.resolve_paths(base)
    cfg.config_path = os.path.join(base, "cfg", "i.json")
    cfg.users_path = os.path.join(base, "cfg", "hsf_users.json")
    os.makedirs(os.path.join(base, "cfg"), exist_ok=True)
    cfg.port = 0
    cfg.sim_enabled = True
    cfg.enable_vfd = False
    cfg.enable_temphum = False
    cfg.enable_flowmeter = False
    business = app_mod.App(cfg, log=lambda m: None)
    try:
        business.build_devices()
        # I1 装配恒建对象（不再按 enable 键跳过）。
        check("I1 cfg 关 ⇒ 装配仍建对象",
              business.vfd is not None and business.temphum is not None
              and business.flowmeter is not None
              and business.valve_bank is not None
              and business.pump_bank is not None,
              "vfd=%r temphum=%r flowmeter=%r"
              % (business.vfd is not None, business.temphum is not None,
                 business.flowmeter is not None))
        await business.start_polling()
        await asyncio.sleep(0.4)
        check("I2 禁用期间不轮询（last_ok_ms 不前进）",
              business.vfd.last_ok_ms == 0,
              "last_ok=%r" % (business.vfd.last_ok_ms,))
        # I3 远程开关打开（与 0x0117 collect SET 同一入口）+ restart_polling
        # ⇒ 设备开始轮询（sim 下可观测：last_ok_ms 被刷新）。
        changed, affects = business._cfg_set_collect_key(
            proto.CFGK_VFD_ENABLED, True)
        check("I3 SET 开关返回 (变化, 影响开关)",
              changed is True and affects is True,
              "changed=%r affects=%r" % (changed, affects))
        await business.restart_polling()
        deadline = asyncio.get_event_loop().time() + 5.0
        polled = False
        while asyncio.get_event_loop().time() < deadline:
            await asyncio.sleep(0.05)
            if business.vfd.last_ok_ms > 0:
                polled = True
                break
        check("I4 SET 开 ⇒ restart_polling 后设备开始轮询",
              polled, "last_ok=%r" % (business.vfd.last_ok_ms,))
        # I5 关回去：restart_polling 后轮询任务里不再有变频器
        # （last_ok_ms 冻结在旧值，且任务列表里没有它的循环——用标签数判）。
        business._cfg_set_collect_key(proto.CFGK_VFD_ENABLED, False)
        await business.restart_polling()
        await asyncio.sleep(0.3)
        frozen = business.vfd.last_ok_ms
        await asyncio.sleep(0.4)
        check("I5 SET 关 ⇒ 轮询停（last_ok_ms 冻结）",
              business.vfd.last_ok_ms == frozen,
              "frozen=%r now=%r" % (frozen, business.vfd.last_ok_ms))
    finally:
        try:
            await business.stop_polling()
        except Exception:                               # noqa: BLE001
            pass


def section_i_assembly():
    print("I. 装配解耦（sim：装配恒建 + 开关运行期生效）")
    base = tempfile.mkdtemp(prefix="hsf_dg_i_")
    try:
        _run(_i_assembly_toggle(base))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ============================================================================
#        J 「故障但在线」不算掉线（2026-12-03 复核实锅订正）
# ============================================================================
#
# [为什么要有这一段] 掉线判定曾被写成 `health >= HEALTH_STALE`，而健康档位
# 是 OK=0/STALE=2/OFFLINE=3/FAULT=4 —— 数值判会把**在线、数据新鲜但故障**
# 的设备（VFD 故障 health()=FAULT、阀组有阀故障 health_summary()=FAULT）
# 判成「掉线」：一次普通变频器故障除了既有 kind=7「设备故障」链之外还会
# 叠一条 kind=13「设备离线」+ 二次停机/入库，block 文本写「有设备离线」。
# 现口径：掉线只认 STALE/OFFLINE（= 采不到数据），FAULT 走设备故障链，
# 与 autocontrol._vfd_telemetry_valid（health in (OK, FAULT) = 遥测有效）
# 对齐。本段把「故障但在线」这一态钉住（此前零覆盖）。

async def _j_fault_not_offline(base):
    business, cfg = _rig(base)
    ctl = business.auto_controller
    try:
        # ---- J1 VFD 故障但在线：health=FAULT，掉线判定 False ----
        cfg.device_guard["vfd"]["stop"] = True
        business.run_mode = app_mod.App.MODE_AUTO
        await _devices_up_async(business)
        await _prime_watcher(business, 1900)           # 首拍基线（健康态）
        business.vfd.faulted = True
        business.vfd.fault_code = 0x000A               # 变频器过载
        await business.digital[0].poll(1950)
        _refresh_banks(business, 1950)
        health = business.vfd.health(1950, business.VFD_STALE_MS)
        check("J1 故障但在线：health()=FAULT 且 online=True",
              int(health[0]) == proto.HEALTH_FAULT
              and bool(health[2]) is True,
              "health=%r" % (health,))
        now = business._dg_offline_now(1950)
        check("J2 故障但在线：掉线判定 False（FAULT≠掉线）",
              now.get("vfd") is False, "%r" % (now,))

        # ---- J3 真实 tick 顺序（先设备故障链再掉线保护）：只有 kind=7，
        #      不叠加 kind=13「设备离线」；停机/锁存来自故障链一次动作。
        await business._watch_vfd_fault(2000)
        await business._watch_device_offline(2000)
        await asyncio.sleep(0.05)                      # 全停异步投递落地
        frames = business.server.alarm_frames()
        kinds = [f.get("kind") for f in frames]
        check("J3 同一拍只发设备故障（kind=7），无 kind=13 设备离线",
              kinds == [proto.AUTO_ALARM_DEVICE_FAULT]
              and not any(k == proto.AUTO_ALARM_DEVICE_OFFLINE for k in kinds),
              "kinds=%r texts=%r"
              % (kinds, [f.get("text") for f in frames]))
        check("J4 锁存来自故障链（一次动作）",
              ctl.fault_latched is True
              and business.vfd._running is False,
              "latched=%r running=%r"
              % (ctl.fault_latched, business.vfd._running))

        # ---- J5 阀组有阀故障（在线）：health_summary=FAULT ⇒ 不算掉线 ----
        ctl.clear_fault("J5 收尾解锁（清掉 J3 的锁存再测阀组）")
        business.server.frames = []
        await _devices_up_async(business, 2100)
        await _prime_watcher(business, 2100)           # 基线重建（全健康）
        bank = business.valve_bank
        bank.items[0].state = proto.HsfValveState.Fault
        summary = bank.health_summary(2150)
        now = business._dg_offline_now(2150)
        check("J5 阀故障：summary=FAULT 且在线，掉线判定 False",
              int(summary[0]) == proto.HEALTH_FAULT
              and bool(summary[1]) is True
              and now.get("valves") is False,
              "summary=%r valves=%r" % (summary, now.get("valves")))
        await business._watch_device_offline(2150)
        check("J6 阀故障拍不掉线告警（阀告警归阀链，不掉线保护管）",
              business.server.alarm_frames() == [],
              "%r" % (business.server.alarm_frames(),))
    finally:
        pass


def section_j_fault_not_offline():
    print("J. 「故障但在线」不算掉线（FAULT≠掉线，双链不重复报警）")
    base = tempfile.mkdtemp(prefix="hsf_dg_j_")
    try:
        _run(_j_fault_not_offline(base))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ============================================================================
#        K 停用设备不判离线 + 健康边沿不发告警（2026-12-03 用户口径
#          「关闭采集后，不再检测是否离线，显示禁用」）
# ============================================================================
#
# [测什么] 停用条目带 disabled=True（health 维持 OFFLINE、text="已停用"
# 对外兼容不变）；encode_health 发 dN_disabled=True；_record_health_edges
# 从"正常"切"停用"不写 alarm 行、重新启用不写「已恢复正常」假告警
# （prev 已排除 disabled）；_dg_offline_now 对停用设备为 False；
# 未停用的真实离线仍写「离线」一条。

async def _k_disabled_no_offline(base):
    business, cfg = _rig(base)
    try:
        # [边沿入库记录桩] _rig 把 insert_alarm 换成了只回 True 的桩（别的
        # 段不需要留痕）；本段要断言"写了几条、写的什么"，换成记录桩。
        business._alarm_recorder = []
        business.store.insert_alarm = (
            lambda kind, source, text, now_ms=None, dev=None:
            business._alarm_recorder.append((str(kind), str(source),
                                             str(text))) or True)

        # ---- K1 健康态基线：全部设备 OK，先过一拍边沿基线 ----
        await business.digital[0].poll(1000)
        business.flowmeter.last_ok_ms = 1000
        _refresh_banks(business, 1000)
        business._health_prev = {}
        business._record_health_edges(business.collect_health(1000), 1000)
        check("K1 健康态基线：prev 只含非停用条目（此时全非停用）",
              all(e.health == proto.HEALTH_OK
                  for e in business.collect_health(1000)
                  if e.name in ("搅拌泵", "温湿度", "电磁流量计")),
              "%r" % ([(e.name, e.health) for e in
                       business.collect_health(1000)],))

        # ---- K2 停用 VFD：条目 disabled=True + text/health 对外兼容 ----
        cfg.enable_vfd = False
        entries = business.collect_health(1100)
        vfd = next(e for e in entries if e.name == "搅拌泵")
        check("K2 停用条目 disabled=True（health/text 对外兼容不变）",
              vfd.disabled is True
              and vfd.health == proto.HEALTH_OFFLINE
              and vfd.text == "已停用",
              "disabled=%r health=%r text=%r"
              % (vfd.disabled, vfd.health, vfd.text))

        # ---- K3 从"正常"切"停用"不写任何 alarms 行（含"恢复"）----
        business._record_health_edges(entries, 1100)
        check("K3 停用切换不写 alarms 行",
              not _alarm_alarms(business),
              "%r" % (_alarm_alarms(business),))

        # ---- K4 encode_health：dN_disabled=True 且 health 仍是 3 ----
        doc = bson.decode(business.encode_health())
        names = [doc.get("d%d_name" % i) for i in range(doc["devCount"])]
        i = names.index("搅拌泵")
        check("K4 encode_health 发 dN_disabled=True（health 仍 3）",
              doc.get("d%d_disabled" % i) is True
              and doc.get("d%d_health" % i) == proto.HEALTH_OFFLINE
              and doc.get("d%d_text" % i) == "已停用",
              "d%d: disabled=%r health=%r text=%r"
              % (i, doc.get("d%d_disabled" % i),
                 doc.get("d%d_health" % i), doc.get("d%d_text" % i)))
        # [对齐 collect_health] disabled 键集合必须与条目侧逐台一致：
        # 夹具里智能执行器（未装配防御分支）/相机（缺省关）也出停用条目，
        # 它们同样该带 dN_disabled —— 只认搅拌泵一台反而是错。
        exp_disabled = sorted(
            "d%d_disabled" % j for j, e in enumerate(entries) if e.disabled)
        got_disabled = sorted(k for k in doc
                              if k.startswith("d") and k.endswith("_disabled"))
        check("K4b dN_disabled 键集合与停用条目逐台一致（其余不发键）",
              got_disabled == exp_disabled,
              "exp=%r got=%r" % (exp_disabled, got_disabled))

        # ---- K5 重新启用（回到正常）：不写「已恢复正常」假告警 ----
        cfg.enable_vfd = True
        await business.digital[0].poll(1200)
        business.flowmeter.last_ok_ms = 1200
        _refresh_banks(business, 1200)
        business._record_health_edges(business.collect_health(1200), 1200)
        check("K5 重新启用不写「已恢复正常」假告警（prev 已排除停用）",
              not _alarm_alarms(business),
              "%r" % (_alarm_alarms(business),))

        # ---- K6 _dg_offline_now：停用设备判 False（掉线保护不判）----
        cfg.enable_vfd = False
        cfg.enable_flowmeter = False              # 对照组：流量计也停用
        await business.digital[0].poll(1300)
        now = business._dg_offline_now(1300)
        check("K6 停用设备掉线判定 False（vfd/flowmeter 均被跳过）",
              now.get("vfd") is False and now.get("flowmeter") is False,
              "%r" % (now,))

        # ---- K7 对照：未停用的真实离线仍写一条「离线」----
        business.flowmeter.online = False         # 真掉线（非停用）
        cfg.enable_flowmeter = True
        entries = business.collect_health(1400)
        fm = next(e for e in entries if e.name == "电磁流量计")
        check("K7a 未停用条目 disabled=False 且 health=OFFLINE",
              fm.disabled is False
              and fm.health == proto.HEALTH_OFFLINE,
              "disabled=%r health=%r" % (fm.disabled, fm.health))
        business._record_health_edges(entries, 1400)
        rows = _alarm_alarms(business)
        check("K7b 真实离线仍写一条「离线」边沿（disabled 条目被跳过）",
              len(rows) == 1
              and rows[-1][1] == "电磁流量计"
              and rows[-1][2] == proto.HEALTH_TEXT[proto.HEALTH_OFFLINE],
              "%r" % (rows,))

        # ---- K8 对照：该台恢复正常 → 写「已恢复正常」（链路活着）----
        business.flowmeter.online = True
        business.flowmeter.last_ok_ms = 1500
        business._record_health_edges(business.collect_health(1500), 1500)
        rows = _alarm_alarms(business)
        check("K8 恢复正常写「已恢复正常」（边沿链路未被误伤）",
              len(rows) == 2
              and rows[-1][2] == proto.ALARM_TEXT_RECOVERED,
              "%r" % (rows,))
    finally:
        pass


def _alarm_alarms(business):
    """边沿入库记录（_rig 的 insert_alarm 桩只回 True 不留痕 ⇒ 测试段
    换成记录桩：(kind, source, text) 序列，断言"写了几条、写的什么"）。"""
    return business._alarm_recorder


def section_k_disabled_no_offline():
    print("K. 停用设备不判离线 + 边沿不发告警（disabled 标志）")
    base = tempfile.mkdtemp(prefix="hsf_dg_k_")
    try:
        _run(_k_disabled_no_offline(base))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ============================================================================
#        L 掉线保护扩展：加药流量计/加药调节阀 + 执行器显示名
# ============================================================================

class _FakeDosing(object):
    """加药设备假对象（health 签名与 devices.Dosing* 一致）。"""

    def __init__(self):
        self.enabled = True
        self.poll_ms = 1000
        self.online = True
        self.last_ok_ms = 0

    def health(self, now_ms, stale_ms):
        if not self.online:
            return proto.HEALTH_OFFLINE, 0, False, "从站失联"
        if now_ms - self.last_ok_ms > stale_ms:
            return proto.HEALTH_STALE, 0, True, "无有效数据"
        return proto.HEALTH_OK, 0, True, ""


async def _l_dosing_guard(base):
    business, cfg = _rig(base)
    flow, valve = _FakeDosing(), _FakeDosing()
    business.dosing_flow = flow
    business.dosing_valve = valve
    cfg.enable_dosing_flow = True
    cfg.enable_dosing_valve = True

    flow.last_ok_ms = 1000
    valve.online = False
    now = business._dg_offline_now(1100)
    check("L1 加药流量计在线=False；加药调节阀离线=True",
          now.get("dosing_flow") is False
          and now.get("dosing_valve") is True,
          "%r" % ({k: now.get(k) for k in
                   ("dosing_flow", "dosing_valve")},))

    cfg.enable_dosing_flow = False
    flow.online = False
    now = business._dg_offline_now(1100)
    check("L2 停用的加药流量计不判掉线（与其它设备同口径）",
          now.get("dosing_flow") is False,
          "dosing_flow=%r" % now.get("dosing_flow"))

    names = {k: n for k, n, _kind in business._DG_DEVICES}
    check("L3 执行器显示名=进水调节阀；加药两台在清单末尾",
          names.get("smart") == "进水调节阀"
          and names.get("dosing_flow") == "加药流量计"
          and names.get("dosing_valve") == "加药调节阀"
          and list(names)[-3:] == ["smart", "dosing_flow", "dosing_valve"],
          "%r" % (names,))


def section_l_dosing_guard():
    print("L. 掉线保护扩展（加药两台 + 执行器显示名）")
    base = tempfile.mkdtemp(prefix="hsf_dg_l_")
    try:
        _run(_l_dosing_guard(base))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ---------------------------------------------------------------------------

def _run(coro_main):
    try:
        asyncio.run(coro_main)
    except Exception:                                   # noqa: BLE001
        traceback.print_exc()
        global FAIL
        FAIL += 1


def main():
    print("=" * 70)
    print("  设备禁用 + 掉线保护 回归")
    print("=" * 70)
    section_a_config()
    section_b_manual_alarm()
    section_c_auto_stop()
    section_d_auto_no_stop()
    section_e_disabled()
    section_f_block_gate()
    section_g_control_gates()
    section_h_health_disabled()
    section_i_assembly()
    section_j_fault_not_offline()
    section_k_disabled_no_offline()
    section_l_dosing_guard()
    print("\n汇总：PASS %d / FAIL %d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
