/**
 * @file       XIoCodec.c
 * @brief      工业 IO 编解码实现：全框架唯一知道「字节怎么摆、位怎么取、标度怎么算」的地方。
 * @details    [2026-12-06 XIoData 第 4 代] 纯函数模块：无状态、无全局可变量、
 *             不分配堆内存（只经 XVariant_setValue_* 改写 out），可在任何线程调用。
 *
 *             [字节序] 一律按 XIoTypes.h 的 XIoByteOrder 注释实现：先把块内字节
 *             拼成「宿主整数」（右对齐、按无符号解释），再谈位域与符号；
 *             编码是同一张映射表的逆过程。所有拼装/拆散都走字节读写，
 *             绝不对未对齐地址做指针强转（浮点位型经 memcpy 搬进整型再位转）。
 *
 *             [标度] FactorOffset 在 double 域完成；NumDen 在 int64 域完成
 *             （乘除都向零截断，与旧 XIoAnalogPoint 的定点口径逐位等价），
 *             中间乘加做了饱和保护——描述是静态数据，坏配置只应影响坏点，
 *             不该变成未定义行为。
 *
 *             [失败路径] decode / encode 的任何失败分支都不碰 out、不碰输出
 *             缓冲、不碰 outLen；校验（descValid）全部做在写第一个字节之前。
 */
#include "XIoCodec.h"

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

#include <string.h>

/* ==================== 内部小工具：饱和整数运算 ==================== */

/**
 * @brief int64 的绝对值搬到无符号域（INT64_MIN 取正不会溢出）。
 * @note  -(MIN+1) = MAX 安全，再加 1 得到 2^63 的模长。
 */
static uint64_t ioUAbs64(int64_t v)
{
    if (v >= 0)
        return (uint64_t)v;
    return (uint64_t)(-(v + 1)) + 1u;
}

/**
 * @brief 饱和乘法：a*b 超出 int64 时按符号夹到边界。
 * @note  描述表是静态配置，num/den 可以很大；原生值最大 32 位、num 最大
 *        2^31-1，乘积理论可达 2^63 边界——不加保护的乘法是未定义行为，
 *        这里宁可夹到极值也不让纯函数带 UB。
 */
static int64_t ioMulSat64(int64_t a, int64_t b)
{
    uint64_t ua = ioUAbs64(a);
    uint64_t ub = ioUAbs64(b);
    uint64_t mag;
    bool neg = (a < 0) != (b < 0);

    if (ua != 0 && ub != 0 && ua > UINT64_MAX / ub)
        return neg ? INT64_MIN : INT64_MAX;
    mag = ua * ub;
    if (mag == 0)
        return 0;
    if (neg)
        return (mag >= (uint64_t)INT64_MAX + 1u) ? INT64_MIN : -(int64_t)mag;
    return (mag > (uint64_t)INT64_MAX) ? INT64_MAX : (int64_t)mag;
}

/** @brief 饱和加法：a+b 超出 int64 时夹到边界（NumDen 偏移并入用）。 */
static int64_t ioAddSat64(int64_t a, int64_t b)
{
    if (b > 0 && a > INT64_MAX - b)
        return INT64_MAX;
    if (b < 0 && a < INT64_MIN - b)
        return INT64_MIN;
    return a + b;
}

/**
 * @brief double 截断成 int64（向零取整），越界/NaN 饱和到确定值。
 * @note  C 标准里 double 转整型超出范围是未定义行为；9.0e18 < 2^63，
 *        留了半个量级的余量。NaN 按「描述失配」给 0，不引入 UB。
 */
static int64_t ioDtoi64(double d)
{
    if (d != d)
        return 0;
    if (d >= 9.0e18)
        return INT64_MAX;
    if (d <= -9.0e18)
        return INT64_MIN;
    return (int64_t)d;
}

/**
 * @brief 四舍五入到整数（半值远离零），越界/NaN 饱和。
 * @note  与旧 XIoAnalogPoint 的编码取整一致（正数 (n+den/2)/den、负数
 *        对称远离零）。「四舍五入」按绝对值进位：2.5→3、-2.5→-3。
 */
static int64_t ioRoundToI64(double d)
{
    if (d != d)
        return 0;
    if (d >= 0.0)
        return (d >= 9.0e18) ? INT64_MAX : (int64_t)(d + 0.5);
    return (d <= -9.0e18) ? INT64_MIN : -(int64_t)(-d + 0.5);
}

/* ==================== 内部小工具：字节序拼装 ==================== */

/**
 * @brief 按「块内字节 + 字节序」拼出宿主整数（右对齐、按无符号解释）。
 * @param data 块内连续 width 字节。
 * @param width 宽度（1/2/4/8），与格式的字节数一致。
 * @param order XIoByteOrder。
 * @note  取值规则逐条对齐 XIoTypes.h 的 XIoByteOrder 注释：
 *        2 字节 ABCD/CDAB 高字节在前、BADC/DCBA 低字节在前；
 *        4 字节 ABCD 大端 / CDAB 低字在前字内大端 / BADC 高字在前字内小端 /
 *        DCBA 小端；8 字节只会有 ABCD（大端）与 DCBA（小端）（descValid 已挡）。
 *        全部按字节读写，绝不对块数据做指针强转（块地址不需要对齐）。
 */
static uint64_t ioAssemble(const uint8_t* data, uint32_t width, uint8_t order)
{
    switch (width) {
    case 1:
        return (uint64_t)data[0];
    case 2:
        if (order == (uint8_t)XIoByteOrder_ABCD || order == (uint8_t)XIoByteOrder_CDAB)
            return ((uint64_t)data[0] << 8) | (uint64_t)data[1];
        return ((uint64_t)data[1] << 8) | (uint64_t)data[0];
    case 4: {
        uint32_t v;
        switch (order) {
        case (uint8_t)XIoByteOrder_ABCD:
            v = ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) |
                ((uint32_t)data[2] << 8) | (uint32_t)data[3];
            break;
        case (uint8_t)XIoByteOrder_CDAB:
            v = ((uint32_t)data[2] << 24) | ((uint32_t)data[3] << 16) |
                ((uint32_t)data[0] << 8) | (uint32_t)data[1];
            break;
        case (uint8_t)XIoByteOrder_BADC:
            v = ((uint32_t)data[1] << 24) | ((uint32_t)data[0] << 16) |
                ((uint32_t)data[3] << 8) | (uint32_t)data[2];
            break;
        default: /* DCBA：小端 */
            v = ((uint32_t)data[3] << 24) | ((uint32_t)data[2] << 16) |
                ((uint32_t)data[1] << 8) | (uint32_t)data[0];
            break;
        }
        return (uint64_t)v;
    }
    default: { /* 8 字节 */
        uint64_t v = 0;
        uint32_t i;
        if (order == (uint8_t)XIoByteOrder_ABCD) {
            for (i = 0; i < 8u; ++i)
                v = (v << 8) | (uint64_t)data[i];
        }
        else {
            for (i = 8u; i > 0u; --i)
                v = (v << 8) | (uint64_t)data[i - 1u];
        }
        return v;
    }
    }
}

/**
 * @brief 把宿主整数按字节序写进块内字节（ioAssemble 的逆）。
 * @note  多余高位不关心：写出宽度永远等于 desc 的字节宽度。
 */
static void ioScatter(uint64_t value, uint8_t* out, uint32_t width, uint8_t order)
{
    switch (width) {
    case 1:
        out[0] = (uint8_t)value;
        break;
    case 2:
        if (order == (uint8_t)XIoByteOrder_ABCD || order == (uint8_t)XIoByteOrder_CDAB) {
            out[0] = (uint8_t)(value >> 8);
            out[1] = (uint8_t)value;
        }
        else {
            out[0] = (uint8_t)value;
            out[1] = (uint8_t)(value >> 8);
        }
        break;
    case 4: {
        uint32_t v = (uint32_t)value;
        switch (order) {
        case (uint8_t)XIoByteOrder_ABCD:
            out[0] = (uint8_t)(v >> 24);
            out[1] = (uint8_t)(v >> 16);
            out[2] = (uint8_t)(v >> 8);
            out[3] = (uint8_t)v;
            break;
        case (uint8_t)XIoByteOrder_CDAB:
            out[2] = (uint8_t)(v >> 24);
            out[3] = (uint8_t)(v >> 16);
            out[0] = (uint8_t)(v >> 8);
            out[1] = (uint8_t)v;
            break;
        case (uint8_t)XIoByteOrder_BADC:
            out[1] = (uint8_t)(v >> 24);
            out[0] = (uint8_t)(v >> 16);
            out[3] = (uint8_t)(v >> 8);
            out[2] = (uint8_t)v;
            break;
        default: /* DCBA：小端 */
            out[3] = (uint8_t)(v >> 24);
            out[2] = (uint8_t)(v >> 16);
            out[1] = (uint8_t)(v >> 8);
            out[0] = (uint8_t)v;
            break;
        }
        break;
    }
    default: { /* 8 字节 */
        uint32_t i;
        if (order == (uint8_t)XIoByteOrder_ABCD) {
            for (i = 0; i < 8u; ++i)
                out[i] = (uint8_t)(value >> (56u - 8u * i));
        }
        else {
            for (i = 0; i < 8u; ++i)
                out[i] = (uint8_t)(value >> (8u * i));
        }
        break;
    }
    }
}

/* ==================== 内部小工具：原生值的数值解释 ==================== */

/**
 * @brief 有符号格式的符号扩展（补码），无符号格式零扩展。
 * @note  不用 (int16_t)raw 这类直接强转：超出上限的转换是实现定义行为，
 *        这里手工补码让所有平台口径一致。
 */
static int64_t ioNativeToInt64(uint64_t raw, uint8_t format)
{
    switch (format) {
    case (uint8_t)XIoFormat_S8:
        return (raw & 0x80u) ? (int64_t)raw - 0x100 : (int64_t)raw;
    case (uint8_t)XIoFormat_S16:
        return (raw & 0x8000u) ? (int64_t)raw - 0x10000 : (int64_t)raw;
    case (uint8_t)XIoFormat_S32:
        return (raw & 0x80000000u) ? (int64_t)raw - 0x100000000LL : (int64_t)raw;
    default:
        return (int64_t)raw; /* 无符号整数宽度都 ≤ 32 位，int64 装得下 */
    }
}

/**
 * @brief 原生值的 double 表达（浮点位型经 memcpy 位转，不做对齐强转）。
 * @note  IEEE 754 位型 → 数值只有经 memcpy 搬进同宽整型再按位解释这一条
 *        可靠路（直接指针强转既违背对齐约束又可能被优化器重排）。
 */
static double ioNativeToDouble(uint64_t raw, uint8_t format)
{
    switch (format) {
    case (uint8_t)XIoFormat_F32: {
        uint32_t u32 = (uint32_t)raw;
        float f;
        memcpy(&f, &u32, sizeof(f));
        return (double)f;
    }
    case (uint8_t)XIoFormat_F64: {
        double d;
        memcpy(&d, &raw, sizeof(d));
        return d;
    }
    case (uint8_t)XIoFormat_S8:
    case (uint8_t)XIoFormat_S16:
    case (uint8_t)XIoFormat_S32:
        return (double)ioNativeToInt64(raw, format);
    default:
        return (double)raw; /* 无符号整数与已取好的位域值 */
    }
}

/**
 * @brief NumDen 标度：工程值 = 原生值 × num ÷ den（int64 域、向零取整）。
 * @note  除法用 C 整除（天然向零）。乘加走饱和，坏配置只影响坏点本身。
 *        [NumDen 无偏移 2026-12-11] 描述里标度参数与 FactorOffset 共享
 *        一对 double 存储（紧凑布局）⇒ NumDen 不再带 offset（需要偏移用
 *        FactorOffset；全仓现有 NumDen 调用的 offset 都是 0）。
 */
static int32_t ioScaleNumDen(int64_t native, const XIoDataDesc* desc)
{
    int64_t v = ioMulSat64(native, (int64_t)desc->m_scale.m_nd.m_num);
    int64_t den = (int64_t)desc->m_scale.m_nd.m_den;

    if (den != 0)
        v = v / den; /* C99 整除向零，正是契约要的取整 */
    if (v > (int64_t)INT32_MAX)
        return INT32_MAX;
    if (v < (int64_t)INT32_MIN)
        return INT32_MIN;
    return (int32_t)v;
}

/** @brief FactorOffset 标度：工程值 = 原生值 × factor + offset（double 域）。 */
static double ioScaleFactor(double native, const XIoDataDesc* desc)
{
    if (desc->m_scale.m_fo.m_factor == 0.0)
        return 0.0; /* descValid 保证非 0；防御坏描述时不引入除零 */
    return native * desc->m_scale.m_fo.m_factor + desc->m_scale.m_fo.m_offset;
}

/**
 * @brief 编码方向的标度回算：工程值 → 原生值（浮点域）。
 * @note  是 ioScaleFactor / ioScaleNumDen 的逆：先把工程值减掉偏移，
 *        再除掉乘数。浮点原生格式也走这里（无整数取整，见 encode）。
 */
static double ioUnscale(double engineering, const XIoDataDesc* desc)
{
    switch (desc->m_scaleKind) {
    case (uint8_t)XIoScale_FactorOffset:
        if (desc->m_scale.m_fo.m_factor == 0.0)
            return 0.0;
        return (engineering - desc->m_scale.m_fo.m_offset) /
               desc->m_scale.m_fo.m_factor;
    case (uint8_t)XIoScale_NumDen:
        if (desc->m_scale.m_nd.m_num == 0.0)
            return 0.0;
        return engineering * desc->m_scale.m_nd.m_den / desc->m_scale.m_nd.m_num;
    default:
        return engineering;
    }
}

/**
 * @brief 编码方向按格式范围夹整数：有符号夹 [min, max]，无符号负值按 0。
 * @return 宿主整数位型（负数按 C99 无符号转换的模 2^N 规则得到补码位型，
 *         ioScatter 只取低 width 字节，正好是要写的编码）。
 */
static uint64_t ioClampToFormat(int64_t rounded, uint8_t format)
{
    switch (format) {
    case (uint8_t)XIoFormat_U8:
        if (rounded < 0)
            return 0;
        if (rounded > 0xFF)
            return 0xFF;
        return (uint64_t)rounded;
    case (uint8_t)XIoFormat_S8:
        if (rounded < -128)
            rounded = -128;
        else if (rounded > 127)
            rounded = 127;
        return (uint64_t)rounded;
    case (uint8_t)XIoFormat_U16:
        if (rounded < 0)
            return 0;
        if (rounded > 0xFFFF)
            return 0xFFFF;
        return (uint64_t)rounded;
    case (uint8_t)XIoFormat_S16:
        if (rounded < -32768)
            rounded = -32768;
        else if (rounded > 32767)
            rounded = 32767;
        return (uint64_t)rounded;
    case (uint8_t)XIoFormat_S32:
        if (rounded < (int64_t)INT32_MIN)
            rounded = (int64_t)INT32_MIN;
        else if (rounded > (int64_t)INT32_MAX)
            rounded = (int64_t)INT32_MAX;
        return (uint64_t)rounded;
    default: /* U32 */
        if (rounded < 0)
            return 0;
        if (rounded > (int64_t)UINT32_MAX)
            return (uint64_t)UINT32_MAX;
        return (uint64_t)rounded;
    }
}

/* ==================== 查询 ==================== */

uint32_t XIoCodec_byteCount(const XIoDataDesc* desc)
{
    uint32_t end;

    if (!desc || !XIoCodec_descValid(desc))
        return 0;
    switch (desc->m_format) {
    case (uint8_t)XIoFormat_Bit:
        return 1u;
    case (uint8_t)XIoFormat_Bits:
        /* 覆盖位域（含起点）的最小整字节宿主：8 位内 1 字节、16 位内 2 字节、
         * 其余 4 字节。位域越过宿主 32 位的情况 descValid 已拒绝。 */
        end = (uint32_t)desc->m_bitOffset + (uint32_t)desc->m_bitLength;
        if (end <= 8u)
            return 1u;
        return (end <= 16u) ? 2u : 4u;
    case (uint8_t)XIoFormat_U8:
    case (uint8_t)XIoFormat_S8:
        return 1u;
    case (uint8_t)XIoFormat_U16:
    case (uint8_t)XIoFormat_S16:
        return 2u;
    case (uint8_t)XIoFormat_U32:
    case (uint8_t)XIoFormat_S32:
    case (uint8_t)XIoFormat_F32:
        return 4u;
    case (uint8_t)XIoFormat_F64:
        return 8u;
    default:
        return 0u;
    }
}

bool XIoCodec_descValid(const XIoDataDesc* desc)
{
    uint8_t order;

    if (!desc)
        return false;
    /* 保留段必须为 0：静态表用宏初始化时天然为 0，非 0 说明是手写字段，
     * 未来加字段时旧的 0 填充语义要能被发现。 */
    if (desc->m_reserved != 0)
        return false;

    order = desc->m_order;
    switch (desc->m_format) {
    case (uint8_t)XIoFormat_None:
        return false;
    case (uint8_t)XIoFormat_Bit:
        /* 宿主字节内的一个位：偏移 0~7；不得带位长；不得带标度
         * （布尔没有「再乘一个系数」的语义，要标度就用 Bits）。 */
        if ((uint32_t)desc->m_bitOffset > 7u)
            return false;
        if (desc->m_bitLength != 0)
            return false;
        if (desc->m_scaleKind != (uint8_t)XIoScale_None)
            return false;
        break;
    case (uint8_t)XIoFormat_Bits:
        /* 位长 1~32，位域（含起点）不得越过宿主 32 位；位长写进非 Bits
         * 格式一律非法。位域解码是整数语义（uint32 / NumDen 的 int32），
         * 小数标度没有定义 ⇒ FactorOffset 非法（NumDen 仍允许）。 */
        if ((uint32_t)desc->m_bitLength < 1u || (uint32_t)desc->m_bitLength > 32u)
            return false;
        if ((uint32_t)desc->m_bitOffset + (uint32_t)desc->m_bitLength > 32u)
            return false;
        if (desc->m_scaleKind == (uint8_t)XIoScale_FactorOffset)
            return false;
        break;
    case (uint8_t)XIoFormat_U8:
    case (uint8_t)XIoFormat_S8:
    case (uint8_t)XIoFormat_U16:
    case (uint8_t)XIoFormat_S16:
    case (uint8_t)XIoFormat_U32:
    case (uint8_t)XIoFormat_S32:
    case (uint8_t)XIoFormat_F32:
    case (uint8_t)XIoFormat_F64:
        /* 非 Bits 格式不得带位长。 */
        if (desc->m_bitLength != 0)
            return false;
        /* 8 字节格式只有 ABCD（大端）/ DCBA（小端）两种摆法——字交换
         * 对 64 位量没有唯一约定，与其猜不如禁掉。 */
        if (desc->m_format == (uint8_t)XIoFormat_F64 &&
            order != (uint8_t)XIoByteOrder_ABCD && order != (uint8_t)XIoByteOrder_DCBA)
            return false;
        /* 多字节格式的序值必须落在已定义的 0~3 内；1 字节格式的序按契约
         * 忽略（不校验）。 */
        if (desc->m_format != (uint8_t)XIoFormat_U8 &&
            desc->m_format != (uint8_t)XIoFormat_S8 &&
            order > (uint8_t)XIoByteOrder_DCBA)
            return false;
        break;
    default:
        /* 未知格式值（> Bits）：解码开关接不住的描述一律按非法。 */
        return false;
    }

    /* 标度自洽：系数/分子/分母为 0 都会使换算退化成除零或恒 0；
     * 未知的标度方式同样接不住。 */
    switch (desc->m_scaleKind) {
    case (uint8_t)XIoScale_None:
        break;
    case (uint8_t)XIoScale_FactorOffset:
        if (desc->m_scale.m_fo.m_factor == 0.0)
            return false;
        break;
    case (uint8_t)XIoScale_NumDen:
        if (desc->m_scale.m_nd.m_num == 0.0 || desc->m_scale.m_nd.m_den == 0.0)
            return false;
        break;
    default:
        return false;
    }
    return true;
}

/* ==================== 解码 ==================== */

bool XIoCodec_decode(const XIoDataDesc* desc, const uint8_t* data, uint32_t avail,
                     XVariant* out)
{
    uint32_t need;
    uint64_t raw;
    uint8_t format;

    /* 失败路径不碰 out：全部校验做在第一个 setValue 之前。 */
    if (!desc || !data || !out)
        return false;
    if (!XIoCodec_descValid(desc))
        return false;
    need = XIoCodec_byteCount(desc);
    if (avail < need)
        return false;

    format = desc->m_format;
    switch (format) {
    case (uint8_t)XIoFormat_Bit: {
        /* 位编号按 LSB（第 n 位 = (byte >> n) & 1），与 XIoWriteData 的
         * 单位写口径一致（值取 m_data[0] 的 bit0）。 */
        uint8_t bit = (uint8_t)((data[0] >> desc->m_bitOffset) & 0x01u);
        XVariant_setValue_bool(out, bit != 0);
        return true;
    }
    case (uint8_t)XIoFormat_Bits: {
        uint32_t field;
        uint32_t mask;
        raw = ioAssemble(data, need, desc->m_order);
        mask = ((uint32_t)desc->m_bitLength >= 32u) ? 0xFFFFFFFFu
                                          : (((uint32_t)1 << desc->m_bitLength) - 1u);
        field = (uint32_t)((raw >> (uint32_t)desc->m_bitOffset) & (uint64_t)mask);
        /* 位域是整数语义：无标度给 uint32，NumDen 给 int32；FactorOffset
         * 已被 descValid 拒绝（这里不再有该分支）。 */
        if (desc->m_scaleKind == (uint8_t)XIoScale_NumDen) {
            XVariant_setValue_int32(out, ioScaleNumDen((int64_t)field, desc));
        }
        else {
            XVariant_setValue_uint32(out, field);
        }
        return true;
    }
    case (uint8_t)XIoFormat_F32:
    case (uint8_t)XIoFormat_F64: {
        raw = ioAssemble(data, need, desc->m_order);
        if (desc->m_scaleKind == (uint8_t)XIoScale_None) {
            /* 无标度：按「解码结果类型」表给 float / double。 */
            if (format == (uint8_t)XIoFormat_F32) {
                float f;
                uint32_t u32 = (uint32_t)raw;
                memcpy(&f, &u32, sizeof(f));
                XVariant_setValue_float(out, f);
            }
            else {
                double d;
                memcpy(&d, &raw, sizeof(d));
                XVariant_setValue_double(out, d);
            }
        }
        else if (desc->m_scaleKind == (uint8_t)XIoScale_FactorOffset) {
            XVariant_setValue_double(out, ioScaleFactor(ioNativeToDouble(raw, format), desc));
        }
        else { /* NumDen：浮点原生值截到 int64 再走整数标度 */
            XVariant_setValue_int32(
                out, ioScaleNumDen(ioDtoi64(ioNativeToDouble(raw, format)), desc));
        }
        return true;
    }
    default: {
        /* 整数格式：按字节序拼好，再按「无标度给原生类型 / 有标度给
         * double 或 int32」写出。 */
        raw = ioAssemble(data, need, desc->m_order);
        if (desc->m_scaleKind == (uint8_t)XIoScale_None) {
            switch (format) {
            case (uint8_t)XIoFormat_U8:
                XVariant_setValue_uint8(out, (uint8_t)raw);
                break;
            case (uint8_t)XIoFormat_S8:
                XVariant_setValue_int8(out, (int8_t)ioNativeToInt64(raw, format));
                break;
            case (uint8_t)XIoFormat_U16:
                XVariant_setValue_uint16(out, (uint16_t)raw);
                break;
            case (uint8_t)XIoFormat_S16:
                XVariant_setValue_int16(out, (int16_t)ioNativeToInt64(raw, format));
                break;
            case (uint8_t)XIoFormat_U32:
                XVariant_setValue_uint32(out, (uint32_t)raw);
                break;
            default: /* S32 */
                XVariant_setValue_int32(out, (int32_t)ioNativeToInt64(raw, format));
                break;
            }
        }
        else if (desc->m_scaleKind == (uint8_t)XIoScale_FactorOffset) {
            XVariant_setValue_double(out, ioScaleFactor(ioNativeToDouble(raw, format), desc));
        }
        else { /* NumDen */
            XVariant_setValue_int32(out, ioScaleNumDen(ioNativeToInt64(raw, format), desc));
        }
        return true;
    }
    }
}

/* ==================== 编码 ==================== */

bool XIoCodec_encode(const XIoDataDesc* desc, const XVariant* value, uint8_t* out,
                     uint32_t cap, uint32_t* outLen)
{
    uint32_t need;
    uint8_t format;

    /* 失败路径不碰输出缓冲与 outLen：校验全部做在写第一个字节之前。 */
    if (!desc || !value || !out)
        return false;
    /* 值必须是「数值语义」的变体（Uint8..Double 连续段）：NULL/字符串/容器
     * 等没有工程值解释，一律拒绝，不让 XVariant 的字符串解析分支混进编码
     * 路径（与 XIoPoint 取值侧的数值集合同口径）。 */
    {
        int vt = XVariant_type((XVariant*)value);
        if (vt < (int)XVariantType_Uint8 || vt > (int)XVariantType_Double)
            return false;
    }
    if (!XIoCodec_descValid(desc))
        return false;
    need = XIoCodec_byteCount(desc);
    if (cap < need)
        return false;

    format = desc->m_format;
    switch (format) {
    case (uint8_t)XIoFormat_Bit:
        /* 非 0 即 1；只写目标位，宿主字节其余位为 0（与 Bits 的「位域外
         * 为 0」同一哲学——要保留别的位由调用方读改写）。 */
        out[0] = (XVariant_toDouble(value) != 0.0)
                     ? (uint8_t)(1u << desc->m_bitOffset)
                     : (uint8_t)0;
        break;
    case (uint8_t)XIoFormat_Bits: {
        /* 写整个宿主整数：值经「标度回算 + 四舍五入」（与整数格式同一条
         * 编码链，NumDen 位域在这里回到位域原码），夹进位域后放到
         * bitOffset 起，位域外的位为 0。负值按 0（无符号域）；
         * 不走 toUint64——它对负 double 变体内部是未定义转换。 */
        int64_t r = ioRoundToI64(ioUnscale(XVariant_toDouble(value), desc));
        uint64_t uv = (r < 0) ? 0u : (uint64_t)r;
        uint32_t mask = ((uint32_t)desc->m_bitLength >= 32u)
                            ? 0xFFFFFFFFu
                            : (((uint32_t)1 << desc->m_bitLength) - 1u);
        uint64_t host = (uint64_t)((uint32_t)uv & mask) << (uint32_t)desc->m_bitOffset;
        ioScatter(host, out, need, desc->m_order);
        break;
    }
    case (uint8_t)XIoFormat_F32: {
        double d = ioUnscale(XVariant_toDouble(value), desc);
        float f = (float)d;
        uint32_t bits;
        memcpy(&bits, &f, sizeof(bits));
        ioScatter((uint64_t)bits, out, need, desc->m_order);
        break;
    }
    case (uint8_t)XIoFormat_F64: {
        double d = ioUnscale(XVariant_toDouble(value), desc);
        uint64_t bits;
        memcpy(&bits, &d, sizeof(bits));
        ioScatter(bits, out, need, desc->m_order);
        break;
    }
    default: {
        /* 整数格式：标度回算 → 四舍五入到整数 → 按格式范围夹 → 按序写出。 */
        int64_t rounded = ioRoundToI64(ioUnscale(XVariant_toDouble(value), desc));
        ioScatter(ioClampToFormat(rounded, format), out, need, desc->m_order);
        break;
    }
    }
    if (outLen)
        *outLen = need;
    return true;
}

/* ==================== 诊断名 ==================== */

const char* XIoStatus_name(int status)
{
    switch (status) {
    case XIoStatus_Ok:
        return "Ok";
    case XIoStatus_Timeout:
        return "Timeout";
    case XIoStatus_Rejected:
        return "Rejected";
    case XIoStatus_Busy:
        return "Busy";
    case XIoStatus_Offline:
        return "Offline";
    case XIoStatus_Failed:
        return "Failed";
    case XIoStatus_Unsupported:
        return "Unsupported";
    case XIoStatus_Canceled:
        return "Canceled";
    default:
        return "Unknown";
    }
}

const char* XIoQuality_name(int quality)
{
    switch (quality) {
    case XIoQuality_Never:
        return "Never";
    case XIoQuality_Good:
        return "Good";
    case XIoQuality_Stale:
        return "Stale";
    case XIoQuality_Offline:
        return "Offline";
    default:
        return "Unknown";
    }
}

const char* XIoFormat_name(int format)
{
    switch (format) {
    case XIoFormat_None:
        return "None";
    case XIoFormat_Bit:
        return "Bit";
    case XIoFormat_U8:
        return "U8";
    case XIoFormat_S8:
        return "S8";
    case XIoFormat_U16:
        return "U16";
    case XIoFormat_S16:
        return "S16";
    case XIoFormat_U32:
        return "U32";
    case XIoFormat_S32:
        return "S32";
    case XIoFormat_F32:
        return "F32";
    case XIoFormat_F64:
        return "F64";
    case XIoFormat_Bits:
        return "Bits";
    default:
        return "Unknown";
    }
}

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */
