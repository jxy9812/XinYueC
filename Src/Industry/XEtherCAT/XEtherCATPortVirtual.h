/**
 * @file       XEtherCATPortVirtual.h
 * @brief      进程内虚拟 EtherCAT 端口：无硬件回归/仿真的异步口。
 * @details    发送时把帧放进待处理槽并启动 0ms（可配延迟）定时器；定时器
 *             到点后调用登记的虚拟从站函数，把应答帧经 XEtherCATPort_emitFrame
 *             交付。这样"发送受理"与"收帧完成"天然分离，且完成一定晚于
 *             SendFrame 返回（不在发送调用栈里同步应答）。
 *
 *             虚拟从站函数返回 0 表示丢帧（用于超时/重试用例）。
 */
#ifndef XETHERCAT_PORT_VIRTUAL_H
#define XETHERCAT_PORT_VIRTUAL_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XEtherCATPort.h"
#include "XTimer.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON

/**
 * @brief 虚拟从站处理一帧请求并填应答。
 * @param user 上下文。
 * @param frame 请求帧（含 Ethernet 头）。
 * @param len 请求帧长。
 * @param response 应答缓冲（含 Ethernet 头，由实现填写）。
 * @param cap 应答缓冲容量。
 * @return 应答帧长；0 = 不应答（模拟丢帧/从站离线）。
 */
typedef uint32_t (*XEtherCATPortVirtualSlaveFn)(void* user, const uint8_t* frame,
                                            uint32_t len, uint8_t* response,
                                            uint32_t cap);

XCLASS_DEFINE_BEGING(XEtherCATPortVirtual)
XCLASS_DEFINE_EXTEND_END(XEtherCATPortVirtual, XEtherCATPort)

/**
 * @brief 虚拟端口对象。
 */
typedef struct XEtherCATPortVirtual {
    XEtherCATPort m_base;                 /**< 基类。 */
    XEtherCATPortVirtualSlaveFn m_slave;  /**< 虚拟从站处理函数。 */
    void* m_slaveUser;                /**< 从站上下文。 */
    uint8_t m_pending[XETHERCAT_MAX_FRAME_LEN]; /**< 待处理请求帧。 */
    uint32_t m_pendingLen;            /**< 请求帧长。 */
    uint8_t m_hasPending;             /**< 1 = 有待处理请求。 */
    uint8_t m_reserved[3];            /**< 对齐。 */
    uint32_t m_delayMs;               /**< 应答延迟（毫秒）；0 = 下一轮事件循环。 */
    uint32_t m_dropCount;             /**< 还要丢多少帧（每次发送消耗 1）。 */
    XTimerId m_timer;                 /**< 0ms/延迟定时器。 */
} XEtherCATPortVirtual;

/* ==================== 工厂/配置 ==================== */

/** @brief 创建虚拟端口。 @return 端口；失败 NULL。 */
XEtherCATPort* XEtherCATPortVirtual_create(void);

/**
 * @brief 登记虚拟从站处理函数。
 * @param port 端口。
 * @param fn 处理函数；NULL = 不响应（全部丢帧）。
 * @param user 上下文。
 * @return 无。
 */
void XEtherCATPortVirtual_setSlave(XEtherCATPortVirtual* port, XEtherCATPortVirtualSlaveFn fn,
                               void* user);

/** @brief 设置应答延迟（毫秒）；0 = 下一轮事件循环。 */
void XEtherCATPortVirtual_setDelayMs(XEtherCATPortVirtual* port, uint32_t delayMs);

/** @brief 设置接下来要丢弃的帧数（模拟丢帧/超时）。 */
void XEtherCATPortVirtual_setDropCount(XEtherCATPortVirtual* port, uint32_t count);

/**
 * @brief 主动注入一帧（模拟从站主动/异步事件），立即交给收帧回调。
 * @param port 端口。
 * @param frame 帧。
 * @param len 帧长。
 * @return 交付 true。
 * @note 必须在事件循环线程调用。
 */
bool XEtherCATPortVirtual_injectFrame(XEtherCATPortVirtual* port, const uint8_t* frame,
                                  uint32_t len);

#endif

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_PORT_VIRTUAL_H */
