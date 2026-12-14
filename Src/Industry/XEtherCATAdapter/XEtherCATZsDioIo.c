/**
 * @file       XEtherCATZsDioIo.c
 * @brief      中盛 ZS-DIO-R-5A-8-ETHERCAT IO 模块子类实现。
 * @details    内置厂家 ESI（RxPdo 0x1A00、TxPdo 0x1600、SM 0x1000/0x1080/
 *             0x1100/0x1180、DC AssignActivate #x300）与 28 点语义；主站配置与
 *             声明表由父类从本 ESI 自动生成。
 */
#include "XEtherCATZsDioIo.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XINDUSTRY_CHANNEL_ON

#include "XMemory.h"
#include <string.h>

/* ==================== 内置厂家 ESI ==================== */

/**
 * @brief 厂家 ESI 文本（与回归夹具 s_zsDioEsi 同内容）。
 * @note  只在这里维护一份；测试用 `XEtherCATZsDioIo_esiText()` 取同一份比对。
 */
static const char s_zsDioEsiText[] =
    "<?xml version=\"1.0\"?>"
    "<EtherCATInfo Version=\"1.2\">"
    "  <Vendor><Id>#x00000b95</Id><Name>ZHONGSHENGKEJI</Name></Vendor>"
    "  <Descriptions><Devices>"
    "    <Device Physics=\"YY\">"
    "      <Type ProductCode=\"#x00000008\" RevisionNo=\"#x00000001\">ZS-DIO-R-5A-8-ETHERCAT</Type>"
    "      <Sm DefaultSize=\"128\" StartAddress=\"#x1000\" ControlByte=\"#x26\" Enable=\"1\">MBoxOut</Sm>"
    "      <Sm DefaultSize=\"128\" StartAddress=\"#x1080\" ControlByte=\"#x22\" Enable=\"1\">MBoxIn</Sm>"
    "      <Sm DefaultSize=\"2\" StartAddress=\"#x1100\" ControlByte=\"#x24\" Enable=\"1\">Outputs</Sm>"
    "      <Sm DefaultSize=\"2\" StartAddress=\"#x1180\" ControlByte=\"#x20\" Enable=\"1\">Inputs</Sm>"
    "      <RxPdo Sm=\"2\"><Index>#x1a00</Index><Name>Outputs</Name>"
    "        <Entry><Index>#x7000</Index><SubIndex>1</SubIndex><BitLen>8</BitLen><Name>Relay output</Name></Entry>"
    "        <Entry><Index>#x7000</Index><SubIndex>2</SubIndex><BitLen>8</BitLen><Name>Linking</Name></Entry>"
    "      </RxPdo>"
    "      <TxPdo Sm=\"3\"><Index>#x1600</Index><Name>Inputs</Name>"
    "        <Entry><Index>#x6000</Index><SubIndex>1</SubIndex><BitLen>8</BitLen><Name>Digital input</Name></Entry>"
    "        <Entry><Index>#x0</Index><SubIndex>0</SubIndex><BitLen>8</BitLen><Name>Test input</Name></Entry>"
    "      </TxPdo>"
    "      <Mailbox><CoE/></Mailbox>"
    "      <Dc><OpMode><Name>DcSync</Name><AssignActivate>#x300</AssignActivate></OpMode></Dc>"
    "    </Device>"
    "  </Devices></Descriptions>"
    "</EtherCATInfo>";

/* ==================== 点语义 ==================== */

static const char* const s_relayNames[8] = {
    "继电器1", "继电器2", "继电器3", "继电器4",
    "继电器5", "继电器6", "继电器7", "继电器8"
};

static const char* const s_linkNames[8] = {
    "联动1", "联动2", "联动3", "联动4",
    "联动5", "联动6", "联动7", "联动8"
};

static const char* const s_inputNames[8] = {
    "DI1", "DI2", "DI3", "DI4", "DI5", "DI6", "DI7", "DI8"
};

/** @brief 条目是否匹配（index/subIndex）。 */
static bool zsdioIsEntry(const XEtherCATEsiPdoEntry* entry, uint16_t index, uint8_t subIndex)
{
    return entry && entry->m_index == index && entry->m_subIndex == subIndex;
}

/** @brief EsiText 虚槽：内置厂家 ESI。 */
static const char* VXEtherCATZsDioIo_esiText(const XEtherCATIoModule* self)
{
    (void)self;
    return s_zsDioEsiText;
}

/**
 * @brief BitCountForEntry：三个 8 位位图条目展开成 8 个单位点；Test input 不展开。
 */
static uint16_t VXEtherCATZsDioIo_bitCount(const XEtherCATIoModule* self, uint8_t blockId,
                                            uint32_t ordinal, const XEtherCATEsiPdoEntry* entry)
{
    (void)self; (void)ordinal;
    if (blockId == 0u &&
        (zsdioIsEntry(entry, 0x7000u, 1u) || zsdioIsEntry(entry, 0x7000u, 2u)))
        return 8u;
    if (blockId == 1u && zsdioIsEntry(entry, 0x6000u, 1u))
        return 8u;
    return 0u;
}

/**
 * @brief RoleForEntry：位点 role = 组基址 + bitIndex；整值点 = 25/26/27/28。
 * @note  其它条目返回 0xFFFF（跳过）：本型号的 28 点表不随未知 ESI 条目漂移。
 */
static uint16_t VXEtherCATZsDioIo_roleForEntry(const XEtherCATIoModule* self,
                                               uint8_t blockId, uint32_t ordinal,
                                               const XEtherCATEsiPdoEntry* entry,
                                               int16_t bitIndex)
{
    (void)self; (void)ordinal;
    if (blockId == 0u && zsdioIsEntry(entry, 0x7000u, 1u))
        return (bitIndex >= 0) ? XETHERCAT_ZSDIO_ROLE_RELAY((uint16_t)bitIndex)
                               : (uint16_t)XETHERCAT_ZSDIO_ROLE_RELAY_MASK;
    if (blockId == 0u && zsdioIsEntry(entry, 0x7000u, 2u))
        return (bitIndex >= 0) ? XETHERCAT_ZSDIO_ROLE_LINK((uint16_t)bitIndex)
                               : (uint16_t)XETHERCAT_ZSDIO_ROLE_LINK_MASK;
    if (blockId == 1u && zsdioIsEntry(entry, 0x6000u, 1u))
        return (bitIndex >= 0) ? XETHERCAT_ZSDIO_ROLE_INPUT((uint16_t)bitIndex)
                               : (uint16_t)XETHERCAT_ZSDIO_ROLE_INPUT_MASK;
    if (blockId == 1u && zsdioIsEntry(entry, 0x0000u, 0u) && bitIndex < 0)
        return (uint16_t)XETHERCAT_ZSDIO_ROLE_TEST_INPUT;
    return 0xFFFFu;
}

/**
 * @brief PointNameForEntry：位点用中文名（继电器1…/联动1…/DI1…），整值点用
 *        与旧声明表逐字一致的名字（含「Test input（占位）」）。
 */
static const char* VXEtherCATZsDioIo_pointName(const XEtherCATIoModule* self,
                                               uint8_t blockId, uint32_t ordinal,
                                               const XEtherCATEsiPdoEntry* entry,
                                               int16_t bitIndex, uint16_t role)
{
    (void)self; (void)ordinal; (void)role;
    if (blockId == 0u && zsdioIsEntry(entry, 0x7000u, 1u)) {
        if (bitIndex >= 0 && bitIndex < 8) return s_relayNames[bitIndex];
        return "继电器位图";
    }
    if (blockId == 0u && zsdioIsEntry(entry, 0x7000u, 2u)) {
        if (bitIndex >= 0 && bitIndex < 8) return s_linkNames[bitIndex];
        return "联动位图";
    }
    if (blockId == 1u && zsdioIsEntry(entry, 0x6000u, 1u)) {
        if (bitIndex >= 0 && bitIndex < 8) return s_inputNames[bitIndex];
        return "DI位图";
    }
    if (blockId == 1u && zsdioIsEntry(entry, 0x0000u, 0u))
        return "Test input（占位）";
    return NULL;
}

static void VXEtherCATZsDioIo_deinit(XObject* obj)
{
    XClass_Deinit_Parent(XEtherCATIoModule, (XEtherCATIoModule*)obj);
}

/* ==================== 类四件套 ==================== */

XVtable* XEtherCATZsDioIo_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XEtherCATZsDioIo)
    XVTABLE_INHERIT_XCLASS(XEtherCATIoModule);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXEtherCATZsDioIo_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXEtherCATIoModule_EsiText, VXEtherCATZsDioIo_esiText);
    XVTABLE_OVERLOAD_DEFAULT(EXEtherCATIoModule_RoleForEntry, VXEtherCATZsDioIo_roleForEntry);
    XVTABLE_OVERLOAD_DEFAULT(EXEtherCATIoModule_PointNameForEntry,
                             VXEtherCATZsDioIo_pointName);
    XVTABLE_OVERLOAD_DEFAULT(EXEtherCATIoModule_BitCountForEntry, VXEtherCATZsDioIo_bitCount);
    XCLASS_SHOW_SIZE_DEFAULT(XEtherCATZsDioIo);
    return XVTABLE_DEFAULT;
}

void XEtherCATZsDioIo_init(XEtherCATZsDioIo* self)
{
    if (!self) return;
    XEtherCATIoModule_init(&self->m_base);
    XClassGetVtable(self) = XEtherCATZsDioIo_class_init();
}

XEtherCATZsDioIo* XEtherCATZsDioIo_create(void)
{
    XEtherCATZsDioIo* self = (XEtherCATZsDioIo*)XMemory_calloc(
        1, sizeof(XEtherCATZsDioIo), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XEtherCATZsDioIo_init(self);
    Set_Class_Memory((XObject*)self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap((XObject*)self, 1);
    return self;
}

void XEtherCATZsDioIo_deinit(XEtherCATZsDioIo* self)
{
    if (!self) return;
    XClass_Deinit_Parent(XEtherCATIoModule, (XEtherCATIoModule*)self);
}

const char* XEtherCATZsDioIo_esiText(void)
{
    return s_zsDioEsiText;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XINDUSTRY_CHANNEL_ON */
