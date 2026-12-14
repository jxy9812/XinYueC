# -*- coding: utf-8 -*-
"""Modbus 主站：RTU（串口）与 TCP（网口），纯标准库。

[C 侧对应] 本模块替代 Src/XCore/XProtocol/XModbus 的客户端+Hub 角色，但
刻意做得更小：Python 版只有 4 类从站、点位固定，不需要 Hub 的统一虚拟地址
空间与映射段管理——每个设备自己按自己的读组轮询即可。

[为什么不用 pymodbus]
    * 目标板 pip 不可用，只能 apt；Debian bullseye 的 python3-pymodbus 是
      2.1.0（catalog 极老，API 与 3.x 完全不同，同步模型也不合 asyncio）；
    * 现场三个设备的协议都有非标准怪癖（见下列注释），改库比写库更费。
    * 纯标准库 ⇒ 换板子/换系统零部署风险。

[各设备的协议怪癖 —— 每一条都是实测踩出来的，勿"优化"掉]
  1. M512 变频器错误应答是 8 字节且**功能码不置 0x80**（标准是 5 字节 +
     功能码|0x80）。通用库会把错误帧误判成正常读应答，必须按 8 字节识别。
  2. M512 单点地址（0x3000 / 0x8000）**数量必须 = 1**，≥2 直接回错误帧。
  3. 温湿度模块非法请求**静默丢弃**（永远等不到异常码）⇒ 只能靠超时判失败。
  4. 温湿度帧内字节间隔 >1.5ms 会整帧丢弃 ⇒ 必须一次 write 出完整 8 字节。
  5. 温湿度偶发「正常应答后多出 8 字节残尾」⇒ 发送前清接收缓冲 + CRC 双校验。
  6. 数字量模块（AMSAMOTION MT3A-IO1632）对 FC0F **会发两次相同应答**，
     且事务号恒 0 无法用 tid 区分 ⇒ 整组写用 FC05 逐点，不用 FC0F。
"""

import asyncio
import struct

#: 串口 485 收发方向切换的静默时间。RTU 规范要求 3.5 字符；
#: 9600bps 下 3.5 字符 ≈ 4ms，115200 下不足 0.5ms。统一取 2ms 保守值：
#: 反正是小帧低频（≥200ms 一拍），这点延迟不影响任何指标。
RTU_TURNAROUND_S = 0.002


# ============================================================================
#                              CRC16
# ============================================================================

def _build_crc_table():
    """预生成 CRC16/MODBUS（多项式 0xA001 反向）查表，避免逐位循环拖慢轮询。"""
    table = []
    for byte in range(256):
        crc = byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
        table.append(crc)
    return tuple(table)


_CRC_TABLE = _build_crc_table()


def crc16(data):
    """Modbus CRC16（低字节在前写入帧尾）。"""
    crc = 0xFFFF
    for byte in data:
        crc = (crc >> 8) ^ _CRC_TABLE[(crc ^ byte) & 0xFF]
    return crc


def append_crc(body):
    """在 PDU 尾部追加 CRC16（低字节在前）。"""
    return bytes(body) + struct.pack("<H", crc16(body))


def check_crc(frame):
    """校验整帧（含末尾 2 字节 CRC）。帧太短或不符返回 False。"""
    if len(frame) < 4:
        return False
    body, got = frame[:-2], struct.unpack("<H", frame[-2:])[0]
    return crc16(body) == got


# ============================================================================
#                          异常与结果
# ============================================================================

class ModbusError(Exception):
    """通讯失败基类。"""


class ModbusTimeout(ModbusError):
    """无应答（RTU 下绝大多数「非法请求」的表现就是静默超时）。"""


class ModbusException(ModbusError):
    """从站返回异常应答。

    :ivar code: 异常码（1=非法功能 2=非法地址 3=非法数据 4=从站故障 5=确认）
    """

    def __init__(self, code, function=0):
        self.code = code
        self.function = function
        super(ModbusException, self).__init__(
            "Modbus 异常应答 fc=0x%02X code=%d" % (function, code))


class LatencyWindow(object):
    """逐从站响应耗时窗口（2026-12-14 观测增强）。

    [背景] 2026-12-14 板端一天三起「执行器收到写命令 → 固件动作 → 该站
    每帧响应 17ms→600ms+ → 共享总线被拖垮（变频器一拍 50ms→3.1s）→
    全站数据过期刷屏」。此前只有 K24 一台挂了耗时打点，站8/站9/搅拌泵
    变频器全是盲区，每次「下发→过期」都抓不到现场。
    [机制] 主站对**每一笔事务**（write→收完应答/超时）记实测耗时，按
    unit 分窗（每 WINDOW_MS 打一行 `[rtu-latency]`：n/P50/P95/max/
    ≥380ms 计数），打印即清窗。常驻无害（每站 30s 一行）。
    """

    WINDOW_S = 30.0
    MAX_SAMPLES = 2000

    def __init__(self):
        self._samples = {}          # unit -> [ms, ...]（打印后清空）
        self._next = {}             # unit -> 下次打印的 loop.time()

    def note(self, unit, elapsed_ms, now_s):
        """记一笔耗时；窗口到期返回 (n, p50, p95, mx, near_cap) 或 None。

        [首窗语义] 某从站第一笔只开窗（now+WINDOW_S）不打印——否则每台
        设备重启后第一笔就打一行 1 样本的汇总（噪音）。
        """
        lst = self._samples.setdefault(unit, [])
        if len(lst) < self.MAX_SAMPLES:
            lst.append(float(elapsed_ms))
        nxt = self._next.get(unit)
        if nxt is None:
            self._next[unit] = now_s + self.WINDOW_S
            return None
        if now_s < nxt:
            return None
        self._next[unit] = now_s + self.WINDOW_S
        if not lst:
            return None
        s = sorted(lst)
        n = len(s)
        out = (n, s[int(n * 0.5)], s[min(n - 1, int(n * 0.95))], s[-1],
               sum(1 for v in s if v >= 380.0))
        self._samples[unit] = []
        return out


class SlowBackoff(object):
    """慢态退避（2026-12-14）：「上次慢成功」的从站，下一笔事务前多等。

    [为什么] 动作中的执行器（阀/泵）每笔事务占线 600ms+，1s 轮询=占用
    60%+，共享总线被拖垮。对「慢但成功」的从站，下一笔事务前额外等
    EXTRA_GAP_MS ⇒ 它的有效轮询间隔被拉长、总线留出余量；它恢复快态
    （连续 FAST_OK_STREAK 笔 ≤FAST_MS）后自动退出退避，无需人工干预
    ——这就是慢态的「自动恢复」。
    [只退避「慢成功」] 无应答/超时**不**退避：失败事务自身已占线
    2×timeout，再加 gap 只会拖慢离线判定，不解决占线问题。
    """

    SLOW_MS = 300          #: 单笔耗时 ≥ 此值记「慢」（主站超时一般 400）
    THRESHOLD = 2          #: 连续慢成功 ≥2 笔才进入退避（单笔偶发不触发）
    EXTRA_GAP_MS = 1500    #: 进入退避后每笔事务前的额外等待
    FAST_MS = 150          #: 单笔耗时 ≤ 此值记「快」
    FAST_OK_STREAK = 5     #: 连续快成功 ≥5 笔退出退避

    def __init__(self):
        self._streak = {}       # unit -> 连续慢成功计数
        self._fast = {}         # unit -> 连续快成功计数

    def note_ok(self, unit, elapsed_ms):
        if elapsed_ms >= self.SLOW_MS:
            self._streak[unit] = self._streak.get(unit, 0) + 1
            self._fast[unit] = 0
        elif elapsed_ms <= self.FAST_MS:
            f = self._fast.get(unit, 0) + 1
            self._fast[unit] = f
            if f >= self.FAST_OK_STREAK and self._streak.get(unit):
                self._streak[unit] = 0      # 恢复快态，退出退避

    def note_fail(self, unit):
        """超时/失败：清退避（失败不退避，见类注释）。"""
        self._streak[unit] = 0
        self._fast[unit] = 0

    def extra_gap_ms(self, unit):
        """该从站下一笔事务前的额外等待毫秒数（0=不退避）。"""
        return (self.EXTRA_GAP_MS
                if self._streak.get(unit, 0) >= self.THRESHOLD else 0)


# ============================================================================
#                           Modbus TCP 主站
# ============================================================================

class TcpMaster(object):
    """Modbus TCP 主站（单连接长连，串行化请求）。

    [为什么串行化] Modbus TCP 允许流水线（靠事务号配对），但现场的
    AMSAMOTION 模块事务号恒 0、FC0F 还会重发应答 ⇒ 并发请求必然配错对。
    故统一「一问一答、加锁串行」，用可靠性换吞吐——本场景每设备 ≤10Hz，
    余量充足。

    [为什么复用一条连接] 模块对连接 churn 敏感：频繁连断会把它打进数分钟
    不应答状态（实测，见 docs 与项目记忆）。故长连 + 断线指数退避重连。
    """

    def __init__(self, host, port=502, unit=1, timeout=2.0, log=None):
        self.host = host
        self.port = port
        self.unit = unit
        self.timeout = timeout
        self._reader = None
        self._writer = None
        self._lock = asyncio.Lock()
        self._tid = 0
        self._log = log or (lambda msg: None)
        self._reconnect_backoff = 0.5

    # ---- 连接管理 ----
    async def _ensure_connected(self):
        if self._writer is not None and not self._writer.is_closing():
            return
        self._reader, self._writer = await asyncio.wait_for(
            asyncio.open_connection(self.host, self.port), timeout=self.timeout)
        # 小帧交互必须关 Nagle，否则每帧可能被攒 40ms 级。
        try:
            sock = self._writer.get_extra_info("socket")
            if sock is not None:
                import socket as _socket
                sock.setsockopt(_socket.IPPROTO_TCP, _socket.TCP_NODELAY, 1)
        except OSError:
            pass

    async def _drop(self):
        if self._writer is not None:
            try:
                self._writer.close()
            except (ConnectionError, OSError, RuntimeError):
                pass
        self._reader = None
        self._writer = None

    # ---- 事务 ----
    async def _read_upto(self, want):
        """读满 want 字节；不足则继续等到超时。

        [为什么不能用 readexactly 一次了事] 实测 MT3A 数字量模块会把一帧
        应答拆成多个 TCP 段发（qty=16 时先回 0202 再补 00；qty=32 时 4 字节
        数据更容易被切开）。而 `readexactly` 在**流未断**的情况下会一直等，
        但一旦对端分段后短暂静默，`asyncio.wait_for` 的外层超时就会把它
        取消 —— 取消会把**已缓冲的半帧丢掉**，整条流从此刻起永久错位。
        正确做法：只按"还差多少字节"反复读，EOF 才认失败。
        """
        buf = b""
        while len(buf) < want:
            chunk = await self._reader.read(want - len(buf))
            if not chunk:
                raise asyncio.IncompleteReadError(buf, want)
            buf += chunk
        return buf

    async def _transact(self, pdu):
        """发一条 PDU，返回应答 PDU（不含 MBAP）；异常映射为 ModbusError。

        [迟到帧防御] 上一拍读超时后，从站的应答可能迟到并留在流里。若不管它，
        下一拍会把迟到帧当成对本次请求的应答（**张冠李戴**：写 FC05 的点位
        却收到上一条 FC01 的数据）。故这里逐帧校验：
          * MBAP 长度字段合理（1..260，含 unit 字节）；
          * 若有事务号则与本次一致（该模块 tid 恒 0，此时退化为长度校验）；
        不符的帧**跳过**继续等，直到超时。
        """
        await self._ensure_connected()
        self._tid = (self._tid + 1) & 0xFFFF
        tid = self._tid
        # MBAP: tid(2) pid(2) len(2) unit(1)；len = unit + PDU
        frame = struct.pack(">HHHB", tid, 0, len(pdu) + 1, self.unit) + pdu
        self._writer.write(frame)
        await self._writer.drain()

        loop = asyncio.get_event_loop()
        deadline = loop.time() + self.timeout
        while True:
            remaining = deadline - loop.time()
            if remaining <= 0:
                raise asyncio.TimeoutError()
            # [不许在帧中间被取消] 帧头与帧体各自带超时，但**读的粒度**是
            # "还差多少字节"：分段到达时继续读，不会因为一次 read() 返回
            # 半截就丢数据。
            head = await asyncio.wait_for(self._read_upto(7),
                                          timeout=remaining)
            r_tid, _pid, length, _unit = struct.unpack(">HHHB", head)
            if not 1 <= length <= 260:
                # 帧头已不可信：流错位，无法再对齐 → 交由上层断连重建。
                raise ConnectionError(
                    "MBAP 长度非法（%d），字节流已错位" % length)
            body = await asyncio.wait_for(
                self._read_upto(length - 1),
                timeout=max(0.001, deadline - loop.time()))
            # tid 匹配：该模块恒发 0，故把它当"未提供事务号"放行；
            # 一旦对端给了非 0 tid，就必须与本次相同。
            if r_tid not in (0, tid):
                continue          # 迟到帧：丢弃后继续等本次应答
            return body

    async def read(self, function, address, count):
        """读从站（FC01/02/03/04）。

        :returns: 原始字节值列表（每个寄存器 2 字节，位读回为位图寄存器列表）
        """
        async with self._lock:
            try:
                pdu = struct.pack(">BHH", function, address, count)
                resp = await self._transact(pdu)
            except (asyncio.TimeoutError, asyncio.IncompleteReadError,
                    ConnectionError, OSError) as exc:
                await self._on_failure(exc)
                raise ModbusTimeout("读 %s fc=%d addr=0x%04X: %s"
                                    % (self.host, function, address,
                                       type(exc).__name__))
        return self._parse_read(resp, function, count)

    async def write_single(self, function, address, value):
        """写单个寄存器(FC06) / 单线圈(FC05)。"""
        async with self._lock:
            try:
                pdu = struct.pack(">BHH", function, address, value & 0xFFFF)
                resp = await self._transact(pdu)
            except (asyncio.TimeoutError, asyncio.IncompleteReadError,
                    ConnectionError, OSError) as exc:
                await self._on_failure(exc)
                raise ModbusTimeout("写 %s fc=%d addr=0x%04X: %s"
                                    % (self.host, function, address,
                                       type(exc).__name__))
        self._raise_if_exception(resp, function)
        if len(resp) < 5:
            raise ModbusError("写应答过短：%s" % resp.hex())
        # 正常应答是请求的原样回显（fc+addr+value）。
        return True

    async def _on_failure(self, exc):
        """事务失败后的连接处置：**区分「流脏了」与「设备偶尔不回」**。

        [为什么不能一律断连] AMSAMOTION 模块对连接 churn 极敏感：频繁连断会
        把它打进数分钟不应答状态（实测，见 docs 与项目记忆）。而该模块应答
        本来就慢（0.4~0.8s），偶发一次读超时属正常抖动。

        故只在**字节流无法再对齐**时才断连：
          * IncompleteReadError / 连接被对端关闭 / OSError —— 流已不可用；
          * 读超时但连接仍在 —— **保留连接**，下一拍重试即可。
        超时后残留的迟到字节由 _transact 开头的 MBAP 长度自校验兜住
        （长度/事务号不符即视为残帧丢弃）。
        """
        fatal = isinstance(exc, (asyncio.IncompleteReadError,
                                 ConnectionError, OSError))
        if fatal:
            await self._drop()

    @staticmethod
    def _parse_read(resp, function, count):
        if not resp:
            raise ModbusError("空应答")
        TcpMaster._raise_if_exception(resp, function)
        if len(resp) < 2:
            raise ModbusError("读应答过短：%s" % resp.hex())
        byte_count = resp[1]
        data = resp[2:2 + byte_count]
        if len(data) < byte_count:
            raise ModbusError("读应答数据不足：需要 %d 实际 %d"
                              % (byte_count, len(data)))
        if function in (1, 2):
            # 位读取：把位图摊成 0/1 列表，长度 = count。
            bits = []
            for i in range(count):
                byte_i, bit_i = divmod(i, 8)
                if byte_i < len(data):
                    bits.append((data[byte_i] >> bit_i) & 1)
                else:
                    bits.append(0)
            return bits
        return list(struct.unpack(">%dH" % (byte_count // 2), data))

    @staticmethod
    def _raise_if_exception(resp, function):
        """识别异常应答。

        标准 TCP：function 字节置了 0x80，下一字节是异常码。
        """
        if resp and (resp[0] & 0x80):
            code = resp[1] if len(resp) > 1 else 0
            raise ModbusException(code, resp[0] & 0x7F)

    async def close(self):
        await self._drop()


# ============================================================================
#                           Modbus RTU 主站
# ============================================================================

class RtuMaster(object):
    """Modbus RTU 主站（串口，经 pyserial 的 fd 走 asyncio 非阻塞包装）。

    [为什么用 fd 包装而不是 pyserial 的阻塞读] 阻塞 read 会卡死整个事件循环
    （单线程 asyncio）；而 pyserial 的 timeout 语义在「读到部分字节」时会
    按时长返回，容易把半帧当整帧。故取 fd 自己管读，超时由 asyncio 掌握。

    [M512 的 8 字节错误帧] 本设备的异常应答是
        [站号][原功能码][0x80][0x01][0x00][错误码][CRC16]   共 8 字节
    功能码**不置 0x80**，标准判定逻辑（resp[0] & 0x80）认不出来，会把它当成
    正常读应答（byte_count=0x80 → 数据不足）。故必须显式按此形态识别。
    """

    def __init__(self, port, baudrate, unit, timeout=0.4, retries=1, log=None,
                 min_tx_gap_ms=0, short_gap_ms=0, protected_unit=None):
        self.port = port
        self.baudrate = baudrate
        self.unit = unit
        self.timeout = timeout
        self.retries = max(0, retries)
        #: [站间最小间隙 2026-11-09] 同一 485 上相邻两次事务的**最小间隔**。
        #: ttyS4 三台混跑实测（docs/HSF板端ttyS4三设备取数实测总表 §9）：
        #: 站5 的 49 字节长帧读完后立刻问站1 → 几乎零应答；间隔 ≥100~125ms
        #: 才恢复，200ms 稳定 10/10。9600 路 B 传 200；115200 路 A 传 0
        #: （变频器 100ms 轮询不能被拖慢）。
        self.min_tx_gap_ms = max(0, int(min_tx_gap_ms))
        #: [差异化 gap 2026-12-09] 200ms 的物理理由只有一个：站1 浊度仪在
        #: 站5 长帧后的恢复期。原先**所有站**一刀切 200ms ⇒ 6 台设备共用
        #: 9600 总线时，控制帧要排 ~1.2~1.4s 的间隙 ⇒ 进水调节阀拖动后
        #: 4~5s 才动作（实测 gap=0 时 94~375ms）。改为：**只有发往
        #: protected_unit 的帧用 min_tx_gap_ms(200)，其余站用 short_gap_ms**。
        #: protected_unit=None ⇒ 维持旧行为（所有站都用 min_tx_gap_ms），
        #: 老调用方零回归；装配处只对路 B 传 protected_unit=浊度站1。
        self.short_gap_ms = max(0, int(short_gap_ms))
        self.protected_unit = (int(protected_unit)
                               if protected_unit is not None else None)
        #: [控制帧插队 2026-12-09] 正在等锁的控制帧数（>0 时普通事务让路）。
        #: 语义与 VirtualMultiMaster._prio_waiters 逐字对齐（sim/真机同款）。
        self._prio_waiters = 0
        #: [响应耗时钩子 2026-12-14] None 或 callable(unit, addr, elapsed_s)
        #: ——每次事务（write→收完应答/超时）实测耗时。只挂观察用的
        #: 从站（如 K24 标定超时用），异常回调吞掉不影响事务。
        self.latency_hook = None
        #: [rtu-latency 观测 2026-12-14] 逐从站耗时窗口（每 30s 一行汇总）。
        self._latwin = LatencyWindow()
        #: [慢态退避 2026-12-14] 「上次慢成功」的从站下一笔前额外等待。
        self._backoff = SlowBackoff()
        #: 最近一笔事务的实测耗时（ms；_transact 写、_with_retry 读）。
        self._last_tx_ms = 0.0
        #: [长帧条件 gap 2026-12-09] 最近一次**长帧读应答**收口时刻
        #: （loop.time()；0=还没有过）。200ms 保护的精确语义是「站1 请求
        #: 距长帧收口 ≥200ms」，而不是站1 每帧都等 200ms——站5 每 1000ms
        #: 才一次长帧，站1 每 500ms 轮询，旧口径让站1 每帧白等 200ms。
        self._long_frame_end = 0.0
        #: 上一次事务结束的时刻（loop.time()），配合 min_tx_gap_ms 用。
        self._last_tx_end = 0.0
        #: 上一次事务**失败**的时刻（loop.time()），配合 FAIL_COOLDOWN_MS 用：
        #: 失败后先静默一会儿，等从站从"坏状态"里缓过来（见 FAIL_COOLDOWN_MS）。
        self._last_fail_at = 0.0
        self._serial = None
        self._lock = asyncio.Lock()
        self._log = log or (lambda msg: None)
        #: 打开失败过的时刻（0=没试过）。用于退避，避免每拍都重试打开。
        self._open_failed_ms = 0
        #: 打开失败的最短重试间隔（毫秒）。串口被占时别每秒戳十次。
        self.OPEN_RETRY_MS = 5000

    # ---- 打开 / 关闭 ----
    def open(self):
        """打开串口。失败抛 ModbusError（调用方跳过该路，不阻断其它设备）。

        [参数] 8N1 + 无流控，与现场三个从站的实测配置一致；
        timeout=0 表示非阻塞读，靠 asyncio 控超时。
        """
        try:
            import serial
        except ImportError:
            raise ModbusError("未安装 pyserial（apt-get install python3-serial）")
        try:
            self._serial = serial.Serial(
                port=self.port,
                baudrate=self.baudrate,
                bytesize=serial.EIGHTBITS,
                parity=serial.PARITY_NONE,
                stopbits=serial.STOPBITS_ONE,
                timeout=0,              # 非阻塞：由 asyncio 控超时
                write_timeout=1.0,
                exclusive=True,         # Linux 下独占，防别的进程抢口
            )
        except Exception as exc:                        # noqa: BLE001
            raise ModbusError("串口 %s 打开失败：%s" % (self.port, exc))
        self._open_failed_ms = 0
        return True

    def ensure_open(self):
        """确保串口已打开（首次使用时懒打开 + 失败退避）。

        [为什么懒开 + 退避] 串口可能被板上 demo 占着（slave485.mode）。
        装配期就开会让服务端启动直接失败；每拍都重试打开又会刷爆日志
        并反复惊扰占口者。故：首次用到时开，失败后 5 秒内不再重试。
        """
        if self.is_open():
            return True
        now = int(asyncio.get_event_loop().time() * 1000)
        if (self._open_failed_ms
                and now - self._open_failed_ms < self.OPEN_RETRY_MS):
            raise ModbusError(
                "串口 %s 不可用（%.0fs 后重试）：上次打开失败"
                % (self.port,
                   (self.OPEN_RETRY_MS - (now - self._open_failed_ms)) / 1000.0))
        try:
            self.open()
        except ModbusError:
            self._open_failed_ms = now
            raise
        return True

    def close(self):
        if self._serial is not None:
            try:
                self._serial.close()
            except Exception:                           # noqa: BLE001
                pass
            self._serial = None

    def is_open(self):
        return self._serial is not None and self._serial.is_open

    def _flush_input(self):
        """清接收缓冲。

        [为什么每次发前都清] 温湿度模块实测有 0.55% 概率在正常应答后多吐
        8 字节残尾；不清的话这些字节会串到下一条事务的前面，导致 CRC 失败。
        """
        try:
            self._serial.reset_input_buffer()
        except Exception:                               # noqa: BLE001
            pass

    # ---- 底层收发 ----
    #: 帧间静默判定（毫秒）：收到字节后若连续这么久无新字节，认为一帧结束。
    #: RTU 规范是 3.5 字符；115200 下约 0.3ms，取 3ms 留足余量（半双工
    #: 收发切换 + USB 转串口批量上报都有抖动）。它只影响"何时停止收"，
    #: 不影响正确性——多收的字节由 CRC/长度校验自然丢弃。
    RTU_IDLE_MS = 3

    async def _read_until_idle(self, deadline):
        """读到总线静默（或总超时）为止，返回收到的全部字节。

        [为什么不是"按字段精确读 n 字节"] 分次读会在中间空档把帧拆断，
        实测造成半帧错位（0x1000 解成 4619 而非 3000）。RTU 帧短且以
        静默分隔，一次性收完再解析最稳。
        """
        buf = bytearray()
        loop = asyncio.get_event_loop()
        last_byte_at = 0.0
        while True:
            now = loop.time()
            if now >= deadline:
                break
            # 已收到字节且静默够久 => 一帧结束
            if buf and (now - last_byte_at) * 1000.0 >= self.RTU_IDLE_MS:
                break
            try:
                chunk = self._serial.read(256)
            except Exception as exc:                    # noqa: BLE001
                raise ModbusError("串口读失败：%s" % exc)
            if chunk:
                buf += chunk
                last_byte_at = loop.time()
                continue
            # 还没收到任何字节：等头一个字节；已收到：等静默判定。
            await asyncio.sleep(0.001)
        return bytes(buf)

    #: 补齐读的上限（毫秒）：内核第二批交付的批间隔实测 ~20.6ms，取 3 倍余量。
    #: 只在「长度不足」时才等，正常短帧零开销。
    RTU_TOPUP_MS = 60

    async def _top_up_short_read(self, raw, deadline):
        """[按长度收满] 对「标准读应答但长度不足」的帧补一次收齐。

        只认读功能码（1/2/3/4）的 `[站号][fc][byteCount][data][CRC2]` 形态：
        异常应答（fc|0x80，固定 5 字节）与写应答（固定 8 字节回显）长度本就
        确定，不需要补。M512 的 byteCount=0x80 错误帧形态特殊，也不补。
        """
        if len(raw) < 3:
            return raw
        fc = raw[1]
        if fc & 0x80:
            return raw                      # 异常应答固定 5 字节
        if fc not in (1, 2, 3, 4):
            return raw                      # 写应答等固定长度，按原口径
        byte_count = raw[2]
        if byte_count == 0x80:
            return raw                      # M512 错误帧（长度另行判定）
        need = byte_count + 5
        if len(raw) >= need:
            return raw                      # 已收满（正常路径，零开销）
        loop = asyncio.get_event_loop()
        top_deadline = loop.time() + self.RTU_TOPUP_MS / 1000.0
        buf = bytearray(raw)
        while loop.time() < top_deadline and len(buf) < need:
            try:
                chunk = self._serial.read(256)
            except Exception as exc:        # noqa: BLE001
                raise ModbusError("串口读失败：%s" % exc)
            if chunk:
                buf += chunk
                continue
            await asyncio.sleep(0.001)
        return bytes(buf)

    #: 失败后退避（毫秒）：一次事务失败后，下一笔事务至少等这么久再发。
    #:
    #: [为什么需要 —— 2026-11-18 板端实锅]
    #: 现场 485 链路偶发位错时，从站会陷入一小段"坏状态"：这期间发过去的
    #: 请求它多半解析不对（回「数据错」帧）或干脆不应答。实测口径
    #: （板端只读探针）：
    #:     事务间隔 150ms → 100+ 笔 **0 失败**；
    #:     事务间隔 0~100ms → 偶发失败（~1%）。
    #: 而失败后的重试原来只隔 8ms（RTU_TURNAROUND_S×4）⇒ 等于**在从站
    #: 还没缓过来时继续轰它** ⇒ 同一拍里连续几笔都坏 ⇒ 整拍报废。
    #: ⇒ 失败后先静默一会儿，等从站自己缓过来再发下一笔。
    FAIL_COOLDOWN_MS = 150

    async def _transact(self, pdu, unit=None):
        """发一条 RTU PDU 并收应答 PDU（不含 CRC）。

        :param unit: 目标从站号；None 用实例缺省（self.unit）。
                     同一 485 上挂多个从站时由调用方逐次指定。
        """
        if unit is None:
            unit = self.unit
        self.ensure_open()
        loop = asyncio.get_event_loop()
        # [失败后退避 2026-11-18] 上一笔事务失败过 ⇒ 从站可能还在"坏状态"
        # 里（现场实测：链路位错后的一小段时间内，它对后续请求多半解析不对
        # ——回「数据错」帧或干脆不应答）。此时立刻再发，坏概率大增 ⇒
        # 先静默 FAIL_COOLDOWN_MS 等它缓过来。
        # （重试路径也走这里 ⇒ 重试同样会等这个退避，而不是隔 8ms 就轰。）
        if self._last_fail_at > 0:
            earliest = self._last_fail_at + self.FAIL_COOLDOWN_MS / 1000.0
            delay = earliest - loop.time()
            if delay > 0:
                await asyncio.sleep(delay)
        # [站间最小间隙] 上一帧收完后若还没到本站应得的间隙，先等到期再发。
        # [差异化 2026-12-09] gap 按**当前目标站**取：受保护站（站1 浊度仪，
        # 站5 长帧后有恢复期）用完整 min_tx_gap_ms(200)；其余站用
        # short_gap_ms(20)。protected_unit=None 时维持旧行为（全 200）。
        # 站5 长帧后立刻问站1 会得到零应答（接收器恢复期），200ms 稳定；
        # 其他站（ZXQ/加药阀短帧）不需要这个恢复期，一刀切让 6→4 台设备的
        # 9600 总线每事务都空等 200ms，控制帧排队 1.2s+（板端实测 4~5s）。
        if self.min_tx_gap_ms > 0 and self._last_tx_end > 0:
            gap_ms = self.min_tx_gap_ms
            if (self.protected_unit is not None
                    and unit != self.protected_unit):
                gap_ms = self.short_gap_ms
            earliest = self._last_tx_end + gap_ms / 1000.0
            # [长帧条件 2026-12-09] 受保护站还要满足「距最近长帧收口
            # ≥ 完整 gap」——恢复期由长帧触发，与普通短帧无关。中间隔了
            # 别的短帧也一样算（时间基准是长帧收口时刻，不是上一帧）。
            if (self.protected_unit is not None
                    and unit == self.protected_unit
                    and self._long_frame_end > 0):
                earliest = max(earliest,
                               self._long_frame_end + self.min_tx_gap_ms
                               / 1000.0)
            delay = earliest - loop.time()
            if delay > 0:
                await asyncio.sleep(delay)
        # [慢态退避 2026-12-14] 「上次慢成功」的从站，下一笔事务前从上一笔
        # 收口时刻起额外等 EXTRA_GAP_MS —— 动作中的执行器每笔占线 600ms+，
        # 把它的有效轮询间隔拉长给整条总线留余量；它恢复快态后自动退出
        # （见 SlowBackoff）。独立于上面的 min_tx_gap 段（gap=0 的总线也要生效）。
        request = append_crc(bytes([unit]) + pdu)
        # [响应耗时钩子] 计时起点=真正发帧前（站间 gap/冷却睡完之后），
        # 终点=收完应答或超时（见 _read_until_idle 返回后）。
        _lat_t0 = loop.time()
        self._flush_input()
        try:
            # 一次 write 出完整帧：温湿度模块按 1.5ms 字符间隔判帧尾，
            # 逐字节发会整帧被丢弃（实测 3ms 间隔 → 0/15 应答）。
            self._serial.write(request)
            self._serial.flush()
        except Exception as exc:                        # noqa: BLE001
            raise ModbusError("串口写失败：%s" % exc)

        loop = asyncio.get_event_loop()
        deadline = loop.time() + self.timeout

        # [为什么要"尽量一次收完再解析" —— 实锅]
        # 早先按「读2字节→判长度→再读N字节」分三段读，在 Windows 上实测
        # 出现半帧错位：0x1000 应为 3000(0x0BB8)，实际解出 4619(0x120B)
        # —— 0x0B 之后把下一寄存器的 0x12 当成了自己的低字节。
        # 根因是分次 read 时中间出现可达 1ms 的空档（非阻塞 read 返回空后
        # sleep），把一帧拆断。RTU 帧本身很短（≤256 字节），直接**读到
        # 静默或超时为止**再整体解析，比"按字段精确读"稳得多。
        raw = await self._read_until_idle(deadline)
        # [按长度收满 2026-11-09] 静默判帧尾在「内核分批交付」的长应答上恒定
        # 截断（ttyS4 9600 实测：49 字节应答被拆成 32+17 两批，批间隔
        # ~20.6ms，3ms 静默口径下 20/20 全断在 32 字节——证据与复现见
        # docs/HSF板端ttyS4三设备取数实测总表_20261109.md §3.2）。这里对
        # 「读应答但长度不足」的帧做一次补齐读（最多 RTU_TOPUP_MS），把
        # 第二批收进来；多收的字节由下面的 CRC/长度校验自然丢弃。
        raw = await self._top_up_short_read(raw, deadline)
        # [响应耗时观测 2026-12-14] 含超时（超时路径 elapsed≈预算值）。
        # 记录到窗口（[rtu-latency] 每 30s 汇总一行）+ 存最近值供
        # _with_retry 判「慢成功/失败」驱动退避。
        _elapsed_ms = (loop.time() - _lat_t0) * 1000.0
        self._last_tx_ms = _elapsed_ms
        if self.latency_hook is not None:
            try:
                _addr = (struct.unpack(">H", pdu[1:3])[0]
                         if len(pdu) >= 3 else 0)
                self.latency_hook(unit, _addr, loop.time() - _lat_t0)
            except Exception:                       # noqa: BLE001
                pass
        _rep = self._latwin.note(unit, _elapsed_ms, loop.time())
        if _rep is not None:
            print("[rtu-latency] unit=%d n=%d P50=%.0fms P95=%.0fms"
                  " max=%.0fms ≥380ms:%d"
                  % ((unit,) + _rep), flush=True)
        # [站间最小间隙] 收发完成时刻（后续只是解析，不再上总线）。
        self._last_tx_end = asyncio.get_event_loop().time()
        if not raw:
            self._backoff.note_fail(unit)
            raise ModbusTimeout("无应答（0 字节）")
        if len(raw) < 2:
            self._backoff.note_fail(unit)
            raise ModbusTimeout("应答不完整（%d 字节）" % len(raw))
        if raw[0] != unit:
            raise ModbusError("站号不符：期望 %d 实际 %d" % (unit, raw[0]))
        function = raw[1]

        # ---- 标准异常应答：[站号][fc|0x80][code][CRC2] ----
        if function & 0x80:
            if len(raw) < 5 or not check_crc(raw[:5]):
                raise ModbusError("异常帧 CRC 错：%s" % raw.hex())
            raise ModbusException(raw[2], function & 0x7F)

        if function in (1, 2, 3, 4):
            # 标准读应答：[站号][fc][byteCount][data...][CRC2]
            if len(raw) < 3:
                raise ModbusTimeout("读应答缺 byteCount：%s" % raw.hex())
            byte_count = raw[2]
            # [长帧收口记录 2026-12-09] ≥20 字节数据的长帧（现场=站5 流量计
            # 49 字节帧）：记收口时刻，供受保护站（站1）的 gap 精确判断。
            # 0x80 形态（M512 错误帧 byteCount 位）排除——那不是数据帧。
            if 20 <= byte_count < 0x80:
                self._long_frame_end = asyncio.get_event_loop().time()
            # ---- M512 怪癖：错误帧的"byteCount"位是 0x80 ----
            # 形态：[站号][fc][80][01][00][code][CRC2] 共 8 字节，
            # 功能码**不置 0x80**，标准判定认不出来。
            if byte_count == 0x80:
                # ---- M512 怪癖：错误帧的"byteCount"位是 0x80 ----
                # 形态：[站号][fc][80][01][00][code][CRC2] 共 8 字节，
                # 功能码**不置 0x80**，标准判定认不出来。
                #
                # [判据 2026-11-18] ① **形状**：raw[3]==0x01 且 raw[4]==0x00；
                # ② **前 8 字节 CRC** 对；两条都满足才按错误帧解释（带 code
                # 的异常应答）。
                # [为什么不只看帧长] 「≤8 字节」也能兜住"连读 64 个寄存器"
                # 的歧义（那种帧 byteCount 也是 0x80 但长 133 字节）——可同
                # 一次读里**多带一个尾字节**就会掉进下面的「长度不足」分支
                # ⇒ **异常码丢失**（仍 fail-closed，只是不好诊断）⇒ 改用
                # 形状 + CRC。真的连读 64 寄存器时 raw[3]/raw[4] 是**数据
                # 字节**，且 CRC 对整帧算 ⇒ 前 8 字节 CRC 几乎不可能对上
                # （不会误判）。
                if (len(raw) >= 8 and raw[3] == 0x01 and raw[4] == 0x00
                        and check_crc(raw[:8])):
                    raise ModbusException(raw[5], function)
                if len(raw) <= 8:
                    # [形状像但不可信] 帧短或 CRC 错 ⇒ 如实说"帧不可信"，
                    # **不给 code**（code 字节本身就不可信）。
                    if len(raw) < 8:
                        raise ModbusTimeout("M512 错误帧不完整：%s" % raw.hex())
                    raise ModbusError("M512 错误帧 CRC 错：%s" % raw.hex())
            # 帧总长 = 站号(1) + 功能码(1) + 字节数(1) + 数据(byte_count) + CRC(2)
            # [实锅] 曾写成 byte_count+4，少算 1 字节 -> 截掉末字节、CRC 必错
            need = byte_count + 5
            if len(raw) < need:
                raise ModbusTimeout("读应答不完整：需要 %d 实际 %d（%s）"
                                    % (need, len(raw), raw.hex()))
            frame = raw[:need]
            if not check_crc(frame):
                raise ModbusError("CRC 错：%s" % frame.hex())
            # 数据区起点是 3（站号+功能码+字节数 各 1 字节）。
            # [实锅] 曾写成 frame[2:2+byte_count]，把 byte_count 自身也算进
            # 数据里 -> 整体错位一个字节（真机现象：0x1000 解成 4619 而非 3000，
            # 所有工程值全错）。
            return frame[3:3 + byte_count]

        if function in (5, 6):
            # 正常应答是请求的原样回显，共 8 字节
            if len(raw) >= 8:
                frame = raw[:8]
                # [M512 错误帧 2026-11-18 审计] 形态
                # [站号][fc][80][01][00][code][CRC2] —— **长度也是 8、
                # CRC 也合法** ⇒ 原先 check_crc 在前，错误帧命中「正常
                # 回显」分支被 return ⇒ **驱动拒收也报成功**（停机命令、
                # 给定、参数写都会被吞）。
                #
                # [但「按形状」会撞 —— 2026-11-18 服务端回归查出] 正常 FC06
                # 回显**写地址 0x8001** 时前 4 字节也是 80 01 ⇒ 按形状判
                # 错误帧会把**写成功**误报成失败（写其实已生效）。
                # ⇒ 判据改成**与请求对账**：回显的「地址+值」必须等于请求的
                # 「地址+值」（pdu[1:5]）；不相等才有资格按错误帧解释。
                # （真撞的极端：请求本身就是 0x8001 且值 0x0001 —— 本仓
                #  不写这种地址；即便撞上也按「不符即失败」fail-closed。）
                _echo = (len(pdu) >= 5
                         and bytes(frame[2:6]) == bytes(pdu[1:5]))
                if not _echo and frame[2] == 0x80 and frame[3] == 0x01:
                    if check_crc(frame):
                        raise ModbusException(frame[5], function)
                    raise ModbusError("M512 错误帧 CRC 错：%s" % raw.hex())
                if not check_crc(frame):
                    raise ModbusError("写应答 CRC 错：%s" % raw.hex())
                if not _echo:
                    # [fail-closed] 形状像回显但内容与请求对不上 ⇒ 不能当成功
                    raise ModbusError("写应答与请求不符：%s" % raw.hex())
                return frame[2:6]

        if function == 16:
            # FC16（多寄存器写）正常应答：[站号][0x10][起始地址2][数量2][CRC2]
            # 共 8 字节。K24 加药流量计写时间戳（0x0015×2，PDF §4.2.2.2）
            # 必须走它——FC06 只能写单字，时间戳是 2 字量。
            # [对账口径同 FC06] 应答的「起始地址+数量」必须等于请求的
            # 对应字段（pdu[1:5]）——不相等按错误帧/畸形 fail-closed。
            if len(raw) >= 8:
                frame = raw[:8]
                if frame[2] == 0x80:
                    # 标准异常应答（fc|0x80 形态被上面 function&0x80 分支
                    # 拦不住——这里 function 是请求的 0x10，应答原样回 0x10
                    # 的设备不存在；K24 失败回 0x90+异常码，走 _raise 语义）
                    if check_crc(frame[:5]):
                        raise ModbusException(frame[3], function)
                    raise ModbusError("FC16 异常帧 CRC 错：%s" % raw.hex())
                _echo = (len(pdu) >= 5 and bytes(frame[2:6]) == bytes(pdu[1:5]))
                if not check_crc(frame):
                    raise ModbusError("FC16 写应答 CRC 错：%s" % raw.hex())
                if not _echo:
                    raise ModbusError("FC16 写应答与请求不符：%s" % raw.hex())
                return frame[2:6]
            raise ModbusError("FC16 写应答畸形：%s" % raw.hex())

        raise ModbusError("不支持的功能码应答 0x%02X（%s）"
                          % (function, raw.hex()))

    async def _with_retry(self, pdu, unit=None, retries=None):
        """按配置重试（重试能把滞留的错误帧冲掉——M512 实测必要）。

        [为什么「异常应答」也要重试 —— 2026-11-18 板端实锅]
        老口径是「异常应答＝从站明确拒绝，重试无意义」。板端实测证明**不成立**：
        M512 对**被破坏的请求**会回一帧 8 字节错误帧（错误码 3「数据错」），
        而现场 485 链路偶发位错就会命中它：
          · 故意把请求的 CRC 打坏 → 设备回 `02 03 80 01 00 03 7d f8`，
            与现场告警日志里的字节**逐字节相同**；
          · 同一笔请求（0x1010×4 / 0x8000×1）单独重发**一律正常**；
          · 设备对真正的非法请求只会回 0x04/0x05（实测：0x0000→5、
            0x1020×2→4、单点连读→5），**从不回 0x03**。
        ⇒ 异常帧 ≠「请求被拒」，很可能是**这帧请求本身在链路上坏了**。
        重发即恢复 ⇒ 异常帧必须重试；重试仍异常才是真拒绝（照旧抛出，
        fail-closed：绝不把「被拒」说成「成功」）。
        """
        last = None
        # [重试成功诊断 2026-12-10] 「数据过期」拍耗时 2.9~4s 与
        # 「每帧 400ms 超时+重试成功」公式吻合，但重试成功不留痕（组失败
        # 0）。这里把「首次失败→重试成功」的事件计数并限频打出来（含
        # 首次失败原因），定位帧首次失败的确切类型。量完可留（无害）。
        _pdu_addr = (struct.unpack(">H", pdu[1:3])[0]
                     if len(pdu) >= 3 else 0)
        _retries = (self.retries if retries is None
                    else max(0, int(retries)))
        for attempt in range(_retries + 1):
            try:
                _data = await self._transact(pdu, unit)
                # [慢态退避 2026-12-14] 成功事务按实测耗时驱动退避计数
                # （≥SLOW_MS 记慢、≤FAST_MS 记快；失败已在 _transact 清零）。
                self._backoff.note_ok(unit, self._last_tx_ms)
                if attempt:
                    self._retry_ok_n = (getattr(self, "_retry_ok_n", 0)
                                        + 1)
                    if self._retry_ok_n % 20 == 1:
                        print("[rtu-retry] unit=%s 0x%04X 首败:%s "
                              "重试第%d次成功（累计%d）"
                              % (unit, _pdu_addr, last, attempt + 1,
                                 self._retry_ok_n),
                              flush=True)
                return _data
            except ModbusException as exc:
                # [链路位错 ⇒ 与超时同款处置：重发一次]
                last = exc
                self._last_fail_at = asyncio.get_event_loop().time()
                if attempt < self.retries:
                    await asyncio.sleep(RTU_TURNAROUND_S * 4)
                    continue
                raise
            except ModbusError as exc:
                last = exc
                self._last_fail_at = asyncio.get_event_loop().time()
                if attempt < self.retries:
                    await asyncio.sleep(RTU_TURNAROUND_S * 4)
        raise last

    async def read(self, function, address, count, unit=None,
                   priority=False, retries=None):
        """读从站（FC01/02/03/04），返回寄存器值列表 / 位列表。

        :param unit: 从站号（None=实例缺省）。同总线多从站共享本 master 时
                     由设备层逐次传入。
        :param priority: 控制帧插队（2026-12-09，语义见 write_single）。
        :param retries: 逐请求重试次数覆盖（2026-12-14）；None=总线缺省。
            [慢变量帧 0 次重试的占用账] 共享总线 105% 超饱和的尖峰来源：
            慢从站的偶发超时帧走「400ms 超时 + 400ms 重试 + 冷却」= 单拍
            ~800ms 占用。低频帧（如 K24 慢变量 20s 一刷）失败不重试，
            下一轮自然补上，数据无感、占用减半。
        """
        await self._yield_to_priority(priority)
        # [计数对称 2026-12-14 实锅] _yield_to_priority 对控制帧 +1 后
        # **必须 finally -1**——此前真机版漏了递减（sim 版 VirtualMultiMaster
        # 有 finally -1，抄的时候漏了）⇒ 第一个控制帧出现后 _prio_waiters
        # 永久 ≥1 ⇒ **此后每笔轮询事务都让位等满 0.5s** ⇒ 一条总线的轮转
        # 周期按事务数×0.5s 暴涨（板端实测：下发计量泵频率（priority 写）
        # 后，同总线站7 轮询 1s→6s 数据过期、变频器一拍 50ms→3.1s——用户
        # 「下发后才数据过期」+「插队后继续轮询要初始化时间」两条观察的
        # 共同根因。重启暂时恢复=计数清零，下一个控制帧又复发。）
        acquired = False
        try:
            # [慢态退避 2026-12-14] 「上次慢成功」的从站，下一笔事务**在
            # 拿锁之前**从上一笔收口时刻起额外等 EXTRA_GAP_MS——动作中的
            # 执行器每笔占线 600ms+，拉长它的有效轮询间隔给总线留余量。
            # [为什么必须锁外] 首版放在 _transact 内=**持有 master 锁睡眠
            # 1.5s**，实测站7/站8 双退避时整条 ttyS3 轮转被拖到 6s/笔
            # （rtu-latency 全站样本数 30→5，数据过期反而加剧）——退避
            # 自己成了新的占锁大户。锁外等待才是真「给总线留余量」。
            _backoff_ms = self._backoff.extra_gap_ms(unit)
            if _backoff_ms > 0:
                _b_base = (self._last_tx_end if self._last_tx_end > 0
                           else loop.time())
                _b_delay = _b_base + _backoff_ms / 1000.0 - loop.time()
                if _b_delay > 0:
                    await asyncio.sleep(_b_delay)
            pdu = struct.pack(">BHH", function, address, count)
            loop = asyncio.get_event_loop()
            deadline = loop.time() + 0.5
            while True:
                async with self._lock:
                    # [第二层让位] 已排进锁队列：拿到锁若发现有控制帧在等
                    # ⇒ 释放让位重排（控制帧直接 acquire 插到最前）。
                    if priority or self._prio_waiters == 0                         or loop.time() >= deadline:
                        data = await self._with_retry(pdu, unit, retries=retries)
                        acquired = True
                        break
                await asyncio.sleep(0.005)
        finally:
            if priority:
                self._prio_waiters -= 1
        if function in (1, 2):
            bits = []
            for i in range(count):
                byte_i, bit_i = divmod(i, 8)
                bits.append((data[byte_i] >> bit_i) & 1 if byte_i < len(data) else 0)
            return bits
        if len(data) < count * 2:
            raise ModbusError("读回寄存器不足：需要 %d 实际 %d"
                              % (count, len(data) // 2))
        return list(struct.unpack(">%dH" % count, data[:count * 2]))

    async def _yield_to_priority(self, priority):
        """[控制帧插队 2026-12-09] 普通事务在拿锁前给控制帧让路。

        asyncio.Lock 是 FIFO：各设备 poll 任务同时醒来挤一把锁时，控制帧
        排队尾要等一整圈（板端实测贡献了 4~5s 延迟里的大头）。让路带
        0.5s 上限——控制风暴时轮询最多迟半秒，不会饿死。
        """
        if priority:
            self._prio_waiters += 1
            return
        loop = asyncio.get_event_loop()
        deadline = loop.time() + 0.5
        while self._prio_waiters > 0 and loop.time() < deadline:
            await asyncio.sleep(0.005)

    async def write_single(self, function, address, value, unit=None,
                           priority=False):
        """写单个寄存器(FC06) / 单线圈(FC05)。

        :param priority: 控制帧插队——置位后普通轮询事务会在拿锁前让路
                         （见 _yield_to_priority）；设备层控制下发用它。
        """
        await self._yield_to_priority(priority)
        # [计数对称 2026-12-14 实锅] 同 read：+1 后必须 finally -1（此前
        # 真机版漏递减 → 第一个控制帧后 _prio_waiters 永久 ≥1 → 每笔轮询
        # 事务让位等满 0.5s → 轮转周期暴涨，见 read 内注释）。
        acquired = False
        try:
            pdu = struct.pack(">BHH", function, address, value & 0xFFFF)
            loop = asyncio.get_event_loop()
            deadline = loop.time() + 0.5
            while True:
                async with self._lock:
                    if priority or self._prio_waiters == 0                         or loop.time() >= deadline:
                        await self._with_retry(pdu, unit)
                        acquired = True
                        return True
                await asyncio.sleep(0.005)
        finally:
            if priority:
                self._prio_waiters -= 1

    async def write_registers(self, address, values, unit=None):
        """写多个寄存器(FC16)。values：寄存器值列表（各 0~0xFFFF）。

        [为什么需要] K24 加药流量计的时间戳是 2 字量（0x0015 连写，
        PDF §4.2.2.2）；FC06 只写单字表达不了。
        """
        if not values or len(values) > 123:
            raise ModbusError("FC16 写入数非法：%d" % (len(values),))
        body = struct.pack(">BHHB", 16, address, len(values),
                           len(values) * 2)
        body += struct.pack(">%dH" % len(values),
                            *(int(v) & 0xFFFF for v in values))
        async with self._lock:
            await self._with_retry(body, unit)
        return True
