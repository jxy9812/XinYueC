/**
 * @file       XIoPoint.c
 * @brief      工业 IO 点实现（纯数据容器：声明 + 值 + 时间戳）。
 * @details    [2026-12-06 XIoData 第 4 代] 点不再有任何协议形状：类型/标度/
 *             符号/字节序全部收敛进 XIoDataDesc（由 XIoCodec 统一解释），
 *             本文件只负责「按声明构造、按描述解编码、用 XVariant 原地存值」。
 *             旧的模拟量点子类与 int32 定点标度由描述里的
 *             XIoScale_NumDen（整数，逐位等价旧公式）与
 *             XIoScale_FactorOffset（小数，结果 double）取代。
 *
 *             值的写入入口只有两个：XIoPoint_decode（块数据到值）与
 *             XIoPoint_setValue（通道组直写），都声明在 XIoDataGroup_Protected.h，
 *             仅通道组核心可调；取值（value* / value_const）是纯内存读，
 *             设备层、HSF 站任何层可用。
 *
 *             [跨类型取值] 数值变体（整数/浮点/布尔）之间可互相转换取出；
 *             字符串、容器、时间等非数值语义一律按「不可转换」拒绝，
 *             不让 XVariant 的字符串解析分支混进工程值路径。
 *
 *             零遍历：本文件内没有任何按点查找的循环。
 */
#include "XIoPoint.h"

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

#include "XIoDataGroup_Protected.h"
#include "XIoCodec.h"
#include "XDateTime.h"
#include <string.h>

/* ==================== 内部辅助 ==================== */

/**
 * @brief 变体当前是否承载「数值」语义（可参与整数/浮点/布尔互转）。
 * @details XVariant 的 to* 家族对 String 另有字符串解析分支、对容器类型
 *          返回 0——那些都不是点的工程值语义。这里显式枚举数值集合
 *          （与 XVariant.c 的 TO_VALUE 集合一致），集合外一律拒绝，
 *          保证「非数值类型返回 false 且不动 out」逐字成立。
 */
static bool ioVariantIsNumeric(const XVariant* value)
{
    int type;
    if (!value) return false;
    type = XVariant_type((XVariant*)value);
    switch (type) {
    case XVariantType_Uint8:
    case XVariantType_Uint16:
    case XVariantType_Uint32:
    case XVariantType_Uint64:
    case XVariantType_Int8:
    case XVariantType_Int16:
    case XVariantType_Int32:
    case XVariantType_Int64:
    case XVariantType_Bool:
    case XVariantType_Char:
    case XVariantType_UChar:
    case XVariantType_Int:
    case XVariantType_Size_t:
    case XVariantType_Ptr:
    case XVariantType_Float:
    case XVariantType_Double:
        return true;
    default:
        return false;
    }
}

/**
 * @brief 值存在且为数值类型（导出实现：XIoPoint_valueIsNumeric）。
 * @param point 点。
 * @return 可以按数值语义取值返回 true；否则 false。
 */
bool XIoPoint_valueIsNumeric(const XIoPoint* point)
{
    if (!point || !point->m_hasValue) return false;
    return ioVariantIsNumeric(&point->m_value);
}

/* ==================== 虚函数表（无自定义虚槽） ==================== */

/**
 * @brief 析构：先释放内嵌变体可能持有的堆，再走 XClass 父类链。
 * @note  值可能是字符串/字节数组等带堆数据的扩展类型（setValue 的契约
 *        允许任意变体），必须经多态 Deinit 释放，不能 memset 了事。
 */
static void VXIoPoint_deinit(XIoPoint* point)
{
    if (!point) return;
    /* 内嵌变体只在 init 后才有虚表；防御「未构造先析构」的误用
     * （XClassDeinit 直调虚表槽，vtable 为空会崩）。 */
    if (XClassGetVtable(&point->m_value))
        XClassDeinit((XClass*)&point->m_value);
    XClass_Deinit_Parent(XClass, (XClass*)point);
}

XVtable* XIoPoint_class_init(void)
{
    /* 纯数据容器：虚表只有 XClass 基段，仅重载 Deinit 以释放内嵌变体。
     * 用 EXTEND_END 生成空扩展表，避免 BEGING/END 组合在无枚举时的空数组问题。 */
    XVTABLE_INIT_DEFAULT(XIoPoint)
    XVTABLE_INHERIT_XCLASS(XClass);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXIoPoint_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(XIoPoint);
    return XVTABLE_DEFAULT;
}

/* ==================== 生命周期 ==================== */

void XIoPoint_init(XIoPoint* point, const XIoPointSpec* spec)
{
    if (!point || !spec) return;
    /* 整体清零：m_hasValue/m_timestampMs/m_autoDelete 等标记从 0 起步，
     * 内嵌变体回到「未持有堆」状态，杜绝栈垃圾或旧值泄进新声明。 */
    memset(point, 0, sizeof(XIoPoint));
    XClass_init((XClass*)point);
    XClassGetVtable(point) = XIoPoint_class_init();
    /* 拷贝声明（m_tag 与 spec 都是借用，须覆盖点的生命周期）。 */
    point->m_role = spec->m_role;
    point->m_blockId = spec->m_blockId;
    point->m_nextInBlock = XIO_POINT_NONE;   /* 未挂链；通道组装配点时再挂。 */
    point->m_offset = spec->m_offset;
    point->m_access = (uint8_t)spec->m_access;
    point->m_desc = spec->m_desc;
    point->m_tag = spec->m_tag;
    point->m_hasValue = 0;
    XVariant_init(&point->m_value, NULL, 0, XVariantType_NULL);
}

XIoPoint* XIoPoint_create(const XIoPointSpec* spec)
{
    XIoPoint* point;
    if (!spec) return NULL;
    point = (XIoPoint*)XMemory_malloc(sizeof(XIoPoint), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!point) return NULL;
    XIoPoint_init(point, spec);
    Set_Class_Memory(point, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(point, true);
    return point;
}

/* ==================== 身份与声明 ==================== */

uint16_t XIoPoint_role(const XIoPoint* point)
{
    return point ? point->m_role : (uint16_t)0xFFFF;
}

uint16_t XIoPoint_blockId(const XIoPoint* point)
{
    return point ? point->m_blockId : (uint16_t)0xFFFF;
}

uint16_t XIoPoint_nextInBlock(const XIoPoint* point)
{
    return point ? point->m_nextInBlock : XIO_POINT_NONE;
}

XIoAccess XIoPoint_access(const XIoPoint* point)
{
    return point ? (XIoAccess)point->m_access : XIoAccess_None;
}

bool XIoPoint_writable(const XIoPoint* point)
{
    return point ? ((point->m_access & (uint8_t)XIoAccess_Write) != 0) : false;
}

bool XIoPoint_readable(const XIoPoint* point)
{
    return point ? ((point->m_access & (uint8_t)XIoAccess_Read) != 0) : false;
}

uint32_t XIoPoint_offset(const XIoPoint* point)
{
    return point ? point->m_offset : 0u;
}

const XIoDataDesc* XIoPoint_desc(const XIoPoint* point)
{
    return point ? &point->m_desc : NULL;
}

uint32_t XIoPoint_byteCount(const XIoPoint* point)
{
    if (!point) return 0u;
    return XIoCodec_byteCount(&point->m_desc);
}

const char* XIoPoint_tag(const XIoPoint* point)
{
    return point ? point->m_tag : NULL;
}

/* ==================== 取值（最近一次快照，纯内存读） ==================== */

bool XIoPoint_hasValue(const XIoPoint* point)
{
    return point ? (point->m_hasValue != 0) : false;
}

const XVariant* XIoPoint_value_const(const XIoPoint* point)
{
    if (!point || !point->m_hasValue) return NULL;
    return &point->m_value;
}

uint64_t XIoPoint_timestampMs(const XIoPoint* point)
{
    return point ? point->m_timestampMs : 0u;
}

/* ==================== 通道组内部写入入口（XIoDataGroup_Protected.h） ==================== */

void XIoPoint_setAutoDelete(XIoPoint* point, bool autoDelete)
{
    if (!point) return;
    point->m_autoDelete = autoDelete ? 1u : 0u;
}

void XIoPoint_setNextInBlock(XIoPoint* point, uint16_t nextRole)
{
    if (!point) return;
    point->m_nextInBlock = nextRole;
}

void XIoPoint_setValue(XIoPoint* point, const XVariant* value)
{
    if (!point || !value) return;
    /* 原地改值：内容深拷进内嵌变体，点的值绝不借用外部内存；
     * 旧值持有的堆由 XVariant 的多态拷贝先释放再接管。 */
    XVariant_setValue(&point->m_value, value);
    point->m_hasValue = 1u;
    point->m_timestampMs = (uint64_t)XDateTime_currentMSecsSinceEpoch();
}

bool XIoPoint_decode(XIoPoint* point, const uint8_t* blockData, uint32_t len)
{
    if (!point || !blockData) return false;
    /* 先判偏移防下溢：点的字节窗从 m_offset 起，块不够长连窗起点都够不着；
     * 窗内宽度（avail 是否装得下描述）由 XIoCodec_decode 把关。 */
    if (len < point->m_offset) return false;
    if (!XIoCodec_decode(&point->m_desc, blockData + point->m_offset,
                         len - point->m_offset, &point->m_value))
        return false; /* 失败不动旧值：hasValue 与时间戳保持原样。 */
    point->m_hasValue = 1u;
    point->m_timestampMs = (uint64_t)XDateTime_currentMSecsSinceEpoch();
    return true;
}

bool XIoPoint_encode(const XIoPoint* point, const XVariant* value, uint8_t* out,
                     uint32_t cap, uint32_t* outLen)
{
    if (!point || !value) return false;
    return XIoCodec_encode(&point->m_desc, value, out, cap, outLen);
}

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */
