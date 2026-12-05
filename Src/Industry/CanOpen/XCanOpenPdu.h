/**
 * @file XCanOpenPdu.h
 * @brief CANopen 报文编解码值类型：协议常量单一定义源 + 构造/解析纯函数
 *        + 小端字段原语 + COB-ID 辅助。
 * @details [XProtocol/XCanOpen] 本层为纯逻辑值语义（不依赖任何对象/信号/
 *          传输层）：build/parse 全部为纯函数，栈数组进出，先整组校验再写
 *          输出（失败不改输出，XModbusPdu.c 同款口径）；协议常量（COB 基址、
 *          节点号边界、SDO 命令规范、abort 码表）以本头为**单一定义源**。
 *
 * @par 分层与依赖（单向，禁止反向）
 * @code
 *   XCanOpenPdu / XCanOpenDictionary   （纯逻辑值语义，本头）
 *     → XCanOpenSdoReply               （XObject）
 *       → XCanOpenSdoClient            （借用 XCanBusDevice）
 *         → XCanOpenMaster             （拥有设备 + 组合）
 * @endcode
 * 本头不得 include Sdo 系头/Master 头/XCanBusDevice.h。
 *
 * @par COB-ID 视角口径（评审三.2，生产者视角命名）
 * - XCanOpenPdu_cobTpdo(nodeId, n)：**TPDO 生产者**发出的 COB（0x180 基）。
 *   主站收从站数据时**监听此 COB**（从站是 TPDO 生产者）。
 * - XCanOpenPdu_cobRpdo(nodeId, n)：**RPDO 消费者**监听的 COB（0x200 基）。
 *   主站发数据给从站时**用此 COB**（从站是 RPDO 消费者）。
 * 两视角已按 CiA301 预定义连接集写死，收发两侧不得接反。
 *
 * @par 一期形态说明（有意偏离 XModbusPdu 描述符批量机制）
 * XModbusPdu 的 Encode/DecodeField 字段表驱动机制面向 FC 家族的变长字段表；
 * CANopen 帧短（≤8B）、布局固定、报文族少，逐报文 build/parse 纯函数更直接，
 * SdoClient 按 scs 精确分派也无需字段表。仅沿用其三条原则：枚举值=协议值、
 * 先整组校验再写入、字节序集中一处。
 *
 * @par 一期/二期边界
 * 一期：NMT/SYNC/EMCY/心跳 + SDO expedited（1~4 字节）+ PDO 收发与配置映射。
 * 二期：SDO segmented/block、PDO 同步窗口/inhibit、从站栈、LSS、EDS。
 * 一期收到 0x41（分段上传发起）⇒ fail-closed：Aborted + 0x06010000 +
 * 文案「SDO segmented 二期支持」。
 */

#include "XCanOpen_config.h"
#if XPROTOCOL_ON
#if XCAN_ON
#if XCANOPEN_ON

#ifndef XCANOPENPDU_H
#define XCANOPENPDU_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/******************************************************************************************
 * 协议常量（单一定义源）
 ******************************************************************************************/

/** @brief CiA301 预定义连接集 COB-ID 基址（功能段 + 服务段）。 */
#define XCANOPEN_COB_NMT        0x000u  ///< NMT 网络管理（广播，DLC=2）
#define XCANOPEN_COB_SYNC       0x080u  ///< SYNC 同步帧（生产者发，DLC=0/1）
#define XCANOPEN_COB_EMCY_BASE  0x080u  ///< EMCY 紧急报文基址：0x080 + nodeId
#define XCANOPEN_COB_TIME       0x100u  ///< TIME 时间戳（一期不做，仅 classifyCob 归类用）
#define XCANOPEN_COB_TPDO1_BASE 0x180u  ///< TPDO1 基址：0x180 + (n-1)*0x100 + nodeId
#define XCANOPEN_COB_RPDO1_BASE 0x200u  ///< RPDO1 基址：0x200 + (n-1)*0x100 + nodeId
#define XCANOPEN_COB_SDO_TX_BASE 0x580u ///< SDO 服务器→客户端（应答）基址：0x580 + nodeId
#define XCANOPEN_COB_SDO_RX_BASE 0x600u ///< SDO 客户端→服务器（请求）基址：0x600 + nodeId
#define XCANOPEN_COB_HB_BASE    0x700u  ///< 心跳/启动报文基址：0x700 + nodeId

/** @brief 节点号边界（CiA301：1~127；0 = 广播/全体节点）。 */
#define XCANOPEN_NODE_ID_MIN    1u
#define XCANOPEN_NODE_ID_MAX    127u
#define XCANOPEN_NODE_ID_ALL    0u

/** @brief SDO 帧 DLC 恒 8 字节；PDU 最大负载（经典 CAN）。 */
#define XCANOPEN_SDO_FRAME_DLC  8u
#define XCANOPEN_PDU_MAX        8u

/******************************************************************************************
 * 枚举（枚举值 = 协议值；成员带类型前缀防撞名）
 ******************************************************************************************/

/**
 * @brief NMT 命令规范（NMT 消息 byte1；CiA301 表 43）。
 */
typedef enum {
    XCanOpenNmtCmd_Start = 0x01,               ///< 启动节点（进入 Operational）
    XCanOpenNmtCmd_Stop = 0x02,                ///< 停止节点（进入 Stopped）
    XCanOpenNmtCmd_EnterPreOperational = 0x80, ///< 进入预操作态
    XCanOpenNmtCmd_ResetNode = 0x81,           ///< 复位节点（应用层复位）
    XCanOpenNmtCmd_ResetCommunication = 0x82   ///< 复位通信（通信层复位）
} XCanOpenNmtCmd;

/**
 * @brief NMT 节点状态（心跳报文 byte0；CiA301 表 44）。
 */
typedef enum {
    XCanOpenNmtState_BootUp = 0x00,            ///< 启动报文（boot-up，发后进入 PreOperational）
    XCanOpenNmtState_Stopped = 0x04,           ///< 停止态
    XCanOpenNmtState_Operational = 0x05,       ///< 运行态
    XCanOpenNmtState_PreOperational = 0x7F     ///< 预操作态
} XCanOpenNmtState;

/**
 * @brief SDO 客户端命令规范 CCS（请求帧 byte0 高 2 位 + 命令位）。
 */
typedef enum {
    XCanOpenSdoCcs_DownloadSegment = 0x00,     ///< 分段下载（二期）
    XCanOpenSdoCcs_InitiateDownload = 0x01,    ///< 发起下载（写请求）
    XCanOpenSdoCcs_InitiateUpload = 0x02,      ///< 发起上传（读请求，0x40 基）
    XCanOpenSdoCcs_UploadSegment = 0x03,       ///< 分段上传（二期）
    XCanOpenSdoCcs_Abort = 0x04                ///< 客户端中止（0x80 基）
} XCanOpenSdoCcs;

/**
 * @brief SDO 服务器命令规范 SCS（应答帧 byte0）。
 */
typedef enum {
    XCanOpenSdoScs_UploadSegment = 0x00,       ///< 分段上传应答（二期）
    XCanOpenSdoScs_InitiateDownloadResponse = 0x01, ///< 写应答（0x60）
    XCanOpenSdoScs_InitiateUploadResponse = 0x02,   ///< 读应答（0x40 基 + 大小指示）
    XCanOpenSdoScs_DownloadSegmentResponse = 0x03,  ///< 分段下载应答（二期）
    XCanOpenSdoScs_Abort = 0x04                ///< 服务器中止（0x80）
} XCanOpenSdoScs;

/**
 * @brief SDO abort 终止码（CiA301 表 19 主要项；骨架收录常用全集，
 *        其余厂商自定义码走 XCanOpenPdu_abortText 的未知码回退文案）。
 */
typedef enum {
    XCanOpenAbortCode_ToggleNotAlternated = 0x05030000u, ///< 触发位未交替
    XCanOpenAbortCode_SdoTimeout = 0x05040000u,          ///< SDO 超时
    XCanOpenAbortCode_InvalidClientCommand = 0x05040001u,///< 无效客户端命令字
    XCanOpenAbortCode_InvalidAccess = 0x06010000u,       ///< 不支持的访问方式
    XCanOpenAbortCode_ObjectNotExist = 0x06020000u,      ///< 对象不存在
    XCanOpenAbortCode_NotPdoMappable = 0x06040041u,      ///< 对象不可 PDO 映射
    XCanOpenAbortCode_MapLengthExceeded = 0x06040042u,   ///< PDO 映射长度超限
    XCanOpenAbortCode_GeneralParamIncompat = 0x06040043u,///< 一般参数不兼容
    XCanOpenAbortCode_GeneralInternalIncompat = 0x06040047u, ///< 一般内部不兼容
    XCanOpenAbortCode_HardwareError = 0x06060000u,       ///< 访问导致硬件错误
    XCanOpenAbortCode_TypeMismatch = 0x06070010u,        ///< 类型不匹配
    XCanOpenAbortCode_TooHigh = 0x06070012u,             ///< 值超出上限
    XCanOpenAbortCode_TooLow = 0x06070013u,              ///< 值低于下限
    XCanOpenAbortCode_MaxLessThanMin = 0x06070015u,      ///< 上限小于下限
    XCanOpenAbortCode_ResourceUnavailable = 0x060A0023u, ///< 资源不可用
    XCanOpenAbortCode_SubIndexNotExist = 0x06090011u,    ///< 子索引不存在
    XCanOpenAbortCode_ValueRangeExceeded = 0x06090030u,  ///< 值范围超限
    XCanOpenAbortCode_ValueTooHigh = 0x06090031u,        ///< 值超上限
    XCanOpenAbortCode_ValueTooLow = 0x06090032u,         ///< 值低于下限
    XCanOpenAbortCode_MaxLessThanMinValue = 0x06090036u, ///< 上限小于下限（值域）
    XCanOpenAbortCode_GeneralError = 0x08000000u,        ///< 一般错误
    XCanOpenAbortCode_CannotStore = 0x08000020u,         ///< 数据无法保存
    XCanOpenAbortCode_DevStateBlocked = 0x08000022u,     ///< 设备状态拒绝对象访问
    XCanOpenAbortCode_NoObjectMapExists = 0x08000023u,   ///< 对象映射不存在
    XCanOpenAbortCode_NoDataAvailable = 0x08000024u      ///< 无数据可用
} XCanOpenAbortCode;

/**
 * @brief EMCY 错误寄存器位（对象 0x1001；CiA301 表 40）。
 */
typedef enum {
    XCanOpenEmcyReg_Generic = 0x01,            ///< 一般错误
    XCanOpenEmcyReg_Current = 0x02,            ///< 电流
    XCanOpenEmcyReg_Voltage = 0x04,            ///< 电压
    XCanOpenEmcyReg_Temperature = 0x08,        ///< 温度
    XCanOpenEmcyReg_Communication = 0x10,      ///< 通信
    XCanOpenEmcyReg_DeviceProfile = 0x20,      ///< 设备档案相关
    XCanOpenEmcyReg_Manufacturer = 0x80        ///< 厂商自定义段
} XCanOpenEmcyReg;

/**
 * @brief COB-ID 类别（classifyCob 输出；成员带前缀防撞名）。
 */
typedef enum {
    XCanOpenCobKind_Unknown = 0,               ///< 未知/不属预定义连接集
    XCanOpenCobKind_Nmt,                       ///< NMT（0x000）
    XCanOpenCobKind_Sync,                      ///< SYNC（0x080，DLC 0~1）
    XCanOpenCobKind_Time,                      ///< TIME（0x100）
    XCanOpenCobKind_Emcy,                      ///< EMCY（0x080+nodeId）
    XCanOpenCobKind_Tpdo,                      ///< TPDO 数据（0x180/0x280/0x380/0x480 段）
    XCanOpenCobKind_Rpdo,                      ///< RPDO 数据（0x200/0x300/0x400/0x500 段）
    XCanOpenCobKind_SdoTx,                     ///< SDO 应答（0x580+nodeId）
    XCanOpenCobKind_SdoRx,                     ///< SDO 请求（0x600+nodeId）
    XCanOpenCobKind_Heartbeat                  ///< 心跳/启动（0x700+nodeId）
} XCanOpenCobKind;

/******************************************************************************************
 * 小端字段原语（字节序集中一处：全栈唯一拆装点）
 ******************************************************************************************/

/** @brief 读小端 uint16。@param data 源缓冲（≥2 字节）。 */
uint16_t XCanOpenPdu_readU16(const uint8_t* data);
/** @brief 写小端 uint16。@param data 目标缓冲（≥2 字节）。 */
void XCanOpenPdu_writeU16(uint8_t* data, uint16_t value);
/** @brief 读小端 uint32。@param data 源缓冲（≥4 字节）。 */
uint32_t XCanOpenPdu_readU32(const uint8_t* data);
/** @brief 写小端 uint32。@param data 目标缓冲（≥4 字节）。 */
void XCanOpenPdu_writeU32(uint8_t* data, uint32_t value);
/** @brief 读小端 int32（复用 U32 拆装）。 */
int32_t XCanOpenPdu_readI32(const uint8_t* data);
/** @brief 写小端 int32（复用 U32 拆装）。 */
void XCanOpenPdu_writeI32(uint8_t* data, int32_t value);

/******************************************************************************************
 * 报文构造（纯函数：先整组校验再写输出，失败不改输出）
 ******************************************************************************************/

/**
 * @brief 构造 NMT 命令帧（COB=0x000，DLC=2：byte0=命令 byte1=节点号）。
 * @param out 输出负载缓冲（≥8 字节；仅前 DLC 字节有效）
 * @param dlc 输出 DLC（恒 2）
 * @param cmd NMT 命令（XCanOpenNmtCmd）
 * @param nodeId 目标节点（1~127；0=广播/全体节点）
 * @return 成功 true；out/dlc 为 NULL 或 nodeId>127 返回 false
 */
bool XCanOpenPdu_buildNmt(uint8_t out[8], uint8_t* dlc, XCanOpenNmtCmd cmd, uint8_t nodeId);

/**
 * @brief 构造 SYNC 同步帧（COB=0x080；counter=0 时 DLC=0，否则 DLC=1）。
 * @param out 输出负载缓冲（≥8 字节）
 * @param dlc 输出 DLC（0 或 1）
 * @param counter 同步计数（0=不携带计数器）
 * @return 成功 true；out/dlc 为 NULL 返回 false
 */
bool XCanOpenPdu_buildSync(uint8_t out[8], uint8_t* dlc, uint8_t counter);

/**
 * @brief 解析 EMCY 紧急报文（COB=0x080+nodeId；DLC≥3）。
 * @param data 负载（≥3 字节有效：byte0/1=错误码小端 byte2=错误寄存器）
 * @param dlc 帧 DLC
 * @param errorCode 输出错误码（厂商/档案相关 16 位）
 * @param errorRegister 输出错误寄存器（0x1001 值，XCanOpenEmcyReg 位组合）
 * @param manufacturer5 输出厂商附加 5 字节借用指针（dlc<8 时 NULL）
 * @return 成功 true；参数 NULL 或 dlc<3 返回 false
 */
bool XCanOpenPdu_parseEmcy(const uint8_t data[8], uint8_t dlc, uint16_t* errorCode,
                           uint8_t* errorRegister, const uint8_t** manufacturer5);

/**
 * @brief 解析心跳/启动报文（COB=0x700+nodeId；DLC=1）。
 * @param data 负载（byte0=状态，XCanOpenNmtState）
 * @param dlc 帧 DLC
 * @param state 输出节点状态
 * @return 成功 true；参数 NULL 或 dlc<1 返回 false
 */
bool XCanOpenPdu_parseHeartbeat(const uint8_t data[8], uint8_t dlc, XCanOpenNmtState* state);

/******************************************************************************************
 * SDO expedited（一期；segmented/block 二期预留）
 ******************************************************************************************/

/**
 * @brief 构造 SDO 读（上传发起）请求帧：byte0=0x40（无大小指示），
 *        byte1/2=index 小端 byte3=subIndex，byte4~7=0。
 * @param out 输出负载缓冲（≥8 字节）
 * @param index 对象字典索引
 * @param subIndex 子索引
 * @return 成功 true；out 为 NULL 返回 false
 */
bool XCanOpenPdu_buildSdoReadRequest(uint8_t out[8], uint16_t index, uint8_t subIndex);

/**
 * @brief 解析 SDO 读应答（服务器上传发起）。
 * @param data 负载缓冲（≥dlc 字节有效）
 * @param dlc 帧 DLC（<8 返回 false——SDO 帧负载恒 8 字节）
 * @param index 输出对象索引
 * @param subIndex 输出子索引
 * @param outData 输出 expedited 数据（≤4 字节小端靠左）
 * @param dataLen 输出数据字节数（expedited 1~4；分段发起时 0）
 * @param isSegmented 输出：true=0x41 分段上传发起（一期 fail-closed 路径）
 * @return 成功 true；参数 NULL、dlc<8 或命令字非 0x41/0x43~0x4E 族返回 false
 */
bool XCanOpenPdu_parseSdoReadResponse(const uint8_t data[8], uint8_t dlc, uint16_t* index,
                                      uint8_t* subIndex, uint8_t outData[4], uint8_t* dataLen,
                                      bool* isSegmented);

/**
 * @brief 构造 SDO 写（下载发起）请求帧：长度 1~4 ⇒ 命令字 0x2F/0x2B/0x27/0x23
 *        （nnn=4-len），数据小端靠左，byte4~7 补零。
 * @param out 输出负载缓冲（≥8 字节）
 * @param index 对象字典索引
 * @param subIndex 子索引
 * @param data 写入数据（小端靠左原样字节）
 * @param dataLen 数据字节数（1~4）
 * @return 成功 true；out/data 为 NULL 或 dataLen 越界（0/5+）返回 false（不改 out）
 */
bool XCanOpenPdu_buildSdoWriteRequest(uint8_t out[8], uint16_t index, uint8_t subIndex,
                                      const uint8_t* data, uint8_t dataLen);

/**
 * @brief 解析 SDO 写应答（触发应答 0x60）：byte1/2=index byte3=subIndex。
 * @param data 负载缓冲（≥dlc 字节有效）
 * @param dlc 帧 DLC（<8 返回 false）
 * @param index 输出对象索引
 * @param subIndex 输出子索引
 * @return 成功 true；参数 NULL、dlc<8 或命令字非 0x60 返回 false
 */
bool XCanOpenPdu_parseSdoWriteResponse(const uint8_t data[8], uint8_t dlc, uint16_t* index,
                                       uint8_t* subIndex);

/**
 * @brief 构造 SDO abort 帧：byte0=0x80，byte1/2=index byte3=subIndex，
 *        byte4~7=终止码小端。
 * @param out 输出负载缓冲（≥8 字节）
 * @param index 对象字典索引
 * @param subIndex 子索引
 * @param code 终止码（XCanOpenAbortCode 或厂商码）
 * @return 成功 true；out 为 NULL 返回 false
 */
bool XCanOpenPdu_buildSdoAbort(uint8_t out[8], uint16_t index, uint8_t subIndex, uint32_t code);

/**
 * @brief 解析 SDO abort 帧（byte0=0x80）。
 * @param data 负载缓冲（≥dlc 字节有效）
 * @param dlc 帧 DLC（<8 返回 false）
 * @param index 输出对象索引
 * @param subIndex 输出子索引
 * @param code 输出终止码
 * @return 成功 true；参数 NULL、dlc<8 或命令字非 0x80 返回 false
 */
bool XCanOpenPdu_parseSdoAbort(const uint8_t data[8], uint8_t dlc, uint16_t* index,
                               uint8_t* subIndex, uint32_t* code);

/**
 * @brief abort 终止码 → 中文文案（覆盖 XCanOpenAbortCode 全表逐条）。
 * @param code 终止码
 * @return 文案（静态存储，调用方不释放）；未知码返回「未知 SDO abort 码」
 */
const char* XCanOpenPdu_abortText(uint32_t code);

/******************************************************************************************
 * COB-ID 辅助（生产者视角命名；static inline，公式=预定义连接集）
 ******************************************************************************************/

/**
 * @brief TPDO 生产者 COB：0x180+(num-1)*0x100+nodeId。
 * @note  TPDO 由**生产者**（从站）发出；主站收从站数据时**监听此 COB**
 *        （addRpdo 的监听目标，XCanOpenMaster.h 同口径）。
 */
static inline uint16_t XCanOpenPdu_cobTpdo(uint8_t nodeId, int num1to4)
{
    return (uint16_t)(XCANOPEN_COB_TPDO1_BASE + (uint16_t)((num1to4 - 1) * 0x100) + nodeId);
}

/**
 * @brief RPDO 消费者 COB：0x200+(num-1)*0x100+nodeId。
 * @note  RPDO 由**消费者**（从站）监听；主站发数据给从站时**用此 COB**
 *        （addTpdo 的发送目标，XCanOpenMaster.h 同口径）。
 */
static inline uint16_t XCanOpenPdu_cobRpdo(uint8_t nodeId, int num1to4)
{
    return (uint16_t)(XCANOPEN_COB_RPDO1_BASE + (uint16_t)((num1to4 - 1) * 0x100) + nodeId);
}

/** @brief EMCY COB：0x080+nodeId（生产者=从站，主站监听）。 */
static inline uint16_t XCanOpenPdu_cobEmcy(uint8_t nodeId)
{
    return (uint16_t)(XCANOPEN_COB_EMCY_BASE + nodeId);
}

/** @brief SDO 请求 COB：0x600+nodeId（主站→从站，主站发送目标）。 */
static inline uint16_t XCanOpenPdu_cobSdoRx(uint8_t nodeId)
{
    return (uint16_t)(XCANOPEN_COB_SDO_RX_BASE + nodeId);
}

/** @brief SDO 应答 COB：0x580+nodeId（从站→主站，主站监听目标）。 */
static inline uint16_t XCanOpenPdu_cobSdoTx(uint8_t nodeId)
{
    return (uint16_t)(XCANOPEN_COB_SDO_TX_BASE + nodeId);
}

/** @brief 心跳/启动 COB：0x700+nodeId（生产者=从站，主站监听）。 */
static inline uint16_t XCanOpenPdu_cobHb(uint8_t nodeId)
{
    return (uint16_t)(XCANOPEN_COB_HB_BASE + nodeId);
}

/**
 * @brief 按预定义连接集归类 COB-ID 并反解节点号。
 * @param cobId 帧 COB-ID（标准帧 11 位）
 * @param nodeIdOut 输出反解出的节点号（NMT/SYNC/TIME 段无节点号时写 0；可为 NULL）
 * @return 类别（XCanOpenCobKind）；未知段返回 XCanOpenCobKind_Unknown
 */
XCanOpenCobKind XCanOpenPdu_classifyCob(uint16_t cobId, uint8_t* nodeIdOut);

/**
 * @brief 构造 PDO 映射条目值（0x1600/0x1A00 子条目 32 位值）。
 * @param index 映射的应用对象索引
 * @param sub 映射的应用对象子索引
 * @param bitLen 映射位长（1~64；64 位二期拒绝登录由 Master 侧闸）
 * @return 映射条目值：index<<16 | sub<<8 | bitLen
 */
static inline uint32_t XCanOpenPdu_mapEntry(uint16_t index, uint8_t sub, uint8_t bitLen)
{
    return ((uint32_t)index << 16) | ((uint32_t)sub << 8) | (uint32_t)bitLen;
}

#ifdef __cplusplus
}
#endif

#endif /* XCANOPENPDU_H */

#endif /* XCANOPEN_ON */
#endif /* XCAN_ON */
#endif /* XPROTOCOL_ON */
