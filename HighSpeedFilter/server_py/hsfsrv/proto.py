# -*- coding: utf-8 -*-
"""高速过滤器服务端 —— 线协议常量（与 C 侧头文件逐字对齐）。

本文件是「线格式唯一权威」的 Python 镜像，**不写业务逻辑**，改动必须与
下列 C 头文件同步（两侧任一侧漂移都会让客户端静默丢弃整帧）：

    Src/XCore/XProtocol/XLink/XLink_config.h     版本/帧头/心跳/认证/上限
    Src/XCore/XProtocol/XLink/XLinkProto.h       消息类/会话子码/能力位/角色
    HighSpeedFilter/common/XhsfLinkProto.h       命令号/主题号/键名

约定：
  * XLink 线上**一律小端**（帧头与载荷内的整型字段都是）。
  * Modbus 线上**一律大端**（MBAP 与 PDU 的数据区），CRC16 低字节在前。
  * 字符串一律 UTF-8，**不含**结尾 NUL（长度由字段给出）。
"""

from . import ports

# ============================================================================
#                          XLink 协议基座
# ============================================================================

XLINK_VERSION = 0x0200          # 主版本 0x02 → 帧头 16 字节（主版本不一致即断链）
XLINK_HEADER_SIZE = 16
XLINK_MAX_PAYLOAD = 16 * 1024
XLINK_TOPIC_USER_BASE = 0x00010000

#: 心跳：对端静默超过 XLINK_HEARTBEAT_INTERVAL_MS 即主动发一帧；
#: 自身静默超过 XLINK_HEARTBEAT_TIMEOUT_MS 判链路断开。
XLINK_HEARTBEAT_INTERVAL_MS = 1000
XLINK_HEARTBEAT_TIMEOUT_MS = 6000
XLINK_HEARTBEAT_TICK_MS = 250

XLINK_HANDSHAKE_TIMEOUT_MS = 5000
XLINK_AUTH_TIMEOUT_MS = 5000
XLINK_AUTH_FAILURE_LIMIT = 3

#: 认证：盐/摘要/用户名字节数、口令派生迭代次数。
XLINK_AUTH_SALT_BYTES = 16
XLINK_AUTH_NONCE_BYTES = 32
XLINK_AUTH_HASH_ITERATIONS = 10000
XLINK_AUTH_NAME_BYTES = 32
XLINK_AUTH_TEXT_BYTES = 96

# ---- 消息类 ----------------------------------------------------------------
MSGCLASS_SESSION = 0
MSGCLASS_REQUEST = 1
MSGCLASS_RESPONSE = 2
MSGCLASS_PUBLISH = 3
MSGCLASS_SUBSCRIBE = 4
MSGCLASS_UNSUBSCRIBE = 5
MSGCLASS_FILE = 6

VALID_MSGCLASS = (0, 1, 2, 3, 4, 5, 6)

# ---- 载荷数据类型 ----------------------------------------------------------
DATATYPE_RAW = 0
DATATYPE_JSON = 1
DATATYPE_BSON = 2
VALID_DATATYPE = (0, 1, 2)

# ---- 会话子码（msgClass=Session 时的 msgCode） -----------------------------
SESSION_HELLO = 1
SESSION_HELLO_ACK = 2
SESSION_HEARTBEAT = 3
SESSION_GOODBYE = 4
SESSION_AUTH_REQUEST = 5
SESSION_AUTH_CHALLENGE = 6
SESSION_AUTH_RESPONSE = 7
SESSION_AUTH_RESULT = 8

# ---- Goodbye 原因（载荷首字节） --------------------------------------------
GOODBYE_NORMAL = 0
GOODBYE_PROTOCOL = 1
GOODBYE_AUTH_FAILED = 2
GOODBYE_AUTH_REQUIRED = 3
GOODBYE_TIMEOUT = 4
GOODBYE_SERVER_SHUTDOWN = 5

# ---- 能力位（Hello/HelloAck 载荷 u16） ------------------------------------
CAP_NONE = 0x0000
CAP_ZLIB = 0x0001
CAP_TLS = 0x0002
CAP_SNAPSHOT = 0x0004
CAP_REQUEST_TIMEOUT = 0x0008
CAP_AUTH = 0x0010
CAP_FILE_TRANSFER = 0x0020

# ---- 角色与认证结果 --------------------------------------------------------
# [四档角色——追加不重排] 0=匿名（只读）/ 1=普通用户（只读+下载）/
# 2=管理员（全权）/ 3=操作者（只读+下载+设备控制）。
# Operator 刻意取追加值 3 而不是插到 1/2 之间：账户库已落盘上线，
# 把 Admin 从 2 改成 3 会让存量 root（role=2）静默降级。故**禁止用数值
# 大小比较角色**，一律走 permissions 模块的权限点判定。
ROLE_ANONYMOUS = 0
ROLE_USER = 1
ROLE_ADMIN = 2
ROLE_OPERATOR = 3

# ---- 权限位（与 C 侧 XAccessPerm 逐值一致） --------------------------------
PERM_VIEW = 1 << 0             # 查看遥测/快照/历史
PERM_DEVICE_CONTROL = 1 << 1   # 设备控制（操作者+）
PERM_MODE_SWITCH = 1 << 2      # 手/自动切换（管理员）
PERM_AUTO_CONTROL = 1 << 3     # 自动运行启停（管理员）
PERM_ACCOUNT_ADMIN = 1 << 4    # 账户/服务端配置（管理员）
PERM_DOWNLOAD = 1 << 5         # 数据下载/导出（普通用户+；追加位）
PERM_ALL = 0x3F

# ---- 登录结果码（AuthResult 载荷首字节）---------------------------------
#
# 与 C 侧 `Src/XCore/XProtocol/XLink/XLinkProto.h` 的 `XLinkAuthStatus`
# 逐值一致。**语义分永久/瞬时两类**（2026-11-09 根修）：
#   · 永久：BAD_USER（用户不存在）/ BAD_PASSWORD / LOCKED / NO_CREDENTIAL
#           —— 客户端停自动重连，留在登录窗。
#   · 瞬时：REJECTED —— **登录策略**拒绝（同账并发「该账户已在线」/
#           会话数已达上限）。服务端（本文件所在实现 + C 侧
#           XLinkSessionAuthLookup_Rejected）必须用它，**不得**伪造成
#           BAD_USER/BAD_PASSWORD：客户端据此退避重试，旧会话一被回收即
#           自动恢复。若伪装成凭据错误，一次链路抖动会让已登录界面永久
#           全 `--`（实锅）。
#           TIMEOUT / PROTOCOL 同属瞬时（链路噪声）。
# 客户端镜像：`client_py/hsfsrv_client/proto.py` 同值同注释。
AUTHSTATUS_OK = 0
AUTHSTATUS_BAD_USER = 1
AUTHSTATUS_BAD_PASSWORD = 2
AUTHSTATUS_LOCKED = 3
AUTHSTATUS_REJECTED = 4
AUTHSTATUS_NO_CREDENTIAL = 5
AUTHSTATUS_TIMEOUT = 6
AUTHSTATUS_PROTOCOL = 7

#: 瞬时拒绝（REJECTED）后的自动重连上限（次数）。镜像 C 侧
#: `XLINK_config.h` 的 XLINK_AUTH_REJECT_RETRY_LIMIT（客户端消费；
#: 服务端仅登记以保持常量表同步）。
XLINK_AUTH_REJECT_RETRY_LIMIT = 30

AUTH_METHOD_ITERATED_HMAC = 1
AUTH_PROOF_DOMAIN = 0x01

# ============================================================================
#                        HSF 业务命令号 / 主题号
# ============================================================================

#: **协议规格**里的默认端口（与 C 版 XhsfLinkProto.h 一致），从 ports 取。
#:
#: 注意：这是「C 版规范值」，**不是** Python 版服务端实际监听的端口。
#: 本服务的端口见 `ports.PY_SERVER_PORT`（缺省 6200，刻意与 C 版错开，
#: 好让两套服务端同机并存、互不抢占）。
HSF_XLINK_DEFAULT_PORT = ports.C_SERVER_PORT

CMD_VFD_CONTROL = 0x0101
CMD_VFD_SNAPSHOT = 0x0102
CMD_AI_SNAPSHOT = 0x0103
CMD_TEMPHUM_SNAPSHOT = 0x0104
CMD_RUN_MODE = 0x0105
CMD_FLOWMETER_SNAPSHOT = 0x0106
CMD_DEVICE_HEALTH = 0x0107
#: 数字量（16DI/16DO）快照请求。载荷 {"dev":int}；应答见 app.handle_digital。
CMD_DIGITAL_SNAPSHOT = 0x0108
#: 数字量 DO 控制。载荷 {"dev":int,"do":int,"on":bool} 单点，
#: 或 {"dev":int,"mask":int,"values":int} 整组；需 root + 手动模式。
CMD_DIGITAL_CONTROL = 0x0109

TOPIC_VFD_STATUS = 0x00010001
TOPIC_AI_STATUS = 0x00010002
TOPIC_TEMPHUM_STATUS = 0x00010003
TOPIC_FLOWMETER_STATUS = 0x00010004
TOPIC_DEVICE_HEALTH = 0x00010005
#: 数字量遥测（逐模块一帧，载荷含 dev 区分 0/1）。
TOPIC_DIGITAL_STATUS = 0x00010006

# ============================================================================
#                              载荷键名
# ============================================================================

KEY_SIDE = "side"
KEY_OK = "ok"
KEY_ERR = "err"
KEY_MODE = "mode"
KEY_AUTO = "auto"
#: 自动控制器的**运行状态**（bool）：自动逻辑此刻是否真的在跑。
#:
#: [为什么与 KEY_AUTO 并存] 两者是不同的问题：
#:   · `auto`        —— 现在是不是自动**模式**（人选的运行方式）
#:   · `autoRunning` —— 自动**控制器**有没有真的在跑（服务端实际状态）
#:
#: 正常实现下两者同步（进自动就启动控制器），但一旦出现"模式显示自动、
#: 控制器却没启动"（装配时序错、控制器崩过、将来做暂停/单步），只报 `auto`
#: 的界面会显示"自动在跑"而实际什么都不做 —— 这是最难查的一类假正常。
#: 分开报，界面才能把"模式=自动但控制器已停"如实呈现出来。
KEY_AUTO_RUNNING = "autoRunning"
KEY_DEV = "dev"
KEY_NAME = "name"
KEY_DI = "di"
KEY_DO = "do"
KEY_COUNT = "count"
#: 全量帧标志：True=全量（带通道名等"一次下发"字段，客户端据此重建点表并
#: 收名字）；False=周期增量帧（只带状态/数值）。
#: [2026-11-05 补齐] C 端服务端一直有这个键（HsfServerApp.c 的
#: hsfAppEncodeXxx(bool full)），Python 端与模拟器都没发 —— 跨端不一致：
#: 客户端只在 full=True 时解析名字，于是"点有了但全都没名字"。
KEY_FULL = "full"
KEY_VALID = "valid"
KEY_STALE_MS = "staleMs"
KEY_MASK = "mask"
KEY_VALUES = "values"
KEY_ON = "on"

# ---- 数字量通道名（服务端是名字的唯一事实源）----
#
# [为什么名字必须由服务端下发] 哪些口被电磁阀占用、每个口是"开到位"还是
# "关到位"，全是**现场接线**，客户端不该知道。名字在服务端由
# valve_bank 的点位映射**自动推导**（见 app.encode_digital），接线一改
# 客户端零改动就跟着变。
#
# 键名形如 "din16" / "don16"（通道号接在后面）：
#: DI 通道名键格式（%d = 通道号）。
KEY_DI_NAME_FMT = "din%d"
#: DO 通道名键格式（%d = 通道号）。
KEY_DO_NAME_FMT = "don%d"

#: 设备健康快照键（与 C 侧 HsfAppHealthEntry → BSON 的拼法一致）。
KEY_DEV_COUNT = "devCount"
KEY_DEV_SEQ = "seq"
KEY_DEV_TS = "ts"

# ============================================================================
#                        VFD 口径（XVfdDevice / XVfdCodec）
# ============================================================================

#: 控制动作（XVfdOperation 数值）。载荷键 op 取值必须在此集合内，
#: 与 C 侧 XVfdCodec 的 xvfdCodecFillControl 白名单一致。
OP_NONE = 0
OP_READ_STATUS = 1
OP_SET_FREQUENCY = 2
OP_SET_SPEED = 3
OP_START = 4
OP_STOP = 5
OP_FREE_STOP = 6
OP_QUICK_STOP = 7
OP_RESET_FAULT = 8
OP_JOG = 9
OP_SELECT_PRESET_SPEED = 10
OP_SET_PRESET_SPEED_HZ = 11
OP_SET_ACCEL_DECEL = 12
OP_SET_PID_TARGET = 13
#: 点动释放（自定义 op，避开 XVfdOperation 值域；见 XhsfLinkProto.h）。
OP_JOG_RELEASE = 101

VALID_CONTROL_OPS = (
    OP_START, OP_STOP, OP_FREE_STOP, OP_QUICK_STOP, OP_JOG, OP_RESET_FAULT,
    OP_SET_FREQUENCY, OP_SET_SPEED, OP_SET_PID_TARGET, OP_SELECT_PRESET_SPEED,
    OP_JOG_RELEASE,
)

#: 控制载荷键名（XVfdCodec 的 XVFD_CODEC_KEY_*）。
KEY_OP = "op"
KEY_REV = "rev"
KEY_HZ = "hz"
KEY_RPM = "rpm"
KEY_VAL = "val"
KEY_IDX = "idx"
#: [手动加速度 2026-11-26] 控制载荷可选键（rpm/s，>0 才生效）：启动/点动/调速前先写满量程加速时间（额定转速 ÷ 加速度），与自动模式 stirAccelRpmS 同一条数学。缺省不带 = 不碰参数。
VFD_ACCEL_RPM_S = "accelRpmS"

#: 运行状态（XVfdRunState）。
RUN_UNKNOWN = 0
RUN_STOPPED = 1
RUN_READY = 2
RUN_RUNNING_FORWARD = 3
RUN_RUNNING_REVERSE = 4
RUN_JOG_FORWARD = 5
RUN_JOG_REVERSE = 6
RUN_ACCELERATING = 7
RUN_DECELERATING = 8
RUN_CONSTANT_SPEED = 9
RUN_DC_BRAKING = 10
RUN_FREE_STOPPING = 11
RUN_QUICK_STOPPING = 12
RUN_FAULT = 13

#: 遥测键列表（XVfdCodec 的 s_telemetryKeys，位号 → 线上键名）。
#: 顺序即 BSON 字段写入顺序，与 C 侧逐字节一致。
VFD_TELEMETRY_FIELDS = (
    (0,  "runState",          "i32"),
    (2,  "running",           "bool"),
    (3,  "faulted",           "bool"),
    (5,  "reverse",           "bool"),
    (8,  "jogActive",         "bool"),
    (7,  "remote",            "bool"),
    (10, "setFreqHz",         "f64"),
    (11, "outputFreqHz",      "f64"),
    (14, "outputVoltageV",    "f64"),
    (15, "outputCurrentA",    "f64"),
    (16, "busVoltageV",       "f64"),
    (18, "outputPowerKw",     "f64"),
    (20, "torquePercent",     "f64"),
    (21, "speedRpm",          "f64"),
    (39, "faultCode",         "u32"),
)

#: 有效掩码键（恒出现，即使无任何字段有效）。int64。
KEY_VALID_MASK = "vm"

# ============================================================================
#                        电磁阀（6 路，1 DO + 2 DI 反馈）
# ============================================================================

#: 电磁阀路数。
HSF_VALVE_COUNT = 6

#: 电磁阀快照请求（Response = 6 路状态 BSON）。载荷空。
CMD_VALVE_SNAPSHOT = 0x0110
#: 电磁阀手动开关（Request 载荷 = {"index":int, "on":bool}；需 root + 手动模式）。
CMD_VALVE_CONTROL = 0x0111
#: 电磁阀遥测周期推送主题（载荷 = 6 路状态 BSON）。
TOPIC_VALVE_STATUS = 0x00010007

#: 阀动作超时告警主题（载荷 = 单条告警 BSON）。
#:
#: [⚠ 口径订正 2026-11-09] 阀告警**实际并不走本主题**：与 C 侧
#: HsfServerApp.c hsfAppPushValveAlarms 同口径，告警随 0x00010007
#: （TOPIC_VALVE_STATUS）**合帧推送**——载荷带 "alarms" 数组 + "ac" 条数
#: 键（见 app._publish_valve_alarms），客户端按"载荷里有 alarms 就走告警
#: 分支"处理。本主题 0x00010008 为**遗留未用**：编号保留不回收（防止将来
#: 新主题复用此号造成新旧客户端错配），勿在其上启用新语义。
#:
#: [历史备注] 当初单独开主题的理由（周期推送与事件混推会刷屏/漏订阅）
#: 依然成立，只是落地方案改为"同主题内事件帧与状态帧按键空间区分"
#: （状态用 v{i}_* 前缀，事件用 alarms 数组），效果等价。
TOPIC_VALVE_ALARM = 0x00010008


# ============================================================================
#                  浊度仪与进水泵（监视页"水质"区）
# ============================================================================

#: 浊度仪台数（两台，同一 485 口不同站号）。
HSF_TURBIDITY_COUNT = 2
#: 浊度仪快照请求（Response = 两台浊度 BSON）。载荷空。
CMD_TURBIDITY_SNAPSHOT = 0x0112
#: 浊度仪遥测周期推送主题（载荷 = 两台浊度 BSON）。
TOPIC_TURBIDITY_STATUS = 0x00010009

#: 泵台数（2026-12-07：2 台 —— 进水泵 DO6 + 加药搅拌泵 DO10，均为
#: 数字量模块上的 IO 直控 DO，与自动模式的 stirPump（变频器调速）是
#: 两回事；加药搅拌泵作为自动模式设备 id dosingStirPump 进 AUTO_DEVICES
#: 尾部，动作执行照 inletPump 先例走 PumpBank）。结构上仍留多台位置
#: （config.pump_items 已允许 4 台，超台数截断）。
HSF_PUMP_COUNT = 2

#: 进水泵快照请求（Response = 泵状态 BSON）。载荷空。
CMD_PUMP_SNAPSHOT = 0x0113
#: 进水泵开关（Request 载荷 = {"index":0, "on":bool}；需 root + 手动模式）。
CMD_PUMP_CONTROL = 0x0114
#: 进水泵遥测周期推送主题（载荷 = 泵状态 BSON）。
TOPIC_PUMP_STATUS = 0x0001000A

# ---- 自动运行控制（⚠ 与"切模式"是两件事）----

#: 自动运行控制（Request 载荷 = {"op":int}；需 root；启动还须自动模式）。
#:
#: [为什么单独一条命令] 把"切到自动模式"和"开始自动运行"合成一个动作是
#: **危险的**：操作员只想切模式，设备就立刻被自动逻辑驱动。现场反馈
#: "默认应该是停止状态，不然太危险"。故：
#:
#:     CMD_RUN_MODE(mode=1) → 授权自动（远程控制被禁），控制器**仍停**
#:     CMD_AUTO_CONTROL(op=1) → 人才真正按下"开始自动运行"
#:
#: 同理，服务端重启后即使配置里是自动模式，控制器也**一律不自动启动**
#: （断电/升级重启不该让设备自己动起来）。
#:
#: [op 操作字（2026-11-05 C 侧对齐新增，向后兼容）] {"op":int} 四板斧：
#: 启动/停止/急停/复位；老载荷 {"on":bool} 仍受理（true≈op1 / false≈op2），
#: op 键存在时优先生效。急停锁存：复位（op=4）前拒绝启动，复位只回停止态。
CMD_AUTO_CONTROL = 0x0115

#: op 操作字：启动自动运行（须已处自动模式）。
AUTO_OP_START = 1
#: op 操作字：停止自动运行（永远放行）。
AUTO_OP_STOP = 2
#: op 操作字：急停（锁存；复位前拒绝启动；永远放行）。
AUTO_OP_ESTOP = 3
#: op 操作字：复位（解除急停锁存，回到停止态；不是重新启动）。
AUTO_OP_RESET = 4
#: op 操作字：**选择自动模式**（只记粘性 + 持久化，不启动不动设备）——
#: 现场启动按钮用「上次选中的」（粘性）；客户端主界面的模式下拉在
#: activated 时发本 op 同步选择，使服务端重启/首启后的粘性与界面一致
#: （2026-11-13 板端实锅：物理启动键被拒「未选择自动模式」即粘性为空）。
AUTO_OP_SELECT = 5

#: 自动运行告警推送主题（载荷 = 单条告警 BSON {kind,atMs,text}；事件驱动）。
#:
#: [与 C 侧 XhsfLinkProto.h TOPIC_AUTO_ALARM 同号] 远程管理闭环：
#: 订阅本主题监视自动运行异常 + AUTO_CONTROL 远程启停/急停/复位。
#: 告警类型值与 C 侧 XAutoControlAlarmKind 逐值一致（AUTO_ALARM_*）。
TOPIC_AUTO_ALARM = 0x0001000B

#: 相机画面推送主题（2026-11-19 新增；与 C 侧 HSF_TOPIC_CAMERA_FRAME 同号）。
#:
#: [载荷是 RAW 二进制，不是 BSON] 两端 bson.py 只实现 0x01/0x02/0x03/0x04/
#: 0x08/0x0A/0x10/0x12，**binary(0x05) 遇未知类型直接 raise** ⇒ 画面字节
#: 只能走协议层的 DATATYPE_RAW。
#: [为什么必须分片] XLink 单帧载荷上限 16KB（XLINK_MAX_PAYLOAD）⇒ 一张
#: 704x704 的 JPEG（实测 41KB）塞不进；超限会让客户端 decode_header 返回
#: None ⇒ **整会话断链**（不是丢一帧）。⇒ 服务端切片推，客户端组帧。
TOPIC_CAMERA_FRAME = 0x0001000C

# ---- 相机画面分片格式（三端逐值一致，勿单端改）----
#:
#: 帧负载 = topicId(4B，XLink 既有规则) + 片头(16B) + 片数据。
#: 片头（**小端**，16 字节）：
#:   u16 magic   = 0x4341 ('CA')  防错帧
#:   u32 frameId 帧序号（同一帧所有片相同）
#:   u16 seq     片序号（从 0 开始）
#:   u16 total   本帧总片数
#:   u16 width   图像宽
#:   u16 height  图像高
#:   u16 flags   bit0=首片, bit1=末片
#:
#: [组帧规则，三端一致] ① seq==0 时丢弃同 frameId 的旧缓冲（覆盖式）；
#: ② 收齐 total 片且带末片标记 ⇒ 校验 JPEG 头尾(FFD8…FFD9)⇒ 交给显示层；
#: ③ **丢片即丢整帧**（下一帧 seq==0 到来时未收齐的旧缓冲直接丢，不等超时）；
#: ④ 服务端只发最新帧的分片，慢客户端自然丢帧、不堆积；
#: ⑤ **没人订阅相机主题时一帧都不推**（用户 2026-11-19 口径：只在客户端
#:    打开相机界面要看画面的时候才推送）⇒ 采集照常，推送按订阅门控。
CAM_FRAME_MAGIC = 0x4341
CAM_FRAME_HDR_LEN = 16
#: 单片数据上限：XLink 16KB 减去 topicId(4) 与片头(16)，留余量。
CAM_CHUNK_MAX = 12288
#: 分片片头**位标志**。
CAM_FRAME_FLAG_FIRST = 0x0001
CAM_FRAME_FLAG_LAST = 0x0002

#: 自动运行告警类型：动作下发失败。
AUTO_ALARM_ACTION_FAILED = 1
#: 自动运行告警类型：依赖设备不可用。
AUTO_ALARM_DEVICE_UNAVAILABLE = 2
#: 自动运行告警类型：逻辑自定义。
AUTO_ALARM_CUSTOM = 3
#: 自动运行告警类型：急停触发。
AUTO_ALARM_ESTOP = 4
#: 自动运行告警类型：模式序列阀动作超时（到位等不到）。2026-11-11 新增，
#: [与 client_py proto、C 侧 XhsfLinkProto.h HSF_AUTO_ALARM_VALVE_TIMEOUT
#: 已逐值同步——两端客户端的报警页落表消费它]。
AUTO_ALARM_VALVE_TIMEOUT = 5
#: 自动运行告警类型：**流量计报警**（上限/下限/空管/系统；含"进水泵开着
#: 仍报空管"的保护动作）。2026-11-15 新增，
#: [与 C 侧 XhsfLinkProto.h HSF_AUTO_ALARM_FLOWMETER 逐值同步]。
#:
#: [为什么要单开一类] 流量计的报警位此前只作为遥测里的一个位图
#: （TOPIC_FLOWMETER_STATUS 的 alarms 键）下发，界面在水质页显示文字，
#: **不进报警页、也不进 alarms 表** ⇒ 现场问"什么时候报的空管"查无实据。
#: 现在按**边沿**（报警位出现/消失）推一条事件，落进客户端报警表 + alarms 表。
AUTO_ALARM_FLOWMETER = 6

#: 自动运行告警类型：**设备故障**（变频器故障等设备级故障）。
#:
#: [2026-11-15 用户定案] 凡是**进了报警历史表**的故障级告警，都要：
#:   ① **锁存**（故障消失也不自动解锁，必须人工复位）；
#:   ② **自动停止设备**；
#:   ③ **必须手动复位**才允许再次启动设备（手动模式的远程控制同样被拒）。
#: 变频器故障此前只出现在设备健康里（首页设备表/报警页的健康行），
#: **不进报警历史表、也不锁存、不停机** —— 设备带着故障继续跑。
AUTO_ALARM_DEVICE_FAULT = 7
#: 自动运行告警类型：**压差过高**（运行保护的压差过大动作；2026-11-15）。
#: 与 client_py proto / C 侧 XhsfLinkProto.h HSF_AUTO_ALARM_PRESS_HIGH
#: 逐值同步。
AUTO_ALARM_PRESS_HIGH = 8

#: 自动运行告警类型：**设备离线**（设备掉线保护；2026-12-03 新增）。
#:
#: [号段] 8 压差过高 / 9 电箱超温 / 10 电机超温 / 11 进水压力过高 /
#: 12 出水压力过高之后，**13 = 设备离线**（与现有 1~12 不冲突）。
#: [语义] 设备"采不到数据"（离线或数据过期）的**边沿**（正常→掉线）推一条；
#: 自动模式下配置了「掉线停机」的设备顺带**锁存 + 停设备**（需人工复位）；
#: 非自动模式只告警不停不锁。帧带 dev 键（KIND_*），客户端报警页按它显示
#: 设备类别。[两端同步点] 与 client_py / webui_py 的 proto.py 逐字同值。
AUTO_ALARM_DEVICE_OFFLINE = 13

#: 告警帧里的**设备类别**键（int；proto.KIND_*）。
#:
#: [为什么加这个键] 告警帧原本只有 {kind,atMs,text} ⇒ 客户端落表时设备
#: 类别只能写死"自动运行" ⇒ 流量计报警那一行的"类型"列会显示"自动运行"，
#: 与现场实际设备不符。带上设备类别后，客户端按自己的 KIND_TEXT 表翻译，
#: 流量计告警显示成"流量计"。
#:
#: [缺键兼容] 缺该键 = 老服务端 ⇒ 客户端按"自动运行"处理（不崩、不改
#: 老行为）。键名与 C 侧 XhsfLinkProto.h HSF_KEY_AUTOALARM_DEV 同字面。
KEY_AUTOALARM_DEV = "dev"

# ---- 自动模式（产水/反洗/顺洗 + 预留「自动」组合；2026-11-11 新增）----
#
#: [两端同步点] 与 client_py/hsfsrv_client/proto.py 的同名常量逐值同步
#: （那边先落地，界面先行）；C 侧 XhsfLinkProto.h 待 C 端实现模式序列时
#: 一并补。config "auto" 节的存储与运行期消费在服务端（本文件常量 +
#: config.py AutoModeConfig + autocontrol.py 模式状态机）。
#: [C 端扩展键 2026-11-13] C 服务端的 auto 节另收发 "buttons" 子节
#: （按键触点类型 normallyClosed + 去抖 debounceMs，对齐 Python 的
#: buttons.items.normally_closed / button_debounce_ms 配置链）——Python
#: 服务端不经 0x0117 收发它（走自己的 cfg 文件）；GET 应答若带 buttons
#: 子节，Python 客户端按「应答缺键不误改」纪律忽略即可。
CFG_SECTION_AUTO = "auto"

#: 自动模式 id（协议稳定 id, 界面显示名）。顺序＝客户端下拉顺序。
#:
#: [这是「能运行 + 能选 + 能配」的集合] 首页「模式」下拉、服务端启动闸
#: （mode_config_error / op=5 选模式）、远端设置的配置块都按它。
#: **组合循环「自动（流量循环）」的子模式另见 AUTO_CYCLE_MODES**（三个，
#: 不含放水）——2026-11-18 用户订正：「放水模式不进自动模式」指的是**不进
#: 流量循环**，它本身是可以选来启动的普通自动模式。
AUTO_MODES = (
    ("produce", "产水模式"),
    ("backwash", "反洗模式"),
    ("rinse", "顺洗模式"),
    ("drain", "放水模式"),
    # [搅拌模式 2026-11-27 用户「默认配置下拉再增加一个搅拌」]
    # 只跑搅拌泵的独立模式（加药/清洗用）：设备由模式配置勾选
    # （通常只 stirPump），参数/触发与其它模式同款。加在**末尾**：
    # 既有顺序与下标语义不变。
    ("stir", "搅拌模式"),
)

#: **组合循环「自动（流量循环）」参与循环的子模式集合**（**缺省有序列表**：
#: 产水→反洗→顺洗）。
#:
#: [2026-11-18 从"口径声明"升级为"缺省列表"] 原先这里只是一份**口径声明**
#: （没人读它，循环链是硬编码的 _CYCLE_PRODUCE/_CYCLE_BACKWASH/_CYCLE_RINSE
#: 三常量）⇒ 现场想改参与循环的模式/顺序就得改代码。现在**参与循环的模式与
#: 顺序都可配**（auto.cycle 子节的 cycleModes），本常量降级为**缺省值**：
#:   · 缺省＝产水→反洗→顺洗（与旧硬编码行为一致 ⇒ 老配置零改动）；
#:   · 放水**可以**被配置进循环（旧的「循环里没有放水」只是缺省，不是禁令）。
#:
#: [有序] 第一个元素＝**主运行阶段**（按压差/定时兜底切换），其余元素按
#: 各自时长到期切换；最后一个的下一个＝第一个（闭环）。
AUTO_CYCLE_MODES = (
    ("produce", "产水模式"),
    ("backwash", "反洗模式"),
    ("rinse", "顺洗模式"),
)
#: 组合模式「自动」：已实现（2026-11-12 用户定案）——按流量循环调用上面
#: 三个模式（产水→（压差或定时兜底）→反洗→顺洗→产水，直到人按停止；
#: 停止/急停从记忆阶段继续，复位从头）。启动按循环配置校验（未启用/
#: 子模式缺设备明确拒并回原因，不静默、不假跑）。
#:
#: [2026-11-18 配置化] 循环的**参与模式与顺序改由配置决定**（见
#: CFG_AUTO_CYCLE_MODES / AUTO_CYCLE_MODES_DEF）——本行的三个模式只是
#: **缺省**参与列表，不是硬编码的链。
AUTO_MODE_AUTO = "auto"
AUTO_MODE_IDS = tuple(m for m, _t in AUTO_MODES) + (AUTO_MODE_AUTO,)

#: **参与循环的模式池**（＝ AUTO_MODES 的 id 集合：产水/反洗/顺洗/放水）。
#:
#: [为什么不是三模式] 2026-11-18 起「参与循环的模式」可配置 ⇒ 池子必须
#: 与**可配置模式集合**同源（AUTO_MODES），否则放水永远选不进来。
AUTO_CYCLE_MODE_POOL = tuple(m for m, _t in AUTO_MODES)

#: **可配置**的自动模式集合（远端设置「自动模式配置」卡的块）。
#:
#: [2026-11-18 订正] 与 AUTO_MODES **同源**（四个：产水/反洗/顺洗/放水）——
#: 用户先要求「放水模式不进自动模式」，现场看板上拉没有它 ⇒ 订正为：
#: 放水是**可配置、可选、可启动**的普通自动模式。
#: [2026-11-18 再订正] 「放水不进组合循环」也**不再是禁令**：循环的参与
#: 模式改为**可配置**（AUTO_CYCLE_MODE_POOL 里都能选），缺省列表里没有它
#: 只是缺省值（AUTO_CYCLE_MODES_DEF）。配置块与可运行集合同源 ⇒ 不必再拆
#: 两个表。
#:
#: [缺省口径] 放水模式的缺省**拷贝三模式**的缺省（不勾设备、搅拌电机
#: 1440rpm 正转、停止关阀复位=True、急停保持现状=False、两个换相
#: 策略=先停再启）——服务端 config._default_auto_mode() 一份代码生成，
#: 不另写第二份。
AUTO_CONFIG_MODES = AUTO_MODES
AUTO_CONFIG_MODE_IDS = tuple(m for m, _t in AUTO_CONFIG_MODES)

#: 模式内可勾选启动的设备（协议稳定 id, 界面显示名）。
#: valve1..6 = 6 台电动球阀（DO=i）；stirPump = 变频器搅拌泵；
#: inletPump = 进水泵（DO6）。
#:
#: [阀显示名 2026-11-23 用户口径] 6 台阀按工艺位号命名（含编号，**逐字**
#: 与 config.VALVE_DEFAULT_NAMES 一致）：产水阀(1) / 反洗进水阀(2) /
#: 进水阀(3) / 排空阀(4) / 反洗出水阀(5) / 顺洗出水阀(6)。协议 **id 不变**
#: （valve1..6）⇒ 设备选择载荷/自动模式配置/历史报表零影响，只改显示名。
AUTO_DEVICES = (
    ("valve1", "产水阀(1)"),
    ("valve2", "反洗进水阀(2)"),
    ("valve3", "进水阀(3)"),
    ("valve4", "排空阀(4)"),
    ("valve5", "反洗出水阀(5)"),
    ("valve6", "顺洗出水阀(6)"),
    ("stirPump", "搅拌泵"),
    ("inletPump", "进水泵"),
    # [调节阀 2026-12-05] 两台可配置固定开度/流量闭环的调节阀。
    ("inletValve", "进水调节阀"),
    ("dosingValve", "加药调节阀"),
    # [加药搅拌泵 2026-12-07 用户口径] PumpBank index 1（DO10，IO 直控，
    # 无反馈——动作执行照 inletPump（DO6 泵）先例：泵相 set_pump(1, on)；
    # 停止/急停/换相收尾由 _stop_pumps 遍历全 bank 天然覆盖。与 stirPump
    # （变频器调速）是两回事。**缺省不勾选**：各模式 devices 缺省不含它。
    ("dosingStirPump", "加药搅拌泵"),
    # [加药计量泵 2026-12-12] 雷德西浦电磁计量泵（路 A 115200·站 9，
    # 寄存器 0x0002=频率百分比、0x0003=使能）。**缺省不勾选**：各模式
    # devices 缺省不含它。三端 AUTO_DEVICES 同序同值追加末尾。
    ("dosingPump", "加药计量泵"),
)
AUTO_DEVICE_IDS = tuple(d for d, _t in AUTO_DEVICES)

#: [调节阀闭环 2026-12-05 用户口径] 自动模式设备清单新增两台调节阀：
#:   · inletValve  = 智能执行器1（已改名「进水调节阀」，485 阀位式）
#:   · dosingValve = 加药调节阀（RS485 比例调节阀）
#: 每个模式可分别给这两台配「固定开合度」或「流量闭环（PID）」。
AUTO_VC_KEY = "valveControl"
AUTO_VC_DEVICES = ("inletValve", "dosingValve")
AUTO_VC_MODE = "mode"
AUTO_VC_MODE_FIXED = "fixed"
AUTO_VC_MODE_FLOW = "flow"
AUTO_VC_MODES = ((AUTO_VC_MODE_FIXED, "固定开合度"),
                 (AUTO_VC_MODE_FLOW, "流量闭环"))
AUTO_VC_OPEN_PCT = "openPct"
AUTO_VC_FLOW_SET = "flowSet"
AUTO_VC_KP = "kp"
AUTO_VC_KI = "ki"
AUTO_VC_KD = "kd"
AUTO_VC_OPEN_PCT_MIN = 0.0
AUTO_VC_OPEN_PCT_MAX = 100.0
AUTO_VC_OPEN_PCT_DEF = 50.0
#: [停用计量泵呈现 2026-12-15] 加药流量计与加药调节阀**都停用**时，
#: 原 dosingValve 这一项不再控制阀开度而是计量泵供电频率（原始值 1~180，
#: 与 devices.DosingPump.RAW_FULL 同口径）。键名 AUTO_VC_OPEN_PCT 不改，
#: 只在该场景把值域放宽到 1~180（其余设备/场景仍 0~100）。
AUTO_VC_FREQ_MIN = 1.0
AUTO_VC_FREQ_MAX = 180.0
#: 流量设定上限（进水=滤速 m/h；加药=L/h，2026-12-15 改口径）。
AUTO_VC_FLOW_SET_MIN = 0.0
AUTO_VC_FLOW_SET_MAX = 100000.0
#: 缺省流量设定：进水 10 m³/h / 加药 2.0（数值为 L/h 口径原值——
#: 2026-12-15 用户确认「之前的数值是对的，只是单位错」，仅单位
#: 标签曾错标 L/min；不再做任何 ×60 折算）。
AUTO_VC_FLOW_SET_DEF = {"inletValve": 10.0, "dosingValve": 2.0}
#: PID 增益（输出=开度 %；误差量纲 = 滤速 m/h 或加药流量 L/h）。
#: 缺省按"1 个工程单位误差 ≈ 5% 开度"起步，现场可调。
AUTO_VC_GAIN_MIN = 0.0
AUTO_VC_GAIN_MAX = 1000.0
AUTO_VC_KP_DEF = 5.0
AUTO_VC_KI_DEF = 1.0
AUTO_VC_KD_DEF = 0.0
#: 闭环执行节拍/死区/单步限幅（服务端固定口径；不暴露给现场，防误配）。
AUTO_VC_TICK_MS = 1000
AUTO_VC_DEADBAND_PCT = 1.0
#: [PID 全局化 2026-12-09 用户「PID 不用每个模式都设置，挪出去单独
#: 设置，每个模式只要选择即可」] auto 节新增全局 PID 子节
#: （valvePid：两台调节阀各一套 kp/ki/kd，**一份**）。模式级/实例级
#: valveControl 瘦身为工艺参数三键（mode/openPct/flowSet）——PID 是
#: 回路物理属性，逐模式重复配置没有意义（「同步 PID」按钮随之删除）。
#: 旧配置模式内残留的 kp/ki/kd 由 config.load 宽松丢弃，并做一次性
#: 迁移（全局缺键时取产水模式现值当初值，保住现场整定结果）。
AUTO_PID_KEY = "valvePid"
AUTO_VC_MAX_STEP_PCT = 20.0

#: [开度→流量自学习 2026-12-10] auto 节子节 valveLearn：
#: 每台阀一份按开度排序的样本表 [[openPct, flow], ...]，运行中滚动更新
#: （同开度新样本加权覆盖旧值，样本满丢最稀疏），存 cfg 落盘 ⇒ 重启保留。
#: 闭环设定偏差 > 该阀的跃迁阈值时用预测开度直接跃迁（绕过每拍限速），
#: 剩余误差交 PID 微调；样本不足/读数不新鲜 ⇒ 维持原行为。
#:
#: **[逐阀阈值 2026-12-10]** 两台调节阀流量量纲不同——进水阀测主流量计
#: **m³/h**（缺省设定 10.0），加药阀设定 **L/h**（缺省 2.0，原值口径；
#: K24 实测仍是 L/min，PID 比较时内部换算到同量纲）
#: ⇒ 阈值不能共用一份：1.0 m³/h 对加药阀是量程一半（等于永不跃迁）。
#: 故 jumpFlow 的形状是 **{dev: 阈值}**（与 tables 同键形）。
AUTO_LEARN_KEY = "valveLearn"
AUTO_LEARN_JUMP_KEY = "jumpFlow"
#: 逐阀缺省跃迁阈值（单位同该阀的流量量纲；加药 0.3 为 L/h 口径原值
#: ——2026-12-15 用户确认原数值正确，仅单位标签曾错标 L/min。
#: 共用上下限 0.1~100 仍覆盖，不再按阀分界）。
AUTO_LEARN_JUMP_FLOW_DEF = {"inletValve": 1.0, "dosingValve": 0.3}
AUTO_LEARN_JUMP_MIN = 0.1         #: 下限（两台同口径）
AUTO_LEARN_JUMP_MAX = 100.0       #: 上限
#: 兼容旧单值：老 cfg / 老客户端发标量 jumpFlow 时套用到**两台阀**。
AUTO_LEARN_JUMP_FLOW = 1.0
AUTO_LEARN_MAX_SAMPLES = 24       #: 每阀样本上限
#: 每阀「流量变化小于它才算稳定」的容差（单位同上；加药 0.03 为 L/h
#: 口径原值——2026-12-15 用户确认原数值正确，仅单位标签曾错标）。
AUTO_LEARN_STABLE_PCT = {"inletValve": 0.1, "dosingValve": 0.03}
AUTO_LEARN_STABLE_TICKS = 3       #: 连续几拍稳定才记样本


def default_learn_jump(dev):
    """一台调节阀的缺省跃迁阈值。"""
    return float(AUTO_LEARN_JUMP_FLOW_DEF.get(dev, AUTO_LEARN_JUMP_FLOW))


def normalize_learn_jump(doc):
    """jumpFlow 配置/载荷 → {dev: 阈值}（纯函数，load/SET 共用）。

    接受三种形状：
      · {"jumpFlow": {"inletValve": 1.0, "dosingValve": 0.3}}（当前口径）
      · {"inletValve": 1.0, "dosingValve": 0.3}（只给映射本身）
      · {"jumpFlow": 1.0}（**旧单值** ⇒ 两台都套用它，向后兼容）
    坏值（非数字/越界）**丢弃该项**（保留缺省），不整包失败——是否
    fail-closed 由 SET 通路另判。
    """
    out = {dev: default_learn_jump(dev) for dev in AUTO_VC_DEVICES}
    if not isinstance(doc, dict):
        return out
    src = doc.get(AUTO_LEARN_JUMP_KEY, doc)
    if isinstance(src, dict):
        for dev in AUTO_VC_DEVICES:
            try:
                val = float(src.get(dev))
            except (TypeError, ValueError):
                continue
            if AUTO_LEARN_JUMP_MIN <= val <= AUTO_LEARN_JUMP_MAX:
                out[dev] = val
    else:
        # 旧单值口径：两台共用
        try:
            val = float(src)
        except (TypeError, ValueError):
            return out
        if AUTO_LEARN_JUMP_MIN <= val <= AUTO_LEARN_JUMP_MAX:
            for dev in AUTO_VC_DEVICES:
                out[dev] = val
    return out


def normalize_learn_table(table):
    """一段自学习样本 → [(openPct, flow), ...]（纯函数，load/SET 共用）。

    宽松清洗：坏条目丢弃、openPct 钳 0..100、flow>=0；按开度升序、同
    开度重复**取后一条**（后到的更新），最多 AUTO_LEARN_MAX_SAMPLES 条。
    """
    out = []
    if not isinstance(table, (list, tuple)):
        return out
    for row in table:
        if not isinstance(row, (list, tuple)) or len(row) < 2:
            continue
        try:
            open_pct = float(row[0])
            flow = float(row[1])
        except (TypeError, ValueError):
            continue
        if open_pct != open_pct or flow != flow:      # NaN
            continue
        open_pct = max(0.0, min(100.0, open_pct))
        if flow < 0:
            continue
        out.append((open_pct, flow))
    out.sort(key=lambda r: r[0])
    dedup = {}
    for o, f in out:
        dedup[round(o, 3)] = (o, f)                   # 同开度取后一条
    result = [dedup[k] for k in sorted(dedup)]
    if len(result) > AUTO_LEARN_MAX_SAMPLES:
        # 超上限：丢掉"相邻开度差最小"的一对中靠后的一条（保留稀疏区）。
        while len(result) > AUTO_LEARN_MAX_SAMPLES:
            gaps = [(result[i + 1][0] - result[i][0], i)
                    for i in range(len(result) - 1)]
            _, idx = min(gaps)
            result.pop(idx + 1)
    return result


def predict_open(table, flow):
    """学习表线性插值：流量 → 预测开度（纯函数；-1=样本不足）。

    样本 >=2 且 flow 在 [min(flows), max(flows)] 内才插值；外推返回 -1
    （不让没学过的区间瞎猜，跃迁门会跳过）。
    """
    rows = normalize_learn_table(table)
    if len(rows) < 2:
        return -1.0
    flows = [r[1] for r in rows]
    if flow < min(flows) - 1e-6 or flow > max(flows) + 1e-6:
        return -1.0
    for i in range(len(rows) - 1):
        o0, f0 = rows[i]
        o1, f1 = rows[i + 1]
        if f0 <= flow <= f1:
            if abs(f1 - f0) < 1e-9:
                return (o0 + o1) / 2.0
            return o0 + (o1 - o0) * (flow - f0) / (f1 - f0)
    return -1.0


def learn_update(table, open_pct, flow):
    """滚动更新学习表（纯函数，返回新表）：同开度加权、新样本权重 0.3。

    设备运行久了特性会变 ⇒ 老样本不能永久锁死：同开度附近（±2%）的
    样本按 0.7*旧 + 0.3*新 融合，开度也小幅靠拢新值；没有则新增。
    表满时由 normalize_learn_table 淘汰最密区。
    """
    rows = [list(r) for r in normalize_learn_table(table)]
    open_pct = max(0.0, min(100.0, float(open_pct)))
    flow = max(0.0, float(flow))
    for row in rows:
        if abs(row[0] - open_pct) <= 2.0:
            row[0] = round(0.7 * row[0] + 0.3 * open_pct, 3)
            row[1] = round(0.7 * row[1] + 0.3 * flow, 4)
            return normalize_learn_table(rows)
    rows.append([open_pct, flow])
    return normalize_learn_table(rows)


def default_valve_control(dev):
    """一台调节阀的缺省控制配置（GET 回显/配置缺键兜底共用）。

    [PID 全局化 2026-12-09] 只含工艺参数三键——PID 已挪全局
    `valvePid`（default_valve_pid），模式级/实例级不再携带。
    """
    return {AUTO_VC_MODE: AUTO_VC_MODE_FIXED,
            AUTO_VC_OPEN_PCT: AUTO_VC_OPEN_PCT_DEF,
            AUTO_VC_FLOW_SET: float(AUTO_VC_FLOW_SET_DEF.get(dev, 0.0))}


def default_valve_pid(dev):
    """一台调节阀的全局 PID 缺省（valvePid 节 GET 回显/缺键兜底共用）。"""
    return {AUTO_VC_KP: AUTO_VC_KP_DEF,
            AUTO_VC_KI: AUTO_VC_KI_DEF,
            AUTO_VC_KD: AUTO_VC_KD_DEF}


def clamp_valve_pid(dev, sub, base=None):
    """一段全局 PID → 完整三元组（宽松取；配置加载/GET 归一化共用）。

    与 clamp_valve_control 同口径：越界钳位、坏类型当没写（保留 base）。
    """
    out = dict(base or default_valve_pid(dev))
    if not isinstance(sub, dict):
        return out
    for key in (AUTO_VC_KP, AUTO_VC_KI, AUTO_VC_KD):
        if key not in sub:
            continue
        try:
            val = float(sub.get(key))
        except (TypeError, ValueError):
            continue
        out[key] = max(AUTO_VC_GAIN_MIN, min(AUTO_VC_GAIN_MAX, val))
    return out


def clamp_valve_control(dev, sub, base=None):
    """一段阀控制参数 → 完整配置（宽松取；配置加载/运行期合并共用）。

    [level] 越界钳位、坏类型当没写（保留 base 值）——与 config.load 的
    模式级阀参数同口径；严格拒在 SET 入口（app.py）。
    """
    out = dict(base or default_valve_control(dev))
    if not isinstance(sub, dict):
        return out
    vm = str(sub.get(AUTO_VC_MODE, out.get(AUTO_VC_MODE)) or "")
    if vm in (AUTO_VC_MODE_FIXED, AUTO_VC_MODE_FLOW):
        out[AUTO_VC_MODE] = vm
    # [PID 全局化 2026-12-09] 键表只剩工艺参数——旧配置/旧客户端残留
    # 的 kp/ki/kd 到这里被**宽松忽略**（PID 统一走全局 valvePid）。
    for key, lo, hi in ((AUTO_VC_OPEN_PCT, AUTO_VC_OPEN_PCT_MIN,
                         AUTO_VC_OPEN_PCT_MAX),
                        (AUTO_VC_FLOW_SET, AUTO_VC_FLOW_SET_MIN,
                         AUTO_VC_FLOW_SET_MAX)):
        if key not in sub:
            continue
        try:
            val = float(sub.get(key))
        except (TypeError, ValueError):
            continue
        out[key] = max(lo, min(hi, val))
    return out


def normalize_valve_control_override(raw):
    """实例级 valveControl → **只含显式阀**的覆盖表（宽松取）。

    [为什么只留显式阀] 实例级参数是**覆盖**：缺省空表 = 完全沿用该模式
    （auto.modes[mode].valveControl）的配置 ⇒ 老配置/老客户端零迁移。
    """
    out = {}
    if not isinstance(raw, dict):
        return out
    for dev in AUTO_VC_DEVICES:
        sub = raw.get(dev)
        if isinstance(sub, dict):
            out[dev] = clamp_valve_control(dev, sub)
    return out


def merge_valve_control(base_doc, override_doc):
    """模式级生效表 + 实例覆盖表 → 两台阀的完整生效表。

    base_doc 缺某台 ⇒ 用该台缺省；override_doc 缺某台/某键 ⇒ 沿用 base。
    """
    base_doc = base_doc if isinstance(base_doc, dict) else {}
    override_doc = override_doc if isinstance(override_doc, dict) else {}
    out = {}
    for dev in AUTO_VC_DEVICES:
        base = base_doc.get(dev)
        if not isinstance(base, dict):
            base = default_valve_control(dev)
        out[dev] = clamp_valve_control(dev, override_doc.get(dev), base=base)
    return out


#: 搅拌电机转速范围/缺省（rpm；铭牌额定点 50Hz≈1440rpm）。
AUTO_STIR_RPM_MIN = 0
AUTO_STIR_RPM_MAX = 1440
AUTO_STIR_RPM_DEF = 1440

#: auto 节**顶层**键：搅拌泵最高转速限制（rpm；2026-11-25 用户口径
#: 「远端设置中要增加搅拌机最高转速限制」）。
#:
#: [为什么是全局一条] 这是**电机安全上限**，不是某模式的工艺参数：自动
#: 各模式、手动调速、点动/启动捎带的给定都必须受它约束。
#: [为什么服务端做限制而不是改变频器参数] 服务端钳位对所有控制入口
#: 立即生效、可审计、不依赖总线写参数（真机参数可能 RunLocked/需要
#: 写使能），也不影响 VFD 其它用途；变频器最高频率参数保持现场原值。
#: 范围 100~1440（缺省 1440 = 不额外限制）。
AUTO_STIR_MAX_RPM = "stirMaxRpm"
AUTO_STIR_MAX_RPM_MIN = 100
AUTO_STIR_MAX_RPM_MAX = 1440
AUTO_STIR_MAX_RPM_DEF = 1440

#: 每模式键：**搅拌变频器加速度**（rpm/s；2026-11-25 用户口径
#: 「搅拌机变频器增加加速度设置，用指定的加速度加速到设定转速」）。
#:
#: 语义：把「额定转速/该加速度」换算成变频器的**满量程加速时间**
#: （0xF011，0.1s 定点）后下发，再按本模式 stirRpm 启动 ⇒ 从 0 加到
#: 设定转速所需时间 = stirRpm / stirAccelRpmS。
#:   · 0 = **跟随变频器当前加速时间**（不写参数；老配置/老客户端缺键同值）；
#:   · 仅在该泵**从停机启动**时下发（运行中换相/保持运行的策略下不写
#:     RunLocked 参数）；
#:   · 写参数失败不阻断启动（记日志，按变频器原加速时间跑）。
AUTO_MODE_STIR_ACCEL_RPM_S = "stirAccelRpmS"
AUTO_STIR_ACCEL_RPM_S_MIN = 0
AUTO_STIR_ACCEL_RPM_S_MAX = 1440
AUTO_STIR_ACCEL_RPM_S_DEF = 0

#: 每模式键：**停止自动运行**时是否把电动球阀关回原位（复位）。
#:
#: [为什么可配 2026-11-12 用户定案] 停止有两种合理诉求：
#:   · 关阀复位（True）——设备回到安全位，适合"这一轮做完了、下一步换模式"；
#:   · 保持现状（False）——阀停在当前位（例如刚开着的产水阀留着等下一步
#:     继续用），避免每次停止都让阀白走一趟 10s 行程。
#: 缺省 True = 保持既有行为（停止即全停含关阀）。
AUTO_MODE_RESET_VALVES_ON_STOP = "resetValvesOnStop"
#: 每模式键：**急停**时是否把电动球阀关回原位（复位）。
#:
#: [缺省 False —— 与用户口径一致] 「按下急停后要停止所有设备（电动球阀
#: 可以不动）」：急停是**人身安全**事件，该停的是泵与变频器（切断动力）；
#: 阀可能正停在中间位，此时再叠一条"关"命令等于叠加一个未知动作，且
#: 阀卡在中间位本身要人工处理，急停时不必再动它。需要"急停也关阀"的
#: 现场可在本项勾选。
AUTO_MODE_RESET_VALVES_ON_ESTOP = "resetValvesOnEstop"
#: 两个开关的缺省（True=关阀复位 / False=保持现状）。
AUTO_MODE_RESET_VALVES_ON_STOP_DEF = True
AUTO_MODE_RESET_VALVES_ON_ESTOP_DEF = False

#: 每模式键：**搅拌泵**在换相（切到本模式）期间的处置策略。
#: 每模式键：**进水泵**在换相期间的处置策略。
#:
#: [为什么可配 2026-11-14 用户定案] 阀门切换要时间（真机行程 ~9s），
#: 这期间泵怎么办有三种合理诉求：
#:   · stopRestart —— **保持之前的逻辑**：换相先停泵，阀到位后（泵相）
#:     再按新模式配置启动（既有行为，缺省）；
#:   · carry      —— **保持上一个模式的状态**：换相途中该泵**不动**
#:     （运行中就继续运行、停了就继续停 ⇒ 物理状态＝上一模式的状态）；
#:   · direct     —— **直接切到当前模式的状态**：换相**立即**按新模式
#:     的目标启停该泵（与阀门切换并行；新模式要它开就现在开、不要就
#:     现在停）。
#: 策略只管**换相窗口内**；换相完成（进入泵相/运行相）后一律按当前模式
#: 的配置收敛。
#: [策略取自哪个模式] 取**即将进入的那个模式**（目标模式）的配置——
#: 「进入本模式时，泵怎么处理」；"上一个模式的状态"指的是物理现状
#: （上一个模式跑出来的状态），不是再读一次上一个模式的配置。
AUTO_MODE_STIR_SWITCH = "stirSwitchPolicy"
AUTO_MODE_INLET_SWITCH = "inletSwitchPolicy"
#: [加药计量泵 / 加药调节阀换相策略 2026-12-13 用户定案] 与搅拌泵/进水泵
#: 同款三选（stopRestart/carry/direct），逐**循环实例**配置：
#:   · dosingPumpSwitchPolicy  —— 加药计量泵
#:   · dosingValveSwitchPolicy —— 加药调节阀
#: [与 client_py/hsfsrv_client/proto.py、webui_py/hsfweb/proto.py 逐值同步]
AUTO_MODE_DOSING_PUMP_SWITCH = "dosingPumpSwitchPolicy"
AUTO_MODE_DOSING_VALVE_SWITCH = "dosingValveSwitchPolicy"
#: [2026-12-13 用户「换相策略还要加加药搅拌泵」] 加药搅拌泵（DO10）同款三选。
#: [与 client_py/hsfsrv_client/proto.py、webui_py/hsfweb/proto.py 逐值同步]
AUTO_MODE_DOSING_STIR_SWITCH = "dosingStirPumpSwitchPolicy"

#: 换相策略取值（协议稳定 id，界面显示名）。顺序＝下拉顺序。
AUTO_SWITCH_POLICIES = (
    # [文案从简 2026-11-14] 原来「先停再启（保持既有逻辑）」这类长文案把
    # 下拉撑得极宽 ⇒ 两个下拉一行放不下（900px 窗下就溢出卡片）⇒ 改成
    # 短文案，完整含义放 tooltip（两端一致）。
    ("stopRestart", "先停再启"),
    ("carry", "保持上一模式"),
    ("direct", "直接切到当前模式"),
)
AUTO_SWITCH_POLICY_IDS = tuple(p for p, _t in AUTO_SWITCH_POLICIES)
#: 缺省策略＝保持既有逻辑（先停再启）。
AUTO_SWITCH_POLICY_DEF = "stopRestart"
#: 三个策略的单值别名（代码里按语义引用，别写字面量）。
AUTO_SWITCH_POLICY_STOP_RESTART = "stopRestart"
AUTO_SWITCH_POLICY_CARRY = "carry"
AUTO_SWITCH_POLICY_DIRECT = "direct"
#: 策略的显示名（服务端日志/应答用）。
AUTO_SWITCH_POLICY_TEXT = dict(AUTO_SWITCH_POLICIES)

#: 按钮灯闪烁（2026-11-24 用户定案）：复位/启动/停止三盏灯在特定状态下
#: 闪烁，亮/灭时长分别可配（毫秒；服务端 tick 100ms）。auto 节内的
#: "lights" 子节，键名 camelCase（与客户端/网页同一份）。
#:   · 启动灯：切到自动模式且"可以按启动"时闪；启动后常亮。
#:   · 停止灯：下发停止后设备仍在减速（VFD is_stopping）时闪；停稳后常亮。
#:   · 复位灯：需要复位（报警/急停锁存）时闪；否则熄灭（按键点动镜像）。
CFG_AUTO_LIGHTS = "lights"
AUTO_LIGHT_START_ON = "startOnMs"
AUTO_LIGHT_START_OFF = "startOffMs"
AUTO_LIGHT_STOP_ON = "stopOnMs"
AUTO_LIGHT_STOP_OFF = "stopOffMs"
AUTO_LIGHT_RESET_ON = "resetOnMs"
AUTO_LIGHT_RESET_OFF = "resetOffMs"
AUTO_LIGHT_KEYS = (AUTO_LIGHT_START_ON, AUTO_LIGHT_START_OFF,
                   AUTO_LIGHT_STOP_ON, AUTO_LIGHT_STOP_OFF,
                   AUTO_LIGHT_RESET_ON, AUTO_LIGHT_RESET_OFF)
AUTO_BLINK_ON_MS_DEF = 500
AUTO_BLINK_OFF_MS_DEF = 500
AUTO_BLINK_MS_MIN = 50
AUTO_BLINK_MS_MAX = 5000

#: 运行状态键（CMD_RUN_MODE 查询/0x0115 应答 extra；客户端主界面模式卡消费）。
#: 当前（选中/正在运行的）自动模式 id（空串=未选）。
KEY_AUTO_MODE = "autoMode"
#: 控制器相位：idle / paused（停止＝暂停）/ valves（阀动作中）/ pumps
#: （启动泵）/ running / estop。
KEY_AUTO_PHASE = "autoPhase"
#: **暂停态标志**（bool；2026-11-19 用户口径「停止＝暂停」）。
#:
#: True = 停止之后**记住了运行态**，下次按启动是**续跑**（同一模式、同一
#: 阶段、阶段计时接着走），而不是从头开始；只有按过**复位**（屏幕上的或
#: 实体的）才清零。False = 没有可续跑的暂停态（没跑过 / 已复位 / 停了又
#: 启动了别的模式）。
#:
#: [与 autoPhase 的分工] autoPhase="paused" 已能表达"暂停中"；本键是
#: **显式布尔**，客户端不必去认相位字符串（老客户端不认 "paused" 也不
#: 会崩，只是显示不出"暂停中"）。
KEY_AUTO_PAUSED = "autoPaused"
#: **暂停时记住的模式**（str；组合循环时＝子阶段；单模式时＝模式本身；
#: 空串 = 没有暂停态）。
KEY_AUTO_PAUSE_MODE = "autoPauseMode"
#: **当前循环实例下标**（int；0 基，-1=不在循环。2026-11-26 实例化新增：
#: 同 mode 可重复出现在实例列表里 ⇒ 光报 autoMode 分不清是第几个产水，
#: 由本键区分）。可选键：老客户端缺它按现状显示，不崩。
#:
#: [两端同步点] client_py/hsfsrv_client/proto.py 的 KEY_AUTO_STAGE_INDEX。
KEY_AUTO_STAGE_INDEX = "autoStageIndex"
#: **暂停时记住的实例下标**（int；-1=无。与 autoPauseMode 配对——
#: 「下次将从第几个实例继续」）。可选键，同上。
KEY_AUTO_PAUSE_STAGE_INDEX = "autoPauseStageIndex"
#: **当前循环实例标题**（str；如「产水模式2」= 同模式第 2 个实例；
#: 空串 = 不在循环）。2026-11-27 用户「主界面自动模式卡片当使用自动循环
#: 模式的时候，各个模式提示的时候带上序号后缀」（单模式不带后缀）。
#: 服务端按实例列表现场计数（cycle_instance_titles 同源）——客户端不缓存
#: 实例列表也能显示正确序号。可选键：老客户端缺它按 autoMode 显示。
KEY_AUTO_STAGE_TITLE = "autoStageTitle"
#: **组合循环进度**（2026-11-27 用户「组合有多次循环要在主界面提示
#: 总共几次、当前是第几次」）：当前阶段所属**最近一层组**的名字/当前
#: 遍/总遍数；不在组内或未配置重复 ⇒ ""/0/0（客户端不显示）。
KEY_AUTO_REP_GROUP = "autoRepGroup"
KEY_AUTO_REP_CURRENT = "autoRepCurrent"
KEY_AUTO_REP_TOTAL = "autoRepTotal"
#: **顶层循环次数进度**（2026-11-27 用户「支持一直循环，或指定循环次数后
#: 停止」）：当前第几轮（1-based；**0 = 不在循环**）与配置的总轮数
#: （**0 = 一直循环**）。运行时口径与 autoRep* 同族：都可选键，老服务端
#: 缺键时客户端**不得编造**（不显示而不是显示"第 1/0 轮"）。
KEY_AUTO_ROUND = "autoRound"
KEY_AUTO_ROUND_TOTAL = "autoRoundTotal"
#: 报警锁存（bool）：模式序列报警（阀超时等）后必须复位才能再启动。
KEY_AUTO_FAULT = "autoFault"
#: **累计自动运行时长**（毫秒；2026-11-12 用户定案：主界面显示
#: 「自动运行 天 时 分 秒」）。只在自动运行（running）期间累加，停止后
#: 冻结并保留，**多次运行是累计**。服务端计时（唯一事实源）——客户端
#: 断线/重启会归零，不能在客户端计。
KEY_AUTO_RUN_MS = "autoRunMs"

#: **当前子阶段（模式）已运行时长**（毫秒；2026-11-12 用户定案：主界面
#: 自动模式卡显示「剩余时间」表盘）。组合模式（auto）下以**本阶段**
#: 计时起点算（阀相→泵相→运行相都在内），换相即归零重计；-1 = 不在
#: 自动运行/没有阶段（不可知）。
#:
#: [为什么服务端算] 「本阶段还剩多久」取决于服务端的循环配置快照
#: （反洗/顺洗分钟数、产水定时兜底），客户端拿的配置可能已过期；
#: 而且换相时刻只有服务端知道。客户端只做显示，不做倒计时推算。
KEY_AUTO_STAGE_ELAPSED_MS = "autoStageElapsedMs"
#: **当前子阶段的总时长**（毫秒；0 = 本阶段没有定时，不可知）。
#: 反洗/顺洗 = 配置的分钟数；产水 = **仅定时兜底开启时**才有（产水默认
#: 按压差切换，剩余时间本来就不可知 —— 不编造倒计时）。
#: 客户端按 elapsed/total 画表盘；total=0 时只显示「已运行」。
KEY_AUTO_STAGE_TOTAL_MS = "autoStageTotalMs"

#: **最近一条报警**（2026-11-19 用户定案「主页加一张最近报警卡」）。
#:
#: 值 = {"kind":<来源类别 str>, "dev":<设备类别 int|缺>,
#:        "text":<告警原文 str>, "atMs":<epoch 毫秒 int>}
#: **无报警时为 null**（不是空文档 —— 空文档与"没这个键"分不开）。
#:
#: [为什么放在状态快照里] 报警历史本来走 0x011A 分页命令（客户端报警页
#: 用），但主页要的是**一行**摘要 ⇒ 每次状态轮询多带一份最近行即可，
#: 不必让主页再发一条分页命令（1s 轮询已经在了）。
#:
#: [为什么服务端取] 报警是**服务端记**的（alarms 表，单一事实源；
#: 客户端与网页端都取同一份）⇒ "最近一条"只能服务端取 —— 客户端本地
#: 没有副本（2026-11-17 起本地不留副本）。
#:
#: 三端键名逐字一致：client_py/hsfsrv_client/proto.py 的
#: KEY_LAST_ALARM、webui_py/hsfweb/proto.py 的 KEY_LAST_ALARM。
KEY_LAST_ALARM = "lastAlarm"
#: lastAlarm 对象内的键（与服务端 alarms 表的列同源）。
LAST_ALARM_KEY_KIND = "kind"      #: 来源类别（health/auto/valve/device/…）
LAST_ALARM_KEY_DEV = "dev"        #: 设备类别（proto.KIND_*；缺 = 无）
LAST_ALARM_KEY_TEXT = "text"      #: 告警原文
LAST_ALARM_KEY_AT_MS = "atMs"     #: 事件时刻（epoch 毫秒，墙钟）

# ---- 远程配置（采集项/采集频率/数据落盘；2026-11-05 新增）----

#: 读取服务端配置快照（无需载荷）。
#:
#: 应答 = {"ok":true,
#:         "collect": {…采集项开关与轮询周期…},
#:         "storage": {…数据落盘…}}
#: 与 CMD_CONFIG_SET 成对：设置页先 GET 回显当前值，改完 SET 提交。
CMD_CONFIG_GET = 0x0116

#: 设置服务端配置（**需 root**）。
#:
#: 载荷 = {"section":"collect",   …采集配置键…} 或
#:        {"section":"storage",   …落盘配置键…}
#:
#: [为什么按 section 分] 采集与落盘是两拨键，一次只提一节：客户端两
#: 张设置卡各自提交，服务端校验/生效范围也按节走（collect ⇒ 重启采集
#: 任务；storage ⇒ 重开/关闭数据库）。
#:
#: [生效口径] **在线生效 + 立即落盘**（cfg.save）：
#:   · collect：轮询周期下一拍生效（循环每拍重读）；启停开关经
#:     「重启采集任务」生效——被关的设备不再轮询，健康条目转数据过期
#:     （如实反映"不采了"，不是装作在线）。
#:   · storage：enabled/path/sample_ms 变更后重开（或关闭）数据库；
#:     历史/日志/告警随之落到新位置，旧文件不搬动。
#: 仅 Py 版（C 版可后补同号命令，语义见注释）。
CMD_CONFIG_SET = 0x0117

#: collect 节键：各设备采集开关（bool）。
#: [2026-11-11 两端同口径] C 端（HsfServerIo.c applyCollectConfig）也已
#: **运行期消费**这 8 个开关：485 三台停用=从站最小发送间隔顶天文数字、
#: 模拟量/数字量停用=设备轮询间隔 0 ——与本端 start_polling 的 enable_*
#: 同语义（远程改后下一拍生效）；缺键回落装配事实（该路/该站装了就开）。
CFGK_VFD_ENABLED = "vfdEnabled"
CFGK_TEMPHUM_ENABLED = "temphumEnabled"
CFGK_FLOWMETER_ENABLED = "flowmeterEnabled"
CFGK_TURBIDITY_ENABLED = "turbidityEnabled"
#: [2026-11-10 逐台开关] 两台浊度仪是两台独立设备（站1/站3），开关各自可设；
#: 与 C 端 XhsfLinkProto.h 的 HSF_CFGK_TURBIDITY1_ENABLED / _TURBIDITY2_ 同值。
#: 老的 turbidityEnabled 保留为两台共同缺省（缺键时回落它）。
CFGK_TURBIDITY1_ENABLED = "turbidity1Enabled"
CFGK_TURBIDITY2_ENABLED = "turbidity2Enabled"
CFGK_ANALOG_ENABLED = "analogEnabled"
CFGK_DIGITAL_ENABLED = "digitalEnabled"
#: [设备禁用 2026-12-03 补齐] collect 节键：电动球阀组 / 进水泵 / 按钮组 /
#: 相机的采集与远程控制总开关（bool）。此前只有 485/模拟量/数字量 8 键，
#: 阀组/泵组/按钮组/相机**关不掉**（装配期建了就一直参与）。语义与其余
#: enable_* 同款：停用 = 不参与轮询 + 拒绝远程控制 + 健康条目「已停用」。
#: [两端同步点] client_py / webui_py 的 proto.py 逐字同值。
#:
#: [命名订正 2026-12-03 自检实锅] 规格写的 CFGK_CAMERA_ENABLED 在本文件
#: 已被 **camera 节**的总开关占用（CFGK_CAMERA_ENABLED="enabled"，见
#: CFG_SECTION_CAMERA 一节，模块级二次赋值会把先定义的 "cameraEnabled"
#: **静默遮蔽**成 "enabled" ⇒ GET 发杂散键 enabled、SET 收 wire 键
#: cameraEnabled 按「未知采集配置键」整包拒+回滚——自检实抓）。⇒
#: 本枚取名 CFGK_CAMERA_COLLECT_ENABLED（与 client proto.py 的
#: CFGK_CAMERA_COLLECT_ENABLED 同名），**线上键值仍是 "cameraEnabled"**
#: （两端各按自己的常量名引用同一个字符串）。
CFGK_VALVES_ENABLED = "valvesEnabled"
CFGK_PUMP_ENABLED = "pumpEnabled"
CFGK_BUTTONS_ENABLED = "buttonsEnabled"
CFGK_CAMERA_COLLECT_ENABLED = "cameraEnabled"
#: collect 节键：轮询周期（int 毫秒；服务端夹到 50~60000）。
CFGK_VFD_POLL_MS = "vfdPollMs"
CFGK_TEMPHUM_POLL_MS = "temphumPollMs"
CFGK_TURBIDITY_POLL_MS = "turbidityPollMs"
#: [2026-11-10 逐台] 两台浊度仪 + 流量计各自可设采集周期；与 C 端
#: XhsfLinkProto.h 的 HSF_CFGK_TURBIDITY1_POLL_MS / _TURBIDITY2_ / _FLOWMETER_
#: 逐值同步。老的 turbidityPollMs 仍作两台共同缺省（向后兼容）。
CFGK_TURBIDITY1_POLL_MS = "turbidity1PollMs"
CFGK_TURBIDITY2_POLL_MS = "turbidity2PollMs"
CFGK_FLOWMETER_POLL_MS = "flowmeterPollMs"
CFGK_ANALOG_POLL_MS = "analogPollMs"
CFGK_DIGITAL_POLL_MS = "digitalPollMs"
#: [采集连接参数 2026-12-04 用户口径「485设备可以设置串口号和波特率，
#: tcp设备设置ip地址和端口」] collect 节再扩展一组**逐设备连接参数**：
#:   · 485 设备：<dev>SerialPort（字符串，如 COM17 / /dev/ttyS3）+
#:     <dev>Baudrate（int）
#:   · TCP 设备：analogHost/analogPort、digitalHost/digitalPort
#: 缺省 = 所属总线（vfd/temphum 路 A，turbidity*/flowmeter 路 B，加药两台
#: 按各自 bus 配置）的串口/波特率；GET 报**生效值**（覆盖或总线缺省），
#: SET 写覆盖。同一条 485 上多台设备设成同一个口+同一个波特率时它们自动
#: 共用一个主站（app.make_rtu 按 (port, baudrate) 缓存）。
#: SET 校验：**同一个串口不允许出现两种波特率**（否则两个主站抢同一个
#: COM 口，第二个 open 直接失败——现场表现「改完之后整条线全离线」）。
#: 智能执行器逐台：itemSerialPorts / itemBaudrates（与 items 等长数组）。
#: C 端本批不同步（用户口径只做 Python HSF）⇒ test_server_alignment 的
#: PY-only 白名单。
CFGK_VFD_SERIAL_PORT = "vfdSerialPort"
CFGK_VFD_BAUDRATE = "vfdBaudrate"
CFGK_TEMPHUM_SERIAL_PORT = "temphumSerialPort"
CFGK_TEMPHUM_BAUDRATE = "temphumBaudrate"
CFGK_TURBIDITY1_SERIAL_PORT = "turbidity1SerialPort"
CFGK_TURBIDITY1_BAUDRATE = "turbidity1Baudrate"
CFGK_TURBIDITY2_SERIAL_PORT = "turbidity2SerialPort"
CFGK_TURBIDITY2_BAUDRATE = "turbidity2Baudrate"
CFGK_FLOWMETER_SERIAL_PORT = "flowmeterSerialPort"
CFGK_FLOWMETER_BAUDRATE = "flowmeterBaudrate"
CFGK_DOSING_FLOW_SERIAL_PORT = "dosingFlowSerialPort"
CFGK_DOSING_FLOW_BAUDRATE = "dosingFlowBaudrate"
CFGK_DOSING_VALVE_SERIAL_PORT = "dosingValveSerialPort"
CFGK_DOSING_VALVE_BAUDRATE = "dosingValveBaudrate"
CFGK_SMART_VALVE_ITEMS_SERIAL_PORT = "itemSerialPorts"
CFGK_SMART_VALVE_ITEMS_BAUDRATE = "itemBaudrates"
CFGK_ANALOG_HOST = "analogHost"
CFGK_ANALOG_TCP_PORT = "analogPort"
CFGK_DIGITAL_HOST = "digitalHost"
CFGK_DIGITAL_TCP_PORT = "digitalPort"
#: GET 便利键：服务端**本机可用串口**清单（客户端串口下拉用；枚举失败回
#: 空数组 —— 不影响任何配置语义，客户端仍可手输）。
CFGK_SERIAL_PORTS = "serialPorts"
#: 串口号/波特率的合法界（SET 越界明确拒，不静默夹）。
CFG_SERIAL_PORT_MAX_LEN = 64
CFG_BAUDRATE_MIN = 1200
CFG_BAUDRATE_MAX = 921600
#: TCP 端口合法界（1~65535；0 无意义）。
CFG_TCP_PORT_MIN = 1
CFG_TCP_PORT_MAX = 65535

#: [485 站号 2026-12-04 用户口径「485 站号设置没添加吗」+「站号在同一个
#: 总线上不允许重复」] 逐设备 Modbus RTU 从站站号（1~247，缺省见配置文件
#: 的 serial.unit_ids / dosing 节 / smart_valves.items[i].unit）。
#: GET 报生效值；SET 改完重建采集栈（站号是设备对象/健康地址的一部分）。
#: **同一串口（= 同一条总线）上的站号不允许重复** ⇒ 整包拒 + 回滚；
#: 不同串口（路 A/路 B）可以重复。智能执行器逐台：itemUnits（等长数组）。
CFGK_VFD_UNIT_ID = "vfdUnitId"
CFGK_TEMPHUM_UNIT_ID = "temphumUnitId"
CFGK_TURBIDITY1_UNIT_ID = "turbidity1UnitId"
CFGK_TURBIDITY2_UNIT_ID = "turbidity2UnitId"
CFGK_FLOWMETER_UNIT_ID = "flowmeterUnitId"
CFGK_DOSING_FLOW_UNIT_ID = "dosingFlowUnitId"
CFGK_DOSING_VALVE_UNIT_ID = "dosingValveUnitId"
CFGK_SMART_VALVE_ITEMS_UNIT = "itemUnits"
#: Modbus RTU 从站地址合法界（1~247；0=广播、248~255 保留）。
CFG_UNIT_MIN = 1
CFG_UNIT_MAX = 247

#: collect 节键：**滤速计算面积**（m²；2026-11-25 用户口径「这里增加滤速
#: 显示，单位 m/h，公式是瞬时流量/面积，面积在远端设置中设置一个固定值」）。
#: 服务端在编码流量计快照时随帧下发 `filterVelocityMh = flow / area`；
#: 0 = 未设置（不计算，界面显示 "--"）。只影响显示换算，不参与保护/控制。
CFGK_FILTER_AREA_M2 = "filterAreaM2"
FILTER_AREA_M2_MIN = 0.0
FILTER_AREA_M2_MAX = 10000.0
FILTER_AREA_M2_DEF = 0.0
#: [显示渐变 2026-11-24 用户定案] 首页数值按量程做「蓝→绿→红」渐变；
#: 两台浊度仪量程不同 ⇒ 逐台可配（NTU，只影响**显示着色**，不是报警阈值，
#: 也不参与任何控制/保护判据）。电箱温度（温湿度站）同款一对键。
#: 压力/电机温度不另配：它们各自沿用「模拟量通道与量程」里的下限/上限
#: （`press*LowMpa/HighMpa`、`tempLowC/HighC`）。
CFGK_TURBIDITY1_RANGE_MIN = "turbidity1RangeMin"
CFGK_TURBIDITY1_RANGE_MAX = "turbidity1RangeMax"
CFGK_TURBIDITY2_RANGE_MIN = "turbidity2RangeMin"
CFGK_TURBIDITY2_RANGE_MAX = "turbidity2RangeMax"
CFGK_TEMPHUM_TEMP_LOW_C = "temphumTempLowC"
CFGK_TEMPHUM_TEMP_HIGH_C = "temphumTempHighC"
#: [电机转速渐变 2026-11-24 用户追加] 搅拌泵转速（rpm）着色范围；缺省
#: 0~铭牌额定 1440rpm（50Hz）。只影响显示。
CFGK_VFD_SPEED_RANGE_MIN = "vfdSpeedRangeMin"
CFGK_VFD_SPEED_RANGE_MAX = "vfdSpeedRangeMax"
#: [电机温度渐变 2026-11-24 用户「电机温度呢」] 搅拌泵电机温度（℃）的
#: **显示着色范围**（与模拟量「温度传感器」的 4~20mA 工程量程是两回事：
#: 量程负责换算，这里只决定颜色怎么走）。缺省 0~100℃。
CFGK_VFD_MOTOR_TEMP_RANGE_MIN = "vfdMotorTempRangeMin"
CFGK_VFD_MOTOR_TEMP_RANGE_MAX = "vfdMotorTempRangeMax"
#: [浊度仪水温渐变 2026-12-09 用户「用自己的，新增下」] 浊度仪随帧带的
#: 水温（℃）显示渐变范围——**自己的一档**，不借电箱温度/电机温度的。
CFGK_TURB_TEMP_RANGE_MIN = "turbTempRangeMin"
CFGK_TURB_TEMP_RANGE_MAX = "turbTempRangeMax"
#: [显示渐变开关 2026-11-24 用户「可以设置是否启用显示渐变，每一个都可以
#: 单独设置」] 逐项开关；缺省全开（保持既有观感，现场可单独关掉某一项）。
CFGK_TURBIDITY1_GRADIENT_ENABLED = "turbidity1GradientEnabled"
CFGK_TURBIDITY2_GRADIENT_ENABLED = "turbidity2GradientEnabled"
CFGK_TEMPHUM_TEMP_GRADIENT_ENABLED = "temphumTempGradientEnabled"
CFGK_VFD_SPEED_GRADIENT_ENABLED = "vfdSpeedGradientEnabled"
CFGK_VFD_MOTOR_TEMP_GRADIENT_ENABLED = "vfdMotorTempGradientEnabled"
CFGK_ANALOG_PRESS_GRADIENT_ENABLED = "pressGradientEnabled"
CFGK_ANALOG_PRESS1_GRADIENT_ENABLED = "press1GradientEnabled"
CFGK_ANALOG_PRESS2_GRADIENT_ENABLED = "press2GradientEnabled"
#: 缺省范围：浊度沿用旧显示阈值 0~20 NTU（两台上限相同，现场按实际表改）；
#: 电箱温度按机柜常见 0~60℃。
TURBIDITY_RANGE_MIN_DEF = 0.0
TURBIDITY_RANGE_MAX_DEF = 20.0
TEMPHUM_TEMP_LOW_C_DEF = 0.0
TEMPHUM_TEMP_HIGH_C_DEF = 60.0
VFD_SPEED_RANGE_MIN_DEF = 0.0
VFD_SPEED_RANGE_MAX_DEF = 1440.0
VFD_MOTOR_TEMP_RANGE_MIN_DEF = 0.0
VFD_MOTOR_TEMP_RANGE_MAX_DEF = 100.0
#: 配置校验界（越界 SET 明确报错，不静默夹；下限 < 上限另做交叉校验）。
CFGK_TURBIDITY_RANGE_MIN_LIMIT = 0.0
CFGK_TURBIDITY_RANGE_MAX_LIMIT = 1000.0
CFGK_TEMPHUM_TEMP_LOW_C_LIMIT_MIN = -40.0
CFGK_TEMPHUM_TEMP_LOW_C_LIMIT_MAX = 100.0
CFGK_TEMPHUM_TEMP_HIGH_C_LIMIT_MIN = -40.0
CFGK_TEMPHUM_TEMP_HIGH_C_LIMIT_MAX = 125.0
CFGK_VFD_SPEED_RANGE_MIN_LIMIT = 0.0
CFGK_VFD_SPEED_RANGE_MAX_LIMIT = 100000.0
CFGK_VFD_MOTOR_TEMP_RANGE_MIN_LIMIT = -40.0
CFGK_VFD_MOTOR_TEMP_RANGE_MAX_LIMIT = 300.0
#: [浊度仪水温 2026-12-09] 水温渐变范围键的 SET 越界（两键共用一对界）。
CFGK_TURB_TEMP_RANGE_MIN_LIMIT = -10.0
CFGK_TURB_TEMP_RANGE_MAX_LIMIT = 200.0
TURB_TEMP_RANGE_MIN_DEF = 0.0
TURB_TEMP_RANGE_MAX_DEF = 50.0
#: 快照键：浊度逐台渐变范围（NTU ×100 定点整数，与 ntu 同口径）。
KEY_TURB_RANGE_MIN = "rangeMin"
KEY_TURB_RANGE_MAX = "rangeMax"
#: 快照键：浊度仪水温显示渐变范围（℃ ×100，与 v{i}_temp 同口径；两台
#: 共用一档，随帧逐台带）。缺键（老服务端）客户端回落 0~50 ℃。
KEY_TURB_TEMP_RANGE_MIN = "tempRangeMin"
KEY_TURB_TEMP_RANGE_MAX = "tempRangeMax"
#: 快照键：模拟量换算通道的工程量程（×1000 定点，与 e{i} 同口径）；
#: 客户端只用来给数值上渐变色，不参与换算。
KEY_AI_RANGE_LO = "lo%d"
KEY_AI_RANGE_HI = "hi%d"
#: 快照键：压差（2026-11-30 压差取值来源可配，见 CFGK_PRESS_SOURCE）。
#: dp = 压差值 ×1000 定点 int（MPa×1000），**缺键=无数据**（不是 0 ——
#: analog 源读不到压差计 / difference 源任一路压力读不到时都不发）；
#: dpSrc = 取值来源（取值域同 PRESS_SOURCE_IDS）；dpLo/dpHi = 界面显示
#: 范围（×1000 定点，与 dp 同口径）；dpNote = 越限/断线说明（空=无说明，
#: 缺键=无说明）。三端逐值同步。
KEY_DP = "dp"
KEY_DP_SOURCE = "dpSrc"
KEY_DP_LO = "dpLo"
KEY_DP_HI = "dpHi"
KEY_DP_NOTE = "dpNote"
#: 快照键：温湿度站温度显示范围（℃ ×10，与 temp 同口径）。
KEY_TEMP_RANGE_MIN = "tempMin"
KEY_TEMP_RANGE_MAX = "tempMax"
#: 快照键：电机转速显示范围（rpm，整数）。
KEY_VFD_SPEED_RANGE_MIN = "speedRangeMin"
KEY_VFD_SPEED_RANGE_MAX = "speedRangeMax"
#: 快照键：电机温度显示范围（℃ ×10，与 motorTempC 同口径）。
KEY_VFD_MOTOR_TEMP_RANGE_MIN = "motorTempRangeMin"
KEY_VFD_MOTOR_TEMP_RANGE_MAX = "motorTempRangeMax"
#: 快照键：显示渐变逐项开关（bool；缺键=老服务端 ⇒ 客户端按"开"处理）。
KEY_TURB_GRADIENT = "gradient"
KEY_AI_GRADIENT = "gr%d"
KEY_TEMP_GRADIENT = "tempGradient"
KEY_VFD_SPEED_GRADIENT = "speedGradient"
KEY_VFD_MOTOR_TEMP_GRADIENT = "motorTempGradient"
# collect 节键：压差计/温度传感器的通道号与量程上下限（2026-11-20 远端
# 可配；二改：量程=下限~上限，4mA→下限、20mA→上限，「温度满量程」废弃——
# 用户口径「只要填上限和下限即可，范围自己算」，压差计同样可配）。通道号
# 0..模块路数-1。两端逐值同步。
#: 模拟量模块路数缺省（通道下拉条目数；真值以 GET 的 analogChannels 为准）。
ANALOG_CHANNELS_DEF = 8
CFGK_ANALOG_PRESS_CHANNEL = "pressChannel"
#: 压差计量程下限/上限（MPa；4mA→下限、20mA→上限；缺省 0~1）。
CFGK_ANALOG_PRESS_LOW_MPA = "pressLowMpa"
CFGK_ANALOG_PRESS_HIGH_MPA = "pressHighMpa"
#: 「4mA 以下有效」（0~4mA 段按线性延续显示，可适配更多传感器）：
#: 压差计缺省**开**（4mA 以下是真负压，既有特殊处理）；温度缺省**关**
#: （低于量程按欠量程钳到下限，保护不误动作）。
CFGK_ANALOG_PRESS_BELOW4_VALID = "pressBelow4Valid"
CFGK_ANALOG_TEMP_BELOW4_VALID = "tempBelow4Valid"
CFGK_ANALOG_TEMP_CHANNEL = "tempChannel"
#: 温度传感器量程下限/上限（℃；4mA→下限、20mA→上限；缺省 0~100）。
CFGK_ANALOG_TEMP_LOW_C = "tempLowC"
CFGK_ANALOG_TEMP_HIGH_C = "tempHighC"
#: [两台压力传感器 2026-11-23 现场新增] 名字「压力1」「压力2」，单位 MPa。
#: 与压差计（press*）/温度传感器（temp*）同属模拟量换算通道：4mA→下限、
#: 20mA→上限。通道号 0..模块路数-1，且**不得与压差计/温度传感器/彼此
#: 撞号**（SET 时显式拒，见 app._cfg_set_collect_key；重建换算表时压力侧
#: 后者覆盖前者）。缺省 CH2/CH3、量程 0~1MPa、4mA 以下无效。
#: 三端（PY 服务端 / C 服务端 / 客户端）键名逐字同步。
CFGK_ANALOG_PRESS1_CHANNEL = "press1Channel"
CFGK_ANALOG_PRESS1_LOW_MPA = "press1LowMpa"
CFGK_ANALOG_PRESS1_HIGH_MPA = "press1HighMpa"
CFGK_ANALOG_PRESS1_BELOW4_VALID = "press1Below4Valid"
CFGK_ANALOG_PRESS2_CHANNEL = "press2Channel"
CFGK_ANALOG_PRESS2_LOW_MPA = "press2LowMpa"
CFGK_ANALOG_PRESS2_HIGH_MPA = "press2HighMpa"
CFGK_ANALOG_PRESS2_BELOW4_VALID = "press2Below4Valid"
#: 配置键：压差取值来源（2026-11-30）。
#:   analog      = 直接取压差计模拟量值（既有口径，**缺省**）
#:   difference  = 进水压力（压力1）−出水压力（压力2）；任一路读不到
#:                 ⇒ 无数据（快照不发 dp）
#: 三端（PY 服务端 / C 服务端 / 客户端）键名与取值逐值同步。
CFGK_PRESS_SOURCE = "pressSource"
PRESS_SOURCE_ANALOG = "analog"
PRESS_SOURCE_DIFFERENCE = "difference"
PRESS_SOURCE_DEF = PRESS_SOURCE_ANALOG
PRESS_SOURCE_IDS = (PRESS_SOURCE_ANALOG, PRESS_SOURCE_DIFFERENCE)
#: 量程上下限界（越界 SET 明确报错，不静默夹；下限 < 上限另做交叉校验）。
CFGK_ANALOG_PRESS_LOW_MPA_MIN = -10.0
CFGK_ANALOG_PRESS_LOW_MPA_MAX = 100.0
CFGK_ANALOG_PRESS_HIGH_MPA_MIN = 0.001
CFGK_ANALOG_PRESS_HIGH_MPA_MAX = 100.0
CFGK_ANALOG_TEMP_LOW_C_MIN = -100.0
CFGK_ANALOG_TEMP_LOW_C_MAX = 100.0
CFGK_ANALOG_TEMP_HIGH_C_MIN = -50.0
CFGK_ANALOG_TEMP_HIGH_C_MAX = 500.0
#: storage 节键：是否落盘（bool）/ 库文件路径（空串=程序目录）/ 采样周期。
CFGK_STORAGE_ENABLED = "enabled"
CFGK_STORAGE_PATH = "path"
CFGK_STORAGE_SAMPLE_MS = "sampleMs"
#: 容量限额（现场硬盘小，必须能封顶）。
#:   maxMb      容量上限（int MB；0 = 不限）
#:   fullPolicy 满额策略："stop"=到限停写 / "ring"=循环覆盖 / "rotate"=分段滚动
#:   keepFiles  rotate 模式保留的分段数（含当前库，1..99）
CFGK_STORAGE_MAX_MB = "maxMb"
CFGK_STORAGE_FULL_POLICY = "fullPolicy"
CFGK_STORAGE_KEEP_FILES = "keepFiles"
#: 满额策略取值与界面文本（与客户端 proto 同表；界面按此顺序出下拉）。
STORAGE_POLICIES = (
    ("ring", "循环覆盖（删最旧，长期无人值守）"),
    ("stop", "到限停写（保留已有数据，只读）"),
    ("rotate", "分段滚动（写满换文件，按段归档）"),
)
STORAGE_POLICY_KEYS = tuple(k for k, _t in STORAGE_POLICIES)

#: storage 节键：**历史入库的触发方式**（2026-11-12 用户定案「在远端增加
#: 设置历史输入入库，触发方式是持续采集还是自动运行采集」）。
#:
#: [两种触发方式]
#:   · always（缺省）：**持续采集** —— 只要落盘开着，按入库周期一直记，
#:     与自动模式开没开无关（保持既有行为）。
#:   · auto：**仅自动运行时采集** —— 只有自动控制器真的在跑（running）时
#:     才入库；手动/停机期间不入库（历史里只有"设备在自动生产时"的时段）。
#:     注意：这只影响**落盘**，遥测采集与界面推送照旧（界面数据不缺）。
CFGK_STORAGE_HISTORY_TRIGGER = "historyTrigger"
HISTORY_TRIGGER_ALWAYS = "always"
HISTORY_TRIGGER_AUTO = "auto"
#: 下拉项（键, 文案）——界面与服务端同序。
HISTORY_TRIGGERS = (
    (HISTORY_TRIGGER_ALWAYS, "持续采集入库（与自动模式无关）"),
    (HISTORY_TRIGGER_AUTO, "仅自动运行时入库（停机期间不记）"),
)
HISTORY_TRIGGER_KEYS = tuple(k for k, _t in HISTORY_TRIGGERS)

# ---- 运行保护（protect 节；2026-11-15 用户定案）----
#
#: [这一节是什么] 设备侧的**保护联锁**：进水泵开着、流量计却一直报"空管"
#: ⇒ 说明水路没通（或流量计坏了）⇒ 到时限就按配置动作（停设备 / 只报警）。
#:
#: [为什么单开一节] collect 节是"采哪些、多快采"，storage 是"落盘"，
#: auto 是"工艺序列"——保护联锁不属于任何一类 ⇒ 单开 protect 节。
#: [两端同步点] 与 C 侧 XhsfLinkProto.h HSF_CFG_SECTION_PROTECT /
#: HSF_CFGK_PROTECT_* 逐字同值。
CFG_SECTION_PROTECT = "protect"

#: protect 节键：**进水泵空管超时**（int 毫秒）。
#:
#: [判据] 进水泵开着（DO6=1）且流量计仍报空管，**连续**这么久 ⇒ 保护动作。
#:   · **0 = 关闭该保护**（不判超时，什么都不做；**缺省也是 0**）；
#:   · 设了值才启用：现场流量计的空管位可能长期挂着（实测板端 3.6 m³/h
#:     时也带空管）⇒ 缺省启用会"每次开泵一分钟就停线"。
#:
#: [读不到 ≠ 空管] 流量计离线/数据不新鲜时**不判定**（不累计、不动作）
#: —— 拿"没数据"当"空管"会把整条线停掉。
CFGK_PROTECT_INLET_NOFLOW_TIMEOUT_MS = "inletNoFlowTimeoutMs"
#: protect 节键：**超时后是否停止设备**（bool）。
#:
#: [为什么还要一个开关] 现场流量计的"空管"位可能长期挂着（实测板端读数
#: 3.6 m³/h 时也带空管报警）⇒ 一律停机会把线停死。给了开关：只报警
#: （先观察）还是直接停（真断水/仪表坏时保护设备），由现场自己选。
CFGK_PROTECT_INLET_NOFLOW_STOP = "inletNoFlowStop"

#: 缺省值（缺键 = 用缺省；0 仍是合法值 ⇒ 判"关闭保护"时用 `is None` 区分）。
#:
#: [缺省 = 0（**关闭该保护**）] 现场实测：板端流量计在**有流量**（3.6 m³/h）
#: 时也一直挂着"空管"报警位（见 AGENTS「板端 ttyS4 实机读数 …/空管」）⇒
#: 若缺省就启用、时限又短，现场每次开泵一分钟就会把线停掉 ⇒ 缺省
#: **不启用**，由现场自己设好时限再打开（这是"保护"，不是"默认动作"）。
PROTECT_INLET_NOFLOW_TIMEOUT_MS_DEF = 0
PROTECT_INLET_NOFLOW_TIMEOUT_MS_MIN = 0
PROTECT_INLET_NOFLOW_TIMEOUT_MS_MAX = 3600000
PROTECT_INLET_NOFLOW_STOP_DEF = True

#: protect 节键：**流量计报警位去抖**（毫秒；2026-11-30 用户「第三项可以
#: 做下」）。流量计报警位图（空管/上限/下限/系统）**连续**挂这么久才
#: 上报（TOPIC_AUTO_ALARM + alarms 表）；期间消失 ⇒ 不报也不报恢复
#: （毛刺不进报警页）。**恢复仍立即上报**——真报警一旦成立，回落要让
#: 操作员马上看到。缺省 5000ms；0 = 立即上报（不去抖，兼容旧口径）。
#:
#: [为什么挂起计时不能跨离线] "连续成立"的观察在离线时断了 ⇒ 恢复在线
#: 后重新计满，不拿离线前的旧计时直接报（离线多久都不知道，拿旧计时
#: 等于拿一个猜出来的连续时长当证据）。
CFGK_PROTECT_FLOWMETER_ALARM_DEBOUNCE_MS = "flowmeterAlarmDebounceMs"
PROTECT_FLOWMETER_ALARM_DEBOUNCE_MS_DEF = 5000
PROTECT_FLOWMETER_ALARM_DEBOUNCE_MS_MIN = 0
PROTECT_FLOWMETER_ALARM_DEBOUNCE_MS_MAX = 600000

#: protect 节键：**压差过大保护**是否启用（bool；缺省 false = 不启用）。
#:
#: [判据] 压差（模拟量通道 0 换算出的 MPa）**连续**超过 `pressHighLimitMpa`
#: 达 2 秒 ⇒ 触发（限流阀被堵/水路异常 ⇒ 泵在憋压，继续跑会伤设备）。
#: [为什么要有"启用"开关] 压差上限与现场工艺强相关（滤芯阻力、清洗周期
#: 都会改），写死一个值必然误动作 ⇒ 由现场自己定阈值并决定开不开。
CFGK_PROTECT_PRESS_HIGH_ENABLED = "pressHighEnabled"
#: protect 节键：**压差上限**（double；MPa）。压差 > 此值 ⇒ 判"过大"。
#: 缺省 0.8 MPa（实测正常运行压差约 0.5 MPa ⇒ 留一倍余量）。
CFGK_PROTECT_PRESS_HIGH_LIMIT_MPA = "pressHighLimitMpa"
#: protect 节键：压差过大触发后是否**停止设备**（bool；缺省 true = 停）。
#: 只报警 = 先观察趋势、不打断生产。
CFGK_PROTECT_PRESS_HIGH_STOP = "pressHighStop"
#: 缺省值（0.8 MPa = 正常运行 0.5 MPa 的约 1.6 倍余量；缺省**不启用**）。
PROTECT_PRESS_HIGH_LIMIT_MPA_DEF = 0.8
PROTECT_PRESS_HIGH_LIMIT_MPA_MIN = 0.0
PROTECT_PRESS_HIGH_LIMIT_MPA_MAX = 10.0
PROTECT_PRESS_HIGH_ENABLED_DEF = False
PROTECT_PRESS_HIGH_STOP_DEF = True
#: 压差过大触发前的**持续时长**（毫秒）：滤芯堵塞是分钟级过程，但水锤/
#: 启泵瞬间会有尖峰 ⇒ 要求连续超过该时长才动作，避免一次尖峰停线。
PROTECT_PRESS_HIGH_DEBOUNCE_MS = 2000

#: protect 节键：**电机超温保护**（2026-11-20 用户口径「大于多少度停止
#: 设备并报电机超温故障，可禁用」）。判据 = 模拟量温度传感器（CH1，
#: 通道号远端可配）工程量 **连续超过阈值**（去抖同压差保护 2s）⇒
#: 停止设备（同现场停止按钮）+ 报警（kind=电机超温，进 alarms 表 +
#: TOPIC_AUTO_ALARM）+ **报警锁存**（温度回落后不自动恢复，必须人工
#: 复位才能再启动）。**可禁用**：enabled=false 时完全不判定。
CFGK_PROTECT_MOTOR_OVER_TEMP_ENABLED = "motorOverTempEnabled"
#: protect 节键：**电机超温阈值**（double；℃）。连续超此值达去抖窗 ⇒ 动作。
#: 缺省 75℃（电机绝缘 B 级耐受 ~130℃，留一倍余量；现场可按电机铭牌调）。
CFGK_PROTECT_MOTOR_OVER_TEMP_LIMIT_C = "motorOverTempLimitC"
#: protect 节键：电机超温触发后是否**停止设备**（bool；缺省 true = 停）。
CFGK_PROTECT_MOTOR_OVER_TEMP_STOP = "motorOverTempStop"
#: 缺省值（75℃ 常用电机报警阈值；缺省**不启用**——与压差保护同口径，
#: 由现场自己定阈值并决定开不开）。
PROTECT_MOTOR_OVER_TEMP_LIMIT_C_DEF = 75.0
PROTECT_MOTOR_OVER_TEMP_LIMIT_C_MIN = 0.0
PROTECT_MOTOR_OVER_TEMP_LIMIT_C_MAX = 200.0
PROTECT_MOTOR_OVER_TEMP_ENABLED_DEF = False
PROTECT_MOTOR_OVER_TEMP_STOP_DEF = True
#: 电机超温去抖窗（毫秒）＝压差保护同款。
PROTECT_MOTOR_OVER_TEMP_DEBOUNCE_MS = 2000
#: 电机超温告警 kind（alarms 表 / TOPIC_AUTO_ALARM 的 kind 键）。
#:
#: [2026-11-25 订正号段] 原来误用 **8**，而 8 = 压差过高（AUTO_ALARM_
#: PRESS_HIGH）⇒ 客户端报警页把电机超温显示成「压差过高」（类型列撒谎）。
#: 号段统一为：8 压差过高 / 9 电箱超温 / 10 电机超温 / 11 进水压力过高 /
#: 12 出水压力过高（服务端/桌面/网页三端逐值一致）。
PROTECT_ALARM_KIND_MOTOR_OVER_TEMP = 10

#: protect 节键：**电箱超温保护**（2026-11-25 用户口径，参考电机超温保护）。
#: 判据 = 温湿度变送器的电箱温度（TOPIC_TEMPHUM，℃）**连续超过阈值**
#: （去抖同 2s）⇒ 报警（kind=电箱超温，进 alarms 表 + TOPIC_AUTO_ALARM）
#: +（按配置）停止设备 + **报警锁存**（温度回落不自动恢复，人工复位才可
#: 再启动）。**可禁用**：enabled=false 时完全不判定。
CFGK_PROTECT_BOX_OVER_TEMP_ENABLED = "boxOverTempEnabled"
#: protect 节键：**电箱超温阈值**（double；℃）。缺省 60℃（电箱常规报警档）。
CFGK_PROTECT_BOX_OVER_TEMP_LIMIT_C = "boxOverTempLimitC"
#: protect 节键：电箱超温触发后是否**停止设备**（bool；缺省 true = 停）。
CFGK_PROTECT_BOX_OVER_TEMP_STOP = "boxOverTempStop"
PROTECT_BOX_OVER_TEMP_LIMIT_C_DEF = 60.0
PROTECT_BOX_OVER_TEMP_LIMIT_C_MIN = 0.0
PROTECT_BOX_OVER_TEMP_LIMIT_C_MAX = 200.0
PROTECT_BOX_OVER_TEMP_ENABLED_DEF = False
PROTECT_BOX_OVER_TEMP_STOP_DEF = True
PROTECT_BOX_OVER_TEMP_DEBOUNCE_MS = 2000
#: 电箱超温告警 kind（号段见电机超温那条注释）。
PROTECT_ALARM_KIND_BOX_OVER_TEMP = 9

#: protect 节键：**压力1 / 压力2 过高保护**（2026-11-25 用户口径
#: 「还有压力1 压力2也做进运行保护」）。
#:
#: [判据] 该路压力（模拟量工程量，MPa；通道在 collect 节 press1Channel/
#: press2Channel 可配）**连续**超过上限达 2 秒 ⇒ 报警（kind=压力1/2
#: 过高，进 alarms 表 + TOPIC_AUTO_ALARM）+（按配置）停止设备 + **锁存**
#: （压力回落后不自动恢复，人工复位才能再启动）。
#: [读不到 ≠ 超压] 通道离线/未标定/本拍没读到 ⇒ 不判定（与压差保护
#: 同口径：拿"没数据"当"超压"会把正在生产的线停掉）。
#: [缺省不启用] 压力上限与工艺强相关（进水/出水/滤前滤后各不相同）⇒
#: 写死必误动作，由现场按实际情况设定并决定开不开。
CFGK_PROTECT_PRESS1_HIGH_ENABLED = "press1HighEnabled"
CFGK_PROTECT_PRESS1_HIGH_LIMIT_MPA = "press1HighLimitMpa"
CFGK_PROTECT_PRESS1_HIGH_STOP = "press1HighStop"
CFGK_PROTECT_PRESS2_HIGH_ENABLED = "press2HighEnabled"
CFGK_PROTECT_PRESS2_HIGH_LIMIT_MPA = "press2HighLimitMpa"
CFGK_PROTECT_PRESS2_HIGH_STOP = "press2HighStop"
#: 缺省上限 1.0 MPa（= 两路压力传感器缺省量程上限；正常应低于此值）。
#: 缺省**不启用**——理由同上（阈值由现场定）。
PROTECT_PRESS_CHANNEL_HIGH_LIMIT_MPA_DEF = 1.0
PROTECT_PRESS_CHANNEL_HIGH_LIMIT_MPA_MIN = 0.0
PROTECT_PRESS_CHANNEL_HIGH_LIMIT_MPA_MAX = 10.0
PROTECT_PRESS_CHANNEL_HIGH_ENABLED_DEF = False
PROTECT_PRESS_CHANNEL_HIGH_STOP_DEF = True
#: 压力过高去抖窗（毫秒）＝压差保护同款（启泵水锤/流量突变的尖峰不该停线）。
PROTECT_PRESS_CHANNEL_HIGH_DEBOUNCE_MS = 2000
#: 压力1/2 过高告警 kind（号段见电机超温那条注释）。
PROTECT_ALARM_KIND_PRESS1_HIGH = 11
PROTECT_ALARM_KIND_PRESS2_HIGH = 12

# ---- 相机（网络相机取流；2026-11-19 新增）----
#
#: [这一节是什么] 采集一路**网络相机**（TP-LINK IPC 之类）的画面：服务端自己
#: 用 RTSP 拉流 → 板端硬解 → 抽帧成 JPEG → **分片**推给客户端
#: （TOPIC_CAMERA_FRAME）。客户端**一律不直连相机**——外网访问场景里浏览器
#: 在公网、相机在内网，只有服务端能同时够到两端。
#:
#: [为什么单开一节] collect/storage/auto/protect 都是「本机设备侧」的配置；
#: 相机是**另一类外部设备**（自带账号口令、自带码流档）⇒ 单开 camera 节。
#:
#: [两端同步点] 与 C 侧 XhsfLinkProto.h HSF_CFG_SECTION_CAMERA /
#: HSF_CFGK_CAMERA_* 逐字同值。
CFG_SECTION_CAMERA = "camera"

#: camera 节键：**总开关**（bool；缺省 false = 不采集）。
#: [为什么缺省关] 相机是**可选外部设备**，现场未必装 ⇒ 不开就不起采集进程。
CFGK_CAMERA_ENABLED = "enabled"
#: camera 节键：相机 **IP**（str）。
CFGK_CAMERA_IP = "ip"
#: camera 节键：**RTSP 端口**（int；缺省 554）。
CFGK_CAMERA_PORT = "port"
#: camera 节键：**账号**（str）。
CFGK_CAMERA_USERNAME = "username"
#: camera 节键：**口令**（str）。
#: [安全] 落盘与 GET 应答都要**脱敏**（不回显明文）；日志里只出现账号。
CFGK_CAMERA_PASSWORD = "password"
#: camera 节键：**码流档**（"main" 主码流 / "minor" 子码流）。
CFGK_CAMERA_STREAM = "stream"
#: camera 节键：**采集帧率**（int）。
CFGK_CAMERA_FPS = "fps"
#: camera 节键：**输出帧宽**（int；等高缩放）。
CFGK_CAMERA_WIDTH = "width"
#: camera 节键：**JPEG 质量**（int，1~100，**越大越清晰**、文件越大）。
#: [口径 = GStreamer jpegenc 的 quality]（与板端 mppjpegenc 的 q-factor 同向；
#: **与 ffmpeg 的 -q:v 方向相反** —— ffmpeg 是 1~31 越小越好 ⇒ 两套语义混用
#: 会得到"调大反而更糊"的怪现象）。
#: 实测（704² 源，板端）：quality=70→78KB、quality=90→138KB；
#: 同体积下**软编画质优于硬编**（mppjpegenc q95 只有 39KB 但画面块状明显）。
CFGK_CAMERA_QUALITY = "quality"
#: camera 节键：**握手/重连超时**（毫秒）。
CFGK_CAMERA_TIMEOUT_MS = "timeoutMs"

#: 缺省值（缺键 = 用缺省）。
CAMERA_ENABLED_DEF = False
CAMERA_IP_DEF = ""
CAMERA_PORT_DEF = 554
CAMERA_USERNAME_DEF = "admin"
CAMERA_PASSWORD_DEF = ""
CAMERA_STREAM_DEF = "minor"
CAMERA_FPS_DEF = 2
CAMERA_WIDTH_DEF = 704
CAMERA_QUALITY_DEF = 80
CAMERA_TIMEOUT_MS_DEF = 5000

#: 码流档（协议稳定 id）。
CAMERA_STREAM_MAIN = "main"
CAMERA_STREAM_MINOR = "minor"
#: [码流档取值集合] 非法值 fail-closed 拒绝（照 auto/protect 节的纪律）。
CAMERA_STREAM_CHOICES = (CAMERA_STREAM_MAIN, CAMERA_STREAM_MINOR)

#: [帧率档位＝跟随相机自身档位] 实测本相机（TP-LINK IPC）能力表的
#: frame_rates = [65537, 65546, 65551, 65556]，即 65536+fps ⇒ **1/10/15/20**
#: 四档，**相机没有 25/30fps** ⇒ 采集帧率只在这四档里选（也可低于相机帧率
#: 做抽帧，例如在 20fps 的流上取 2fps）。
CAMERA_FPS_CHOICES = (1, 10, 15, 20)
#: 采集帧率取值范围（1~30；超过相机档位时按相机实际帧率，不报错）。
CAMERA_FPS_MIN = 1
CAMERA_FPS_MAX = 30
#: 输出帧宽范围（px）。
CAMERA_WIDTH_MIN = 128
CAMERA_WIDTH_MAX = 4096
#: JPEG 质量范围（1~100，与 GStreamer jpegenc 的 quality 同口径）。
CAMERA_QUALITY_MIN = 1
CAMERA_QUALITY_MAX = 100

#: [2026-11-19 架构转向：画面直传] camera 节键：**传输模式**
#: "stream"（**缺省**，相机 H.264/H.265 子码流不解码直接转发，解码在客户端
#: ⇒ 服务端不再启 gst，CPU 从 ~90% 单核归零、帧率从 2fps 上到相机自身
#: 20fps）/ "jpeg"（旧路：服务端 gst 硬解→软编 JPEG，作**兜底**保留——
#: 老客户端/排查问题时可切回）。
CFGK_CAMERA_TRANSPORT = "transport"
CAMERA_TRANSPORT_STREAM = "stream"
CAMERA_TRANSPORT_JPEG = "jpeg"
CAMERA_TRANSPORT_CHOICES = (CAMERA_TRANSPORT_STREAM, CAMERA_TRANSPORT_JPEG)
CAMERA_TRANSPORT_DEF = CAMERA_TRANSPORT_STREAM

#: camera 节键：**期望的编码**（"h264" 缺省 / "h265"）。外网访问带宽紧时
#: 切 h265（子码流 512K → ~256K）。服务端从 SDP 探测**实际**编码并随
#: 状态回传（actualCodec）——配置与实际不一致时照转不误（转发本来就不
#: 关心编码），只是客户端要能解。
CFGK_CAMERA_CODEC = "codec"
CAMERA_CODEC_H264 = "h264"
CAMERA_CODEC_H265 = "h265"
CAMERA_CODEC_CHOICES = (CAMERA_CODEC_H264, CAMERA_CODEC_H265)
CAMERA_CODEC_DEF = CAMERA_CODEC_H264

#: camera 节键：**客户端解码方式**（远端设置相机卡可编辑；管理员一处配置
#: 全部客户端统一行为）："auto"（**缺省**，按机器 GPU 依次试 qsv/cuvid/amf，
#: 都不行回落软解）/ "on"（强制硬解，硬解不可用则画面异常并在状态行明示）/
#: "off"（强制软解）。
CFGK_CAMERA_HW_DECODE = "hwDecode"
CAMERA_HW_AUTO = "auto"
CAMERA_HW_ON = "on"
CAMERA_HW_OFF = "off"
CAMERA_HW_CHOICES = (CAMERA_HW_AUTO, CAMERA_HW_ON, CAMERA_HW_OFF)
CAMERA_HW_DEF = CAMERA_HW_AUTO
# ---- 连接方式 / MAC / 断线重连（2026-11-20 用户口径）----
#: 连接方式：按 IP 直连（缺省）/ 按 MAC（相机是 DHCP 动态 IP，IP 可能变——
#: 服务端每次连接前把 MAC 解析成当前 IP：先查本机 ARP 表，查不到就对
#: 候选网段做一次 TCP 探测把 ARP 表喂起来再查）。
CFGK_CAMERA_RESOLVE_MODE = "resolveMode"
CAMERA_RESOLVE_IP = "ip"
CAMERA_RESOLVE_MAC = "mac"
CAMERA_RESOLVE_CHOICES = (CAMERA_RESOLVE_IP, CAMERA_RESOLVE_MAC)
CAMERA_RESOLVE_DEF = CAMERA_RESOLVE_IP
#: 相机 MAC（AA:BB:CC:DD:EE:FF；大小写/连字符宽容，存盘归一成小写冒号）。
CFGK_CAMERA_MAC = "mac"
#: 断线重连：开关 + 重连间隔（秒）。关 = 连不上/掉线后**停在那里**报错
#: （人工再「应用」才重试）；开 = 每隔间隔秒重试一次（不再指数退避）。
CFGK_CAMERA_RECONNECT_ENABLED = "reconnectEnabled"
CFGK_CAMERA_RECONNECT_INTERVAL_S = "reconnectIntervalS"
CAMERA_RECONNECT_ENABLED_DEF = True
CAMERA_RECONNECT_INTERVAL_S_DEF = 5
CAMERA_RECONNECT_INTERVAL_S_MIN = 1
CAMERA_RECONNECT_INTERVAL_S_MAX = 3600

#: 分片 flags 扩展位（与 C 头 HSF_CAM_FRAME_FLAG_* / 两端客户端 proto 逐值同步）：
#: bit2 = 载荷是**编码流 NAL**（Annex-B，含 00000001 起始码；frameId=NAL 序号，
#: width/height=0）；bit3 = 该编码流是 **H.265**（bit2=0 时恒 0 = JPEG）。
CAM_FRAME_FLAG_ES = 0x0004
CAM_FRAME_FLAG_H265 = 0x0008

# ---- 智能执行器配置（smart_valves 节；2026-12-03 故障报警补齐）----
#
#: [这一节是什么] 精小型智能一体化执行器（485 Modbus-RTU 阀位式）的远程
#: 配置面。条目清单（items：name/bus/unit/enabled）由**配置文件**维护
#: （装配按它建对象），远程设置里**只读回显**；可写的只有 faultStop 一个键。
#:
#: [PY 三端先行] 本节 C 端暂无对应宏（规格只做 Python 服务端/桌面客户端/
#: 网页端三端）⇒ client_py / webui_py 的 proto.py 与这里**逐字同值**。
CFG_SECTION_SMART_VALVES = "smart_valves"
#: smart_valves 节键：**故障时停止设备**（bool；缺省 true）。
#:
#: [语义] 执行器故障（FC02 故障位 / 动作超时）⇒ 报警（具体 E 码进报警表
#: + TOPIC_AUTO_ALARM）并**始终锁存**（故障消失不解锁，需人工复位）；
#: 本键只控制"要不要顺带停设备"（与现场停止按钮同款：变频器停 +
#: 进水泵关 + 阀按模式规则复位）。false = 只报警 + 锁存，不动设备。
#: [2026-12-05 两台调节阀共用] 本键同时管进水调节阀（智能执行器）与
#: 加药调节阀（RS485 比例阀）——两台牌子/协议不同，但「故障要不要停线」
#: 是同一个运行保护决策；报警各自带 dev 键区分型号/来源。
CFGK_SMART_VALVE_FAULT_STOP = "faultStop"
SMART_VALVE_FAULT_STOP_DEF = True
#: smart_valves 节键：**逐台启停**（bool 数组；2026-12-03 设备禁用补齐）。
#:
#: [语义] 长度必须等于 items 数（不等明确拒）；逐位写 items[i].enabled 并
#: 落盘；SET 成功后 restart_polling ⇒ 停用的台立即停轮询、启用的台立即
#: 恢复（装配期对象恒建，运行期开关只门控轮询/控制——与浊度逐台同口径）。
#: GET 的 items[i].enabled 本就回显（单一事实源在 items 里，本键只是
#: **写入口**）。[两端同步点] client_py / webui_py 的 proto.py 逐字同值。
CFGK_SMART_VALVE_ITEMS_ENABLED = "itemsEnabled"
#: smart_valves 节键：**逐台 485 轮询周期**（int 数组，毫秒；2026-12-03
#: 逐台化——原全组 pollMs 键撤掉，不再往 0x0116 暴露）。
#:
#: [语义] 每台执行器一个自己的周期（items[i].poll_ms）。SET 必须 int 数组
#: （bool 不算），长度等于 items 数、逐项 200~60000，长度/越界/坏类型
#: 明确拒（fail-closed，文案含 itemPollMs）；合法 ⇒ 逐台写
#: items[i]["poll_ms"] 并同步已存在设备对象的 poll_ms 属性（轮询循环按
#: 对象属性每拍重读 ⇒ 改完下拍生效，不必重启任务）。GET 的 items[i].pollMs
#: 本就逐台回显（单一事实源在 items 里，本键只是**写入口**）。
#: cfg.smart_valves 的全组 "poll_ms" 仅为老 cfg 兼容保留在字典里，
#: GET/SET 均不暴露（load 也不拿它逐台兜底——逐台缺/非法一律回缺省）。
#: 未接线/停用的台建议放大以减少总线占用。
#: [两端同步点] client_py / webui_py 的 proto.py 逐字同值；C 端暂无。
CFGK_SMART_VALVE_ITEMS_POLL_MS = "itemPollMs"
#: 逐台轮询周期缺省（毫秒）；load 逐台缺/非法回本值（不回落全组键）。
SMART_VALVE_POLL_MS_DEF = 500
#: 逐台轮询周期合法范围（毫秒，闭区间；load 与 SET 两端同范围）。
SMART_VALVE_POLL_MS_MIN = 200
SMART_VALVE_POLL_MS_MAX = 60000
#: GET items[i] 里**逐台**周期回显键（写入口是上面的 itemPollMs 数组）。
CFGK_SMART_VALVE_ITEM_POLL_MS = "pollMs"

# ---- 设备掉线保护（device_guard 节；2026-12-03 新增）----
#
#: [这一节是什么] 逐设备配置「掉线了怎么办」：掉线 = **采不到数据**
#: （从站离线或数据过期，即 health ∈ {HEALTH_STALE, HEALTH_OFFLINE}；
#: **FAULT = 在线但故障，不算掉线**——故障走设备故障链 kind=7，
#: 与 autocontrol._vfd_telemetry_valid 的既有口径一致）。两个动作各配各的：
#:   · stop  = 自动模式下该设备掉线 ⇒ **立即停止设备并锁存**
#:     （等价现场停止按钮 + 报警锁存，人工复位后才允许再启动）；
#:   · block = 该设备掉线期间 **禁止启动自动模式**（远程 op=1、现场启动
#:     按钮、启动灯 ready 三处同源 —— 都走 start_preconditions）。
#: 缺省全部 false（保护不开；由现场按工艺决定哪些设备要保护）。
#: 非自动模式只发告警边沿（kind=AUTO_ALARM_DEVICE_OFFLINE），不停不锁。
#:
#: [两端同步点] 与 client_py / webui_py 的 proto.py 逐字同值；C 端暂无。
CFG_SECTION_DEVICE_GUARD = "device_guard"
#: device_guard 节的**设备键**（未知键 fail-closed 拒）。
#: [2026-12-05 扩展] 加药流量计/加药调节阀纳入掉线保护（新设备落地）；
#: smart 的显示名由「智能执行器」改为现场配置名「进水调节阀」。
#: [2026-12-12 加药计量泵] 追加 dosing_pump（缺省 false，保护不开）。
DEVICE_GUARD_DEVICE_KEYS = (
    "vfd", "temphum", "flowmeter", "turbidity1", "turbidity2",
    "analog", "digital", "valves", "pump", "smart",
    "dosing_flow", "dosing_valve", "dosing_pump",
)
#: device_guard 节每设备的**动作键**（bool；未知键拒）。
DEVICE_GUARD_ACTION_KEYS = ("stop", "block")

# ---- 自动循环（组合模式「自动」的配置；2026-11-12 用户定案）----
#
#: [循环顺序 · 2026-11-18 起可配] 缺省＝产水 →（压差或定时兜底触发）→
#: 反洗 →（定时）→ 顺洗 →（定时）→ 产水 ……；但**参与循环的模式与顺序
#: 由配置决定**（见 CFG_AUTO_CYCLE_MODES）：列表第一个＝主运行阶段（按
#: 压差/定时兜底切换），其余按各自时长到期切换，最后一个的下一个＝第一个。
#:
#: [键的位置] auto 配置节内的 "cycle" 子节（与 "modes" 平级）。
CFG_AUTO_CYCLE = "cycle"
#: 循环总开关（关掉则组合模式「自动」启动被拒：循环配置校验口径）。
CFG_AUTO_CYCLE_ENABLED = "enabled"
#: **主运行阶段**（列表第一个）切换到下一阶段的**压差阈值**（MPa；现场
#: 压差计量程见模拟量配置）。
CFG_AUTO_CYCLE_PRESS_THRESHOLD = "pressThreshold"
#: 比较方向：压差 **大于** 阈值才切 / **小于** 阈值才切。
CFG_AUTO_CYCLE_PRESS_COMPARE = "pressCompare"
#: 是否启用**定时器兜底**（默认关）：启用后即使压差一直不满足，主运行阶段
#: 到阈值时间也强制切下一阶段（防止压差计坏掉导致流程卡死）。
CFG_AUTO_CYCLE_TIMER_FALLBACK = "timerFallback"
#: 主运行阶段的兜底定时（**分钟**）。
CFG_AUTO_CYCLE_TIMER_MINUTES = "timerMinutes"
#: 反洗运行时间（**分钟**）——**旧键**，保留是为了老读方不受影响；新的
#: 各阶段时长统一走 CFG_AUTO_CYCLE_STAGE_MINUTES（保存时两套都写）。
CFG_AUTO_CYCLE_BACKWASH_MINUTES = "backwashMinutes"
#: 顺洗运行时间（**分钟**）——同上（旧键）。
CFG_AUTO_CYCLE_RINSE_MINUTES = "rinseMinutes"
#: **参与循环的模式列表**（有序的字符串数组；元素＝模式 id）。
#:
#: [为什么必须保序] 列表的**顺序就是循环的顺序**（第一个＝主运行阶段）⇒
#: 必须用 list（用 set 会丢顺序 ⇒ 循环顺序随机）。
#: [SET 是 fail-closed 的] 类型错 / 未知模式 / 重复模式 / 空列表 ⇒ 明确
#: 报错，不静默接受（见 app._cfg_set_auto_cycle）。
CFG_AUTO_CYCLE_MODES = "cycleModes"
#: **各阶段时长**（对象：{模式 id: 分钟}）。
#:
#: [为什么新增这张表] 原来的 backwashMinutes/rinseMinutes 只管两个固定
#: 模式；参与列表可配之后，**每个**阶段都要能配自己的时长。
#: [向后兼容] 配置里**没有**本键时，由旧的 backwashMinutes/rinseMinutes
#: 合成（{backwash:…, rinse:…}）；表里没写的模式按缺省 10 分钟。
#:
#: [2026-11-18 起为**兼容视图**] 真正的"每阶段切换条件"改由 stageCfg
#: 承担（下面）——`stageMinutes` 只是 stageCfg 里 timerMinutes 的**派生
#: 视图**（服务端 GET 时由 stageCfg 算出、SET 时折进 stageCfg）⇒
#: **单一事实源**仍是 stageCfg，这个键只服务已经上线的旧客户端界面
#: （它只认"每阶段多少分钟"这一个概念）。
CFG_AUTO_CYCLE_STAGE_MINUTES = "stageMinutes"

#: **各阶段的切换条件**（对象：{模式 id: {…}}）。
#:
#: [为什么升级成"每阶段各自一份"] 2026-11-18 之前只有"产水按压差（+可选
#: 兜底定时）、反洗/顺洗按固定分钟数"这一套**写死**的口径 ⇒ 现场想
#: "反洗也按压差切"或"产水不按压差、只按分钟"都得改代码。现在**每个参与
#: 阶段**都能各自配两个触发条件（互不排斥、**先到先切**）：
#:   · 压差触发：pressEnabled + pressThreshold + pressCompare；
#:     **压差读不到 ⇒ 不切**（不按缺数据误判，沿用既有安全侧口径）；
#:   · 定时触发：timerEnabled + timerMinutes；本阶段已耗时 ≥ 分钟 ⇒ 切。
#: 两个触发**都没开** ⇒ 该阶段配置非法 ⇒ 启动闸明确拒绝（fail-closed）。
#:
#: [键名] 协议面 camelCase（pressEnabled/…）；配置文件面 snake_case
#: （press_enabled/…）——规整助手**两种拼写都认**（见
#: `normalize_cycle_stage_cfg`）。
CFG_AUTO_CYCLE_STAGE_CFG = "stageCfg"
#: 阶段是否启用**压差触发**。
CFG_AUTO_CYCLE_STAGE_PRESS_ENABLED = "pressEnabled"
#: 阶段的压差阈值（MPa；夹在 [0, AUTO_CYCLE_PRESS_THRESHOLD_MAX]）。
CFG_AUTO_CYCLE_STAGE_PRESS_THRESHOLD = "pressThreshold"
#: 阶段的压差比较方向（"gt" 大于 / "lt" 小于）。
CFG_AUTO_CYCLE_STAGE_PRESS_COMPARE = "pressCompare"
#: 阶段是否启用**定时触发**。
CFG_AUTO_CYCLE_STAGE_TIMER_ENABLED = "timerEnabled"
#: 阶段的定时时长（分钟；夹在 [AUTO_CYCLE_MINUTES_MIN, AUTO_CYCLE_MINUTES_MAX]）。
CFG_AUTO_CYCLE_STAGE_TIMER_MINUTES = "timerMinutes"

#: stageCfg 条目的字段：协议键(camelCase) / 配置键(snake_case) / 类型。
#:
#: [为什么列成一张表] 协议面（app.py 回显/收 SET）与配置面（config.py 落盘/
#: 读盘）字段名不同（camelCase vs snake_case）⇒ 两边各写一遍迟早对不上
#: ⇒ 列一张表，两边都照它换算。
AUTO_CYCLE_STAGE_FIELDS = (
    (CFG_AUTO_CYCLE_STAGE_PRESS_ENABLED, "press_enabled", "bool"),
    (CFG_AUTO_CYCLE_STAGE_PRESS_THRESHOLD, "press_threshold", "float"),
    (CFG_AUTO_CYCLE_STAGE_PRESS_COMPARE, "press_compare", "str"),
    (CFG_AUTO_CYCLE_STAGE_TIMER_ENABLED, "timer_enabled", "bool"),
    (CFG_AUTO_CYCLE_STAGE_TIMER_MINUTES, "timer_minutes", "int"),
)

#: 压差比较方向取值。
AUTO_PRESS_COMPARE_GT = "gt"     #: 大于阈值才切换
AUTO_PRESS_COMPARE_LT = "lt"     #: 小于阈值才切换
AUTO_PRESS_COMPARE_KEYS = (AUTO_PRESS_COMPARE_GT, AUTO_PRESS_COMPARE_LT)

#: 自动循环配置缺省（与客户端 proto 同值）。
AUTO_CYCLE_ENABLED_DEF = True
AUTO_CYCLE_PRESS_THRESHOLD_DEF = 0.5     # MPa
AUTO_CYCLE_PRESS_COMPARE_DEF = AUTO_PRESS_COMPARE_GT
AUTO_CYCLE_TIMER_FALLBACK_DEF = False    # 定时兜底**默认不开启**（用户定案）
AUTO_CYCLE_TIMER_MINUTES_DEF = 30
AUTO_CYCLE_BACKWASH_MINUTES_DEF = 10
AUTO_CYCLE_RINSE_MINUTES_DEF = 10
#: **参与循环的模式缺省有序列表**（产水→反洗→顺洗；与旧硬编码链一致 ⇒
#: 老配置零改动仍按原样跑）。
AUTO_CYCLE_MODES_DEF = ("produce", "backwash", "rinse")
#: **各阶段时长**的缺省映射（模式 id → 分钟）；由旧的
#: backwashMinutes/rinseMinutes 合成而来（向后兼容）。
AUTO_CYCLE_STAGE_MINUTES_DEF = {
    "backwash": AUTO_CYCLE_BACKWASH_MINUTES_DEF,
    "rinse": AUTO_CYCLE_RINSE_MINUTES_DEF,
}
#: 时长映射里**没写**的模式 ⇒ 缺省时长（分钟）。
AUTO_CYCLE_STAGE_MINUTES_FALLBACK = 10
#: 阶段缺省：**压差触发开**（主运行阶段；现场口径「压差到了就切」）。
AUTO_CYCLE_STAGE_PRESS_ENABLED_DEF = True
#: 阶段缺省：**定时触发关**（兜底定时默认不开启——用户 2026-11-12 定案，
#: 现场压差计正常，用不着兜底；缺省开会把"定时兜底"变成常开行为）。
AUTO_CYCLE_STAGE_TIMER_ENABLED_DEF = False
#: 阶段缺省：**定时分钟数**（非主运行阶段：反洗/顺洗/放水各跑 10 分钟）。
AUTO_CYCLE_STAGE_TIMER_MINUTES_DEF = 10
#: **主运行阶段**（参与列表的第一个）的缺省切换条件：
#: 压差触发**开**（阈值 0.5 MPa、大于才切），定时触发**关**（30 分钟的
#: 兜底定时默认不开——用户 2026-11-12 定案）。
AUTO_CYCLE_STAGE_MAIN_DEF = {
    "press_enabled": AUTO_CYCLE_STAGE_PRESS_ENABLED_DEF,
    "press_threshold": AUTO_CYCLE_PRESS_THRESHOLD_DEF,
    "press_compare": AUTO_CYCLE_PRESS_COMPARE_DEF,
    "timer_enabled": AUTO_CYCLE_STAGE_TIMER_ENABLED_DEF,
    "timer_minutes": AUTO_CYCLE_TIMER_MINUTES_DEF,
}
#: **其余阶段**的缺省切换条件：压差触发**关**，定时触发**开**（10 分钟）。
AUTO_CYCLE_STAGE_TIMED_DEF = {
    "press_enabled": False,
    "press_threshold": AUTO_CYCLE_PRESS_THRESHOLD_DEF,
    "press_compare": AUTO_CYCLE_PRESS_COMPARE_DEF,
    "timer_enabled": True,
    "timer_minutes": AUTO_CYCLE_STAGE_TIMER_MINUTES_DEF,
}
#: **各阶段切换条件的缺省**（{模式 id: {字段}}）——缺省参与列表
#: （产水→反洗→顺洗）下：产水＝主运行阶段（压差切），反洗/顺洗/放水＝定时
#: 阶段（各 10 分钟）。
#:
#: [与旧写死链逐字一致] 改动前的行为就是"产水按压差（+可选兜底定时）切、
#: 反洗/顺洗各 10 分钟切" ⇒ 这份缺省保证**老配置零改动仍按原样跑**。
AUTO_CYCLE_STAGE_CFG_DEF = {
    "produce": dict(AUTO_CYCLE_STAGE_MAIN_DEF),
    "backwash": dict(AUTO_CYCLE_STAGE_TIMED_DEF),
    "rinse": dict(AUTO_CYCLE_STAGE_TIMED_DEF),
    "drain": dict(AUTO_CYCLE_STAGE_TIMED_DEF),
}
#: 各分钟项允许范围（1~1440 分钟 = 1 分钟 ~ 1 天）。
AUTO_CYCLE_MINUTES_MIN = 1
AUTO_CYCLE_MINUTES_MAX = 44640   # [2026-12-18 用户「上限提升到一个月」] 31 天 = 44640 分钟（月级口径，与新三键 86400s/1440m→2678400s/44640m 一致）
#: 压差阈值允许范围（MPa；防手滑填成 1000）。
AUTO_CYCLE_PRESS_THRESHOLD_MAX = 10.0

#: **顶层循环次数**（auto.cycle 子节；2026-11-27 用户「自动循环模式，远端
#: 设置中顶层的也支持下循环次数，支持一直循环，或指定循环次数后停止」）：
#: 0 = **一直循环**（缺省 ⇒ 与既有行为逐字一致）；N>=1 = **展开计划**
#: （含嵌套组的重复遍数）完整跑完 N 轮后**自动停止**（等价现场停止按钮）。
#:
#: [计数口径] 一轮 = 展开计划全部阶段跑完、**从末位回绕到首实例**时算一轮；
#: 到第 N 轮的那个回绕点**直接停**，不再进入新一轮（见
#: autocontrol._cycle_tick）。运行期改它**不立即生效**（启动时快照，与
#: instances 同口径：停止再启动才生效）。
#:
#: [键名] 协议面 camelCase（topRepeat）；配置文件面 snake_case
#: （top_repeat，与 cycle 其它落盘键同风格）。
#: [同步范围] 仅 Python 服务端（C 端本期不动）。
CFG_AUTO_CYCLE_TOP_REPEAT = "topRepeat"
#: 顶层循环次数缺省值：**0 = 一直循环**（保持既有行为）。
AUTO_CYCLE_TOP_REPEAT_DEF = 0
#: 顶层循环次数上限（防手滑；99 会把一天内跑不完 ⇒ 上限给到 999）。
AUTO_CYCLE_TOP_REPEAT_MAX = 999

# ---- 自动循环实例化（2026-11-26 用户定案；auto.cycle.instances）----
#
#: [这一节是什么] 循环从「参与模式列表 + 每模式一份切换条件」升级为
#: **有序的「模式实例」列表**：每个元素 = 一个模式的一次出现（同 mode 可
#: **重复出现多次**——例如 产水→反洗→产水→顺洗），顺序＝循环顺序，
#: 第一个＝起始实例，末位回绕首位。实例**自带全套参数**（设备/触发×4/
#: 转速/方向/加速度/两复位/两换相策略），不再与 auto.modes 公用。
#:
#: [向后兼容] 老配置（只有 cycleModes/stageCfg/六扁平键）继续有效：
#: 未显式配置 instances 时按旧键**现场合成**实例（见
#: `synthesize_cycle_instances`）；旧键降级为**派生兼容视图**（由实例算出，
#: 见 `cycle_instances_compat_view`）。
#:
#: [两端同步点] 实例键名与上限与 client_py/hsfsrv_client/proto.py 逐值同步
#: （C 端已弃用，不再同步）。
#: cycle 子节新键：**有序实例列表**（协议面 camelCase；配置面 snake_case，
#: 两种拼写规整时都认——沿用 normalize_cycle_stage_cfg 的先例）。
CFG_AUTO_CYCLE_INSTANCES = "instances"
#: 实例数上限（防手滑 + GET 快照体积；旧 cycleModes 无此闸因池子只有
#: 4 个不重复 id）。
AUTO_CYCLE_INSTANCES_MAX = 32

#: **进水压力 / 出水压力 显示名**（换算表名字 = 配置侧唯一稳定标识；
#: 模拟量 rebuild_scales 的 scale 名、`_history_analog_by_name` 查表、
#: 历史列名、三端设置卡标签都收口到这两个常量——以后改名只动这里。
#: 2026-11-26 用户定案「压力1改名进水压力，压力2改名出水压力」）。
PRESS1_LABEL = "进水压力"
PRESS2_LABEL = "出水压力"

#: **压差计**的换算表名字（与上面同族：rebuild_scales 用它命名的 scale 是
#: `_history_analog_by_name` 的查表锚点）。2026-11-27 工作流发现压差取数
#: 三处写死 CH0（pressChannel 可远端改）⇒ 收口到这个常量，一律按名查表。
PRESSURE_LABEL = "压差计"

#: **进水浊度 / 出水浊度 显示名**（2026-11-26 用户「历史数据两个浊度、
#: 两个压力列名已改，表格还是老名字」）：遥测设备名是「进水浊度仪/
#: 出水浊度仪」，历史/趋势列名用去掉「仪」的短名 + 单位，与压力同名族。
TURB1_LABEL = "进水浊度"
TURB2_LABEL = "出水浊度"

#: 实例对象逐键（协议面 camelCase；配置面 snake_case 由
#: AUTO_CYCLE_INSTANCE_FIELDS 给出对应关系）。
CYCLE_INST_MODE = "mode"
#: **实例自定义名称**（2026-11-27 用户「添加的各个模式后可以在设置卡片
#: 中改名」）：空串 = 按默认规则「产水模式#N」；非空 = 界面/日志/
#: autoStageTitle 原样使用。限长 CYCLE_INST_TITLE_MAX。
CYCLE_INST_TITLE = "title"
#: 名称长度上限（字符）：防撑爆列表行/快照帧；超长 SET 拒绝。
CYCLE_INST_TITLE_MAX = 24

#: **嵌套组合实例**（2026-11-27 用户「自动循环支持嵌套，可以添加一个
#: 组合模式，组合模式中可以再添加多个模式并且可以设置这个嵌套中添加的
#: 模式可以循环几遍，支持改名」）：
#:   · `mode = "group"` 表示这一项是**组**（不是可运行模式）；
#:   · `children` = 组内子实例数组（只允许一层：子项不得再是 group）；
#:   · `repeat` = 组内序列重复遍数（1~99，缺省 1）。
#: 执行时**展开成扁平序列**（children × repeat），状态机按展开下标推进。
CYCLE_INST_GROUP = "group"
CYCLE_INST_CHILDREN = "children"
CYCLE_INST_REPEAT = "repeat"
CYCLE_INST_REPEAT_MIN = 1
CYCLE_INST_REPEAT_MAX = 99
#: 嵌套层数上限（顶层算第 1 层）：组合里可以再放组合，但最多 3 层——
#: 防用户误配出"永远跑不完"的深树，也控 GET 帧体积与界面复杂度。
CYCLE_GROUP_DEPTH_MAX = 3
CYCLE_INST_DEVICES = "devices"
CYCLE_INST_PRESS_ENABLED = "pressEnabled"
CYCLE_INST_PRESS_THRESHOLD = "pressThreshold"
CYCLE_INST_PRESS_COMPARE = "pressCompare"
CYCLE_INST_PRESS1_ENABLED = "press1Enabled"
CYCLE_INST_PRESS1_THRESHOLD = "press1Threshold"
CYCLE_INST_PRESS1_COMPARE = "press1Compare"
CYCLE_INST_PRESS2_ENABLED = "press2Enabled"
CYCLE_INST_PRESS2_THRESHOLD = "press2Threshold"
CYCLE_INST_PRESS2_COMPARE = "press2Compare"
#: **浊度触发**（2026-11-27 用户「切换条件增加出水浊度切换方式」+
#: 「顺道进水浊度也加进去」）：每实例各配两路，单位 **NTU**（float），
#: 比较方向 gt/lt 与压力同款；`None`（离线/陈旧）不判定不切。
CYCLE_INST_TURB1_ENABLED = "turb1Enabled"
CYCLE_INST_TURB1_THRESHOLD = "turb1Threshold"
CYCLE_INST_TURB1_COMPARE = "turb1Compare"
CYCLE_INST_TURB2_ENABLED = "turb2Enabled"
CYCLE_INST_TURB2_THRESHOLD = "turb2Threshold"
CYCLE_INST_TURB2_COMPARE = "turb2Compare"
#: **触发持续时间去抖**（2026-12-01 用户「瞬时误差值不该触发切换」）：
#: 五个模拟量触发（压差/进水压力/出水压力/进水浊度/出水浊度）各自可配
#: 「连续满足达到设定时长才切相，中途不满足清零重计」。毫秒；**0 = 立即**
#: （缺省 ⇒ 既有无去抖口径，老配置零迁移）。
CYCLE_INST_PRESS_HOLD_MS = "pressHoldMs"
CYCLE_INST_PRESS1_HOLD_MS = "press1HoldMs"
CYCLE_INST_PRESS2_HOLD_MS = "press2HoldMs"
CYCLE_INST_TURB1_HOLD_MS = "turb1HoldMs"
CYCLE_INST_TURB2_HOLD_MS = "turb2HoldMs"
#: 持续时间允许上限（0~600000ms = 0~10 分钟；0=立即切换）。防手滑。
AUTO_CYCLE_HOLD_MS_MAX = 600000
CYCLE_INST_TIMER_ENABLED = "timerEnabled"
CYCLE_INST_TIMER_MINUTES = "timerMinutes"
#: [定时切换支持秒/分钟 2026-12-18 用户定案] 定时时长与延迟/时长/强制三组
#: 同款 (值, 单位) 两键：值 float（可小数）、单位 s/m 可切换；内部毫秒由
#: `cycle_inst_duration_ms(cfg, "timer")` 现算。**兼容迁移（关键）**：
#: 老配置只有 `timerMinutes`（int 分钟）⇒ 读取/运行期 `timerValue` 缺失时
#: 回落 timer_minutes（单位 m）——`normalize_cycle_instances` 与
#: `cycle_inst_timer_ms` 两条路都保留，老 cfg 零迁移继续跑。
CYCLE_INST_TIMER_VALUE = "timerValue"
CYCLE_INST_TIMER_UNIT = "timerUnit"
CYCLE_INST_STIR_RPM = "stirRpm"
CYCLE_INST_STIR_REVERSE = "stirReverse"
#: 搅拌加速度（rpm/s；0=跟随变频器当前加速时间——语义同
#: AUTO_MODE_STIR_ACCEL_RPM_S，只是从「逐模式」搬进「逐实例」）。
CYCLE_INST_STIR_ACCEL = "stirAccelRpmS"

# ---- [搅拌电机扩展 + 强制运行时间 2026-12-17 用户定案] ----
#
#: **时间单位枚举**（延迟启动/启动时长/强制运行时间三组共用）：
#:   · "s" = 秒（**缺省**）；"m" = 分钟。界面下拉可切换、与数值联动换算；
#:     协议面存 (值, 单位) 两键（值 float、单位枚举），**内部毫秒**由
#:     `cycle_inst_duration_ms` 现算（单一事实源 = 值+单位，不落派生 ms，
#:     避免两处口径漂移）。
#: [与 client_py/hsfsrv_client/proto.py、webui_py/hsfweb/proto.py 逐值同步]
AUTO_TIME_UNIT_S = "s"
AUTO_TIME_UNIT_M = "m"
AUTO_TIME_UNIT_IDS = (AUTO_TIME_UNIT_S, AUTO_TIME_UNIT_M)
AUTO_TIME_UNIT_DEF = AUTO_TIME_UNIT_S
#: 单位 ⇒ 毫秒换算系数（内部统一毫秒比较/计时）。
AUTO_TIME_UNIT_FACTOR_MS = {AUTO_TIME_UNIT_S: 1000, AUTO_TIME_UNIT_M: 60000}
#: 三组时长的**毫秒上限**（24h；防手滑。SET 类型拒、越界按单位钳值）。
AUTO_CYCLE_DURATION_MS_MAX = 2678400000   # [2026-12-18 用户「上限提升到一个月」] 31 天（最长月）

#: **延迟启动**（前提：实例 devices 勾了 stirPump）：进入该实例**运行相**
#: 后，搅拌机延迟 N 时间才真正启动；不启用/0 = 按原逻辑立即启动。
CYCLE_INST_STIR_DELAY_ENABLED = "stirDelayEnabled"
CYCLE_INST_STIR_DELAY_VALUE = "stirDelayValue"
CYCLE_INST_STIR_DELAY_UNIT = "stirDelayUnit"
#: **启动时长**（前提同上）：搅拌机从**真正启动时刻**起算，达到时长就
#: 关闭；不启用 = 一直运行到模式切换。与延迟叠加时从延迟后的真正启动
#: 时刻起算（不是阶段起点）。
CYCLE_INST_STIR_RUN_ENABLED = "stirRunEnabled"
CYCLE_INST_STIR_RUN_VALUE = "stirRunValue"
CYCLE_INST_STIR_RUN_UNIT = "stirRunUnit"
#: **强制运行时间**（实例级换相闸，与搅拌无关）：设定时间内强制保持当前
#: 子模式不切换（挡住压差/压力/浊度/定时**全部**触发）；fail-closed：
#: timerEnabled 且 强制ms > timerMinutes×60000 ⇒ 整包拒；无定时豁免。
CYCLE_INST_FORCE_ENABLED = "forceRunEnabled"
CYCLE_INST_FORCE_VALUE = "forceRunValue"
CYCLE_INST_FORCE_UNIT = "forceRunUnit"

CYCLE_INST_RESET_ON_STOP = "resetValvesOnStop"
CYCLE_INST_RESET_ON_ESTOP = "resetValvesOnEstop"
CYCLE_INST_STIR_SWITCH = "stirSwitchPolicy"
CYCLE_INST_INLET_SWITCH = "inletSwitchPolicy"
#: [2026-12-13] 加药计量泵 / 加药调节阀的换相策略（同款三选）。
CYCLE_INST_DOSING_PUMP_SWITCH = AUTO_MODE_DOSING_PUMP_SWITCH
CYCLE_INST_DOSING_VALVE_SWITCH = AUTO_MODE_DOSING_VALVE_SWITCH
#: [2026-12-13] 加药搅拌泵换相策略。
CYCLE_INST_DOSING_STIR_SWITCH = AUTO_MODE_DOSING_STIR_SWITCH
#: **产水量/清洗量累计归属**（2026-12-01 用户「流量的正累计值按模式归属记为
#: 产水量或清洗量」）：逐实例三值——
#:   · `produce` = 本实例运行期间流量计正累计的增量记入**产水量**；
#:   · `clean`   = 记入**清洗量**（反洗/顺洗的缺省归属）；
#:   · `none`    = 不归属（放水等其它模式）。
#: 空串 = **按模式 id 推导缺省**（`stat_mode_default_for`）——老配置零迁移。
CYCLE_INST_STAT_MODE = "statMode"
AUTO_STAT_MODE_PRODUCE = "produce"
AUTO_STAT_MODE_CLEAN = "clean"
AUTO_STAT_MODE_NONE = "none"
AUTO_STAT_MODE_KEYS = (AUTO_STAT_MODE_PRODUCE,
                       AUTO_STAT_MODE_CLEAN,
                       AUTO_STAT_MODE_NONE)

#: **逐实例调节阀控制**（2026-12-05 用户「自动循环模式里面怎么没有这些」）：
#: 键形与模式级 `AUTO_VC_KEY` 完全一样（两台阀的 mode/openPct/flowSet/
#: kp/ki/kd）。实例级是**覆盖**：缺省 `{}` = 完全沿用该实例模式在
#: auto.modes 里的 valveControl（老配置/老客户端零迁移）；显式给了某台阀
#: 就按实例的跑（循环里同一模式多次出现可以配不同开度/流量目标）。
CYCLE_INST_VALVE_CONTROL = AUTO_VC_KEY

#: 实例条目的字段表：协议键(camelCase) / 配置键(snake_case) / 类型。
#:
#: [为什么列成一张表] 协议面（app.py 回显/收 SET）与配置面（config.py
#: 落盘/读盘）字段名不同 ⇒ 两边照它换算（与 AUTO_CYCLE_STAGE_FIELDS 同款）。
AUTO_CYCLE_INSTANCE_FIELDS = (
    (CYCLE_INST_MODE, "mode", "mode"),
    (CYCLE_INST_TITLE, "title", "title"),
    (CYCLE_INST_CHILDREN, "children", "children"),
    (CYCLE_INST_REPEAT, "repeat", "repeat"),
    (CYCLE_INST_DEVICES, "devices", "devices"),
    (CYCLE_INST_PRESS_ENABLED, "press_enabled", "bool"),
    (CYCLE_INST_PRESS_THRESHOLD, "press_threshold", "float"),
    (CYCLE_INST_PRESS_COMPARE, "press_compare", "compare"),
    (CYCLE_INST_PRESS1_ENABLED, "press1_enabled", "bool"),
    (CYCLE_INST_PRESS1_THRESHOLD, "press1_threshold", "float"),
    (CYCLE_INST_PRESS1_COMPARE, "press1_compare", "compare"),
    (CYCLE_INST_PRESS2_ENABLED, "press2_enabled", "bool"),
    (CYCLE_INST_PRESS2_THRESHOLD, "press2_threshold", "float"),
    (CYCLE_INST_PRESS2_COMPARE, "press2_compare", "compare"),
    (CYCLE_INST_TURB1_ENABLED, "turb1_enabled", "bool"),
    (CYCLE_INST_TURB1_THRESHOLD, "turb1_threshold", "float"),
    (CYCLE_INST_TURB1_COMPARE, "turb1_compare", "compare"),
    (CYCLE_INST_TURB2_ENABLED, "turb2_enabled", "bool"),
    (CYCLE_INST_TURB2_THRESHOLD, "turb2_threshold", "float"),
    (CYCLE_INST_TURB2_COMPARE, "turb2_compare", "compare"),
    # [持续时间去抖 2026-12-01] 五个模拟量触发各自独立的连续满足时长
    # （毫秒；0=立即）。SET 严格校验（类型拒/越界钳）见 app.py；
    # 配置文件宽松取（holdms 分支）见 _cycle_inst_field。
    (CYCLE_INST_PRESS_HOLD_MS, "press_hold_ms", "holdms"),
    (CYCLE_INST_PRESS1_HOLD_MS, "press1_hold_ms", "holdms"),
    (CYCLE_INST_PRESS2_HOLD_MS, "press2_hold_ms", "holdms"),
    (CYCLE_INST_TURB1_HOLD_MS, "turb1_hold_ms", "holdms"),
    (CYCLE_INST_TURB2_HOLD_MS, "turb2_hold_ms", "holdms"),
    (CYCLE_INST_TIMER_ENABLED, "timer_enabled", "bool"),
    (CYCLE_INST_TIMER_MINUTES, "timer_minutes", "minutes"),
    # [定时切换支持秒/分钟 2026-12-18] (值, 单位) 两键（durval/durunit 分支
    # 复用三组时长的既有校验）；与老键 timer_minutes 的成对同步见
    # cycle_inst_timer_sync（normalize / app SET 两条出口都调它）。
    (CYCLE_INST_TIMER_VALUE, "timer_value", "durval"),
    (CYCLE_INST_TIMER_UNIT, "timer_unit", "durunit"),
    (CYCLE_INST_STIR_RPM, "stir_rpm", "rpm"),
    (CYCLE_INST_STIR_REVERSE, "stir_reverse", "bool"),
    (CYCLE_INST_STIR_ACCEL, "stir_accel_rpm_s", "accel"),
    # [搅拌电机扩展 2026-12-17] 延迟启动/启动时长：协议存 (值, 单位) 两键，
    # 内部毫秒由 cycle_inst_duration_ms 现算（durval/durunit 分支见
    # _cycle_inst_field 与 app.py SET 校验）。前提 stirPump 在 devices。
    (CYCLE_INST_STIR_DELAY_ENABLED, "stir_delay_enabled", "bool"),
    (CYCLE_INST_STIR_DELAY_VALUE, "stir_delay_value", "durval"),
    (CYCLE_INST_STIR_DELAY_UNIT, "stir_delay_unit", "durunit"),
    (CYCLE_INST_STIR_RUN_ENABLED, "stir_run_enabled", "bool"),
    (CYCLE_INST_STIR_RUN_VALUE, "stir_run_value", "durval"),
    (CYCLE_INST_STIR_RUN_UNIT, "stir_run_unit", "durunit"),
    # [强制运行时间 2026-12-17] 实例级换相闸（挡全部触发）；
    # ≤定时 fail-closed 校验在 app.py _cycle_validate_triggers。
    (CYCLE_INST_FORCE_ENABLED, "force_run_enabled", "bool"),
    (CYCLE_INST_FORCE_VALUE, "force_run_value", "durval"),
    (CYCLE_INST_FORCE_UNIT, "force_run_unit", "durunit"),
    (CYCLE_INST_RESET_ON_STOP, "reset_valves_on_stop", "bool"),
    (CYCLE_INST_RESET_ON_ESTOP, "reset_valves_on_estop", "bool"),
    (CYCLE_INST_STIR_SWITCH, "stir_switch_policy", "policy"),
    (CYCLE_INST_INLET_SWITCH, "inlet_switch_policy", "policy"),
    # [2026-12-13] 加药计量泵 / 加药调节阀换相策略（同款三选）。
    (CYCLE_INST_DOSING_PUMP_SWITCH, "dosing_pump_switch_policy", "policy"),
    (CYCLE_INST_DOSING_VALVE_SWITCH, "dosing_valve_switch_policy", "policy"),
    (CYCLE_INST_DOSING_STIR_SWITCH, "dosing_stir_switch_policy", "policy"),
    # [产量/清洗量累计归属 2026-12-01] 三值枚举；空串 = 按模式 id 推导。
    (CYCLE_INST_STAT_MODE, "stat_mode", "statmode"),
    # [逐实例调节阀控制 2026-12-05] 与模式级同形；缺省空表 = 沿用模式级。
    (CYCLE_INST_VALVE_CONTROL, "valve_control", "valvecontrol"),
)

#: 实例各字段的**缺省**（internal snake_case 键 → 值）。
#:
#: [压差触发缺省关] 与旧 stageCfg 的「非主阶段」缺省一致（合成时由
#: 旧键链按角色覆盖：首实例=压差开，其余=定时开）。
#: [压力1/压力2 阈值缺省 1.0] 对齐 protect 的
#: PROTECT_PRESS_CHANNEL_HIGH_LIMIT_MPA_DEF（同一路传感器、同一量程口径）。
#: [复位开关缺省] 停止=关阀复位（True）/急停=保持现状（False）——与
#: 单模式 modes 的缺省同口径。
CYCLE_INST_DEFAULTS = {
    "mode": "",
    "title": "",
    "children": (),
    "repeat": 1,
    "devices": (),
    "press_enabled": False,
    "press_threshold": AUTO_CYCLE_PRESS_THRESHOLD_DEF,
    "press_compare": AUTO_PRESS_COMPARE_GT,
    "press1_enabled": False,
    "press1_threshold": 1.0,      # = PROTECT_PRESS_CHANNEL_HIGH_LIMIT_MPA_DEF
    "press1_compare": AUTO_PRESS_COMPARE_GT,
    "press2_enabled": False,
    "press2_threshold": 1.0,
    "press2_compare": AUTO_PRESS_COMPARE_GT,
    # [浊度触发缺省 2026-11-27] 进水浊度 5.0 NTU（原水较浑）、出水浊度
    # 1.0 NTU（滤后水一般 <1）；都缺省关，由现场按工艺勾选。
    "turb1_enabled": False,
    "turb1_threshold": 5.0,
    "turb1_compare": AUTO_PRESS_COMPARE_GT,
    "turb2_enabled": False,
    "turb2_threshold": 1.0,
    "turb2_compare": AUTO_PRESS_COMPARE_GT,
    # [持续时间去抖缺省 0 = 立即 2026-12-01] 老配置零迁移（与既有无去抖
    # 行为逐字一致）；现场按工艺逐触发配置。
    "press_hold_ms": 0,
    "press1_hold_ms": 0,
    "press2_hold_ms": 0,
    "turb1_hold_ms": 0,
    "turb2_hold_ms": 0,
    "timer_enabled": False,
    "timer_minutes": AUTO_CYCLE_STAGE_MINUTES_FALLBACK,
    # [定时切换 2026-12-18] timer_value **刻意不进缺省表**：缺键 =「没配
    # (值,单位)」⇒ 读取/SET 时从 timer_minutes 回填（
    # cycle_inst_timer_sync 的迁移分支，normalize 对手拼实例与老配置一
    # 视同仁）——「缺省 10 分钟」的兜底语义由上面的 timer_minutes=10 承
    # 担，数值与旧口径逐字一致。
    # [为什么不能缺省 10.0/None] 值+单位是唯一事实源，normalize 对「给了
    # timerValue 的实例」按它**派生** timer_minutes：缺省 10.0 会把手拼
    # 实例（default_cycle_instance 后只改 timer_minutes——夹具/外部装配
    # 的常见写法）的分钟数悄悄改写成 10（实锅：test_auto_top_repeat/
    # nested_group 的 timer_minutes=1 就这么被吞的）；缺省 None 则会让
    # 整实例回显式 SET（夹具把 default_cycle_instance 原样发回）踩 durval
    # 严格校验拒收 None。缺键 + normalize 侧 entry.get(file_key) 兜底
    # （本文件）是唯一不踩这两坑的形状。
    "timer_unit": AUTO_TIME_UNIT_M,
    "stir_rpm": AUTO_STIR_RPM_DEF,
    "stir_reverse": False,
    "stir_accel_rpm_s": AUTO_STIR_ACCEL_RPM_S_DEF,
    # [搅拌电机扩展 + 强制运行时间 2026-12-17] 全部缺省关（0 值）⇒
    # 老配置零迁移、行为与既有逐字一致。
    "stir_delay_enabled": False,
    "stir_delay_value": 0.0,
    "stir_delay_unit": AUTO_TIME_UNIT_DEF,
    "stir_run_enabled": False,
    "stir_run_value": 0.0,
    "stir_run_unit": AUTO_TIME_UNIT_DEF,
    "force_run_enabled": False,
    "force_run_value": 0.0,
    "force_run_unit": AUTO_TIME_UNIT_DEF,
    "reset_valves_on_stop": AUTO_MODE_RESET_VALVES_ON_STOP_DEF,
    "reset_valves_on_estop": AUTO_MODE_RESET_VALVES_ON_ESTOP_DEF,
    "stir_switch_policy": AUTO_SWITCH_POLICY_DEF,
    "inlet_switch_policy": AUTO_SWITCH_POLICY_DEF,
    # [2026-12-13] 加药计量泵 / 加药调节阀：缺省同「先停再启」。
    "dosing_pump_switch_policy": AUTO_SWITCH_POLICY_DEF,
    "dosing_valve_switch_policy": AUTO_SWITCH_POLICY_DEF,
    "dosing_stir_switch_policy": AUTO_SWITCH_POLICY_DEF,
    # [产量/清洗量累计归属 2026-12-01] 空串 = 按模式 id 推导缺省
    # （produce→produce，backwash/rinse→clean，其余→none）⇒ 老配置零迁移。
    "stat_mode": "",
    # [逐实例调节阀 2026-12-05] 空表 = 沿用模式级 valveControl。
    "valve_control": {},
}


def default_cycle_instance(mode):
    """一个**模式实例**的缺省值（internal snake_case 全键；深拷贝语义）。"""
    entry = dict(CYCLE_INST_DEFAULTS)
    entry["mode"] = str(mode or "")
    entry["devices"] = []
    # 嵌套 dict 必须逐实例新建（浅拷贝会让所有实例共用同一份覆盖表）。
    entry["valve_control"] = {}
    return entry


def cycle_inst_duration_ms(cfg, base):
    """实例的 (启用, 值, 单位) 三键 ⇒ **内部毫秒**（未启用/0/非法 ⇒ 0）。

    :param cfg: 实例对象（internal snake_case）——运行期控制器与 app 校验
        共用这一个换算口（单一事实源：值+单位是源，ms 现算不落盘）。
    :param base: 键基名（"stir_delay" / "stir_run" / "force_run"）。

    [为什么现算不存 ms] 协议面存 (值, 单位) 两键是为了 GET/SET 往返能
    **原样回显用户录入的值与单位**（存 ms 再反算会有浮点噪声）；ms 只是
    比较用派生量，落盘两份必然漂移。
    """
    if not isinstance(cfg, dict):
        return 0
    if not bool(cfg.get("%s_enabled" % base, False)):
        return 0
    try:
        value = float(cfg.get("%s_value" % base, 0.0) or 0.0)
    except (TypeError, ValueError):
        return 0
    if value <= 0.0:
        return 0
    unit = str(cfg.get("%s_unit" % base) or AUTO_TIME_UNIT_DEF).strip().lower()
    factor = AUTO_TIME_UNIT_FACTOR_MS.get(unit)
    if factor is None:
        return 0
    return int(round(value * factor))


def cycle_timer_minutes_from(value, unit):
    """(值, 单位) ⇒ 老键 `timerMinutes` 的**兼容分钟数**（四舍五入、钳位）。

    [为什么四舍五入不是截断] 老键是整数分钟（界面/老客户端按分钟显示）；
    "90 秒"= 1.5 分钟按四舍五入记 2 —— 这是**有损兼容投影**（GET 输出给
    老客户端用），运行期时长一律走 `cycle_inst_timer_ms` 的毫秒口径，不受
    这个取整影响。半分钟以上进一（int(x+0.5)，**不用** round——它是银行
    家舍入，2.5 会舍成 2，与「四舍五入」的现场口径不符）。
    """
    try:
        value = float(value or 0.0)
    except (TypeError, ValueError):
        return None                 # 垃圾值 ⇒ 调用方回落存量 timer_minutes
    factor = AUTO_TIME_UNIT_FACTOR_MS.get(str(unit or "").strip().lower())
    if factor is None or value <= 0.0:
        return None
    minutes = int(value * factor / 60000.0 + 0.5)
    return max(AUTO_CYCLE_MINUTES_MIN, min(AUTO_CYCLE_MINUTES_MAX, minutes))


def cycle_inst_timer_ms(inst):
    """实例**定时切换的总时长上限**（毫秒）。

    [两条路都保留（2026-12-18 兼容迁移）] ① 优先 (值,单位) 三键现算
    （`cycle_inst_duration_ms(cfg, "timer")`——注意它含 `timer_enabled`
    闸：未启用/值≤0/单位非法都返回 0）；② 三键无效（老配置未迁移/值 0）
    ⇒ 回落旧口径 `timer_minutes × 60000`（越界钳位）——老 cfg 零迁移
    继续跑。**不判 timer_enabled**（调用方自行门控：`_cycle_stage_limit_ms`
    没启用返回 0）。
    """
    if not isinstance(inst, dict):
        return 0
    ms = cycle_inst_duration_ms(inst, "timer")
    if ms > 0:
        return ms
    try:
        minutes = int(inst.get("timer_minutes",
                               AUTO_CYCLE_STAGE_MINUTES_FALLBACK))
    except (TypeError, ValueError):
        minutes = AUTO_CYCLE_STAGE_MINUTES_FALLBACK
    minutes = max(AUTO_CYCLE_MINUTES_MIN, min(AUTO_CYCLE_MINUTES_MAX,
                                              minutes))
    return minutes * 60000


def cycle_inst_timer_sync(entry, value_given):
    """定时切换 (值,单位) 新键 ↔ 老键 timer_minutes 的**成对同步**（就地改）。

    [单一事实源 = 值+单位] SET/normalize 两条出口都调它，保证落盘的实例
    永远两键成对、不打架：
      · 本次输入给了 timerValue/timerUnit ⇒ 以新键为准，老键**派生**
        （四舍五入分钟，钳位）——「同包给了 timerMinutes 也以 timerValue
        为准」；
      · 只给了老键（或都没给=缺省）⇒ 老键回写进新键（单位 m）——老
        配置/老客户端的修改经新键对运行期生效（运行期优先读新键）。

    :param value_given: 原始输入对象里**是否出现** timerValue/timer_value
        键（调用方判，这里只管同步方向）。
    """
    if not isinstance(entry, dict):
        return entry
    if value_given:
        minutes = cycle_timer_minutes_from(entry.get("timer_value"),
                                           entry.get("timer_unit"))
        if minutes is not None:
            entry["timer_minutes"] = minutes
            return entry
    # 老键为准（timerValue 缺失/无效）：timer_minutes 已被 minutes 分支
    # 钳过位 ⇒ float 回写、单位固定 m（与「老键=分钟」的语义一致）。
    try:
        minutes = int(entry.get("timer_minutes",
                                AUTO_CYCLE_STAGE_MINUTES_FALLBACK))
    except (TypeError, ValueError):
        minutes = AUTO_CYCLE_STAGE_MINUTES_FALLBACK
    entry["timer_minutes"] = max(AUTO_CYCLE_MINUTES_MIN,
                                 min(AUTO_CYCLE_MINUTES_MAX, minutes))
    entry["timer_value"] = float(entry["timer_minutes"])
    entry["timer_unit"] = AUTO_TIME_UNIT_M
    return entry


def cycle_inst_timer_minutes_view(inst):
    """实例 timerMinutes 的**兼容投影**（GET 输出给老客户端显示用）。

    三键有效（启用+值>0+单位合法）⇒ 按值+单位换算分钟（四舍五入钳位）；
    否则原样回存量 timer_minutes（钳位）——与运行期 `cycle_inst_timer_ms`
    的回落口径一致，老客户端看到的分钟数就是实际生效的时长（亚分钟值
    四舍五入到整分）。
    """
    if not isinstance(inst, dict):
        return AUTO_CYCLE_STAGE_MINUTES_FALLBACK
    if cycle_inst_duration_ms(inst, "timer") > 0:
        minutes = cycle_timer_minutes_from(inst.get("timer_value"),
                                           inst.get("timer_unit"))
        if minutes is not None:
            return minutes
    try:
        minutes = int(inst.get("timer_minutes",
                               AUTO_CYCLE_STAGE_MINUTES_FALLBACK))
    except (TypeError, ValueError):
        minutes = AUTO_CYCLE_STAGE_MINUTES_FALLBACK
    return max(AUTO_CYCLE_MINUTES_MIN, min(AUTO_CYCLE_MINUTES_MAX, minutes))


def cycle_duration_display_text(ms):
    """毫秒 ⇒ 中文时长文案（错误信息/日志用）：≥1 分钟显示分钟，否则秒。"""
    ms = max(0, int(ms or 0))
    if ms >= 60000:
        minutes = ms / 60000.0
        return ("%.1f 分钟" % minutes).rstrip("0").rstrip(".")
    return ("%.1f 秒" % (ms / 1000.0)).rstrip("0").rstrip(".")


#: 四组 (启用,值,单位) 的**键基名**（clamp_cycle_duration_pairs 逐组钳；
#: timer 是 2026-12-18 定时切换加入的第四组）。
AUTO_DURATION_BASES = ("stir_delay", "stir_run", "force_run", "timer")


def clamp_cycle_duration_pairs(entry):
    """按**实际单位**把三组时长的值钳回毫秒上限（24h；就地改，返回 entry）。

    [为什么要"成对后钳"] 值与单位是**两个独立键**（FIELDS 表逐键处理）⇒
    单键各自钳位时单位键可能还没解析（缺省 s）⇒ "9999 分钟"会被按秒上限
    钳成 86400（单位随后落 m ⇒ 86400 分钟 ≫ 24h，上限形同虚设）。统一在
    **两键都齐后**按 `cycle_inst_duration_ms` 的换算重钳：SET 严格校验与
    配置文件宽松取两条出口都调它（单一机制，别各写一遍）。
    """
    if not isinstance(entry, dict):
        return entry
    for base in AUTO_DURATION_BASES:
        value_key = "%s_value" % base
        unit_key = "%s_unit" % base
        try:
            value = float(entry.get(value_key, 0.0) or 0.0)
        except (TypeError, ValueError):
            continue
        unit = str(entry.get(unit_key) or AUTO_TIME_UNIT_DEF).strip().lower()
        factor = AUTO_TIME_UNIT_FACTOR_MS.get(unit)
        if factor is None or value <= 0.0:
            continue
        value_max = AUTO_CYCLE_DURATION_MS_MAX / float(factor)
        if value > value_max:
            entry[value_key] = value_max
    return entry


def stat_mode_default_for(mode_id):
    """模式 id ⇒ **缺省**统计归属（产水量/清洗量累计，2026-12-01）。

    · produce（产水）          ⇒ "produce"（记产水量）；
    · backwash / rinse（反洗/顺洗）⇒ "clean"（记清洗量）；
    · 其余（放水/组合根/未知）  ⇒ "none"（不归属）。
    """
    mid = str(mode_id or "").strip()
    if mid == "produce":
        return AUTO_STAT_MODE_PRODUCE
    if mid in ("backwash", "rinse"):
        return AUTO_STAT_MODE_CLEAN
    return AUTO_STAT_MODE_NONE


def resolve_stat_mode(inst_or_cfg, mode_id=""):
    """取实例/模式配置的**有效**统计归属（三值枚举之一）。

    :param inst_or_cfg: 实例对象（snake_case `stat_mode`）或模式配置
        （协议面 camelCase `statMode`）；非 dict/缺键按没配。
    :param mode_id: 该实例/模式的 id（配置为空时按它推导缺省）。

    [空串 = 自动推导] `stat_mode=""`（缺省）不是"不归属"，而是"按模式 id
    取缺省"——老配置里没有该键时也能得到正确归属（产水→产水量、反洗/
    顺洗→清洗量）。
    """
    doc = inst_or_cfg if isinstance(inst_or_cfg, dict) else {}
    if "stat_mode" in doc:
        val = doc.get("stat_mode")
    else:
        val = doc.get(CYCLE_INST_STAT_MODE, "")
    text = str(val or "").strip().lower()
    if text in AUTO_STAT_MODE_KEYS:
        return text
    return stat_mode_default_for(mode_id)


#: 容量上限允许范围（MB）：0 = 不限；上限防手滑填成 TB 级。
STORAGE_MAX_MB_MIN = 0
STORAGE_MAX_MB_MAX = 1024 * 1024

#: 落盘**入库周期缺省**（毫秒；1 分钟）。
#: 2026-11-11 用户定案：历史/报警入库默认 1 分钟一档（原先 5s）。历史是
#: 慢变量（趋势/事后排查用），1 分钟足够看趋势，库体积压到 1/12 —— 现场
#: 机器磁盘小，不封顶会一路写到把盘撑满。
#: [两端同口径] C 侧同名常量 HSF_STORAGE_SAMPLE_MS_DEF（common/XhsfLinkProto.h），
#: 值必须一致（注释互相点名）。
STORAGE_SAMPLE_MS_DEF = 60000

#: 落盘**容量上限缺省**（MB；50）。0 仍表示"不限"，但缺省不再是 0。
#: [两端同口径] C 侧同名常量 HSF_STORAGE_MAX_MB_DEF（common/XhsfLinkProto.h）。
STORAGE_MAX_MB_DEF = 50


# ---------------------------------------------------------------------------
# 自动循环：配置解析的**宽松取**助手（2026-11-18）
# ---------------------------------------------------------------------------
#
#: [为什么放在 proto] 三处都要用同一份口径：配置文件解析（config.py）、
#: 控制器运行期快照（autocontrol.py）、协议 SET 的回显（app.py）⇒
#: 放一处，别各写一遍（各写一遍就会出现"配置里能写、跑起来又不认"的
#: 隐性 bug 面）。

def normalize_cycle_modes(raw, default=None):
    """把「参与循环的模式列表」规整成**有序**的合法模式 id 列表。

    :param raw: 原始值（配置文件里可能是任何类型）。
    :param default: raw **不是列表**时回退的缺省（None ⇒ AUTO_CYCLE_MODES_DEF）。

    [宽松取 · 手改配置不能把服务搞挂] 非列表 ⇒ 回缺省；非法元素丢弃；
    重复元素**去重但保序**（顺序就是循环顺序，不能用 set）。

    [空列表**保留为空**] 输入是"一个列表"但规整后一个合法模式都不剩
    ⇒ 返回空列表（= **未配置参与循环的模式**），**不**回缺省 ——
    启动闸要能明确报「未配置参与循环的模式」；若在这里悄悄回缺省，配置
    写坏了用户会以为配好了，实际跑的是另一套工艺。
    """
    if not isinstance(raw, (list, tuple)):
        return list(AUTO_CYCLE_MODES_DEF if default is None else default)
    out = []
    for item in raw:
        mid = str(item or "").strip()
        if mid in AUTO_CYCLE_MODE_POOL and mid not in out:
            out.append(mid)
    return out


def normalize_cycle_stage_minutes(raw, default=None):
    """把「各阶段时长」规整成 {模式 id: 分钟}。

    :param raw: 原始值（应是一个字典）。
    :param default: 规整后为空时回退的缺省（None ⇒ 不回退＝空字典）。

    [宽松取] 非法模式 id 丢弃；非法分钟数丢弃；分钟数夹在
    [AUTO_CYCLE_MINUTES_MIN, AUTO_CYCLE_MINUTES_MAX]。
    """
    out = {}
    if isinstance(raw, dict):
        for key, val in raw.items():
            mid = str(key or "").strip()
            if mid not in AUTO_CYCLE_MODE_POOL:
                continue
            if isinstance(val, bool):
                continue
            try:
                num = int(val)
            except (TypeError, ValueError):
                continue
            out[mid] = max(AUTO_CYCLE_MINUTES_MIN,
                           min(AUTO_CYCLE_MINUTES_MAX, num))
    if not out:
        return dict(AUTO_CYCLE_STAGE_MINUTES_DEF if default is None
                    else default)
    return out


# ---------------------------------------------------------------------------
# 自动循环：各阶段**切换条件**（stageCfg）的规整与合成
# ---------------------------------------------------------------------------
#
#: [为什么"每阶段各自一份"] 旧的写死口径是"产水按压差（+可选兜底定时）、
#: 反洗/顺洗按固定分钟数" ⇒ 现场想调"反洗也按压差切"必须改代码。现在
#: **每个参与阶段**各自配：压差触发（阈值 + 方向）与定时触发（分钟），
#: 两者**先到先切**。

def _cycle_stage_bool(val, default):
    """宽松取布尔：bool / "true"/"1"/1 ⇒ True；其余回缺省。"""
    if isinstance(val, bool):
        return val
    if isinstance(val, (int, float)) and not isinstance(val, bool):
        return bool(val)
    if isinstance(val, str):
        low = val.strip().lower()
        if low in ("true", "1", "yes", "on"):
            return True
        if low in ("false", "0", "no", "off"):
            return False
    return default


def normalize_cycle_stage_cfg(raw, default=None):
    """把「各阶段切换条件」规整成 {模式 id: {字段: 值}}。

    :param raw: 原始值（配置文件里可能是任何类型；协议面 camelCase、
        配置面 snake_case **两种拼写都认**）。
    :param default: raw 不是字典时回退的缺省（None ⇒ 空字典＝不覆盖）。

    [宽松取 · 手改配置不能把服务搞挂] 非字典 ⇒ 回缺省；未知模式 id 丢弃；
    非法字段值丢弃（该项回缺省）；分钟数夹在允许范围、阈值夹在允许范围。

    [只返回"显式给了"的字段] 一个条目里没写的字段**不出现在结果里**
    ⇒ 由调用方（合成函数）与缺省合并（"缺阶段配置 ⇒ 用合成缺省"）。
    """
    out = {}
    if not isinstance(raw, dict):
        return dict(default or {})
    for key, val in raw.items():
        mid = str(key or "").strip()
        if mid not in AUTO_CYCLE_MODE_POOL:
            continue
        if not isinstance(val, dict):
            continue
        entry = {}
        for proto_key, file_key, kind in AUTO_CYCLE_STAGE_FIELDS:
            if proto_key in val:
                src = val.get(proto_key)
            elif file_key in val:
                src = val.get(file_key)
            else:
                continue
            if kind == "bool":
                if isinstance(src, bool):
                    entry[file_key] = src
                elif isinstance(src, (int, float)):
                    entry[file_key] = bool(src)
                elif isinstance(src, str) and src.strip().lower() in (
                        "true", "false", "1", "0", "yes", "no", "on", "off"):
                    # [宽松取] 只认得懂的布尔字面量（其余丢弃 ⇒ 该项回缺省）
                    entry[file_key] = _cycle_stage_bool(src, False)
            elif kind == "float":
                if isinstance(src, bool):
                    continue
                try:
                    num = float(src)
                except (TypeError, ValueError):
                    continue
                entry[file_key] = max(0.0, min(AUTO_CYCLE_PRESS_THRESHOLD_MAX,
                                               num))
            elif kind == "int":
                if isinstance(src, bool):
                    continue
                try:
                    num = int(src)
                except (TypeError, ValueError):
                    continue
                entry[file_key] = max(AUTO_CYCLE_MINUTES_MIN,
                                      min(AUTO_CYCLE_MINUTES_MAX, num))
            elif kind == "str":
                text = str(src or "").strip().lower()
                if text in AUTO_PRESS_COMPARE_KEYS:
                    entry[file_key] = text
        if entry:
            out[mid] = entry
    return out


def default_cycle_stage_cfg(modes=None):
    """各阶段切换条件的**缺省**（按参与列表的角色合成）。

    [角色口径 · 与旧写死链逐字一致]
      · **主运行阶段**（列表第一个）：压差触发**开**（阈值/方向取旧键缺省），
        定时触发**关**（兜底默认不开）；
      · **其余阶段**（反洗/顺洗/放水…）：压差触发**关**，定时触发**开**
        （缺省 10 分钟）。
    """
    modes = list(modes or AUTO_CYCLE_MODES_DEF)
    first = modes[0] if modes else AUTO_CYCLE_MODES_DEF[0]
    out = {}
    for mid in AUTO_CYCLE_MODE_POOL:
        out[mid] = dict(AUTO_CYCLE_STAGE_MAIN_DEF if mid == first
                         else AUTO_CYCLE_STAGE_TIMED_DEF)
    return out


def build_cycle_stage_cfg(modes=None, legacy=None, explicit=None):
    """算各阶段的**最终切换条件**（旧键合成 + 显式 stageCfg 覆盖）。

    :param modes: 参与循环的模式列表（有序；第一个＝主运行阶段）。
    :param legacy: 旧键值（press_threshold / press_compare / timer_fallback
        / timer_minutes / backwash_minutes / rinse_minutes）。
    :param explicit: 显式 stageCfg（{模式 id: {字段: 值}}；camelCase 与
        snake_case 都认）。

    [合成规则 · 向后兼容]
      · 旧 `pressThreshold/pressCompare/timerFallback/timerMinutes`
        ⇒ 应用到**列表首元素**（＝旧口径的"产水阶段"）；
      · 旧 `backwashMinutes/rinseMinutes` ⇒ 应用到对应模式的 timerMinutes；
      · 显式 `stageCfg` ⇒ **以它为准**（逐字段覆盖；表里没写的阶段用上面
        合成出来的缺省）。

    [返回] {模式 id: {press_enabled, press_threshold, press_compare,
    timer_enabled, timer_minutes}}；**覆盖模式池里的每个模式**（不只参与
    的）⇒ 某个模式退出循环后再加回来，它的设置不丢。
    """
    legacy = dict(legacy or {})
    modes = list(modes or AUTO_CYCLE_MODES_DEF)
    first = modes[0] if modes else AUTO_CYCLE_MODES_DEF[0]
    out = default_cycle_stage_cfg(modes)
    # ---- 旧键 ⇒ 对应模式的定时分钟数 ----
    # [先做这一步] 下面"首元素规则"要覆盖它（首元素规则优先 ⇒ 首元素就是
    # 反洗时，它的定时分钟数取 timer_minutes 而不是 backwashMinutes）。
    for mid, legacy_key, def_min in (
            ("backwash", "backwash_minutes", AUTO_CYCLE_BACKWASH_MINUTES_DEF),
            ("rinse", "rinse_minutes", AUTO_CYCLE_RINSE_MINUTES_DEF)):
        out[mid]["timer_minutes"] = max(
            AUTO_CYCLE_MINUTES_MIN, min(AUTO_CYCLE_MINUTES_MAX,
                                         int(legacy.get(legacy_key,
                                                        def_min))))
    # ---- 旧键 ⇒ 列表首元素（压差 + 兜底定时）----
    out[first]["press_enabled"] = True
    out[first]["press_threshold"] = max(
        0.0, min(AUTO_CYCLE_PRESS_THRESHOLD_MAX,
                 float(legacy.get("press_threshold",
                                  AUTO_CYCLE_PRESS_THRESHOLD_DEF))))
    out[first]["press_compare"] = str(
        legacy.get("press_compare", AUTO_CYCLE_PRESS_COMPARE_DEF))
    out[first]["timer_enabled"] = bool(
        legacy.get("timer_fallback", AUTO_CYCLE_STAGE_TIMER_ENABLED_DEF))
    out[first]["timer_minutes"] = max(
        AUTO_CYCLE_MINUTES_MIN, min(AUTO_CYCLE_MINUTES_MAX,
                                     int(legacy.get(
                                         "timer_minutes",
                                         AUTO_CYCLE_TIMER_MINUTES_DEF))))
    # ---- 显式 stageCfg 覆盖（逐字段）----
    for mid, entry in (explicit or {}).items():
        if mid not in out or not isinstance(entry, dict):
            continue
        for _pk, file_key, _kind in AUTO_CYCLE_STAGE_FIELDS:
            if file_key in entry:
                out[mid][file_key] = entry[file_key]
    return out


def cycle_stage_cfg_to_protocol(stage_cfg):
    """内部（snake_case）stageCfg → 协议面（camelCase）stageCfg。"""
    out = {}
    for mid, entry in (stage_cfg or {}).items():
        if not isinstance(entry, dict):
            continue
        item = {}
        for proto_key, file_key, _kind in AUTO_CYCLE_STAGE_FIELDS:
            if file_key in entry:
                item[proto_key] = entry[file_key]
        if item:
            out[str(mid)] = item
    return out


def cycle_stage_cfg_to_file(stage_cfg):
    """协议面（camelCase）stageCfg → 内部（snake_case）stageCfg。

    [为什么要单独一个函数] 协议 SET 收到的条目是 camelCase，落盘要
    snake_case ⇒ 换算只在这里做一次（别在两处各写一遍）。
    """
    return normalize_cycle_stage_cfg(stage_cfg, default={})


def cycle_stage_minutes_view(stage_cfg, modes=None):
    """stageCfg ⇒ **兼容视图** {模式 id: 分钟}（旧客户端界面的"每阶段分钟"）。

    [为什么留这个视图] 已经上线的客户端界面只认"每阶段多少分钟"这一个
    概念（stageMinutes）⇒ 服务端 GET 继续给它这个派生视图（由 stageCfg
    的 timerMinutes 算出）⇒ 客户端零改动也能显示对的时长。
    真值只有 stageCfg 一份（这个函数**不产生**新的状态）。
    """
    out = {}
    for mid in (modes if modes is not None else AUTO_CYCLE_MODE_POOL):
        entry = (stage_cfg or {}).get(mid)
        if isinstance(entry, dict) and "timer_minutes" in entry:
            try:
                out[str(mid)] = int(entry["timer_minutes"])
            except (TypeError, ValueError):
                continue
    return out


# ---------------------------------------------------------------------------
# 自动循环**实例**：规整 / 旧键合成 / 兼容视图（2026-11-26 实例化）
# ---------------------------------------------------------------------------
#
#: [为什么放在 proto] 与 stage_cfg 同款：配置文件解析（config.py）、协议
#: SET/GET（app.py）、控制器运行期快照（autocontrol.py）三处共用同一份
#: 口径，别各写一遍。

def _cycle_inst_field(src, kind, cur, kw_depth=0):
    """实例单字段的**宽松取**（配置文件面手改容错；返回 (值, 是否认识)）。

    [与 SET 侧的分工] SET（app.py）是**严格校验**（非法明确拒）；这里是
    **宽松取**（手改配置不能把服务搞挂——非法值回当前缺省，该项当没写）。
    """
    if kind == "children":
        # 组内子实例：非列表当没写；递归规整（深度 +1，超上限丢弃）。
        # 宽松取不报错（手改配置不能把服务搞挂）；严格拒在 SET 侧。
        if not isinstance(src, (list, tuple)):
            return cur, False
        depth = int(kw_depth or 0)
        if depth + 1 > CYCLE_GROUP_DEPTH_MAX:
            return (), True
        return tuple(normalize_cycle_instances(
            src, depth=depth + 1)), True
    if kind == "repeat":
        if isinstance(src, bool):
            return cur, False
        try:
            num = int(src)
        except (TypeError, ValueError):
            return cur, False
        return max(CYCLE_INST_REPEAT_MIN,
                   min(CYCLE_INST_REPEAT_MAX, num)), True
    if kind == "title":
        # 名称：非字符串拒（当没写）；strip 后限长（宽松取不报错）。
        if not isinstance(src, str):
            return cur, False
        return src.strip()[:CYCLE_INST_TITLE_MAX], True
    if kind == "bool":
        if isinstance(src, bool):
            return bool(src), True
        if isinstance(src, (int, float)):
            return bool(src), True
        if isinstance(src, str):
            low = src.strip().lower()
            if low in ("true", "1", "yes", "on"):
                return True, True
            if low in ("false", "0", "no", "off"):
                return False, True
        return cur, False
    if kind in ("float",):
        if isinstance(src, bool):
            return cur, False
        try:
            num = float(src)
        except (TypeError, ValueError):
            return cur, False
        return max(0.0, min(AUTO_CYCLE_PRESS_THRESHOLD_MAX, num)), True
    if kind == "minutes":
        if isinstance(src, bool):
            return cur, False
        try:
            num = int(src)
        except (TypeError, ValueError):
            return cur, False
        return max(AUTO_CYCLE_MINUTES_MIN,
                   min(AUTO_CYCLE_MINUTES_MAX, num)), True
    if kind == "holdms":
        # [持续时间去抖 2026-12-01] 宽松取同 minutes 风格：非数字回当前
        # 缺省（该项当没写）；数值钳位 [0, AUTO_CYCLE_HOLD_MS_MAX]
        # （严格拒在 SET 入口，见 app.py 的 holdms 分支）。
        if isinstance(src, bool):
            return cur, False
        try:
            num = int(src)
        except (TypeError, ValueError):
            return cur, False
        return max(0, min(AUTO_CYCLE_HOLD_MS_MAX, num)), True
    if kind == "durval":
        # [搅拌电机扩展 2026-12-17] 延迟/时长/强制的**数值**（float，秒或
        # 分钟；宽松取不报错，非法回当前缺省）。上限按毫秒算（24h）⇒
        # 秒/分钟两单位的可录上限分别是 86400.0 / 1440.0。
        if isinstance(src, bool):
            return cur, False
        try:
            num = float(src)
        except (TypeError, ValueError):
            return cur, False
        value_max = AUTO_CYCLE_DURATION_MS_MAX / 1000.0
        return max(0.0, min(value_max, num)), True
    if kind == "durunit":
        # 单位枚举（s/m）：非法回当前缺省（宽松取不报错）。
        text = str(src or "").strip().lower()
        return (text, True) if text in AUTO_TIME_UNIT_IDS else (cur, False)
    if kind in ("rpm", "accel"):
        if isinstance(src, bool):
            return cur, False
        try:
            num = int(src)
        except (TypeError, ValueError):
            return cur, False
        return max(0, min(1440, num)), True
    if kind == "compare":
        text = str(src or "").strip().lower()
        return (text, True) if text in AUTO_PRESS_COMPARE_KEYS \
            else (cur, False)
    if kind == "policy":
        text = str(src or "").strip()
        return (text, True) if text in AUTO_SWITCH_POLICY_IDS \
            else (cur, False)
    if kind == "statmode":
        # [产量/清洗量累计归属 2026-12-01] 宽松取：只收三值枚举；非法值回
        # 空串（= 按模式 id 自动推导缺省），该项当没写但不报错。
        text = str(src or "").strip().lower()
        return (text, True) if text in AUTO_STAT_MODE_KEYS else ("", True)
    if kind == "valvecontrol":
        # [逐实例调节阀 2026-12-05] 宽松取：非对象当没写；只保留显式阀，
        # 数值钳位/坏类型当没写（严格拒在 SET 入口，见 app.py）。
        if not isinstance(src, dict):
            return cur, False
        return normalize_valve_control_override(src), True
    if kind == "devices":
        if not isinstance(src, (list, tuple)):
            return cur, False
        # [前向兼容] 未知设备 id 丢弃（与 modes.devices 同口径）。
        return [d for d in src
                if isinstance(d, str) and d in AUTO_DEVICE_IDS], True
    return cur, False


def normalize_cycle_instances(raw, default=None, depth=0):
    """把「实例列表」规整成**有序**的内部（snake_case）实例列表。

    :param raw: 原始值（协议面 camelCase 与配置面 snake_case 都认）。
    :param default: raw 不是列表时回退的缺省（None ⇒ 空列表）。

    [宽松取 · 手改配置不能把服务搞挂] 非列表 ⇒ 回缺省；元素非对象丢弃；
    **未知 mode 丢弃**（前向兼容——严格校验在 SET 入口，见 app.py）；
    **保留重复**（同 mode 可多次出现是本口径的核心）；数值钳位；布尔宽取。
    """
    if not isinstance(raw, (list, tuple)):
        return list(default or [])
    out = []
    for item in raw:
        if not isinstance(item, dict):
            continue
        mode_raw = item.get(CYCLE_INST_MODE, item.get("mode"))
        mid = str(mode_raw or "").strip()
        # [嵌套组合 2026-11-27 实锅] 组也是合法 mode（容器）——原过滤
        # 只认 AUTO_CYCLE_MODE_POOL ⇒ 组内子组在规整时被整项丢弃
        # （网页端实测：提交 produce+子组，回显只剩 produce）。
        if (mid not in AUTO_CYCLE_MODE_POOL
                and mid != CYCLE_INST_GROUP):
            continue
        # 超深组的 children 已在字段层被截成空 ⇒ 这里连空组一起丢
        # （顶层空组由 SET 校验明确拒，加载手改配置时静默丢）。
        if mid == CYCLE_INST_GROUP and depth >= CYCLE_GROUP_DEPTH_MAX:
            continue
        entry = default_cycle_instance(mid)
        for proto_key, file_key, kind in AUTO_CYCLE_INSTANCE_FIELDS:
            if kind == "mode":
                continue
            if proto_key in item:
                src = item[proto_key]
            elif file_key in item:
                src = item[file_key]
            else:
                continue
            # [entry.get 而非 entry[] 2026-12-18] timer_value 刻意不在
            # 缺省表（见 CYCLE_INST_DEFAULTS 注）⇒「已带 timer_value 的
            # 实例再过一遍规整」时 cur 取不到，缺键回落 None（宽松取的
            # 类型拒会回 cur=None，随后 sync 从 timer_minutes 回填）。
            val, _known = _cycle_inst_field(src, kind, entry.get(file_key),
                                        kw_depth=depth)
            entry[file_key] = val
        # [时长成对后钳 2026-12-17] 值/单位两键都齐后按实际单位钳上限
        # （单键各自钳会因"单位键还没解析"钳错，见 clamp 内注释）。
        clamp_cycle_duration_pairs(entry)
        # [定时切换 2026-12-18] (值,单位) 与老键 timer_minutes 成对同步：
        # 包里给了 timerValue ⇒ 老键派生；否则老键回填新键（单位 m，老
        # 配置零迁移）。运行期 `_cycle_stage_limit_ms` 优先读新键 ⇒ 不同
        # 步会让老客户端的 timerMinutes 修改静默失效。
        cycle_inst_timer_sync(
            entry,
            CYCLE_INST_TIMER_VALUE in item or "timer_value" in item)
        out.append(entry)
    return out


def synthesize_cycle_instances(cycle_raw, modes_cfg=None):
    """旧键（cycle_modes/stageCfg/六扁平键/stageMinutes）⇒ **合成实例列表**。

    [与 config.load / autocontrol._cycle_config 共用一段] 两处都按这个
    顺序合成（单一事实源，别各写一遍）：
      ① 参与列表 = normalize_cycle_modes（宽松取）；
      ② 各阶段最终切换条件 = build_cycle_stage_cfg（旧键按角色合成 +
         显式 stageCfg/stageMinutes 覆盖）；
      ③ 每个参与模式生成一个实例：触发条件来自 ②，设备/转速/方向/加速度/
         两复位开关来自 **auto.modes（modes_cfg）**；两换相策略取缺省
        （策略键已从 auto.modes 删除——实例化后策略逐实例配置）。

    [老配置零改动] 合成结果与旧链行为逐字一致（产水=压差切、反洗/顺洗
    =各 10 分钟切、设备/转速=各模式在 auto.modes 里的配置）。
    """
    cycle_raw = dict(cycle_raw or {})
    modes = normalize_cycle_modes(cycle_raw.get("cycle_modes"),
                                  default=AUTO_CYCLE_MODES_DEF)
    legacy = {
        "press_threshold": cycle_raw.get("press_threshold",
                                         AUTO_CYCLE_PRESS_THRESHOLD_DEF),
        "press_compare": cycle_raw.get("press_compare",
                                       AUTO_PRESS_COMPARE_GT),
        "timer_fallback": cycle_raw.get("timer_fallback", False),
        "timer_minutes": cycle_raw.get("timer_minutes",
                                       AUTO_CYCLE_TIMER_MINUTES_DEF),
        "backwash_minutes": cycle_raw.get("backwash_minutes",
                                          AUTO_CYCLE_BACKWASH_MINUTES_DEF),
        "rinse_minutes": cycle_raw.get("rinse_minutes",
                                       AUTO_CYCLE_RINSE_MINUTES_DEF),
    }
    explicit_stage = normalize_cycle_stage_cfg(
        cycle_raw.get("stage_cfg"), default={})
    # [兼容视图 stage_minutes] 只改分钟数、不动"启用定时"开关（同
    # config._load_auto_cycle 的既有折算）。
    legacy_minutes = normalize_cycle_stage_minutes(
        cycle_raw.get("stage_minutes"), default={})
    for mid, mins in legacy_minutes.items():
        entry = dict(explicit_stage.get(mid) or {})
        entry.setdefault("timer_minutes", int(mins))
        explicit_stage[mid] = entry
    stage = build_cycle_stage_cfg(modes, legacy=legacy, explicit=explicit_stage)
    modes_cfg = modes_cfg or {}
    out = []
    for mid in modes:
        inst = default_cycle_instance(mid)
        entry = stage.get(mid) or {}
        inst["press_enabled"] = bool(entry.get("press_enabled", False))
        inst["press_threshold"] = max(0.0, min(
            AUTO_CYCLE_PRESS_THRESHOLD_MAX,
            float(entry.get("press_threshold",
                            AUTO_CYCLE_PRESS_THRESHOLD_DEF))))
        inst["press_compare"] = str(entry.get("press_compare",
                                              AUTO_PRESS_COMPARE_GT))
        inst["timer_enabled"] = bool(entry.get("timer_enabled", False))
        inst["timer_minutes"] = max(AUTO_CYCLE_MINUTES_MIN, min(
            AUTO_CYCLE_MINUTES_MAX,
            int(entry.get("timer_minutes", AUTO_CYCLE_STAGE_MINUTES_FALLBACK))))
        # [定时切换 2026-12-18] 旧键合成的实例没有 (值,单位) 输入 ⇒ 老键
        # 回填新键（单位 m）——否则运行期优先读新键会把缺省 10 当真值，
        # stage_cfg 里配的 timer_minutes 被静默忽略。
        inst["timer_value"] = float(inst["timer_minutes"])
        inst["timer_unit"] = AUTO_TIME_UNIT_M
        m = modes_cfg.get(mid) or {}
        inst["devices"] = [d for d in (m.get("devices") or [])
                           if isinstance(d, str) and d in AUTO_DEVICE_IDS]
        try:
            inst["stir_rpm"] = max(0, min(
                AUTO_STIR_RPM_MAX,
                int(m.get("stir_rpm", AUTO_STIR_RPM_DEF))))
        except (TypeError, ValueError):
            inst["stir_rpm"] = AUTO_STIR_RPM_DEF
        inst["stir_reverse"] = bool(m.get("stir_reverse", False))
        try:
            inst["stir_accel_rpm_s"] = max(0, min(
                AUTO_STIR_ACCEL_RPM_S_MAX,
                int(m.get(AUTO_MODE_STIR_ACCEL_RPM_S,
                          AUTO_STIR_ACCEL_RPM_S_DEF))))
        except (TypeError, ValueError):
            inst["stir_accel_rpm_s"] = AUTO_STIR_ACCEL_RPM_S_DEF
        inst["reset_valves_on_stop"] = bool(
            m.get(AUTO_MODE_RESET_VALVES_ON_STOP,
                  AUTO_MODE_RESET_VALVES_ON_STOP_DEF))
        inst["reset_valves_on_estop"] = bool(
            m.get(AUTO_MODE_RESET_VALVES_ON_ESTOP,
                  AUTO_MODE_RESET_VALVES_ON_ESTOP_DEF))
        # [换相策略随迁移保留 2026-11-27 工作流] 旧 auto.modes 里配过的
        # carry/direct 要带进实例——原实现只复制设备/转速/复位，策略一律落
        # stopRestart ⇒ 升级后换相窗口内泵的处置静默改变。非法值回落缺省。
        _sp = str(m.get(AUTO_MODE_STIR_SWITCH) or AUTO_SWITCH_POLICY_DEF)
        inst["stir_switch_policy"] = (
            _sp if _sp in AUTO_SWITCH_POLICY_IDS else AUTO_SWITCH_POLICY_DEF)
        _ip = str(m.get(AUTO_MODE_INLET_SWITCH) or AUTO_SWITCH_POLICY_DEF)
        inst["inlet_switch_policy"] = (
            _ip if _ip in AUTO_SWITCH_POLICY_IDS else AUTO_SWITCH_POLICY_DEF)
        # [2026-12-13] 加药两件的换相策略随迁移保留（同上）。
        _dpp = str(m.get(AUTO_MODE_DOSING_PUMP_SWITCH)
                   or AUTO_SWITCH_POLICY_DEF)
        inst["dosing_pump_switch_policy"] = (
            _dpp if _dpp in AUTO_SWITCH_POLICY_IDS
            else AUTO_SWITCH_POLICY_DEF)
        _dvv = str(m.get(AUTO_MODE_DOSING_VALVE_SWITCH)
                   or AUTO_SWITCH_POLICY_DEF)
        inst["dosing_valve_switch_policy"] = (
            _dvv if _dvv in AUTO_SWITCH_POLICY_IDS
            else AUTO_SWITCH_POLICY_DEF)
        _dss = str(m.get(AUTO_MODE_DOSING_STIR_SWITCH)
                   or AUTO_SWITCH_POLICY_DEF)
        inst["dosing_stir_switch_policy"] = (
            _dss if _dss in AUTO_SWITCH_POLICY_IDS
            else AUTO_SWITCH_POLICY_DEF)
        out.append(inst)
    return out


def cycle_instances_compat_view(instances):
    """实例列表 ⇒ **旧键派生兼容视图**（老客户端/落盘旧键继续有效）。

    :return: dict，含 cycle_modes / stage_cfg / stage_minutes 与六个扁平键
        （press_threshold/press_compare/timer_fallback/timer_minutes/
        backwash_minutes/rinse_minutes）。

    [派生口径 · 有损]（注释写明，老客户端只读不回写）：
      · cycleModes = 实例 mode **去重保序**（同 mode 多实例只出现一次——
        列表形状无法表达重复，去重保序是唯一不撒谎的投影）；
      · stageCfg/stageMinutes 取**同 mode 首个实例**的触发字段；对**缺席
        模式**（池里没进实例的）回**合成缺省**（压差关 + 定时开 10 分钟，
        = AUTO_CYCLE_STAGE_TIMED_DEF——沿用 build_cycle_stage_cfg 覆盖池内
        每个模式的惯例）；
      · 六扁平键 = **首实例**的值；backwash/rinse 分钟 = 同 mode 首实例的
        timer_minutes（缺席 = 旧键缺省 10）。
    """
    insts = [i for i in (instances or [])
             if isinstance(i, dict)
             and str(i.get("mode") or "") in AUTO_CYCLE_MODE_POOL]
    # ---- cycleModes：去重保序 ----
    cycle_modes = []
    for inst in insts:
        mid = str(inst.get("mode") or "")
        if mid not in cycle_modes:
            cycle_modes.append(mid)
    # ---- stageCfg / stageMinutes：同 mode 首实例；缺席模式回合成缺省 ----
    stage_cfg = {}
    stage_minutes = {}
    for mid in AUTO_CYCLE_MODE_POOL:
        entry = {"press_enabled": AUTO_CYCLE_STAGE_TIMED_DEF["press_enabled"],
                 "press_threshold": AUTO_CYCLE_STAGE_TIMED_DEF[
                     "press_threshold"],
                 "press_compare": AUTO_CYCLE_STAGE_TIMED_DEF["press_compare"],
                 "timer_enabled": AUTO_CYCLE_STAGE_TIMED_DEF["timer_enabled"],
                 "timer_minutes": AUTO_CYCLE_STAGE_TIMED_DEF["timer_minutes"]}
        stage_cfg[mid] = entry
    for inst in insts:
        mid = str(inst.get("mode") or "")
        if mid not in stage_cfg:
            continue
        if stage_cfg[mid].get("_from_inst"):
            continue                     # 同 mode 多实例只保留首个
        stage_cfg[mid] = {
            "press_enabled": bool(inst.get("press_enabled", False)),
            "press_threshold": max(0.0, min(
                AUTO_CYCLE_PRESS_THRESHOLD_MAX,
                float(inst.get("press_threshold",
                               AUTO_CYCLE_PRESS_THRESHOLD_DEF)))),
            "press_compare": str(inst.get("press_compare",
                                          AUTO_PRESS_COMPARE_GT)),
            "timer_enabled": bool(inst.get("timer_enabled", False)),
            "timer_minutes": max(AUTO_CYCLE_MINUTES_MIN, min(
                AUTO_CYCLE_MINUTES_MAX,
                int(inst.get("timer_minutes",
                             AUTO_CYCLE_STAGE_MINUTES_FALLBACK)))),
            "_from_inst": True,
        }
    for entry in stage_cfg.values():
        entry.pop("_from_inst", None)
    for mid, entry in stage_cfg.items():
        stage_minutes[mid] = int(entry["timer_minutes"])
    # ---- 六扁平键：首实例的值 ----
    first = insts[0] if insts else None
    def _flat(key, def_val):
        try:
            return key(first) if first is not None else def_val
        except (TypeError, ValueError):
            return def_val
    view = {
        "cycle_modes": cycle_modes,
        "stage_cfg": stage_cfg,
        "stage_minutes": stage_minutes,
        "press_threshold": _flat(
            lambda i: max(0.0, min(AUTO_CYCLE_PRESS_THRESHOLD_MAX,
                                   float(i.get("press_threshold",
                                               AUTO_CYCLE_PRESS_THRESHOLD_DEF)))),
            AUTO_CYCLE_PRESS_THRESHOLD_DEF),
        "press_compare": _flat(
            lambda i: str(i.get("press_compare", AUTO_PRESS_COMPARE_GT)),
            AUTO_PRESS_COMPARE_GT),
        "timer_fallback": _flat(
            lambda i: bool(i.get("timer_enabled", False)), False),
        "timer_minutes": _flat(
            lambda i: max(AUTO_CYCLE_MINUTES_MIN, min(
                AUTO_CYCLE_MINUTES_MAX,
                int(i.get("timer_minutes", AUTO_CYCLE_TIMER_MINUTES_DEF)))),
            AUTO_CYCLE_TIMER_MINUTES_DEF),
        "backwash_minutes": AUTO_CYCLE_BACKWASH_MINUTES_DEF,
        "rinse_minutes": AUTO_CYCLE_RINSE_MINUTES_DEF,
    }
    # backwash/rinse 分钟 = 同 mode 首实例的 timer_minutes
    for mid, attr in (("backwash", "backwash_minutes"),
                      ("rinse", "rinse_minutes")):
        for inst in insts:
            if str(inst.get("mode") or "") == mid:
                try:
                    view[attr] = max(AUTO_CYCLE_MINUTES_MIN, min(
                        AUTO_CYCLE_MINUTES_MAX,
                        int(inst.get("timer_minutes",
                                     AUTO_CYCLE_STAGE_MINUTES_FALLBACK))))
                except (TypeError, ValueError):
                    pass
                break
    return view


def cycle_instances_to_protocol(instances):
    """内部（snake_case）实例列表 → 协议面（camelCase）实例列表。"""
    out = []
    for inst in instances or []:
        if not isinstance(inst, dict):
            continue
        item = {}
        for proto_key, file_key, _kind in AUTO_CYCLE_INSTANCE_FIELDS:
            if file_key not in inst:
                continue
            # [嵌套组合 2026-11-27 实锅] children 要**递归**转成
            # camelCase（原实现原样带出 snake_case ⇒ 网页端回显时
            # 子项的 press_enabled 等读不到，靠 snake 兜底才不丢）。
            if _kind == "children":
                item[proto_key] = cycle_instances_to_protocol(
                    inst[file_key])
            else:
                item[proto_key] = inst[file_key]
        # [2026-12-18 回显缺口] valve_control 是表外复合字段（不走
        # FIELDS 逐键表）⇒ 投影漏带 ⇒ 运行中热改（runtimeValveControl
        # 写实例 valve_control）后 GET 读不到，弹层/实例卡回显退回
        # 模式级兜底值。rid 键存储即 camel，原样透传（SET 侧
        # valve_control 独立分支按 camel rid 校验，两向一致）。
        if isinstance(inst.get("valve_control"), dict) \
                and inst["valve_control"]:
            item[CYCLE_INST_VALVE_CONTROL] = dict(inst["valve_control"])
        # [定时切换 2026-12-18] 老键 timerMinutes 是**兼容投影**：从
        # (值,单位) 换算成分钟四舍五入输出（亚分钟值取整），保老客户端
        # 兼容显示；三键无效（老配置未迁移）⇒ 原样回存量 timer_minutes。
        # 新键 timerValue/timerUnit 已由 FIELDS 表原样带出。
        if CYCLE_INST_TIMER_MINUTES in item:
            item[CYCLE_INST_TIMER_MINUTES] = cycle_inst_timer_minutes_view(
                inst)
        if item.get(CYCLE_INST_MODE):
            out.append(item)
    return out


def cycle_level_default_name(mode_id):
    """一层实例的**默认显示名基名**（组合 / 模式显示名 / 未知 id 原样）。

    [单一口径] `expand_cycle_plan`（运行期 `_title`）与
    `cycle_instance_titles`（SET/校验文案）共用，避免"文案叫产水模式、
    界面叫产水模式1"这类两副面孔。
    """
    mid = str(mode_id or "")
    if mid == CYCLE_INST_GROUP:
        return "组合"
    return dict(AUTO_MODES).get(mid, mid or "?")


def cycle_level_unique_name(base, taken):
    """同层重名 ⇒ 追加数字后缀（组合→组合2→组合3），夹到 title 长度上限。

    [与客户端同口径 2026-11-27 复核] 桌面端 `_inst_unique_title` 就是这个
    规则（先原样，撞名才 base+2/base+3…）⇒ 服务端 `_title` 与保存时补的
    默认名一致，界面不会"服务端说产水模式2、客户端回显又改一遍"。
    """
    limit = int(CYCLE_INST_TITLE_MAX)
    base = str(base or "").strip()[:limit]
    if base and base not in taken:
        return base
    n = 2
    while True:
        suffix = str(n)
        cand = (base[:max(1, limit - len(suffix))] + suffix).strip()
        if cand not in taken:
            return cand
        n += 1


def cycle_level_names(instances):
    """给**同一层**实例算显示名（本层唯一；与客户端补名同规则；2026-11-27）。

    · 同层**同类出现 ≥2 次** ⇒ 默认形态的名字全部带 1..N 序号
      （产水模式1/产水模式2；用户口径「有两个的时候第一个也要加后缀1」）；
      只有 1 次 ⇒ 裸名（产水模式）；
    · **自定义名**（不是"基名+纯数字"形态）原样保留（改名优先于序号）；
    · 结果在本层**唯一**：自定义名与默认名撞车、或两个同一个自定义名 ⇒
      后出现者追加数字后缀（组合→组合2）——否则运行期 autoStageTitle
      会出现同名两项，主界面与远端设置对不上（2026-11-27 复核实锅）。

    :return: 与 instances 等长的名字列表（非 dict 项给 ""）。
    """
    items = list(instances or [])
    totals = {}
    for inst in items:
        if not isinstance(inst, dict):
            continue
        mid = str(inst.get("mode") or "")
        totals[mid] = totals.get(mid, 0) + 1
    seq = {}
    taken = set()
    out = []
    for inst in items:
        if not isinstance(inst, dict):
            out.append("")
            continue
        mid = str(inst.get("mode") or "")
        base = cycle_level_default_name(mid)
        n = seq.get(mid, 0) + 1
        seq[mid] = n
        custom = str(inst.get("title") or "").strip()
        tail = custom[len(base):] if custom.startswith(base) else None
        # 「默认形态」= 没名字 / 名字恰好是「基名+纯数字」（客户端同判据）。
        default_like = (not custom) or (tail is not None
                                        and (tail == "" or tail.isdigit()))
        if totals.get(mid, 1) > 1 and default_like:
            name = "%s%d" % (base, n)
        else:
            name = custom or base
        name = cycle_level_unique_name(name, taken)
        taken.add(name)
        out.append(name)
    return out


def cycle_instance_titles(instances):
    """实例标题列表（「产水模式1/2」——与运行期 `_title` **同一算法**）。

    [同一算法 2026-11-27 复核] 原来这里用"第 1 个裸名、第 2 个起带号"的
    旧规则，而 `expand_cycle_plan` 用"同类 ≥2 全部带号" ⇒ SET/校验文案里
    的首个重复实例叫「产水模式」、运行期/界面叫「产水模式1」（实测
    raw=['产水模式','产水模式2'] vs plan=['产水模式1','产水模式2']）。
    现在两者都走 `cycle_level_names`（默认形态 + 同层唯一）⇒ 文案与界面
    逐字一致。只进 err/log，不进协议键。
    [展开项] 自带 `_title`（层级路径名，含组名前缀与重复遍数归属）⇒ 直接
    用（expand 已按同一规则算过，不必重算层级）。
    """
    items = list(instances or [])
    names = cycle_level_names(items)
    out = []
    for pos, inst in enumerate(items):
        item = inst if isinstance(inst, dict) else {}
        plan_title = str(item.get("_title") or "").strip()
        out.append(plan_title or (names[pos] if pos < len(names) else ""))
    return out


def expand_cycle_plan(instances, depth=0, prefix=""):
    """把（可嵌套的）实例列表**递归展开**成扁平执行计划。

    2026-11-27 用户「组合里可以再添加单模式或再添加组合，可以设置循环
    次数」：组 = 容器，执行时按 `children` 顺序 × `repeat` 遍展开；组本身
    不参与触发判定。返回的每一项是**子实例的浅拷贝** + 两个内部键：
      · `_title` = 层级路径名（「组合/产水模式2」），界面/日志/autoStageTitle
        直接用（服务端是唯一命名事实源）；
      · `_owner` = 顶层实例下标（诊断/暂停记忆定位）。
    空组/超深/未知 mode 的项就地丢弃（宽松取，不崩；严格拒在 SET 侧）。
    """
    out = []
    if not isinstance(instances, (list, tuple)):
        return out
    # [命名 2026-11-27 复核] 同层命名收口到 `cycle_level_names`（与
    # `cycle_instance_titles` / 客户端补名**同一算法**）：同类 ≥2 ⇒ 全部带
    # 序号、自定义名原样（默认形态除外）、**同层保证唯一**（撞名追加
    # 数字后缀）——否则自定义「产水模式2」+ 第 2 个默认产水 ⇒ 两项同名。
    level_names = cycle_level_names(instances)
    for owner, inst in enumerate(instances):
        if not isinstance(inst, dict):
            continue
        mid = str(inst.get("mode") or "")
        name = (level_names[owner] if owner < len(level_names)
                else cycle_level_default_name(mid))
        if mid == CYCLE_INST_GROUP:
            if depth + 1 > CYCLE_GROUP_DEPTH_MAX:
                continue
            kids = inst.get("children") or []
            try:
                repeat = max(CYCLE_INST_REPEAT_MIN,
                             min(CYCLE_INST_REPEAT_MAX,
                                 int(inst.get("repeat") or 1)))
            except (TypeError, ValueError):
                repeat = 1
            if not kids:
                continue
            for _rep in range(repeat):
                for item in expand_cycle_plan(kids, depth + 1,
                                              prefix + name + "/"):
                    item["_owner"] = owner
                    # [循环进度 2026-11-27 用户「组合多次循环要在主界面
                    # 提示总共几次、当前第几次」] 只记**最近一层**组的
                    # 遍数（内层已有则外层不覆盖）。
                    item.setdefault("_rep_group", name)
                    item.setdefault("_rep_cur", _rep + 1)
                    item.setdefault("_rep_total", repeat)
                    out.append(item)
            continue
        if mid not in AUTO_CYCLE_MODE_POOL:
            continue
        item = dict(inst)
        item["_title"] = prefix + name
        item["_owner"] = owner
        out.append(item)
    return out


def cycle_modes_view(instances):
    """实例列表 ⇒ 参与循环的模式列表（去重保序；兼容视图用）。"""
    seen = []
    for inst in instances or []:
        mid = str((inst or {}).get("mode") or "")
        if mid in AUTO_CYCLE_MODE_POOL and mid not in seen:
            seen.append(mid)
    return seen


#: 轮询周期允许范围（毫秒）。下限 50 是总线的现实（该模块应答 0.4~0.8s，
#: 再快只是空转+退避刷日志）；上限防手滑填成小时级。
CFG_POLL_MS_MIN = 50
CFG_POLL_MS_MAX = 60000

#: login 节键（账户/登录策略；与 C 侧 XhsfLinkProto.h 的 HSF_CFGK_LOGIN_*
#: 同名同值，2026-11-08 新增）。写入立即对下一次登录生效并落盘配置文件；
#: 已在线会话不受影响（关闭同账并发不会踢人）。需管理员（AccountAdmin）。
CFG_SECTION_LOGIN = "login"
CFGK_LOGIN_ALLOW_ANON = "loginAllowAnonymous"
CFGK_LOGIN_ALLOW_CONCUR = "loginAllowConcurrent"
CFGK_LOGIN_MAX_SESSIONS = "loginMaxSessions"
#: 会话上限允许范围（0=不限）。
CFG_LOGIN_MAX_SESSIONS_MIN = 0
CFG_LOGIN_MAX_SESSIONS_MAX = 256

# ---- 历史数据分页读取（2026-11-06 新增）----

#: 分页读取历史数据（**只读，无角色要求**：历史数据不是控制面）。
#:
#: 载荷 = {"offset":int, "limit":int, "pageSizeMs":int?,  "beforeTs":int?,
#:         "loTs":int?, "hiTs":int?}
#:   offset      跳过多少行（0 = 最新），int
#:   limit       本页最多多少行，由客户端决定（服务端夹到 1..HISTORY_PAGE_FIT；
#:               协议硬上限 HISTORY_PAGE_MAX=50 留给日志页与 C 头）
#:   beforeTs    分页窗口锚点（epoch ms）：**首屏取数时客户端用自己的
#:               "现在"发上来，之后翻页原样回传**，这样窗口固定，新入库的
#:               行不会把 offset 顶偏（否则翻第 2 页会重复/漏行）。
#:               缺省 = 服务端当前时间。
#:   loTs/hiTs   可选时间范围过滤（服务端在 SQL 里筛，保证总数与页内容同口径）
#:   kw          关键字（在**显示文本**上包含匹配，与界面显示同一套格式化
#:               规则；与 loTs/hiTs 一起进同一条 WHERE）
#:   kwCols      关键字要比对的显示列下标数组；缺省/空 = 全部列
#:
#: [为什么关键字必须在服务端筛] 分页在服务端、筛选在客户端时，客户端只能
#: 在拿到的那一页里搜，命中行绝大多数在别的页上 → 界面上"关键字筛选无效"
#: （用户实测反馈）。总数与页内容必须共用同一条 WHERE。
#:
#: 应答 = {"ok":true, "total":int, "offset":int, "limit":int,
#:         "windowStartTs":int, "windowEndTs":int,
#:         "cols":[列名…], "rows":[[值…], …],
#:         "dbRows":int, "latestTs":int}
#:   total   本窗口（≤ beforeTs，且落在 lo/hi 内）的行数 —— 客户端据此算
#:           总页数、显示"共 N 条"
#:   rows    时间**正序**排列的二维数组（每行按 cols 顺序；离线列是 null）
#:   dbRows  全库行数（不受窗口限制）；latestTs 全库最新一行时间戳
#:
#: [为什么用「二维数组 + cols」而不是每行一个子文档] 单行子文档带 18 个
#: 键名 ≈ 306B，其中键名占一半；同样的数据用「列名只发一次 + 每行一个
#: 值数组」压到约 230B/行。16KB 载荷上限下，单页上限因此从 ~48 行提到
#: ~65 行（实测 50 行 = 11.8KB，留足余量）。
CMD_HISTORY_PAGE = 0x0118

#: 运行日志分页（**C 端扩展命令**，2026-11-09；本端已实现，见 app._h_log_page）。
#:
#: C 侧 HighSpeedFilter/common/XhsfLinkProto.h 的 HSF_CMD_LOG_PAGE=0x0119u
#: 与此处常量逐值同步（两端协议常量铁律）；本端 logs 表列
#: (ts, category, text) —— category 是与 C 端 hsfAppEventLog 同口径的类别
#: 字面（conn/ctrl/alarm/auto/auth/sys，见 LOG_CAT_*）。Python 客户端
#: （client_py）消费该命令。
#: 载荷 {"limit":1..50,"offset":int,"beforeTs"?:epochMs,"loTs"?:,"hiTs"?:,
#: "category"?:str,"kw":?}；应答 {"ok","err"?,"rows":[{ts,category,text}],
#: "total","count"?,"offset","limit"}（时间 DESC 取页、页内正序）。
CMD_LOG_PAGE = 0x0119

#: 分页载荷键。
HIST_KEY_OFFSET = "offset"
HIST_KEY_LIMIT = "limit"
HIST_KEY_BEFORE_TS = "beforeTs"
HIST_KEY_LO_TS = "loTs"
HIST_KEY_HI_TS = "hiTs"
#: 关键字（在**显示文本**上做包含匹配；空串/缺省 = 不限）。
HIST_KEY_KW = "kw"
#: 关键字要比对的显示列下标数组（缺省/空 = 全部列）。
HIST_KEY_KW_COLS = "kwCols"
#: 分页应答键。
#: 历史分页：导出/下载意图标记（bool；缺省 false=普通浏览）。
#: 客户端导出时置 true，服务端验 PERM_DOWNLOAD（界面灰按钮拦不住直接发帧）。
HIST_KEY_EXPORT = "export"

HIST_KEY_TOTAL = "total"
HIST_KEY_ROWS = "rows"
HIST_KEY_COLS = "cols"
HIST_KEY_DB_ROWS = "dbRows"
HIST_KEY_LATEST_TS = "latestTs"
HIST_KEY_EARLIEST_TS = "earliestTs"
HIST_KEY_WINDOW_START_TS = "windowStartTs"
HIST_KEY_WINDOW_END_TS = "windowEndTs"

# ==================== 运行日志分页（0x0119，C 侧扩展命令） ====================
#: [为什么单独一套键] 与历史分页**同字面**的键（offset/limit/beforeTs/loTs/
#: hiTs/kw/total/rows）直接复用 HIST_KEY_*；只有日志特有的三个另起：
#: 类别（category）、事件时刻（ts）、事件文本（text）。
#: [与 C 侧逐字一致] C 侧 HighSpeedFilter/common/XhsfLinkProto.h 的
#: HSF_KEY_LOG_* —— 字面不同则 C 客户端日志页读不到任何行。
LOG_KEY_CATEGORY = "category"
LOG_KEY_TS = "ts"
LOG_KEY_TEXT = "text"
#: 本页实际行数（C 侧同名字段；C 端商店铺按行数自行计数也兼容）。
LOG_KEY_COUNT = "count"

# ==================== 报警历史分页（0x011A） ====================
#: 报警历史分页（**新命令**，2026-11-17）。
#:
#: [为什么新增] 报警页是数据三页里**唯一不向服务端取数**的一页：客户端与
#: 网页端各自在**本地进程里**算健康边沿（网页端 hub.feed_health / 客户端
#: AppModel.track_health_alarms）⇒ 记录只在**该进程活着的时候**存在：
#:   · 网页端是常驻服务（板端开机起）⇒ 看得到开机以来的全部边沿；
#:   · 客户端是 UI（重启/升级/崩溃都会重来）⇒ **一重启历史全丢**
#:     （用户实报「web 端报警有数据，客户端报警视图没数据」）。
#: ⇒ 边沿改由**服务端**记进 alarms 表（健康异常/恢复 + 自动告警 + 阀告警
#: + 流量计/保护告警），客户端与网页端都按本命令**取同一份数据** ⇒
#: 单一数据源、客户端重启不丢、两端内容一致。
#:
#: 载荷 {"offset":int,"limit":int,"beforeTs"?:epochMs,"loTs"?:,"hiTs"?:,
#: "kw"?:str,"export"?:bool}；应答 {"ok","err"?,"total","count","offset",
#: "limit","rows":[{ts,kind,source,text,dev}]}（ts DESC 取页、页内正序，
#: 与 0x0118/0x0119 同口径）。
CMD_ALARM_PAGE = 0x011A

#: 报警行的「来源类别」字面（alarms 表 kind 列）。
ALARM_KIND_HEALTH = "health"     #: 设备健康边沿（数据过期/离线/故障/恢复）
ALARM_KIND_AUTO = "auto"         #: 自动运行告警
ALARM_KIND_VALVE = "valve"       #: 电动球阀告警（超时/冲突/恢复）
ALARM_KIND_FLOWMETER = "flowmeter"
ALARM_KIND_DEVICE = "device"     #: 设备故障（变频器等）
#: 报警行的键（与日志那套同形，键名不同以免混用）。
ALARM_KEY_KIND = "kind"
ALARM_KEY_SOURCE = "source"      #: 设备名/来源对象
ALARM_KEY_TEXT = "text"          #: 状态文案（"数据过期" / "已恢复正常"…）
ALARM_KEY_DEV = "dev"            #: 设备类别（proto.KIND_*；缺省 = 无）
#: 「恢复正常」类行的状态文案后缀（客户端据此显示状态列）。
ALARM_TEXT_RECOVERED = "已恢复正常"

# ==================== 变频器参数读写（0x011B，2026-11-18 新增） ====================
#:
#: [这一条命令是什么] 远程读写变频器（M512/M513）的**参数**（电机铭牌组
#: P1.00~P1.05 起步），区别于 0x0101 的"运行控制"（启停/调速）：参数是
#: 停机维护动作，有独立的权限与运行锁定闸。
#:
#: [三端同步点] C 侧 `HighSpeedFilter/common/XhsfLinkProto.h` 已加
#: HSF_CMD_VFD_PARAMS=0x011Bu（**C 端服务端/客户端暂缓实现**，先把协议号
#: 占住防他号复用）；本节常量与键名是客户端（client_py）/网页端
#: （webui_py）实现时**照抄的单一事实源**。
#:
#: 请求载荷（BSON）：
#:     {"op": 0=读整组 / 1=写若干项,
#:      "values": {"<addr 十进制>": rawValue(int)}}  ← 写才带
#:   [为什么键是十进制**字符串**] BSON 文档键只能是 cstring（两端
#:   bson.py/_cstr 与 C 侧 XBsonDocument 同口径），int 键上不了线——
#:   地址以十进制串作键（"61697" = 0xF101；0xF100=61696，0xF000 才是 61440），值 = raw int32；
#:   "addr 是 10 进制 int" 指地址按十进制表达（不是 hex 串、不是参数号）。
#:   服务端 int(key) 归一后校验，解析不了即报错（fail-closed）。
#: 应答载荷：
#:     {"ok": bool, "err"?: utf8,
#:      "params": [ {code, label, addr, raw, value, unit,
#:                   writable, runLocked, applied?} … ],
#:      "vfdFaulted": bool, "runState": int}
#:   · params[].value = **从驱动器回读的工程值**（raw ÷ scale，按
#:     param_value_of 取整）——写操作后服务端**重新读驱动器**再用回读值
#:     填表，绝不把提交值当成功值返回；
#:   · params[].applied 仅写操作的项携带：True=回读值与写入值一致；
#:   · runState = 0x3000 原始字（1 正转 / 2 反转 / 3 停机）；
#:   · 失败包络（未装配/离线/权限/运行锁定）不带 params，只带 ok/err。
#: 权限：读=登录即可（只读面，PERM_VIEW）；写=管理员（PERM_ACCOUNT_ADMIN，
#: 照 0x0117 config_set 同款闸与拒绝文案）。
#: RunLocked：0x3000 为 1/2（运行中）⇒ 拒写（**不发总线写**），err=
#: VFD_PARAMS_ERR_RUN_LOCKED（三端同款文案）。
CMD_VFD_PARAMS = 0x011B

#: 相机画面：客户端**按需请求一帧**（2026-11-19 新增；C 侧同号）。
#:
#: [与主题的分工] TOPIC_CAMERA_FRAME 是服务端**主动推**的周期帧；
#: 本命令是客户端**按需拉**的单帧（例如「拍张高清的」）⇒ 应答走 BSON
#: （帧宽/高/字节数/时间戳），画面本体仍走分片主题（同一分片格式）。
CMD_CAMERA_FRAME = 0x011C

#: op：读整组参数（PARAM_DEFS 全部条目）。
VFD_PARAMS_OP_READ = 0
#: op：写若干项（载荷必带 values；addr → raw，十进制 int）。
VFD_PARAMS_OP_WRITE = 1

#: [请求键复用] 请求载荷的 "op" 与 "values" 直接复用既有 KEY_OP / KEY_VALUES
#: （同字面，不另立常量）；应答/参数项键用本节新常量。
#
#: 应答键：参数项数组（每项键面见上方注释；写操作项多一个 applied）。
KEY_VFD_PARAMS = "params"
#: 应答键：变频器是否故障（0x8000 ≠ 0）。
KEY_VFD_FAULTED = "vfdFaulted"
#: 应答键：运行状态字（0x3000 原始值：1 正转 / 2 反转 / 3 停机）。
KEY_VFD_RUN_WORD = "runState"
#: 参数项键：写操作该项是否已确认生效（**回读值 == 写入值**才算）。
#: 仅写操作的项携带；读操作不带。
KEY_PARAM_APPLIED = "applied"

#: 失败文案：变频器未装配/离线/总线失败（不给假值，一律包络）。
#: 与 _h_vfd_control/_h_vfd_snapshot 的既有文案同字面。
VFD_PARAMS_ERR_NOT_READY = "变频器未就绪"
#: 失败文案：运行中禁止写参数（**三端同款**——C 端/web 端实现时照抄，
#: 不得改写：客户端按文案匹配展示，漂移会让现场看到两套说法）。
VFD_PARAMS_ERR_RUN_LOCKED = "变频器运行中禁止写参数（请先停止）"

#: 变频器参数表（第一期：P1 电机铭牌组 0xF100~0xF105）。
#:
#: [数据来源——不是编的]
#:   · 地址/单位/小数位/量程/访问约束：
#:     docs/M512_511_512_513寄存器映射表.md §9.5 参数描述表（0xF100 段，
#:     与 C 侧 `Src/Industry/XVfd/XVfdM512.c` 的 s_m512Params[] 144~149 行
#:     逐项一致）；0xF100 段组表允许 **6 连读**（单帧 ≤12 上限内，见该文档
#:     §9.2 远端地址区间表）。
#:   · scale = 10^小数位（C 侧 XVfdParamDesc.m_decimals：raw ÷ 10^decimals
#:     为工程值）。P1.04 的小数位手册标「1（待实机标定）」——先按 1 落，
#:     实机标定后三端同步改。
#:
#: [键面即应答项键面] 每项的 code/label/addr/unit/writable/runLocked 与
#: 应答 params[] 逐字同名 ⇒ 客户端/网页端照抄本表渲染；scale/min/max 是
#: 换算与校验用的服务端字段（不应答，但客户端做量程显示/输入框限位时
#: 同样照抄）。
#: [枚举型参数的可选项] raw → 中文名。**只有枚举型参数才有**这个键；
#: 数值型参数没有 ⇒ 客户端/网页端按「有没有 options」决定渲染下拉框还是
#: 数值框。取值来源是**手册**不是编的：说明书第 20 页「P1 组 电机参数」
#: P1.00 电机类型选择 = 0 普通异步电机 / 1 变频异步电机 / 2 永磁同步电机
#: （出厂值 0，可改）。**新增枚举参数时照此格式加，并注明手册页码。**
PARAM_OPTIONS = {
    0xF100: ((0, "普通异步电机"), (1, "变频异步电机"),
             (2, "永磁同步电机")),
}

PARAM_DEFS = (
    {
        "code": "P1.00", "label": "电机类型选择", "addr": 0xF100,
        "unit": "", "scale": 1, "min": 0, "max": 2,
        "writable": True, "runLocked": True,
        # [枚举型] 有选项 ⇒ 界面渲染下拉框（用户直接选类型，不看裸数字）。
        "options": PARAM_OPTIONS[0xF100],
    },
    {
        "code": "P1.01", "label": "电机额定功率", "addr": 0xF101,
        "unit": "kW", "scale": 10, "min": 10, "max": 10000,
        "writable": True, "runLocked": True,
    },
    {
        "code": "P1.02", "label": "电机额定电压", "addr": 0xF102,
        "unit": "V", "scale": 1, "min": 1, "max": 2000,
        "writable": True, "runLocked": True,
    },
    {
        "code": "P1.03", "label": "电机额定电流", "addr": 0xF103,
        "unit": "A", "scale": 100, "min": 1, "max": 65535,
        "writable": True, "runLocked": True,
    },
    {
        "code": "P1.04", "label": "电机额定频率", "addr": 0xF104,
        "unit": "Hz", "scale": 10, "min": 1, "max": 50000,
        "writable": True, "runLocked": True,
    },
    {
        "code": "P1.05", "label": "电机额定转速", "addr": 0xF105,
        "unit": "rpm", "scale": 1, "min": 1, "max": 65535,
        "writable": True, "runLocked": True,
    },
)

#: addr → 参数定义（服务端校验/换算用；客户端同样可建这张索引）。
PARAM_BY_ADDR = {d["addr"]: d for d in PARAM_DEFS}


def param_option_label(d, raw):
    """枚举型参数：raw → 中文名；**不在选项表里返回 None**（不编）。

    [回读不撒谎] 驱动器里存了表外的值（别的机型/别的固件）时，宁可**不给**
    名字（界面回落到原始码），也不能把 5 说成「永磁同步电机」。
    """
    for value, label in d.get("options") or ():
        if value == raw:
            return label
    return None


def param_value_of(raw, scale):
    """raw → 工程值（raw ÷ scale，按 scale 的十进位取整到该小数位）。

    [为什么不直接除] raw=6553、scale=100 的浮点除会给 65.529999…，
    界面上忽长忽短；按 scale 的位数 round 一次（1→整数、10→1 位、
    100→2 位），三端同口径（客户端/网页渲染照抄本函数的口径）。
    """
    raw = int(raw)
    if scale is None or scale <= 1:
        return raw
    decimals = len(str(int(scale))) - 1
    return round(raw / float(scale), decimals)


def vfd_param_run_locked(run_word):
    """0x3000 运行状态字 → 是否禁止写参数（1 正转 / 2 反转 = 运行中）。

    [只认 1/2] 手册口径 3=停机；其余值不视为运行中（放行后真写不进去时
    驱动器自己会拒——把"未知状态"当"运行中"会让停机态也改不了参数）。
    """
    return run_word in (1, 2)


# ============================================================================
#                  智能执行器（精小型一体化执行器，485 阀位式）
# ============================================================================
# 协议口径：docs/精小型智能执行器_485通讯整理_20261202.md（FC01 紧凑块 /
# FC03 阀位 / FC02 故障位 / FC06 目标阀位）。客户端/网页端接入时按本节
# 常量逐值同步（三端逐值一致铁律）。

#: 智能执行器快照请求（Request 载荷空；Response = 全部 N 台快照 BSON）。
CMD_SMART_VALVE_SNAPSHOT = 0x011D
#: 智能执行器控制（Request 载荷 = {"index":int, "pos":0..100}；应答 ok/err
#: + 与快照相同的全部 s{i}_* 键，客户端拿到即可立即刷新）。
CMD_SMART_VALVE_CONTROL = 0x011E
#: 智能执行器遥测周期推送主题（载荷 = 全部 N 台快照 BSON，一帧全量）。
TOPIC_SMART_VALVE_STATUS = 0x0001000D

# ---- 快照键（每台字段以 "s{index}_" 前缀，count 键给台数）----

#: 台数（int）。每台字段键 = "s{i}_" + 下方字段名，i = 0..count-1。
KEY_SV_COUNT = "count"
#: 键前缀格式（"s%d_"）；字段名常量接在它后面（逐字如规格第 3 节）。
SV_KEY_PREFIX_FMT = "s%d_"
#: 设备名（utf8；配置名）。
SV_KEY_NAME = "name"
#: 是否在线（bool；连续 3 拍失败才判离线，之前保留上一拍数据）。
SV_KEY_ONLINE = "online"
#: 是否可用（bool；已配置且启用=true；未配置/停用=false）。
SV_KEY_READY = "ready"
#: 当前开度（float 0..100，保留 1 位小数）。
SV_KEY_POS = "pos"
#: 目标开度（float 0..100；**-1 = 未知/无目标**——设备报 <1999 即无目标）。
SV_KEY_TARGET = "target"
#: 执行器状态（int，复用 HsfValveState：0未知/1关位/2开位/3动作中/4故障）。
SV_KEY_STATE = "state"
#: 故障/状态说明（utf8；正常为空 ⇒ 缺键）。
SV_KEY_TEXT = "text"
#: 站号（int，1..254）。
SV_KEY_UNIT = "unit"
#: 挂在哪条 485（utf8 "a"/"b"）。
SV_KEY_BUS = "bus"
#: 当前阀位原始值（int 1999..2999；排查真相用）。
SV_KEY_RAW = "raw"

# ---- 控制载荷键（复用 "index"；开度键如下）----

#: 目标开度（number 0..100；±0.5% 以内视为保持）。
SV_KEY_POS_REQ = "pos"
#: 开度比较余量（%）：锁存闸判"开度增大"、到位判定都用它。
SV_POS_EPS = 0.5


# ============================================================================
#                     加药系统（K24 流量计 + RS485 比例调节阀）
# ============================================================================
# 协议口径：3806312842K24 Modbus 协议（流量计）+ MODBUS RTU 协议 V1.3（比例
# 调节阀）。均为 Modbus-RTU 9600 8N1；FC03 读 / FC06 写单 / FC10 写多。
# 本节常量与 client_py/hsfsrv_client/proto.py、webui_py/hsfweb/proto.py
# 逐值一致（三端铁律）。**C 端本批不同步**（用户口径只做 Python HSF），
# 不新开 C 头文件。

#: 加药流量计（K24）快照请求（Request 载荷空；Response = 快照 BSON）。
CMD_DOSING_FLOW_SNAPSHOT = 0x011F
#: 加药调节阀快照请求（Request 载荷空；Response = 快照 BSON）。
CMD_DOSING_VALVE_SNAPSHOT = 0x0120
#: 加药调节阀控制（Request 载荷 = {"pos": 0..100}；应答 ok/err + 全量快照
#: 键面，客户端拿到即可立即刷新）。
CMD_DOSING_VALVE_CONTROL = 0x0121
#: 加药流量计参数设置（2026-12-04；Request 载荷 = {"op": …, 参数键值}；
#: 应答 ok/err + 全量快照键面）。op 见 DOSING_FLOW_OP_*；写寄存器真机
#: 已逐项验证（FC06×5 可逆写 + FC16 校时差 0 秒）。
CMD_DOSING_FLOW_CONTROL = 0x0122

#: [调节阀 PID 自动整定 2026-12-05 用户口径「加自动整定按钮」] 阶跃响应
#: 整定：手动模式下把阀开度阶跃 +15%（贴近 100% 时改为 -15%），等流量
#: 稳定后用 Δ测量/Δ开度 估过程增益 g，按 Kp=0.5/g、Ki=Kp/15、Kd=0 给出
#: 一组 PI 参数（只回给界面，用户按「应用自动配置」才落盘）。
#: 载荷 {"device": "inletValve"|"dosingValve"}；约 10~15 秒。
CMD_VALVE_AUTOTUNE = 0x0123

#: 加药流量计参数设置 op：写单价（载荷 {"op":1,"price":元}）。
DOSING_FLOW_OP_PRICE = 1
#: op：写单位码（{"op":2,"unit":1..7}，码表 DOSING_FLOW_UNIT_TEXT）。
DOSING_FLOW_OP_UNIT = 2
#: op：写系数（{"op":3,"coefficient":0.001~65.535}）。
DOSING_FLOW_OP_COEFFICIENT = 3
#: op：写校正脉冲（{"op":4,"pulse":0~65535}）。
DOSING_FLOW_OP_PULSE = 4
#: op：写时间单位（{"op":5,"timeUnit":0 分钟/1 小时}）。
DOSING_FLOW_OP_TIME_UNIT = 5
#: op：校时（{"op":6}；服务端当前时间写 0x0015×2 FC16；真机验证差 0 秒）。
DOSING_FLOW_OP_SYNC_TIME = 6
#: op：总累清零（{"op":7}；**危险**——清总累计，客户端须二次确认）。
DOSING_FLOW_OP_CLEAR_TOTAL = 7
#: 加药流量计遥测周期推送主题（载荷 = 快照 BSON）。
TOPIC_DOSING_FLOW_STATUS = 0x0001000E
#: 加药调节阀遥测周期推送主题（载荷 = 快照 BSON）。
TOPIC_DOSING_VALVE_STATUS = 0x0001000F

# ---- 设备健康类别（KIND_*；客户端/网页 KIND_TEXT 同步加 10/11）----
#: 加药流量计（K24，Modbus-RTU 从站；2026-12-03 接入）。
KIND_DOSING_FLOW = 10
#: RS485 比例调节阀（Modbus-RTU 角度控制；2026-12-03 接入）。
KIND_DOSING_VALVE = 11

# ---- 加药流量计快照键（flat，无前缀——单设备单帧）----
#: 是否在线（bool；连续 FAILS_TO_OFFLINE 拍失败才判离线）。
DF_KEY_ONLINE = "online"
#: 数据就绪（bool；启用且在线=true；停用=false）。
DF_KEY_READY = "ready"
#: 是否被停用（bool；**恒发**——停用=true / 启用=false）。
#:
#: [为什么必须有 2026-12-03 复核实锅] 网页端 DosingFlowState.FIELDS 与
#: page18 徽标按本键区分「已停用」（disabled）与「离线」（online=false）：
#: 只发 online=false + text=已停用 时徽标恒走「离线」分支（用户可见的
#: 口径错误）。服务端恒发本键（启用态也发 false），客户端不必猜缺键。
DF_KEY_DISABLED = "disabled"
#: 瞬时流速（float；寄存器 0x0017，/100）。
DF_KEY_INSTANT = "instant"
#: 平均流速（float；寄存器 0x000F，/100）。
DF_KEY_AVG = "avg"
#: 计量值（float；寄存器 0x0009，/1000）。
DF_KEY_DOSE = "dose"
#: 班累计（float；寄存器 0x000B，/1000）。
DF_KEY_SHIFT = "shift"
#: 总累计（float；寄存器 0x000D，/1000）。
DF_KEY_TOTAL = "total"
#: 单位码（int；寄存器 0x0012：1=QTS 2=PTS 3=L 4=GAL 5=PA 6=m³ 7=KG）。
DF_KEY_UNIT = "unit"
#: 单位文字（utf8；服务端按码表翻译，缺省 "--"）。
DF_KEY_UNIT_TEXT = "unitText"
#: 时间单位（int；寄存器 0x0019：0=分钟 1=小时）。
DF_KEY_TIME_UNIT = "timeUnit"
#: 单价（float；寄存器 0x0011，/100）。
DF_KEY_PRICE = "price"
#: 系数（float；寄存器 0x0013，/1000）。
DF_KEY_COEFFICIENT = "coefficient"
#: 校正脉冲（int；寄存器 0x0014）。
DF_KEY_PULSE = "pulse"
#: 时间戳（int；寄存器 0x0015，Unix 秒；客户端本地格式化显示）。
DF_KEY_TIMESTAMP = "timestamp"
#: 产品信息（utf8；寄存器 0x0003×2 → "K24-%04X-%04X"；未读到=空串缺键）。
DF_KEY_PRODUCT = "product"
#: 硬件信息（utf8；寄存器 0x0005×2 → 8 位十六进制原样；未读到=空串缺键）。
DF_KEY_HARDWARE = "hardware"
#: 软件信息（utf8；寄存器 0x0007×2 → 8 位十六进制原样；未读到=空串缺键）。
DF_KEY_SOFTWARE = "software"
#: 挂哪条 485（utf8 "a"/"b"；排查用）。
DF_KEY_BUS = "bus"
#: 站号（int 1..254；排查用）。
DF_KEY_UNIT_ID = "unitId"
#: 状态说明（utf8；停用=「已停用」；正常为空 ⇒ 缺键）。
DF_KEY_TEXT = "text"
#: 主界面加药量显示值（float；历史锚定口径，见 app._dose_display_step
#: 与 dosedisp.DoseDisplayTracker 注释）。两键三端同步点：client_py 与
#: webui_py proto 同名常量逐字同值。
DF_KEY_DOSE_AMOUNT = "doseAmount"
#: 加药量单位文本（utf8；取自最新历史 dosing_total_unit）。
DF_KEY_DOSE_AMOUNT_UNIT = "doseAmountUnit"

#: K24 单位码 → 文字（手册口径；未知码显示原码文字 "--"）。
DOSING_FLOW_UNIT_TEXT = {
    1: "QTS",
    2: "PTS",
    3: "L",
    4: "GAL",
    5: "PA",
    6: "m³",
    7: "KG",
}
#: K24 时间单位码 → 文字。
DOSING_FLOW_TIME_UNIT_TEXT = {0: "分钟", 1: "小时"}

# ---- 加药调节阀快照键（flat；与智能执行器键名同族便于复用渲染）----
#: 是否在线（bool；连续 FAILS_TO_OFFLINE 拍失败才判离线）。
DV_KEY_ONLINE = "online"
#: 数据就绪（bool；启用且在线=true；停用=false）。
DV_KEY_READY = "ready"
#: 是否被停用（bool；**恒发**，与 DF_KEY_DISABLED 同口径：停用=true /
#: 启用=false；网页 page07/桌面按它区分「已停用」与「离线」）。
DV_KEY_DISABLED = "disabled"
#: 当前开度百分比（float 0..100；raw/90.0）。
DV_KEY_POS = "pos"
#: 当前角度（float 0..90；raw/100.0）。
DV_KEY_DEG = "deg"
#: 目标开度百分比（float 0..100；-1 = 未知/无目标）。
DV_KEY_TARGET = "target"
#: 目标角度（float 0..90；-1 = 未知/无目标）。
DV_KEY_TARGET_DEG = "targetDeg"
#: 状态（int，复用 HsfValveState：0未知/1关位/2开位/3动作中/4故障）。
DV_KEY_STATE = "state"
#: 状态/故障说明（utf8；正常为空 ⇒ 缺键）。
DV_KEY_TEXT = "text"
#: 挂哪条 485（utf8 "a"/"b"；排查用）。
DV_KEY_BUS = "bus"
#: 站号（int 1..254；排查用）。
DV_KEY_UNIT_ID = "unitId"
#: 当前位置原始值（int 0..9000；排查真相用）。
DV_KEY_RAW = "raw"
#: 控制载荷键：目标开度（number 0..100）。
DV_KEY_POS_REQ = "pos"

# ---- collect 节键（加药两台；GET/SET 双向）----
#: 加药流量计采集开关（bool）。
CFGK_DOSING_FLOW_ENABLED = "dosingFlowEnabled"
#: 加药流量计轮询周期（int 毫秒；服务端夹到 200~60000）。
CFGK_DOSING_FLOW_POLL_MS = "dosingFlowPollMs"
#: 加药调节阀采集开关（bool）。
CFGK_DOSING_VALVE_ENABLED = "dosingValveEnabled"
#: 加药调节阀轮询周期（int 毫秒；服务端夹到 200~60000）。
CFGK_DOSING_VALVE_POLL_MS = "dosingValvePollMs"
#: 加药轮询周期范围（与规格 §1 一致：200~60000；非法回 1000）。
DOSING_POLL_MS_MIN = 200
DOSING_POLL_MS_MAX = 60000
DOSING_POLL_MS_DEF = 1000


# ============================================================================
#                雷德西浦电磁计量泵（2026-12-12，三端逐值同步）
# ============================================================================
# [三端同步铁律] client_py/hsfsrv_client/proto.py 与
# webui_py/hsfweb/proto.py 的同名常量逐字同值；规格
# verify/spec_dosing_pump_20261212.md。挂路 A 115200、站号 9（cfg 可改），
# 寄存器 0x0002=运行频率（1~180，180=100%——2026-12-14 用户拍板满量程
# 180；原厂家口径 200 实测被固件钳到 180）、0x0003=泵使能（0/1），
# FC03 读 / FC06 写。**C 端本批不同步**（用户口径只做 Python 三端和 sim）。

#: 加药计量泵快照端点（0x0124）：载荷键见 DP_KEY_*，现读一帧。
CMD_DOSING_PUMP_SNAPSHOT = 0x0124
#: 设备参数端点（0x0125）：op=读/写 maxFlowLpm（服务端配置落盘，不是泵
#: 寄存器）；读返回 {maxFlowLpm, online, ...}，写仅管理员。
#: op 取值同 VFD_PARAMS_OP_*：0=读、1=写、2=清加药量
#: （{"op":1,"maxFlowLpm":...} / {"op":2}）。
CMD_DOSING_PUMP_PARAMS = 0x0125
#: 参数 op：读（缺省）。三端同步（client/webui proto 同名同值）。
DOSING_PUMP_OP_READ = 0
#: 参数 op：写 maxFlowLpm。三端同步。
#: 参数 op：写 maxFlowLpm。三端同步。
DOSING_PUMP_OP_WRITE = 1
#: [加药量清零 2026-12-15] op=2：往历史表插一条 dosing_total=0
#: 的 0 基准行 + 显示锚定态复位（显示/估算从 0 重新累积）；
#: 不动 K24 仪表（总累/班累/计量值保持原样）。管理员。三端同步。
DOSING_PUMP_OP_RESET_DOSE = 2
#: 手动控制端点（0x0126；2026-12-13 首页弹卡滑块/启停）。
#: 载荷 {"dutyPct":0..100} 与/或 {"running":bool}（至少一个）；
#: 自动模式/停用拒，PERM_DEVICE_CONTROL；应答 ok + 全量快照键面。
#: [三端同步点] client_py/hsfsrv_client/proto.py 与
#: webui_py/hsfweb/proto.py 必须逐值同步。
CMD_DOSING_PUMP_CONTROL = 0x0126
# ============================================================================
#        长期累计量（产水量/清洗量/加药量）读写与清零（0x0127）
# ============================================================================
#: [长期累计 cfg 持久化 2026-12-15 用户口径] 三个长期累计（产水量/清洗量
#: 写在 cfg runtime 的 produce_total_m3/clean_total_m3，加药量写
#: dose_total_l）的读写与各自清零入口。0x0127 与泵参数端点分离（不扩
#: 0x0125 的 op 空间——那是计量泵设备参数面）。
#: 载荷：空或 {"op":0} 读三个累计（登录即可 PERM_VIEW）；
#:       {"op":1} 清产水量 / {"op":2} 清清洗量（管理员 PERM_ACCOUNT_ADMIN）。
#: 应答：ok + 当前三值（produceTotal/cleanTotal/doseAmount，复用既有遥测
#: 键名不另造新键）。清零不影响另一项；不加药量端点不动。
#: [三端同步点] client_py/hsfsrv_client/proto.py 与
#: webui_py/hsfweb/proto.py 同名常量逐值同步。
CMD_STAT_TOTALS = 0x0127
#: 0x0127 的 op：读三个累计（缺省）。
STAT_TOTALS_OP_READ = 0
#: 0x0127 的 op：产水量清零（只清产水量，清洗量/加药量不变）。
STAT_TOTALS_OP_CLEAR_PRODUCE = 1
#: 0x0127 的 op：清洗量清零（只清清洗量，产水量/加药量不变）。
STAT_TOTALS_OP_CLEAR_CLEAN = 2
#: 累计量应答键（复用遥测既有键名）：产水量 m³ / 清洗量 m³。
STAT_KEY_PRODUCE_TOTAL = "produceTotal"
STAT_KEY_CLEAN_TOTAL = "cleanTotal"
#: 加药量（L）与单位（复用加药流量计遥测的 doseAmount/doseAmountUnit）。
STAT_KEY_DOSE_AMOUNT = "doseAmount"
STAT_KEY_DOSE_AMOUNT_UNIT = "doseAmountUnit"
#: 遥测推送主题。规格原稿写 0x0001000D，但该号已被 TOPIC_SMART_VALVE_STATUS
#: 占用（0x0001000E/0x0001000F 也被加药两台占用）⇒ 按规格「检查冲突后定」
#: 顺延到下一个空闲号 0x00010010。
#: [三端同步点] client_py/hsfsrv_client/proto.py 与
#: webui_py/hsfweb/proto.py 必须逐值同步，否则推送收不到。
TOPIC_DOSING_PUMP_STATUS = 0x00010010
#: 设备健康类别（KIND_*；客户端/网页 KIND_TEXT 同步加 12）。
#: [三端同步点] client_py/hsfsrv_client/proto.py 与
#: webui_py/hsfweb/proto.py 逐值同步。
KIND_DOSING_PUMP = 12

# ---- 计量泵快照/参数载荷键（0x0124 / 0x0125；三端逐值同步）----
#: 是否在线（bool；连续 3 拍失败才判离线）。
DP_KEY_ONLINE = "online"
#: 数据就绪（bool；启用且在线=true；停用=false）。
DP_KEY_READY = "ready"
#: 是否被停用（bool；恒发——停用=true / 启用=false）。
DP_KEY_DISABLED = "disabled"
#: 站号（int 1..254）。
DP_KEY_UNIT_ID = "unitId"
#: 挂在哪条 485（utf8 "a"/"b"；固定 a）。
DP_KEY_BUS = "bus"
#: 当前频率百分比（float 0~100，raw/2）。
DP_KEY_DUTY_PCT = "dutyPct"
#: 泵使能（bool；寄存器 0x0003）。
DP_KEY_RUNNING = "running"
#: 最大流量 L/h（float 0.1~1000；服务端配置，缺省 10.0）。
#: [2026-12-15] 键名 maxFlowLpm 沿用不改（改键名要动现场 cfg），**数值
#: 单位已是 L/h**：加药阀 flowSet 改 L/h 后与 maxFlow 同量纲，公式按
#: flowSet(L/h)/maxFlow(L/h)×maxFreq 换算（60 倍取消）。
DP_KEY_MAX_FLOW_LPM = "maxFlowLpm"
#: 最大频率（int 1~180，缺省 180；服务端配置，非泵寄存器）：频率寄存器
#: 0x0002 对应**满标流量**的原始值——自动模式公式按
#: flowSet(L/h) / maxFlowLpm(L/h) × maxFreq 算泵频率（2026-12-15
#: flowSet 改 L/h 同量纲；maxFreq 用户拍板做成配置，往下调是标定用途）。
#: [三端同步点] client_py/hsfsrv_client/proto.py 与 webui_py/hsfweb/proto.py
#: 必须逐值同步（webui_check.py 的 pairs 表会比对）。
DP_KEY_MAX_FREQ = "maxFreq"
#: 百分比换算系数（float 0.1~10；修正满量程/标定偏差，缺省 1.0）。
#: [三端同步点] client_py/hsfsrv_client/proto.py 与 webui_py/hsfweb/proto.py
#: 必须逐值同步（webui_check.py 的 pairs 表会比对）。
DP_KEY_PCT_FACTOR = "pctFactor"
#: 原始频率数（int；寄存器 0x0002 原值，180=100%——2026-12-14 用户拍板
#: 满量程 180，原厂家口径 200 实测被固件钳到 180）。主界面在百分比旁
#: 并排显示具体频率数（用户口径「显示百分比的地方再显示具体数值」）。
#: [三端同步点] 同上。
DP_KEY_FREQ_RAW = "freqRaw"
#: 状态/故障说明（utf8；正常为空 ⇒ 缺键）。
DP_KEY_TEXT = "text"

# ---- 计量泵配置节键（三端同步）----
#: 配置节名（cfg 顶层 "dosing_pump"）。
CFG_SECTION_DOSING_PUMP = "dosing_pump"
#: 采集开关（bool）。
CFGK_DOSING_PUMP_ENABLED = "dosingPumpEnabled"
#: 采集周期（int 毫秒；服务端夹到 200~60000）。
CFGK_DOSING_PUMP_POLL_MS = "dosingPumpPollMs"
#: 站号（int 1~254；缺省 9）。
CFGK_DOSING_PUMP_UNIT_ID = "dosingPumpUnitId"
#: 最大流量 L/h（float 0.1~1000；走 0x0125 设备参数页写，服务端落盘）。
#: [2026-12-15] 键名沿用 lpm 不改，数值单位已改 L/h（见 DP_KEY_MAX_FLOW_LPM）。
CFGK_DOSING_PUMP_MAX_FLOW_LPM = "dosingPumpMaxFlowLpm"
#: 最大频率（int 1~180，缺省 180；与 maxFlowLpm 同一扇门：0x0125 主写，
#: collect 节回显只读展示）。
CFGK_DOSING_PUMP_MAX_FREQ = "dosingPumpMaxFreq"
#: 逐设备 485 串口覆盖（collect 节；与其余 485 设备同口径）。
#: [三端同步点] client_py/hsfsrv_client/proto.py 与
#: webui_py/hsfweb/proto.py 必须逐值同步。
CFGK_DOSING_PUMP_SERIAL_PORT = "dosingPumpSerialPort"
#: 逐设备 485 波特率覆盖（collect 节；同上三端同步）。
CFGK_DOSING_PUMP_BAUDRATE = "dosingPumpBaudrate"
#: 最大流量缺省 / 界（单位 L/h；键名沿用 lpm 不改；fail-closed：0/非法回缺省）。
DOSING_PUMP_MAX_FLOW_LPM_DEF = 10.0
DOSING_PUMP_MAX_FLOW_LPM_MIN = 0.1
DOSING_PUMP_MAX_FLOW_LPM_MAX = 1000.0
#: 最大频率缺省 / 界（2026-12-14 用户拍板做成配置）：180 = 固件实测满量程
#: （受控写 200 被固件钳到 180），>180 无意义所以上限 = 180；往下调是
#: 标定用途。非法值 fail-closed 回 180（不静默用野值）。
DOSING_PUMP_MAX_FREQ_DEF = 180
DOSING_PUMP_MAX_FREQ_MIN = 1
DOSING_PUMP_MAX_FREQ_MAX = 180
#: 百分比换算系数缺省 / 界（fail-closed：<=0/非法回 1.0）。
DOSING_PUMP_PCT_FACTOR_DEF = 1.0
DOSING_PUMP_PCT_FACTOR_MIN = 0.1
DOSING_PUMP_PCT_FACTOR_MAX = 10.0
#: 站号缺省。
DOSING_PUMP_UNIT_DEF = 9


# ==================== 运行日志类别（logs.category 列的字面） ====================
#: [口径与 C 端一致] C 侧 server/HsfServerApp.c 的 hsfAppEventLog() 只用这
#: 五个字面；C 客户端「类别」下拉（client/ui/pages/HsfDataLog.c 的
#: kLogCategoryKeys）也正是这五个 ⇒ 字面必须逐字相同，否则筛选落空。
LOG_CAT_CONN = "conn"      #: 会话接入/断开
LOG_CAT_CTRL = "ctrl"      #: 控制受理/拒绝（启停/设频/写 DO/点动…）
LOG_CAT_ALARM = "alarm"    #: 告警（阀超时、自动运行告警…）
LOG_CAT_AUTO = "auto"      #: 自动运行/模式切换/全停
LOG_CAT_AUTH = "auth"      #: 登录成功/被拒
#: [为什么多一个 sys] C 端的 logs 表**只**收上面五类定点事件；本端 logs 表
#: 还收了大量非事件类业务日志（采集失败、配置变更、健康变化…），统一归 sys
#: ⇒ C 客户端「类别」列不留空白，而下拉里的五类筛选仍精确命中。
#: **两端客户端的下拉都已带「系统」档**（2026-11-10：不带的话日志页「类别」
#: 列对这类行显示原始字面 "sys"，用户截图反馈「中文」）；字面必须逐字
#: 一致：本文件 ↔ XhsfLinkProto.h 的 HSF_KEY_LOG_CATEGORY 注释 ↔
#: client_py `LogPage.CATEGORY_ITEMS` ↔ C `HsfDataLog.c` 的 kLogCategoryKeys。
LOG_CAT_SYS = "sys"
#: C 侧客户端「类别」下拉可筛的五个字面（"全部类别"=空串，不在此列）。
LOG_CATEGORIES = (LOG_CAT_CONN, LOG_CAT_CTRL, LOG_CAT_ALARM, LOG_CAT_AUTO,
                   LOG_CAT_AUTH)

#: 单页行数上限：由 XLINK_MAX_PAYLOAD(16KB) 反推。
#: 实测一行（18 列，含中文模式/状态与单位串）≈230B，50 行 = 11.8KB，
#: 留 4KB 给包络与异常大的字符串。客户端可以要得更少（板端小屏一次
#: 20 行够用），但不能更多——超了会被服务端夹回而不是发不出去。
HISTORY_PAGE_MAX = 50
#: 单帧装得下的历史页行数（**Python 端实际使用的上限**）。
#: [2026-12-05 加药两列后 50 行装不下] 线上列 24→28（数值+单位文本各
#: 两列），实测 50 行 BSON 15.9~17.2KB，已顶到 16KB 单帧上限
#: （`_reply_checked` 余量 512B）⇒ 历史分页回「本页数据过大」、导出/图表
#: 首批批直接失败。40 行实测 12.4~12.9KB，留 3KB 余量。协议硬上限
#: `HISTORY_PAGE_MAX=50` 保持不动（C 头同值、日志页仍用 50）；Python
#: 历史页/图表/导出一律取本值，别把 50 再塞回历史请求。
HISTORY_PAGE_FIT = 40
#: 单页行数下限（0/负数按 1 处理：要了就该给一行，不能静默变成空页）。
HISTORY_PAGE_MIN = 1
#: 客户端缺省页大小（不传 limit 时）。
HISTORY_PAGE_DEFAULT = 20

# ---- 浊度仪键（v{index}_ 前缀，与阀/数字量同一风格）----

#: 浊度值 ×100（int；NTU × 100，避免浮点在 BSON 上的精度争议）。
KEY_TURB_NTU = "ntu"
#: 原始寄存器值（int；排查真相用，不受换算影响）。
KEY_TURB_RAW = "raw"
#: 该台是否在线（bool）。
KEY_TURB_ONLINE = "online"
#: 该台水温 ×100（int；℃ × 100，与 NTU 同口径）。
#:
#: [2026-11-10 新增] 只有**带温度的机型**才有（WZT-701A 站1 无温度；
#: ZHEYI-5100ZDY 站3 一帧 0x0000×4 同刻带出浊度+温度）。
#:
#: [缺键 = 没有温度，不是 0℃] 机型不带温度时服务端压根不给这个键，
#: 客户端显示 "--"。若给 0℃ 会被当成真实读数（现场 0℃ 与"没这功能"
#: 差着一条温度报警的量级）。
#:
#: 与 C 侧 XhsfLinkProto.h 的 HSF_KEY_TURB_TEMP 同名同义。
KEY_TURB_TEMP = "temp"

# ---- 进水泵键 ----

#: 泵路号（int，0 起）。
KEY_PUMP_INDEX = "index"
#: 泵名（utf8）。
KEY_PUMP_NAME = "name"
#: 命令状态（bool；True=运行/开）。**只反映输出，无反馈信号**。
KEY_PUMP_ON = "on"
#: 该泵输出是否可控（点位已配置且模块在线）。
KEY_PUMP_READY = "ready"
#: 说明（utf8，可空）。
KEY_PUMP_TEXT = "text"

# ---- 阀告警键 ----

#: 本帧告警条数（int）。**有该键就说明这是告警帧**（不是周期状态帧）。
KEY_ALARM_COUNT = "ac"
#: 告警路号（int，0 起）。
KEY_ALARM_VALVE_INDEX = "vi"
#: 告警阀名（utf8）。
KEY_ALARM_VALVE_NAME = "vn"
#: 告警类型（int；见 VALVE_ALARM_*）。
KEY_ALARM_KIND = "k"
#: 告警文字（utf8，给操作员看）。
KEY_ALARM_TEXT = "t"
#: 发生时刻（int64 单调毫秒）。
KEY_ALARM_AT = "at"
#: 超时秒数（float；仅超时类有意义）。
KEY_ALARM_TIMEOUT_S = "to"

#: 告警类型：动作超时未到位。
VALVE_ALARM_TIMEOUT = 1
#: 告警类型：开/关到位信号同时有效（接线或阀体故障）。
VALVE_ALARM_CONFLICT = 2
#: 告警类型：阀恢复（超时后终于到位）。客户端据此消警。
VALVE_ALARM_CLEARED = 3

# ---- 快照键 ----

#: 路数（int）。每路字段以 "v{index}_" 前缀，下方键名接在该前缀后。
KEY_VALVE_COUNT = "count"

# ---- 单路状态键（键名接在 "v{index}_" 前缀之后，与设备健康 dN_* 同一风格） ----

#: 路号（0..5，int）。
KEY_VALVE_INDEX = "index"
#: 阀名（utf8，可空 → 客户端按"电磁阀 N"显示）。
KEY_VALVE_NAME = "name"
#: 是否已下发"开"指令（bool）。**这是命令意图，不是到位结果**。
KEY_VALVE_OPEN_CMD = "openCmd"
#: 开到位反馈（bool）。
KEY_VALVE_OPEN_FB = "openFb"
#: 关到位反馈（bool）。
KEY_VALVE_CLOSE_FB = "closeFb"
#: 阀的实际状态（int，HsfValveState）。
KEY_VALVE_STATE = "state"
#: 动作中的**推算开度百分比**（float 0..100；2026-12-10）。
#: 服务端按「已走时间 / 该阀最近一次学到的满行程耗时」推算，供客户端
#: 位图动画按真实进度显示（而非匀速空转）。到位时：开=100 / 关=0；
#: 未知（未学到行程时间）=-1 ⇒ 客户端按老口径匀速动画，不编造进度。
KEY_VALVE_PROGRESS = "progress"
#: 该路是否已装配/可用（bool；未配点位时为 false）。
KEY_VALVE_READY = "ready"
#: 数据是否新鲜（bool）。
KEY_VALVE_VALID = "valid"
#: 故障说明（utf8，可空）。
KEY_VALVE_TEXT = "text"
#: 控制命令的**处置结果**（utf8：issued/repeated/reversed/ignored）。
#:
#: [为什么需要] 服务端对重复点击的处理有三种不同结果：真的动了、原样重发
#: 但不重置计时、已到位什么都不做。若应答只回 ok=True，客户端无法区分
#: "动了"和"本来就在那儿"，用户会以为按钮坏了。见 valves.VALVE_CMD_*。
KEY_VALVE_CMD_RESULT = "cmdResult"

#: 电磁阀状态机（**由两个到位反馈推导，不是命令回显**）。
#:
#: [为什么要状态机] 现场只有"开到位/关到位"两个干接点，没有中间位置传感器。
#: 两个都没有 = 阀在途中（动作需要几秒）；两个都有 = 接线/阀体故障
#: （互斥反馈同时为真，必须报警而不是"当成开着"）。
class HsfValveState(object):
    Unknown = 0      #: 未知（未装配/无反馈）
    Closed = 1       #: 关到位（closeFb=1, openFb=0）
    Open = 2         #: 开到位（openFb=1, closeFb=0）
    Moving = 3       #: 动作中（两个反馈都为 0）
    Fault = 4        #: 故障（两个反馈同时为 1，或超时未到位）


def valve_state_from_feedback(open_fb, close_fb):
    """由两个到位反馈推导阀状态。

    :param open_fb: 开到位是否闭合。
    :param close_fb: 关到位是否闭合。
    :return: HsfValveState 之一。
    """
    if open_fb and close_fb:
        return HsfValveState.Fault      # 互斥反馈同时为真 = 接线/阀体故障
    if open_fb:
        return HsfValveState.Open
    if close_fb:
        return HsfValveState.Closed
    return HsfValveState.Moving


# ============================================================================
#                        设备健康（HsfDeviceHealth / Kind）
# ============================================================================

HEALTH_OK = 0
HEALTH_WARNING = 1
HEALTH_STALE = 2
HEALTH_OFFLINE = 3
HEALTH_FAULT = 4

#: 健康档 → 中文（**与 client_py/hsfsrv_client/model.py 的 HEALTH_TEXT
#: 逐字一致**；两端协议/文案铁律）。服务端写报警历史时用它填状态列，
#: 客户端按同一张表渲染 ⇒ 两端口径一致。
HEALTH_TEXT = {0: "正常", 1: "告警", 2: "数据过期", 3: "离线", 4: "故障"}

KIND_VFD = 0
KIND_TEMPHUM = 1
KIND_FLOWMETER = 2
KIND_ANALOG_IO = 3
KIND_BUS = 4
#: 数字量模块（本 Python 版新增；客户端按 kind 分组，未知值应降级显示）。
KIND_DIGITAL_IO = 5
#: 电磁阀组（6 路；一个健康条目汇总整组）。
KIND_VALVE = 6
#: 水质仪表（浊度仪等；与"温湿度"分开）。
#:
#: [实锅 2026-11-05] 浊度仪初版复用了 KIND_TEMPHUM（=1），于是首页设备表的
#: "类型"列把两台浊度仪显示成**温湿度** —— 数据是对的，但类别完全误导
#: （现场会以为那是电箱里的温湿度变送器）。类别必须能表达"这是什么设备"，
#: 复用一个不相关的值等于在界面上撒谎。
KIND_WATER = 7
#: 网络相机（RTSP 取流；2026-11-20 进设备健康列表——动态 IP/断线也是
#: 运维要盯的事，跟 485 设备一个待遇）。
KIND_CAMERA = 8
#: 精小型智能一体化执行器（485 Modbus-RTU 阀位式；2026-12-02 接入）。
#: 客户端/网页端的类别文案 = 「智能执行器」（未知值应降级显示）。
KIND_SMART_VALVE = 9

# ============================================================================
#                        点动手持时序（安全红线，勿随手改）
# ============================================================================

#: 客户端按住期间的重发间隔。
JOG_REPEAT_MS = 200
#: 服务端看门狗：超过该时长未收到点动帧即自动停机。
#: = 3 × 重发间隔 ⇒ 容忍连丢 2 帧；<2× 会「按住一顿一顿」，>1s 则链路断了还在转。
JOG_TIMEOUT_MS = 600

# ============================================================================
#                              缺省账户
# ============================================================================

DEFAULT_USER_NAME = "admin"
DEFAULT_USER_PASS = "admin"
DEFAULT_ROOT_NAME = "root"
DEFAULT_ROOT_PASS = "root"
# [操作者=三档缺省的第三档] 2026-11-11 用户定案「缺省建户也改成三档」：
# 权限三档（普通/操作者/管理）缺省各给一个账户，新装环境开箱即用全梯度。
# 名字取 oper（用户口径：operator 太长，与 admin/root 不搭配）；与 C 端
# XAccountManager_ensureDefaults 的第三户逐字一致，改一侧必须同步另一侧。
DEFAULT_OPER_NAME = "oper"
DEFAULT_OPER_PASS = "oper"

#: [deprecated] 旧闸值；语义上=权限点 PERM_DEVICE_CONTROL。
#: 新代码请用 permissions.require(session, PROTO_PERM...)——角色值不单调，
#: `role < ROLE_CONTROL` 这类比较已不可用。
ROLE_CONTROL = ROLE_ADMIN


# ============================================================================
#                          帧头编解码
# ============================================================================

def encode_header(payload_len, msg_class, msg_code, request_id, data_type):
    """打包 16 字节小端帧头。

    线序：[payloadLen u32][msgClass u16][msgCode u16][requestId u32]
          [dataType u8][reserved 3B]
    reserved 恒写 0（接收侧不校验，留作将来扩展锚点）。
    """
    import struct
    return struct.pack("<IHHIB3x", payload_len, msg_class, msg_code,
                       request_id, data_type)


def decode_header(buf):
    """解 16 字节帧头，返回 (payloadLen, msgClass, msgCode, requestId, dataType)。

    做与 C 侧 XLinkCodec_decodeHeader 同口径的校验：载荷上限与 dataType 取值。
    校验失败返回 None —— 调用方应判协议违例并断链（绝不继续按该帧头读载荷，
    否则整条字节流从此错位，表现为「连着但业务全乱」）。
    """
    import struct
    if len(buf) < XLINK_HEADER_SIZE:
        return None
    plen, mclass, mcode, rid, dtype = struct.unpack("<IHHIB3x", buf[:XLINK_HEADER_SIZE])
    if plen > XLINK_MAX_PAYLOAD:
        return None
    if dtype not in VALID_DATATYPE:
        return None
    return plen, mclass, mcode, rid, dtype


def encode_hello(capability):
    """Hello/HelloAck 载荷：version u16 + capability u16（小端）。"""
    import struct
    return struct.pack("<HH", XLINK_VERSION, capability)


def decode_hello(payload):
    """解 Hello 载荷，返回 (version, capability)；长度不足返回 None。"""
    import struct
    if len(payload) < 4:
        return None
    return struct.unpack("<HH", payload[:4])


def pack_topic(topic_id):
    """Publish/Subscribe/Unsubscribe 载荷前缀：完整 u32 topicId（小端）。

    msgCode 线上只有 u16 装不下 0x0001NNNN，故完整主题号一律走载荷首 4 字节。
    **解析侧必须以这 4 字节为准**——用 msgCode 补发会把主题号截成 0x00NN，
    客户端按完整号匹配 → 整帧丢弃（C 侧踩过：首帧补发「发了但收不到」）。
    """
    import struct
    return struct.pack("<I", topic_id & 0xFFFFFFFF)
