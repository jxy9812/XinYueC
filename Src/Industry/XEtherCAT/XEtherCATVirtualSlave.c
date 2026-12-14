/**
 * @file       XEtherCATVirtualSlave.c
 * @brief      ZS-DIO-R-5A-8-ETHERCAT 虚拟从站实现。
 */
#include "XEtherCATVirtualSlave.h"
#include "XEtherCATFrame.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON

#include "XMemory.h"
#include "XPrintf.h"
#include <string.h>

/* ==================== 事件轨迹（只观察，不改变行为） ==================== */

/**
 * @brief 记录一次事件：先递增共享序号，再（容量内）追加到本台轨迹。
 * @note  容量满后只递增序号并置溢出标志；seq 指针为 NULL 时完全不记录。
 */
static void xethercatVsTrace(XEtherCATVirtualSlave* slave, uint32_t kind)
{
    if (!slave || !slave->m_seq) return;
    ++(*slave->m_seq);
    if (slave->m_traceCount < XETHERCAT_VIRTUAL_TRACE_CAP) {
        slave->m_traceSeq[slave->m_traceCount] = *slave->m_seq;
        slave->m_traceKind[slave->m_traceCount] = (uint8_t)kind;
        ++slave->m_traceCount;
    } else {
        slave->m_traceOverflow = 1u;
    }
}

/* ==================== SII / EEPROM 镜像 ==================== */

static void xethercatVsSiiSetWord(uint16_t* words, uint32_t index, uint16_t value)
{
    if (index < XETHERCAT_SII_MIRROR_WORDS) words[index] = value;
}

static void xethercatVsSiiSetU32(uint16_t* words, uint32_t index, uint32_t value)
{
    xethercatVsSiiSetWord(words, index, (uint16_t)(value & 0xFFFFu));
    xethercatVsSiiSetWord(words, index + 1u, (uint16_t)((value >> 16) & 0xFFFFu));
}

/** @brief 写 SII 数据区的一个字节（startWord 是数据首字，byteIndex 0=该字低字节）。 */
static void xethercatVsSiiSetByte(uint16_t* words, uint32_t startWord, uint32_t byteIndex,
                               uint8_t value)
{
    uint32_t wordIndex = startWord + (byteIndex >> 1u);
    uint16_t w;
    if (wordIndex >= XETHERCAT_SII_MIRROR_WORDS) return;
    w = words[wordIndex];
    if ((byteIndex & 1u) != 0u)
        w = (uint16_t)((w & 0x00FFu) | ((uint16_t)value << 8));
    else
        w = (uint16_t)((w & 0xFF00u) | (uint16_t)value);
    words[wordIndex] = w;
}

/** @brief 生成缺省 SII 镜像（身份/邮箱/类别 10 字符串/类别 30 General/结束标记）。 */
static void xethercatVsBuildDefaultSii(XEtherCATVirtualSlave* slave)
{
    static const char kName[] = "ZS-DIO-R-5A-8-ETHERCAT";
    const uint32_t nameLen = (uint32_t)(sizeof(kName) - 1u);
    const uint32_t cat10Start = XETHERCAT_SII_CATEGORY_START;      /* 0x40 */
    const uint32_t cat10Data = cat10Start + 2u;                    /* 0x42 */
    const uint32_t cat10Words = (1u + 1u + (uint32_t)sizeof(kName) - 1u) / 2u; /* 24 字节 → 12 字 */
    const uint32_t cat30Start = cat10Data + cat10Words;            /* 0x4E */
    const uint32_t cat30Words = 32u;
    const uint32_t end = cat30Start + 2u + cat30Words;             /* 0x70 */
    uint32_t i;

    memset(slave->m_sii, 0, sizeof(slave->m_sii));
    /* 身份固定区（字 0x08~0x0F）：vendor/product/revision/serial 各 2 字。 */
    xethercatVsSiiSetU32(slave->m_sii, 0x08u, slave->m_vendorId);
    xethercatVsSiiSetU32(slave->m_sii, 0x0Au, slave->m_productCode);
    xethercatVsSiiSetU32(slave->m_sii, 0x0Cu, slave->m_revisionNo);
    xethercatVsSiiSetU32(slave->m_sii, 0x0Eu, slave->m_serialNo);
    /* 邮箱固定区（字 0x18~0x1C）：与 ZS-DIO 一致（SM0 0x1000/128，SM1 0x1080/128，CoE）。 */
    xethercatVsSiiSetWord(slave->m_sii, 0x18u, 0x1000u);
    xethercatVsSiiSetWord(slave->m_sii, 0x19u, 128u);
    xethercatVsSiiSetWord(slave->m_sii, 0x1Au, 0x1080u);
    xethercatVsSiiSetWord(slave->m_sii, 0x1Bu, 128u);
    xethercatVsSiiSetWord(slave->m_sii, 0x1Cu, XETHERCAT_SII_MBX_COE);
    /* 类别 10：1 条字符串 [条数 u8][长度 u8][内容]。 */
    xethercatVsSiiSetWord(slave->m_sii, cat10Start, XETHERCAT_SII_CAT_STRING);
    xethercatVsSiiSetWord(slave->m_sii, cat10Start + 1u, (uint16_t)cat10Words);
    xethercatVsSiiSetByte(slave->m_sii, cat10Data, 0u, 1u);
    xethercatVsSiiSetByte(slave->m_sii, cat10Data, 1u, (uint8_t)nameLen);
    for (i = 0u; i < nameLen; ++i)
        xethercatVsSiiSetByte(slave->m_sii, cat10Data, 2u + i, (uint8_t)kName[i]);
    /* 类别 30：General，32 个字全 0。 */
    xethercatVsSiiSetWord(slave->m_sii, cat30Start, XETHERCAT_SII_CAT_GENERAL);
    xethercatVsSiiSetWord(slave->m_sii, cat30Start + 1u, (uint16_t)cat30Words);
    /* 结束标记。 */
    xethercatVsSiiSetWord(slave->m_sii, end, XETHERCAT_SII_CAT_END);
    xethercatVsSiiSetWord(slave->m_sii, end + 1u, XETHERCAT_SII_CAT_END);
}

/**
 * @brief 一次状态寄存器读的推进：先按当前状态生成状态字，再推进忙计数/报出 NACK。
 * @return 本次读应返回的状态字（同时锁存到 m_eepromStatus 供按字节取值）。
 * @note  必须有"一次寄存器读只推进一次"的语义，故由 xethercatVsReadReg 调用，
 *        不在 xethercatVsRegByte 里做（那是逐字节调用）。
 */
static uint16_t xethercatVsEepromStatusAdvance(XEtherCATVirtualSlave* slave)
{
    uint16_t status = 0u;
    if (!slave) return 0u;
    if (slave->m_eepromBusyLeft > 0u) {
        status |= XETHERCAT_EEPROM_BUSY;
        --slave->m_eepromBusyLeft;
    } else if (slave->m_eepromPendingNack != 0u) {
        /* NACK 在忙位清除后的第一次状态读报出，报出即清除。 */
        status |= XETHERCAT_EEPROM_NACK;
        slave->m_eepromPendingNack = 0u;
    }
    if (slave->m_eepromR64 != 0u) status |= XETHERCAT_EEPROM_R64;
    slave->m_eepromStatus = status;
    return status;
}

/* ==================== 寄存器读写 ==================== */

/** @brief 读 64 位小端（DC 寄存器区用）。 */
static uint64_t xethercatVsReadU64(const uint8_t* p)
{
    return (uint64_t)XEtherCAT_readU32(p) | ((uint64_t)XEtherCAT_readU32(p + 4u) << 32);
}

/** @brief 取一个 64 位值的某个字节（小端）。 */
static uint8_t xethercatVsU64Byte(uint64_t v, uint16_t k)
{
    return (uint8_t)((v >> (uint32_t)(k & 7u) * 8u) & 0xFFu);
}

/** @brief 取一个 32 位值的某个字节（小端）。 */
static uint8_t xethercatVsU32Byte(uint32_t v, uint16_t k)
{
    return (uint8_t)((v >> (uint32_t)(k & 3u) * 8u) & 0xFFu);
}

/**
 * @brief 外部原始 DC 计数（时间源 what 2；无时间源时用 m_localTimeNs）。
 * @note  这是「网段时间」口径；本地原始计数还要减去上电/reset 记下的基准
 *        （见 xethercatVsRawDcNs）。
 */
static uint64_t xethercatVsExternalRawNs(const XEtherCATVirtualSlave* slave)
{
    uint64_t out = 0u;
    if (slave->m_timeFn)
        slave->m_timeFn(slave->m_timeUser, 2u, slave->m_position, &out);
    else
        out = slave->m_localTimeNs;
    return out;
}

/**
 * @brief 本台原始 DC 计数 = 外部网段时间 − 上电/reset 基准（模拟上电后本地
 *        计数器从 0 开始计）。
 * @note  reset 之前的从站基准为 0（与既有 DC 用例的 500/1020/1540 口径一致）。
 */
static uint64_t xethercatVsRawDcNs(const XEtherCATVirtualSlave* slave)
{
    return xethercatVsExternalRawNs(slave) - slave->m_dcRawBaseNs;
}

/** @brief 本地系统时间 = 原始计数 + 系统时间偏移（无符号运算，回绕有定义）。 */
static uint64_t xethercatVsLocalDcNs(const XEtherCATVirtualSlave* slave)
{
    return xethercatVsRawDcNs(slave) + slave->m_dcOffsetNs;
}

/**
 * @brief 控制环稳态抽象：把本地系统时间设成 value（偏移 = value - 当前原始计数）。
 * @details 真机写 0x0910 是把写入值送进时间控制环；本模型冻结时间、不模拟
 *          瞬态，按「控制环已收敛」处理（见 XEtherCATVirtualSlave.h 的模型约定）。
 */
static void xethercatVsSetLocalDcNs(XEtherCATVirtualSlave* slave, uint64_t value)
{
    slave->m_dcOffsetNs = value - xethercatVsRawDcNs(slave);
}

/**
 * @brief 锁存接收时间：写 0x0900（任意数据）让端口 0 = A、端口 1 = R、端口 2/3 = 0。
 * @details 同时锁存「这一帧在处理单元处的原始本地时间」供 0x0918 读（真机口径，
 *          不含偏移）。不支持 DC 的台不锁存（写不生效）。
 */
static void xethercatVsLatchDcTimes(XEtherCATVirtualSlave* slave)
{
    uint64_t v = 0u;
    slave->m_dcReceiveTime[0] = 0u;
    slave->m_dcReceiveTime[1] = 0u;
    slave->m_dcReceiveTime[2] = 0u;
    slave->m_dcReceiveTime[3] = 0u;
    slave->m_dcLatchedLocalNs = 0u;
    if (!slave->m_dcCapable) return;
    /* 锁存的原始本地时间：无时间源时就是 m_localTimeNs（what 2 同口径）。 */
    slave->m_dcLatchedLocalNs = xethercatVsRawDcNs(slave);
    if (!slave->m_timeFn) return;
    slave->m_timeFn(slave->m_timeUser, 0u, slave->m_position, &v);
    slave->m_dcReceiveTime[0] = (uint32_t)v;
    slave->m_timeFn(slave->m_timeUser, 1u, slave->m_position, &v);
    slave->m_dcReceiveTime[1] = (uint32_t)v;
}

/** @brief DC 寄存器区（0x0900~0x09FF）逐字节读；不支持 DC 的从站一律 0。 */
static uint8_t xethercatVsDcRegByte(const XEtherCATVirtualSlave* slave, uint16_t offset)
{
    if (!slave->m_dcCapable) return 0u;
    if (offset >= 0x0900u && offset < 0x0910u) {
        uint16_t k = (uint16_t)(offset - 0x0900u);
        return xethercatVsU32Byte(slave->m_dcReceiveTime[k / 4u], (uint16_t)(k & 3u));
    }
    if (offset >= 0x0910u && offset < 0x0918u)
        return xethercatVsU64Byte(xethercatVsLocalDcNs(slave), (uint16_t)(offset - 0x0910u));
    if (offset >= 0x0918u && offset < 0x0920u)
        return xethercatVsU64Byte(slave->m_dcLatchedLocalNs, (uint16_t)(offset - 0x0918u));
    if (offset >= 0x0920u && offset < 0x0928u)
        return xethercatVsU64Byte(slave->m_dcOffsetNs, (uint16_t)(offset - 0x0920u));
    if (offset >= 0x0928u && offset < 0x092Cu)
        return xethercatVsU32Byte((uint32_t)slave->m_dcDelayNs, (uint16_t)(offset - 0x0928u));
    if (offset >= 0x092Cu && offset < 0x0930u)
        return xethercatVsU32Byte(slave->m_dcDriftNs, (uint16_t)(offset - 0x092Cu));
    if (offset >= 0x0930u && offset < 0x0932u)
        return xethercatVsU32Byte(slave->m_dcSpeedCountStart, (uint16_t)(offset - 0x0930u));
    if (offset >= 0x0934u && offset < 0x0936u)
        return xethercatVsU32Byte(slave->m_dcTimeFilter, (uint16_t)(offset - 0x0934u));
    if (offset == 0x0980u) return slave->m_dcCyclicUnitControl;
    if (offset == 0x0981u) return slave->m_dcSyncActivate;
    if (offset >= 0x0990u && offset < 0x0998u)
        return xethercatVsU64Byte(slave->m_dcSync0StartNs, (uint16_t)(offset - 0x0990u));
    if (offset >= 0x09A0u && offset < 0x09A4u)
        return xethercatVsU32Byte(slave->m_dcCycle0Ns, (uint16_t)(offset - 0x09A0u));
    if (offset >= 0x09A4u && offset < 0x09A8u)
        return xethercatVsU32Byte(slave->m_dcCycle1Ns, (uint16_t)(offset - 0x09A4u));
    return 0u;
}

/**
 * @brief DC 寄存器区写入（0x0900~0x09FF）。
 * @return 写入是否计入 WKC（测试钩子 setDcConfigFail / setDcSyncFail 覆盖的写返回 false）。
 * @details 不支持 DC 的从站：写入不生效但照样计 WKC（施工单订正 2）。真实 ESC 的
 *          0x0900 写锁存接收时间与处理单元原始本地时间；0x0910 写为控制环输入
 *          （模型按稳态抽象把系统时间设为写入值）；0x0920 写 = 直接存系统时间偏移；
 *          0x0928/0x0930/0x0934/0x0980/0x0981/0x0990/0x09A0/0x09A4 存即可；
 *          0x092C 在真机只读（模型接受写但不改值）。
 */
static bool xethercatVsDcRegWrite(XEtherCATVirtualSlave* slave, uint16_t offset,
                                  const uint8_t* data, uint16_t len)
{
    /* 观察钩子：覆盖 0x0900 的写次数（含不支持 DC 的台；主站跳过 DC 轮时应为 0）。 */
    if ((uint32_t)offset <= 0x0900u && (uint32_t)offset + (uint32_t)len > 0x0900u)
        ++slave->m_dcLatchWrites;
    if (!slave->m_dcCapable) return true;
    /* 测试钩子：这六类 DC 配置写不执行、这次写不计入 WKC。 */
    if (slave->m_dcConfigFail != 0u) {
        uint16_t a = offset;
        uint16_t b = (uint16_t)(offset + len);
        if ((a <= 0x0920u && b > 0x0920u) || (a <= 0x0928u && b > 0x0928u) ||
            (a <= 0x0981u && b > 0x0981u) || (a <= 0x0990u && b > 0x0990u) ||
            (a <= 0x09A0u && b > 0x09A0u) || (a <= 0x09A4u && b > 0x09A4u))
            return false;
    }
    /* 测试钩子：SYNC 激活写不执行、不计 WKC（不影响 DC 轮的 0x0920/0x0928）。 */
    if (slave->m_dcSyncFail != 0u) {
        uint16_t a = offset;
        uint16_t b = (uint16_t)(offset + len);
        if ((a <= 0x0980u && b > 0x0980u) || (a <= 0x0981u && b > 0x0981u) ||
            (a <= 0x0990u && b > 0x0990u) || (a <= 0x09A0u && b > 0x09A0u) ||
            (a <= 0x09A4u && b > 0x09A4u))
            return false;
    }
    /* 任何覆盖 0x0900 的写都锁存接收时间（SOEM 用 BWR 0x0900 让全部从站锁存）。 */
    if ((uint32_t)offset <= 0x0900u && (uint32_t)offset + (uint32_t)len > 0x0900u)
        xethercatVsLatchDcTimes(slave);
    if ((uint32_t)offset <= 0x0910u && (uint32_t)offset + (uint32_t)len > 0x0910u) {
        uint16_t k = (uint16_t)(0x0910u - offset);
        uint64_t v = 0u;
        if ((uint16_t)(len - k) >= 8u) v = xethercatVsReadU64(data + k);
        else if ((uint16_t)(len - k) >= 4u) v = (uint64_t)XEtherCAT_readU32(data + k);
        xethercatVsSetLocalDcNs(slave, v);
    }
    if ((uint32_t)offset <= 0x0920u && (uint32_t)offset + (uint32_t)len > 0x0920u) {
        uint16_t k = (uint16_t)(0x0920u - offset);
        uint64_t v = 0u;
        if ((uint16_t)(len - k) >= 8u) v = xethercatVsReadU64(data + k);
        else if ((uint16_t)(len - k) >= 4u) v = (uint64_t)XEtherCAT_readU32(data + k);
        /* 真机口径：0x0920 存的就是系统时间偏移（本地时间 = 原始计数 + 偏移）。 */
        slave->m_dcOffsetNs = v;
    }
    if ((uint32_t)offset <= 0x0928u && (uint32_t)offset + (uint32_t)len > 0x0928u) {
        uint16_t k = (uint16_t)(0x0928u - offset);
        if ((uint16_t)(len - k) >= 4u)
            slave->m_dcDelayNs = (int32_t)XEtherCAT_readU32(data + k);
    }
    /* 0x092C 在真机只读：接受写但保持 0（m_dcDriftNs 不再被写）。 */
    if ((uint32_t)offset <= 0x0930u && (uint32_t)offset + (uint32_t)len > 0x0930u) {
        uint16_t k = (uint16_t)(0x0930u - offset);
        if ((uint16_t)(len - k) >= 2u) slave->m_dcSpeedCountStart = XEtherCAT_readU16(data + k);
    }
    if ((uint32_t)offset <= 0x0934u && (uint32_t)offset + (uint32_t)len > 0x0934u) {
        uint16_t k = (uint16_t)(0x0934u - offset);
        if ((uint16_t)(len - k) >= 2u) slave->m_dcTimeFilter = XEtherCAT_readU16(data + k);
    }
    if ((uint32_t)offset <= 0x0980u && (uint32_t)offset + (uint32_t)len > 0x0980u) {
        uint16_t k = (uint16_t)(0x0980u - offset);
        slave->m_dcCyclicUnitControl = data[k];
    }
    if ((uint32_t)offset <= 0x0981u && (uint32_t)offset + (uint32_t)len > 0x0981u) {
        uint16_t k = (uint16_t)(0x0981u - offset);
        slave->m_dcSyncActivate = data[k];
    }
    if ((uint32_t)offset <= 0x0990u && (uint32_t)offset + (uint32_t)len > 0x0990u) {
        uint16_t k = (uint16_t)(0x0990u - offset);
        if ((uint16_t)(len - k) >= 8u)
            slave->m_dcSync0StartNs = xethercatVsReadU64(data + k);
    }
    if ((uint32_t)offset <= 0x09A0u && (uint32_t)offset + (uint32_t)len > 0x09A0u) {
        uint16_t k = (uint16_t)(0x09A0u - offset);
        if ((uint16_t)(len - k) >= 4u) slave->m_dcCycle0Ns = XEtherCAT_readU32(data + k);
    }
    if ((uint32_t)offset <= 0x09A4u && (uint32_t)offset + (uint32_t)len > 0x09A4u) {
        uint16_t k = (uint16_t)(0x09A4u - offset);
        if ((uint16_t)(len - k) >= 4u) slave->m_dcCycle1Ns = XEtherCAT_readU32(data + k);
    }
    return true;
}

static bool xethercatVsSmWindow(const XEtherCATVirtualSlave* slave, uint32_t sm,
                                uint16_t* start, uint16_t* len)
{
    const uint8_t* reg;
    uint16_t s;
    uint16_t l;

    if (!slave || sm >= XETHERCAT_VIRTUAL_SM_COUNT) return false;
    reg = slave->m_sm[sm];
    if ((reg[6] & 0x01u) == 0u) return false;
    s = XEtherCAT_readU16(reg + 0u);
    l = XEtherCAT_readU16(reg + 2u);
    if (s == 0u || l == 0u) return false;
    if (l > (uint16_t)XETHERCAT_MAX_MAILBOX) l = (uint16_t)XETHERCAT_MAX_MAILBOX;
    if (start) *start = s;
    if (len) *len = l;
    return true;
}

static uint8_t xethercatVsRegByte(const XEtherCATVirtualSlave* slave, uint16_t offset)
{
    uint16_t rel;
    if (offset <= 0x0001u) return offset == 0u ? slave->m_type : slave->m_revision;
    if (offset <= 0x0003u) return (uint8_t)(offset == 2u ? (slave->m_build & 0xFFu)
                                                         : ((slave->m_build >> 8) & 0xFFu));
    if (offset == 0x0004u) return slave->m_fmmuCount;
    if (offset == 0x0005u) return slave->m_smCount;
    if (offset <= 0x0007u) return (uint8_t)(offset == 6u ? (slave->m_ramSize & 0xFFu)
                                                         : ((slave->m_ramSize >> 8) & 0xFFu));
    /* 0x0008 特性：bit2 = 支持分布式时钟（ET1100 Table 70）。 */
    if (offset == 0x0008u || offset == 0x0009u) {
        uint16_t features = slave->m_dcCapable ? XETHERCAT_FEATURE_DC : 0u;
        return (uint8_t)(offset == 0x0008u ? (features & 0xFFu)
                                           : ((features >> 8) & 0xFFu));
    }
    if (offset == 0x0010u || offset == 0x0011u)
        return (uint8_t)(offset == 0x10u ? (slave->m_stationAddress & 0xFFu)
                                        : ((slave->m_stationAddress >> 8) & 0xFFu));
    if (offset == 0x0012u || offset == 0x0013u)
        return (uint8_t)(offset == 0x12u ? (slave->m_alias & 0xFFu)
                                        : ((slave->m_alias >> 8) & 0xFFu));
    if (offset == 0x0120u) return slave->m_alControl[0];
    if (offset == 0x0121u) return slave->m_alControl[1];
    if (offset == 0x0130u || offset == 0x0131u)
        return (uint8_t)(offset == 0x130u ? (slave->m_alStatus & 0xFFu)
                                        : ((slave->m_alStatus >> 8) & 0xFFu));
    if (offset == 0x0134u || offset == 0x0135u)
        return (uint8_t)(offset == 0x134u ? (slave->m_alStatusCode & 0xFFu)
                                        : ((slave->m_alStatusCode >> 8) & 0xFFu));
    /* 错误计数器（0x0300~0x0313，逐字节直存；见 XEtherCATDiag.h 的布局说明）。 */
    if (offset >= 0x0300u && offset < 0x0314u)
        return slave->m_errorCounters[offset - 0x0300u];
    /* 看门狗寄存器（0x0410 PDI0 / 0x0420 过程数据；u16 小端）。 */
    if (offset == 0x0410u || offset == 0x0411u)
        return (uint8_t)(offset == 0x0410u ? (slave->m_watchdogPdi & 0xFFu)
                                          : ((slave->m_watchdogPdi >> 8) & 0xFFu));
    if (offset == 0x0420u || offset == 0x0421u)
        return (uint8_t)(offset == 0x0420u ? (slave->m_watchdogSm & 0xFFu)
                                          : ((slave->m_watchdogSm >> 8) & 0xFFu));
    /* EEPROM 寄存器（0x0500 配置 / 0x0502 状态 / 0x0504 地址 / 0x0508 数据）。 */
    if (offset == 0x0500u || offset == 0x0501u)
        return (offset == 0x0500u) ? slave->m_eepromCfg : 0u;
    if (offset == 0x0502u || offset == 0x0503u)
        return (uint8_t)(offset == 0x0502u ? (slave->m_eepromStatus & 0xFFu)
                                        : ((slave->m_eepromStatus >> 8) & 0xFFu));
    if (offset == 0x0504u || offset == 0x0505u)
        return (uint8_t)(offset == 0x0504u ? (slave->m_eepromAddr & 0xFFu)
                                        : ((slave->m_eepromAddr >> 8) & 0xFFu));
    if (offset >= 0x0508u && offset < 0x0508u + 8u) {
        uint16_t k = (uint16_t)(offset - 0x0508u);
        uint32_t wordIndex = (uint32_t)slave->m_eepromAddr + (uint32_t)(k >> 1u);
        uint16_t w;
        if (wordIndex >= XETHERCAT_SII_MIRROR_WORDS) return 0u;
        w = slave->m_sii[wordIndex];
        return (uint8_t)(((k & 1u) != 0u) ? ((w >> 8) & 0xFFu) : (w & 0xFFu));
    }
    if (offset >= 0x0600u && offset < 0x0600u + XETHERCAT_VIRTUAL_FMMU_COUNT * 16u) {
        rel = (uint16_t)(offset - 0x0600u);
        return slave->m_fmmu[rel / 16u][rel % 16u];
    }
    if (offset >= 0x0800u && offset < 0x0800u + XETHERCAT_VIRTUAL_SM_COUNT * 8u) {
        rel = (uint16_t)(offset - 0x0800u);
        return slave->m_sm[rel / 8u][rel % 8u];
    }
    /* 分布式时钟寄存器区（0x0900~0x09FF；不支持 DC 的从站一律读回 0）。 */
    if (offset >= 0x0900u && offset < 0x0A00u)
        return xethercatVsDcRegByte(slave, offset);
    /* 邮箱按 SM0/SM1 实际编程的地址/长度映射（真实 ESC 的 DPRAM 窗口同款）。 */
    {
        uint16_t start;
        uint16_t len;
        if (xethercatVsSmWindow(slave, 0u, &start, &len) &&
            (uint32_t)offset >= (uint32_t)start &&
            (uint32_t)offset < (uint32_t)start + (uint32_t)len)
            return slave->m_mailboxOut[offset - start];
        if (xethercatVsSmWindow(slave, 1u, &start, &len) &&
            (uint32_t)offset >= (uint32_t)start &&
            (uint32_t)offset < (uint32_t)start + (uint32_t)len)
            return slave->m_mailboxIn[offset - start];
    }
    if (offset == 0x1100u) return slave->m_outputs[0];
    if (offset == 0x1101u) return slave->m_outputs[1];
    if (offset == 0x1180u) return slave->m_inputs[0];
    if (offset == 0x1181u) return slave->m_inputs[1];
    return 0u;
}

static void xethercatVsApplyLinking(XEtherCATVirtualSlave* slave)
{
    uint32_t i;
    if (!slave) return;
    for (i = 0u; i < 8u; ++i) {
        if ((slave->m_outputs[1] & (uint8_t)(1u << i)) != 0u) {
            if ((slave->m_inputs[0] & (uint8_t)(1u << i)) != 0u)
                slave->m_outputs[0] |= (uint8_t)(1u << i);
            else
                slave->m_outputs[0] &= (uint8_t)~(1u << i);
        }
    }
}

static void xethercatVsHandleAlControl(XEtherCATVirtualSlave* slave, uint16_t value)
{
    uint8_t target = (uint8_t)(value & XETHERCAT_AL_STATE_MASK);
    uint8_t current = (uint8_t)(slave->m_alStatus & XETHERCAT_AL_STATE_MASK);
    uint16_t errCode = 0x001Du; /* 无效状态切换/配置不完整 */
    bool ok = false;

    /* 记录「请求 PREOP 那一刻」的 EEPROM 归属（测试锁定时序用）。 */
    if (target == (uint8_t)XEtherCATState_PreOp)
        slave->m_eepromCfgAtPreop = slave->m_eepromCfg;

    /* 事件轨迹：AL 控制被写成 PREOP/SAFEOP/OP（含带 ACK 位的写）。 */
    if (target == (uint8_t)XEtherCATState_PreOp)
        xethercatVsTrace(slave, (uint32_t)XETHERCAT_VT_AL_PREOP);
    else if (target == (uint8_t)XEtherCATState_SafeOp)
        xethercatVsTrace(slave, (uint32_t)XETHERCAT_VT_AL_SAFEOP);
    else if (target == (uint8_t)XEtherCATState_Op)
        xethercatVsTrace(slave, (uint32_t)XETHERCAT_VT_AL_OP);

    /* 测试钩子：被拒状态的写（含 ACK 位）一律重新置错误位与固定状态码。 */
    if (slave->m_rejectState != 0u && target == slave->m_rejectState) {
        slave->m_alStatus = (uint16_t)(target | XETHERCAT_AL_ERROR_BIT);
        slave->m_alStatusCode = 0x001Du;
        return;
    }
    if ((value & XETHERCAT_AL_ACK_ERROR) != 0u) {
        /* 确认错误：只清错误位/状态码，不改变状态。 */
        slave->m_alStatus = (uint16_t)(slave->m_alStatus & (uint16_t)~XETHERCAT_AL_ERROR_BIT);
        slave->m_alStatusCode = 0u;
        return;
    }
    if (target == current) {
        slave->m_alStatus = (uint16_t)(slave->m_alStatus & (uint16_t)~XETHERCAT_AL_ERROR_BIT);
        return;
    }
    switch (target) {
    case XEtherCATState_Init:
        ok = true;
        /* 回到 INIT：清「已见过过程数据」标记（requireFirstFrame 钩子重新生效），
         * 并清「已记录第一个 SDO」标志（每次启动重记一条轨迹事件）。 */
        slave->m_sawLrw = 0u;
        slave->m_sdoFirstSeen = 0u;
        break;
    case XEtherCATState_PreOp:
        /* 邮箱 SM0/SM1 必须已激活。 */
        ok = (slave->m_sm[0][6] & 0x01u) != 0u && (slave->m_sm[1][6] & 0x01u) != 0u;
        /* EEPROM 仍归主站（0x0500 = 0）时拒绝进入 PREOP：真机要先把接口交还
         * PDI（恢复序列在写 SM1 之后写 0x0500 = 1）。 */
        if (ok && slave->m_eepromCfg != 1u) {
            ok = false;
            errCode = 0x001Du;
        }
        break;
    case XEtherCATState_SafeOp:
        ok = current == XEtherCATState_PreOp &&
             (slave->m_sm[2][6] & 0x01u) != 0u && (slave->m_sm[3][6] & 0x01u) != 0u;
        break;
    case XEtherCATState_Op:
        ok = current == XEtherCATState_SafeOp &&
             (slave->m_fmmu[0][12] & 0x01u) != 0u && (slave->m_fmmu[1][12] & 0x01u) != 0u;
        if (ok && slave->m_requireFirstFrame != 0u && slave->m_sawLrw == 0u) {
            /* ALERR_NOVALIDINPUTS：尚未见过落在本台 FMMU 范围的过程数据。 */
            ok = false;
            errCode = 0x0018u;
        }
        break;
    default:
        ok = false;
        break;
    }
    if (ok) {
        slave->m_alStatus = (uint16_t)target;
        slave->m_alStatusCode = 0u;
        /* 成功的状态切换解除 forceAlState 的输出抑制（恢复序列写 INIT 即解除）。 */
        slave->m_forceInhibitOutputs = 0u;
    } else {
        slave->m_alStatus = (uint16_t)(target | XETHERCAT_AL_ERROR_BIT);
        slave->m_alStatusCode = errCode;
    }
}

/* ==================== SDO 对象字典 ==================== */

/** @brief 对象访问权限（与 SOES ATYPE_RO / ATYPE_WO / ATYPE_RW 同口径）。 */
enum {
    XETHERCAT_VS_ACCESS_RO = 1u,
    XETHERCAT_VS_ACCESS_WO = 2u,
    XETHERCAT_VS_ACCESS_RW = 3u
};

/** @brief 对象字典条目类型（决定读写落点）。 */
typedef enum XEtherCATVsOdKind {
    XETHERCAT_VS_OD_DEVICE_TYPE = 0,
    XETHERCAT_VS_OD_NAME,
    XETHERCAT_VS_OD_SW_VERSION,
    XETHERCAT_VS_OD_IDENTITY,
    XETHERCAT_VS_OD_SM_TYPE,
    XETHERCAT_VS_OD_RX_ASSIGN,
    XETHERCAT_VS_OD_TX_ASSIGN,
    XETHERCAT_VS_OD_RX_MAP,
    XETHERCAT_VS_OD_TX_MAP,
    XETHERCAT_VS_OD_TEST_BUFFER,
    XETHERCAT_VS_OD_CONST_RO,
    XETHERCAT_VS_OD_CONST_WO
} XEtherCATVsOdKind;

/**
 * @brief 一条对象字典条目。
 * @details 子索引 0 与 1..maxSub 各用一档位长；0x2000 的上传位长按当前
 *          有效字节数动态计算（不走表里的 2048）。
 */
typedef struct XEtherCATVsOdObject {
    uint16_t m_index;        /**< 对象索引。 */
    uint8_t  m_maxSub;       /**< 最大子索引。 */
    uint8_t  m_access;       /**< XETHERCAT_VS_ACCESS_*。 */
    uint8_t  m_kind;         /**< XEtherCATVsOdKind。 */
    uint8_t  m_reserved;     /**< 对齐。 */
    uint16_t m_sub0Bits;     /**< 子索引 0 的位长。 */
    uint16_t m_subBits;      /**< 子索引 1..maxSub 的位长。 */
} XEtherCATVsOdObject;

/** @brief 0x1008 设备型号名（含结尾 0）。 */
static const char kXethercatVsName[] = "ZS-DIO-R-5A-8-ETHERCAT";
/** @brief 0x100A 软件版本（含结尾 0）。 */
static const char kXethercatVsSwVersion[] = "1.0.0";

/** @brief 虚拟从站对象字典（0x1000/0x1008/0x100A/0x1018/PDO 对象/测试对象）。 */
static const XEtherCATVsOdObject kXethercatVsOdTable[] = {
    { XETHERCAT_OD_DEVICE_TYPE, 0u,  XETHERCAT_VS_ACCESS_RO, XETHERCAT_VS_OD_DEVICE_TYPE, 0u,  32u,  0u   },
    { 0x1008u,                  0u,  XETHERCAT_VS_ACCESS_RO, XETHERCAT_VS_OD_NAME,        0u,  (uint16_t)(sizeof(kXethercatVsName) * 8u), 0u },
    { 0x100Au,                  0u,  XETHERCAT_VS_ACCESS_RO, XETHERCAT_VS_OD_SW_VERSION,  0u,  (uint16_t)(sizeof(kXethercatVsSwVersion) * 8u), 0u },
    { XETHERCAT_OD_IDENTITY,    4u,  XETHERCAT_VS_ACCESS_RO, XETHERCAT_VS_OD_IDENTITY,    0u,  8u,   32u  },
    { XETHERCAT_OD_SM_COMM_TYPE,4u,  XETHERCAT_VS_ACCESS_RW, XETHERCAT_VS_OD_SM_TYPE,     0u,  8u,   8u   },
    { XETHERCAT_OD_RXPDO_ASSIGN,16u, XETHERCAT_VS_ACCESS_RW, XETHERCAT_VS_OD_RX_ASSIGN,   0u,  8u,   16u  },
    { XETHERCAT_OD_TXPDO_ASSIGN,16u, XETHERCAT_VS_ACCESS_RW, XETHERCAT_VS_OD_TX_ASSIGN,   0u,  8u,   16u  },
    { 0x1A00u,                  16u, XETHERCAT_VS_ACCESS_RW, XETHERCAT_VS_OD_RX_MAP,      0u,  8u,   32u  },
    { 0x1600u,                  16u, XETHERCAT_VS_ACCESS_RW, XETHERCAT_VS_OD_TX_MAP,      0u,  8u,   32u  },
    { 0x2000u,                  0u,  XETHERCAT_VS_ACCESS_RW, XETHERCAT_VS_OD_TEST_BUFFER, 0u,  2048u, 0u  },
    { 0x2001u,                  0u,  XETHERCAT_VS_ACCESS_RO, XETHERCAT_VS_OD_CONST_RO,    0u,  32u,  0u   },
    { 0x2002u,                  0u,  XETHERCAT_VS_ACCESS_WO, XETHERCAT_VS_OD_CONST_WO,    0u,  32u,  0u   }
};

/** @brief 读取对象得到的值：数据指针优先，否则是标量值。 */
typedef struct XEtherCATVsOdValue {
    const uint8_t* m_data;   /**< 动态/缓冲数据指针；NULL = 用 m_value。 */
    uint32_t m_value;        /**< 标量值（小端语义）。 */
    uint32_t m_bits;         /**< 位长。 */
} XEtherCATVsOdValue;

/** @brief 按对象索引查表；不存在返回 NULL。 */
static const XEtherCATVsOdObject* xethercatVsOdFind(uint16_t index)
{
    uint32_t i;
    for (i = 0u; i < (uint32_t)(sizeof(kXethercatVsOdTable) / sizeof(kXethercatVsOdTable[0]));
         ++i) {
        if (kXethercatVsOdTable[i].m_index == index)
            return &kXethercatVsOdTable[i];
    }
    return NULL;
}

/** @brief 邮箱数据区容量（SM1 窗口长度 − 6；与 SOES ESC_MBXDSIZE 同口径）。 */
static uint16_t xethercatVsMbxInCap(const XEtherCATVirtualSlave* slave)
{
    uint16_t start;
    uint16_t len;
    if (!slave) return 0u;
    if (!xethercatVsSmWindow(slave, 1u, &start, &len)) return 0u;
    return len >= XETHERCAT_MBX_HEADER_LEN
               ? (uint16_t)(len - XETHERCAT_MBX_HEADER_LEN) : 0u;
}

/** @brief 取条目某子索引的位长（0x2000 按当前有效长度动态计算）。 */
static uint32_t xethercatVsOdBits(const XEtherCATVirtualSlave* slave,
                                  const XEtherCATVsOdObject* obj, uint8_t subIndex)
{
    if (obj->m_kind == XETHERCAT_VS_OD_TEST_BUFFER)
        return (uint32_t)slave->m_sdoTestLen * 8u;
    return (uint32_t)(subIndex == 0u ? obj->m_sub0Bits : obj->m_subBits);
}

/**
 * @brief 读一个对象：填数据指针/标量值/位长，返回 false 时填 abortCode。
 * @details 访问判定照 SOES esc_coe.c：对象不存在 → 0x06020000、子索引不存在
 *          → 0x06090011、只写对象被读 → 0x06010001。
 */
static bool xethercatVsOdRead(const XEtherCATVirtualSlave* slave, uint16_t index,
                              uint8_t subIndex, XEtherCATVsOdValue* out,
                              uint32_t* abortCode)
{
    const XEtherCATVsOdObject* obj;
    uint32_t bits;

    if (!slave || !out || !abortCode) return false;
    memset(out, 0, sizeof(*out));
    *abortCode = XETHERCAT_SDO_ABORT_NOOBJECT;
    obj = xethercatVsOdFind(index);
    if (!obj) return false;
    if (subIndex > obj->m_maxSub) {
        *abortCode = XETHERCAT_SDO_ABORT_NOSUBINDEX;
        return false;
    }
    /* PDO 分配/映射对象：读只到当前条目数（与既有行为一致）。 */
    if (obj->m_kind == XETHERCAT_VS_OD_RX_ASSIGN || obj->m_kind == XETHERCAT_VS_OD_TX_ASSIGN ||
        obj->m_kind == XETHERCAT_VS_OD_RX_MAP || obj->m_kind == XETHERCAT_VS_OD_TX_MAP) {
        uint8_t count;
        if (obj->m_kind == XETHERCAT_VS_OD_RX_ASSIGN)
            count = slave->m_obj1C12Count;
        else if (obj->m_kind == XETHERCAT_VS_OD_TX_ASSIGN)
            count = slave->m_obj1C13Count;
        else if (obj->m_kind == XETHERCAT_VS_OD_RX_MAP)
            count = slave->m_obj1A00Count;
        else
            count = slave->m_obj1600Count;
        if (subIndex > 0u && subIndex > count) {
            *abortCode = XETHERCAT_SDO_ABORT_NOSUBINDEX;
            return false;
        }
    }
    if (obj->m_access == XETHERCAT_VS_ACCESS_WO) {
        *abortCode = XETHERCAT_SDO_ABORT_WRITEONLY;
        return false;
    }
    bits = xethercatVsOdBits(slave, obj, subIndex);
    out->m_bits = bits;
    switch (obj->m_kind) {
    case XETHERCAT_VS_OD_DEVICE_TYPE:
        out->m_value = 0x00000008u;
        break;
    case XETHERCAT_VS_OD_NAME:
        out->m_data = (const uint8_t*)kXethercatVsName;
        break;
    case XETHERCAT_VS_OD_SW_VERSION:
        out->m_data = (const uint8_t*)kXethercatVsSwVersion;
        break;
    case XETHERCAT_VS_OD_IDENTITY:
        if (subIndex == 0u) out->m_value = 4u;
        else if (subIndex == 1u) out->m_value = slave->m_vendorId;
        else if (subIndex == 2u) out->m_value = slave->m_productCode;
        else if (subIndex == 3u) out->m_value = slave->m_revisionNo;
        else out->m_value = slave->m_serialNo;
        break;
    case XETHERCAT_VS_OD_SM_TYPE:
        out->m_value = slave->m_obj1C00[subIndex];
        break;
    case XETHERCAT_VS_OD_RX_ASSIGN:
    case XETHERCAT_VS_OD_TX_ASSIGN:
        if (subIndex == 0u) {
            out->m_value = (uint32_t)(obj->m_kind == XETHERCAT_VS_OD_RX_ASSIGN
                                          ? slave->m_obj1C12Count : slave->m_obj1C13Count);
        } else {
            out->m_data = (const uint8_t*)(obj->m_kind == XETHERCAT_VS_OD_RX_ASSIGN
                                               ? &slave->m_obj1C12[subIndex - 1u]
                                               : &slave->m_obj1C13[subIndex - 1u]);
        }
        break;
    case XETHERCAT_VS_OD_RX_MAP:
    case XETHERCAT_VS_OD_TX_MAP:
        if (subIndex == 0u) {
            out->m_value = (uint32_t)(obj->m_kind == XETHERCAT_VS_OD_RX_MAP
                                          ? slave->m_obj1A00Count : slave->m_obj1600Count);
        } else {
            out->m_data = (const uint8_t*)(obj->m_kind == XETHERCAT_VS_OD_RX_MAP
                                               ? &slave->m_obj1A00[subIndex - 1u]
                                               : &slave->m_obj1600[subIndex - 1u]);
        }
        break;
    case XETHERCAT_VS_OD_TEST_BUFFER:
        out->m_data = slave->m_sdoTestBuffer;
        break;
    case XETHERCAT_VS_OD_CONST_RO:
        out->m_value = slave->m_sdoConstRo;
        break;
    default:
        *abortCode = XETHERCAT_SDO_ABORT_UNSUPPORTED;
        return false;
    }
    return true;
}

/**
 * @brief 写入前校验对象/子索引/访问权限与长度。
 * @param total 本次写入的总字节数（expedited 或普通下载发起声明值）。
 * @details 长度与对象位长不符 → 0x06070010（0x2000 按 256 字节容量）。
 */
static bool xethercatVsOdWriteBegin(XEtherCATVirtualSlave* slave, uint16_t index,
                                    uint8_t subIndex, uint32_t total,
                                    uint32_t* abortCode)
{
    const XEtherCATVsOdObject* obj;
    uint32_t expected;

    if (!slave || !abortCode) return false;
    *abortCode = XETHERCAT_SDO_ABORT_NOOBJECT;
    obj = xethercatVsOdFind(index);
    if (!obj) return false;
    if (subIndex > obj->m_maxSub) {
        *abortCode = XETHERCAT_SDO_ABORT_NOSUBINDEX;
        return false;
    }
    if (obj->m_access == XETHERCAT_VS_ACCESS_RO) {
        *abortCode = XETHERCAT_SDO_ABORT_READONLY;
        return false;
    }
    if (obj->m_kind == XETHERCAT_VS_OD_TEST_BUFFER) {
        if (total > 256u) {
            *abortCode = XETHERCAT_SDO_ABORT_TYPEMISMATCH;
            return false;
        }
        return true;
    }
    expected = (xethercatVsOdBits(slave, obj, subIndex) + 7u) / 8u;
    if (total != expected) {
        *abortCode = XETHERCAT_SDO_ABORT_TYPEMISMATCH;
        return false;
    }
    return true;
}

/**
 * @brief 把一段下载数据写进对象（分段时按 offset 追加）。
 * @note  调用前必须已经通过 xethercatVsOdWriteBegin。
 */
static bool xethercatVsOdWriteStore(XEtherCATVirtualSlave* slave, uint16_t index,
                                    uint8_t subIndex, uint32_t offset,
                                    const uint8_t* data, uint32_t len,
                                    uint32_t* abortCode)
{
    const XEtherCATVsOdObject* obj;

    if (!slave || !data || !abortCode) return false;
    *abortCode = XETHERCAT_SDO_ABORT_NOOBJECT;
    obj = xethercatVsOdFind(index);
    if (!obj) return false;
    switch (obj->m_kind) {
    case XETHERCAT_VS_OD_TEST_BUFFER:
        if (offset + len > 256u) {
            *abortCode = XETHERCAT_SDO_ABORT_TYPEMISMATCH;
            return false;
        }
        memcpy(slave->m_sdoTestBuffer + offset, data, len);
        return true;
    case XETHERCAT_VS_OD_SM_TYPE:
        slave->m_obj1C00[subIndex] = data[0];
        return true;
    case XETHERCAT_VS_OD_RX_ASSIGN:
    case XETHERCAT_VS_OD_TX_ASSIGN:
        if (subIndex == 0u) {
            uint8_t count = data[0];
            if (count > 16u) count = 16u;
            if (obj->m_kind == XETHERCAT_VS_OD_RX_ASSIGN)
                slave->m_obj1C12Count = count;
            else
                slave->m_obj1C13Count = count;
        } else {
            uint16_t value = XEtherCAT_readU16(data);
            if (obj->m_kind == XETHERCAT_VS_OD_RX_ASSIGN)
                slave->m_obj1C12[subIndex - 1u] = value;
            else
                slave->m_obj1C13[subIndex - 1u] = value;
        }
        return true;
    case XETHERCAT_VS_OD_RX_MAP:
    case XETHERCAT_VS_OD_TX_MAP:
        if (subIndex == 0u) {
            uint8_t count = data[0];
            if (count > 16u) count = 16u;
            if (obj->m_kind == XETHERCAT_VS_OD_RX_MAP)
                slave->m_obj1A00Count = count;
            else
                slave->m_obj1600Count = count;
        } else {
            uint32_t value = XEtherCAT_readU32(data);
            if (obj->m_kind == XETHERCAT_VS_OD_RX_MAP)
                slave->m_obj1A00[subIndex - 1u] = value;
            else
                slave->m_obj1600[subIndex - 1u] = value;
        }
        return true;
    case XETHERCAT_VS_OD_CONST_WO:
        slave->m_sdoConstWo = XEtherCAT_readU32(data);
        return true;
    default:
        *abortCode = XETHERCAT_SDO_ABORT_UNSUPPORTED;
        return false;
    }
}

/** @brief 下载完成后的对象收尾（0x2000 的有效长度 = 本次写入总字节）。 */
static void xethercatVsOdComplete(XEtherCATVirtualSlave* slave, uint16_t index,
                                  uint8_t subIndex, uint32_t total)
{
    const XEtherCATVsOdObject* obj;
    obj = xethercatVsOdFind(index);
    if (!obj) return;
    if (obj->m_kind == XETHERCAT_VS_OD_TEST_BUFFER)
        slave->m_sdoTestLen = (uint16_t)total;
    (void)subIndex;
}

/** @brief 清掉在途分段状态（收到中止/协议错误时）。 */
static void xethercatVsSdoClearTransfer(XEtherCATVirtualSlave* slave)
{
    if (!slave) return;
    slave->m_sdoSegmented = 0u;
    slave->m_sdoSegTotal = 0u;
    slave->m_sdoSegOffset = 0u;
    slave->m_sdoUploadActive = 0u;
    slave->m_sdoUploadTotal = 0u;
    slave->m_sdoUploadOffset = 0u;
}

static void xethercatVsMailboxResponseHeader(XEtherCATVirtualSlave* slave, uint8_t counter,
                                         uint16_t payloadLen)
{
    memset(slave->m_mailboxIn, 0, XETHERCAT_MAX_MAILBOX);
    XEtherCAT_writeU16(slave->m_mailboxIn + 0u, payloadLen);
    XEtherCAT_writeU16(slave->m_mailboxIn + 2u, 0u);
    slave->m_mailboxIn[4] = 0u;
    slave->m_mailboxIn[5] = (uint8_t)(XETHERCAT_MBXT_COE |
                                      (uint8_t)(counter << XETHERCAT_MBX_TYPE_COUNTER_SHIFT));
    /* CoE header：number 0 + service = SDO response (3) */
    XEtherCAT_writeU16(slave->m_mailboxIn + 6u,
                   (uint16_t)((uint16_t)XEtherCATCoeService_SdoResponse << 12));
}

/** @brief 回一条 SDO abort 应答（指定 abort 码）。 */
static void xethercatVsMailboxAbort(XEtherCATVirtualSlave* slave, uint8_t counter,
                                    uint16_t index, uint8_t subIndex, uint32_t code)
{
    xethercatVsMailboxResponseHeader(slave, counter, 10u);
    slave->m_mailboxIn[8] = (uint8_t)XEtherCATSdoCommand_Abort;
    XEtherCAT_writeU16(slave->m_mailboxIn + 9u, index);
    slave->m_mailboxIn[11] = subIndex;
    XEtherCAT_writeU32(slave->m_mailboxIn + 12u, code);
    ++slave->m_abortCount;
}

/**
 * @brief 回一条 SDO 上传发起响应（照 SOES esc_coe.c SDO_upload）。
 * @details 位长 ≤32 → expedited（命令字带尺寸指示）；否则普通响应
 *          （邮箱数据长度 = 10 + min(总长, 邮箱数据区容量 − 10)），放不下时
 *          记下分段状态，后续由上传段请求推进。
 */
static void xethercatVsSdoUpload(XEtherCATVirtualSlave* slave, uint8_t counter,
                                 uint16_t index, uint8_t subIndex)
{
    XEtherCATVsOdValue value;
    uint32_t abortCode = 0u;
    uint32_t bits;
    uint32_t bytes;
    uint32_t cap;
    uint32_t first = 0u;
    uint32_t declared;
    uint16_t respIndex;
    uint8_t expCmd;
    uint8_t normalCmd;

    /* 新的上传发起：先清掉上一次被中断/超时留下的分段在途状态。 */
    xethercatVsSdoClearTransfer(slave);
    memset(&value, 0, sizeof(value));
    if (!xethercatVsOdRead(slave, index, subIndex, &value, &abortCode)) {
        xethercatVsMailboxAbort(slave, counter, index, subIndex, abortCode);
        return;
    }
    bits = value.m_bits;
    bytes = (bits + 7u) / 8u;
    respIndex = (slave->m_sdoBug == XETHERCAT_VS_SDO_BUG_INIT_INDEX)
                    ? (uint16_t)(index + 1u) : index;
    if (bytes <= 4u) {
        /* expedited：4/3/2/1 字节分别用尺寸指示 0/4/8/12（命令字 43/47/4B/4F）。 */
        expCmd = (uint8_t)((uint8_t)XEtherCATSdoCommand_UploadResponse |
                           XETHERCAT_SDO_EXPEDITED_BIT |
                           XETHERCAT_SDO_SIZE_INDICATOR |
                           ((uint8_t)((4u - bytes) & 0x03u) << 2));
        xethercatVsMailboxResponseHeader(slave, counter, 10u);
        slave->m_mailboxIn[8] = expCmd;
        XEtherCAT_writeU16(slave->m_mailboxIn + 9u, respIndex);
        slave->m_mailboxIn[11] = subIndex;
        if (value.m_data)
            memcpy(slave->m_mailboxIn + 12u, value.m_data, bytes);
        else
            XEtherCAT_writeU32(slave->m_mailboxIn + 12u, value.m_value);
        ++slave->m_sdoReads;
        return;
    }
    cap = xethercatVsMbxInCap(slave);
    if (cap < 10u) {
        xethercatVsMailboxAbort(slave, counter, index, subIndex,
                                XETHERCAT_SDO_ABORT_TYPEMISMATCH);
        return;
    }
    first = cap - 10u;
    if (first > bytes) first = bytes;
    if (bytes > first) {
        /* 需要分段：记住对象与已发首段；首个段请求的翻转位应为 0。 */
        slave->m_sdoUploadActive = 1u;
        slave->m_sdoUploadIndex = index;
        slave->m_sdoUploadSub = subIndex;
        slave->m_sdoUploadTotal = bytes;
        slave->m_sdoUploadOffset = first;
        slave->m_sdoUploadToggle = XETHERCAT_SDO_TOGGLE_BIT;
        slave->m_sdoUploadBugToggle = 0u;
    }
    /* 测试钩子：声明总长改成 +1（超上限）或 0；正常从站不会走这里。 */
    declared = bytes;
    if (slave->m_sdoBug == XETHERCAT_VS_SDO_BUG_UPLOAD_TOTAL_HIGH)
        declared = bytes + 1u;
    else if (slave->m_sdoBug == XETHERCAT_VS_SDO_BUG_UPLOAD_TOTAL_ZERO)
        declared = 0u;
    normalCmd = (uint8_t)((uint8_t)XEtherCATSdoCommand_UploadResponse |
                          XETHERCAT_SDO_SIZE_INDICATOR);
    if (slave->m_sdoBug == XETHERCAT_VS_SDO_BUG_UPLOAD_INIT_COMMAND)
        normalCmd = (uint8_t)XEtherCATSdoCommand_DownloadSegmentResponse; /* 0x20 */
    xethercatVsMailboxResponseHeader(slave, counter, (uint16_t)(10u + first));
    slave->m_mailboxIn[8] = normalCmd;
    XEtherCAT_writeU16(slave->m_mailboxIn + 9u, respIndex);
    slave->m_mailboxIn[11] = subIndex;
    XEtherCAT_writeU32(slave->m_mailboxIn + 12u, declared);
    if (first > 0u) {
        if (value.m_data)
            memcpy(slave->m_mailboxIn + 16u, value.m_data, first);
        else
            XEtherCAT_writeU32(slave->m_mailboxIn + 16u, value.m_value);
    }
    ++slave->m_sdoReads;
}

/**
 * @brief 回一条 SDO 上传段响应（照 SOES esc_coe.c SDO_uploadsegment）。
 * @details 数据从 mbx+9 起（覆盖索引字段，与 SOES 的 `&coeres->command + 1`
 *          同口径），段响应命令字 = 0x00 | 翻转位 | 最后段位。
 */
static void xethercatVsSdoUploadSegment(XEtherCATVirtualSlave* slave, uint8_t counter,
                                        uint8_t command)
{
    XEtherCATVsOdValue value;
    uint32_t abortCode = 0u;
    uint32_t cap;
    uint32_t remain;
    uint32_t size;
    uint32_t sendSize;
    bool last;
    bool sendLast;
    uint8_t reqToggle;
    uint8_t toggle;
    uint8_t respCmd;
    uint16_t payloadLen;

    if (slave->m_sdoUploadActive == 0u) {
        xethercatVsMailboxAbort(slave, counter, 0u, 0u, XETHERCAT_SDO_ABORT_COMMAND);
        return;
    }
    cap = xethercatVsMbxInCap(slave);
    if (cap < 3u) {
        xethercatVsSdoClearTransfer(slave);
        xethercatVsMailboxAbort(slave, counter, slave->m_sdoUploadIndex,
                                slave->m_sdoUploadSub, XETHERCAT_SDO_ABORT_TYPEMISMATCH);
        return;
    }
    remain = slave->m_sdoUploadTotal - slave->m_sdoUploadOffset;
    size = remain > (cap - 3u) ? (cap - 3u) : remain;
    last = size >= remain;
    reqToggle = (uint8_t)(command & XETHERCAT_SDO_TOGGLE_BIT);
    /* CiA301：段请求的翻转位必须与上一段相反（SOES 原版没做该检查）。 */
    if (reqToggle == slave->m_sdoUploadToggle) {
        xethercatVsSdoClearTransfer(slave);
        xethercatVsMailboxAbort(slave, counter, slave->m_sdoUploadIndex,
                                slave->m_sdoUploadSub, XETHERCAT_SDO_ABORT_TOGGLE);
        return;
    }
    slave->m_sdoUploadToggle = reqToggle;
    /* 缺省把请求的翻转位原样抄进响应；测试钩子打开时不翻转（固定 0）。 */
    toggle = (slave->m_sdoUploadBug != 0u)
                 ? slave->m_sdoUploadBugToggle
                 : reqToggle;
    /* 测试钩子：让段长度/最后段位/命令字/空字节位偏离合规行为。 */
    sendSize = size;
    sendLast = last;
    if (slave->m_sdoBug == XETHERCAT_VS_SDO_BUG_UPLOAD_OVERRUN) {
        /* 多发 1 字节；没有邮箱余量时不硬塞（否则先撞邮箱长度校验）。 */
        if (size + 4u <= cap)
            sendSize = size + 1u;
    }
    if (slave->m_sdoBug == XETHERCAT_VS_SDO_BUG_UPLOAD_SHORT_LAST && last)
        sendSize = size > 1u ? size - 1u : 0u;
    if (slave->m_sdoBug == XETHERCAT_VS_SDO_BUG_UPLOAD_UNUSED_BIG && last) {
        sendSize = 2u;
        sendLast = true;
        respCmd = (uint8_t)(XETHERCAT_SDO_LAST_SEGMENT |
                            (3u << XETHERCAT_SDO_UNUSED_SHIFT) | toggle);
        payloadLen = 5u;
    } else {
        respCmd = (uint8_t)(toggle | (sendLast ? XETHERCAT_SDO_LAST_SEGMENT : 0u));
        if (slave->m_sdoBug == XETHERCAT_VS_SDO_BUG_UPLOAD_SEG_COMMAND)
            respCmd = (uint8_t)(respCmd | XEtherCATSdoCommand_DownloadSegmentResponse);
        if (sendLast && sendSize < 7u) {
            respCmd = (uint8_t)(respCmd |
                                ((7u - sendSize) << XETHERCAT_SDO_UNUSED_SHIFT));
            payloadLen = 10u;
        } else {
            payloadLen = (uint16_t)(3u + sendSize);
            /* 兼容性钩子：长最后段仍置空字节位，合规主站应忽略（SOEM 同款）。 */
            if (slave->m_sdoBug == XETHERCAT_VS_SDO_BUG_UPLOAD_UNUSED_ON_LONG && sendLast)
                respCmd = (uint8_t)(respCmd | (1u << XETHERCAT_SDO_UNUSED_SHIFT));
        }
    }
    memset(&value, 0, sizeof(value));
    if (!xethercatVsOdRead(slave, slave->m_sdoUploadIndex, slave->m_sdoUploadSub,
                           &value, &abortCode) || !value.m_data) {
        xethercatVsSdoClearTransfer(slave);
        xethercatVsMailboxAbort(slave, counter, slave->m_sdoUploadIndex,
                                slave->m_sdoUploadSub, abortCode);
        return;
    }
    xethercatVsMailboxResponseHeader(slave, counter, payloadLen);
    slave->m_mailboxIn[8] = respCmd;
    if (sendSize > 0u)
        memcpy(slave->m_mailboxIn + 9u, value.m_data + slave->m_sdoUploadOffset, sendSize);
    slave->m_sdoUploadOffset += sendSize;
    ++slave->m_sdoSegments;
    if (sendLast)
        xethercatVsSdoClearTransfer(slave);
}

/**
 * @brief 处理 SDO 下载发起（expedited 或普通下载首帧，照 SOES SDO_download）。
 * @details 普通下载首帧可带首段（邮箱数据长度 − 10 字节）；超过首段时记下
 *          分段状态，由下载段请求继续。收到首段后「上一段翻转位」按 0x10
 *          起步，使第一个段请求（翻转位 0）正好与它相反。
 */
static void xethercatVsSdoDownload(XEtherCATVirtualSlave* slave, uint8_t counter,
                                   uint8_t command, uint16_t index, uint8_t subIndex,
                                   uint16_t mbxLen)
{
    bool expedited;
    uint32_t total;
    uint32_t first;
    uint32_t abortCode = 0u;
    uint16_t respIndex;
    uint8_t respCmd;
    const uint8_t* data;

    /* 新的下载发起：先清掉上一次被中断/超时留下的分段在途状态。 */
    xethercatVsSdoClearTransfer(slave);
    if (mbxLen < 10u) {
        xethercatVsMailboxAbort(slave, counter, index, subIndex,
                                XETHERCAT_SDO_ABORT_TYPEMISMATCH);
        return;
    }
    expedited = (command & XETHERCAT_SDO_EXPEDITED_BIT) != 0u;
    if (expedited) {
        total = 4u - ((uint32_t)(command & 0x0Cu) >> 2);
        first = total;
        data = slave->m_mailboxOut + 12u;
    } else {
        total = XEtherCAT_readU32(slave->m_mailboxOut + 12u);
        first = (uint32_t)(mbxLen - 10u);
        if (first > total) first = total;
        data = slave->m_mailboxOut + 16u;
    }
    if (!xethercatVsOdWriteBegin(slave, index, subIndex, total, &abortCode)) {
        xethercatVsMailboxAbort(slave, counter, index, subIndex, abortCode);
        return;
    }
    if (!xethercatVsOdWriteStore(slave, index, subIndex, 0u, data, first, &abortCode)) {
        xethercatVsMailboxAbort(slave, counter, index, subIndex, abortCode);
        return;
    }
    if (!expedited && total > first) {
        slave->m_sdoSegmented = 1u;
        slave->m_sdoSegTotal = (uint16_t)total;
        slave->m_sdoSegOffset = (uint16_t)first;
        slave->m_sdoSegIndex = index;
        slave->m_sdoSegSub = subIndex;
        slave->m_sdoSegToggle = XETHERCAT_SDO_TOGGLE_BIT;
    } else {
        xethercatVsOdComplete(slave, index, subIndex, total);
        ++slave->m_sdoWrites;
    }
    respIndex = (slave->m_sdoBug == XETHERCAT_VS_SDO_BUG_INIT_INDEX)
                    ? (uint16_t)(index + 1u) : index;
    respCmd = (uint8_t)XEtherCATSdoCommand_DownloadResponse;
    if (slave->m_sdoBug == XETHERCAT_VS_SDO_BUG_DOWNLOAD_INIT_COMMAND)
        respCmd = (uint8_t)XEtherCATSdoCommand_UploadResponse; /* 0x40 */
    xethercatVsMailboxResponseHeader(slave, counter, 10u);
    slave->m_mailboxIn[8] = respCmd;
    XEtherCAT_writeU16(slave->m_mailboxIn + 9u, respIndex);
    slave->m_mailboxIn[11] = subIndex;
}

/**
 * @brief 处理 SDO 下载段（照 SOES SDO_downloadsegment，并加翻转位校验）。
 * @details 段请求数据长度 = 邮箱数据长度 − 3；正好 7 时再按命令字 bit1~3
 *          扣掉空字节。响应 index/sub 照 SOES 填 0（订正 3）。
 */
static void xethercatVsSdoDownloadSegment(XEtherCATVirtualSlave* slave, uint8_t counter,
                                          uint8_t command, uint16_t mbxLen)
{
    uint8_t toggle;
    uint8_t respCmd;
    uint32_t size;
    uint32_t abortCode = 0u;
    uint16_t index;
    uint8_t subIndex;

    if (slave->m_sdoSegmented == 0u) {
        xethercatVsMailboxAbort(slave, counter, 0u, 0u, XETHERCAT_SDO_ABORT_COMMAND);
        return;
    }
    index = slave->m_sdoSegIndex;
    subIndex = slave->m_sdoSegSub;
    toggle = (uint8_t)(command & XETHERCAT_SDO_TOGGLE_BIT);
    /* CiA301：段请求的翻转位必须与上一段相反（SOES 这一版没做该检查）。 */
    if (toggle == slave->m_sdoSegToggle) {
        xethercatVsSdoClearTransfer(slave);
        xethercatVsMailboxAbort(slave, counter, index, subIndex,
                                XETHERCAT_SDO_ABORT_TOGGLE);
        return;
    }
    slave->m_sdoSegToggle = toggle;
    if (mbxLen < 3u) {
        xethercatVsSdoClearTransfer(slave);
        xethercatVsMailboxAbort(slave, counter, index, subIndex,
                                XETHERCAT_SDO_ABORT_COMMAND);
        return;
    }
    size = (uint32_t)(mbxLen - 3u);
    if (size == 7u)
        size = 7u - ((uint32_t)(command >> 1) & 0x07u);
    if (size == 0u && (command & XETHERCAT_SDO_LAST_SEGMENT) == 0u) {
        xethercatVsSdoClearTransfer(slave);
        xethercatVsMailboxAbort(slave, counter, index, subIndex,
                                XETHERCAT_SDO_ABORT_COMMAND);
        return;
    }
    if ((uint32_t)slave->m_sdoSegOffset + size > (uint32_t)slave->m_sdoSegTotal ||
        (uint32_t)slave->m_sdoSegOffset + size > 256u) {
        xethercatVsSdoClearTransfer(slave);
        xethercatVsMailboxAbort(slave, counter, index, subIndex,
                                XETHERCAT_SDO_ABORT_TYPEMISMATCH);
        return;
    }
    if (size > 0u &&
        !xethercatVsOdWriteStore(slave, index, subIndex, slave->m_sdoSegOffset,
                                 slave->m_mailboxOut + 9u, size, &abortCode)) {
        xethercatVsSdoClearTransfer(slave);
        xethercatVsMailboxAbort(slave, counter, index, subIndex, abortCode);
        return;
    }
    ++slave->m_sdoSegments;
    if ((command & XETHERCAT_SDO_LAST_SEGMENT) != 0u) {
        xethercatVsOdComplete(slave, index, subIndex, slave->m_sdoSegTotal);
        ++slave->m_sdoWrites;
        xethercatVsSdoClearTransfer(slave);
    } else {
        slave->m_sdoSegOffset = (uint16_t)(slave->m_sdoSegOffset + size);
    }
    respCmd = (uint8_t)((uint8_t)XEtherCATSdoCommand_DownloadSegmentResponse | toggle);
    if (slave->m_sdoBug == XETHERCAT_VS_SDO_BUG_DOWNLOAD_SEG_COMMAND)
        respCmd = (uint8_t)((uint8_t)XEtherCATSdoCommand_UploadResponse | toggle);
    else if (slave->m_sdoBug == XETHERCAT_VS_SDO_BUG_DOWNLOAD_TOGGLE)
        respCmd = (uint8_t)((uint8_t)XEtherCATSdoCommand_DownloadSegmentResponse |
                            (uint8_t)(toggle ^ XETHERCAT_SDO_TOGGLE_BIT));
    xethercatVsMailboxResponseHeader(slave, counter, 10u);
    slave->m_mailboxIn[8] = respCmd;
}

static void xethercatVsProcessMailbox(XEtherCATVirtualSlave* slave)
{
    uint16_t mbxLen;
    uint8_t type;
    uint8_t counter;
    uint8_t service;
    uint8_t command;
    uint16_t index;
    uint8_t subIndex;

    if (!slave) return;
    mbxLen = XEtherCAT_readU16(slave->m_mailboxOut + 0u);
    if (mbxLen == 0u || mbxLen > XETHERCAT_MAX_MAILBOX - XETHERCAT_MBX_HEADER_LEN)
        return;
    /* 邮箱长度必须落在 SM0 实际窗口内（SM0 小于 128 时也要成立）。 */
    {
        uint16_t start = 0u;
        uint16_t len = 0u;
        if (!xethercatVsSmWindow(slave, 0u, &start, &len) ||
            len < XETHERCAT_MBX_HEADER_LEN ||
            mbxLen > (uint16_t)(len - XETHERCAT_MBX_HEADER_LEN))
            return;
    }
    type = slave->m_mailboxOut[5];
    counter = (uint8_t)(type >> XETHERCAT_MBX_TYPE_COUNTER_SHIFT);
    if ((type & 0x0Fu) != XETHERCAT_MBXT_COE)
        return;
    service = (uint8_t)((XEtherCAT_readU16(slave->m_mailboxOut + 6u) >> 12) & 0x0Fu);
    if (service != (uint8_t)XEtherCATCoeService_SdoRequest)
        return;
    /* 事件轨迹：本次启动后的第一个 SDO 请求（每台一条，避免挤爆 32 条容量）。 */
    if (slave->m_sdoFirstSeen == 0u) {
        slave->m_sdoFirstSeen = 1u;
        xethercatVsTrace(slave, (uint32_t)XETHERCAT_VT_SDO_FIRST);
    }
    command = slave->m_mailboxOut[8];
    index = XEtherCAT_readU16(slave->m_mailboxOut + 9u);
    subIndex = slave->m_mailboxOut[11];

    /* 主站发来的 SDO 中止：只记录参数并终止在途传输，不回任何帧（真从站同款）。 */
    if (command == (uint8_t)XEtherCATSdoCommand_Abort) {
        ++slave->m_abortReceived;
        slave->m_abortRxIndex = index;
        slave->m_abortRxSub = subIndex;
        slave->m_abortRxCode = (mbxLen >= 10u)
                                   ? XEtherCAT_readU32(slave->m_mailboxOut + 12u) : 0u;
        xethercatVsSdoClearTransfer(slave);
        return;
    }

    /* 测试钩子：对该对象索引的 SDO 一律回指定中止码（code 0 = 不启用）。 */
    if (slave->m_sdoAbortCode != 0u && index == slave->m_sdoAbortIndex) {
        xethercatVsMailboxAbort(slave, counter, index, subIndex, slave->m_sdoAbortCode);
        goto done;
    }

    switch (command & XETHERCAT_SDO_COMMAND_MASK) {
    case (uint8_t)XEtherCATSdoCommand_UploadRequest:
        xethercatVsSdoUpload(slave, counter, index, subIndex);
        break;
    case (uint8_t)XEtherCATSdoCommand_DownloadSegmentResponse:
        /* 普通下载发起 / expedited 下载（命令字高 3 位都是 0x20）。 */
        xethercatVsSdoDownload(slave, counter, command, index, subIndex, mbxLen);
        break;
    case (uint8_t)XEtherCATSdoCommand_UploadSegment:
        xethercatVsSdoUploadSegment(slave, counter, command);
        break;
    case (uint8_t)XEtherCATSdoCommand_DownloadSegment:
        xethercatVsSdoDownloadSegment(slave, counter, command, mbxLen);
        break;
    default:
        xethercatVsMailboxAbort(slave, counter, index, subIndex,
                                XETHERCAT_SDO_ABORT_COMMAND);
        break;
    }
done:
    slave->m_mailboxInLen = 6u + XEtherCAT_readU16(slave->m_mailboxIn + 0u);
    slave->m_mailboxInFull = 1u;
    slave->m_sm[1][5] = (uint8_t)(slave->m_sm[1][5] | 0x08u);
}

/* ==================== 寄存器范围读写 ==================== */

