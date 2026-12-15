/**
 * @file       XEtherCATSlaveAl.c
 * @brief      EtherCAT 从站 AL 状态机实现（照 SOES esc.c 的 AL 处理）。
 * @details    状态切换只由 AL 控制寄存器（0x0120）的写入驱动：协议栈核心在
 *             run 里取 0x0120 的当前值并调用 XEtherCATSlaveAl_handleControl
 *             （见 XEtherCATSlave.c 的入口说明）。本实现没有循环/等待：
 *             一次调用要么完成一次状态切换，要么按 SOES 的错误码把当前状态
 *             打上错误位并继续停在原状态。
 */
#include "XEtherCATSlaveAl.h"
#include "XEtherCATSlave.h"
#include "XEtherCATSlaveSoftwareEsc.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON

#include <string.h>

/* ==================== 小工具 ==================== */

/** @brief 邮箱窗口至少要放得下邮箱头（长度 u16 + 地址 u16 + 优先级 + 类型）。 */
#define XETHERCAT_SLAVE_AL_MBX_MIN 6u

/* ==================== 纯函数原子 ==================== */

uint8_t XEtherCATSlaveAl_targetState(uint16_t controlValue)
{
    return (uint8_t)((uint16_t)controlValue & XETHERCAT_AL_STATE_MASK);
}

uint16_t XEtherCATSlaveAl_clearErrorBit(uint16_t status)
{
    return (uint16_t)(status & (uint16_t)~XETHERCAT_AL_ERROR_BIT);
}

uint16_t XEtherCATSlaveAl_withErrorBit(uint8_t state)
{
    return (uint16_t)((uint16_t)state | XETHERCAT_AL_ERROR_BIT);
}

/** @brief 把 AL 状态/状态码写回 ESC（内置软件 ESC 走 setAlStatus，外部后端走寄存器）。 */
static void xethercatSlaveAlStore(XEtherCATSlave* slave)
{
    if (!slave) return;
    if (slave->m_usesSoftEsc != 0u) {
        XEtherCATSlaveSoftwareEsc_setAlStatus(&slave->m_softEsc, slave->m_al.m_status,
                                              slave->m_al.m_statusCode);
    } else {
        (void)XEtherCATSlaveEsc_write16(&slave->m_esc, (uint16_t)XEtherCATReg_AlStatus,
                                        slave->m_al.m_status);
        (void)XEtherCATSlaveEsc_write16(&slave->m_esc, (uint16_t)XEtherCATReg_AlStatusCode,
                                        slave->m_al.m_statusCode);
    }
}

/**
 * @brief 读一个 SM 寄存器块（PSA/Length/Control/Status/Activate/PDI）。
 * @return 读成功 true；start/len/activate 输出（activate = 偏移 6 的 bit0）。
 */
static bool xethercatSlaveAlSmRead(XEtherCATSlave* slave, uint16_t smBase, uint16_t* start,
                                   uint16_t* len, uint8_t* activate)
{
    uint8_t block[8];

    if (!slave || !start || !len || !activate) return false;
    memset(block, 0, sizeof(block));
    if (!XEtherCATSlaveEsc_readBlock(&slave->m_esc, smBase, block, 8u)) return false;
    *start = XEtherCAT_readU16(block + 0u);
    *len = XEtherCAT_readU16(block + 2u);
    *activate = (uint8_t)(block[6] & 0x01u);
    return true;
}

/** @brief DPRA 窗口是否合法（物理起始 ≥ 0x1000 且整段落在镜像内）。 */
static bool xethercatSlaveAlWindowOk(uint16_t start, uint16_t len)
{
    if (len == 0u || start < 0x1000u) return false;
    return (uint32_t)(start - 0x1000u) + (uint32_t)len <= (uint32_t)XETHERCAT_SLAVE_DPRAM_BYTES;
}

/**
 * @brief 进入 PREOP 的就绪判定：SM0/SM1 激活 + 窗口合法 + EEPROM 归 PDI。
 * @param code 失败时写 AL 状态码。
 * @note  EEPROM 0x0500 的 bit0 = 1 表示 EEPROM/MII 管理归 PDI（主站启动序列
 *        在请求 PREOP 之前写 1；见 XEtherCATMaster.c 的 XETHERCAT_PHASE_EEPROM_PDI）。
 */
static bool xethercatSlaveAlMailboxReady(XEtherCATSlave* slave, uint16_t* code)
{
    uint16_t start0 = 0u, len0 = 0u, start1 = 0u, len1 = 0u;
    uint8_t act0 = 0u, act1 = 0u;
    uint8_t eepromCfg = 0u;

    if (!xethercatSlaveAlSmRead(slave, (uint16_t)XEtherCATReg_Sm0, &start0, &len0, &act0) ||
        !xethercatSlaveAlSmRead(slave, (uint16_t)XEtherCATReg_Sm1, &start1, &len1, &act1)) {
        *code = XETHERCAT_SLAVE_ALERR_INVALID_MBX_CONFIG;
        return false;
    }
    if (act0 == 0u || act1 == 0u || len0 < XETHERCAT_SLAVE_AL_MBX_MIN ||
        len1 < XETHERCAT_SLAVE_AL_MBX_MIN || !xethercatSlaveAlWindowOk(start0, len0) ||
        !xethercatSlaveAlWindowOk(start1, len1)) {
        *code = XETHERCAT_SLAVE_ALERR_INVALID_MBX_CONFIG;
        return false;
    }
    if (!XEtherCATSlaveEsc_read8(&slave->m_esc, (uint16_t)XEtherCATReg_EepromConfig,
                                 &eepromCfg) || (eepromCfg & 0x01u) == 0u) {
        /* 施工单口径：EEPROM 未交还 PDI → 拒绝 PREOP（0x001D）。 */
        *code = XETHERCAT_SLAVE_ALERR_INVALID_OUTPUT_SM;
        return false;
    }
    return true;
}

/**
 * @brief 找一个激活且映射进指定 SM 窗口的 FMMU。
 * @param type 1 = 读（输入），2 = 写（输出）。
 * @return 找到 true。
 */
static bool xethercatSlaveAlFmmuCovers(XEtherCATSlave* slave, uint8_t type, uint16_t smStart,
                                       uint16_t smLen)
{
    uint8_t count = 0u;
    uint32_t n;
    uint32_t total;

    if (!slave || !XEtherCATSlaveEsc_read8(&slave->m_esc, (uint16_t)XEtherCATReg_FmmuCount,
                                           &count))
        return false;
    total = (uint32_t)count;
    if (total > (uint32_t)XETHERCAT_SLAVE_FMMU_COUNT) total = (uint32_t)XETHERCAT_SLAVE_FMMU_COUNT;
    for (n = 0u; n < total; ++n) {
        uint8_t block[16];
        uint16_t logLen;
        uint16_t physStart;

        memset(block, 0, sizeof(block));
        if (!XEtherCATSlaveEsc_readBlock(&slave->m_esc,
                                         (uint16_t)((uint32_t)XEtherCATReg_Fmmu0 + n * 16u),
                                         block, 16u))
            return false;
        if ((block[12] & 0x01u) == 0u) continue; /* 激活位 bit0 */
        if (block[11] != type) continue;
        logLen = XEtherCAT_readU16(block + 4u);
        physStart = XEtherCAT_readU16(block + 8u);
        if (logLen == 0u) continue;
        if (physStart < smStart) continue;
        if ((uint32_t)physStart + (uint32_t)logLen > (uint32_t)smStart + (uint32_t)smLen)
            continue;
        return true;
    }
    return false;
}

/**
 * @brief 进入 SAFEOP 的就绪判定：SM2/SM3 激活 + 窗口合法 + 输出/输入 FMMU 有效。
 * @param code 失败时写 AL 状态码（0x0017/0x001D/0x001E/0x0019/0x0018）。
 */
