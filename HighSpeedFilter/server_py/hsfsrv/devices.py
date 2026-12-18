# -*- coding: utf-8 -*-
"""现场设备驱动：变频器 / 温湿度 / 模拟量 / 数字量（16DI+16DO）。

每个类只做三件事：**在总线上取数 → 解成工程值 → 给健康判定提供依据**。
协议编码（BSON/键名）在 app.py，总线收发在 modbus.py，本层不碰。

寄存器口径全部来自实测文档（docs/ 下三份探测报告 + 项目记忆），每条易错
的地方都在注释里写明依据，改之前先看依据。
"""

import asyncio
import inspect
import functools
import struct
import time

from . import modbus
from . import proto


# ============================================================================
#                   master 关闭：同步 / 异步两种签名的统一口
# ============================================================================

async def close_master(master):
    """关闭 master 并让调用方可以**无脑 await**。

    [为什么需要它] 两种 master 的 close 签名不同：
      · `TcpMaster.close()` 是 **async**（要关 asyncio 的 reader/writer）；
      · `RtuMaster.close()` 是 **同步**（只关 pyserial 句柄，没有事件循环
        资源要等）。
    早先各设备的 `close()` 一律写 `await self._master.close()`：TCP 下正常，
    一换串口就在自检里炸
        TypeError: object NoneType can't be used in 'await' expression
    而且它通常是 `finally` 里第一句，**后面的设备根本没跑**——表现成
    "自检只打了一台就崩"。本机 sim 走 TCP 永远碰不到，只有真机串口才暴露。

    :param master: master 实例；None 直接返回（幂等）。
    """
    if master is None:
        return
    fn = getattr(master, "close", None)
    if fn is None:
        return
    result = fn()
    if inspect.isawaitable(result):
        await result


# ============================================================================
#                     "请求即最新"：现读设备 + 节流
# ============================================================================

#: 快照请求触发现读的最小间隔（毫秒）。
#:
#: [为什么需要节流] 客户端点"请求快照"、或页面刚打开时都会发快照请求。
#: 若每个请求都立刻打一帧 Modbus，多个客户端同时点就会把总线打爆
#: （数字量模块 30ms/帧、串口 400ms 超时窗口，并发后果更糟）。
#: 100ms 内已读过就直接复用 —— 对"实时"没有可感知影响（人眼阈值 ~200ms），
#: 但能挡掉连续点击与多客户端叠加。
FRESH_READ_MIN_INTERVAL_MS = 100


@functools.lru_cache(maxsize=None)
def _poll_takes_priority(cls):
    """设备类 poll 是否支持 priority 形参（2026-12-09 阀族先行）。"""
    import inspect
    try:
        return any(param.name == "priority"
                   for param in list(inspect.signature(
                       cls.poll).parameters.values())[1:])
    except (TypeError, ValueError):
        return False


async def read_fresh(device, now_ms, min_interval_ms=FRESH_READ_MIN_INTERVAL_MS):
    """让设备**现读一次**总线，但同一拍内不重复读。

    与后台轮询的关系：后台 `_poll_loop` 按自己的节拍刷缓存；本函数是
    "客户端明确要最新值"时额外补一帧，**不改轮询节拍**。

    :returns: (ok: bool, err: str) —— ok=True 表示数据是刚刚读的或足够新。
    """
    last = getattr(device, "last_ok_ms", 0)
    if last and (now_ms - last) < min_interval_ms:
        return True, ""                 # 刚刚读过，复用
    # [priority 2026-12-09] 客户端明确要最新值 ⇒ 排在后台轮询前面
    # （控制后现读不插队的话还是要等一整圈，实测占控制往返的大头）。
    # 按签名判断：阀族 poll 支持 priority 形参；其他设备照旧。
    try:
        if _poll_takes_priority(type(device)):
            await device.poll(now_ms, priority=True)
        else:
            await device.poll(now_ms)
        return True, ""
    except Exception as exc:                            # noqa: BLE001
        # 现读失败**不回退缓存**：调用方据此回 ok=false，让用户知道
        # "这一拍读不到"，而不是拿旧数据冒充实时。
        return False, str(exc)


# ============================================================================
#                          变频器：M512/M513 系列
# ============================================================================

class VfdM512(object):
    """M512/M513 变频器（Modbus-RTU 从站）。

    [为什么读 5 段而不是一次连读] 本机地址天然分散且**跨组不能一帧读**：
    0x1000（通讯设定值）与 0x1001~0x1020（运行参数）地址相邻但分属手册的
    两条条目，一帧同时读会被静默返回全 0。故按组切段，每段一帧。

    [0x1000 起连读的坑] 实测「从 0x1001 起连读会被静默返回全 0」，
    必须把 0x1000 一并纳入读窗（count+1）才能取到有效值。

    [单位标定 —— 逐点实机标定，勿按手册推]
        0x1001 运行频率 = 0.01Hz（÷100）  ← 与 U0.00（÷10）**不是同一口径**
        0x1002 母线电压 = 0.1V  (÷10)
        0x1003 输出电压 = 1V    (÷1)
        0x1004 输出电流 = 0.01A (÷100)
        0x1005 输出功率 = 0.1kW (÷10)
        0x1006 输出转矩 = 0.1%  (÷10)
        0x1000 频率给定 = ±10000 = ±100.00%（相对最大频率 P0.10 的百分比，
                int16 补码 —— 无符号化会把反转的负给定钳成 0，静默失效）
    """

    #: 读组（起始地址, 寄存器数）——按手册条目边界切分。
    #: [砍组 2026-12-10 用户拍板「界面没用到的可以砍掉」] 原为 5 组 7 帧：
    #: M512 从站每帧应答时延实测 ~300-550ms（从站 MCU 处理慢，与 115200
    #: 波特率无关），7 帧 = 一拍 2.2~4s ⇒ 成功刷新间隔 2.6~4.4s，把旧阈值
    #: 5000ms 顶穿 ⇒ 界面周期性「数据过期」。field_value 的位号映射只消费
    #: 0x1000~0x1006（给定/频率/母线/电压/电流/功率/转矩，见下方位表）+
    #: 0x3000 状态 + 0x8000 故障；AI1~AI3 / PID / 线速度·上电·运行时间 /
    #: 主辅频率四组**零消费**（VFD_TELEMETRY_FIELDS 无对应位号）⇒ 全砍。
    #: 7 帧 → 3 帧，一拍 ~0.95s。0x1007/0x1008（DI/DO 位）与 0x1000 组
    #: 同帧顺手带回，不额外花帧。将来要用 AI/PID 再按需加回。
    READ_GROUPS = (
        (0x1000, 9),      # 1000~1008 给定/频率/母线/电压/电流/功率/转矩/DI/DO
    )

    ADDR_STATUS = 0x3000      # 运行状态：1正转 2反转 3停机（**数量必须=1**）
    ADDR_FAULT = 0x8000       # 故障码（**数量必须=1**）
    ADDR_CMD_WORD = 0x2000    # 控制命令字
    ADDR_FREQ_SET = 0x1000    # 通讯设定值（百分比，int16 补码）
    #: P0.17 加速时间（0.1s 定点，满量程 0↔最大频率）。2026-11-25 自动模式
    #: 的「搅拌加速度」经它下发（真机与虚拟模型同一寄存器）。
    ADDR_ACCEL_TIME = 0xF011

    #: 命令字取值（XVfdM512_Cmd*）
    CMD_RUN_FORWARD = 1
    CMD_RUN_REVERSE = 2
    CMD_JOG_FORWARD = 3
    CMD_JOG_REVERSE = 4
    CMD_FREE_STOP = 5
    CMD_DECEL_STOP = 6
    CMD_FAULT_RESET = 7

    #: 最大频率兜底（P0.10 未读到时）。0x1000 的百分比基准。
    DEFAULT_MAX_FREQ_HZ = 50.0
    #: 额定转速（rpm）：铭牌口径。50Hz 下实测约 1440 rpm（4 极电机带滑差）。
    #: [为什么用"额定点"换算而不是极对数公式] 极对数公式算出的是同步转速
    #: （4 极 = 1500 rpm），而异步电机额定点有滑差，实测 1440。
    #: 用额定点做线性比例 (f/f_rated × n_rated) 与实际更贴近，
    #: 且现场只需抄铭牌两个数，不用知道极数。
    DEFAULT_RATED_RPM = 1440.0
    DEFAULT_RATED_HZ = 50.0

    #: 连续采集失败多少次才判"从站失联"。
    #:
    #: [取值依据] 采集周期 100ms（变频器）；取 5 次 ⇒ 约 0.5s 才认掉线。
    #: 慢从站偶发一次超时（实测应答 0.4~0.8s vs 超时 400ms）绝不该让设备
    #: 在健康表里闪成"离线"，但真掉线半秒内仍能判出来。
    FAILS_TO_OFFLINE = 5

    def __init__(self, master_factory, unit_id, log=None, name="搅拌泵"):
        """master_factory: 无参可调用对象，返回可用的 master（懒建）。"""
        self._master_factory = master_factory
        self._master = None
        self.unit_id = unit_id
        self._log = log or (lambda msg: None)
        #: 日志/健康条目里的设备名（现场口径「搅拌泵」= 这台变频器）。
        #: 与 app 层轮询标签同源，避免「日志说变频器、界面说搅拌泵」。
        self.name = name
        #: 组级失败计数（限频打印用）：_group_fail_events 计**拍数**，
        #: _group_fail_count 计**组次**。
        self._group_fail_events = 0
        self._group_fail_count = 0
        # 状态快照（每拍重算）
        self.raw = {}
        self.valid_mask = 0
        self.run_state = proto.RUN_UNKNOWN
        self.faulted = False
        self.fault_code = 0
        self.online = False
        self.last_ok_ms = 0
        self.last_error = ""
        self.max_freq_hz = self.DEFAULT_MAX_FREQ_HZ
        #: 连续采集失败次数。
        #:
        #: [为什么不能"失败一次就判离线" —— 2026-11-06 板端实锅]
        #: 现场从那台变频器上偶发读到"无应答（0 字节）"（400~800ms 的慢
        #: 从站，超时 400ms 本身就偏紧），而初版一失败就 `online=False`：
        #:   · 健康表在「正常」与「从站失联」之间来回跳（用户看到"停了/
        #:     又好了"）；
        #:   · `encode_vfd` 头一句是 `if not dev.online: return None` ⇒
        #:     **整帧遥测不推送**，客户端 updated_ms 不刷新，几拍下来卡片
        #:     就变 `--`（"串口有数据，但界面不显示"）。
        #: 正确口径：偶发一次超时只是"这拍没取到"，保留上一拍数据继续推送
        #: （客户端另有 staleMs 会把真正过期的数据降级显示）。
        #: 连续失败达到 FAILS_TO_OFFLINE 次才判离线。
        self._fail_streak = 0
        #: [设备级命令锁 2026-11-16 审计] apply_control 的串行化锁（懒建，
        #: 见 apply_control 的说明——START 两笔总线写不许被停止/急停插队）。
        self._cmd_lock = None
        #: 上一拍的输出频率（Hz），用于判断"频率在上升还是下降"。
        #: 见 _derive_phase：真机停机时 0x1000 残留旧给定，只能靠走势判减速。
        self._last_out_hz = None
        #: 是否已发过停止命令、但输出还没降到 0（"正在停机"窗口）。
        #: [为什么需要] 真机停机时 0x1000 残留旧给定、首拍还没历史可比的
        #: 情况下，光靠"频率在下降"会漏判一拍（实测首拍判成"加速中"）。
        #: 有这个标记就能从发出停止命令那一刻起直接判减速。
        self._stop_requested = False
        #: [停止灯离线兜底 2026-12-08] 发停止命令的单调时钟起点（ms）；
        #: 0 = 无在途停机。见 _stopping_intent 的超时兜底。
        self._stop_req_ms = 0.0
        #: 最近一次 START/JOG 下发的方向（None=无在途方向命令）。
        #: [换向减速判据用] 状态字过零才翻向，这段"命令方向 ≠ 状态字方向"
        #: 的窗口就是换向减速——差值判据会把它误判成"加速中"（设定频率
        #: 镜像仍是给定值），见 _derive_phase。
        self._cmd_reverse = None
        #: 额定点（铭牌）：用于 Hz ↔ rpm 线性换算。
        self.rated_rpm = self.DEFAULT_RATED_RPM
        self.rated_hz = self.DEFAULT_RATED_HZ

    # ---- 转速换算（Hz ↔ rpm）----
    def rpm_of(self, hz):
        """频率(Hz) → 转速(rpm)。按额定点线性比例。

        [口径] rpm = hz / rated_hz × rated_rpm
        50Hz → 1440rpm（现场实测口径）。这是**估算**：变频器本身没有转速
        寄存器，滑差随负载变化，故界面上标明是换算值。
        """
        if hz is None or self.rated_hz <= 0:
            return None
        return float(hz) / self.rated_hz * self.rated_rpm

    def hz_of(self, rpm):
        """转速(rpm) → 频率(Hz)（上式的反解）。"""
        if rpm is None or self.rated_rpm <= 0:
            return None
        return float(rpm) / self.rated_rpm * self.rated_hz

    # ---- 总线 ----
    def _master_get(self):
        if self._master is None:
            self._master = self._master_factory()
        return self._master

    async def close(self):
        await close_master(self._master)
        self._master = None

    # ---- 取数 ----
    async def poll(self, now_ms):
        # [拍耗时诊断 2026-12-10] 「数据过期」每 ~7s 一轮而组失败为 0：
        # 分辨「拍内被拖慢」还是「拍间被饿」——拍耗时=本拍 7 帧总时长，
        # 距上拍=两次 poll 起点间隔（含 400ms 周期与调度延迟）。限频
        # 每 10 拍打 1 条，量完可留（无害）。
        _beat_t0 = time.monotonic()
        _prev_start = getattr(self, "_beat_last_start", 0.0)
        self._beat_last_start = _beat_t0
        """读一拍全部遥测 + 状态 + 故障码。

        任何一段失败都**不**清空已有数据：设备偶发丢帧时保留上一拍值，
        由陈旧判定（staleMs）负责让上层降级显示 —— 比每丢一帧就清零
        更贴近现场观感（否则数值会闪）。

        [组级容错 —— 2026-11-18 板端实锅]
        单个读组失败**不放弃整拍**：失败的组保留上一拍的值，其余组照常刷新；
        只有**全部**组都失败，这一拍才算失败（才进离线判定、才冒泡成
        「采集失败/恢复通讯」告警）。

        [为什么这么改] Modbus 异常应答是**组级事实**（与 C 端 XModbusHub
        口径一致：异常帧计失败、不牵连整站，见 AGENTS.md 三条契约②）。
        板端 485 链路偶发位错时，M512 会对**被破坏的请求**回一帧 8 字节
        错误帧（错误码 3「数据错」）—— 实测：故意把请求的 CRC 打坏，设备
        回 `02 03 80 01 00 03 7d f8`，与现场告警日志里的字节**逐字节相同**；
        而同一笔请求单独重发一律正常（设备对真非法请求只回 0x04/0x05，
        从不回 0x03）。老口径下这会打断整拍采集 ⇒ 遥测停更、客户端卡片
        变 --、日志页刷「搅拌泵 采集失败」告警（现场 6 分钟 16 条）。
        """
        master = self._master_get()
        # [虚拟模型墙钟推进] 虚拟 master 的变频器模型需要稳定节拍（ACC/DEC
        # 的"秒"要真秒）：本轮 poll 随后会发 N 次总线事务，挂事务上的推进
        # 会快 N 倍。真实 master 没有 advance_ms（鸭子类型，getattr 跳过）。
        advance_ms = getattr(master, "advance_ms", None)
        if advance_ms is not None:
            advance_ms(now_ms)

        # (地址, 数量, 种类)：kind=None 是遥测组；status/fault 是单点字。
        reads = [(addr, count, None) for addr, count in self.READ_GROUPS]
        reads.append((self.ADDR_STATUS, 1, "status"))
        reads.append((self.ADDR_FAULT, 1, "fault"))

        failed = []          # [(地址, 数量, 原因)]
        ok_count = 0
        for addr, count, _kind in reads:
            try:
                # [必须逐次传 unit] 变频器与温湿度共享同一个 RtuMaster，
                # 谁是目标从站由这里指定（master 不知道当前在跟谁说话）。
                vals = await master.read(3, addr, count, unit=self.unit_id)
            except modbus.ModbusError as exc:
                # 单组失败：记下来，**继续读下一组**（组级容错）。
                failed.append((addr, count, str(exc)))
                continue
            if _kind is None:
                for i, val in enumerate(vals):
                    self.raw[addr + i] = val
            else:
                self.raw[addr] = vals[0]
            ok_count += 1

        if ok_count == 0:
            # 整拍全败：照旧按失败处理（离线判定 + 抛给上层告警）。
            # [告警文案要自描述] 把**每个读组**的地址与原因都带上 —— 现场
            # 只看得到"Modbus 异常应答 fc=0x03 code=3"时，根本不知道是哪几
            # 组坏了、是超时还是异常帧（板端排查这一条花了一整天）。
            detail = "；".join("0x%04X×%d %s" % (addr, count, err)
                               for addr, count, err in failed)
            err = ("全部 %d 个读组失败：%s" % (len(failed), detail)
                   if failed else "无应答")
            self._fail_streak += 1
            self.last_error = err
            # [偶发失败不判离线] 见 __init__ 里 _fail_streak 的说明：
            # 单次超时只是"这拍没取到"，保留 online 与上一拍数据继续推送，
            # 由客户端 staleMs 决定什么时候真的降级。连续失败够多才认掉线。
            if self._fail_streak >= self.FAILS_TO_OFFLINE:
                self.online = False
            raise modbus.ModbusError(err)

        if failed:
            # 部分失败：失败组保留上一拍的值（不清空），其余组照常刷新。
            self._note_group_failures(failed)
            self.last_error = failed[0][2]

        self._fail_streak = 0
        self.online = True
        # [last_ok_ms 必须写"数据到手时刻" 2026-12-09 实锅] 原来写传入的
        # now_ms（_poll_loop 的**拍首**时刻）：本拍 7 个读组串行读，慢从站
        # 单拍 3~5s，拍首时刻比"数据真正到手"早了整拍 ⇒ health() 的
        # `now - last_ok_ms` 在阈值附近反复跨越 ⇒ 界面「数据过期↔正常」
        # 每 1~3s 抖（板端现场 + 本机慢从站实验均复现）。写当前时刻才真实
        # 反映数据年龄。
        self.last_ok_ms = int(time.monotonic() * 1000)
        if self.ADDR_STATUS in self.raw:
            self._decode_state(self.raw[self.ADDR_STATUS])
        if self.ADDR_FAULT in self.raw:
            self._decode_fault(self.raw[self.ADDR_FAULT])
        # [阶段推导覆盖状态字] 状态字只有 3 值，加速/减速/停机中要靠频率差
        # 反推（见 _derive_phase）。放在 _decode_fault 之后：故障优先级最高，
        # 两者都读过之后才算得准。
        self.run_state = self._derive_phase()
        # [更新基准必须在本拍推导之后] 否则 decreasing 永远为 False
        self._last_out_hz = self.output_freq_hz()
        self._mark_telemetry_valid()
        self.last_ok_ms = int(time.monotonic() * 1000)
        self._beat_n = getattr(self, "_beat_n", 0) + 1
        if self._beat_n % 10 == 1:
            _done = time.monotonic()
            _gap = ((_beat_t0 - _prev_start) * 1000.0
                    if _prev_start > 0 else -1.0)
            print("[vfd-beat] 拍耗时 %.0fms 距上拍 %.0fms 拍号 %d"
                  % ((_done - _beat_t0) * 1000.0, _gap, self._beat_n),
                  flush=True)

    def _note_group_failures(self, failed):
        """组级失败：限频打一行（含地址与异常码），**不冒泡成告警**。

        [为什么不冒泡] 「采集失败/恢复通讯」是**告警**级语义（进客户端
        日志页按「报警」筛），含义是「设备失联」；单组被链路位错打掉
        不等于设备失联（同一拍其余组照常刷新，遥测继续更新）。
        设备真失联时**全部**组都失败 ⇒ 走 poll() 的整拍失败分支 ⇒
        照旧冒泡告警（fail-closed 不变）。

        [为什么限频] 链路偶发位错时可能每秒都坏一组；不限频会把服务端
        日志刷爆（板端 journald 就是这么被灌满的）。首条 + 每 60 条打一行。
        """
        self._group_fail_count += len(failed)
        self._group_fail_events += 1
        if (self._group_fail_events != 1
                and self._group_fail_events % 60 != 0):
            return
        detail = "；".join("0x%04X×%d %s" % (addr, count, err)
                           for addr, count, err in failed)
        self._log("%s：%d 个读组失败（累计 %d 组次）：%s"
                  % (self.name, len(failed), self._group_fail_count, detail))

    def _mark_telemetry_valid(self):
        """把实际读到的遥测位全部置有效。

        [为什么必须显式置位] 有效掩码（vm）是客户端判断「这个键能不能用」的
        唯一依据：未置位的键**不会被写进 BSON**，客户端据掩码显示 "--"。
        状态字解码只置了 0~3/5 位，遥测段（频率/电压/电流…）必须在读到值
        之后补置，否则页面永远显示 "--"。
        """
        for bit, _key, _kind in proto.VFD_TELEMETRY_FIELDS:
            if self.has_field(bit):
                self.valid_mask |= 1 << bit
            else:
                self.valid_mask &= ~(1 << bit)

    def has_field(self, bit):
        """该位对应的寄存器/派生量是否已采到（**不看 valid_mask**，避免自证）。"""
        if bit == 0:
            return self.ADDR_STATUS in self.raw
        if bit in (2, 3, 5):
            return self.ADDR_STATUS in self.raw
        if bit == 8:
            return True               # M512 不单独报点动状态，恒可给出 false
        if bit == 7:
            return True               # 通讯在即可给出远程可控
        if bit == 10:
            return self.ADDR_FREQ_SET in self.raw
        if bit == 11:
            return 0x1001 in self.raw
        if bit == 14:
            return 0x1003 in self.raw
        if bit == 15:
            return 0x1004 in self.raw
        if bit == 16:
            return 0x1002 in self.raw
        if bit == 18:
            return 0x1005 in self.raw
        if bit == 20:
            return 0x1006 in self.raw
        if bit == 21:
            # 转速：由输出频率按额定点换算（变频器无转速寄存器）。
            # 只要读到输出频率就等价值可用 —— 转速是**派生量**，不是原始量。
            return 0x1001 in self.raw
        if bit == 39:
            return self.ADDR_FAULT in self.raw
        return False

    def _decode_state(self, word):
        """运行状态字解码（已含「故障优先」：有故障时状态显示故障）。

        [M512 状态字只有 3 个值] 0x3000 的硬件口径就是「1=正转 / 2=反转 /
        3=停机」，**没有**加速中/减速中这些细分（见 docs/03-设备与寄存器
        口径.md）。所以这里只判"转不转、往哪转"；**运行阶段**（加速/减速/
        恒速/停机中）由 `_derive_phase()` 按频率差推导 —— 那是唯一能知道
        "正在加速"的办法。
        """
        self.valid_mask |= 1 << 0            # RunState
        self.valid_mask |= 1 << 1            # RawStateWord
        self.valid_mask |= 1 << 2            # Running
        self.valid_mask |= 1 << 3            # Faulted
        self.valid_mask |= 1 << 5            # Reverse
        if word == 1:
            self.run_state = proto.RUN_RUNNING_FORWARD
            self.raw["_running"] = True
            self.raw["_reverse"] = False
        elif word == 2:
            self.run_state = proto.RUN_RUNNING_REVERSE
            self.raw["_running"] = True
            self.raw["_reverse"] = True
        elif word == 3:
            self.run_state = proto.RUN_STOPPED
            self.raw["_running"] = False
            self.raw["_reverse"] = False
        else:
            self.run_state = proto.RUN_UNKNOWN
            self.raw["_running"] = False
            self.raw["_reverse"] = False
        if self.faulted:
            self.run_state = proto.RUN_FAULT

    #: 频率差判定死区（Hz）。小于它就认为"到位了"（恒速 / 已停）。
    #:
    #: [为什么需要死区] 输出频率是 0.01Hz 分辨率、给定是百分比换算，两者
    #: 永远差一点点（50Hz 给定下实测差 0.01~0.05Hz）。不留死区会把"恒速
    #: 运行"误判成"一直在加速/减速"，界面状态字永远在闪。
    PHASE_DEADBAND_HZ = 0.15
    #: [停止灯离线兜底 2026-12-08] 停机窗口标记 _stop_requested 的超时
    #: （毫秒）。变频器离线时 poll() 不跑、标记无唯一清除路径
    #: （_derive_phase 不清）⇒ is_stopping() 永真 ⇒ 停止灯永久闪。
    #: 真机减速最多几秒，10s 足够；超时即认为停机过程已结束。
    STOP_PENDING_TIMEOUT_MS = 10000

    def _derive_phase(self):
        """按「输出频率 vs 设定频率」推导运行阶段（加速/减速/恒速/停机中）。

        :returns: proto.RUN_* 之一

        [为什么不由状态字给] 见 `_decode_state`：M512 状态字没有这些细分。
        变频器自己能分辨，但不通过 0x3000 报告 —— 只能靠频率差反推。

        判定表（输出 = 实际频率，设定 = 目标频率）：

            故障                      → RUN_FAULT
            运行中，设定 > 输出+死区   → RUN_ACCELERATING（正在加速）
            运行中，设定 < 输出-死区   → RUN_DECELERATING（正在减速）
            **未运行，输出 > 死区**    → RUN_DECELERATING（正在停机）★
            未运行，输出 ≈ 0           → RUN_STOPPED
            运行中，已到位             → RUN_RUNNING_FORWARD / REVERSE
        """
        if self.faulted:
            return proto.RUN_FAULT
        out_hz = self.output_freq_hz()
        target_hz = self.set_freq_hz()
        running = bool(self.raw.get("_running", False))

        # [★ 正在停机] 停机后输出频率不会瞬间归零（真机斜坡下降，现场要
        # 好几秒）。这段时间状态字可能还报"运行"、但输出在往下掉 —— 正是
        # 用户要看的"正在停机"。
        #
        # [主判据是"已发停止命令"] 真机实测（2026-11-06 板端）：点停止后
        # 变频器的 0x1000（设定频率）**仍保留旧给定**（48.6Hz），于是
        # target > out，按差值会判成"加速中" —— 实测停机全程显示"加速中"，
        # 完全反了。故停机必须靠 `_stop_requested` 标记判，不能靠差值。

        # [已发停止命令 + 输出还没到 0 ⇒ 正在停机] 最可靠，并补上"首拍还
        # 没有历史值可比"的空档。
        if (self._stop_requested and out_hz is not None
                and out_hz > self.PHASE_DEADBAND_HZ):
            return proto.RUN_DECELERATING
        if self._stop_requested and (out_hz is None
                                     or out_hz <= self.PHASE_DEADBAND_HZ):
            self._stop_requested = False      # 停到位，退出停机窗口
            self._stop_req_ms = 0.0

        # [运行中换向减速] 命令方向 ≠ 状态字方向（状态字过零才翻）：输出
        # 在按减速时间降向 0，但设定频率镜像仍是给定——上面的差值判据会
        # 把这段误判成"加速中"（2026-11-06 换向口径实测）。命令方向与状态
        # 字方向不一致 = 换向减速中；过零翻向后两者一致，交回差值判据。
        if (running and self._cmd_reverse is not None
                and self._cmd_reverse != bool(self.raw.get("_reverse", False))):
            return proto.RUN_DECELERATING

        if not running:
            if out_hz is not None and out_hz > self.PHASE_DEADBAND_HZ:
                return proto.RUN_DECELERATING
            return proto.RUN_STOPPED

        if out_hz is None or target_hz is None:
            return self.run_state          # 遥测不全：退回状态字结论
        # [差值判据] 停机窗口已由上面的 `_stop_requested` 精确覆盖，故这里
        # 可以放心用差值 —— 它表达的是"目标 vs 实际"的稳定关系。
        #
        # [为什么不用"频率趋势"做主判据] 试过：手动/外部把输出改小时会被
        # 判成"减速"，哪怕目标是**升高**的（实测重启时 out 从 25 掉到 10、
        # 目标 25 ⇒ 误判减速）。趋势只适合区分"降给定"与"停机"，而停机
        # 已有专用标记，趋势反而引入误判。
        delta = target_hz - out_hz
        if delta > self.PHASE_DEADBAND_HZ:
            return proto.RUN_ACCELERATING
        if delta < -self.PHASE_DEADBAND_HZ:
            return proto.RUN_DECELERATING
        return (proto.RUN_RUNNING_REVERSE if self.raw.get("_reverse")
                else proto.RUN_RUNNING_FORWARD)

    def _decode_fault(self, code):
        self.fault_code = code
        self.faulted = code != 0
        self.valid_mask |= 1 << 39           # FaultCode
        if self.faulted:
            self.run_state = proto.RUN_FAULT

    # ---- 工程值（供 BSON 编码） ----
    def _scaled(self, addr, div):
        raw = self.raw.get(addr)
        return None if raw is None else raw / float(div)

    def _signed16(self, addr):
        """0x1000 是 int16 补码：无符号读出来会把 -500 当成 65036。"""
        raw = self.raw.get(addr)
        if raw is None:
            return None
        return struct.unpack("<h", struct.pack("<H", raw & 0xFFFF))[0]

    def output_freq_hz(self):
        return self._scaled(0x1001, 100.0)

    def is_running(self):
        """设备当前是否在运行（**以遥测为准，不看命令回显**）。

        [为什么用遥测而不是"上次发过启动命令"] 命令可能没送达、可能被
        变频器拒绝、可能现场按了面板停止。用状态字（0x3000）解出的
        `run_state` 才是唯一事实。
        状态未读到时按"未运行"处理 —— 宁可拒绝一次调速，也不能在不确定
        的状态下改运行参数。

        [注意 run_state 已被 _derive_phase 改写] 它现在可能返回
        ACCELERATING/DECELERATING：
          · ACCELERATING 一定是运行中；
          · DECELERATING 要分两种——**运行中降给定**（还算运行）与
            **停机斜坡**（不算运行）。用 `_stopping_intent()` 区分，
            否则停机过程中还能在线调速，语义混乱。
        """
        if self.run_state == proto.RUN_DECELERATING:
            return not self._stopping_intent()
        return self.run_state in (proto.RUN_RUNNING_FORWARD,
                                  proto.RUN_RUNNING_REVERSE,
                                  proto.RUN_ACCELERATING,
                                  proto.RUN_CONSTANT_SPEED)

    def set_freq_hz(self):
        """设定频率：0x1000 的百分比 × 最大频率。

        [为什么要乘基准] 0x1000 是相对 P0.10 的百分比，不是绝对 Hz。
        基准未读到时按 50Hz 兜底（与 C 侧 XVfdDevice 的相对口径一致）。
        """
        pct = self._signed16(self.ADDR_FREQ_SET)
        if pct is None:
            return None
        return pct / 10000.0 * self.max_freq_hz

    def freq_percent(self):
        return self._signed16(self.ADDR_FREQ_SET)

    def is_stopping(self):
        """对外：是否**正在停机**（停止命令已下发、输出还没归零）。

        [按钮灯用 2026-11-24] 停止灯在减速期间闪、完全停稳后常亮。
        """
        try:
            return bool(self._stopping_intent())
        except Exception:                               # noqa: BLE001
            return False

    def _stopping_intent(self):
        """设备是否处于「停机过程中」（已发停止命令，或目标≈0 但输出仍>死区）。

        [怎么判] 变频器本身没有"正在停机"的位（M512 状态字只有 1/2/3）。
        两条判据任一成立就算停机过程：
            · 已发过停止命令且输出还没到 0（`_stop_requested`，最可靠）
            · target <= 死区 且 out > 死区
        后者是兜底：现场有人在变频器面板上按了停止（我们没发命令）时，
        目标会被变频器自己改成 0。
        """
        out_hz = self.output_freq_hz()
        # [停止灯离线兜底 2026-12-08] 停机窗口标记加超时：变频器离线时
        # poll() 全失败，_derive_phase() 里唯一的清标记分支永不执行，
        # 标记会永远挂着 ⇒ 停止灯按按钮组相位永久闪。超时后强制作废，
        # 让判据退回频率门（在线且频率仍高才继续算停机）。
        if self._stop_requested and self._stop_req_ms:
            if (time.monotonic() * 1000.0 - self._stop_req_ms
                    > self.STOP_PENDING_TIMEOUT_MS):
                self._stop_requested = False
                self._stop_req_ms = 0.0
        if self._stop_requested:
            return True
        target_hz = self.set_freq_hz()
        if out_hz is None or target_hz is None:
            return False
        return (target_hz <= self.PHASE_DEADBAND_HZ
                and out_hz > self.PHASE_DEADBAND_HZ)

    def field_value(self, bit, kind):
        """按 XVfdCodec 的遥测键表取某一位的值（None = 该字段无效）。"""
        if not (self.valid_mask & (1 << bit)):
            return None
        if bit == 0:
            return self.run_state
        if bit == 2:
            # [正在停机时报 False] 停机过程中状态字可能还是"运行"（虚拟
            # 模型的接口如此），但设备已经收到停止意图、输出在往下走 ——
            # 对外就该是"没在运行"。客户端据此把「减速中」显示成
            # 「正在停机」（见 model.py::run_state_text）。
            # 也保证"停机后不能在线调速"这条语义在斜坡期间一致。
            if (self.run_state == proto.RUN_DECELERATING
                    and self._stopping_intent()):
                return False
            return bool(self.raw.get("_running", False))
        if bit == 3:
            return bool(self.faulted)
        if bit == 5:
            return bool(self.raw.get("_reverse", False))
        if bit == 8:
            return False              # M512 不单独报点动状态，按未点动处理
        if bit == 7:
            return True               # 通讯链路在 ⇒ 视为远程可控（对齐 C 侧口径）
        if bit == 10:
            return self.set_freq_hz()
        if bit == 11:
            return self.output_freq_hz()
        if bit == 14:
            return self._scaled(0x1003, 1.0)
        if bit == 15:
            return self._scaled(0x1004, 100.0)
        if bit == 16:
            return self._scaled(0x1002, 10.0)
        if bit == 18:
            return self._scaled(0x1005, 10.0)
        if bit == 20:
            return self._scaled(0x1006, 10.0)
        if bit == 21:
            # 转速：由输出频率按额定点换算（50Hz ↔ 1440rpm）。
            # 变频器不提供转速寄存器，滑差随负载变化 —— 这是**估算值**，
            # 界面上要标明，不能当成实测转速。
            hz = self.output_freq_hz()
            return None if hz is None else self.rpm_of(hz)
        if bit == 39:
            return self.fault_code
        return None

    # ---- 控制 ----
    async def set_frequency(self, hz):
        """写频率给定：Hz → 相对最大频率的百分比 → int16 补码。

        超出 ±100% 的值**钳位**而不是拒绝：现场上位机偶尔会给超范围值，
        钳位后至少按满速跑，比整条命令失败更符合预期。
        """
        pct = int(round(hz / self.max_freq_hz * 10000.0))
        pct = max(-10000, min(10000, pct))
        master = self._master_get()
        # [priority] 控制帧插队（2026-12-09）：不等后台轮询一整圈。
        await master.write_single(6, self.ADDR_FREQ_SET, pct & 0xFFFF,
                                  unit=self.unit_id, priority=True)
        return True

    async def send_command(self, code):
        master = self._master_get()
        # [priority] 控制帧插队（2026-12-09）：不等后台轮询一整圈。
        await master.write_single(6, self.ADDR_CMD_WORD, code,
                                  unit=self.unit_id, priority=True)
        return True

    async def set_accel_time_s(self, seconds):
        """写满量程加速时间（0xF011；0.1s 定点）。返回 (ok, err)。

        [谁用] 自动模式逐模式「搅拌加速度」：控制器把
        `额定转速 / 加速度(rpm/s)` 换算成满量程秒数（0→最大频率）后调本
        方法，再发 START ⇒ 变频器按该斜坡从 0 爬到设定转速。

        [为什么不与 START 合并] 参数写是独立寄存器（P0.17），与给定/命令字
        不在同一帧；先写参数、再 START 才能保证这一趟启动就用新斜坡。
        [失败不抛] 参数写失败（真机参数锁/总线偶发）由调用方决定是否继续；
        这里返回 (False, err) 让上层记日志并按原加速时间启动。
        """
        try:
            raw = int(round(float(seconds) * 10.0))
        except (TypeError, ValueError):
            return False, "加速时间不是数字：%r" % (seconds,)
        if raw <= 0:
            return False, "加速时间必须大于 0（收到 %.3fs）" % float(seconds)
        raw = min(65535, raw)
        try:
            master = self._master_get()
            # [priority] 控制帧插队（2026-12-09）：不等后台轮询一整圈。
            await master.write_single(6, self.ADDR_ACCEL_TIME, raw,
                                      unit=self.unit_id, priority=True)
        except Exception as exc:                        # noqa: BLE001
            return False, str(exc)
        return True, ""

    async def apply_control(self, op, reverse=False, hz=0.0, rpm=0.0,
                            value=0.0, index=0):
        """把控制意图分派到设备（对齐 XVfdCodec_applyControl 的支持子集）。

        [设备级命令锁 2026-11-16 审计] 本方法是**对外唯一的控制入口**，
        内部加一把设备级 asyncio.Lock 串行化：START/JOG 是**两笔总线写**
        （先 0x1000 给定、再 0x2000 命令字），两写之间必然让出事件循环 ⇒
        急停/全停的 OP_STOP 可插在中间、随后 START 的命令字落地 ⇒
        **急停之后电机照跑**（安全违规——插队次序是"给定→停→命令字"）。
        串行化后命令按到达顺序**全整执行**，最终状态 = 最后一条命令
        （最新意图赢），两写不再被拆开。

        [为什么懒建锁] 设备对象可能在事件循环起来之前装配（App.__init__），
        asyncio.Lock 虽然自 3.10 起不再绑 loop，但懒建最稳。
        """
        if self._cmd_lock is None:
            self._cmd_lock = asyncio.Lock()
        async with self._cmd_lock:
            return await self._apply_control_locked(op, reverse, hz, rpm,
                                                    value, index)

    async def _apply_control_locked(self, op, reverse=False, hz=0.0, rpm=0.0,
                                    value=0.0, index=0):
        """apply_control 的本体（调用方必须已持 _cmd_lock）。

        [启动/点动也可以带给定] START / JOG 允许携带 hz / rpm：**先写频率
        给定、再发命令字**。为什么必须这么做（现场实锅，用户反馈）：
          ① 变频器保留上一次的频率给定，只发启动命令就按旧给定跑——
             界面显示 3Hz、实际跑 25Hz，操作员以为界面在骗人；
          ② 上层禁止"停机时下发给定"（见 app 里 `_VFD_SETPOINT_OPS`），
             所以客户端"先单独发一帧给定、再发启动"会被拒，那条路不通。
             把给定绑在启动命令上，既不违反"停机不预置给定"的语义（它
             本来就是启动的一部分），又保证"界面显示什么就按什么转"。

        返回 (ok, err)：ok=False 时 err 为中文原因。
        """
        # 启动/点动捎带的给定：rpm 优先（界面可能选的是转速调速），
        # 否则用 hz；0 表示不指定、沿用变频器当前值。
        given_hz = self._resolve_given_hz(hz, rpm)
        if given_hz is False:
            return False, "转速换算失败（额定点配置非法）"
        # [超量程一律钳位，不拒绝整条命令 2026-11-09 两端口径对齐]
        # 口径以 C 端为准：`XVfdM512.c` 的 m512FreqToRaw() 走
        # XVfdDevice_engineeringToRaw(percent, Div, -10000, 10000) ⇒ 写 0x1000
        # 时按 ±100% **钳位**，超范围的给定仍然按满量程跑。
        # 本端此前在写之前就 return False（"给定 999.0Hz 超出上限"）⇒ 同一个
        # 操作在两端一个"按满速跑"、一个"整条启动命令失败"，现场上位机给
        # 超范围值时行为随服务端实现而变。`test_vfd_ops.py` 的
        # 「设频超量程被钳位（非失败）/ 钳位后 = 最大频率」正是锁这条口径。
        # 说明：本函数只处理 START/JOG **捎带**的给定；独立下发给定
        # （OP_SET_FREQUENCY）走 set_frequency()，那里本来就已钳位。
        if given_hz > self.max_freq_hz:
            given_hz = self.max_freq_hz

        if op == proto.OP_START:
            self._stop_requested = False      # 重新启动，退出停机窗口
            self._stop_req_ms = 0.0            # 同步清停机计时起点
            self._cmd_reverse = bool(reverse)  # 记命令方向（换向减速判据）
            if given_hz > 0:
                await self.set_frequency(given_hz)
            await self.send_command(self.CMD_RUN_REVERSE if reverse
                                    else self.CMD_RUN_FORWARD)
        elif op == proto.OP_STOP:
            self._stop_requested = True
            self._stop_req_ms = time.monotonic() * 1000.0
            self._cmd_reverse = None          # 停止覆盖换向：方向命令作废
            await self.send_command(self.CMD_DECEL_STOP)
        elif op == proto.OP_FREE_STOP:
            # 自由停车是瞬断，没有"停机过程"，不需要置位
            self._cmd_reverse = None
            await self.send_command(self.CMD_FREE_STOP)
        elif op == proto.OP_QUICK_STOP:
            # 本机无独立快停命令字：用减速停机（现场口径，见文档）
            self._stop_requested = True
            self._stop_req_ms = time.monotonic() * 1000.0
            self._cmd_reverse = None
            await self.send_command(self.CMD_DECEL_STOP)
        elif op == proto.OP_RESET_FAULT:
            await self.send_command(self.CMD_FAULT_RESET)
        elif op == proto.OP_JOG:
            # 点动同样先写给定：否则按住点动会按变频器里上一次的给定跑。
            self._cmd_reverse = bool(reverse)
            if given_hz > 0:
                await self.set_frequency(given_hz)
            await self.send_command(self.CMD_JOG_REVERSE if reverse
                                    else self.CMD_JOG_FORWARD)
        elif op == proto.OP_SET_FREQUENCY:
            await self.set_frequency(hz)
        elif op == proto.OP_SET_SPEED:
            if rpm <= 0:
                return False, "转速给定值非法"
            # [转速给定也走频率通道] 变频器本身只接受频率给定（0x1000 是
            # 百分比），故按额定点反解成频率再下发。对现场而言效果一致；
            # 若将来换用支持转速给定的型号，只改这里。
            hz = self.hz_of(rpm)
            if hz is None:
                return False, "转速换算失败（额定点配置非法）"
            # [超量程同样钳位，不拒绝 2026-11-09 两端口径对齐] C 端
            # XVfdM512_SetSpeedRpm → 频率百分比 → engineeringToRaw(±10000)
            # 同样是夹到满量程；本端此前在这里 return False，与上面 START
            # 捎带给定的旧写法一样，会让"同一个超范围请求"在两端一个照跑、
            # 一个整条失败。改钳位后与 set_frequency() 的口径一致。
            if hz > self.max_freq_hz:
                hz = self.max_freq_hz
            await self.set_frequency(hz)
        elif op == proto.OP_SET_PID_TARGET:
            return False, "PID 目标给定未在本实现中启用"
        elif op == proto.OP_SELECT_PRESET_SPEED:
            return False, "多段速选择未在本实现中启用"
        else:
            return False, "不支持的控制动作"
        return True, ""

    def _resolve_given_hz(self, hz, rpm):
        """把启动命令捎带的给定归一到频率（Hz）。

        :returns: 频率（0 = 未指定）；额定点非法且给了 rpm 时返回 False。
        """
        try:
            rpm_value = float(rpm or 0.0)
        except (TypeError, ValueError):
            rpm_value = 0.0
        if rpm_value > 0:
            converted = self.hz_of(rpm_value)
            return converted if converted is not None else False
        try:
            return max(0.0, float(hz or 0.0))
        except (TypeError, ValueError):
            return 0.0

    # ---- 健康 ----
    def health(self, now_ms, stale_ms):
        """健康判定：在线且有数据 → Ok/Stale/Fault。

        [陈旧先于故障 2026-11-16 审计] 故障码是**最后一帧遥测**里读来的，
        数据过期后它就只是"几分钟前的旧账"——health() 原来先判 faulted
        再判陈旧 ⇒ 掉线设备永远报 FAULT，消费方（手动模式"在动"判定、
        故障看门狗）会把陈旧遥测当有效。⇒ 顺序改为：失联 → 陈旧 → 故障
        （陈旧的故障按"无有效遥测"报，与 C 端 m_valid+时间戳的口径一致）。
        """
        if not self.online:
            return proto.HEALTH_OFFLINE, 0, False, "从站失联"
        if now_ms - self.last_ok_ms > stale_ms:
            return proto.HEALTH_STALE, 0, True, "无有效遥测"
        if self.faulted:
            return (proto.HEALTH_FAULT, self.fault_code, True,
                    self.fault_text(self.fault_code) or "变频器故障")
        return proto.HEALTH_OK, 0, True, ""

    #: 故障码 → 中文（附录1 通信故障表主键；只列常见项，未列出的回空串）。
    FAULT_TEXT = {
        0x0002: "加速过电流", 0x0003: "减速过电流", 0x0004: "恒速过电流",
        0x0005: "加速过电压", 0x0006: "减速过电压", 0x0007: "恒速过电压",
        0x0008: "缓冲电阻过载故障", 0x0009: "欠压故障", 0x000A: "变频器过载",
        0x000B: "电机过载", 0x000C: "输入缺相", 0x000D: "输出缺相",
        0x000E: "模块过热", 0x000F: "外部故障", 0x0010: "通讯异常",
        0x0011: "接触器异常", 0x0012: "电流检测故障", 0x0013: "电机调谐故障",
        0x0014: "编码器/PG 卡故障", 0x0015: "参数读写异常",
        0x0016: "变频器硬件故障", 0x0017: "电机对地短路故障",
        0x001A: "运行时间到达", 0x001E: "堵载", 0x001F: "PID 反馈丢失",
    }

    @classmethod
    def fault_text(cls, code):
        return cls.FAULT_TEXT.get(code, "")

    # ---- 参数读写（0x011B 用；第一期 = P1 电机铭牌组）----
    #:
    #: [组表依据] docs/M512_511_512_513寄存器映射表.md §9.2 远端地址区间表：
    #: 0xF100 段长 6 字（0xF100~0xF105），**允许一帧连读**（单帧读上限
    #: 手册标称 12 字、实测 16 字，6 字在内）；参数与遥测分属手册不同条目，
    #: 不与 0x1000 段混帧。
    ADDR_PARAM_P1_BASE = 0xF100   #: P1.00 电机铭牌组起始地址。
    PARAM_P1_COUNT = 6            #: 组表内本段长度（0xF100~0xF105）。
    #: 写后回读重试次数与间隔（秒）。
    #:
    #: [为什么必须重试] docs/M512_511_512_513寄存器映射表.md#m512-guide：
    #: 写参数（尤其落 EEPROM 类）后有**约 0.3~0.5s 的短暂不应答窗口**
    #: （从站重建通讯任务），写后立刻读会超时 ⇒ 回读 ≤3 次、间隔 0.2s；
    #: 3 次都读不回就如实报"回读失败"，不把提交值当成功值。
    PARAM_WRITE_READBACK_TRIES = 3
    PARAM_WRITE_READBACK_GAP_S = 0.2

    async def read_params_snapshot(self):
        """从驱动器读参数组 + 运行状态字 + 故障码（0x011B 读面/写后回读共用）。

        [三帧的构成] 0xF100×6 一帧连读（组表允许）；0x3000 与 0x8000 各一帧
        ——手册规定这两个地址**数量必须 = 1**，连读 ≥2 直接异常帧 err=0x05
        （实测文档 §3）。与 poll() 的取数口径一致，但不写入 self.raw /
        online / last_ok_ms：遥测缓存与离线判定仍以 poll 为唯一事实源，
        参数读写不该顺带"洗白"采集活性。

        :returns: dict {"regs": {addr:int, …}, "runState": int,
                        "faulted": bool, "faultCode": int}
        :raises modbus.ModbusError: 任一帧失败 —— 调用方整体包络
            （"变频器未就绪"），**不给半套假值**。
        """
        master = self._master_get()
        vals = await master.read(3, self.ADDR_PARAM_P1_BASE,
                                 self.PARAM_P1_COUNT, unit=self.unit_id)
        if len(vals) < self.PARAM_P1_COUNT:
            raise modbus.ModbusError(
                "参数组读回不足（%d/%d）"
                % (len(vals), self.PARAM_P1_COUNT))
        regs = {}
        for i, v in enumerate(vals):
            regs[self.ADDR_PARAM_P1_BASE + i] = int(v) & 0xFFFF
        status = await master.read(3, self.ADDR_STATUS, 1, unit=self.unit_id)
        fault = await master.read(3, self.ADDR_FAULT, 1, unit=self.unit_id)
        run_word = int(status[0]) & 0xFFFF
        fault_code = int(fault[0]) & 0xFFFF
        return {"regs": regs, "runState": run_word,
                "faulted": fault_code != 0, "faultCode": fault_code}

    async def write_param(self, addr, raw):
        """写单个参数（FC06）+ 写后回读重试（0x011B 写面的总线段）。

        [RunLocked 预检不在本层做] 运行状态闸放**上层**（app._h_vfd_params）：
        应答本来就要带 runState（0x3000），上层读快照的那一帧顺带把闸判了，
        一帧两用；本层只管"写帧 + 回读"，不重复发状态帧。上层判闸与总线写
        之间的窗口由**回读**兜住——写进去了但回读不一致，applied=False
        如实上报，绝不把提交值当成功值。

        :param addr: 参数地址（0xF1xx，int）。
        :param raw: 原始码（int；超 16 位会被 & 0xFFFF 归一）。
        :returns: (applied: bool, raw_now: int|None, err: str)
            applied=True 表示回读值与写入值一致；False 时 raw_now 是回读到的
            **实际值**（None=3 次都没读回），err 给中文原因——驱动器异常
            （异常应答码）如实进 err（含参数锁定 PP-00 非 0 被拒的情形）。
        :raises modbus.ModbusError: 不抛——写帧失败也折成 (False, None, err)
            返回，让上层能逐项上报而不是整条请求失败。
        """
        master = self._master_get()
        raw = int(raw) & 0xFFFF
        addr = int(addr)
        try:
            await master.write_single(6, addr, raw, unit=self.unit_id)
        except modbus.ModbusException as exc:
            # 异常应答 = 驱动器**明确拒收**（code 2=非法地址 3=非法数据值
            # 4=从站故障；参数锁定 PP-00 非 0 时写参数常回 3/4）。
            # 如实进 err，不吞、不翻译成"成功"。
            return False, None, ("驱动器拒写（Modbus 异常应答 code=%d，"
                                 "值超范围或参数锁定）" % exc.code)
        except modbus.ModbusError as exc:
            return False, None, "写参数失败：%s" % exc
        # ---- 写后回读（≤3 次、间隔 0.2s，跨"0.3~0.5s 不应答窗口"）----
        raw_now = None
        reject = None            # 驱动器**明确拒收**（异常应答）⇒ 如实报
        for attempt in range(self.PARAM_WRITE_READBACK_TRIES):
            if attempt:
                await asyncio.sleep(self.PARAM_WRITE_READBACK_GAP_S)
            try:
                vals = await master.read(3, addr, 1, unit=self.unit_id)
                raw_now = int(vals[0]) & 0xFFFF
                break
            except modbus.ModbusException as exc:
                # [拒收 ≠ 不应答 2026-11-18] 异常应答 = 驱动器**明确拒收**
                # （参数锁定/值超范围）⇒ 原来与「不应答」一起被 `except
                # ModbusError` 吞掉，最后统一报「写后不应答」⇒ 现场会把
                # 「参数被拒」误读成「通讯问题」。⇒ 单独接住并如实带 code
                # 上报（口径与上面写路径同款）。
                # （重试无意义：master 层已按新策略重试过异常帧，到这里
                #  仍异常就是真拒收。）
                reject = ("驱动器拒写（Modbus 异常应答 code=%d，"
                          "值超范围或参数锁定）" % exc.code)
                break
            except modbus.ModbusError:
                continue          # 不应答窗口内：退 0.2s 再试
        if reject is not None:
            return False, None, reject
        if raw_now is None:
            return False, None, ("写后回读失败（驱动器写后不应答，"
                                 "重试 %d 次未读回）"
                                 % self.PARAM_WRITE_READBACK_TRIES)
        if raw_now != raw:
            return False, raw_now, ("写入未生效（驱动器回读 %d ≠ 写入 %d，"
                                    "可能参数锁定或被拒）" % (raw_now, raw))
        return True, raw_now, ""


# ============================================================================
#                        温湿度变送器：ZS-SHT30
# ============================================================================

class TempHum(object):
    """中盛 ZS-SHT30-1T-1H 温湿度变送器（Modbus-RTU 从站）。

    [协议约束 —— 全部实测]
      * 只用 FC04 读输入寄存器 0x0000 × 2（温度、湿度各一）；
      * 块读上限 20，写入不支持 FC10（只 FC06）；
      * **非法请求静默丢弃**：永远等不到 0x80 异常码，只能靠超时判失败；
      * 帧内字节间隔 > 1.5ms 整帧丢弃 ⇒ 必须一次 write 出完整帧。

    [数值口径] 两个 uint16，各 ×0.1。
    负温度：raw >= 10000 时 -(raw - 10000) × 0.1（手册 2.1；
    不实现这条的话 -1℃ 会被解成 999.9℃）。
    """

    READ_ADDR = 0x0000
    READ_COUNT = 2
    NEGATIVE_THRESHOLD = 10000

    #: 连续失败多少次才判失联。采集周期 500ms ⇒ 3 次约 1.5s。
    #: [为什么不能"失败即离线"] 该模块**非法请求静默丢弃**、只能靠超时判
    #: 失败，偶发一次超时是常态。一失败就置 offline 会让健康表在「正常」
    #: 与「从站失联」之间闪跳，同时遥测整帧停推 ⇒ 卡片变 `--`。
    FAILS_TO_OFFLINE = 3

    def __init__(self, master_factory, unit_id, log=None):
        self._master_factory = master_factory
        self._master = None
        self.unit_id = unit_id
        self._log = log or (lambda msg: None)
        self.raw_temp = 0
        self.raw_hum = 0
        self.temp_valid = False
        self.hum_valid = False
        self.online = False
        self.last_ok_ms = 0
        self.last_error = ""
        #: 连续失败次数（偶发一次超时不判离线，见 VfdM512._fail_streak 说明）。
        self._fail_streak = 0

    def _master_get(self):
        if self._master is None:
            self._master = self._master_factory()
        return self._master

    async def close(self):
        await close_master(self._master)
        self._master = None

    async def poll(self, now_ms):
        master = self._master_get()
        try:
            vals = await master.read(4, self.READ_ADDR, self.READ_COUNT,
                                     unit=self.unit_id)
        except modbus.ModbusError as exc:
            self._fail_streak += 1
            self.last_error = str(exc)
            # 偶发失败不判离线（同 VfdM512）：保留上一拍数据继续推送。
            if self._fail_streak >= self.FAILS_TO_OFFLINE:
                self.online = False
            raise
        if len(vals) < 2:
            self.online = False
            self.last_error = "读回寄存器不足"
            raise modbus.ModbusError("温湿度读回寄存器不足：%d" % len(vals))
        self.raw_temp = vals[0]
        self.raw_hum = vals[1]
        self.temp_valid = True
        self.hum_valid = True
        self._fail_streak = 0
        self.online = True
        self.last_ok_ms = now_ms
        self.last_error = ""

    def temp_tenths(self):
        """温度 ×0.1℃（可负）。"""
        raw = self.raw_temp
        if raw >= self.NEGATIVE_THRESHOLD:
            return -(raw - self.NEGATIVE_THRESHOLD)
        return raw

    def hum_tenths(self):
        """湿度 ×0.1%RH。"""
        return self.raw_hum

    def health(self, now_ms, stale_ms):
        if not self.online:
            return proto.HEALTH_OFFLINE, 0, False, "从站失联"
        if now_ms - self.last_ok_ms > stale_ms:
            return proto.HEALTH_STALE, 0, True, "无有效数据"
        if not (self.temp_valid or self.hum_valid):
            return proto.HEALTH_STALE, 0, True, "无有效数据"
        return proto.HEALTH_OK, 0, True, ""


# ============================================================================
#                     模拟量输入模块（8 路 4~20mA）
# ============================================================================

class AnalogInput(object):
    """中盛 8 路模拟量输入模块（Modbus-TCP 从站，端口 8234）。

    [换算] 寄存器值 = 采样电压毫伏（固定 3 位小数），采样电阻 249Ω：
        I(mA) = mV / 249
    实测 CH1 = 995mV → 3.996mA，正是 4~20mA 量程的活零点（4.0mA），
    这条读数顺带证实了「量程确为 4~20mA」（文档里唯一无法自证的待验证项）。

    [为什么不读保持寄存器] 只需通道值。HR0039=通道数、HR003A=小数点位数
    属诊断信息，轮询里读它们纯属浪费总线。
    """

    ADDR = 0x0000
    SHUNT_OHM = 249.0

    def __init__(self, master, channels=8, log=None):
        self._master = master
        self.channels = channels
        self._log = log or (lambda msg: None)
        self.raw = [0] * channels
        self.valid = [False] * channels
        self.online = False
        self.last_ok_ms = 0
        self.last_error = ""

    async def poll(self, now_ms):
        try:
            vals = await self._master.read(4, self.ADDR, self.channels)
        except modbus.ModbusError as exc:
            self.online = False
            self.last_error = str(exc)
            raise
        for i in range(self.channels):
            if i < len(vals):
                self.raw[i] = vals[i]
                self.valid[i] = True
            else:
                self.valid[i] = False
        self.online = True
        self.last_ok_ms = now_ms
        self.last_error = ""

    def ma(self, index):
        """第 index 路的电流（mA）。"""
        return self.raw[index] / self.SHUNT_OHM

    def health(self, now_ms, stale_ms):
        if not self.online:
            return proto.HEALTH_OFFLINE, 0, False, "模块失联"
        if now_ms - self.last_ok_ms > stale_ms:
            return proto.HEALTH_STALE, 0, True, "无有效数据"
        if not any(self.valid):
            return proto.HEALTH_STALE, 0, True, "无有效数据"
        return proto.HEALTH_OK, 0, True, ""


# ============================================================================
#                    数字量模块：16DI + 16DO（Modbus-TCP）
# ============================================================================

class DigitalIo(object):
    """AMSAMOTION MT3A-IO1632 数字量模块（DI + DO，Modbus-TCP）。

    [寄存器映射]
        DO = 线圈 0x0000~       FC01 读 / FC05 写单点
        DI = 离散输入 0x0000~   FC02 读
        站号 1，端口 502

    [点数口径 —— 单模块 16，聚合后 32]
    单台模块物理 16 点；但它支持**主从聚合**：一台（ms=1 主站）把另一台
    的 16 点映射进自己的地址空间，对外就是 32 点。

    **当前现场（2026-11-06 起）只有 .13 一台，对外 16 点。** 原聚合者
    .12（对外 32 点）已下线拆除，它提供的 16DI/16DO 一并取消。历史参考：
    2026-11-05 曾实测 .12 的 FC02/FC01 读 0x0000 起 32 点返回 4 字节、
    上半区是活的；那是 .12 还没拆时的事，别拿它当现在的点数依据。
    故点数**每模块可变**，构造时由配置给（缺省 16，本现场 16）。

    [⚠ 2026-11-06 实测：ms=1 下点数由固件自动给出，且上限 16]
    把 .13 从 ms=0 改到 ms=1 后，`sysDoNu`/`sysDiNu` 从 0 自动变成 16/16
    （改配置前 Web 上这两个框是 disabled，手改 193 字段提交也写不进去）。
    ms=1 下 FC01/FC02 读 16 点正常、FC05 写单点正常、读 17 点即 exc3
    （Illegal Data Value）⇒ **对外就是 16 点，读多了直接报错，不是截断**。
    另：写地址 n 后回读的位图相对写地址有 8 位循环偏移（写 bit0 → 回读
    bit8），基线恒有 1 位（0x0200）置位 —— 这是模块内部状态位，判"点位
    是否生效"要按相对变化看，不能拿绝对值跟 0 比。

    [该模块会间歇性空应答] 实测无间隔连发 10 次里会有 1~2 次收到 0 字节
    （TCP 可连但本次无应答），间隔 300ms 以上就基本不出。故读失败要靠
    重试兜底（见 modbus.TcpMaster 的重试），不能把单次空应答当成设备失联。

    [为什么整组写不用 FC0F] 本模块对 FC0F **会发两次相同应答**，且打包类
    事务号恒 0000 无法用 tid 区分 ⇒ 同连接的下一条请求会把重复帧当响应。
    FC05 无此问题，故整组写 = 逐点 FC05。

    [为什么读 DI/DO 要两帧] DI 走离散输入区、DO 走线圈区，是两个独立功能码，
    无法一帧同时取。两帧都成功才算本拍有效。

    [连接 churn 警告] 本模块对频繁连断敏感（会被打进数分钟不应答状态），
    故 master 必须长连复用（modbus.TcpClient 已是长连 + 按需重连）。

    [⚠ 这个模块可以是「主站」而不是「从站」—— 2026-11-04 实锤]
    MT3A-IO1632 的 `ms` 字段决定角色：

        ms = 1（主站模式）：模块**主动**向 `rip:rport` 推送数据。
                            原以为此时不响应 Modbus 从站请求；但 2026-11-05
                            复测发现 .12 配成 ms=1 后**仍然完整应答** FC01/FC02
                            —— 故"ms=1 不应答"不是绝对规则，接线/固件版本
                            都会影响。诊断时以**实测应答**为准，别只凭配置判死。
        ms = 0（从站模式）：标准 Modbus TCP 从站，本类按上面的映射读写。

    故**"TCP 502 可连但 Modbus 无应答"要先看是不是间歇空帧 + 重试没兜住**，
    其次才怀疑角色配置。
    """

    def __init__(self, master, name, channels=16, publish=True, log=None):
        self._master = master
        self.name = name
        self._log = log or (lambda msg: None)
        #: DI/DO 路数（单模块 16；聚合后 32）。由配置给，不写死。
        #: [现场当前 16] 只剩 .13 一台。
        self.channels = max(1, int(channels))
        #: 是否参与点位发布。被聚合者（点已并入聚合者的地址空间）置 false：
        #: 它仍然轮询、仍然出健康条目（用于判故障），但不再发一帧点位，
        #: 否则客户端会出现两套重复点位。
        self.publish = bool(publish)
        self.di = [0] * self.channels
        self.do = [0] * self.channels
        self.online = False
        self.last_ok_ms = 0
        self.last_error = ""
        #: 连续失败达到 FAILS_TO_OFFLINE 次才判离线（对齐 VfdM512/TempHum：
        #: 本模块文档记载会间歇性空应答 ⇒ 单拍失败不能当失联，更不能让它
        #: 把急停回路打成"未知"触发假急停）。
        self._fail_streak = 0

    #: 连续失败多少次才判离线（3 次 ≈ 3 个轮询拍，与 TempHum 同档）。
    FAILS_TO_OFFLINE = 3

    async def poll(self, now_ms):
        """采一拍 DI/DO。

        [掉线去抖 2026-11-16 审计·对齐 VfdM512/TempHum] 单拍失败**不再**
        立即判离线：连续 FAILS_TO_OFFLINE 次才认。原来一拍空应答/超时
        ⇒ `read_di` 返回 None ⇒ 按钮组急停回路变"状态未知"，而
        autocontrol._check_estop 在见过回路正常之后会把未知当真实急停
        ⇒ **一次总线抖动就全停 + 急停锁存**（要人工复位才能再启动），
        日志里还是一条假急停。现场那台 MT3A 本就记录过间歇性空应答
        （0.4~0.8s 慢应答、超时 2.0s）——这不是理论场景。
        """
        try:
            di = await self._master.read(2, 0, self.channels)
            do = await self._master.read(1, 0, self.channels)
        except modbus.ModbusError as exc:
            self._fail_streak += 1
            self.last_error = str(exc)
            # [偶发失败不判离线] 保留 online 与上一拍数据继续推送，由
            # staleMs 决定什么时候真的降级；连续失败够多才认掉线。
            if self._fail_streak >= self.FAILS_TO_OFFLINE:
                self.online = False
            raise
        self._fail_streak = 0
        self.di = list(di)[:self.channels]
        self.do = list(do)[:self.channels]
        self.online = True
        self.last_ok_ms = now_ms
        self.last_error = ""

    def do_mask(self):
        """DO 状态压成位图（bit n = DO n）。"""
        mask = 0
        for i, val in enumerate(self.do):
            if val:
                mask |= 1 << i
        return mask

    def di_mask(self):
        mask = 0
        for i, val in enumerate(self.di):
            if val:
                mask |= 1 << i
        return mask

    def di_bit(self, channel):
        """读一路 DI（bit n = 通道 n）。

        [为什么必须有这个方法] valves.py 用它取开/关到位反馈。此前本类
        没有该方法而 valves.py 又调了它，异常被外层的 except 吞掉并置
        valid=False —— 表现是**6 路阀永远显示"无有效反馈"**，看着像
        行程开关没接线，实际是接口缺失。故读失败要显式抛，不能静默 0。
        """
        ch = int(channel)
        if not 0 <= ch < len(self.di):
            raise IndexError("DI 通道号越界：%d（点数 %d）" % (ch, len(self.di)))
        return bool(self.di[ch])

    def do_bit(self, channel):
        """读一路 DO 回显（bit n = 通道 n）。越界抛 IndexError。"""
        ch = int(channel)
        if not 0 <= ch < len(self.do):
            raise IndexError("DO 通道号越界：%d（点数 %d）" % (ch, len(self.do)))
        return bool(self.do[ch])

    async def write_do(self, index, on):
        """写单点 DO（FC05）。"""
        if not 0 <= index < self.channels:
            return False, "DO 通道号越界（0~%d）" % (self.channels - 1)
        try:
            await self._master.write_single(5, index, 0xFF00 if on else 0x0000)
        except modbus.ModbusError as exc:
            return False, "写 DO 失败：%s" % exc
        self.do[index] = 1 if on else 0
        return True, ""

    async def write_group(self, values):
        """整组写 DO。

        :param values: 位图 int（bit n = DO n）或长度 == channels 的 0/1 序列
        :returns: (ok, err)
        """
        if isinstance(values, int):
            targets = [(values >> i) & 1 for i in range(self.channels)]
        else:
            targets = [1 if v else 0 for v in values][:self.channels]
            if len(targets) < self.channels:
                targets += [0] * (self.channels - len(targets))
        # 逐点 FC05（见类注释：本模块 FC0F 会重发应答）。
        # 只写**有变化的点**：少发帧、少扰动现场输出。
        failed = []
        for i, target in enumerate(targets):
            if target == self.do[i]:
                continue
            ok, err = await self.write_do(i, bool(target))
            if not ok:
                failed.append("DO%d: %s" % (i, err))
        if failed:
            return False, "；".join(failed[:4])
        return True, ""

    def health(self, now_ms, stale_ms):
        if not self.online:
            # [区分"失联"与"配成主站"] 本模块 TCP 能连却不应答，最常见原因
            # 不是坏了，而是 Web 配置里 ms=1（主站模式）——它主动往上推数据，
            # 不当从站。笼统写"模块失联"会把人往网络/电源方向带偏。
            reason = "模块失联"
            if self.last_error and ("EMPTY" in self.last_error
                                   or "无应答" in self.last_error
                                   or "ConnectionReset" in self.last_error
                                   or "IncompleteRead" in self.last_error):
                reason = "无 Modbus 应答（检查是否配成主站 ms=1）"
            return proto.HEALTH_OFFLINE, 0, False, reason
        if now_ms - self.last_ok_ms > stale_ms:
            return proto.HEALTH_STALE, 0, True, "无有效数据"
        return proto.HEALTH_OK, 0, True, ""


# ============================================================================
#                     电磁流量计（LD 系列，Modbus-RTU）
# ============================================================================

class FlowMeter(object):
    """LD 系列电磁流量计（TRX，即 485；Modbus-RTU 从站）。

    [寄存器口径] 与 C 端 `XFlowMeter.h` 的 22 槽一一对应，变量区
    `0x1010~0x1025` **一帧读完**（FC03，22 个寄存器，未超块读上限 20？
    实测该表允许 22 个连续读；若现场型号上限 20 则改成两段）：

        0x1010/11  Float HI/LO  瞬时流量
        0x1012/13  Float HI/LO  瞬时流速
        0x1014/15  Float HI/LO  流量百分比
        0x1016/17  Float HI/LO  流体电导比
        0x1018/19  Long  HI/LO  正向累积整数部分
        0x101A/1B  Float HI/LO  正向累积小数部分
        0x101C/1D  Long  HI/LO  反向累积整数部分
        0x101E/1F  Float HI/LO  反向累积小数部分
        0x1020     U16          瞬时流量单位
        0x1021     U16          累积总量单位
        0x1022     U16          上限报警
        0x1023     U16          下限报警
        0x1024     U16          空管报警
        0x1025     U16          系统报警

    [参数区不支持连读] 0x1020 之后的**参数区**（量程/口径等）实测不支持
    连续读，故本类只读变量区，参数另走单点读（当前不需要）。

    [32 位量拼装] Float 是"高字在前"的两个 uint16。拼装**必须在设备层
    做**（不能等两个事件），否则读到的高低字可能来自不同帧 —— 累积量在
    跳字的那一瞬会拼出天文数字。故一帧读回来立即在本函数内拼好。
    """

    #: 变量区起始与长度（0x1010 起 22 个寄存器）。
    VAR_BASE = 0x1010
    VAR_COUNT = 22

    def __init__(self, master_factory, unit_id, log=None):
        self._master_factory = master_factory
        self._master = None
        self.unit_id = unit_id
        self._log = log or (lambda msg: None)
        # 工程值（拼装后）
        self.flow = 0.0            #: 瞬时流量（单位见 flow_unit）
        self.speed = 0.0           #: 瞬时流速（m/s）
        self.flow_percent = 0.0    #: 流量百分比
        self.conductivity = 0.0    #: 流体电导比
        self.forward_total = 0.0   #: 正向累积（整数 + 小数）
        self.reverse_total = 0.0   #: 反向累积
        self.flow_unit = 0         #: 瞬时流量单位代码（0x1020）
        self.total_unit = 0        #: 累积总量单位代码（0x1021）
        self.alarm_upper = False
        self.alarm_lower = False
        self.alarm_empty = False
        self.alarm_system = False
        self.online = False
        self.last_ok_ms = 0
        self.last_error = ""

    # ---- 连接 ----
    def _master_get(self):
        if self._master is None:
            self._master = self._master_factory()
        return self._master

    async def close(self):
        await close_master(self._master)
        self._master = None

    # ---- 32 位量拼装 ----
    @staticmethod
    def _float32(hi, lo):
        """两个 uint16（高字在前）→ float32。

        [为什么放设备层] 一帧读回来的两个字天然同帧；若交给上层分两次
        取值，累积量跳字时会拼出跨帧的垃圾值。
        """
        raw = ((int(hi) & 0xFFFF) << 16) | (int(lo) & 0xFFFF)
        return struct.unpack(">f", struct.pack(">I", raw))[0]

    @staticmethod
    def _long32(hi, lo):
        """两个 uint16（高字在前）→ uint32。"""
        return ((int(hi) & 0xFFFF) << 16) | (int(lo) & 0xFFFF)

    # ---- 采集 ----
    async def poll(self, now_ms):
        master = self._master_get()
        try:
            vals = await master.read(3, self.VAR_BASE, self.VAR_COUNT,
                                     unit=self.unit_id)
        except modbus.ModbusError as exc:
            self.online = False
            self.last_error = str(exc)
            raise
        if len(vals) < self.VAR_COUNT:
            self.online = False
            self.last_error = "变量区读回不足（%d/%d）" % (len(vals),
                                                          self.VAR_COUNT)
            raise modbus.ModbusError(self.last_error)
        v = vals
        # 32 位量成对拼装（高字在前）
        self.flow = self._float32(v[0], v[1])
        self.speed = self._float32(v[2], v[3])
        self.flow_percent = self._float32(v[4], v[5])
        self.conductivity = self._float32(v[6], v[7])
        fwd_int = self._long32(v[8], v[9])
        fwd_frac = self._float32(v[10], v[11])
        rev_int = self._long32(v[12], v[13])
        rev_frac = self._float32(v[14], v[15])
        # 累积量 = 整数部分 + 小数部分（小数是 0~1 的 Float）
        self.forward_total = float(fwd_int) + float(fwd_frac)
        self.reverse_total = float(rev_int) + float(rev_frac)
        self.flow_unit = int(v[16]) & 0xFFFF
        self.total_unit = int(v[17]) & 0xFFFF
        self.alarm_upper = bool(int(v[18]) & 0xFFFF)
        self.alarm_lower = bool(int(v[19]) & 0xFFFF)
        self.alarm_empty = bool(int(v[20]) & 0xFFFF)
        self.alarm_system = bool(int(v[21]) & 0xFFFF)
        self.online = True
        self.last_ok_ms = now_ms
        self.last_error = ""

    # ---- 报警位图 ----
    def alarm_mask(self):
        """四项报警压成一个 int（客户端按位解析）。

        位定义与客户端 `FlowMeterState` 一致：0=上限 1=下限 2=空管 3=系统。
        """
        mask = 0
        if self.alarm_upper:
            mask |= 1 << 0
        if self.alarm_lower:
            mask |= 1 << 1
        if self.alarm_empty:
            mask |= 1 << 2
        if self.alarm_system:
            mask |= 1 << 3
        return mask

    def health(self, now_ms, stale_ms):
        if not self.online:
            return proto.HEALTH_OFFLINE, 0, False, "从站失联"
        if now_ms - self.last_ok_ms > stale_ms:
            return proto.HEALTH_STALE, 0, True, "无有效数据"
        if self.alarm_system:
            return proto.HEALTH_WARNING, 0, True, "流量计系统报警"
        return proto.HEALTH_OK, 0, True, ""


# ============================================================================
#                     浊度仪（两台，同一 485 不同站号）
# ============================================================================

class TurbidityMeter(object):
    """浊度仪（Modbus-RTU，WZT-701A 一类）。

    [口径来自真机手册，不再是"市面常见"猜测]
    WZT-701A 说明书 4.3.10.2「测试命令」给出可复现帧：

        发送：01 03 00 00 00 02 C4 0B
        回复：01 03 04 D7 0A 41 1F 92 1D
        原文：按照低字在前高字在后传输(CDAB)，浊度为 2 字 16 进制数
              D7 0A 41 1F 对应的浮点型数据为 9.99NTU

    即：FC03 读 0x0000 起 **2 个寄存器**；两字按**低字在前（CDAB）**拼成
    32 位位模式，再按 **IEEE754 单精度**解释 —— 不除以 100。

        bits = (hi << 16) | lo        # hi = vals[1]，lo = vals[0]
        NTU  = struct.unpack(">f", bits)

    [初版错在哪] 初版按"市面常见"实现成 `raw = (v0<<16)|v1; NTU = raw/100`。
    用上面这帧验算：正确结果 9.99，初版算出 36077734.71 —— 差 6 个数量级，
    而且**不报错**（质量仍 valid），是那种"界面有数、数全错"的故障。
    现场没给资料时这只能靠猜，拿到手册后就必须按手册改。

    [三项口径各自可调] 字序/格式/除数不写成写死的常量：同一现场的另一台表
    完全可能是 ABCD + 整数/100。C 侧 XTurbidityMeter 也是三个运行期旋钮
    （setWordOrder/setWordFormat/setWordDivisor），两边一一对应。

    [第四个旋钮 BYTE_ORDER —— 2026-11-09 ttyS4 实测新增] 原有三个旋钮
    表达不了「字内字节反序」：站2 ZHEYI-5100ZDY 是 **DCBA**（4 字节整字节
    反序 = 小端 float32），站1 WZT-701A 是 CDAB。同一套解码常量服务两台时
    站2 会解出小 4 个数量级的假数（0.0029 而非 0.0458）且**不报错**——
    实测文档 docs/HSF板端ttyS4三设备取数实测总表_20261109.md §5.3/§7。
    BYTE_ORDER 取 "CDAB"/"DCBA"/"ABCD"/"BADC" 之一；缺省 None 时按老旋钮
    LOW_WORD_FIRST 推（True→CDAB / False→ABCD），老行为一字不改。

    [温度（站2 独有）] 一帧读 0x0000×4：前两字浊度、后两字温度（同刻快照），
    字节序同浊度。构造时 read_count=4 才读温度（read_count=2 的站1 温度
    恒 None）。温度**随帧下发**（2026-11-10 改）：键 "v{i}_temp"（℃ ×100），
    客户端主页浊度卡与水质监测页都要显示；旧口径「只进设备层日志、不进
    推送帧」已作废。缺键 = 该机型没有温度（不是 0℃）。

    [为什么要留 raw] 换算口径一旦不对，raw 是唯一能反推真相的量。调试时先
    看 raw 是不是一个像浮点的位模式（比如 0x41 开头 ≈ 10 NTU 量级），再判
    字序/格式哪一项错了。

    [站号] 两台仪器共用一个串口、站号不同。2026-11-09 ttyS4 实测在线的
    是站 1（WZT-701A）与站 2（ZHEYI-5100ZDY）；**2026-11-10 现场把第二台
    面板站号改为 3**（缺省配置 `[1, 3]`，字节序/读取数不变）。站号走
    cfg.turbidity_unit_ids，代码不写死。
    """

    #: 寄存器起始地址（手册：0x0000；站2 的温度在 0x0002/0x0003）。
    READ_ADDR = 0x0000
    #: 读取寄存器数缺省（32 位量 = 2 个）。实例可被构造参数 read_count
    #: 覆盖（站2 传 4：浊度+温度一帧同刻快照）。
    READ_COUNT = 2
    #: 功能码：手册明确是 FC03（读保持寄存器），**不是** FC04。
    #: [站2 实测] FC04 也通但应答功能码恒回 03，故不碰 FC04。
    READ_FUNCTION = 3
    #: 字序（老旋钮）：True=低字在前（CDAB，真机口径）；False=高字在前（ABCD）。
    #: 仅在 BYTE_ORDER 为 None（未显式给）时参与推导。
    LOW_WORD_FIRST = True
    #: 字节序（新旋钮）："CDAB"/"DCBA"/"ABCD"/"BADC"；None=由 LOW_WORD_FIRST 推。
    BYTE_ORDER = None
    #: 线上 4 字节 b0..b3 → float32 位模式（大端）的重排下标表。
    #: [口径] Modbus 寄存器内高字节在前，故线上字节序 = 寄存器顺序逐字节：
    #:   ABCD 高字在前原样；CDAB 低字在前（两字交换）；BADC 字内字节交换；
    #:   DCBA 整 4 字节反序（= 小端 float32）。
    BYTE_ORDER_PERM = {
        "ABCD": (0, 1, 2, 3),
        "CDAB": (2, 3, 0, 1),
        "BADC": (1, 0, 3, 2),
        "DCBA": (3, 2, 1, 0),
    }
    #: 格式："float32" / "uint32" / "int32"。
    WORD_FORMAT = "float32"
    #: 整数格式下的除数（float32 格式下不参与计算）。
    SCALE_DIVISOR = 100.0

    def __init__(self, master_factory, unit_id, name="", log=None,
                 byte_order=None, read_count=None):
        self._master_factory = master_factory
        self._master = None
        self.unit_id = unit_id
        self.name = name or (("进水浊度仪" if unit_id == 1 else "出水浊度仪"))
        self._log = log or (lambda msg: None)
        if byte_order:
            order = str(byte_order).strip().upper()
            if order not in self.BYTE_ORDER_PERM:
                raise ValueError(
                    "浊度仪字节序非法：%r（支持 %s）"
                    % (byte_order, sorted(self.BYTE_ORDER_PERM)))
            self.BYTE_ORDER = order
        #: 本台要读的寄存器数（2=只有浊度；4=浊度+温度）。
        self.read_count = int(read_count) if read_count else self.READ_COUNT
        self.raw = 0
        self.ntu = 0.0
        #: 温度（℃）。没有温度能力（read_count=2）或本拍没读到时为 None。
        self.temperature = None
        #: 是否已为温度打过日志（只打首拍一条，不刷屏）。
        self._temp_logged = False
        self.online = False
        self.last_ok_ms = 0
        self.last_error = ""

    # ---- 连接 ----
    def _master_get(self):
        if self._master is None:
            self._master = self._master_factory()
        return self._master

    async def close(self):
        await close_master(self._master)
        self._master = None

    # ---- 解码 ----
    def _byte_order(self):
        """生效的字节序：BYTE_ORDER 显式给过用它，否则按老旋钮 LOW_WORD_FIRST 推。

        [为什么保留推导] 老配置/老调用只认 LOW_WORD_FIRST（站1 口径）；
        BYTE_ORDER 缺省 None 时行为必须与历史一字不改（CDAB）。
        """
        if self.BYTE_ORDER:
            return self.BYTE_ORDER
        return "CDAB" if self.LOW_WORD_FIRST else "ABCD"

    @classmethod
    def bits_from_online_bytes(cls, b0, b1, b2, b3, order):
        """线上 4 字节（寄存器序，字内高字节在前）→ float32 位模式（大端）。

        :param order: "CDAB"/"DCBA"/"ABCD"/"BADC"（见 BYTE_ORDER_PERM）。
        :raises ValueError: 字节序名不认识。

        [验算（实测文档 §4.2/§5.3）]
            站1  8F 5C 40 12 CDAB → 0x40128F5C = 2.29 NTU
            站2  4F DD 37 3D DCBA → 0x3D37DD4F = 0.0449 NTU
            站2  同帧按 CDAB 解   → 1.13e-5（假数，小 4 个数量级且不报错）
        """
        perm = cls.BYTE_ORDER_PERM.get(order)
        if perm is None:
            raise ValueError("浊度仪字节序非法：%r（支持 %s）"
                             % (order, sorted(cls.BYTE_ORDER_PERM)))
        online = [int(b0) & 0xFF, int(b1) & 0xFF,
                  int(b2) & 0xFF, int(b3) & 0xFF]
        packed = bytes(online[i] for i in perm)
        return struct.unpack(">I", packed)[0]

    def _decode_word_pair(self, v0, v1):
        """两个寄存器按实例字节序/格式解成工程值（不动 raw —— raw 只留主值）。"""
        order = self._byte_order()
        bits = self.bits_from_online_bytes(v0 >> 8, v0 & 0xFF,
                                           v1 >> 8, v1 & 0xFF, order)
        if self.WORD_FORMAT == "float32":
            return struct.unpack(">f", struct.pack(">I", bits))[0]
        if self.WORD_FORMAT == "int32":
            signed = struct.unpack(">i", struct.pack(">I", bits))[0]
            return signed / float(self.SCALE_DIVISOR or 1.0)
        return bits / float(self.SCALE_DIVISOR or 1.0)

    def _decode(self, vals):
        """按实例口径把前两个字解成 NTU（留 raw 位模式供诊断）。"""
        v0 = int(vals[0]) & 0xFFFF
        v1 = int(vals[1]) & 0xFFFF
        order = self._byte_order()
        self.raw = self.bits_from_online_bytes(v0 >> 8, v0 & 0xFF,
                                               v1 >> 8, v1 & 0xFF, order)
        return self._decode_word_pair(v0, v1)

    # ---- 采集 ----
    async def poll(self, now_ms):
        master = self._master_get()
        try:
            vals = await master.read(self.READ_FUNCTION, self.READ_ADDR,
                                     self.read_count, unit=self.unit_id)
        except modbus.ModbusError as exc:
            self.online = False
            self.last_error = str(exc)
            raise
        if len(vals) < self.read_count:
            self.online = False
            self.last_error = "读回寄存器不足（%d/%d)" % (
                len(vals), self.read_count)
            raise modbus.ModbusError(self.last_error)
        self.ntu = self._decode(vals)
        # [温度 = 后两个字] 站2（read_count=4）一帧同刻快照：0x0002/0x0003
        # 两字按同一字节序解 ℃。读 2 字的站1 温度恒 None——"没有温度能力"
        # 与"这拍失败"必须可区分，故成功读完后显式赋值而不是留着旧值。
        if self.read_count >= 4 and len(vals) >= 4:
            self.temperature = self._decode_word_pair(
                int(vals[2]) & 0xFFFF, int(vals[3]) & 0xFFFF)
            if not self._temp_logged:
                self._temp_logged = True
                self._log("%s 温度 %.2f ℃（0x0000×4 同刻快照，字节序 %s）"
                          % (self.name, self.temperature, self._byte_order()))
        else:
            self.temperature = None
        self.online = True
        self.last_ok_ms = now_ms
        self.last_error = ""

    def health(self, now_ms, stale_ms):
        if not self.online:
            return proto.HEALTH_OFFLINE, 0, False, "从站失联"
        if now_ms - self.last_ok_ms > stale_ms:
            return proto.HEALTH_STALE, 0, True, "无有效数据"
        return proto.HEALTH_OK, 0, True, ""


# ============================================================================
#          精小型智能一体化执行器（485 Modbus-RTU，阀位式）
# ============================================================================

def _sv_poll_ms(value):
    """执行器**逐台轮询周期**归一（毫秒；缺/非法/越界回缺省 500）。

    装配处与远程 itemPollMs SET 两条入口共用一个口径（cfg 侧 load 已归一
    过，这里是设备对象自己的兜底）。
    """
    if isinstance(value, bool) or not isinstance(value, int):
        return proto.SMART_VALVE_POLL_MS_DEF
    if not proto.SMART_VALVE_POLL_MS_MIN <= value \
            <= proto.SMART_VALVE_POLL_MS_MAX:
        return proto.SMART_VALVE_POLL_MS_DEF
    return value

class SmartValve(object):
    """精小型智能一体化执行器（Modbus-RTU 从站，阀位式）。

    [协议口径 —— docs/精小型智能执行器_485通讯整理_20261202.md，厂家协议 v2.1]
      * FC01 读 0x0000 × 40 bit：应答是 **5 字节紧凑块**（不是 40 个独立
        线圈）：当前阀位 2B + 目标阀位 2B + 状态 1B。主轮询用它一次拿全。
      * FC03 读 0x0002 × 1：当前阀位（备用；本类不主动轮询，留给诊断）。
      * FC02 读 0x0000 × 24：故障位图。只在 control==3（状态字报故障）或
        已知故障位非零时读一次取故障文字，平时不浪费总线。
      * FC06 写 0x0001：目标阀位 = 1999 + 开度% × 10（0%→1999、100%→2999）。
        **值 < 1999 = 立即停止**（停止写 1000）——1999 是 0% 目标不是停止，
        两者混淆会把"想停"变成"关到全关"，现场多走 9 秒行程。
      * 开度换算：pct = (raw - 1999) / 10.0，夹 0..100。
      * 状态字节 s：run=(s>>6)&3（1开阀中/2关阀中/3停止）；
        control=(s>>4)&3（1远程/2就地/3故障/0设置）；
        limit=(s>>2)&3（1全开到位/2全关到位/3中间位）；type=s&3（0总线型）。

    [字节序旋钮] 16 位量按**大端**（高字节在前）解析；现场实测若相反，
    改 BIG_ENDIAN 一个常量即可，协议面（键名/换算）不动。

    [在线判定] 连续失败 FAILS_TO_OFFLINE 拍才判离线，之前保留上一拍数据
    （同 TempHum 口径：RTU 下"非法请求"大多表现为静默超时，偶发一拍
    超时是常态，一失败就掉线会让健康表在「正常/失联」之间闪跳）。

    [命令超时] 下发目标后若超 move_timeout_ms 仍未到位（|pos-target|>1.0），
    写停止 + 判 Fault——真机行程约 9s、20s 是两倍余量；卡死的执行器不能
    让它一直顶着力矩空转。下一次 set_position 清超时（重新计时）。
    """

    #: [字节序旋钮] True=大端（高字节在前，规格缺省）；现场实测相反改 False。
    BIG_ENDIAN = True

    #: 0% 目标的原始值（0.1%/步：1999→0.0%、2999→100.0%）。
    POS_BASE = 1999
    #: <1999 = 立即停止（协议明确口径；停止固定写 1000）。
    STOP_RAW = 1000
    #: FC06 写目标阀位的寄存器地址。
    REG_TARGET = 0x0001
    #: 连续失败多少拍才判离线（采集周期 500ms ⇒ 约 1.5s）。
    FAILS_TO_OFFLINE = 3

    # ---- 状态字节字段值（docs §3.2 原表）----
    RUN_OPENING = 1                     # 开阀中
    RUN_CLOSING = 2                     # 关阀中
    RUN_STOPPED = 3                     # 停止
    CTRL_REMOTE = 1                     # 远程
    CTRL_LOCAL = 2                      # 就地
    CTRL_FAULT = 3                      # 故障
    LIMIT_OPEN = 1                      # 全开到位
    LIMIT_CLOSED = 2                    # 全关到位
    LIMIT_MID = 3                       # 中间位置

    #: FC02 故障位表：(数据字节下标, 位掩码, 文字)。
    #:
    #: [数据字节下标] FC02 应答的 3 个数据字节 = 帧里的第 4/5/6 字节
    #: （前 3 字节是站号/功能码/字节数）⇒ 下标 0/1/2。位定义与故障码
    #: 一一来自 docs §3.3（第 4 字节 0x80=E16 … 第 6 字节 0x08=E04）。
    FAULT_BITS = (
        (0, 0x80, "E16 电压过低"),
        (0, 0x04, "E03 缺相"),
        (0, 0x02, "E02 转向错"),
        (0, 0x01, "E01 堵转"),
        (1, 0x80, "E15 过流"),
        (1, 0x01, "E08 丢位"),
        (2, 0x80, "ESD 报错"),
        (2, 0x40, "电机过热"),
        (2, 0x20, "E06 丢信"),
        (2, 0x10, "E05 关过力矩"),
        (2, 0x08, "E04 开过力矩"),
    )

    def __init__(self, master_factory, unit_id, bus="b", name="智能执行器",
                 move_timeout_ms=20000, log=None, poll_ms=500):
        self._master_factory = master_factory
        self._master = None
        self.unit_id = unit_id
        #: 挂哪条 485（"a"/"b"；装配处从 cfg 条目传来，非法回落 "b"）。
        self.bus = bus if bus in ("a", "b") else "b"
        self.name = name
        #: **本台自己的 485 轮询周期**（毫秒；2026-12-03 逐台化）。
        #:
        #: 装配处从 cfg 条目 items[i]["poll_ms"] 传来（缺/非法 load 已回
        #: 500）；远程 itemPollMs SET 成功后同步本属性 ⇒ 轮询循环按对象
        #: 属性每拍重读，改完下拍生效，不必重启任务（app._poll_loop 的
        #: period_dev_attr="poll_ms" 口径）。
        self.poll_ms = _sv_poll_ms(poll_ms)
        #: 动作超时（毫秒）：下发目标后超时仍未到位 ⇒ 写停止 + 判故障。
        self.move_timeout_ms = max(1000, int(move_timeout_ms))
        self._log = log or (lambda msg: None)
        # ---- 工程值（上一拍快照）----
        self.pos_pct = 0.0        #: 当前开度（% 0..100，1 位小数）
        self.target_pct = -1.0    #: 目标开度（%；**-1 = 未知/无目标**）
        self.raw = self.POS_BASE  #: 当前阀位原始值（1999..2999）
        self.state = proto.HsfValveState.Unknown
        self.fault_text = ""      #: 故障文字（FC02 位表拼出；无故障为空）
        self.text = ""            #: 快照说明（故障文字或"中间位 xx.x%"）
        self.status_byte = 0      #: 状态字节原始值（排查用）
        # ---- 通讯状态 ----
        self.enabled = True       #: 装配处只对启用项建对象；留给"未配置"判定
        self.online = False
        self.last_ok_ms = 0
        self.last_error = ""
        #: 连续失败次数（偶发一拍超时不判离线，见类注释）。
        self._fail_streak = 0
        #: 最近一次 FC02 的故障位（0=无）。非零时每拍重读一次（看故障是否清除）。
        self._fault_mask = 0
        # ---- 命令跟踪（超时判据）----
        self._cmd_target = None   #: 在途目标（%；None=无在途命令）
        self._cmd_at = 0          #: 下发时刻（monotonic 毫秒）
        self._cmd_active = False  #: 是否有在途命令要判超时

    # ---- 连接 ----
    def _master_get(self):
        if self._master is None:
            self._master = self._master_factory()
        return self._master

    async def close(self):
        await close_master(self._master)
        self._master = None

    # ---- 解码 ----
    @staticmethod
    def _bytes_from_bits(bits, count=5):
        """FC01 的位列表 → 紧凑块字节（bit i = 第 i//8 字节的第 i%8 位）。

        master.read 对 FC01/FC02 返回的是**摊开的位列表**（0/1）；本设备
        按 Modbus 位域标准排布（字节内 LSB 在前）重组出 5 字节紧凑块。
        [协议警告] FC01 请求 40 个"线圈"，但应答不是 40 个独立位，而是
        「当前阀位2B + 目标阀位2B + 状态1B」的打包结构（docs §3.1），
        绝不能按 40 个独立线圈逐位解释。
        """
        out = []
        for byte_i in range(count):
            value = 0
            for bit_i in range(8):
                idx = byte_i * 8 + bit_i
                if idx < len(bits) and bits[idx]:
                    value |= 1 << bit_i
            out.append(value)
        return out

    @classmethod
    def _word(cls, b0, b1):
        """紧凑块里两个字节 → 16 位量（按 BIG_ENDIAN 旋钮解析）。"""
        if cls.BIG_ENDIAN:
            return ((b0 & 0xFF) << 8) | (b1 & 0xFF)
        return ((b1 & 0xFF) << 8) | (b0 & 0xFF)

    @classmethod
    def _pct_of(cls, raw):
        """原始阀位 → 开度百分比（夹 0..100）。"""
        pct = (int(raw) - cls.POS_BASE) / 10.0
        return max(0.0, min(100.0, pct))

    # ---- 采集 ----
    async def poll(self, now_ms, priority=False):
        """读一拍：FC01 一次拿全（当前/目标/状态），故障时补一帧 FC02。

        :param priority: 控制帧插队（2026-12-09）——read_fresh 现读传 True，
            后台轮询缺省 False（语义见 modbus.RtuMaster._yield_to_priority）。

        失败处理同 TempHum：偶发一拍失败保留上一拍数据继续推送，连续
        FAILS_TO_OFFLINE 拍才判离线（失败沿调用链冒泡给 _poll_loop 记日志）。
        """
        master = self._master_get()
        # [虚拟模型墙钟推进] 行程按真实时间走；挂总线事务上的推进会被一拍
        # N 次事务放大（VfdM512.poll 同款；真 master 没有该方法，跳过）。
        advance_ms = getattr(master, "advance_ms", None)
        if advance_ms is not None:
            advance_ms(now_ms)
        try:
            bits = await master.read(1, 0x0000, 40, unit=self.unit_id,
                                     priority=priority)
        except modbus.ModbusError as exc:
            self._fail_streak += 1
            self.last_error = str(exc)
            if self._fail_streak >= self.FAILS_TO_OFFLINE:
                self.online = False
            raise
        b = self._bytes_from_bits(bits)
        raw_cur = self._word(b[0], b[1])
        raw_tgt = self._word(b[2], b[3])
        status = b[4] & 0xFF
        run = (status >> 6) & 0x03
        control = (status >> 4) & 0x03

        self.raw = raw_cur
        self.pos_pct = self._pct_of(raw_cur)
        # [目标 <1999 = 无目标] 那是"停止"码不是 0% 目标；按 -1 上报
        # （载荷键 target 的"-1=未知/无目标"口径），不能解成 0%。
        self.target_pct = (self._pct_of(raw_tgt) if raw_tgt >= self.POS_BASE
                           else -1.0)
        self.status_byte = status

        # ---- 故障：control==3 或已知故障位非零 ⇒ 补一帧 FC02 取文字 ----
        if control == self.CTRL_FAULT or self._fault_mask:
            try:
                await self._read_faults(master)
            except modbus.ModbusError as exc:
                # [故障详情读不到不吞主数据] FC01 主数据已经拿到手（当前/
                # 目标/状态全有）；故障文字是补充信息，读失败只记日志、
                # 状态仍按状态字判（control==3 ⇒ Fault），健康文字走兜底。
                self._log("%s 故障位读取失败：%s" % (self.name, exc))

        # ---- 状态判定（故障 > 动作中 > 到位）----
        if control == self.CTRL_FAULT or self._fault_mask:
            self.state = proto.HsfValveState.Fault
            self.text = self.fault_text or "执行器故障"
        elif run in (self.RUN_OPENING, self.RUN_CLOSING):
            self.state = proto.HsfValveState.Moving
            self.text = ""
        elif self.pos_pct <= 0.5:
            self.state = proto.HsfValveState.Closed
            self.text = ""
        elif self.pos_pct >= 99.5:
            self.state = proto.HsfValveState.Open
            self.text = ""
        else:
            # 停在中间位：状态仍算"开位"（开度在键里给，客户端自显），
            # text 说明中间位百分比，让操作员一眼知道"没到头"。
            self.state = proto.HsfValveState.Open
            self.text = "中间位 %.1f%%" % self.pos_pct

        # ---- 命令跟踪：到位收口 / 超时判故障 ----
        if self._cmd_active and self._cmd_target is not None \
                and abs(self.pos_pct - self._cmd_target) <= 1.0:
            self._cmd_active = False       # 已到位，不再计时
        if (self._cmd_active and self._cmd_target is not None
                and (now_ms - self._cmd_at) > self.move_timeout_ms):
            # [先取目标再 stop] stop() 自己会清 _cmd_target，日志要在
            # 清掉之前把"卡在哪个目标"取出来（实锅：先 stop 后取 ⇒ None）。
            timed_out_target = self._cmd_target
            ok, err = await self.stop()
            self._cmd_active = False
            self.state = proto.HsfValveState.Fault
            self.text = "动作超时（未到位）"
            self.fault_text = self.text
            self._log("%s：动作超时（目标 %.1f%% 当前 %.1f%%）已下发停止%s"
                      % (self.name, timed_out_target, self.pos_pct,
                         "" if ok else "（失败：%s）" % err))
            self._cmd_target = None

        # ---- 成功收口 ----
        self._fail_streak = 0
        self.online = True
        self.last_ok_ms = now_ms
        self.last_error = ""

    async def _read_faults(self, master):
        """FC02 读故障位图（0x0000 × 24）并拼故障文字。

        [无故障也清文字] 上次报过故障、这次位全 0 ⇒ fault_text 清空
        （设备侧故障已复位，不能把旧文字一直挂着）。
        """
        bits = await master.read(2, 0x0000, 24, unit=self.unit_id)
        data = [self._bytes_from_bits(bits[i:i + 8], 1)[0] for i in
                (0, 8, 16)]
        self._fault_mask = (data[0] << 16) | (data[1] << 8) | data[2]
        texts = [text for byte_idx, mask, text in self.FAULT_BITS
                 if data[byte_idx] & mask]
        self.fault_text = "、".join(texts)

    # ---- 控制 ----
    async def set_position(self, pos_pct):
        """下发目标开度（FC06 写 0x0001，raw = 1999 + %×10）。

        :returns: (ok, err)。成功记在途命令（超时判据启动）并清旧故障；
                  失败返回 (False, 错误文字)，不动命令跟踪。
        """
        try:
            pos = max(0.0, min(100.0, float(pos_pct)))
        except (TypeError, ValueError):
            return False, "开度不合法：%r" % (pos_pct,)
        master = self._master_get()
        raw = self.POS_BASE + int(round(pos * 10.0))
        # [priority] 控制帧插队（2026-12-09）：不等后台轮询一整圈。
        try:
            await master.write_single(6, self.REG_TARGET, raw,
                                      unit=self.unit_id, priority=True)
        except modbus.ModbusError as exc:
            return False, "下发失败：%s" % exc
        self._cmd_target = pos
        self._cmd_at = int(time.monotonic() * 1000)
        self._cmd_active = True
        self.target_pct = pos
        # [故障在身不降级 2026-12-09] faultStop 全停走本方法（set_regulator
        # → set_position(0)）；设备故障未清时把 state 降成 Moving 会让报警
        # 边沿误判"故障消失"（基线翻 False）→ 下一拍真 Fault 再报 ⇒ 双报
        # （C13 实测竞态：写帧排队时长决定偶发/必现）。故障着就该显示故障；
        # 故障回 0 后下一拍 poll 自然恢复动作态。
        # [判据只认实时故障 2026-12-09] control==CTRL_FAULT / _fault_mask
        # 是 poll 实时读的故障位；fault_text 可能只是超时残留——「下一次
        # set_position 清超时」是既有口径（B7e），不能被它挡住。
        _ctrl = ((getattr(self, "status_byte", 0) >> 4) & 0x03)
        if not (self._fault_mask or _ctrl == self.CTRL_FAULT):
            # [下一次 set_position 清超时] 重新计时：旧超时文字一并清掉。
            self.fault_text = ""
            self.text = ""
            self.state = proto.HsfValveState.Moving
        self._log("%s：下发目标开度 %.1f%%（raw=%d）"
                  % (self.name, pos, raw))
        return True, ""

    async def stop(self):
        """立即停止（FC06 写 1000——**<1999** 才是停止，1999 是 0% 目标）。"""
        master = self._master_get()
        try:
            await master.write_single(6, self.REG_TARGET, self.STOP_RAW,
                                      unit=self.unit_id, priority=True)
        except modbus.ModbusError as exc:
            return False, "停止下发失败：%s" % exc
        self._cmd_active = False
        self._cmd_target = None
        self._log("%s：已下发停止（raw=%d）" % (self.name, self.STOP_RAW))
        return True, ""

    # ---- 健康 ----
    def health(self, now_ms, stale_ms):
        if not self.enabled:
            return proto.HEALTH_OFFLINE, 0, False, "未配置"
        if not self.online:
            return proto.HEALTH_OFFLINE, 0, False, "从站失联"
        if now_ms - self.last_ok_ms > stale_ms:
            return proto.HEALTH_STALE, 0, True, "无有效数据"
        if self.state == proto.HsfValveState.Fault:
            return proto.HEALTH_FAULT, 0, True, (self.fault_text or "执行器故障")
        return proto.HEALTH_OK, 0, True, ""


# ============================================================================
#        ZXQ 智能调节阀（protocol="zxq"；与 SmartValve 平行的第二族执行器）
# ============================================================================

class ZxqSmartValve(object):
    """ZXQ 系列智能调节阀（Modbus-RTU，4 寄存器视图，protocol="zxq"）。

    [协议口径 —— 2026-12-07 接口约定（ZXQ 说明书文本 verify/tmp_zxq_text.txt）]
    与 SmartValve（精小型执行器）**平行**的另一族执行器：接口同构（构造 /
    poll / set_position / stop / health），装配按 cfg 条目的 protocol 键
    二选一（app.py），本类不继承 SmartValve——两族协议无公共寄存器面，
    独立实现，改一族不牵动另一族：
      * FC03 读 0x0000 × 4：[远程/本地, 实际阀位, 设定阀位, 错误码]，
        16 位大端（逐字标准 Modbus 字序，master 已解成 int 列表）；
        开度 = (raw - 1999) / 10.0（0.1%/步，夹 0..100）。
      * FC06 写 0x0002 = 1999 + 开度% × 10（0%→1999、100%→2999）。
      * 停止 = 写 1999（0% 目标）——ZXQ 没有「停在当前位置」码，停止就是
        "走回全关"。
      * **每次 set_position 先 FC06 写 0x0000 = 1 切远程**（幂等：已是
        远程也照写；写失败才算失败——本地模式下写目标会被执行器忽略，
        装"下发成功"是假象）。

    [状态判定不靠状态字节] ZXQ 视图里没有 run/limit 状态字节，故障只有
    错误码寄存器：0x0003 != 0 → Fault，健康文字「ZXQ错误码 N」带原码。
    动作中/到位按**纯开度阈值**判：|pos - 目标| > 0.5% → Moving，≤0.5%
    → 到位（收口在途命令）；0% → Closed、100% → Open、中间位 Open 带
    text（客户端 HsfValveState 渲染面与 SmartValve 同构）。

    [在线判定] 连续 FAILS_TO_OFFLINE(3) 拍失败才判离线，之前保留上一拍
    数据（同 SmartValve：RTU 下偶发一拍超时是常态，一失败就掉线会让
    健康表在「正常/失联」之间闪跳）。

    [命令超时] 下发目标后超 move_timeout_ms 仍未到位 → 写 1999（停到
    0%）+ 判 Fault；下一次 set_position 清超时（重新计时）。

    [fault_text 单一事实源] 错误码寄存器：非 0 写「ZXQ错误码 N」、回 0
    即清（设备侧故障已复位，不能把旧文字一直挂着）。动作超时的文字只在
    当拍成立，下拍按寄存器重算（报警锁存在 app 层按边沿锁，设备层不背
    历史包袱）。
    """

    #: 0% 的原始值（0.1%/步：1999→0.0%、2999→100.0%；快照 raw 键同源）。
    POS_BASE = 1999
    #: FC03 读起址（连读 4 个字：远程/实际/设定/错误码）。
    REG_BASE = 0x0000
    #: FC06 写目标开度的寄存器地址（设定阀位）。
    REG_TARGET = 0x0002
    #: 远程/本地寄存器（FC06 写 1 = 远程；本类只写这一个值）。
    REG_REMOTE = 0x0000
    #: 远程位的值。
    REMOTE_ON = 1
    #: 到位阈值（百分点）：|pos - 目标| ≤ 1.0 视为到位（纯开度判据）。
    #: [2026-12-10 实锅 0.5→1.0] 现场 1%→100% 全行程下发，超时时刻
    #: pos=99.4% vs 目标 100%——差 0.6% 被 0.5% 死区判成"未到位"⇒ 动作
    #: 超时+故障锁存（1 秒后设备自己走到 100%，证明没坏、是端点爬行）。
    #: 执行器端点机械精度就是 ±1% 量级，死区定在 1.0%。
    #: [2026-12-15 用户拍板：容差在 1% 以内] 明确要求 1.0（曾试 3.0，
    #: 用户纠正回 1.0）；配合超时 30s + 故障期冻结计时处理现场慢阀，
    #: 不放宽验收口径（真卡在 97% 的阀仍会被判未到位）。
    ARRIVED_EPS = 1.0
    #: 连续失败多少拍才判离线（同 SmartValve；500ms 拍 → 约 1.5s）。
    FAILS_TO_OFFLINE = 3

    def __init__(self, master_factory, unit_id, bus="b", name="ZXQ调节阀",
                 move_timeout_ms=20000, log=None, poll_ms=500):
        self._master_factory = master_factory
        self._master = None
        self.unit_id = unit_id
        #: 挂哪条 485（"a"/"b"；装配处从 cfg 条目传来，非法回落 "b"）。
        self.bus = bus if bus in ("a", "b") else "b"
        self.name = name
        #: 本台自己的 485 轮询周期（毫秒；归一口径与 SmartValve 同源）。
        #:
        #: 装配处从 cfg 条目 items[i]["poll_ms"] 传来（缺/非法 load 已回
        #: 500）；远程 itemPollMs SET 成功后同步本属性 → 改完下拍生效
        #: （app._poll_loop 的 period_dev_attr="poll_ms" 口径）。
        self.poll_ms = _sv_poll_ms(poll_ms)
        #: 动作超时（毫秒）：下发目标后超时仍未到位 → 写 1999 + 判故障。
        self.move_timeout_ms = max(1000, int(move_timeout_ms))
        self._log = log or (lambda msg: None)
        # ---- 工程值（上一拍快照）----
        self.pos_pct = 0.0        #: 当前开度（% 0..100，1 位小数）
        self.target_pct = -1.0    #: 目标开度（%；**-1 = 未知/无目标**）
        self.raw = self.POS_BASE  #: 当前阀位原始值（1999..2999，寄存器 0x0001）
        self.state = proto.HsfValveState.Unknown
        self.fault_text = ""      #: 故障文字（「ZXQ错误码 N」；无故障为空）
        self.text = ""            #: 快照说明（故障文字或"中间位 xx.x%"）
        #: 最近一拍的错误码原值（0 = 无故障；快照 s{i}_errorCode 键用）。
        self.error_code = 0
        # ---- 通讯状态 ----
        self.enabled = True       #: 装配处只对启用项建对象；留给"未配置"判定
        self.online = False
        self.last_ok_ms = 0
        self.last_error = ""
        #: 连续失败次数（偶发一拍超时不判离线，见类注释）。
        self._fail_streak = 0
        # ---- 远程位缓存（省一帧；2026-12-09）----
        # [背景] ttyS4/9600 路 B 共享一条总线、站间强制 200ms 间隙；
        #   ZXQ 的 set_position 原先每次都写 0x0000=1 切远程 + 写 0x0002
        #   两帧，拖动滑块后要排队等 3 帧 => 4~5s 才动作。
        #   但 poll 每拍读 0x0000×4，regs[0] 就是远程位——已在远程时
        #   根本不必再写这一帧。故缓存读到的远程位：仅在"已在远程"时
        #   跳过切远程帧（2 帧→1 帧，延迟减半）；本地/未知仍照写
        #   （fail-closed：本地模式下写目标会被执行器忽略，不能装成功）。
        self._remote_known = False   #: poll 是否读到过远程位
        self._remote_on = False      #: 最近一拍读到的远程位（!=0 视为远程）
        # ---- 命令跟踪（超时判据）----
        self._cmd_target = None   #: 在途目标（%；None=无在途命令）
        self._cmd_at = 0          #: 下发时刻（monotonic 毫秒）
        self._cmd_active = False  #: 是否有在途命令要判超时

    # ---- 连接 ----
    def _master_get(self):
        if self._master is None:
            self._master = self._master_factory()
        return self._master

    async def close(self):
        await close_master(self._master)
        self._master = None

    # ---- 解码 ----
    @staticmethod
    def _pct_of(raw):
        """原始阀位 → 开度百分比（夹 0..100）。"""
        pct = (int(raw) - ZxqSmartValve.POS_BASE) / 10.0
        return max(0.0, min(100.0, pct))

    # ---- 采集 ----
    async def poll(self, now_ms, priority=False):
        """读一拍：FC03 连读 0x0000 × 4（远程/实际/设定/错误码）。

        :param priority: 控制帧插队（2026-12-09）——read_fresh 现读传 True。
        

        失败处理同 SmartValve：偶发一拍失败保留上一拍数据继续推送，连续
        FAILS_TO_OFFLINE 拍才判离线（失败沿调用链冒泡给 _poll_loop 记日志）。
        """
        master = self._master_get()
        # [虚拟模型墙钟推进] 行程按真实时间走；挂总线事务上的推进会被一拍
        # N 次事务放大（SmartValve.poll 同款；真 master 没有该方法，跳过）。
        advance_ms = getattr(master, "advance_ms", None)
        if advance_ms is not None:
            advance_ms(now_ms)
        try:
            regs = await master.read(3, self.REG_BASE, 4, unit=self.unit_id,
                                     priority=priority)
        except modbus.ModbusError as exc:
            self._fail_streak += 1
            self.last_error = str(exc)
            if self._fail_streak >= self.FAILS_TO_OFFLINE:
                self.online = False
            raise
        if not isinstance(regs, (list, tuple)) or len(regs) < 4:
            # 应答短于请求（不该发生，防御）：按整拍失败走同一收口。
            self._fail_streak += 1
            self.last_error = "FC03 应答不足 4 寄存器（%r）" % (regs,)
            if self._fail_streak >= self.FAILS_TO_OFFLINE:
                self.online = False
            raise modbus.ModbusError(self.last_error)
        # [远程位缓存] regs[0] 就是远程/本地（!=0 = 远程）。写目标前靠它
        # 省掉"切远程"帧（见 __init__ 的 2026-12-09 注释）。
        self._remote_known = True
        self._remote_on = (int(regs[0]) & 0xFFFF) != 0
        raw_cur = int(regs[1]) & 0xFFFF     # 实际阀位
        raw_tgt = int(regs[2]) & 0xFFFF     # 设定阀位
        self.raw = raw_cur
        self.pos_pct = self._pct_of(raw_cur)
        # [目标 <1999 = 无目标] 与 SmartValve 同口径：按 -1 上报（载荷键
        # target 的"-1=未知/无目标"口径），不解成 0%。
        self.target_pct = (self._pct_of(raw_tgt) if raw_tgt >= self.POS_BASE
                           else -1.0)
        self.error_code = int(regs[3]) & 0xFFFF

        # ---- 状态判定（故障 > 动作中 > 到位；纯开度阈值，无状态字节）----
        if self.error_code != 0:
            self.fault_text = "ZXQ错误码 %d" % self.error_code
            self.state = proto.HsfValveState.Fault
            self.text = self.fault_text
        else:
            # 错误码回 0 → 清文字（设备侧故障已复位，见类注释）。
            self.fault_text = ""
            # 到位收口：|pos - 在途目标| ≤ 0.5% → 命令完成，不再计时。
            if self._cmd_active and self._cmd_target is not None \
                    and abs(self.pos_pct - self._cmd_target) <= self.ARRIVED_EPS:
                self._cmd_active = False
            moving = (self.target_pct >= 0.0
                      and abs(self.pos_pct - self.target_pct)
                      > self.ARRIVED_EPS)
            if moving:
                self.state = proto.HsfValveState.Moving
                self.text = ""
            elif self.pos_pct <= 0.5:
                self.state = proto.HsfValveState.Closed
                self.text = ""
            elif self.pos_pct >= 99.5:
                self.state = proto.HsfValveState.Open
                self.text = ""
            else:
                # 停在中间位：状态仍算"开位"（开度在键里给，客户端自显），
                # text 说明中间位百分比（SmartValve 同款口径）。
                self.state = proto.HsfValveState.Open
                self.text = "中间位 %.1f%%" % self.pos_pct

        # ---- 命令跟踪：超时写 1999（停到 0%）+ 判故障 ----
        # [2026-12-15 实锅] 错误码故障期间**冻结在途命令计时**：阀报故障
        # （如过载/到位异常）时本来就动不了，故障挂着命令计时照走 ⇒ 20s
        # 一到必触发超时 ⇒ stop() 写 1999 把阀关到 0（现场复述"阀自己
        # 关到 0"）。口径改为：故障只置状态+文字（阀保持原位，等自愈），
        # 命令计时暂停（_cmd_at 顺延）；错误码回 0 后阀继续走完剩余行程；
        # 只有**无故障状态下**的真实超时才停到 0。faultStop=False 时 app
        # 层不停泵/模式（已另路），设备层这一步是独立的。
        if self.error_code != 0 and self._cmd_active:
            # 故障拍：顺延下发时刻，让超时判定"看不见"故障期。
            self._cmd_at = now_ms
        elif (self._cmd_active and self._cmd_target is not None
                and (now_ms - self._cmd_at) > self.move_timeout_ms):
            # [先取目标再 stop] stop() 自己会清 _cmd_target，日志要在
            # 清掉之前把"卡在哪个目标"取出来（SmartValve 同款顺序）。
            timed_out_target = self._cmd_target
            ok, err = await self.stop()
            self._cmd_active = False
            self.state = proto.HsfValveState.Fault
            self.text = "动作超时（未到位）"
            self.fault_text = self.text
            self._log("%s：动作超时（目标 %.1f%% 当前 %.1f%%）已下发停止%s"
                      % (self.name, timed_out_target, self.pos_pct,
                         "" if ok else "（失败：%s）" % err))
            self._cmd_target = None

        # ---- 成功收口 ----
        self._fail_streak = 0
        self.online = True
        self.last_ok_ms = now_ms
        self.last_error = ""

    # ---- 控制 ----
    async def set_position(self, pos_pct):
        """下发目标开度（先 FC06 写 0x0000=1 切远程，再写 0x0002）。

        :returns: (ok, err)。成功记在途命令（超时判据启动）并清旧故障；
                  切远程或写目标失败返回 (False, 错误文字)，不动命令跟踪。
        """
        try:
            pos = max(0.0, min(100.0, float(pos_pct)))
        except (TypeError, ValueError):
            return False, "开度不合法：%r" % (pos_pct,)
        master = self._master_get()
        # [省帧：已在远程就不写 0x0000] 2026-12-09。poll 每拍读到的远程位
        # 缓存在 _remote_on：确已在远程 ⇒ 跳过这一帧（路 B 9600 少一帧
        # = 少 ~200ms 排队）；本地 / 从未 poll 过（未知）⇒ 照写，fail-closed
        # （本地模式下写目标会被设备忽略，不能装"下发成功"）。
        if not (self._remote_known and self._remote_on):
            # [priority] 控制帧插队（2026-12-09）：不等后台轮询一整圈。
            try:
                await master.write_single(6, self.REG_REMOTE, self.REMOTE_ON,
                                          unit=self.unit_id, priority=True)
            except modbus.ModbusError as exc:
                return False, "切远程失败：%s" % exc
            # 写成功后本台确已远程，后续同拍内不必再写。
            self._remote_known = True
            self._remote_on = True
        raw = self.POS_BASE + int(round(pos * 10.0))
        # [priority] 控制帧插队（2026-12-09）：不等后台轮询一整圈。
        try:
            await master.write_single(6, self.REG_TARGET, raw,
                                      unit=self.unit_id, priority=True)
        except modbus.ModbusError as exc:
            return False, "下发失败：%s" % exc
        self._cmd_target = pos
        self._cmd_at = int(time.monotonic() * 1000)
        self._cmd_active = True
        self.target_pct = pos
        # [故障在身不降级 2026-12-09] faultStop 全停走本方法（set_regulator
        # → set_position(0)）；设备故障未清时把 state 降成 Moving 会让报警
        # 边沿误判"故障消失"（基线翻 False）→ 下一拍真 Fault 再报 ⇒ 双报
        # （C13 实测竞态：写帧排队时长决定偶发/必现）。故障着就该显示故障；
        # 故障回 0 后下一拍 poll 自然恢复动作态。
        if self.error_code == 0:
            # [下一次 set_position 清超时] 重新计时：旧超时文字一并清掉。
            self.fault_text = ""
            self.text = ""
            self.state = proto.HsfValveState.Moving
        self._log("%s：下发目标开度 %.1f%%（raw=%d）"
                  % (self.name, pos, raw))
        return True, ""

    async def stop(self):
        """立即停止（FC06 写 1999 = 0% 目标——ZXQ 的停止就是"走回全关"）。"""
        master = self._master_get()
        try:
            await master.write_single(6, self.REG_TARGET, self.POS_BASE,
                                      unit=self.unit_id, priority=True)
        except modbus.ModbusError as exc:
            return False, "停止下发失败：%s" % exc
        self._cmd_active = False
        self._cmd_target = None
        self._log("%s：已下发停止（raw=%d）" % (self.name, self.POS_BASE))
        return True, ""

    # ---- 健康 ----
    def health(self, now_ms, stale_ms):
        if not self.enabled:
            return proto.HEALTH_OFFLINE, 0, False, "未配置"
        if not self.online:
            return proto.HEALTH_OFFLINE, 0, False, "从站失联"
        if now_ms - self.last_ok_ms > stale_ms:
            return proto.HEALTH_STALE, 0, True, "无有效数据"
        if self.state == proto.HsfValveState.Fault:
            return proto.HEALTH_FAULT, 0, True, (self.fault_text or "执行器故障")
        return proto.HEALTH_OK, 0, True, ""


# ============================================================================
#              加药系统：K24 流量计 + RS485 比例调节阀（2026-12-03）
# ============================================================================
# 协议口径（两份 PDF，逐条照做；键面/常量在 proto.py 加药节）：
#   · K24 加药流量计（3806312842K24 Modbus 协议）：Modbus-RTU 9600 8N1；
#     全 16 位字寄存器、**32 位量高字在前**（与 LD 电磁流量计的 float32
#     高字在前同拼法，_long32 同款）。
#   · RS485 比例调节阀（MODBUS RTU 协议 V1.3）：0x0001 目标位置、
#     0x0003 当前位置，0~9000 = 0~90.00°（变比 100）；0~90° 对应
#     0~100% 开度（pct = raw/90、raw = round(pct×90)）。
# 两台都挂路 B（9600）缺省站 7/8，bus/unit 由 cfg.dosing 配。

class DosingFlowMeter(object):
    """K24 加药流量计（Modbus-RTU 从站，全 16 位字寄存器）。

    [寄存器口径] 关键寄存器（全 16 位字；32 位量高字在前）：
        0x0009 计量值(2字) /1000    0x000B 班累(2字) /1000
        0x000D 总累(2字) /1000      0x000F 平均流速(2字) /100
        0x0011 单价(1字) /100       0x0012 单位(1字，码表见 proto)
        0x0013 系数(1字) /1000      0x0014 校正脉冲(1字)
        0x0015 时间戳(2字，Unix秒)  0x0017 瞬时流速(2字) /100
        0x0019 时间单位(1字：0=分钟 1=小时)
        产品/硬件/软件信息 0x0003/0x0005/0x0007 各 2 字（R）。
      产品信息 0x01142C01 → "K24-0114-2C01"（word0/word1 各 4 位十六进制，
      拼 "K24-%04X-%04X"）；硬件/软件按 8 位十六进制原样显示。

    [读法——分层轮询 2026-12-14] **每拍只读 1 帧** 0x0017×3（瞬时流速
    +保留+时间单位，快变量=活性判据）；慢变量主数据 0x0009×14（计量值/
    班累/总累/平均流速/单价/单位/系数/校正脉冲/时间戳）每
    SLOW_EVERY_POLLS 拍读一次（poll 500ms ⇒ 10s；历史入库 60s/拍，绰绰
    有余）；产品/硬件/软件 0x0003×6 **只在首拍（或 info 未加载）读
    一次**——失败下拍重试，不阻塞主数据。

    [为什么不再合并读/两帧都读 —— 2026-12-14 板端实锅] 2026-12-12 曾把
    两帧合并成一帧 0x0009×17"省一帧"，但 K24 固件处理 17 连读的响应
    **超过主站 400ms 超时** ⇒ 每拍首败无应答 + 重试第 2 次才成功 ≈ 每次
    占线 800ms+，而 poll_ms=500 ⇒ 这台把共享的 ttyS3@115200 **整条总线
    占死**：变频器 7 读组全被拖成超时重试（vfd-beat 一拍 50ms → 3.1s），
    全链路数据刷新变慢，stale=5s 的设备在阈值边缘反复翻转 ⇒ 报警表每
    分钟刷 74 条「设备离线/数据过期/已恢复正常」。A/B 实证：停用这台
    后 vfd-beat 立刻回落 50ms、告警归 0。**慢从站的占线时间 ∝ 每拍读量
    —— 共享总线上"读得少"比"读得巧"重要。**

    [在线判定] 连续 FAILS_TO_OFFLINE 拍失败才判离线，之前保留上一拍数据
    （同 SmartValve/TempHum 口径：RTU 下偶发一拍超时是常态，一失败就掉线
    会让健康表在「正常/失联」之间闪跳）。活性判据只看**每拍的流速帧**；
    慢变量帧失败保留旧值、不冒泡（只有从未成功过才按整拍失败计——
    不能把"没读到"说成 0）。

    [只读] 本类不提供写控制（不暴露清零/改单价——单价/单位等 R/W 寄存器
    属仪表标定参数，远程误写等于改表；需要时再开专用命令面）。
    """

    #: 主数据第一帧：0x0009 起 14 个寄存器（计量值/班累/总累/平均流速/
    #: 单价/单位/系数/校正脉冲/时间戳，0x0009~0x0016）。
    MAIN_ADDR = 0x0009
    MAIN_COUNT = 14
    #: 主数据第二帧：0x0017 起 3 个寄存器（瞬时流速 + 0x0018 保留 +
    #: 时间单位，0x0017~0x0019）。**每拍读这一帧**（快变量=活性判据）。
    TAIL_ADDR = 0x0017
    TAIL_COUNT = 3
    #: 信息区：0x0003 起 6 个寄存器（产品 0x0003×2 / 硬件 0x0005×2 /
    #: 软件 0x0007×2），首拍读一次。
    INFO_ADDR = 0x0003
    INFO_COUNT = 6
    #: 连续失败多少拍才判离线（采集周期 1000ms ⇒ 约 3s）。
    FAILS_TO_OFFLINE = 3
    #: [分层轮询 2026-12-14] 慢变量主数据（0x0009×14）每这么多拍读一次。
    #: poll_ms=500 ⇒ 10s。**5s 节奏（10 拍）实测否决**：10:45 部署 10 拍
    #: 版后 35 秒整条路A又被占死（vfd-beat 3.1s、全站翻转、重试也失败
    #: 无 rtu-retry 日志），停用站7 立即恢复——14 连读上一发还没消化完
    #: 又来一发，K24 固件被拖入超时恶性循环；10s 节奏下 18 分钟全程干净
    #: （对照进程 6030）。历史入库 60s/拍，10s 刷新足够。**不再一帧连读
    #: 0x0009×17**——那正是 2026-12-14 板端把整条路A占死的根因（见类
    #: 注释「为什么不再合并读」）。
    SLOW_EVERY_POLLS = 20

    def __init__(self, master_factory, unit_id, bus="b", name="加药流量计",
                 log=None):
        self._master_factory = master_factory
        self._master = None
        self.unit_id = unit_id
        #: 挂哪条 485（"a"/"b"；装配处从 cfg 条目传来，非法回落 "b"）。
        self.bus = bus if bus in ("a", "b") else "b"
        self.name = name
        self._log = log or (lambda msg: None)
        # ---- 工程值（上一拍快照）----
        self.instant = 0.0        #: 瞬时流速（0x0017 /100）
        self.avg = 0.0            #: 平均流速（0x000F /100）
        self.dose = 0.0           #: 计量值（0x0009 /1000）
        self.shift_total = 0.0    #: 班累（0x000B /1000）
        self.grand_total = 0.0    #: 总累（0x000D /1000）
        self.price = 0.0          #: 单价（0x0011 /100）
        self.unit_code = 0        #: 单位码（0x0012）
        self.coefficient = 0.0    #: 系数（0x0013 /1000）
        self.pulse = 0            #: 校正脉冲（0x0014）
        self.timestamp = 0        #: 时间戳（0x0015，Unix 秒）
        self.time_unit = 0        #: 时间单位（0x0019：0=分钟 1=小时）
        # ---- 设备信息（首拍读一次；未读到保持空串 ⇒ 快照缺键）----
        self.product = ""
        self.hardware = ""
        self.software = ""
        # ---- 通讯状态 ----
        self.enabled = True       #: 装配处与 cfg 条目同步（停用只门控轮询）
        self.online = False
        self.last_ok_ms = 0
        self.last_error = ""
        self._fail_streak = 0
        #: [分层轮询 2026-12-14] 拍计数（驱动慢变量帧的「每 N 拍读一次」）
        #: 与主数据帧「是否成功过」——没成功过时主数据失败按整拍失败计
        #: （快照不能把"没读到"说成 0），成功过之后失败保留旧值不冒泡。
        self._slow_tick = 0
        self._main_ok = False
        self._slow_fail_logged = False
        # ---- 响应耗时标定（2026-12-14，见 _latency_report）----
        self._latency = {}        #: 桶名 → [ms, ...]（打印后清空）
        self._lat_next = 0        #: 下次打印时刻（首拍对齐 +30s）

    # ---- 连接 ----
    def _master_get(self):
        if self._master is None:
            self._master = self._master_factory()
            # [响应耗时标定 2026-12-14] 真 master（RtuMaster）挂耗时钩子
            # ——本从站每笔事务的实测耗时喂给 _on_latency（按帧分类：
            # 流速/慢变/信息），每 30s 打一行汇总；master 层另有全站
            # [rtu-latency] 汇总（modbus.LatencyWindow）。假/sim master
            # 没有该属性，getattr 守卫跳过。
            if hasattr(self._master, "latency_hook"):
                self._master.latency_hook = self._on_latency
        return self._master

    #: 耗时桶：寄存器地址 → 展示名（流速帧/慢变量帧/信息区）。
    _LAT_BUCKETS = ((0x0017, "流速"), (0x0009, "慢变"), (0x0003, "信息"))

    def _on_latency(self, unit, addr, elapsed_s):
        """master 耗时钩子：只收本从站样本（共享 master 上别的站忽略）。"""
        if unit != self.unit_id:
            return
        ms = float(elapsed_s) * 1000.0
        for base, name in self._LAT_BUCKETS:
            if addr == base:
                self._latency.setdefault(name, []).append(ms)
                return

    def _latency_report(self, now_ms):
        """每 30s 打一行实测耗时（P50/P95/max + 疑似超时截断个数）。

        [为什么] K24 偶发首败（>400ms 超时→重试成功）——把超时从 400ms
        标定成实测分布的稳妥值（用户口径：测出来后按这个时间直接用）。
        标定完成后此打点保留（30s 一行，无害），持续盯着该表的响应健康。
        """
        if now_ms < self._lat_next:
            return
        self._lat_next = now_ms + 30000
        parts = []
        for _base, name in self._LAT_BUCKETS:
            samples = self._latency.pop(name, None) or []
            if not samples:
                continue
            s = sorted(samples)
            n = len(s)
            p50 = s[int(n * 0.5)]
            p95 = s[min(n - 1, int(n * 0.95))]
            near_cap = sum(1 for v in s if v >= 380.0)
            parts.append("%s n=%d P50=%.0fms P95=%.0fms max=%.0fms"
                         " ≥380ms:%d" % (name, n, p50, p95, s[-1],
                                         near_cap))
        if parts:
            self._log("[k24-latency] %s" % "  ".join(parts))

    async def close(self):
        await close_master(self._master)
        self._master = None

    # ---- 32 位拼装（高字在前；FlowMeter._long32 同款）----
    @staticmethod
    def _long32(hi, lo):
        """两个 uint16（高字在前）→ uint32。"""
        return ((int(hi) & 0xFFFF) << 16) | (int(lo) & 0xFFFF)

    @staticmethod
    def _info_text(word0, word1):
        """信息区两个字 → 显示文字。

        产品信息示例 0x0114/0x2C01 → "K24-0114-2C01"；硬件/软件信息按
        8 位十六进制原样（两字直接拼）。
        """
        return "%04X%04X" % (int(word0) & 0xFFFF, int(word1) & 0xFFFF)

    def _decode_info(self, vals):
        """0x0003×6 → 产品/硬件/软件三行。

        产品信息示例 0x0114/0x2C01 → "K24-0114-2C01"（word0/word1 各 4 位
        十六进制，中间连字符）；硬件/软件按 8 位十六进制原样（两字直拼）。
        """
        if len(vals) < self.INFO_COUNT:
            return
        self.product = "K24-%04X-%04X" % (int(vals[0]) & 0xFFFF,
                                          int(vals[1]) & 0xFFFF)
        self.hardware = self._info_text(vals[2], vals[3])
        self.software = self._info_text(vals[4], vals[5])

    # ---- 采集 ----
    async def _read_main(self, master):
        """读慢变量主数据 0x0009×14 并解码（分层轮询的低频腿）。

        [失败语义] 成功过（_main_ok）之后失败只保留旧值、限频记一行，
        **不冒泡**——活性判据是每拍的流速帧，慢变量一拍读不到不该把设备
        打成离线。从未成功过则抛给调用方按整拍失败计（快照不能把
        "没读到"说成 0）。
        [retries=0 2026-12-14] 慢变量帧失败**不重试**——共享总线 105%
        超饱和的尖峰来源就是它：慢态偶发超时走「400ms 超时 + 400ms 重试
        + 冷却」≈ 单拍 800ms 占用（poll-plan 的 dur EWMA 被拉到 677ms）。
        数据 20 拍（SLOW_EVERY_POLLS）后下一轮自然补上，无感；失败保留
        旧值的语义不变。
        """
        vals = await master.read(3, self.MAIN_ADDR, self.MAIN_COUNT,
                                 unit=self.unit_id, retries=0)
        if len(vals) < self.MAIN_COUNT:
            raise modbus.ModbusError(
                "主数据读回不足（%d/%d）" % (len(vals), self.MAIN_COUNT))
        v = vals
        self.dose = self._long32(v[0], v[1]) / 1000.0          # 0x0009 ×2
        self.shift_total = self._long32(v[2], v[3]) / 1000.0   # 0x000B ×2
        self.grand_total = self._long32(v[4], v[5]) / 1000.0   # 0x000D ×2
        self.avg = self._long32(v[6], v[7]) / 100.0            # 0x000F ×2
        self.price = (int(v[8]) & 0xFFFF) / 100.0              # 0x0011
        self.unit_code = int(v[9]) & 0xFFFF                    # 0x0012
        self.coefficient = (int(v[10]) & 0xFFFF) / 1000.0      # 0x0013
        self.pulse = int(v[11]) & 0xFFFF                       # 0x0014
        self.timestamp = self._long32(v[12], v[13])            # 0x0015 ×2
        self._main_ok = True
        self._slow_fail_logged = False

    async def poll(self, now_ms):
        """读一拍（分层轮询 2026-12-14）：

        · **每拍**：0x0017×3 流速帧（快变量）——失败按整拍失败计；
        · **每 SLOW_EVERY_POLLS 拍**（首拍必读）：0x0009×14 主数据
          （慢变量）——成功过之后失败保留旧值、不冒泡；
        · **首拍/未加载**：0x0003×6 信息区——失败下拍重试，不冒泡。

        [为什么] K24 固件处理 17 连读 >400ms ⇒ 每拍首败+重试 ≈ 800ms+
        占线，poll 500ms 直接把共享总线占死（2026-12-14 板端实锅，见类
        注释）。每拍只发 9 字节应答的小帧，占线降一个量级；慢变量 10~20s
        刷一次对累计/参数展示足够（历史入库 60s/拍）。
        """
        master = self._master_get()
        self._slow_tick += 1
        try:
            t = await master.read(3, self.TAIL_ADDR, self.TAIL_COUNT,
                                  unit=self.unit_id)
        except modbus.ModbusError as exc:
            self._fail_streak += 1
            self.last_error = str(exc)
            if self._fail_streak >= self.FAILS_TO_OFFLINE:
                self.online = False
            raise
        if len(t) < self.TAIL_COUNT:
            self._fail_streak += 1
            self.last_error = "流速读回不足（%d/%d）" % (len(t),
                                                        self.TAIL_COUNT)
            if self._fail_streak >= self.FAILS_TO_OFFLINE:
                self.online = False
            raise modbus.ModbusError(self.last_error)
        # [0x0017~0x0019 三字] 寄存器表是**紧凑排布**（每个 2 字量占两个
        # 连续地址：0x0015 时间戳×2 → 0x0017 瞬时流速×2 → 0x0019 时间
        # 单位）：t[0]=流速高字、t[1]=流速低字（"0x0018 忽略"按低字随
        # 拼装口径理解，不再单独解读）、t[2]=0x0019 时间单位。
        self.instant = self._long32(t[0], t[1]) / 100.0      # 0x0017 ×2
        self.time_unit = int(t[2]) & 0xFFFF                  # 0x0019
        # ---- 慢变量腿：首拍必读，之后每 N 拍一次 ----
        if self._slow_tick == 1 or (self._slow_tick % self.SLOW_EVERY_POLLS
                                    == 0):
            try:
                await self._read_main(master)
            except modbus.ModbusError as exc:
                if not self._main_ok:
                    # 从未成功过：按整拍失败计（不能把"没读到"报成 0）。
                    self._fail_streak += 1
                    self.last_error = "主数据 %s" % exc
                    if self._fail_streak >= self.FAILS_TO_OFFLINE:
                        self.online = False
                    raise
                # 成功过：保留旧值，限频记一行（10s 一轮，不刷屏）。
                self.last_error = str(exc)
                if not self._slow_fail_logged:
                    self._slow_fail_logged = True
                    self._log("%s 慢变量读失败（保留旧值，下轮重试）：%s"
                              % (self.name, exc))
        # 信息区只在首拍（或尚未加载成功）读一次；失败不冒泡（下拍重试）。
        if not (self.product and self.hardware and self.software):
            try:
                info_vals = await master.read(3, self.INFO_ADDR,
                                              self.INFO_COUNT,
                                              unit=self.unit_id)
                self._decode_info(info_vals)
            except modbus.ModbusError as exc:
                self._log("%s 设备信息读取失败（下拍重试）：%s"
                          % (self.name, exc))
        # ---- 成功收口（以每拍的流速帧为准）----
        self._fail_streak = 0
        self.online = True
        self.last_ok_ms = now_ms
        self.last_error = ""
        self._latency_report(now_ms)

    # ---- 健康 ----
    def health(self, now_ms, stale_ms):
        if not self.enabled:
            return proto.HEALTH_OFFLINE, 0, False, "未配置"
        if not self.online:
            return proto.HEALTH_OFFLINE, 0, False, "从站失联"
        if now_ms - self.last_ok_ms > stale_ms:
            return proto.HEALTH_STALE, 0, True, "无有效数据"
        return proto.HEALTH_OK, 0, True, ""

    # ---- 参数写入（2026-12-04；PDF §4.2 写命令，真机已逐项验证）----
    # [为什么放设备类] 写寄存器与读同一条 RTU 链路（同 master 同锁），
    # 采集循环在跑时并发写由 master 的 _lock 串行化；工程换算（/100、
    # /1000）与寄存器布局知识都在本类，装配层只传工程值。
    # [写后同步] 写成功的字段立即更新本地工程值 ⇒ 下一拍 poll 会用真机
    # 读数覆盖（同值），快照/界面无需等一轮。

    async def write_price(self, price):
        """写单价（元；寄存器 /100，0x0011 FC06）。

        [真机行为 2026-12-04 实测] 这台 K24 的单价寄存器**写不进去**：
        FC06 回显成功但回读恒 0（写 500/250/0 三个值都一样；同一时序下
        0x0014 脉冲寄存器写→回读一致 ⇒ 链路没问题，是设备把单价锁了
        ——疑似面板参数锁/出厂固定）。写后现读回显机制照常工作：界面
        上单价显示回读值（0），操作员能看出"没写上"。保留本 API（别的
        台/固件可能可写），但界面文案注明「以回读为准」。
        """
        raw = int(round(float(price) * 100))
        if not 0 <= raw <= 0xFFFF:
            raise ValueError("单价超范围（0~655.35）")
        master = self._master_get()
        await master.write_single(6, 0x0011, raw, unit=self.unit_id)
        self.price = raw / 100.0

    async def write_unit_code(self, unit_code):
        """写单位码（0x0012 FC06；码表见 proto.DOSING_FLOW_UNIT_TEXT）。"""
        code = int(unit_code)
        if code not in proto.DOSING_FLOW_UNIT_TEXT:
            raise ValueError("未知单位码 %d" % code)
        master = self._master_get()
        await master.write_single(6, 0x0012, code, unit=self.unit_id)
        self.unit_code = code

    async def write_coefficient(self, coefficient):
        """写系数（寄存器 /1000，0x0013 FC06；PDF 系数表 980~2000）。"""
        raw = int(round(float(coefficient) * 1000))
        if not 1 <= raw <= 0xFFFF:
            raise ValueError("系数超范围（0.001~65.535）")
        master = self._master_get()
        await master.write_single(6, 0x0013, raw, unit=self.unit_id)
        self.coefficient = raw / 1000.0

    async def write_pulse(self, pulse):
        """写校正脉冲（0x0014 FC06，整数）。"""
        raw = int(pulse)
        if not 0 <= raw <= 0xFFFF:
            raise ValueError("校正脉冲超范围（0~65535）")
        master = self._master_get()
        await master.write_single(6, 0x0014, raw, unit=self.unit_id)
        self.pulse = raw

    async def write_time_unit(self, time_unit):
        """写时间单位（0x0019 FC06；0=分钟 1=小时）。"""
        code = int(time_unit)
        if code not in (0, 1):
            raise ValueError("时间单位只能是 0（分钟）或 1（小时）")
        master = self._master_get()
        await master.write_single(6, 0x0019, code, unit=self.unit_id)
        self.time_unit = code

    async def write_time(self, unix_ts=None):
        """校时：写时间戳（0x0015 FC16 连写 2 字；PDF §4.2.2.2）。

        :param unix_ts: Unix 秒；None = 服务端当前时间（校时就是用它）。
        [真机验证 2026-12-04] 写→回读差 0 秒。
        """
        ts = int(time.time() if unix_ts is None else unix_ts)
        if not 0 <= ts <= 0xFFFFFFFF:
            raise ValueError("时间戳超范围")
        master = self._master_get()
        await master.write_registers(0x0015, [(ts >> 16) & 0xFFFF,
                                              ts & 0xFFFF],
                                     unit=self.unit_id)
        self.timestamp = ts

    async def clear_total(self):
        """总累清零（0x000D FC06 写任意值即清；PDF §4.2.1.6）。

        [危险操作] 清的是**总累计**（班累/计量值不受影响）；调用方
        （协议层）必须二次确认后才落到这里。
        """
        master = self._master_get()
        await master.write_single(6, 0x000D, 0, unit=self.unit_id)
        self.grand_total = 0.0


class DosingValve(object):
    """RS485 比例调节阀（Modbus-RTU，0~90° 角度控制）。

    [协议口径] MODBUS RTU 协议 V1.3：Modbus-RTU 9600 8N1；
        0x0001 = 目标位置（0~9000，9000 = 90.00°）；
        0x0003 = 当前位置（0~9000，变比 100）。
    0~90° 对应 0~100% 开度：pct = raw / 90.0；raw = round(pct × 90)。

    [为什么没有停止命令] 协议无显式停止命令 ⇒ 超时判故障时把**目标写回
    当前位置**并标故障（使电机停在原地不再顶目标）；下一次 set_position
    清超时（重新计时，与 SmartValve 口径一致——那里写 1000 停止，这里
    按协议补"目标=当前位置"的等价动作）。

    [状态判定] |pos-target|>ARRIVE_TOL_PCT（%）或超时 ⇒ Moving/Fault；
    否则按开度：≤0.5% Closed / ≥99.5% Open / 中间位 Open 带 text（与
    SmartValve 状态面同构，客户端复用 HsfValveState 渲染）。

    [为什么 ARRIVE_TOL_PCT = 3.0] 现场这台比例阀（2026-12-07 COM17 实测）
    下发 25°（≈27.8%）后稳态停在 22.8°（≈25.3%），偏差约 2.5 个百分点
    ——阀体机械死区/标定使然，不是没到位。旧的 0.5% 判据会一直判"动作中"
    直到 20s 超时误报故障。放宽到 3%（≈2.7°）容纳该稳态偏差；Closed/
    Open 的物理阈值（0.5%/99.5%）不受影响。
    """

    #: FC06 写目标位置的寄存器地址。
    REG_TARGET = 0x0001
    #: FC03 读当前位置的寄存器地址（1 个字，0~9000）。
    REG_CURRENT = 0x0003
    #: 满量程原始值（9000 = 90.00°）。
    RAW_FULL = 9000
    #: 到位判定容差（百分点）：|pos_pct - 目标| ≤ 此值视为到位。
    #: 容纳现场比例阀的机械稳态偏差（见类注释），勿与 Closed/Open 物理阈值混用。
    ARRIVE_TOL_PCT = 3.0
    #: 连续失败多少拍才判离线（采集周期 1000ms ⇒ 约 3s）。
    FAILS_TO_OFFLINE = 3

    def __init__(self, master_factory, unit_id, bus="b", name="加药调节阀",
                 move_timeout_ms=20000, log=None, poll_ms=1000):
        self._master_factory = master_factory
        self._master = None
        self.unit_id = unit_id
        self.bus = bus if bus in ("a", "b") else "b"
        self.name = name
        #: 本台的 485 轮询周期（毫秒；装配处从 cfg 传来；远程 collect SET
        #: 成功后同步本属性 ⇒ 轮询循环 period_dev_attr 每拍重读，下拍生效）。
        self.poll_ms = proto.DOSING_POLL_MS_DEF if not isinstance(
            poll_ms, int) or isinstance(poll_ms, bool) or poll_ms <= 0 \
            else poll_ms
        #: 动作超时（毫秒）：下发目标后超时仍未到位 ⇒ 目标写回当前位置 +
        #: 判故障。真机行程按阀体规格，20s 与电磁阀两倍余量同口径。
        self.move_timeout_ms = max(1000, int(move_timeout_ms))
        self._log = log or (lambda msg: None)
        # ---- 工程值（上一拍快照）----
        self.raw = 0              #: 当前位置原始值（0..9000）
        self.pos_pct = 0.0        #: 当前开度（% 0..100，raw/90）
        self.pos_deg = 0.0        #: 当前角度（° 0..90，raw/100）
        self.target_pct = -1.0    #: 目标开度（%；-1 = 未知/无目标）
        self.target_deg = -1.0    #: 目标角度（°；-1 = 未知/无目标）
        self.state = proto.HsfValveState.Unknown
        self.fault_text = ""
        self.text = ""
        # ---- 通讯状态 ----
        self.enabled = True       #: 装配处与 cfg 条目同步
        self.online = False
        self.last_ok_ms = 0
        self.last_error = ""
        self._fail_streak = 0
        # ---- 命令跟踪（超时判据）----
        self._cmd_target = None   #: 在途目标（%；None=无在途命令）
        self._cmd_at = 0          #: 下发时刻（monotonic 毫秒）
        self._cmd_active = False  #: 是否有在途命令要判超时
        self._timed_out = False   #: 超时已判（下一次 set_position 清）

    # ---- 连接 ----
    def _master_get(self):
        if self._master is None:
            self._master = self._master_factory()
        return self._master

    async def close(self):
        await close_master(self._master)
        self._master = None

    # ---- 换算 ----
    @classmethod
    def raw_of(cls, pos_pct):
        """开度 % → 原始位置（raw = round(pct × 90)，夹 0..100%）。"""
        pct = max(0.0, min(100.0, float(pos_pct)))
        return int(round(pct * 90.0))

    @classmethod
    def pct_of(cls, raw):
        """原始位置 → 开度 %（raw/90，夹 0..100）。"""
        return max(0.0, min(100.0, int(raw) / 90.0))

    # ---- 采集 ----
    async def poll(self, now_ms, priority=False):
        """读一拍：FC03 读 0x0003×1 → 当前位置；状态判定 + 命令超时收口。

        :param priority: 控制帧插队（2026-12-09）——read_fresh 现读传 True。
        

        [虚拟模型墙钟推进] 行程按真实时间走（master.advance_ms 推进
        wants_poll_clock 模型；SmartValve.poll 同款；真 master 没有该方法，
        getattr 跳过）。
        """
        master = self._master_get()
        advance_ms = getattr(master, "advance_ms", None)
        if advance_ms is not None:
            advance_ms(now_ms)
        try:
            vals = await master.read(3, self.REG_CURRENT, 1,
                                     unit=self.unit_id, priority=priority)
        except modbus.ModbusError as exc:
            self._fail_streak += 1
            self.last_error = str(exc)
            if self._fail_streak >= self.FAILS_TO_OFFLINE:
                self.online = False
            raise
        if not vals:
            self._fail_streak += 1
            self.last_error = "位置读回为空"
            raise modbus.ModbusError(self.last_error)
        self.raw = int(vals[0]) & 0xFFFF
        self.pos_pct = self.pct_of(self.raw)
        self.pos_deg = self.raw / 100.0

        # ---- 命令跟踪：到位收口 / 超时判故障 ----
        if self._cmd_active and self._cmd_target is not None \
                and abs(self.pos_pct - self._cmd_target) <= self.ARRIVE_TOL_PCT:
            self._cmd_active = False       # 已到位，不再计时
        if (self._cmd_active and self._cmd_target is not None
                and (now_ms - self._cmd_at) > self.move_timeout_ms):
            # [无显式停止命令] 超时把**目标写回当前位置**（电机停在原地，
            # 不再被旧目标拉着走）+ 判故障；目标取值要在清 _cmd_target
            # 之前（SmartValve 实锅同款顺序）。
            timed_out_target = self._cmd_target
            try:
                await master.write_single(6, self.REG_TARGET,
                                          int(self.raw), unit=self.unit_id,
                                          priority=True)
                ok, err = True, ""
            except modbus.ModbusError as exc:
                ok, err = False, str(exc)
            self._cmd_active = False
            self._cmd_target = None
            self._timed_out = True
            # [目标=当前位置] 写回动作的语义就是"目标改成现在的位置"⇒ 快照
            # 的 target/targetDeg 同步成当前位置（不把旧目标挂在那里骗人）。
            self.target_pct = self.pos_pct
            self.target_deg = self.raw / 100.0
            self.state = proto.HsfValveState.Fault
            self.fault_text = "动作超时（未到位）"
            self.text = self.fault_text
            self._log("%s：动作超时（目标 %.1f%% 当前 %.1f%%）已写回当前位置%s"
                      % (self.name, timed_out_target, self.pos_pct,
                         "" if ok else "（失败：%s）" % err))

        # ---- 状态判定（故障 > 动作中 > 到位）----
        if self._timed_out:
            pass                          # 超时态已定（上面刚判），不再覆盖
        elif self._cmd_active and self._cmd_target is not None \
                and abs(self.pos_pct - self._cmd_target) > self.ARRIVE_TOL_PCT:
            self.state = proto.HsfValveState.Moving
            self.text = ""
        elif self.pos_pct <= 0.5:
            self.state = proto.HsfValveState.Closed
            self.text = ""
        elif self.pos_pct >= 99.5:
            self.state = proto.HsfValveState.Open
            self.text = ""
        else:
            # 停在中间位：状态算"开位"，text 说明中间位百分比。
            self.state = proto.HsfValveState.Open
            self.text = "中间位 %.1f%%" % self.pos_pct

        # ---- 成功收口 ----
        self._fail_streak = 0
        self.online = True
        self.last_ok_ms = now_ms
        self.last_error = ""

    # ---- 控制 ----
    async def set_position(self, pos_pct):
        """下发目标开度（FC06 写 0x0001，raw = round(pct × 90)）。

        :returns: (ok, err)。成功记在途命令（超时判据启动）并清旧超时；
                  失败返回 (False, 错误文字)，不动命令跟踪。
        """
        try:
            pos = max(0.0, min(100.0, float(pos_pct)))
        except (TypeError, ValueError):
            return False, "开度不合法：%r" % (pos_pct,)
        master = self._master_get()
        raw = self.raw_of(pos)
        # [priority] 控制帧插队（2026-12-09）：不等后台轮询一整圈。
        try:
            await master.write_single(6, self.REG_TARGET, raw,
                                      unit=self.unit_id, priority=True)
        except modbus.ModbusError as exc:
            return False, "下发失败：%s" % exc
        self._cmd_target = pos
        self._cmd_at = int(time.monotonic() * 1000)
        self._cmd_active = True
        self._timed_out = False            # 下一次 set_position 清超时
        self.target_pct = pos
        self.target_deg = raw / 100.0
                # [故障在身不降级 2026-12-09] faultStop 全停走本方法（set_regulator
        # → set_position(0)）；设备故障未清时把 state 降成 Moving 会让报警
        # 边沿误判"故障消失"（基线翻 False）→ 下一拍真 Fault 再报 ⇒ 双报
        # （C13 实测竞态：写帧排队时长决定偶发/必现）。故障着就该显示故障；
        # 故障回 0 后下一拍 poll 自然恢复动作态。
        # [守卫撤除 2026-12-09] Dosing 的 Fault 只来自动作超时（无持续
        # 故障寄存器）：超时被本方法清掉后 pos 朝新目标走，不会再回
        # Fault ⇒ 无 ZXQ 那种双报竞态；而「下一次 set_position 清超时」
        # 是既有口径（B4h），守卫反而误伤。
        self.fault_text = ""
        self.text = ""
        self.state = proto.HsfValveState.Moving
        self._log("%s：下发目标开度 %.1f%%（raw=%d）" % (self.name, pos, raw))
        return True, ""

    # ---- 健康 ----
    def health(self, now_ms, stale_ms):
        if not self.enabled:
            return proto.HEALTH_OFFLINE, 0, False, "未配置"
        if not self.online:
            return proto.HEALTH_OFFLINE, 0, False, "从站失联"
        if now_ms - self.last_ok_ms > stale_ms:
            return proto.HEALTH_STALE, 0, True, "无有效数据"
        if self.state == proto.HsfValveState.Fault:
            return proto.HEALTH_FAULT, 0, True, (self.fault_text or "调节阀故障")
        return proto.HEALTH_OK, 0, True, ""


class DosingPump(object):
    """雷德西浦电磁计量泵（Modbus-RTU，路 A 115200-N-8-1，站号缺省 9）。

    [协议口径] 厂家说明书 V03（截图已核实）：FC03 读 / FC06 写，CRC16(A001)，
    16 位寄存器。命令间隔 >20ms（master 已有站间 gap，本类不再加）。

    寄存器：
      0x0000 站号   R/W 1~250      -> 新设备固定站号 9（cfg 可改）
      0x0001 波特率 R/W 1=9600/2=19200/3=115200
      0x0002 运行频率 R/W 1~180    -> **180=100%（2026-12-14 用户拍板）**。
                                     [口径演变] 厂家说明书 V03 曾说 1~200
                                     （200=100%），板上受控写实测：写 200
                                     固件钳到 180（回显 00b4）⇒ 实际满量程
                                     就是 180，用户确认按 180=100% 口径。
      0x0003 泵使能   R/W 0=停 1=工作

    [换算] duty_pct = raw / 1.8（0~100%，180=100%）；写时
    raw = clamp(round(pct*1.8),1,180)，在设备类内部先钳位（fail-closed），
    不把超限值发给总线。pct_factor 系数在此基础上修正（见 raw_of/pct_of）。

    [在线判定] 连续 FAILS_TO_OFFLINE(3) 拍失败才判离线，之前保留上一拍数据。
    """

    #: FC03 读 0x0002×2（频率+使能）一帧。
    REG_DUTY = 0x0002
    REG_ENABLE = 0x0003
    #: 频率满量程原始值（180=100%；2026-12-14 用户拍板，原厂家口径 200
    #: 实测被固件钳到 180 ⇒ 满量程就是 180）。RAW_MAX 与它合并（下发
    #: 钳位、换算基数同一个值，UI 滑块上限同步 100%）。
    RAW_FULL = 180
    #: 连续失败多少拍才判离线（采集周期 1000ms ⇒ 约 3s）。
    FAILS_TO_OFFLINE = 3

    def __init__(self, master_factory, unit_id, bus="a", name="加药计量泵",
                 log=None, poll_ms=1000, pct_factor=None):
        self._master_factory = master_factory
        self._master = None
        self.unit_id = int(unit_id)
        self.bus = bus if bus in ("a", "b") else "a"
        self.name = name
        self.poll_ms = proto.DOSING_POLL_MS_DEF if not isinstance(
            poll_ms, int) or isinstance(poll_ms, bool) or poll_ms <= 0 \
            else poll_ms
        # [百分比换算系数 2026-12-14] 厂家说 1~200 是百分比(200=100%)，但
        # 口径未必准 ⇒ 用系数修正：duty% = raw/200 * factor（读）、
        # raw = duty%/factor * 200（写）。默认 1.0 = 老行为，非法回缺省。
        # fail-closed：factor<=0 / 非数字 / 超范围一律回 1.0，绝不把 0
        # 或负数带进除法。
        try:
            _f = float(pct_factor)
        except (TypeError, ValueError):
            _f = proto.DOSING_PUMP_PCT_FACTOR_DEF
        if not (proto.DOSING_PUMP_PCT_FACTOR_MIN <= _f
                <= proto.DOSING_PUMP_PCT_FACTOR_MAX):
            _f = proto.DOSING_PUMP_PCT_FACTOR_DEF
        self.pct_factor = _f
        self._log = log or (lambda msg: None)
        # ---- 工程值（上一拍快照）----
        #: 运行频率百分比（0~100%，raw/1.8，180=100%）。
        self.duty_pct = 0.0
        #: 原始频率数（寄存器 0x0002 原值；主界面与百分比并排显示用）。
        self.freq_raw = 0
        #: 泵使能（bool；寄存器 0x0003）。
        self.running = False
        # ---- 通讯状态 ----
        self.enabled = True           #: 装配处与 cfg 条目同步
        self.online = False
        self.last_ok_ms = 0
        self.last_error = ""
        self._fail_streak = 0

    # ---- 连接 ----
    def _master_get(self):
        if self._master is None:
            self._master = self._master_factory()
        return self._master

    async def close(self):
        await close_master(self._master)
        self._master = None

    # ---- 换算 ----
    def raw_of(self, pct):
        """频率百分比 → 原始频率码。

        [系数 2026-12-14] raw = pct / factor * 1.8（180=100%），再
        clamp(1,180)。factor=1 时即满量程口径；factor>1 表示厂家百分比
        偏大（同样 pct 需要更小的 raw），与 pct_of 严格互逆。
        """
        try:
            # raw = pct / factor * (RAW_FULL/100) = pct/factor*1.8
            raw = int(round(float(pct) * (self.RAW_FULL / 100.0)
                            / self.pct_factor))
        except (TypeError, ValueError, ZeroDivisionError):
            raw = 1
        return max(1, min(self.RAW_FULL, raw))

    def pct_of(self, raw):
        """原始频率码 → 百分比（raw/180*100*factor，夹 0~100）。"""
        try:
            return max(0.0, min(100.0,
                                int(raw) / (self.RAW_FULL / 100.0)
                                * self.pct_factor))
        except (TypeError, ValueError):
            return 0.0

    # ---- 采集 ----
    async def poll(self, now_ms):
        """读一拍：FC03 读 0x0002×2 → 频率百分比 + 使能，状态收口。

        失败与 DosingValve 同口径：连续 FAILS_TO_OFFLINE 拍才判离线，
        失败沿调用链冒泡给 _poll_loop 记日志。
        """
        master = self._master_get()
        try:
            vals = await master.read(3, self.REG_DUTY, 2,
                                     unit=self.unit_id)
        except modbus.ModbusError as exc:
            self._fail_streak += 1
            self.last_error = str(exc)
            if self._fail_streak >= self.FAILS_TO_OFFLINE:
                self.online = False
            raise
        if not vals or len(vals) < 2:
            self._fail_streak += 1
            self.last_error = "频率/使能读回为空"
            raise modbus.ModbusError(self.last_error)
        self.duty_pct = self.pct_of(vals[0])
        self.freq_raw = int(vals[0])
        self.running = bool(int(vals[1]))
        self._fail_streak = 0
        self.online = True
        self.last_ok_ms = now_ms
        self.last_error = ""

    # ---- 控制 ----
    async def set_frequency_pct(self, pct):
        """下发运行频率百分比（FC06 写 0x0002，
        raw=clamp(round(pct*1.8),1,180)，180=100%）。

        超限值在设备类内部先钳位（fail-closed），不把越界值发到总线。
        :returns: (ok, err)
        """
        raw = self.raw_of(pct)
        master = self._master_get()
        try:
            await master.write_single(6, self.REG_DUTY, raw,
                                      unit=self.unit_id, priority=True)
        except modbus.ModbusError as exc:
            return False, "下发频率失败：%s" % exc
        # [回读即真相] 写成功按 raw 更新工程值（下一拍 poll 再真回读校正）。
        self.duty_pct = self.pct_of(raw)
        self.freq_raw = raw
        return True, ""

    async def set_running(self, on):
        """下发泵使能（FC06 写 0x0003=1/0）；回读值相同则跳过写（幂等）。

        :returns: (ok, err)
        """
        want = bool(on)
        if self.running == want:
            return True, ""
        master = self._master_get()
        try:
            await master.write_single(6, self.REG_ENABLE, 1 if want else 0,
                                      unit=self.unit_id, priority=True)
        except modbus.ModbusError as exc:
            return False, "下发使能失败：%s" % exc
        self.running = want
        return True, ""

    # ---- 健康 ----
    def health(self, now_ms, stale_ms):
        if not self.enabled:
            return proto.HEALTH_OFFLINE, 0, False, "未配置"
        if not self.online:
            return proto.HEALTH_OFFLINE, 0, False, "从站失联"
        if now_ms - self.last_ok_ms > stale_ms:
            return proto.HEALTH_STALE, 0, True, "无有效数据"
        return proto.HEALTH_OK, 0, True, ""