static bool xethercatVsReadReg(XEtherCATVirtualSlave* slave, uint16_t offset,
                           uint8_t* data, uint16_t len)
{
    uint16_t i;
    if (!slave || !data) return false;
    /* 测试钩子：0x0910（8 字节系统时间）的读不执行且不计 WKC。 */
    if (slave->m_dcReadFail != 0u &&
        (uint32_t)offset < 0x0918u &&
        (uint32_t)offset + (uint32_t)len > 0x0910u)
        return false;
    /* 状态寄存器读一次只推进一次（不能在逐字节取值里推进）。 */
    if (offset <= 0x0502u && (uint32_t)offset + len > 0x0502u)
        (void)xethercatVsEepromStatusAdvance(slave);
    for (i = 0u; i < len; ++i)
        data[i] = xethercatVsRegByte(slave, (uint16_t)(offset + i));
    /* 读走 SM1 邮箱后清 "满" 标志（模拟从站邮箱被取走）。 */
    {
        uint16_t start;
        uint16_t wlen;
        if (xethercatVsSmWindow(slave, 1u, &start, &wlen) &&
            (uint32_t)offset < (uint32_t)start + (uint32_t)wlen &&
            (uint32_t)offset + (uint32_t)len > (uint32_t)start) {
            slave->m_mailboxInFull = 0u;
            slave->m_sm[1][5] = (uint8_t)(slave->m_sm[1][5] & (uint8_t)~0x08u);
        }
    }
    return true;
}

/**
 * @brief EEPROM 控制寄存器写（0x0502 起 2 或 6 字节）。
 * @details 命令取 data[1]（线上 0x0100 读命令的高字节）；字地址取
 *          data[2..3]（低 16 位，小端）。命令 1 = 读命令，0 = NOP 清错误位。
 */
static void xethercatVsEepromControlWrite(XEtherCATVirtualSlave* slave, const uint8_t* data,
                                        uint16_t len)
{
    uint8_t command;
    if (!slave || !data || len < 2u) return;
    command = data[1];
    if (command == XETHERCAT_EEPROM_CMD_READ) {
        slave->m_eepromAddr = (len >= 4u)
            ? (uint16_t)((uint16_t)data[2] | ((uint16_t)data[3] << 8)) : 0u;
        slave->m_eepromBusyLeft = slave->m_eepromBusyReads;
        ++slave->m_eepromReads;
        if (slave->m_eepromPdiNack != 0u && slave->m_eepromCfg != 0u) {
            /* 测试钩子：PDI 仍持有 EEPROM → 主站读不到（NACK）。 */
            slave->m_eepromPendingNack = 1u;
        } else if (slave->m_eepromNackLeft > 0u) {
            --slave->m_eepromNackLeft;
            slave->m_eepromPendingNack = 1u;
        }
    } else if (command == XETHERCAT_EEPROM_CMD_NOP) {
        slave->m_eepromPendingNack = 0u;
    }
}

static bool xethercatVsWriteReg(XEtherCATVirtualSlave* slave, uint16_t offset,
                            const uint8_t* data, uint16_t len)
{
    uint16_t i;

    if (!slave || !data || len == 0u) return false;

    if (offset == 0x0000u && len >= 1u) slave->m_type = data[0];
    if (offset <= 0x0001u && (uint32_t)offset + len > 0x0001u)
        slave->m_revision = data[(uint16_t)(1u - offset)];
    if (offset <= 0x0002u && (uint32_t)offset + len > 0x0002u) {
        uint16_t v = 0u;
        for (i = 0u; i < len; ++i) {
            uint16_t o = (uint16_t)(offset + i);
            if (o == 0x0002u) v = (uint16_t)((v & 0xFF00u) | data[i]);
            if (o == 0x0003u) v = (uint16_t)((v & 0x00FFu) | ((uint16_t)data[i] << 8));
        }
        slave->m_build = v;
    }
    if (offset <= 0x0010u && (uint32_t)offset + len > 0x0010u) {
        uint16_t v = slave->m_stationAddress;
        for (i = 0u; i < len; ++i) {
            uint16_t o = (uint16_t)(offset + i);
            if (o == 0x0010u) v = (uint16_t)((v & 0xFF00u) | data[i]);
            if (o == 0x0011u) v = (uint16_t)((v & 0x00FFu) | ((uint16_t)data[i] << 8));
        }
        slave->m_stationAddress = v;
    }
    if (offset <= 0x0012u && (uint32_t)offset + len > 0x0012u) {
        uint16_t v = slave->m_alias;
        for (i = 0u; i < len; ++i) {
            uint16_t o = (uint16_t)(offset + i);
            if (o == 0x0012u) v = (uint16_t)((v & 0xFF00u) | data[i]);
            if (o == 0x0013u) v = (uint16_t)((v & 0x00FFu) | ((uint16_t)data[i] << 8));
        }
        slave->m_alias = v;
    }
    if (offset <= 0x0120u && (uint32_t)offset + len > 0x0120u) {
        uint16_t v = 0u;
        for (i = 0u; i < len; ++i) {
            uint16_t o = (uint16_t)(offset + i);
            if (o == 0x0120u) v = (uint16_t)((v & 0xFF00u) | data[i]);
            if (o == 0x0121u) v = (uint16_t)((v & 0x00FFu) | ((uint16_t)data[i] << 8));
        }
        slave->m_alControl[0] = (uint8_t)(v & 0xFFu);
        slave->m_alControl[1] = (uint8_t)((v >> 8) & 0xFFu);
        xethercatVsHandleAlControl(slave, v);
    }
    if (offset == 0x0500u && len >= 1u)
        slave->m_eepromCfg = data[0];
    if (offset == 0x0502u)
        xethercatVsEepromControlWrite(slave, data, len);
    /* 错误计数器：写任意值把覆盖到的计数器清零（真机口径，到 0xFF 饱和不
     * 回绕；本模型不做自增，只保留注入值与清零语义）。 */
    if (offset <= 0x0313u && (uint32_t)offset + (uint32_t)len > 0x0300u) {
        for (i = 0u; i < len; ++i) {
            uint16_t o = (uint16_t)(offset + i);
            if (o >= 0x0300u && o < 0x0314u)
                slave->m_errorCounters[o - 0x0300u] = 0u;
        }
    }
    /* 看门狗寄存器（0x0410 PDI0 / 0x0420 过程数据；u16 小端，存即可）。 */
    if (offset <= 0x0410u && (uint32_t)offset + (uint32_t)len > 0x0410u) {
        uint16_t v = 0u;
        for (i = 0u; i < len; ++i) {
            uint16_t o = (uint16_t)(offset + i);
            if (o == 0x0410u) v = (uint16_t)((v & 0xFF00u) | data[i]);
            if (o == 0x0411u) v = (uint16_t)((v & 0x00FFu) | ((uint16_t)data[i] << 8));
        }
        slave->m_watchdogPdi = v;
    }
    if (offset <= 0x0420u && (uint32_t)offset + (uint32_t)len > 0x0420u) {
        uint16_t v = 0u;
        for (i = 0u; i < len; ++i) {
            uint16_t o = (uint16_t)(offset + i);
            if (o == 0x0420u) v = (uint16_t)((v & 0xFF00u) | data[i]);
            if (o == 0x0421u) v = (uint16_t)((v & 0x00FFu) | ((uint16_t)data[i] << 8));
        }
        slave->m_watchdogSm = v;
    }
    if (offset >= 0x0600u && (uint32_t)offset + len <= 0x0600u + XETHERCAT_VIRTUAL_FMMU_COUNT * 16u) {
        for (i = 0u; i < len; ++i) {
            uint16_t rel = (uint16_t)(offset + i - 0x0600u);
            slave->m_fmmu[rel / 16u][rel % 16u] = data[i];
        }
        /* 事件轨迹：FMMU0/1 整块（16 字节）编程。 */
        if (len >= 16u) {
            if (offset == 0x0600u)
                xethercatVsTrace(slave, (uint32_t)XETHERCAT_VT_FMMU0);
            else if (offset == 0x0610u)
                xethercatVsTrace(slave, (uint32_t)XETHERCAT_VT_FMMU1);
        }
    }
    if (offset >= 0x0800u && (uint32_t)offset + len <= 0x0800u + XETHERCAT_VIRTUAL_SM_COUNT * 8u) {
        for (i = 0u; i < len; ++i) {
            uint16_t rel = (uint16_t)(offset + i - 0x0800u);
            slave->m_sm[rel / 8u][rel % 8u] = data[i];
        }
        /* 事件轨迹：SM0~SM3 整块（8 字节）编程。 */
        if (len >= 8u) {
            if (offset == 0x0800u)
                xethercatVsTrace(slave, (uint32_t)XETHERCAT_VT_SM0);
            else if (offset == 0x0808u)
                xethercatVsTrace(slave, (uint32_t)XETHERCAT_VT_SM1);
            else if (offset == 0x0810u)
                xethercatVsTrace(slave, (uint32_t)XETHERCAT_VT_SM2);
            else if (offset == 0x0818u)
                xethercatVsTrace(slave, (uint32_t)XETHERCAT_VT_SM3);
        }
    }
    /* 邮箱写按 SM0 实际编程的地址/长度落到 SM0 物理缓冲，并从起始地址起
     * 触发一次邮箱处理（与真实 ESC 的 SM0 DPRAM 窗口一致）。 */
    {
        uint16_t start;
        uint16_t wlen;
        if (xethercatVsSmWindow(slave, 0u, &start, &wlen) &&
            (uint32_t)offset >= (uint32_t)start &&
            (uint32_t)offset + (uint32_t)len <= (uint32_t)start + (uint32_t)wlen) {
            for (i = 0u; i < len; ++i)
                slave->m_mailboxOut[offset + i - start] = data[i];
            if (offset == start && len >= XETHERCAT_MBX_HEADER_LEN)
                xethercatVsProcessMailbox(slave);
        }
    }
    if (offset >= 0x1100u && (uint32_t)offset + len <= 0x1102u) {
        for (i = 0u; i < len; ++i)
            slave->m_outputs[offset + i - 0x1100u] = data[i];
        xethercatVsApplyLinking(slave);
    }
    /* 分布式时钟寄存器区（0x0900~0x09FF）：测试钩子覆盖的写不计入 WKC。 */
    if (offset >= 0x0900u && offset < 0x0A00u)
        return xethercatVsDcRegWrite(slave, offset, data, len);
    return true;
}

/* ==================== 逻辑地址过程数据 ==================== */

static uint16_t xethercatVsLogical(XEtherCATVirtualSlave* slave, uint8_t command,
                               uint32_t logical, uint8_t* data, uint16_t len)
{
    bool isRead = (command == (uint8_t)XEtherCATCommand_LRD ||
                   command == (uint8_t)XEtherCATCommand_LRW);
    bool isWrite = (command == (uint8_t)XEtherCATCommand_LWR ||
                    command == (uint8_t)XEtherCATCommand_LRW);
    bool didRead = false;
    bool didWrite = false;
    uint16_t wkc;
    uint16_t i;
    uint32_t f;

    if (!slave || !data) return 0u;
    for (i = 0u; i < len; ++i) {
        uint32_t la = logical + i;
        for (f = 0u; f < XETHERCAT_VIRTUAL_FMMU_COUNT; ++f) {
            const uint8_t* fm = slave->m_fmmu[f];
            uint32_t logStart;
            uint16_t logLen;
            uint16_t physStart;
            uint8_t type;
            if ((fm[12] & 0x01u) == 0u) continue;
            logStart = XEtherCAT_readU32(fm + 0u);
            logLen = XEtherCAT_readU16(fm + 4u);
            physStart = XEtherCAT_readU16(fm + 8u);
            type = fm[11];
            if (logLen == 0u || la < logStart || la >= logStart + (uint32_t)logLen)
                continue;
            if (type == 2u && isWrite) {
                /* forceAlState 把本站置到 OP 以下：输出过程数据不生效
                 * （写到输出 FMMU 的字节不落、不计 WKC；读照常）。 */
                if (slave->m_forceInhibitOutputs == 0u) {
                    uint16_t phys = (uint16_t)(physStart + (la - logStart));
                    if (phys == 0x1100u) slave->m_outputs[0] = data[i];
                    else if (phys == 0x1101u) slave->m_outputs[1] = data[i];
                    didWrite = true;
                }
            } else if (type == 1u && isRead) {
                uint16_t phys = (uint16_t)(physStart + (la - logStart));
                if (phys == 0x1180u) data[i] = slave->m_inputs[0];
                else if (phys == 0x1181u) data[i] = slave->m_inputs[1];
                didRead = true;
            }
        }
    }
    if (isWrite && didWrite) xethercatVsApplyLinking(slave);
    /* 记录本站已见过落在其 FMMU 范围内的 LRW（requireFirstFrame 钩子用）。 */
    if (command == (uint8_t)XEtherCATCommand_LRW && (didRead || didWrite))
        slave->m_sawLrw = 1u;
    /* WKC 按 ETG/Beckhoff 口径：读成功 +1；读写命令（LRW）的写成功 +2；
     * 纯写命令（LWR）的写成功只 +1。 */
    wkc = (uint16_t)((didRead ? 1u : 0u) |
                     (didWrite
                          ? (command == (uint8_t)XEtherCATCommand_LRW ? 2u : 1u)
                          : 0u));
    if (command == (uint8_t)XEtherCATCommand_LRW && slave->m_lrwWkcExtra != 0u)
        wkc = (uint16_t)(wkc + slave->m_lrwWkcExtra);
    return wkc;
}

/* ==================== 帧处理 ==================== */

uint32_t XEtherCATVirtualSlave_exchange(void* user, const uint8_t* frame, uint32_t len,
                                    uint8_t* response, uint32_t cap)
{
    XEtherCATVirtualSlave* slave = (XEtherCATVirtualSlave*)user;
    XEtherCATFrameParser parser;
    XEtherCATDatagram dg;

    if (!slave || !frame || !response || cap < len ||
        !XEtherCATFrame_isEtherCAT(frame, len))
        return 0u;
    /* 网段会把「上一台处理后的同一缓冲」再传进来（response == frame）；
     * 自拷贝在标准里属于重叠，直接跳过。 */
    if (response != frame)
        memcpy(response, frame, len);
    /* 交换 MAC：应答目的 = 请求源，应答源 = 从站 MAC。 */
    memcpy(response + 0u, frame + 6u, 6u);
    memcpy(response + 6u, slave->m_slaveMac, 6u);

    if (!XEtherCATFrameParser_init(&parser, response, len))
        return 0u;
    while (XEtherCATFrameParser_next(&parser, &dg)) {
        uint8_t* data = (uint8_t*)dg.m_data;
        uint16_t wkc = XEtherCAT_readU16(data + dg.m_dataLen);
        uint16_t wkcAdd = 0u;
        bool match = false;

        switch (dg.m_command) {
        case (uint8_t)XEtherCATCommand_APRD:
        case (uint8_t)XEtherCATCommand_APWR:
        case (uint8_t)XEtherCATCommand_APRW:
            /* 真机自增地址：前面每台转发时 ADP += 1，主站线上值 = 0 - position，
             * 被寻址的这台到达值正好为 0。 */
            match = (dg.m_adp == 0u);
            break;
        case (uint8_t)XEtherCATCommand_FPRD:
        case (uint8_t)XEtherCATCommand_FPWR:
        case (uint8_t)XEtherCATCommand_FPRW:
            match = (slave->m_stationAddress != 0u &&
                     dg.m_adp == slave->m_stationAddress);
            break;
        case (uint8_t)XEtherCATCommand_BRD:
        case (uint8_t)XEtherCATCommand_BWR:
        case (uint8_t)XEtherCATCommand_BRW:
            match = true;
            break;
        case (uint8_t)XEtherCATCommand_LRD:
        case (uint8_t)XEtherCATCommand_LWR:
        case (uint8_t)XEtherCATCommand_LRW:
            match = true;
            break;
        case (uint8_t)XEtherCATCommand_ARMW:
        case (uint8_t)XEtherCATCommand_FRMW:
            /* 读多写命令只由支持 DC 的从站参与（不支持 DC 的台不读不写不计 WKC）。 */
            match = slave->m_dcCapable != 0u;
            break;
        default:
            break;
        }

        if (match) {
            /* 测试钩子：对指定寄存器的定向 FPWR/BWR 整帧不应答（制造事务超时）。 */
            if ((slave->m_dcDropWriteReg != 0u &&
                 dg.m_command == (uint8_t)XEtherCATCommand_FPWR &&
                 dg.m_ado == slave->m_dcDropWriteReg) ||
                (slave->m_dcDropBwrReg != 0u &&
                 dg.m_command == (uint8_t)XEtherCATCommand_BWR &&
                 dg.m_ado == slave->m_dcDropBwrReg))
                return 0u;
            if (dg.m_command == (uint8_t)XEtherCATCommand_LRD ||
                dg.m_command == (uint8_t)XEtherCATCommand_LWR ||
                dg.m_command == (uint8_t)XEtherCATCommand_LRW) {
                wkcAdd = xethercatVsLogical(slave, dg.m_command,
                                       ((uint32_t)dg.m_ado << 16) | dg.m_adp,
                                       data, dg.m_dataLen);
            } else if (dg.m_command == (uint8_t)XEtherCATCommand_ARMW) {
                /* 自增地址读多写：到达值 0 → 读 ADO 进数据报；否则写 ADO。
                 * 每台参与成功的从站贡献 +1（ET1100 Section I §2.5 Table 7）。 */
                if (dg.m_adp == 0u) {
                    if (xethercatVsReadReg(slave, dg.m_ado, data, dg.m_dataLen))
                        wkcAdd = 1u;
                } else if (xethercatVsWriteReg(slave, dg.m_ado, data, dg.m_dataLen)) {
                    wkcAdd = 1u;
                }
            } else if (dg.m_command == (uint8_t)XEtherCATCommand_FRMW) {
                /* 配置地址读多写（ecx_FRMW：ADP 指向的从站读，其余从站写同一 ADO）：
                 * ADP == 本站站地址 → 读 ADO 进数据报；其余支持 DC 的从站把数据报
                 * 8 字节写进自己的同一 ADO（周期帧的 ADO=0x0910 系统时间）。 */
                if (slave->m_stationAddress != 0u &&
                    dg.m_adp == slave->m_stationAddress) {
                    if (xethercatVsReadReg(slave, dg.m_ado, data, dg.m_dataLen))
                        wkcAdd = 1u;
                } else if (xethercatVsWriteReg(slave, dg.m_ado, data, dg.m_dataLen)) {
                    wkcAdd = 1u;
                }
            } else {
                bool isRead = dg.m_command == (uint8_t)XEtherCATCommand_APRD ||
                              dg.m_command == (uint8_t)XEtherCATCommand_FPRD ||
                              dg.m_command == (uint8_t)XEtherCATCommand_BRD;
                bool isWrite = dg.m_command == (uint8_t)XEtherCATCommand_APWR ||
                               dg.m_command == (uint8_t)XEtherCATCommand_FPWR ||
                               dg.m_command == (uint8_t)XEtherCATCommand_BWR;
                bool isBoth = dg.m_command == (uint8_t)XEtherCATCommand_APRW ||
                              dg.m_command == (uint8_t)XEtherCATCommand_FPRW ||
                              dg.m_command == (uint8_t)XEtherCATCommand_BRW;
                if (isRead || isBoth) {
                    if (xethercatVsReadReg(slave, dg.m_ado, data, dg.m_dataLen))
                        wkcAdd = (uint16_t)(wkcAdd | 1u);
                }
                if (isWrite || isBoth) {
                    if (xethercatVsWriteReg(slave, dg.m_ado, data, dg.m_dataLen)) {
                        /* 纯写（APWR/FPWR/BWR）写成功 +1；
                         * 读写（APRW/FPRW/BRW）的写部分 +2。 */
                        wkcAdd = (uint16_t)(wkcAdd | (isBoth ? 2u : 1u));
                        /* 测试钩子：DC 区定向 FPWR 额外加工作计数（制造 WKC 不符）。 */
                        if (slave->m_dcWkcExtra != 0u &&
                            dg.m_command == (uint8_t)XEtherCATCommand_FPWR &&
                            dg.m_ado >= 0x0900u && dg.m_ado < 0x0A00u)
                            wkcAdd = (uint16_t)(wkcAdd + slave->m_dcWkcExtra);
                    }
                }
            }
        }
        /* 回填 WKC：累加本台贡献（同一帧里前面的从站已写过自己的贡献）。 */
        XEtherCAT_writeU16(data + dg.m_dataLen, (uint16_t)(wkc + wkcAdd));
    }
    ++slave->m_framesProcessed;
    return len;
}

/* ==================== 初始化/API ==================== */

void XEtherCATVirtualSlave_init(XEtherCATVirtualSlave* slave)
{
    if (!slave) return;
    memset(slave, 0, sizeof(*slave));
    slave->m_position = 0u;
    slave->m_stationAddress = 0u;
    slave->m_alias = 0u;
    slave->m_type = 0x08u;
    slave->m_revision = 0x01u;
    slave->m_build = 0u;
    slave->m_fmmuCount = (uint8_t)XETHERCAT_VIRTUAL_FMMU_COUNT;
    slave->m_smCount = (uint8_t)XETHERCAT_VIRTUAL_SM_COUNT;
    slave->m_ramSize = 8u; /* KB */
    slave->m_alStatus = (uint16_t)XEtherCATState_Init;
    slave->m_alStatusCode = 0u;
    /* 缺省支持分布式时钟（施工单：既有测试的启动流程会多出 DC 轮）。 */
    slave->m_dcCapable = 1u;
    slave->m_dcConfigFail = 0u;
    /* 上电后 EEPROM 缺省归 PDI（SOEM 启动序列要先写 2 再写 0 拿回主站）。 */
    slave->m_eepromCfg = 1u;
    slave->m_vendorId = 0x00000B95u;
    slave->m_productCode = 0x00000008u;
    slave->m_revisionNo = 0x00000001u;
    slave->m_serialNo = 0x12345678u;
    /* CoE PDO 对象字典（与厂家 ESI 一致）：SM 类型 :1..:4 = 1/2/3/4；
     * 输出 PDO 0x1A00（0x7000:01/02 各 8 位）分配在 0x1C12；
     * 输入 PDO 0x1600（0x6000:01 8 位 + 8 位填充）分配在 0x1C13。 */
    slave->m_obj1C00[0] = 4u;
    slave->m_obj1C00[1] = 1u;
    slave->m_obj1C00[2] = 2u;
    slave->m_obj1C00[3] = 3u;
    slave->m_obj1C00[4] = 4u;
    slave->m_obj1C12Count = 1u;
    slave->m_obj1C12[0] = 0x1A00u;
    slave->m_obj1C13Count = 1u;
    slave->m_obj1C13[0] = 0x1600u;
    slave->m_obj1A00Count = 2u;
    slave->m_obj1A00[0] = 0x70000108u;
    slave->m_obj1A00[1] = 0x70000208u;
    slave->m_obj1600Count = 2u;
    slave->m_obj1600[0] = 0x60000108u;
    slave->m_obj1600[1] = 0x00000008u;
    /* 0x2000 测试对象缺省按满容量（256 字节，内容全 0）可上传；0x2001 为只读常量。 */
    slave->m_sdoTestLen = 256u;
    slave->m_sdoConstRo = 0x00000064u;
    xethercatVsBuildDefaultSii(slave);
    slave->m_slaveMac[0] = 0x02u;
    slave->m_slaveMac[1] = 0x00u;
    slave->m_slaveMac[2] = 0x00u;
    slave->m_slaveMac[3] = 0x00u;
    slave->m_slaveMac[4] = 0x00u;
    slave->m_slaveMac[5] = 0x02u;
}

XEtherCATVirtualSlave* XEtherCATVirtualSlave_create(void)
{
    XEtherCATVirtualSlave* slave = (XEtherCATVirtualSlave*)XMemory_calloc(
        1, sizeof(XEtherCATVirtualSlave), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!slave) return NULL;
    XEtherCATVirtualSlave_init(slave);
    return slave;
}

void XEtherCATVirtualSlave_delete(XEtherCATVirtualSlave* slave)
{
    if (slave) XMemory_free(slave, XCLASS_DEFAULT_MEMORY_TYPE);
}

void XEtherCATVirtualSlave_setStationAddress(XEtherCATVirtualSlave* slave, uint16_t address)
{
    if (slave) slave->m_stationAddress = address;
}

void XEtherCATVirtualSlave_setPosition(XEtherCATVirtualSlave* slave, uint16_t position)
{
    if (slave) slave->m_position = position;
}

void XEtherCATVirtualSlave_setMac(XEtherCATVirtualSlave* slave, const uint8_t mac[6])
{
    if (!slave || !mac) return;
    memcpy(slave->m_slaveMac, mac, 6u);
}

uint8_t XEtherCATVirtualSlave_state(const XEtherCATVirtualSlave* slave)
{
    if (!slave) return 0u;
    return (uint8_t)(slave->m_alStatus & XETHERCAT_AL_STATE_MASK);
}

bool XEtherCATVirtualSlave_isOperational(const XEtherCATVirtualSlave* slave)
{
    return XEtherCATVirtualSlave_state(slave) == (uint8_t)XEtherCATState_Op;
}

/* ==================== 掉线模拟（reset / forceAlState / 错误计数器） ==================== */

void XEtherCATVirtualSlave_reset(XEtherCATVirtualSlave* slave)
{
    uint32_t i;

    if (!slave) return;
    /* AL 状态机回上电态：INIT、状态码 0、输出抑制清。 */
    slave->m_alStatus = (uint16_t)XEtherCATState_Init;
    slave->m_alStatusCode = 0u;
    memset(slave->m_alControl, 0, sizeof(slave->m_alControl));
    slave->m_forceInhibitOutputs = 0u;
    /* SM / FMMU / 站地址 / 别名清零（真机断电后这些配置寄存器回缺省）。 */
    memset(slave->m_sm, 0, sizeof(slave->m_sm));
    memset(slave->m_fmmu, 0, sizeof(slave->m_fmmu));
    slave->m_stationAddress = 0u;
    slave->m_alias = 0u;
    /* 邮箱与输出缓冲（上电为空/继电器断开）。 */
    memset(slave->m_mailboxOut, 0, sizeof(slave->m_mailboxOut));
    memset(slave->m_mailboxIn, 0, sizeof(slave->m_mailboxIn));
    slave->m_mailboxInLen = 0u;
    slave->m_mailboxInFull = 0u;
    slave->m_outputs[0] = 0u;
    slave->m_outputs[1] = 0u;
    slave->m_sawLrw = 0u;
    slave->m_sdoFirstSeen = 0u;
    /* EEPROM 状态机：0x0500 回「归主站」（0）；上电时 EtherCAT 持有接口。 */
    slave->m_eepromCfg = 0u;
    slave->m_eepromCfgAtPreop = 0u;
    slave->m_eepromStatus = 0u;
    slave->m_eepromAddr = 0u;
    slave->m_eepromBusyLeft = 0u;
    slave->m_eepromPendingNack = 0u;
    slave->m_eepromReads = 0u;
    /* SDO 在途传输清掉（断电不保留半截下载）。 */
    slave->m_sdoSegmented = 0u;
    slave->m_sdoSegTotal = 0u;
    slave->m_sdoSegOffset = 0u;
    slave->m_sdoUploadActive = 0u;
    slave->m_sdoUploadTotal = 0u;
    slave->m_sdoUploadOffset = 0u;
    /* 错误计数器 / 看门狗寄存器回缺省。 */
    memset(slave->m_errorCounters, 0, sizeof(slave->m_errorCounters));
    slave->m_watchdogPdi = 0u;
    slave->m_watchdogSm = 0u;
    /* DC 寄存器回缺省；原始计数从 0 重新计（记下 reset 这一刻的网段时间）。 */
    slave->m_dcLatchedLocalNs = 0u;
    slave->m_dcOffsetNs = 0u;
    slave->m_dcSync0StartNs = 0u;
    for (i = 0u; i < 4u; ++i) slave->m_dcReceiveTime[i] = 0u;
    slave->m_dcDelayNs = 0;
    slave->m_dcDriftNs = 0u;
    slave->m_dcSpeedCountStart = 0u;
    slave->m_dcTimeFilter = 0u;
    slave->m_dcCycle0Ns = 0u;
    slave->m_dcCycle1Ns = 0u;
    slave->m_dcCyclicUnitControl = 0u;
    slave->m_dcSyncActivate = 0u;
    slave->m_dcRawBaseNs = xethercatVsExternalRawNs(slave);
}

void XEtherCATVirtualSlave_forceAlState(XEtherCATVirtualSlave* slave,
                                        XEtherCATState state, uint16_t code)
{
    if (!slave) return;
    slave->m_alStatus = (uint16_t)((uint16_t)state & XETHERCAT_AL_STATE_MASK);
    slave->m_alStatusCode = code;
    slave->m_forceInhibitOutputs =
        (uint8_t)((state == XEtherCATState_Op) ? 0u : 1u);
}

void XEtherCATVirtualSlave_setErrorCounters(XEtherCATVirtualSlave* slave,
                                            const uint8_t* raw20)
{
    if (!slave) return;
    if (!raw20) {
        memset(slave->m_errorCounters, 0, sizeof(slave->m_errorCounters));
        return;
    }
    memcpy(slave->m_errorCounters, raw20, sizeof(slave->m_errorCounters));
}

void XEtherCATVirtualSlave_setInputs(XEtherCATVirtualSlave* slave, uint8_t mask)
{
    if (!slave) return;
    slave->m_inputs[0] = mask;
    xethercatVsApplyLinking(slave);
}

uint8_t XEtherCATVirtualSlave_inputs(const XEtherCATVirtualSlave* slave)
{
    return slave ? slave->m_inputs[0] : 0u;
}

uint8_t XEtherCATVirtualSlave_outputs(const XEtherCATVirtualSlave* slave)
{
    return slave ? slave->m_outputs[0] : 0u;
}

uint8_t XEtherCATVirtualSlave_linking(const XEtherCATVirtualSlave* slave)
{
    return slave ? slave->m_outputs[1] : 0u;
}

/* ==================== SII / EEPROM 镜像 API ==================== */

void XEtherCATVirtualSlave_setSii(XEtherCATVirtualSlave* slave, const uint16_t* words,
                                  uint32_t wordCount)
{
    uint32_t n;
    if (!slave) return;
    memset(slave->m_sii, 0, sizeof(slave->m_sii));
    if (!words || wordCount == 0u) return;
    n = wordCount > XETHERCAT_SII_MIRROR_WORDS ? XETHERCAT_SII_MIRROR_WORDS : wordCount;
    memcpy(slave->m_sii, words, (size_t)n * sizeof(uint16_t));
}

void XEtherCATVirtualSlave_setIdentity(XEtherCATVirtualSlave* slave, uint32_t vendorId,
                                       uint32_t productCode, uint32_t revisionNo,
                                       uint32_t serialNo)
{
    if (!slave) return;
    slave->m_vendorId = vendorId;
    slave->m_productCode = productCode;
    slave->m_revisionNo = revisionNo;
    slave->m_serialNo = serialNo;
    /* 与 CoE 0x1018 同源：SII 固定区的身份字一并更新。 */
    xethercatVsSiiSetU32(slave->m_sii, 0x08u, vendorId);
    xethercatVsSiiSetU32(slave->m_sii, 0x0Au, productCode);
    xethercatVsSiiSetU32(slave->m_sii, 0x0Cu, revisionNo);
    xethercatVsSiiSetU32(slave->m_sii, 0x0Eu, serialNo);
}

void XEtherCATVirtualSlave_setEepromR64(XEtherCATVirtualSlave* slave, bool r64)
{
    if (slave) slave->m_eepromR64 = r64 ? 1u : 0u;
}

void XEtherCATVirtualSlave_setEepromBusyReads(XEtherCATVirtualSlave* slave, uint32_t n)
{
    if (!slave) return;
    slave->m_eepromBusyReads = (uint16_t)(n > 0xFFFFu ? 0xFFFFu : n);
    slave->m_eepromBusyLeft = 0u;
}

void XEtherCATVirtualSlave_setEepromNackLeft(XEtherCATVirtualSlave* slave, uint32_t n)
{
    if (!slave) return;
    slave->m_eepromNackLeft = (uint16_t)(n > 0xFFFFu ? 0xFFFFu : n);
    slave->m_eepromPendingNack = 0u;
}

uint64_t XEtherCATVirtualSlave_eepromReads(const XEtherCATVirtualSlave* slave)
{
    return slave ? slave->m_eepromReads : 0u;
}

void XEtherCATVirtualSlave_setEepromPdiNack(XEtherCATVirtualSlave* slave, bool on)
{
    if (slave) slave->m_eepromPdiNack = on ? 1u : 0u;
}

uint8_t XEtherCATVirtualSlave_eepromConfig(const XEtherCATVirtualSlave* slave)
{
    return slave ? slave->m_eepromCfg : 0u;
}

uint8_t XEtherCATVirtualSlave_eepromConfigAtPreop(const XEtherCATVirtualSlave* slave)
{
    return slave ? slave->m_eepromCfgAtPreop : 0u;
}

void XEtherCATVirtualSlave_setRejectState(XEtherCATVirtualSlave* slave, XEtherCATState state)
{
    if (!slave) return;
    slave->m_rejectState = (uint8_t)((uint8_t)state & XETHERCAT_AL_STATE_MASK);
}

void XEtherCATVirtualSlave_setRequireFirstFrame(XEtherCATVirtualSlave* slave, bool require)
{
    if (slave) slave->m_requireFirstFrame = require ? 1u : 0u;
}

void XEtherCATVirtualSlave_setLrwWkcExtra(XEtherCATVirtualSlave* slave, uint16_t extra)
{
    if (slave) slave->m_lrwWkcExtra = extra;
}

void XEtherCATVirtualSlave_setPdoAssign(XEtherCATVirtualSlave* slave, uint16_t assignIndex,
                                        uint8_t sub, uint16_t value)
{
    uint16_t* table;
    if (!slave) return;
    if (assignIndex != XETHERCAT_OD_RXPDO_ASSIGN && assignIndex != XETHERCAT_OD_TXPDO_ASSIGN)
        return;
    table = (assignIndex == XETHERCAT_OD_RXPDO_ASSIGN) ? slave->m_obj1C12 : slave->m_obj1C13;
    if (sub == 0u) {
        uint8_t count = (uint8_t)value;
        if (count > 16u) count = 16u;
        if (assignIndex == XETHERCAT_OD_RXPDO_ASSIGN)
            slave->m_obj1C12Count = count;
        else
            slave->m_obj1C13Count = count;
        return;
    }
    if (sub <= 16u) table[sub - 1u] = value;
}

void XEtherCATVirtualSlave_setPdoMapEntry(XEtherCATVirtualSlave* slave, uint16_t pdoIndex,
                                          uint8_t sub, uint32_t value)
{
    uint32_t* table;
    if (!slave) return;
    if (pdoIndex != 0x1A00u && pdoIndex != 0x1600u) return;
    table = (pdoIndex == 0x1A00u) ? slave->m_obj1A00 : slave->m_obj1600;
    if (sub == 0u) {
        uint8_t count = (uint8_t)value;
        if (count > 16u) count = 16u;
        if (pdoIndex == 0x1A00u)
            slave->m_obj1A00Count = count;
        else
            slave->m_obj1600Count = count;
        return;
    }
    if (sub <= 16u) table[sub - 1u] = value;
}

void XEtherCATVirtualSlave_setSdoAbortIndex(XEtherCATVirtualSlave* slave, uint16_t index,
                                            uint32_t code)
{
    if (!slave) return;
    if (code == 0u) {
        slave->m_sdoAbortIndex = 0u;
        slave->m_sdoAbortCode = 0u;
        return;
    }
    slave->m_sdoAbortIndex = index;
    slave->m_sdoAbortCode = code;
}

void XEtherCATVirtualSlave_setSmCommType(XEtherCATVirtualSlave* slave, uint8_t sub,
                                         uint8_t value)
{
    if (!slave || sub > 4u) return;
    slave->m_obj1C00[sub] = value;
}

/* ==================== SDO 测试对象 / 观察钩子 ==================== */

void XEtherCATVirtualSlave_setTestBuffer(XEtherCATVirtualSlave* slave,
                                         const uint8_t* data, uint32_t len)
{
    uint32_t n;
    if (!slave) return;
    n = len > 256u ? 256u : len;
    memset(slave->m_sdoTestBuffer, 0, sizeof(slave->m_sdoTestBuffer));
    if (data && n > 0u) memcpy(slave->m_sdoTestBuffer, data, n);
    slave->m_sdoTestLen = (uint16_t)n;
}

uint32_t XEtherCATVirtualSlave_testBuffer(const XEtherCATVirtualSlave* slave,
                                          uint8_t* out, uint32_t cap)
{
    uint32_t n;
    if (!slave) return 0u;
    n = slave->m_sdoTestLen > 256u ? 256u : (uint32_t)slave->m_sdoTestLen;
    if (n > cap) n = cap;
    if (out && n > 0u) memcpy(out, slave->m_sdoTestBuffer, n);
    return n;
}

uint64_t XEtherCATVirtualSlave_sdoSegments(const XEtherCATVirtualSlave* slave)
{
    return slave ? slave->m_sdoSegments : 0u;
}

uint64_t XEtherCATVirtualSlave_abortSent(const XEtherCATVirtualSlave* slave)
{
    return slave ? slave->m_abortCount : 0u;
}

uint64_t XEtherCATVirtualSlave_abortReceived(const XEtherCATVirtualSlave* slave)
{
    return slave ? slave->m_abortReceived : 0u;
}

uint16_t XEtherCATVirtualSlave_abortReceivedIndex(const XEtherCATVirtualSlave* slave)
{
    return slave ? slave->m_abortRxIndex : 0u;
}

uint8_t XEtherCATVirtualSlave_abortReceivedSub(const XEtherCATVirtualSlave* slave)
{
    return slave ? slave->m_abortRxSub : 0u;
}

uint32_t XEtherCATVirtualSlave_abortReceivedCode(const XEtherCATVirtualSlave* slave)
{
    return slave ? slave->m_abortRxCode : 0u;
}

void XEtherCATVirtualSlave_setSdoToggleBug(XEtherCATVirtualSlave* slave, bool on)
{
    if (!slave) return;
    slave->m_sdoUploadBug = on ? 1u : 0u;
    slave->m_sdoUploadBugToggle = 0u;
}

void XEtherCATVirtualSlave_setSdoResponseBug(XEtherCATVirtualSlave* slave,
                                             XEtherCATVirtualSdoBug bug)
{
    if (!slave) return;
    slave->m_sdoBug = (uint8_t)((uint32_t)bug & 0xFFu);
}

/* ==================== 分布式时钟（DC）模型 API ==================== */

void XEtherCATVirtualSlave_setTimeFn(XEtherCATVirtualSlave* slave,
                                     XEtherCATVirtualTimeFn fn, void* user)
{
    if (!slave) return;
    slave->m_timeFn = fn;
    slave->m_timeUser = user;
}

void XEtherCATVirtualSlave_setLocalTimeNs(XEtherCATVirtualSlave* slave, uint64_t ns)
{
    if (slave) slave->m_localTimeNs = ns;
}

void XEtherCATVirtualSlave_setDcCapable(XEtherCATVirtualSlave* slave, bool capable)
{
    if (slave) slave->m_dcCapable = capable ? 1u : 0u;
}

void XEtherCATVirtualSlave_setDcConfigFail(XEtherCATVirtualSlave* slave, bool fail)
{
    if (slave) slave->m_dcConfigFail = fail ? 1u : 0u;
}

void XEtherCATVirtualSlave_setDcSyncFail(XEtherCATVirtualSlave* slave, bool fail)
{
    if (slave) slave->m_dcSyncFail = fail ? 1u : 0u;
}

void XEtherCATVirtualSlave_setDcDropWriteReg(XEtherCATVirtualSlave* slave, uint16_t ado)
{
    if (slave) slave->m_dcDropWriteReg = ado;
}

void XEtherCATVirtualSlave_setDcDropBroadcastReg(XEtherCATVirtualSlave* slave, uint16_t ado)
{
    if (slave) slave->m_dcDropBwrReg = ado;
}

void XEtherCATVirtualSlave_setDcWriteWkcExtra(XEtherCATVirtualSlave* slave, uint16_t extra)
{
    if (slave) slave->m_dcWkcExtra = extra;
}

void XEtherCATVirtualSlave_setDcReadFail(XEtherCATVirtualSlave* slave, bool fail)
{
    if (slave) slave->m_dcReadFail = fail ? 1u : 0u;
}

void XEtherCATVirtualSlave_adjustDcOffsetNs(XEtherCATVirtualSlave* slave, int32_t deltaNs)
{
    if (!slave) return;
    /* 无符号加法：负增量按补码回绕，本地时间随之后移/前移。 */
    slave->m_dcOffsetNs = slave->m_dcOffsetNs + (uint64_t)(int64_t)deltaNs;
}

uint32_t XEtherCATVirtualSlave_dcLatchWrites(const XEtherCATVirtualSlave* slave)
{
    return slave ? slave->m_dcLatchWrites : 0u;
}

/** @brief 同步脉冲计数：对应位激活且周期非 0 时按本地 DC 时间推算，否则 0。 */
static uint32_t xethercatVsSyncCount(const XEtherCATVirtualSlave* slave, uint8_t actBit,
                                     uint32_t cycleNs)
{
    uint64_t local;
    uint64_t start;
    if (!slave || !slave->m_dcCapable) return 0u;
    if ((slave->m_dcSyncActivate & actBit) == 0u || cycleNs == 0u) return 0u;
    local = xethercatVsLocalDcNs(slave);
    start = slave->m_dcSync0StartNs;
    if (local < start) return 0u;
    return (uint32_t)((local - start) / cycleNs + 1u);
}

uint32_t XEtherCATVirtualSlave_sync0Count(const XEtherCATVirtualSlave* slave)
{
    if (!slave) return 0u;
    return xethercatVsSyncCount(slave, XETHERCAT_DC_ACT_SYNC0, slave->m_dcCycle0Ns);
}

uint32_t XEtherCATVirtualSlave_sync1Count(const XEtherCATVirtualSlave* slave)
{
    if (!slave) return 0u;
    /* 真机口径：SYNC1 周期为 0 时跟随 SYNC0（用 SYNC0 周期推算脉冲数）。 */
    return xethercatVsSyncCount(slave, XETHERCAT_DC_ACT_SYNC1,
                                slave->m_dcCycle1Ns != 0u ? slave->m_dcCycle1Ns
                                                          : slave->m_dcCycle0Ns);
}

/* ==================== 事件轨迹 API ==================== */

void XEtherCATVirtualSlave_setSeq(XEtherCATVirtualSlave* slave, uint32_t* seq)
{
    if (slave) slave->m_seq = seq;
}

uint32_t XEtherCATVirtualSlave_traceCount(const XEtherCATVirtualSlave* slave)
{
    return slave ? (uint32_t)slave->m_traceCount : 0u;
}

uint32_t XEtherCATVirtualSlave_traceSeq(const XEtherCATVirtualSlave* slave,
                                        XEtherCATVirtualTraceKind kind)
{
    uint32_t i;
    if (!slave) return UINT32_MAX;
    for (i = 0u; i < (uint32_t)slave->m_traceCount; ++i) {
        if (slave->m_traceKind[i] == (uint8_t)kind)
            return slave->m_traceSeq[i];
    }
    return UINT32_MAX;
}

bool XEtherCATVirtualSlave_traceOverflowed(const XEtherCATVirtualSlave* slave)
{
    return slave && slave->m_traceOverflow != 0u;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON */
