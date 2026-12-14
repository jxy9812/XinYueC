/**
 * @file       XIoTypes.h
 * @brief      工业 IO 的纯数据类型：访问方向、数据质量、数据描述、写单元、链路事件。
 * @details    [2026-12-06 XIoData 第 4 代] 本文件只有类型，没有任何行为，也不出现
 *             任何具体协议的名字。它回答四个与协议无关的问题：
 *               1) 一个点能读还是能写（XIoAccess）；
 *               2) 一个点的值现在还能不能信（XIoQuality）；
 *               3) 块里的一段字节怎么变成值、值怎么变回字节（XIoDataDesc）；
 *               4) 链路对上层的完成通知长什么样（XIoLinkEvent / XIoStatus）。
 *
 *             [为什么要有「数据描述」] 旧设计只有四种点类型，原生值一律按 16 位
 *             整数解释，标度只有「分子/分母/偏移」——符号、位域、32 位浮点、
 *             字节序这些差异全靠各设备自己写解码代码。数据描述把这些差异收成
 *             一份静态声明，解码只在 XIoCodec 一处实现。
 *
 *             [块] 「块」是一次事务取回的一段连续字节（一帧、一段报文），是
 *             采集、质量判定和完成通知的单位。点声明自己落在哪个块的哪个
 *             字节偏移上；块的原生地址对核心不透明（XIoBlockSpec.m_native）。
 *
 *             线程模型：与框架一致单线程事件循环。
 */
#ifndef XIODATA_H
#define XIODATA_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"
#include <stdint.h>

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

/* ==================== 访问方向 ==================== */

/**
 * @brief 点的访问方向。
 */
typedef enum XIoAccess {
    XIoAccess_None = 0,        /**< 未声明方向（不可读不可写）。 */
    XIoAccess_Read = 1,        /**< 只读：由链路采集，上层只能取值。 */
    XIoAccess_Write = 2,       /**< 只写：上层可写，不参与采集解码。 */
    XIoAccess_ReadWrite = 3    /**< 可读可写。 */
} XIoAccess;

/* ==================== 数据质量 ==================== */

/**
 * @brief 块（及其上所有点）的当前数据质量。
 * @details 质量按**块**判定，块上的点共享同一质量：一帧没回来，帧里每个点
 *          都不可信。判定规则只有一条，由通道组统一执行（见 XIoDataGroup.h）。
 */
typedef enum XIoQuality {
    XIoQuality_Never = 0,      /**< 从未收到过数据。 */
    XIoQuality_Good = 1,       /**< 最近一次采集成功，且尚未超过陈旧门限。 */
    XIoQuality_Stale = 2,      /**< 曾有数据，但超过陈旧门限没有再成功。 */
    XIoQuality_Offline = 3     /**< 链路明确报告该块不可达（掉线/停采/链路停）。 */
} XIoQuality;

/* ==================== 原生数据格式 ==================== */

/**
 * @brief 值在块里的原生编码格式。
 * @note  XIoFormat_Bit 取**一个位**，解码为布尔；XIoFormat_Bits 取**一段连续
 *        位**，解码为无符号整数。两者与 XIoFormat_U1 之类的区别在于语义，
 *        不在于宽度。
 */
typedef enum XIoFormat {
    XIoFormat_None = 0,        /**< 未声明（非法）。 */
    XIoFormat_Bit = 1,         /**< 1 个位：宿主字节内 m_bitOffset 位。 */
    XIoFormat_U8 = 2,          /**< 8 位无符号整数。 */
    XIoFormat_S8 = 3,          /**< 8 位有符号整数（补码）。 */
    XIoFormat_U16 = 4,         /**< 16 位无符号整数。 */
    XIoFormat_S16 = 5,         /**< 16 位有符号整数（补码）。 */
    XIoFormat_U32 = 6,         /**< 32 位无符号整数。 */
    XIoFormat_S32 = 7,         /**< 32 位有符号整数（补码）。 */
    XIoFormat_F32 = 8,         /**< IEEE 754 单精度浮点。 */
    XIoFormat_F64 = 9,         /**< IEEE 754 双精度浮点。 */
    XIoFormat_Bits = 10        /**< 位域：宿主整数内 m_bitOffset 起 m_bitLength 位。 */
} XIoFormat;