static bool xethercatSlaveAlPdoReady(XEtherCATSlave* slave, uint16_t* code)
{
    uint16_t start2 = 0u, len2 = 0u, start3 = 0u, len3 = 0u;
    uint8_t act2 = 0u, act3 = 0u;

    if (!xethercatSlaveAlSmRead(slave, (uint16_t)XEtherCATReg_Sm2, &start2, &len2, &act2) ||
        !xethercatSlaveAlSmRead(slave, (uint16_t)XEtherCATReg_Sm3, &start3, &len3, &act3)) {
        *code = XETHERCAT_SLAVE_ALERR_INVALID_SM_CONFIG;
        return false;
    }
    if (act2 == 0u) {
        *code = XETHERCAT_SLAVE_ALERR_INVALID_OUTPUT_SM;
        return false;
    }
    if (!xethercatSlaveAlWindowOk(start2, len2)) {
        *code = XETHERCAT_SLAVE_ALERR_INVALID_SM_CONFIG;
        return false;
    }
    if (act3 == 0u) {
        *code = XETHERCAT_SLAVE_ALERR_INVALID_INPUT_SM;
        return false;
    }
    if (!xethercatSlaveAlWindowOk(start3, len3)) {
        *code = XETHERCAT_SLAVE_ALERR_INVALID_SM_CONFIG;
        return false;
    }
    if (!xethercatSlaveAlFmmuCovers(slave, 2u, start2, len2)) {
        *code = XETHERCAT_SLAVE_ALERR_NO_VALID_OUTPUTS;
        return false;
    }
    if (!xethercatSlaveAlFmmuCovers(slave, 1u, start3, len3)) {
        *code = XETHERCAT_SLAVE_ALERR_NO_VALID_INPUTS;
        return false;
    }
    return true;
}

/** @brief 状态切换成功：改状态、清错误、写寄存器、发回调。 */
static void xethercatSlaveAlEnter(XEtherCATSlave* slave, XEtherCATState to)
{
    XEtherCATSlaveAl* al;
    XEtherCATState from;

    if (!slave) return;
    al = &slave->m_al;
    from = al->m_state;
    al->m_state = to;
    al->m_status = (uint16_t)to;
    al->m_statusCode = XETHERCAT_SLAVE_ALERR_NONE;
    ++al->m_transitions;
    /* 回 INIT 即清“见过过程数据”（与 XEtherCATVirtualSlave 的
     * requireFirstFrame 语义同款）：主站重配置后的第二轮进 OP 要重新
     * 见过一帧过程数据才放行。 */
    if (to == XEtherCATState_Init) {
        slave->m_processDataSeen = 0u;
        if (slave->m_usesSoftEsc != 0u) slave->m_softEsc.m_processDataSeen = 0u;
    }
    xethercatSlaveAlStore(slave);
    if (al->m_hook != NULL && from != to) al->m_hook(al->m_hookCtx, from, to);
}

/** @brief 状态切换失败：当前状态打错误位 + 状态码，留在原状态。 */
static void xethercatSlaveAlFail(XEtherCATSlave* slave, uint16_t code)
{
    XEtherCATSlaveAl* al;

    if (!slave) return;
    al = &slave->m_al;
    al->m_status = XEtherCATSlaveAl_withErrorBit(al->m_state);
    al->m_statusCode = code;
    xethercatSlaveAlStore(slave);
}

/**
 * @brief 状态切换失败且目标状态低于当前状态（SOES SAFEOP_TO_SAFEOP 重校
 *        失败的口径）：状态落到 to 并打错误位 + 状态码。
 * @note  SOES esc.c 的 PREOP_TO_SAFEOP / SAFEOP_TO_SAFEOP 共用
 *        ESC_startinput，校验失败返回 ESCpreop|ESCerror —— 主站据此把
 *        过程数据退回安全态。
 */
static void xethercatSlaveAlFailTo(XEtherCATSlave* slave, XEtherCATState to, uint16_t code)
{
    XEtherCATSlaveAl* al;
    XEtherCATState from;

    if (!slave) return;
    al = &slave->m_al;
    from = al->m_state;
    al->m_state = to;
    al->m_status = XEtherCATSlaveAl_withErrorBit(to);
    al->m_statusCode = code;
    ++al->m_transitions;
    xethercatSlaveAlStore(slave);
    if (al->m_hook != NULL && from != to) al->m_hook(al->m_hookCtx, from, to);
}

/* ==================== 公开接口 ==================== */

void XEtherCATSlaveAl_init(XEtherCATSlaveAl* al)
{
    if (!al) return;
    memset(al, 0, sizeof(*al));
    al->m_state = XEtherCATState_Init;
    al->m_status = (uint16_t)XEtherCATState_Init;
    al->m_statusCode = XETHERCAT_SLAVE_ALERR_NONE;
}

void XEtherCATSlaveAl_setHook(XEtherCATSlaveAl* al, XEtherCATSlaveAlHook hook, void* ctx)
{
    if (!al) return;
    al->m_hook = hook;
    al->m_hookCtx = ctx;
}

bool XEtherCATSlaveAl_handleControl(XEtherCATSlave* slave, uint16_t controlValue)
{
    XEtherCATSlaveAl* al;
    uint8_t requested;
    uint8_t current;
    bool ack;
    uint16_t code = XETHERCAT_SLAVE_ALERR_NONE;

    if (!slave) return false;
    al = &slave->m_al;
    ack = (controlValue & XETHERCAT_AL_ACK_ERROR) != 0u;
    requested = XEtherCATSlaveAl_targetState(controlValue);
    current = XEtherCATSlaveAl_targetState(al->m_status);
    /* SOES esc.c 1113~1122：请求回 INIT（裸 0x01，不带 ACK 位）本身也视作
     * 错误确认——主站用一次裸 INIT 就能做错误恢复。 */
    if (requested == (uint8_t)XEtherCATState_Init) ack = true;

    /* 错误未确认（状态带错误位、本次写又不是确认）：保持错误现场不处理。 */
    if (((al->m_status & XETHERCAT_AL_ERROR_BIT) != 0u) && !ack) return false;

    /* 确认写先清错误位与状态码；随后照常分派——同一次写带的目标状态
     * （含 SAFEOP→SAFEOP 的同状态重校）在下面的分支里处理，不能在这里
     * 提前短路（SOES esc.c 同款：清错后仍进状态机分派）。 */
    if (ack) {
        al->m_status = XEtherCATSlaveAl_clearErrorBit(al->m_status);
        al->m_statusCode = XETHERCAT_SLAVE_ALERR_NONE;
    }

    if (current == (uint8_t)XEtherCATState_Init) {
        if (requested == (uint8_t)XEtherCATState_PreOp) {
            if (!xethercatSlaveAlMailboxReady(slave, &code))
                xethercatSlaveAlFail(slave, code);
            else
                xethercatSlaveAlEnter(slave, XEtherCATState_PreOp);
            return true;
        }
        if (requested == (uint8_t)XEtherCATState_Boot) {
            xethercatSlaveAlFail(slave, XETHERCAT_SLAVE_ALERR_BOOT_NOT_SUPPORTED);
            return true;
        }
        if (requested == (uint8_t)XEtherCATState_SafeOp ||
            requested == (uint8_t)XEtherCATState_Op) {
            xethercatSlaveAlFail(slave, XETHERCAT_SLAVE_ALERR_INVALID_STATE_CHANGE);
            return true;
        }
        if (requested == (uint8_t)XEtherCATState_Init) {
            /* INIT→INIT：无动作（SOES INIT_TO_INIT 同款），只刷新寄存器。 */
            xethercatSlaveAlStore(slave);
            return true;
        }
        xethercatSlaveAlFail(slave, XETHERCAT_SLAVE_ALERR_UNKNOWN_STATE);
        return true;
    }

    if (current == (uint8_t)XEtherCATState_PreOp) {
        if (requested == (uint8_t)XEtherCATState_Init) {
            xethercatSlaveAlEnter(slave, XEtherCATState_Init);
            return true;
        }
        if (requested == (uint8_t)XEtherCATState_SafeOp) {
            if (!xethercatSlaveAlPdoReady(slave, &code))
                xethercatSlaveAlFail(slave, code);
            else
                xethercatSlaveAlEnter(slave, XEtherCATState_SafeOp);
            return true;
        }
        if (requested == (uint8_t)XEtherCATState_Op) {
            xethercatSlaveAlFail(slave, XETHERCAT_SLAVE_ALERR_INVALID_STATE_CHANGE);
            return true;
        }
        if (requested == (uint8_t)XEtherCATState_Boot) {
            xethercatSlaveAlFail(slave, XETHERCAT_SLAVE_ALERR_BOOT_NOT_SUPPORTED);
            return true;
        }
        if (requested == (uint8_t)XEtherCATState_PreOp) {
            /* PREOP→PREOP：无动作（SOES PREOP_TO_PREOP 同款）。 */
            xethercatSlaveAlStore(slave);
            return true;
        }
        xethercatSlaveAlFail(slave, XETHERCAT_SLAVE_ALERR_UNKNOWN_STATE);
        return true;
    }

    if (current == (uint8_t)XEtherCATState_SafeOp) {
        if (requested == (uint8_t)XEtherCATState_Init) {
            xethercatSlaveAlEnter(slave, XEtherCATState_Init);
            return true;
        }
        if (requested == (uint8_t)XEtherCATState_PreOp) {
            xethercatSlaveAlEnter(slave, XEtherCATState_PreOp);
            return true;
        }
        if (requested == (uint8_t)XEtherCATState_SafeOp) {
            /* 同状态重校（SOES SAFEOP_TO_SAFEOP 与 PREOP_TO_SAFEOP 共用
             * ESC_startinput）：SM/FMMU 已不满足就降到 PREOP|ERR，让主站
             * 把过程数据退回安全态。 */
            if (!xethercatSlaveAlPdoReady(slave, &code)) {
                xethercatSlaveAlFailTo(slave, XEtherCATState_PreOp, code);
                return true;
            }
            xethercatSlaveAlStore(slave);
            return true;
        }
        if (requested == (uint8_t)XEtherCATState_Op) {
            if (slave->m_processDataSeen == 0u) {
                xethercatSlaveAlFail(slave, XETHERCAT_SLAVE_ALERR_NO_VALID_IO);
                return true;
            }
            xethercatSlaveAlEnter(slave, XEtherCATState_Op);
            return true;
        }
        if (requested == (uint8_t)XEtherCATState_Boot) {
            xethercatSlaveAlFail(slave, XETHERCAT_SLAVE_ALERR_BOOT_NOT_SUPPORTED);
            return true;
        }
        xethercatSlaveAlFail(slave, XETHERCAT_SLAVE_ALERR_UNKNOWN_STATE);
        return true;
    }

    if (current == (uint8_t)XEtherCATState_Op) {
        if (requested == (uint8_t)XEtherCATState_SafeOp) {
            xethercatSlaveAlEnter(slave, XEtherCATState_SafeOp);
            return true;
        }
        if (requested == (uint8_t)XEtherCATState_PreOp) {
            xethercatSlaveAlEnter(slave, XEtherCATState_PreOp);
            return true;
        }
        if (requested == (uint8_t)XEtherCATState_Init) {
            xethercatSlaveAlEnter(slave, XEtherCATState_Init);
            return true;
        }
        if (requested == (uint8_t)XEtherCATState_Boot) {
            xethercatSlaveAlFail(slave, XETHERCAT_SLAVE_ALERR_BOOT_NOT_SUPPORTED);
            return true;
        }
        if (requested == (uint8_t)XEtherCATState_Op) {
            /* OP→OP：无动作（SOES OP_TO_OP 同款）。 */
            xethercatSlaveAlStore(slave);
            return true;
        }
        xethercatSlaveAlFail(slave, XETHERCAT_SLAVE_ALERR_UNKNOWN_STATE);
        return true;
    }

    /* 当前状态不在合法集合里（外部直接改坏了状态）：回 INIT 打未知状态码。 */
    al->m_state = XEtherCATState_Init;
    xethercatSlaveAlFail(slave, XETHERCAT_SLAVE_ALERR_UNKNOWN_STATE);
    return true;
}

XEtherCATState XEtherCATSlaveAl_state(const XEtherCATSlaveAl* al)
{
    return al ? al->m_state : XEtherCATState_Init;
}

uint16_t XEtherCATSlaveAl_status(const XEtherCATSlaveAl* al)
{
    return al ? al->m_status : (uint16_t)XEtherCATState_Init;
}

uint16_t XEtherCATSlaveAl_code(const XEtherCATSlaveAl* al)
{
    return al ? al->m_statusCode : XETHERCAT_SLAVE_ALERR_NONE;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON */
