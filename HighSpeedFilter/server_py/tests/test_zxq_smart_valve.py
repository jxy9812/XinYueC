# -*- coding: utf-8 -*-
"""ZXQ 调节阀（protocol="zxq" 换型协议族）服务端回归。

[接口约定（三端同步铁律，键名/寄存器面不得改名）]
  * 寄存器面（verify/zxq_probe_control.py 头部寄存器表，说明书文本
    verify/tmp_zxq_text.txt；FC03 读 / FC06 写，9600 8N1）：
      0x0000 远程/本地  RW  (!=0 远程，0 本地；上电默认本地)
      0x0001 实际阀位   RO  (读值 - 1999 = 实际阀位，单位 0.1%)
      0x0002 设定阀位   RW  (写值 = 开度% + 1999)
      0x0003 错误代码   RO  (非 0 = 故障，界面直显原码)
  * 配置面：smart_valves.items[i].protocol ∈ {"legacy"(缺省), "zxq"}；
    缺键/野值一律回 "legacy"（猜错协议会把一族执行器接错寄存器面）。
  * 快照面：0x011D 每台 "s{i}_" 前缀键 + s{i}_errorCode（int 原码，
    0=无故障；legacy 执行器没有错误码寄存器 → None，"没有这个量"与
    "错误码 0"是两件事）。客户端/网页端按本键直显「ZXQ错误码 N」。
  * 控制面：0x011E 载荷 {"index": i, "pos": 0..100}（两族共用同一命令）。
  * 报警面：错误码边沿 → TOPIC_AUTO_ALARM + alarms 表
    （source=进水调节阀，文字带原码「ZXQ错误码 N」）。

[测什么]
  A. 配置面：protocol 字段缺省 legacy / "zxq" 合法 / 野值（含坏类型）
     回 legacy / save 往返保序（含逐台 poll_ms 与 protocol 同批落盘）。
  B. 设备类（FakeMaster，只实现 read/write_single）：FC03 0x0000×4 四字
     解析（远程/实际/设定/错误码）、开度 (raw-1999)/10 夹 0..100、
     FC06 写 0x0002=1999+%×10（**每次 set_position 前先写 0x0000=1 切
     远程**，切远程失败不写目标）、stop 写 1999（ZXQ 没有"停在当前位"
     码，停止=走回全关）、0x0003!=0 报 Fault 且文字带原码、回 0 清文字、
     连续 3 拍失败才判离线（失败拍保留上一拍数据）、动作超时写 1999 +
     判 Fault（下一次 set_position 清超时）。
  C. 真实 App + --sim 端到端（自有端口 6312，不碰 6100/6200/6311）：
     protocol=zxq 一项 → 装配出 ZxqSmartValve + 虚拟总线挂
     VirtualZxqSmartValve → 0x011D 快照 s0_pos 与 s0_errorCode →
     0x011E 控制 pos=60 → 轮询到行程到位（10s 行程给 15s 超时），且
     **模型寄存器回读真的变了**（设定=2599、实际跟到 2599）→ 模型注错
     error_code=5 → TOPIC_AUTO_ALARM 帧 + alarms 表一行
     （source=进水调节阀，文字带原码）→ 快照 errorCode/text 同步 →
     错误码清 0 → 快照回 0。每个写入断言都看回读值，不只看 ok=True
     （复用上轮 sim 假成功的教训）。
  D. 虚拟模型 VirtualZxqSmartValve：寄存器读写互逆（0x0000/0x0002 写进
     去读回来同值、error_code 属性直通 0x0003）+ 墙钟行程（travel_ms 按
     真实时间推进，actual 寄存器跟随）+ <1999 写 0x0002 按 0%（停止
     同义）+ 视图外寄存器拒绝（无 FC01/FC02）+ 模型↔设备层互逆（模型
     装的字设备层解得回）。

[怎么跑]
    python -I tests/test_zxq_smart_valve.py   # 独立可跑，退出码 0/1
"""

import asyncio
import json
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

# [输出编码] 中文 Windows 默认 cp936 → 打印非 GBK 字符直接
# UnicodeEncodeError → 整套测试在打印断言时被打断（退出码还是 0，
# 看着像"跑完了"）。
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


# ===========================================================================
#                A 段：配置面（protocol 字段缺省 / 合法 / 野值 / 保序）
# ===========================================================================

def _new_cfg(base, name="x.json"):
    cfg = cfgmod.Config()
    cfg.resolve_paths(base)
    cfg.config_path = os.path.join(base, "cfg", name)
    cfg.users_path = os.path.join(base, "cfg", "users.json")
    os.makedirs(os.path.join(base, "cfg"), exist_ok=True)
    return cfg


def section_a_config():
    print("A. 配置面（protocol 字段）")
    base = tempfile.mkdtemp(prefix="hsf_zxq_cfg_")
    try:
        # ---- A1 缺省 legacy（老配置零改动不串台）----
        cfg = _new_cfg(base)
        items = cfg.smart_valve_items
        check("A1 缺省一项且 protocol=legacy（缺省口径不变）",
              len(items) == 1 and items[0].get("protocol") == "legacy",
              "%s" % (items,))
        check("A2 缺省条目 protocol 显式 legacy（缺省口径写进缺省节）",
              "protocol" in items[0],
              "keys=%s" % (sorted(items[0]),))

        # ---- A3 load：zxq 合法（归一小写）/ 缺键-野值-坏类型不落键 ----
        # [显式合法才落键] 缺协议键的老条目原样保留（消费处
        # item.get("protocol") or "legacy" 兜底 = 缺键即 legacy）——既有
        # 回归对 items 做逐键全等断言，无条件注入会破坏零回归。
        check("A2b save 成功（先落一份缺省文件再手改）", cfg.save() is True)
        with open(cfg.config_path, encoding="utf-8") as fh:
            doc = json.load(fh)
        doc["smart_valves"] = {"items": [
            {"name": "进水调节阀", "bus": "b", "unit": 6,
             "protocol": "zxq"},
            {"name": "缺键台", "bus": "b", "unit": 7},        # 缺键 → 不落键
            {"name": "野值台", "bus": "b", "unit": 8,
             "protocol": "modbus"},                            # 野值 → 丢弃
            {"name": "坏类型台", "bus": "b", "unit": 9,
             "protocol": 123},                                 # 非 str → 丢弃
            {"name": "归一台", "bus": "b", "unit": 10,
             "protocol": " ZXQ "},                             # 归一 → zxq
        ]}
        with open(cfg.config_path, "w", encoding="utf-8") as fh:
            json.dump(doc, fh, ensure_ascii=False)
        cfg2 = _new_cfg(base)
        cfg2.load()
        got_items = cfg2.smart_valve_items
        check("A3 load：zxq 留（大小写归一）/ 缺键-野值-坏类型不落 protocol 键",
              [it.get("protocol") for it in got_items]
              == ["zxq", None, None, None, "zxq"]
              and sum(1 for it in got_items if "protocol" in it) == 2,
              "%s" % ([(it.get("protocol"), "protocol" in it)
                       for it in got_items],))

        # ---- A4 save 保序（protocol 与 poll_ms 同批落盘往返一致）----
        cfg3 = _new_cfg(base)
        cfg3.smart_valves["items"] = [
            {"name": "执行器A", "bus": "a", "unit": 10, "enabled": False,
             "poll_ms": 300, "protocol": "legacy"},
            {"name": "执行器B", "bus": "b", "unit": 7, "enabled": True,
             "poll_ms": 5000, "protocol": "zxq"},
        ]
        check("A4a save 成功", cfg3.save() is True)
        cfg4 = _new_cfg(base)
        check("A4b load 成功", cfg4.load() is True)
        back = cfg4.smart_valve_items
        check("A4c 往返保序且逐键一致（含 protocol 与逐台 poll_ms）",
              back == [{"name": "执行器A", "bus": "a", "unit": 10,
                        "enabled": False, "poll_ms": 300,
                        "protocol": "legacy"},
                       {"name": "执行器B", "bus": "b", "unit": 7,
                        "enabled": True, "poll_ms": 5000,
                        "protocol": "zxq"}],
              "%s" % (back,))

        # ---- A5 缺 smart_valves 节（老配置）→ 缺省一项 legacy ----
        doc2 = {"server": {"port": 6222}}
        with open(cfg.config_path, "w", encoding="utf-8") as fh:
            json.dump(doc2, fh, ensure_ascii=False)
        cfg5 = _new_cfg(base)
        cfg5.load()
        check("A5 缺节用缺省（老配置零改动跑出 legacy 一台）",
              len(cfg5.smart_valve_items) == 1
              and cfg5.smart_valve_items[0]["protocol"] == "legacy"
              and cfg5.smart_valve_items[0]["unit"] == 6,
              "%s" % (cfg5.smart_valve_items,))

        # ---- A6 注入裸 dict（无 protocol 键）save 不炸、原样落盘（不造键）----
        cfg6 = _new_cfg(base)
        cfg6.load()
        cfg6.smart_valves["items"] = [{"name": "裸条目", "bus": "b",
                                       "unit": 11}]
        try:
            ok_save = cfg6.save() is True
        except Exception as exc:                        # noqa: BLE001
            ok_save = False
            check("A6 save 裸 dict 不抛", False, "%r" % (exc,))
        cfg7 = _new_cfg(base)
        cfg7.load()
        check("A6 裸 dict（缺 protocol 键）save 不炸且不造键（缺键即 legacy）",
              ok_save and len(cfg7.smart_valve_items) == 1
              and "protocol" not in cfg7.smart_valve_items[0],
              "%s" % (cfg7.smart_valve_items,))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ===========================================================================
#          B 段：设备类（假 master：只实现 read / write_single）
# ===========================================================================

class FakeMaster(object):
    """脚本化假 master：指哪答哪，可注入超时/写失败（规格 B 段口径）。

    [寄存器视图] regs = [远程, 实际, 设定, 错误码]（0x0000~0x0003 四字）。
    [follow] True = 写 0x0002 后实际阀位当场跟到设定值（模拟执行器走到
    位，用于到位收口）；False = 实际不动（模拟卡死，用于超时用例）。
    """

    def __init__(self):
        self.regs = [1, 1999, 1999, 0]   # 已在远程 / 0% / 0% / 无故障
        self.writes = []                  # [(fc, addr, value)]
        self.fail_times = 0               # >0 时 read 先抛这么多次超时
        self.reject_remote = False        # True = 写 0x0000 一律失败
        self.follow = False               # 写设定后实际是否跟随

    async def read(self, function, address, count, unit=None,
                   priority=False):
        if self.fail_times > 0:
            self.fail_times -= 1
            raise modbus.ModbusTimeout("假 master 注入超时")
        if function == 3 and address == 0 and count == 4:
            return list(self.regs)
        raise modbus.ModbusError("假 master 不支持 fc=%d addr=0x%04X"
                                 % (function, address))

    async def write_single(self, function, address, value, unit=None,
                           priority=False):
        if function == 6 and address == 0 and self.reject_remote:
            raise modbus.ModbusError("假 master 拒绝切远程")
        self.writes.append((function, address, value))
        if function == 6 and address == 0:
            self.regs[0] = int(value) & 0xFFFF
        elif function == 6 and address == 2:
            v = int(value) & 0xFFFF
            self.regs[2] = v
            if self.follow:
                self.regs[1] = v          # 实际当场跟到设定（瞬时到位）
        return True


def _make_dev(master=None, move_timeout_ms=20000, name="进水调节阀"):
    m = master if master is not None else FakeMaster()
    dev = devices.ZxqSmartValve(lambda: m, 6, bus="b", name=name,
                                move_timeout_ms=move_timeout_ms)
    return dev, m


def section_b_device():
    print("B. 设备类（假 master）")

    # ---- B1 FC03 0x0000×4 四字解析 + 开度换算 ----
    async def b1():
        dev, m = _make_dev()
        m.regs = [1, 2499, 2599, 0]     # 远程 / 50.0% / 60.0% / 无故障
        await dev.poll(1000)
        check("B1a 实际 2499 → 50.0（开度 = (raw-1999)/10）",
              abs(dev.pos_pct - 50.0) < 1e-9, "%.2f" % dev.pos_pct)
        check("B1b 设定 2599 → 目标 60.0", dev.target_pct == 60.0,
              "%.1f" % dev.target_pct)
        check("B1c raw/错误码/在线收口",
              dev.raw == 2499 and dev.error_code == 0 and dev.online
              and dev.last_ok_ms == 1000,
              "raw=%s err=%s online=%s" % (dev.raw, dev.error_code,
                                           dev.online))
        check("B1d 目标 60 未到（差 10 > 0.5）→ Moving",
              dev.state == proto.HsfValveState.Moving, "%s" % dev.state)
        # 夹 0..100：低于基线（说明书示例 -24.8 那类）夹 0，高于满量程夹 100
        m.regs[1] = 1751                  # (1751-1999)/10 = -24.8 → 夹 0
        await dev.poll(1001)
        check("B1e raw<1999 夹 0（负开度不解成 0 以下）",
              dev.pos_pct == 0.0, "%.2f" % dev.pos_pct)
        m.regs[1] = 3499                  # 150.0 → 夹 100
        await dev.poll(1002)
        check("B1f raw 超满量程夹 100", dev.pos_pct == 100.0,
              "%.2f" % dev.pos_pct)
        # 目标 <1999 = 无目标（-1 口径，不解成 0%）
        m.regs[1] = 2500
        m.regs[2] = 1000
        await dev.poll(1003)
        check("B1g 设定 <1999 → 目标 -1（无目标，不是 0%）",
              dev.target_pct == -1.0, "%.1f" % dev.target_pct)
    _run(b1())

    # ---- B2 FC06 写值：先切远程再写目标（每次）；stop 写 1999 ----
    async def b2():
        dev, m = _make_dev()
        ok, err = await dev.set_position(60)
        check("B2a set_position(60) 写两帧：先 0x0000=1 再 0x0002=2599",
              ok and m.writes[-2:] == [(6, 0, 1), (6, 2, 2599)],
              "%s" % (m.writes,))
        ok, err = await dev.set_position(0)
        check("B2b set_position(0) 写 1999（0% 目标）",
              ok and m.writes[-1] == (6, 2, 1999), "%s" % (m.writes[-1],))
        ok, err = await dev.set_position(150)     # 越界夹 100
        check("B2c 开度 >100 夹 100 → 写 2999",
              ok and m.writes[-1] == (6, 2, 2999), "%s" % (m.writes[-1],))
        check("B2d 首次（未 poll）保守写 0x0000=1（本地/未知不可装成功）",
              m.writes[0] == (6, 0, 1), "%s" % (m.writes[:2],))
        n_before = len(m.writes)
        ok, err = await dev.stop()
        check("B2e stop() 写 1999（ZXQ 停止=走回全关）且只一帧",
              ok and m.writes[-1] == (6, 2, 1999)
              and len(m.writes) == n_before + 1,
              "%s" % (m.writes[n_before:],))
    _run(b2())

    # ---- B2-省帧 已在远程⇒只写一帧；本地⇒仍写两帧（2026-12-09）----
    async def b2_skip():
        # 已在远程（poll 读到 regs[0]=1）⇒ 跳过切远程帧，只写目标
        dev, m = _make_dev()
        m.regs = [1, 1999, 1999, 0]        # 远程
        await dev.poll(1000)
        n = len(m.writes)                   # poll 不写
        ok, err = await dev.set_position(60)
        check("B2-省帧1 已在远程⇒只写目标一帧（无 0x0000 帧，延迟减半）",
              ok and m.writes[n:] == [(6, 2, 2599)],
              "%s" % (m.writes[n:],))
        # 本地（poll 读到 regs[0]=0）⇒ 保守仍写切远程帧
        dev2, m2 = _make_dev()
        m2.regs = [0, 1999, 1999, 0]       # 本地
        await dev2.poll(1000)
        n2 = len(m2.writes)
        ok2, err2 = await dev2.set_position(60)
        check("B2-省帧2 本地⇒仍写切远程+目标两帧（fail-closed）",
              ok2 and m2.writes[n2:] == [(6, 0, 1), (6, 2, 2599)],
              "%s" % (m2.writes[n2:],))
        # 切远程帧被拒 ⇒ 目标帧不发（本地态写目标无效，不能装成功）
        dev3, m3 = _make_dev()
        m3.regs = [0, 1999, 1999, 0]       # 本地
        await dev3.poll(1000)
        m3.reject_remote = True
        n3 = len(m3.writes)
        ok3, err3 = await dev3.set_position(60)
        check("B2-省帧3 本地且切远程失败⇒目标帧不发（不装成功）",
              ok3 is False and len(m3.writes) == n3,
              "ok=%s writes=%s" % (ok3, m3.writes[n3:]))
    _run(b2_skip())

    # ---- B2b 切远程失败 → fail-closed：不写目标、不装"下发成功" ----
    async def b2b():
        dev, m = _make_dev()
        m.reject_remote = True
        ok, err = await dev.set_position(60)
        target_writes = [w for w in m.writes if w[1] == 0x0002]
        check("B2b-1 切远程失败 → (False, 切远程失败) 且目标帧没发",
              ok is False and "切远程" in str(err) and not target_writes,
              "ok=%s err=%r writes=%s" % (ok, err, m.writes))
        check("B2b-2 失败不记在途命令（不判超时）",
              dev._cmd_active is False and dev._cmd_target is None,
              "active=%s target=%s" % (dev._cmd_active, dev._cmd_target))
    _run(b2b())

    # ---- B3 到位收口：实际跟到设定 → 不再判超时 ----
    async def b3():
        dev, m = _make_dev()
        m.follow = True
        await dev.set_position(60)
        await dev.poll(1000)              # 实际已到 2599 → 60.0%
        check("B3 到位（|pos-目标|≤0.5）→ 在途收口 + Open 中间位",
              dev._cmd_active is False
              and dev.state == proto.HsfValveState.Open
              and "中间位" in dev.text,
              "active=%s state=%s text=%r"
              % (dev._cmd_active, dev.state, dev.text))
    _run(b3())

    # ---- B4 错误码：0x0003!=0 → Fault 带原码；回 0 清文字 ----
    async def b4():
        dev, m = _make_dev()
        m.regs = [1, 2500, 2599, 5]       # 错误码 5
        await dev.poll(1000)
        check("B4a 错误码 5 → state=Fault + 文字带原码「ZXQ错误码 5」",
              dev.state == proto.HsfValveState.Fault
              and dev.fault_text == "ZXQ错误码 5" and dev.text == dev.fault_text
              and dev.error_code == 5,
              "state=%s fault=%r err=%s"
              % (dev.state, dev.fault_text, dev.error_code))
        health = dev.health(1000, 5000)
        check("B4b 健康档 = FAULT + 原码文字",
              health[0] == proto.HEALTH_FAULT and "ZXQ错误码 5" in health[3],
              "%s" % (health,))
        m.regs[3] = 0                     # 设备侧故障复位
        m.regs[2] = 2500                  # 目标=当前位（不动），纯看故障清场
        await dev.poll(1100)
        check("B4c 错误码回 0 → 文字清空、状态按开度恢复正常",
              dev.fault_text == "" and dev.error_code == 0
              and dev.state != proto.HsfValveState.Fault
              and dev.text == "中间位 50.1%",
              "fault=%r state=%s text=%r"
              % (dev.fault_text, dev.state, dev.text))
    _run(b4())

    # ---- B5 离线 fail streak：连续 3 拍才掉线，失败拍保留上一拍 ----
    async def b5():
        dev, m = _make_dev()
        m.regs[1] = 2400                  # 40.1%
        await dev.poll(1000)
        last_pos = dev.pos_pct
        m.fail_times = 1
        try:
            await dev.poll(1100)
        except modbus.ModbusError:
            pass
        check("B5a 第 1 拍失败仍在线且保留上一拍数据",
              dev.online and dev.pos_pct == last_pos,
              "online=%s pos=%.1f" % (dev.online, dev.pos_pct))
        m.fail_times = 1
        try:
            await dev.poll(1200)
        except modbus.ModbusError:
            pass
        check("B5b 第 2 拍失败仍在线", dev.online is True)
        m.fail_times = 1
        try:
            await dev.poll(1300)
        except modbus.ModbusError:
            pass
        check("B5c 第 3 拍失败判离线", dev.online is False)
        health = dev.health(1300, 5000)
        check("B5d 离线健康 = OFFLINE/从站失联",
              health[0] == proto.HEALTH_OFFLINE and health[3] == "从站失联",
              "%s" % (health,))
    _run(b5())

    # ---- B6 命令超时：写 1999 + 判故障；下一次 set_position 清超时 ----
    async def b6():
        dev, m = _make_dev(move_timeout_ms=20000)
        ok, _ = await dev.set_position(100)
        check("B6a 下发成功且目标已记（在途命令开表）",
              ok and dev.target_pct == 100.0 and dev._cmd_active)
        dev.move_timeout_ms = 50            # 直接改属性（绕构造钳位 1000）
        m.follow = False                    # 位置卡死不动
        base_ms = dev._cmd_at
        await dev.poll(base_ms + 2000)
        check("B6b 超时 → 写 1999（停到 0%，ZXQ 停止口径）",
              m.writes[-1] == (6, 2, 1999), "%s" % (m.writes[-1],))
        check("B6c 超时 → state=Fault + 文案「动作超时（未到位）」",
              dev.state == proto.HsfValveState.Fault
              and dev.text == "动作超时（未到位）",
              "state=%s text=%r" % (dev.state, dev.text))
        check("B6d 超时健康 = FAULT", dev.health(
            base_ms + 2000, 5000)[0] == proto.HEALTH_FAULT)
        ok, _ = await dev.set_position(30)
        check("B6e 下一次 set_position 清超时（重新计时）",
              ok and dev.fault_text == "" and dev._cmd_active
              and dev._cmd_target == 30.0,
              "fault=%r target=%s" % (dev.fault_text, dev._cmd_target))
        m.follow = True
        m.regs[1] = 2299                    # 30.1% 已到位
        await dev.poll(dev._cmd_at + 2000)
        check("B6f 到位收口（不再判超时、状态恢复）",
              dev._cmd_active is False
              and dev.state != proto.HsfValveState.Fault,
              "active=%s state=%s" % (dev._cmd_active, dev.state))
    _run(b6())

    # ---- B7 健康面：从未上线 OFFLINE / 新鲜 OK / 过期 STALE ----
    async def b7():
        dev, m = _make_dev()
        check("B7a 从未上线 → OFFLINE/从站失联",
              dev.health(0, 5000)[0] == proto.HEALTH_OFFLINE
              and dev.health(0, 5000)[3] == "从站失联")
        m.regs[1] = 2400
        await dev.poll(1000)
        check("B7b 新鲜 → OK", dev.health(1100, 5000)[0] == proto.HEALTH_OK)
        check("B7c 过期 → STALE/无有效数据",
              dev.health(1000 + 6000, 5000)[0] == proto.HEALTH_STALE
              and dev.health(1000 + 6000, 5000)[3] == "无有效数据")
    _run(b7())

    # ---- B8 容差 1.0 + 故障期冻结计时（2026-12-15 实锅补齐）----
    # [用户口径] 到位容差 1.0（「容差在 1% 以内」）；错误码故障期间**冻结**
    # 在途命令计时（故障拍只置 Fault/文字，阀保持原位、_cmd_at 顺延），
    # 错误码回 0 后继续走完剩余行程；只有无故障状态下的真实超时才写 1999。
    # 此前 B6 只测"无故障卡死 → 超时写 1999"，故障期冻结/容差边界没有用例。
    async def b8():
        # ---- 容差边界：差 0.6（≤1.0）→ 到位收口；差 1.1 → 仍未到位 ----
        dev, m = _make_dev(move_timeout_ms=20000)
        m.regs = [1, 1999, 1999, 0]
        await dev.poll(900)
        ok, _ = await dev.set_position(60)
        m.follow = False
        m.regs[1] = 2593                  # 59.4%（差 0.6 ≤ 1.0 → 到位）
        await dev.poll(1000)
        check("B8a 容差 1.0：差 0.6（59.4 vs 60）判到位（在途收口）",
              ok and dev._cmd_active is False
              and dev.state != proto.HsfValveState.Fault,
              "active=%s pos=%.1f state=%s" % (dev._cmd_active, dev.pos_pct,
                                              dev.state))
        dev2, m2 = _make_dev(move_timeout_ms=20000)
        m2.regs = [1, 1999, 1999, 0]
        await dev2.poll(900)
        ok2, _ = await dev2.set_position(60)
        m2.follow = False
        m2.regs[1] = 2588                  # 58.9%（差 1.1 > 1.0 → 未到位）
        await dev2.poll(1000)
        check("B8b 容差 1.0：差 1.1（58.9 vs 60）仍未到位（不放过真卡位）",
              ok2 and dev2._cmd_active is True,
              "active=%s pos=%.1f" % (dev2._cmd_active, dev2.pos_pct))
        # ---- 故障期冻结：命令在途 + 错误码 16 持续 60s（> 超时）→ 不写 1999 ----
        dev3, m3 = _make_dev(move_timeout_ms=1000)
        m3.regs = [1, 1999, 1999, 0]
        await dev3.poll(1000)
        ok3, _ = await dev3.set_position(60)
        m3.follow = False
        m3.regs[3] = 16                    # 错误码 16（现场款）
        n_w = len(m3.writes)
        await dev3.poll(1100)              # 故障拍：只置 Fault，顺延计时
        check("B8c 故障拍：state=Fault + 文案带原码，不写 1999",
              ok3 and dev3.state == proto.HsfValveState.Fault
              and "ZXQ错误码 16" in dev3.fault_text
              and len(m3.writes) == n_w,
              "writes=%s state=%s fault=%r"
              % (m3.writes[n_w:], dev3.state, dev3.fault_text))
        # 连续故障拍持续 60s（超时 1s 的 60 倍）→ 仍不能触发超时写 1999
        for k in range(2, 8):
            await dev3.poll(1100 + (k - 1) * 10000)
        check("B8d 故障持续 60s：在途命令计时被冻结（不写 1999、仍 Fault）",
              len(m3.writes) == n_w
              and dev3.state == proto.HsfValveState.Fault
              and dev3._cmd_active is True,
              "writes=%s active=%s state=%s"
              % (m3.writes[n_w:], dev3._cmd_active, dev3.state))
        # 撤码（错误码回 0）：阀继续走完剩余行程（不因故障期触发超时）
        m3.regs[3] = 0
        m3.regs[1] = 2599                  # 到 60%
        await dev3.poll(1100 + 7 * 10000)
        check("B8e 撤码：错误码回 0 → 出 Fault，到位收口（不判超时）",
              dev3.error_code == 0
              and dev3.state != proto.HsfValveState.Fault
              and dev3._cmd_active is False,
              "err=%s state=%s active=%s"
              % (dev3.error_code, dev3.state, dev3._cmd_active))
        # 对照：**无故障**卡死超时仍写 1999 判 Fault（冻结没破坏真超时）
        dev4, m4 = _make_dev(move_timeout_ms=1000)
        await dev4.poll(1000)
        ok4, _ = await dev4.set_position(60)
        m4.follow = False
        await dev4.poll(dev4._cmd_at + 2000)
        check("B8f 对照：无故障卡死超时 → 仍写 1999 + Fault（冻结不破坏超时）",
              ok4 and m4.writes[-1:] == [(6, 2, 1999)]
              and dev4.state == proto.HsfValveState.Fault,
              "writes=%s state=%s" % (m4.writes[-1:], dev4.state))
        # 容差常量静态钉死 1.0（曾试 3.0 被用户纠正回 1.0）
        check("B8g ARRIVED_EPS == 1.0（用户拍板「容差在 1% 以内」）",
              devices.ZxqSmartValve.ARRIVED_EPS == 1.0,
              "%s" % devices.ZxqSmartValve.ARRIVED_EPS)
    _run(b8())


# ===========================================================================
#          C 段：真实 App + --sim 端到端（自有端口 6312）
# ===========================================================================

SIM_PORT = 6312
ZXQ_ITEM = {"name": "进水调节阀", "bus": "b", "unit": 6, "enabled": True,
            "poll_ms": 500, "protocol": "zxq"}


async def _spin(base, log, port=SIM_PORT):
    """起一份**真实装配**的 sim 服务端（protocol=zxq 一项；缺省 10s 行程）。"""
    cfg = _new_cfg(base, "zxq_valve.json")
    cfg.port = port
    cfg.sim_enabled = True
    cfg.smart_valves["items"] = [dict(ZXQ_ITEM)]
    # 行程用缺省 10000（C 段口径：10s 行程给 15s 超时）。
    cfg.storage.enabled = False            # e2e 不落盘
    users = auth_mod.UserStore(cfg.users_path)
    users.create_defaults()
    business = app_mod.App(cfg, log=log)
    business.build_devices()               # Virtual* 全真装配（同 __main__）
    server = xlink.Server(cfg.port, users, log=log, require_auth=True)
    business.attach(server)
    await server.start()
    await business.start_polling()
    return cfg, business, server


def _sv_doc(doc, index):
    """从快照文档取第 index 台的键面（缺键返回 None，不编造）。"""
    prefix = proto.SV_KEY_PREFIX_FMT % index
    out = {}
    for key in (proto.SV_KEY_NAME, proto.SV_KEY_ONLINE, proto.SV_KEY_READY,
                proto.SV_KEY_POS, proto.SV_KEY_TARGET, proto.SV_KEY_STATE,
                proto.SV_KEY_TEXT, proto.SV_KEY_UNIT, proto.SV_KEY_BUS,
                proto.SV_KEY_RAW, "errorCode"):
        out[key] = doc.get(prefix + key)
    return out


def section_c_e2e():
    print("C. 真实 App + --sim 端到端（端口 %d）" % SIM_PORT)
    base = tempfile.mkdtemp(prefix="hsf_zxq_e2e_")
    log = []

    def scenario(errors, port_holder, holder):
        try:
            port = port_holder[0]
            deadline = time.time() + 10
            while time.time() < deadline and not _port_open(port):
                time.sleep(0.1)
            c = Client("127.0.0.1", port)
            c.hello()
            ok, info = c.login("root", "root")
            if not ok:
                raise RuntimeError("root 登录失败：%s" % (info,))
            # ---- 快照：count>=1 且首台在线/就绪 + 两个 ZXQ 键都在 ----
            r = c.request(proto.CMD_SMART_VALVE_SNAPSHOT, b"", wait=6.0)
            if not r:
                raise RuntimeError("0x011D 快照无应答")
            doc = r[1]
            check("C1 快照 count>=1",
                  doc.get(proto.KEY_SV_COUNT, 0) >= 1,
                  "%s" % doc.get(proto.KEY_SV_COUNT))
            s0 = _sv_doc(doc, 0)
            check("C2 首台在线/就绪/0 位起步",
                  s0.get(proto.SV_KEY_ONLINE) is True
                  and s0.get(proto.SV_KEY_READY) is True
                  and (s0.get(proto.SV_KEY_POS) or 0) <= 0.5,
                  "%s" % (s0,))
            check("C3 s0_errorCode 键在且 = 0（int 原码，非 bool/None）",
                  isinstance(s0.get("errorCode"), int)
                  and not isinstance(s0.get("errorCode"), bool)
                  and s0.get("errorCode") == 0,
                  "errorCode=%r" % (s0.get("errorCode"),))
            check("C3b s0_pos 键在（0x011D 快照面）",
                  isinstance(s0.get(proto.SV_KEY_POS), (int, float)),
                  "pos=%r" % (s0.get(proto.SV_KEY_POS),))
            check("C4 首台名/站号/总线与配置一致（进水调节阀 · 路 B · 站 6）",
                  s0.get(proto.SV_KEY_NAME) == "进水调节阀"
                  and s0.get(proto.SV_KEY_UNIT) == 6
                  and s0.get(proto.SV_KEY_BUS) == "b", "%s" % (s0,))
            # ---- 周期推送：订阅后等一拍（两主题都要）----
            c._send(proto.MSGCLASS_SUBSCRIBE,
                    proto.TOPIC_SMART_VALVE_STATUS & 0xFFFF,
                    proto.DATATYPE_RAW,
                    proto.pack_topic(proto.TOPIC_SMART_VALVE_STATUS))
            c._send(proto.MSGCLASS_SUBSCRIBE,
                    proto.TOPIC_AUTO_ALARM & 0xFFFF, proto.DATATYPE_RAW,
                    proto.pack_topic(proto.TOPIC_AUTO_ALARM))
            push_seen = False
            deadline = time.time() + 3.0
            while time.time() < deadline and not push_seen:
                c.pump(0.1)
                for (topic, pdoc, _ts) in c.publishes:
                    if topic == proto.TOPIC_SMART_VALVE_STATUS \
                            and pdoc.get(proto.KEY_SV_COUNT, 0) >= 1:
                        push_seen = True
            check("C5 主题推送一帧全量（TOPIC_SMART_VALVE_STATUS）",
                  push_seen)
            # ---- 控制：pos=60（0x011E，两族共用同一命令面）----
            r = c.request(proto.CMD_SMART_VALVE_CONTROL, bson.encode(
                {"index": 0, proto.SV_KEY_POS_REQ: 60}), wait=6.0)
            if not r:
                raise RuntimeError("0x011E 控制无应答")
            rdoc = r[1]
            check("C6 控制应答 ok",
                  rdoc.get(proto.KEY_OK) is True, "%s" % rdoc.get("err"))
            s0 = _sv_doc(rdoc, 0)
            check("C7 控制应答带全量快照且目标=60",
                  rdoc.get(proto.KEY_SV_COUNT, 0) >= 1
                  and abs((s0.get(proto.SV_KEY_TARGET) or -9) - 60.0) < 0.05,
                  "target=%s" % s0.get(proto.SV_KEY_TARGET))
            # ---- 轮询直到 pos 接近 60（10s 行程给 15s 超时）----
            # [回读值真变了] pos 是服务端用 FC03 0x0001 真读出来的：控制
            # 帧回 ok 但设定寄存器没真写的话，pos 永远停在 0。
            pos = None
            deadline = time.time() + 15.0
            while time.time() < deadline:
                c.pump(0.05)
                rr = c.request(proto.CMD_SMART_VALVE_SNAPSHOT, b"", wait=3.0)
                if rr and isinstance(rr[1], dict) \
                        and rr[1].get(proto.KEY_SV_COUNT, 0) >= 1:
                    s0 = _sv_doc(rr[1], 0)
                    pos = s0.get(proto.SV_KEY_POS)
                    if pos is not None and abs(float(pos) - 60.0) <= 0.5:
                        break
                time.sleep(0.2)
            check("C8 行程到位（pos 接近 60，10s 行程 15s 内）",
                  pos is not None and abs(float(pos) - 60.0) <= 0.5,
                  "pos=%s" % pos)
            # ---- 到位后的状态面（再取一拍最终快照）----
            rr = c.request(proto.CMD_SMART_VALVE_SNAPSHOT, b"", wait=6.0)
            s0 = _sv_doc(rr[1], 0) if rr else {}
            check("C9 到位后 online/pos/target/state 齐全",
                  s0.get(proto.SV_KEY_ONLINE) is True
                  and abs((s0.get(proto.SV_KEY_POS) or -1) - 60.0) <= 0.5
                  and abs((s0.get(proto.SV_KEY_TARGET) or -1) - 60.0) <= 0.5
                  and s0.get(proto.SV_KEY_STATE) in (
                      int(proto.HsfValveState.Open),
                      int(proto.HsfValveState.Moving)),
                  "%s" % (s0,))
            check("C9b 健康态文字不带错误码（基线干净）",
                  "ZXQ错误码" not in str(s0.get(proto.SV_KEY_TEXT) or ""),
                  "text=%r" % (s0.get(proto.SV_KEY_TEXT),))
            # ---- 注入故障：模型 0x0003 错误码置 5（测试注错直接改属性）----
            model = holder.get("model")
            if model is None:
                raise RuntimeError("模型引用未就绪（async 侧装配自检失败）")
            holder["store_seen"].wait(5.0)   # 等 async 侧把入库记录器挂好
            model.error_code = 5
            # ---- 报警帧：TOPIC_AUTO_ALARM，文字带原码 ----
            alarm = None
            deadline = time.time() + 8.0
            while time.time() < deadline and alarm is None:
                c.pump(0.1)
                rr = c.request(proto.CMD_SMART_VALVE_SNAPSHOT, b"", wait=3.0)
                for (topic, adoc, _ts) in c.publishes:
                    if topic == proto.TOPIC_AUTO_ALARM \
                            and "ZXQ错误码 5" in str(adoc.get("text") or ""):
                        alarm = adoc
                time.sleep(0.1)
            check("C10 故障边沿 → TOPIC_AUTO_ALARM 帧（kind=设备故障 + "
                  "dev=9 + 文字带原码）",
                  alarm is not None
                  and alarm.get("kind") == proto.AUTO_ALARM_DEVICE_FAULT
                  and alarm.get(proto.KEY_AUTOALARM_DEV)
                  == proto.KIND_SMART_VALVE
                  and "ZXQ错误码 5" in str(alarm.get("text")),
                  "%r" % (alarm,))
            # ---- 快照面同步：errorCode=5 + state=Fault + text 带原码 ----
            rr = c.request(proto.CMD_SMART_VALVE_SNAPSHOT, b"", wait=6.0)
            s0 = _sv_doc(rr[1], 0) if rr else {}
            check("C11 快照 s0_errorCode=5（原码上帧）+ state=Fault",
                  s0.get("errorCode") == 5
                  and s0.get(proto.SV_KEY_STATE)
                  == int(proto.HsfValveState.Fault),
                  "%s" % (s0,))
            check("C12 快照文字带原码「ZXQ错误码 5」",
                  "ZXQ错误码 5" in str(s0.get(proto.SV_KEY_TEXT) or ""),
                  "text=%r" % (s0.get(proto.SV_KEY_TEXT),))
            # ---- alarms 表一行：source=进水调节阀 + 文字带原码 ----
            # [记录器收到的是真表流] 健康边沿（恢复正常/数据过期/离线）也
            # 走 insert_alarm → 按文字与来源过滤出本用例那条故障行。
            def _zxq_rows():
                return [r for r in holder["store_rows"]
                        if r[1] == "进水调节阀"
                        and "ZXQ错误码 5" in str(r[2])]
            deadline = time.time() + 3.0
            while time.time() < deadline and not _zxq_rows():
                time.sleep(0.1)
            rows = _zxq_rows()
            check("C13 alarms 表一行：kind=device + source=进水调节阀 + "
                  "dev=9 + 文字带原码",
                  len(rows) == 1
                  and rows[0][0] == "device"
                  and rows[0][3] == proto.KIND_SMART_VALVE,
                  "%r" % (rows,))
            # ---- 错误码清 0：快照回 0、状态出 Fault、文字清 ----
            model.error_code = 0
            cleared = False
            s0 = {}
            deadline = time.time() + 6.0
            while time.time() < deadline and not cleared:
                c.pump(0.05)
                rr = c.request(proto.CMD_SMART_VALVE_SNAPSHOT, b"", wait=3.0)
                if rr and isinstance(rr[1], dict):
                    s0 = _sv_doc(rr[1], 0)
                    cleared = (s0.get("errorCode") == 0
                               and s0.get(proto.SV_KEY_STATE)
                               != int(proto.HsfValveState.Fault)
                               and "ZXQ错误码"
                               not in str(s0.get(proto.SV_KEY_TEXT) or ""))
                time.sleep(0.2)
            check("C14 错误码清 0 → 快照 errorCode=0 + 出 Fault + 文字清",
                  cleared, "%s" % (s0,))
            c.close()
        except Exception as exc:                    # noqa: BLE001
            errors.append("%s\n%s" % (exc, traceback.format_exc()))

    async def main():
        cfg, business, server = await _spin(base, log.append)
        errors = []
        port_holder = [server.port]
        holder = {"model": None, "store_rows": [],
                  "store_seen": threading.Event()}
        # [入库记录器] 挂在真实 store 上（真 watcher + 真发布链路的落库口），
        # 只把调用记下来，不写临时库。必须在事件循环侧挂（防并发撕裂）。
        def _record_alarm(kind, source, text, now_ms=None, dev=None):
            # [时间戳取证 2026-12-09] 偶发双报的定位数据：C13 红时看两条
            # 的间隔即可判"边沿抖动"（间隔 > 1 拍）还是"同拍双写"。
            holder["store_rows"].append((kind, source, text, dev,
                                         round(time.monotonic(), 3)))
            return True

        # ---- 装配自检（协议族按 cfg 条目二选一）----
        sv_dev = (business.smart_valves[0]
                  if business.smart_valves else None)
        check("C0 装配：protocol=zxq 项建成 ZxqSmartValve",
              isinstance(sv_dev, devices.ZxqSmartValve),
              "%s" % type(sv_dev).__name__)
        # ---- 等首拍轮询把 master 懒建出来，再把模型引用递给场景线程 ----
        deadline = time.time() + 5.0
        while time.time() < deadline and holder["model"] is None:
            mst = getattr(sv_dev, "_master", None)
            mdl = mst.models.get(6) if mst is not None else None
            if isinstance(mdl, virtualdev.VirtualZxqSmartValve):
                holder["model"] = mdl
                break
            await asyncio.sleep(0.05)
        check("C0-2 sim：虚拟 ZXQ 模型挂在 路 B 站 6",
              isinstance(holder["model"], virtualdev.VirtualZxqSmartValve),
              "model=%s" % type(holder["model"]).__name__)
        business.store.insert_alarm = _record_alarm
        holder["store_seen"].set()
        thread = threading.Thread(
            target=scenario, args=(errors, port_holder, holder),
            name="zxq-valve-e2e")
        thread.start()
        while thread.is_alive():
            await asyncio.sleep(0.02)
        thread.join()
        # ---- 收尾：模型寄存器回读（写入路径真的落到寄存器）----
        model = holder["model"]
        if model is not None:
            # [30s 自愈门 2026-12-17] 故障只持续数秒（<30s）即撤码 ⇒ 边沿
            # 只报警不锁存、不停设备：进水调节阀设定寄存器保持 60% 目标，
            # **不该**被全停写回 1999（0%）。C6~C8 已把 60% 真写进寄存器，
            # 这里锁"自愈故障不误停机"——回读值不是 ok=True 的空应答。
            await asyncio.sleep(1.0)
            regs = model.read(3, 0, 4)
            setting_raw = regs[2] if regs else None
            check("C15 故障 <30s 自愈：不锁存不停机，0x0002 保持 60% 目标"
                  "（非 1999）",
                  setting_raw is not None and setting_raw != 1999,
                  "setting_raw=%s" % (setting_raw,))
            regs = model.read(3, 0, 4)
            check("C16 模型寄存器面：error_code 属性与 0x0003 一致",
                  regs[3] == model.error_code,
                  "regs=%s attr=%s" % (regs, model.error_code))
        await business.stop_polling()
        await server.stop()
        if errors:
            raise RuntimeError(errors[0])

    try:
        asyncio.run(main())
    finally:
        shutil.rmtree(base, ignore_errors=True)


def _port_open(port):
    import socket
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.settimeout(0.2)
        try:
            sock.connect(("127.0.0.1", port))
            return True
        except OSError:
            return False


# ===========================================================================
#          D 段：虚拟模型（寄存器读写互逆 + 墙钟行程）
# ===========================================================================

def section_d_virtual_model():
    print("D. 虚拟模型 VirtualZxqSmartValve（互逆 + 墙钟行程）")

    # ---- D1 寄存器读写互逆 ----
    def d1():
        model = virtualdev.VirtualZxqSmartValve(unit=6, travel_ms=1000)
        check("D1a wants_poll_clock=True（墙钟节拍声明）",
              model.wants_poll_clock is True)
        model.write_single(6, 0, 1)       # 切远程
        regs = model.read(3, 0, 4)
        check("D1b 0x0000 写 1 → 读回 1（远程位互逆）", regs[0] == 1,
              "%s" % (regs,))
        model.write_single(6, 2, 2599)    # 设定 60%
        regs = model.read(3, 0, 4)
        check("D1c 0x0002 写 2599 → 四字读回 [远程, 实际, 设定, 错误码]",
              regs[2] == 2599 and regs[0] == 1
              and model.target == 60.0,
              "regs=%s target=%.1f" % (regs, model.target))
        check("D1d 单寄存器读同值（FC03 0x0002×1）",
              model.read(3, 2, 1) == [2599],
              "%s" % (model.read(3, 2, 1),))
        model.error_code = 7              # 测试注错直接改属性（模型口径）
        regs = model.read(3, 0, 4)
        check("D1e error_code 属性直通 0x0003",
              regs[3] == 7 and model.read(3, 3, 1) == [7],
              "regs=%s single=%s" % (regs, model.read(3, 3, 1)))
    d1()

    # ---- D2 墙钟行程：写目标 → 实际寄存器按真实时间跟到 ----
    def d2():
        model = virtualdev.VirtualZxqSmartValve(unit=6, travel_ms=1000)
        model.write_single(6, 2, 2599)    # 目标 60%
        deadline = time.monotonic() + 3.0
        while time.monotonic() < deadline and model.pos < 59.5:
            model.on_access()
            time.sleep(0.01)
        check("D2a 行程到位（travel 1s，目标 60%，墙钟推进）",
              abs(model.pos - 60.0) < 0.5, "%.2f" % model.pos)
        raw_actual = model.read(3, 1, 1)[0]
        check("D2b 实际寄存器 0x0001 跟到 1999+600（互逆回读）",
              abs(raw_actual - 2599) <= 5,
              "raw=%d pos=%.2f" % (raw_actual, model.pos))
        # <1999 写 0x0002 = 0%（ZXQ 停止与 0% 同义；模型与设备类同口径）
        model.write_single(6, 2, 1000)
        check("D2c <1999 写设定 → target=0（停止=走回全关）",
              model.target == 0.0, "%.1f" % model.target)
    d2()

    # ---- D3 视图外寄存器拒绝（ZXQ 只有 FC03 四字 / FC06 两址）----
    def d3():
        model = virtualdev.VirtualZxqSmartValve(unit=6, travel_ms=1000)
        rejects = [
            ("FC01 40bit（legacy 视图）不在 ZXQ 视图",
             lambda: model.read(1, 0, 40)),
            ("FC02 故障位图不在 ZXQ 视图", lambda: model.read(2, 0, 24)),
            ("FC03 窗口越界（addr=4）", lambda: model.read(3, 4, 1)),
            ("FC06 写 0x0001（legacy 目标寄存器）",
             lambda: model.write_single(6, 1, 2499)),
        ]
        for tag, fn in rejects:
            exc_got = None
            try:
                fn()
            except Exception as exc:                    # noqa: BLE001
                exc_got = exc
            check("D3 %s → KeyError（视图面锁死）" % tag,
                  isinstance(exc_got, KeyError),
                  "exc=%r" % (exc_got,))
    d3()

    # ---- D4 模型↔设备层互逆：模型装的字设备层解得回 ----
    async def d4():
        model = virtualdev.VirtualZxqSmartValve(unit=6, travel_ms=1000)
        model.pos = 40.0
        model.target = 40.0

        class _ModelMaster(object):
            """把模型 FC03 四字直接当 master 应答（不带总线壳）。"""

            async def read(self, function, address, count, unit=None,
                   priority=False):
                if function == 3 and address == 0 and count == 4:
                    return list(model.read(3, 0, 4))
                raise modbus.ModbusError("不支持 fc=%d" % function)

            async def write_single(self, function, address, value,
                                   unit=None, priority=False):
                model.write_single(function, address, value)
                return True

        dev, _m = _make_dev(master=_ModelMaster())
        await dev.poll(0)
        check("D4a 模型 40% 打包 → 设备层解出 40%（互逆）",
              abs(dev.pos_pct - 40.0) < 0.05
              and dev.state == proto.HsfValveState.Open,
              "%.2f/%s" % (dev.pos_pct, dev.state))
        check("D4b 模型无故障 → 设备层错误码 0、非 Fault",
              dev.error_code == 0
              and dev.state != proto.HsfValveState.Fault)
        model.error_code = 3
        await dev.poll(1)
        check("D4c 模型注错 3 → 设备层 Fault + 原码文字",
              dev.state == proto.HsfValveState.Fault
              and dev.fault_text == "ZXQ错误码 3",
              "state=%s fault=%r" % (dev.state, dev.fault_text))
        # 写互逆：设备层 set_position 写下的值模型收得到（设定寄存器同源）
        ok, _err = await dev.set_position(70)
        check("D4d 设备层 set_position(70) → 模型 target=70（写互逆）",
              ok and abs(model.target - 70.0) < 1e-9,
              "ok=%s target=%.1f" % (ok, model.target))
    _run(d4())


# ===========================================================================
#                                  main
# ===========================================================================

def main():
    print("=" * 70)
    print("  ZXQ 调节阀（protocol=zxq 换型协议族）服务端回归")
    print("=" * 70)
    section_a_config()
    section_b_device()
    section_c_e2e()
    section_d_virtual_model()
    print("\n汇总：PASS %d / FAIL %d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
