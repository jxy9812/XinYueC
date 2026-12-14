/**
 * @file       XVfdBind.h
 * @brief      变频器**从站约束**：这个从站比通用设备更严的地方（中立表达）。
 * @details    [2026-12-06 XIoData 第 4 代] 旧的「点绑定 / 通信组 / 绑定表」
 *             三件套已由 Industry/XIoData 的声明表（XIoTable）取代：地址、
 *             编码、采集周期都写在各品牌的 `*_<Bus>.c` 声明表里，由
 *             XIoAssembly 装配。本文件只剩一样东西——从站约束，它描述的是
 *             「一条帧能带多少、能不能连写」，属于传输层配置，不属于任何点。
 *
 *             [一个品牌可以有多份声明表]
 *             M512 走 Modbus 有 `XVfdM512_ioTable()`；将来走另一条总线再加
 *             一份，两份并存互不干扰。
 */
#ifndef XVFDBIND_H
#define XVFDBIND_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"
#include "XVfd_config.h"

#if XVFD_ON

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief 从站协议约束（中立表达；装配层翻译成传输层配置）。
 * @details 描述「这个从站比通用 Modbus 更严」的哪些方面。本结构刻意**不含
 *          任何传输层类型**，设备层因此仍不认识 Modbus。
 * @note 作用域是**从站**不是链路：一条 RTU 串口下可挂多个从站，各从站能力
 *       互不相同，约束必须与映射目标一一对应。
 * @note  [第 4 代] 「一帧读不得跨通信组」已由声明表的分块天然满足（一块就是
 *       一帧）；「只写组」是周期为 0 的块。本结构只剩单帧读上限与单寄存器写
 *       两条仍需装配层翻译。
 */
typedef struct XVfdUnitProtocol {
    uint16_t m_maxReadRegisters; /**< 单次读帧寄存器数上限（0=不限）。 */
    bool     m_rangeBarrier;     /**< 一帧读不得跨通信组边界（声明表分块后恒可满足）。 */
    bool     m_singleWriteOnly;  /**< 只支持单寄存器写。 */
} XVfdUnitProtocol;

#endif /* XVFD_ON */

#ifdef __cplusplus
}
#endif
#endif /* XVFDBIND_H */