/**
 * @brief 多字节值的字节序（以 4 字节值 ABCD 为基准命名）。
 * @details 取值规则（XIoCodec 按此实现）：
 *          - 1 字节格式：忽略本字段；
 *          - 2 字节格式：ABCD / CDAB = 高字节在前；BADC / DCBA = 低字节在前；
 *          - 4 字节格式：ABCD = 大端；CDAB = 低字在前、字内大端；
 *            BADC = 高字在前、字内小端；DCBA = 小端；
 *          - 8 字节格式：只允许 ABCD（大端）与 DCBA（小端）。
 */
typedef enum XIoByteOrder {
    XIoByteOrder_ABCD = 0,
    XIoByteOrder_CDAB = 1,
    XIoByteOrder_BADC = 2,
    XIoByteOrder_DCBA = 3
} XIoByteOrder;

/**
 * @brief 原生值到工程值的标度方式。
 * @details 工程值 = 原生值 × m_factor + m_offset（FactorOffset，结果为 double）；
 *          工程值 = 原生值 × m_num ÷ m_den + m_offset（NumDen，整数运算、向零
 *          取整，结果为 int32）。XIoScale_None 不换算。
 */
typedef enum XIoScaleKind {
    XIoScale_None = 0,
    XIoScale_FactorOffset = 1,
    XIoScale_NumDen = 2
} XIoScaleKind;

/**
 * @brief 数据描述：一个点的值在块里怎么摆、怎么换算成工程值。
 * @note  静态声明表里一律用 XIoCodec.h 的 XIO_DESC_* 宏初始化，不手写字段。
 * @note  [位编号] 一律 **LSB 在前**（第 n 位 = (宿主值 >> n) & 1）：Bit 的
 *          m_bitOffset、Bits 的位域、XIoWriteData 单位写的 bit0 都是同一口径，
 *          与 Modbus 线圈打包惯例一致。
 * @note  [Bits 的宿主拼装] Bits 格式先按 m_order 把 1/2/4 字节宿主拼成整数，
 *          再在该整数内按 LSB 取位域；XIO_BITS 缺省 ABCD（大端）。
 */
typedef struct XIoDataDesc {
    unsigned m_format    : 4;  /**< XIoFormat（0~10）。 */
    unsigned m_order     : 2;  /**< XIoByteOrder（0~3；仅多字节格式生效）。 */
    unsigned m_scaleKind : 2;  /**< XIoScaleKind（0~2）。 */
    unsigned m_bitOffset : 6;  /**< 位偏移：Bit 为宿主字节内 0~7；Bits 为宿主整数内 0~31。 */
    unsigned m_bitLength : 6;  /**< 位长：仅 Bits 使用（1~32）；其余格式必须为 0。 */
    unsigned m_reserved  : 12; /**< 保留，必须为 0。 */
    /**
     * @brief 标度参数（**两种标度互斥共享存储**）。
     * @details 按 m_scaleKind 解释同一对 double：
     *          - FactorOffset：{ factor, offset }；
     *          - NumDen：{ num, den }（int32 范围以 double 精确存储；**NumDen 无偏移**，
     *            需要偏移请用 FactorOffset）。
     *          第一个成员 m_v 是「通用数值对」视图：静态声明表的宏一律用
     *          位置初始化器写 `{ { a, b } }`（MSVC C 与 gnu99 都支持；
     *          union 的命名视图只供代码按语义读取）。
     */
    union {
        double m_v[2];
        struct { double m_factor; double m_offset; } m_fo;
        struct { double m_num; double m_den; } m_nd;
    } m_scale;
} XIoDataDesc;

/**
 * @brief 紧凑布局锁：描述必须 ≤ 24 字节（x64 实测 24；ARM 4 字节对齐时 20）。
 * @details 用负数组长度做编译期断言（C99 负数组 MSVC/GCC 都生效）；
 *          谁给 XIoDataDesc 加字段把它撑大，这里立刻编译失败。
 */
typedef char XIoDataDescSizeGuard[(sizeof(XIoDataDesc) <= 24u) ? 1 : -1];

/* ==================== 状态码 ==================== */

/**
 * @brief 一次请求的完成状态，或链路对某次采集的报告。
 * @note  XIoStatus_Ok 之外都是失败；具体原因分不清时用 XIoStatus_Failed，
 *        链路原生的错误码经 XIoLinkEvent.m_nativeError 透传，仅供诊断。
 */
typedef enum XIoStatus {
    XIoStatus_Ok = 0,          /**< 成功。 */
    XIoStatus_Timeout = 1,     /**< 等应答超时。 */
    XIoStatus_Rejected = 2,    /**< 对端/链路拒绝（参数非法、不可写、条件不满足）。 */
    XIoStatus_Busy = 3,        /**< 链路忙，本次未受理或未完成。 */
    XIoStatus_Offline = 4,     /**< 目标不可达。 */
    XIoStatus_Failed = 5,      /**< 大行为失败（原因见原生错误码）。 */
    XIoStatus_Unsupported = 6, /**< 链路不支持该操作。 */
    XIoStatus_Canceled = 7     /**< 被上位取消。 */
} XIoStatus;

