/**
 * @file       XEtherCATSlaveEmcy.h
 * @brief      EtherCAT 从站 Emergency（EMCY）队列与邮箱发送。
 * @details    [2026-12-14] 应用经 raiseEmergency 把一条 EMCY 排进容量 8 的
 *             环形队列（框架件 XCircularQueue，值语义 FIFO；队满丢最旧并
 *             计数——最新的告警永远保留）。协议栈 run 推进发送：SM1 邮箱
 *             空闲（状态 bit3 清）且 AL 已到 PREOP 时，把队头打包成 CoE
 *             服务 0x01 的邮箱帧写入 SM1 并置「满」位，由主站读走。
 *
 *             邮箱帧布局（照 SOEM ec_emcyt，全小端）：
 *               [0..1] 长度   [2..3] 地址   [4] 优先级
 *               [5]    类型（低 4 位 CoE，高 4 位计数器 1..15）
 *               [6..7] CoE 服务 u16（0x01 << 12）
 *               [8..9] 错误码 u16   [10] 错误寄存器 u8   [11..] 厂商数据
 *
 *             队列缓冲是 XCircularQueue_init 分配的一小块堆内存
 *             （释放走框架类析构 XClassDeinit，不自写 _deinit）；除此之外不分配、不阻塞、
 *             不建线程。
 */
#ifndef XETHERCAT_SLAVE_EMCY_H
#define XETHERCAT_SLAVE_EMCY_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>

#include "XEtherCATTypes.h"
#include "XEtherCATSlave_config.h"
#include "XCircularQueue.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON

#if !XCircularQueue_ON
#error "XEtherCATSlaveEmcy 需要框架 XCircularQueue（XContainerConfig.h）"
#endif

/** @brief EMCY 队列容量（条）。 */
#define XETHERCAT_SLAVE_EMCY_CAPACITY 8u
/** @brief 单条 EMCY 厂商数据的最大字节数（超出整条拒绝，不截断）。 */
#define XETHERCAT_SLAVE_EMCY_DATA_MAX XETHERCAT_EMCY_DATA_MAX

/**
 * @brief 一条 EMCY（队列元素，值语义）。
 */
typedef struct XEtherCATSlaveEmcyMsg {
    uint16_t m_code;                       /**< 错误码（u16，线上小端）。 */
    uint8_t  m_reg;                        /**< 错误寄存器（u8）。 */
    uint8_t  m_len;                        /**< 厂商数据字节数（≤ 8）。 */
    uint8_t  m_data[XETHERCAT_SLAVE_EMCY_DATA_MAX]; /**< 厂商数据。 */
} XEtherCATSlaveEmcyMsg;

/**
 * @brief EMCY 队列实例（由 XEtherCATSlave 持有）。
 */
typedef struct XEtherCATSlaveEmcy {
    XCircularQueue m_queue; /**< 环形队列（容量 8，框架件）。 */
    uint32_t m_dropped;     /**< 队满丢最旧的条数。 */
    uint32_t m_sent;        /**< 已写进 SM1 的条数。 */
    uint8_t  m_counter;     /**< 邮箱类型字节的计数器（1..15 回绕）。 */
    uint8_t  m_ready;       /**< 1 = 队列初始化成功（OOM 时 push 全拒）。 */
    uint8_t  m_reserved0[2];/**< 对齐。 */
} XEtherCATSlaveEmcy;

/** @brief 初始化（分配队列缓冲；容量 0 = OOM，之后 push 全部拒绝）。
 *  @note  可重入：上次缓冲未释放时 init 先释放。实例废弃的释放走框架类
 *         析构——对 m_queue 调 XClassDeinit（本模块不自写 _deinit，仓库约定）。 */
void XEtherCATSlaveEmcy_init(XEtherCATSlaveEmcy* emcy);

/**
 * @brief 压入一条 EMCY（队满丢最旧并记数）。
 * @return 受理 true；参数非法/len 超上限/队列不可用 false。
 */
bool XEtherCATSlaveEmcy_push(XEtherCATSlaveEmcy* emcy, uint16_t code, uint8_t reg,
                             const uint8_t* data, uint8_t len);

/** @brief 取走队头（队列空 false）。 */
bool XEtherCATSlaveEmcy_pop(XEtherCATSlaveEmcy* emcy, XEtherCATSlaveEmcyMsg* out);

/** @brief 队列是否为空。 */
bool XEtherCATSlaveEmcy_empty(const XEtherCATSlaveEmcy* emcy);

/** @brief 队列当前条数。 */
uint32_t XEtherCATSlaveEmcy_count(const XEtherCATSlaveEmcy* emcy);

/** @brief 队满丢最旧的累计条数。 */
uint32_t XEtherCATSlaveEmcy_dropped(const XEtherCATSlaveEmcy* emcy);

/** @brief 已写进 SM1 的累计条数。 */
uint32_t XEtherCATSlaveEmcy_sent(const XEtherCATSlaveEmcy* emcy);

/**
 * @brief 取下一个邮箱类型字节的计数器（1..15 回绕；从站主动发的邮箱每帧 +1）。
 * @param emcy 实例；NULL = 返回 1。
 */
uint8_t XEtherCATSlaveEmcy_nextCounter(XEtherCATSlaveEmcy* emcy);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_SLAVE_EMCY_H */
