/**
 * @file       XEtherCATEsi.c
 * @brief      EtherCAT ESI XML 解析与主站自动配置实现。
 */
#include "XEtherCATEsi.h"
#include "XEtherCATMaster.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_ESI_ON

#include "XXmlStreamReader.h"
#include "XFile.h"
#include "XString.h"
#include "XStringUtils.h"
#include "XMemory.h"
#include "XPrintf.h"
#include <string.h>
#include <stdlib.h>

/* ==================== 内部上下文 ==================== */

#define XETHERCAT_ESI_MAX_SM 8

typedef struct XEtherCATEsiSm {
    char m_name[20];
    uint16_t m_start;
    uint16_t m_size;
    uint8_t m_ctrl;
    uint8_t m_enable;
} XEtherCATEsiSm;

typedef struct XEtherCATEsiCtx {
    XEtherCATEsiDevice* m_devices;
    int m_cap;
    int m_count;
    uint32_t m_vendorId;
    char* m_err;
    uint32_t m_errCap;
    bool m_ok;
} XEtherCATEsiCtx;

static void esiSetError(XEtherCATEsiCtx* ctx, const char* text)
{
    if (!ctx || !ctx->m_ok) return;
    ctx->m_ok = false;
    if (ctx->m_err && ctx->m_errCap > 0u) {
        size_t n = text ? strlen(text) : 0u;
        if (n >= ctx->m_errCap) n = ctx->m_errCap - 1u;
        if (text) memcpy(ctx->m_err, text, n);
        ctx->m_err[n] = '\0';
    }
}

/* ==================== 文本/属性/数值助手 ==================== */

static bool esiNameIs(const XXmlStreamReader* reader, const char* name)
{
    const XString* s;
    if (!reader || !name) return false;
    s = XXmlStreamReader_name(reader);
    return s && XString_equals_utf8(s, name, XChar_CaseSensitive);
}

static const XString* esiAttr(const XXmlStreamReader* reader, const char* name)
{
    const XXmlStreamAttributes* attrs;
    XString* key;
    const XString* value;
    if (!reader || !name) return NULL;
    attrs = XXmlStreamReader_attributes(reader);
    if (!attrs) return NULL;
    key = XString_create_utf8(name);
    if (!key) return NULL;
    value = XXmlStreamAttributes_value(attrs, key);
    XClassDelete(key);
    return value;
}

static bool esiParseU32(const XString* s, uint32_t* out)
{
    const char* p;
    char* end = NULL;
    unsigned long v;
    if (!s || !out) return false;
    p = XString_toUtf8(s);
    if (!p || !p[0]) return false;
    if (p[0] == '#') {
        if (p[1] == 'x' || p[1] == 'X') v = strtoul(p + 2, &end, 16);
        else v = strtoul(p + 1, &end, 10);
    } else if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        v = strtoul(p + 2, &end, 16);
    } else {
        v = strtoul(p, &end, 10);
    }
    if (!end || end == p) return false;
    *out = (uint32_t)v;
    return true;
}

static bool esiAttrU32(const XXmlStreamReader* reader, const char* name, uint32_t* out)
{
    return esiParseU32(esiAttr(reader, name), out);
}

static void esiCopyName(char* dst, uint32_t cap, const XString* src)
{
    const char* p;
    size_t n;
    if (!dst || cap == 0u) return;
    dst[0] = '\0';
    if (!src) return;
    p = XString_toUtf8(src);
    if (!p) return;
    n = strlen(p);
    if (n >= cap) n = cap - 1u;
    memcpy(dst, p, n);
    dst[n] = '\0';
}

/* ==================== PDO 解析 ==================== */

static void esiParseEntry(XEtherCATEsiCtx* ctx, XXmlStreamReader* reader, XEtherCATEsiPdo* pdo)
{
    XEtherCATEsiPdoEntry entry;
    uint32_t v;

    memset(&entry, 0, sizeof(entry));
    while (XXmlStreamReader_readNextStartElement(reader)) {
        if (esiNameIs(reader, "Index")) {
            const XString* t = XXmlStreamReader_readElementText(
                reader, XXmlStream_ReadElementTextBehaviour_ErrorOnUnexpectedElement);
            if (esiParseU32(t, &v)) entry.m_index = (uint16_t)v;
        } else if (esiNameIs(reader, "SubIndex")) {
            const XString* t = XXmlStreamReader_readElementText(
                reader, XXmlStream_ReadElementTextBehaviour_ErrorOnUnexpectedElement);
            if (esiParseU32(t, &v)) entry.m_subIndex = (uint8_t)v;
        } else if (esiNameIs(reader, "BitLen")) {
            const XString* t = XXmlStreamReader_readElementText(
                reader, XXmlStream_ReadElementTextBehaviour_ErrorOnUnexpectedElement);
            if (esiParseU32(t, &v)) entry.m_bitLen = (uint8_t)(v > 255u ? 255u : v);
        } else if (esiNameIs(reader, "Name")) {
            const XString* t = XXmlStreamReader_readElementText(
                reader, XXmlStream_ReadElementTextBehaviour_ErrorOnUnexpectedElement);
            esiCopyName(entry.m_name, (uint32_t)sizeof(entry.m_name), t);
        } else {
            XXmlStreamReader_skipCurrentElement(reader);
        }
    }
    if (entry.m_bitLen == 0u) return;
    if (pdo->m_entryCount < XETHERCAT_ESI_MAX_PDO_ENTRIES) {
        pdo->m_entries[pdo->m_entryCount] = entry;
        ++pdo->m_entryCount;
        pdo->m_bits = (uint16_t)(pdo->m_bits + entry.m_bitLen);
    } else {
        esiSetError(ctx, "PDO 条目数超过 XETHERCAT_ESI_MAX_PDO_ENTRIES");
    }
}

static void esiParsePdo(XEtherCATEsiCtx* ctx, XXmlStreamReader* reader, XEtherCATEsiPdo* pdo)
{
    uint32_t v;

    memset(pdo, 0, sizeof(*pdo));
    pdo->m_sm = 0xFFu;
    if (esiAttrU32(reader, "Sm", &v))
        pdo->m_sm = (uint8_t)v;

    while (XXmlStreamReader_readNextStartElement(reader)) {
        if (esiNameIs(reader, "Index")) {
            const XString* t = XXmlStreamReader_readElementText(
                reader, XXmlStream_ReadElementTextBehaviour_ErrorOnUnexpectedElement);
            if (esiParseU32(t, &v)) pdo->m_index = (uint16_t)v;
        } else if (esiNameIs(reader, "Entry")) {
            esiParseEntry(ctx, reader, pdo);
        } else if (esiNameIs(reader, "Name")) {
            const XString* t = XXmlStreamReader_readElementText(
                reader, XXmlStream_ReadElementTextBehaviour_ErrorOnUnexpectedElement);
            esiCopyName(pdo->m_name, (uint32_t)sizeof(pdo->m_name), t);
        } else {
            XXmlStreamReader_skipCurrentElement(reader);
        }
    }
}

/* ==================== Device / SM / Type ==================== */

static void esiParseType(XEtherCATEsiCtx* ctx, XXmlStreamReader* reader, XEtherCATEsiDevice* dev)
{
    uint32_t v;
    const XString* text;

    if (esiAttrU32(reader, "ProductCode", &v))
        dev->m_setup.m_productCode = v;
    if (esiAttrU32(reader, "RevisionNo", &v))
        dev->m_setup.m_revisionNo = v;
    text = XXmlStreamReader_readElementText(
        reader, XXmlStream_ReadElementTextBehaviour_ErrorOnUnexpectedElement);
    esiCopyName(dev->m_name, (uint32_t)sizeof(dev->m_name), text);
    (void)ctx;
}

static void esiParseSm(XEtherCATEsiCtx* ctx, XXmlStreamReader* reader,
                       XEtherCATEsiDevice* dev, XEtherCATEsiSm* sms, int* smCount)
{
    XEtherCATEsiSm* sm;
    uint32_t v;
    const XString* text;

    if (*smCount >= XETHERCAT_ESI_MAX_SM) {
        esiSetError(ctx, "SM 数超过 XETHERCAT_ESI_MAX_SM");
        XXmlStreamReader_skipCurrentElement(reader);
        return;
    }
    sm = &sms[*smCount];
    memset(sm, 0, sizeof(*sm));
    if (esiAttrU32(reader, "StartAddress", &v)) sm->m_start = (uint16_t)v;
    if (esiAttrU32(reader, "DefaultSize", &v)) sm->m_size = (uint16_t)v;
    if (esiAttrU32(reader, "ControlByte", &v)) sm->m_ctrl = (uint8_t)v;
    if (esiAttrU32(reader, "Enable", &v)) sm->m_enable = (uint8_t)(v != 0u);
    text = XXmlStreamReader_readElementText(
        reader, XXmlStream_ReadElementTextBehaviour_ErrorOnUnexpectedElement);
    esiCopyName(sm->m_name, (uint32_t)sizeof(sm->m_name), text);
    ++*smCount;
    (void)dev;
}

static void esiParseMailbox(XEtherCATEsiCtx* ctx, XXmlStreamReader* reader, XEtherCATEsiDevice* dev)
{
    while (XXmlStreamReader_readNextStartElement(reader)) {
        if (esiNameIs(reader, "CoE")) {
            dev->m_hasCoE = 1u;
            XXmlStreamReader_skipCurrentElement(reader);
        } else {
            XXmlStreamReader_skipCurrentElement(reader);
        }
    }
    (void)ctx;
}

/**
 * @brief 解析一个 Dc/OpMode 的 AssignActivate 与两个 SYNC 周期（独立输出，不跨 OpMode 继承）。
 * @param assignActivate 输出：AssignActivate。
 * @param cycle0Ns 输出：CycleTimeSync0（缺失按 0）。
 * @param cycle1Ns 输出：CycleTimeSync1（缺失按 0）。
 * @note  CycleTimeSync0 为 0 时主站按「任务周期」当 SYNC0 周期（见
 *        XEtherCATMaster.h 的 DC 段落说明）。
 */
static void esiParseDcOpMode(XEtherCATEsiCtx* ctx, XXmlStreamReader* reader,
                             uint16_t* assignActivate, uint32_t* cycle0Ns,
                             uint32_t* cycle1Ns)
{
    uint32_t v;

    *assignActivate = 0u;
    *cycle0Ns = 0u;
    *cycle1Ns = 0u;
    while (XXmlStreamReader_readNextStartElement(reader)) {
        if (esiNameIs(reader, "AssignActivate")) {
            const XString* t = XXmlStreamReader_readElementText(
                reader, XXmlStream_ReadElementTextBehaviour_ErrorOnUnexpectedElement);
            if (esiParseU32(t, &v)) *assignActivate = (uint16_t)(v > 0xFFFFu ? 0xFFFFu : v);
        } else if (esiNameIs(reader, "CycleTimeSync0")) {
            const XString* t = XXmlStreamReader_readElementText(
                reader, XXmlStream_ReadElementTextBehaviour_ErrorOnUnexpectedElement);
            if (esiParseU32(t, &v)) *cycle0Ns = v;
        } else if (esiNameIs(reader, "CycleTimeSync1")) {
            const XString* t = XXmlStreamReader_readElementText(
                reader, XXmlStream_ReadElementTextBehaviour_ErrorOnUnexpectedElement);
            if (esiParseU32(t, &v)) *cycle1Ns = v;
        } else {
            XXmlStreamReader_skipCurrentElement(reader);
        }
    }
    (void)ctx;
}

/**
 * @brief 解析 <Dc>：声明支持 DC，并按选择规则取一个 OpMode。
 * @details 多个 OpMode 时取**第一个 AssignActivate 非 0 的**（DC 同步优先；
 *          真实 ESI 常按 FreeRun/SM-Sync/DC-Sync 顺序列多个模式）；全部为 0
 *          则不启用同步（三个字段保持 0）。每个 OpMode 独立解析，缺失的周期
 *          按 0 处理，不继承前一个 OpMode 的字段。
 */
static void esiParseDc(XEtherCATEsiCtx* ctx, XXmlStreamReader* reader, XEtherCATEsiDevice* dev)
{
    bool selected = false;

    dev->m_hasDc = 1u;
    while (XXmlStreamReader_readNextStartElement(reader)) {
        if (esiNameIs(reader, "OpMode")) {
            uint16_t assignActivate = 0u;
            uint32_t cycle0Ns = 0u;
            uint32_t cycle1Ns = 0u;
            esiParseDcOpMode(ctx, reader, &assignActivate, &cycle0Ns, &cycle1Ns);
            if (!selected && assignActivate != 0u) {
                dev->m_setup.m_dcAssignActivate = assignActivate;
                dev->m_setup.m_dcCycle0Ns = cycle0Ns;
                dev->m_setup.m_dcCycle1Ns = cycle1Ns;
                selected = true;
            }
        } else {
            XXmlStreamReader_skipCurrentElement(reader);
        }
    }
}

static void esiParseDevice(XEtherCATEsiCtx* ctx, XXmlStreamReader* reader)
{
    XEtherCATEsiDevice dev;
    XEtherCATEsiSm sms[XETHERCAT_ESI_MAX_SM];
    int smCount = 0;
    int rxSm = -1;
    int txSm = -1;
    int i;
    int outSm = -1;
    int inSm = -1;
    int mbxOutSm = -1;
    int mbxInSm = -1;

    if (ctx->m_count >= ctx->m_cap) {
        esiSetError(ctx, "ESI Device 数超过输出数组容量");
        XXmlStreamReader_skipCurrentElement(reader);
        return;
    }
    memset(&dev, 0, sizeof(dev));
    memset(sms, 0, sizeof(sms));
    /* 未声明 RxPdo/TxPdo 时 sm 必须是「无」，不能留 memset 的 0——否则下面的
     * 「rxPdo.m_sm != 0xFF 就取 sm[0]」会把 SM0（邮箱）误当输出 SM，
     * 输入-only 的 ESI 会凭空生成 128 字节输出块。 */
    dev.m_rxPdo.m_sm = 0xFFu;
    dev.m_txPdo.m_sm = 0xFFu;
    dev.m_setup.m_vendorId = ctx->m_vendorId;
    dev.m_setup.m_stationAddress = 0u;

    while (XXmlStreamReader_readNextStartElement(reader)) {
        if (esiNameIs(reader, "Type")) {
            esiParseType(ctx, reader, &dev);
        } else if (esiNameIs(reader, "Sm")) {
            esiParseSm(ctx, reader, &dev, sms, &smCount);
        } else if (esiNameIs(reader, "RxPdo")) {
            ++dev.m_rxPdoElements;
            esiParsePdo(ctx, reader, &dev.m_rxPdo);
        } else if (esiNameIs(reader, "TxPdo")) {
            ++dev.m_txPdoElements;
            esiParsePdo(ctx, reader, &dev.m_txPdo);
        } else if (esiNameIs(reader, "Mailbox")) {
            esiParseMailbox(ctx, reader, &dev);
        } else if (esiNameIs(reader, "Dc")) {
            esiParseDc(ctx, reader, &dev);
        } else {
            XXmlStreamReader_skipCurrentElement(reader);
        }
    }

    /* SM 名 → 索引 */
    for (i = 0; i < smCount; ++i) {
        if (strcmp(sms[i].m_name, "MBoxOut") == 0) mbxOutSm = i;
        else if (strcmp(sms[i].m_name, "MBoxIn") == 0) mbxInSm = i;
        else if (strcmp(sms[i].m_name, "Outputs") == 0) outSm = i;
        else if (strcmp(sms[i].m_name, "Inputs") == 0) inSm = i;
    }
    /* PDO 的 Sm 属性是 SM 序号（按 <Sm> 出现顺序，0 基）。 */
    if (dev.m_rxPdo.m_sm != 0xFFu && dev.m_rxPdo.m_sm < smCount)
        outSm = (int)dev.m_rxPdo.m_sm;
    if (dev.m_txPdo.m_sm != 0xFFu && dev.m_txPdo.m_sm < smCount)
        inSm = (int)dev.m_txPdo.m_sm;
    if (mbxOutSm < 0 && smCount >= 1) mbxOutSm = 0;
    if (mbxInSm < 0 && smCount >= 2) mbxInSm = 1;

    if (dev.m_hasCoE && (mbxOutSm < 0 || mbxInSm < 0)) {
        esiSetError(ctx, "ESI 声明 CoE 但缺少 MBoxOut/MBoxIn");
        return;
    }
    if (outSm >= 0) {
        dev.m_setup.m_outputStart = sms[outSm].m_start;
        dev.m_setup.m_outputLen = sms[outSm].m_size;
        dev.m_setup.m_outputCtrl = sms[outSm].m_ctrl;
        if (dev.m_setup.m_outputLen == 0u)
            dev.m_setup.m_outputLen = (uint16_t)((dev.m_rxPdo.m_bits + 7u) / 8u);
    }
    if (inSm >= 0) {
        dev.m_setup.m_inputStart = sms[inSm].m_start;
        dev.m_setup.m_inputLen = sms[inSm].m_size;
        dev.m_setup.m_inputCtrl = sms[inSm].m_ctrl;
        if (dev.m_setup.m_inputLen == 0u)
            dev.m_setup.m_inputLen = (uint16_t)((dev.m_txPdo.m_bits + 7u) / 8u);
    }
    if (mbxOutSm >= 0) {
        dev.m_setup.m_mailboxOutStart = sms[mbxOutSm].m_start;
        dev.m_setup.m_mailboxOutLen = sms[mbxOutSm].m_size;
        dev.m_setup.m_mailboxOutCtrl = sms[mbxOutSm].m_ctrl;
    }
    if (mbxInSm >= 0) {
        dev.m_setup.m_mailboxInStart = sms[mbxInSm].m_start;
        dev.m_setup.m_mailboxInLen = sms[mbxInSm].m_size;
        dev.m_setup.m_mailboxInCtrl = sms[mbxInSm].m_ctrl;
    }
    dev.m_setup.m_hasMailbox = dev.m_hasCoE;
    dev.m_setup.m_reserved[0] = 0u;
    dev.m_setup.m_reserved[1] = 0u;
    dev.m_setup.m_reserved[2] = 0u;

    ctx->m_devices[ctx->m_count++] = dev;
}

/* ==================== 顶层解析 ==================== */

static void esiParseVendor(XEtherCATEsiCtx* ctx, XXmlStreamReader* reader)
{
    while (XXmlStreamReader_readNextStartElement(reader)) {
        if (esiNameIs(reader, "Id")) {
            const XString* t = XXmlStreamReader_readElementText(
                reader, XXmlStream_ReadElementTextBehaviour_ErrorOnUnexpectedElement);
            uint32_t v;
            if (esiParseU32(t, &v)) ctx->m_vendorId = v;
        } else {
            XXmlStreamReader_skipCurrentElement(reader);
        }
    }
}

static void esiParseDescriptions(XEtherCATEsiCtx* ctx, XXmlStreamReader* reader)
{
    while (XXmlStreamReader_readNextStartElement(reader)) {
        if (esiNameIs(reader, "Devices")) {
            while (XXmlStreamReader_readNextStartElement(reader)) {
                if (esiNameIs(reader, "Device"))
                    esiParseDevice(ctx, reader);
                else
                    XXmlStreamReader_skipCurrentElement(reader);
            }
        } else {
            XXmlStreamReader_skipCurrentElement(reader);
        }
    }
}

static int esiParseReader(XEtherCATEsiCtx* ctx, XXmlStreamReader* reader)
{
    if (!reader) {
        esiSetError(ctx, "XML Reader 创建失败");
        return 0;
    }
    if (!XXmlStreamReader_readNextStartElement(reader)) {
        esiSetError(ctx, "XML 为空或根元素缺失");
        return 0;
    }
    if (!esiNameIs(reader, "EtherCATInfo")) {
        esiSetError(ctx, "不是 EtherCAT ESI（根元素应为 EtherCATInfo）");
        return 0;
    }
    while (XXmlStreamReader_readNextStartElement(reader)) {
        if (esiNameIs(reader, "Vendor"))
            esiParseVendor(ctx, reader);
        else if (esiNameIs(reader, "Descriptions"))
            esiParseDescriptions(ctx, reader);
        else
            XXmlStreamReader_skipCurrentElement(reader);
        if (!ctx->m_ok) break;
    }
    if (ctx->m_ok && XXmlStreamReader_hasError(reader)) {
        const XString* s = XXmlStreamReader_errorString(reader);
        esiSetError(ctx, (s && XString_toUtf8(s)) ? XString_toUtf8(s)
                                                    : "XML 解析错误");
    }
    if (ctx->m_ok && ctx->m_count == 0)
        esiSetError(ctx, "ESI 中未找到 Device");
    return ctx->m_ok ? ctx->m_count : 0;
}

/* ==================== 公共 API ==================== */

int XEtherCATEsi_loadText(const char* xml, XEtherCATEsiDevice* devices, int cap,
                      char* err, uint32_t errCap)
{
    XEtherCATEsiCtx ctx;
    XXmlStreamReader* reader;
    int count;

    if (err && errCap > 0u) err[0] = '\0';
    if (!xml || !devices || cap <= 0) {
        if (err && errCap > 0u) {
            XStrncpy(err, "参数非法", errCap - 1u);
            err[errCap - 1u] = '\0';
        }
        return 0;
    }
    memset(&ctx, 0, sizeof(ctx));
    ctx.m_devices = devices;
    ctx.m_cap = cap;
    ctx.m_err = err;
    ctx.m_errCap = errCap;
    ctx.m_ok = true;
    memset(devices, 0, (size_t)cap * sizeof(devices[0]));

    reader = XXmlStreamReader_create_utf8(xml);
    count = esiParseReader(&ctx, reader);
    if (reader) XClassDelete(reader);
    return count;
}

int XEtherCATEsi_loadFile(const char* path, XEtherCATEsiDevice* devices, int cap,
                      char* err, uint32_t errCap)
{
    XFile* file;
    XString* name;
    XEtherCATEsiCtx ctx;
    XXmlStreamReader* reader = NULL;
    int count = 0;

    if (err && errCap > 0u) err[0] = '\0';
    if (!path || !devices || cap <= 0) {
        if (err && errCap > 0u) {
            XStrncpy(err, "参数非法", errCap - 1u);
            err[errCap - 1u] = '\0';
        }
        return 0;
    }
    name = XString_create_utf8(path);
    file = name ? XFile_create_2(name) : NULL;
    if (name) XClassDelete(name);
    if (!file) {
        if (err && errCap > 0u) {
            XStrncpy(err, "文件对象分配失败", errCap - 1u);
            err[errCap - 1u] = '\0';
        }
        return 0;
    }
    if (!XFile_open_2(file, XIODevice_ReadOnly | XIODevice_Existing, 0)) {
        if (err && errCap > 0u) {
            XStrncpy(err, "ESI 文件打开失败", errCap - 1u);
            err[errCap - 1u] = '\0';
        }
        XFile_deleteLater((XObject*)file);
        return 0;
    }
    memset(&ctx, 0, sizeof(ctx));
    ctx.m_devices = devices;
    ctx.m_cap = cap;
    ctx.m_err = err;
    ctx.m_errCap = errCap;
    ctx.m_ok = true;
    memset(devices, 0, (size_t)cap * sizeof(devices[0]));
    reader = XXmlStreamReader_create_device((XIODevice*)file);
    count = esiParseReader(&ctx, reader);
    if (reader) XClassDelete(reader);
    XIODevice_close_base((XIODevice*)file);
    XFile_deleteLater((XObject*)file);
    return count;
}

bool XEtherCATEsi_select(const XEtherCATEsiDevice* devices, int count,
                     uint32_t vendorId, uint32_t productCode, uint32_t revisionNo,
                     XEtherCATEsiDevice* out)
{
    int i;
    if (!devices || count <= 0 || !out) return false;
    for (i = 0; i < count; ++i) {
        if (devices[i].m_setup.m_vendorId != vendorId) continue;
        if (devices[i].m_setup.m_productCode != productCode) continue;
        if (revisionNo != 0u && devices[i].m_setup.m_revisionNo != revisionNo) continue;
        *out = devices[i];
        return true;
    }
    return false;
}

/**
 * @brief 把一个方向解析出的 PDO 声明写进主站配置（每个方向仍只带一个 PDO）。
 * @details 只有该方向 ESI 恰好声明了一个 PDO（elements == 1）时才写索引/条目；
 *          多个 RxPdo/TxPdo 时解析器只留下最后一个，拿它逐值比较会误判（施工单
 *          订正 2），故降级为「不声明条目、启动期只核位数」。
 *          映射值与从站读回同格式：索引 << 16 | 子索引 << 8 | 位长（SOEM
 *          ecx_readPDOassign 的位长取最低字节、SOES sizeOfPDO 同款解码；
 *          ESI 里 Index=#x0 的填充条目原样记录）。条目数超过配置字段上限时
 *          同样不声明条目，不截断后逐值比较（截断会误判）。
 */
static void esiApplyPdo(XEtherCATSlaveSetup* setup, const XEtherCATEsiPdo* pdo,
                        uint8_t elements, bool isRx)
{
    uint32_t i;
    uint16_t index = (pdo && elements == 1u) ? pdo->m_index : 0u;
    uint8_t count = (pdo && elements == 1u) ? pdo->m_entryCount : 0u;

    if (!setup) return;
    if (isRx) {
        setup->m_rxPdoIndex = index;
        setup->m_rxPdoEntryCount = 0u;
        if (!pdo || index == 0u || count == 0u) return;
        if ((uint32_t)count > XETHERCAT_PDO_DECL_ENTRIES) return;
        for (i = 0u; i < (uint32_t)count; ++i) {
            setup->m_rxPdoEntries[i] =
                ((uint32_t)pdo->m_entries[i].m_index << 16) |
                ((uint32_t)pdo->m_entries[i].m_subIndex << 8) |
                (uint32_t)pdo->m_entries[i].m_bitLen;
        }
        setup->m_rxPdoEntryCount = count;
    } else {
        setup->m_txPdoIndex = index;
        setup->m_txPdoEntryCount = 0u;
        if (!pdo || index == 0u || count == 0u) return;
        if ((uint32_t)count > XETHERCAT_PDO_DECL_ENTRIES) return;
        for (i = 0u; i < (uint32_t)count; ++i) {
            setup->m_txPdoEntries[i] =
                ((uint32_t)pdo->m_entries[i].m_index << 16) |
                ((uint32_t)pdo->m_entries[i].m_subIndex << 8) |
                (uint32_t)pdo->m_entries[i].m_bitLen;
        }
        setup->m_txPdoEntryCount = count;
    }
}

bool XEtherCATEsi_fillSetup(const XEtherCATEsiDevice* device, XEtherCATSlaveSetup* out)
{
    if (!device || !out) return false;
    *out = device->m_setup;
    esiApplyPdo(out, &device->m_rxPdo, device->m_rxPdoElements, true);
    esiApplyPdo(out, &device->m_txPdo, device->m_txPdoElements, false);
    return true;
}

bool XEtherCATEsi_applyToMaster(struct XEtherCATMaster* master,
                            const XEtherCATEsiDevice* devices, int count)
{
    XEtherCATSlaveSetup setups[XETHERCAT_MAX_SLAVES];
    int i;
    if (!master || !devices || count <= 0 || count > XETHERCAT_MAX_SLAVES)
        return false;
    for (i = 0; i < count; ++i) {
        if (!XEtherCATEsi_fillSetup(&devices[i], &setups[i])) return false;
    }
    return XEtherCATMaster_setSlaveSetups(master, setups, count);
}

bool XEtherCATEsi_configureMaster(struct XEtherCATMaster* master, const char* path,
                              char* err, uint32_t errCap)
{
    XEtherCATEsiDevice* devices;
    int count;
    bool ok;

    if (!master || !path) return false;
    devices = (XEtherCATEsiDevice*)XMemory_calloc(
        XETHERCAT_MAX_SLAVES, sizeof(XEtherCATEsiDevice), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!devices) {
        if (err && errCap > 0u) {
            XStrncpy(err, "ESI 设备数组分配失败", errCap - 1u);
            err[errCap - 1u] = '\0';
        }
        return false;
    }
    count = XEtherCATEsi_loadFile(path, devices, XETHERCAT_MAX_SLAVES, err, errCap);
    ok = count > 0 && XEtherCATEsi_applyToMaster(master, devices, count);
    XMemory_free(devices, XCLASS_DEFAULT_MEMORY_TYPE);
    return ok;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_ESI_ON */
