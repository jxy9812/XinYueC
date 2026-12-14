# -*- coding: utf-8 -*-
"""采集连接参数（逐设备 485 串口/波特率 + TCP IP/端口）服务端回归。

[用户口径 2026-12-04]
「采集配置中，除了可以禁用启用、设置轮询周期，再扩展：485 设备可以设置
串口号和波特率，TCP 设备设置 IP 地址和端口。」

[测什么]
  A. 配置层：缺省取所属总线（路 A/B）的 (port, baud)；逐台覆盖只影响本台；
     save/load 往返（serial.devices）；落盘非法值丢弃；同口异速冲突检测
     （含智能执行器逐台）。
  B. App 层（不启链路）：GET collect 含全部连接键 + serialPorts；SET 逐键
     校验（空串口名/超长/波特率越界/端口越界/布尔冒充整数/数组长度不符）；
     同值写回 changed=False 且不置重建标记；smart_valves GET 带生效数组。
  C. 真实 App + 真 XLink + --sim 端到端（临时端口，不碰 6100/6200）：
     SET TCP IP/端口 ⇒ 设备对象改用新地址（采集栈重建生效）且 GET 回显；
     SET 485 串口号 ⇒ 回显 + 重建后设备仍在；同口异速整包拒 + 回滚（GET
     仍是旧波特率）；智能执行器数组长度不符拒。

[怎么跑]
    python -I tests/test_serial_conn.py      # 独立可跑，退出码 0/1
"""

import asyncio
import os
import shutil
import sys
import tempfile
import threading
import time
import traceback

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))

# [输出编码] 中文 Windows 默认 cp936 ⇒ 打印「⇒」会 UnicodeEncodeError
# ⇒ 整套测试在打印断言时被打断（退出码还是 0，看着像"跑完了"）。
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError, OSError):
        pass

from hsfsrv import auth as auth_mod            # noqa: E402
from hsfsrv import bson, config as cfgmod      # noqa: E402
from hsfsrv import proto                       # noqa: E402
from hsfsrv import app as app_mod              # noqa: E402
from hsfsrv import xlink                       # noqa: E402
from test_vfd_ops import Client                # noqa: E402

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


def _new_cfg(base, name="serial_conn.json"):
    cfg = cfgmod.Config()
    cfg.resolve_paths(base)
    cfg.config_path = os.path.join(base, "cfg", name)
    cfg.users_path = os.path.join(base, "cfg", "users.json")
    os.makedirs(os.path.join(base, "cfg"), exist_ok=True)
    return cfg


# ===========================================================================
#                  A 段：配置层（缺省 / 覆盖 / 落盘 / 冲突）
# ===========================================================================

def section_a_config():
    print("A. 配置层（缺省取总线 / 逐台覆盖 / 落盘往返 / 冲突检测）")
    base = tempfile.mkdtemp(prefix="hsf_serial_a_")
    try:
        cfg = _new_cfg(base)
        a_port, a_baud = cfg.serial.port, cfg.serial.baudrate
        b_port, b_baud = cfg.serial_b.port, cfg.serial_b.baudrate
        check("A1 缺省：变频器/温湿度取路 A 的 (口, 速率)",
              cfg.device_serial("vfd") == (a_port, a_baud)
              and cfg.device_serial("temphum") == (a_port, a_baud),
              "vfd=%s th=%s 路A=%s/%s"
              % (cfg.device_serial("vfd"), cfg.device_serial("temphum"),
                 a_port, a_baud))
        check("A2 缺省：两台浊度/流量计取路 B 的 (口, 速率)",
              cfg.device_serial("turbidity1") == (b_port, b_baud)
              and cfg.device_serial("turbidity2") == (b_port, b_baud)
              and cfg.device_serial("flowmeter") == (b_port, b_baud),
              "t1=%s t2=%s fm=%s 路B=%s/%s"
              % (cfg.device_serial("turbidity1"),
                 cfg.device_serial("turbidity2"),
                 cfg.device_serial("flowmeter"), b_port, b_baud))
        check("A3 缺省：加药两台按各自 bus（缺省 b）取路 B",
              cfg.dosing_flow_bus == "b" and cfg.dosing_valve_bus == "b"
              and cfg.device_serial("dosing_flow") == (b_port, b_baud)
              and cfg.device_serial("dosing_valve") == (b_port, b_baud),
              "df=%s dv=%s" % (cfg.device_serial("dosing_flow"),
                               cfg.device_serial("dosing_valve")))

        # ---- 逐台覆盖只影响本台 ----
        cfg.set_device_serial("turbidity1", port="COM21", baudrate=19200)
        check("A4 改一台：只影响该台（同路另一台仍跟总线）",
              cfg.device_serial("turbidity1") == ("COM21", 19200)
              and cfg.device_serial("turbidity2") == (b_port, b_baud)
              and cfg.device_serial("vfd") == (a_port, a_baud),
              "t1=%s t2=%s vfd=%s"
              % (cfg.device_serial("turbidity1"),
                 cfg.device_serial("turbidity2"),
                 cfg.device_serial("vfd")))
        check("A5 set_device_serial 只改给定字段（波特率不动口）",
              cfg.set_device_serial("turbidity2", baudrate=4800) is None
              and cfg.device_serial("turbidity2") == (b_port, 4800),
              "%s" % (cfg.device_serial("turbidity2"),))
        cfg.set_device_serial("turbidity2", baudrate=b_baud)   # 复原
        cfg.set_device_serial("vfd", port="COM30", baudrate=57600)

        # ---- save / load 往返 ----
        cfg.save()
        import json
        with open(os.path.join(base, "cfg", "serial_conn.json"),
                  encoding="utf-8") as fh:
            raw = json.load(fh)
        devs = ((raw.get("serial") or {}).get("devices") or {})
        check("A6 落盘形状：serial.devices = {设备键: {port, baudrate}}",
              isinstance(devs, dict)
              and devs.get("turbidity1", {}).get("port") == "COM21"
              and devs.get("turbidity1", {}).get("baudrate") == 19200
              and devs.get("vfd", {}).get("port") == "COM30",
              "%r" % (devs,))
        cfg2 = _new_cfg(base)
        ok = cfg2.load()
        check("A7 重启（重新 load）后端到端留存",
              bool(ok)
              and cfg2.device_serial("turbidity1") == ("COM21", 19200)
              and cfg2.device_serial("vfd") == ("COM30", 57600)
              and cfg2.device_serial("flowmeter") == (b_port, b_baud),
              "t1=%s vfd=%s fm=%s"
              % (cfg2.device_serial("turbidity1"),
                 cfg2.device_serial("vfd"),
                 cfg2.device_serial("flowmeter")))

        # ---- 落盘非法值丢弃（fail-closed）----
        base2 = tempfile.mkdtemp(prefix="hsf_serial_bad_")
        try:
            os.makedirs(os.path.join(base2, "cfg"), exist_ok=True)
            bad = {"serial": {"devices": {
                "vfd": {"port": 123},                     # 非字符串口
                "temphum": {"port": "COM22", "baudrate": 100},  # 越界速率
                "turbidity1": {"port": "", "baudrate": 9600},   # 空串口
                "turbidity2": "COM23",                    # 形状坏
                "flowmeter": {"port": "COM24", "baudrate": 19200},
            }}}
            with open(os.path.join(base2, "cfg", "serial_conn.json"),
                      "w", encoding="utf-8") as fh:
                json.dump(bad, fh, ensure_ascii=False)
            cfg3 = _new_cfg(base2)
            cfg3.load()
            check("A8 落盘非法值逐键丢弃（合法的取舍、坏的回落总线）",
                  cfg3.device_serial("vfd") == (a_port, a_baud)
                  and cfg3.device_serial("temphum") == ("COM22", a_baud)
                  and cfg3.device_serial("turbidity1") == (b_port, b_baud)
                  and cfg3.device_serial("turbidity2") == (b_port, b_baud)
                  and cfg3.device_serial("flowmeter") == ("COM24", 19200),
                  "%s" % ({k: cfg3.device_serial(k) for k in
                           ("vfd", "temphum", "turbidity1", "turbidity2",
                            "flowmeter")},))
        finally:
            shutil.rmtree(base2, ignore_errors=True)

        # ---- [485 站号 2026-12-04] 缺省 / 写入 / 落盘 / 同总线唯一 ----
        # [计量泵 2026-12-12] SERIAL_DEVICE_BUS 末尾追加 dosing_pump（路 A
        # 站 9，当前无人占用）⇒ 缺省站号序列同步多一个 9。
        check("A8b 缺省站号与配置文件 unit_ids 一致",
              [cfg.device_unit(d) for d in cfg.SERIAL_DEVICE_BUS]
              == [2, 4, 1, 3, 5, 7, 8, 9],
              "%s" % ([cfg.device_unit(d)
                       for d in cfg.SERIAL_DEVICE_BUS],))
        cfg.set_device_unit("vfd", 12)
        cfg.set_device_unit("turbidity2", 20)
        cfg.set_device_unit("dosing_flow", 30)
        cfg.save()
        cfg_u = _new_cfg(base)
        check("A8c 站号落盘往返（普通属性/浊度数组/加药字典三类落点）",
              cfg_u.load()
              and cfg_u.device_unit("vfd") == 12
              and cfg_u.device_unit("turbidity2") == 20
              and cfg_u.device_unit("dosing_flow") == 30
              and cfg_u.device_unit("temphum") == 4,
              "%s" % ([cfg_u.device_unit(d) for d in cfg_u.SERIAL_DEVICE_BUS],))
        base4 = tempfile.mkdtemp(prefix="hsf_serial_unit_")
        try:
            cu = _new_cfg(base4)
            check("A8d 缺省无站号冲突",
                  cu.serial_unit_conflicts() == [],
                  "%r" % (cu.serial_unit_conflicts(),))
            # 同一条总线（同一串口）上把浊度2 改成流量计的站号 5
            cu.set_device_unit("turbidity2", 5)
            _uc = cu.serial_unit_conflicts()
            check("A8e 同总线站号重复 ⇒ 报冲突（点名两台与站号）",
                  bool(_uc)
                  and any("turbidity2" in c and "flowmeter" in c
                          and "站5" in c for c in _uc),
                  "%r" % (_uc,))
            # 跨总线同站号允许（4 = 温湿度在路 A，浊度2 在路 B）
            cu.set_device_unit("turbidity2", 4)
            check("A8f 不同串口/总线允许同站号",
                  cu.serial_unit_conflicts() == [],
                  "%r" % (cu.serial_unit_conflicts(),))
            # 把浊度2 挪到独立口后，同站号也允许
            cu.set_device_serial("turbidity2", port="COM77")
            cu.set_device_unit("turbidity2", 5)
            check("A8g 挪到独立串口后同站号不再冲突",
                  cu.serial_unit_conflicts() == [],
                  "%r" % (cu.serial_unit_conflicts(),))
            # 智能执行器逐台也参与站号唯一检查
            cu.smart_valves["items"][0]["unit"] = 5
            _uc2 = cu.serial_unit_conflicts()
            check("A8h 智能执行器逐台也检站号冲突",
                  bool(_uc2) and "智能执行器" in "".join(_uc2),
                  "%r" % (_uc2,))
        finally:
            shutil.rmtree(base4, ignore_errors=True)

        # ---- 冲突检测 ----
        base3 = tempfile.mkdtemp(prefix="hsf_serial_conf_")
        try:
            cf = _new_cfg(base3)
            check("A9 缺省无冲突（同口同速/异口异速都不算）",
                  cf.serial_baud_conflicts() == [],
                  "%r" % (cf.serial_baud_conflicts(),))
            cf.set_device_serial("turbidity1", port=b_port, baudrate=19200)
            conf = cf.serial_baud_conflicts()
            # 路 B 上其它设备都跟总线（9600/同口）⇒ 冲突条目会有一串，
            # 判据是「有冲突且点名 turbidity1 与该串口」（文案可读性另论）。
            check("A10 同口异速 ⇒ 明确报冲突（点名 turbidity1 与串口）",
                  bool(conf)
                  and any("turbidity1" in c and b_port in c for c in conf),
                  "%d 条：%r" % (len(conf), conf[:2]))
            cf.set_device_serial("turbidity1", port="COM25", baudrate=19200)
            check("A11 换到独立口后冲突消失",
                  cf.serial_baud_conflicts() == [],
                  "%r" % (cf.serial_baud_conflicts(),))
            # 智能执行器逐台也参与冲突检测（同口异速同样致命）
            cf.smart_valves["items"][0]["port"] = cf.serial.port
            cf.smart_valves["items"][0]["baudrate"] = 9600
            conf2 = cf.serial_baud_conflicts()
            check("A12 智能执行器逐台也检冲突（同口异速）",
                  bool(conf2) and "智能执行器" in "".join(conf2),
                  "%r" % (conf2,))
        finally:
            shutil.rmtree(base3, ignore_errors=True)
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ===========================================================================
#             B 段：App 层 GET/SET（不启链路；逐键校验）
# ===========================================================================

def section_b_app():
    print("B. App 层（GET 连接键 / SET 逐键校验 / 智能执行器数组）")
    base = tempfile.mkdtemp(prefix="hsf_serial_app_")
    try:
        cfg = _new_cfg(base)
        app = app_mod.App(cfg, log=lambda m: None)

        doc = app._config_collect_doc()
        conn_keys = (
            proto.CFGK_VFD_SERIAL_PORT, proto.CFGK_VFD_BAUDRATE,
            proto.CFGK_TEMPHUM_SERIAL_PORT, proto.CFGK_TEMPHUM_BAUDRATE,
            proto.CFGK_TURBIDITY1_SERIAL_PORT,
            proto.CFGK_TURBIDITY1_BAUDRATE,
            proto.CFGK_TURBIDITY2_SERIAL_PORT,
            proto.CFGK_TURBIDITY2_BAUDRATE,
            proto.CFGK_FLOWMETER_SERIAL_PORT, proto.CFGK_FLOWMETER_BAUDRATE,
            proto.CFGK_DOSING_FLOW_SERIAL_PORT,
            proto.CFGK_DOSING_FLOW_BAUDRATE,
            proto.CFGK_DOSING_VALVE_SERIAL_PORT,
            proto.CFGK_DOSING_VALVE_BAUDRATE,
            proto.CFGK_ANALOG_HOST, proto.CFGK_ANALOG_TCP_PORT,
            proto.CFGK_DIGITAL_HOST, proto.CFGK_DIGITAL_TCP_PORT)
        missing = [k for k in conn_keys if k not in doc]
        check("B1 GET collect 含全部 16 个连接键 + serialPorts",
              not missing and isinstance(doc.get(proto.CFGK_SERIAL_PORTS), list),
              "missing=%r" % (missing,))
        check("B2 GET 回显的是**生效值**（与 device_serial 同源）",
              doc.get(proto.CFGK_VFD_SERIAL_PORT)
              == cfg.device_serial("vfd")[0]
              and doc.get(proto.CFGK_VFD_BAUDRATE)
              == cfg.device_serial("vfd")[1]
              and doc.get(proto.CFGK_ANALOG_HOST) == cfg.analog.host
              and doc.get(proto.CFGK_ANALOG_TCP_PORT) == cfg.analog.port,
              "%s/%s analog=%s:%s"
              % (doc.get(proto.CFGK_VFD_SERIAL_PORT),
                 doc.get(proto.CFGK_VFD_BAUDRATE),
                 doc.get(proto.CFGK_ANALOG_HOST),
                 doc.get(proto.CFGK_ANALOG_TCP_PORT)))

        # ---- SET 合法：改了 + 置重建标记 ----
        app._collect_conn_dirty = False
        changed, enables = app._cfg_set_collect_key(
            proto.CFGK_VFD_BAUDRATE, 9600)
        check("B3 SET 波特率：changed=True + 置重建标记（不动开关）",
              changed is True and enables is False
              and app._collect_conn_dirty is True
              and cfg.device_serial("vfd")[1] == 9600,
              "changed=%s dirty=%s baud=%s"
              % (changed, app._collect_conn_dirty,
                 cfg.device_serial("vfd")[1]))
        app._collect_conn_dirty = False
        changed2, _ = app._cfg_set_collect_key(proto.CFGK_VFD_BAUDRATE, 9600)
        check("B4 同值写回：changed=False 且不置重建标记（不白折腾采集栈）",
              changed2 is False and app._collect_conn_dirty is False,
              "changed=%s dirty=%s" % (changed2, app._collect_conn_dirty))
        app._collect_conn_dirty = False
        changed3, _ = app._cfg_set_collect_key(proto.CFGK_VFD_SERIAL_PORT,
                                               "  COM40  ")
        check("B5 SET 串口号：去空白写入 + changed=True",
              changed3 is True
              and cfg.device_serial("vfd")[0] == "COM40",
              "%r" % (cfg.device_serial("vfd"),))

        # ---- SET 非法：明确 ValueError（fail-closed，不静默夹取）----
        def _expect_err(key, value):
            try:
                app._cfg_set_collect_key(key, value)
            except ValueError as exc:
                return str(exc)
            return ""

        errs = {
            "波特率 100": _expect_err(proto.CFGK_VFD_BAUDRATE, 100),
            "波特率 True": _expect_err(proto.CFGK_VFD_BAUDRATE, True),
            "波特率 字符串": _expect_err(proto.CFGK_VFD_BAUDRATE, "9600"),
            "串口空串": _expect_err(proto.CFGK_TEMPHUM_SERIAL_PORT, "  "),
            "串口超长": _expect_err(proto.CFGK_TEMPHUM_SERIAL_PORT,
                                    "X" * 100),
            "IP 空串": _expect_err(proto.CFGK_ANALOG_HOST, " "),
            "TCP 端口 0": _expect_err(proto.CFGK_ANALOG_TCP_PORT, 0),
            "TCP 端口 70000": _expect_err(proto.CFGK_ANALOG_TCP_PORT, 70000),
            "TCP 端口 True": _expect_err(proto.CFGK_ANALOG_TCP_PORT, True),
        }
        bad = {k: v for k, v in errs.items() if not v}
        check("B6 非法值逐类明确拒（9 类都有错误文案）",
              not bad, "缺文案=%r" % (sorted(bad),))
        check("B7 拒后 cfg 未被改（失败不落半截值）",
              cfg.device_serial("vfd")[1] == 9600
              and cfg.device_serial("temphum")[0] != "X" * 100
              and str(cfg.analog.host).strip() != "",
              "vfd=%s th=%s host=%s"
              % (cfg.device_serial("vfd"), cfg.device_serial("temphum"),
                 cfg.analog.host))

        # ---- TCP 宿主/端口真写进去（数字量模块存在时）----
        ok_host = _expect_err(proto.CFGK_ANALOG_HOST, "10.1.2.3")
        ok_port = _expect_err(proto.CFGK_ANALOG_TCP_PORT, 1502)
        check("B8 合法 IP/端口写入（无异常）",
              ok_host == "" and ok_port == ""
              and cfg.analog.host == "10.1.2.3" and cfg.analog.port == 1502,
              "host=%s port=%s" % (cfg.analog.host, cfg.analog.port))

        # ---- 智能执行器逐台数组 ----
        items = cfg.smart_valve_items
        n = len(items)
        err_len = _expect_err(proto.CFGK_SMART_VALVE_ITEMS_SERIAL_PORT,
                              ["COM50"] * (n + 1))
        check("B9 智能执行器数组长度不符 ⇒ 明确拒",
              bool(err_len) and str(n) in err_len,
              "%r" % (err_len,))
        app._collect_conn_dirty = False
        ch, _ = app._cfg_set_collect_key(
            proto.CFGK_SMART_VALVE_ITEMS_SERIAL_PORT, ["COM51"] * n)
        check("B10 智能执行器逐台串口号写入 + 置重建标记",
              ch is True and app._collect_conn_dirty is True
              and cfg.smart_valve_items[0].get("port") == "COM51",
              "%r" % ([it.get("port") for it in cfg.smart_valve_items],))
        err_bad = _expect_err(proto.CFGK_SMART_VALVE_ITEMS_BAUDRATE,
                              ["9600"] * n)
        check("B11 智能执行器波特率非整数 ⇒ 拒",
              bool(err_bad), "%r" % (err_bad,))

        # ---- smart_valves GET 带生效数组（回落总线）----
        sv = app._config_smart_valve_doc()
        ports = sv.get(proto.CFGK_SMART_VALVE_ITEMS_SERIAL_PORT)
        bauds = sv.get(proto.CFGK_SMART_VALVE_ITEMS_BAUDRATE)
        check("B12 smart_valves GET 带逐台生效串口/波特率数组",
              isinstance(ports, list) and isinstance(bauds, list)
              and len(ports) == n and len(bauds) == n
              and ports[0] == "COM51" and bauds[0] == cfg.serial_b.baudrate,
              "ports=%r bauds=%r" % (ports, bauds))

        # ---- [485 站号 2026-12-04] GET/SET/校验 ----
        doc = app._config_collect_doc()
        unit_keys = (
            proto.CFGK_VFD_UNIT_ID, proto.CFGK_TEMPHUM_UNIT_ID,
            proto.CFGK_TURBIDITY1_UNIT_ID, proto.CFGK_TURBIDITY2_UNIT_ID,
            proto.CFGK_FLOWMETER_UNIT_ID, proto.CFGK_DOSING_FLOW_UNIT_ID,
            proto.CFGK_DOSING_VALVE_UNIT_ID)
        check("B13 GET collect 含全部 7 个站号键且为生效值",
              all(k in doc for k in unit_keys)
              and doc.get(proto.CFGK_VFD_UNIT_ID) == cfg.device_unit("vfd")
              and doc.get(proto.CFGK_DOSING_FLOW_UNIT_ID)
              == cfg.device_unit("dosing_flow"),
              "missing=%r vfd=%s df=%s"
              % ([k for k in unit_keys if k not in doc],
                 doc.get(proto.CFGK_VFD_UNIT_ID),
                 doc.get(proto.CFGK_DOSING_FLOW_UNIT_ID)))
        app._collect_conn_dirty = False
        ch, _ = app._cfg_set_collect_key(proto.CFGK_VFD_UNIT_ID, 14)
        check("B14 SET 站号：changed=True + 置重建标记",
              ch is True and app._collect_conn_dirty is True
              and cfg.device_unit("vfd") == 14,
              "changed=%s dirty=%s unit=%s"
              % (ch, app._collect_conn_dirty, cfg.device_unit("vfd")))
        app._collect_conn_dirty = False
        ch2, _ = app._cfg_set_collect_key(proto.CFGK_VFD_UNIT_ID, 14)
        check("B14b 站号同值写回：changed=False 且不重建",
              ch2 is False and app._collect_conn_dirty is False,
              "changed=%s dirty=%s" % (ch2, app._collect_conn_dirty))
        bad_units = {
            "0": _expect_err(proto.CFGK_VFD_UNIT_ID, 0),
            "248": _expect_err(proto.CFGK_VFD_UNIT_ID, 248),
            "True": _expect_err(proto.CFGK_VFD_UNIT_ID, True),
            "字符串": _expect_err(proto.CFGK_VFD_UNIT_ID, "14"),
            "浮点": _expect_err(proto.CFGK_VFD_UNIT_ID, 14.0),
        }
        check("B15 站号非法值逐类明确拒（0/248/bool/字符串/浮点）",
              all(bad_units.values()),
              "缺文案=%r" % (sorted(k for k, v in bad_units.items()
                                    if not v),))
        app._collect_conn_dirty = False
        ch3, _ = app._cfg_set_collect_key(
            proto.CFGK_SMART_VALVE_ITEMS_UNIT, [9] * n)
        sv2 = app._config_smart_valve_doc()
        check("B16 执行器逐台站号：写入 + GET 回显数组",
              ch3 is True and app._collect_conn_dirty is True
              and sv2.get(proto.CFGK_SMART_VALVE_ITEMS_UNIT) == [9] * n,
              "changed=%s units=%r"
              % (ch3, sv2.get(proto.CFGK_SMART_VALVE_ITEMS_UNIT)))
        err_len2 = _expect_err(proto.CFGK_SMART_VALVE_ITEMS_UNIT,
                               [9] * (n + 1))
        err_bad2 = _expect_err(proto.CFGK_SMART_VALVE_ITEMS_UNIT,
                               [0] * n)
        check("B17 执行器站号数组长度/范围不符 ⇒ 明确拒",
              bool(err_len2) and bool(err_bad2),
              "%r / %r" % (err_len2, err_bad2))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ===========================================================================
#          C 段：真实 App + 真 XLink + --sim（临时端口，改参数即重建）
# ===========================================================================

def _port_open(port):
    import socket
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.settimeout(0.2)
        try:
            sock.connect(("127.0.0.1", port))
            return True
        except OSError:
            return False


async def _spin(base, log):
    cfg = _new_cfg(base)
    cfg.port = 0                      # 系统分配端口（不抢 6100/6200）
    cfg.sim_enabled = True
    cfg.storage.enabled = False
    users = auth_mod.UserStore(cfg.users_path)
    users.create_defaults()
    business = app_mod.App(cfg, log=log)
    business.build_devices()
    server = xlink.Server(0, users, log=log, require_auth=True)
    business.attach(server)
    await server.start()
    await business.start_polling()
    return cfg, business, server


def section_c_e2e():
    print("C. 真实 App + 真 XLink + --sim 端到端（连接参数改完即重建）")
    base = tempfile.mkdtemp(prefix="hsf_serial_e2e_")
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
            biz = biz_holder[0]
            c = Client("127.0.0.1", port)
            c.hello()
            ok, info = c.login("root", "root")
            if not ok:
                raise RuntimeError("root 登录失败：%s" % (info,))

            # ---- C1 GET 连接键在场 ----
            r = c.request(proto.CMD_CONFIG_GET, b"", wait=6.0)
            col = (r[1] or {}).get("collect") if r else None
            check("C1 端到端 GET collect 带连接键 + serialPorts 数组",
                  isinstance(col, dict)
                  and col.get(proto.CFGK_VFD_SERIAL_PORT)
                  and isinstance(col.get(proto.CFGK_VFD_BAUDRATE), int)
                  and col.get(proto.CFGK_ANALOG_HOST)
                  and isinstance(col.get(proto.CFGK_ANALOG_TCP_PORT), int)
                  and isinstance(col.get(proto.CFGK_SERIAL_PORTS), list),
                  "%s" % ({k: col.get(k) for k in (
                      proto.CFGK_VFD_SERIAL_PORT,
                      proto.CFGK_VFD_BAUDRATE,
                      proto.CFGK_ANALOG_HOST,
                      proto.CFGK_ANALOG_TCP_PORT)} if col else None,))

            # ---- C2 SET TCP IP/端口 ⇒ 设备对象重建后使用新地址 ----
            # [sim 下设备对象不持 host/port] 虚拟主站没有地址属性 ⇒ 断言
            # 「设备对象被重建（旧对象退役、新对象在位）」+「GET 回显新值」；
            # 真机侧 TcpMaster 由 cfg.analog.host/port 构造（B2 已锁同源）。
            old_analog = biz.analog
            r = c.request(proto.CMD_CONFIG_SET, bson.encode({
                "section": "collect",
                proto.CFGK_ANALOG_HOST: "127.0.0.9",
                proto.CFGK_ANALOG_TCP_PORT: 5502,
            }), wait=10.0)
            doc = r[1] if r else {}
            echo = (doc or {}).get("collect") or {}
            check("C2 SET 模拟量 IP/端口：ok + 回显",
                  doc.get("ok") is True
                  and echo.get(proto.CFGK_ANALOG_HOST) == "127.0.0.9"
                  and echo.get(proto.CFGK_ANALOG_TCP_PORT) == 5502,
                  "ok=%s echo=%s/%s" % (
                      doc.get("ok"), echo.get(proto.CFGK_ANALOG_HOST),
                      echo.get(proto.CFGK_ANALOG_TCP_PORT)))
            check("C3 采集栈已重建：模拟量设备对象已换新（旧对象退役）",
                  biz.analog is not None and biz.analog is not old_analog
                  and biz.analog.channels == old_analog.channels,
                  "old=%s new=%s" % (id(old_analog), id(biz.analog)))
            check("C4 重建日志留痕（采集连接参数已变更）",
                  any("采集连接参数已变更" in m for m in log),
                  "log_tail=%r" % (log[-3:],))

            # ---- C5 SET 485 串口号 ⇒ 回显 + 重建后设备仍在 ----
            r = c.request(proto.CMD_CONFIG_SET, bson.encode({
                "section": "collect",
                proto.CFGK_TURBIDITY1_SERIAL_PORT: "COM61",
                proto.CFGK_TURBIDITY1_BAUDRATE: 19200,
            }), wait=10.0)
            doc = r[1] if r else {}
            echo = (doc or {}).get("collect") or {}
            check("C5 SET 进水浊度仪串口/波特率：ok + 回显",
                  doc.get("ok") is True
                  and echo.get(proto.CFGK_TURBIDITY1_SERIAL_PORT) == "COM61"
                  and echo.get(proto.CFGK_TURBIDITY1_BAUDRATE) == 19200,
                  "ok=%s %s/%s" % (
                      doc.get("ok"),
                      echo.get(proto.CFGK_TURBIDITY1_SERIAL_PORT),
                      echo.get(proto.CFGK_TURBIDITY1_BAUDRATE)))
            check("C6 重建后两台浊度设备都还在（不因改口丢设备）",
                  isinstance(biz.turbidity, list)
                  and len(biz.turbidity) == 2,
                  "%r" % (biz.turbidity,))

            # ---- C7 同口异速整包拒 + 回滚 ----
            before_vfd = (biz.cfg.device_serial("vfd")[0],
                          biz.cfg.device_serial("vfd")[1])
            r = c.request(proto.CMD_CONFIG_SET, bson.encode({
                "section": "collect",
                # 变频器与温湿度同口（口 A），把变频器改成 9600 ⇒ 冲突
                proto.CFGK_VFD_SERIAL_PORT: before_vfd[0],
                proto.CFGK_VFD_BAUDRATE: 9600,
            }), wait=10.0)
            doc = r[1] if r else {}
            err_text = str((doc or {}).get("err") or "")
            after = (biz.cfg.device_serial("vfd")[0],
                     biz.cfg.device_serial("vfd")[1])
            check("C7 同口异速 ⇒ ok=false 且文案含「串口波特率冲突」",
                  doc.get("ok") is False and "串口波特率冲突" in err_text,
                  "ok=%s err=%r" % (doc.get("ok"), err_text))
            check("C8 冲突包整体回滚（波特率仍是旧值）",
                  after == before_vfd,
                  "before=%s after=%s" % (before_vfd, after))

            # ---- C9 智能执行器数组长度不符拒 ----
            n = len(biz.cfg.smart_valve_items)
            r = c.request(proto.CMD_CONFIG_SET, bson.encode({
                "section": "smart_valves",
                proto.CFGK_SMART_VALVE_ITEMS_SERIAL_PORT:
                    ["COM62"] * (n + 1),
            }), wait=10.0)
            doc = r[1] if r else {}
            check("C9 执行器串口数组长度不符 ⇒ ok=false（文案带台数）",
                  doc.get("ok") is False and str(n) in str(doc.get("err")),
                  "ok=%s err=%r" % (doc.get("ok"), doc.get("err")))

            # ---- C11/C12 [485 站号] 改站号生效 + 同总线重复整包拒/回滚 ----
            r = c.request(proto.CMD_CONFIG_SET, bson.encode({
                "section": "collect",
                proto.CFGK_VFD_UNIT_ID: 12,
            }), wait=10.0)
            doc = r[1] if r else {}
            echo = (doc or {}).get("collect") or {}
            check("C11 SET 搅拌泵站号=12：ok + 回显 + 设备对象已换新站号",
                  doc.get("ok") is True
                  and echo.get(proto.CFGK_VFD_UNIT_ID) == 12
                  and getattr(biz.vfd, "unit_id", None) == 12,
                  "ok=%s echo=%s vfd.unit=%s"
                  % (doc.get("ok"), echo.get(proto.CFGK_VFD_UNIT_ID),
                     getattr(biz.vfd, "unit_id", None)))
            before_th = (biz.cfg.device_unit("temphum"),
                         biz.cfg.device_unit("vfd"))
            r = c.request(proto.CMD_CONFIG_SET, bson.encode({
                "section": "collect",
                # 温湿度与搅拌泵同口（COM17）⇒ 站号改成同一个 12 应被拒
                proto.CFGK_TEMPHUM_UNIT_ID: 12,
            }), wait=10.0)
            doc = r[1] if r else {}
            after_th = (biz.cfg.device_unit("temphum"),
                        biz.cfg.device_unit("vfd"))
            check("C12 同总线站号重复 ⇒ ok=false 且文案含「站号冲突」",
                  doc.get("ok") is False
                  and "站号冲突" in str((doc or {}).get("err") or ""),
                  "ok=%s err=%r" % (doc.get("ok"), doc.get("err")))
            check("C12b 站号冲突包整体回滚（站号未被改）",
                  after_th == before_th,
                  "before=%s after=%s" % (before_th, after_th))

            # ---- C10 同值整包回写：ok 且不触发重建 ----
            r = c.request(proto.CMD_CONFIG_GET, b"", wait=6.0)
            full = dict(((r[1] or {}).get("collect") or {}))
            full["section"] = "collect"
            log_len = len(log)
            r = c.request(proto.CMD_CONFIG_SET, bson.encode(full), wait=10.0)
            doc = r[1] if r else {}
            check("C10 同值整包回写：ok=true 且不再重建采集栈",
                  doc.get("ok") is True
                  and not any("采集连接参数已变更" in m
                              for m in log[log_len:]),
                  "ok=%s new_log=%r" % (doc.get("ok"), log[log_len:]))
        except Exception:                                   # noqa: BLE001
            errors.append(traceback.format_exc())

    def run():
        # [一个 loop 跑到底] asyncio.Server 的监听 socket 绑定在**创建它的
        # loop** 上 ⇒ 不能在另一个 asyncio.run 里 stop（实测报
        # "'NoneType' object has no attribute '_stop_serving'"）。
        # 场景是同步阻塞代码（Client 是裸 socket）⇒ 放工作线程，本 loop
        # 只负责 await 它结束再收服务。
        async def main():
            cfg, business, server = await _spin(base, log.append)
            biz_holder[0] = business
            port_holder[0] = server.port
            t = threading.Thread(target=scenario, daemon=True)
            t.start()
            while t.is_alive():
                await asyncio.sleep(0.1)
            await server.stop()

        try:
            asyncio.run(main())
        except Exception:                                   # noqa: BLE001
            errors.append(traceback.format_exc())

    t = threading.Thread(target=run, daemon=True)
    t.start()
    t.join(timeout=180)
    if t.is_alive():
        check("C 端到端在 180s 内结束", False, "超时")
    for e in errors:
        check("C 场景无异常", False, e)
    shutil.rmtree(base, ignore_errors=True)


def main():
    global PASS, FAIL
    try:
        section_a_config()
        section_b_app()
        section_c_e2e()
    except Exception:                                       # noqa: BLE001
        traceback.print_exc()
    print("\n汇总：PASS %d / FAIL %d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
