/**
 * @file       XEtherCATSii.c
 * @brief      SII（EEPROM）纯解析工具实现（无状态、无 IO，只做边界检查后的解码）。
 */
#include "XEtherCATSii.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_MASTER_ON

#include <string.h>

/** @brief 取类别数据区的第 byteIndex 个字节（调用方保证下标在界内）。 */
static uint8_t xethercatSiiByte(const uint16_t* words, uint32_t dataStart, uint32_t byteIndex)
{
    uint32_t wordIndex = dataStart + (byteIndex >> 1u);
    uint16_t w = words[wordIndex];
    return (uint8_t)(((byteIndex & 1u) != 0u) ? ((w >> 8) & 0xFFu) : (w & 0xFFu));
}

bool XEtherCATSii_parseIdentity(const uint16_t* words, uint32_t wordCount,
                                XEtherCATSiiIdentity* out)
{
    if (!words || !out || wordCount <= 0x0Fu) return false;
    /* 字 0x08~0x0F：每个字段两个 16 位字，低字在前。 */
    out->m_vendorId = (uint32_t)words[0x08u] | ((uint32_t)words[0x09u] << 16);
    out->m_productCode = (uint32_t)words[0x0Au] | ((uint32_t)words[0x0Bu] << 16);
    out->m_revisionNo = (uint32_t)words[0x0Cu] | ((uint32_t)words[0x0Du] << 16);
    out->m_serialNo = (uint32_t)words[0x0Eu] | ((uint32_t)words[0x0Fu] << 16);
    return true;
}

bool XEtherCATSii_parseMailbox(const uint16_t* words, uint32_t wordCount,
                               XEtherCATSiiMailbox* out)
{
    if (!words || !out || wordCount <= 0x1Cu) return false;
    out->m_outOffset = words[0x18u];
    out->m_outSize = words[0x19u];
    out->m_inOffset = words[0x1Au];
    out->m_inSize = words[0x1Bu];
    out->m_protocol = words[0x1Cu];
    return true;
}

bool XEtherCATSii_findCategory(const uint16_t* words, uint32_t wordCount,
                               uint16_t categoryType, uint32_t* dataWordOffset,
                               uint32_t* dataWordCount)
{
    uint32_t pos;

    if (!words || wordCount <= XETHERCAT_SII_CATEGORY_START) return false;
    pos = XETHERCAT_SII_CATEGORY_START;
    while (pos + 2u <= wordCount) {
        uint16_t type = words[pos];
        uint16_t len = words[pos + 1u];
        if (type == XETHERCAT_SII_CAT_END) return false;
        /* 长度字段把数据带到数组外：按畸形数据 fail-closed（也保证循环推进）。 */
        if ((uint32_t)len > wordCount - (pos + 2u)) return false;
        if (type == categoryType) {
            if (dataWordOffset) *dataWordOffset = pos + 2u;
            if (dataWordCount) *dataWordCount = (uint32_t)len;
            return true;
        }
        /* 零长类别也合法：跳过 4 字节头继续（SOEM ecx_siifind 同款）。 */
        pos += 2u + (uint32_t)len;
    }
    return false;
}

bool XEtherCATSii_string(const uint16_t* words, uint32_t wordCount, uint16_t stringIndex,
                         char* buf, uint32_t cap)
{
    uint32_t dataStart = 0u;
    uint32_t dataWords = 0u;
    uint32_t totalBytes;
    uint32_t stringCount;
    uint32_t pos;
    uint32_t len;
    uint32_t i;
    uint32_t j;

    if (!words || !buf || cap == 0u || stringIndex == 0u) return false;
    buf[0] = '\0';
    if (!XEtherCATSii_findCategory(words, wordCount, XETHERCAT_SII_CAT_STRING,
                                   &dataStart, &dataWords))
        return false;
    if (dataWords == 0u) return false;
    totalBytes = dataWords * 2u;
    /* 数据首字节是字符串条数。 */
    stringCount = xethercatSiiByte(words, dataStart, 0u);
    if ((uint32_t)stringIndex > stringCount) return false;

    pos = 1u;
    for (i = 1u; i <= (uint32_t)stringIndex; ++i) {
        if (pos >= totalBytes) return false;
        len = xethercatSiiByte(words, dataStart, pos);
        ++pos;
        if (len > totalBytes - pos) return false;
        if (i == (uint32_t)stringIndex) {
            if (len >= cap) return false; /* 放不下内容 + NUL 终止符 */
            for (j = 0u; j < len; ++j)
                buf[j] = (char)xethercatSiiByte(words, dataStart, pos + j);
            buf[len] = '\0';
            return true;
        }
        pos += len;
    }
    return false;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_MASTER_ON */
