/**
 * @file       XEtherCATSlaveEeprom.c
 * @brief      EtherCAT 从站 EEPROM/SII 寄存器引擎实现（0x0500~0x050F 语义单源）。
 * @details    实现口径 = 两份历史实现（软件 ESC / 虚拟从站）的公共语义：
 *             - 状态字：忙位（busyLeft 递减到 0 为止）→ NACK（报出即清）→
 *               R64（钩子常置）；一次寄存器读只推进一次（onReadTx 入口）；
 *             - 写 0x0502 起 2/6 字节：命令字取偏移 1——READ(=2) 取偏移
 *               2..3 为字地址、装 busy = busyReads、消耗 nackLeft 置
 *               pendingNack；NOP(=0) 清 pendingNack；
 *             - 0x0508~0x050F 数据按当前字地址读写借用的 SII 镜像
 *               （wordIndex = 字地址 + (k>>1)，越界读 0/写丢弃）。
 */
#include "XEtherCATSlaveEeprom.h"
#include "XEtherCATFrame.h"
#include <string.h>

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON

/* ==================== 生命周期/钩子 ==================== */

void XEtherCATSlaveEeprom_init(XEtherCATSlaveEeprom* eeprom, uint16_t* image, uint32_t words)
{
    if (!eeprom) return;
    memset(eeprom, 0, sizeof(*eeprom));
    eeprom->m_image = image;
    eeprom->m_words = words;
}

void XEtherCATSlaveEeprom_setBusyReads(XEtherCATSlaveEeprom* eeprom, uint32_t n)
{
    if (!eeprom) return;
    eeprom->m_busyReads = (uint16_t)(n > 0xFFFFu ? 0xFFFFu : n);
    eeprom->m_busyLeft = 0u;
}

void XEtherCATSlaveEeprom_setNackLeft(XEtherCATSlaveEeprom* eeprom, uint32_t n)
{
    if (!eeprom) return;
    eeprom->m_nackLeft = (uint16_t)(n > 0xFFFFu ? 0xFFFFu : n);
}

void XEtherCATSlaveEeprom_setR64(XEtherCATSlaveEeprom* eeprom, bool r64)
{
    if (eeprom) eeprom->m_r64 = (uint8_t)(r64 ? 1u : 0u);
}

/* ==================== 寄存器语义（0x0500~0x050F） ==================== */

void XEtherCATSlaveEeprom_onReadTx(XEtherCATSlaveEeprom* eeprom, uint16_t addr, uint16_t len)
{
    uint16_t status = 0u;

    if (!eeprom) return;
    /* 只在覆盖 0x0502（状态字低字节）时推进一次。 */
    if ((uint32_t)addr > 0x0502u || (uint32_t)addr + (uint32_t)len <= 0x0502u) return;
    if (eeprom->m_busyLeft > 0u) {
        status = (uint16_t)(status | XETHERCAT_EEPROM_BUSY);
        --eeprom->m_busyLeft;
    } else if (eeprom->m_pendingNack != 0u) {
        /* NACK 在忙位清除后的第一次状态读报出，报出即清除。 */
        status = (uint16_t)(status | XETHERCAT_EEPROM_NACK);
        eeprom->m_pendingNack = 0u;
    }
    if (eeprom->m_r64 != 0u) status = (uint16_t)(status | XETHERCAT_EEPROM_R64);
    eeprom->m_status = status;
}

void XEtherCATSlaveEeprom_onWriteTx(XEtherCATSlaveEeprom* eeprom, uint16_t addr,
                                    const uint8_t* data, uint16_t len)
{
    uint32_t off;
    uint8_t command;

    if (!eeprom || !data || len == 0u) return;
    /* 只在覆盖 0x0502（命令字所在）时解析。 */
    if ((uint32_t)addr > 0x0502u || (uint32_t)addr + (uint32_t)len <= 0x0502u) return;
    off = 0x0502u - (uint32_t)addr;
    command = (len > off + 1u) ? data[off + 1u] : 0u;
    if (command == (uint8_t)XETHERCAT_EEPROM_CMD_READ) {
        eeprom->m_addr = (len >= off + 4u) ? XEtherCAT_readU16(data + off + 2u) : 0u;
        eeprom->m_busyLeft = eeprom->m_busyReads;
        if (eeprom->m_nackLeft > 0u) {
            --eeprom->m_nackLeft;
            eeprom->m_pendingNack = 1u;
        }
    } else if (command == (uint8_t)XETHERCAT_EEPROM_CMD_NOP) {
        eeprom->m_pendingNack = 0u;
    }
}

bool XEtherCATSlaveEeprom_readByte(const XEtherCATSlaveEeprom* eeprom, uint16_t addr,
                                   uint8_t* out)
{
    uint32_t k;
    uint32_t wordIndex;

    if (!eeprom || !out) return false;
    if (addr == 0x0500u) { *out = eeprom->m_cfg; return true; }
    if (addr == 0x0501u) { *out = 0u; return true; }   /* 历史口径：恒读 0（写忽略）。 */
    if (addr == 0x0502u) { *out = (uint8_t)(eeprom->m_status & 0xFFu); return true; }
    if (addr == 0x0503u) { *out = (uint8_t)((eeprom->m_status >> 8u) & 0xFFu); return true; }
    if (addr == 0x0504u) { *out = (uint8_t)(eeprom->m_addr & 0xFFu); return true; }
    if (addr == 0x0505u) { *out = (uint8_t)((eeprom->m_addr >> 8u) & 0xFFu); return true; }
    if (addr >= 0x0508u && addr < 0x0510u) {
        k = (uint32_t)addr - 0x0508u;
        wordIndex = (uint32_t)eeprom->m_addr + (k >> 1u);
        if (wordIndex >= eeprom->m_words) { *out = 0u; return true; }
        *out = ((k & 1u) != 0u) ? (uint8_t)((eeprom->m_image[wordIndex] >> 8u) & 0xFFu)
                                : (uint8_t)(eeprom->m_image[wordIndex] & 0xFFu);
        return true;
    }
    return false;
}

bool XEtherCATSlaveEeprom_writeByte(XEtherCATSlaveEeprom* eeprom, uint16_t addr, uint8_t value)
{
    uint32_t k;
    uint32_t wordIndex;

    if (!eeprom) return false;
    if (addr == 0x0500u) { eeprom->m_cfg = value; return true; }
    if (addr == 0x0501u) return false;
    if (addr == 0x0502u || addr == 0x0503u) return true; /* 状态/命令由 onWriteTx 收口。 */
    if (addr == 0x0504u) {
        eeprom->m_addr = (uint16_t)((eeprom->m_addr & 0xFF00u) | value);
        return true;
    }
    if (addr == 0x0505u) {
        eeprom->m_addr = (uint16_t)((eeprom->m_addr & 0x00FFu) | ((uint16_t)value << 8u));
        return true;
    }
    if (addr >= 0x0508u && addr < 0x0510u) {
        uint16_t w;
        k = (uint32_t)addr - 0x0508u;
        wordIndex = (uint32_t)eeprom->m_addr + (k >> 1u);
        if (wordIndex >= eeprom->m_words) return true; /* 越界：接受写但丢弃。 */
        w = eeprom->m_image[wordIndex];
        if ((k & 1u) != 0u)
            w = (uint16_t)((w & 0x00FFu) | ((uint16_t)value << 8u));
        else
            w = (uint16_t)((w & 0xFF00u) | value);
        eeprom->m_image[wordIndex] = w;
        return true;
    }
    return false;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON */
