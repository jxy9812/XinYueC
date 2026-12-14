/**
 * @file       XEtherCATIoModule.c
 * @brief      通用 EtherCAT IO 模块父类实现：ESI → 主站配置 → XIoData 声明表。
 * @details    本文件属于 EtherCATAdapter 层（依赖 XIoData），协议细节全部来自
 *             XEtherCATEsi（协议核心）。实现只做三件事：读 ESI、按通用规则
 *             生成块/点、把主站启动期算出的镜像偏移登记进块原生地址。
 *             不写任何厂家 SM/PDO 常量——那些只属于厂家 ESI。
 */
#include "XEtherCATIoModule.h"
#include "XEtherCATIoModule_Protected.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XINDUSTRY_CHANNEL_ON

#include "XEtherCATMaster.h"
#include "XMemory.h"
#include "XStringUtils.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* ==================== 内部辅助 ==================== */

/**
 * @brief 写一条错误文本（不改构建状态）。
 * @param self 模块。
 * @param fmt 格式串。
 * @return 恒 false，便于 `return xethercatIoError(...)`。
 */
static bool xethercatIoError(XEtherCATIoModule* self, const char* fmt, ...)
{
    va_list args;
    if (!self) return false;
    va_start(args, fmt);
    vsnprintf(self->m_error, sizeof(self->m_error), fmt, args);
    va_end(args);
    self->m_error[sizeof(self->m_error) - 1u] = '\0';
    return false;
}

/**
 * @brief 清掉一次构建的全部产物（保留错误文本；绑定记录一并清掉）。
 * @param self 模块。
 * @return 无。
 * @details build 开始与失败时都调用：失败后表不可用（m_built=0、count 归零），
 *          绝不让调用方拿到半套声明表去 mount。
 *          块原生地址的镜像偏移也在这里归零 ⇒ `m_master`/`m_slaveIndex` 必须
 *          一起清：否则 re-build 后 `master()/slaveIndex()` 仍报告已绑定、块
 *          偏移却是 0（mount 会按 0 偏移读写 0 号从站）。re-build 后须重新 bind。
 */
static void xethercatIoResetBuild(XEtherCATIoModule* self)
{
    if (!self) return;
    self->m_built = 0u;
    self->m_blockCount = 0;
    self->m_pointCount = 0;
    self->m_nextRole = 0u;
    self->m_master = NULL;
    self->m_slaveIndex = -1;
    memset(&self->m_device, 0, sizeof(self->m_device));
    memset(&self->m_setup, 0, sizeof(self->m_setup));
    memset(self->m_blocks, 0, sizeof(self->m_blocks));
    memset(self->m_points, 0, sizeof(self->m_points));
    memset(&self->m_outAddr, 0, sizeof(self->m_outAddr));
    memset(&self->m_inAddr, 0, sizeof(self->m_inAddr));
    self->m_outAddr.m_isOutput = 1u;
    self->m_inAddr.m_isOutput = 0u;
    self->m_table.m_name = NULL;
    self->m_table.m_blocks = self->m_blocks;
    self->m_table.m_blockCount = 0;
    self->m_table.m_points = self->m_points;
    self->m_table.m_pointCount = 0;
}

/**
 * @brief build 失败：先清产物，再写错误文本。
 * @param self 模块。
 * @param fmt 格式串。
 * @return 恒 false。
 */
static bool xethercatIoBuildFail(XEtherCATIoModule* self, const char* fmt, ...)
{
    va_list args;
    if (!self) return false;
    va_start(args, fmt);
    vsnprintf(self->m_error, sizeof(self->m_error), fmt, args);
    va_end(args);
    self->m_error[sizeof(self->m_error) - 1u] = '\0';
    xethercatIoResetBuild(self);
    return false;
}

/**
 * @brief 一台 ESI 设备是否匹配 identity 过滤（0 = 该字段不校验）。
 */
static bool xethercatIoMatchIdentity(const XEtherCATIoModule* self,
                                     const XEtherCATEsiDevice* device)
{
    if (!self || !device) return false;
    if (self->m_vendorFilter != 0u &&
        device->m_setup.m_vendorId != self->m_vendorFilter) return false;
    if (self->m_productFilter != 0u &&
        device->m_setup.m_productCode != self->m_productFilter) return false;
    if (self->m_revisionFilter != 0u &&
        device->m_setup.m_revisionNo != self->m_revisionFilter) return false;
    return true;
}

/** @brief 填一个无标度、网络序（ABCD）的数据描述。 */
static void xethercatIoSetDesc(XIoDataDesc* desc, XIoFormat format, uint32_t bitOffset)
{
    if (!desc) return;
    memset(desc, 0, sizeof(*desc));
    desc->m_format = (unsigned)format;
    desc->m_order = (unsigned)XIoByteOrder_ABCD;
    desc->m_scaleKind = (unsigned)XIoScale_None;
    desc->m_bitOffset = bitOffset & 0x3Fu;
    desc->m_bitLength = 0u;
}

/**
 * @brief 追加一条点声明。
 * @param self 模块（点数上限 XETHERCATIO_MAX_POINTS）。
 * @param role 语义槽号。
 * @param blockId 所在块 id。
 * @param offset 块内字节偏移。
 * @param access 读写方向。
 * @param desc 数据描述（拷贝进来）。
 * @param tag 点名（借用；NULL/空 = "点"）。
 * @return 成功 true；点数超上限或 role 越界时 false 并写 err。
 * @note  role 重复由末尾的 XIoTable_valid 统一查（错误文本同样进 m_error）。
 */
static bool xethercatIoAddPoint(XEtherCATIoModule* self, uint16_t role, uint16_t blockId,
                                uint32_t offset, XIoAccess access, const XIoDataDesc* desc,
                                const char* tag)
{
    XIoPointSpec* p;
    if (!self || !desc) return false;
    if (role >= (uint16_t)XIO_POINT_CAP) {
        return xethercatIoBuildFail(self, "点 role %u 越界（须小于 %d）",
                                    (unsigned)role, (int)XIO_POINT_CAP);
    }
    if (self->m_pointCount >= XETHERCATIO_MAX_POINTS) {
        return xethercatIoBuildFail(self, "点数超过上限 XETHERCATIO_MAX_POINTS（%d）",
                                    (int)XETHERCATIO_MAX_POINTS);
    }
    p = &self->m_points[self->m_pointCount];
    memset(p, 0, sizeof(*p));
    p->m_role = role;
    p->m_blockId = blockId;
    p->m_offset = offset;
    p->m_access = access;
    p->m_desc = *desc;
    p->m_tag = (tag && tag[0]) ? tag : "点";
    ++self->m_pointCount;
    return true;
}

/**
 * @brief 为一个 PDO 条目生成点（位展开 + 整值点）。
 * @param self 模块。
 * @param blockId 0 = 输出、1 = 输入。
 * @param ordinal 条目在所在方向 PDO 里的顺序号。
 * @param entry 条目。
 * @param blockBytes 所在块字节数。
 * @param bitOffset 输入/输出：该方向累计位偏移（进入时有效，返回时前移）。
 * @return 成功 true；位长/对齐/窗口/点数非法返回 false（err 已写）。
 * @details 先按 BitCountForEntry 生成单位点（每个占 1 位），再生成整值点；
 *          整值点 BitLen 1 用 XIO_BIT，8/16/32 用 U8/U16/U32。
 *          条目位长只支持 1/8/16/32，多字节条目必须字节对齐（与声明表自洽口径一致）。
 */
static bool xethercatIoAddEntryPoints(XEtherCATIoModule* self, uint8_t blockId,
                                      uint32_t ordinal, const XEtherCATEsiPdoEntry* entry,
                                      uint32_t blockBytes, uint32_t* bitOffset)
{
    XIoAccess access = (blockId == 0u) ? XIoAccess_Write : XIoAccess_Read;
    uint16_t bitCount;
    uint16_t role;
    uint16_t i;
    uint32_t start;

    if (!self || !entry || !bitOffset) return false;
    if (entry->m_bitLen != 1u && entry->m_bitLen != 8u &&
        entry->m_bitLen != 16u && entry->m_bitLen != 32u) {
        return xethercatIoBuildFail(self,
                                    "条目 0x%04X:%u 的位长 %u 不支持（只支持 1/8/16/32）",
                                    (unsigned)entry->m_index, (unsigned)entry->m_subIndex,
                                    (unsigned)entry->m_bitLen);
    }
    if (entry->m_bitLen > 1u && ((*bitOffset) % 8u) != 0u) {
        return xethercatIoBuildFail(self,
                                    "条目 0x%04X:%u 的位偏移 %u 未按字节对齐",
                                    (unsigned)entry->m_index, (unsigned)entry->m_subIndex,
                                    (unsigned)*bitOffset);
    }
    if ((uint64_t)*bitOffset + (uint64_t)entry->m_bitLen > (uint64_t)blockBytes * 8u) {
        return xethercatIoBuildFail(self,
                                    "条目 0x%04X:%u 的位长越过 SM 窗口（块 %u 字节）",
                                    (unsigned)entry->m_index, (unsigned)entry->m_subIndex,
                                    (unsigned)blockBytes);
    }

    start = *bitOffset;
    bitCount = XEtherCATIoModule_bitCountForEntry_base(self, blockId, ordinal, entry);
    if (bitCount > 0u && bitCount != entry->m_bitLen) {
        return xethercatIoBuildFail(self,
                                    "条目 0x%04X:%u 的位展开数 %u 与位长 %u 不符",
                                    (unsigned)entry->m_index, (unsigned)entry->m_subIndex,
                                    (unsigned)bitCount, (unsigned)entry->m_bitLen);
    }
    for (i = 0u; i < bitCount; ++i) {
        uint32_t bitPos = start + (uint32_t)i;
        XIoDataDesc desc;
        const char* name;
        role = XEtherCATIoModule_roleForEntry_base(self, blockId, ordinal, entry,
                                                   (int16_t)i);
        if (role == 0xFFFFu) continue;
        if ((uint64_t)bitPos >= (uint64_t)blockBytes * 8u) {
            return xethercatIoBuildFail(self,
                                        "条目 0x%04X:%u 的第 %u 位越过 SM 窗口",
                                        (unsigned)entry->m_index, (unsigned)entry->m_subIndex,
                                        (unsigned)i);
        }
        /* Bit 描述的 m_bitOffset 是「宿主字节内位号」（0~7），不是绝对位偏移。 */
        xethercatIoSetDesc(&desc, XIoFormat_Bit, bitPos % 8u);
        name = XEtherCATIoModule_pointNameForEntry_base(self, blockId, ordinal, entry,
                                                        (int16_t)i, role);
        if (!xethercatIoAddPoint(self, role, blockId, bitPos / 8u, access, &desc,
                                 (name && name[0]) ? name : entry->m_name)) {
            return false;
        }
    }

    role = XEtherCATIoModule_roleForEntry_base(self, blockId, ordinal, entry, -1);
    if (role != 0xFFFFu) {
        XIoDataDesc desc;
        XIoFormat format;
        const char* name;
        if (entry->m_bitLen == 1u) {
            xethercatIoSetDesc(&desc, XIoFormat_Bit, start % 8u);
        } else {
            format = (entry->m_bitLen == 8u) ? XIoFormat_U8 :
                     (entry->m_bitLen == 16u) ? XIoFormat_U16 : XIoFormat_U32;
            xethercatIoSetDesc(&desc, format, 0u);
        }
        name = XEtherCATIoModule_pointNameForEntry_base(self, blockId, ordinal, entry,
                                                        -1, role);
        if (!xethercatIoAddPoint(self, role, blockId, start / 8u, access, &desc,
                                 (name && name[0]) ? name : entry->m_name)) {
            return false;
        }
    }

    *bitOffset = start + (uint32_t)entry->m_bitLen;
    return true;
}

/* ==================== 虚槽缺省实现 ==================== */

/** @brief EsiText 缺省：返回 setEsiText 设置的借用文本。 */
static const char* VXEtherCATIoModule_esiText(const XEtherCATIoModule* self)
{
    if (!self) return NULL;
    return self->m_esiText;
}

/**
 * @brief RoleForEntry 缺省：整值点按「先输出、后输入」全局顺序分配 0,1,2…。
 * @note  位点默认跳过（父类 BitCountForEntry 缺省 0，正常不会走到这里）；
 *        计数器是成员，每次 build 复位（见 xethercatIoResetBuild）。
 */
static uint16_t VXEtherCATIoModule_roleForEntry(const XEtherCATIoModule* self,
                                                uint8_t blockId, uint32_t ordinal,
                                                const XEtherCATEsiPdoEntry* entry,
                                                int16_t bitIndex)
{
    XEtherCATIoModule* io = (XEtherCATIoModule*)self;
    (void)blockId; (void)ordinal; (void)entry;
    if (!io || bitIndex >= 0) return 0xFFFFu;
    return io->m_nextRole++;
}

/** @brief PointNameForEntry 缺省：ESI 条目的 `<Name>`（借用）。 */
static const char* VXEtherCATIoModule_pointName(const XEtherCATIoModule* self,
                                                uint8_t blockId, uint32_t ordinal,
                                                const XEtherCATEsiPdoEntry* entry,
                                                int16_t bitIndex, uint16_t role)
{
    (void)self; (void)blockId; (void)ordinal; (void)bitIndex; (void)role;
    return entry ? entry->m_name : NULL;
}

/** @brief BitCountForEntry 缺省：不展开（每条目一个整值点）。 */
static uint16_t VXEtherCATIoModule_bitCount(const XEtherCATIoModule* self,
                                            uint8_t blockId, uint32_t ordinal,
                                            const XEtherCATEsiPdoEntry* entry)
{
    (void)self; (void)blockId; (void)ordinal; (void)entry;
    return 0u;
}

static void VXEtherCATIoModule_deinit(XObject* obj)
{
    XClass_Deinit_Parent(XObject, obj);
}

/* ==================== 类四件套 ==================== */

XVtable* XEtherCATIoModule_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XEtherCATIoModule)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXEtherCATIoModule_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXEtherCATIoModule_EsiText, VXEtherCATIoModule_esiText);
    XVTABLE_OVERLOAD_DEFAULT(EXEtherCATIoModule_RoleForEntry, VXEtherCATIoModule_roleForEntry);
    XVTABLE_OVERLOAD_DEFAULT(EXEtherCATIoModule_PointNameForEntry, VXEtherCATIoModule_pointName);
    XVTABLE_OVERLOAD_DEFAULT(EXEtherCATIoModule_BitCountForEntry, VXEtherCATIoModule_bitCount);
    XCLASS_SHOW_SIZE_DEFAULT(XEtherCATIoModule);
    return XVTABLE_DEFAULT;
}

void XEtherCATIoModule_init(XEtherCATIoModule* self)
{
    if (!self) return;
    memset(self, 0, sizeof(*self));
    XObject_init((XObject*)self);
    XClassGetVtable(self) = XEtherCATIoModule_class_init();
    self->m_slaveIndex = -1;
    self->m_inputPeriodMs = 4u;
    self->m_esiDcEnabled = 1u;
    self->m_table.m_name = NULL;
    self->m_table.m_blocks = self->m_blocks;
    self->m_table.m_blockCount = 0;
    self->m_table.m_points = self->m_points;
    self->m_table.m_pointCount = 0;
}

XEtherCATIoModule* XEtherCATIoModule_create(void)
{
    XEtherCATIoModule* self = (XEtherCATIoModule*)XMemory_calloc(
        1, sizeof(XEtherCATIoModule), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XEtherCATIoModule_init(self);
    Set_Class_Memory((XObject*)self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap((XObject*)self, 1);
    return self;
}

void XEtherCATIoModule_deinit(XEtherCATIoModule* self)
{
    if (!self) return;
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

/* ==================== 配置 ==================== */

bool XEtherCATIoModule_setEsiPath(XEtherCATIoModule* self, const char* path)
{
    size_t cap;
    if (!self) return false;
    cap = sizeof(self->m_esiPath);
    if (!path || !path[0]) {
        self->m_esiPath[0] = '\0';
        return true;
    }
    if (strlen(path) >= cap) {
        (void)xethercatIoError(self, "ESI 路径过长（上限 %u 字节）", (unsigned)(cap - 1u));
        return false;
    }
    XStrncpy(self->m_esiPath, path, cap - 1u);
    self->m_esiPath[cap - 1u] = '\0';
    return true;
}

void XEtherCATIoModule_setEsiText(XEtherCATIoModule* self, const char* text)
{
    if (!self) return;
    self->m_esiText = (text && text[0]) ? text : NULL;
}

void XEtherCATIoModule_setIdentityFilter(XEtherCATIoModule* self,
                                         uint32_t vendorId, uint32_t productCode,
                                         uint32_t revisionNo)
{
    if (!self) return;
    self->m_vendorFilter = vendorId;
    self->m_productFilter = productCode;
    self->m_revisionFilter = revisionNo;
}

void XEtherCATIoModule_setInputPeriodMs(XEtherCATIoModule* self, uint32_t periodMs)
{
    if (!self) return;
    self->m_inputPeriodMs = periodMs;
}

void XEtherCATIoModule_setEsiDcEnabled(XEtherCATIoModule* self, bool enabled)
{
    if (!self) return;
    self->m_esiDcEnabled = enabled ? 1u : 0u;
}

/* ==================== 构建 ==================== */

bool XEtherCATIoModule_build(XEtherCATIoModule* self)
{
    XEtherCATEsiDevice devices[XETHERCAT_MAX_SLAVES];
    char err[128];
    const char* text;
    int count = 0;
    int i;
    bool found = false;
    uint32_t outBitOffset = 0u;
    uint32_t inBitOffset = 0u;

    if (!self) return false;
    self->m_error[0] = '\0';
    xethercatIoResetBuild(self);

    /* 1) ESI 来源优先级：文件路径 > setEsiText > 子类 EsiText 虚槽。 */
    memset(devices, 0, sizeof(devices));
    err[0] = '\0';
    if (self->m_esiPath[0]) {
        count = XEtherCATEsi_loadFile(self->m_esiPath, devices, XETHERCAT_MAX_SLAVES,
                                      err, (uint32_t)sizeof(err));
    } else {
        text = self->m_esiText;
        if (!text || !text[0]) text = XEtherCATIoModule_esiText_base(self);
        if (!text || !text[0]) {
            return xethercatIoBuildFail(
                self, "未配置 ESI 文本（setEsiText/setEsiPath/子类 EsiText 均为空）");
        }
        count = XEtherCATEsi_loadText(text, devices, XETHERCAT_MAX_SLAVES,
                                      err, (uint32_t)sizeof(err));
    }
    if (count <= 0) {
        return xethercatIoBuildFail(self, "ESI 读取失败：%s",
                                    err[0] ? err : "未知原因");
    }

    /* 2) 按 identity 选设备（0 = 该字段不校验）。 */
    for (i = 0; i < count; ++i) {
        if (xethercatIoMatchIdentity(self, &devices[i])) {
            self->m_device = devices[i];
            found = true;
            break;
        }
    }
    if (!found) {
        return xethercatIoBuildFail(
            self, "ESI 中找不到 identity 匹配的设备（vendor=0x%08X product=0x%08X revision=0x%08X）",
            (unsigned)self->m_vendorFilter, (unsigned)self->m_productFilter,
            (unsigned)self->m_revisionFilter);
    }

    /* 3) 生成主站配置（含 PDO 声明）。 */
    if (!XEtherCATEsi_fillSetup(&self->m_device, &self->m_setup)) {
        return xethercatIoBuildFail(self, "由 ESI 设备生成主站配置失败");
    }
    if (!self->m_esiDcEnabled) {
        /* 旧手工配置口径：不自动开同步（AssignActivate/周期三字段清 0）。 */
        self->m_setup.m_dcAssignActivate = 0u;
        self->m_setup.m_dcCycle0Ns = 0u;
        self->m_setup.m_dcCycle1Ns = 0u;
    }

    /* 4) fail-closed：多 PDO 与「有 PDO 但过程数据长度为 0」。 */
    if (self->m_device.m_rxPdoElements > 1u || self->m_device.m_txPdoElements > 1u) {
        return xethercatIoBuildFail(self,
                                    "多 PDO 需显式声明（输出 %u 个 / 输入 %u 个）",
                                    (unsigned)self->m_device.m_rxPdoElements,
                                    (unsigned)self->m_device.m_txPdoElements);
    }
    if (self->m_device.m_rxPdoElements > 0u && self->m_setup.m_outputLen == 0u) {
        return xethercatIoBuildFail(self, "方向 输出 过程数据长度为 0，本模块不支持");
    }
    if (self->m_device.m_txPdoElements > 0u && self->m_setup.m_inputLen == 0u) {
        return xethercatIoBuildFail(self, "方向 输入 过程数据长度为 0，本模块不支持");
    }

    /* 5) 块：byteLen 为 0 的方向不生成块（输入-only/输出-only 是合法形态）。 */
    if (self->m_setup.m_outputLen > 0u) {
        XIoBlockSpec* b = &self->m_blocks[self->m_blockCount];
        memset(b, 0, sizeof(*b));
        b->m_id = 0u;
        b->m_name = "outputs";
        b->m_byteLen = self->m_setup.m_outputLen;
        b->m_periodMs = 0u;                 /* 只写命令区：不周期采集。 */
        b->m_staleMs = 0u;
        self->m_outAddr.m_offset = 0u;
        self->m_outAddr.m_byteLen = self->m_setup.m_outputLen;
        self->m_outAddr.m_isOutput = 1u;
        b->m_native = &self->m_outAddr;
        ++self->m_blockCount;
    }
    if (self->m_setup.m_inputLen > 0u) {
        XIoBlockSpec* b = &self->m_blocks[self->m_blockCount];
        memset(b, 0, sizeof(*b));
        b->m_id = 1u;
        b->m_name = "inputs";
        b->m_byteLen = self->m_setup.m_inputLen;
        b->m_periodMs = self->m_inputPeriodMs;
        b->m_staleMs = 0u;
        self->m_inAddr.m_offset = 0u;
        self->m_inAddr.m_byteLen = self->m_setup.m_inputLen;
        self->m_inAddr.m_isOutput = 0u;
        b->m_native = &self->m_inAddr;
        ++self->m_blockCount;
    }

    /* 6) 点：先输出条目、后输入条目，位偏移各方向从 0 累计。 */
    if (self->m_setup.m_outputLen > 0u) {
        for (i = 0; i < (int)self->m_device.m_rxPdo.m_entryCount; ++i) {
            if (!xethercatIoAddEntryPoints(self, 0u, (uint32_t)i,
                                           &self->m_device.m_rxPdo.m_entries[i],
                                           self->m_setup.m_outputLen, &outBitOffset))
                return false;
        }
    }
    if (self->m_setup.m_inputLen > 0u) {
        for (i = 0; i < (int)self->m_device.m_txPdo.m_entryCount; ++i) {
            if (!xethercatIoAddEntryPoints(self, 1u, (uint32_t)i,
                                           &self->m_device.m_txPdo.m_entries[i],
                                           self->m_setup.m_inputLen, &inBitOffset))
                return false;
        }
    }

    /* 7) 声明表落地并自检。 */
    self->m_table.m_name = self->m_device.m_name[0] ? self->m_device.m_name : "IO module";
    self->m_table.m_blocks = self->m_blocks;
    self->m_table.m_blockCount = self->m_blockCount;
    self->m_table.m_points = self->m_points;
    self->m_table.m_pointCount = self->m_pointCount;
    if (!XIoTable_valid(&self->m_table, self->m_error, (uint32_t)sizeof(self->m_error))) {
        xethercatIoResetBuild(self);
        return false;
    }
    self->m_built = 1u;
    return true;
}

/* ==================== 绑定 ==================== */

bool XEtherCATIoModule_bind(XEtherCATIoModule* self, struct XEtherCATMaster* master,
                            int slaveIndex)
{
    XEtherCATSlaveInfo info;
    XEtherCATMasterState state;
    if (!self || !master) {
        return xethercatIoError(self, "绑定参数非法（模块或主站为空）");
    }
    if (slaveIndex < 0) {
        return xethercatIoError(self, "从站下标 %d 非法", slaveIndex);
    }
    if (!self->m_built) {
        return xethercatIoError(self, "模块尚未 build，不能绑定主站");
    }
    /* 布局要等 start 期第一轮配置完成才计算；m_slaveCount 在扫描阶段就非 0，
     * 只看 slaveInfo 会在「已发现从站、布局未计算」窗口拿到 0 偏移——订正 2
     * 明确禁止静默保留 0。 */
    if (!XEtherCATMaster_layoutReady(master)) {
        return xethercatIoError(self,
                                "主站布局尚未计算（须 start 并完成第一轮配置），无法填镜像偏移");
    }
    /* stop 不清 slaveCount/layoutReady/offsets ⇒ 对已停主站 bind 会拿上一轮
     * 陈旧偏移静默成功；Idle/Stopped/Stopping/Error 一律拒绝（须重新 start）。 */
    state = XEtherCATMaster_state(master);
    if (state == XEtherCATMasterState_Idle || state == XEtherCATMasterState_Stopped ||
        state == XEtherCATMasterState_Stopping || state == XEtherCATMasterState_Error) {
        return xethercatIoError(self, "主站未在运行（状态 %d），无法填镜像偏移",
                                (int)state);
    }
    memset(&info, 0, sizeof(info));
    if (!XEtherCATMaster_slaveInfo(master, slaveIndex, &info)) {
        return xethercatIoError(self,
                                "主站尚未发现从站 %d，无法填镜像偏移", slaveIndex);
    }
    /* 一致性守卫：偏移是按「主站当前生效的配置」算的；与本模块 setup 的长度
     * 对不上说明绑错了从站/主站配置不是本模块那份，不能把错误偏移挂进块。 */
    if (info.m_outputBytes != self->m_setup.m_outputLen ||
        info.m_inputBytes != self->m_setup.m_inputLen) {
        return xethercatIoError(self,
                                "从站 %d 的过程数据长度与模块配置不符"
                                "（输出 %u/%u、输入 %u/%u）",
                                slaveIndex,
                                (unsigned)info.m_outputBytes,
                                (unsigned)self->m_setup.m_outputLen,
                                (unsigned)info.m_inputBytes,
                                (unsigned)self->m_setup.m_inputLen);
    }
    self->m_master = master;
    self->m_slaveIndex = slaveIndex;
    self->m_outAddr.m_offset = info.m_outputOffset;
    self->m_inAddr.m_offset = info.m_inputOffset;
    self->m_error[0] = '\0';
    return true;
}

/* ==================== 查询 ==================== */

const XEtherCATSlaveSetup* XEtherCATIoModule_setup(const XEtherCATIoModule* self)
{
    return self ? &self->m_setup : NULL;
}

const XIoTable* XEtherCATIoModule_table(const XEtherCATIoModule* self)
{
    return self ? &self->m_table : NULL;
}

const XEtherCATEsiDevice* XEtherCATIoModule_device(const XEtherCATIoModule* self)
{
    return self ? &self->m_device : NULL;
}

struct XEtherCATMaster* XEtherCATIoModule_master(const XEtherCATIoModule* self)
{
    return self ? self->m_master : NULL;
}

int XEtherCATIoModule_slaveIndex(const XEtherCATIoModule* self)
{
    return self ? self->m_slaveIndex : -1;
}

const char* XEtherCATIoModule_errorText(const XEtherCATIoModule* self)
{
    return self ? self->m_error : "";
}

bool XEtherCATIoModule_isBuilt(const XEtherCATIoModule* self)
{
    return self && self->m_built != 0u;
}

/* ==================== 虚槽分派 ==================== */

const char* XEtherCATIoModule_esiText_base(const XEtherCATIoModule* self)
{
    XEtherCATIoModule* io;
    if (!self) return NULL;
    io = (XEtherCATIoModule*)self;   /* 虚槽只读；显式去 const 供宏取虚表。 */
    return XClassGetVirtualFunc(io, EXEtherCATIoModule_EsiText,
                                XEtherCATIoModuleEsiTextFn)(io);
}

uint16_t XEtherCATIoModule_roleForEntry_base(const XEtherCATIoModule* self,
                                             uint8_t blockId, uint32_t ordinal,
                                             const XEtherCATEsiPdoEntry* entry,
                                             int16_t bitIndex)
{
    XEtherCATIoModule* io;
    if (!self) return 0xFFFFu;
    io = (XEtherCATIoModule*)self;
    return XClassGetVirtualFunc(io, EXEtherCATIoModule_RoleForEntry,
                                XEtherCATIoModuleRoleForEntryFn)(io, blockId, ordinal,
                                                                 entry, bitIndex);
}

const char* XEtherCATIoModule_pointNameForEntry_base(const XEtherCATIoModule* self,
                                                     uint8_t blockId, uint32_t ordinal,
                                                     const XEtherCATEsiPdoEntry* entry,
                                                     int16_t bitIndex, uint16_t role)
{
    XEtherCATIoModule* io;
    if (!self) return NULL;
    io = (XEtherCATIoModule*)self;
    return XClassGetVirtualFunc(io, EXEtherCATIoModule_PointNameForEntry,
                                XEtherCATIoModulePointNameFn)(io, blockId, ordinal,
                                                               entry, bitIndex, role);
}

uint16_t XEtherCATIoModule_bitCountForEntry_base(const XEtherCATIoModule* self,
                                                 uint8_t blockId, uint32_t ordinal,
                                                 const XEtherCATEsiPdoEntry* entry)
{
    XEtherCATIoModule* io;
    if (!self) return 0u;
    io = (XEtherCATIoModule*)self;
    return XClassGetVirtualFunc(io, EXEtherCATIoModule_BitCountForEntry,
                                XEtherCATIoModuleBitCountForEntryFn)(io, blockId, ordinal,
                                                                     entry);
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XINDUSTRY_CHANNEL_ON */
