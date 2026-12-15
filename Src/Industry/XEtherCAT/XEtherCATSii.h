/**
 * @file       XEtherCATSii.h
 * @brief      SII（从站信息接口 / EEPROM）纯解析工具：身份、邮箱、类别、字符串。
 * @details    输入是主站从 EEPROM 读回的 16 位字数组（XEtherCATSiiResult.m_words），
 *            每个字按小端语义存放（word 内部低字节在前）。本文件不持有状态、
 *            不碰网络口，只做有边界检查的查表/解码：
 *
 *              字 0x08~0x09 厂商 ID（u32）、0x0A~0x0B 产品码、0x0C~0x0D 版本号、
 *              0x0E~0x0F 序列号；字 0x18~0x1B 邮箱偏移/长度（SM0/SM1）、
 *              0x1C 邮箱协议位（bit2 = CoE）。
 *
 *              字 0x40 起是类别区：每个类别 = [类型 u16][数据字数 u16][数据…]，
 *              类型 0xFFFF 表示结束。字符串类别（类型 10）的数据首字节是
 *              字符串条数，之后每条 = [长度 u8][内容字节]，编号从 1 开始。
 */
#ifndef XETHERCAT_SII_H
#define XETHERCAT_SII_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XEtherCATTypes.h"

#include <stdint.h>
#include <stdbool.h>

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_MASTER_ON

/**
 * @brief SII 固定区的身份四元组（对应 CoE 0x1018:1~4）。
 */
typedef struct XEtherCATSiiIdentity {
    uint32_t m_vendorId;      /**< 厂商 ID（字 0x08~0x09）。 */
    uint32_t m_productCode;   /**< 产品码（字 0x0A~0x0B）。 */
    uint32_t m_revisionNo;    /**< 版本号（字 0x0C~0x0D）。 */
    uint32_t m_serialNo;      /**< 序列号（字 0x0E~0x0F）。 */
} XEtherCATSiiIdentity;

/**
 * @brief SII 固定区的邮箱描述（SM0 接收 / SM1 发送）。
 */
typedef struct XEtherCATSiiMailbox {
    uint16_t m_outOffset;     /**< 邮箱接收（主站写）物理偏移（字 0x18）。 */
    uint16_t m_outSize;       /**< 邮箱接收长度（字 0x19）。 */
    uint16_t m_inOffset;      /**< 邮箱发送（从站写）物理偏移（字 0x1A）。 */
    uint16_t m_inSize;        /**< 邮箱发送长度（字 0x1B）。 */
    uint16_t m_protocol;      /**< 支持的邮箱协议位（字 0x1C；bit2=CoE）。 */
} XEtherCATSiiMailbox;

/**
 * @brief 解析身份四元组。
 * @param words SII 字数组（借用）。
 * @param wordCount 有效字数（须覆盖到字 0x0F）。
 * @param out 输出；不能为 NULL。
 * @return 数组足够且参数合法 true。
 */
bool XEtherCATSii_parseIdentity(const uint16_t* words, uint32_t wordCount,
                                XEtherCATSiiIdentity* out);

/**
 * @brief 解析邮箱描述。
 * @param words SII 字数组（借用）。
 * @param wordCount 有效字数（须覆盖到字 0x1C）。
 * @param out 输出；不能为 NULL。
 * @return 数组足够且参数合法 true。
 */
bool XEtherCATSii_parseMailbox(const uint16_t* words, uint32_t wordCount,
                               XEtherCATSiiMailbox* out);

/**
 * @brief 在类别区查找指定类型。
 * @param words SII 字数组（借用）。
 * @param wordCount 有效字数。
 * @param categoryType 类别类型（如 10=字符串、30=General、41=SM）。
 * @param dataWordOffset 输出类别数据首字下标；可为 NULL。
 * @param dataWordCount 输出类别数据字数（不含 4 字节头）；可为 NULL。
 * @return 找到且边界合法 true；越界/结束/参数非法 false。
 */
bool XEtherCATSii_findCategory(const uint16_t* words, uint32_t wordCount,
                               uint16_t categoryType, uint32_t* dataWordOffset,
                               uint32_t* dataWordCount);

/**
 * @brief 取字符串类别里的第 stringIndex 条字符串（编号从 1 开始）。
 * @param words SII 字数组（借用）。
 * @param wordCount 有效字数。
 * @param stringIndex 字符串编号（1 基）。
 * @param buf 输出缓冲（NUL 结尾）；不能为 NULL。
 * @param cap 缓冲容量（须能放下字符串 + NUL）。
 * @return 找到并放下 true；类别缺失/编号越界/内容越界/容量不足 false。
 */
bool XEtherCATSii_string(const uint16_t* words, uint32_t wordCount, uint16_t stringIndex,
                         char* buf, uint32_t cap);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_MASTER_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_SII_H */
