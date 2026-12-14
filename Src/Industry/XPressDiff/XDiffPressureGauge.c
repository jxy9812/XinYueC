
/**
 * @file       XDiffPressureGauge.c
 * @brief      压差计设备抽象实现。
 * @details    与 XTempHumTransmitter.c 同族（单通道版）[2026-12-06 XIoData
 *             第 4 代]：组信号槽经 connect 订阅（receiver=设备，槽内按块
 *             过滤）、块数据到达 → blockUpdated → 读点（点里已是工程值）→
 *             设备级标度（缺省直通）→ 缓存/信号。质量只在通道组判：经
 *             quality/isGood 问所在块的质量，订阅 qualityChanged 主动感知
 *             掉线/停采；旧的质量巡检定时器删除（判陈旧的定时器一律不留）。
 */
#include "XDiffPressureGauge.h"

#if XINDUSTRY_ON && XPRESS_DIFF_ON

#include <string.h>
#include "XMemory.h"
#include "XDateTime.h"

/* ==================== 型号声明表 ==================== */

/* 块原生地址：协议无关占位（接真实总线时由装配方按所用链路替换）。 */
static const XDiffPressureBlockAddr kDiffPressureIoAddr = { 0u, 1u };

static const XIoBlockSpec kDiffPressureBlocks[] = {
    /* 2 字节窗口（压差 S16），周期 1s，陈旧基线 5s（=旧设备缺省）。 */
    { 0, "pressdiff", 2, 1000u, 5000u, &kDiffPressureIoAddr },
};

static const XIoPointSpec kDiffPressurePoints[] = {
    { 0u, 0u, 0u, XIoAccess_Read, XIO_DESC(XIoFormat_S16), "pressure" },
};

static const XIoTable kDiffPressureTable = {
    "压差计", kDiffPressureBlocks, 1, kDiffPressurePoints, 1
};

const XIoTable* XDiffPressureGauge_ioTable(void)
{
    return &kDiffPressureTable;
}

/* ==================== 内部辅助 ==================== */

#define XDIFFPRESSURE_DEFAULT_STALE_MS 5000u

/** @brief 订阅槽前向声明：解挂的断开坐标需要引用。 */
static void VXDiffPressureGauge_onBlockUpdated(XObject* receiver, XVarList* args);
static void VXDiffPressureGauge_onQualityChanged(XObject* receiver, XVarList* args);

/**
 * @brief 设备级标度换算：eng = ptEng * num / den + offset（int64 中间量）。
 * @note 第 4 代里点的工程值由声明表数据描述解出；本标度缺省 1/1/0 直通，
 *       仅既有「设备层分级」调用方非直通。对外数值口径与旧版一致。
 */
static int32_t diffApplyScale(const XDiffPressureGauge* self, int32_t ptEng)
{
    int64_t v = (int64_t)ptEng * (int64_t)self->m_scaleNum;
    if (self->m_scaleDen != 0)
        v /= (int64_t)self->m_scaleDen;
    v += (int64_t)self->m_scaleOffset;
    return (int32_t)v;
}

/**
 * @brief 质量评估：已收到 &&（staleMs=0 覆盖 || 组判 Good）。
 * @note  陈旧判定本体在通道组（质量按块判、门限 max(块基线, 实际周期×3)）；
 *        设备层不自判时间，只保留旧口径「0=不判陈旧」的覆盖。
 */
static bool diffEvaluateQuality(const XDiffPressureGauge* self)
{
    if (!self->m_pt || !self->m_received) return false;
    if (self->m_staleMs == 0u) return true;
    if (!self->m_group) return false;
    return XIoDataGroup_isGood(self->m_group, XIoPoint_role(self->m_pt));
}

/**
 * @brief 质量发布：翻转沿发 qualityChanged（数据拍与组质量变化共用）。
 */
static void diffPublishQuality(XDiffPressureGauge* self)
{
    bool q = diffEvaluateQuality(self);
    if (self->m_quality == q) return;
    self->m_quality = q;
    XDiffPressureGauge_qualityChanged_signal(self, q);
}

