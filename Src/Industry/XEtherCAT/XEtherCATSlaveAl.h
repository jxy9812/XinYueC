/**
 * @file       XEtherCATSlaveAl.h
 * @brief      EtherCAT 从站应用层（AL）状态机：INIT/PREOP/SAFEOP/OP 与错误码。
 * @details    [2026-12-14] 照 SOES esc.c 的 AL 处理实现：
 *             - 目标状态取自 AL 控制寄存器 0x0120（低 4 位），错误确认位 0x10；
 *             - INIT→PREOP 要求 SM0/SM1 已激活（0x0800+8n 块偏移 6 的 bit0）
 *               且 EEPROM 配置寄存器 0x0500 的 bit0 = 1（EEPROM 归 PDI）；
 *             - PREOP→SAFEOP 要求 SM2/SM3 已激活、长度非 0，且有激活的
 *               输出 FMMU（类型 2，物理窗口落在 SM2 内）与输入 FMMU
 *               （类型 1，物理窗口落在 SM3 内）；
 *             - SAFEOP→OP 还要求过程数据至少见过一帧（由 XEtherCATSlave 的
 *               过程数据观测标志提供，软件 ESC 在读写 SM2/SM3 窗口时置位）。
 *
 *             错误措辞与 SOES esc.h 的 ALERR_* 逐值一致；BOOT 不支持。
 *             “AL 控制写带 0x10 = 确认错误”：清错误位与状态码；请求回 INIT
 *             （裸 0x01，不带 0x10）同样视作错误确认（SOES esc.c 1113~1122：
 *             ac == ESCinit 走确认分支）。若同一次写还带了与当前状态不同的
 *             目标状态，则按一次新的状态请求处理（与 SOES esc.c 的掩码/分派
 *             同款）。SAFEOP→SAFEOP 同状态重校失败照 SOES 降到 PREOP|ERR。
 *
 *             本模块不分配内存、不阻塞、不建线程；AL 状态由调用方持有。
 */
#ifndef XETHERCAT_SLAVE_AL_H
#define XETHERCAT_SLAVE_AL_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>

#include "XEtherCATTypes.h"
#include "XEtherCATSlave_config.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON

/* ==================== AL 错误码（SOES esc.h 的 ALERR_* 同名同值） ==================== */

/** @brief 无错误。 */
#define XETHERCAT_SLAVE_ALERR_NONE                 0x0000u
/** @brief 非法状态切换（如 INIT→SAFEOP、PREOP→OP）。 */
#define XETHERCAT_SLAVE_ALERR_INVALID_STATE_CHANGE 0x0011u
/** @brief 未知状态（低 4 位不是 1/2/4/8）。 */
#define XETHERCAT_SLAVE_ALERR_UNKNOWN_STATE        0x0012u
/** @brief 不支持 BOOT 状态。 */
#define XETHERCAT_SLAVE_ALERR_BOOT_NOT_SUPPORTED   0x0013u
/** @brief 邮箱配置非法（SM0/SM1 未激活或窗口非法）。 */
#define XETHERCAT_SLAVE_ALERR_INVALID_MBX_CONFIG   0x0016u
/** @brief SM 配置非法（SM2/SM3 窗口越出 DPRAM）。 */
#define XETHERCAT_SLAVE_ALERR_INVALID_SM_CONFIG    0x0017u
/** @brief 无有效输入（输入 FMMU 未建立）。 */
#define XETHERCAT_SLAVE_ALERR_NO_VALID_INPUTS      0x0018u
/** @brief 无有效输出（输出 FMMU 未建立）。 */
#define XETHERCAT_SLAVE_ALERR_NO_VALID_OUTPUTS     0x0019u
/** @brief 看门狗错误（S12 的 SM 看门狗使用）。 */
#define XETHERCAT_SLAVE_ALERR_WATCHDOG             0x001Bu
/** @brief 输出 SM 非法（SM2 未激活）。 */
#define XETHERCAT_SLAVE_ALERR_INVALID_OUTPUT_SM    0x001Du
/** @brief 输入 SM 非法（SM3 未激活）。 */
#define XETHERCAT_SLAVE_ALERR_INVALID_INPUT_SM     0x001Eu
/** @brief 无有效输入输出（SAFEOP→OP 前还没见过过程数据）。 */
#define XETHERCAT_SLAVE_ALERR_NO_VALID_IO          0x002Bu
/** @brief 分布式时钟同步配置非法（S12 的 DC SYNC 校验使用）。 */
#define XETHERCAT_SLAVE_ALERR_DC_INVALID_SYNC      0x0030u

/**
 * @brief AL 状态变化回调。
 * @param ctx 注册时给的上下文。
 * @param from 变化前状态（XEtherCATState）。
 * @param to 变化后状态（XEtherCATState）。
 * @note  只在状态真的发生切换时调用；错误置位/错误确认不算状态切换。
 */
typedef void (*XEtherCATSlaveAlHook)(void* ctx, XEtherCATState from, XEtherCATState to);

/**
 * @brief AL 状态机实例（值语义，由协议栈核心持有）。
 */
typedef struct XEtherCATSlaveAl {
    XEtherCATState m_state;      /**< 当前状态（低 4 位，不含错误位）。 */
    uint16_t m_status;           /**< 0x0130 原始值（状态 + 错误位）。 */
    uint16_t m_statusCode;       /**< 0x0134 状态码（XETHERCAT_SLAVE_ALERR_*）。 */
    uint32_t m_transitions;      /**< 成功状态切换次数（诊断）。 */
    XEtherCATSlaveAlHook m_hook; /**< 状态变化回调；NULL = 无。 */
    void* m_hookCtx;             /**< 回调上下文。 */
} XEtherCATSlaveAl;

/** @brief 初始化 AL 状态机为 INIT / 无错误。 */
void XEtherCATSlaveAl_init(XEtherCATSlaveAl* al);

/** @brief 注册状态变化回调（hook 为空等价于注销）。 */
void XEtherCATSlaveAl_setHook(XEtherCATSlaveAl* al, XEtherCATSlaveAlHook hook, void* ctx);

/**
 * @brief 处理一次 AL 控制写（0x0120 的值）。
 * @param slave 协议栈实例（提供 ESC 访问器与过程数据观测标志）。
 * @param controlValue 0x0120 的 16 位值（低 4 位目标状态、bit4 错误确认）。
 * @return 本次控制字被处理 true；错误未确认且不是确认写、参数非法 false。
 * @note  处理结果写回 0x0130/0x0134（内置软件 ESC 走 setAlStatus，外部后端
 *        走寄存器写）。
 */
bool XEtherCATSlaveAl_handleControl(XEtherCATSlave* slave, uint16_t controlValue);

/** @brief 当前状态（XEtherCATState）；al 为空返回 INIT。 */
XEtherCATState XEtherCATSlaveAl_state(const XEtherCATSlaveAl* al);

/** @brief 0x0130 原始状态值（含错误位）。 */
uint16_t XEtherCATSlaveAl_status(const XEtherCATSlaveAl* al);

/** @brief 0x0134 状态码。 */
uint16_t XEtherCATSlaveAl_code(const XEtherCATSlaveAl* al);

/* ==================== 纯函数原子（VirtualSlave 测试替身共用） ==================== */

/** @brief AL 控制字里的目标状态（低 4 位状态掩码；ACK 位被剥掉）。 */
uint8_t XEtherCATSlaveAl_targetState(uint16_t controlValue);

/** @brief 清除 AL 状态的错误位（ACK 口径：不改状态位）。 */
uint16_t XEtherCATSlaveAl_clearErrorBit(uint16_t status);

/** @brief 给状态值打错误位（被拒切换/错误收口用）。 */
uint16_t XEtherCATSlaveAl_withErrorBit(uint8_t state);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_SLAVE_AL_H */
