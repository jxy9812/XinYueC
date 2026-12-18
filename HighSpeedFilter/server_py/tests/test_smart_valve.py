# -*- coding: utf-8 -*-
"""智能执行器（精小型一体化执行器，485 Modbus-RTU 阀位式）服务端回归。

[测什么]
  A. 配置面：smart_valves 节缺省（智能执行器1 · 路 B · 站 6 · 逐台周期
     500）/ load/save 往返保序（含逐台 poll_ms）/ 非法 bus/unit/poll/
     move/stale 回缺省 / **逐台周期不回落全组键** / sim 行程旋钮。
  B. 设备类（假 master，只实现 read/write_single——规格 B 段口径）：
     FC01 5 字节紧凑块大端解析（0x09C3→50.0）、FC06 写 2499/1999/1000、
     停止语义（<1999 才是停，且停后无在途命令）、离线 fail streak
     （连续 3 拍才掉线）、故障位文字（FC02）、命令超时写停止、健康档。
  C. 真实 App + --sim 端到端（自有端口 6311，不碰 6100/6200）：登录
     root/root → 0x011D 快照（count>=1）→ 0x011E 控制 pos=60 → 轮询直到
     pos 接近 60（10s 行程给 15s 超时）→ online/pos/target/state/健康条目
     （kind=9）都在 → 关服务。不依赖外部正在跑的服务。
  D. 故障边沿（2026-12-17 改为 30s 自愈门；假设备业务层 + 真 SmartValve
     对象，直接驱动 _watch_smart_valve_faults 控 now_ms）：健康首拍只记
     基线；Fault 边沿 ⇒ 一条 TOPIC_AUTO_ALARM 帧（kind=设备故障、dev=9、
     文字含 E 码）+ alarms 表一行（source=进水调节阀），但**不立即锁存**
     （30s 自愈窗口内锁存不置位、设备照转）；持续 >30s（注入回拨 since
     模拟）才 raise_fault 锁存，faultStop=true ⇒ 全停、false ⇒ 不停；
     同故障再拍不重报；30s 内自愈清计时不锁存；30s 已锁存仍需人工复位。
  E. 0x0116 配置面（真 server + 真协议，端口 6311）：GET 含
     smart_valves{faultStop, items（只读回显，**每台带 pollMs**）}；SET
     faultStop=false 成功 + 落盘 + GET 回 false；未知键（items）明确拒
     （文案含「未知配置键」）且值不半截生效；字符串 "false" 明确拒；只读
     账户 SET 被拒。itemPollMs（2026-12-03 轮询周期**逐台**远程可设；原
     全组 pollMs 键已撤——SET 载荷里出现按未知键拒）：SET [2000] 成功 +
     落盘 load 回读 + 设备对象 poll_ms 同步；长度不符（[] / [1000,2000]）、
     越界（100 / 70000）、非 int（"abc" / true）明确拒（文案含 itemPollMs
     与 200~60000）且不半截生效。

[怎么跑]
    python -I tests/test_smart_valve.py     # 独立可跑，退出码 0/1
"""

import asyncio
import os
import shutil
import struct
import sys
import tempfile
import threading
import time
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

from hsfsrv import auth as auth_mod          # noqa: E402
from hsfsrv import bson, config as cfgmod    # noqa: E402
from hsfsrv import devices, proto, virtualdev  # noqa: E402
from hsfsrv import modbus                    # noqa: E402
from hsfsrv import app as app_mod            # noqa: E402
from hsfsrv import xlink                     # noqa: E402
from test_vfd_ops import Client, login_as    # noqa: E402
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


def bytes_to_bits(bs):
    """字节序列 → 摊开的位列表（bit i = 第 i//8 字节的第 i%8 位，LSB 在前）。

    与 modbus 主站对 FC01/02 应答的摊开方式一致（虚拟模型同款排布）。
    """
    out = []
    for byte in bs:
        for i in range(8):
            out.append((byte >> i) & 1)
    return out


def status_byte(run, control, limit, type_code=0):
    """状态字节拼装（run/control/limit/type 各 2 位，docs §3.2）。"""
    return ((run & 0x03) << 6) | ((control & 0x03) << 4) \
        | ((limit & 0x03) << 2) | (type_code & 0x03)


# ===========================================================================
#                A 段：配置面（缺省 / 往返 / 非法值 / sim 旋钮）
# ===========================================================================

def _new_cfg(base, name="x.json"):
    cfg = cfgmod.Config()
    cfg.resolve_paths(base)
    cfg.config_path = os.path.join(base, "cfg", name)
    cfg.users_path = os.path.join(base, "cfg", "users.json")
    os.makedirs(os.path.join(base, "cfg"), exist_ok=True)
    return cfg


def section_a_config():
    print("A. 配置面")
    base = tempfile.mkdtemp(prefix="hsf_sv_cfg_")
    try:
        cfg = _new_cfg(base)
        items = cfg.smart_valve_items
        check("A1 缺省一项智能执行器1", len(items) == 1, "%s" % (items,))
        it = items[0] if items else {}
        check("A2 缺省 bus=b unit=6 enabled",
              it.get("bus") == "b" and it.get("unit") == 6
              and it.get("enabled") is True,
              "bus=%s unit=%s enabled=%s"
              % (it.get("bus"), it.get("unit"), it.get("enabled")))
        # [2026-12-15 用户拍板 20s→30s] 缺省超时 30000（ZXQ 端点爬行慢）。
        # 此前只改了 property 兜底 30000、字典缺省/load/save 三处仍是
        # 20000 ⇒ 实际生效 20s；本条按「实际生效值」钉死 30000。
        check("A3 缺省周期/超时/陈旧 = 500/30000/5000",
              cfg.smart_valve_poll_ms == 500
              and cfg.smart_valve_move_timeout_ms == 30000
              and cfg.smart_valve_stale_ms == 5000
              and cfg.smart_valves.get("move_timeout_ms") == 30000,
              "%s/%s/%s dict=%r" % (cfg.smart_valve_poll_ms,
                                    cfg.smart_valve_move_timeout_ms,
                                    cfg.smart_valve_stale_ms,
                                    cfg.smart_valves.get("move_timeout_ms")))
        check("A3b 缺省条目带逐台 poll_ms=500",
              items and items[0].get("poll_ms") == 500,
              "%s" % (items[0].get("poll_ms") if items else None,))
        check("A4 sim 行程旋钮缺省 10000",
              cfg.sim_smart_valve_travel_ms == 10000,
              "%s" % cfg.sim_smart_valve_travel_ms)

        # ---- 落盘往返（改值 + 保序 + 逐台周期）----
        cfg.smart_valves["items"] = [
            {"name": "执行器A", "bus": "a", "unit": 10, "enabled": False,
             "poll_ms": 300},
            {"name": "执行器B", "bus": "b", "unit": 7, "enabled": True,
             "poll_ms": 5000},
        ]
        cfg.smart_valves["poll_ms"] = 300      # 全组键（兼容残留）照落盘
        cfg.smart_valves["move_timeout_ms"] = 25000
        cfg.smart_valves["stale_ms"] = 8000
        cfg.sim_smart_valve_travel_ms = 1200
        check("A5 save 成功", cfg.save() is True)

        cfg2 = _new_cfg(base)
        check("A6 load 成功", cfg2.load() is True)
        back = cfg2.smart_valve_items
        check("A7 往返保序且逐键一致（含逐台 poll_ms）",
              back == [{"name": "执行器A", "bus": "a", "unit": 10,
                        "enabled": False, "poll_ms": 300},
                       {"name": "执行器B", "bus": "b", "unit": 7,
                        "enabled": True, "poll_ms": 5000}],
              "%s" % (back,))
        check("A8 往返数值一致（poll/move/stale/travel）",
              cfg2.smart_valve_poll_ms == 300
              and cfg2.smart_valve_move_timeout_ms == 25000
              and cfg2.smart_valve_stale_ms == 8000
              and cfg2.sim_smart_valve_travel_ms == 1200,
              "%s/%s/%s/%s" % (cfg2.smart_valve_poll_ms,
                               cfg2.smart_valve_move_timeout_ms,
                               cfg2.smart_valve_stale_ms,
                               cfg2.sim_smart_valve_travel_ms))

        # ---- 非法值回缺省（fail-closed；含逐台 poll_ms 不回落全组键）----
        import json
        with open(cfg.config_path, encoding="utf-8") as fh:
            doc = json.load(fh)
        doc["smart_valves"] = {
            # [全组 poll_ms=5000] 老风格 cfg：items 里**没有** poll_ms 键
            # ⇒ 逐台必须回落 500（全组键只是兼容残留，不再影响逐台口径）。
            "poll_ms": 5000,
            "move_timeout_ms": 0, "stale_ms": "x",
            "items": [{"bus": "z", "unit": 999, "name": "", "enabled": 1,
                       "poll_ms": -5},
                      {"unit": "abc", "poll_ms": "abc"}],
        }
        with open(cfg.config_path, "w", encoding="utf-8") as fh:
            json.dump(doc, fh, ensure_ascii=False)
        cfg3 = _new_cfg(base)
        cfg3.load()
        sv = cfg3.smart_valves
        check("A9 非法 move/stale 回缺省（全组 poll_ms 照读不拒）",
              sv["poll_ms"] == 5000 and sv["move_timeout_ms"] == 30000
              and sv["stale_ms"] == 5000,
              "%s" % ({k: sv[k] for k in ("poll_ms", "move_timeout_ms",
                                          "stale_ms")},))
        bad = sv["items"]
        check("A10 非法 bus 回 b / 非法 unit 回 6 / 空名补「智能执行器i」",
              bad[0]["bus"] == "b" and bad[0]["unit"] == 6
              and bad[0]["name"] == "智能执行器1"
              and bad[1]["bus"] == "b" and bad[1]["unit"] == 6
              and bad[1]["name"] == "智能执行器2",
              "%s" % (bad,))
        check("A10b 逐台 poll_ms 缺/非法（-5/\"abc\"）回 500——"
              "不回落全组 5000",
              bad[0]["poll_ms"] == 500 and bad[1]["poll_ms"] == 500,
              "poll_ms=%s/%s 全组=%s"
              % (bad[0]["poll_ms"], bad[1]["poll_ms"], sv["poll_ms"]))

        # ---- 老配置零改动也跑出这一台（缺 smart_valves 节）----
        doc2 = {"server": {"port": 6222}}
        with open(cfg.config_path, "w", encoding="utf-8") as fh:
            json.dump(doc2, fh, ensure_ascii=False)
        cfg4 = _new_cfg(base)
        cfg4.load()
        check("A11 缺节用缺省（老配置零改动跑出这一台）",
              len(cfg4.smart_valve_items) == 1
              and cfg4.smart_valve_items[0]["unit"] == 6,
              "%s" % (cfg4.smart_valve_items,))

        # ---- faultStop（2026-12-03 故障报警补齐）----
        check("A12 缺省 fault_stop=True（安全侧：故障停设备）",
              cfg4.smart_valves.get("fault_stop") is True,
              "%s" % (cfg4.smart_valves.get("fault_stop"),))
        cfg4.smart_valves["fault_stop"] = False
        check("A13 save 成功（fault_stop=false）", cfg4.save() is True)
        cfg5 = _new_cfg(base)
        cfg5.load()
        check("A14 往返：false 仍 false",
              cfg5.smart_valves.get("fault_stop") is False,
              "%s" % (cfg5.smart_valves.get("fault_stop"),))
        import json
        with open(cfg4.config_path, encoding="utf-8") as fh:
            doc3 = json.load(fh)
        doc3["smart_valves"] = {"poll_ms": 400}      # 缺 fault_stop 键
        with open(cfg4.config_path, "w", encoding="utf-8") as fh:
            json.dump(doc3, fh, ensure_ascii=False)
        cfg6 = _new_cfg(base)
        cfg6.load()
        check("A15 缺 fault_stop 键 ⇒ 回 True",
              cfg6.smart_valves.get("fault_stop") is True
              and cfg6.smart_valve_poll_ms == 400,
              "fault_stop=%s poll=%s" % (cfg6.smart_valves.get("fault_stop"),
                                         cfg6.smart_valve_poll_ms))
        with open(cfg4.config_path, encoding="utf-8") as fh:
            doc3 = json.load(fh)
        doc3["smart_valves"]["fault_stop"] = "false"  # 坏类型（字符串）
        with open(cfg4.config_path, "w", encoding="utf-8") as fh:
            json.dump(doc3, fh, ensure_ascii=False)
        cfg7 = _new_cfg(base)
        cfg7.load()
        check("A16 坏类型（字符串 \"false\"）⇒ 回 True（fail-closed）",
              cfg7.smart_valves.get("fault_stop") is True,
              "%r" % (cfg7.smart_valves.get("fault_stop"),))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ===========================================================================
