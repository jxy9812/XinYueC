
/**
 * @file       XhsfLinkProto.h
 * @brief      高速过滤器 XLink 承载协议约定（服务端/客户端共用，无代码）。
 * @details    载荷统一走 XLinkDataType_Bson（XBsonDocument 文档字节），
 *             业务数据由 Src/Industry 的 XVfdCodec / XSolenoidValveCodec
 *             与具体结构互转（键名/键列表口径见各 Codec 头文件）。
 *             登录鉴权直接使用 XLink 内建挑战应答（XLinkServer_setAuthEnabled
 *             + XLinkClient_setCredential），本头只定义命令号/主题号/角色
 *             策略。常量两端共用，改这里即两端同步。
 *
 *             [消息面]
 *               Request  HSF_CMD_VFD_CONTROL   变频器控制（XVfdControlRequest
 *                                              BSON + side 字段；Response = 应答包络）
 *               Request  HSF_CMD_VFD_SNAPSHOT  请求一拍变频器遥测（载荷 {"side":int}；
 *                                              Response = XVfdStatus BSON）
 *               Request  HSF_CMD_AI_SNAPSHOT   请求一拍模拟量遥测（空载荷；
 *                                              Response = AI 快照 BSON）
 *               Publish  HSF_TOPIC_DEVICE_HEALTH 设备运行状态与错误（**事件驱动**：
 *                                              仅状态变化推送 + 客户端首订阅即补发）
 *               Request  HSF_CMD_DEVICE_HEALTH 拉取当前健康快照（断线重连对账）
 *               Request  HSF_CMD_RUN_MODE      查询/设置运行模式（{"mode":int}；
 *                                              无 mode=查询；设置需 root）
 *               Request  HSF_CMD_TEMPHUM_SNAPSHOT 请求一拍温湿度（载荷 {"side":int}；
 *                                              Response = 温湿度快照 BSON）
 *               Request  HSF_CMD_FLOWMETER_SNAPSHOT 请求一拍电磁流量计
 *                                              （载荷 {"side":int}；Response =
 *                                              流量计快照 BSON）
 *               Publish  HSF_TOPIC_VFD_STATUS  变频器遥测周期推送（XVfdStatus
 *                                              BSON + side 字段，载荷首 4 字节
 *                                              为 topicId —— XLink Publish 线格式）
 *               Publish  HSF_TOPIC_AI_STATUS   模拟量遥测周期推送（AI 快照 BSON）
 *               Publish  HSF_TOPIC_TEMPHUM_STATUS 温湿度遥测周期推送（温湿度快照
 *                                              BSON + side 字段）
 *               Publish  HSF_TOPIC_FLOWMETER_STATUS 电磁流量计遥测周期推送
 *                                              （流量计快照 BSON + side 字段）
 *
 *             [两侧寻址] 现场两路独立 485 各管一侧，侧号 HsfSide（0=A，1=B）
 *             随载荷下发；缺省（无 side 键）按 A 侧处理，兼容单侧老客户端。
 *
 *             [应答包络] Response 载荷统一 {"ok":bool, "err":utf8}；
 *             err 仅在 ok=false 时有意义（失败原因，UTF-8 中文）。
 */
#ifndef XHSFLINKPROTO_H
#define XHSFLINKPROTO_H

#include <stdint.h>

/* ==================== 连接 ==================== */

/** @brief 服务端默认监听端口（XLink TCP）。 */
#define HSF_XLINK_DEFAULT_PORT      6100u

/* ==================== 命令号（msgClass=Request/Response 的 msgCode） ==================== */

/** @brief 变频器控制命令（Request 载荷=XVfdControlRequest BSON；需管理角色）。 */
#define HSF_CMD_VFD_CONTROL         0x0101u

/** @brief 变频器遥测快照请求（Request 载荷={"side":int}；Response=XVfdStatus BSON）。 */
#define HSF_CMD_VFD_SNAPSHOT        0x0102u

/** @brief 模拟量遥测快照请求（Request 空载荷；Response=AI 快照 BSON）。 */
#define HSF_CMD_AI_SNAPSHOT         0x0103u

/** @brief 温湿度遥测快照请求（Request 载荷={"side":int}；Response=温湿度快照 BSON）。 */
#define HSF_CMD_TEMPHUM_SNAPSHOT    0x0104u

/**
 * @brief 运行模式：查询 / 设置（载荷 {"mode":int}；无 mode 键=查询）。
 * @details 设置需 root（HSF_ROLE_CONTROL）。应答：{"ok":bool,"mode":int,"auto":bool}。
 *          自动模式下 VFD/数字量/阀/泵控制命令一律被拒。拒绝文案（[2026-11-09
 *          核对] 两端字面逐字核对过，客户端按 err 前缀提示时勿再凭记忆）：
 *            · C 服务端 = "自动运行中：远程控制已被禁用"（HsfServerApp.c
 *              hsfAppControlGate）；
 *            · Python 服务端 = 同文案再带指引后缀
 *              "（现场切换到手动后可用）"（server_py/hsfsrv/app.py）。
 *          [急停闸已两端对齐 2026-11-12] Python 侧在角色门禁之前有**急停
 *          前置闸**（_h_vfd_control 1b：急停回路已配置且无信号 ⇒ 拒
 *          启动/点动/频率/转速四类 op，停机类照放行，未配操作柱不拦）；
 *          C 服务端已同口径实现（HsfServerApp.c hsfAppHandleVfdControl，
 *          三态判定单源 HsfServerAutoMode_estopState），文案逐字同
 *          server_py/hsfsrv/app.py。
 */
#define HSF_CMD_RUN_MODE            0x0105u

/**
 * @brief 设备健康：查询当前全量快照（载荷空；应答=健康快照 BSON）。
 * @details 与订阅推送同构，供客户端按需拉取（断线重连后对账用）。
 */
#define HSF_CMD_DEVICE_HEALTH       0x0107u

/** @brief 电磁流量计遥测快照请求（载荷={"side":int}；Response=流量计快照 BSON）。 */
#define HSF_CMD_FLOWMETER_SNAPSHOT  0x0106u

/**
 * @brief 数字量模块（16DI/16DO）遥测快照请求（载荷={"side":int}；可空）。
 * @details Response = 数字量快照 BSON，键表见 HSF_KEY_DI_* / HSF_KEY_DO_*。
 *          Python 侧同号（hsfsrv/proto.py CMD_DIGITAL_SNAPSHOT）。
 */
#define HSF_CMD_DIGITAL_SNAPSHOT    0x0108u

/**
 * @brief 数字量输出控制（需设备控制权限）。
 * @details [2026-11-09 口径统一（S6 方案 A）] 载荷三种形态，两端口径一致
 *          （与 Python 侧 proto.KEY_DEV/KEY_DO/KEY_ON/KEY_MASK/KEY_VALUES
 *          同名同义，处理逻辑见 server_py/hsfsrv/app.py _h_digital_control）：
 *            · 单点 {"dev":int,"do":int,"on":bool} —— dev=模块号（C 端单站
 *              恒 0；越界拒绝），do=模块内通道号，on=目标值；
 *            · 整组 {"dev":int,"mask":int}（或 {"dev":int,"values":int}，
 *              两键同义、mask 优先）—— bit n = 通道 n 目标值，服务端只写
 *              有变化的点（与 Python write_group 同口径）；
 *            · 旧单点 {"index":int,"on":bool} —— 兼容保留：dev 缺省 0，
 *              index 与 do 同义（老客户端不必升级）。
 *          优先级：mask/values 在场 ⇒ 整组；否则 do/index 在场 ⇒ 单点；
 *          都没有 ⇒ 拒（"控制载荷缺 do 或 mask 字段"，与 Python 同文案）。
 *          Response = {ok, err?, dev, do} —— dev=受理的模块号、do=该模块
 *          **当前 DO 位图**（与 Python extra 回显同键）；C 端另回带 di
 *          （老客户端沿用，Python 端忽略未知键）。
 *          自动模式下与变频器控制同款被拒。
 */
#define HSF_CMD_DIGITAL_CONTROL     0x0109u

/**
 * @brief 电磁阀状态快照请求（空载荷；Response=6 路阀快照 BSON）。
 * @details 键表见 HSF_KEY_VALVE_*；与周期推送同构，供入页/重连对账。
 */
#define HSF_CMD_VALVE_SNAPSHOT      0x0110u

/**
 * @brief 电磁阀控制（载荷 {"index":int,"on":bool}；需管理角色）。
 * @details on=true 开阀、false 关阀。Response 携带最新那一路的快照字段
 *          （v<i>_*），客户端据此即时刷新卡片而不等下一拍推送。
 */
#define HSF_CMD_VALVE_CONTROL       0x0111u

/**
 * @brief 浊度仪遥测快照请求（载荷空；Response = 两台浊度合并 BSON）。
 * @details 与 Python 侧 proto.CMD_TURBIDITY_SNAPSHOT 同号。键表见 HSF_KEY_TURB_*。
 *          只读设备——浊度仪无控制面（标定/清洗都在仪表面板上做）。
 */
#define HSF_CMD_TURBIDITY_SNAPSHOT  0x0112u

/**
 * @brief 进水泵快照请求（载荷空；Response = 泵状态 BSON）。
 * @details 与 Python 侧 proto.CMD_PUMP_SNAPSHOT 同号。键表见 HSF_KEY_PUMP_*。
 *          泵只有输出没有反馈，快照表达的是**命令状态**（见头文件泵键说明）。
 */
#define HSF_CMD_PUMP_SNAPSHOT       0x0113u

/**
 * @brief 进水泵开关（载荷 {"index":int,"on":bool}；需 root + 手动模式）。
 * @details 与 Python 侧 proto.CMD_PUMP_CONTROL 同号。Response = 应答包络 +
 *          泵快照键（与推送同一套键，客户端复用一套解析）。
 */
#define HSF_CMD_PUMP_CONTROL        0x0114u

/**
 * @brief 自动运行启停（载荷 {"op":int}；需 root；启动还须已处自动模式）。
 * @details 与 Python 侧 proto.CMD_AUTO_CONTROL 同号。
 *          [op 操作字（HSF_AUTO_OP_*；缺省/兼容口径见下）]
 *            op=1 启动    —— 授权态（自动模式）才放行；可带
 *                            HSF_KEY_AUTO_MODE 指定本轮模式 id（缺省沿用
 *                            粘性的上次模式，2026-11-11 三模式序列）；
 *            op=2 停止    —— 永远放行（停机类动作不被任何闸门挡）；
 *            op=3 急停    —— 永远放行，锁存：复位前拒绝一切启动；
 *            op=4 复位    —— 解除急停锁存+报警锁存（回到停止态，**不是**
 *                            重新启动）。
 *          [兼容] 老载荷 {"on":bool} 仍然受理（true≈op1 / false≈op2）——
 *          已部署客户端不必升级；op 键存在时优先生效。
 *          [与 HSF_CMD_RUN_MODE 的分工——⚠ 是两件事]
 *            RUN_MODE(mode=1) → **授权**自动（远程控制被禁），控制器仍停；
 *            AUTO_CONTROL(op=1) → 人真正按下"开始自动运行"。
 *          把"切模式"和"启动运行"合成一个动作是危险的：操作员只想切模式，
 *          设备就立刻被自动逻辑驱动（现场反馈：默认应该是停止状态）。
 *          [急停的边界] 服务端急停停**自动控制器**并全停受控设备（不再
 *          发起新动作）；设备级急停（切断动力）是硬件链职责，软件不冒充。
 *          Response = {ok, err?, mode, auto, autoRunning, autoMode,
 *          autoPhase, autoFault, autoRunMs}（成功与拒绝都带全量状态键，控制器
 *          真实状态回显；三键见 HSF_KEY_AUTO_MODE/PHASE/FAULT，累计运行时长
 *          见 HSF_KEY_AUTO_RUN_MS）。
 */
#define HSF_CMD_AUTO_CONTROL        0x0115u

/**
 * @brief 历史分页查询（载荷 {offset:int, limit:int, beforeTs?:int,
 *                            loTs?:int, hiTs?:int}）。
 * @details 与 Python 侧 proto.CMD_HISTORY_PAGE 同号。**只读数据，不需要
 *          root**（看历史不是控制面动作）。
 *          [窗口锚点 beforeTs] 客户端首屏把自己的"现在"发上来，翻页时
 *          原样回传 ⇒ 整段分页钉在同一批数据上。否则库在持续入库
 *          （5s 一行），翻到第 2 页时新行已顶进来，offset 整体偏移 ⇒
 *          相邻两页出现重复行、旧行被跳过。
 *          [时间单位] 全部是 **epoch 毫秒**（墙钟；不是 monotonic）。
 *          Response = {ok, total, offset, limit, cols, rows, dbRows,
 *          latestTs, earliestTs, windowStartTs, windowEndTs}：
 *          cols 是列名数组，rows 是**原始值**数组（每行一个数组，NULL 列
 *          发 BSON null），显示格式化在客户端做（与服务端口径一致）。
 */
#define HSF_CMD_HISTORY_PAGE        0x0118u

/**
 * @brief 远端配置读取（载荷空；**任何角色都可读**，只读回显不涉密）。
 * @details 与 Python 侧 proto.CMD_CONFIG_GET 同号。应答：
 *          {ok, collect:{…}, storage:{…}, login:{…}, auto:{modes:{…}},
 *           storageDbPath, storageStats}
 *          · collect —— 采集节（各设备开关 + 轮询周期）；
 *          · storage —— 落盘节（开关/路径/采样周期/上限/策略/保留份数）；
 *          · login —— 登录/账户策略节（匿名/同账并发/会话上限）；
 *          · auto —— 自动模式配置节（三模式设备清单 + 搅拌电机参数，
 *                    键形见 HSF_CFG_SECTION_AUTO）；
 *          · storageDbPath —— 实际库文件路径；
 *          · storageStats —— 容量实况（usedBytes/contentBytes/maxMb/rows…）。
 *          键名与 Python proto.CFGK_* 完全一致 ⇒ 两端客户端可互换。
 */
#define HSF_CMD_CONFIG_GET          0x0116u

/**
 * @brief 远端配置写入（载荷 {section:"collect"|"storage", …键}；**需 root**）。
 * @details 与 Python 侧 proto.CMD_CONFIG_SET 同号。[为什么 root 但不看自动
 *          模式闸] 改配置不动任何输出点，不属"控制"；自动运行中允许调采集
 *          频率/开关（监视不受模式限制）。
 *          [生效时机 2026-11-13 订正] 采集节 8 开关 + 8 周期键在 C 端
 *          **写入即运行期生效**（HsfServerApp.c 0x0117 → 立即调
 *          HsfServerIo_applyCollectConfig；旧口径「采集节只落 INI、重启
 *          生效」已于 2026-11-10 根修废弃，见本表 251 行起的开关注释与
 *          HsfServerApp.c hsfAppHandleConfigSet 头注）；落盘节 enabled/
 *          sample_ms 立即生效、path 落盘下次启动换库；登录节立即生效并
 *          落盘；auto 节立即生效并逐模式落盘。与 Python 端口径一致。
 */
#define HSF_CMD_CONFIG_SET          0x0117u

/**
 * @brief 运行日志分页查询（载荷 {limit:int, offset:int, beforeTs?:int,
 *                            loTs?:int, hiTs?:int, category?:utf8, kw?:utf8}）。
 * @details [2026-11-09 新增] **两端都已实现**（server_py `_h_log_page`；
 *          2026-11-13 实测应答键集逐键一致——旧注「Python 侧暂无同号
 *          命令」已过时，勿再照抄）。键名风格刻意照抄 0x0118
 *          HISTORY_PAGE（limit/offset/beforeTs/loTs/hiTs/kw 与
 *          HSF_KEY_HIST_* 同字面）。只读数据，权限 ViewTelemetry（读面
 *          缺省闸）。
 *          [窗口锚点] beforeTs/loTs/hiTs 语义与 0x0118 完全一致（epoch
 *          毫秒；上界 = min(hiTs, beforeTs)，缺省=现在）。
 *          [category] 类别过滤（精确匹配；服务端入库口径：conn/ctrl/
 *          alarm/auto/auth，见 HsfServerStore insertLog）；空/缺省=全部。
 *          [kw] 关键字下推服务端（text+category 列 LIKE 匹配，ESCAPE
 *          转义，与 0x0118 的 kw 同口径——总数与页内容共用同一条 WHERE）。
 *          Response = {ok, rows:[{ts,category,text}…], total, count,
 *          offset, limit}：rows 每行一个**对象**（区别于 0x0118 的值数组），
 *          ts=epoch 毫秒（int64）、category/text=utf8；total=本窗口命中
 *          总行数、count=本页实际行数；offset/limit 原样回显（客户端在途
 *          应答归属判定用，与 0x0118 同机制）。
 */
#define HSF_CMD_LOG_PAGE            0x0119u

/**
 * @brief 变频器参数读写（载荷 {"op":int, "values"?:{…}}）。
 * @details [2026-11-18 新增，与 Python 侧 proto.CMD_VFD_PARAMS 同号]
 *          **C 端暂缓实现**（服务端与客户端都还没接；先把协议号占住，
 *          防他号复用造成新旧端错配）。语义与键名以 Python 侧
 *          server_py/hsfsrv/proto.py 的「变频器参数读写（0x011B）」节为
 *          单一事实源，三端（client_py/webui_py/C）实现时照抄。
 *          [请求] op=0 读整组参数（PARAM_DEFS 全部条目）；
 *                 op=1 写若干项，values 键必带——BSON 文档键只能是
 *                 cstring，地址以**十进制字符串**作键（"61441"=0xF101），
 *                 值 = raw int32。
 *          [应答] {ok, err?, params:[{code,label,addr,raw,value,unit,
 *                 writable,runLocked,applied?}], vfdFaulted, runState}。
 *                 params[].value 一律来自**驱动器回读**（写后重新读，绝不
 *                 把提交值当成功值）；applied 仅写操作项携带（回读值 ==
 *                 写入值才算）。
 *          [权限] 读=登录即可（ViewTelemetry）；写=管理员（AccountAdmin，
 *                 照 0x0117 同款闸）。
 *          [RunLocked] 0x3000 运行状态=1/2（运行中）⇒ 拒写（不发总线写），
 *                 文案与 Python 侧 VFD_PARAMS_ERR_RUN_LOCKED 同字面：
 *                 「变频器运行中禁止写参数（请先停止）」。
 *          [参数集第一期] P1 电机铭牌组 0xF100~0xF105（P1.00~P1.05），
 *                 标度/量程见 docs/M512_511_512_513寄存器映射表.md §9.5
 *                 与 XVfdM512.c s_m512Params[]（勿编数值）。
 */
/* HSF_CMD_ALARM_PAGE 0x011Au —— 报警历史分页（2026-11-17 Python 端
 * 先行落地：请求/应答键集以 server_py/hsfsrv/proto.py 的
 * CMD_ALARM_PAGE 段为单一事实源（ts/kind/source/text/dev 行形状，
 * 与 0x0118/0x0119 同形）。[C 端暂缓实现——占号防新旧端错配；
 * 未实现对 0x011A 请求回「未知命令」否定包络，客户端/web 端
 * fail-open 回落本地。2026-11-18 协议一致性评审补占位。] */
#define HSF_CMD_VFD_PARAMS          0x011Bu

/* HSF_CMD_CAMERA_FRAME 0x011Cu —— 相机画面帧（2026-11-19 新增）。
 * 用途：客户端向服务端**请求一帧相机画面**（如「拍张高清的」）。
 * 与 TOPIC_CAMERA_FRAME 的区别：主题是**服务端主动推**的周期帧，
 * 本命令是**客户端按需拉**的单帧（应答走 BSON：帧宽/高/字节数/时间戳，
 * 画面本体走分片主题，两条路径共用同一分片格式）。
 *
 * [为什么画面要分片] XLink 单帧载荷上限 16KB（XLink_config.h 的
 * XLINK_MAX_PAYLOAD）⇒ 一张 704x704 的 JPEG（实测 41KB）塞不进单帧，
 * 超限会让客户端 decode_header 返回 None ⇒ **整会话断链**。
 * ⇒ 服务端把一帧切成 <= HSF_CAM_CHUNK_MAX 的片，逐片推 TOPIC_CAMERA_FRAME。
 *
 * [采集侧] 服务端用自研 RTSP 客户端拉相机（**只 SETUP 视频轨**：本相机的
 * SDP 还有音频轨与 application/TP-LINK 轨，GStreamer 的 rtspsrc 会逐条
 * SETUP 导致本相机收不到 RTP）。
 * [两种载荷] transport=jpeg（旧路）：gst 硬解→软编 JPEG，flags 无 ES 位，
 * 客户端 QImage.fromData 直接贴；transport=stream（2026-11-19 架构转向，
 * **缺省**）：相机 H.264/H.265 子码流**不解码直接转发**（NAL 为"帧"、
 * flags 带 ES 位），解码在客户端（桌面 PyAV / 浏览器 WebCodecs）⇒
 * 服务端不再解/编画面（gst 子进程整个不启），CPU 从 ~90% 单核归零，
 * 帧率从 2fps 上到相机自身的 20fps。见 server_py/hsfsrv/camera.py。
 */
#define HSF_CMD_CAMERA_FRAME        0x011Cu

/* ---- 相机画面分片格式（客户端与服务端逐值一致，勿单端改） ----
 * 帧负载 = topicId(4B，XLink 既有规则) + 片头(16B) + 片数据。
 * 片头（小端，16 字节）：
 *   u16 magic     = 0x4341 ('CA')   防错帧
 *   u32 frameId   帧序号（同一帧所有片相同；ES 模式 = NAL 序号）
 *   u16 seq       片序号（从 0 开始）
 *   u16 total     本帧总片数
 *   u16 width     图像宽（ES 模式 = 0，实际尺寸客户端解码后自知）
 *   u16 height    图像高（ES 模式 = 0）
 *   u16 flags     bit0=首片, bit1=末片, bit2=载荷是编码流 NAL（ES 直传），
 *                 bit3=编码流是 H.265（bit2=0 时恒 0 = JPEG）
 */
#define HSF_CAM_FRAME_MAGIC         0x4341u
#define HSF_CAM_FRAME_HDR_LEN       16u
/*: 单片数据上限：XLink 16KB 减去 topicId(4) 与片头(16)，留余量。 */
#define HSF_CAM_CHUNK_MAX           12288u
#define HSF_CAM_FRAME_FLAG_FIRST    0x0001u
#define HSF_CAM_FRAME_FLAG_LAST     0x0002u
#define HSF_CAM_FRAME_FLAG_ES       0x0004u
#define HSF_CAM_FRAME_FLAG_H265     0x0008u

/* ---- 远端配置键（与 Python 侧 proto.CFGK_* 同名） ---- */

/* 采集节：设备开关。
 * [2026-11-11 两端同口径] 这 8 个开关 C 端**运行期消费**（不再是只落 INI 的
 * 死键）：HsfServerIo_applyCollectConfig 里 485 三台（变频器/温湿度/流量计）
 * 停用 = 该从站最小发送间隔顶天文数字；模拟量/数字量（各独占一个 TCP Hub）
 * 停用 = 设备轮询间隔 0（XModbusHub 口径：0=该设备不轮询）。与 Python
 * 服务端 app.py start_polling 的 enable_* 同语义（远程改后下一拍生效）。
 * 缺键回落**装配事实**（该路/该站装了就缺省开，模拟模式强制的路也算），
 * 不再回落编译期 HSF_BUS_B_ENABLED=0 把 sim/Windows 树的设备"缺省停采"。 */
#define HSF_CFGK_VFD_ENABLED        "vfdEnabled"
#define HSF_CFGK_TEMPHUM_ENABLED    "temphumEnabled"
#define HSF_CFGK_FLOWMETER_ENABLED  "flowmeterEnabled"
#define HSF_CFGK_TURBIDITY_ENABLED  "turbidityEnabled"
/* [逐台开关 2026-11-10] 两台浊度仪是两台**独立设备**（站1/站3，型号与
 * 字节序都不同）：现场可能只装一台、或只停采其中一台做检修。老的
 * `turbidityEnabled` 保留为**两台共同缺省**（旧配置/旧客户端只发它时
 * 两台都照它跑，向后兼容）。回落链：
 *   turbidityNEnabled → turbidityEnabled → 装配事实（路 B 装了就开）。 */
