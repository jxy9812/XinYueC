/**
 * @file       XIoCodec.h
 * @brief      工业 IO 编解码：按数据描述在「块内字节」与「工程值」之间转换。
 * @details    [2026-12-06 XIoData 第 4 代] 全框架**唯一**知道「16 位怎么摆、
 *             浮点怎么放、位域怎么取、标度怎么算」的地方。设备层不再各写
 *             一份解码：浊度仪的字节序、流量计的报警位、变频器的 ÷10 都只是
 *             一条静态数据描述。
 *
 *             [解码结果类型] XIoFormat_Bit → 布尔；无符号整数 → 对应位宽的无符号；
 *             有符号整数 → 对应位宽的有符号；F32 → float；F64 → double；
 *             Bits → uint32。带标度时：FactorOffset → double；NumDen → int32。
 *
 *             [编码] 解码的逆运算。标度回算后四舍五入到整数，再按格式的范围
 *             截断：有符号格式截到 [最小值, 最大值]；无符号格式的负值按 0；
 *             Bit 取「非 0 即 1」。
 *
 *             [字节序] 见 XIoTypes.h 的 XIoByteOrder。
 *
 *             本模块是纯函数：无状态、无分配、无全局变量，可在任何线程调用。
 */
#ifndef XIOCODEC_H
#define XIOCODEC_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"
#include "XIoTypes.h"
#include "XVariant.h"
#include <stdint.h>

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

/* ==================== 静态声明表用的描述宏 ==================== */
/* [位置初始化器口径 2026-12-11] 字段顺序固定为：
 *   m_format : 4 / m_order : 2 / m_scaleKind : 2 / m_bitOffset : 6 /
 *   m_bitLength : 6 / m_reserved : 12 / m_scale(union，首成员是大 d[2])
 * union 一律写 `{ { a, b } }`（首成员 m_v 的数值对视图）：MSVC C 与 gnu99
 * 都支持；命名视图（m_fo/m_nd）只供代码按语义读取，**不进初始化器**。 */

/** @brief 无标度、网络序（ABCD）的整数/浮点格式。 */
#define XIO_DESC(format) \
    { (format), XIoByteOrder_ABCD, XIoScale_None, 0u, 0u, 0u, { { 0.0, 0.0 } } }

/** @brief 指定字节序、无标度的格式（32 位浮点等）。 */
#define XIO_DESC_ORDER(format, order) \
    { (format), (order), XIoScale_None, 0u, 0u, 0u, { { 0.0, 0.0 } } }

/** @brief 小数标度：工程值 = 原生值 × factor + offset（结果为 double）。 */
#define XIO_DESC_FACTOR(format, factor, offset) \
    { (format), XIoByteOrder_ABCD, XIoScale_FactorOffset, 0u, 0u, 0u, \
      { { (double)(factor), (double)(offset) } } }

/** @brief 指定字节序的小数标度：工程值 = 原生值 × factor + offset（double）。 */
#define XIO_DESC_FACTOR_ORDER(format, order, factor, offset) \
    { (format), (order), XIoScale_FactorOffset, 0u, 0u, 0u, \
      { { (double)(factor), (double)(offset) } } }

/**
 * @brief 整数标度：工程值 = 原生值 × num ÷ den（结果为 int32）。
 * @note  第 4 参 offset 保留调用面兼容，**必须为 0**：NumDen 与 FactorOffset
 *        在描述里共享同一对 double 存储，NumDen 不再带偏移（需要偏移用
 *        FactorOffset）。全仓现有调用均为 0（2026-12-11 收口）。
 */
#define XIO_DESC_NUMDEN(format, num, den, offset) \
    { (format), XIoByteOrder_ABCD, XIoScale_NumDen, 0u, 0u, 0u, \
      { { (double)(num), (double)(den) } } }

/** @brief 一个位（宿主字节内 bitOffset），解码为布尔。 */
#define XIO_BIT(bitOffset) \
    { XIoFormat_Bit, XIoByteOrder_ABCD, XIoScale_None, (bitOffset), 0u, 0u, \
      { { 0.0, 0.0 } } }

/** @brief 一段连续位（宿主整数内 bitOffset 起 bitLength 位），解码为无符号整数。 */
#define XIO_BITS(bitOffset, bitLength) \
    { XIoFormat_Bits, XIoByteOrder_ABCD, XIoScale_None, (bitOffset), (bitLength), 0u, \
      { { 0.0, 0.0 } } }

/* ==================== 查询 ==================== */

/**
 * @brief 该描述在块内占用的字节数。
 * @param desc 数据描述；NULL 返回 0。
 * @return 字节数；描述非法返回 0。
 * @note  Bit 为 1（读包含该位的宿主字节）；Bits 为覆盖位域的最小整字节宿主
 *        （1 / 2 / 4）；其余为格式宽度（1 / 2 / 4 / 8）。
 */
uint32_t XIoCodec_byteCount(const XIoDataDesc* desc);

/**
 * @brief 校验数据描述是否自洽。
 * @param desc 数据描述。
 * @return 合法 true。
 * @details 非法情形：格式为 None；Bits 的位长不在 1~32 或位域越过宿主 32 位；
 *          非 Bits 格式带了位长；Bit 的位偏移 > 7；8 字节格式用了 ABCD/DCBA
 *          之外的字节序；标度的系数/分子/分母为 0；Bit 带标度；保留位非 0。
 */
bool XIoCodec_descValid(const XIoDataDesc* desc);

/* ==================== 解码 ==================== */

/**
 * @brief 从块数据中解出一个工程值。
 * @param desc 数据描述；不能为 NULL。
 * @param data 块数据起始地址。
 * @param avail 自 data 起可读的字节数。
 * @param out 输出变体（须已初始化；类型不足时由本函数改写）。
 * @return 成功 true；描述非法、字节不够或指针为 NULL 返回 false 且不动 out。
 */
bool XIoCodec_decode(const XIoDataDesc* desc, const uint8_t* data, uint32_t avail,
                     XVariant* out);

/* ==================== 编码 ==================== */

/**
 * @brief 把工程值编成块内字节。
 * @param desc 数据描述；不能为 NULL。
 * @param value 工程值；不能为 NULL。
 * @param out 输出缓冲。
 * @param cap 缓冲容量（字节）；小于 XIoCodec_byteCount 时失败。
 * @param outLen 输出写入的字节数；可为 NULL。
 * @return 成功 true。
 * @note  写入的字节数恒等于 XIoCodec_byteCount(desc)。Bits 格式写出的是
 *        整个宿主整数，位域之外的位为 0——需要保留其它位时由调用方读改写。
 */
bool XIoCodec_encode(const XIoDataDesc* desc, const XVariant* value, uint8_t* out,
                     uint32_t cap, uint32_t* outLen);

/* ==================== 诊断名 ==================== */

/** @brief 状态码名称（静态串）；未知返回 "Unknown"。 */
const char* XIoStatus_name(int status);
/** @brief 质量名称（静态串）；未知返回 "Unknown"。 */
const char* XIoQuality_name(int quality);
/** @brief 格式名称（静态串）；未知返回 "Unknown"。 */
const char* XIoFormat_name(int format);

#ifdef __cplusplus
}
#endif

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */

#endif /* XIOCODEC_H */