#          B 段：设备类（假 master：只实现 read / write_single）
# ===========================================================================

class FakeMaster(object):
    """脚本化假 master：指哪答哪，可注入超时/故障位（规格 B 段口径）。"""

    def __init__(self):
        self.cur_raw = 1999          #: FC01/FC03 的当前阀位
        self.tgt_raw = 1999          #: FC01 的目标阀位
        self.status = status_byte(3, 1, 2)   # 停止/远程/全关到位/总线型
        self.fault_bytes = (0, 0, 0)  #: FC02 的 3 个故障数据字节
        self.writes = []              #: [(fc, addr, value)]
        self.fail_times = 0           #: >0 时 read 先抛这么多次超时

    async def read(self, function, address, count, unit=None,
                   priority=False):
        if self.fail_times > 0:
            self.fail_times -= 1
            raise modbus.ModbusTimeout("假 master 注入超时")
        if function == 1 and address == 0 and count == 40:
            packed = struct.pack(">HHB", self.cur_raw, self.tgt_raw,
                                 self.status)
            return bytes_to_bits(packed)
        if function == 2 and address == 0 and count == 24:
            return bytes_to_bits(bytes(self.fault_bytes))
        if function == 3 and address == 2 and count == 1:
            return [self.cur_raw]
        raise modbus.ModbusError("假 master 不支持 fc=%d addr=0x%04X"
                                 % (function, address))

    async def write_single(self, function, address, value, unit=None,
                           priority=False):
        self.writes.append((function, address, value))
        if function == 6 and address == 1:
            if value < 1999:
                self.tgt_raw = self.cur_raw   # 停：目标=当前位置（<1999）
            else:
                self.tgt_raw = value
        return True


def _make_dev(master=None, move_timeout_ms=20000):
    m = master if master is not None else FakeMaster()
    dev = devices.SmartValve(lambda: m, 6, bus="b", name="智能执行器1",
                             move_timeout_ms=move_timeout_ms)
    return dev, m


def _run(coro):
    return asyncio.run(coro)


def section_b_device():
    print("B. 设备类（假 master）")

    # ---- B1 FC01 5 字节大端解析 ----
    async def b1():
        dev, m = _make_dev()
        m.cur_raw = 0x09C3              # 2499 → 50.0%
        m.tgt_raw = 0x0BB7              # 2999 → 100.0%
        m.status = status_byte(1, 1, 3)  # 开阀中/远程/中间位/总线型
        await dev.poll(1000)
        check("B1a 0x09C3 大端解析 → 50.0",
              abs(dev.pos_pct - 50.0) < 1e-9, "%.2f" % dev.pos_pct)
        check("B1b 目标 2999 → 100.0", dev.target_pct == 100.0,
              "%.1f" % dev.target_pct)
        check("B1c run=开阀中 ⇒ Moving",
              dev.state == proto.HsfValveState.Moving,
              "%s" % dev.state)
        check("B1d raw 与在线收口", dev.raw == 2499 and dev.online
              and dev.last_ok_ms == 1000)
        check("B1e 状态字节留痕", dev.status_byte == m.status)
    _run(b1())

    # ---- B2 到位/中间位/全关的状态映射 ----
    async def b2():
        dev, m = _make_dev()
        m.status = status_byte(3, 1, 3)   # 停止/远程/中间位
        m.cur_raw = 2500                   # 50.1%
        await dev.poll(1000)
        check("B2a 停止+中间位 ⇒ Open + 文字中间位",
              dev.state == proto.HsfValveState.Open
              and "中间位" in dev.text, "%s/%s" % (dev.state, dev.text))
        m.cur_raw = 1999                   # 0%
        m.status = status_byte(3, 1, 2)   # 全关到位
        await dev.poll(1001)
        check("B2b 0% ⇒ Closed 且文字清空",
              dev.state == proto.HsfValveState.Closed and dev.text == "",
              "%s/%r" % (dev.state, dev.text))
        m.cur_raw = 2999                   # 100%
        m.status = status_byte(3, 1, 1)   # 全开到位
        await dev.poll(1002)
        check("B2c 100% ⇒ Open", dev.state == proto.HsfValveState.Open)
        # 目标 <1999 = 无目标（不是 0%）
        m.tgt_raw = 1000
        await dev.poll(1003)
        check("B2d 目标 <1999 ⇒ -1（无目标，不是 0%）",
              dev.target_pct == -1.0, "%.1f" % dev.target_pct)
    _run(b2())

    # ---- B3 FC06 写值（2499/1999/1000）----
    async def b3():
        dev, m = _make_dev()
        ok, err = await dev.set_position(50)
        check("B3a set_position(50) 写 2499",
              ok and m.writes[-1] == (6, 1, 2499), "%s %s" % (ok, m.writes))
        ok, err = await dev.set_position(0)
        check("B3b set_position(0) 写 1999（0% 目标，不是停止）",
              ok and m.writes[-1] == (6, 1, 1999), "%s" % (m.writes[-1],))
        ok, err = await dev.set_position(150)   # 越界夹 100
        check("B3c 开度 >100 夹到 100 ⇒ 写 2999",
              ok and m.writes[-1] == (6, 1, 2999), "%s" % (m.writes[-1],))
        ok, err = await dev.stop()
        check("B3d stop() 写 1000（<1999 = 立即停止）",
              ok and m.writes[-1] == (6, 1, 1000), "%s" % (m.writes[-1],))
    _run(b3())

    # ---- B4 停止语义：停后无在途命令（不判超时）----
    async def b4():
        dev, m = _make_dev(move_timeout_ms=20000)
        await dev.set_position(80)
        ok, _ = await dev.stop()
        dev.move_timeout_ms = 50
        # 停止后过了很久再 poll：不得触发超时判故障
        await dev.poll(int(time.monotonic() * 1000) + 10000)
        check("B4a stop 后无在途命令（不误判超时）",
              dev.state != proto.HsfValveState.Fault
              and dev._cmd_active is False,
              "state=%s active=%s" % (dev.state, dev._cmd_active))
    _run(b4())

    # ---- B5 离线 fail streak：连续 3 拍才掉线，之前保留上一拍 ----
    async def b5():
        dev, m = _make_dev()
        m.cur_raw = 2400                    # 40.1%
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

    # ---- B6 故障位文字（FC02）----
    async def b6():
        dev, m = _make_dev()
        m.cur_raw = 2500
        m.status = status_byte(3, 3, 3)     # control=3 故障
        m.fault_bytes = (0x01, 0x00, 0x08)  # E01 堵转 + E04 开过力矩
        await dev.poll(1000)
        check("B6a control=3 ⇒ 补读 FC02 取文字",
              "E01 堵转" in dev.fault_text and "E04 开过力矩" in dev.fault_text,
              "%r" % dev.fault_text)
        check("B6b 故障 ⇒ state=Fault", dev.state == proto.HsfValveState.Fault)
        health = dev.health(1000, 5000)
        check("B6c 健康档 = FAULT + 故障文字",
              health[0] == proto.HEALTH_FAULT and "堵转" in health[3],
              "%s" % (health,))
        # 故障清除：位归零（_fault_mask 非零仍会补读一次确认）
        m.status = status_byte(3, 1, 3)
        m.fault_bytes = (0, 0, 0)
        await dev.poll(1100)
        check("B6d 故障位清零 ⇒ fault_text 清空、状态恢复正常",
              dev.fault_text == "" and dev.text == "中间位 50.1%",
              "fault=%r text=%r" % (dev.fault_text, dev.text))
    _run(b6())

    # ---- B7 命令超时：写停止 + 判故障；下一次 set_position 清超时 ----
    async def b7():
        dev, m = _make_dev(move_timeout_ms=20000)
        ok, _ = await dev.set_position(100)
        check("B7a 下发成功且目标已记", ok and dev.target_pct == 100.0)
        dev.move_timeout_ms = 50            # 直接改属性（绕构造钳位）
        m.cur_raw = 1999                    # 位置一直没动（模拟卡死）
        base_ms = dev._cmd_at
        await dev.poll(base_ms + 2000)
        check("B7b 超时 ⇒ 写停止 1000",
              m.writes[-1] == (6, 1, 1000), "%s" % (m.writes[-1],))
        check("B7c 超时 ⇒ state=Fault + 文案",
              dev.state == proto.HsfValveState.Fault
              and dev.text == "动作超时（未到位）",
              "state=%s text=%r" % (dev.state, dev.text))
        check("B7d 超时健康 = FAULT + 文案",
              dev.health(base_ms + 2000, 5000)[0] == proto.HEALTH_FAULT)
        # 下一次 set_position 清超时（重新计时）
        ok, _ = await dev.set_position(30)
        check("B7e 下一次 set_position 清超时",
              ok and dev.fault_text == "" and dev._cmd_active
              and dev._cmd_target == 30.0,
              "fault=%r target=%s" % (dev.fault_text, dev._cmd_target))
        m.cur_raw = 2300                    # 30.1% 已到位
        await dev.poll(dev._cmd_at + 2000)
        check("B7f 到位收口（不再判超时）",
              dev._cmd_active is False
              and dev.state != proto.HsfValveState.Fault,
              "active=%s state=%s" % (dev._cmd_active, dev.state))
    _run(b7())

    # ---- B8 健康：新鲜 OK / 过期 STALE / 从未上线 OFFLINE ----
    async def b8():
        dev, m = _make_dev()
        check("B8a 从未上线 ⇒ OFFLINE/从站失联",
              dev.health(0, 5000)[:1] == (proto.HEALTH_OFFLINE,)
              and dev.health(0, 5000)[3] == "从站失联")
        await dev.poll(1000)
        check("B8b 新鲜 ⇒ OK", dev.health(1100, 5000)[0] == proto.HEALTH_OK)
        check("B8c 过期 ⇒ STALE/无有效数据",
              dev.health(1000 + 6000, 5000)[0] == proto.HEALTH_STALE
              and dev.health(1000 + 6000, 5000)[3] == "无有效数据")
    _run(b8())

    # ---- B9 虚拟模型：打包与设备层解码互逆 + 行程推进 ----
    async def b9():
        model = virtualdev.VirtualSmartValve(unit=6, travel_ms=1000)
        model.pos = 50.0
        model.target = 50.0
        bits = model.read(1, 0, 40)
        dev, m = _make_dev()
        m.read = lambda *a, **k: _fake_read(bits, *a, **k)
        await dev.poll(0)
        check("B9a 模型 50% 打包 → 设备层解出 50%（互逆）",
              abs(dev.pos_pct - 50.0) < 0.05
              and dev.state == proto.HsfValveState.Open,
              "%.2f/%s" % (dev.pos_pct, dev.state))
        model.pos = 0.0
        model.target = 0.0
        bits = model.read(1, 0, 40)
        m.read = lambda *a, **k: _fake_read(bits, *a, **k)
        await dev.poll(10)
        check("B9b 模型 0% ⇒ 设备层 Closed",
              dev.state == proto.HsfValveState.Closed, "%s" % dev.state)
        # 行程推进：目标 50%、travel 1s ⇒ 约 0.5s 到位（按真实时间走，
        # on_access 的步长来自 time.monotonic 差值，空转循环不推进）。
        model.write_single(6, 1, 2499)
        deadline = time.monotonic() + 3.0
        while time.monotonic() < deadline and model.pos < 49.9:
            model.on_access()
            await asyncio.sleep(0.01)
        check("B9c 行程推进到位（travel 1s，目标 50%）",
              abs(model.pos - 50.0) < 0.2, "%.2f" % model.pos)
        check("B9d 停止语义：写 <1999 ⇒ target=当前位（不是 0%）",
              (model.write_single(6, 1, 1000) or True)
              and model.target == model.pos,
              "target=%.2f pos=%.2f" % (model.target, model.pos))
        bits = model.read(1, 0, 40)
        m.read = lambda *a, **k: _fake_read(bits, *a, **k)
        await dev.poll(int(time.monotonic() * 1000))
        check("B9e 设备层读回 ~50%", abs(dev.pos_pct - 50.0) < 0.2,
              "%.2f" % dev.pos_pct)
        check("B9f FC03 备用读同值",
              model.read(3, 2, 1)[0] == 1999 + int(round(model.pos * 10)))
        check("B9g FC02 故障位恒 0（模型不建模故障）",
              model.read(2, 0, 24) == [0] * 24)
    _run(b9())


async def _fake_read(bits, function, address, count, unit=None,
                     priority=False):
    """B9 用：把模型摊好的 FC01 位列表假装成 master.read 的返回。"""
    if function == 1:
        return bits
    raise modbus.ModbusError("fc=%d 不支持" % function)


# ===========================================================================
#          C 段：真实 App + --sim 端到端（自有端口 6311）
# ===========================================================================

SIM_PORT = 6311


async def _spin(base, log, port=SIM_PORT, sv_items=None):
    """起一份**真实装配**的 sim 服务端（虚拟执行器走缺省 10s 行程）。

    :param sv_items: 给定时**装配前**替换 cfg 的执行器条目（F 段两台口径；
                     装配照单建设备对象，缺省 None = 用 cfg 缺省一台）。
    """
    cfg = _new_cfg(base, "smart_valve.json")
    cfg.port = port
    cfg.sim_enabled = True
    if sv_items is not None:
        cfg.smart_valves["items"] = [dict(it) for it in sv_items]
    # 行程用缺省 10000（规格 C 段口径：10s 行程给 15s 超时）。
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
                proto.SV_KEY_RAW):
        out[key] = doc.get(prefix + key)
    return out


def section_c_e2e():
    print("C. 真实 App + --sim 端到端（端口 %d）" % SIM_PORT)
    base = tempfile.mkdtemp(prefix="hsf_sv_e2e_")
    log = []

    def scenario(errors, port_holder, hooks):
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
            # ---- 快照：count>=1 且首台在线/就绪 ----
            r = c.request(proto.CMD_SMART_VALVE_SNAPSHOT, b"", wait=6.0)
            if not r:
                raise RuntimeError("0x011D 快照无应答")
            doc = r[1]
            check("C1 快照 count>=1",
                  doc.get(proto.KEY_SV_COUNT, 0) >= 1,
                  "%s" % doc.get(proto.KEY_SV_COUNT))
            s0 = _sv_doc(doc, 0)
            check("C2 首台在线/就绪/关位",
                  s0.get(proto.SV_KEY_ONLINE) is True
                  and s0.get(proto.SV_KEY_READY) is True
                  and (s0.get(proto.SV_KEY_POS) or 0) <= 0.5,
                  "%s" % (s0,))
            check("C3 首台站号/总线与配置一致（unit=6 bus=b）",
                  s0.get(proto.SV_KEY_UNIT) == 6
                  and s0.get(proto.SV_KEY_BUS) == "b", "%s" % (s0,))
            # ---- 周期推送：订阅后等一拍（500ms 闸）----
            c._send(proto.MSGCLASS_SUBSCRIBE, proto.TOPIC_SMART_VALVE_STATUS
                    & 0xFFFF, proto.DATATYPE_RAW,
                    proto.pack_topic(proto.TOPIC_SMART_VALVE_STATUS))
            push_seen = False
            deadline = time.time() + 3.0
            while time.time() < deadline and not push_seen:
                c.pump(0.1)
                for (topic, pdoc, _ts) in c.publishes:
                    if topic == proto.TOPIC_SMART_VALVE_STATUS \
                            and pdoc.get(proto.KEY_SV_COUNT, 0) >= 1:
                        push_seen = True
            check("C4 主题推送一帧全量（TOPIC_SMART_VALVE_STATUS）",
                  push_seen)
            # ---- 控制：pos=60（0x011E）----
            r = c.request(proto.CMD_SMART_VALVE_CONTROL, bson.encode(
                {"index": 0, proto.SV_KEY_POS_REQ: 60}), wait=6.0)
            if not r:
                raise RuntimeError("0x011E 控制无应答")
            rdoc = r[1]
            check("C5 控制应答 ok",
                  rdoc.get(proto.KEY_OK) is True, "%s" % rdoc.get("err"))
            s0 = _sv_doc(rdoc, 0)
            check("C6 控制应答带全量快照且目标=60",
                  rdoc.get(proto.KEY_SV_COUNT, 0) >= 1
                  and abs((s0.get(proto.SV_KEY_TARGET) or -9) - 60.0) < 0.05,
                  "target=%s" % s0.get(proto.SV_KEY_TARGET))
            # ---- 轮询直到 pos 接近 60（10s 行程给 15s 超时）----
            pos = None
            deadline = time.time() + 15.0
            while time.time() < deadline:
                c.pump(0.05)
                rr = c.request(proto.CMD_SMART_VALVE_SNAPSHOT, b"", wait=3.0)
                if rr and isinstance(rr[1], dict) \
                        and rr[1].get(proto.KEY_SV_COUNT, 0) >= 1:
                    pos = _sv_doc(rr[1], 0).get(proto.SV_KEY_POS)
                    if pos is not None and abs(float(pos) - 60.0) <= 0.5:
                        break
                time.sleep(0.2)
            check("C7 行程到位（pos 接近 60，10s 行程 15s 内）",
                  pos is not None and abs(float(pos) - 60.0) <= 0.5,
                  "pos=%s" % pos)
            # ---- 到位后的状态面（再取一拍最终快照）----
            rr = c.request(proto.CMD_SMART_VALVE_SNAPSHOT, b"", wait=6.0)
            s0 = _sv_doc(rr[1], 0) if rr else {}
            check("C8 到位后 online/pos/target/state 齐全",
                  s0.get(proto.SV_KEY_ONLINE) is True
                  and abs((s0.get(proto.SV_KEY_POS) or -1) - 60.0) <= 0.5
                  and abs((s0.get(proto.SV_KEY_TARGET) or -1) - 60.0) <= 0.5
                  and s0.get(proto.SV_KEY_STATE) in (
                      int(proto.HsfValveState.Open),
                      int(proto.HsfValveState.Moving)),
                  "%s" % (s0,))
            # ---- 健康条目：kind=9（KIND_SMART_VALVE）----
            rr = c.request(proto.CMD_DEVICE_HEALTH, b"", wait=6.0)
            hdoc = rr[1] if rr else {}
            entries = []
            for i in range(int(hdoc.get("devCount", 0) or 0)):
                if hdoc.get("d%d_kind" % i) == proto.KIND_SMART_VALVE:
                    entries.append({
                        "name": hdoc.get("d%d_name" % i),
                        "health": hdoc.get("d%d_health" % i),
                        "online": hdoc.get("d%d_online" % i),
                        "addr": hdoc.get("d%d_addr" % i),
                    })
            check("C9 健康表有 kind=9 条目且在线正常",
                  len(entries) >= 1
                  and entries[0].get("name") == "进水调节阀"
                  and entries[0].get("health") == proto.HEALTH_OK
                  and entries[0].get("online") is True,
                  "%s" % (entries,))
            check("C10 健康地址含 路 B 的口与站号",
                  "站 6" in str(entries[0].get("addr") or "")
                  if entries else False,
                  "%s" % (entries[0].get("addr") if entries else None))
            # ---- 闸门面：停用项/越界 fail-closed（不依赖外部服务）----
            rr = c.request(proto.CMD_SMART_VALVE_CONTROL, bson.encode(
                {"index": 5, proto.SV_KEY_POS_REQ: 10}), wait=6.0)
            check("C11 index 越界明确拒",
                  rr is not None and rr[1].get(proto.KEY_OK) is not True,
                  "%s" % (rr[1] if rr else None))
            rr = c.request(proto.CMD_SMART_VALVE_CONTROL, bson.encode(
                {"index": 0}), wait=6.0)
            check("C12 缺 pos 明确拒",
                  rr is not None and rr[1].get(proto.KEY_OK) is not True,
                  "%s" % (rr[1] if rr else None))
            # ---- 闸门面 2：自动模式拒绝（文案与既有阀控制同口径）----
            rr = c.request(proto.CMD_RUN_MODE, bson.encode({"mode": 1}),
                           wait=6.0)
            check("C13a 切自动成功",
                  rr is not None and rr[1].get(proto.KEY_OK) is True,
                  "%s" % (rr[1] if rr else None))
            rr = c.request(proto.CMD_SMART_VALVE_CONTROL, bson.encode(
                {"index": 0, proto.SV_KEY_POS_REQ: 10}), wait=6.0)
            check("C13b 自动模式下控制被拒（同口径文案）",
                  rr is not None and rr[1].get(proto.KEY_OK) is not True
                  and "远程控制已被禁用" in str(rr[1].get("err") or ""),
                  "%s" % (rr[1] if rr else None))
            c.request(proto.CMD_RUN_MODE, bson.encode({"mode": 0}),
                      wait=6.0)          # 收尾不留自动态
            c.close()
            # ---- 闸门面 3：只读账户（admin=ROLE_USER）无设备控制权限 ----
            time.sleep(0.3)
            c2 = Client("127.0.0.1", port)
            c2.hello()
            ok2, info2 = c2.login("admin", "admin")
            if not ok2:
                raise RuntimeError("admin 登录失败：%s" % (info2,))
            rr = c2.request(proto.CMD_SMART_VALVE_CONTROL, bson.encode(
                {"index": 0, proto.SV_KEY_POS_REQ: 10}), wait=6.0)
            check("C14 只读账户控制被拒（需操作者/管理员）",
                  rr is not None and rr[1].get(proto.KEY_OK) is not True,
                  "%s" % (rr[1] if rr else None))
            rr = c2.request(proto.CMD_SMART_VALVE_SNAPSHOT, b"", wait=6.0)
            check("C14-2 只读账户快照可用（只读面不受影响）",
                  rr is not None and rr[1].get(proto.KEY_SV_COUNT, 0) >= 1)
            c2.close()
            # ---- 闸门面 4：报警锁存 —— **仅开度增大被拒**、关小放行 ----
            # [规格 §3]「报警锁存未解时开度增大（pos > 当前+0.5）拒绝，
            # 减小/保持放行（与既有阀『开阀被闸、关阀放行』同精神）」。
            # 锁存由 async 主侧注入（hooks["latch"]→raise_fault 只锁存不停设备），
            # 这里只发协议帧观测闸的行为。
            c3, _ = login_as("127.0.0.1", port, "root", "root")
            hooks["latch"].set()
            if not hooks["gate"].wait(5.0):
                raise RuntimeError("锁存注入超时（async 侧未置 fault_latched）")
            rr = c3.request(proto.CMD_SMART_VALVE_CONTROL, bson.encode(
                {"index": 0, proto.SV_KEY_POS_REQ: 70}), wait=6.0)
            check("C15 锁存未解：开度增大（60→70）被拒",
                  rr is not None and rr[1].get(proto.KEY_OK) is not True
                  and "有报警未复位" in str(rr[1].get("err") or ""),
                  "%s" % (rr[1] if rr else None))
            # [目标取当前值往下] 切自动再切回手动会全停设备（阀位可能已
            # 归零）⇒ 不能写死 60→50；读当前快照再减 10 才稳定测到"减小
            # /保持放行"。
            rr = c3.request(proto.CMD_SMART_VALVE_SNAPSHOT, b"", wait=6.0)
            _cur_pos = float((rr[1] or {}).get(proto.SV_KEY_POS, 0.0)) \
                if rr is not None else 0.0
            _lower = max(0.0, _cur_pos - 10.0)
            rr = c3.request(proto.CMD_SMART_VALVE_CONTROL, bson.encode(
                {"index": 0, proto.SV_KEY_POS_REQ: _lower}), wait=6.0)
            check("C16 锁存未解：关小/保持（%.0f→%.0f）放行"
                  % (_cur_pos, _lower),
                  rr is not None and rr[1].get(proto.KEY_OK) is True,
                  "%s" % (rr[1] if rr else None))
            hooks["reset"].set()
            if not hooks["cleared"].wait(5.0):
                raise RuntimeError("锁存解除超时")
            rr = c3.request(proto.CMD_SMART_VALVE_CONTROL, bson.encode(
                {"index": 0, proto.SV_KEY_POS_REQ: 65}), wait=6.0)
            check("C17 人工复位后开度增大恢复放行",
                  rr is not None and rr[1].get(proto.KEY_OK) is True,
                  "%s" % (rr[1] if rr else None))
            c3.close()
        except Exception as exc:                    # noqa: BLE001
            errors.append("%s\n%s" % (exc, traceback.format_exc()))

    async def main():
        cfg, business, server = await _spin(base, log.append)
        errors = []
        port_holder = [server.port]
        # [锁存注入钩子] 场景线程只发协议帧；fault_latched 必须在**服务端
        # 事件循环**里置/清（raise_fault→_sync_station 触按钮组，且本仓
        # 纪律：控制类动作要在服务端 loop 内调用）。事件对四步握手：
        # latch(场景请求) → gate(已注入) → reset(用例完毕) → cleared(已解除)。
        hooks = {
            "latch": threading.Event(),
            "gate": threading.Event(),
            "reset": threading.Event(),
            "cleared": threading.Event(),
        }
        thread = threading.Thread(
            target=scenario, args=(errors, port_holder, hooks),
            name="smart-valve-e2e")
        thread.start()
        injected = False
        cleared = False
        try:
            while thread.is_alive():
                if hooks["latch"].is_set() and not injected:
                    injected = True
                    ctl = business.auto_controller
                    ctl.raise_fault(
                        proto.AUTO_ALARM_CUSTOM,
                        "测试注入：报警锁存（智能执行器闸用例）",
                        stop_devices=False,      # 只锁存，不重复全停设备
                        enqueue_alarm=False)     # 别排告警帧（不是真故障）
                    check("C15-0 注入：fault_latched 已置位",
                          bool(ctl.fault_latched))
                    hooks["gate"].set()
                if hooks["reset"].is_set() and not cleared:
                    cleared = True
                    business.auto_controller.clear_fault("用例收尾解除")
                    hooks["cleared"].set()
                await asyncio.sleep(0.02)
        finally:
            thread.join()
            # ---- 装配自检（轮询已跑过 ⇒ master 已懒建）----
            sv_dev = (business.smart_valves[0]
                      if business.smart_valves else None)
            check("C0 装配：启用项建成设备对象（列表与配置对位）",
                  sv_dev is not None
                  and len(business.smart_valves) == len(cfg.smart_valve_items))
            master = getattr(sv_dev, "_master", None)
            model = master.models.get(6) if master else None
            check("C0-2 sim：虚拟执行器模型挂在 路 B 站 6",
                  isinstance(model, virtualdev.VirtualSmartValve),
                  "master=%s model=%s" % (type(master).__name__,
                                          type(model).__name__))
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
#   D 段：故障边沿 ⇒ 报警（E 码 + dev=9）；30s 未恢复才锁存
#           （2026-12-17 自愈口径；不走 485，直接驱动 watcher）
# ===========================================================================

class _FakeServer(object):
    """只记发布帧的假服务端（_publish_alarm_event 走 server.publish）。"""

    def __init__(self):
        self.frames = []

    async def publish(self, topic, payload):
        try:
            doc = bson.decode(payload)
        except Exception:                               # noqa: BLE001
            doc = {"_raw": payload}
        self.frames.append((topic, doc))

    def alarm_frames(self):
        return [d for (t, d) in self.frames if t == proto.TOPIC_AUTO_ALARM]


def _fault_rig(basedir):
    """假设备业务层 + 真 SmartValve 对象 + 假服务端（D 段口径）。

    [为什么用真 devices.SmartValve] watcher 只读 state/fault_text/name
    三个普通属性——用真设备类保证注入的就是产品字段（不测假代码）。
    [为什么不起轮询] 直接调 `_watch_smart_valve_faults` 并控制 now_ms；
    没有轮询任务 ⇒ 注入的 state/fault_text 不会被 sim 下一拍覆盖。
    """
    from hsfsrv import pumps as pumps_mod
    from hsfsrv import valves as valves_mod
    cfg = cfgmod.Config()
    cfg.resolve_paths(basedir)
    cfg.config_path = os.path.join(basedir, "cfg", "sv_fault.json")
    cfg.users_path = os.path.join(basedir, "cfg", "hsf_users.json")
    os.makedirs(os.path.join(basedir, "cfg"), exist_ok=True)
    cfg.port = 0
    cfg.enable_serial = False
    business = build_fake_app(cfg, log=lambda m: None)
    business.server = _FakeServer()
    business.pump_bank = pumps_mod.PumpBank(business.digital, cfg.pump_items,
                                            lambda _m: None)
    business.valve_bank = valves_mod.ValveBank(business.digital,
                                               cfg.valve_items,
                                               lambda _m: None)
    sv_dev = devices.SmartValve(lambda: None, 6, bus="b", name="智能执行器1")
    business.smart_valves = [sv_dev]
    store_calls = []
    business.store.insert_alarm = (
        lambda kind, source, text, dev=None:
        store_calls.append((kind, source, text, dev)) or True)
    return business, cfg, sv_dev, store_calls


async def _sv_devices_up(business):
    """把变频器/进水泵/阀 1 都置成"在动"（停机才有可观测的差）。"""
    await business.digital[0].poll(0)            # 刷新 last_ok（新鲜度）
    await business.pump_bank.set_pump(0, True)   # 进水泵 DO6=1
    await business.digital[0].write_do(0, True)  # 阀 1 DO0=1
    business.vfd._running = True


def section_d_fault_edge():
    print("D. 故障边沿：报警（E 码 + dev=9）+ 30s 未恢复才锁存")
    base = tempfile.mkdtemp(prefix="hsf_sv_fault_")
    try:
        _run(_d_fault_edge(base))
    finally:
        shutil.rmtree(base, ignore_errors=True)


async def _d_fault_edge(base):
    business, cfg, sv, store_calls = _fault_rig(base)
    ctl = business.auto_controller
    try:
        # ---- D0 首拍就带故障 ⇒ 也要报（同 VFD：上线即故障必须让人看见）----
        sv.state = proto.HsfValveState.Fault
        sv.fault_text = "E16 电压过低"
        await business._watch_smart_valve_faults(850)
        frames = business.server.alarm_frames()
        check("D0 首拍就带故障也要报（基线不吞故障）",
              len(frames) == 1
              and frames[0].get(proto.KEY_AUTOALARM_DEV)
              == proto.KIND_SMART_VALVE
              and "E16 电压过低" in str(frames[0].get("text")),
              "%r" % (frames,))
        check("D0a 边沿只报警不锁存（自愈口径，未到 30s）",
              ctl.fault_latched is False,
              "latched=%r" % (ctl.fault_latched,))
        await business._watch_smart_valve_faults(860)
        check("D0b 首拍报后基线=True（同一故障再拍不重报）",
              len(business.server.alarm_frames()) == 1,
              "frames=%d" % len(business.server.alarm_frames()))
        business.server.frames = []
        store_calls.clear()

        # ---- D1 首拍基线（健康）⇒ 只记基线不报 ----
        sv.state = proto.HsfValveState.Open
        sv.fault_text = ""
        await business._watch_smart_valve_faults(900)
        check("D1 健康拍只更新基线（不报、不解锁）",
              business.server.alarm_frames() == [] and not ctl.fault_latched,
              "frames=%r latched=%r"
              % (business.server.alarm_frames(), ctl.fault_latched))

        # ---- D2 Fault 边沿（faultStop 缺省 true）⇒ 报警但不立即锁存 ----
        await _sv_devices_up(business)
        business.server.frames = []
        store_calls.clear()
        sv.state = proto.HsfValveState.Fault
        sv.fault_text = "E01 堵转"
        await business._watch_smart_valve_faults(1000)
        frames = business.server.alarm_frames()
        check("D2 推一条告警：kind=设备故障 + dev=9",
              len(frames) == 1
              and frames[0].get("kind") == proto.AUTO_ALARM_DEVICE_FAULT
              and frames[0].get(proto.KEY_AUTOALARM_DEV)
              == proto.KIND_SMART_VALVE,
              "%r" % (frames,))
        check("D2b 文案含设备名 + E 码（E01 堵转）+「已报警」",
              len(frames) == 1
              and "智能执行器1" in str(frames[0].get("text"))
              and "E01 堵转" in str(frames[0].get("text"))
              and "已报警" in str(frames[0].get("text")),
              "%r" % (frames[0].get("text") if frames else None,))
        check("D2c alarms 表一行：source=进水调节阀 + text 含 E 码",
              len(store_calls) == 1 and store_calls[0][1] == "进水调节阀"
              and "E01 堵转" in str(store_calls[0][2]),
              "%r" % (store_calls,))
        check("D2d 边沿不锁存（<30s 自愈窗口，设备照转）",
              ctl.fault_latched is False
              and business.vfd._running is True
              and business.digital[0].do[6] == 1,
              "latched=%r running=%r do6=%r"
              % (ctl.fault_latched, business.vfd._running,
                 business.digital[0].do[6]))

        # ---- D3 边沿去重：同一故障挂着再拍 ⇒ 不重报、不提前锁存 ----
        n_before = len(business.server.alarm_frames())
        await business._watch_smart_valve_faults(1010)
        check("D3 同一故障再拍不重报（不刷爆报警表）",
              len(business.server.alarm_frames()) == n_before
              and len(store_calls) == 1,
              "before=%d after=%d rows=%d"
              % (n_before, len(business.server.alarm_frames()),
                 len(store_calls)))

        # ---- D4 故障在 30s 内自愈 ⇒ 清计时、不锁存、不推恢复帧 ----
        n_before = len(business.server.alarm_frames())
        sv.state = proto.HsfValveState.Open
        sv.fault_text = ""
        await business._watch_smart_valve_faults(1020)
        check("D4 故障自愈：不锁存、不推恢复帧、计时清零",
              ctl.fault_latched is False
              and len(business.server.alarm_frames()) == n_before
              and business._sv_fault_since.get(0, -1) == -1
              and business._sv_fault_latched.get(0) is False,
              "latched=%r before=%d after=%d since=%r"
              % (ctl.fault_latched, n_before,
                 len(business.server.alarm_frames()),
                 business._sv_fault_since.get(0)))

        # ---- D4b 故障持续 >30s（注入假时钟回拨 since）⇒ 才锁存+全停 ----
        # 用真设备边沿造故障，再把 `_sv_fault_since` 回拨 31s（不动墙钟）
        # 模拟"已挂 31s"，避免真睡 30s。
        await _sv_devices_up(business)
        business.server.frames = []
        store_calls.clear()
        sv.state = proto.HsfValveState.Fault
        sv.fault_text = "E09 过力矩"
        await business._watch_smart_valve_faults(1100)
        # 边沿帧只有一条；把 since 回拨到 31s 前，再拍触发锁存。
        business._sv_fault_since[0] = business._now_ms() - 31000
        await business._watch_smart_valve_faults(1110)
        check("D4b 故障持续 >30s ⇒ 才锁存（不重复报警）",
              ctl.fault_latched is True
              and business._sv_fault_latched.get(0) is True
              and len(business.server.alarm_frames()) == 1,
              "latched=%r frames=%d"
              % (ctl.fault_latched, len(business.server.alarm_frames())))
        await asyncio.sleep(0.05)
        check("D4c faultStop=true：变频器已停 / 进水泵 DO6 清 / 阀 1 DO0 清",
              business.vfd._running is False
              and business.digital[0].do[6] == 0
              and business.digital[0].do[0] == 0,
              "running=%r do6=%r do0=%r"
              % (business.vfd._running, business.digital[0].do[6],
                 business.digital[0].do[0]))
        # 30s 已锁存后恢复：控制器锁存仍在（需人工复位），计时标志清。
        sv.state = proto.HsfValveState.Open
        sv.fault_text = ""
        await business._watch_smart_valve_faults(1120)
        check("D4d 30s 已锁存后恢复：仍锁存需人工复位、计时标志清",
              ctl.fault_latched is True
              and business._sv_fault_latched.get(0) is False
              and business._sv_fault_since.get(0, -1) == -1,
              "latched=%r sv_latched=%r since=%r"
              % (ctl.fault_latched, business._sv_fault_latched.get(0),
                 business._sv_fault_since.get(0)))
        ctl.clear_fault("D4 收尾人工复位")
        check("D5 clear_fault 后锁存解除", ctl.fault_latched is False)

        # ---- D6 faultStop=false ⇒ 30s 到点只锁存 + 报警（边沿已报）----
        cfg.smart_valves["fault_stop"] = False       # watcher 每拍读 cfg
        await _sv_devices_up(business)               # 设备重新"在动"
        business.server.frames = []
        store_calls.clear()
        sv.state = proto.HsfValveState.Fault         # Open→Fault 新边沿
        sv.fault_text = "E03 缺相"
        await business._watch_smart_valve_faults(1200)
        frames = business.server.alarm_frames()
        check("D6 只报警：帧仍有 + 文案「已报警」+ E 码",
              len(frames) == 1
              and frames[0].get(proto.KEY_AUTOALARM_DEV)
              == proto.KIND_SMART_VALVE
              and "E03 缺相" in str(frames[0].get("text"))
              and "已报警" in str(frames[0].get("text")),
              "%r" % (frames,))
        check("D6b 边沿不锁存（<30s 窗口）", ctl.fault_latched is False)
        await asyncio.sleep(0.05)
        check("D6c faultStop=false：设备未被停（边沿阶段）",
              business.vfd._running is True
              and business.digital[0].do[6] == 1
              and business.digital[0].do[0] == 1,
              "running=%r do6=%r do0=%r"
              % (business.vfd._running, business.digital[0].do[6],
                 business.digital[0].do[0]))
        # 回拨 since 到 31s 前触发 30s 锁存（faultStop=false ⇒ 不停设备）
        business._sv_fault_since[0] = business._now_ms() - 31000
        await business._watch_smart_valve_faults(1210)
        check("D6d 30s 到点：锁存置位、按 faultStop=false 不停设备",
              ctl.fault_latched is True
              and business.vfd._running is True
              and business.digital[0].do[6] == 1
              and len(business.server.alarm_frames()) == 1,
              "latched=%r running=%r do6=%r frames=%d"
              % (ctl.fault_latched, business.vfd._running,
                 business.digital[0].do[6], len(business.server.alarm_frames())))
        check("D6e alarms 表仍只有边沿那一行（source=进水调节阀）",
              any(s == "进水调节阀" and "E03 缺相" in str(t)
                  for (_k, s, t, _d) in store_calls)
              and len(store_calls) == 1,
              "%r" % (store_calls,))
        ctl.clear_fault("D6 收尾人工复位")

        # ---- D7 停用项占位（None）跳过，不带死调用方 ----
        business.smart_valves = [None]
        await business._watch_smart_valve_faults(1300)
        check("D7 停用项（None 占位）跳过不炸、锁存不受影响",
              ctl.fault_latched is False,
              "latched=%r" % (ctl.fault_latched,))

        # ---- D8 watcher 内部异常被兜住（不外抛，别把 tick 带死）----
        business.smart_valves = [sv]
        sv.state = proto.HsfValveState.Open          # 先回健康再造新边沿
        await business._watch_smart_valve_faults(1350)

        async def _boom(*_a, **_k):
            raise RuntimeError("注入：发布链路炸了")

        business._publish_alarm_event = _boom
        sv.state = proto.HsfValveState.Fault
        sv.fault_text = "E06 丢信"
        ok = True
        try:
            await business._watch_smart_valve_faults(1400)
        except Exception as exc:                     # noqa: BLE001
            ok = False
            check("D8 发布链路异常外抛", False, "%r" % (exc,))
        finally:
            del business._publish_alarm_event        # 撤掉实例遮蔽
        check("D8 watcher 内部异常被 _log_auto_error 兜住（不外抛）", ok)

        # ---- D9 恢复后 clear_fault 能解锁（收尾不留锁存）----
        ctl.clear_fault("用例收尾解除")
        check("D9 收尾解锁", ctl.fault_latched is False)
    finally:
        # [不调 stop_polling] D rig 没起轮询，且假 analog 的 _master 是
        # None（stop_polling 会炸）⇒ 只把执行器 master 幂等收掉。
        for _dev in (getattr(business, "smart_valves", None) or []):
            if _dev is not None:
                await _dev.close()


# ===========================================================================
#   E 段：0x0116 配置面（真 server + 真协议；端口 6311）
# ===========================================================================

def section_e_config_protocol():
    print("E. 0x0116 配置面（GET/SET smart_valves，端口 %d）" % SIM_PORT)
    base = tempfile.mkdtemp(prefix="hsf_sv_cfgset_")
    log = []

    def scenario(errors, port_holder, cfg_path_holder):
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
            # ---- E1/E1b/E2 GET 含 smart_valves 节
            #      （faultStop + items 只读，**每台带逐台 pollMs**）----
            r = c.request(proto.CMD_CONFIG_GET, b"", wait=6.0)
            if not r:
                raise RuntimeError("0x0116 GET 无应答")
            doc = r[1]
            sv = doc.get(proto.CFG_SECTION_SMART_VALVES)
            check("E1 GET 含 smart_valves.faultStop 缺省 true",
                  isinstance(sv, dict)
                  and sv.get(proto.CFGK_SMART_VALVE_FAULT_STOP) is True,
                  "%s" % (sv,))
            check("E1b GET 顶层不再有全组 pollMs（逐台化后已撤）",
                  isinstance(sv, dict)
                  and "pollMs" not in sv,
                  "keys=%s" % (sorted(sv) if isinstance(sv, dict) else None,))
            items = sv.get("items") if isinstance(sv, dict) else None
            check("E2 GET items 只读回显（进水调节阀 · 路 B · 站 6）",
                  isinstance(items, list) and len(items) == 1
                  and items[0].get("name") == "进水调节阀"
                  and items[0].get("bus") == "b"
                  and items[0].get("unit") == 6
                  and items[0].get("enabled") is True,
                  "%s" % (items,))
            check("E2b GET items[0] 带逐台 pollMs 缺省 500",
                  isinstance(items, list) and len(items) == 1
                  and items[0].get(proto.CFGK_SMART_VALVE_ITEM_POLL_MS)
                  == proto.SMART_VALVE_POLL_MS_DEF,
                  "pollMs=%s" % (items[0].get(
                      proto.CFGK_SMART_VALVE_ITEM_POLL_MS)
                      if items else None,))
            # ---- E3 SET faultStop=false：成功 + 局部应答带节 ----
            r = c.request(proto.CMD_CONFIG_SET, bson.encode(
                {"section": proto.CFG_SECTION_SMART_VALVES,
                 proto.CFGK_SMART_VALVE_FAULT_STOP: False}), wait=6.0)
            check("E3 SET faultStop=false ok + 文案 + 局部应答带节",
                  r is not None and r[1].get(proto.KEY_OK) is True
                  and "执行器配置已应用" in str(r[1].get("err") or "")
                  and isinstance(r[1].get(proto.CFG_SECTION_SMART_VALVES),
                                 dict)
                  and r[1][proto.CFG_SECTION_SMART_VALVES].get(
                      proto.CFGK_SMART_VALVE_FAULT_STOP) is False,
                  "%s" % (r[1] if r else None,))
            # ---- E4 GET 回 false ----
            r = c.request(proto.CMD_CONFIG_GET, b"", wait=6.0)
            sv = (r[1] or {}).get(proto.CFG_SECTION_SMART_VALVES) \
                if r else None
            check("E4 GET 回 false",
                  isinstance(sv, dict)
                  and sv.get(proto.CFGK_SMART_VALVE_FAULT_STOP) is False,
                  "%s" % (sv,))
            # ---- E5 落盘 ----
            import json
            with open(cfg_path_holder[0], encoding="utf-8") as fh:
                disk = json.load(fh)
            check("E5 SET 落盘（smart_valves.fault_stop=false）",
                  (disk.get(proto.CFG_SECTION_SMART_VALVES) or {})
                  .get("fault_stop") is False,
                  "%s" % (disk.get(proto.CFG_SECTION_SMART_VALVES),))
            # ---- E6 未知键（items）明确拒（fail-closed）----
            r = c.request(proto.CMD_CONFIG_SET, bson.encode(
                {"section": proto.CFG_SECTION_SMART_VALVES,
                 proto.CFGK_SMART_VALVE_FAULT_STOP: True,
                 "items": []}), wait=6.0)
            check("E6 items 出现在 SET 载荷 ⇒ 明确拒（含「未知配置键」）",
                  r is not None and r[1].get(proto.KEY_OK) is not True
                  and "未知配置键" in str(r[1].get("err") or ""),
                  "%s" % (r[1] if r else None,))
            # ---- E7 被拒后值不半截生效 ----
            r = c.request(proto.CMD_CONFIG_GET, b"", wait=6.0)
            sv = (r[1] or {}).get(proto.CFG_SECTION_SMART_VALVES) \
                if r else None
            check("E7 被拒后 faultStop 仍 false（不半截生效）",
                  isinstance(sv, dict)
                  and sv.get(proto.CFGK_SMART_VALVE_FAULT_STOP) is False,
                  "%s" % (sv,))
            # ---- E8 坏类型（字符串 "false"）明确拒 ----
            r = c.request(proto.CMD_CONFIG_SET, bson.encode(
                {"section": proto.CFG_SECTION_SMART_VALVES,
                 proto.CFGK_SMART_VALVE_FAULT_STOP: "false"}), wait=6.0)
            check("E8 字符串 \"false\" 明确拒（布尔安全语义）",
                  r is not None and r[1].get(proto.KEY_OK) is not True,
                  "%s" % (r[1] if r else None,))
            # ---- E9~E15 itemPollMs（2026-12-03 轮询周期**逐台**远程可设；
            #      原全组 pollMs 键已撤——SET 载荷里出现按未知键拒）----
            r = c.request(proto.CMD_CONFIG_SET, bson.encode(
                {"section": proto.CFG_SECTION_SMART_VALVES,
                 proto.CFGK_SMART_VALVE_ITEMS_POLL_MS: [2000]}), wait=6.0)
            check("E9 SET itemPollMs=[2000] ok + 局部应答 items 回 2000",
                  r is not None and r[1].get(proto.KEY_OK) is True
                  and isinstance(r[1].get(proto.CFG_SECTION_SMART_VALVES),
                                 dict)
                  and (r[1][proto.CFG_SECTION_SMART_VALVES].get("items")
                       or [{}])[0].get(
                           proto.CFGK_SMART_VALVE_ITEM_POLL_MS) == 2000,
                  "%s" % (r[1] if r else None,))
            r = c.request(proto.CMD_CONFIG_GET, b"", wait=6.0)
            sv = (r[1] or {}).get(proto.CFG_SECTION_SMART_VALVES) \
                if r else None
            check("E10 GET items[0].pollMs 回 2000",
                  isinstance(sv, dict)
                  and (sv.get("items") or [{}])[0].get(
                      proto.CFGK_SMART_VALVE_ITEM_POLL_MS) == 2000,
                  "pollMs=%s" % (((sv.get("items") or [{}])[0].get(
                      proto.CFGK_SMART_VALVE_ITEM_POLL_MS))
                      if isinstance(sv, dict) else None,))
            # 落盘 + load 回读（config.load 只读 config_path，不碰 db）。
            chk = cfgmod.Config()
            chk.config_path = cfg_path_holder[0]
            chk.users_path = os.path.join(
                os.path.dirname(cfg_path_holder[0]), "users.json")
            check("E11 落盘且 load 回读 items[0].poll_ms=2000",
                  chk.load() is True
                  and (chk.smart_valve_items or [{}])[0].get(
                      "poll_ms") == 2000,
                  "poll_ms=%s" % ((chk.smart_valve_items or [{}])[0].get(
                      "poll_ms"),))
            # ---- E12~E15 非法 itemPollMs 逐类拒（长度/范围/类型）----
            for _bad, _tag in (([], "E12a"), ([1000, 2000], "E12b"),
                               ([100], "E12c"), ([70000], "E12d"),
                               (["abc"], "E12e"), ([True], "E12f"),
                               (2000, "E12g")):
                r = c.request(proto.CMD_CONFIG_SET, bson.encode(
                    {"section": proto.CFG_SECTION_SMART_VALVES,
                     proto.CFGK_SMART_VALVE_ITEMS_POLL_MS: _bad}), wait=6.0)
                check("%s 非法 itemPollMs=%r 明确拒（文案含 itemPollMs）"
                      % (_tag, _bad),
                      r is not None and r[1].get(proto.KEY_OK) is not True
                      and "itemPollMs" in str(r[1].get("err") or ""),
                      "%s" % (r[1] if r else None,))
            for _bad, _tag in (([100], "E13"), ([70000], "E14")):
                r = c.request(proto.CMD_CONFIG_SET, bson.encode(
                    {"section": proto.CFG_SECTION_SMART_VALVES,
                     proto.CFGK_SMART_VALVE_ITEMS_POLL_MS: _bad}), wait=6.0)
                check("%s 越界 %r 明确拒（文案含 200~60000）" % (_tag, _bad),
                      r is not None and r[1].get(proto.KEY_OK) is not True
                      and "200~60000" in str(r[1].get("err") or ""),
                      "%s" % (r[1] if r else None,))
            r = c.request(proto.CMD_CONFIG_SET, bson.encode(
                {"section": proto.CFG_SECTION_SMART_VALVES,
                 "pollMs": [2000]}), wait=6.0)
            check("E14b 全组 pollMs 键（已撤）出现在 SET ⇒ 按未知键拒",
                  r is not None and r[1].get(proto.KEY_OK) is not True
                  and "未知配置键" in str(r[1].get("err") or "")
                  and "pollMs" in str(r[1].get("err") or ""),
                  "%s" % (r[1] if r else None,))
            r = c.request(proto.CMD_CONFIG_GET, b"", wait=6.0)
            sv = (r[1] or {}).get(proto.CFG_SECTION_SMART_VALVES) \
                if r else None
            check("E15 被拒后 items[0].pollMs 仍 2000（不半截生效）",
                  isinstance(sv, dict)
                  and (sv.get("items") or [{}])[0].get(
                      proto.CFGK_SMART_VALVE_ITEM_POLL_MS) == 2000,
                  "pollMs=%s" % (((sv.get("items") or [{}])[0].get(
                      proto.CFGK_SMART_VALVE_ITEM_POLL_MS))
                      if isinstance(sv, dict) else None,))
            # ---- E16 只读账户（admin）SET 被拒（需管理员）----
            c.close()
            time.sleep(0.3)                  # DenyNew：换会话要隔一拍
            c2 = Client("127.0.0.1", port)
            c2.hello()
            ok2, info2 = c2.login("admin", "admin")
            if not ok2:
                raise RuntimeError("admin 登录失败：%s" % (info2,))
            r = c2.request(proto.CMD_CONFIG_SET, bson.encode(
                {"section": proto.CFG_SECTION_SMART_VALVES,
                 proto.CFGK_SMART_VALVE_FAULT_STOP: True}), wait=6.0)
            check("E16 只读账户 SET 被拒（需管理员）",
                  r is not None and r[1].get(proto.KEY_OK) is not True,
                  "%s" % (r[1] if r else None,))
            c2.close()
        except Exception as exc:                     # noqa: BLE001
            errors.append("%s\n%s" % (exc, traceback.format_exc()))

    async def main():
        cfg, business, server = await _spin(base, log.append)
        errors = []
        port_holder = [server.port]
        cfg_path_holder = [cfg.config_path]
        thread = threading.Thread(
            target=scenario, args=(errors, port_holder, cfg_path_holder),
            name="smart-valve-cfgset")
        thread.start()
        while thread.is_alive():
            await asyncio.sleep(0.02)
        thread.join()
        # [下拍生效口径] 轮询循环 period_dev_attr="poll_ms" 每拍重读设备
        # 对象属性 ⇒ SET 成功即同步了运行期设备的 poll_ms（无需重启轮询
        # 任务）；cfg 条目是单一事实源。
        _sv0 = (business.smart_valves[0]
                if business.smart_valves else None)
        check("E17 运行期：cfg 条目与设备对象 poll_ms 同步为 2000",
              (business.cfg.smart_valve_items or [{}])[0].get("poll_ms")
              == 2000
              and _sv0 is not None and _sv0.poll_ms == 2000,
              "cfg=%s dev=%s"
              % ((business.cfg.smart_valve_items or [{}])[0].get("poll_ms"),
                 getattr(_sv0, "poll_ms", None)))
        await business.stop_polling()
        await server.stop()
        if errors:
            raise RuntimeError(errors[0])

    try:
        asyncio.run(main())
    finally:
        shutil.rmtree(base, ignore_errors=True)


def section_f_per_device_poll():
    """F 段：逐台周期**每台独立**（2026-12-03 itemPollMs 口径）。

    [测什么] 两台执行器分别 SET 300/5000 ⇒ GET 各回各值（一包不串台）+
    设备对象 poll_ms 同步 + 落盘各回各值。顺带用探针设备实证轮询任务真的
    按 dev.poll_ms 每拍重读（每台各按各的周期跑，不退化为全组同周期）。
    """
    print("F. 逐台周期独立（两台分别 300/5000，端口 %d）" % SIM_PORT)
    base = tempfile.mkdtemp(prefix="hsf_sv_perdev_")
    log = []

    def scenario(errors, port_holder):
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
            # ---- F1 SET 两台各一值（一包）----
            r = c.request(proto.CMD_CONFIG_SET, bson.encode(
                {"section": proto.CFG_SECTION_SMART_VALVES,
                 proto.CFGK_SMART_VALVE_ITEMS_POLL_MS: [300, 5000]}),
                wait=6.0)
            check("F1 SET itemPollMs=[300,5000] ok",
                  r is not None and r[1].get(proto.KEY_OK) is True,
                  "%s" % (r[1] if r else None,))
            # ---- F2 GET 各回各值 ----
            r = c.request(proto.CMD_CONFIG_GET, b"", wait=6.0)
            items = ((r[1] or {}).get(proto.CFG_SECTION_SMART_VALVES)
                     or {}).get("items") if r else None
            check("F2 GET items 两台各回各值（300/5000，不串台）",
                  isinstance(items, list) and len(items) == 2
                  and items[0].get(
                      proto.CFGK_SMART_VALVE_ITEM_POLL_MS) == 300
                  and items[1].get(
                      proto.CFGK_SMART_VALVE_ITEM_POLL_MS) == 5000,
                  "%s" % (items,))
            c.close()
        except Exception as exc:                     # noqa: BLE001
            errors.append("%s\n%s" % (exc, traceback.format_exc()))

    async def main():
        # 两台都在**装配前**进 cfg（装配照单建对象 ⇒ SET 的对象同步可达）。
        cfg, business, server = await _spin(
            base, log.append,
            sv_items=[{"name": "执行器A", "bus": "b", "unit": 6,
                       "enabled": True, "poll_ms": 500},
                      {"name": "执行器B", "bus": "b", "unit": 7,
                       "enabled": True, "poll_ms": 500}])
        errors = []
        port_holder = [server.port]
        thread = threading.Thread(
            target=scenario, args=(errors, port_holder),
            name="smart-valve-perdev")
        thread.start()
        while thread.is_alive():
            await asyncio.sleep(0.02)
        thread.join()
        # ---- F3 设备对象逐台同步 ----
        devs = list(business.smart_valves)
        check("F3 两台设备对象 poll_ms 各同步（300/5000）",
              len(devs) == 2 and devs[0].poll_ms == 300
              and devs[1].poll_ms == 5000,
              "%s" % ([getattr(d, "poll_ms", None) for d in devs],))
        # [轮询任务口径实证] _poll_loop(period_dev_attr="poll_ms") 每拍
        # 重读 dev.poll_ms——探针设备实测：300ms 周期跑起来后改 1000，
        # 观测**相邻拍间隔**必须变成 ~1s（改大后旧周期不再回来；拿真实
        # 行为锁，不靠读源码）。改值瞬间的在途 sleep 用的是旧周期（"下拍
        # 生效"的正确语义）⇒ 判相邻间隔而不是判固定时间窗，免竞态。
        marks = []                          # 每拍 monotonic 时刻

        class _ProbeDev(object):
            name = "探针台"
            poll_ms = 300

            async def poll(self, _now):
                marks.append(time.monotonic())

        pdev = _ProbeDev()
        task = asyncio.ensure_future(
            business._poll_loop(pdev, pdev.poll_ms, pdev.name,
                                period_dev_attr="poll_ms"))
        await asyncio.sleep(0.75)          # 300ms 周期 ⇒ ≥2 拍
        n_pre = len(marks)
        check("F4a 300ms 周期下 0.75s 至少 2 拍",
              n_pre >= 2, "n=%d" % n_pre)
        pdev.poll_ms = 1000                # 改大 ⇒ 下一拍起按 1000ms 走
        t0 = marks[-1] if marks else time.monotonic()
        await asyncio.sleep(1.5)
        post = [t for t in marks if t > t0]
        gaps = [round(b - a, 3) for a, b in zip(post, post[1:])]
        check("F4b 改 dev.poll_ms=1000 后相邻拍间隔 ≥0.9s（新周期生效）",
              len(post) >= 2 and gaps and min(gaps) >= 0.9,
              "post=%d gaps=%s" % (len(post), gaps,))
        task.cancel()
        try:
            await task
        except (asyncio.CancelledError, Exception):     # noqa: BLE001
            pass
        # ---- F5 落盘各回各值 ----
        chk = cfgmod.Config()
        chk.config_path = os.path.join(base, "cfg", "smart_valve.json")
        chk.users_path = os.path.join(base, "cfg", "users.json")
        check("F5 落盘 items 两台 poll_ms 各回各值",
              chk.load() is True and len(chk.smart_valve_items) == 2
              and chk.smart_valve_items[0].get("poll_ms") == 300
              and chk.smart_valve_items[1].get("poll_ms") == 5000,
              "%s" % (chk.smart_valve_items,))
        await business.stop_polling()
        await server.stop()
        if errors:
            raise RuntimeError(errors[0])

    try:
        asyncio.run(main())
    finally:
        shutil.rmtree(base, ignore_errors=True)


