/**
 * @file       XIoPoint.h
 * @brief      工业 IO 点：语义槽号 + 访问方向 + 数据描述 + 值。
 * @details    [2026-12-06 XIoData 第 4 代] 一个点回答「哪台设备的哪个语义量
 *             落在哪一块的第几个字节、是什么编码、能不能写、现在值是多少」。
 *             点不知道任何协议：它只有「块内字节偏移 + 数据描述」，由
 *             XIoCodec 负责与工程值互转，值用框架的 XVariant 原地承载
 *             （布尔、整数、浮点一套通吃，不再有「四种点类型」）。
 *
 *             [与旧设计的差别]
 *               - 删掉 XIoPointType 四分类（数字/模拟 × 输入/输出）：类型信息
 *                 由 XIoDataDesc 表达，读写权限由 XIoAccess 表达；
 *               - 删掉 XIoAnalogPoint 子类与 int32 定点标度：小数标度由
 *                 XIoScale_FactorOffset 表达（结果为 double）；
 *               - 删掉 m_useHolding / m_signed 这类协议形状的标记。
 *
 *             [身份] m_role 是设备型号内的语义槽号（0 基连续），通道组按 role
 *             作下标存放点，设备层按 role 取槽，两个方向都是数组取址。
 *
 *             [所有权] 由 XIoAssembly_mount / XIoDataGroup_addPoint 创建，
 *             通道组托管并在摘除/析构时释放；也可由调用方自建自管。
 *
 *             线程模型：与框架一致单线程事件循环。
 */
#ifndef XIOPOINT_H
#define XIOPOINT_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"
#include "XClass.h"
#include "XIoTypes.h"
#include "XVariant.h"
#include <stdint.h>
#include <stdbool.h>

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

/** @brief 一个通道组最多容纳的点数（role 作下标 ⇒ role 须小于本值）。 */
#ifndef XIO_POINT_CAP
#define XIO_POINT_CAP 256
#endif

/** @brief 同块点链的链尾标记（不是合法 role）。 */
#define XIO_POINT_NONE ((uint16_t)0xFFFFu)

/**
 * @brief 点的静态声明（放在设备型号的声明表里，见 XIoTable.h）。
 */
typedef struct XIoPointSpec {
    uint16_t m_role;           /**< 语义槽号（设备型号内唯一，须 < XIO_POINT_CAP）。 */
    uint16_t m_blockId;        /**< 所在块 id。 */
    uint32_t m_offset;         /**< 块内字节偏移。 */
    XIoAccess m_access;        /**< 访问方向。 */
    XIoDataDesc m_desc;        /**< 数据描述（用 XIO_DESC_* / XIO_BIT / XIO_BITS 宏写）。 */
    const char* m_tag;         /**< 点名（借用，仅日志/诊断）；可为 NULL。 */
} XIoPointSpec;

/* 类虚表声明：纯数据容器，无自定义虚槽。 */
XCLASS_DEFINE_BEGING(XIoPoint)
XCLASS_DEFINE_EXTEND_END(XIoPoint, XClass)

/**
 * @brief 工业 IO 点（纯数据容器）。
 * @details 成员禁止直接访问，一律经 XIoPoint_* 与 XIoDataGroup_* API；
 *          值与时间戳只由通道组实现经 XIoDataGroup_Protected.h 写入。
 */
typedef struct XIoPoint {
    XClass m_class;            /**< 第一成员：继承 XClass。 */
    uint16_t m_role;           /**< 语义槽号（组内下标）。 */
    uint16_t m_blockId;        /**< 所在块 id。 */
    /**
     * @brief 同块点链的下一个 role（XIO_POINT_NONE = 链尾）。
     * @details [2026-12-11 解码热路径] 通道组按块维护一条点链：块数据到达时
     *          从链头走一遍即可，不再扫全部 XIO_POINT_CAP 个点槽。链由通道组
     *          在装配/摘除时维护，设备层与链路实现不得读写。
     */
    uint16_t m_nextInBlock;
    uint8_t m_access;          /**< XIoAccess。 */
    uint8_t m_autoDelete;      /**< 内存交由通道组释放。 */
    uint8_t m_hasValue;        /**< 已有值（至少成功解码或写入过一次）。 */
    uint8_t m_reserved;        /**< 保留，必须为 0。 */
    uint32_t m_offset;         /**< 块内字节偏移。 */
    XIoDataDesc m_desc;        /**< 数据描述。 */
    const char* m_tag;         /**< 点名（借用）。 */
    uint64_t m_timestampMs;    /**< 值最近一次更新的时刻（毫秒）；无值时为 0。 */
    XVariant m_value;          /**< 当前工程值（内嵌，原地改值）。 */
} XIoPoint;

/* ==================== 构造与析构 ==================== */

/** @brief 初始化 XIoPoint 类的虚函数表（单例）。 @return 虚表；不可释放。 */
XVtable* XIoPoint_class_init(void);

/**
 * @brief 栈上初始化一个点（按声明填身份与描述，尚无值）。
 * @param point 目标点；不能为 NULL，可为未初始化内存。
 * @param spec 点声明（借用；m_tag 须覆盖点的生命周期）；不能为 NULL。
 * @return 无。
 * @note 与 XClass_Deinit 成对出现。
 */
void XIoPoint_init(XIoPoint* point, const XIoPointSpec* spec);

/**
 * @brief 堆上创建一个点（不再使用时 XClassDelete）。
 * @param spec 点声明（借用）；不能为 NULL。
 * @return 新点；分配失败返回 NULL。
 */
XIoPoint* XIoPoint_create(const XIoPointSpec* spec);

/* ==================== 身份与声明 ==================== */

/** @brief 读语义槽号。@param point 点；NULL 返回 0xFFFF。@return role。 */
uint16_t XIoPoint_role(const XIoPoint* point);
/** @brief 读所在块 id。@param point 点；NULL 返回 0xFFFF。@return 块 id。 */
uint16_t XIoPoint_blockId(const XIoPoint* point);
/** @brief 读同块点链的下一个 role（XIO_POINT_NONE=链尾）。@param point 点。@return 下一个 role。 */
uint16_t XIoPoint_nextInBlock(const XIoPoint* point);
/** @brief 读访问方向。@param point 点；NULL 返回 XIoAccess_None。@return 方向。 */
XIoAccess XIoPoint_access(const XIoPoint* point);
/** @brief 是否可写。@param point 点。@return 方向含 Write 返回 true。 */
bool XIoPoint_writable(const XIoPoint* point);
/** @brief 是否可读（参与采集解码）。@param point 点。@return 方向含 Read 返回 true。 */
bool XIoPoint_readable(const XIoPoint* point);
/** @brief 读块内字节偏移。@param point 点；NULL 返回 0。@return 字节偏移。 */
uint32_t XIoPoint_offset(const XIoPoint* point);
/** @brief 读数据描述（借用）。@param point 点；NULL 返回 NULL。@return 描述指针。 */
const XIoDataDesc* XIoPoint_desc(const XIoPoint* point);
/** @brief 该点在块内占用的字节数。@param point 点；NULL 返回 0。@return 字节数。 */
uint32_t XIoPoint_byteCount(const XIoPoint* point);
/** @brief 读点名（借用）。@param point 点。@return 名称；未声明返回 NULL。 */
const char* XIoPoint_tag(const XIoPoint* point);

/* ==================== 取值（最近一次快照，纯内存读） ==================== */

/** @brief 是否已有值。@param point 点。@return 有值 true。 */
bool XIoPoint_hasValue(const XIoPoint* point);
/**
 * @brief 读当前工程值（借用）。
 * @param point 点。
 * @return 变体指针，与点同生命周期；尚无值返回 NULL。
 */
const XVariant* XIoPoint_value_const(const XIoPoint* point);
/** @brief 值最近一次更新的时刻。@param point 点；NULL 返回 0。@return 毫秒时间戳；无值返回 0。 */
uint64_t XIoPoint_timestampMs(const XIoPoint* point);

/**
 * @brief 值存在且为数值类型（整数/浮点/布尔）。
 * @param point 点。
 * @return true = 可按数值语义取值；false = 无值或非数值（字符串/容器等）。
 * @note  与 `XVariant_to*` 的分工：后者对 NULL 返回 0、对字符串**按十进制解析**
 *        （失败也给 0），**没有失败信号**；本函数是取工程值前的「数值判定」闸。
 *        取值写法：`v = XIoPoint_value_const(pt); if (v) d = XVariant_toDouble(v);`
 *        （需要 hasValue 语义用 `XIoPoint_value_const(pt) != NULL`，两者等价）。
 */
bool XIoPoint_valueIsNumeric(const XIoPoint* point);

#ifdef __cplusplus
}
#endif

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */

#endif /* XIOPOINT_H */