#define HSF_CFGK_TURBIDITY1_ENABLED "turbidity1Enabled"  /**< 进水浊度仪（站1）。 */
#define HSF_CFGK_TURBIDITY2_ENABLED "turbidity2Enabled"  /**< 出水浊度仪（站3）。 */
#define HSF_CFGK_ANALOG_ENABLED     "analogEnabled"
#define HSF_CFGK_DIGITAL_ENABLED    "digitalEnabled"

/* 采集节：轮询周期（毫秒）。
 * [2026-11-10 逐设备可设] 现场是**两台独立浊度仪 + 一台流量计**，采集周期
 * 各自不同（站1 有 200ms 发帧前静默期、站3 没有；流量计 49 字节长帧最慢）
 * ⇒ 新增三个键分别设置。老的 `turbidityPollMs` 保留为**两台浊度的共同缺省**
 * （旧配置/旧客户端只发它时两台照它跑，向后兼容）。
 * [为什么流量计原先没有键] 早期 C 端流量计跟随温湿度周期（Python 同款），
 * 现场要求单列——本轮补 `flowmeterPollMs`。 */
#define HSF_CFGK_VFD_POLL_MS        "vfdPollMs"
#define HSF_CFGK_TEMPHUM_POLL_MS    "temphumPollMs"
#define HSF_CFGK_TURBIDITY_POLL_MS  "turbidityPollMs"   /**< 两台浊度的缺省（兼容键）。 */
#define HSF_CFGK_TURBIDITY1_POLL_MS "turbidity1PollMs"  /**< 进水浊度仪（站1）。 */
#define HSF_CFGK_TURBIDITY2_POLL_MS "turbidity2PollMs"  /**< 出水浊度仪（站3）。 */
#define HSF_CFGK_FLOWMETER_POLL_MS  "flowmeterPollMs"   /**< 电磁流量计（站5）。 */
#define HSF_CFGK_ANALOG_POLL_MS     "analogPollMs"
#define HSF_CFGK_DIGITAL_POLL_MS    "digitalPollMs"

/* 落盘节。 */
#define HSF_CFGK_STORAGE_ENABLED    "enabled"
#define HSF_CFGK_STORAGE_PATH       "path"
#define HSF_CFGK_STORAGE_SAMPLE_MS  "sampleMs"
#define HSF_CFGK_STORAGE_MAX_MB     "maxMb"
#define HSF_CFGK_STORAGE_FULL_POLICY "fullPolicy"
#define HSF_CFGK_STORAGE_KEEP_FILES "keepFiles"
/**
 * @brief 历史入库触发方式（storage 节键；2026-11-12 用户定案）。
 * @details 两端同词（proto.py CFGK_STORAGE_HISTORY_TRIGGER 同字面）：
 *   - "always"（缺省）= **持续采集入库**，与自动模式无关（既有行为）；
 *   - "auto" = **仅自动运行时入库**（停机/手动期间不记）。
 *   只影响**落盘**（历史表少掉没在生产时的时段）；遥测采集/界面推送/
 *   设备健康照旧——界面数据不缺。
 *   [fail-closed] SET 收到未知名必须**明确报错**（不能把拼错的键悄悄
 *   变成"一直记"）；配置文件里的非法值回缺省；应答缺键按缺省"持续采集"
 *   （不静默改语义）。
 */
#define HSF_CFGK_STORAGE_HISTORY_TRIGGER "historyTrigger"
#define HSF_HISTORY_TRIGGER_ALWAYS      "always"
#define HSF_HISTORY_TRIGGER_AUTO        "auto"

/**
 * @brief 落盘**入库周期缺省**（毫秒；1 分钟）。
 * @details 2026-11-11 用户定案：历史/报警入库默认 **1 分钟**一档。
 *   - [为什么不再用 5s] 历史是慢变量（趋势/事后排查用），1 分钟一档已经
 *     足够看趋势，却把库体积压到 1/12（现场机器磁盘小，见
 *     HsfServerStore 的容量限额）。
 *   - [为什么放公共头] 服务端缺省、客户端控件初值、Python 侧
 *     StorageConfig.sample_ms 必须**同一个值**；各写一份数字迟早漂移。
 *     Python 对应值见 server_py/hsfsrv/proto.py 的
 *     STORAGE_SAMPLE_MS_DEF（注释互相点名，值必须一致）。
 */
#define HSF_STORAGE_SAMPLE_MS_DEF   60000

/**
 * @brief 落盘**容量上限缺省**（MB；50）。
 * @details 2026-11-11 用户定案：默认封顶 50MB（写满后按 fullPolicy
 *   处理：ring 循环覆盖 / stop 停写 / rotate 分段滚动）。
 *   - 0 仍表示"不限"，但**缺省不再是 0** —— 不封顶会一路写到把盘撑满。
 *   - Python 对应值见 server_py/hsfsrv/proto.py 的 STORAGE_MAX_MB_DEF。
 */
#define HSF_STORAGE_MAX_MB_DEF      50

/* 登录/账户策略节（2026-11-08 新增；与 Python 侧 CFGK_LOGIN_* 同值同名）。
 * 语义见服务端 XLoginPolicy：
 *   - loginAllowAnonymous：未宣告认证的对端是否放行为匿名会话（缺省关）；
 *   - loginAllowConcurrent：同一账户是否允许同时在线多个会话（缺省关，
 *     即 root 单会话；压测/多端围观场景可开）；
 *   - loginMaxSessions：会话总数上限（0=不限；缺省 8）。
 * 写入立即对**新登录**生效并落盘 hsf_login_policy.json，存量会话不受影响。 */
#define HSF_CFGK_LOGIN_ALLOW_ANON   "loginAllowAnonymous"
#define HSF_CFGK_LOGIN_ALLOW_CONCUR "loginAllowConcurrent"
#define HSF_CFGK_LOGIN_MAX_SESSIONS "loginMaxSessions"

/* 应答段/顶层键。 */
#define HSF_CFG_SECTION_KEY         "section"
#define HSF_CFG_SECTION_COLLECT     "collect"
#define HSF_CFG_SECTION_STORAGE     "storage"
#define HSF_CFG_SECTION_LOGIN       "login"
/**
 * @brief 自动模式配置节（CONFIG GET/SET；proto.py:407 CFG_SECTION_AUTO 同字面）。
 * @details 载荷形状与 Python 服务端一致：{"modes":{<模式id>:{"devices":[…],
 *          "stirRpm":int,"stirReverse":bool}}}。模式/设备 id 常量见下方
 *          HSF_AUTO_MODE_* / HSF_AUTO_DEV_*（proto.py:410-433）。
 */
#define HSF_CFG_SECTION_AUTO        "auto"
/**
 * @brief 运行保护配置节（CONFIG GET/SET；proto.py CFG_SECTION_PROTECT 同字面）。
 * @details 设备侧**保护联锁**：进水泵开着、流量计却一直报"空管" ⇒ 到时限
 *          就按配置动作（停设备 / 只报警）。
 *          [为什么单开一节] collect 是"采哪些多快采"、storage 是"落盘"、
 *          auto 是"工艺序列"——保护联锁不属于任何一类 ⇒ 单开 protect 节。
 */
#define HSF_CFG_SECTION_PROTECT     "protect"
/**
 * @brief protect 节键：**进水泵空管超时**（int 毫秒；0 = 关闭该保护）。
 * @details 进水泵开着（DO6=1）且流量计仍报空管，连续这么久 ⇒ 保护动作。
 *          [缺省 = 0（关闭）] 现场实测：板端流量计在**有流量**（3.6 m³/h）时
 *          也一直挂着"空管"报警位 ⇒ 缺省启用 + 时限偏短 ⇒ 每次开泵一分
 *          钟就把线停掉 ⇒ 缺省**不启用**，由现场设好时限再打开。
 *          [读不到 ≠ 空管] 流量计离线/数据不新鲜时**不判定**——拿"没数据"
 *          当"空管"会把整条线停掉。
 */
#define HSF_CFGK_PROTECT_INLET_NOFLOW_TIMEOUT_MS "inletNoFlowTimeoutMs"
/**
 * @brief protect 节键：**超时后是否停止设备**（bool；缺省 true = 停）。
 * @details 现场流量计的"空管"位可能长期挂着（实测板端 3.6 m³/h 时也带空管
 *          报警）⇒ 一律停机会把线停死。给了开关：只报警（先观察）还是
 *          直接停（真断水/仪表坏时保护设备），由现场自己选。
 */
#define HSF_CFGK_PROTECT_INLET_NOFLOW_STOP      "inletNoFlowStop"

/** @brief protect 节缺省（与 Python PROTECT_*_DEF 同值）。
 *  @note  超时缺省 **0 = 关闭该保护**（现场流量计的空管位可能长期挂着 ⇒
 *        缺省启用会"每次开泵一分钟就停线"，见 HSF_CFGK_PROTECT_* 注记）。 */
#define HSF_PROTECT_INLET_NOFLOW_TIMEOUT_MS_DEF 0
#define HSF_PROTECT_INLET_NOFLOW_TIMEOUT_MS_MIN 0
#define HSF_PROTECT_INLET_NOFLOW_TIMEOUT_MS_MAX 3600000
#define HSF_PROTECT_INLET_NOFLOW_STOP_DEF      true
/**
 * @brief protect 节键：**压差过大保护**是否启用（bool；缺省 false）。
 * @details 压差（模拟量通道 0 换算出的 MPa）连续超过 pressHighLimitMpa
 *          达 2 秒 ⇒ 触发（滤芯堵塞 ⇒ 泵憋压，继续跑会伤设备）。
 *          压差上限与现场工艺强相关 ⇒ 必须由现场自己定阈值并决定开不开。
 */
#define HSF_CFGK_PROTECT_PRESS_HIGH_ENABLED   "pressHighEnabled"
/** @brief protect 节键：**压差上限**（double；MPa；缺省 0.8）。 */
#define HSF_CFGK_PROTECT_PRESS_HIGH_LIMIT_MPA  "pressHighLimitMpa"
/** @brief protect 节键：压差过大触发后是否**停止设备**（bool；缺省 true）。 */
#define HSF_CFGK_PROTECT_PRESS_HIGH_STOP      "pressHighStop"
/** @brief protect 节缺省（压差上限 0.8 MPa = 正常运行约 0.5 MPa 的 1.6 倍）。 */
#define HSF_PROTECT_PRESS_HIGH_LIMIT_MPA_DEF  0.8
#define HSF_PROTECT_PRESS_HIGH_LIMIT_MPA_MIN  0.0
#define HSF_PROTECT_PRESS_HIGH_LIMIT_MPA_MAX  10.0
#define HSF_PROTECT_PRESS_HIGH_ENABLED_DEF    false
#define HSF_PROTECT_PRESS_HIGH_STOP_DEF      true
/** @brief 压差过大触发前的持续时长（毫秒；避开启泵水锤等尖峰）。 */
#define HSF_PROTECT_PRESS_HIGH_DEBOUNCE_MS    2000
/**
 * @brief 自动循环（组合模式「自动」）配置子节（auto 节内的 "cycle"）。
 * @details 键名与 Python 侧 proto.py:588-622 逐值同步：
 *          {"enabled":bool,"pressThreshold":double,"pressCompare":"gt"|"lt",
 *           "timerFallback":bool,"timerMinutes":int,"backwashMinutes":int,
 *           "rinseMinutes":int}
 *          [与 modes 平级、同一份 auto 配置节] 客户端把「自动模式配置」与
 *          「自动循环配置」合成一张卡、一次提交（用户 2026-11-12 定案）。
 */
#define HSF_CFGK_AUTO_CYCLE                 "cycle"
#define HSF_CFGK_AUTO_CYCLE_ENABLED         "enabled"
#define HSF_CFGK_AUTO_CYCLE_PRESS_THRESHOLD "pressThreshold"
#define HSF_CFGK_AUTO_CYCLE_PRESS_COMPARE   "pressCompare"
#define HSF_CFGK_AUTO_CYCLE_TIMER_FALLBACK  "timerFallback"
#define HSF_CFGK_AUTO_CYCLE_TIMER_MINUTES   "timerMinutes"
#define HSF_CFGK_AUTO_CYCLE_BACKWASH_MINUTES "backwashMinutes"
#define HSF_CFGK_AUTO_CYCLE_RINSE_MINUTES   "rinseMinutes"
/**
 * @brief 按键触点/去抖配置子节（auto 节内的 "buttons"；2026-11-13·C 端扩展）。
 * @details {"debounceMs":int,"normallyClosed":["start_di"|"stop_di"|"reset_di",…]}
 *          ——对齐 Python 的 cfg.button_debounce_ms 与
 *          buttons.items.normally_closed（buttons.py:触点类型由**现场接线**
 *          决定，不是软件常量；缺省 启动/复位常开、停止常闭、去抖 300ms）。
 *          Python 服务端不经 0x0117 收发该子节（它走自己的 cfg 文件）；
 *          C 端 0x0117 SET/GET 与 auto/buttons 落盘键支持它，缺键=缺省。
 */
#define HSF_CFGK_AUTO_BUTTONS               "buttons"
#define HSF_CFGK_AUTO_BUTTONS_DEBOUNCE      "debounceMs"
#define HSF_CFGK_AUTO_BUTTONS_NC            "normallyClosed"

/** @brief 压差比较方向（产水→反洗）：gt=大于阈值切、lt=小于阈值切。 */
#define HSF_AUTO_PRESS_COMPARE_GT           "gt"
#define HSF_AUTO_PRESS_COMPARE_LT           "lt"

/** @brief 自动循环缺省（与 Python AUTO_CYCLE_*_DEF 同值）。 */
#define HSF_AUTO_CYCLE_ENABLED_DEF          true
#define HSF_AUTO_CYCLE_PRESS_THRESHOLD_DEF  0.5    /**< MPa。 */
#define HSF_AUTO_CYCLE_PRESS_COMPARE_DEF    HSF_AUTO_PRESS_COMPARE_GT
#define HSF_AUTO_CYCLE_TIMER_FALLBACK_DEF   false  /**< 定时兜底默认关。 */
#define HSF_AUTO_CYCLE_TIMER_MINUTES_DEF    30
#define HSF_AUTO_CYCLE_BACKWASH_MINUTES_DEF 10
#define HSF_AUTO_CYCLE_RINSE_MINUTES_DEF    10
#define HSF_AUTO_CYCLE_MINUTES_MIN          1
#define HSF_AUTO_CYCLE_MINUTES_MAX          1440
#define HSF_AUTO_CYCLE_PRESS_THRESHOLD_MAX  10.0
#define HSF_CFG_STORAGE_DB_PATH     "storageDbPath"
#define HSF_CFG_STORAGE_STATS       "storageStats"

/* ---- 历史分页键（与 Python 侧 proto.HIST_KEY_* 同名） ---- */

#define HSF_KEY_HIST_OFFSET         "offset"
#define HSF_KEY_HIST_LIMIT          "limit"
#define HSF_KEY_HIST_BEFORE_TS      "beforeTs"
#define HSF_KEY_HIST_LO_TS          "loTs"
#define HSF_KEY_HIST_HI_TS          "hiTs"
#define HSF_KEY_HIST_TOTAL          "total"
#define HSF_KEY_HIST_ROWS           "rows"
#define HSF_KEY_HIST_COLS           "cols"
#define HSF_KEY_HIST_DB_ROWS        "dbRows"
#define HSF_KEY_HIST_LATEST_TS      "latestTs"
#define HSF_KEY_HIST_EARLIEST_TS    "earliestTs"
#define HSF_KEY_HIST_WINDOW_START   "windowStartTs"
#define HSF_KEY_HIST_WINDOW_END     "windowEndTs"
/**
 * @brief 关键字筛选（utf8；下推服务端，与 Python store._keyword_condition 同口径）。
 * @details [为什么下推] 分页在服务端、筛选在客户端时，只能在当前页里搜；
 *          命中行绝大多数在别的页上，界面表现就是"筛选无效"。总数与页
 *          内容必须共用同一条 WHERE。
 */
#define HSF_KEY_HIST_KW             "kw"
/** @brief 关键字比对列下标数组（int32 数组；0..15 = 显示列；缺省=全部列）。 */
#define HSF_KEY_HIST_KW_COLS        "kwCols"
/**
 * @brief 线上列数（`rows[]` 每行的格数；**服务端与客户端共用这一处定义**）。
 * @details 列序见 server/HsfServerStore.h 的 HSF_HISTORY_COLUMNS 注释；
 *          2026-11-10 追加 `water_temp` 后 = 19。
 *          [为什么放在公共头] 服务端按它拼 `cols[]`/`rows[]`，客户端按它
 *          读格数（HsfLinkHistory.c 的 `cell[HSF_HISTORY_WIRE_COLS]`）。
 *          两处各写一个数字的后果：改一端后另一端静默读错列（客户端不报错，
 *          只是整列错位）—— 实锅级风险，故收成单一定义。
 * @note  服务端头 HsfServerStore.h 的 `HSF_HISTORY_COLUMNS` 就是它。
 */
#define HSF_HISTORY_WIRE_COLS       19

/**
 * @brief 显示列数（与服务端显示表达式/客户端表格列一一对应）。
 * @details [2026-11-10 15→16] 新增「水温(℃)」显示列（出水浊度仪 随帧带出的
 *          水温，插在「浊度2(NTU)」之后）。**显示列序与线上列序是两张表**：
 *          线上列（HSF_HISTORY_WIRE_COLS=19）把 water_temp 追加在末尾，
 *          显示列把它放在第 8 位 ⇒ 服务端 DISPLAY_EXPR、C 客户端
 *          kHistoryHeaders、Python 客户端 HistoryPage.COLUMNS 三处同步。
 */
#define HSF_HISTORY_DISPLAY_COLS    16
/**
 * @brief 导出/下载意图标记（bool；缺省 false=普通分页浏览）。
 * @details [为什么要上服务端] "下载数据"是权限点（XAccessPerm_Download），
 *          不能只靠客户端把按钮灰掉——绕过界面直接发帧的人必须被服务端
 *          拒绝。客户端在**导出**时把本键置 true；服务端据此验权限，
 *          普通浏览（false/缺省）按只读面放行。
 */
#define HSF_KEY_HIST_EXPORT         "export"

/** @brief 历史分页：页大小上限（与 Python HISTORY_PAGE_MAX 同值）。 */
#define HSF_HISTORY_PAGE_MAX        50
/** @brief 历史分页：页大小下限。 */
#define HSF_HISTORY_PAGE_MIN        1
/** @brief 历史分页：页大小缺省（与 Python HISTORY_PAGE_DEFAULT 同值）。 */
#define HSF_HISTORY_PAGE_DEFAULT    20

/* ---- 运行日志分页键（HSF_CMD_LOG_PAGE=0x0119；两端都已实现） ----
 * [2026-11-13 订正] 旧注「Python 侧暂无同号命令」已过时：server_py
 * `_h_log_page` 与本端逐键同口径（含 count 补契约）。Python 侧键表在
 * server_py/hsfsrv/proto.py 的 LOG_KEY_*，与这里同字面。
 * limit/offset/beforeTs/loTs/hiTs/kw/rows/total 与 0x0118 的 HSF_KEY_HIST_*
 * **同字面**（0x0118 同风格）——单独定义一套 HSF_KEY_LOG_* 是为了注释可
 * 点名、两端各有一份自洽键表，字面值改任何一个都必须
 * 两处同步（铁律：同号同键）。 */

/** @brief 日志页大小上限（与 HSF_HISTORY_PAGE_MAX 同值）。 */
#define HSF_LOG_PAGE_MAX            50
/** @brief 日志页大小缺省（与 HSF_HISTORY_PAGE_DEFAULT 同值）。 */
#define HSF_LOG_PAGE_DEFAULT        20

#define HSF_KEY_LOG_LIMIT           "limit"    /**< 与 HSF_KEY_HIST_LIMIT 同字面。 */
#define HSF_KEY_LOG_OFFSET          "offset"   /**< 与 HSF_KEY_HIST_OFFSET 同字面。 */
#define HSF_KEY_LOG_BEFORE_TS       "beforeTs" /**< 与 HSF_KEY_HIST_BEFORE_TS 同字面。 */
#define HSF_KEY_LOG_LO_TS           "loTs"     /**< 与 HSF_KEY_HIST_LO_TS 同字面。 */
#define HSF_KEY_LOG_HI_TS           "hiTs"     /**< 与 HSF_KEY_HIST_HI_TS 同字面。 */
/**
 * @brief 类别过滤（utf8；conn/ctrl/alarm/auto/auth/**sys**；空/缺省=全部）。
 * @details [为什么多一个 sys] C 端 logs 表只登记五类定点事件（hsfAppEventLog）；
 *          **Python 服务端**（server_py/hsfsrv/proto.py 的 LOG_CAT_SYS）另收
 *          大量非事件类业务日志（采集失败/健康变化/配置变更/装配保真行…），
 *          统一归 "sys"。服务端按字面直接下推 WHERE（**不做白名单校验**），
 *          故请求 sys 永远不会被拒；C 服务端没有这类行 ⇒ 返回空列表。
 *          两端客户端的类别下拉都已带上「系统」档，字面必须逐字一致
 *          （Python `LogPage.CATEGORY_ITEMS` ↔ 本文件 ↔ C
 *          `HsfDataLog.c` 的 kLogCategoryKeys）。
 */
#define HSF_KEY_LOG_CATEGORY        "category"
#define HSF_KEY_LOG_KW              "kw"       /**< 与 HSF_KEY_HIST_KW 同字面。 */
/** @brief 应答行数组（每元素一个对象 {ts,category,text}）。 */
#define HSF_KEY_LOG_ROWS            "rows"     /**< 与 HSF_KEY_HIST_ROWS 同字面。 */
/** @brief 应答：本窗口命中总行数（分页总数按它算）。 */
#define HSF_KEY_LOG_TOTAL           "total"    /**< 与 HSF_KEY_HIST_TOTAL 同字面。 */
/** @brief 应答：本页实际行数。 */
#define HSF_KEY_LOG_COUNT           "count"
/* 行对象内键（{ts,category,text}；category 与请求过滤键同字面）。 */
#define HSF_KEY_LOG_TS              "ts"       /**< 事件时刻（int64，epoch 毫秒）。 */
#define HSF_KEY_LOG_TEXT            "text"     /**< 事件文本（utf8）。 */

/* ---- 自动运行 op 操作字（HSF_CMD_AUTO_CONTROL 载荷 "op" 键取值） ---- */

/** @brief 启动自动运行（须已处自动模式）。 */
#define HSF_AUTO_OP_START           1
/** @brief 停止自动运行（永远放行）。 */
#define HSF_AUTO_OP_STOP            2
/** @brief 急停（锁存；复位前拒绝启动；永远放行）。 */
#define HSF_AUTO_OP_ESTOP           3
/** @brief 复位（解除急停锁存，回到停止态；不是重新启动）。 */
#define HSF_AUTO_OP_RESET           4
/**
 * @brief 选择自动模式（**只记粘性 + 持久化**；不启动、不动设备、不判启动条件）。
 * @details 与 Python 侧 proto.AUTO_OP_SELECT 同值同义（2026-11-13 板端实锅
 *          补齐）：现场物理启动按钮按「上次选中的模式」启动，粘性只存内存
 *          ⇒ 服务端重启即清空 ⇒ 现场按键被拒「未选择自动模式」。
 *          客户端主界面的**模式下拉**改选即发本 op，使服务端粘性与界面
 *          一致（参考端 bridge.send_auto_select / webui 下拉 change）。
 *          载荷必须带 HSF_KEY_AUTO_MODE（模式 id）。
 */
#define HSF_AUTO_OP_SELECT          5

/* ==================== 变频器快照额定点键（HSF_CMD_VFD_SNAPSHOT 应答） ==================== */

/**
 * @brief 电机额定转速（double，rpm；随 0x0102 快照下发）。
 * @details 与 Python 侧 app.py _h_vfd_snapshot 的 "ratedRpm" 同键同义
 *          （server_py/hsfsrv/app.py）。客户端用它把"转速模式"的输入量程
 *          与换算对齐（hz = rpm / ratedRpm × ratedHz），不必自写一份
 *          1440/50——两份必然漂移。C 服务端取 XVfdDevice_ratedRpm()
 *          （缺省 1440，与 Python DEFAULT_RATED_RPM 同值）。
 */
#define HSF_KEY_VFD_RATED_RPM       "ratedRpm"
/**
 * @brief 电机额定频率（double，Hz；随 0x0102 快照下发）。
 * @details 与 Python 侧 app.py 的 "ratedHz" 同键同义。Python 语义 =
 *          cfg.serial.vfd_rated_hz（缺省 50）= 转速↔频率换算基准；C 服务端
 *          同角色值是 XVfdDevice_maxFrequency()（未读得时按 50 兜底，与
 *          XVfdDevice_rpmToHz 内部基准一致）。
 */
#define HSF_KEY_VFD_RATED_HZ        "ratedHz"

/* ==================== 推送主题（topicId = XLINK_TOPIC_USER_BASE + n） ==================== */

/** @brief 变频器遥测推送主题（载荷=XVfdStatus BSON + side，周期见服务端配置）。 */
#define HSF_TOPIC_VFD_STATUS        0x00010001u

/** @brief 模拟量遥测推送主题（载荷=AI 快照 BSON）。 */
#define HSF_TOPIC_AI_STATUS         0x00010002u

/** @brief 温湿度遥测推送主题（载荷=温湿度快照 BSON + side）。 */
#define HSF_TOPIC_TEMPHUM_STATUS    0x00010003u

/** @brief 电磁流量计遥测推送主题（载荷=流量计快照 BSON + side）。 */
#define HSF_TOPIC_FLOWMETER_STATUS  0x00010004u

/**
 * @brief 设备运行状态与错误主题（**事件驱动**：仅状态变化时推送）。
 * @details 与其它主题不同：本主题不是周期推送，而是
 *            - 任一设备健康状态**发生变化**时推送；
 *            - 客户端**首次订阅**时立即补发一份当前全量快照（免等待）。
 *          载荷见 HsfDeviceHealthBundle 的键表（devCount/各设备条目）。
 */
#define HSF_TOPIC_DEVICE_HEALTH     0x00010005u

/**
 * @brief 数字量模块遥测推送主题（载荷=数字量快照 BSON）。
 * @details 周期推送本侧（A 侧=.12 主模块）的 16DI/16DO 位图。
 */
#define HSF_TOPIC_DIGITAL_STATUS    0x00010006u

/** @brief 电磁阀状态推送主题（载荷=6 路阀快照 BSON；周期推送）。 */
#define HSF_TOPIC_VALVE_STATUS      0x00010007u

/**
 * @brief 浊度仪遥测推送主题（载荷=两台浊度合并 BSON；周期推送）。
 * @details 与 Python 侧 proto.TOPIC_TURBIDITY_STATUS 同号。
 *          [为什么两台合成一帧] 它们总是成对显示、成对刷新，分成两个主题
 *          只会让客户端写两遍同样的订阅逻辑；台数由帧里的 count 决定。
 */
#define HSF_TOPIC_TURBIDITY_STATUS  0x00010009u

/**
 * @brief 进水泵状态推送主题（载荷=泵快照 BSON；周期推送）。
 * @details 与 Python 侧 proto.TOPIC_PUMP_STATUS 同号。
 */
#define HSF_TOPIC_PUMP_STATUS       0x0001000Au

/**
 * @brief 自动运行告警推送主题（载荷=单条告警 BSON；**事件驱动**）。
 * @details [为什么单独一个主题] 自动运行的报警（动作失败/设备不可用/
 *          逻辑自定义）与遥测不同：遥测是周期帧，报警是**事件**——发生
 *          才推一次。远端（客户端/运维终端）订阅本主题即可远程监视自动
 *          运行的异常，配合 HSF_CMD_AUTO_CONTROL 完成远程管理闭环。
 *          帧键表复用阀告警键（ac/vi/k/t/at/to）还是专用键？——本主题用
 *          XAutoControlCodec 的告警帧（kind/atMs/text），与阀告警解耦：
 *          两类告警的消费者、展示页、处置动作都不同，共用键表只会让
 *          客户端多一层"先猜类型"的分支。
 */
#define HSF_TOPIC_AUTO_ALARM        0x0001000Bu

/**
 * @brief 相机画面推送主题（载荷 = **RAW 二进制**，不是 BSON）。
 * @details 服务端采集网络相机（RTSP → 板端硬解 → JPEG）后，把一帧 JPEG 切成
 *          <= HSF_CAM_CHUNK_MAX 的片，逐片用 DATATYPE_RAW 推本主题；客户端按
 *          HSF_CAM_FRAME_HDR_LEN 的片头组帧。
 *
 *          [为什么是 RAW 不是 BSON] 两端 bson.py 只实现 0x01/0x02/0x03/0x04/
 *          0x08/0x0A/0x10/0x12，**binary(0x05) 遇未知类型直接 raise** ⇒ 画面
 *          字节不能塞 BSON，只能走协议层的 DATATYPE_RAW。
 *          [为什么必须分片] XLink 单帧上限 16KB，超限 ⇒ 客户端 decode_header
 *          返回 None ⇒ **整会话断链**（不是丢一帧，是断线）。
 *
 *          订阅语义同其它主题：客户端订阅相机页时订阅本主题，服务端**只推给
 *          已订阅的会话**；无人订阅时不产生任何流量。
 */
#define HSF_TOPIC_CAMERA_FRAME      0x0001000Cu

/**
 * @brief 自动运行告警帧键（XAutoControlCodec 口径，一条告警一帧）。
 * @details 与阀告警帧（ac/vi/k/t/at/to）**刻意不同键**：两类告警的消费者、
 *          展示页、处置动作都不同，共用键表只会让客户端多一层"先猜类型"
 *          的分支。类型值与 XAutoControlAlarmKind 逐值一致（宏见下）。
 */
#define HSF_KEY_AUTOALARM_KIND      "kind"  /**< 告警类型（int；HSF_AUTO_ALARM_*）。 */
#define HSF_KEY_AUTOALARM_AT        "atMs"  /**< 发生时刻（int64 单调毫秒）。 */
#define HSF_KEY_AUTOALARM_TEXT      "text"  /**< 告警文字（utf8，给操作员看）。 */
/**
 * @brief 告警帧的**设备类别**键（int；HsfDeviceKind_*；2026-11-15 新增）。
 * @details 缺键 = 老服务端 ⇒ 客户端按"自动运行"处理（不崩、不改老行为）。
 *          带上的意义：流量计告警那一行的"类型"列显示"流量计"而不是
 *          "自动运行"（现场看报警表时设备类别不能撒谎）。
 *          键名与 Python 侧 proto.KEY_AUTOALARM_DEV 同字面。
 */
#define HSF_KEY_AUTOALARM_DEV       "dev"

/** @brief 自动运行告警类型：动作下发失败（与 XAutoControlAlarm_ActionFailed 同值）。 */
#define HSF_AUTO_ALARM_ACTION_FAILED     1
/** @brief 自动运行告警类型：依赖设备不可用（与 XAutoControlAlarm_DeviceUnavailable 同值）。 */
#define HSF_AUTO_ALARM_DEVICE_UNAVAIL    2
/** @brief 自动运行告警类型：逻辑自定义（与 XAutoControlAlarm_Custom 同值）。 */
#define HSF_AUTO_ALARM_CUSTOM            3
/** @brief 自动运行告警类型：急停触发（与 XAutoControlAlarm_EmergencyStop 同值）。 */
#define HSF_AUTO_ALARM_ESTOP             4
/**
 * @brief 自动运行告警类型：模式序列阀动作超时（到位等不到）。
 * @details proto.py:396-399 AUTO_ALARM_VALVE_TIMEOUT 同值（2026-11-11 三模式
 *          序列新增；Python 侧注释预告的「C 端实现时补第 5 号值」即此处）。
 *          XAutoControlAlarmKind 枚举只列到 4——框架对语义值不设限
 *          （raiseAlarm 的 kind 参数允许 Custom 之外的语义值），模式序列
 *          的第 5 号由业务层（HsfServerAutoMode）上报。
 */
#define HSF_AUTO_ALARM_VALVE_TIMEOUT     5
/**
 * @brief 自动运行告警类型：**流量计报警**（上限/下限/空管/系统）。
 * @details proto.py AUTO_ALARM_FLOWMETER 同值（2026-11-15）。
 *          流量计的报警位此前只作为遥测位图下发（不进报警页/alarms 表），
 *          现在按**边沿**推一条事件，落进客户端报警表 + alarms 表；
 *          另含"进水泵开着仍报空管"的保护动作告警。
 */
#define HSF_AUTO_ALARM_FLOWMETER         6
/**
 * @brief 自动运行告警类型：**设备故障**（变频器故障等设备级故障）。
 * @details proto.py AUTO_ALARM_DEVICE_FAULT 同值（2026-11-15 用户定案）。
 *          凡是**进了报警历史表**的故障级告警，都要：锁存 + 自动停机 +
 *          必须手动复位才允许再次启动（手动模式的远程控制同样被拒）。
 */
#define HSF_AUTO_ALARM_DEVICE_FAULT      7
/**
 * @brief 自动运行告警类型：**压差过高**（运行保护的压差过大动作）。
 * @details proto.py AUTO_ALARM_PRESS_HIGH 同值（2026-11-15）。
 */
#define HSF_AUTO_ALARM_PRESS_HIGH         8

/* ---- 自动模式序列：模式/设备 id 与搅拌转速（2026-11-11 三模式） ----
 * [两端同步点] 与 server_py/hsfsrv/proto.py 的 AUTO_MODES/AUTO_MODE_AUTO/
 * AUTO_DEVICES/AUTO_STIR_RPM_* 逐值同步（proto.py:410-438）；客户端
 * client_py/hsfsrv_client/proto.py 同名常量亦同源。 */

/** @brief 自动模式数（产水/反洗/顺洗；顺序＝客户端下拉顺序）。 */
#define HSF_AUTO_MODE_COUNT              3
/** @brief 模式 id：产水（proto.py AUTO_MODES[0]）。 */
#define HSF_AUTO_MODE_ID_PRODUCE         "produce"
/** @brief 模式 id：反洗（proto.py AUTO_MODES[1]）。 */
#define HSF_AUTO_MODE_ID_BACKWASH        "backwash"
/** @brief 模式 id：顺洗（proto.py AUTO_MODES[2]）。 */
#define HSF_AUTO_MODE_ID_RINSE           "rinse"
/** @brief 模式显示名（告警文字/日志用；与 proto.py AUTO_MODES 同序）。 */
#define HSF_AUTO_MODE_NAME_PRODUCE       "产水模式"
#define HSF_AUTO_MODE_NAME_BACKWASH      "反洗模式"
#define HSF_AUTO_MODE_NAME_RINSE         "顺洗模式"
/**
 * @brief 组合模式「自动」：按压差/定时在三个模式间循环（2026-11-12 落地）。
 * @details 循环顺序固定 产水 →（压差达标 或 定时兜底）→ 反洗 →（定时）→
 *          顺洗 →（定时）→ 产水 …直到人按停止。配置在 auto 节的 "cycle"
 *          子节（HSF_CFGK_AUTO_CYCLE*）；三子模式各自的设备清单仍走 modes
 *          （produce/backwash/rinse）。停止/急停记住当前子阶段（再启动从那
 *          一步继续），复位清空记忆（下次从产水开始）。
 */
#define HSF_AUTO_MODE_ID_AUTO            "auto"
/**
 * @brief 逐模式「阀复位」开关（auto 节 modes 下的模式内键；2026-11-12）。
 * @details 与 Python auto_mode_config 同键名：
 *   - resetValvesOnStop：**停止时**是否关阀复位（缺省 true = 保持既有
 *     「停止即全停含阀」）；
 *   - resetValvesOnEstop：**急停时**是否关阀复位（缺省 false = 阀保持
 *     现状，与用户口径「按下急停后要停止所有设备（电动球阀可以不动）」一致；
 *     急停停的是泵与变频器，阀可能停在中间位，叠一条“关”是叠加未知动作）。
 *   [切模式不受这两个开关影响] 「切换模式 ⇒ 关闭所有设备（含阀）」是既有
 *   安全契约，切模式路径显式传 reset=true。
 */
#define HSF_AUTO_MODE_RESET_VALVES_ON_STOP  "resetValvesOnStop"
#define HSF_AUTO_MODE_RESET_VALVES_ON_ESTOP "resetValvesOnEstop"
#define HSF_AUTO_MODE_RESET_VALVES_ON_STOP_DEF  true
#define HSF_AUTO_MODE_RESET_VALVES_ON_ESTOP_DEF false
/**
 * @brief 逐模式「换相策略」（auto 节 modes 下的模式内键；2026-11-14）。
 * @details 阀门切换要时间（真机行程 ~9s），这期间泵怎么办有三种诉求，
 *   **逐泵**可配（现场常见：搅拌泵要保持运行，进水泵可以先停）：
 *   - stirSwitchPolicy：**搅拌泵**（变频器）在换相窗口内怎么处理；
 *   - inletSwitchPolicy：**进水泵**（DO）在换相窗口内怎么处理。
 *   三个取值：
 *   - stopRestart：**保持之前的逻辑**——换相先停泵，阀到位后（泵相）再按
 *     新模式配置启动（缺省 = 既有行为）；
 *   - carry：**保持上一模式的状态**——换相途中该泵不动（运行中就继续
 *     运行、停了就继续停 ⇒ 物理现状即上一模式的状态）；
 *   - direct：**直接切到当前模式的状态**——换相立即按新模式的目标启停该泵
 *     （与阀门切换并行）。
 *   [策略取自哪个模式] 取**即将进入的那个模式**（目标模式）的配置——
 *   「进入本模式时泵怎么处理」；换相完成后一律按当前模式配置收敛。
 *   与 Python proto.AUTO_SWITCH_POLICY_* 逐值同步。
 */
#define HSF_AUTO_MODE_STIR_SWITCH        "stirSwitchPolicy"
#define HSF_AUTO_MODE_INLET_SWITCH       "inletSwitchPolicy"
#define HSF_AUTO_SWITCH_POLICY_STOP_RESTART "stopRestart"
#define HSF_AUTO_SWITCH_POLICY_CARRY       "carry"
#define HSF_AUTO_SWITCH_POLICY_DIRECT      "direct"
#define HSF_AUTO_SWITCH_POLICY_DEF          HSF_AUTO_SWITCH_POLICY_STOP_RESTART
/** @brief 模式内可勾选设备数：valve1..6 + stirPump + inletPump（=8）。 */
#define HSF_AUTO_DEVICE_COUNT            8
/**
 * @brief 阀设备 id 格式（valve1..valve6，下标 0..5 由业务层按 "valve%d"
 *        % (i+1) 生成——proto.py AUTO_DEVICES 同一口径，不逐个宏）。
 */
#define HSF_AUTO_DEVICE_VALVE_FMT        "valve%d"
/** @brief 设备 id：搅拌泵（变频器；proto.py AUTO_DEVICES[6]）。 */
#define HSF_AUTO_DEVICE_ID_STIR_PUMP     "stirPump"
/** @brief 设备 id：进水泵（DO6；proto.py AUTO_DEVICES[7]）。 */
#define HSF_AUTO_DEVICE_ID_INLET_PUMP    "inletPump"

/** @brief 搅拌电机转速下限（rpm；proto.py AUTO_STIR_RPM_MIN 同值）。 */
#define HSF_AUTO_STIR_RPM_MIN            0
/** @brief 搅拌电机转速上限（rpm；铭牌额定点 50Hz≈1440rpm，同 AUTO_STIR_RPM_MAX）。 */
#define HSF_AUTO_STIR_RPM_MAX            1440
/** @brief 搅拌电机转速缺省（rpm；铭牌额定点，同 AUTO_STIR_RPM_DEF）。 */
#define HSF_AUTO_STIR_RPM_DEF            1440

/* ==================== 侧号（两路 485 各管一侧） ==================== */

/** @brief A 侧（路 A 总线）。 */
#define HSF_SIDE_A                  0
/** @brief B 侧（路 B 总线，预留）。 */
#define HSF_SIDE_B                  1

/** @brief 侧号载荷键名（int；缺省按 A 侧）。 */
#define HSF_KEY_SIDE                "side"

/* ==================== 角色策略（XLinkAuthRole） ==================== */

/**
 * @brief 四档角色的权限语义（与 Src/Industry/XAccessControl 的 XPermPolicy 同源）。
 * @details 匿名=只能查看；普通用户=查看+下载；操作者=+设备控制；管理员=全权。
 *          **角色值不单调**（Operator=3 是追加值，Admin=2），故下面**不提供
 *          "最低角色"宏**——服务端一律走 XPermPolicy 权限点判定，禁止
 *          `role >= HSF_ROLE_CONTROL` 这类数值比较。
 *          HSF_ROLE_CONTROL 仅为兼容旧代码保留，新代码请用权限点。
 * @note  控件客户端若需自定义闸，用 HsfLinkClient_can(HSF_PERM_*)。
 */
#define HSF_ROLE_ANONYMOUS          0u   /* XLinkAuthRole_Anonymous */
#define HSF_ROLE_USER               1u   /* XLinkAuthRole_User      */
#define HSF_ROLE_ADMIN              2u   /* XLinkAuthRole_Admin     */
#define HSF_ROLE_OPERATOR           3u   /* XLinkAuthRole_Operator（追加值） */

/** @brief [deprecated] 旧闸值；语义上=权限点 DeviceControl（操作者+）。 */
#define HSF_ROLE_CONTROL            2u

/* ---- 权限位（与 XAccessPerm 同值；客户端/服务端同源口径） ---- */
#define HSF_PERM_VIEW               (1u << 0)  /**< 查看遥测/快照/历史。 */
#define HSF_PERM_DEVICE_CONTROL     (1u << 1)  /**< 设备控制（操作者+）。 */
#define HSF_PERM_MODE_SWITCH        (1u << 2)  /**< 手/自动切换（管理员）。 */
#define HSF_PERM_AUTO_CONTROL       (1u << 3)  /**< 自动运行启停（管理员）。 */
#define HSF_PERM_ACCOUNT_ADMIN      (1u << 4)  /**< 账户/服务端配置（管理员）。 */
#define HSF_PERM_DOWNLOAD           (1u << 5)  /**< 数据下载/导出（普通用户+）。 */
#define HSF_PERM_ALL                (0x3Fu)

/* ==================== 缺省账户（首次启动自动创建） ==================== */

/** @brief 缺省只读账户（查看权限）。 */
#define HSF_DEFAULT_USER_NAME       "admin"
#define HSF_DEFAULT_USER_PASS       "admin"

/** @brief 缺省管理账户（查看+修改权限）。 */
#define HSF_DEFAULT_ROOT_NAME       "root"
#define HSF_DEFAULT_ROOT_PASS       "root"

/* ==================== 点动手持心跳 ==================== */

/**
 * @brief 点动心跳时序（服务端看门狗 + 客户端重发）。
 * @details 点动是**手持式**操作：客户端按住按钮期间周期性重发点动帧，
 *          服务端在帧间隔内保持运行，超时立即停机——链路断开/客户端崩溃
 *          时设备不会失控转动。
 *
 *          [取值依据]
 *            客户端重发 HSF_JOG_REPEAT_MS = 200ms
 *              人感知阈值 ~200ms，按住即转、松手即停的观感要求重发足够密。
 *            服务端超时 HSF_JOG_TIMEOUT_MS = 600ms
 *              = 3 × 重发间隔：容忍连续丢 2 帧仍不断机（现场 485 偶发丢帧），
 *              又不至于人松手后还转很久。
 *          [为什么不能更短] 超时 < 2×重发间隔时，单帧丢失就会误停机，
 *              表现为"按住时一顿一顿"。
 *          [为什么不能更长] 超时 > 1s 时链路断了设备还在转，不安全。
 */
#define HSF_JOG_REPEAT_MS           200u   /**< 客户端点动重发间隔（毫秒）。 */
#define HSF_JOG_TIMEOUT_MS          600u   /**< 服务端点动看门狗超时（毫秒）。 */

/**
 * @brief 点动释放命令（停止点动）。
 * @details 客户端松手时发一次，服务端立刻停（不等看门狗）。
 *          载荷 {"op":JogRelease,"side":int}；与 VFD_CONTROL 同通道。
 * @note 复用 HSF_CMD_VFD_CONTROL，不新增命令号——语义由 op 区分。
 */
#define HSF_OP_JOG_RELEASE          101    /**< 点动释放（自定义 op，避开 XVfdOperation 值域）。 */

/* ==================== 设备运行状态与错误 ==================== */

/**
 * @brief 设备健康状态（跨设备统一口径）。
 * @details 只表达"能不能正常运行"，不表达业务值：
 *            Ok      —— 在线、有数据、无错误
 *            Stale   —— 通讯在但数据过期（超过陈旧阈值）
 *            Offline —— 从站失联 / 未装配 / 无首拍
 *            Fault   —— 设备报告故障（变频器故障码非 0 等）
 *            Warning —— 有告警但可运行（预留）
 */
typedef enum HsfDeviceHealth {
    HsfDeviceHealth_Ok      = 0,
    HsfDeviceHealth_Warning = 1,
    HsfDeviceHealth_Stale   = 2,
    HsfDeviceHealth_Offline = 3,
    HsfDeviceHealth_Fault   = 4
} HsfDeviceHealth;

/**
 * @brief 设备类别（决定客户端展示分组）。
 * @details [2026-11-15 对齐 Python] 原先只有 5 档，Python 侧 proto.py
 *          的 KIND_* 有 8 档（多出数字量/电动球阀/水）⇒ 两端的"设备类别"
 *          编号**不一致** ⇒ 同一台设备在 C 端与 Python 端会被客户端当成
 *          不同类别（告警表的"类型"列、设备的分组图标都对不上）。
 *          ⇒ 这里补齐到 8 档，**数值与 Python 逐值相同**。
 */
typedef enum HsfDeviceKind {
    HsfDeviceKind_Vfd       = 0,   /**< 变频器。 */
    HsfDeviceKind_TempHum   = 1,   /**< 温湿度变送器。 */
    HsfDeviceKind_FlowMeter = 2,   /**< 电磁流量计。 */
    HsfDeviceKind_AnalogIo  = 3,   /**< 模拟量模块。 */
    HsfDeviceKind_Bus       = 4,   /**< 485 总线本身（物理链路）。 */
    HsfDeviceKind_DigitalIo = 5,   /**< 数字量模块（DI/DO）。 */
    HsfDeviceKind_Valve     = 6,   /**< 电动球阀。 */
    HsfDeviceKind_Water     = 7    /**< 水（补水/排污等水路）。 */
} HsfDeviceKind;

/* 健康快照键（Publish/Response 载荷） */
#define HSF_KEY_DEV_COUNT       "devCount"    /**< 设备条目数（int）。 */
#define HSF_KEY_DEV_NAME        "name"        /**< 设备显示名（utf8）。 */
#define HSF_KEY_DEV_KIND        "kind"        /**< 设备类别（int，HsfDeviceKind）。 */
#define HSF_KEY_DEV_SIDE        "side"        /**< 所在侧（int，HsfSide）。 */
#define HSF_KEY_DEV_HEALTH      "health"      /**< 健康状态（int，HsfDeviceHealth）。 */
#define HSF_KEY_DEV_ERROR       "error"       /**< 错误码/故障码（int；0=无）。 */
#define HSF_KEY_DEV_ERROR_TEXT  "errorText"   /**< 错误说明（utf8，可空）。 */
#define HSF_KEY_DEV_ONLINE      "online"      /**< 通讯在线（bool）。 */
#define HSF_KEY_DEV_SEQ         "seq"         /**< 变化序号（int；单调递增，客户端据此判新旧）。 */
#define HSF_KEY_DEV_TS          "ts"          /**< 生成时刻（int64 单调毫秒）。 */

/* ---- 设备类别补充（与 Python 侧 proto.KIND_* 逐值一致） ---- */

#ifndef HSF_DEVICE_KIND_DIGITAL
#define HSF_DEVICE_KIND_DIGITAL     5   /**< 数字量模块（16DI/16DO）。 */
#endif
#ifndef HSF_DEVICE_KIND_VALVE
#define HSF_DEVICE_KIND_VALVE       6   /**< 电磁阀组。 */
#endif
#ifndef HSF_DEVICE_KIND_WATER
/**
 * @brief 水质仪表（浊度仪等）。
 * @note  [实锅 2026-11-05] 浊度仪初版复用了 HsfDeviceKind_TempHum（1），
 *        首页"类型"列把两台浊度仪显示成"温湿度" —— 数据正确但类别完全
 *        误导（现场会以为那是电箱里的温湿度变送器）。类别必须表达"这是
 *        什么设备"，复用一个不相关的值等于在界面上撒谎。
 */
#define HSF_DEVICE_KIND_WATER       7
#endif

/* ==================== 数字量模块（32DI/32DO） ==================== */

/**
 * @brief 数字量通道数**上限**（客户端与服务端共用的编译期数组容量）。
 * @note  [2026-11-05 现场 32 点] 原值 16。现场两台 MT3A-IO1632 经 .12 聚合
 *        对外表现为 32DI/32DO（.13 的 16 点映射到 .12 的上半区 bit16..31），
 *        故容量放到 32。
 *
 *        这是**数组容量**，不是实际点数：实际点数恒由服务端帧里的 count 键
 *        给出，客户端按 count 显示（可以少于 32）。把它当成"实际点数"写死
 *        会在少点位时截断——Python 模拟器刻意把合成信号放在 bit16..31，
 *        就是为了让这类截断立刻暴露（实测：模拟器发 32 点、客户端只画 16）。
 */
#define HSF_DIGITAL_CHANNELS        32

/** @brief 模块下标（多模块时区分；当前 A 侧单模块恒 0）。 */
#define HSF_KEY_DIG_DEV             "dev"
/** @brief DI 位图（int；bit n = 通道 n，1=通）。 */
#define HSF_KEY_DIG_DI              "di"
/** @brief DO 位图（int；bit n = 通道 n，1=通）。 */
#define HSF_KEY_DIG_DO              "do"
/** @brief 本模块点数（int；DI/DO 同名路数）。 */
#define HSF_KEY_DIG_COUNT           "count"
/** @brief 通道输出控制载荷：通道下标（int；旧口径，与 HSF_KEY_DIG_DO 同义保留）。 */
#define HSF_KEY_DIG_INDEX           "index"
/** @brief 通道输出控制载荷：目标值（bool，true=通电）。 */
#define HSF_KEY_DIG_ON              "on"
/**
 * @brief 整组写载荷：目标位图（int；bit n = 通道 n 目标值）。
 * @details [2026-11-09 S6 口径统一] 与 Python proto.KEY_MASK 同名同义；
 *          mask 与 values 两键同义时 mask 优先（Python 同序）。整组写时
 *          服务端只写有变化的点。命令号/形态说明见 HSF_CMD_DIGITAL_CONTROL。
 */
#define HSF_KEY_DIG_MASK            "mask"
/** @brief 整组写载荷别名键（与 HSF_KEY_DIG_MASK 同义；Python KEY_VALUES 同名）。 */
#define HSF_KEY_DIG_VALUES          "values"
/**
 * @brief 控制载荷：模块号（int；缺省 0；与 Python proto.KEY_DEV 同名同义）。
 * @details C 服务端单站部署恒收 0；越界拒绝文案与 Python 一致
 *          （"数字量模块号越界（0~N）"）。
 */
/* HSF_KEY_DIG_DEV（"dev"）已在上方数字量快照键中定义，此处不重复。 */

/**
 * @brief 通道名键（**全量快照专用**；格式 "din<通道>"）。
 * @details 服务端是通道名的唯一事实源（名字写在 HsfServerConfig.h 的宏里）。
 *          客户端**首次连接拉一次全量**拿到它，之后只收状态/数值增量；
 *          名字变化时服务端**主动下发**一个只含名字键的快照（见
 *          HSF_KEY_NAME_FULL 语义），客户端按"有名字键就更新名字"处理。
 */
#define HSF_KEY_DIG_DI_NAME_FMT     "din%d"   /**< DI 通道 n 的名字（utf8）。 */
#define HSF_KEY_DIG_DO_NAME_FMT     "don%d"   /**< DO 通道 n 的名字（utf8）。 */

/**
 * @brief "本帧是否全量快照"标志（bool）。
 * @details true ⇒ 载荷含全部通道名 + 全部状态（客户端据此重建点表）；
 *          false/缺省 ⇒ 只有状态，客户端沿用已缓存的名字。
 *          [为什么需要这个键] 增量帧不带名字，客户端若靠"有名字键"猜测
 *          会漏判；显式标志让两条路径完全可区分。
 */
#define HSF_KEY_FULL                "full"

/* ==================== 模拟量输入 ==================== */

/** @brief 模拟量通道数上限（中盛 8 路 4-20mA 模块）。 */
#define HSF_ANALOG_CHANNELS         8

/** @brief 通道数（int）。 */
#define HSF_KEY_AI_COUNT            "n"
/** @brief 有效位掩码（int；bit i=通道 i 有效）。 */
#define HSF_KEY_AI_VALIDMASK        "v"
/** @brief 通道 i 原始寄存器值（int）。 */
#define HSF_KEY_AI_RAW_FMT          "r%d"
/** @brief 通道 i 工程值（微安定点，int）。 */
#define HSF_KEY_AI_UA_FMT           "u%d"
/** @brief 通道 i 的名字（utf8；**全量快照专用**）。 */
#define HSF_KEY_AI_NAME_FMT         "an%d"
/**
 * @brief 通道 i 的**工程量**（定点整数：值 ×1000；如 0.499MPa ⇒ 499）。
 * @details [与 Python 侧同键同义] Python server_py 的 analog 帧用 e{i}/
 *          eu{i}/en{i}/ew{i} 四键表达"标定过的通道"：换算值、单位、通道名、
 *          越限说明。跨端对齐的关键是**键字面一致**，故本端同用。
 *          换算在服务端做（量程是现场标定参数，与接线同性质）。
 */
#define HSF_KEY_AI_ENG_FMT          "e%d"
/** @brief 通道 i 的工程量单位（utf8；如 "MPa"）。 */
#define HSF_KEY_AI_ENG_UNIT_FMT     "eu%d"
/** @brief 通道 i 的标定名称（utf8；如 "压差计"；仅有标定的通道才有）。 */
#define HSF_KEY_AI_ENG_NAME_FMT     "en%d"
/** @brief 通道 i 的越限说明（utf8；空=正常，如"低于 4.0mA（负压）"）。 */
#define HSF_KEY_AI_ENG_NOTE_FMT     "ew%d"

/* ==================== 电磁阀（6 路，每路 1 DO + 2 DI 反馈） ==================== */

/** @brief 电磁阀路数上限（与本侧阀组表容量一致）。 */
#define HSF_VALVE_COUNT             6

/**
 * @brief 阀位状态（跨端统一口径；与 Python 侧 HsfValveState 逐值一致）。
 * @details 状态**只由两个到位反馈推导**，不看命令回显——写了 1 只代表命令
 *          发出去了，阀有没有真动要靠行程开关说话（工业现场最常见的故障
 *          就是"命令发了、阀卡住了"）。
 */
typedef enum HsfValveState {
    HsfValveState_Unknown = 0,  /**< 状态未知（含无反馈/未配置）。 */
    HsfValveState_Closed  = 1,  /**< 已关（关到位）。 */
    HsfValveState_Open    = 2,  /**< 已开（开到位）。 */
    HsfValveState_Moving  = 3,  /**< 动作中（两个反馈都没到位）。 */
    HsfValveState_Fault   = 4   /**< 故障（双限位矛盾/动作超时）。 */
} HsfValveState;

/* ==================== 浊度仪（两台合并一帧；v{index}_ 前缀） ==================== */

/* [为什么两台合成一帧] 它们总是成对显示、成对刷新，分开两个主题只会让客户端
 * 写两遍同样的订阅逻辑；台数由帧里的 count 决定，将来加第三台也只是 count 变大。 */

/** @brief 浊度仪台数上限（结构上留多台位置；当前 2 台）。
 *  @details 与 Python 侧 proto.HSF_TURBIDITY_COUNT、服务端 HSFServerConfig
 *           的 HSF_TURBIDITY_COUNT 同值；放在公共协议头是**为了让客户端也能
 *           定长开数组**（客户端不引服务端配置头）。
 */
#ifndef HSF_TURBIDITY_COUNT
#define HSF_TURBIDITY_COUNT       2
#endif

/** @brief 帧内台数（顶层，"count"；int）。 */
#define HSF_KEY_TURB_COUNT          "count"
/** @brief 单台字段前缀格式：v<i>_ntu 等（i=台序，从 0 起）。 */
#define HSF_KEY_TURB_PREFIX_FMT     "v%d_%s"
/** @brief 仪器名（utf8；服务端给，客户端不猜"是原水还是出水"）。 */
#define HSF_KEY_TURB_NAME           "name"
/**
 * @brief 浊度值 NTU × 100 的**整数**（int）。
 * @details [为什么发定点整数而不是浮点] 与模拟量工程值同一口径，避免浮点在
 *          BSON 上的精度争议；客户端 ÷100 显示两位小数。
 *          **注意方向**：这里是 NTU×100，而 XTurbidityMeterCodec 的 "ntu" 是
 *          NTU 原值（double）——两者同名但口径不同，是刻意的：
 *            · 设备编解码层（XTurbidityMeterCodec）服务于**进程内/记录回放**，
 *              给的是无损原值；
 *            · 线上协议层（本文件）服务于**跨进程展示**，按 Python 侧既定口径
 *              发定点整数（proto.KEY_TURB_NTU 也是 ×100）。
 *          混用会差 100 倍且不报错，故两处注释互相点名。
 */
#define HSF_KEY_TURB_NTU            "ntu"
/** @brief 32 位原始寄存器位模式（int；排查真相用，不受换算影响）。 */
#define HSF_KEY_TURB_RAW            "raw"
/** @brief 该台是否在线（bool；已读到且未陈旧）。 */
#define HSF_KEY_TURB_ONLINE         "online"
/**
 * @brief 该台水温 ℃ × 100 的**整数**（int）。
 * @details [2026-11-10 新增] 只有**带温度的机型**才有（WZT-701A 站1 无
 *          温度；ZHEYI-5100ZDY 站3 一帧 0x0000×4 同刻带出浊度+温度）。
 *          口径与 NTU 一样走定点整数（客户端 ÷100 显示）。
 * @note  **缺键 = 没有温度**（不是 0℃）：机型不带温度时服务端压根不给这个
 *        键，客户端据此显示"--"，不能显示 0℃——0℃ 会被当成真实读数
 *        （与 2026-11-10 同批修的「温度缺值当 0」是同一类坑）。
 *        与 Python 侧 proto.KEY_TURB_TEMP 同名同义。
 */
#define HSF_KEY_TURB_TEMP           "temp"

/* ==================== 进水泵（1 台；只有输出、无反馈） ==================== */

/**
 * @brief 进水泵台数上限（结构上留多台位置；当前 1 台）。
 * @details 与 Python 侧 proto.HSF_PUMP_COUNT 逐值一致。
 */
#ifndef HSF_PUMP_COUNT
#define HSF_PUMP_COUNT              1
#endif

/** @brief 泵台数（快照顶层键；与阀/浊度同键名 "count"）。 */
#define HSF_KEY_PUMP_COUNT          "count"

/**
 * @brief [泵与阀的本质区别] 泵没有行程反馈——现场只控制接触器，写了就是
 *        命令。故泵**不判到位、不设超时定时器、无告警**：状态是**命令
 *        状态**（我们最后一次写的值，经 DO 回显校准）。硬造"超时未到位"
 *        等于撒谎——没有反馈就没有可比对的真相源。要真正监视泵，得现场
 *        加运行反馈点（接触器辅助触点/流量开关），那时再扩展键表。
 */

/** @brief 泵路号（快照前缀键；int，0 起）。 */
#define HSF_KEY_PUMP_INDEX          "index"
/** @brief 泵名（utf8）。 */
#define HSF_KEY_PUMP_NAME           "name"
/** @brief 命令状态（bool；true=运行/接触器吸合）。**只反映输出，无反馈信号**。 */
#define HSF_KEY_PUMP_ON             "on"
/** @brief 该泵输出是否可控（点位已配置且模块在线）（bool）。 */
#define HSF_KEY_PUMP_READY          "ready"
/** @brief 数据有效性：与阀同键名 "valid"（HSF_KEY_VALVE_VALID；前缀后同名）。 */
/** @brief 说明（utf8，可空；"未配置点位"/"模块离线"等）。 */
#define HSF_KEY_PUMP_TEXT           "text"

/** @brief 阀路数（快照顶层）。 */
#define HSF_KEY_VALVE_COUNT         "count"
/** @brief 单路字段前缀格式：v<i>_name 等（i=路序，从 0 起）。 */
#define HSF_KEY_VALVE_PREFIX_FMT    "v%d_%s"
/** @brief 阀名（utf8）。 */
#define HSF_KEY_VALVE_NAME          "name"
/** @brief 最近一次命令意图（bool；true=开）。 */
#define HSF_KEY_VALVE_OPEN_CMD      "openCmd"
/** @brief 开到位反馈（bool）。 */
#define HSF_KEY_VALVE_OPEN_FB       "openFb"
/** @brief 关到位反馈（bool）。 */
#define HSF_KEY_VALVE_CLOSE_FB      "closeFb"
/** @brief 阀位状态（int，HsfValveState）。 */
#define HSF_KEY_VALVE_STATE         "state"
/** @brief 动作中推算开度（double 0..100；-1=未知，2026-12-10）。
 *  服务端按学到的行程时间推算，供位图动画按真实进度显示；老服务端
 *  没有该键 ⇒ 客户端按老口径匀速动画（不当成未知状态报错）。 */
#define HSF_KEY_VALVE_PROGRESS      "progress"
/** @brief 点位是否配置齐全（bool；false=未配置，控制被拒）。 */
#define HSF_KEY_VALVE_READY         "ready"
/** @brief 数据有效性（bool；服务端质量口径）。 */
#define HSF_KEY_VALVE_VALID         "valid"
/** @brief 状态说明（utf8；故障原因/排查提示，可空）。 */
#define HSF_KEY_VALVE_TEXT          "text"
/** @brief 阀控制载荷：路序（int）。 */
#define HSF_KEY_VALVE_INDEX         "index"
/** @brief 阀控制载荷：目标动作（bool；true=开阀）。 */
#define HSF_KEY_VALVE_ON            "on"
/**
 * @brief 阀控制处置结果（utf8；随快照/控制应答以 v{i}_ 前缀下发）。
 * @details 与 Python 侧 KEY_VALVE_CMD_RESULT 同名同值域：issued（新动作）/
 *          repeated（同目标在途重发，不重置计时）/ reversed（在途反向）/
 *          ignored（已到位同目标，幂等忽略）/ external（DO 被外部改动，
 *          接管为新动作）。客户端据此给不同状态栏文案。
 */
#define HSF_KEY_VALVE_CMD_RESULT    "cmdResult"

/* ---------------- 阀告警（事件帧，随阀状态主题下发） ---------------- */

/**
 * @brief 阀告警主题（**遗留定义，2026-11-06 起服务端不再使用**）。
 * @details [一句话结论] 实际推送随 0x00010007（HSF_TOPIC_VALVE_STATUS）
 *          合帧（载荷带 ac 键即告警帧），本号遗留未用。
 *          [为什么改回阀状态主题] Python 生态（server_py/client_py/webui_py）
 *          把告警帧推在 `TOPIC_VALVE_STATUS`(0x00010007) 上——载荷带 "ac"
 *          键即告警帧，键空间 `a{i}_*` 与周期状态的 `v{i}_*` 不相交，客户端
 *          按键判型。而 Python 客户端只订阅 0x00010007 ⇒ C 服务端推 0x00010008
 *          的告警在 Python 界面上被**静默丢弃**（TOPIC_KIND 查不到即 return）。
 *          独立主题"全推不要求订阅"的初衷由 publish_ex 的订阅语义兜不住
 *          （无人订阅即 0 投递），故对齐 Python 布局：随 0x00010007 推
 *          {ac:N, a0_vi/vn/k/t/at/to...}，取走即消费保证一条只推一次。
 *          本宏保留仅供对照，新代码勿再使用。
 */
#define HSF_TOPIC_VALVE_ALARM       0x00010008u

/** @brief 本帧告警条数（int）。**有该键就说明这是告警帧**（不是周期状态帧）。 */
#define HSF_KEY_ALARM_COUNT         "ac"
/** @brief 告警路号（int，0 起）。 */
#define HSF_KEY_ALARM_VALVE_INDEX   "vi"
/** @brief 告警阀名（utf8）。 */
#define HSF_KEY_ALARM_VALVE_NAME    "vn"
/** @brief 告警类型（int；见 HsfValveAlarmKind）。 */
#define HSF_KEY_ALARM_KIND          "k"
/** @brief 告警文字（utf8，给操作员看）。 */
#define HSF_KEY_ALARM_TEXT          "t"
/** @brief 发生时刻（int64 单调毫秒）。 */
#define HSF_KEY_ALARM_AT            "at"
/** @brief 超时秒数（float；仅超时类有意义）。 */
#define HSF_KEY_ALARM_TIMEOUT_S     "to"

/**
 * @brief 阀告警类型（与 Python 侧 VALVE_ALARM_* 逐值一致）。
 */
typedef enum HsfValveAlarmKind {
    HsfValveAlarmKind_Timeout  = 1, /**< 动作超时未到位。 */
    HsfValveAlarmKind_Conflict = 2, /**< 开/关到位信号同时有效（接线/阀体故障）。 */
    HsfValveAlarmKind_Cleared  = 3  /**< 已到位（消警）。 */
} HsfValveAlarmKind;

/* ==================== 运行模式 ==================== */

/**
 * @brief 服务端运行模式。
 * @details [手动] 接受 XLink 控制命令（人工远程调试）。
 *          [自动] **拒绝全部 XLink 控制命令**（设备由现场/本地逻辑驱动，
 *          远程只能看不能动）。遥测与快照不受影响，始终可读。
 *          模式本身可由 root 经 XLink 切换（否则远程无法恢复手动），
 *          切换受 HSF_ROLE_CONTROL 角色门禁约束。
 */
typedef enum HsfRunMode {
    HsfRunMode_Manual = 0,   /**< 手动：接受 XLink 控制。 */
    HsfRunMode_Auto   = 1    /**< 自动：拒绝 XLink 控制（仅遥测可读）。 */
} HsfRunMode;

/** @brief 运行模式键（Request/Response 载荷，int）。 */
#define HSF_KEY_MODE                "mode"
/** @brief 自动模式布尔键（Response 冗余字段，客户端可直读）。 */
#define HSF_KEY_AUTO                "auto"
/**
 * @brief 自动运行**控制器**启停状态（Response 冗余字段，bool）。
 * @details [与 HSF_KEY_AUTO 的区别——两个"自动"不是一回事]
 *            auto       = 模式闸：远程控制是否被禁（授权态）；
 *            autoRunning = 控制器：自动逻辑是否正在跑（动作态）。
 *          CMD_RUN_MODE(mode=1) 后 auto=true 而 autoRunning=false——授权了
 *          但没人按下"开始"；CMD_AUTO_CONTROL(on=1) 后两者才同时为 true。
 *          RUN_MODE 查询/设置应答与 AUTO_CONTROL 应答都带本键：客户端拿到
 *          的就是**切换之后**的控制器真实状态，不必等下一帧推送。
 */
#define HSF_KEY_AUTO_RUNNING        "autoRunning"

/* ---- 自动模式序列状态键（2026-11-11 三模式；proto.py:442-446 同名同义） ----
 * CMD_RUN_MODE 查询/0x0115 应答 extra 都带（客户端主界面模式卡消费）。
 * autoMode  = 当前（选中/正在运行的）自动模式 id（空串=未选）；
 * autoPhase = 控制器相位：idle / valves（阀动作中）/ pumps（启动泵）/
 *             running / estop（急停锁存态）；
 * autoFault = 报警锁存（bool）：模式序列报警（阀超时等）后必须复位才能再启动。 */
#define HSF_KEY_AUTO_MODE           "autoMode"
#define HSF_KEY_AUTO_PHASE          "autoPhase"
#define HSF_KEY_AUTO_FAULT          "autoFault"

/**
 * @brief **累计自动运行时长**（毫秒；int64）。
 * @details [2026-11-12 用户定案] 客户端主界面模式卡显示「自动运行 天 时 分
 *          秒」——累计口径，不是单次运行时长。
 *          [语义：跨多次运行累计] 只在自动运行**真的跑起来**期间累加；停止 /
 *          急停 / 异常中止（阀超时等）时把本次的这一段结算进累计并冻结，
 *          **多次运行是累计而非单次**；正在跑时查询算到当前这一刻。
 *          [服务端是唯一事实源] 客户端自己计时会因断线/重启/换客户端归零，
 *          两端数字对不上——服务端计（自动模式序列模块），客户端只显示。
 *          键名与 server_py/hsfsrv/proto.py:471 的 KEY_AUTO_RUN_MS **逐值
 *          同步**（两端同名同义），值语义与 Python 端 AutoController.run_ms()
 *          同款。
 * @note 值用 int64 承载：int32 上限约 24.8 天，累计时长必然超。
 */
#define HSF_KEY_AUTO_RUN_MS         "autoRunMs"

/**
 * @brief **当前子阶段（模式）已运行时长**（毫秒；int64；-1 = 不在运行/没有阶段）。
 * @details [2026-11-12 用户定案] 主界面自动模式卡显示**剩余时间表盘**：
 *          剩余 = 本阶段总时长 - 已运行。组合模式（auto = 循环）下以本阶段
 *          计时起点算（阀相→泵相→运行相都在内），换相即归零重计。
 *          [为什么服务端算] 剩余取决于**循环配置快照**（反洗/顺洗分钟数、
 *          产水定时兜底）与换相时刻，客户端拿的配置可能已过期 ⇒ 客户端
 *          只显示、不倒推。
 *          键名与 server_py/hsfsrv/proto.py 的 KEY_AUTO_STAGE_ELAPSED_MS
 *          逐值同步。C 服务端/客户端待接线（Python 端先行）。
 */
#define HSF_KEY_AUTO_STAGE_ELAPSED_MS  "autoStageElapsedMs"

/**
 * @brief **当前子阶段总时长**（毫秒；int64；0 = 本阶段无定时，剩余不可知）。
 * @details 反洗/顺洗 = 配置分钟数；产水 = **仅定时兜底开启时**才有
 *          （产水默认按压差切换，剩余时间本来就不可知 ⇒ 不编造倒计时）。
 *          客户端按 elapsed/total 画表盘；total=0 时只显示「已运行」。
 *          键名与 server_py/hsfsrv/proto.py 的 KEY_AUTO_STAGE_TOTAL_MS
 *          逐值同步。
 */
#define HSF_KEY_AUTO_STAGE_TOTAL_MS    "autoStageTotalMs"

/**
 * @brief **最近一条报警**（0x0105 模式查询 / 0x0115 应答都带；值 = 文档或 null）。
 * @details [2026-11-19 用户定案「主页加一张最近报警卡」] 主页给一行摘要
 *          （时间 + 类型 + 原文）⇒ 每次状态轮询多带一份最近行即可，客户端
 *          不必再发一条分页命令（1s 轮询已经在了）。
 *          值 = {"kind":<来源类别 str>, "dev":<设备类别 int|缺>,
 *                 "text":<告警原文 str>, "atMs":<事件时刻 epoch 毫秒 int>}
 *          **无报警时为 null**（不是空文档 —— 空文档与"没这个键"分不开：
 *          老服务端压根不发这个键 ⇒ 客户端据此区分"没这功能"与"没报警"）。
 *          键名与 server_py/hsfsrv/proto.py 的 KEY_LAST_ALARM、
 *          client_py/hsfsrv_client/proto.py、webui_py/hsfweb/proto.py 的
 *          同名常量**逐值同步**（三端键名一致）。
 * @note [C 端 dev 缺省] C 端 alarms 表没有 dev 列（Python 端有）⇒ C 端
 *       只带 kind/text/atMs；客户端按"有 dev 用 dev、没有回落 kind"处理
 *       （model.alarm_type_text 同款），两端显示都成立。
 */
#define HSF_KEY_LAST_ALARM          "lastAlarm"
/** @brief lastAlarm 文档内的键（与服务端 alarms 表的列同源）。 */
#define HSF_LAST_ALARM_KEY_KIND     "kind"   /**< 来源类别（health/auto/valve/…） */
#define HSF_LAST_ALARM_KEY_DEV      "dev"    /**< 设备类别；C 端 alarms 表无此列 */
#define HSF_LAST_ALARM_KEY_TEXT     "text"   /**< 告警原文 */
#define HSF_LAST_ALARM_KEY_AT_MS    "atMs"   /**< 事件时刻（epoch 毫秒，墙钟） */

/* ==================== 应答包络键（Response 载荷） ==================== */

/** @brief 应答是否成功（bool）。 */
#define HSF_KEY_OK                  "ok"
/** @brief 失败原因（utf8；仅 ok=false 时有意义）。 */
#define HSF_KEY_ERR                 "err"

#endif /* XHSFLINKPROTO_H */
