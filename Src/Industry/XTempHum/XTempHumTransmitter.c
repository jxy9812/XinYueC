
/**
 * @file       XTempHumTransmitter.c
 * @brief      温湿度变送器设备抽象实现。
 * @details    [2026-12-06 XIoData 第 4 代] 组信号槽经 connect 订阅（receiver=
 *             设备，槽内按块过滤本设备关注点）：块数据到达 → blockUpdated，
 *             槽里过滤块 id 后把该块里属于本设备的点读一遍（点里已是工程值，
 *             XIoDataGroup_valueInt32 纯内存读）→ 设备级标度（缺省直通）
 *             → 缓存/信号。质量只在通道组判：设备经 quality/isGood 问所在
 *             块的质量，订阅 qualityChanged 主动感知掉线/停采；旧的质量巡检
 *             定时器删除（判陈旧的定时器一律不留）。数据流：
 *             blockUpdated(blockId) → 过滤 → valueInt32 → 标度 → 缓存/信号。
 */
#include "XTempHumTransmitter.h"

#if XINDUSTRY_ON && XTEMP_HUM_ON

#include <string.h>
#include "XMemory.h"
#include "XDateTime.h"

/* ==================== 型号声明表 ==================== */

/* 块原生地址：协议无关占位（接真实总线时由装配方按所用链路替换）。 */
static const XTempHumBlockAddr kTempHumIoAddr = { 0u, 2u };

static const XIoBlockSpec kTempHumBlocks[] = {
    /* 4 字节窗口（温度 S16 + 湿度 U16），周期 1s，陈旧基线 5s（=旧设备缺省）。 */
    { 0, "temphum", 4, 1000u, 5000u, &kTempHumIoAddr },
};

static const XIoPointSpec kTempHumPoints[] = {
    { 0u, 0u, 0u, XIoAccess_Read, XIO_DESC_NUMDEN(XIoFormat_S16, 1, 10, 0), "temperature" },
    { 1u, 0u, 2u, XIoAccess_Read, XIO_DESC_NUMDEN(XIoFormat_U16, 1, 10, 0), "humidity" },
};

static const XIoTable kTempHumTable = {
    "温湿度变送器", kTempHumBlocks, 1, kTempHumPoints, 2
};

const XIoTable* XTempHumTransmitter_ioTable(void)
{
    return &kTempHumTable;
}

/* ==================== 内部辅助 ==================== */

#define XTEMPHUM_DEFAULT_STALE_MS 5000u

/** @brief 订阅槽前向声明：解挂的断开坐标需要引用。 */
static void VXTempHumTransmitter_onBlockUpdated(XObject* receiver, XVarList* args);
static void VXTempHumTransmitter_onQualityChanged(XObject* receiver, XVarList* args);

/** @brief 通道号合法化（越界一律按温度处理并返回 false）。 */
static bool temphumChannelOk(int channel)
{
    return channel == (int)XTempHumChannel_Temperature ||
           channel == (int)XTempHumChannel_Humidity;
}

/**
 * @brief 设备级标度换算：eng = ptEng * num / den + offset（int64 中间量）。
 * @note 第 4 代里点的工程值由声明表数据描述解出；本标度缺省 1/1/0 直通，
 *       仅既有「设备层分级」调用方非直通。对外数值口径与旧版一致。
 */
static int32_t temphumApplyScale(const XTempHumTransmitter* self, int ch, int32_t ptEng)
{
    int64_t v = (int64_t)ptEng * (int64_t)self->m_scaleNum[ch];
    if (self->m_scaleDen[ch] != 0)
        v /= (int64_t)self->m_scaleDen[ch];
    v += (int64_t)self->m_scaleOffset[ch];
    return (int32_t)v;
}

/**
 * @brief 通道质量评估：已收到 &&（staleMs=0 覆盖 || 组判 Good）。
 * @note  陈旧判定本体在通道组（质量按块判、门限 max(块基线, 实际周期×3)）；
 *        设备层不自判时间，只保留旧口径「0=不判陈旧」的覆盖。
 */
static bool temphumEvaluateQuality(const XTempHumTransmitter* self, int ch)
{
    if (!self->m_pts[ch] || !self->m_received[ch]) return false;
    if (self->m_staleMs == 0u) return true;
    if (!self->m_group) return false;
    return XIoDataGroup_isGood(self->m_group, XIoPoint_role(self->m_pts[ch]));
}

/**
 * @brief 质量发布：翻转沿发 qualityChanged（数据拍与组质量变化共用）。
 */
static void temphumPublishQuality(XTempHumTransmitter* self, int ch)
{
    bool q = temphumEvaluateQuality(self, ch);
    if (self->m_quality[ch] == q) return;
    self->m_quality[ch] = q;
    XTempHumTransmitter_qualityChanged_signal(self, ch, q);
}

/**
 * @brief 单点吸收路径：取点工程值快照 → 标度 → 首次收到或值变化才发 valueChanged。
 * @return 点有有效数据返回 true。
 * @note  第 4 代里块每拍都发 blockUpdated（无通道层去重），本设备按值去重：
 *        值未变时只置「已收到」，时刻不推进——与旧「通道层去重使设备层
 *        收不到事件」的对外语义一致（lastUpdateMs = 最近值变化时刻）。
 */
static bool temphumAbsorbPoint(XTempHumTransmitter* self, int ch)
{
    int32_t ptEng = 0;
    int32_t eng;
    if (!self->m_group || !self->m_pts[ch]) return false;
    if (!XIoDataGroup_valueInt32(self->m_group,
                                    XIoPoint_role(self->m_pts[ch]), &ptEng))
        return false;
    eng = temphumApplyScale(self, ch, ptEng);
    if (!self->m_received[ch] || self->m_value[ch] != eng) {
        self->m_received[ch] = true;
        self->m_value[ch] = eng;
        self->m_lastChangeMs[ch] = XDateTime_currentMSecsSinceEpoch();
        XTempHumTransmitter_valueChanged_signal(self, ch, eng);
    } else {
        self->m_received[ch] = true;
    }
    temphumPublishQuality(self, ch);
    return true;
}

/**
 * @brief 把非零陈旧阈值抬到所在块的组级基线（陈旧判定只在通道组）。
 * @note  0 是设备层「永不陈旧」覆盖，不下发——组里 0 = 恢复声明值，语义
 *        不同；组侧基线只能抬长、抬不短，实际门限以组为准。
 */
static void temphumRaiseGroupStale(XTempHumTransmitter* self)
{
    uint16_t done[2];
    int doneCount = 0;
    int ch;
    if (!self->m_group || self->m_staleMs == 0u) return;
    for (ch = 0; ch < 2; ++ch) {
        uint16_t blockId;
        int i;
        if (!self->m_pts[ch]) continue;
        blockId = XIoPoint_blockId(self->m_pts[ch]);
        for (i = 0; i < doneCount; ++i)
            if (done[i] == blockId) break;
        if (i < doneCount) continue;            /* 同块只抬一次 */
        done[doneCount++] = blockId;
        XIoDataGroup_setStaleMs(self->m_group, blockId, self->m_staleMs);
    }
}

/* ==================== 内部解挂（detach 与 deinit 共用） ==================== */

static void temphumDetachInternal(XTempHumTransmitter* self)
{
    int ch;
    bool hadAny = false;
    if (!self->m_group) return;
    for (ch = 0; ch < 2; ++ch)
        if (self->m_pts[ch]) hadAny = true;
    if (!hadAny && !self->m_signalAttached) {
        self->m_group = NULL;
        return;
    }
    if (self->m_signalAttached) {
        XObject_disconnect((XObject*)self->m_group,
                             XSignal(XIoDataGroup_blockUpdated_signal),
                             (XObject*)self, VXTempHumTransmitter_onBlockUpdated);
        XObject_disconnect((XObject*)self->m_group,
                             XSignal(XIoDataGroup_qualityChanged_signal),
                             (XObject*)self, VXTempHumTransmitter_onQualityChanged);
        self->m_signalAttached = false;
    }
    for (ch = 0; ch < 2; ++ch) {
        if (self->m_pts[ch]) {
            self->m_pts[ch] = NULL;
            /* 通道质量转无效（调用方可见的失去数据沿）。 */
            if (self->m_quality[ch]) {
                self->m_quality[ch] = false;
                XTempHumTransmitter_qualityChanged_signal(self, ch, false);
            }
        }
    }
    self->m_group = NULL;
}

/* ==================== 组信号槽（经 connect 连接，receiver=设备） ==================== */

/**
 * @brief 组块更新槽：按块 id 过滤本设备，把该块里属于本设备的点各读一遍。
 * @param receiver 连接的接收者（即本设备）；**不是**组，禁止直接强转。
 * @param args 信号参数（uint16_t blockId）。
 * @return 无。
 */
static void VXTempHumTransmitter_onBlockUpdated(XObject* receiver, XVarList* args)
{
    XTempHumTransmitter* self;
    int ch;
    uint16_t blockId;

    if (!receiver || !args) return;
    self = (XTempHumTransmitter*)receiver;
    /* 不用 XVarList_args_1：宏展开是「const type const name」，MSVC 报 C4114。 */
    XVarList_start(args);
    blockId = XVarList_arg(args, uint16_t);
    for (ch = 0; ch < 2; ++ch) {
        if (!self->m_pts[ch]) continue;
        if (XIoPoint_blockId(self->m_pts[ch]) != blockId) continue;
        temphumAbsorbPoint(self, ch);
    }
}

/**
 * @brief 组质量变化槽：掉线/停采/恢复的主动感知（旧巡检定时器的替代）。
 * @param receiver 连接的接收者（即本设备）。
 * @param args 信号参数（uint16_t blockId, int quality）。
 * @return 无。质量值不直接用：统一走组查询评估 + 翻转沿发布。
 */
static void VXTempHumTransmitter_onQualityChanged(XObject* receiver, XVarList* args)
{
    XTempHumTransmitter* self;
    int ch;
    uint16_t blockId;
    int quality;

    if (!receiver || !args) return;
    self = (XTempHumTransmitter*)receiver;
    XVarList_start(args);
    blockId = XVarList_arg(args, uint16_t);
    quality = XVarList_arg(args, int);
    (void)quality;              /* 质量值不直接用：统一走组查询评估 + 翻转沿发布 */
    for (ch = 0; ch < 2; ++ch) {
        if (!self->m_pts[ch]) continue;
        if (XIoPoint_blockId(self->m_pts[ch]) != blockId) continue;
        temphumPublishQuality(self, ch);
    }
}

static void VXTempHumTransmitter_deinit(XObject* obj)
{
    XTempHumTransmitter* self = (XTempHumTransmitter*)obj;

    if (!self) return;
    temphumDetachInternal(self);
    XClass_Deinit_Parent(XObject, obj);
}

/* ==================== 虚函数表初始化（单例） ==================== */

XVtable* XTempHumTransmitter_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XTempHumTransmitter)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXTempHumTransmitter_deinit);
    return XVTABLE_DEFAULT;
}

/* ==================== 构造函数 ==================== */

void XTempHumTransmitter_init(XTempHumTransmitter* obj)
{
    int ch;
    if (!obj) return;
    XMemset(obj, 0, sizeof(XTempHumTransmitter));
    XObject_init((XObject*)obj);
    XClassSetVtable(obj, XTempHumTransmitter);
    obj->m_group = NULL;
    for (ch = 0; ch < 2; ++ch) {
        obj->m_pts[ch] = NULL;
        obj->m_scaleNum[ch] = 1;
        obj->m_scaleDen[ch] = 1;
        obj->m_scaleOffset[ch] = 0;
        obj->m_value[ch] = 0;
        obj->m_received[ch] = false;
        obj->m_lastChangeMs[ch] = 0;
        obj->m_quality[ch] = false;
    }
    obj->m_staleMs = XTEMPHUM_DEFAULT_STALE_MS;
    obj->m_signalAttached = false;
}

XTempHumTransmitter* XTempHumTransmitter_create(void)
{
    XTempHumTransmitter* obj = (XTempHumTransmitter*)XMemory_calloc(
        1, sizeof(XTempHumTransmitter), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!obj) return NULL;
    XTempHumTransmitter_init(obj);
    Set_Class_IsHeap(obj, true);
    return obj;
}

/* ==================== 装配 ==================== */

bool XTempHumTransmitter_attach(XTempHumTransmitter* self, XIoDataGroup* group,
                                XIoPoint* tempPt, XIoPoint* humPt)
{
    XConnection* conn;

    if (ISNULL(self, "XTempHumTransmitter")) return false;
    if (!group || (!tempPt && !humPt)) return false;
    if (self->m_group == group && self->m_pts[0] == tempPt &&
        self->m_pts[1] == humPt)
        return true;
    temphumDetachInternal(self);
    self->m_group = group;
    self->m_pts[0] = tempPt;
    self->m_pts[1] = humPt;
    conn = XObject_connect((XObject*)group,
                             XSignal(XIoDataGroup_blockUpdated_signal),
                             (XObject*)self, VXTempHumTransmitter_onBlockUpdated,
                             XConnectionType_Auto);
    if (!conn) {
        self->m_group = NULL;
        self->m_pts[0] = NULL;
        self->m_pts[1] = NULL;
        return false;
    }
    conn = XObject_connect((XObject*)group,
                             XSignal(XIoDataGroup_qualityChanged_signal),
                             (XObject*)self, VXTempHumTransmitter_onQualityChanged,
                             XConnectionType_Auto);
    if (!conn) {
        XObject_disconnect((XObject*)group,
                             XSignal(XIoDataGroup_blockUpdated_signal),
                             (XObject*)self, VXTempHumTransmitter_onBlockUpdated);
        self->m_group = NULL;
        self->m_pts[0] = NULL;
        self->m_pts[1] = NULL;
        return false;
    }
    self->m_signalAttached = true;
    /* 播种：同步读各点当前缓存值落初始快照（纯内存读，无副作用）。 */
    {
        int ch;
        for (ch = 0; ch < 2; ++ch)
            if (self->m_pts[ch])
                temphumAbsorbPoint(self, ch);
    }
    /* [注意] 挂接时**不**把设备缺省阈值抬到组级基线：组侧基线只能抬长、
     * 抬不短，缺省 5000 一旦抬进去，后续显式 setStaleMs(较小值) 将无法
     * 生效。部署期的基线由声明表 m_staleMs 承担；运行期以显式
     * setStaleMs 为准（见 temphumRaiseGroupStale）。 */
    return true;
}

bool XTempHumTransmitter_detach(XTempHumTransmitter* self)
{
    bool had;
    int ch;
    if (ISNULL(self, "XTempHumTransmitter")) return false;
    if (!self->m_group) return false;
    had = false;
    for (ch = 0; ch < 2; ++ch)
        if (self->m_pts[ch]) had = true;
    temphumDetachInternal(self);
    return had;
}

/* ==================== 配置 ==================== */

bool XTempHumTransmitter_setScale(XTempHumTransmitter* self, XTempHumChannel channel,
                                  int32_t num, int32_t den, int32_t offset)
{
    int ch = (int)channel;
    int32_t old;
    if (ISNULL(self, "XTempHumTransmitter")) return false;
    if (!temphumChannelOk(ch)) return false;
    if (den == 0) return false;
    self->m_scaleNum[ch] = num;
    self->m_scaleDen[ch] = den;
    self->m_scaleOffset[ch] = offset;
    /* 立即生效：按点当前工程值重算缓存，变化则重发（调用方可感知标度变更）。 */
    old = self->m_value[ch];
    if (self->m_pts[ch] && self->m_received[ch] && self->m_group) {
        int32_t ptEng = 0;
        if (XIoDataGroup_valueInt32(self->m_group,
                                       XIoPoint_role(self->m_pts[ch]), &ptEng)) {
            self->m_value[ch] = temphumApplyScale(self, ch, ptEng);
            if (self->m_value[ch] != old)
                XTempHumTransmitter_valueChanged_signal(self, ch, self->m_value[ch]);
        }
    }
    return true;
}

void XTempHumTransmitter_scale(const XTempHumTransmitter* self, XTempHumChannel channel,
                               int32_t* outNum, int32_t* outDen, int32_t* outOffset)
{
    int ch = (int)channel;
    if (outNum) *outNum = 0;
    if (outDen) *outDen = 0;
    if (outOffset) *outOffset = 0;
    if (!self || !temphumChannelOk(ch)) return;
    if (outNum) *outNum = self->m_scaleNum[ch];
    if (outDen) *outDen = self->m_scaleDen[ch];
    if (outOffset) *outOffset = self->m_scaleOffset[ch];
}

bool XTempHumTransmitter_setStaleMs(XTempHumTransmitter* self, uint32_t staleMs)
{
    if (ISNULL(self, "XTempHumTransmitter")) return false;
    self->m_staleMs = staleMs;
    temphumRaiseGroupStale(self);
    return true;
}

uint32_t XTempHumTransmitter_staleMs(const XTempHumTransmitter* self)
{
    if (!self) return 0u;
    return self->m_staleMs;
}

/* ==================== 查询 ==================== */

bool XTempHumTransmitter_value(const XTempHumTransmitter* self, XTempHumChannel channel,
                               int32_t* outEng)
{
    int ch = (int)channel;
    bool valid;
    if (outEng) *outEng = 0;
    if (!self || !temphumChannelOk(ch)) return false;
    valid = temphumEvaluateQuality(self, ch);
    if (valid && outEng)
        *outEng = self->m_value[ch];
    return valid;
}

bool XTempHumTransmitter_isValid(const XTempHumTransmitter* self, XTempHumChannel channel)
{
    int ch = (int)channel;
    if (!self || !temphumChannelOk(ch)) return false;
    return temphumEvaluateQuality(self, ch);
}

bool XTempHumTransmitter_lastUpdateMs(const XTempHumTransmitter* self,
                                      XTempHumChannel channel, uint64_t* outMs)
{
    int ch = (int)channel;
    if (outMs) *outMs = 0;
    if (!self || !temphumChannelOk(ch) || !self->m_received[ch]) return false;
    if (outMs) *outMs = self->m_lastChangeMs[ch];
    return true;
}

/* ==================== 信号 ==================== */

void* XTempHumTransmitter_valueChanged_signal(XTempHumTransmitter* self,
                                              int channel, int32_t engValue)
{
    XEmitSignal(self, XTempHumTransmitter_valueChanged_signal,
                XVarList_Create(XVar(int, channel), XVar(int32_t, engValue)), NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

void* XTempHumTransmitter_qualityChanged_signal(XTempHumTransmitter* self,
                                                int channel, bool valid)
{
    XEmitSignal(self, XTempHumTransmitter_qualityChanged_signal,
                XVarList_Create(XVar(int, channel), XVar(bool, valid)), NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

void* XTempHumTransmitter_errorOccurred_signal(XTempHumTransmitter* self, int error)
{
    XEmitSignal(self, XTempHumTransmitter_errorOccurred_signal,
                XVarList_Create(XVar(int, error)), NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

#endif /* XINDUSTRY_ON && XTEMP_HUM_ON */
