/**
 * @file       XEtherCATSlaveEsc.c
 * @brief      EtherCAT 从站控制器（ESC）寄存器/DPRAM 访问抽象实现。
 * @details    只做参数校验与透明转发，不缓存、不分配。16/32 位读写按 ESC
 *             线上字节序（小端）组装：字节序助手来自协议公共头
 *             XEtherCATTypes.h（本实现文件引用，公开头仍只依赖
 *             <stdint.h>/<stdbool.h>/XEtherCATSlave_config.h）。
 */
#include "XEtherCATSlaveEsc.h"
#include "XEtherCATTypes.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON

/* ==================== 内部校验 ==================== */

/** @brief 访问器是否可用（已 init 且回调/上下文齐全）。 */
static bool xethercatSlaveEscReady(const XEtherCATSlaveEsc* esc)
{
    return esc != NULL && esc->m_ops != NULL && esc->m_ctx != NULL &&
           esc->m_ops->read != NULL && esc->m_ops->write != NULL;
}

/* ==================== 初始化 ==================== */

bool XEtherCATSlaveEsc_init(XEtherCATSlaveEsc* esc, const XEtherCATSlaveEscOps* ops,
                            void* ctx)
{
    if (!esc) return false;
    esc->m_ops = NULL;
    esc->m_ctx = NULL;
    if (!ops || !ops->read || !ops->write || !ctx) return false;
    esc->m_ops = ops;
    esc->m_ctx = ctx;
    return true;
}

/* ==================== 块读写 ==================== */

bool XEtherCATSlaveEsc_readBlock(const XEtherCATSlaveEsc* esc, uint16_t addr,
                                 uint8_t* data, uint32_t len)
{
    if (!xethercatSlaveEscReady(esc) || !data || len == 0u) return false;
    /* ESC 地址空间是 16 位：addr + len 越过 0x10000 视为越界。
     * 先挡超长 len，避免 (uint32_t)addr + len 自身回绕后绕过判定。 */
    if (len > 0x10000u || (uint32_t)addr + len > 0x10000u) return false;
    return esc->m_ops->read(esc->m_ctx, addr, data, len);
}

bool XEtherCATSlaveEsc_writeBlock(XEtherCATSlaveEsc* esc, uint16_t addr,
                                  const uint8_t* data, uint32_t len)
{
    if (!xethercatSlaveEscReady(esc) || !data || len == 0u) return false;
    if (len > 0x10000u || (uint32_t)addr + len > 0x10000u) return false;
    return esc->m_ops->write(esc->m_ctx, addr, data, len);
}

/* ==================== 定宽读写 ==================== */

bool XEtherCATSlaveEsc_read8(const XEtherCATSlaveEsc* esc, uint16_t addr, uint8_t* value)
{
    if (!value) return false;
    return XEtherCATSlaveEsc_readBlock(esc, addr, value, 1u);
}

bool XEtherCATSlaveEsc_read16(const XEtherCATSlaveEsc* esc, uint16_t addr, uint16_t* value)
{
    uint8_t buf[2];
    if (!value) return false;
    if (!XEtherCATSlaveEsc_readBlock(esc, addr, buf, 2u)) return false;
    *value = XEtherCAT_readU16(buf);
    return true;
}

bool XEtherCATSlaveEsc_read32(const XEtherCATSlaveEsc* esc, uint16_t addr, uint32_t* value)
{
    uint8_t buf[4];
    if (!value) return false;
    if (!XEtherCATSlaveEsc_readBlock(esc, addr, buf, 4u)) return false;
    *value = XEtherCAT_readU32(buf);
    return true;
}

bool XEtherCATSlaveEsc_write8(XEtherCATSlaveEsc* esc, uint16_t addr, uint8_t value)
{
    return XEtherCATSlaveEsc_writeBlock(esc, addr, &value, 1u);
}

bool XEtherCATSlaveEsc_write16(XEtherCATSlaveEsc* esc, uint16_t addr, uint16_t value)
{
    uint8_t buf[2];
    XEtherCAT_writeU16(buf, value);
    return XEtherCATSlaveEsc_writeBlock(esc, addr, buf, 2u);
}

bool XEtherCATSlaveEsc_write32(XEtherCATSlaveEsc* esc, uint16_t addr, uint32_t value)
{
    uint8_t buf[4];
    XEtherCAT_writeU32(buf, value);
    return XEtherCATSlaveEsc_writeBlock(esc, addr, buf, 4u);
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON */
