/**
 * @file       XEtherCATSlaveCoe.c
 * @brief      EtherCAT 从站 CoE/SDO 服务器实现（照 SOES esc_coe.c）。
 * @details    邮箱帧布局（全部小端）：
 *               [0] 长度 u16（不含 6 字节邮箱头）  [2] 地址 u16
 *               [4] 优先级/通道 u8                 [5] 类型 u8（低 4 位 3 = CoE）
 *               [6] CoE 服务 u16（bit15..12 = 服务号，3 = SDO 响应）
 *               [8] SDO 命令 u8  [9] 索引 u16  [11] 子索引 u8  [12] 数据/中止码
 *             段传输的命令字/翻转位口径与 XEtherCATVirtualSlave.c 的
 *             xethercatVsSdoUploadSegment / xethercatVsSdoDownloadSegment
 *             一致（它们又被主站回归逐段核对，S13 闭环时两个从站实现互通）。
 */
#include "XEtherCATSlaveCoe.h"
#include "XEtherCATSlave.h"
#include "XEtherCATSlaveOd.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON

#include <string.h>

/** @brief 邮箱头长度。 */
#define XETHERCAT_SLAVE_COE_MBX_HEADER 6u
/** @brief CoE 头长度（服务号 u16）。 */
#define XETHERCAT_SLAVE_COE_HEADER 2u
/** @brief SDO 头长度（命令 1 + 索引 2 + 子索引 1 + 数据 4）。 */
#define XETHERCAT_SLAVE_COE_SDO_HEADER 8u
/** @brief SDO 固定数据区起点（6 + 2 + 4）。 */
#define XETHERCAT_SLAVE_COE_DATA_OFFSET 12u
/** @brief 段头长度（CoE 头 2 + 命令 1）。 */
#define XETHERCAT_SLAVE_COE_SEGMENT_HEADER 3u
/** @brief 邮箱数据的缺省长度字段（CoE 头 2 + SDO 头 8 = 10）。 */
#define XETHERCAT_SLAVE_COE_DEFAULT_LENGTH 10u

/* ==================== 小工具 ==================== */

/** @brief 清掉在途分段状态（新发起/中止/协议错误）。 */
static void xethercatSlaveCoeClearSegment(XEtherCATSlaveCoe* coe)
{
    if (!coe) return;
    coe->m_segActive = 0u;
    coe->m_segIsUpload = 0u;
    coe->m_segToggle = (uint8_t)XETHERCAT_SDO_TOGGLE_BIT; /* 首个段请求应为 0 */
    coe->m_segIndex = 0u;
    coe->m_segSubIndex = 0u;
    coe->m_segTotal = 0u;
    coe->m_segDone = 0u;
    coe->m_segCapacity = 0u;
    coe->m_segRead = NULL;
    coe->m_segWrite = NULL;
}

/**
 * @brief 写应答邮箱头 + CoE 头（SDO 响应固定服务号 3）。
 * @note  调用方负责把 response 清零并把容量算够（payloadLen + 6 ≤ 容量）。
 */
static void xethercatSlaveCoeResponseHeader(uint8_t* response, uint16_t payloadLen,
                                            uint8_t counter)
{
    XEtherCAT_writeU16(response + 0u, payloadLen);
    XEtherCAT_writeU16(response + 2u, 0u);
    response[4] = 0u;
    response[5] = (uint8_t)(XETHERCAT_MBXT_COE |
                            (uint8_t)((uint8_t)(counter << XETHERCAT_MBX_TYPE_COUNTER_SHIFT) &
                                      0xF0u));
    XEtherCAT_writeU16(response + 6u,
                       (uint16_t)((uint16_t)XEtherCATCoeService_SdoResponse << 12));
}

/** @brief 回一条 SDO 中止响应（命令 0x80 + 索引 + 子索引 + 中止码）。 */
static bool xethercatSlaveCoeAbort(XEtherCATSlaveCoe* coe, uint8_t* response,
                                   uint32_t capacity, uint32_t* responseLen,
                                   uint16_t index, uint8_t subIndex, uint32_t code,
                                   uint8_t counter)
{
    if (!coe || !response || !responseLen) return false;
    /* 中止帧总长 16（邮箱头 6 + 长度 10）。SM1 放不下就无应答。 */
    if (capacity < 16u) return false;
    memset(response, 0, 16u);
    xethercatSlaveCoeResponseHeader(response, XETHERCAT_SLAVE_COE_DEFAULT_LENGTH, counter);
    response[8] = (uint8_t)XEtherCATSdoCommand_Abort;
    XEtherCAT_writeU16(response + 9u, index);
    response[11] = subIndex;
    XEtherCAT_writeU32(response + 12u, code);
    ++coe->m_abortSent;
    coe->m_lastAbortCode = code;
    *responseLen = 16u;
    return true;
}

/**
 * @brief 按 (index, subIndex) 查条目，失败时区分 0x06020000 / 0x06090011。
 * @note  与 XEtherCATSlaveOd_find 同款查找顺序（精确后索引级回退）。
 */
static bool xethercatSlaveCoeFind(const XEtherCATSlaveOd* od, uint16_t index,
                                  uint8_t subIndex, const XEtherCATSlaveOdEntry** entry,
                                  uint32_t* abortCode)
{
    uint32_t i;

    if (!abortCode) return false;
    *abortCode = (uint32_t)XETHERCAT_SDO_ABORT_NOOBJECT;
    if (!od || !od->m_entries || !entry || od->m_count == 0u) return false;
    if (XEtherCATSlaveOd_find(od, index, subIndex, entry)) return true;
    for (i = 0u; i < (uint32_t)od->m_count; ++i) {
        if (od->m_entries[i].m_index == index) {
            *abortCode = (uint32_t)XETHERCAT_SDO_ABORT_NOSUBINDEX;
            break;
        }
    }
    return false;
}

/** @brief 把 ≤64 位常量值按小端铺到 size 字节（超出 8 字节的其余字节补 0）。 */
static void xethercatSlaveCoePackValue(uint64_t value, uint8_t* out, uint32_t size)
{
    uint32_t k;

    if (!out) return;
    for (k = 0u; k < size; ++k) {
        if (k < 8u)
            out[k] = (uint8_t)((value >> (8u * k)) & 0xFFu);
        else
            out[k] = 0u;
    }
}

/** @brief 非整字节位长的变量在写完最后一个字节后清掉高位（与对象字典同口径）。 */
static void xethercatSlaveCoeMaskTail(const XEtherCATSlaveOdEntry* entry)
{
    uint32_t bytes;

    if (!entry || !entry->m_data || entry->m_bitLen >= 64u) return;
    if ((entry->m_bitLen & 7u) == 0u) return;
    bytes = ((uint32_t)entry->m_bitLen + 7u) >> 3;
    if (bytes == 0u) return;
    ((uint8_t*)entry->m_data)[bytes - 1u] &=
        (uint8_t)((1u << (entry->m_bitLen & 7u)) - 1u);
}

/** @brief 分段下载完成后按对象位长清掉最后一字节的高位（重查条目）。 */
static void xethercatSlaveCoeMaskObject(XEtherCATSlave* slave, uint16_t index,
                                        uint8_t subIndex)
{
    const XEtherCATSlaveOdEntry* entry = NULL;
    uint32_t abortCode = 0u;

    if (!slave) return;
    if (xethercatSlaveCoeFind(slave->m_od, index, subIndex, &entry, &abortCode))
        xethercatSlaveCoeMaskTail(entry);
}

/* ==================== SDO 上传 ==================== */

/**
 * @brief 处理上传发起（照 SOES SDO_upload）：expedited / 普通 / 分段首段。
 * @note  新的发起先清上一次残留的分段状态。
 */
static bool xethercatSlaveCoeUpload(XEtherCATSlave* slave, const uint8_t* request,
                                    uint32_t requestLen, uint8_t* response,
                                    uint32_t capacity, uint32_t* responseLen,
                                    uint16_t index, uint8_t subIndex, uint8_t counter)
{
    XEtherCATSlaveCoe* coe;
    const XEtherCATSlaveOdEntry* entry = NULL;
    const uint8_t* source;
    uint8_t valueBytes[8];
    uint32_t abortCode = 0u;
    uint32_t size;
    uint32_t capData;
    uint32_t first;
    uint16_t payloadLen;
    uint8_t command;
    bool ok;

    (void)request;
    (void)requestLen;
    if (!slave) return false;
    coe = &slave->m_coe;

    xethercatSlaveCoeClearSegment(coe);
    if (!xethercatSlaveCoeFind(slave->m_od, index, subIndex, &entry, &abortCode))
        return xethercatSlaveCoeAbort(coe, response, capacity, responseLen, index, subIndex,
                                      abortCode, counter);
    if (entry->m_access == (uint8_t)XEtherCATSlaveOdAccess_WriteOnly)
        return xethercatSlaveCoeAbort(coe, response, capacity, responseLen, index, subIndex,
                                      (uint32_t)XETHERCAT_SDO_ABORT_WRITEONLY, counter);
    size = ((uint32_t)entry->m_bitLen + 7u) >> 3;
    if (size == 0u)
        return xethercatSlaveCoeAbort(coe, response, capacity, responseLen, index, subIndex,
                                      (uint32_t)XETHERCAT_SDO_ABORT_UNSUPPORTED, counter);
    if (entry->m_data != NULL) {
        source = (const uint8_t*)entry->m_data;
    } else {
        uint64_t value = 0u;
        uint32_t bits = 0u;
        uint32_t readAbort = 0u;
        if (entry->m_bitLen > 64u)
            return xethercatSlaveCoeAbort(coe, response, capacity, responseLen, index,
                                          subIndex,
                                          (uint32_t)XETHERCAT_SDO_ABORT_UNSUPPORTED, counter);
        ok = XEtherCATSlaveOd_read(slave->m_od, index, subIndex, &value, &bits, &readAbort);
        if (!ok)
            return xethercatSlaveCoeAbort(coe, response, capacity, responseLen, index,
                                          subIndex, readAbort, counter);
        xethercatSlaveCoePackValue(value, valueBytes, size);
        source = valueBytes;
    }

    /* expedited：≤4 字节，命令 0x43/0x47/0x4B/0x4F。 */
    if (size <= 4u) {
        if (capacity < 16u) return false;
        memset(response, 0, 16u);
        xethercatSlaveCoeResponseHeader(response, XETHERCAT_SLAVE_COE_DEFAULT_LENGTH, counter);
        command = (uint8_t)((uint8_t)XEtherCATSdoCommand_UploadResponse |
                            XETHERCAT_SDO_EXPEDITED_BIT |
                            XETHERCAT_SDO_SIZE_INDICATOR |
                            (uint8_t)((uint8_t)(4u - size) << 2));
        response[8] = command;
        XEtherCAT_writeU16(response + 9u, index);
        response[11] = subIndex;
        memcpy(response + XETHERCAT_SLAVE_COE_DATA_OFFSET, source, (size_t)size);
        ++coe->m_sdoReads;
        *responseLen = 16u;
        return true;
    }

    /* 普通响应：数据区 = [总长 u32][首段]；首段放不下 SM1 时记分段状态。 */
    if (capacity < XETHERCAT_SLAVE_COE_MBX_HEADER + XETHERCAT_SLAVE_COE_DEFAULT_LENGTH)
        return false;
    capData = capacity - XETHERCAT_SLAVE_COE_MBX_HEADER;
    first = capData - XETHERCAT_SLAVE_COE_DEFAULT_LENGTH;
    if (first > size) first = size;
    if (size > first) {
        if (entry->m_data == NULL) {
            /* 常量对象 >4 字节且需要分段：没有可引用的数据源（不改写常量表）。 */
            return xethercatSlaveCoeAbort(coe, response, capacity, responseLen, index,
                                          subIndex,
                                          (uint32_t)XETHERCAT_SDO_ABORT_UNSUPPORTED, counter);
        }
        coe->m_segActive = 1u;
        coe->m_segIsUpload = 1u;
        coe->m_segIndex = index;
        coe->m_segSubIndex = subIndex;
        coe->m_segTotal = size;
        coe->m_segDone = first;
        coe->m_segRead = source;
    }
    payloadLen = (uint16_t)(XETHERCAT_SLAVE_COE_DEFAULT_LENGTH + first);
    memset(response, 0, (size_t)(XETHERCAT_SLAVE_COE_MBX_HEADER + payloadLen));
    xethercatSlaveCoeResponseHeader(response, payloadLen, counter);
    response[8] = (uint8_t)((uint8_t)XEtherCATSdoCommand_UploadResponse |
                            XETHERCAT_SDO_SIZE_INDICATOR);
    XEtherCAT_writeU16(response + 9u, index);
    response[11] = subIndex;
    XEtherCAT_writeU32(response + XETHERCAT_SLAVE_COE_DATA_OFFSET, size);
    if (first > 0u)
        memcpy(response + XETHERCAT_SLAVE_COE_DATA_OFFSET + 4u, source, (size_t)first);
    ++coe->m_sdoReads;
    *responseLen = XETHERCAT_SLAVE_COE_MBX_HEADER + payloadLen;
    return true;
}

/**
 * @brief 处理上传段请求（照 SOES SDO_uploadsegment）。
 * @details 段响应命令 = 0x00 | 翻转位 | 最后段位；数据从邮箱偏移 9 起
 *          （覆盖索引字段，与 SOES 的 `&command + 1` 同口径）。末段不足
 *          7 字节时邮箱数据长度取 10，空字节数写进命令字 bit1~3。
 */
static bool xethercatSlaveCoeUploadSegment(XEtherCATSlave* slave, uint8_t command,
                                           uint8_t* response, uint32_t capacity,
                                           uint32_t* responseLen, uint8_t counter)
{
    XEtherCATSlaveCoe* coe;
    uint32_t capData;
    uint32_t remain;
    uint32_t chunk;
    uint16_t payloadLen;
    uint8_t toggleReq;
    uint8_t respCmd;
    bool last;

    if (!slave) return false;
    coe = &slave->m_coe;
    if (coe->m_segActive == 0u || coe->m_segIsUpload == 0u)
        return xethercatSlaveCoeAbort(coe, response, capacity, responseLen, 0u, 0u,
                                      (uint32_t)XETHERCAT_SDO_ABORT_COMMAND, counter);

    toggleReq = (uint8_t)(command & XETHERCAT_SDO_TOGGLE_BIT);
    /* 段请求的翻转位必须与上一段相反（期望值初值 0x10 → 首个段请求 0）。 */
    if (toggleReq == coe->m_segToggle) {
        uint16_t index = coe->m_segIndex;
        uint8_t subIndex = coe->m_segSubIndex;
        xethercatSlaveCoeClearSegment(coe);
        return xethercatSlaveCoeAbort(coe, response, capacity, responseLen, index, subIndex,
                                      (uint32_t)XETHERCAT_SDO_ABORT_TOGGLE, counter);
    }
    if (capacity < XETHERCAT_SLAVE_COE_MBX_HEADER + XETHERCAT_SLAVE_COE_SEGMENT_HEADER)
        return false;
    capData = capacity - XETHERCAT_SLAVE_COE_MBX_HEADER;
    remain = coe->m_segTotal - coe->m_segDone;
    chunk = remain;
    if (chunk > capData - XETHERCAT_SLAVE_COE_SEGMENT_HEADER)
        chunk = capData - XETHERCAT_SLAVE_COE_SEGMENT_HEADER;
    last = chunk >= remain;

    respCmd = (uint8_t)(toggleReq | (uint8_t)(last ? XETHERCAT_SDO_LAST_SEGMENT : 0u));
    if (last && chunk < 7u) {
        respCmd = (uint8_t)(respCmd |
                            (uint8_t)((7u - chunk) << XETHERCAT_SDO_UNUSED_SHIFT));
        payloadLen = XETHERCAT_SLAVE_COE_DEFAULT_LENGTH;
    } else {
        payloadLen = (uint16_t)(XETHERCAT_SLAVE_COE_SEGMENT_HEADER + chunk);
    }
    if (capacity < (uint32_t)XETHERCAT_SLAVE_COE_MBX_HEADER + payloadLen) return false;
    memset(response, 0, (size_t)(XETHERCAT_SLAVE_COE_MBX_HEADER + payloadLen));
    xethercatSlaveCoeResponseHeader(response, payloadLen, counter);
    response[8] = respCmd;
    if (chunk > 0u)
        memcpy(response + XETHERCAT_SLAVE_COE_MBX_HEADER + XETHERCAT_SLAVE_COE_SEGMENT_HEADER,
               coe->m_segRead + coe->m_segDone, (size_t)chunk);
    coe->m_segDone += chunk;
    coe->m_segToggle = toggleReq;
    ++coe->m_segments;
    if (last)
        xethercatSlaveCoeClearSegment(coe);
    *responseLen = XETHERCAT_SLAVE_COE_MBX_HEADER + payloadLen;
    return true;
}

/* ==================== SDO 下载 ==================== */

/**
 * @brief 处理下载发起（expedited 或普通下载首帧，照 SOES SDO_download）。
 * @details 普通下载首帧数据 = 邮箱数据长度 − 10 字节；声明总长超过首段时记
 *          分段状态。新的发起先清上一次残留的分段状态。
 */
static bool xethercatSlaveCoeDownloadInitiate(XEtherCATSlave* slave, const uint8_t* request,
                                              uint8_t command, uint32_t mbxLen,
                                              uint8_t* response, uint32_t capacity,
                                              uint32_t* responseLen, uint16_t index,
                                              uint8_t subIndex, uint8_t counter)
{
    XEtherCATSlaveCoe* coe;
    const XEtherCATSlaveOdEntry* entry = NULL;
    uint32_t abortCode = 0u;
    uint32_t total;
    uint32_t first;
    uint32_t expected;
    const uint8_t* data;
    bool expedited;

    if (!slave) return false;
    coe = &slave->m_coe;
    /* 中止帧/成功应答都是 16 字节：SM1 放不下就先不动对象（fail-closed）。 */
    if (capacity < 16u) return false;
    xethercatSlaveCoeClearSegment(coe);
    if (mbxLen < XETHERCAT_SLAVE_COE_DEFAULT_LENGTH)
        return xethercatSlaveCoeAbort(coe, response, capacity, responseLen, index, subIndex,
                                      (uint32_t)XETHERCAT_SDO_ABORT_TYPEMISMATCH, counter);
    expedited = (command & (uint8_t)XETHERCAT_SDO_EXPEDITED_BIT) != 0u;
    if (expedited) {
        total = 4u - (((uint32_t)command & 0x0Cu) >> 2);
        first = total;
        data = request + XETHERCAT_SLAVE_COE_DATA_OFFSET;
    } else {
        total = XEtherCAT_readU32(request + XETHERCAT_SLAVE_COE_DATA_OFFSET) & 0xFFFFu;
        first = mbxLen - XETHERCAT_SLAVE_COE_DEFAULT_LENGTH;
        if (first > total) first = total;
        data = request + XETHERCAT_SLAVE_COE_DATA_OFFSET + 4u;
    }
    if (!xethercatSlaveCoeFind(slave->m_od, index, subIndex, &entry, &abortCode))
        return xethercatSlaveCoeAbort(coe, response, capacity, responseLen, index, subIndex,
                                      abortCode, counter);
    if (entry->m_access == (uint8_t)XEtherCATSlaveOdAccess_ReadOnly || entry->m_data == NULL)
        return xethercatSlaveCoeAbort(coe, response, capacity, responseLen, index, subIndex,
                                      (uint32_t)XETHERCAT_SDO_ABORT_READONLY, counter);
    expected = ((uint32_t)entry->m_bitLen + 7u) >> 3;
    if (expected == 0u || total != expected)
        return xethercatSlaveCoeAbort(coe, response, capacity, responseLen, index, subIndex,
                                      (uint32_t)XETHERCAT_SDO_ABORT_TYPEMISMATCH, counter);
    if (first > 0u) memcpy(entry->m_data, data, (size_t)first);
    if (total > first) {
        coe->m_segActive = 1u;
        coe->m_segIsUpload = 0u;
        coe->m_segIndex = index;
        coe->m_segSubIndex = subIndex;
        coe->m_segTotal = total;
        coe->m_segDone = first;
        coe->m_segCapacity = expected;
        coe->m_segWrite = (uint8_t*)entry->m_data;
    } else {
        xethercatSlaveCoeMaskTail(entry);
        ++coe->m_sdoWrites;
    }
    if (capacity < 16u) return false;
    memset(response, 0, 16u);
    xethercatSlaveCoeResponseHeader(response, XETHERCAT_SLAVE_COE_DEFAULT_LENGTH, counter);
    response[8] = (uint8_t)XEtherCATSdoCommand_DownloadResponse;
    XEtherCAT_writeU16(response + 9u, index);
    response[11] = subIndex;
    *responseLen = 16u;
    return true;
}
/**
 * @brief 处理下载段请求（照 SOES SDO_downloadsegment，并校验翻转位与累计长度）。
 * @details 段请求数据长度 = 邮箱数据长度 − 3；正好 7 时按命令字 bit1~3 扣
 *          空字节。响应命令 = 0x20 | 翻转位。
 */
static bool xethercatSlaveCoeDownloadSegment(XEtherCATSlave* slave, const uint8_t* request,
                                             uint8_t command, uint32_t mbxLen,
                                             uint8_t* response, uint32_t capacity,
                                             uint32_t* responseLen, uint8_t counter)
{
    XEtherCATSlaveCoe* coe;
    uint32_t size;
    uint16_t index;
    uint8_t subIndex;
    uint8_t toggle;
    bool last;

    if (!slave) return false;
    coe = &slave->m_coe;
    /* 成功应答/中止帧都是 16 字节：SM1 放不下就先不动对象（fail-closed）。 */
    if (capacity < 16u) return false;
    if (coe->m_segActive == 0u || coe->m_segIsUpload != 0u)
        return xethercatSlaveCoeAbort(coe, response, capacity, responseLen, 0u, 0u,
                                      (uint32_t)XETHERCAT_SDO_ABORT_COMMAND, counter);
    index = coe->m_segIndex;
    subIndex = coe->m_segSubIndex;
    toggle = (uint8_t)(command & XETHERCAT_SDO_TOGGLE_BIT);
    if (toggle == coe->m_segToggle) {
        xethercatSlaveCoeClearSegment(coe);
        return xethercatSlaveCoeAbort(coe, response, capacity, responseLen, (uint16_t)index,
                                      subIndex, (uint32_t)XETHERCAT_SDO_ABORT_TOGGLE, counter);
    }
    if (mbxLen < XETHERCAT_SLAVE_COE_SEGMENT_HEADER) {
        xethercatSlaveCoeClearSegment(coe);
        return xethercatSlaveCoeAbort(coe, response, capacity, responseLen, (uint16_t)index,
                                      subIndex, (uint32_t)XETHERCAT_SDO_ABORT_COMMAND, counter);
    }
    size = mbxLen - XETHERCAT_SLAVE_COE_SEGMENT_HEADER;
    if (size == 7u) size = 7u - (((uint32_t)command >> 1) & 0x07u);
    last = (command & (uint8_t)XETHERCAT_SDO_LAST_SEGMENT) != 0u;
    if (size == 0u && !last) {
        xethercatSlaveCoeClearSegment(coe);
        return xethercatSlaveCoeAbort(coe, response, capacity, responseLen, (uint16_t)index,
                                      subIndex, (uint32_t)XETHERCAT_SDO_ABORT_COMMAND, counter);
    }
    if (coe->m_segDone + size > coe->m_segCapacity ||
        (last && coe->m_segDone + size != coe->m_segTotal)) {
        xethercatSlaveCoeClearSegment(coe);
        return xethercatSlaveCoeAbort(coe, response, capacity, responseLen, (uint16_t)index,
                                      subIndex, (uint32_t)XETHERCAT_SDO_ABORT_TYPEMISMATCH,
                                      counter);
    }
    if (size > 0u)
        memcpy(coe->m_segWrite + coe->m_segDone,
               request + XETHERCAT_SLAVE_COE_MBX_HEADER + XETHERCAT_SLAVE_COE_SEGMENT_HEADER,
               (size_t)size);
    coe->m_segDone += size;
    coe->m_segToggle = toggle;
    ++coe->m_segments;
    if (last) {
        xethercatSlaveCoeMaskObject(slave, (uint16_t)index, subIndex);
        ++coe->m_sdoWrites;
        xethercatSlaveCoeClearSegment(coe);
    }
    if (capacity < 16u) return false;
    memset(response, 0, 16u);
    xethercatSlaveCoeResponseHeader(response, XETHERCAT_SLAVE_COE_DEFAULT_LENGTH, counter);
    response[8] = (uint8_t)((uint8_t)XEtherCATSdoCommand_DownloadSegmentResponse | toggle);
    *responseLen = 16u;
    return true;
}

/* ==================== 邮箱分派 ==================== */

bool XEtherCATSlaveCoe_handleMailbox(XEtherCATSlave* slave, const uint8_t* request,
                                     uint32_t requestLen, uint8_t* response,
                                     uint32_t responseCapacity, uint32_t* responseLen)
{
    XEtherCATSlaveCoe* coe;
    uint16_t mbxLen;
    uint8_t type;
    uint8_t counter;
    uint8_t service;
    uint8_t command = 0u;
    uint16_t index = 0u;
    uint8_t subIndex = 0u;

    if (!slave || !request || !response || !responseLen || requestLen < 9u) return false;
    *responseLen = 0u;
    coe = &slave->m_coe;
    mbxLen = XEtherCAT_readU16(request + 0u);
    if (mbxLen < 2u || mbxLen > requestLen - XETHERCAT_SLAVE_COE_MBX_HEADER) return false;
    type = request[5];
    counter = (uint8_t)(type >> XETHERCAT_MBX_TYPE_COUNTER_SHIFT);
    if ((type & 0x0Fu) != XETHERCAT_MBXT_COE) return false; /* 只认识 CoE */
    if (mbxLen >= XETHERCAT_SLAVE_COE_DEFAULT_LENGTH) {
        command = request[8];
        index = XEtherCAT_readU16(request + 9u);
        subIndex = request[11];
    }
    service = (uint8_t)((XEtherCAT_readU16(request + 6u) >> 12) & 0x0Fu);
    if (service != (uint8_t)XEtherCATCoeService_SdoRequest) {
        /* 未知 CoE 服务（本阶段只实现 SDO 请求）：中止 0x05040001。 */
        return xethercatSlaveCoeAbort(coe, response, responseCapacity, responseLen, index,
                                      subIndex, (uint32_t)XETHERCAT_SDO_ABORT_COMMAND, counter);
    }
    if (mbxLen < XETHERCAT_SLAVE_COE_DEFAULT_LENGTH) {
        return xethercatSlaveCoeAbort(coe, response, responseCapacity, responseLen, index,
                                      subIndex, (uint32_t)XETHERCAT_SDO_ABORT_COMMAND, counter);
    }
    /* 主站中止帧：清在途传输并记数，不回帧。 */
    if (command == (uint8_t)XEtherCATSdoCommand_Abort) {
        ++coe->m_abortReceived;
        coe->m_lastAbortCode = XEtherCAT_readU32(request + XETHERCAT_SLAVE_COE_DATA_OFFSET);
        xethercatSlaveCoeClearSegment(coe);
        return false;
    }

    if ((command & XETHERCAT_SDO_COMMAND_MASK) == (uint8_t)XEtherCATSdoCommand_UploadRequest) {
        if (mbxLen != XETHERCAT_SLAVE_COE_DEFAULT_LENGTH)
            return xethercatSlaveCoeAbort(coe, response, responseCapacity, responseLen, index,
                                          subIndex, (uint32_t)XETHERCAT_SDO_ABORT_COMMAND,
                                          counter);
        return xethercatSlaveCoeUpload(slave, request, requestLen, response, responseCapacity,
                                       responseLen, index, subIndex, counter);
    }
    if ((command & XETHERCAT_SDO_COMMAND_MASK) == (uint8_t)XEtherCATSdoCommand_UploadSegment) {
        if (mbxLen != XETHERCAT_SLAVE_COE_DEFAULT_LENGTH)
            return xethercatSlaveCoeAbort(coe, response, responseCapacity, responseLen, index,
                                          subIndex, (uint32_t)XETHERCAT_SDO_ABORT_COMMAND,
                                          counter);
        return xethercatSlaveCoeUploadSegment(slave, command, response, responseCapacity,
                                              responseLen, counter);
    }
    /* 普通下载发起 / expedited 下载：命令字高 3 位都是 0x20
     *（0x21 普通、0x23/0x27/0x2B/0x2F expedited）。 */
    if ((command & XETHERCAT_SDO_COMMAND_MASK) == (uint8_t)XEtherCATSdoCommand_DownloadSegmentResponse) {
        return xethercatSlaveCoeDownloadInitiate(slave, request, command, mbxLen, response,
                                                 responseCapacity, responseLen, index,
                                                 subIndex, counter);
    }
    /* 下载段请求：命令字高 3 位 0x00（bit0 = 最后段、bit4 = 翻转位）。 */
    if ((command & XETHERCAT_SDO_COMMAND_MASK) == (uint8_t)XEtherCATSdoCommand_DownloadSegment) {
        return xethercatSlaveCoeDownloadSegment(slave, request, command, mbxLen, response,
                                                responseCapacity, responseLen, counter);
    }
    return xethercatSlaveCoeAbort(coe, response, responseCapacity, responseLen, index, subIndex,
                                  (uint32_t)XETHERCAT_SDO_ABORT_COMMAND, counter);
}

void XEtherCATSlaveCoe_init(XEtherCATSlaveCoe* coe)
{
    if (!coe) return;
    memset(coe, 0, sizeof(*coe));
    xethercatSlaveCoeClearSegment(coe);
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON */
