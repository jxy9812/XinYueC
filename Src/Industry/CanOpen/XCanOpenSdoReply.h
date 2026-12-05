/**
 * @file XCanOpenSdoReply.h
 * @brief SDO 异步结果对象（严格对标 XModbusReply）：状态机含终结态
 *        Timeout/Aborted，finished 信号在三终结路径（Finished/Timeout/
 *        Aborted）一次上升沿。
 * @details [XProtocol/XCanOpen] 一次 SDO expedited 请求从发出到终结的全部
 *          状态。收口契约照 XModbusReply.c:218-291：
 *          - 终结只在 setState 进三终态（Finished/Timeout/Aborted）时联动
 *            m_finished 上升沿，finished 只发一次；
 *          - abort（setAbort）一次终结：先摘引用再置错（SdoClient 四不变式
 *            之一），errorOccurred 紧跟 finished；
 *          - 超时终结态 Timeout（耗尽重试）由 SdoClient.pump 收口。
 *          错误文案深拷贝存 m_errorString（XModbusReply.h:72 同款），
 *          errorText_const NULL 安全返回空串。
 *          m_isSegmented / m_expectTotalLen 为二期 segmented/block 预留字段
 *          （一期恒 0，不参与状态机）。
 */

#include "XCanOpen_config.h"
#if XPROTOCOL_ON
#if XCAN_ON
#if XCANOPEN_ON
#if XCANOPEN_SDO_ON

#ifndef XCANOPENSDOREPLY_H
#define XCANOPENSDOREPLY_H

#include <stdint.h>
#include <stdbool.h>
#include "XObject.h"
#include "XString.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief SDO 回复状态机（对标 XModbusReply_State + Aborted 终结态）。
 */
typedef enum {
    XCanOpenSdoReply_State_No_Started = 0,     ///< 未开始（初始态：请求尚未发出）
    XCanOpenSdoReply_State_Requesting,         ///< 请求中（请求帧已发出）
    XCanOpenSdoReply_State_Waiting,            ///< 等待中（等待服务器应答）
    XCanOpenSdoReply_State_Responding,         ///< 响应中（应答已到，解析中）
    XCanOpenSdoReply_State_Finished,           ///< 已结束（正常完成——终结态）
    XCanOpenSdoReply_State_Timeout,            ///< 已超时（重试耗尽——终结态）
    XCanOpenSdoReply_State_Aborted             ///< 已中止（服务器 abort——终结态）
} XCanOpenSdoReply_State;

/**
 * @brief SDO 回复核心结构体（继承自 XObject）。
 */
XCLASS_DEFINE_BEGING(XCanOpenSdoReply)
XCLASS_DEFINE_EXTEND_END(XCanOpenSdoReply, XObject)

typedef struct XCanOpenSdoReply {
    XObject m_class;                           /**< 基类（第一成员，XClass 管理）。 */
    uint8_t m_state;                           /**< 状态（XCanOpenSdoReply_State；setState 迁移联动 m_finished）。 */
    uint8_t m_finished;                        /**< 已终结标志（三终态置位；finished 信号随上升沿一次）。 */
    uint8_t m_isWrite;                         /**< true=写请求 false=读请求（创建时定死）。 */
    uint8_t m_nodeId;                          /**< 目标节点号（1~127）。 */
    uint16_t m_index;                          /**< 对象字典索引。 */
    uint8_t m_subIndex;                        /**< 子索引。 */
    uint32_t m_abortCode;                      /**< SDO abort 终止码（0=无）。 */
    XString* m_errorString;                    /**< 错误/abort 文案（深拷贝持有；NULL=未设置）。 */
    uint8_t m_data[4];                         /**< expedited 结果数据（小端靠左，≤4 字节）。 */
    uint8_t m_dataLen;                         /**< 结果数据字节数（0~4）。 */
    uint64_t m_startMs;                        /**< 本回合开始时刻（ms，pump 超时判据）。 */
    uint8_t m_retryCount;                      /**< 已重试次数。 */
    uint8_t m_isSegmented;                     /**< [二期预留] true=分段传输会话。 */
    uint32_t m_expectTotalLen;                 /**< [二期预留] 分段期望总长度。 */
    uint8_t m_abandoned;                       /**< 已摘手标志（abandonReply 幂等基座：
                                                    首摘 true 并出表、再摘 false；
                                                    终结 Reply 首摘同样 true——
                                                    「deleteLater 前先摘手」契约对
                                                    已终结回合成立）。 */
} XCanOpenSdoReply;

/******************************************************************************************
 * 类初始化/实例创建接口
 ******************************************************************************************/

/**
 * @brief 初始化 XCanOpenSdoReply 虚函数表（继承 XObject，仅重载 Deinit）。
 */
XVtable* XCanOpenSdoReply_class_init(void);

/**
 * @brief 堆上创建 SDO 回复实例（显式内存类型版）。
 * @param memory 内存分配器类型
 * @param isWrite true=写请求 false=读请求
 * @param nodeId 目标节点号（1~127，越界值不校验由调用方保证）
 * @param index 对象字典索引
 * @param subIndex 子索引
 * @return 新对象（调用方 deleteLater 释放；删除前必须先经 SdoClient
 *         abandonReply 摘手）；内存分配失败返回 NULL
 */
XCanOpenSdoReply* XCanOpenSdoReply_create_ex(XMemoryType memory, bool isWrite, uint8_t nodeId,
                                             uint16_t index, uint8_t subIndex);

/**
 * @brief 初始化已分配的 SDO 回复实例（全指针显式置 NULL 含 m_errorString）。
 */
void XCanOpenSdoReply_init(XCanOpenSdoReply* reply, bool isWrite, uint8_t nodeId,
                           uint16_t index, uint8_t subIndex);

/******************************************************************************************
 * 查询 API
 ******************************************************************************************/

/** @brief 当前状态；reply 为 NULL 返回 No_Started。 */
XCanOpenSdoReply_State XCanOpenSdoReply_state(const XCanOpenSdoReply* reply);

/** @brief 是否已终结（三终态任一）。 */
bool XCanOpenSdoReply_isFinished(const XCanOpenSdoReply* reply);

/** @brief 是否成功终结（Finished 且 abortCode==0）。 */
bool XCanOpenSdoReply_isSuccess(const XCanOpenSdoReply* reply);

/** @brief abort 终止码（0=无）。 */
uint32_t XCanOpenSdoReply_abortCode(const XCanOpenSdoReply* reply);

/** @brief 结果数据只读借用（内部存储，禁止释放）；dataLen 见 dataLen()。 */
const uint8_t* XCanOpenSdoReply_data_const(const XCanOpenSdoReply* reply);

/** @brief 结果数据字节数（0~4）。 */
uint8_t XCanOpenSdoReply_dataLen(const XCanOpenSdoReply* reply);

/**
 * @brief 取结果为 uint32（小端；dataLen<4 返回 false fail-closed——短数据
 *        不得按宽读取，XModbusPdu「先整组校验再写入」同口径）。
 * @param out 输出值
 * @return 成功 true；reply/out 为 NULL 或 dataLen<4 返回 false
 */
bool XCanOpenSdoReply_valueU32(const XCanOpenSdoReply* reply, uint32_t* out);

/**
 * @brief 错误/abort 文案（NULL 安全）。
 * @return 内部借用文案；未设置或 reply 为 NULL 返回空串（恒非 NULL）
 */
const char* XCanOpenSdoReply_errorText_const(const XCanOpenSdoReply* reply);

/******************************************************************************************
 * 信号接口（形参用枚举类型；发射侧转 int 局部量打包——XModbusReply.h:335 /
 * XCanBusDevice.h:498 / XModbusHub.c:3365 三处口径）
 ******************************************************************************************/

/**
 * @brief 触发 finished 信号（无参）。
 * @note  三终结路径（Finished/Timeout/Aborted）都收敛到本信号（上升沿一次）；
 *        由 Protected 的 setState/setAbort 内部发射（骨架不发射）。
 */
void* XCanOpenSdoReply_finished_signal(XCanOpenSdoReply* reply);

/**
 * @brief 触发 stateChanged 信号。
 * @param state 新状态（XCanOpenSdoReply_State）
 */
void* XCanOpenSdoReply_stateChanged_signal(XCanOpenSdoReply* reply, XCanOpenSdoReply_State state);

/**
 * @brief 触发 errorOccurred 信号。
 * @param abortCode SDO abort 终止码（XCanOpenAbortCode 或厂商码）
 */
void* XCanOpenSdoReply_errorOccurred_signal(XCanOpenSdoReply* reply, uint32_t abortCode);

/******************************************************************************************
 * 内存管理宏（create 默认内存包装 + deleteLater）
 ******************************************************************************************/

#define XCanOpenSdoReply_deleteLater   XObject_deleteLater
#define XCanOpenSdoReply_deinitLater   XObject_deinitLater

#ifdef __cplusplus
}
#endif

/* XClass create API default-memory wrappers. */
#undef XCanOpenSdoReply_create
#define XCanOpenSdoReply_create(...) XCanOpenSdoReply_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, __VA_ARGS__)

#endif /* XCANOPENSDOREPLY_H */

#endif /* XCANOPEN_SDO_ON */
#endif /* XCANOPEN_ON */
#endif /* XCAN_ON */
#endif /* XPROTOCOL_ON */
