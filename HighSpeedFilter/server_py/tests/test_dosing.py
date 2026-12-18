# -*- coding: utf-8 -*-
"""加药系统（K24 流量计 + RS485 比例调节阀）服务端回归。

[测什么]
  A. 配置面：dosing 节缺省（flow 路B/站7/1000、valve 路B/站8/1000）/
     load 缺节=缺省 / 非法 bus→"b"、unit→7/8、poll_ms→1000（200~60000）
     / save 写回同形状。
  B. 设备层（假 master，只实现 read/write_single——规格 §7 口径）：
     K24 寄存器块解析（计量值 0.217/班累 0.520/总累 0.701/平均 2.27/
     瞬时 2.27/单价 5.00/单位 3/系数 1.000/脉冲 5000/时间戳）；产品信息
     "K24-0114-2C01"；信息区首拍失败不阻塞主数据（下拍重试）；连续 3 拍
     失败才判离线；比例调节阀 FC03 0x0003=0x2328 → 90.00°/100%；
     set_position(50) → FC06 0x0001=4500；超时故障写回当前位置、下一次
     set_position 清超时；健康档。
  C. 真实 App + --sim 端到端（自有端口 6311，不碰 6100/6200）：登录
     root/root → 0x011F 快照全部参数且在线 → 0x0120 快照在线 pos 0 →
     0x0121 控制 pos=60 → 轮询直到 pos≈60（10s 行程 15s 内）→ 主题推送
     一帧 → collect GET 四键存在 → SET dosingFlowPollMs/dosingValvePollMs
     生效（含阀设备对象 poll_ms 同步）→ SET dosingFlowEnabled=false 生效 +
     健康条目 disabled=True + 停用不写离线告警 → 切自动后控制被拒 →
     只读账户被拒 → 再切回手动收尾。
  D. 虚拟模型：K24 模型打包与设备层解码互逆（瞬时 2.27、产品信息）；
     比例阀 10s 行程推进 + 到位吸住 + 位置寄存器回读。
  E. 按配置停用启动 → 远端 collect SET 开回（2026-12-03 复核实锅）：
     SET 当场同步设备对象 enabled（不等重启轮询）；开回后健康/快照/控制闸
     三处口径一致（不得出现「健康未配置 + 快照在线 + 控制已停用」）；直接
     改 cfg 后 start_polling 也按 cfg 兜底重同步。
  G. sim 0x0122 七 op 端到端（锁住「sim 假成功」，2026-12-07）：
     复用 C 段 _spin 真装配 + Client 线程，op1~7 每个都断言写后回读真变
     （0x011F 快照 / 0x0122 应答全量快照），不只看 ok=True；校时注入旧
     时间戳偏移使判据可比；清总累断言 total 显著下降至接近 0；普通用户
     权限闸抽一条断言被拒。

[怎么跑]
    python -I tests/test_dosing.py      # 独立可跑，退出码 0/1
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

# [输出编码] 中文 Windows 默认 cp936 → 打印「→」直接 UnicodeEncodeError
# → 整套测试在打印断言时被打断（退出码还是 0，看着像"跑完了"）。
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
from hsfsrv import autocontrol               # noqa: E402
from hsfsrv import xlink                     # noqa: E402
from test_vfd_ops import Client, login_as    # noqa: E402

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
    cfg.users_path = os.path.join(base, "cfg", "users.json")
    os.makedirs(os.path.join(base, "cfg"), exist_ok=True)
    return cfg


# ===========================================================================
#                A 段：配置面（缺省 / 非法值 / save 往返）
# ===========================================================================

def section_a_config():
    print("A. 配置面（dosing 节缺省 / 非法值 / 往返）")
    base = tempfile.mkdtemp(prefix="hsf_dose_cfg_")
    try:
        cfg = _new_cfg(base)
        check("A1 缺省 dosing.flow = 路B/站7/1000/启用",
              cfg.dosing["flow"] == {"enabled": True, "bus": "b",
                                     "unit": 7, "poll_ms": 1000},
              "%r" % (cfg.dosing["flow"],))
        check("A2 缺省 dosing.valve = 路B/站8/1000/启用",
              cfg.dosing["valve"] == {"enabled": True, "bus": "b",
                                      "unit": 8, "poll_ms": 1000},
              "%r" % (cfg.dosing["valve"],))
        check("A3 八个只读转发属性齐全",
              cfg.enable_dosing_flow is True and cfg.enable_dosing_valve is True
              and cfg.dosing_flow_bus == "b" and cfg.dosing_flow_unit == 7
              and cfg.dosing_flow_poll_ms == 1000
              and cfg.dosing_valve_bus == "b" and cfg.dosing_valve_unit == 8
              and cfg.dosing_valve_poll_ms == 1000,
              "%s/%s/%s/%s/%s/%s/%s/%s"
              % (cfg.enable_dosing_flow, cfg.enable_dosing_valve,
                 cfg.dosing_flow_bus, cfg.dosing_flow_unit,
                 cfg.dosing_flow_poll_ms, cfg.dosing_valve_bus,
                 cfg.dosing_valve_unit, cfg.dosing_valve_poll_ms))

        # ---- 落盘往返（改值）----
        cfg.dosing["flow"] = {"enabled": False, "bus": "a", "unit": 21,
                              "poll_ms": 2500}
        cfg.dosing["valve"] = {"enabled": True, "bus": "b", "unit": 22,
                               "poll_ms": 300}
        check("A4 save 成功", cfg.save() is True)
        cfg2 = _new_cfg(base)
        check("A5 load 成功", cfg2.load() is True)
        check("A6 往返逐键一致（含 bus/unit 修改）",
              cfg2.dosing["flow"] == {"enabled": False, "bus": "a",
                                      "unit": 21, "poll_ms": 2500}
              and cfg2.dosing["valve"] == {"enabled": True, "bus": "b",
                                           "unit": 22, "poll_ms": 300},
              "%r" % (cfg2.dosing,))
        check("A6b 转发属性跟随往返值",
              cfg2.enable_dosing_flow is False and cfg2.dosing_flow_bus == "a"
              and cfg2.dosing_flow_unit == 21
              and cfg2.dosing_flow_poll_ms == 2500,
              "%s/%s/%s/%s" % (cfg2.enable_dosing_flow,
                               cfg2.dosing_flow_bus, cfg2.dosing_flow_unit,
                               cfg2.dosing_flow_poll_ms))

        # ---- 非法值回缺省（bus/unit/poll_ms；bool 严格）----
        import json
        with open(cfg.config_path, encoding="utf-8") as fh:
            doc = json.load(fh)
        doc["dosing"] = {
            "flow": {"enabled": "x", "bus": "z", "unit": 999,
                     "poll_ms": 5},
            "valve": {"bus": 5, "unit": "abc", "poll_ms": "abc"},
        }
        with open(cfg.config_path, "w", encoding="utf-8") as fh:
            json.dump(doc, fh, ensure_ascii=False)
        cfg3 = _new_cfg(base)
        cfg3.load()
        check("A7 非法 bus→b / unit→7・8 / poll_ms→1000（规格 §1）",
              cfg3.dosing["flow"] == {"enabled": True, "bus": "b",
                                      "unit": 7, "poll_ms": 1000}
              and cfg3.dosing["valve"] == {"enabled": True, "bus": "b",
                                           "unit": 8, "poll_ms": 1000},
              "%r" % (cfg3.dosing,))

        # ---- 缺节（老配置文件）= 缺省 ----
        with open(cfg.config_path, encoding="utf-8") as fh:
            doc = json.load(fh)
        doc.pop("dosing", None)
        with open(cfg.config_path, "w", encoding="utf-8") as fh:
            json.dump(doc, fh, ensure_ascii=False)
        cfg4 = _new_cfg(base)
        cfg4.load()
        check("A8 缺节用缺省（老配置零改动）",
              cfg4.dosing["flow"]["unit"] == 7
              and cfg4.dosing["valve"]["unit"] == 8
              and cfg4.dosing_flow_poll_ms == 1000,
              "%r" % (cfg4.dosing,))
        # ---- 越界 poll_ms（<200 / >60000）回缺省 ----
        doc["dosing"] = {"flow": {"poll_ms": 199},
                         "valve": {"poll_ms": 60001}}
        with open(cfg.config_path, "w", encoding="utf-8") as fh:
            json.dump(doc, fh, ensure_ascii=False)
        cfg5 = _new_cfg(base)
        cfg5.load()
        check("A9 poll_ms 越界（199/60001）回 1000",
              cfg5.dosing_flow_poll_ms == 1000
              and cfg5.dosing_valve_poll_ms == 1000,
              "%s/%s" % (cfg5.dosing_flow_poll_ms,
                         cfg5.dosing_valve_poll_ms))
        # ---- sim 旋钮：dosing_sim_flow（规格 §3.3 可配置项）----
        check("A10 缺省 dosing_sim_flow=2.27",
              abs(cfg.dosing_sim_flow - 2.27) < 1e-9,
              "%s" % (cfg.dosing_sim_flow,))
        with open(cfg.config_path, encoding="utf-8") as fh:
            doc = json.load(fh)
        doc["sim"] = {"dosing_flow": 3.5}
        with open(cfg.config_path, "w", encoding="utf-8") as fh:
            json.dump(doc, fh, ensure_ascii=False)
        cfg6 = _new_cfg(base)
        cfg6.load()
        check("A11 sim.dosing_flow 覆盖生效", abs(cfg6.dosing_sim_flow - 3.5)
              < 1e-9, "%s" % (cfg6.dosing_sim_flow,))
        cfg6.save()
        with open(cfg6.config_path, encoding="utf-8") as fh:
            disk = json.load(fh)
        check("A12 save 写回 sim.dosing_flow（load/save 同源）",
              abs(float((disk.get("sim") or {}).get("dosing_flow", 0))
                  - 3.5) < 1e-9,
              "%s" % ((disk.get("sim") or {}).get("dosing_flow"),))

        # ---- [2026-12-14 计量泵最大频率] 缺省 / 非法值回缺省 / save 往返 ----
        check("A13 缺省 dosing_pump_max_freq = 180",
              cfg.dosing_pump_max_freq == 180,
              "%s" % (cfg.dosing_pump_max_freq,))
        # 非法值逐个 load：0/201 越界、"abc" 非数、true 布尔、90.5 非整数
        # （90.5 是「非整数值回缺省」的关键用例）——全部 fail-closed 回 180。
        with open(cfg.config_path, encoding="utf-8") as fh:
            doc = json.load(fh)
        dp_doc = doc.setdefault("dosing_pump", {})
        bad_results = []
        for bad in (0, 201, "abc", True, 90.5):
            dp_doc["max_freq"] = bad
            with open(cfg.config_path, "w", encoding="utf-8") as fh:
                json.dump(doc, fh, ensure_ascii=False)
            cfg_bad = _new_cfg(base)
            cfg_bad.load()
            bad_results.append((bad, cfg_bad.dosing_pump_max_freq))
        check("A14 非法 max_freq（0/201/'abc'/true/90.5）逐个回 180",
              all(v == 180 for _b, v in bad_results),
              "%r" % (bad_results,))
        # save 往返：设 90 → save → 新 cfg load → 90。
        cfg.dosing_pump_max_freq = 90
        cfg_rt = _new_cfg(base)
        check("A15 max_freq save 往返（设 90 → save → 新 cfg load → 90）",
              cfg.save() is True and cfg_rt.load() is True
              and cfg_rt.dosing_pump_max_freq == 90,
              "%s" % (cfg_rt.dosing_pump_max_freq,))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ===========================================================================
#               B 段：设备层（假 master，规格 §7 口径）
# ===========================================================================

class FakeK24Master(object):
    """K24 假 master：寄存器表 + 可注入超时（按帧段）/信息区失败。"""

    def __init__(self):
        self.regs = {}
        self.fail_times = 0          #: >0 时 read 先抛这么多次超时
        #: [分层轮询 2026-12-14] 只针对主数据帧（0x0009 起）的超时注入
        #: ——锁「慢变量失败保留旧值不冒泡」口径用。
        self.fail_main_times = 0
        self.fail_info_times = 0     #: >0 时信息区（0x0003 起）先抛超时
        self.reads = []
        #: [retries 透传 2026-12-14] 设备层逐帧的重试覆盖（慢变量帧 0）。
        self.retries_seen = []

    async def read(self, function, address, count, unit=None,
                   priority=False, retries=None):
        self.reads.append((function, address, count))
        self.retries_seen.append(retries)
        if self.fail_times > 0:
            self.fail_times -= 1
            raise modbus.ModbusTimeout("假 master 注入超时")
        if self.fail_main_times > 0 and address == 0x0009:
            self.fail_main_times -= 1
            raise modbus.ModbusTimeout("假 master 主数据注入超时")
        if self.fail_info_times > 0 and address == 0x0003:
            self.fail_info_times -= 1
            raise modbus.ModbusTimeout("假 master 信息区注入超时")
        if function != 3:
            raise modbus.ModbusError("K24 假 master 只支持 FC03")
        return [int(self.regs.get(address + i, 0)) & 0xFFFF
                for i in range(count)]

    async def write_single(self, function, address, value, unit=None,
                           priority=False):
        self.regs[address] = int(value) & 0xFFFF
        return True


def _k24_regs(dose_raw=217, shift_raw=520, total_raw=701, avg_raw=227,
              instant_raw=227, price=500, unit=3, coef=1000, pulse=5000,
              ts=1700000000, time_unit=0):
    """按规格 §0 布局造一份 K24 寄存器表（32 位量高字在前）。"""

    def w32(v):
        v &= 0xFFFFFFFF
        return (v >> 16) & 0xFFFF, v & 0xFFFF

    regs = {
        0x0000: 7, 0x0001: 0, 0x0002: 0,
        0x0003: 0x0114, 0x0004: 0x2C01,       # 产品 K24-0114-2C01
        0x0005: 0x0100, 0x0006: 0x0001,       # 硬件
        0x0007: 0x0102, 0x0008: 0x0007,       # 软件
        0x0011: price,
        0x0012: unit,
        0x0013: coef,
        0x0014: pulse,
        0x0019: time_unit,
    }
    for base, value in ((0x0009, dose_raw), (0x000B, shift_raw),
                        (0x000D, total_raw), (0x000F, avg_raw),
                        (0x0015, ts), (0x0017, instant_raw)):
        hi, lo = w32(value)
        regs[base] = hi
        regs[base + 1] = lo
    return regs


class FakeDosingValveMaster(object):
    """比例调节阀假 master：FC03 0x0003 当前位置 / FC06 0x0001 目标。"""

    def __init__(self, cur_raw=0):
        self.cur_raw = int(cur_raw)
        self.tgt_raw = None
        self.writes = []
        self.fail_times = 0

    async def read(self, function, address, count, unit=None,
                   priority=False, retries=None):
        if self.fail_times > 0:
            self.fail_times -= 1
            raise modbus.ModbusTimeout("假 master 注入超时")
        if function == 3 and address == 3 and count == 1:
            return [self.cur_raw & 0xFFFF]
        if function == 2 and address == 2:
            return [1]
        raise modbus.ModbusError("阀假 master 不支持 fc=%d addr=0x%04X"
                                 % (function, address))

    async def write_single(self, function, address, value, unit=None,
                           priority=False):
        self.writes.append((function, address, value))
        if function == 6 and address == 1:
            self.tgt_raw = int(value)
        return True


def _make_flow_dev(regs=None, master=None):
    m = master if master is not None else FakeK24Master()
    if regs:
        m.regs.update(regs)
    dev = devices.DosingFlowMeter(lambda: m, 7, bus="b", name="加药流量计")
    return dev, m


def section_b_devices():
    print("B. 设备层（假 master：K24 解析 / 离线判据 / 信息区 / 阀控制）")

    # ---- B1 K24 寄存器块解析（规格 §7 指定值）----
    async def b1():
        dev, m = _make_flow_dev(_k24_regs())
        await dev.poll(1000)
        check("B1a 计量值 0.217 / 班累 0.520 / 总累 0.701（/1000）",
              abs(dev.dose - 0.217) < 1e-9
              and abs(dev.shift_total - 0.520) < 1e-9
              and abs(dev.grand_total - 0.701) < 1e-9,
              "%s/%s/%s" % (dev.dose, dev.shift_total, dev.grand_total))
        check("B1b 平均 2.27 / 瞬时 2.27（/100）",
              abs(dev.avg - 2.27) < 1e-9 and abs(dev.instant - 2.27) < 1e-9,
              "%s/%s" % (dev.avg, dev.instant))
        check("B1c 单价 5.00 / 单位 3 / 系数 1.000 / 脉冲 5000",
              abs(dev.price - 5.0) < 1e-9 and dev.unit_code == 3
              and abs(dev.coefficient - 1.0) < 1e-9 and dev.pulse == 5000,
              "%s/%s/%s/%s" % (dev.price, dev.unit_code,
                               dev.coefficient, dev.pulse))
        check("B1d 时间戳 / 时间单位 0=分钟",
              dev.timestamp == 1700000000 and dev.time_unit == 0,
              "%s/%s" % (dev.timestamp, dev.time_unit))
        check("B1e 产品信息 K24-0114-2C01 + 硬件/软件 8 位十六进制",
              dev.product == "K24-0114-2C01"
              and dev.hardware == "01000001"
              and dev.software == "01020007",
              "%s/%s/%s" % (dev.product, dev.hardware, dev.software))
        check("B1f 在线收口（online/last_ok_ms）",
              dev.online is True and dev.last_ok_ms == 1000
              and dev.last_error == "",
              "online=%r last_ok=%r" % (dev.online, dev.last_ok_ms))
        # 单位码转文字（proto 码表）
        check("B1g 单位码 3 → L",
              proto.DOSING_FLOW_UNIT_TEXT.get(dev.unit_code) == "L",
              "%s" % (proto.DOSING_FLOW_UNIT_TEXT.get(dev.unit_code),))
        # [分层轮询 2026-12-14] 每拍只读 0x0017×3 流速帧；主数据
        # 0x0009×14 每 SLOW_EVERY_POLLS 拍一次（首拍必读）；信息区首拍
        # 一次。**不再有 0x0009×17 一帧连读**——K24 固件处理 17 连读
        # >400ms 超时，每拍首败+重试 ≈800ms 占线，2026-12-14 板端把
        # 共享的 ttyS3 整条总线占死（报警每分钟刷 74 条），已删。
        check("B1h 首拍三帧：主 0x0009×14 + 流速 0x0017×3 + 信息 "
              "0x0003×6（无 17 连读）",
              (3, 0x0009, 14) in m.reads
              and (3, 0x0017, 3) in m.reads
              and (3, 0x0003, 6) in m.reads
              and not any(r[2] == 17 for r in m.reads),
              "%s" % (m.reads,))
        # [retries 透传 2026-12-14] 慢变量帧失败不重试（共享总线占用尖峰
        # 来源：400 超时+400 重试=单拍 800ms），流速帧保持总线缺省重试。
        seen = dict(zip(m.reads, m.retries_seen))
        check("B1h2 慢变量帧 retries=0 / 流速帧保持缺省（None）",
              seen.get((3, 0x0009, 14)) == 0
              and seen.get((3, 0x0017, 3), "缺") is None,
              "%s" % (m.retries_seen,))
    _run(b1())

    # ---- B1i/B1j 分层节奏：非慢拍只读流速帧；第 20 拍主数据再读 ----
    async def b1_layering():
        dev, m = _make_flow_dev(_k24_regs())
        await dev.poll(1000)
        m.regs[0x0017], m.regs[0x0018] = 0x0000, 500   # 瞬时改 5.00
        n_main = len([r for r in m.reads if r[:2] == (3, 0x0009)])
        n_info = len([r for r in m.reads if r[1] == 0x0003])
        await dev.poll(1100)
        check("B1i 第二拍只读流速帧（主数据/信息区不再读），瞬时刷新",
              len([r for r in m.reads if r[:2] == (3, 0x0009)]) == n_main
              and len([r for r in m.reads if r[1] == 0x0003]) == n_info
              and abs(dev.instant - 5.0) < 1e-9 and dev.online is True,
              "reads=%s instant=%s" % (m.reads, dev.instant))
        for i in range(2, devices.DosingFlowMeter.SLOW_EVERY_POLLS + 1):
            await dev.poll(1000 + i * 100)
        n_main20 = len([r for r in m.reads if r[:2] == (3, 0x0009)])
        check("B1j 第 %d 拍（SLOW_EVERY_POLLS）慢变量帧再读一次"
              % devices.DosingFlowMeter.SLOW_EVERY_POLLS,
              n_main20 == n_main + 1
              and abs(dev.instant - 5.0) < 1e-9,
              "n_main=%d→%d" % (n_main, n_main20))
    _run(b1_layering())

    # ---- B1k/B1l 慢变量帧失败语义：成功过保留旧值不冒泡；从未成功过
    #      按整拍失败（不能把"没读到"报成 0）----
    async def b1_slow_fail():
        dev, m = _make_flow_dev(_k24_regs())
        await dev.poll(1000)
        dose_before = dev.dose
        dev._slow_tick = devices.DosingFlowMeter.SLOW_EVERY_POLLS - 1
        m.fail_main_times = 1
        await dev.poll(11000)
        check("B1k 慢变量帧失败（成功过）：保留旧值、在线收口不冒泡",
              dev.online is True and abs(dev.dose - dose_before) < 1e-9
              and abs(dev.instant - 2.27) < 1e-9
              and dev._slow_fail_logged is True,
              "online=%r dose=%s instant=%s slow_logged=%r"
              % (dev.online, dev.dose, dev.instant, dev._slow_fail_logged))
    _run(b1_slow_fail())

    async def b1_slow_first_fail():
        dev, m = _make_flow_dev(_k24_regs())
        m.fail_main_times = 1
        try:
            await dev.poll(1000)
            raised = False
        except modbus.ModbusError:
            raised = True
        check("B1l 首拍主数据失败：按整拍失败计（不收口、不报 0）",
              raised and dev.online is False and dev.last_ok_ms == 0
              and dev.dose == 0.0 and abs(dev.instant - 2.27) < 1e-9,
              "raised=%r online=%r last_ok=%r dose=%s"
              % (raised, dev.online, dev.last_ok_ms, dev.dose))
    _run(b1_slow_first_fail())

    # ---- B2 信息区失败不阻塞主数据（下拍重试）----
    async def b2():
        dev, m = _make_flow_dev(_k24_regs())
        m.fail_info_times = 1
        await dev.poll(1000)
        check("B2a 信息区失败：主数据照常收口、产品暂空",
              dev.online is True and dev.instant == 2.27
              and dev.product == "",
              "online=%r instant=%s product=%r"
              % (dev.online, dev.instant, dev.product))
        await dev.poll(1100)
        check("B2b 下拍重试信息区成功",
              dev.product == "K24-0114-2C01", "%r" % (dev.product,))
        # 信息读成功后不再每拍读（规格：只在首拍/未加载读一次）。
        n_before = len([r for r in m.reads if r[1] == 0x0003])
        await dev.poll(1200)
        n_after = len([r for r in m.reads if r[1] == 0x0003])
        check("B2c 信息区加载后不再每拍读", n_after == n_before,
              "before=%d after=%d" % (n_before, n_after))
    _run(b2())

    # ---- B3 离线 fail streak：连续 3 拍才掉线 ----
    async def b3():
        dev, m = _make_flow_dev(_k24_regs())
        await dev.poll(1000)
        last_instant = dev.instant
        # [隔离 2026-12-14] 本段测的是"连续失败 3 拍才离线"（流速帧），
        # 与慢变量帧无关（分层后失败注入直接命中每拍的 0x0017×3）。
        m.fail_times = 1
        try:
            await dev.poll(1100)
        except modbus.ModbusError:
            pass
        check("B3a 第 1 拍失败仍在线且保留上一拍",
              dev.online and dev.instant == last_instant,
              "online=%r instant=%s" % (dev.online, dev.instant))
        m.fail_times = 1
        try:
            await dev.poll(1200)
        except modbus.ModbusError:
            pass
        check("B3b 第 2 拍失败仍在线", dev.online is True)
        m.fail_times = 1
        try:
            await dev.poll(1300)
        except modbus.ModbusError:
            pass
        check("B3c 第 3 拍失败判离线", dev.online is False)
        health = dev.health(1300, 5000)
        check("B3d 离线健康 = OFFLINE/从站失联",
              health[0] == proto.HEALTH_OFFLINE and health[3] == "从站失联",
              "%s" % (health,))
        check("B3e 停用（enabled=False）健康 = OFFLINE/未配置",
              (lambda h: h[0] == proto.HEALTH_OFFLINE and h[3] == "未配置")(
                  (setattr(dev, "enabled", False) or dev.health(1300, 5000))),
              "%s" % (dev.health(1300, 5000),))
        dev.enabled = True
        # [过期档要"在线但数据老"] B3c 已判离线 → health 走 OFFLINE；先复采
        # 一拍回在线，再按"last_ok 距 now > stale"查 STALE 分支。
        await dev.poll(2000)
        check("B3f 过期健康 = STALE/无有效数据",
              dev.health(2000 + 6000, 5000)[0] == proto.HEALTH_STALE
              and dev.health(2000 + 6000, 5000)[3] == "无有效数据",
              "%s" % (dev.health(2000 + 6000, 5000),))
    _run(b3())

    # ---- B4 比例调节阀：位置解析 + 控制写值 + 超时口径 ----
    async def b4():
        m = FakeDosingValveMaster(cur_raw=0x2328)     # 9000 → 90.00°/100%
        dev = devices.DosingValve(lambda: m, 8, bus="b", name="加药调节阀")
        await dev.poll(1000)
        check("B4a 0x2328 → 90.00° / 100%",
              abs(dev.pos_deg - 90.0) < 1e-9
              and abs(dev.pos_pct - 100.0) < 1e-9,
              "deg=%s pct=%s" % (dev.pos_deg, dev.pos_pct))
        check("B4b 100% → state=Open", dev.state == proto.HsfValveState.Open,
              "%s" % (dev.state,))
        ok, err = await dev.set_position(50)
        check("B4c set_position(50) → FC06 0x0001=4500",
              ok and m.writes[-1] == (6, 1, 4500),
              "%s %s" % (ok, m.writes))
        check("B4d 目标记在途（target=50、状态 Moving）",
              dev.target_pct == 50.0
              and dev.state == proto.HsfValveState.Moving,
              "target=%s state=%s" % (dev.target_pct, dev.state))
        # 超时：位置一直不动（m.cur_raw 保持 9000），超时后把目标写回
        # 当前位置 + 判故障。
        dev.move_timeout_ms = 50
        base_ms = dev._cmd_at
        m.cur_raw = 4000                      # 44.4%（未到 50% 目标）
        await dev.poll(base_ms + 2000)
        check("B4e 超时 → 目标写回当前位置（FC06 0x0001=4000）",
              m.writes[-1] == (6, 1, 4000),
              "%s" % (m.writes[-1],))
        check("B4f 超时 → state=Fault + 文案「动作超时（未到位）」",
              dev.state == proto.HsfValveState.Fault
              and dev.text == "动作超时（未到位）"
              and dev.fault_text == "动作超时（未到位）",
              "state=%s text=%r" % (dev.state, dev.text))
        check("B4g 超时健康 = FAULT + 文案",
              dev.health(base_ms + 2000, 5000)[0] == proto.HEALTH_FAULT,
              "%s" % (dev.health(base_ms + 2000, 5000),))
        ok, _ = await dev.set_position(30)
        check("B4h 下一次 set_position 清超时（重新计时）",
              ok and dev.fault_text == "" and dev._timed_out is False
              and dev._cmd_target == 30.0,
              "fault=%r target=%s" % (dev.fault_text, dev._cmd_target))
        # 到位收口：位置追上目标后不再判超时
        m.cur_raw = 2700                      # 30.0% = 30×90
        await dev.poll(dev._cmd_at + 2000)
        check("B4i 到位收口（不再判超时、状态回 Open 中间位）",
              dev._cmd_active is False
              and dev.state == proto.HsfValveState.Open
              and "中间位" in dev.text,
              "active=%s state=%s text=%r"
              % (dev._cmd_active, dev.state, dev.text))

        # ---- B4j/k 到位容差 3%：现场稳态偏差不再误判超时（2026-12-07）----
        # 现场实测：下发 25°（raw 2500 = 27.78%）稳态停在 22.8°（raw 2280
        # = 25.33%），偏差 2.45% < ARRIVE_TOL_PCT(3%)。旧的 0.5% 判据会
        # 一直判 Moving 直到 20s 超时误报故障。
        ok, _ = await dev.set_position(2500 / 90.0)   # 目标 raw=2500 → 27.78%
        check("B4j 设目标 27.78%（25° 命令）", ok, "%s" % (ok,))
        m.cur_raw = 2280                       # 22.8° = 25.33%，偏差 2.45%
        await dev.poll(dev._cmd_at + 30000)    # 远超 20s 超时窗口
        check("B4j 稳态偏差 2.45% < 3% → 判到位（不超时、不 Fault）",
              dev._cmd_active is False
              and dev._timed_out is False
              and dev.state != proto.HsfValveState.Fault,
              "active=%s timeout=%s state=%s"
              % (dev._cmd_active, dev._timed_out, dev.state))
        # 门要真能拦：偏差 >3% 仍判 Moving + 超时故障（反证不是无条件放行）
        ok, _ = await dev.set_position(2500 / 90.0)
        m.cur_raw = 2000                       # 22.22%，偏差 5.56% > 3%
        await dev.poll(dev._cmd_at + 10)       # 10ms < move_timeout_ms(50)，先看 Moving
        check("B4k 偏差 5.56% > 3% → 仍 Moving（容差门有效）",
              dev._cmd_active is True
              and dev.state == proto.HsfValveState.Moving,
              "active=%s state=%s" % (dev._cmd_active, dev.state))
        await dev.poll(dev._cmd_at + dev.move_timeout_ms + 100)
        check("B4k 超时仍 → Fault（门未破坏超时路径）",
              dev._timed_out is True
              and dev.state == proto.HsfValveState.Fault,
              "timeout=%s state=%s" % (dev._timed_out, dev.state))
    _run(b4())

    # ---- B5 阀健康：未配置 / 离线 / 过期 ----
    async def b5():
        m = FakeDosingValveMaster(cur_raw=0)
        dev = devices.DosingValve(lambda: m, 8, bus="b")
        dev.enabled = False
        check("B5a 未配置 → OFFLINE/未配置",
              dev.health(0, 5000)[0] == proto.HEALTH_OFFLINE
              and dev.health(0, 5000)[3] == "未配置",
              "%s" % (dev.health(0, 5000),))
        dev.enabled = True
        check("B5b 从未上线 → OFFLINE/从站失联",
              dev.health(0, 5000)[3] == "从站失联",
              "%s" % (dev.health(0, 5000),))
        await dev.poll(1000)
        check("B5c 新鲜 → OK", dev.health(1100, 5000)[0] == proto.HEALTH_OK)
        check("B5d 过期 → STALE/无有效数据",
              dev.health(1000 + 6000, 5000)[0] == proto.HEALTH_STALE
              and dev.health(1000 + 6000, 5000)[3] == "无有效数据",
              "%s" % (dev.health(1000 + 6000, 5000),))
    _run(b5())


# ===========================================================================
#               D 段：虚拟模型（打包/解码互逆 + 行程推进）
# ===========================================================================

def section_d_virtual():
    print("D. 虚拟模型（K24 互逆 / 比例阀行程）")

    class _ModelAsMaster(object):
        """把寄存器模型包成 master 接口（read/write_single 带 unit 形参）。

        [为什么不直接塞模型] 设备层按 master 协议调用（read(..., unit=)）；
        内存模型是 master 之下的被调方（VirtualMaster 负责这层转接），
        测试里用这层薄适配对齐真实调用形状。
        """

        def __init__(self, model, unit=None):
            self.model = model
            self.unit = unit

        async def read(self, function, address, count, unit=None,
                   priority=False, retries=None):
            return self.model.read(function, address, count)

        async def write_single(self, function, address, value, unit=None,
                           priority=False):
            self.model.write_single(function, address, value)
            return True

    async def d1():
        model = virtualdev.VirtualDosingFlowMeter(base_instant=2.27, unit=7)
        dev = devices.DosingFlowMeter(lambda: None, 7)
        dev._master = _ModelAsMaster(model, 7)  # type: ignore[assignment]
        # 设备层要 master.read/write_single；适配层给同形状接口
        await dev.poll(1000)
        check("D1a 模型打包 → 设备层解出瞬时 2.27 / 平均 2.27",
              abs(dev.instant - 2.27) < 0.02 and abs(dev.avg - 2.27) < 0.02,
              "%s/%s" % (dev.instant, dev.avg))
        check("D1b 产品信息 K24-0114-2C01（规格 §0 示例）",
              dev.product == "K24-0114-2C01", "%r" % (dev.product,))
        check("D1c 单价 5.00 / 单位 3 / 系数 1.000 / 脉冲 5000 / 时间单位 0",
              abs(dev.price - 5.0) < 1e-9 and dev.unit_code == 3
              and abs(dev.coefficient - 1.0) < 1e-9 and dev.pulse == 5000
              and dev.time_unit == 0,
              "%s/%s/%s/%s/%s" % (dev.price, dev.unit_code,
                                  dev.coefficient, dev.pulse,
                                  dev.time_unit))
        # 累加：睡 150ms 再读，计量值应已增长（2.27 L/min × 0.15s ≈ 0.006 L）
        # [分层轮询 2026-12-14] 累计是慢变量（每 SLOW_EVERY_POLLS 拍读
        # 一次）→ 拨到慢拍边界再读，锁的就是"慢变量拍能读到累加值"。
        d0 = dev.dose
        await asyncio.sleep(0.15)
        dev._slow_tick = devices.DosingFlowMeter.SLOW_EVERY_POLLS - 1
        await dev.poll(1200)
        check("D1d 计量值/班累/总累随时间累加",
              dev.dose > d0 and dev.shift_total > 0 and dev.grand_total > 0,
              "dose %s→%s shift=%s total=%s"
              % (d0, dev.dose, dev.shift_total, dev.grand_total))
        check("D1e 时间戳随时间递增",
              dev.timestamp >= 1700000000, "%s" % (dev.timestamp,))
    _run(d1())

    async def d2():
        model = virtualdev.VirtualDosingValve(unit=8, travel_ms=1000)
        model.write_single(6, 1, 4500)         # 目标 50% (4500 raw = 45°)
        deadline = time.monotonic() + 4.0
        while time.monotonic() < deadline and model.raw < 4495:
            model.on_access()
            await asyncio.sleep(0.01)
        check("D2a 行程推进到位（travel 1s，目标 4500）",
              abs(model.raw - 4500) <= 5, "raw=%s" % (model.raw,))
        check("D2b FC03 0x0003 回读同值",
              model.read(3, 3, 1)[0] == 4500,
              "%s" % (model.read(3, 3, 1),))
        check("D2c FC02 0x0002 地址位 = 1",
              model.read(2, 2, 1) == [1], "%s" % (model.read(2, 2, 1),))
        # 设备层互逆：模型 4500 → 50.0% / 45.00°
        dev = devices.DosingValve(lambda: None, 8)
        dev._master = _ModelAsMaster(model, 8)  # type: ignore[assignment]
        await dev.poll(1000)
        check("D2d 模型 4500 → 设备层 50.0% / 45.00°",
              abs(dev.pos_pct - 50.0) <= 0.1
              and abs(dev.pos_deg - 45.0) <= 0.1,
              "%s/%s" % (dev.pos_pct, dev.pos_deg))
        # 缺省行程 10s（规格 §3.3）：0→9000 全程 10s
        model2 = virtualdev.VirtualDosingValve(unit=8)
        check("D2e 缺省满行程 10s", model2.travel_ms == 10000,
              "%s" % (model2.travel_ms,))
    _run(d2())


# ===========================================================================
#   E 段：按配置停用启动 → 远端 collect SET 开回（2026-12-03 复核实锅）
# ===========================================================================
#
# [实锅] dev.enabled 只在 build_devices 写一次：若服务端按配置文件以
# dosingFlowEnabled/dosingValveEnabled=false 启动、之后经远端 collect SET
# 打开，则 cfg 变 true、轮询按 cfg 起来（online=True、快照 ready/在线），
# 但设备对象 dev.enabled 仍是 False → 健康表「未配置」、控制闸「已停用」、
# 快照「就绪/在线」三处口径互相矛盾。修法：SET 当场同步 + start_polling
# 每次按 cfg 兜底重同步；本段把两条路径都钉住。

class _Sess(object):
    """_h_dosing_valve_control 用的最小会话桩（权限被 patch 放行）。"""


async def _e_disabled_start_remote_enable(base):
    cfg = _new_cfg(base, "dosing_off_start.json")
    cfg.port = 0
    cfg.enable_serial = True
    cfg.sim_enabled = False          # 不建虚拟从站（停用台本来也不建模）
    cfg.storage.enabled = False
    cfg.dosing["flow"]["enabled"] = False
    cfg.dosing["valve"]["enabled"] = False
    business = app_mod.App(cfg, log=lambda m: None)
    business.build_devices()
    df = business.dosing_flow
    dv = business.dosing_valve
    check("E1 按配置停用启动：对象恒建但 enabled=false",
          df is not None and dv is not None
          and df.enabled is False and dv.enabled is False,
          "flow=%r valve=%r" % (df.enabled if df else None,
                                dv.enabled if dv else None))
    # 注入假 master 让轮询"真成功"（模拟真机；sim 下停用台不建模）
    fm = FakeK24Master()
    fm.regs.update(_k24_regs())
    df._master = fm
    vm = FakeDosingValveMaster(cur_raw=0)
    dv._master = vm
    check("E2 停用态健康 = OFFLINE/未配置（与 cfg 停用一致）",
          (lambda h: h[0] == proto.HEALTH_OFFLINE and h[3] == "未配置")(
              df.health(1000, 5000))
          and (lambda h: h[0] == proto.HEALTH_OFFLINE and h[3] == "未配置")(
              dv.health(1000, 5000)),
          "%s / %s" % (df.health(1000, 5000), dv.health(1000, 5000)))

    # 远端 collect SET 开回（与 0x0117 同一入口）
    c1 = business._cfg_set_collect_key(proto.CFGK_DOSING_FLOW_ENABLED, True)
    c2 = business._cfg_set_collect_key(proto.CFGK_DOSING_VALVE_ENABLED, True)
    check("E3 SET 开回：cfg 与设备对象 enabled 同步为 true（不等重启轮询）",
          c1 == (True, True) and c2 == (True, True)
          and business.cfg.enable_dosing_flow is True
          and business.cfg.enable_dosing_valve is True
          and df.enabled is True and dv.enabled is True,
          "flow=%r valve=%r" % (df.enabled, dv.enabled))

    # 轮询成功（真机口径）
    await df.poll(1000)
    await dv.poll(1000)
    check("E4 开回后轮询成功：online=true 且健康转正常（不再是「未配置」）",
          df.online is True and dv.online is True
          and df.health(1000, 5000)[0] == proto.HEALTH_OK
          and dv.health(1000, 5000)[0] == proto.HEALTH_OK,
          "%s / %s" % (df.health(1000, 5000), dv.health(1000, 5000)))

    entries = business.collect_health(1000)
    by_kind = {e.kind: e for e in entries
               if e.kind in (proto.KIND_DOSING_FLOW,
                             proto.KIND_DOSING_VALVE)}
    check("E5 健康条目与快照同口径：OK/online/disabled=false"
          "（不是「未配置」/「已停用」）",
          proto.KIND_DOSING_FLOW in by_kind
          and proto.KIND_DOSING_VALVE in by_kind
          and by_kind[proto.KIND_DOSING_FLOW].health == proto.HEALTH_OK
          and by_kind[proto.KIND_DOSING_VALVE].health == proto.HEALTH_OK
          and by_kind[proto.KIND_DOSING_FLOW].disabled is False
          and by_kind[proto.KIND_DOSING_VALVE].disabled is False,
          "%s" % ({k: (e.health, e.disabled, e.text)
                   for k, e in by_kind.items()},))
    fdoc = business._dosing_flow_doc()
    vdoc = business._dosing_valve_doc()
    check("E6 快照三口径一致：ready/online 且 disabled=false",
          fdoc.get(proto.DF_KEY_READY) is True
          and fdoc.get(proto.DF_KEY_ONLINE) is True
          and fdoc.get(proto.DF_KEY_DISABLED) is False
          and vdoc.get(proto.DV_KEY_READY) is True
          and vdoc.get(proto.DV_KEY_ONLINE) is True
          and vdoc.get(proto.DV_KEY_DISABLED) is False,
          "%s / %s" % (fdoc.get(proto.DF_KEY_DISABLED),
                       vdoc.get(proto.DV_KEY_DISABLED)))

    # 控制闸：不得再回「已停用」（修复前 dev.enabled=False 会误拒）
    replies = []

    async def _reply(session, rid, code, ok, err=None, extra=None):
        replies.append((ok, err))

    business._reply = _reply
    import hsfsrv.permissions as _perm
    _orig_can = _perm.can
    _perm.can = lambda session, perm: True
    try:
        await business._h_dosing_valve_control(
            _Sess(), 1, proto.CMD_DOSING_VALVE_CONTROL,
            bson.encode({proto.DV_KEY_POS_REQ: 10}))
    finally:
        _perm.can = _orig_can
    check("E7 开回后控制放行（不再误回「已停用」）",
          bool(replies) and replies[0][0] is True,
          "%r" % (replies,))

    # ---- start_polling 兜底同步（直接改 cfg 绕过 SET 也必须一致）----
    async def _restart_and_cancel():
        await business.start_polling()
        tasks = list(business._poll_tasks)
        business._poll_tasks = []
        for t in tasks:
            t.cancel()
        for t in tasks:
            try:
                await t
            except (asyncio.CancelledError, Exception):  # noqa: BLE001
                pass

    cfg.dosing["flow"]["enabled"] = False
    cfg.dosing["valve"]["enabled"] = False
    await _restart_and_cancel()
    check("E8 start_polling 按 cfg 兜底重同步 enabled=false",
          df.enabled is False and dv.enabled is False,
          "flow=%r valve=%r" % (df.enabled, dv.enabled))
    cfg.dosing["flow"]["enabled"] = True
    cfg.dosing["valve"]["enabled"] = True
    await _restart_and_cancel()
    check("E9 start_polling 兜底重同步 enabled=true",
          df.enabled is True and dv.enabled is True,
          "flow=%r valve=%r" % (df.enabled, dv.enabled))


def section_e_disabled_start_remote_enable():
    print("E. 按配置停用启动 → 远端 collect SET 开回（三口径一致）")
    base = tempfile.mkdtemp(prefix="hsf_dose_off_")
    try:
        _run(_e_disabled_start_remote_enable(base))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ===========================================================================
#          C 段：真实 App + --sim 端到端（自有端口 6311）
# ===========================================================================

SIM_PORT = 6311


def _port_open(port):
    import socket
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.settimeout(0.2)
        try:
            sock.connect(("127.0.0.1", port))
            return True
        except OSError:
            return False


async def _spin(base, log, port=SIM_PORT):
    """起一份**真实装配**的 sim 服务端（虚拟加药两台走缺省 10s 行程）。

    [端口] 规格 §7 指定 6311；但该端口与本仓 test_smart_valve 的 SIM_PORT
    相同，并发跑（或别的回归实例残留）时 bind 会 EADDRINUSE → 退回系统
    分配的空闲端口（port=0，xlink.Server.start 会把实际端口回填到
    server.port）——端到端链路与断言完全不变，只是不抢固定端口。
    """
    cfg = _new_cfg(base, "dosing_e2e.json")
    cfg.port = port
    cfg.sim_enabled = True
    cfg.storage.enabled = False            # e2e 不落盘
    users = auth_mod.UserStore(cfg.users_path)
    users.create_defaults()
    business = app_mod.App(cfg, log=log)
    business.build_devices()               # Virtual* 全真装配（同 __main__）
    server = xlink.Server(cfg.port, users, log=log, require_auth=True)
    business.attach(server)
    try:
        await server.start()
    except OSError:
        # 6311 被占（并发实例）：换系统分配的空闲端口重起（同一份业务
        # 装配，只重挂链路层；断言不放宽）。
        cfg.port = 0
        server = xlink.Server(0, users, log=log, require_auth=True)
        business.attach(server)
        await server.start()
    await business.start_polling()
    return cfg, business, server


def section_c_e2e():
    print("C. 真实 App + --sim 端到端（端口 %d）" % SIM_PORT)
    base = tempfile.mkdtemp(prefix="hsf_dose_e2e_")
    log = []

    def scenario(errors, port_holder, hooks):
        try:
            port = port_holder[0]
            # [启动等待 20s] 只放宽**等待窗口**（并发跑回归/CPU 满载时服务端
            # 起来变慢），断言与 §7 的 15s 行程判据不变。
            deadline = time.time() + 20
            while time.time() < deadline and not _port_open(port):
                time.sleep(0.1)
            c = Client("127.0.0.1", port)
            c.hello()
            ok, info = c.login("root", "root")
            if not ok:
                raise RuntimeError("root 登录失败：%s" % (info,))

            # ---- C1 流量计快照：等在线（总线队列首拍约 3~5s；负载下放宽
            #      到 30s——只是等待预算，在线本身仍是断言）----
            flow_doc = {}
            deadline = time.time() + 30.0
            while time.time() < deadline:
                r = c.request(proto.CMD_DOSING_FLOW_SNAPSHOT, b"", wait=6.0)
                if r and isinstance(r[1], dict):
                    flow_doc = r[1]
                    if flow_doc.get(proto.DF_KEY_ONLINE) is True:
                        break
                time.sleep(0.2)
            check("C1 0x011F 快照在线（加药流量计）",
                  flow_doc.get(proto.DF_KEY_ONLINE) is True,
                  "%s" % (flow_doc.get(proto.DF_KEY_ONLINE),))
            keys = [proto.DF_KEY_INSTANT, proto.DF_KEY_AVG,
                    proto.DF_KEY_DOSE, proto.DF_KEY_SHIFT, proto.DF_KEY_TOTAL,
                    proto.DF_KEY_UNIT, proto.DF_KEY_UNIT_TEXT,
                    proto.DF_KEY_TIME_UNIT, proto.DF_KEY_PRICE,
                    proto.DF_KEY_COEFFICIENT, proto.DF_KEY_PULSE,
                    proto.DF_KEY_TIMESTAMP, proto.DF_KEY_PRODUCT,
                    proto.DF_KEY_HARDWARE, proto.DF_KEY_SOFTWARE,
                    proto.DF_KEY_BUS, proto.DF_KEY_UNIT_ID,
                    proto.DF_KEY_READY]
            missing = [k for k in keys if k not in flow_doc]
            check("C2 快照含全部参数键（规格 §4 键面）",
                  not missing and flow_doc.get(proto.DF_KEY_READY) is True,
                  "missing=%r" % (missing,))
            # [分层轮询 2026-12-14] 在线判据只看每拍流速帧；累计/参数是
            # 慢变量（每 SLOW_EVERY_POLLS 拍 = sim poll 500ms×20 = 10s 刷
            # 一次，首拍偶发失败还要再等一轮）→ 值断言前等慢变量首刷。
            deadline = time.time() + 30.0
            while time.time() < deadline:
                flow_doc = {}
                r = c.request(proto.CMD_DOSING_FLOW_SNAPSHOT, b"", wait=6.0)
                if r and isinstance(r[1], dict):
                    flow_doc = r[1]
                if float(flow_doc.get(proto.DF_KEY_DOSE, 0) or 0) > 0.0 \
                        and int(flow_doc.get(proto.DF_KEY_UNIT, 0) or 0) == 3:
                    break
                time.sleep(0.5)
            check("C3 参数值合理（瞬时 2.27 / 单位 3=L / 单价 5.00 / "
                  "产品 K24-0114-2C01 / 站7·路b）",
                  abs(float(flow_doc.get(proto.DF_KEY_INSTANT, 0)) - 2.27) < 0.2
                  and flow_doc.get(proto.DF_KEY_UNIT) == 3
                  and flow_doc.get(proto.DF_KEY_UNIT_TEXT) == "L"
                  and abs(float(flow_doc.get(proto.DF_KEY_PRICE, 0)) - 5.0)
                  < 1e-6
                  and flow_doc.get(proto.DF_KEY_PRODUCT) == "K24-0114-2C01"
                  and flow_doc.get(proto.DF_KEY_UNIT_ID) == 7
                  and flow_doc.get(proto.DF_KEY_BUS) == "b",
                  "%s" % ({k: flow_doc.get(k) for k in keys[:6]},))

            # ---- C4 阀快照：等在线 + pos 0（等待预算 20s，判据不变）----
            valve_doc = {}
            deadline = time.time() + 20.0
            while time.time() < deadline:
                r = c.request(proto.CMD_DOSING_VALVE_SNAPSHOT, b"", wait=6.0)
                if r and isinstance(r[1], dict):
                    valve_doc = r[1]
                    if valve_doc.get(proto.DV_KEY_ONLINE) is True:
                        break
                time.sleep(0.2)
            check("C4 0x0120 快照在线且 pos=0（初始关位）",
                  valve_doc.get(proto.DV_KEY_ONLINE) is True
                  and abs(float(valve_doc.get(proto.DV_KEY_POS, -1))) < 0.5
                  and valve_doc.get(proto.DV_KEY_UNIT_ID) == 8,
                  "%s" % ({k: valve_doc.get(k) for k in
                           (proto.DV_KEY_ONLINE, proto.DV_KEY_POS,
                            proto.DV_KEY_UNIT_ID)},))

            # ---- C5 主题推送：订阅后等一帧 ----
            c._send(proto.MSGCLASS_SUBSCRIBE,
                    proto.TOPIC_DOSING_VALVE_STATUS & 0xFFFF,
                    proto.DATATYPE_RAW,
                    proto.pack_topic(proto.TOPIC_DOSING_VALVE_STATUS))
            push_seen = False
            deadline = time.time() + 3.0
            while time.time() < deadline and not push_seen:
                c.pump(0.1)
                for (topic, pdoc, _ts) in c.publishes:
                    if topic == proto.TOPIC_DOSING_VALVE_STATUS \
                            and proto.DV_KEY_ONLINE in pdoc:
                        push_seen = True
            check("C5 主题推送一帧（TOPIC_DOSING_VALVE_STATUS）", push_seen)

            # ---- C6 控制 pos=60 ----
            r = c.request(proto.CMD_DOSING_VALVE_CONTROL,
                          bson.encode({proto.DV_KEY_POS_REQ: 60}), wait=6.0)
            if not r:
                raise RuntimeError("0x0121 控制无应答")
            rdoc = r[1]
            check("C6 控制应答 ok + 全量快照 + 目标 60",
                  rdoc.get(proto.KEY_OK) is True
                  and abs(float(rdoc.get(proto.DV_KEY_TARGET, -9)) - 60.0)
                  < 0.05
                  and proto.DV_KEY_RAW in rdoc,
                  "ok=%r target=%s err=%r"
                  % (rdoc.get(proto.KEY_OK), rdoc.get(proto.DV_KEY_TARGET),
                     rdoc.get(proto.KEY_ERR)))
            # ---- C7 轮询直到 pos ≈ 60（10s 行程给 15s）----
            pos = None
            deadline = time.time() + 15.0
            while time.time() < deadline:
                rr = c.request(proto.CMD_DOSING_VALVE_SNAPSHOT, b"", wait=3.0)
                if rr and isinstance(rr[1], dict):
                    pos = rr[1].get(proto.DV_KEY_POS)
                    if pos is not None and abs(float(pos) - 60.0) <= 0.5:
                        break
                time.sleep(0.2)
            check("C7 行程到位（pos 接近 60，10s 行程 15s 内）",
                  pos is not None and abs(float(pos) - 60.0) <= 0.5,
                  "pos=%s" % (pos,))
            rr = c.request(proto.CMD_DOSING_VALVE_SNAPSHOT, b"", wait=6.0)
            vdoc = rr[1] if rr else {}
            check("C8 到位后 pos/deg/target/targetDeg/state 齐全",
                  vdoc.get(proto.DV_KEY_ONLINE) is True
                  and abs(float(vdoc.get(proto.DV_KEY_POS) or -1) - 60.0) <= 0.5
                  and abs(float(vdoc.get(proto.DV_KEY_DEG) or -1) - 54.0) <= 0.5
                  and abs(float(vdoc.get(proto.DV_KEY_TARGET) or -1) - 60.0)
                  <= 0.5
                  and abs(float(vdoc.get(proto.DV_KEY_TARGET_DEG) or -1) - 54.0)
                  <= 0.5
                  and vdoc.get(proto.DV_KEY_STATE) in
                  (int(proto.HsfValveState.Open),
                   int(proto.HsfValveState.Moving)),
                  "%s" % ({k: vdoc.get(k) for k in
                           (proto.DV_KEY_POS, proto.DV_KEY_DEG,
                            proto.DV_KEY_TARGET, proto.DV_KEY_TARGET_DEG,
                            proto.DV_KEY_STATE)},))

            # ---- C9 健康表：两条 kind=10/11 在线 ----
            # [采样前拉新 last_ok 2026-12-07] 「数据过期」判据 =
            # now-last_ok > max(5000, 采集周期×3)（DosingFlowMeter.health，
            # hsfsrv/devices.py:2204-2211；阈值见 App._dosing_stale_ms，
            # hsfsrv/app.py:7267-7289）。上面 C4~C8 的阀快照轮询 + 10s 行程
            # 把同一条 485 总线（事务间隙 200ms + 多从站排队）占满，流量计
            # 的轮询拍可能已超过 5s 未收口 → 单次采样会偶发 STALE（实测
            # health=2/在线）。0x011F 快照在服务端走 read_fresh（现读一次）
            # → 不 OK 就先拉新再重查（穷尽 15s 才判失败）。判据不放宽：
            # 最终 health 仍必须 == HEALTH_OK。
            deadline = time.time() + 15.0
            while True:
                rr = c.request(proto.CMD_DEVICE_HEALTH, b"", wait=6.0)
                hdoc = rr[1] if rr else {}
                found = {}
                for i in range(int(hdoc.get("devCount", 0) or 0)):
                    kind = hdoc.get("d%d_kind" % i)
                    if kind in (proto.KIND_DOSING_FLOW,
                                proto.KIND_DOSING_VALVE):
                        found[kind] = {
                            "name": hdoc.get("d%d_name" % i),
                            "health": hdoc.get("d%d_health" % i),
                            "online": hdoc.get("d%d_online" % i),
                            "addr": hdoc.get("d%d_addr" % i),
                            "disabled": hdoc.get("d%d_disabled" % i),
                        }
                both_ok = (
                    found.get(proto.KIND_DOSING_FLOW, {}).get("health")
                    == proto.HEALTH_OK
                    and found.get(proto.KIND_DOSING_VALVE, {}).get("health")
                    == proto.HEALTH_OK)
                if both_ok or time.time() >= deadline:
                    break
                # 现读一次流量计（read_fresh）拉新 last_ok，再查健康。
                c.request(proto.CMD_DOSING_FLOW_SNAPSHOT, b"", wait=6.0)
                time.sleep(0.2)
            check("C9 健康表两条 kind=10/11 且在线正常",
                  proto.KIND_DOSING_FLOW in found
                  and proto.KIND_DOSING_VALVE in found
                  and found[proto.KIND_DOSING_FLOW]["name"] == "加药流量计"
                  and found[proto.KIND_DOSING_VALVE]["name"] == "加药调节阀"
                  and found[proto.KIND_DOSING_FLOW]["health"] == proto.HEALTH_OK
                  and found[proto.KIND_DOSING_VALVE]["health"]
                  == proto.HEALTH_OK,
                  "%s" % (found,))
            check("C10 健康地址含站号（7/8）",
                  "站 7" in str(found.get(proto.KIND_DOSING_FLOW, {})
                                .get("addr") or "")
                  and "站 8" in str(found.get(proto.KIND_DOSING_VALVE, {})
                                    .get("addr") or ""),
                  "%s" % ({k: v.get("addr") for k, v in found.items()},))

            # ---- C11 collect GET 四键 ----
            r = c.request(proto.CMD_CONFIG_GET, b"", wait=6.0)
            col = (r[1] or {}).get("collect") if r else None
            keys4 = (proto.CFGK_DOSING_FLOW_ENABLED,
                     proto.CFGK_DOSING_FLOW_POLL_MS,
                     proto.CFGK_DOSING_VALVE_ENABLED,
                     proto.CFGK_DOSING_VALVE_POLL_MS)
            check("C11 collect GET 四键存在且缺省 1000/true",
                  isinstance(col, dict)
                  and all(k in col for k in keys4)
                  and col.get(proto.CFGK_DOSING_FLOW_POLL_MS) == 1000
                  and col.get(proto.CFGK_DOSING_VALVE_POLL_MS) == 1000
                  and col.get(proto.CFGK_DOSING_FLOW_ENABLED) is True
                  and col.get(proto.CFGK_DOSING_VALVE_ENABLED) is True,
                  "%s" % ({k: (col or {}).get(k) for k in keys4},))

            # ---- C12 SET 四键（周期 + 停用）----
            r = c.request(proto.CMD_CONFIG_SET, bson.encode({
                "section": "collect",
                proto.CFGK_DOSING_FLOW_POLL_MS: 3000,
                proto.CFGK_DOSING_VALVE_POLL_MS: 2000,
            }), wait=6.0)
            check("C12 SET 两台周期 ok + 应答回显",
                  r is not None and r[1].get(proto.KEY_OK) is True
                  and (r[1].get("collect") or {}).get(
                      proto.CFGK_DOSING_FLOW_POLL_MS) == 3000
                  and (r[1].get("collect") or {}).get(
                      proto.CFGK_DOSING_VALVE_POLL_MS) == 2000,
                  "%s" % (r[1] if r else None,))
            r = c.request(proto.CMD_CONFIG_GET, b"", wait=6.0)
            col = (r[1] or {}).get("collect") or {}
            check("C13 SET 后 GET 回 3000/2000（运行期生效）",
                  col.get(proto.CFGK_DOSING_FLOW_POLL_MS) == 3000
                  and col.get(proto.CFGK_DOSING_VALVE_POLL_MS) == 2000,
                  "%s/%s" % (col.get(proto.CFGK_DOSING_FLOW_POLL_MS),
                             col.get(proto.CFGK_DOSING_VALVE_POLL_MS)))
            # ---- C14 停用流量计：GET 回 false、健康条目 disabled ----
            r = c.request(proto.CMD_CONFIG_SET, bson.encode({
                "section": "collect",
                proto.CFGK_DOSING_FLOW_ENABLED: False,
            }), wait=6.0)
            check("C14 SET dosingFlowEnabled=false ok",
                  r is not None and r[1].get(proto.KEY_OK) is True
                  and (r[1].get("collect") or {}).get(
                      proto.CFGK_DOSING_FLOW_ENABLED) is False,
                  "%s" % (r[1] if r else None,))
            r = c.request(proto.CMD_DOSING_FLOW_SNAPSHOT, b"", wait=6.0)
            fdoc = r[1] if r else {}
            check("C15 停用后流量计快照 ready=false + disabled=true + "
                  "text=已停用",
                  fdoc.get(proto.DF_KEY_READY) is False
                  and fdoc.get(proto.DF_KEY_DISABLED) is True
                  and fdoc.get(proto.DF_KEY_TEXT) == "已停用"
                  and fdoc.get(proto.DF_KEY_ONLINE) is False,
                  "%s" % ({k: fdoc.get(k) for k in
                           (proto.DF_KEY_READY, proto.DF_KEY_DISABLED,
                            proto.DF_KEY_TEXT, proto.DF_KEY_ONLINE)},))
            hooks["disable"].set()
            if not hooks["disabled_ready"].wait(20.0):
                raise RuntimeError("停用健康检查超时（async 侧未就绪）")
            check("C16 停用条目 disabled=True（健康表）",
                  hooks["result"]["disabled"] is True
                  and hooks["result"]["no_offline_alarm"] is True,
                  "%r" % (hooks["result"],))
            # 恢复启用（收尾不留停用态）
            c.request(proto.CMD_CONFIG_SET, bson.encode({
                "section": "collect",
                proto.CFGK_DOSING_FLOW_ENABLED: True,
            }), wait=6.0)
            # [停用→启用后 disabled 必须回落 false 2026-12-03 复核] 网页/
            # 桌面按 disabled 区分「已停用」，卡在 true 会让恢复后仍显示停用。
            r = c.request(proto.CMD_DOSING_FLOW_SNAPSHOT, b"", wait=6.0)
            fdoc = r[1] if r else {}
            check("C15b 恢复启用后快照 disabled=false + ready=true",
                  fdoc.get(proto.DF_KEY_DISABLED) is False
                  and fdoc.get(proto.DF_KEY_READY) is True
                  and proto.DF_KEY_TEXT not in fdoc,
                  "%s" % ({k: fdoc.get(k) for k in
                           (proto.DF_KEY_DISABLED, proto.DF_KEY_READY,
                            proto.DF_KEY_TEXT)},))

            # ---- C17 闸门：自动模式拒绝 / 只读账户拒绝 ----
            r = c.request(proto.CMD_RUN_MODE, bson.encode({"mode": 1}),
                          wait=6.0)
            check("C17a 切自动成功",
                  r is not None and r[1].get(proto.KEY_OK) is True,
                  "%s" % (r[1] if r else None,))
            r = c.request(proto.CMD_DOSING_VALVE_CONTROL,
                          bson.encode({proto.DV_KEY_POS_REQ: 10}), wait=6.0)
            check("C17b 自动模式下控制被拒（同口径文案）",
                  r is not None and r[1].get(proto.KEY_OK) is not True
                  and "远程控制已被禁用" in str(r[1].get(proto.KEY_ERR) or ""),
                  "%s" % (r[1] if r else None,))
            c.request(proto.CMD_RUN_MODE, bson.encode({"mode": 0}), wait=6.0)
            c.close()

            time.sleep(0.3)
            c2 = Client("127.0.0.1", port)
            c2.hello()
            ok2, info2 = c2.login("admin", "admin")
            if not ok2:
                raise RuntimeError("admin 登录失败：%s" % (info2,))
            r = c2.request(proto.CMD_DOSING_VALVE_CONTROL,
                           bson.encode({proto.DV_KEY_POS_REQ: 10}), wait=6.0)
            check("C18 只读账户控制被拒（需操作者/管理员）",
                  r is not None and r[1].get(proto.KEY_OK) is not True,
                  "%s" % (r[1] if r else None,))
            r = c2.request(proto.CMD_DOSING_FLOW_SNAPSHOT, b"", wait=6.0)
            check("C18b 只读账户快照可用",
                  r is not None and isinstance(r[1], dict)
                  and proto.DF_KEY_READY in r[1],
                  "%s" % (r[1] if r else None,))
            c2.close()
            # ---- C19 参数闸：缺 pos / 越界明确拒 ----
            c3, _ = login_as("127.0.0.1", port, "root", "root")
            r = c3.request(proto.CMD_DOSING_VALVE_CONTROL,
                           bson.encode({"x": 1}), wait=6.0)
            check("C19 缺 pos 明确拒",
                  r is not None and r[1].get(proto.KEY_OK) is not True,
                  "%s" % (r[1] if r else None,))
            r = c3.request(proto.CMD_DOSING_VALVE_CONTROL,
                           bson.encode({proto.DV_KEY_POS_REQ: 150}), wait=6.0)
            check("C19b pos 越界（150）明确拒",
                  r is not None and r[1].get(proto.KEY_OK) is not True,
                  "%s" % (r[1] if r else None,))
            c3.close()
        except Exception as exc:                    # noqa: BLE001
            errors.append("%s\n%s" % (exc, traceback.format_exc()))

    async def main():
        cfg, business, server = await _spin(base, log.append)
        errors = []
        port_holder = [server.port]
        hooks = {
            "disable": threading.Event(),
            "disabled_ready": threading.Event(),
            "result": {},
        }
        thread = threading.Thread(
            target=scenario, args=(errors, port_holder, hooks),
            name="dosing-e2e")
        thread.start()
        done_disable = False
        try:
            while thread.is_alive():
                if hooks["disable"].is_set() and not done_disable:
                    done_disable = True
                    await asyncio.sleep(0.1)   # 让 collect SET 落地
                    entries = business.collect_health(business._now_ms())
                    df = [e for e in entries
                          if e.kind == proto.KIND_DOSING_FLOW]
                    # [停用不写离线告警] 与 test_device_guard K 段同款：
                    # _record_health_edges 对 disabled 条目整条跳过。
                    rows = []
                    business.store.insert_alarm = (
                        lambda kind, source, text, now_ms=None, dev=None:
                        rows.append((str(kind), str(source), str(text)))
                        or True)
                    business._health_prev = {
                        "加药流量计": proto.HEALTH_OK}
                    business._record_health_edges(entries,
                                                  business._now_ms())
                    business.store.insert_alarm = (
                        lambda *a, **k: True)
                    hooks["result"]["disabled"] = bool(
                        df and df[0].disabled)
                    hooks["result"]["no_offline_alarm"] = not rows
                    hooks["disabled_ready"].set()
                await asyncio.sleep(0.02)
        finally:
            thread.join()
            # ---- 装配自检 ----
            df_dev = business.dosing_flow
            dv_dev = business.dosing_valve
            check("C0 装配：两台设备对象与 cfg 对位（路B 站7/8）",
                  df_dev is not None and dv_dev is not None
                  and df_dev.unit_id == 7 and dv_dev.unit_id == 8
                  and df_dev.bus == "b" and dv_dev.bus == "b")
            fmaster = getattr(df_dev, "_master", None)
            vmaster = getattr(dv_dev, "_master", None)
            fmodel = (fmaster.models.get(7) if fmaster else None)
            vmodel = (vmaster.models.get(8) if vmaster else None)
            check("C0b sim：K24 模型挂 路B 站7、比例阀模型挂 路B 站8",
                  isinstance(fmodel, virtualdev.VirtualDosingFlowMeter)
                  and isinstance(vmodel, virtualdev.VirtualDosingValve),
                  "flow=%s valve=%s"
                  % (type(fmodel).__name__, type(vmodel).__name__))
            # [只挂配置的那条 bus 2026-12-03 复核实锅] mount_dosing 曾不判
            # cfg 的 bus → 两台模型同时挂到路 A 与路 B（另一条总线上有同
            # 站号时还会误报"站号冲突"）。两台都配在路 B → 路 A 的从站表
            # 里不得出现 7/8（路 A master 由变频器轮询懒建，已在线）。
            amaster = getattr(business.vfd, "_master", None)
            check("C0d sim：路A 从站表不含加药站号（只挂配置 bus）",
                  amaster is not None
                  and 7 not in amaster.models and 8 not in amaster.models,
                  "路A=%s" % (sorted(getattr(amaster, "models", {}) or {}),))
            # ---- 阀设备对象 poll_ms 与 SET 同步（C12 的 2000）----
            check("C0c SET dosingValvePollMs → 设备对象 poll_ms 同步",
                  dv_dev.poll_ms == 2000, "%s" % (dv_dev.poll_ms,))
            await business.stop_polling()
            await server.stop()
        if errors:
            raise RuntimeError(errors[0])

    try:
        asyncio.run(main())
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ---------------------------------------------------------------------------

# ===========================================================================
#          F 段：加药调节阀故障边沿 → 报警 + 锁存（2026-12-05）
# ===========================================================================

class _FakeFaultCtl(object):
    def __init__(self):
        self.calls = []

    def raise_fault(self, kind, text, now_ms, stop_devices=True,
                    enqueue_alarm=True):
        self.calls.append((kind, text, bool(stop_devices),
                           bool(enqueue_alarm)))


class _FakeDosingValveState(object):
    def __init__(self):
        self.enabled = True
        self.state = proto.HsfValveState.Closed
        self.fault_text = ""


async def _f_valve_fault(base):
    business = object.__new__(app_mod.App)
    business.cfg = cfgmod.Config()           # smart_valves.fault_stop 缺省
    dev = _FakeDosingValveState()
    business.dosing_valve = dev
    business._dv_faulted = None
    frames = []
    logs = []

    async def _publish(kind, text, dev_kind, now_ms):
        frames.append((kind, str(text), int(dev_kind)))

    business._publish_alarm_event = _publish
    business._log_with_store = lambda text, cat: logs.append(str(text))
    business._log_auto_error = lambda exc: logs.append("ERR:%s" % exc)
    ctl = _FakeFaultCtl()
    business.auto_controller = ctl

    dev.state = proto.HsfValveState.Fault
    dev.fault_text = "动作超时（未到位）"
    await business._watch_dosing_valve_fault(1000)
    check("F1 加药调节阀故障首拍即报（kind=7 + dev=KIND_DOSING_VALVE）",
          len(frames) == 1
          and frames[0][0] == proto.AUTO_ALARM_DEVICE_FAULT
          and frames[0][2] == proto.KIND_DOSING_VALVE
          and "加药调节阀故障" in frames[0][1]
          and "动作超时（未到位）" in frames[0][1],
          "%r" % (frames,))
    # [30s 自愈门 2026-12-17] 边沿只报警不锁存（<30s 窗口）
    check("F2 faultStop 缺省 true：边沿只报警不锁存（<30s 自愈门）",
          len(ctl.calls) == 0 and "已报警" in frames[0][1],
          "%r" % (ctl.calls,))

    # 同一故障不重复报（边沿），且未满 30s 不锁存
    await business._watch_dosing_valve_fault(1100)
    check("F3 故障持续不重复报警（只认边沿）、未到 30s 不锁存",
          len(frames) == 1 and len(ctl.calls) == 0,
          "frames=%d calls=%r" % (len(frames), ctl.calls))

    # 故障在 30s 内自愈：只留日志、不锁存、计时清零
    dev.state = proto.HsfValveState.Closed
    dev.fault_text = ""
    await business._watch_dosing_valve_fault(1200)
    check("F4 故障 30s 内自愈：只留日志、不锁存、计时清零",
          len(frames) == 1 and len(ctl.calls) == 0
          and business._dv_fault_since == -1
          and any("加药调节阀故障已消失" in t for t in logs)
          and any("秒内自愈，未锁存" in t for t in logs),
          "logs=%r since=%r" % (logs, business._dv_fault_since))

    # 再次故障 + faultStop=false：边沿只报警，30s 到点才锁存（不停设备）
    business.cfg.smart_valves["fault_stop"] = False
    dev.state = proto.HsfValveState.Fault
    dev.fault_text = "动作超时（未到位）"
    await business._watch_dosing_valve_fault(1300)
    check("F5 faultStop=false：再次故障边沿仍报、未锁存",
          len(frames) == 2 and len(ctl.calls) == 0
          and "已报警" in frames[-1][1],
          "frames=%d calls=%r" % (len(frames), ctl.calls))
    # 回拨 since 到 31s 前模拟持续故障 ⇒ 30s 到点才锁存（不重复报警）
    business._dv_fault_since = business._now_ms() - 31000
    await business._watch_dosing_valve_fault(1310)
    check("F6 故障持续 >30s：才锁存、按 faultStop=false 不停设备、"
          "不重复报警",
          len(ctl.calls) == 1 and ctl.calls[0][2] is False
          and len(frames) == 2 and business._dv_fault_latched is True,
          "frames=%d calls=%r latched=%r"
          % (len(frames), ctl.calls, business._dv_fault_latched))


def section_f_valve_fault():
    print("F. 加药调节阀故障边沿（30s 自愈门：先报警，>30s 才锁存）")
    base = tempfile.mkdtemp(prefix="hsf_dose_fault_")
    try:
        _run(_f_valve_fault(base))
    finally:
        shutil.rmtree(base, ignore_errors=True)


# ===========================================================================
#     G 段：sim 0x0122 七个 op 端到端（写后回读真变，锁住「假成功」）
# ===========================================================================
#
# [为什么单开一段] 此前 server_py/tests 没有任何 CMD_DOSING_FLOW_CONTROL /
# DOSING_FLOW_OP_* 用例，sim 虚拟从站 write_single 空转（写回 ok 但寄存器
# 不变）长期没被拦住。本段复用 C 段的 _spin 真装配 + Client 线程口径：
# 每个 op 都取「发命令前的 0x011F 快照」与「0x0122 应答里的全量快照」
# （app.py:10034 extra=self._dosing_flow_doc()）对比工程值——**只断言
# ok=True 不算通过**。
#
# [校时判据为什么要注入偏移] 虚拟模型初始化时间戳基准就是 time.time()，
# 若只比较「前后 timestamp 不同」，正常墙钟每秒都会涨，空操作也能蒙混。
# 这里在 async 侧（线程启动前）把模型 _ts0 拉回 2 小时，使校时前的快照
# 时间戳明显偏旧；op6 必须把 timestamp 拉回服务端当前秒（±5s）才算真写。
# 注入只碰 sim 模型内存、不停轮询/不改产品代码路径，命令仍走真协议。

# 七 op 的写入目标值（与 sim 缺省值都不同，避免「恰好相等」蒙混）：
#   缺省：price=5.00 / unit=3 / coefficient=1.000 / pulse=5000 /
#        timeUnit=0 / timestamp≈now / total 持续累加
G_OP_CASES = (
    (proto.DOSING_FLOW_OP_PRICE, "price", 7.25, proto.DF_KEY_PRICE, 7.25,
     "单价"),
    (proto.DOSING_FLOW_OP_UNIT, "unit", 6, proto.DF_KEY_UNIT, 6, "单位"),
    (proto.DOSING_FLOW_OP_COEFFICIENT, "coefficient", 1.25,
     proto.DF_KEY_COEFFICIENT, 1.25, "系数"),
    (proto.DOSING_FLOW_OP_PULSE, "pulse", 4321, proto.DF_KEY_PULSE, 4321,
     "校正脉冲"),
    (proto.DOSING_FLOW_OP_TIME_UNIT, "timeUnit", 1,
     proto.DF_KEY_TIME_UNIT, 1, "时间单位"),
)


def _g_snapshot(c, wait=6.0):
    """取一档 0x011F 快照；无应答/离线返回空 dict（判据里会红）。"""
    r = c.request(proto.CMD_DOSING_FLOW_SNAPSHOT, b"", wait=wait)
    return r[1] if r and isinstance(r[1], dict) else {}


def _g_control(c, payload, wait=6.0):
    """发一条 0x0122，返回 (ok, err, 应答全量快照)。"""
    r = c.request(proto.CMD_DOSING_FLOW_CONTROL,
                  bson.encode(payload), wait=wait)
    if not r:
        return False, "无应答", {}
    doc = r[1] if isinstance(r[1], dict) else {}
    return doc.get(proto.KEY_OK) is True, str(doc.get(proto.KEY_ERR) or ""), doc


def _g_flow_control_scenario(errors, port_holder, hooks):
    """客户端线程：七 op 端到端 + 权限闸（与 C 段同款异常兜底）。"""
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

        # ---- 等在线（与 C1 同款：总线首拍 3~5s，负载下放宽到 30s）----
        base = {}
        deadline = time.time() + 30.0
        while time.time() < deadline:
            base = _g_snapshot(c)
            if base.get(proto.DF_KEY_ONLINE) is True:
                break
            time.sleep(0.2)
        check("G0a 基线快照在线（等首拍）",
              base.get(proto.DF_KEY_ONLINE) is True,
              "online=%s" % (base.get(proto.DF_KEY_ONLINE),))
        # master 懒建（首次 poll 才有模型）：在线后请求 async 侧注入校时
        # 偏移，再重新取一档快照作为校时判据基线。
        hooks["want_offset"].set()
        if not hooks["offset_done"].wait(10.0):
            raise RuntimeError("校时偏移注入超时（async 侧未就绪）")
        deadline = time.time() + 10.0
        while time.time() < deadline:
            base = _g_snapshot(c)
            if isinstance(base.get(proto.DF_KEY_TIMESTAMP), int) \
                    and base[proto.DF_KEY_TIMESTAMP] < time.time() - 3000:
                break
            time.sleep(0.2)
        check("G0b 基线快照在线且时间戳已注入偏移（校时判据前提）",
              base.get(proto.DF_KEY_ONLINE) is True
              and isinstance(base.get(proto.DF_KEY_TIMESTAMP), int)
              and base[proto.DF_KEY_TIMESTAMP] < time.time() - 3000,
              "online=%s ts=%s now=%.0f"
              % (base.get(proto.DF_KEY_ONLINE),
                 base.get(proto.DF_KEY_TIMESTAMP), time.time()))

        # ---- G1~G5：五个参数 op，写后从 0x0122 应答快照回读真值 ----
        for idx, (op, key, value, snap_key, expect, label) in enumerate(
                G_OP_CASES, start=1):
            before = _g_snapshot(c)
            ok, err, doc = _g_control(c, {"op": op, key: value})
            got = doc.get(snap_key)
            old = before.get(snap_key)
            check("G%d op%d 写%s：ok + 回读真变（%s→%s，期望 %s）"
                  % (idx, op, label, old, got, expect),
                  ok and err == "" and got is not None
                  and abs(float(got) - float(expect)) < 1e-6
                  and (old is None or abs(float(old) - float(expect)) >= 1e-6),
                  "ok=%r err=%r before=%s after=%s"
                  % (ok, err, old, got))

        # ---- G6：校时（时间戳必须跳回服务端当前秒，不能停在注入的旧基准）----
        before_ts = _g_snapshot(c).get(proto.DF_KEY_TIMESTAMP)
        t0 = time.time()
        ok, err, doc = _g_control(c, {"op": proto.DOSING_FLOW_OP_SYNC_TIME})
        after_ts = doc.get(proto.DF_KEY_TIMESTAMP)
        now = time.time()
        check("G6 op6 校时：ok + 无 AttributeError + 时间戳跳到服务端当前秒",
              ok and "AttributeError" not in err
              and isinstance(before_ts, int) and isinstance(after_ts, int)
              and after_ts - before_ts > 3000
              and abs(after_ts - now) <= 5,
              "ok=%r err=%r ts=%s→%s now=%.0f 耗时=%.2fs"
              % (ok, err, before_ts, after_ts, now, now - t0))
        # 再取一档 0x011F 独立复核（不只看应答里的快照）
        r2 = _g_snapshot(c)
        follow_ts = r2.get(proto.DF_KEY_TIMESTAMP)
        check("G6b 0x011F 独立快照确认校时回读值",
              isinstance(follow_ts, int) and abs(follow_ts - time.time()) <= 5,
              "ts=%s now=%.0f" % (follow_ts, time.time()))

        # ---- G7：清总累（total 归零或显著下降，允许 sim 持续累加小容差）----
        # [分层轮询 2026-12-14] 累计是慢变量（10s 刷一次）→ 等首刷非零
        # 再清（等的是产品分层节奏，不是放宽断言）。
        deadline = time.time() + 30.0
        before_total = 0.0
        while time.time() < deadline:
            before_total = float(_g_snapshot(c).get(proto.DF_KEY_TOTAL, 0) or 0)
            if before_total > 0.0:
                break
            time.sleep(0.5)
        ok, err, doc = _g_control(c, {"op": proto.DOSING_FLOW_OP_CLEAR_TOTAL})
        after_total = float(doc.get(proto.DF_KEY_TOTAL, -1)
                            if doc.get(proto.DF_KEY_TOTAL) is not None else -1)
        # [容差口径] sim 模型按 2.27 L/min 持续累加：清完到应答回来
        # （read_fresh + 网络往返，负载下数秒）total 已从 0 涨到 0.07~0.2。
        # 判据 = 显著下降（相对 <25%，假成功只会继续涨）+ 绝对小值
        # （<0.5 L ≈ 13s 累加量，覆盖慢应答）。
        check("G7 op7 清总累：ok + total 真归零（或显著下降至接近 0）",
              ok and err == "" and before_total > 0.0
              and 0.0 <= after_total <= 0.5
              and after_total < before_total * 0.25,
              "ok=%r err=%r total=%s→%s"
              % (ok, err, before_total, after_total))
        r3 = _g_snapshot(c)
        follow_total = float(r3.get(proto.DF_KEY_TOTAL, -1)
                             if r3.get(proto.DF_KEY_TOTAL) is not None else -1)
        check("G7b 0x011F 独立快照确认总累清零",
              0.0 <= follow_total <= 0.5
              and follow_total < before_total * 0.25,
              "total=%s before=%s" % (follow_total, before_total))

        # ---- G8：普通用户（admin）参数写入被权限闸拒绝 ----
        time.sleep(0.3)
        c2 = Client("127.0.0.1", port)
        c2.hello()
        ok2, info2 = c2.login("admin", "admin")
        if not ok2:
            raise RuntimeError("admin 登录失败：%s" % (info2,))
        ok_r, err_r, doc_r = _g_control(
            c2, {"op": proto.DOSING_FLOW_OP_PRICE, "price": 9.99})
        check("G8 普通用户（admin）0x0122 写参数被拒",
              ok_r is False and bool(err_r)
              and doc_r.get(proto.KEY_OK) is not True,
              "ok=%r err=%r" % (ok_r, err_r))
        # 只读账户快照仍可用（权限闸只拦写）
        check("G8b 普通用户快照仍可读",
              proto.DF_KEY_PRICE in _g_snapshot(c2))
        c2.close()
        c.close()
    except Exception as exc:                            # noqa: BLE001
        errors.append("%s\n%s" % (exc, traceback.format_exc()))


def section_g_flow_control():
    print("G. sim 0x0122 七 op 端到端（写后回读真变，防假成功）")
    base = tempfile.mkdtemp(prefix="hsf_dose_ctrl_")
    log = []
    errors = []
    try:
        async def main():
            cfg, business, server = await _spin(base, log.append)
            hooks = {
                "want_offset": threading.Event(),
                "offset_done": threading.Event(),
            }
            port_holder = [server.port]
            thread = threading.Thread(
                target=_g_flow_control_scenario,
                args=(errors, port_holder, hooks),
                name="dosing-flow-control")
            thread.start()
            done_offset = False
            try:
                while thread.is_alive():
                    if hooks["want_offset"].is_set() and not done_offset:
                        done_offset = True
                        # 注入校时判据前提：把 sim 模型时间戳基准拉回 2 小时。
                        # master 懒建，在线后这里 _master 已是 VirtualMultiMaster。
                        dev = business.dosing_flow
                        master = getattr(dev, "_master", None)
                        model = (master.models.get(7)
                                 if hasattr(master, "models") else None)
                        if not isinstance(model,
                                          virtualdev.VirtualDosingFlowMeter):
                            raise RuntimeError(
                                "sim K24 模型装配缺失，无法注入校时偏移")
                        model._ts0 = time.time() - 7200.0
                        model._elapsed_s = 0.0
                        check("G-pre sim 模型注入校时偏移 7200s", True,
                              "ts0=%.0f" % model._ts0)
                        hooks["offset_done"].set()
                    await asyncio.sleep(0.02)
            finally:
                thread.join()
                await business.stop_polling()
                await server.stop()
            if errors:
                raise RuntimeError(errors[0])

        asyncio.run(main())
    finally:
        shutil.rmtree(base, ignore_errors=True)


def section_h_pump_raw_range():
    """加药计量泵频率换算：设备实测量程钳位（2026-12-14 板上写测试实锤）。

    设备实际可接受 raw 上限 180（90%）：写 200 设备回显值被固件钳到
    180 → 与请求对账 fail-closed「写应答与请求不符」（现场用户拖 100%
    触发）；写 0 同样被钳到 1 → 下限即 1。换算基数 RAW_FULL=200 不变
    （pct_of 读回 180 → 90% 语义正确），只有下发钳位用 RAW_MAX。
    """
    print("H. 加药计量泵频率换算（满量程=180，2026-12-14 用户拍板）")
    dev = devices.DosingPump(lambda: None, 9, bus="a")
    check("H1 raw_of(100) == 180（100% = 满量程）",
          dev.raw_of(100) == 180, "%s" % (dev.raw_of(100),))
    check("H2 raw_of(90) == 162（90% × 1.8）",
          dev.raw_of(90) == 162, "%s" % (dev.raw_of(90),))
    check("H3 raw_of(45) == 81（正常换算）",
          dev.raw_of(45) == 81, "%s" % (dev.raw_of(45),))
    check("H4 raw_of(0) 下限 1（设备把 0 钳到 1，下发侧先钳）",
          dev.raw_of(0) == 1, "%s" % (dev.raw_of(0),))
    check("H5 pct_of(180) == 100.0（读回语义：180=100% 满量程）",
          abs(dev.pct_of(180) - 100.0) < 1e-9,
          "%s" % (dev.pct_of(180),))


def section_j_pump_max_freq():
    """加药计量泵「最大频率」配置（2026-12-14 用户拍板做成配置）。

    公式单一事实源 autocontrol.dosing_pump_freq_raw：
    raw=clamp(round(flowSet/maxFlow×maxFreq), 1, maxFreq)（2026-12-15
    加药阀 flowSet 改 L/h 后与 maxFlow（数值 10 = 10 L/h）同量纲，
    60 倍换算取消）。maxFreq = 满标频率原始值
    （int 1~180，缺省 180=固件实测满量程），只改公式斜率；maxFlow 配置键
    与设备层 RAW_FULL/pct_of 一律不动。
    """
    print("J. 计量泵最大频率（公式 8 检：斜率 / 钳位 / 同量纲 / 除零防御）")
    f = autocontrol.dosing_pump_freq_raw
    check("J1 (flowSet=120, max=10, maxFreq=180) → 180（同量纲满标）",
          f(120, 10, 180) == 180, "%s" % (f(120, 10, 180),))
    check("J2 (flowSet=120, max=10, maxFreq=90) → 90（钳上限）",
          f(120, 10, 90) == 90, "%s" % (f(120, 10, 90),))
    # [2026-12-15 同量纲] max=10 L/h；flowSet 直接 L/h，量程内 3 L/h
    # 能看出 maxFreq 斜率（3/10×180=54）。
    check("J3 (flowSet=3, max=10, maxFreq=90) → 27（斜率随 maxFreq）",
          f(3, 10, 90) == 27, "%s" % (f(3, 10, 90),))
    check("J3b (flowSet=3, max=10, maxFreq=180) → 54（斜率翻倍）",
          f(3, 10, 180) == 54, "%s" % (f(3, 10, 180),))
    check("J4 (flowSet=20, max=10, maxFreq=90) → 90（钳上限=maxFreq）",
          f(20, 10, 90) == 90, "%s" % (f(20, 10, 90),))
    check("J5 (flowSet=0.001, max=10, maxFreq=180) → 1（钳下限）",
          f(0.001, 10, 180) == 1, "%s" % (f(0.001, 10, 180),))
    check("J5b (flowSet=6, max=10, maxFreq=180) → 108（6 L/h=60%）",
          f(6, 10, 180) == 108, "%s" % (f(6, 10, 180),))
    check("J6 (flowSet=10, max=0, maxFreq=90) → 1（除零防御不崩）",
          f(10, 0, 90) == 1, "%s" % (f(10, 0, 90),))


def section_i_rtu_latency_backoff():
    """主站层观测/退避纯逻辑（2026-12-14，modbus.LatencyWindow/SlowBackoff）。

    [背景] 执行器（阀/泵）收到写命令后固件动作，每帧响应 17ms→600ms+，
    共享总线被拖垮（变频器一拍 50ms→3.1s）。观测=每站 30s 一行
    [rtu-latency]；退避=「慢成功」的站下一笔事务前额外等 1.5s，恢复快态
    自动退出；**失败不退避**（失败已占线 2×timeout，再加 gap 只拖慢
    离线判定）。
    """
    print("I. 主站 rtu-latency 观测 + 慢态退避（纯逻辑）")
    w = modbus.LatencyWindow()
    r1 = [w.note(7, v, 1.0) for v in (35, 40, 412, 36, 38)]
    check("I1 窗口未到期返回 None（不打印）", all(r is None for r in r1))
    r2 = w.note(7, 37, 31.0)
    check("I2 窗口到期汇总：n/P50/P95/max/≥380 计数正确",
          r2 == (6, 38, 412, 412, 1), "%s" % (r2,))
    check("I3 打印后窗口清空，下一窗独立累计",
          w.note(7, 40, 32.0) is None
          and w.note(7, 41, 61.0) == (2, 41, 41, 41, 0),
          "%s" % (w._samples.get(7),))
    b = modbus.SlowBackoff()
    b.note_ok(8, 600)
    check("I4 单笔慢成功不触发退避（偶发不折腾总线）",
          b.extra_gap_ms(8) == 0)
    b.note_ok(8, 620)
    check("I5 连续 2 笔慢成功进入退避（下一笔前额外等）",
          b.extra_gap_ms(8) == modbus.SlowBackoff.EXTRA_GAP_MS)
    b.note_ok(8, 40)
    check("I6 退避中一笔快成功不退出（需连续快）",
          b.extra_gap_ms(8) == modbus.SlowBackoff.EXTRA_GAP_MS)
    for _ in range(modbus.SlowBackoff.FAST_OK_STREAK):
        b.note_ok(8, 35)
    check("I7 连续快成功自动退出退避（慢态自动恢复）",
          b.extra_gap_ms(8) == 0)
    b.note_ok(8, 650)
    b.note_ok(8, 655)
    b.note_fail(8)
    check("I8 超时/失败清退避（失败不退避，不拖慢离线判定）",
          b.extra_gap_ms(8) == 0)


def main():
    print("=" * 70)
    print("  加药系统（K24 流量计 + RS485 比例调节阀）回归")
    print("=" * 70)
    section_a_config()
    section_b_devices()
    section_d_virtual()
    section_e_disabled_start_remote_enable()
    section_c_e2e()
    section_f_valve_fault()
    section_g_flow_control()
    section_h_pump_raw_range()
    section_i_rtu_latency_backoff()
    section_j_pump_max_freq()
    print("\n汇总：PASS %d / FAIL %d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
