/**
 * @file       XEtherCATSlaveEmcy.c
 * @brief      EtherCAT 从站 Emergency（EMCY）队列实现（框架 XCircularQueue）。
 * @details    队列容量 8（XCircularQueue 内部容量 9，一个空位判满）。队满
 *             时的口径是「丢最旧、保留最新」：先 receive 弹出队头并记一次
 *             dropped，再 push 新条目。发送侧（SM1 邮箱帧的组装）在协议栈
 *             核心 XEtherCATSlave.c 的 run 里推进——本模块只管队列本身。
 */
#include "XEtherCATSlaveEmcy.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON

#include <string.h>

/* ==================== 小工具 ==================== */

/** @brief 基类指针（XCircularQueue 的队列接口都挂在 XQueueBase 上）。 */
static XQueueBase* xethercatSlaveEmcyQueue(XEtherCATSlaveEmcy* emcy)
{
    return (XQueueBase*)&emcy->m_queue;
}

static const XContainer* xethercatSlaveEmcyQueueConst(const XEtherCATSlaveEmcy* emcy)
{
    return (const XContainer*)&emcy->m_queue;
}

/* ==================== 公开接口 ==================== */

void XEtherCATSlaveEmcy_init(XEtherCATSlaveEmcy* emcy)
{
    if (!emcy) return;
    /* 可重入：上次 init 的缓冲还没释放就先释放（仓库约定不自写 _deinit，
     * 释放走框架类析构；实例最终废弃时由持有方对 m_queue 调 XClassDeinit）。 */
    if (emcy->m_ready) XClassDeinit(&emcy->m_queue);
    memset(emcy, 0, sizeof(*emcy));
    XCircularQueue_init(&emcy->m_queue, sizeof(XEtherCATSlaveEmcyMsg),
                        XETHERCAT_SLAVE_EMCY_CAPACITY);
    /* OOM 时 init 内部直接返回（容量 0）：记下可用位，push/pop 全部拒绝。 */
    emcy->m_ready =
        (XContainer_capacity_base(xethercatSlaveEmcyQueueConst(emcy)) > 0u) ? 1u : 0u;
}

bool XEtherCATSlaveEmcy_push(XEtherCATSlaveEmcy* emcy, uint16_t code, uint8_t reg,
                             const uint8_t* data, uint8_t len)
{
    XEtherCATSlaveEmcyMsg msg;
    XEtherCATSlaveEmcyMsg oldest;

    if (!emcy || emcy->m_ready == 0u) return false;
    if (len > XETHERCAT_SLAVE_EMCY_DATA_MAX) return false;
    if (data == NULL && len > 0u) return false;
    memset(&msg, 0, sizeof(msg));
    msg.m_code = code;
    msg.m_reg = reg;
    msg.m_len = len;
    if (len > 0u) memcpy(msg.m_data, data, (size_t)len);
    /* 队满：丢最旧（保留最新告警），记一次 dropped。 */
    if (XCircularQueue_isFull_base(xethercatSlaveEmcyQueue(emcy))) {
        memset(&oldest, 0, sizeof(oldest));
        if (XCircularQueue_receive_base(xethercatSlaveEmcyQueue(emcy), &oldest))
            ++emcy->m_dropped;
    }
    if (!XCircularQueue_push_base(xethercatSlaveEmcyQueue(emcy), &msg)) return false;
    return true;
}

bool XEtherCATSlaveEmcy_pop(XEtherCATSlaveEmcy* emcy, XEtherCATSlaveEmcyMsg* out)
{
    if (!emcy || emcy->m_ready == 0u || !out) return false;
    memset(out, 0, sizeof(*out));
    return XCircularQueue_receive_base(xethercatSlaveEmcyQueue(emcy), out);
}

bool XEtherCATSlaveEmcy_empty(const XEtherCATSlaveEmcy* emcy)
{
    if (!emcy || emcy->m_ready == 0u) return true;
    return XContainer_isEmpty_base(xethercatSlaveEmcyQueueConst(emcy));
}

uint32_t XEtherCATSlaveEmcy_count(const XEtherCATSlaveEmcy* emcy)
{
    if (!emcy || emcy->m_ready == 0u) return 0u;
    return (uint32_t)XContainer_size_base(xethercatSlaveEmcyQueueConst(emcy));
}

uint32_t XEtherCATSlaveEmcy_dropped(const XEtherCATSlaveEmcy* emcy)
{
    return emcy ? emcy->m_dropped : 0u;
}

uint32_t XEtherCATSlaveEmcy_sent(const XEtherCATSlaveEmcy* emcy)
{
    return emcy ? emcy->m_sent : 0u;
}

uint8_t XEtherCATSlaveEmcy_nextCounter(XEtherCATSlaveEmcy* emcy)
{
    if (!emcy) return 1u;
    ++emcy->m_counter;
    if (emcy->m_counter == 0u || emcy->m_counter > 15u) emcy->m_counter = 1u;
    return emcy->m_counter;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON */
