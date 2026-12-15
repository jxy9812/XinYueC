/**
 * @file       XEtherCATVirtualNetwork.c
 * @brief      多台虚拟从站组成的一条线式 EtherCAT 网段实现。
 */
#include "XEtherCATVirtualNetwork.h"
#include "XEtherCATVirtualSlave.h"
#include "XEtherCATFrame.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_VIRTUAL_ON

#include "XMemory.h"
#include <string.h>

/* ==================== 转发辅助 ==================== */

/**
 * @brief 一次转发跳：把帧里自动增量/广播类数据报的 position 字段加 1。
 * @details 与真实 ESC 一致（Beckhoff Hardware Data Sheet Section I v2.5 p.32）：
 *          APRD/APWR/APRW/ARMW 与广播 BRD/BWR/BRW 在经过每台时都会把 position
 *          字段（ADP）加 1。所以主站线上值写 `0 - position` 时，第 position
 *          台的到达值为 0；回环后的 ADP 比请求值多 N。
 */
static void xethercatNetworkAdvanceAdp(uint8_t* response, uint32_t len)
{
    XEtherCATFrameParser parser;
    XEtherCATDatagram dg;

    if (!response || len < XETHERCAT_ETH_HEADER_LEN + XETHERCAT_FRAME_HEADER_LEN) return;
    if (!XEtherCATFrameParser_init(&parser, response, len)) return;
    while (XEtherCATFrameParser_next(&parser, &dg)) {
        uint8_t* adp;
        if (dg.m_command != (uint8_t)XEtherCATCommand_APRD &&
            dg.m_command != (uint8_t)XEtherCATCommand_APWR &&
            dg.m_command != (uint8_t)XEtherCATCommand_APRW &&
            dg.m_command != (uint8_t)XEtherCATCommand_ARMW &&
            dg.m_command != (uint8_t)XEtherCATCommand_BRD &&
            dg.m_command != (uint8_t)XEtherCATCommand_BWR &&
            dg.m_command != (uint8_t)XEtherCATCommand_BRW)
            continue;
        /* 数据报头 10 字节：命令1 + 索引1 + ADP2 + ADO2 + 长度2 + 中断2；
         * m_data 指向数据区（头后 10 字节），故 ADP 在 m_data 前 8 字节。 */
        adp = (uint8_t*)dg.m_data - 8u;
        XEtherCAT_writeU16(adp, (uint16_t)(XEtherCAT_readU16(adp) + 1u));
    }
}

/* ==================== 构造/配置 ==================== */

XEtherCATVirtualNetwork* XEtherCATVirtualNetwork_create(void)
{
    return (XEtherCATVirtualNetwork*)XMemory_calloc(
        1, sizeof(XEtherCATVirtualNetwork), XCLASS_DEFAULT_MEMORY_TYPE);
}

void XEtherCATVirtualNetwork_delete(XEtherCATVirtualNetwork* net)
{
    if (net) XMemory_free(net, XCLASS_DEFAULT_MEMORY_TYPE);
}

void XEtherCATVirtualNetwork_setNodeCount(XEtherCATVirtualNetwork* net, uint16_t count)
{
    uint16_t i;
    if (!net) return;
    if (count > XETHERCAT_MAX_SLAVES) count = (uint16_t)XETHERCAT_MAX_SLAVES;
    /* 缩小拓扑时清掉超出新槽位数的旧节点，避免下次扩大时残留。 */
    for (i = count; i < (uint16_t)XETHERCAT_MAX_SLAVES; ++i) {
        net->m_nodes[i].m_fn = NULL;
        net->m_nodes[i].m_user = NULL;
    }
    net->m_nodeCount = count;
}

void XEtherCATVirtualNetwork_setNode(XEtherCATVirtualNetwork* net, uint16_t index,
                                     XEtherCATPortVirtualSlaveFn fn, void* user)
{
    if (!net || index >= net->m_nodeCount) return;
    net->m_nodes[index].m_fn = fn;
    net->m_nodes[index].m_user = user;
}

void XEtherCATVirtualNetwork_setHopDelayNs(XEtherCATVirtualNetwork* net, uint64_t ns)
{
    if (net) net->m_hopDelayNs = ns;
}

void XEtherCATVirtualNetwork_setEscDelayNs(XEtherCATVirtualNetwork* net, uint64_t ns)
{
    if (net) net->m_escDelayNs = ns;
}

void XEtherCATVirtualNetwork_setTimeNs(XEtherCATVirtualNetwork* net, uint64_t ns)
{
    if (net) net->m_timeNs = ns;
}

uint64_t XEtherCATVirtualNetwork_timeNs(const XEtherCATVirtualNetwork* net)
{
    return net ? net->m_timeNs : 0u;
}

void XEtherCATVirtualNetwork_advanceNs(XEtherCATVirtualNetwork* net, uint64_t ns)
{
    if (net) net->m_timeNs = net->m_timeNs + ns;
}

/* ==================== 逐跳时间模型 ==================== */

/**
 * @brief 端口 0 去程到达时间 A(i) = T0 + (i + 1) × Dc + i × De。
 * @note  Dc = m_hopDelayNs（每段线缆），De = m_escDelayNs（每台 ESC 内部）。
 */
static uint64_t xethercatNetworkForwardNs(const XEtherCATVirtualNetwork* net, uint16_t position)
{
    uint64_t t0 = net->m_timeNs;
    uint64_t dc = net->m_hopDelayNs;
    uint64_t de = net->m_escDelayNs;
    return t0 + (uint64_t)(position + 1u) * dc + (uint64_t)position * de;
}

/**
 * @brief 端口 1 回程到达时间 R(i)。
 * @details R(N-1) = A(N-1) + 2 × De（末端环回按一次内部延时计）；
 *          R(i) = R(i+1) + Dc + De，展开成闭式即
 *          R(i) = A(N-1) + 2 × De + (N-1-i) × (Dc + De)。
 */
static uint64_t xethercatNetworkReturnNs(const XEtherCATVirtualNetwork* net, uint16_t position)
{
    uint16_t n = net->m_nodeCount;
    uint64_t last;

    if (n <= position) n = (uint16_t)(position + 1u);
    last = xethercatNetworkForwardNs(net, (uint16_t)(n - 1u));
    last = last + 2u * net->m_escDelayNs;
    return last + (uint64_t)(n - 1u - position) * (net->m_hopDelayNs + net->m_escDelayNs);
}

void XEtherCATVirtualNetwork_timeFn(void* user, uint8_t what, uint16_t position, uint64_t* outNs)
{
    XEtherCATVirtualNetwork* net = (XEtherCATVirtualNetwork*)user;
    if (!outNs) return;
    if (!net) {
        *outNs = 0u;
        return;
    }
    switch (what) {
    case 0u:
        *outNs = xethercatNetworkForwardNs(net, position);
        break;
    case 1u:
        *outNs = xethercatNetworkReturnNs(net, position);
        break;
    case 2u:
        /* 原始 DC 计数 = 当前网段时间 + (position + 1) × Dc + position × De，
         * 与 A(position) 同式（不含回程）。 */
        *outNs = xethercatNetworkForwardNs(net, position);
        break;
    default:
        *outNs = 0u;
        break;
    }
}

void XEtherCATVirtualNetwork_bindClock(XEtherCATVirtualNetwork* net,
                                       struct XEtherCATVirtualSlave* slave)
{
    if (!net || !slave) return;
    XEtherCATVirtualSlave_setTimeFn(slave, XEtherCATVirtualNetwork_timeFn, net);
}

/* ==================== 帧处理 ==================== */

uint32_t XEtherCATVirtualNetwork_exchange(void* user, const uint8_t* frame, uint32_t len,
                                          uint8_t* response, uint32_t cap)
{
    XEtherCATVirtualNetwork* net = (XEtherCATVirtualNetwork*)user;
    uint8_t requestSrc[6];
    uint8_t lastSrc[6];
    uint16_t i;

    if (!net || !frame || !response || cap < len ||
        len > XETHERCAT_MAX_FRAME_LEN ||
        !XEtherCATFrame_isEtherCAT(frame, len))
        return 0u;

    /* 请求帧先拷进应答缓冲；源 MAC 先记下来，回环时用。 */
    memcpy(response, frame, len);
    memcpy(requestSrc, frame + 6u, 6u);
    memcpy(lastSrc, requestSrc, 6u); /* 没有有效节点时源 MAC 回落到请求源 */

    for (i = 0u; i < net->m_nodeCount; ++i) {
        const XEtherCATVirtualNetworkNode* node = &net->m_nodes[i];
        /* 从站实现会把应答目的 MAC 写成调用时缓冲里的源 MAC；每台调用前
         * 都恢复成请求源 MAC，目的 MAC 才不会在第二台起变成上一台的 MAC。 */
        memcpy(response + 6u, requestSrc, 6u);
        if (node->m_fn) {
            if (node->m_fn(node->m_user, response, len, response, cap) == 0u)
                return 0u; /* 任一节点拒绝处理 → 整帧无应答 */
            /* 节点把自己的 MAC 写到了缓冲 [6..11]，记为最后一个有效节点的 MAC。 */
            memcpy(lastSrc, response + 6u, 6u);
        }
        /* 真实 ESC 边收边转发：本槽位（含空槽位）转发时 position 字段 +1，
         * 故第 i 台看到的是线上值 + i，回环后的 ADP 比请求值多 N。 */
        xethercatNetworkAdvanceAdp(response, len);
    }

    /* 回环：应答目的 MAC = 请求源 MAC，源 MAC = 最后一个有效节点的 MAC。 */
    memcpy(response + 0u, requestSrc, 6u);
    memcpy(response + 6u, lastSrc, 6u);
    return len;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_VIRTUAL_ON */