/* ==================== 写单元 ==================== */

/**
 * @brief 一次写的载荷：往哪个块的哪一位段写什么。
 * @details 两种形态，二选一：
 *          - 单位写：m_bitLength == 1。写块内第 m_bitOffset 位，值取
 *            m_data[0] 的 bit0。链路若只能整字写，由链路自己读改写。
 *          - 整段写：m_bitLength 为 8 的整数倍且 m_bitOffset 为 8 的整数倍。
 *            从块内第 m_bitOffset ÷ 8 字节起写 m_len 个字节（m_bitLength == m_len × 8）。
 *          m_data 只在 XIoLink 的 Write 槽返回前有效；链路要留到以后用必须拷贝。
 */
typedef struct XIoWriteData {
    uint16_t m_blockId;        /**< 目标块 id。 */
    uint32_t m_bitOffset;      /**< 块内起始位。 */
    uint32_t m_bitLength;      /**< 位长。 */
    const uint8_t* m_data;     /**< 数据（借用）。 */
    uint32_t m_len;            /**< 字节数。 */
} XIoWriteData;

/* ==================== 链路事件 ==================== */

/**
 * @brief 链路向上报告的事件类型。
 */
typedef enum XIoLinkEventType {
    XIoLinkEvent_None = 0,
    XIoLinkEvent_BlockData = 1,    /**< 一块数据到达（周期采集或显式读的结果）。 */
    XIoLinkEvent_BlockFailed = 2,  /**< 一次采集失败（超时/异常应答）；块仍可恢复。 */
    XIoLinkEvent_BlockOffline = 3, /**< 链路判定该块不可达。 */
    XIoLinkEvent_WriteDone = 4,    /**< 一次写落定（成功或失败）。 */
    XIoLinkEvent_ReadDone = 5      /**< 一次显式读结束；数据已先经 BlockData 送达。 */
} XIoLinkEventType;

/**
 * @brief 链路事件（链路 → 通道组的唯一反向通道）。
 * @details 各类型用到的字段：
 *          - BlockData：m_blockId、m_data、m_len（len == 块字节数）、m_timestampMs、
 *            m_timestampNs（可选，精确时钟）；
 *          - BlockFailed：m_blockId、m_status、m_nativeError；
 *          - BlockOffline：m_blockId；
 *          - WriteDone：m_reqId、m_blockId、m_status、m_nativeError；
 *          - ReadDone：m_reqId、m_blockId、m_status、m_nativeError。
 *          m_data 是借用指针，仅在回调返回前有效。
 */
typedef struct XIoLinkEvent {
    int m_type;                /**< XIoLinkEventType。 */
    uint32_t m_reqId;          /**< 请求号（写/显式读的完成才有；其余为 0）。 */
    uint16_t m_blockId;        /**< 块 id。 */
    int m_status;              /**< XIoStatus。 */
    int32_t m_nativeError;     /**< 链路原生错误码，仅供诊断；无则为 0。 */
    const uint8_t* m_data;     /**< BlockData 的块数据（借用）。 */
    uint32_t m_len;            /**< m_data 字节数。 */
    uint64_t m_timestampMs;    /**< 链路给的数据时刻（毫秒）；0 = 未提供。 */
    /**
     * @brief 链路给的数据时刻（纳秒，可选；0 = 未提供）。
     * @details 给 EtherCAT 分布时钟（DC）/ 高精度时间戳留的口：组的新鲜度与
     *          陈旧判定一律用 `m_timestampMs`，本字段只供诊断、跨总线时间对齐
     *          与上层自定义统计。链路不填就保持 0（事件构造一律 memset，兼容）。
     */
    uint64_t m_timestampNs;
} XIoLinkEvent;

/**
 * @brief 链路事件接收函数。
 * @param userData 登记时传入的上下文。
 * @param event 事件；仅在调用期间有效。
 * @note  通道组保证：无论链路在哪个调用栈里发事件，对外的信号都晚于当前
 *        调用栈退出才发射。
 */
typedef void (*XIoLinkEventFn)(void* userData, const XIoLinkEvent* event);

#ifdef __cplusplus
}
#endif

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */

#endif /* XIODATA_H */