/**
 * @brief 吸收路径：取点工程值快照 → 标度 → 首次收到或值变化才发 valueChanged。
 * @return 点有有效数据返回 true。
 * @note  第 4 代里块每拍都发 blockUpdated（无通道层去重），本设备按值去重：
 *        值未变时只置「已收到」，时刻不推进——与旧「通道层去重使设备层
 *        收不到事件」的对外语义一致（lastUpdateMs = 最近值变化时刻）。
 */
static bool diffAbsorbPoint(XDiffPressureGauge* self)
{
    int32_t ptEng = 0;
    int32_t eng;
    if (!self->m_group || !self->m_pt) return false;
    if (!XIoDataGroup_valueInt32(self->m_group,
                                    XIoPoint_role(self->m_pt), &ptEng))
        return false;
    eng = diffApplyScale(self, ptEng);
    if (!self->m_received || self->m_value != eng) {
        self->m_received = true;
        self->m_value = eng;
        self->m_lastChangeMs = XDateTime_currentMSecsSinceEpoch();
        XDiffPressureGauge_valueChanged_signal(self, eng);
    } else {
        self->m_received = true;
    }
    diffPublishQuality(self);
    return true;
}

/**
 * @brief 把非零陈旧阈值抬到所在块的组级基线（陈旧判定只在通道组）。
 * @note  0 是设备层「永不陈旧」覆盖，不下发——组里 0 = 恢复声明值，语义
 *        不同；组侧基线只能抬长、抬不短，实际门限以组为准。
 */
static void diffRaiseGroupStale(XDiffPressureGauge* self)
{
    if (!self->m_group || !self->m_pt || self->m_staleMs == 0u) return;
    XIoDataGroup_setStaleMs(self->m_group, XIoPoint_blockId(self->m_pt),
                               self->m_staleMs);
}

/* ==================== 内部解挂（detach 与 deinit 共用） ==================== */

static void diffDetachInternal(XDiffPressureGauge* self)
{
    if (!self->m_group) return;
    if (self->m_signalAttached) {
        XObject_disconnect((XObject*)self->m_group,
                             XSignal(XIoDataGroup_blockUpdated_signal),
                             (XObject*)self, VXDiffPressureGauge_onBlockUpdated);
        XObject_disconnect((XObject*)self->m_group,
                             XSignal(XIoDataGroup_qualityChanged_signal),
                             (XObject*)self, VXDiffPressureGauge_onQualityChanged);
        self->m_signalAttached = false;
    }
    if (self->m_pt) {
        self->m_pt = NULL;
        if (self->m_quality) {
            self->m_quality = false;
            XDiffPressureGauge_qualityChanged_signal(self, false);
        }
    }
    self->m_group = NULL;
}

/* ==================== 组信号槽（经 connect 连接，receiver=设备） ==================== */

/**
 * @brief 组块更新槽：按块 id 过滤本设备，读该块里属于本设备的点。
 * @param receiver 连接的接收者（即本设备）；**不是**组，禁止直接强转。
 * @param args 信号参数（uint16_t blockId）。
 * @return 无。
 */
static void VXDiffPressureGauge_onBlockUpdated(XObject* receiver, XVarList* args)
{
    XDiffPressureGauge* self;
    uint16_t blockId;

    if (!receiver || !args) return;
    self = (XDiffPressureGauge*)receiver;
    /* 不用 XVarList_args_1：宏展开是「const type const name」，MSVC 报 C4114。 */
    XVarList_start(args);
    blockId = XVarList_arg(args, uint16_t);
    if (!self->m_pt) return;
    if (XIoPoint_blockId(self->m_pt) != blockId) return;
    diffAbsorbPoint(self);
}

/**
 * @brief 组质量变化槽：掉线/停采/恢复的主动感知（旧巡检定时器的替代）。
 * @param receiver 连接的接收者（即本设备）。
 * @param args 信号参数（uint16_t blockId, int quality）。
 * @return 无。质量值不直接用：统一走组查询评估 + 翻转沿发布。
 */
static void VXDiffPressureGauge_onQualityChanged(XObject* receiver, XVarList* args)
{
    XDiffPressureGauge* self;
    uint16_t blockId;
    int quality;

    if (!receiver || !args) return;
    self = (XDiffPressureGauge*)receiver;
    XVarList_start(args);
    blockId = XVarList_arg(args, uint16_t);
    quality = XVarList_arg(args, int);
    (void)quality;              /* 质量值不直接用：统一走组查询评估 + 翻转沿发布 */
    if (!self->m_pt) return;
    if (XIoPoint_blockId(self->m_pt) != blockId) return;
    diffPublishQuality(self);
}

static void VXDiffPressureGauge_deinit(XObject* obj)
{
    XDiffPressureGauge* self = (XDiffPressureGauge*)obj;

    if (!self) return;
    diffDetachInternal(self);
    XClass_Deinit_Parent(XObject, obj);
}

/* ==================== 虚函数表初始化（单例） ==================== */

XVtable* XDiffPressureGauge_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XDiffPressureGauge)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXDiffPressureGauge_deinit);
    return XVTABLE_DEFAULT;
}

/* ==================== 构造函数 ==================== */

void XDiffPressureGauge_init(XDiffPressureGauge* obj)
{
    if (!obj) return;
    XMemset(obj, 0, sizeof(XDiffPressureGauge));
    XObject_init((XObject*)obj);
    XClassSetVtable(obj, XDiffPressureGauge);
    obj->m_group = NULL;
    obj->m_pt = NULL;
    obj->m_scaleNum = 1;
    obj->m_scaleDen = 1;
    obj->m_scaleOffset = 0;
    obj->m_value = 0;
    obj->m_received = false;
    obj->m_lastChangeMs = 0;
    obj->m_staleMs = XDIFFPRESSURE_DEFAULT_STALE_MS;
    obj->m_signalAttached = false;
    obj->m_quality = false;
}

XDiffPressureGauge* XDiffPressureGauge_create(void)
{
    XDiffPressureGauge* obj = (XDiffPressureGauge*)XMemory_calloc(
        1, sizeof(XDiffPressureGauge), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!obj) return NULL;
    XDiffPressureGauge_init(obj);
    Set_Class_IsHeap(obj, true);
    return obj;
}

/* ==================== 装配 ==================== */

bool XDiffPressureGauge_attach(XDiffPressureGauge* self, XIoDataGroup* group,
                               XIoPoint* pressurePt)
{
    XConnection* conn;

    if (ISNULL(self, "XDiffPressureGauge")) return false;
    if (!group || !pressurePt) return false;
    if (self->m_group == group && self->m_pt == pressurePt) return true;
    diffDetachInternal(self);
    self->m_group = group;
    self->m_pt = pressurePt;
    conn = XObject_connect((XObject*)group,
                             XSignal(XIoDataGroup_blockUpdated_signal),
                             (XObject*)self, VXDiffPressureGauge_onBlockUpdated,
                             XConnectionType_Auto);
    if (!conn) {
        self->m_group = NULL;
        self->m_pt = NULL;
        return false;
    }
    conn = XObject_connect((XObject*)group,
                             XSignal(XIoDataGroup_qualityChanged_signal),
                             (XObject*)self, VXDiffPressureGauge_onQualityChanged,
                             XConnectionType_Auto);
    if (!conn) {
        XObject_disconnect((XObject*)group,
                             XSignal(XIoDataGroup_blockUpdated_signal),
                             (XObject*)self, VXDiffPressureGauge_onBlockUpdated);
        self->m_group = NULL;
        self->m_pt = NULL;
        return false;
    }
    self->m_signalAttached = true;
    diffAbsorbPoint(self);          /* 播种：同步读点当前缓存值落初始快照。 */
    /* [注意] 挂接时不抬组级基线（同温湿度口径）：部署期基线由声明表
     * m_staleMs 承担；运行期以显式 setStaleMs 为准（组侧只能抬长）。 */
    return true;
}

bool XDiffPressureGauge_detach(XDiffPressureGauge* self)
{
    bool had;
    if (ISNULL(self, "XDiffPressureGauge")) return false;
    if (!self->m_group) return false;
    had = (self->m_pt != NULL);
    diffDetachInternal(self);
    return had;
}

/* ==================== 配置 ==================== */

bool XDiffPressureGauge_setScale(XDiffPressureGauge* self,
                                 int32_t num, int32_t den, int32_t offset)
{
    int32_t old;
    if (ISNULL(self, "XDiffPressureGauge")) return false;
    if (den == 0) return false;
    self->m_scaleNum = num;
    self->m_scaleDen = den;
    self->m_scaleOffset = offset;
    /* 立即生效：按点当前工程值重算缓存，变化则重发（调用方可感知标度变更）。 */
    old = self->m_value;
    if (self->m_pt && self->m_received && self->m_group) {
        int32_t ptEng = 0;
        if (XIoDataGroup_valueInt32(self->m_group,
                                       XIoPoint_role(self->m_pt), &ptEng)) {
            self->m_value = diffApplyScale(self, ptEng);
            if (self->m_value != old)
                XDiffPressureGauge_valueChanged_signal(self, self->m_value);
        }
    }
    return true;
}

void XDiffPressureGauge_scale(const XDiffPressureGauge* self,
                              int32_t* outNum, int32_t* outDen, int32_t* outOffset)
{
    if (outNum) *outNum = 0;
    if (outDen) *outDen = 0;
    if (outOffset) *outOffset = 0;
    if (!self) return;
    if (outNum) *outNum = self->m_scaleNum;
    if (outDen) *outDen = self->m_scaleDen;
    if (outOffset) *outOffset = self->m_scaleOffset;
}

bool XDiffPressureGauge_setStaleMs(XDiffPressureGauge* self, uint32_t staleMs)
{
    if (ISNULL(self, "XDiffPressureGauge")) return false;
    self->m_staleMs = staleMs;
    diffRaiseGroupStale(self);
    return true;
}

uint32_t XDiffPressureGauge_staleMs(const XDiffPressureGauge* self)
{
    if (!self) return 0u;
    return self->m_staleMs;
}

/* ==================== 查询 ==================== */

bool XDiffPressureGauge_value(const XDiffPressureGauge* self, int32_t* outEng)
{
    bool valid;
    if (outEng) *outEng = 0;
    if (!self) return false;
    valid = diffEvaluateQuality(self);
    if (valid && outEng)
        *outEng = self->m_value;
    return valid;
}

bool XDiffPressureGauge_isValid(const XDiffPressureGauge* self)
{
    if (!self) return false;
    return diffEvaluateQuality(self);
}

bool XDiffPressureGauge_lastUpdateMs(const XDiffPressureGauge* self, uint64_t* outMs)
{
    if (outMs) *outMs = 0;
    if (!self || !self->m_received) return false;
    if (outMs) *outMs = self->m_lastChangeMs;
    return true;
}

/* ==================== 信号 ==================== */

void* XDiffPressureGauge_valueChanged_signal(XDiffPressureGauge* self, int32_t engValue)
{
    XEmitSignal(self, XDiffPressureGauge_valueChanged_signal,
                XVarList_Create(XVar(int32_t, engValue)), NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

void* XDiffPressureGauge_qualityChanged_signal(XDiffPressureGauge* self, bool valid)
{
    XEmitSignal(self, XDiffPressureGauge_qualityChanged_signal,
                XVarList_Create(XVar(bool, valid)), NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

void* XDiffPressureGauge_errorOccurred_signal(XDiffPressureGauge* self, int error)
{
    XEmitSignal(self, XDiffPressureGauge_errorOccurred_signal,
                XVarList_Create(XVar(int, error)), NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

#endif /* XINDUSTRY_ON && XPRESS_DIFF_ON */
