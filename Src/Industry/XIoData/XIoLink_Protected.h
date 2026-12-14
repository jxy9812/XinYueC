/**
 * @file       XIoLink_Protected.h
 * @brief      链路实现专用入口：向事件接收者投递链路事件。
 * @details    [2026-12-06 XIoData 第 4 代] 只有 XIoLink 的**子类实现文件**应当
 *             包含本头。通道组一侧不包含它——通道组只登记接收者。
 *
 *             [何时可以发] 任何时候，包括在自己的虚槽返回之前。通道组保证对上层的
 *             信号晚于当前调用栈退出才发射。
 *
 *             [事件里的借用指针] BlockData 的 m_data 只在接收函数返回前有效，
 *             接收方要留必须自己拷贝；链路发完可以立即复用那块缓冲。
 */
#ifndef XIOLINK_PROTECTED_H
#define XIOLINK_PROTECTED_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XIoLink.h"

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

/**
 * @brief 向事件接收者投递一个链路事件。
 * @param link 链路；NULL 无操作。
 * @param event 事件；不能为 NULL，仅在调用期间被读取。
 * @return 无。无接收者时静默丢弃。
 */
void XIoLink_emitEvent(XIoLink* link, const XIoLinkEvent* event);

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */

#ifdef __cplusplus
}
#endif

#endif /* XIOLINK_PROTECTED_H */
