/**
 * @file       XEtherCATSlaveSii.c
 * @brief      EtherCAT 从站 SII（EEPROM）镜像生成器实现。
 * @details    布局与 XEtherCATVirtualSlave 的缺省镜像逐字一致（主站回归
 *             3b-b2 段锁的「类别 10 数据首字 0x42 / 12 字、类别 30 首字
 *             0x50 / 32 字」就是这份布局）：类别 10 数据 = [条数 u8]
 *             [长度 u8][型号字符...]，字数按字边界向上取整（补 0 字节）。
 */
#include "XEtherCATSlaveSii.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON

#include <string.h>

/* ==================== 小工具 ==================== */

/** @brief 写一个字（越出缓冲静默丢弃；调用方已按容量 fail-closed 判定）。 */
static void xethercatSlaveSiiSetWord(uint16_t* words, uint32_t wordCount, uint32_t index,
                                     uint16_t value)
{
    if (!words || index >= wordCount) return;
    words[index] = value;
}

/** @brief 写一个 u32（两个小端字，低字在前）。 */
static void xethercatSlaveSiiSetU32(uint16_t* words, uint32_t wordCount, uint32_t index,
                                    uint32_t value)
{
    xethercatSlaveSiiSetWord(words, wordCount, index, (uint16_t)(value & 0xFFFFu));
    xethercatSlaveSiiSetWord(words, wordCount, index + 1u,
                             (uint16_t)((value >> 16) & 0xFFFFu));
}

/** @brief 写类别数据区的一个字节（startWord 是数据首字，偶字节在字低半）。 */
static void xethercatSlaveSiiSetByte(uint16_t* words, uint32_t wordCount, uint32_t startWord,
                                     uint32_t byteIndex, uint8_t value)
{
    uint32_t wordIndex = startWord + (byteIndex >> 1u);
    uint16_t w;

    if (!words || wordIndex >= wordCount) return;
    w = words[wordIndex];
    if ((byteIndex & 1u) != 0u)
        w = (uint16_t)((w & 0x00FFu) | ((uint16_t)value << 8u));
    else
        w = (uint16_t)((w & 0xFF00u) | (uint16_t)value);
    words[wordIndex] = w;
}

/** @brief 型号字符串长度（不含 NUL；无 NUL 视为非法）。 */
static uint32_t xethercatSlaveSiiModelLen(const char* model)
{
    uint32_t len = 0u;

    if (!model) return 0u;
    while (model[len] != '\0') {
        ++len;
        if (len >= 256u) return 0u; /* 异常长串按非法处理（防跑飞） */
    }
    return len;
}

/* ==================== 公开接口 ==================== */

bool XEtherCATSlaveSii_writeIdentity(const uint32_t identity[4],
                                     uint16_t* words, uint32_t wordCount)
{
    uint32_t i;

    if (!identity || !words) return false;
    if (0x08u + 8u > wordCount) return false;
    for (i = 0u; i < 4u; ++i)
        xethercatSlaveSiiSetU32(words, wordCount, 0x08u + i * 2u, identity[i]);
    return true;
}

bool XEtherCATSlaveSii_buildImage(const XEtherCATSlaveSiiConfig* config,
                                  uint16_t* words, uint32_t wordCount)
{
    uint32_t modelLen;
    uint32_t cat10Words;
    uint32_t cat10Start = XETHERCAT_SII_CATEGORY_START; /* 0x40 */
    uint32_t cat10Data;
    uint32_t cat30Start;
    uint32_t cat30Words = 32u;
    uint32_t end;
    uint32_t i;

    if (!config || !words || config->m_model == NULL) return false;
    if (wordCount < 0x001Du) return false; /* 至少要放得下邮箱固定区 0x1C */

    modelLen = xethercatSlaveSiiModelLen(config->m_model);
    if (modelLen == 0u) return false;
    /* 类别 10 数据 = 条数(1) + 长度(1) + 字符串：按字边界向上取整。 */
    cat10Words = (2u + modelLen + 1u) / 2u;
    cat10Data = cat10Start + 2u;
    cat30Start = cat10Data + cat10Words;
    end = cat30Start + 2u + cat30Words;
    if (end + 1u >= wordCount) return false; /* 结束标记要落进缓冲 */

    memset(words, 0, (size_t)wordCount * sizeof(uint16_t));

    /* ---- 固定区：身份 0x08~0x0F ---- */
    if (!XEtherCATSlaveSii_writeIdentity(config->m_identity, words, wordCount)) return false;

    /* ---- 固定区：邮箱 0x18~0x1C ---- */
    xethercatSlaveSiiSetWord(words, wordCount, 0x18u, config->m_mbxOutStart);
    xethercatSlaveSiiSetWord(words, wordCount, 0x19u, config->m_mbxOutLen);
    xethercatSlaveSiiSetWord(words, wordCount, 0x1Au, config->m_mbxInStart);
    xethercatSlaveSiiSetWord(words, wordCount, 0x1Bu, config->m_mbxInLen);
    xethercatSlaveSiiSetWord(words, wordCount, 0x1Cu, config->m_mbxProtocol);

    /* ---- 类别 10：字符串（1 条 = 型号） ---- */
    xethercatSlaveSiiSetWord(words, wordCount, cat10Start,
                             (uint16_t)XETHERCAT_SII_CAT_STRING);
    xethercatSlaveSiiSetWord(words, wordCount, cat10Start + 1u, (uint16_t)cat10Words);
    xethercatSlaveSiiSetByte(words, wordCount, cat10Data, 0u, 1u); /* 条数 */
    xethercatSlaveSiiSetByte(words, wordCount, cat10Data, 1u, (uint8_t)modelLen);
    for (i = 0u; i < modelLen; ++i)
        xethercatSlaveSiiSetByte(words, wordCount, cat10Data, 2u + i,
                                 (uint8_t)config->m_model[i]);

    /* ---- 类别 30：General 32 字占位（少量可观测声明字段见文件头） ---- */
    xethercatSlaveSiiSetWord(words, wordCount, cat30Start,
                             (uint16_t)XETHERCAT_SII_CAT_GENERAL);
    xethercatSlaveSiiSetWord(words, wordCount, cat30Start + 1u, (uint16_t)cat30Words);
    /* 数据首字 = cat30Start + 2；字节 16..22 放 PDO 声明。 */
    xethercatSlaveSiiSetByte(words, wordCount, cat30Start + 2u, 16u,
                             (uint8_t)(config->m_rxPdoIndex & 0xFFu));
    xethercatSlaveSiiSetByte(words, wordCount, cat30Start + 2u, 17u,
                             (uint8_t)((config->m_rxPdoIndex >> 8) & 0xFFu));
    xethercatSlaveSiiSetByte(words, wordCount, cat30Start + 2u, 18u,
                             config->m_rxPdoEntryCount);
    xethercatSlaveSiiSetByte(words, wordCount, cat30Start + 2u, 20u,
                             (uint8_t)(config->m_txPdoIndex & 0xFFu));
    xethercatSlaveSiiSetByte(words, wordCount, cat30Start + 2u, 21u,
                             (uint8_t)((config->m_txPdoIndex >> 8) & 0xFFu));
    xethercatSlaveSiiSetByte(words, wordCount, cat30Start + 2u, 22u,
                             config->m_txPdoEntryCount);

    /* ---- 结束标记（两个 0xFFFF 字） ---- */
    xethercatSlaveSiiSetWord(words, wordCount, end, XETHERCAT_SII_CAT_END);
    xethercatSlaveSiiSetWord(words, wordCount, end + 1u, XETHERCAT_SII_CAT_END);
    return true;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON */
