/**
 * @file XCanOpenDictionary.c
 * @brief CANopen 对象字典实现。
 * @details [XProtocol/XCanOpen] 条目动态表（XVector 值语义存
 *          XCanOpenOdEntry）+ CiA301 默认区**静态紧凑描述表**驱动注入。
 *          写路径一律「读旧条目 → 改拷贝件 → replace 值写回」（容器可能
 *          COW，禁止经裸指针原地写）；局部结构体入容器前 memset（项目
 *          纪律）。数值读/写按 m_type 宽度截断/扩展：有符号符号扩展、
 *          无符号零扩展、64 位取低 32 位；非整数类型（Real/String）一律
 *          fail-closed 返回 false。
 */

#include "XCanOpen_config.h"
#include "XMemory.h"
#if XPROTOCOL_ON
#if XCAN_ON
#if XCANOPEN_ON

#include "XCanOpenDictionary.h"
#include "XCanOpenPdu.h" /* XCANOPEN_NODE_ID_MIN/MAX（同层纯逻辑，无反向依赖） */
#include <string.h>

/******************************************************************************************
 * 内部：按 (index, subIndex) 线性查找（返回表内下标；-1=未找到）
 ******************************************************************************************/

static int odFindIndex(const XCanOpenDictionary* od, uint16_t index, uint8_t subIndex)
{
    int i;
    int count = XCanOpenDictionary_entryCount(od);
    for (i = 0; i < count; ++i) {
        const XCanOpenOdEntry* e =
            (const XCanOpenOdEntry*)XVector_at_base(od->m_entries, i);
        if (e && e->m_index == index && e->m_subIndex == subIndex) return i;
    }
    return -1;
}

/******************************************************************************************
 * 生命周期（骨架已落地，保留口径）
 ******************************************************************************************/

void XCanOpenDictionary_init(XCanOpenDictionary* od)
{
    if (!od) return;
    od->m_entries = XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                      sizeof(XCanOpenOdEntry), true);
}

void XCanOpenDictionary_deinit(XCanOpenDictionary* od)
{
    if (!od) return;
    if (od->m_entries) {
        XClassDelete(od->m_entries);
        od->m_entries = NULL;
    }
}

/******************************************************************************************
 * 条目 CRUD（同键覆盖 + 值语义入表）
 ******************************************************************************************/

bool XCanOpenDictionary_addEntry(XCanOpenDictionary* od, const XCanOpenOdEntry* entry)
{
    int found;
    XCanOpenOdEntry tmp;
    if (!od || !od->m_entries || !entry) return false;

    tmp = *entry; /* 值拷贝：经栈拷贝件入容器（避免 const 指针直传容器 API） */
    found = odFindIndex(od, tmp.m_index, tmp.m_subIndex);
    if (found >= 0) {
        /* 同键覆盖：replace 走容器写路径（COW 分离由容器内部处理） */
        return XVector_replace_1(od->m_entries, found, &tmp);
    }
    return XVector_push_back_1_base(od->m_entries, &tmp);
}

bool XCanOpenDictionary_removeEntry(XCanOpenDictionary* od, uint16_t index, uint8_t subIndex)
{
    int found;
    if (!od || !od->m_entries) return false;

    found = odFindIndex(od, index, subIndex);
    if (found < 0) return false;
    XVector_remove_base(od->m_entries, found, 1);
    return true;
}

bool XCanOpenDictionary_entry_const(const XCanOpenDictionary* od, uint16_t index, uint8_t subIndex,
                                    const XCanOpenOdEntry** out)
{
    int found;
    if (!od || !od->m_entries || !out) return false;

    found = odFindIndex(od, index, subIndex);
    if (found < 0) return false;
    *out = (const XCanOpenOdEntry*)XVector_at_base(od->m_entries, found);
    return true;
}

/******************************************************************************************
 * 数值读写（按 m_type 宽度；非整数类型 fail-closed）
 ******************************************************************************************/

bool XCanOpenDictionary_readU32(const XCanOpenDictionary* od, uint16_t index, uint8_t subIndex,
                                uint32_t* out)
{
    const XCanOpenOdEntry* e;
    if (!od || !od->m_entries || !out) return false;
    if (!XCanOpenDictionary_entry_const(od, index, subIndex, &e)) return false;

    switch (e->m_type) {
    case XCanOpenOdType_Boolean:
    case XCanOpenOdType_Uint8:
        *out = (uint32_t)e->m_value.m_u8; /* 零扩展 */
        break;
    case XCanOpenOdType_Int8:
        *out = (uint32_t)(int32_t)e->m_value.m_i8; /* 符号扩展 */
        break;
    case XCanOpenOdType_Uint16:
        *out = (uint32_t)e->m_value.m_u16;
        break;
    case XCanOpenOdType_Int16:
        *out = (uint32_t)(int32_t)e->m_value.m_i16;
        break;
    case XCanOpenOdType_Uint32:
        *out = e->m_value.m_u32;
        break;
    case XCanOpenOdType_Int32:
        *out = (uint32_t)e->m_value.m_i32;
        break;
    case XCanOpenOdType_Int64:
        *out = (uint32_t)e->m_value.m_i64; /* 64 位取低 32 位（位宽截断） */
        break;
    case XCanOpenOdType_Uint64:
        *out = (uint32_t)e->m_value.m_u64;
        break;
    default:
        return false; /* Real/String/未知类型：fail-closed */
    }
    return true;
}

bool XCanOpenDictionary_setValueU32(XCanOpenDictionary* od, uint16_t index, uint8_t subIndex,
                                    uint32_t value)
{
    int found;
    const XCanOpenOdEntry* e;
    XCanOpenOdEntry tmp;
    if (!od || !od->m_entries) return false;

    found = odFindIndex(od, index, subIndex);
    if (found < 0) return false;
    e = (const XCanOpenOdEntry*)XVector_at_base(od->m_entries, found);
    if (!e) return false;
    if (!XCanOpenDictionary_checkAccess(e, true)) return false; /* 写闸 */

    tmp = *e; /* 改拷贝件再值写回（不经裸指针原地写） */
    switch (tmp.m_type) {
    case XCanOpenOdType_Boolean:
    case XCanOpenOdType_Uint8:
        tmp.m_value.m_u8 = (uint8_t)value; /* 位宽截断 */
        break;
    case XCanOpenOdType_Int8:
        tmp.m_value.m_i8 = (int8_t)(uint8_t)value;
        break;
    case XCanOpenOdType_Uint16:
        tmp.m_value.m_u16 = (uint16_t)value;
        break;
    case XCanOpenOdType_Int16:
        tmp.m_value.m_i16 = (int16_t)(uint16_t)value;
        break;
    case XCanOpenOdType_Uint32:
        tmp.m_value.m_u32 = value;
        break;
    case XCanOpenOdType_Int32:
        tmp.m_value.m_i32 = (int32_t)value;
        break;
    case XCanOpenOdType_Uint64:
        tmp.m_value.m_u64 = (uint64_t)value;
        break;
    case XCanOpenOdType_Int64:
        tmp.m_value.m_i64 = (int64_t)value;
        break;
    default:
        return false; /* Real/String/未知类型：fail-closed */
    }
    return XVector_replace_1(od->m_entries, found, &tmp);
}

/******************************************************************************************
 * 访问权限检查（XCanOpenOdAccess 语义）
 ******************************************************************************************/

bool XCanOpenDictionary_checkAccess(const XCanOpenOdEntry* entry, bool isWrite)
{
    if (!entry) return false;
    if (isWrite) {
        /* 写：Rw/Wo 放行；Ro/Const 拒绝 */
        return entry->m_access == (uint8_t)XCanOpenOdAccess_Rw
            || entry->m_access == (uint8_t)XCanOpenOdAccess_Wo;
    }
    /* 读：Ro/Rw/Const 放行；Wo 拒绝 */
    return entry->m_access == (uint8_t)XCanOpenOdAccess_Rw
        || entry->m_access == (uint8_t)XCanOpenOdAccess_Ro
        || entry->m_access == (uint8_t)XCanOpenOdAccess_Const;
}

/******************************************************************************************
 * CiA301 默认区静态表驱动注入（清单=XCanOpenDictionary.h 注释 16 条逐字一致）
 ******************************************************************************************/

/* 紧凑描述表条目：整数条目填 m_u32（字符串置 NULL）；VisibleString 填 m_str。 */
typedef struct XCanOpenOdDefaultRec {
    uint16_t m_index;
    uint8_t m_subIndex;
    uint8_t m_type;    /* XCanOpenOdType */
    uint8_t m_access;  /* XCanOpenOdAccess */
    uint32_t m_u32;
    const char* m_str;
} XCanOpenOdDefaultRec;

/* CiA301 通信区默认表（15 条与 nodeId 无关；0x1014=COB-ID EMCY 依赖本站
 * nodeId，注入函数内单独追加，合计 16 条——与 XCanOpenDictionary.h
 * addCiA301Defaults 注释清单逐字一致，v2 定案 16 条）。 */
static const XCanOpenOdDefaultRec kCiA301DefaultTable[] = {
    { 0x1000u, 0u, XCanOpenOdType_Uint32,        XCanOpenOdAccess_Ro,    0u,    NULL },       /* 设备类型 */
    { 0x1001u, 0u, XCanOpenOdType_Uint8,         XCanOpenOdAccess_Ro,    0u,    NULL },       /* 错误寄存器 */
    { 0x1003u, 0u, XCanOpenOdType_Uint8,         XCanOpenOdAccess_Rw,    0u,    NULL },       /* 预定义错误域条目数 */
    { 0x1005u, 0u, XCanOpenOdType_Uint32,        XCanOpenOdAccess_Rw,    0x80u, NULL },       /* COB-ID SYNC */
    { 0x1006u, 0u, XCanOpenOdType_Uint32,        XCanOpenOdAccess_Rw,    0u,    NULL },       /* 通信周期（us） */
    { 0x1007u, 0u, XCanOpenOdType_Uint32,        XCanOpenOdAccess_Rw,    0u,    NULL },       /* 同步窗口长度（us） */
    { 0x1008u, 0u, XCanOpenOdType_VisibleString, XCanOpenOdAccess_Const, 0u,    "XCanOpen" }, /* 厂商名 */
    { 0x1009u, 0u, XCanOpenOdType_VisibleString, XCanOpenOdAccess_Const, 0u,    "XinYueC" },  /* 设备名 */
    { 0x100Au, 0u, XCanOpenOdType_VisibleString, XCanOpenOdAccess_Const, 0u,    "1.0" },      /* 版本 */
    { 0x1016u, 0u, XCanOpenOdType_Uint8,         XCanOpenOdAccess_Rw,    0u,    NULL },       /* 消费心跳条目数（空表） */
    { 0x1017u, 0u, XCanOpenOdType_Uint16,        XCanOpenOdAccess_Rw,    0u,    NULL },       /* 生产者心跳时间（ms） */
    { 0x1018u, 0u, XCanOpenOdType_Uint8,         XCanOpenOdAccess_Const, 2u,    NULL },       /* 身份对象条目数（=sub1/sub2） */
    { 0x1018u, 1u, XCanOpenOdType_Uint32,        XCanOpenOdAccess_Const, 0u,    NULL },       /* 厂商 ID */
    { 0x1018u, 2u, XCanOpenOdType_Uint32,        XCanOpenOdAccess_Const, 0u,    NULL },       /* 产品码 */
    { 0x1019u, 0u, XCanOpenOdType_Uint8,         XCanOpenOdAccess_Rw,    0u,    NULL }        /* SYNC 计数溢出值 */
};

#define XCANOPEN_CIA301_DEFAULT_COUNT \
    ((int)(sizeof(kCiA301DefaultTable) / sizeof(kCiA301DefaultTable[0])))

bool XCanOpenDictionary_addCiA301Defaults(XCanOpenDictionary* od, uint8_t nodeId)
{
    int i;
    XCanOpenOdEntry entry;

    if (!od || !od->m_entries) return false;
    if (nodeId < XCANOPEN_NODE_ID_MIN || nodeId > XCANOPEN_NODE_ID_MAX) return false;

    for (i = 0; i < XCANOPEN_CIA301_DEFAULT_COUNT; ++i) {
        XMemset(&entry, 0, sizeof(entry)); /* 栈上局部结构体入容器：先 memset */
        entry.m_index = kCiA301DefaultTable[i].m_index;
        entry.m_subIndex = kCiA301DefaultTable[i].m_subIndex;
        entry.m_type = kCiA301DefaultTable[i].m_type;
        entry.m_access = kCiA301DefaultTable[i].m_access;
        entry.m_pdoMappable = 0u; /* 通信区条目缺省不可 PDO 映射 */
        if (kCiA301DefaultTable[i].m_str) {
            /* VisibleString：拷入固定缓冲（含结尾 0；表内串长均 < 64 字节；
             * MSVC 无 strncpy 弃用警告，改 memcpy+手动截断补 0）。 */
            size_t slen = strlen(kCiA301DefaultTable[i].m_str);
            if (slen > sizeof(entry.m_str) - 1u) slen = sizeof(entry.m_str) - 1u;
            XMemcpy(entry.m_str, kCiA301DefaultTable[i].m_str, slen);
            entry.m_str[slen] = '\0';
        } else {
            entry.m_value.m_u32 = kCiA301DefaultTable[i].m_u32;
        }
        if (!XCanOpenDictionary_addEntry(od, &entry)) return false;
    }

    /* 第 16 条：0x1014 COB-ID EMCY = 0x80 + nodeId（唯一依赖 nodeId 的条目） */
    XMemset(&entry, 0, sizeof(entry));
    entry.m_index = 0x1014u;
    entry.m_subIndex = 0u;
    entry.m_type = (uint8_t)XCanOpenOdType_Uint32;
    entry.m_access = (uint8_t)XCanOpenOdAccess_Rw;
    entry.m_pdoMappable = 0u;
    entry.m_value.m_u32 = (uint32_t)XCANOPEN_COB_EMCY_BASE + (uint32_t)nodeId;
    if (!XCanOpenDictionary_addEntry(od, &entry)) return false;

    return true;
}

/******************************************************************************************
 * 查询（骨架已落地，保留口径）
 ******************************************************************************************/

int XCanOpenDictionary_entryCount(const XCanOpenDictionary* od)
{
    const XVector* entries;
    if (!od || !od->m_entries) return 0;
    entries = od->m_entries;
    return (int)XVector_size_base((const XContainer*)(const void*)entries);
}

#endif /* XCANOPEN_ON */
#endif /* XCAN_ON */
#endif /* XPROTOCOL_ON */
