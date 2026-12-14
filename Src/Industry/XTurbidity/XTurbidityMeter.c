/**
 * @file       XTurbidityMeter.c
 * @brief      浊度仪设备抽象实现。
 * @details    [2026-12-06 XIoData 第 4 代] 与 XFlowMeter.c 同族：订阅组的
 *             块事件（blockUpdated），槽里过滤出本设备的块再读点，整拍重算
 *             → 变化才发 valueChanged；质量按**块**由通道组统一判（组按
 *             「块基线 vs 实际刷新周期 × 3」算陈旧门限），本类只在数据拍与
 *             组 qualityChanged 两处评估、翻转沿发 qualityChanged——本类
 *             不再有巡检定时器，也不再有字节排布知识：32 位量的字序/格式
 *             由装配期选定的声明表数据描述表达，XIoCodec 统一解码，设备
 *             从点读到的已经是工程值（NTU / ℃）。
 *
 *             [原始位模式从哪来] 旧实现把两个原始字按字序拼成 32 位位模式；
 *             第 4 代里设备拿不到"半个量"了，raw 改由**工程值反推**：
 *             Float32 口径下 raw 恒等于 (float)工程值 的 IEEE754 表示
 *             （float→double→float 逐位可逆，真机帧 9.99/0.0449 等回归
 *             逐位成立）；整数口径按除数反推（有舍入，诊断用途足够）。
 *             权威原始字节在块上（XIoBlock_raw），需要逐字节真相时查那里。
 *
 *             [Analog 模式为什么读工程值]
 *             模拟量通道只有一路，点内标度（原始 ADC 码 → 工程量）正是这一级
 *             该做的事，绕过它反而错。本模式读点工程值，再做第二级标度
 *             （工程量 → 0.01NTU 定点）。
 */
#include "XTurbidityMeter.h"

#if XINDUSTRY_ON && XTURBIDITY_ON

#include <string.h>
#include "XMemory.h"
#include "XDateTime.h"
#include "XIoData/XIoDataGroup.h"

/* ==================== 内部常量 ==================== */

#define XTURBIDITY_DEFAULT_STALE_MS     5000u
#define XTURBIDITY_DEFAULT_WORD_DIVISOR 100.0  /**< 整数口径缺省除数（两位小数，记录用）。 */
#define XTURBIDITY_INVALID_BLOCK_ID     0xFFFFu
#define XTURBIDITY_SAMPLE_PERIOD_MS     500u   /**< 缺省采集周期（真机口径，写进声明表）。 */

/* ==================== 声明表（设备型号知识，装配期由调用方挂接） ==================== */
/*
 * 两张表对应现场两台实测机型（口径来源见头文件 [真机实测帧]）：
 *   站 1 WZT-701A      ：数据区起点 0x0000 段长 2 字（4 字节），float32、CDAB。
 *   站 3 ZHEYI-5100ZDY ：数据区起点 0x0000 段长 4 字（8 字节，浊度+水温同刻
 *                        快照），float32、DCBA。
 * 块定位结构与区编号的约定见 XTurbidityMeterBlockAddr 的文档。
 */

/** @brief 站 1 块定位：数据读区、起点 0x0000、段长 2 字。 */
static const XTurbidityMeterBlockAddr s_turbAddrStation1 = {
    XTURBIDITY_METER_AREA_DATA, 0x0000u, 2u
};

static const XIoBlockSpec s_turbBlocksStation1[] = {
    { 0, "turbidity1", 4, XTURBIDITY_SAMPLE_PERIOD_MS, XTURBIDITY_DEFAULT_STALE_MS,
      &s_turbAddrStation1 }
};

static const XIoPointSpec s_turbPointsStation1[] = {
    { 0, 0, 0, XIoAccess_Read, XIO_DESC_ORDER(XIoFormat_F32, XIoByteOrder_CDAB), "ntu" }
};

static const XIoTable s_turbTableStation1 = {
    "浊度仪站1-WZT701A", s_turbBlocksStation1, 1, s_turbPointsStation1, 1
};

/** @brief 站 3 块定位：数据读区、起点 0x0000、段长 4 字（浊度+水温同刻）。 */
static const XTurbidityMeterBlockAddr s_turbAddrStation3 = {
    XTURBIDITY_METER_AREA_DATA, 0x0000u, 4u
};

static const XIoBlockSpec s_turbBlocksStation3[] = {
    { 0, "turbidity3", 8, XTURBIDITY_SAMPLE_PERIOD_MS, XTURBIDITY_DEFAULT_STALE_MS,
      &s_turbAddrStation3 }
};

static const XIoPointSpec s_turbPointsStation3[] = {
    { 0, 0, 0, XIoAccess_Read, XIO_DESC_ORDER(XIoFormat_F32, XIoByteOrder_DCBA), "ntu" },
    { 2, 0, 4, XIoAccess_Read, XIO_DESC_ORDER(XIoFormat_F32, XIoByteOrder_DCBA), "waterTempC" }
};

static const XIoTable s_turbTableStation3 = {
    "浊度仪站3-ZHEYI5100ZDY", s_turbBlocksStation3, 1, s_turbPointsStation3, 2
};

const XIoTable* XTurbidityMeter_ioTableStation1(void)
{
    return &s_turbTableStation1;
}

const XIoTable* XTurbidityMeter_ioTableStation3(void)
{
    return &s_turbTableStation3;
}

/* ==================== 槽前向声明 ==================== */

static void VXTurbidityMeter_onBlockUpdated(XObject* receiver, XVarList* args);
static void VXTurbidityMeter_onQualityChanged(XObject* receiver, XVarList* args);

/* ==================== 质量与位模式 ==================== */

/**
 * @brief 质量评估：已挂接 && 已收到 && 未陈旧。
 * @details 陈旧判据在第 4 代里只剩两种：
 *            · m_staleMs == 0：设备级"不判陈旧"开关——收到过即恒有效；
 *            · 其余：问通道组（组按块基线与实际刷新周期统一判 Good/Stale），
 *              本类不自设巡检定时器、不自算时刻差。
 */
static bool turbidityEvaluateQuality(const XTurbidityMeter* self)
{
    if (!self) return false;
    if (!self->m_group || !self->m_received) return false;
    if (self->m_staleMs == 0u) return true;
    if (!self->m_points[XTurbidityMeterRole_Word0]) return false;
    return XIoDataGroup_isGood(self->m_group,
                                  XIoPoint_role(self->m_points[XTurbidityMeterRole_Word0]));
}

/**
 * @brief 质量发布：翻转沿发 qualityChanged（数据拍与组质量事件共用）。
 */
static void turbidityPublishQuality(XTurbidityMeter* self)
{
    bool q = turbidityEvaluateQuality(self);
    if (self->m_quality == q) return;
    self->m_quality = q;
    XTurbidityMeter_qualityChanged_signal(self, q);
}

/**
 * @brief 由工程值反推 Words 模式的 32 位位模式（诊断用）。
 * @param self 浊度仪（提供格式与除数口径记录）。
 * @param ntu 工程值。
 * @return 位模式。
 * @note Float32 口径逐位可逆（(float)ntu 的 IEEE754 表示）；整数口径按除数
 *       反推，四舍五入有误差——诊断足够，逐字节真相查块上的原始数据。
 */
static uint32_t turbidityRawBitsOf(const XTurbidityMeter* self, double ntu)
{
    switch (self->m_wordFormat) {
    case XTurbidityMeterWordFormat_Int32Scaled: {
        int32_t v;
        double scaled = ntu * self->m_wordDivisor;
        /* 四舍五入到整数再截断到 int32（诊断口径，与正向除法互为逆运算的近似）。 */
        scaled = (scaled < 0.0) ? (scaled - 0.5) : (scaled + 0.5);
        if (scaled > 2147483647.0) scaled = 2147483647.0;
        if (scaled < -2147483648.0) scaled = -2147483648.0;
        v = (int32_t)scaled;
        return (uint32_t)v;

    }
    case XTurbidityMeterWordFormat_UInt32Scaled: {
        double scaled = ntu * self->m_wordDivisor;
        if (scaled < 0.0) scaled = 0.0;
        if (scaled > 4294967295.0) scaled = 4294967295.0;
        return (uint32_t)(scaled + 0.5);
    }
    case XTurbidityMeterWordFormat_Float32:
    default: {
        float f = (float)ntu;
        uint32_t bits;
        XMemcpy(&bits, &f, sizeof(bits));
        return bits;
    }
    }
}

/* ==================== 整拍重算 ==================== */


/**
 * @brief 二级标度换算（Analog 模式）：fixed01 = chEng * num / den + offset。
 * @param self 浊度仪（提供标度）。
 * @param chEng 通道工程值。
 * @return 0.01NTU 定点值。
 * @note int64 中间量防溢出（与 XDiffPressureGauge 同款）。
 */
static int32_t turbidityApplyScale(const XTurbidityMeter* self, int32_t chEng)
{
    int64_t v = (int64_t)chEng * (int64_t)self->m_scaleNum;
    if (self->m_scaleDen != 0)
        v /= (int64_t)self->m_scaleDen;
    v += (int64_t)self->m_scaleOffset;
    return (int32_t)v;
}

/**
 * @brief 整拍重算：按当前形态读点工程值，变化才发 valueChanged。
 * @param self 浊度仪。
 * @note 由本设备的 blockUpdated（或挂接播种）触发：一帧应答整块回填，
 *       块上所有点同源，整拍读到的全部值同一帧。点尚无值时静默返回
 *       （组的质量侧已把块记为 Never，质量翻转沿会另行发布）。
 * @note [温度是可选能力] role 2 已声明才解（站 1 表形态这里是空操作，
 *       站 1 的解码路径一个比特都没变）；水温只在 Words 模式随帧解出。
 */
static void turbidityRefresh(XTurbidityMeter* self)
{
    double ntu = 0.0;
    bool got = false;

    if (!self->m_group || !self->m_points[XTurbidityMeterRole_Word0]) return;

    if (self->m_source == XTurbidityMeterSource_Analog) {
        int32_t chEng = 0;
        if (!XIoDataGroup_valueInt32(
                self->m_group,
                XIoPoint_role(self->m_points[XTurbidityMeterRole_Word0]), &chEng))
            return;
        self->m_analogEng = chEng;
        ntu = (double)turbidityApplyScale(self, chEng) / 100.0;
        got = true;
    } else {
        if (!XIoDataGroup_valueDouble(
                self->m_group,
                XIoPoint_role(self->m_points[XTurbidityMeterRole_Word0]), &ntu))
            return;
        got = true;
    }

    /* 水温（Words 可选）：role 2 已声明且块上有值才更新——缺它按"无温度"
     * 处理，不报错也不解半截（解半截会把"没有的能力"伪装成"读数 0"）。 */
    if (self->m_source == XTurbidityMeterSource_Words &&
        self->m_points[XTurbidityMeterRole_Word2]) {
        double tempC = 0.0;
        if (XIoDataGroup_valueDouble(
                self->m_group,
                XIoPoint_role(self->m_points[XTurbidityMeterRole_Word2]), &tempC)) {
            self->m_tempC = tempC;
            self->m_tempRawBits = turbidityRawBitsOf(self, tempC);
            self->m_tempReceived = true;
        }
    }

    if (got) {
        self->m_lastChangeMs = XDateTime_currentMSecsSinceEpoch();
        self->m_received = true;
        if (self->m_source == XTurbidityMeterSource_Words)
            self->m_rawBits = turbidityRawBitsOf(self, ntu);
        if (self->m_ntu != ntu) {
            self->m_ntu = ntu;
            XTurbidityMeter_valueChanged_signal(self, ntu);
        }
    }
    turbidityPublishQuality(self);
}

/* ==================== 生命周期 ==================== */

/**
 * @brief 内部解挂（detach 与 deinit 共用）。
 */
static void turbidityDetachInternal(XTurbidityMeter* self)
{
    int i;
    if (!self->m_group) return;
    if (self->m_blockAttached) {
        XObject_disconnect((XObject*)self->m_group,
                           XSignal(XIoDataGroup_blockUpdated_signal),
                           (XObject*)self, VXTurbidityMeter_onBlockUpdated);
        XObject_disconnect((XObject*)self->m_group,
                           XSignal(XIoDataGroup_qualityChanged_signal),
                           (XObject*)self, VXTurbidityMeter_onQualityChanged);
        self->m_blockAttached = false;
    }
    for (i = 0; i < (int)XTurbidityMeterRole_Count; ++i) self->m_points[i] = NULL;
    self->m_blockId = XTURBIDITY_INVALID_BLOCK_ID;

    /* 失去数据沿：质量转无效（调用方可见的可见性收敛）。 */
    if (self->m_quality) {
        self->m_quality = false;
        XTurbidityMeter_qualityChanged_signal(self, false);
    }
    self->m_group = NULL;
}

/* ==================== 组信号槽 ==================== */

/**
 * @brief 组块事件槽：块属于本设备才整拍重算。
 * @param receiver 连接的接收者（即本设备）；**不是**组，禁止直接强转。
 * @param args 信号参数（uint16_t blockId）。
 * @return 无。
 * @note [为什么要过滤] 同一组里可能还有别的设备登记的块（多设备共用一组），
 *       不过滤会让他人的数据拍触发本设备的整拍重算——功能上无害但会把
 *       "最近一拍"刷新成不属于本设备的时刻，掩盖真实的陈旧。
 */
static void VXTurbidityMeter_onBlockUpdated(XObject* receiver, XVarList* args)
{
    XTurbidityMeter* self;
    uint16_t blockId = 0;

    if (!receiver || !args) return;
    self = (XTurbidityMeter*)receiver;
    /* 手动解包（同族旧代码用法）：XVarList_args_N 宏的 const const 展开
     * 会报 C4114，这里按类型逐个取参，不引入编译告警。 */
    XVarList_start(args);
    blockId = XVarList_arg(args, uint16_t);
    if (!self->m_group) return;
    if (blockId != self->m_blockId) return;
    turbidityRefresh(self);
}

/**
 * @brief 组质量事件槽：块属于本设备才按当前口径重评估（翻转沿发布）。
 * @param receiver 连接的接收者（即本设备）。
 * @param args 信号参数（uint16_t blockId, int quality）。
 * @return 无。
 * @note 不直接采用事件里的 quality 值：设备级"不判陈旧"（m_staleMs=0）
 *       等口径叠加在组质量之上，统一走 turbidityEvaluateQuality 一处判。
 */
static void VXTurbidityMeter_onQualityChanged(XObject* receiver, XVarList* args)
{
    XTurbidityMeter* self;
    uint16_t blockId = 0;
    int quality = 0;

    if (!receiver || !args) return;
    self = (XTurbidityMeter*)receiver;
    XVarList_start(args);
    blockId = XVarList_arg(args, uint16_t);
    quality = XVarList_arg(args, int);
    (void)quality;
    if (!self->m_group) return;
    if (blockId != self->m_blockId) return;
    turbidityPublishQuality(self);
}

static void VXTurbidityMeter_deinit(XObject* obj)
{
    XTurbidityMeter* self = (XTurbidityMeter*)obj;

    if (!self) return;
    turbidityDetachInternal(self);
    XClass_Deinit_Parent(XObject, obj);
}

/* ==================== 虚函数表初始化（单例） ==================== */

XVtable* XTurbidityMeter_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XTurbidityMeter)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXTurbidityMeter_deinit);
    return XVTABLE_DEFAULT;
}

/* ==================== 构造函数 ==================== */

void XTurbidityMeter_init(XTurbidityMeter* obj)
{
    int i;
    if (!obj) return;
    XMemset(obj, 0, sizeof(XTurbidityMeter));
    XObject_init((XObject*)obj);
    XClassSetVtable(obj, XTurbidityMeter);
    obj->m_group = NULL;
    for (i = 0; i < (int)XTurbidityMeterRole_Count; ++i) obj->m_points[i] = NULL;
    /* 口径记录的缺省值 = 实测真机（站 1：CDAB + Float32）。 */
    obj->m_source = XTurbidityMeterSource_Words;
    obj->m_wordOrder = XTurbidityMeterWordOrder_LowHigh;
    obj->m_wordFormat = XTurbidityMeterWordFormat_Float32;
    obj->m_wordDivisor = XTURBIDITY_DEFAULT_WORD_DIVISOR;
    obj->m_scaleNum = 1;
    obj->m_scaleDen = 1;
    obj->m_scaleOffset = 0;
    obj->m_ntu = 0.0;
    obj->m_rawBits = 0u;
    obj->m_analogEng = 0;
    obj->m_tempC = 0.0;
    obj->m_tempRawBits = 0u;
    obj->m_tempReceived = false;
    obj->m_received = false;
    obj->m_lastChangeMs = 0;
    obj->m_staleMs = XTURBIDITY_DEFAULT_STALE_MS;
    obj->m_blockId = XTURBIDITY_INVALID_BLOCK_ID;
    obj->m_blockAttached = false;
    obj->m_quality = false;
}

XTurbidityMeter* XTurbidityMeter_create(void)
{
    XTurbidityMeter* obj = (XTurbidityMeter*)XMemory_calloc(
        1, sizeof(XTurbidityMeter), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!obj) return NULL;
    XTurbidityMeter_init(obj);
    Set_Class_IsHeap(obj, true);
    return obj;
}

/* ==================== 装配 ==================== */

bool XTurbidityMeter_attach(XTurbidityMeter* self, XIoDataGroup* group)
{
    XConnection* conn;
    XConnection* connQ;
    int i;

    if (ISNULL(self, "XTurbidityMeter")) return false;
    if (!group) return false;
    if (self->m_group == group) return true;
    turbidityDetachInternal(self);
    self->m_group = group;

    /* 按 role 取点：两种形态都必需 role 0（第 4 代里 32 位量是一个点，
     * 字节排布在声明表的数据描述里）；role 2 是可选的水温点。 */
    for (i = 0; i < (int)XTurbidityMeterRole_Count; ++i)
        self->m_points[i] = XIoDataGroup_pointAt(group, (uint16_t)i);

    /* 所需 role 必须存在——缺一个就解不出量，装配错误必须尽早暴露，
     * 不能静默退化成"读到 0 且质量有效"。 */
    if (!self->m_points[XTurbidityMeterRole_Word0]) {
        self->m_group = NULL;
        return false;
    }
    self->m_blockId = XIoPoint_blockId(self->m_points[XTurbidityMeterRole_Word0]);

    /* 订阅组的块事件与质量事件（契约惯用法：Direct + RawReceiver）。 */
    conn = XObject_connect((XObject*)group,
                           XSignal(XIoDataGroup_blockUpdated_signal),
                           (XObject*)self, VXTurbidityMeter_onBlockUpdated,
                           XConnectionType_Direct | XConnectionType_RawReceiver);
    connQ = XObject_connect((XObject*)group,
                            XSignal(XIoDataGroup_qualityChanged_signal),
                            (XObject*)self, VXTurbidityMeter_onQualityChanged,
                            XConnectionType_Direct | XConnectionType_RawReceiver);
    if (!conn || !connQ) {
        /* 订阅失败即整挂失败：设备将成为"收不到任何拍"的哑设备，
         * 比不可用更糟（状态看着在线、数据永不更新）。 */
        if (conn) XObject_disconnect((XObject*)group,
                                     XSignal(XIoDataGroup_blockUpdated_signal),
                                     (XObject*)self, VXTurbidityMeter_onBlockUpdated);
        XTurbidityMeter_errorOccurred_signal(self, XTurbidityMeterError_Internal);
        turbidityDetachInternal(self);
        return false;
    }
    self->m_blockAttached = true;

    /* 设备级陈旧口径（>0）转发为所在块的基线；0=设备侧"不判陈旧"开关，
     * 不动组的基线（组的门限仍按声明值与实际刷新周期统一判）。 */
    if (self->m_staleMs > 0u)
        (void)XIoDataGroup_setStaleMs(group, self->m_blockId, self->m_staleMs);

    turbidityRefresh(self);             /* 播种：点已有值即落初始快照并发信号。 */
    return true;
}

bool XTurbidityMeter_detach(XTurbidityMeter* self)
{
    if (ISNULL(self, "XTurbidityMeter")) return false;
    if (!self->m_group) return false;
    turbidityDetachInternal(self);
    return true;
}

/* ==================== 配置 ==================== */

bool XTurbidityMeter_setSourceMode(XTurbidityMeter* self, XTurbidityMeterSourceMode mode)
{
    if (ISNULL(self, "XTurbidityMeter")) return false;
    if (mode != XTurbidityMeterSource_Words && mode != XTurbidityMeterSource_Analog)
        return false;
    /* 挂接期间换形态会让点表与新模式不匹配（查出来恒 0 且不报错），
     * 故要求先 detach——宁可让调用方多做一步，也不留静默读错的配置口。 */
    if (self->m_group) {
        XTurbidityMeter_errorOccurred_signal(self, XTurbidityMeterError_BadConfig);
        return false;
    }
    self->m_source = mode;
    return true;
}

XTurbidityMeterSourceMode XTurbidityMeter_sourceMode(const XTurbidityMeter* self)
{
    if (!self) return XTurbidityMeterSource_Words;
    return self->m_source;
}

bool XTurbidityMeter_setWordOrder(XTurbidityMeter* self, XTurbidityMeterWordOrder order)
{
    if (ISNULL(self, "XTurbidityMeter")) return false;
    if (order != XTurbidityMeterWordOrder_LowHigh &&
        order != XTurbidityMeterWordOrder_HighLow &&
        order != XTurbidityMeterWordOrder_Dcba)
        return false;
    /* 口径记录：解码由装配期选定的声明表决定，这里只更新记录（换口径=换表）。 */
    self->m_wordOrder = order;
    return true;
}

XTurbidityMeterWordOrder XTurbidityMeter_wordOrder(const XTurbidityMeter* self)
{
    if (!self) return XTurbidityMeterWordOrder_LowHigh;
    return self->m_wordOrder;
}

bool XTurbidityMeter_setWordFormat(XTurbidityMeter* self, XTurbidityMeterWordFormat format)
{
    if (ISNULL(self, "XTurbidityMeter")) return false;
    if (format != XTurbidityMeterWordFormat_Float32 &&
        format != XTurbidityMeterWordFormat_UInt32Scaled &&
        format != XTurbidityMeterWordFormat_Int32Scaled)
        return false;
    self->m_wordFormat = format;
    /* 口径记录变化后诊断位模式随新口径反推（值本身不变，不发信号）。 */
    if (self->m_received && self->m_source == XTurbidityMeterSource_Words) {
        self->m_rawBits = turbidityRawBitsOf(self, self->m_ntu);
        if (self->m_tempReceived)
            self->m_tempRawBits = turbidityRawBitsOf(self, self->m_tempC);
    }
    return true;
}

XTurbidityMeterWordFormat XTurbidityMeter_wordFormat(const XTurbidityMeter* self)
{
    if (!self) return XTurbidityMeterWordFormat_Float32;
    return self->m_wordFormat;
}

bool XTurbidityMeter_setWordDivisor(XTurbidityMeter* self, double divisor)
{
    if (ISNULL(self, "XTurbidityMeter")) return false;
    if (!(divisor > 0.0)) {     /* 同时挡住 0、负数与 NaN。 */
        XTurbidityMeter_errorOccurred_signal(self, XTurbidityMeterError_BadConfig);
        return false;
    }
    self->m_wordDivisor = divisor;
    if (self->m_received && self->m_source == XTurbidityMeterSource_Words) {
        self->m_rawBits = turbidityRawBitsOf(self, self->m_ntu);
        if (self->m_tempReceived)
            self->m_tempRawBits = turbidityRawBitsOf(self, self->m_tempC);
    }
    return true;
}

double XTurbidityMeter_wordDivisor(const XTurbidityMeter* self)
{
    if (!self) return 0.0;
    return self->m_wordDivisor;
}

bool XTurbidityMeter_setScale(XTurbidityMeter* self, int32_t num, int32_t den,
                              int32_t offset)
{
    if (ISNULL(self, "XTurbidityMeter")) return false;
    if (den == 0) {
        XTurbidityMeter_errorOccurred_signal(self, XTurbidityMeterError_BadConfig);
        return false;
    }
    self->m_scaleNum = num;
    self->m_scaleDen = den;
    self->m_scaleOffset = offset;
    /* 业务级二级标度：用已缓存的通道工程值立即重算（值变则发信号）。 */
    if (self->m_group && self->m_source == XTurbidityMeterSource_Analog) {
        double ntu;
        if (self->m_received) {
            ntu = (double)turbidityApplyScale(self, self->m_analogEng) / 100.0;
            if (self->m_ntu != ntu) {
                self->m_ntu = ntu;
                XTurbidityMeter_valueChanged_signal(self, ntu);
            }
        }
    }
    return true;
}

void XTurbidityMeter_scale(const XTurbidityMeter* self, int32_t* outNum,
                           int32_t* outDen, int32_t* outOffset)
{
    if (outNum) *outNum = 0;
    if (outDen) *outDen = 0;
    if (outOffset) *outOffset = 0;
    if (!self) return;
    if (outNum) *outNum = self->m_scaleNum;
    if (outDen) *outDen = self->m_scaleDen;
    if (outOffset) *outOffset = self->m_scaleOffset;
}

bool XTurbidityMeter_setStaleMs(XTurbidityMeter* self, uint32_t staleMs)
{
    if (ISNULL(self, "XTurbidityMeter")) return false;
    self->m_staleMs = staleMs;
    /* 挂接期同步块的基线（>0）；0 是设备级开关，不动组的基线。 */
    if (self->m_group && self->m_blockId != XTURBIDITY_INVALID_BLOCK_ID &&
        staleMs > 0u)
        (void)XIoDataGroup_setStaleMs(self->m_group, self->m_blockId, staleMs);
    turbidityPublishQuality(self);
    return true;
}

uint32_t XTurbidityMeter_staleMs(const XTurbidityMeter* self)
{
    if (!self) return 0u;
    return self->m_staleMs;
}

/* ==================== 查询 ==================== */

bool XTurbidityMeter_value(const XTurbidityMeter* self, double* outNtu)
{
    bool valid;
    if (outNtu) *outNtu = 0.0;
    if (!self || !self->m_group) return false;
    valid = turbidityEvaluateQuality(self);
    if (valid && outNtu) *outNtu = self->m_ntu;
    return valid;
}

bool XTurbidityMeter_temperature(const XTurbidityMeter* self, double* outTempC)
{
    if (outTempC) *outTempC = 0.0;
    if (!self || !self->m_group) return false;
    if (!self->m_tempReceived) return false;
    if (outTempC) *outTempC = self->m_tempC;
    return true;
}

bool XTurbidityMeter_isValid(const XTurbidityMeter* self)
{
    if (!self) return false;
    return turbidityEvaluateQuality(self);
}

bool XTurbidityMeter_lastUpdateMs(const XTurbidityMeter* self, uint64_t* outMs)
{
    if (outMs) *outMs = 0;
    if (!self || !self->m_received) return false;
    if (outMs) *outMs = self->m_lastChangeMs;
    return true;
}

bool XTurbidityMeter_rawWords(const XTurbidityMeter* self, uint32_t* outBits)
{
    if (outBits) *outBits = 0;
    if (!self || self->m_source != XTurbidityMeterSource_Words) return false;
    if (!self->m_received) return false;
    if (outBits) *outBits = self->m_rawBits;
    return true;
}

bool XTurbidityMeter_rawTemperature(const XTurbidityMeter* self, uint32_t* outBits)
{
    if (outBits) *outBits = 0;
    if (!self || self->m_source != XTurbidityMeterSource_Words) return false;
    if (!self->m_tempReceived) return false;
    if (outBits) *outBits = self->m_tempRawBits;
    return true;
}

bool XTurbidityMeter_rawAnalog(const XTurbidityMeter* self, int32_t* outEng)
{
    if (outEng) *outEng = 0;
    if (!self || self->m_source != XTurbidityMeterSource_Analog) return false;
    if (!self->m_received) return false;
    if (outEng) *outEng = self->m_analogEng;
    return true;
}

/* ==================== 信号 ==================== */

/**
 * @brief 发射一个已建参数列表的信号（统一所有权收口）。
 * @details 与 XFlowMeter 同款：不能照抄 XEmitSignal 宏的写法（宏把
 *          XVarList_Create 作为实参传给有 m_signalSlot 守卫的 if，未连接时
 *          根本不去求值、不分配）；本类若先显式建列表再传，无接收者时列表
 *          就无人释放。故此处统一：无信号槽则就地释放，有则交给 emit。
 */
static void turbidityEmit(XTurbidityMeter* self, size_t signal, XVarList* args)
{
    if (!args) return;
    if (!self || !((XObject*)self)->m_signalSlot) {
        XVarList_delete(args);
        return;
    }
    XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                       XEVENT_PRIORITY_NORMAL);
}

void* XTurbidityMeter_valueChanged_signal(XTurbidityMeter* self, double ntu)
{
    double v = ntu;
    turbidityEmit(self, (size_t)XTurbidityMeter_valueChanged_signal,
                  XVarList_Create(XVar(double, v)));
    return (void*)(size_t)XTurbidityMeter_valueChanged_signal;
}

void* XTurbidityMeter_qualityChanged_signal(XTurbidityMeter* self, bool valid)
{
    bool v = valid;
    turbidityEmit(self, (size_t)XTurbidityMeter_qualityChanged_signal,
                  XVarList_Create(XVar(bool, v)));
    return (void*)(size_t)XTurbidityMeter_qualityChanged_signal;
}

void* XTurbidityMeter_errorOccurred_signal(XTurbidityMeter* self, int error)
{
    int e = error;
    turbidityEmit(self, (size_t)XTurbidityMeter_errorOccurred_signal,
                  XVarList_Create(XVar(int, e)));
    return (void*)(size_t)XTurbidityMeter_errorOccurred_signal;
}

#endif /* XINDUSTRY_ON && XTURBIDITY_ON */