def section_g_auto_running_zxq_fault():
    """G 段：**自动模式运行中** ZXQ 故障 + faultStop=false（2026-12-15 补洞）。

    [用户口径（2026-12-15）]
      · faultStop=false：错误码故障**只报警 + 锁存**，不停泵/不停模式；
        阀**保持原位**（设备层故障期冻结计时，不写 1999 关到 0）；
        自动模式**继续运行**；
      · 撤码（错误码回 0）：报警锁存**仍在**（必须人工复位），阀恢复正常；
      · 容差 1.0 + 超时 30s（缺省 30000）：10s 行程到位不会被误判超时。

    [为什么补在 e2e] 之前 C 段只测了 faultStop 缺省 true（全停 → 阀关 0），
    D 段只直接调 watcher（无自动序列）；**运行中只报警不停、模式继续、
    撤码恢复**这条组合是本次实锅（"阀自己关到 0 / 自动模式停摆"）的正面
    锁，且走真 sim + 真协议（0x011E 控制 / 0x011D 快照 / CMD_RUN_MODE）。
    """
    print("G. 自动运行中 ZXQ 故障 + faultStop=false（真 sim 端到端）")
    base = tempfile.mkdtemp(prefix="hsf_sv_auto_zxq_")
    log = []
    errors = []
    port_holder = [0]
    holder = {"model": None, "sv": None, "business": None}

    def scenario():
        try:
            port = port_holder[0]
            deadline = time.time() + 15.0
            while time.time() < deadline and not _port_open(port):
                time.sleep(0.1)
            c = Client("127.0.0.1", port)
            c.hello()
            ok, info = c.login("root", "root")
            if not ok:
                raise RuntimeError("root 登录失败：%s" % (info,))

            def q():
                r = c.request(proto.CMD_RUN_MODE, b"", wait=5.0)
                return r[1] if r else {}

            # 订阅报警事件流（事件流非周期遥测——不订收不到帧）
            c._send(proto.MSGCLASS_SUBSCRIBE,
                    proto.TOPIC_AUTO_ALARM & 0xFFFF, proto.DATATYPE_RAW,
                    proto.pack_topic(proto.TOPIC_AUTO_ALARM))

            # ---- 配置：产水模式开进水调节阀（ZXQ）+ 进水泵 + 搅拌泵 ----
            r = c.request(proto.CMD_CONFIG_SET, bson.encode({
                "section": proto.CFG_SECTION_AUTO,
                "modes": {"produce": {
                    "devices": ["valve1", "stirPump", "inletPump",
                                "inletValve"],
                    "stirRpm": 720, "stirReverse": False,
                    "valveControl": {"inletValve": {
                        "mode": "fixed", "openPct": 50.0}}}}}), wait=8.0)
            check("G1 auto 配置（产水含进水调节阀 fixed 50%）ok",
                  r is not None and r[1].get(proto.KEY_OK) is True,
                  "%s" % (r[1] if r else None,))
            r = c.request(proto.CMD_RUN_MODE, bson.encode({"mode": 1}),
                          wait=5.0)
            check("G2 切自动模式 ok", r is not None and r[1].get("ok") is True,
                  "%s" % (r[1] if r else None,))
            r = c.request(proto.CMD_AUTO_CONTROL, bson.encode(
                {"on": True, proto.KEY_AUTO_MODE: "produce"}), wait=8.0)
            check("G3 启动产水 ok", r is not None and r[1].get("ok") is True,
                  "%s" % (r[1] if r else None,))
            # 等进入运行相
            phase = ""
            deadline = time.time() + 20.0
            while time.time() < deadline:
                st = q()
                phase = str(st.get(proto.KEY_AUTO_PHASE) or "")
                if phase == "running":
                    break
                time.sleep(0.3)
            check("G4 进入运行相（阀相/泵相已过）", phase == "running",
                  "phase=%s" % phase)
            # 等进水调节阀收到目标（fixed 50%）且走过一段
            sv = holder.get("sv")
            tgt = getattr(sv, "_cmd_target", None) if sv else None
            check("G5 自动模式已驱动调节阀（目标 50%）",
                  tgt is not None and abs(float(tgt) - 50.0) < 1.0,
                  "target=%r" % tgt)
            model = holder.get("model")
            # 等阀到位（10s 行程给 20s；用 q() 兼保活）
            pos = None
            deadline = time.time() + 20.0
            while time.time() < deadline:
                if model is not None:
                    pos = model.pos
                    if pos is not None and abs(float(pos) - 50.0) <= 1.0:
                        break
                q()
                time.sleep(0.3)
            check("G6 调节阀到位 50%（容差 1.0；缺省 30s 超时未误判）",
                  pos is not None and abs(float(pos) - 50.0) <= 1.0,
                  "pos=%r" % pos)

            # ---- 注入错误码 16（现场同款）----
            model.error_code = 16
            alarm = None
            deadline = time.time() + 10.0
            while time.time() < deadline and alarm is None:
                c.pump(0.1)
                for (topic, adoc, _t) in c.publishes:
                    if topic == proto.TOPIC_AUTO_ALARM \
                            and "ZXQ错误码 16" in str(adoc.get("text") or ""):
                        alarm = adoc
                q()
                time.sleep(0.1)
            check("G7 故障边沿 → 报警帧带原码「ZXQ错误码 16」（dev=9）",
                  alarm is not None
                  and alarm.get(proto.KEY_AUTOALARM_DEV)
                  == proto.KIND_SMART_VALVE,
                  "%r" % (alarm,))
            # [30s 自愈门 2026-12-17] faultStop=false：边沿只报警，
            # 3s 远未到 30s ⇒ 不锁存（autoFault=false），模式继续、设备未停。
            st = q()
            check("G8 faultStop=false：30s 内不锁存（autoFault=false）",
                  st.get(proto.KEY_AUTO_FAULT) is False, "%r" % st)
            # 故障持续 3s（> 1s 采样）→ 阀未被写 1999、位仍 ~50
            time.sleep(3.0)
            regs = model.read(3, 0, 4) if model is not None else []
            check("G9 故障期间阀保持原位（设定寄存器 != 1999，不关到 0）",
                  bool(regs) and regs[2] != 1999
                  and abs(float(model.pos) - 50.0) <= 1.5,
                  "regs=%r pos=%r" % (regs, getattr(model, "pos", None)))
            # 自动模式继续运行：相位仍 running、变频器仍在转
            st = q()
            biz = holder.get("business")
            check("G10 自动模式继续运行（autoPhase=running + 变频器仍转）",
                  st.get(proto.KEY_AUTO_PHASE) == "running"
                  and biz is not None
                  and bool(getattr(biz.vfd, "is_running", lambda: False)()),
                  "st=%r" % ({k: st.get(k) for k in (
                      proto.KEY_AUTO_PHASE, proto.KEY_AUTO_RUNNING,
                      proto.KEY_AUTO_FAULT)},))

            # ---- 撤码（error_code=0）：锁存仍在（必须人工复位），阀恢复 ----
            model.error_code = 0
            time.sleep(1.2)
            rr = c.request(proto.CMD_SMART_VALVE_SNAPSHOT, b"", wait=5.0)
            s0 = (rr[1] if rr else {}) or {}
            check("G11 撤码：errorCode=0 且出 Fault（阀恢复工作能力）",
                  s0.get("s0_errorCode") == 0
                  and s0.get("s0_state") != int(proto.HsfValveState.Fault),
                  "s0_err=%r state=%r" % (s0.get("s0_errorCode"),
                                          s0.get("s0_state")))
            st = q()
            check("G12 30s 内自愈：不锁存（autoFault=false），自动继续运行",
                  st.get(proto.KEY_AUTO_FAULT) is False
                  and st.get(proto.KEY_AUTO_PHASE) == "running",
                  "st=%r" % ({k: st.get(k) for k in (
                      proto.KEY_AUTO_PHASE, proto.KEY_AUTO_FAULT)},))
            # 人工复位（op=4）→ 清锁存；停止 → 干净收尾
            c.request(proto.CMD_AUTO_CONTROL, bson.encode({"op": 2}),
                      wait=5.0)
            c.request(proto.CMD_AUTO_CONTROL, bson.encode({"op": 4}),
                      wait=5.0)
            st = q()
            check("G13 停止 + 复位：报警锁存解除",
                  st.get(proto.KEY_AUTO_FAULT) is False,
                  "st=%r" % ({k: st.get(k) for k in (
                      proto.KEY_AUTO_FAULT, proto.KEY_AUTO_PHASE)},))
            c.close()
        except Exception as exc:                    # noqa: BLE001
            errors.append("%s\n%s" % (exc, traceback.format_exc()))

    async def main():
        cfg, business, server = await _spin(
            base, log.append,
            sv_items=[{"name": "进水调节阀", "bus": "b", "unit": 6,
                       "enabled": True, "poll_ms": 500,
                       "protocol": "zxq"}])
        cfg.smart_valves["fault_stop"] = False     # 用户口径：只报警不停
        errors_holder = errors
        port_holder[0] = server.port
        holder["sv"] = (business.smart_valves[0]
                        if business.smart_valves else None)
        holder["business"] = business
        # 等首拍把虚拟模型挂上（master 懒建）
        deadline = time.time() + 6.0
        while time.time() < deadline and holder["model"] is None:
            mst = getattr(holder["sv"], "_master", None) if holder["sv"] else None
            mdl = mst.models.get(6) if mst is not None else None
            if isinstance(mdl, virtualdev.VirtualZxqSmartValve):
                holder["model"] = mdl
                break
            await asyncio.sleep(0.05)
        check("G0 装配：protocol=zxq → ZxqSmartValve + 虚拟模型在位",
              isinstance(holder["sv"], devices.ZxqSmartValve)
              and isinstance(holder["model"],
                             virtualdev.VirtualZxqSmartValve),
              "%s / %s" % (type(holder["sv"]).__name__,
                           type(holder["model"]).__name__))
        th = threading.Thread(target=scenario, name="sv-auto-zxq")
        th.start()
        while th.is_alive():
            await asyncio.sleep(0.02)
        th.join()
        await business.stop_polling()
        await server.stop()
        if errors_holder:
            raise RuntimeError(errors_holder[0])

    try:
        asyncio.run(main())
    finally:
        shutil.rmtree(base, ignore_errors=True)


def main():
    print("=" * 70)
    print("  智能执行器（485）服务端回归")
    print("=" * 70)
    section_a_config()
    section_b_device()
    section_c_e2e()
    section_d_fault_edge()
    section_e_config_protocol()
    section_f_per_device_poll()
    section_g_auto_running_zxq_fault()
    print("\n汇总：PASS %d / FAIL %d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
