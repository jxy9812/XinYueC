/**
 * @file       XEtherCATSlaveOd.c
 * @brief      EtherCAT 从站对象字典实现（查找/读写/ZS-DIO 缺省演示字典）。
 * @details    读写按 CoE 线上口径处理 ≤64 位值对象：
 *              - 读：从 m_data 小端逐字节组装成 uint64；m_data 为空时取常量
 *                m_value；
 *              - 写：长度必须等于 (位长 + 7) / 8，逐字节落到 m_data（常量表
 *                从不被改写）。
 *             中止码与 SOES esc_coe.c 同口径；CA 条目不在这里实现（bit0 仅
 *             保留标记，S11 的 SDO 服务器遇到 CA 命令回 0x06010000）。
 */
#include "XEtherCATSlaveOd.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON

#include <string.h>

/* ==================== 查找 ==================== */

/** @brief 字典里是否存在该索引的任一条目（区分 0x06020000 / 0x06090011）。 */
static bool xethercatSlaveOdIndexExists(const XEtherCATSlaveOd* od, uint16_t index)
{
    uint32_t i;
    if (!od || !od->m_entries) return false;
    for (i = 0u; i < (uint32_t)od->m_count; ++i) {
        if (od->m_entries[i].m_index == index) return true;
    }
    return false;
}

bool XEtherCATSlaveOd_find(const XEtherCATSlaveOd* od, uint16_t index, uint8_t subIndex,
                           const XEtherCATSlaveOdEntry** out)
{
    uint32_t i;
    if (!od || !od->m_entries || !out || od->m_count == 0u) return false;
    /* 先按精确 (index, subIndex) 查。 */
    for (i = 0u; i < (uint32_t)od->m_count; ++i) {
        const XEtherCATSlaveOdEntry* e = &od->m_entries[i];
        if (e->m_index == index && e->m_subIndex == subIndex) {
            *out = e;
            return true;
        }
    }
    /* 没有再按索引级（index, 0xFF）回退。 */
    for (i = 0u; i < (uint32_t)od->m_count; ++i) {
        const XEtherCATSlaveOdEntry* e = &od->m_entries[i];
        if (e->m_index == index && e->m_subIndex == (uint8_t)XETHERCAT_SLAVE_OD_INDEX_WILDCARD) {
            *out = e;
            return true;
        }
    }
    return false;
}

/* ==================== 读 ==================== */

bool XEtherCATSlaveOd_read(const XEtherCATSlaveOd* od, uint16_t index, uint8_t subIndex,
                           uint64_t* value, uint32_t* bits, uint32_t* abortCode)
{
    const XEtherCATSlaveOdEntry* entry = NULL;
    uint64_t v = 0u;
    uint16_t bitLen;
    uint32_t byteCount;
    uint32_t k;

    if (!od || !value || !abortCode) return false;
    *abortCode = 0u;
    if (!XEtherCATSlaveOd_find(od, index, subIndex, &entry)) {
        *abortCode = xethercatSlaveOdIndexExists(od, index)
                         ? (uint32_t)XETHERCAT_SDO_ABORT_NOSUBINDEX
                         : (uint32_t)XETHERCAT_SDO_ABORT_NOOBJECT;
        return false;
    }
    if (entry->m_access == (uint8_t)XEtherCATSlaveOdAccess_WriteOnly) {
        *abortCode = (uint32_t)XETHERCAT_SDO_ABORT_WRITEONLY;
        return false;
    }
    bitLen = entry->m_bitLen;
    if (bitLen > 64u) {
        *abortCode = (uint32_t)XETHERCAT_SDO_ABORT_UNSUPPORTED;
        return false;
    }
    byteCount = ((uint32_t)bitLen + 7u) >> 3;
    if (entry->m_data != NULL) {
        const uint8_t* src = (const uint8_t*)entry->m_data;
        for (k = 0u; k < byteCount && k < 8u; ++k)
            v |= ((uint64_t)src[k]) << (8u * k);
    } else {
        v = (uint64_t)entry->m_value;
    }
    /* 非整字节位长把最高字节的多余位清掉（例如 1 位/12 位变量）。 */
    if (bitLen != 0u && bitLen < 64u && (bitLen & 7u) != 0u)
        v &= (((uint64_t)1u << bitLen) - 1u);
    *value = v;
    if (bits) *bits = (uint32_t)bitLen;
    return true;
}

/* ==================== 写 ==================== */

bool XEtherCATSlaveOd_write(XEtherCATSlaveOd* od, uint16_t index, uint8_t subIndex,
                            const uint8_t* data, uint32_t len, uint32_t* abortCode)
{
    const XEtherCATSlaveOdEntry* entry = NULL;
    uint32_t byteCount;

    if (!od || !abortCode) return false;
    *abortCode = 0u;
    if (!data || len == 0u) {
        *abortCode = (uint32_t)XETHERCAT_SDO_ABORT_UNSUPPORTED;
        return false;
    }
    if (!XEtherCATSlaveOd_find(od, index, subIndex, &entry)) {
        *abortCode = xethercatSlaveOdIndexExists(od, index)
                         ? (uint32_t)XETHERCAT_SDO_ABORT_NOSUBINDEX
                         : (uint32_t)XETHERCAT_SDO_ABORT_NOOBJECT;
        return false;
    }
    if (entry->m_access == (uint8_t)XEtherCATSlaveOdAccess_ReadOnly) {
        *abortCode = (uint32_t)XETHERCAT_SDO_ABORT_READONLY;
        return false;
    }
    if (entry->m_bitLen > 64u) {
        *abortCode = (uint32_t)XETHERCAT_SDO_ABORT_UNSUPPORTED;
        return false;
    }
    byteCount = ((uint32_t)entry->m_bitLen + 7u) >> 3;
    if (len != byteCount) {
        *abortCode = (uint32_t)XETHERCAT_SDO_ABORT_TYPEMISMATCH;
        return false;
    }
    /* 常量条目（m_value 在只读表里）不接受写：变量必须由 m_data 承载。 */
    if (entry->m_data == NULL) {
        *abortCode = (uint32_t)XETHERCAT_SDO_ABORT_UNSUPPORTED;
        return false;
    }
    memcpy(entry->m_data, data, (size_t)byteCount);
    /* 非整字节位长把最高字节的多余位清掉（与读的掩码同口径）。 */
    if (entry->m_bitLen != 0u && entry->m_bitLen < 64u && (entry->m_bitLen & 7u) != 0u) {
        uint8_t* dst = (uint8_t*)entry->m_data;
        dst[byteCount - 1u] &= (uint8_t)((1u << (entry->m_bitLen & 7u)) - 1u);
    }
    return true;
}

/* ==================== 缺省 ZS-DIO 演示字典 ==================== */

/** @brief 0x1008 设备型号名（含结尾 0，与主站夹具逐字一致）。 */
static const char kXethercatSlaveOdName[] = "ZS-DIO-R-5A-8-ETHERCAT";
/** @brief 0x100A 软件版本（含结尾 0）。 */
static const char kXethercatSlaveOdSwVersion[] = "1.0.0";

/** @brief 追加一个条目；条目表满/参数非法返回 false。 */
static bool xethercatSlaveOdAdd(XEtherCATSlaveOdState* state, uint16_t index,
                                uint8_t subIndex, uint8_t maxSub, uint16_t bitLen,
                                uint8_t access, uint32_t value, void* data)
{
    XEtherCATSlaveOdEntry* entry;
    if (!state) return false;
    if (state->m_od.m_count >= (uint16_t)XETHERCAT_SLAVE_OD_DEFAULT_ENTRY_COUNT)
        return false;
    entry = &state->m_entries[state->m_od.m_count];
    entry->m_index = index;
    entry->m_subIndex = subIndex;
    entry->m_maxSub = maxSub;
    entry->m_bitLen = bitLen;
    entry->m_access = access;
    entry->m_flags = 0u;
    entry->m_value = value;
    entry->m_data = data;
    ++state->m_od.m_count;
    return true;
}

XEtherCATSlaveOd* XEtherCATSlaveOd_defaultDio(XEtherCATSlaveOdState* state,
                                              uint8_t* inputByte, uint8_t* outputBytes)
{
    bool ok = true;
    uint32_t i;

    if (!state || !inputByte || !outputBytes) return NULL;
    memset(state, 0, sizeof(*state));
    /* 缺省身份四元组 = 主站回归夹具的 ZS-DIO 值。 */
    state->m_vendorId = 0x00000B95u;
    state->m_productCode = 0x00000008u;
    state->m_revisionNo = 0x00000001u;
    state->m_serialNo = 0x00000000u;
    /* 0x1C00 SM 通信类型（ESI 的 SM0..SM3 类型）。 */
    state->m_smType[0] = 1u;
    state->m_smType[1] = 2u;
    state->m_smType[2] = 3u;
    state->m_smType[3] = 4u;
    /* PDO 分配与映射（与 ESI 的 0x1C12→0x1A00 / 0x1C13→0x1600 一致）。 */
    state->m_rxPdoAssign = 0x1A00u;
    state->m_txPdoAssign = 0x1600u;
    state->m_rxPdoMap[0] = 0x70000108u;
    state->m_rxPdoMap[1] = 0x70000208u;
    state->m_txPdoMap[0] = 0x60000108u;
    state->m_txPdoMap[1] = 0x00000008u;
    state->m_input = inputByte;
    state->m_output = outputBytes;
    state->m_od.m_entries = state->m_entries;
    state->m_od.m_count = 0u;

    ok = xethercatSlaveOdAdd(state, 0x1000u, 0u, 0u, 32u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadOnly, 0x00000008u, NULL) && ok;
    ok = xethercatSlaveOdAdd(state, 0x1008u, 0u, 0u,
                             (uint16_t)(sizeof(kXethercatSlaveOdName) * 8u),
                             (uint8_t)XEtherCATSlaveOdAccess_ReadOnly, 0u,
                             (void*)kXethercatSlaveOdName) && ok;
    ok = xethercatSlaveOdAdd(state, 0x100Au, 0u, 0u,
                             (uint16_t)(sizeof(kXethercatSlaveOdSwVersion) * 8u),
                             (uint8_t)XEtherCATSlaveOdAccess_ReadOnly, 0u,
                             (void*)kXethercatSlaveOdSwVersion) && ok;
    /* 0x1018 身份对象：子索引 0 = 4，1..4 = 身份四元组。 */
    ok = xethercatSlaveOdAdd(state, 0x1018u, 0u, 4u, 8u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadOnly, 4u, NULL) && ok;
    ok = xethercatSlaveOdAdd(state, 0x1018u, 1u, 4u, 32u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadOnly, 0u,
                             &state->m_vendorId) && ok;
    ok = xethercatSlaveOdAdd(state, 0x1018u, 2u, 4u, 32u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadOnly, 0u,
                             &state->m_productCode) && ok;
    ok = xethercatSlaveOdAdd(state, 0x1018u, 3u, 4u, 32u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadOnly, 0u,
                             &state->m_revisionNo) && ok;
    ok = xethercatSlaveOdAdd(state, 0x1018u, 4u, 4u, 32u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadOnly, 0u,
                             &state->m_serialNo) && ok;
    /* 0x1C00 SM 通信类型：子索引 0 = 4，1..4 = 类型 1/2/3/4（RW）。 */
    ok = xethercatSlaveOdAdd(state, 0x1C00u, 0u, 4u, 8u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadOnly, 4u, NULL) && ok;
    for (i = 0u; i < 4u; ++i) {
        ok = xethercatSlaveOdAdd(state, 0x1C00u, (uint8_t)(i + 1u), 4u, 8u,
                                 (uint8_t)XEtherCATSlaveOdAccess_ReadWrite, 0u,
                                 &state->m_smType[i]) && ok;
    }
    /* 0x1C12 / 0x1C13 PDO 分配表。 */
    ok = xethercatSlaveOdAdd(state, 0x1C12u, 0u, 1u, 8u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadOnly, 1u, NULL) && ok;
    ok = xethercatSlaveOdAdd(state, 0x1C12u, 1u, 1u, 16u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadWrite, 0u,
                             &state->m_rxPdoAssign) && ok;
    ok = xethercatSlaveOdAdd(state, 0x1C13u, 0u, 1u, 8u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadOnly, 1u, NULL) && ok;
    ok = xethercatSlaveOdAdd(state, 0x1C13u, 1u, 1u, 16u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadWrite, 0u,
                             &state->m_txPdoAssign) && ok;
    /* 0x1A00 / 0x1600 PDO 映射表（映射值格式：索引<<16 | 子索引<<8 | 位长）。 */
    ok = xethercatSlaveOdAdd(state, 0x1A00u, 0u, 2u, 8u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadOnly, 2u, NULL) && ok;
    ok = xethercatSlaveOdAdd(state, 0x1A00u, 1u, 2u, 32u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadWrite, 0u,
                             &state->m_rxPdoMap[0]) && ok;
    ok = xethercatSlaveOdAdd(state, 0x1A00u, 2u, 2u, 32u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadWrite, 0u,
                             &state->m_rxPdoMap[1]) && ok;
    ok = xethercatSlaveOdAdd(state, 0x1600u, 0u, 2u, 8u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadOnly, 2u, NULL) && ok;
    ok = xethercatSlaveOdAdd(state, 0x1600u, 1u, 2u, 32u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadWrite, 0u,
                             &state->m_txPdoMap[0]) && ok;
    ok = xethercatSlaveOdAdd(state, 0x1600u, 2u, 2u, 32u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadWrite, 0u,
                             &state->m_txPdoMap[1]) && ok;
    /* 过程数据对象：0x6000:1 输入（RO，由过程数据/应用写）、0x7000:1/:2 输出（RW）。 */
    ok = xethercatSlaveOdAdd(state, 0x6000u, 1u, 1u, 8u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadOnly, 0u,
                             state->m_input) && ok;
    ok = xethercatSlaveOdAdd(state, 0x7000u, 1u, 2u, 8u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadWrite, 0u,
                             state->m_output) && ok;
    ok = xethercatSlaveOdAdd(state, 0x7000u, 2u, 2u, 8u,
                             (uint8_t)XEtherCATSlaveOdAccess_ReadWrite, 0u,
                             state->m_output + 1u) && ok;
    return ok ? &state->m_od : NULL;
}

void XEtherCATSlaveOd_setIdentity(XEtherCATSlaveOdState* state, uint32_t vendorId,
                                  uint32_t productCode, uint32_t revisionNo,
                                  uint32_t serialNo)
{
    if (!state) return;
    state->m_vendorId = vendorId;
    state->m_productCode = productCode;
    state->m_revisionNo = revisionNo;
    state->m_serialNo = serialNo;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON */
