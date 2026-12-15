/**
 * @file       XEtherCATVirtualNetwork.h
 * @brief      多台虚拟从站组成的一条线式 EtherCAT 网段。
 * @details    网段模拟真实链路的「边收边转发」：请求帧先拷进应答缓冲，再从
 *             0 号槽位起逐台调用节点的处理函数，每台拿到「上一台处理后的同
 *             一缓冲」继续处理；全部处理完后回环。
 *
 *             [自增地址] 真实 ESC 对 APRD/APWR/APRW/ARMW 与广播 BRD/BWR/BRW
 *             在转发时把 position 字段（ADP）加 1。主站线上值写 `0 - position`
 *             （见 XEtherCATMaster.c），第 position 台收到的到达值正好是 0，
 *             所以虚拟从站按「到达值 0」判定被寻址。本层不再做别的地址改写，
 *             各节点的空槽位也照样占一个转发跳。
 *
 *             [虚拟时间源] 网段时间不自动推进：一次 exchange 期间取同一个
 *             网段时间 T0，按逐跳模型算出每台从站的到达/回程时间戳（给虚拟
 *             从站的 DC 寄存器用）。hopDelayNs 是每段线缆的延时 Dc，escDelayNs
 *             是每台 ESC 从端口 0 进、端口 1 出的内部延时 De。
 *
 *             时间模型（N = 槽位数，i = 0 基槽位）：
 *               端口 0 去程到达 A(i) = T0 + (i + 1) * Dc + i * De；
 *               端口 1 回程到达 R(N-1) = A(N-1) + 2 * De（末端环回按一次内部
 *               延时计），R(i) = R(i+1) + Dc + De；
 *               原始 DC 计数 = T0 + (position + 1) * Dc + position * De。
 */
#ifndef XETHERCAT_VIRTUAL_NETWORK_H
#define XETHERCAT_VIRTUAL_NETWORK_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XEtherCATTypes.h"
#include "XEtherCATPortVirtual.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_VIRTUAL_ON

struct XEtherCATVirtualSlave;

/**
 * @brief 网段上的一个槽位（按位置 0..nodeCount-1 排列）。
 */
typedef struct XEtherCATVirtualNetworkNode {
    XEtherCATPortVirtualSlaveFn m_fn;  /**< 节点处理函数；NULL = 空槽位。 */
    void* m_user;                      /**< 节点上下文。 */
} XEtherCATVirtualNetworkNode;

/**
 * @brief 虚拟网段（普通结构体，无虚表）。
 */
typedef struct XEtherCATVirtualNetwork {
    uint16_t m_nodeCount;              /**< 槽位数（≤ XETHERCAT_MAX_SLAVES）。 */
    uint16_t m_reserved;               /**< 对齐。 */
    uint64_t m_hopDelayNs;             /**< 每段线缆延时 Dc（纳秒）。 */
    uint64_t m_escDelayNs;             /**< 每台 ESC 端口 0→1 内部延时 De（纳秒）。 */
    uint64_t m_timeNs;                 /**< 虚拟网段时间（纳秒；exchange 期间不变）。 */
    XEtherCATVirtualNetworkNode m_nodes[XETHERCAT_MAX_SLAVES]; /**< 槽位表。 */
} XEtherCATVirtualNetwork;

/* ==================== 构造/配置 ==================== */

/** @brief 堆上创建虚拟网段（不使用时 XEtherCATVirtualNetwork_delete）。 @return 网段；失败 NULL。 */
XEtherCATVirtualNetwork* XEtherCATVirtualNetwork_create(void);

/** @brief 释放虚拟网段。 */
void XEtherCATVirtualNetwork_delete(XEtherCATVirtualNetwork* net);

/**
 * @brief 设置槽位数（超过 XETHERCAT_MAX_SLAVES 按上限截断）。
 * @param net 网段。
 * @param count 槽位数。
 * @note 超出的旧槽位会被清空，避免缩小后再扩大时残留上一条拓扑的节点。
 */
void XEtherCATVirtualNetwork_setNodeCount(XEtherCATVirtualNetwork* net, uint16_t count);

/**
 * @brief 登记一个槽位的处理函数。
 * @param net 网段。
 * @param index 槽位下标（0 基，须小于当前槽位数）。
 * @param fn 处理函数；NULL = 空槽位（不处理但仍占一个转发跳）。
 * @param user 上下文。
 */
void XEtherCATVirtualNetwork_setNode(XEtherCATVirtualNetwork* net, uint16_t index,
                                     XEtherCATPortVirtualSlaveFn fn, void* user);

/** @brief 设置每段线缆延时 Dc（纳秒；缺省 0）。 */
void XEtherCATVirtualNetwork_setHopDelayNs(XEtherCATVirtualNetwork* net, uint64_t ns);

/** @brief 设置每台 ESC 端口 0→1 内部延时 De（纳秒；缺省 0）。 */
void XEtherCATVirtualNetwork_setEscDelayNs(XEtherCATVirtualNetwork* net, uint64_t ns);

/** @brief 设置虚拟网段时间（纳秒；不自动推进）。 */
void XEtherCATVirtualNetwork_setTimeNs(XEtherCATVirtualNetwork* net, uint64_t ns);

/** @brief 取虚拟网段时间（纳秒；无效网段返回 0）。 */
uint64_t XEtherCATVirtualNetwork_timeNs(const XEtherCATVirtualNetwork* net);

/** @brief 推进虚拟网段时间（纳秒；用于测试构造 DC 同步计数场景）。 */
void XEtherCATVirtualNetwork_advanceNs(XEtherCATVirtualNetwork* net, uint64_t ns);

/* ==================== 时间源回调 ==================== */

/**
 * @brief 网段时间源回调（签名匹配 XEtherCATVirtualTimeFn）。
 * @param user XEtherCATVirtualNetwork*。
 * @param what 0 = 本帧的 A(position)；1 = 本帧的 R(position)；2 = 该位置的原始 DC 计数。
 * @param position 槽位（0 基）。
 * @param outNs 输出（纳秒）。
 * @note  一次 exchange 期间网段时间不变：同一帧里所有 what 都基于同一次取到的 T0。
 */
void XEtherCATVirtualNetwork_timeFn(void* user, uint8_t what, uint16_t position,
                                    uint64_t* outNs);

/**
 * @brief 给一台虚拟从站绑定本站的网段时间源。
 * @param net 网段。
 * @param slave 虚拟从站（XEtherCATVirtualSlave_setTimeFn(slave, timeFn, net)）。
 */
void XEtherCATVirtualNetwork_bindClock(XEtherCATVirtualNetwork* net,
                                       struct XEtherCATVirtualSlave* slave);

/* ==================== 虚拟端口回调 ==================== */

/**
 * @brief 处理一帧请求并生成应答（签名匹配 XEtherCATPortVirtualSlaveFn）。
 * @param user XEtherCATVirtualNetwork*。
 * @param frame 请求帧。
 * @param len 请求帧长。
 * @param response 应答缓冲。
 * @param cap 应答容量。
 * @return 应答帧长；参数非法/帧非法/任一节点拒绝处理返回 0。
 * @note  应先经 XEtherCATVirtualNetwork_setNodeCount/setNode 配置好拓扑，
 *        再用 XEtherCATPortVirtual_setSlave(port, XEtherCATVirtualNetwork_exchange, net)。
 */
uint32_t XEtherCATVirtualNetwork_exchange(void* user, const uint8_t* frame, uint32_t len,
                                          uint8_t* response, uint32_t cap);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_VIRTUAL_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_VIRTUAL_NETWORK_H */
