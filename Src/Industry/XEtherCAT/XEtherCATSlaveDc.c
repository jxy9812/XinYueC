/**
 * @file       XEtherCATSlaveDc.c
 * @brief      EtherCAT 从站 DC 寄存器引擎实现（0x0900~0x09FF 语义单源）。
 * @details    实现口径与两份历史实现一致（软件 ESC = RawWrite 模式、虚拟
 *             从站 = OffsetAdjust 模式，见 .h 文件头）：
 *             - 写 0x0900：0x0918 锁存当前原始本地计数、四个端口锁存
 *               （VirtualSlave 的端口时间来自网段时间模型，经 portNs 传入；
 *               软件 ESC 的单节点口径传 NULL）；
 *             - 写 0x0910：按 m_sysTimeMode 应用稳态抽象（RawWrite = 改原始
 *               计数；OffsetAdjust = 偏移 = 写入值 − 原始计数）；
 *             - 写 0x0920：偏移 = 写入值（本地时间 = 原始计数 + 偏移）；
 *             - 0x0928 延时（i32）、0x0930 速度计数启动、0x0934 时间滤波、
 *               0x0980 周期单元控制、0x0981 同步激活、0x0990 SYNC0 起始、
 *               0x09A0/0x09A4 SYNC0/1 周期：存值即可；
 *             - 0x092C 真机只读：本模块不拥有（写不生效、读由委托方回落）；
 *             - 不支持 DC：读一律 0、onWriteTx 不生效（委托方各自的 WKC
 *               口径不受影响）。
 */
#include "XEtherCATSlaveDc.h"
#include "XEtherCATFrame.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON

#include <string.h>

/** @brief 读 64 位小端（0x0990 起始时间用）。 */
static uint64_t xethercatSlaveDcReadU64(const uint8_t* p)
{
    return (uint64_t)XEtherCAT_readU32(p) | ((uint64_t)XEtherCAT_readU32(p + 4u) << 32);
}

/** @brief 取一个 64 位值的某个字节（小端）。 */
static uint8_t xethercatSlaveDcU64Byte(uint64_t v, uint16_t k)
{
    return (uint8_t)((v >> (uint32_t)(k & 7u) * 8u) & 0xFFu);
}

/** @brief 取一个 32 位值的某个字节（小端）。 */
static uint8_t xethercatSlaveDcU32Byte(uint32_t v, uint16_t k)
{
    return (uint8_t)((v >> (uint32_t)(k & 3u) * 8u) & 0xFFu);
}

/* ==================== 生命周期/配置 ==================== */

void XEtherCATSlaveDc_init(XEtherCATSlaveDc* dc)
{
    if (!dc) return;
    memset(dc, 0, sizeof(*dc));
    dc->m_sysTimeMode = (uint8_t)XEtherCATSlaveDcSysTime_RawWrite;
}

void XEtherCATSlaveDc_setCapable(XEtherCATSlaveDc* dc, bool capable)
{
    if (dc) dc->m_capable = (uint8_t)(capable ? 1u : 0u);
}

bool XEtherCATSlaveDc_capable(const XEtherCATSlaveDc* dc)
{
    return dc != NULL && dc->m_capable != 0u;
}

void XEtherCATSlaveDc_setSysTimeMode(XEtherCATSlaveDc* dc, XEtherCATSlaveDcSysTimeMode mode)
{
    if (dc) dc->m_sysTimeMode = (uint8_t)mode;
}

/* ==================== 时间与锁存 ==================== */

void XEtherCATSlaveDc_setRawNs(XEtherCATSlaveDc* dc, uint64_t rawNs)
{
    if (dc) dc->m_rawNs = rawNs;
}

uint64_t XEtherCATSlaveDc_rawNs(const XEtherCATSlaveDc* dc)
{
    return dc ? dc->m_rawNs : 0u;
}

uint64_t XEtherCATSlaveDc_systemTime(const XEtherCATSlaveDc* dc)
{
    if (!dc) return 0u;
    return dc->m_rawNs + dc->m_offsetNs;
}

uint64_t XEtherCATSlaveDc_offsetNs(const XEtherCATSlaveDc* dc)
{
    return dc ? dc->m_offsetNs : 0u;
}

void XEtherCATSlaveDc_setOffsetNs(XEtherCATSlaveDc* dc, uint64_t offsetNs)
{
    if (dc) dc->m_offsetNs = offsetNs;
}

int32_t XEtherCATSlaveDc_delayNs(const XEtherCATSlaveDc* dc)
{
    return dc ? dc->m_delayNs : 0;
}

uint8_t XEtherCATSlaveDc_activate(const XEtherCATSlaveDc* dc)
{
    return dc ? dc->m_activate : 0u;
}

uint64_t XEtherCATSlaveDc_sync0StartNs(const XEtherCATSlaveDc* dc)
{
    return dc ? dc->m_sync0StartNs : 0u;
}

uint32_t XEtherCATSlaveDc_cycle0Ns(const XEtherCATSlaveDc* dc)
{
    return dc ? dc->m_cycle0Ns : 0u;
}

uint32_t XEtherCATSlaveDc_cycle1Ns(const XEtherCATSlaveDc* dc)
{
    return dc ? dc->m_cycle1Ns : 0u;
}

void XEtherCATSlaveDc_latch(XEtherCATSlaveDc* dc, const uint32_t* portNs)
{
    uint32_t i;

    if (!dc) return;
    dc->m_latchRawNs = dc->m_rawNs;
    for (i = 0u; i < 4u; ++i) {
        if (portNs) dc->m_portNs[i] = portNs[i];
        else dc->m_portNs[i] = (uint32_t)(dc->m_rawNs & 0xFFFFFFFFu);
    }
}

void XEtherCATSlaveDc_setSysTime(XEtherCATSlaveDc* dc, uint64_t value)
{
    if (!dc) return;
    if (dc->m_sysTimeMode == (uint8_t)XEtherCATSlaveDcSysTime_OffsetAdjust)
        dc->m_offsetNs = value - dc->m_rawNs;   /* 无符号回绕有定义（真机口径）。 */
    else
        dc->m_rawNs = value;                    /* RawWrite：偏移不动。 */
}

/* ==================== 寄存器语义（0x0900~0x09FF） ==================== */

void XEtherCATSlaveDc_onWriteTx(XEtherCATSlaveDc* dc, uint16_t addr,
                                const uint8_t* data, uint16_t len)
{
    uint16_t k;

    if (!dc || !dc->m_capable || !data || len == 0u) return;

    if ((uint32_t)addr <= 0x0910u && (uint32_t)addr + (uint32_t)len > 0x0910u) {
        k = (uint16_t)(0x0910u - addr);
        if ((uint16_t)(len - k) >= 8u)
            XEtherCATSlaveDc_setSysTime(dc, xethercatSlaveDcReadU64(data + k));
        else if ((uint16_t)(len - k) >= 4u)
            XEtherCATSlaveDc_setSysTime(dc, (uint64_t)XEtherCAT_readU32(data + k));
    }
    if ((uint32_t)addr <= 0x0920u && (uint32_t)addr + (uint32_t)len > 0x0920u) {
        k = (uint16_t)(0x0920u - addr);
        if ((uint16_t)(len - k) >= 8u)
            dc->m_offsetNs = xethercatSlaveDcReadU64(data + k);
        else if ((uint16_t)(len - k) >= 4u)
            dc->m_offsetNs = (uint64_t)XEtherCAT_readU32(data + k);
    }
    if ((uint32_t)addr <= 0x0928u && (uint32_t)addr + (uint32_t)len > 0x0928u) {
        k = (uint16_t)(0x0928u - addr);
        if ((uint16_t)(len - k) >= 4u) dc->m_delayNs = (int32_t)XEtherCAT_readU32(data + k);
    }
    /* 0x092C 真机只读：接受写但保持值不变（无字段）。 */
    if ((uint32_t)addr <= 0x0930u && (uint32_t)addr + (uint32_t)len > 0x0930u) {
        k = (uint16_t)(0x0930u - addr);
        if ((uint16_t)(len - k) >= 2u) dc->m_speedCountStart = XEtherCAT_readU16(data + k);
    }
    if ((uint32_t)addr <= 0x0934u && (uint32_t)addr + (uint32_t)len > 0x0934u) {
        k = (uint16_t)(0x0934u - addr);
        if ((uint16_t)(len - k) >= 2u) dc->m_timeFilter = XEtherCAT_readU16(data + k);
    }
    if ((uint32_t)addr <= 0x0980u && (uint32_t)addr + (uint32_t)len > 0x0980u) {
        k = (uint16_t)(0x0980u - addr);
        dc->m_cyclicControl = data[k];
    }
    if ((uint32_t)addr <= 0x0981u && (uint32_t)addr + (uint32_t)len > 0x0981u) {
        k = (uint16_t)(0x0981u - addr);
        dc->m_activate = data[k];
    }
    if ((uint32_t)addr <= 0x0990u && (uint32_t)addr + (uint32_t)len > 0x0990u) {
        k = (uint16_t)(0x0990u - addr);
        if ((uint16_t)(len - k) >= 8u) dc->m_sync0StartNs = xethercatSlaveDcReadU64(data + k);
    }
    if ((uint32_t)addr <= 0x09A0u && (uint32_t)addr + (uint32_t)len > 0x09A0u) {
        k = (uint16_t)(0x09A0u - addr);
        if ((uint16_t)(len - k) >= 4u) dc->m_cycle0Ns = XEtherCAT_readU32(data + k);
    }
    if ((uint32_t)addr <= 0x09A4u && (uint32_t)addr + (uint32_t)len > 0x09A4u) {
        k = (uint16_t)(0x09A4u - addr);
        if ((uint16_t)(len - k) >= 4u) dc->m_cycle1Ns = XEtherCAT_readU32(data + k);
    }
}

bool XEtherCATSlaveDc_readByte(const XEtherCATSlaveDc* dc, uint16_t offset, uint8_t* out)
{
    if (!dc || !out) return false;
    if (!dc->m_capable) {
        *out = 0u;                 /* 不支持 DC 的从站：0x0900~0x09FF 读一律 0。 */
        return (offset >= 0x0900u && offset < 0x0A00u);
    }
    if (offset >= 0x0900u && offset < 0x0910u) {
        uint16_t k = (uint16_t)(offset - 0x0900u);
        *out = xethercatSlaveDcU32Byte(dc->m_portNs[k / 4u], (uint16_t)(k & 3u));
        return true;
    }
    if (offset >= 0x0910u && offset < 0x0918u) {
        *out = xethercatSlaveDcU64Byte(XEtherCATSlaveDc_systemTime(dc),
                                       (uint16_t)(offset - 0x0910u));
        return true;
    }
    if (offset >= 0x0918u && offset < 0x0920u) {
        *out = xethercatSlaveDcU64Byte(dc->m_latchRawNs, (uint16_t)(offset - 0x0918u));
        return true;
    }
    if (offset >= 0x0920u && offset < 0x0928u) {
        *out = xethercatSlaveDcU64Byte(dc->m_offsetNs, (uint16_t)(offset - 0x0920u));
        return true;
    }
    if (offset >= 0x0928u && offset < 0x092Cu) {
        *out = xethercatSlaveDcU32Byte((uint32_t)dc->m_delayNs, (uint16_t)(offset - 0x0928u));
        return true;
    }
    if (offset >= 0x0930u && offset < 0x0932u) {
        *out = xethercatSlaveDcU32Byte(dc->m_speedCountStart, (uint16_t)(offset - 0x0930u));
        return true;
    }
    if (offset >= 0x0934u && offset < 0x0936u) {
        *out = xethercatSlaveDcU32Byte(dc->m_timeFilter, (uint16_t)(offset - 0x0934u));
        return true;
    }
    if (offset == 0x0980u) { *out = dc->m_cyclicControl; return true; }
    if (offset == 0x0981u) { *out = dc->m_activate; return true; }
    if (offset >= 0x0990u && offset < 0x0998u) {
        *out = xethercatSlaveDcU64Byte(dc->m_sync0StartNs, (uint16_t)(offset - 0x0990u));
        return true;
    }
    if (offset >= 0x09A0u && offset < 0x09A4u) {
        *out = xethercatSlaveDcU32Byte(dc->m_cycle0Ns, (uint16_t)(offset - 0x09A0u));
        return true;
    }
    if (offset >= 0x09A4u && offset < 0x09A8u) {
        *out = xethercatSlaveDcU32Byte(dc->m_cycle1Ns, (uint16_t)(offset - 0x09A4u));
        return true;
    }
    return false;   /* 0x092C/0x092D~0x092F/0x09A8 以上不归本模块。 */
}

bool XEtherCATSlaveDc_writeByte(XEtherCATSlaveDc* dc, uint16_t offset, uint8_t value)
{
    if (!dc || !dc->m_capable) return false;
    /* 计算值区（0x0900~0x0927）：接受写但忽略——副作用只在 onWriteTx 收口。 */
    if (offset >= 0x0900u && offset < 0x0928u) return true;
    if (offset >= 0x0928u && offset < 0x092Cu) {
        /* 0x0928 延时（i32 小端）：按字节落字段（严格别名通过联合式指针写
         * 规避不了，这里用字节指针写本地变量字段，C99 允许对对象表示写字节）。 */
        uint8_t* p = (uint8_t*)&dc->m_delayNs;
        p[offset - 0x0928u] = value;
        return true;
    }
    if (offset == 0x0930u || offset == 0x0931u) {
        uint8_t* p = (uint8_t*)&dc->m_speedCountStart;
        p[offset - 0x0930u] = value;
        return true;
    }
    if (offset == 0x0934u || offset == 0x0935u) {
        uint8_t* p = (uint8_t*)&dc->m_timeFilter;
        p[offset - 0x0934u] = value;
        return true;
    }
    if (offset == 0x0980u) { dc->m_cyclicControl = value; return true; }
    if (offset == 0x0981u) { dc->m_activate = value; return true; }
    if (offset >= 0x0990u && offset < 0x0998u) {
        uint8_t* p = (uint8_t*)&dc->m_sync0StartNs;
        p[offset - 0x0990u] = value;
        return true;
    }
    if (offset >= 0x09A0u && offset < 0x09A4u) {
        uint8_t* p = (uint8_t*)&dc->m_cycle0Ns;
        p[offset - 0x09A0u] = value;
        return true;
    }
    if (offset >= 0x09A4u && offset < 0x09A8u) {
        uint8_t* p = (uint8_t*)&dc->m_cycle1Ns;
        p[offset - 0x09A4u] = value;
        return true;
    }
    return false;   /* 0x092C/0x092D~0x092F/0x09A8 以上不归本模块。 */
}

/* ==================== 纯数学 ==================== */

uint32_t XEtherCATSlaveDc_pulseCount(uint64_t nowNs, uint64_t startNs, uint32_t cycleNs)
{
    if (cycleNs == 0u || nowNs < startNs) return 0u;
    return (uint32_t)((nowNs - startNs) / (uint64_t)cycleNs + 1u);
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON */
