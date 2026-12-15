/**
 * @file       XEtherCATDiag.c
 * @brief      EtherCAT 运行期诊断：AL 状态码文本与错误计数器解码实现。
 */
#include "XEtherCATDiag.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_DIAG_ON

#include "XStringUtils.h"
#include <string.h>

/** @brief 一条 AL 状态码文本项。 */
typedef struct XEtherCATAlStatusTextItem {
    uint16_t m_code;      /**< AL 状态码。 */
    const char* m_text;   /**< 文本（SOEM 原文）。 */
} XEtherCATAlStatusTextItem;

/**
 * @brief AL 状态码文本表（逐条照 SOEM ec_print.c 的 ec_ALstatuscodelist）。
 * @note  表里刻意不含 0xFFFF：SOEM 对 0xFFFF 回 "Unknown"，本实现按施工单
 *        要求把 0xFFFF 当「未知状态码」走格式化分支（测试 i 断言含
 *        「未知状态码」）。
 */
static const XEtherCATAlStatusTextItem kXethercatAlStatusTexts[] = {
    { 0x0000u, "No error" },
    { 0x0001u, "Unspecified error" },
    { 0x0002u, "No memory" },
    { 0x0003u, "Invalid device setup" },
    { 0x0004u, "Invalid revision" },
    { 0x0006u, "SII/EEPROM information does not match firmware" },
    { 0x0007u, "Firmware update not successful. Old firmware still running" },
    { 0x000Eu, "License error" },
    { 0x0011u, "Invalid requested state change" },
    { 0x0012u, "Unknown requested state" },
    { 0x0013u, "Bootstrap not supported" },
    { 0x0014u, "No valid firmware" },
    { 0x0015u, "Invalid mailbox configuration" },
    { 0x0016u, "Invalid mailbox configuration" },
    { 0x0017u, "Invalid sync manager configuration" },
    { 0x0018u, "No valid inputs available" },
    { 0x0019u, "No valid outputs" },
    { 0x001Au, "Synchronization error" },
    { 0x001Bu, "Sync manager watchdog" },
    { 0x001Cu, "Invalid sync Manager types" },
    { 0x001Du, "Invalid output configuration" },
    { 0x001Eu, "Invalid input configuration" },
    { 0x001Fu, "Invalid watchdog configuration" },
    { 0x0020u, "Slave needs cold start" },
    { 0x0021u, "Slave needs INIT" },
    { 0x0022u, "Slave needs PREOP" },
    { 0x0023u, "Slave needs SAFEOP" },
    { 0x0024u, "Invalid input mapping" },
    { 0x0025u, "Invalid output mapping" },
    { 0x0026u, "Inconsistent settings" },
    { 0x0027u, "Freerun not supported" },
    { 0x0028u, "Synchronisation not supported" },
    { 0x0029u, "Freerun needs 3buffer mode" },
    { 0x002Au, "Background watchdog" },
    { 0x002Bu, "No valid Inputs and Outputs" },
    { 0x002Cu, "Fatal sync error" },
    { 0x002Du, "No sync error" },
    { 0x002Eu, "Invalid input FMMU configuration" },
    { 0x0030u, "Invalid DC SYNC configuration" },
    { 0x0031u, "Invalid DC latch configuration" },
    { 0x0032u, "PLL error" },
    { 0x0033u, "DC sync IO error" },
    { 0x0034u, "DC sync timeout error" },
    { 0x0035u, "DC invalid sync cycle time" },
    { 0x0036u, "DC invalid sync0 cycle time" },
    { 0x0037u, "DC invalid sync1 cycle time" },
    { 0x0041u, "MBX_AOE" },
    { 0x0042u, "MBX_EOE" },
    { 0x0043u, "MBX_COE" },
    { 0x0044u, "MBX_FOE" },
    { 0x0045u, "MBX_SOE" },
    { 0x004Fu, "MBX_VOE" },
    { 0x0050u, "EEPROM no access" },
    { 0x0051u, "EEPROM error" },
    { 0x0052u, "External hardware not ready" },
    { 0x0060u, "Slave restarted locally" },
    { 0x0061u, "Device identification value updated" },
    { 0x0070u, "Detected Module Ident List does not match" },
    { 0x0080u, "Supply voltage too low" },
    { 0x0081u, "Supply voltage too high" },
    { 0x0082u, "Temperature too low" },
    { 0x0083u, "Temperature too high" },
    { 0x00F0u, "Application controller available" }
};

void XEtherCAT_alStatusText(uint16_t code, char* buf, uint32_t cap)
{
    uint32_t i;

    if (!buf || cap == 0u) return;
    for (i = 0u; i < (uint32_t)(sizeof(kXethercatAlStatusTexts) /
                                sizeof(kXethercatAlStatusTexts[0])); ++i) {
        if (kXethercatAlStatusTexts[i].m_code == code) {
            XSnprintf(buf, (size_t)cap, "%s", kXethercatAlStatusTexts[i].m_text);
            return;
        }
    }
    XSnprintf(buf, (size_t)cap, "未知状态码 0x%04X", (unsigned)code);
}

bool XEtherCAT_decodeErrorCounters(const uint8_t raw[20], XEtherCATErrorCounters* out)
{
    uint32_t p;

    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!raw) return false;
    for (p = 0u; p < 4u; ++p) {
        out->m_invalidFrames[p] = raw[p * 2u];         /* 0x0300 + 2p 低字节 */
        out->m_rxError[p] = raw[p * 2u + 1u];          /* 0x0301 + 2p 高字节 */
        out->m_fwdRxError[p] = raw[0x08u + p];         /* 0x0308 + p */
        out->m_lostLink[p] = raw[0x10u + p];           /* 0x0310 + p */
    }
    out->m_ecatError = raw[0x0Cu];                     /* 0x030C */
    out->m_pdiError = raw[0x0Du];                      /* 0x030D */
    out->m_pdiErrorCode = XEtherCAT_readU16(raw + 0x0Eu); /* 0x030E:0x030F */
    return true;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_DIAG_ON */
