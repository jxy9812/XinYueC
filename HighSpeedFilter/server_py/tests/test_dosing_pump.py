# -*- coding: utf-8 -*-
"""加药计量泵（雷德西浦）服务端回归（2026-12-12）。

[2026-12-15 单位口径] 泵最大流量配置(max_flow_lpm 键名沿用)数值实为
L/h；2026-12-15 flowSet 改 L/h 同量纲，公式 raw=flowSet/maxFlow×maxFreq
（60 倍取消）。D 段 flowSet 取 5/4 L/h，raw 期望值 90/72。

[测什么]
  A. 配置面：dosing_pump 节缺省（路 A/站 9/1000/max 10.0）/ load 缺节=
     缺省 / 非法值逐键回缺省（max 严格 0.1~1000，0 回缺省）/ save 往返 /
     站号冲突（与路 A 既有从站重复时 SET 整包拒）。
  B. 设备层（假 master）：FC03 读 0x0002×2 解析（频率百分比 raw/2、
     使能）；set_frequency_pct 内部钳位（1~200）；set_running 幂等；
     连续 3 拍失败才离线；健康档。
  C. 真 sim 端到端（自有端口 0）：订阅 TOPIC_DOSING_PUMP_STATUS 推送；
     0x0125 读回 maxFlowLpm；写 25.5 后读回（落盘）；0x0124 快照键齐；
     对虚拟模型寄存器真写 0x0002=50（50%）/ 0x0003=1（启动）。
  D. 自动模式闭环三分支（真 sim + 真协议，读虚拟模型 0x0002/0x0003
     **真值**，不是 ok=True 假成功）：
     D1 流量计在线 → 泵按公式给频、阀走 PID（阀开度由 PID 决定，本分支
        不强制全开）；D2 流量计禁用 → 泵仍按公式给频 + 配了加药阀则
        全开 100%；D3 禁用且**未配阀** → 泵按公式给频、不动阀。
[怎么跑] python -I tests/test_dosing_pump.py
"""

import asyncio
import os
import shutil
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))

for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError, OSError):
        pass

from hsfsrv import auth as auth_mod          # noqa: E402
from hsfsrv import bson, config as cfgmod    # noqa: E402
from hsfsrv import devices, proto, virtualdev  # noqa: E402
from hsfsrv import modbus                    # noqa: E402
from hsfsrv import app as app_mod            # noqa: E402
from hsfsrv import xlink                     # noqa: E402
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


def _run(coro):
    return asyncio.run(coro)


def _new_cfg(base, name="x.json"):
    cfg = cfgmod.Config()
    cfg.resolve_paths(base)
    cfg.config_path = os.path.join(base, "cfg", name)
    cfg.users_path = os.path.join(base, "cfg", "hsf_users.json")
    os.makedirs(os.path.join(base, "cfg"), exist_ok=True)
    return cfg


# ===========================================================================
#             A 段：配置面
# ===========================================================================

def section_a_config():
    print("A. 配置面（dosing_pump 节缺省 / 非法值 / 往返 / 站号冲突）")
    base = tempfile.mkdtemp(prefix="hsf_dp_cfg_")
    try:
        cfg = _new_cfg(base)
        check("A1 缺省 unit=9/bus=a/poll=1000/max=10.0/maxFreq=180/"
              "pct_factor=1.0/enabled=true",
              cfg.dosing_pump == {"enabled": True, "poll_ms": 1000,
                                  "unit": 9, "bus": "a",
                                  "max_flow_lpm": 10.0,
                                  "max_freq": 180,
                                  "pct_factor": 1.0},
              "%r" % (cfg.dosing_pump,))
        check("A2 转发属性齐全",
              cfg.enable_dosing_pump is True and cfg.dosing_pump_unit == 9
              and cfg.dosing_pump_bus == "a"
              and cfg.dosing_pump_poll_ms == 1000
              and cfg.dosing_pump_max_flow_lpm == 10.0, "")
        check("A3 SERIAL_DEVICE_BUS/device_unit/device_serial 集成",
              cfg.device_bus("dosing_pump") == "a"
              and cfg.device_unit("dosing_pump") == 9
              and len(cfg.device_serial("dosing_pump")) == 2, "")
        cfg.enable_dosing_pump = False
        cfg.dosing_pump_unit = 11
        cfg.dosing_pump_poll_ms = 2000
        cfg.dosing_pump_max_flow_lpm = 25.5
        cfg.save()
        cfg2 = _new_cfg(base)
        cfg2.load()
        check("A4 save/load 往返",
              cfg2.enable_dosing_pump is False
              and cfg2.device_unit("dosing_pump") == 11
              and cfg2.dosing_pump_poll_ms == 2000
              and abs(cfg2.dosing_pump_max_flow_lpm - 25.5) < 1e-6,
              "%r" % (cfg2.dosing_pump,))
        import json
        raw = json.load(open(cfg.config_path, encoding="utf-8"))
        raw["dosing_pump"]["max_flow_lpm"] = 0
        raw["dosing_pump"]["unit"] = 999
        raw["dosing_pump"]["poll_ms"] = 1
        with open(cfg.config_path, "w", encoding="utf-8") as fh:
            json.dump(raw, fh)
        cfg3 = _new_cfg(base)
        cfg3.load()
        check("A5 非法值回缺省（max=0→10/unit=999→9/poll=1→1000）",
              abs(cfg3.dosing_pump_max_flow_lpm - 10.0) < 1e-6
              and cfg3.dosing_pump_unit == 9
              and cfg3.dosing_pump_poll_ms == 1000, "")
        check("A6 device_guard 含 dosing_pump 且缺省 false",
              "dosing_pump" in proto.DEVICE_GUARD_DEVICE_KEYS
              and cfg.device_guard["dosing_pump"]["stop"] is False, "")
        # [A7 同总线站号唯一 2026-12-12] 计量泵与变频器同在路 A → 站号
        # 重复必须被 serial_unit_conflicts 检出（远端 SET 整包拒的基础）。
        cfg.dosing_pump_unit = 2          # 与 vfd 同路 A 同站号
        conflicts = cfg.serial_unit_conflicts()
        check("A7 计量泵与变频器同路同站号 → 冲突检出",
              bool(conflicts)
              and any("dosing_pump" in c for c in conflicts),
              "%s" % (conflicts,))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ===========================================================================
#             B 段：设备层（假 master）
# ===========================================================================

class FakePumpMaster(object):
    def __init__(self):
        # [2026-12-14 满量程 180=100%] raw90 → 50%（90/1.8）。
        self.regs = [9, 3, 90, 1]
        self.reads = []
        self.writes = []
        self.fail = 0

    async def read(self, function, address, count, unit=None, priority=False):
        self.reads.append((function, address, count))
        if self.fail > 0:
            self.fail -= 1
            raise modbus.ModbusError("虚拟空应答")
        return [self.regs[address + i] for i in range(count)]

    async def write_single(self, function, address, value, unit=None,
                           priority=False):
        self.writes.append((function, address, value))
        if self.fail > 0:
            self.fail -= 1
            raise modbus.ModbusError("虚拟空应答")
        self.regs[address] = value
        return True


def section_b_device():
    print("B. 设备层（假 master：读解析 / 钳位 / 幂等 / fail streak / 健康）")
    m = FakePumpMaster()
    dev = devices.DosingPump(lambda: m, 9, bus="a")
    _run(dev.poll(1000))
    # [2026-12-14 满量程 180=100%] raw90 → 90/1.8 = 50%；freq_raw 存原值。
    check("B1a FC03 读 0x0002×2 解析（raw90→50% / enable1→running）",
          m.reads[0] == (3, 2, 2)
          and abs(dev.duty_pct - 50.0) < 1e-6 and dev.running is True
          and dev.online is True, "%r %r" % (m.reads, dev.duty_pct))
    check("B1b freq_raw = 原始频率数（主界面百分比旁并显）",
          m.regs[2] == 90 and dev.freq_raw == 90,
          "freq_raw=%r" % dev.freq_raw)
    ok, _err = _run(dev.set_frequency_pct(25.0))
    # 25% → raw = 25×1.8 = 45
    check("B2 set_frequency_pct(25) → FC06 0x0002=45 raw（25×1.8）",
          ok and m.writes[-1] == (6, 2, 45), "%r" % (m.writes,))
    ok, _err = _run(dev.set_frequency_pct(500.0))
    check("B3 超上限钳到 180（内部钳位，不发越界值）",
          ok and m.writes[-1] == (6, 2, 180), "%r" % (m.writes[-1],))
    m.writes.clear()
    ok, _err = _run(dev.set_running(True))
    check("B4 set_running 幂等（回读相同跳过写）",
          ok and not m.writes, "%r" % (m.writes,))
    ok, _err = _run(dev.set_running(False))
    check("B5 set_running(False) 真写 0x0003=0",
          ok and m.writes[-1] == (6, 3, 0), "%r" % (m.writes,))
    # [百分比换算系数 2026-12-14] factor=2：raw/1.8*2 = 读百分比；
    # 写则 pct/2*1.8。读写严格互逆。
    m2 = FakePumpMaster()
    m2.regs[2] = 90                       # raw90 → 90/1.8×2 = 100%
    dev2 = devices.DosingPump(lambda: m2, 9, bus="a", pct_factor=2.0)
    _run(dev2.poll(1000))
    check("B5a 系数 factor=2 读换算 raw90→100%",
          abs(dev2.duty_pct - 100.0) < 1e-6, "duty=%r" % dev2.duty_pct)
    ok, _err = _run(dev2.set_frequency_pct(30.0))
    # 30% / 2 × 1.8 = 27（避开 .5 的银行家舍入歧义）
    check("B5b 系数 factor=2 写换算 30%→raw27（与读互逆）",
          ok and m2.writes[-1] == (6, 2, 27),
          "%r" % (m2.writes[-1] if m2.writes else None,))
    dev_bad = devices.DosingPump(lambda: m2, 9, pct_factor=0)
    check("B5c 非法系数(0)回缺省 1.0（fail-closed 防除零）",
          dev_bad.pct_factor == 1.0, "factor=%r" % dev_bad.pct_factor)
    m.fail = 3
    for _ms in (2000, 3000):
        try:
            _run(dev.poll(_ms))
        except modbus.ModbusError:
            pass                       # 失败沿调用链冒泡，由 _poll_loop 记日志
    check("B6 失败 2 拍仍在线",
          dev.online is True, "")
    try:
        _run(dev.poll(4000))
    except modbus.ModbusError:
        pass
    check("B7 第 3 拍失败才离线",
          dev.online is False, "")
    check("B8 健康档（停用/离线/正常）",
          dev.health(100, 1000)[0] == proto.HEALTH_OFFLINE, "")
    dev.enabled = True
    dev.online = True
    dev.last_ok_ms = 1000
    check("B9 正常健康 OK",
          dev.health(1200, 1000)[0] == proto.HEALTH_OK, "")


# ===========================================================================
#            sim 装配通用工具
# ===========================================================================

async def _spin(base, log, port=0):
    cfg = _new_cfg(base, "dp_e2e.json")
    cfg.port = port
    cfg.sim_enabled = True
    cfg.storage.enabled = False
    cfg.sim_valve_move_ms = 100
    cfg.valve_move_timeout_ms = 2000
    cfg.button_debounce_ms = 1
    users = auth_mod.UserStore(cfg.users_path)
    users.create_defaults()
    business = app_mod.App(cfg, log=log.append)
    business.build_devices()
    server = xlink.Server(cfg.port, users, log=log.append,
                          require_auth=True)
    business.attach(server)
    await server.start()
    await business.start_polling()
    return cfg, business, server


def _pump_model(business):
    """虚拟计量泵模型（路 A master → VirtualMultiMaster.models[9]）。"""
    master = business.dosing_pump._master_get()
    return master.models[business.cfg.dosing_pump_unit]


def _client_scenario(server, errors, body):
    def scenario():
        try:
            c = Client("127.0.0.1", server.port)
            c.hello()
            ok, _ = c.login("root", "root")
            assert ok, "root 登录失败"
            body(c)
        except Exception as exc:                        # noqa: BLE001
            import traceback
            errors.append("%s\n%s" % (exc, traceback.format_exc()))
    t = threading.Thread(target=scenario, name="dp-client")
    t.start()
    return t


# ===========================================================================
#             C 段：真 sim 端到端
# ===========================================================================

async def _c_e2e(base, log, errors):
    cfg, business, server = await _spin(base, log)
    seen = {}

    def body(c):
        # C1 参数读（op=0）
        r = c.request(proto.CMD_DOSING_PUMP_PARAMS, b"", wait=6.0)
        doc = r[1] if r else {}
        seen["c1"] = doc.get(proto.DP_KEY_MAX_FLOW_LPM) == 10.0
        # C2 参数写（op=1）→ 回读
        r = c.request(proto.CMD_DOSING_PUMP_PARAMS,
                      bson.encode({"op": proto.DOSING_PUMP_OP_WRITE,
                                   proto.DP_KEY_MAX_FLOW_LPM: 25.5}),
                      wait=6.0)
        doc = r[1] if r else {}
        seen["c2"] = doc.get("ok") is True and abs(
            float(doc.get(proto.DP_KEY_MAX_FLOW_LPM, 0)) - 25.5) < 1e-6
        # C3 快照键齐（含 freqRaw：主界面百分比旁并显的具体频率数）
        r = c.request(proto.CMD_DOSING_PUMP_SNAPSHOT, b"", wait=6.0)
        doc = r[1] if r else {}
        keys = [proto.DP_KEY_ONLINE, proto.DP_KEY_READY,
                proto.DP_KEY_DISABLED, proto.DP_KEY_UNIT_ID,
                proto.DP_KEY_BUS, proto.DP_KEY_DUTY_PCT,
                proto.DP_KEY_RUNNING, proto.DP_KEY_MAX_FLOW_LPM,
                proto.DP_KEY_PCT_FACTOR, proto.DP_KEY_FREQ_RAW]
        seen["c3"] = all(k in doc for k in keys)
        seen["c3doc"] = doc
        # C5 [常驻主题 2026-12-12] 订阅计量泵主题后必须收到周期推送
        # （客户端/网页端都靠它刷新；不订也得先证明服务端真的发）。
        c._send(proto.MSGCLASS_SUBSCRIBE,
                proto.TOPIC_DOSING_PUMP_STATUS & 0xFFFF,
                proto.DATATYPE_RAW,
                proto.pack_topic(proto.TOPIC_DOSING_PUMP_STATUS))
        c.pump(1.5)
        seen["c5"] = any(t == proto.TOPIC_DOSING_PUMP_STATUS
                         for (t, _d, _ts) in c.publishes)
        # C6 手动控制（0x0126）：频率滑块 dutyPct=25 → 虚拟 0x0002=50 raw
        r = c.request(proto.CMD_DOSING_PUMP_CONTROL,
                      bson.encode({proto.DP_KEY_DUTY_PCT: 25}), wait=6.0)
        doc = r[1] if r else {}
        seen["c6"] = (doc.get("ok") is True
                      and abs(float(doc.get(proto.DP_KEY_DUTY_PCT, 0)) - 25)
                      < 1e-6)
        seen["c6regs"] = _pump_model(business)._regs()
        # C7 启停（running True/False 各一发；应答带全量快照键面）
        r = c.request(proto.CMD_DOSING_PUMP_CONTROL,
                      bson.encode({"running": True}), wait=6.0)
        seen["c7a"] = (r[1] or {}).get("ok") is True \
            and (r[1] or {}).get(proto.DP_KEY_RUNNING) is True
        r = c.request(proto.CMD_DOSING_PUMP_CONTROL,
                      bson.encode({"running": False}), wait=6.0)
        seen["c7b"] = (r[1] or {}).get("ok") is True \
            and (r[1] or {}).get(proto.DP_KEY_RUNNING) is False
        # C8 缺参数拒（dutyPct/running 至少一个）
        r = c.request(proto.CMD_DOSING_PUMP_CONTROL, b"", wait=6.0)
        doc = r[1] if r else {}
        seen["c8"] = doc.get("ok") is False \
            and "至少一个" in str(doc.get("err", ""))
        # C9 超范围拒（dutyPct=101）
        r = c.request(proto.CMD_DOSING_PUMP_CONTROL,
                      bson.encode({proto.DP_KEY_DUTY_PCT: 101}), wait=6.0)
        doc = r[1] if r else {}
        seen["c9"] = doc.get("ok") is False \
            and "超范围" in str(doc.get("err", ""))
        # C10 权限闸：只读账户 admin 被拒（DENIED_TEXT 原文透传）
        c2 = Client("127.0.0.1", server.port)
        c2.hello()
        ok2, _ = c2.login("admin", "admin")
        seen["c10login"] = ok2
        if ok2:
            r = c2.request(proto.CMD_DOSING_PUMP_CONTROL,
                           bson.encode({proto.DP_KEY_DUTY_PCT: 10}),
                           wait=6.0)
            doc = r[1] if r else {}
            seen["c10"] = doc.get("ok") is False \
                and "权限不足" in str(doc.get("err", ""))

    t = _client_scenario(server, errors, body)
    try:
        while t.is_alive():
            await asyncio.sleep(0.05)
    finally:
        t.join()
        await server.stop()
    # C1~C3 客户端应答断言
    check("C1 0x0125 op=读 回 maxFlowLpm=10.0",
          seen.get("c1") is True, "%r" % (seen.get("c1"),))
    check("C2 0x0125 op=写 25.5 后读回",
          seen.get("c2") is True, "%r" % (seen.get("c2"),))
    check("C3 0x0124 快照键齐",
          seen.get("c3") is True, "doc=%r" % (seen.get("c3doc"),))
    check("C5 订阅 TOPIC_DOSING_PUMP_STATUS 收到周期推送",
          seen.get("c5") is True, "%r" % (seen.get("c5"),))
    check("C6 0x0126 dutyPct=25 → 回读 25% + 虚拟 0x0002=45 raw（25×1.8）",
          seen.get("c6") is True and (seen.get("c6regs") or [0] * 6)[2] == 45,
          "c6=%r regs=%r" % (seen.get("c6"), seen.get("c6regs")))
    check("C7 0x0126 running 启停（True/False 应答+回读一致）",
          seen.get("c7a") is True and seen.get("c7b") is True,
          "c7a=%r c7b=%r" % (seen.get("c7a"), seen.get("c7b")))
    check("C8 缺参数拒（dutyPct/running 至少一个）",
          seen.get("c8") is True, "%r" % (seen.get("c8"),))
    check("C9 dutyPct=101 超范围拒",
          seen.get("c9") is True, "%r" % (seen.get("c9"),))
    check("C10 只读账户控制被拒（权限闸）",
          seen.get("c10login") is True and seen.get("c10") is True,
          "login=%r c10=%r" % (seen.get("c10login"), seen.get("c10")))
    # C4 虚拟模型寄存器真值：协议写后模型 0x0002/0x0003 真变。
    pump = _pump_model(business)
    ok, _ = await business.dosing_pump.set_frequency_pct(50.0)
    ok2, _ = await business.dosing_pump.set_running(True)
    regs = pump._regs()
    # 50% → raw = 50×1.8 = 90（180=100% 满量程口径）
    check("C4 协议路径写后虚拟模型 0x0002=90(raw)/0x0003=1 真值",
          ok and ok2 and regs[2] == 90 and regs[3] == 1,
          "regs=%r" % (regs,))


def section_c_e2e():
    print("C. 真 sim 端到端（0x0124/0x0125 + 虚拟模型真值）")
    base = tempfile.mkdtemp(prefix="hsf_dp_e2e_")
    log = []
    errors = []
    try:
        _run(_c_e2e(base, log, errors))
        if errors:
            check("C0 sim 无异常", False, errors[0])
        else:
            check("C0 sim 无异常", True, "")
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ===========================================================================
#             D 段：自动模式闭环三分支（真值判定）
# ===========================================================================

async def _d_branch(base, log, errors, *, flow_enabled, with_valve,
                    flow_online=True, flow_set=5.0,
                    max_flow=10.0):
    """跑一个分支：返回 (泵频率 raw, 泵使能, 阀目标 raw)。"""
    cfg, business, server = await _spin(base, log)
    cfg.enable_dosing_flow = flow_enabled
    cfg.dosing_pump_max_flow_lpm = max_flow
    # [启用但离线 2026-12-12] 用户口径的"离线"分支：采集开关仍 true，
    # 只是读不到数据。把 poll 换成持续失败 → 3 拍后 online=False。
    if flow_online is False:
        async def _offline_poll(_now_ms):
            raise modbus.ModbusError("测试注入：加药流量计离线")
        business.dosing_flow.poll = _offline_poll
        await asyncio.sleep(3.2)
        business.dosing_flow.online = False
    # 模式配置：产水勾选 dosingPump（可带 dosingValve，配成 flow）。
    devs = ["dosingPump"]
    # [flowSet 事实源] 即使未勾选加药阀，也通过 valveControl.dosingValve
    # 提供流量设定（规格 §4 以 flowSet + maxFlowLpm 算频率，不依赖阀）。
    vc = {"dosingValve": {"mode": "flow", "openPct": 0.0,
                          "flowSet": flow_set}}
    if with_valve:
        devs.append("dosingValve")
    modes = {"produce": {"devices": devs, "valveControl": vc}}
    result = {}

    def body(c):
        def q():
            r = c.request(proto.CMD_RUN_MODE, b"", wait=6.0)
            return r[1] if r else {}

        r = c.request(proto.CMD_CONFIG_SET, bson.encode({
            "section": "collect",
            proto.CFGK_DOSING_FLOW_ENABLED: flow_enabled,
        }), wait=6.0)
        assert r and r[1].get("ok") is True, "collect 配置失败"
        r = c.request(proto.CMD_CONFIG_SET, bson.encode({
            "section": proto.CFG_SECTION_AUTO, "modes": modes,
        }), wait=6.0)
        assert r and r[1].get("ok") is True, "auto 配置失败：%r" % (
            r[1] if r else None,)
        r = c.request(proto.CMD_RUN_MODE,
                      bson.encode({"mode": 1}), wait=6.0)
        assert r and r[1].get("ok") is True, "切自动失败"
        r = c.request(proto.CMD_AUTO_CONTROL,
                      bson.encode({"on": True,
                                   proto.KEY_AUTO_MODE: "produce"}),
                      wait=6.0)
        assert r and r[1].get("ok") is True, "启动失败：%r" % (
            r[1] if r else None,)
        # 等运行相 + 频率/阀动作落模型（周期性 q() 保活）。
        t0 = time.time()
        while time.time() - t0 < 12.0:
            st = q()
            if st.get(proto.KEY_AUTO_PHASE) == "running":
                break
            time.sleep(0.1)
        time.sleep(2.5)
        q()  # 保活

    t = _client_scenario(server, errors, body)
    try:
        while t.is_alive():
            await asyncio.sleep(0.05)
    finally:
        t.join()
        pump = _pump_model(business)
        result["pump_regs"] = pump._regs()
        result["duty"] = business.dosing_pump.duty_pct
        if business.dosing_valve is not None:
            result["valve_target"] = business.dosing_valve.target_pct
        await server.stop()
    if errors:
        raise RuntimeError(errors[0])
    return result


def section_d_branches():
    print("D. 自动模式闭环三分支（读虚拟模型寄存器真值）")
    # D1：流量计在线 → 泵公式给频（flowSet=5 L/h，maxFlow=10 L/h →
    #     90 raw=50%，180=100%），
    #     阀由 PID 管（本分支不强制全开）。
    base = tempfile.mkdtemp(prefix="hsf_dp_d1_")
    log, errors = [], []
    try:
        res = _run(_d_branch(base, log, errors, flow_enabled=True,
                             with_valve=True))
        regs = res["pump_regs"]
        check("D1 流量计在线：泵频率公式 5/10×180=90 raw（同量纲真值）",
              regs[2] == 90, "regs=%r" % (regs,))
        check("D1 泵使能真写 1", regs[3] == 1, "regs=%r" % (regs,))
        check("D1 sim 无异常", not errors, "%s" % (errors[:1],))
    except Exception as exc:                            # noqa: BLE001
        check("D1 流量计在线分支", False, str(exc))
    finally:
        shutil.rmtree(base, ignore_errors=True)

    # D2：流量计禁用 + 配阀 → 泵公式给频 + 阀全开 100%。
    base = tempfile.mkdtemp(prefix="hsf_dp_d2_")
    log, errors = [], []
    try:
        res = _run(_d_branch(base, log, errors, flow_enabled=False,
                             with_valve=True))
        regs = res["pump_regs"]
        check("D2 流量计禁用：泵频率仍按公式 90 raw（真值，同量纲）",
              regs[2] == 90, "regs=%r" % (regs,))
        check("D2 加药阀全开 100%（target_pct=100）",
              abs(res.get("valve_target", -1) - 100.0) < 0.01,
              "target=%r" % (res.get("valve_target"),))
        check("D2 sim 无异常", not errors, "%s" % (errors[:1],))
    except Exception as exc:                            # noqa: BLE001
        check("D2 流量计禁用 + 阀全开分支", False, str(exc))
    finally:
        shutil.rmtree(base, ignore_errors=True)

    # D4：[用户口径"离线"分支] 流量计**启用但离线** + 配阀
    #     → 泵仍按公式给频、阀全开（与禁用分支同处置，不能用"没数据"当在线）。
    base = tempfile.mkdtemp(prefix="hsf_dp_d4_")
    log, errors = [], []
    try:
        res = _run(_d_branch(base, log, errors, flow_enabled=True,
                             with_valve=True, flow_online=False))
        regs = res["pump_regs"]
        check("D4 流量计启用但离线：泵频率按公式 90 raw（真值，同量纲）",
              regs[2] == 90, "regs=%r" % (regs,))
        check("D4 加药阀全开 100%（离线按不可用处置）",
              abs(res.get("valve_target", -1) - 100.0) < 0.01,
              "target=%r" % (res.get("valve_target"),))
        check("D4 sim 无异常", not errors, "%s" % (errors[:1],))
    except Exception as exc:                            # noqa: BLE001
        check("D4 流量计启用但离线分支", False, str(exc))
    finally:
        shutil.rmtree(base, ignore_errors=True)

    # D3：流量计禁用 + 未配阀 → 泵公式给频，不动阀（无阀可动）。
    base = tempfile.mkdtemp(prefix="hsf_dp_d3_")
    log, errors = [], []
    try:
        res = _run(_d_branch(base, log, errors, flow_enabled=False,
                             with_valve=False,
                             flow_set=4.0,
                             max_flow=10.0))
        regs = res["pump_regs"]
        check("D3 无阀：泵频率公式 4/10×180=72 raw（同量纲真值）",
              regs[2] == 72, "regs=%r" % (regs,))
        check("D3 sim 无异常", not errors, "%s" % (errors[:1],))
    except Exception as exc:                            # noqa: BLE001
        check("D3 无阀只泵分支", False, str(exc))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ===========================================================================

def main():
    print("加药计量泵回归（server_py）")
    section_a_config()
    section_b_device()
    section_c_e2e()
    section_d_branches()
    print("结果：通过 %d / 失败 %d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
