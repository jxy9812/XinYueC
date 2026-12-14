/**
 * @file XCanOpenSdoClient.h
 * @brief SDO expedited 异步客户端（严格对标 XModbusClient）：按节点单飞
 *        在途 + 超时重试 + AbandonReply 防 UAF。
 * @details [XProtocol/XCanOpen] 借用 XCanBusDevice（不拥有）：收帧经
 *          processFrame 注入（Master 帧分发 SdoTx 支路转调），发送经
 *          XCanBusDevice_writeFrame（COB=cobSdoRx(nodeId)，payload 8B）。
 *          回合状态机四不变式（XCanOpenSdoClient.c 头注）：
 *          ① 先摘引用再置错；② 终态不复活；③ 出队即不回队，恰好一次终态；
 *          ④ 超时收口不留永挂。
 *          AbandonReply 契约照 XModbusClient.h:263-276：上层删除 Reply 前
 *          **必须先** abandonReply 摘手——否则迟到应答/超时回调解引用已
 *          释放对象（UAF）。
 */

#include "XCanOpen_config.h"
#if XPROTOCOL_ON
#if XCAN_ON
#if XCANOPEN_ON
#if XCANOPEN_SDO_ON

#ifndef XCANOPENSDOCLIENT_H
#define XCANOPENSDOCLIENT_H

#include <stdint.h>
#include <stdbool.h>
#include "XObject.h"
#include "XVector.h"
#include "XCanBusDevice.h"   /* 本层唯一传输依赖（借用 XCanBusDevice，不拥有） */
#include "XCanOpenSdoReply.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief SDO 客户端虚函数表枚举（继承 XObject；ProcessFrame=首槽）。
 */
XCLASS_DEFINE_BEGING(XCanOpenSdoClient)
XCLASS_DEFINE_ENUM(XCanOpenSdoClient, ProcessFrame) = XCLASS_VTABLE_GET_SIZE(XObject), ///< 注入 SDO 应答帧（虚函数）
XCLASS_DEFINE_ENUM(XCanOpenSdoClient, AbandonReply),                                   ///< 放弃在途 Reply（虚函数，超时收口/上层删除前摘手）
XCLASS_DEFINE_END(XCanOpenSdoClient)

/**
 * @brief SDO 客户端核心结构体（继承自 XObject）。
 */
typedef struct XCanOpenSdoClient {
    XObject m_class;                           /**< 基类（第一成员，XClass 管理）。 */
    XCanBusDevice* m_device;                   /**< CAN 设备（借用不拥有；发送通道）。 */
    XVector* m_inflight;                       /**< 在途表（元素=持有 XCanOpenSdoReply*；按节点单飞）。 */
    uint32_t m_timeoutMs;                      /**< 单回合超时（缺省 1000ms）。 */
    uint8_t m_numberOfRetries;                 /**< 超时重试次数（缺省 3；耗尽 Timeout 终结）。 */
    uint16_t m_txBase;                         /**< SDO 请求 COB 基址（缺省 XCANOPEN_COB_SDO_RX_BASE）。 */
} XCanOpenSdoClient;

/******************************************************************************************
 * 类初始化/实例创建接口
 ******************************************************************************************/

/**
 * @brief 初始化虚函数表：INHERIT XObject → ADD_FUNC_LIST(ProcessFrame/
 *        AbandonReply) → OVERLOAD(Deinit/ProcessFrame/AbandonReply)
 *        （XModbusClient.c:38-57 同款顺序）。
 */
XVtable* XCanOpenSdoClient_class_init(void);

/**
 * @brief 初始化客户端（创建在途表；device 借用不拥有，可为 NULL——
 *        NULL 时 read/write 返回 NULL）。
 * @param client 客户端指针（非 NULL）
 * @param device CAN 设备（借用）
 * @return 成功 true；client 为 NULL 或在途表创建失败返回 false
 */
bool XCanOpenSdoClient_init(XCanOpenSdoClient* client, XCanBusDevice* device);

/******************************************************************************************
 * 请求 API（返回的 Reply 归调用方释放；删除前必须 abandonReply 摘手）
 ******************************************************************************************/

/**
 * @brief 异步读（上传发起 0x40 请求；同节点已有在途返回 NULL 单飞拒）。
 * @param nodeId 目标节点号（1~127；越界返回 NULL）
 * @param index 对象字典索引
 * @param subIndex 子索引
 * @return 新 Reply（No_Started 起，入在途表即 Requesting）；失败返回 NULL
 */
XCanOpenSdoReply* XCanOpenSdoClient_read(XCanOpenSdoClient* client, uint8_t nodeId,
                                         uint16_t index, uint8_t subIndex);

/**
 * @brief 异步写（下载发起请求，dataLen 1~4 expedited；同节点单飞拒）。
 * @param data 写入数据（小端靠左原样字节，可为 NULL 仅当 dataLen==0——
 *        但 dataLen==0 属非法参数返回 NULL）
 * @param dataLen 1~4
 * @return 新 Reply；参数无效/单飞拒返回 NULL
 */
XCanOpenSdoReply* XCanOpenSdoClient_write(XCanOpenSdoClient* client, uint8_t nodeId,
                                          uint16_t index, uint8_t subIndex,
                                          const uint8_t* data, uint8_t dataLen);

/**
 * @brief 异步写 uint32 便捷版（buildSdoWriteRequest dataLen=4 路径）。
 */
XCanOpenSdoReply* XCanOpenSdoClient_writeU32(XCanOpenSdoClient* client, uint8_t nodeId,
                                             uint16_t index, uint8_t subIndex, uint32_t value);

/******************************************************************************************
 * 帧注入与节拍
 ******************************************************************************************/

/**
 * @brief 注入一条 SDO 应答负载（8 字节；Master 帧分发 SdoTx 支路转调）。
 * @param nodeId 应答来源节点号（COB-0x580 反解）
 * @param data 负载（≥8 字节，按 SCS 分派：0x60/0x40 族 expedited、
 *        0x41 分段发起⇒setAbort(0x06010000,"SDO segmented 二期支持")收口、
 *        0x80 abort）
 * @return 匹配到在途并处理 true；无匹配在途返回 false（丢弃）
 */
bool XCanOpenSdoClient_processFrame(XCanOpenSdoClient* client, uint8_t nodeId, const uint8_t data[8]);

/**
 * @brief 节拍泵（时刻经参数注入——XPollScheduler 纪律；生产路径取
 *        XDateTime_currentMSecsSinceEpoch()）：扫描在途表，超时→未耗尽
 *        重发回 Requesting，耗尽 Timeout 终结+出表。
 * @param nowMs 当前时刻（ms）
 */
void XCanOpenSdoClient_pump(XCanOpenSdoClient* client, uint64_t nowMs);

/**
 * @brief 放弃在途应答：客户端摘手出表（Reply 本身不释放）。
 * @param reply 要放弃的 Reply；NULL 返回 false
 * @return 确实持有并已放弃 true；不在在途表返回 false
 * @note  [为什么需要它] 迟到应答/超时回调会解引用已释放对象（UAF，
 *        XModbusClient.h:263-276 板端 SEGV 契约同款）。正确顺序：
 *        **先 abandonReply（摘手）→ 再上层 deleteLater**。
 */
bool XCanOpenSdoClient_abandonReply(XCanOpenSdoClient* client, XCanOpenSdoReply* reply);

/******************************************************************************************
 * 参数与查询
 ******************************************************************************************/

/** @brief 设置单回合超时（ms；缺省 1000）。 */
void XCanOpenSdoClient_setTimeoutMs(XCanOpenSdoClient* client, uint32_t timeoutMs);

/** @brief 设置超时重试次数（缺省 3）。 */
void XCanOpenSdoClient_setNumberOfRetries(XCanOpenSdoClient* client, uint8_t retries);

/** @brief 在途数。 */
int XCanOpenSdoClient_inflightCount(const XCanOpenSdoClient* client);

#ifdef __cplusplus
}
#endif

#endif /* XCANOPENSDOCLIENT_H */

#endif /* XCANOPEN_SDO_ON */
#endif /* XCANOPEN_ON */
#endif /* XCAN_ON */
#endif /* XPROTOCOL_ON */
