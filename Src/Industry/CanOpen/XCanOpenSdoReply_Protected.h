/**
 * @file XCanOpenSdoReply_Protected.h
 * @brief SDO 回复内部迁移接口——**仅供子类和内部实现使用**
 *        （消费方：XCanOpenSdoClient / XCanOpenMaster 配置映射推进；测试
 *        假后端亦可经此驱动状态机）。调用方不得在业务代码里直接用。
 */

#include "XCanOpen_config.h"
#if XPROTOCOL_ON
#if XCAN_ON
#if XCANOPEN_ON
#if XCANOPEN_SDO_ON

#ifndef XCANOPENSDOREPLY_PROTECTED_H
#define XCANOPENSDOREPLY_PROTECTED_H

#include "XCanOpenSdoReply.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 状态迁移（Protected）：进终态（Finished/Timeout/Aborted）联动
 *        m_finished 上升沿发 finished（XModbusReply.c:218-230 同款收口）。
 * @note  同态幂等（无迁移无信号）；errorOccurred 由调用方按需先发。
 */
void XCanOpenSdoReply_setState(XCanOpenSdoReply* reply, XCanOpenSdoReply_State state);

/**
 * @brief 填充 expedited 结果（Protected）：深拷贝 data 前 dataLen 字节。
 * @param data 源数据（小端靠左，≤4 字节）；NULL 时不改动
 * @param dataLen 数据字节数（>4 夹到 4）
 */
void XCanOpenSdoReply_fillResult(XCanOpenSdoReply* reply, const uint8_t* data, uint8_t dataLen);

/**
 * @brief abort 终结（Protected）：文案深拷贝进 m_errorString（先删旧串
 *        再建）→ errorOccurred → setState(Aborted)（errorOccurred 紧跟
 *        finished，一次终结；终态不复活）。
 * @param code SDO abort 终止码
 * @param text 文案（UTF-8 借用，函数内深拷贝；NULL 时只存码）
 */
void XCanOpenSdoReply_setAbort(XCanOpenSdoReply* reply, uint32_t code, const char* text);

#ifdef __cplusplus
}
#endif

#endif /* XCANOPENSDOREPLY_PROTECTED_H */

#endif /* XCANOPEN_SDO_ON */
#endif /* XCANOPEN_ON */
#endif /* XCAN_ON */
#endif /* XPROTOCOL_ON */
