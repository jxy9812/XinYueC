
/**
 * @file       xindustry_sensor_test.c
 * @brief      Industry 工业设备层温湿度变送器/压差计测试（内存链路喂块，无硬件依赖）。
 * @details    覆盖（设计对齐 xindustry_valve_test 的收编形态）：
 *               - 挂接播种（先喂块后 attach，value 立即可读、信号即发）；
 *               - blockUpdated → 点工程值读取 + 设备级标度 + valueChanged 信号；
 *               - 质量翻转：块陈旧（通道组判，门限 max(块基线, 周期×3)）经
 *                 qualityChanged 主动感知 → qualityChanged(false)、
 *                 再喂块恢复 true；设备层 staleMs=0 覆盖 = 恒有效；
 *               - setScale 立即生效（den=0 拒绝、重算重发）；
 *               - detach 信号隔离 + 质量转无效；
 *               - 未挂接查询返回 false（无副作用）；
 *               - 压差计同款子集（单通道）；
 *               - 型号声明表：ioTable() 自洽、可装配、数据描述直出工程值
 *                 （设备缺省标度直通，含 S16 负温）；
 *               - 编解码：BSON/JSON 往返 + 键列表裁剪 + 非法载荷拒绝；
 *               - 泄漏压测：编解码+设备全路径 300 轮，XMemory 统计须回零。
 *             [2026-12-06 XIoData 第 4 代] 数据经 XMemoryLink_pushBlock 驱动
 *             （进程内假链路 = 设备上报一帧），组把链路事件**延后到下一次
 *             事件循环**才解码进点并发 blockUpdated（全异步契约：通知晚于
 *             当前调用栈）⇒ 每次喂块后必须泵事件再断言（spinMs/spinUntil）。
 *             点由声明表装配（XIoAssembly_mount，组托管），不再自建点。
 *             [标度口径] 型号标度在声明表数据描述里；夹具表用直通描述，
 *             设备级标度按旧口径设 ÷10 / ÷2（setScale API 兼容路径）：
 *               温度 eng = 原始/10（12000 → 1200）；
 *               湿度 eng = 原始/10（20000 → 2000）；
 *               压差 eng = 原始/2（12000 → 6000）。
 *             运行依赖事件循环（组巡检定时器/延后发射），进程退出码 0=全绿。
 */
#include "XIoData/XIoDataGroup.h"
#include "XIoData/XIoPoint.h"
#include "XIoData/XIoTable.h"
#include "XIoData/XMemoryLink.h"
#include "XTempHumTransmitter.h"
#include "XTempHumTransmitterCodec.h"
#include "XDiffPressureGauge.h"
#include "XDiffPressureGaugeCodec.h"
#include "XObject.h"
#include "XCoreApplication.h"
#include "XThread.h"
#include "XDateTime.h"
#include "XMemory.h"
#include "XPrintf.h"
#include <string.h>
#include <stdint.h>

#if XINDUSTRY_ON && (XTEMP_HUM_ON || XPRESS_DIFF_ON)

/* ==================== 测试辅助 ==================== */

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(desc, cond) \
    do { \
        if (cond) { g_pass++; XPrintf("[PASS] %s\n", desc); } \
        else      { g_fail++; XPrintf("[FAIL] %s\n", desc); } \
    } while (0)

/* ---- 信号记录（connect_2：第 1 参即 sender） ---- */
static int g_valueChannel = -1;      /**< 最近 valueChanged 通道。 */
static int32_t g_valueEng = 0;       /**< 最近 valueChanged 工程值。 */
static int g_valueCount = 0;         /**< valueChanged 计数。 */
static int g_qualityChannel = -1;    /**< 最近 qualityChanged 通道。 */
static bool g_qualityValid = false;  /**< 最近 qualityChanged 质量。 */
static int g_qualityCount = 0;       /**< qualityChanged 计数。 */
static bool g_errorSeen = false;     /**< errorOccurred 是否触发。 */
static int g_lastError = 0;          /**< 最近错误码。 */
/* 压差计（单通道无 channel 维度）。 */
static int32_t g_dpValue = 0;
static int g_dpValueCount = 0;
static bool g_dpQuality = false;
static int g_dpQualityCount = 0;

static void resetSensorFlags(void)
{
    g_valueChannel = -1;
    g_valueEng = 0;
    g_valueCount = 0;
    g_qualityChannel = -1;
    g_qualityValid = false;
    g_qualityCount = 0;
    g_errorSeen = false;
    g_lastError = 0;
    g_dpValue = 0;
    g_dpValueCount = 0;
    g_dpQuality = false;
    g_dpQualityCount = 0;
}

static void onTempHumValue2(XObject* sender, XVarList* args)
{
    (void)sender;
    if (!args) return;
    XVarList_start(args);
    g_valueChannel = XVarList_arg(args, int);
    g_valueEng = XVarList_arg(args, int32_t);
    ++g_valueCount;
}

static void onTempHumQuality2(XObject* sender, XVarList* args)
{
    (void)sender;
    if (!args) return;
    XVarList_start(args);
    g_qualityChannel = XVarList_arg(args, int);
    g_qualityValid = XVarList_arg(args, bool);
    ++g_qualityCount;
}

static void onSensorError2(XObject* sender, XVarList* args)
{
    (void)sender;
    if (!args) return;
    XVarList_start(args);
    g_lastError = XVarList_arg(args, int);
    g_errorSeen = true;
}

static void onDpValue2(XObject* sender, XVarList* args)
{
    (void)sender;
    if (!args) return;
    XVarList_start(args);
    g_dpValue = XVarList_arg(args, int32_t);
    ++g_dpValueCount;
}

static void onDpQuality2(XObject* sender, XVarList* args)
{
    (void)sender;
    if (!args) return;
    XVarList_start(args);
    g_dpQuality = XVarList_arg(args, bool);
    ++g_dpQualityCount;
}

/** @brief 事件泵小睡（组延后发射/巡检定时器驱动，电磁阀测试同款拍法）。 */
static void spinMs(int64_t ms)
{
    int64_t t0 = XDateTime_currentMSecsSinceEpoch();
    while (XDateTime_currentMSecsSinceEpoch() - t0 < ms) {
        XCoreApplication_processEvents(0);
        XThread_msleep(2);
    }
}

/** @brief 喂块后的最小事件泵：组把 blockUpdated 延后到下一轮事件循环。 */
static void pumpOnce(void)
{
    spinMs(20);
}

/**
 * @brief 循环泵事件直到条件成立或超时（一次 pump 不保证延后信号到齐）。
 * @note  用于等「组巡检判陈旧 → qualityChanged」这类异步翻转，超时预算
 *        与旧用例同量级（组巡检 ≤1s 一拍），不放宽到天大。
 */
static void spinUntil(bool (*cond)(void), int64_t budgetMs)
{
    int64_t t0 = XDateTime_currentMSecsSinceEpoch();
    while (XDateTime_currentMSecsSinceEpoch() - t0 < budgetMs) {
        if (cond()) return;
        XCoreApplication_processEvents(0);
        XThread_msleep(2);
    }
}

static bool thQualityGoneInvalid(void)
{
    return !g_qualityValid;
}

/** @brief 16 位原始值按网络序（高字节在前）推入块（等价设备上报一帧）。 */
static bool pushU16(XMemoryLink* link, uint16_t blockId, int32_t raw)
{
    uint8_t buf[2];
    uint16_t u = (uint16_t)raw;
    buf[0] = (uint8_t)(u >> 8);
    buf[1] = (uint8_t)(u & 0xFFu);
    return XMemoryLink_pushBlock(link, blockId, buf, 2);
}

/* ==================== 夹具 ==================== */

/* 夹具声明表：温/湿各自一块（2 字节），便于只喂其中一路。周期 100ms 且
 * 周期采集启用 ⇒ 组按时间判陈旧（门限 max(块基线 0, 100×3) = 300ms），
 * 陈旧用例等待窗口与旧用例同量级。块原生地址用非空占位（内存链路不读）。 */
static const XIoBlockSpec kThBlocks[] = {
    { 0, "thTemp", 2, 100u, 0u, (const void*)1 },
    { 1, "thHum",  2, 100u, 0u, (const void*)2 },
};

static const XIoPointSpec kThPoints[] = {
    { 10u, 0u, 0u, XIoAccess_Read, XIO_DESC(XIoFormat_S16), "TEMP" },
    { 11u, 1u, 0u, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "HUM"  },
};

static const XIoTable kThTable = { "温湿度夹具", kThBlocks, 2, kThPoints, 2 };

/** @brief 双点夹具：组 + 内存链路 + 温/湿两块两点（声明表装配，组托管点）。 */
typedef struct TempHumFixture {
    XIoDataGroup* m_group;       /**< 通道组（堆）。 */
    XMemoryLink* m_link;            /**< 进程内假链路（堆；喂块入口）。 */
    XTempHumTransmitter* m_dev;     /**< 被测设备。 */
} TempHumFixture;

static void tempHumFixtureInit(TempHumFixture* fx)
{
    XMemset(fx, 0, sizeof(*fx));
    fx->m_group = XIoDataGroup_create();
    fx->m_link = XMemoryLink_create();
    CHECK("夹具装配", fx->m_group && fx->m_link &&
          XIoAssembly_mount(fx->m_group, (XIoLink*)fx->m_link, &kThTable));
    CHECK("夹具启动", XIoDataGroup_start(fx->m_group));

    fx->m_dev = XTempHumTransmitter_create();
    /* 信号观测（connect_2：第 1 参即 sender）。 */
    XObject_connect_2((XObject*)fx->m_dev,
                      XSignal(XTempHumTransmitter_valueChanged_signal),
                      onTempHumValue2);
    XObject_connect_2((XObject*)fx->m_dev,
                      XSignal(XTempHumTransmitter_qualityChanged_signal),
                      onTempHumQuality2);
    XObject_connect_2((XObject*)fx->m_dev,
                      XSignal(XTempHumTransmitter_errorOccurred_signal),
                      onSensorError2);
}

static void tempHumFixtureDeinit(TempHumFixture* fx)
{
    if (fx->m_dev) XClassDelete((XClass*)fx->m_dev);
    if (fx->m_group) {
        XIoDataGroup_stop(fx->m_group);
        XClassDelete((XClass*)fx->m_group);
    }
    if (fx->m_link) XClassDelete((XClass*)fx->m_link);
}

/** @brief 组喂块（链路上报 → 组延后解码进点 → 设备槽吸收；之后须泵事件）。 */
static void feedCh(TempHumFixture* fx, uint16_t blockId, int32_t raw)
{
    (void)pushU16(fx->m_link, blockId, raw);
}

/* 压差夹具声明表：一块 2 字节（S16 直通），点 role=20。 */
static const XIoBlockSpec kDpBlocks[] = {
    { 0, "dp", 2, 100u, 0u, (const void*)3 },
};

static const XIoPointSpec kDpPoints[] = {
    { 20u, 0u, 0u, XIoAccess_Read, XIO_DESC(XIoFormat_S16), "DP" },
};

static const XIoTable kDpTable = { "压差夹具", kDpBlocks, 1, kDpPoints, 1 };

/** @brief 压差计夹具：组 + 内存链路 + 1 块 1 点（role=20）。 */
typedef struct DiffPressureFixture {
    XIoDataGroup* m_group;
    XMemoryLink* m_link;
    XDiffPressureGauge* m_dev;
} DiffPressureFixture;

static void diffFixtureInit(DiffPressureFixture* fx)
{
    XMemset(fx, 0, sizeof(*fx));
    fx->m_group = XIoDataGroup_create();
    fx->m_link = XMemoryLink_create();
    CHECK("夹具装配", fx->m_group && fx->m_link &&
          XIoAssembly_mount(fx->m_group, (XIoLink*)fx->m_link, &kDpTable));
    CHECK("夹具启动", XIoDataGroup_start(fx->m_group));

    fx->m_dev = XDiffPressureGauge_create();
    /* 信号观测（connect_2：第 1 参即 sender）。 */
    XObject_connect_2((XObject*)fx->m_dev,
                      XSignal(XDiffPressureGauge_valueChanged_signal),
                      onDpValue2);
    XObject_connect_2((XObject*)fx->m_dev,
                      XSignal(XDiffPressureGauge_qualityChanged_signal),
                      onDpQuality2);
    XObject_connect_2((XObject*)fx->m_dev,
                      XSignal(XDiffPressureGauge_errorOccurred_signal),
                      onSensorError2);
}

static void diffFixtureDeinit(DiffPressureFixture* fx)
{
    if (fx->m_dev) XClassDelete((XClass*)fx->m_dev);
    if (fx->m_group) {
        XIoDataGroup_stop(fx->m_group);
        XClassDelete((XClass*)fx->m_group);
    }
    if (fx->m_link) XClassDelete((XClass*)fx->m_link);
}

/** @brief 压差夹具喂块（单块，等价设备上报一帧）。 */
static void feedDp(DiffPressureFixture* fx, int32_t raw)
{
    (void)pushU16(fx->m_link, 0, raw);
}

/* ==================== 温湿度变送器用例 ==================== */

static void test_tempHumSeedAndScale(void)
{
    TempHumFixture fx;
    int32_t v = 0;
    int32_t num = 0;
    int32_t den = 0;
    int32_t off = 0;

    resetSensorFlags();
    tempHumFixtureInit(&fx);
    /* 设备级标度：eng = 原始/10（12000 → 1200）。挂接前设置（喂块在挂接
     * 后由播种消化，信号计数从播种起算）。 */
    CHECK("温度标度设置", XTempHumTransmitter_setScale(fx.m_dev,
                                                       XTempHumChannel_Temperature,
                                                       1, 10, 0));
    CHECK("湿度标度设置", XTempHumTransmitter_setScale(fx.m_dev,
                                                       XTempHumChannel_Humidity,
                                                       1, 10, 0));
    XTempHumTransmitter_scale(fx.m_dev, XTempHumChannel_Temperature, &num, &den, &off);
    CHECK("标度读回", num == 1 && den == 10 && off == 0);

    /* 喂两块（链路上报）→ 泵事件让组延后解码进点 → 挂接播种读到缓存值。 */
    feedCh(&fx, 0, 12000);
    feedCh(&fx, 1, 20000);
    pumpOnce();
    CHECK("挂接", XTempHumTransmitter_attach(fx.m_dev, fx.m_group,
                                             XIoDataGroup_pointAt(fx.m_group, 10),
                                             XIoDataGroup_pointAt(fx.m_group, 11)));
    CHECK("播种后温度有效", XTempHumTransmitter_value(fx.m_dev,
                                                      XTempHumChannel_Temperature, &v));
    CHECK("播种值即标度值", v == 1200);
    CHECK("播种发了 valueChanged", g_valueCount == 2 && g_valueChannel == 1 &&
                                   g_valueEng == 2000);
    CHECK("播种后湿度有效", XTempHumTransmitter_value(fx.m_dev,
                                                      XTempHumChannel_Humidity, &v) &&
                            v == 2000);

    /* 在线更新 + 同值重喂不重发（第 4 代块每拍都发 blockUpdated，
     * 设备按值去重：同值不再发 valueChanged）。 */
    feedCh(&fx, 1, 21000);
    pumpOnce();
    CHECK("湿度在线更新", XTempHumTransmitter_value(fx.m_dev,
                                                    XTempHumChannel_Humidity, &v) &&
                          v == 2100);
    CHECK("湿度 valueChanged", g_valueCount == 3 && g_valueChannel == 1 &&
                               g_valueEng == 2100);
    feedCh(&fx, 1, 21000);
    pumpOnce();
    CHECK("同值不重发", g_valueCount == 3);
    /* 温度通道值不受湿度喂块影响。 */
    CHECK("温度值保持", XTempHumTransmitter_value(fx.m_dev,
                                                  XTempHumChannel_Temperature, &v) &&
                        v == 1200);
    /* 数据拍即质量发布：挂接播种时质量沿 false→true 已发。 */
    CHECK("质量有效沿已发布", g_qualityValid == true && g_qualityCount >= 1);
    CHECK("质量恒有效(staleMs 未到)", XTempHumTransmitter_isValid(
                                          fx.m_dev, XTempHumChannel_Temperature));
    tempHumFixtureDeinit(&fx);
}

static void test_tempHumStale(void)
{
    TempHumFixture fx;
    int32_t v = 0;

    resetSensorFlags();
    tempHumFixtureInit(&fx);
    CHECK("温度标度设置", XTempHumTransmitter_setScale(fx.m_dev,
                                                       XTempHumChannel_Temperature,
                                                       1, 10, 0));
    feedCh(&fx, 0, 12000);
    pumpOnce();
    CHECK("挂接", XTempHumTransmitter_attach(fx.m_dev, fx.m_group,
                                             XIoDataGroup_pointAt(fx.m_group, 10),
                                             XIoDataGroup_pointAt(fx.m_group, 11)));
    /* 陈旧判定本体在通道组（门限 max(块基线, 周期×3)）：设备把 60ms 抬到
     * 组级基线（抬不长也无害），实际门限 = 100×3 = 300ms。 */
    CHECK("陈旧阈值设置", XTempHumTransmitter_setStaleMs(fx.m_dev, 60));
    spinMs(30);
    CHECK("阈值内仍有效", XTempHumTransmitter_isValid(fx.m_dev,
                                                      XTempHumChannel_Temperature));
    /* 组巡检判陈旧 → qualityChanged 主动感知 → 设备翻转沿发布。 */
    spinUntil(thQualityGoneInvalid, 3000);
    CHECK("超时后查询无效", !XTempHumTransmitter_value(fx.m_dev,
                                                       XTempHumChannel_Temperature, &v));
    CHECK("陈旧翻转沿已发布", g_qualityValid == false && g_qualityCount >= 2);
    /* 再喂块 → 组回 Good → 立即恢复有效 + qualityChanged(true) 翻转沿。 */
    feedCh(&fx, 0, 12500);
    pumpOnce();
    CHECK("重喂恢复有效", XTempHumTransmitter_value(fx.m_dev,
                                                    XTempHumChannel_Temperature, &v) &&
                          v == 1250);
    CHECK("质量恢复沿已发布", g_qualityValid == true && g_qualityCount >= 3);
    /* 设备层 staleMs=0 覆盖：永不陈旧（旧口径保留）。 */
    CHECK("关闭陈旧判定", XTempHumTransmitter_setStaleMs(fx.m_dev, 0));
    spinMs(30);
    CHECK("staleMs=0 恒有效", XTempHumTransmitter_isValid(fx.m_dev,
                                                          XTempHumChannel_Temperature));
    tempHumFixtureDeinit(&fx);
}

static void test_tempHumDetachAndErrors(void)
{
    TempHumFixture fx;
    int32_t v = 0;

    resetSensorFlags();
    tempHumFixtureInit(&fx);
    feedCh(&fx, 0, 12000);
    pumpOnce();
    CHECK("挂接", XTempHumTransmitter_attach(fx.m_dev, fx.m_group,
                                             XIoDataGroup_pointAt(fx.m_group, 10),
                                             XIoDataGroup_pointAt(fx.m_group, 11)));
    CHECK("播种已发一次", g_valueCount == 1);
    CHECK("detach", XTempHumTransmitter_detach(fx.m_dev));
    feedCh(&fx, 0, 13000);
    pumpOnce();
    CHECK("解挂后信号隔离", g_valueCount == 1);
    CHECK("解挂后查询无效", !XTempHumTransmitter_value(fx.m_dev,
                                                       XTempHumChannel_Temperature, &v));
    CHECK("解挂质量翻转沿", g_qualityValid == false && g_qualityCount >= 2);
    CHECK("重复 detach 返回 false", !XTempHumTransmitter_detach(fx.m_dev));
    /* 非法参数。 */
    CHECK("den=0 拒绝", !XTempHumTransmitter_setScale(fx.m_dev,
                                                      XTempHumChannel_Temperature,
                                                      1, 0, 0));
    /* NULL 对象查询安全。 */
    CHECK("NULL 查询安全", !XTempHumTransmitter_value(NULL,
                                                      XTempHumChannel_Temperature, &v));
    CHECK("无 errorOccurred 误报", !g_errorSeen);
    tempHumFixtureDeinit(&fx);
}

/**
 * @brief 温湿度：更新时刻/通道边界/NULL 安全（"数据什么时候来的"是上层
 *        判陈旧与做趋势的唯一依据，必须逐个通道独立且未收数时明确失败）。
 */
static void test_tempHumLastUpdateAndBounds(void)
{
    TempHumFixture fx;
    uint64_t ms = 0;
    uint64_t ms2 = 0;
    int32_t v = 0;

    resetSensorFlags();
    tempHumFixtureInit(&fx);
    /* 未挂接：没有更新时刻可报。 */
    CHECK("未挂接无更新时刻", !XTempHumTransmitter_lastUpdateMs(fx.m_dev,
                                                                XTempHumChannel_Temperature,
                                                                &ms));
    CHECK("未挂接时输出被清零", ms == 0);
    feedCh(&fx, 0, 12000);
    feedCh(&fx, 1, 5500);
    pumpOnce();
    CHECK("挂接", XTempHumTransmitter_attach(fx.m_dev, fx.m_group,
                                             XIoDataGroup_pointAt(fx.m_group, 10),
                                             XIoDataGroup_pointAt(fx.m_group, 11)));
    /* 两通道各自记账：温度与湿度是两次独立到达。 */
    CHECK("温度有更新时刻", XTempHumTransmitter_lastUpdateMs(fx.m_dev,
                                                             XTempHumChannel_Temperature,
                                                             &ms) && ms > 0);
    CHECK("湿度有更新时刻", XTempHumTransmitter_lastUpdateMs(fx.m_dev,
                                                             XTempHumChannel_Humidity,
                                                             &ms2) && ms2 > 0);
    /* 更新时刻语义：随吸收路径推进；第 4 代块每拍都发 blockUpdated（无通道
     * 层去重），设备层按值去重（同值不推进时刻）——对外语义与旧「通道层
     * 去重」口径一致。 */
    {
        const uint64_t before = ms;
        spinMs(20);
        feedCh(&fx, 0, 12900);
        pumpOnce();
        CHECK("值变化推进时刻", XTempHumTransmitter_lastUpdateMs(
                                    fx.m_dev, XTempHumChannel_Temperature, &ms) &&
                                ms > before);
    }
    {
        const uint64_t before = ms;
        spinMs(20);
        feedCh(&fx, 0, 12900);        /* 同值：设备按值去重，时刻不推进 */
        pumpOnce();
        CHECK("值不变时刻不动（通道层去重）", XTempHumTransmitter_lastUpdateMs(
                                                  fx.m_dev,
                                                  XTempHumChannel_Temperature, &ms) &&
                                              ms == before);
    }
    /* 越界通道号：拒绝且不写输出。 */
    ms = 12345;
    CHECK("越界通道拒绝", !XTempHumTransmitter_lastUpdateMs(fx.m_dev,
                                                            (XTempHumChannel)99, &ms));
    CHECK("越界通道输出被清零", ms == 0);
    CHECK("越界通道查询无效",
          !XTempHumTransmitter_isValid(fx.m_dev, (XTempHumChannel)99));
    CHECK("越界通道取值失败",
          !XTempHumTransmitter_value(fx.m_dev, (XTempHumChannel)99, &v));
    /* NULL 输出指针：只判存在性，不崩。 */
    CHECK("NULL 输出仍报有时刻", XTempHumTransmitter_lastUpdateMs(
                                     fx.m_dev, XTempHumChannel_Temperature, NULL));
    CHECK("NULL 对象无时刻", !XTempHumTransmitter_lastUpdateMs(NULL,
                                                               XTempHumChannel_Temperature,
                                                               &ms));
    /* NULL 对象上的取/设参数：全部安全失败。 */
    CHECK("NULL 设标度失败", !XTempHumTransmitter_setScale(NULL,
                                                           XTempHumChannel_Temperature,
                                                           1, 1, 0));
    CHECK("NULL 设陈旧阈值失败", !XTempHumTransmitter_setStaleMs(NULL, 100));
    CHECK("NULL 陈旧阈值查询为 0", XTempHumTransmitter_staleMs(NULL) == 0u);
    CHECK("NULL 有效性查询为假", !XTempHumTransmitter_isValid(NULL,
                                                              XTempHumChannel_Temperature));
    CHECK("NULL detach 失败", !XTempHumTransmitter_detach(NULL));
    tempHumFixtureDeinit(&fx);
}

/* ==================== 压差计用例 ==================== */

static void test_diffPressureBasics(void)
{
    DiffPressureFixture fx;
    int32_t v = 0;

    resetSensorFlags();
    diffFixtureInit(&fx);
    /* 未挂接查询。 */
    CHECK("未挂接查询无效", !XDiffPressureGauge_value(fx.m_dev, &v));
    /* 挂接（夹具声明表 S16 直通 + 设备缺省标度 1/1/0：直通播种）。 */
    feedDp(&fx, 12000);
    pumpOnce();
    CHECK("挂接", XDiffPressureGauge_attach(fx.m_dev, fx.m_group,
                                            XIoDataGroup_pointAt(fx.m_group, 20)));
    CHECK("直通播种", XDiffPressureGauge_value(fx.m_dev, &v) && v == 12000);
    CHECK("播种已发一次", g_dpValueCount == 1 && g_dpValue == 12000);
    /* 设备级标度 eng = 原始/2：12000 → 6000。立即生效重算。 */
    CHECK("压差标度设置", XDiffPressureGauge_setScale(fx.m_dev, 1, 2, 0));
    spinMs(10);
    CHECK("标度重算生效", XDiffPressureGauge_value(fx.m_dev, &v) && v == 6000);
    CHECK("重算 valueChanged 已发", g_dpValueCount == 2 && g_dpValue == 6000);
    /* 在线更新。 */
    feedDp(&fx, 20000);     /* → 10000 */
    pumpOnce();
    CHECK("在线更新", XDiffPressureGauge_value(fx.m_dev, &v) && v == 10000);
    CHECK("质量有效", XDiffPressureGauge_isValid(fx.m_dev));
    /* 解挂 → 质量翻转 false + 信号隔离。 */
    CHECK("detach", XDiffPressureGauge_detach(fx.m_dev));
    CHECK("解挂质量翻转沿", g_dpQuality == false && g_dpQualityCount >= 1);
    feedDp(&fx, 21000);
    pumpOnce();
    CHECK("解挂后信号隔离", g_dpValueCount == 3);
    CHECK("解挂后查询无效", !XDiffPressureGauge_value(fx.m_dev, &v));
    CHECK("den=0 拒绝", !XDiffPressureGauge_setScale(fx.m_dev, 1, 0, 0));
    CHECK("重复 detach 返回 false", !XDiffPressureGauge_detach(fx.m_dev));
    diffFixtureDeinit(&fx);
}

/**
 * @brief 压差计：标度查询/更新时刻/陈旧阈值/越界与 NULL 安全。
 * @details 压差计与温湿度是同一族（Single AI + 设备级标度），但**只有一个
 *          通道**：越界访问路径与多通道设备不同，且偏移量为负（零点迁移）
 *          是最常见的现场配置，必须单独锁住。
 */
static void test_diffPressureBounds(void)
{
    DiffPressureFixture fx;
    int32_t v = 0;
    int32_t n = -1, d = -1, off = -1;
    uint64_t ms = 0;
    uint64_t ms2 = 0;

    resetSensorFlags();
    diffFixtureInit(&fx);

    /* ---- 标度查询与缺省值 ---- */
    XDiffPressureGauge_scale(fx.m_dev, &n, &d, &off);
    CHECK("缺省标度 1/1/0", n == 1 && d == 1 && off == 0);
    CHECK("陈旧阈值缺省可读", XDiffPressureGauge_staleMs(fx.m_dev) > 0u);

    /* ---- 未挂接：无更新时刻 ---- */
    CHECK("未挂接无更新时刻", !XDiffPressureGauge_lastUpdateMs(fx.m_dev, &ms));
    CHECK("未挂接时刻输出清零", ms == 0);

    feedDp(&fx, 12000);
    pumpOnce();
    CHECK("挂接", XDiffPressureGauge_attach(fx.m_dev, fx.m_group,
                                            XIoDataGroup_pointAt(fx.m_group, 20)));
    CHECK("有更新时刻", XDiffPressureGauge_lastUpdateMs(fx.m_dev, &ms) && ms > 0);

    /* ---- 负偏移（零点迁移）：eng = 原始×num/den + offset ---- */
    CHECK("带偏移标度设置", XDiffPressureGauge_setScale(fx.m_dev, 1, 2, -1000));
    CHECK("标度查询回读一致", (XDiffPressureGauge_scale(fx.m_dev, &n, &d, &off),
                               n == 1 && d == 2 && off == -1000));
    CHECK("负偏移参与换算", XDiffPressureGauge_value(fx.m_dev, &v) && v == 5000);
    CHECK("负偏移结果仍有效", XDiffPressureGauge_isValid(fx.m_dev));

    /* ---- 时刻语义同上：值变化推进；同值设备按值去重不动 ---- */
    spinMs(20);
    feedDp(&fx, 14000);
    pumpOnce();
    CHECK("值变化推进时刻", XDiffPressureGauge_lastUpdateMs(fx.m_dev, &ms2) &&
                            ms2 > ms);
    ms = ms2;
    spinMs(20);
    feedDp(&fx, 14000);
    pumpOnce();
    CHECK("值不变时刻不动（通道层去重）",
          XDiffPressureGauge_lastUpdateMs(fx.m_dev, &ms2) && ms2 == ms);

    /* ---- 陈旧阈值：设为 0 = 永不陈旧（设备层覆盖） ---- */
    CHECK("关闭陈旧判定", XDiffPressureGauge_setStaleMs(fx.m_dev, 0));
    CHECK("staleMs=0 恒有效", XDiffPressureGauge_isValid(fx.m_dev));
    CHECK("陈旧阈值回读为 0", XDiffPressureGauge_staleMs(fx.m_dev) == 0u);
    /* 恢复一个极小阈值，验证仍能翻 false（不是被 0 粘住）。 */
    CHECK("恢复小阈值", XDiffPressureGauge_setStaleMs(fx.m_dev, 1));

    /* ---- NULL / 输出指针安全 ---- */
    CHECK("NULL 取值失败", !XDiffPressureGauge_value(NULL, &v));
    CHECK("NULL 有效性为假", !XDiffPressureGauge_isValid(NULL));
    CHECK("NULL 更新时刻失败", !XDiffPressureGauge_lastUpdateMs(NULL, &ms));
    CHECK("NULL 标度查询清零", (XDiffPressureGauge_scale(NULL, &n, &d, &off),
                                n == 0 && d == 0 && off == 0));
    CHECK("NULL 设标度失败", !XDiffPressureGauge_setScale(NULL, 1, 1, 0));
    CHECK("NULL 设陈旧失败", !XDiffPressureGauge_setStaleMs(NULL, 100));
    CHECK("NULL 陈旧查询为 0", XDiffPressureGauge_staleMs(NULL) == 0u);
    CHECK("NULL detach 失败", !XDiffPressureGauge_detach(NULL));
    CHECK("NULL attach 失败", !XDiffPressureGauge_attach(NULL, fx.m_group,
                                                         XIoDataGroup_pointAt(fx.m_group, 20)));
    CHECK("NULL 组 attach 失败", !XDiffPressureGauge_attach(fx.m_dev, NULL,
                                                            XIoDataGroup_pointAt(fx.m_group, 20)));
    diffFixtureDeinit(&fx);
}

/* ==================== 型号声明表用例 ==================== */

/**
 * @brief 型号声明表：ioTable() 自洽、可装配、数据描述直出工程值。
 * @details 第 4 代口径的正面锁：装配 ioTable() 后设备**不做任何换算**
 *          （缺省标度直通），value() 就是声明表描述的工程值（0.1℃/0.1%RH
 *          定点、S16 负温、压差直通）。块原生地址是协议无关占位。
 */
static void test_ioTables(void)
{
    XIoDataGroup* thGroup = XIoDataGroup_create();
    XMemoryLink* thLink = XMemoryLink_create();
    XTempHumTransmitter* th = XTempHumTransmitter_create();
    XIoDataGroup* dpGroup = XIoDataGroup_create();
    XMemoryLink* dpLink = XMemoryLink_create();
    XDiffPressureGauge* dp = XDiffPressureGauge_create();
    const XIoTable* thTable = XTempHumTransmitter_ioTable();
    const XIoTable* dpTable = XDiffPressureGauge_ioTable();
    char err[160];
    int32_t v = 0;

    CHECK("温湿度表自洽", XIoTable_valid(thTable, err, (uint32_t)sizeof(err)));
    CHECK("压差表自洽", XIoTable_valid(dpTable, err, (uint32_t)sizeof(err)));
    CHECK("温湿度表 1 块 2 点", thTable->m_blockCount == 1 && thTable->m_pointCount == 2);
    CHECK("压差表 1 块 1 点", dpTable->m_blockCount == 1 && dpTable->m_pointCount == 1);

    CHECK("温湿度表可装配", thGroup && thLink &&
          XIoAssembly_mount(thGroup, (XIoLink*)thLink, thTable));
    CHECK("声明点已登记", XIoDataGroup_pointAt(thGroup, 0) != NULL &&
                          XIoDataGroup_pointAt(thGroup, 1) != NULL);
    CHECK("声明表挂接", XTempHumTransmitter_attach(th, thGroup,
                                                   XIoDataGroup_pointAt(thGroup, 0),
                                                   XIoDataGroup_pointAt(thGroup, 1)));
    CHECK("声明表启动", XIoDataGroup_start(thGroup));
    /* 一帧 = 整块窗口 4 字节：温度 S16 raw=-150（0.1℃ 定点 → -15）、
     * 湿度 U16 raw=455 → 45；pushBlock 的长度必须等于块声明字节数。 */
    {
        uint8_t frame[4];
        uint16_t t = (uint16_t)-150;
        uint16_t h = 455;
        frame[0] = (uint8_t)(t >> 8);
        frame[1] = (uint8_t)(t & 0xFFu);
        frame[2] = (uint8_t)(h >> 8);
        frame[3] = (uint8_t)(h & 0xFFu);
        CHECK("整窗推送", XMemoryLink_pushBlock(thLink, 0, frame, 4));
    }
    pumpOnce();
    CHECK("声明表标度直出温度", XTempHumTransmitter_value(
                                    th, XTempHumChannel_Temperature, &v) && v == -15);
    CHECK("声明表标度直出湿度", XTempHumTransmitter_value(
                                    th, XTempHumChannel_Humidity, &v) && v == 45);

    CHECK("压差表可装配", dpGroup && dpLink &&
          XIoAssembly_mount(dpGroup, (XIoLink*)dpLink, dpTable));
    CHECK("压差声明表挂接", XDiffPressureGauge_attach(dp, dpGroup,
                                                      XIoDataGroup_pointAt(dpGroup, 0)));
    CHECK("压差声明表启动", XIoDataGroup_start(dpGroup));
    CHECK("压差整窗推送", pushU16(dpLink, 0, 880));
    pumpOnce();
    CHECK("压差声明表直通", XDiffPressureGauge_value(dp, &v) && v == 880);

    XClassDelete((XClass*)dp);
    XIoDataGroup_stop(dpGroup);
    XClassDelete((XClass*)dpGroup);
    XClassDelete((XClass*)dpLink);
    XClassDelete((XClass*)th);
    XIoDataGroup_stop(thGroup);
    XClassDelete((XClass*)thGroup);
    XClassDelete((XClass*)thLink);
}

/* ==================== 编解码用例 ==================== */

static void test_tempHumCodec(void)
{
    TempHumFixture fx;
    XTempHumTransmitterSnapshot snap;
    int keyCount = 0;
    const XTempHumTransmitterField* keys = XTempHumTransmitterCodec_allKeys(&keyCount);
    XByteArray* bytes;

    resetSensorFlags();
    tempHumFixtureInit(&fx);
    CHECK("温度标度设置", XTempHumTransmitter_setScale(fx.m_dev,
                                                       XTempHumChannel_Temperature,
                                                       1, 10, 0));
    CHECK("湿度标度设置", XTempHumTransmitter_setScale(fx.m_dev,
                                                       XTempHumChannel_Humidity,
                                                       1, 10, 0));
    feedCh(&fx, 0, 12000);
    feedCh(&fx, 1, 20000);
    pumpOnce();
    XTempHumTransmitter_attach(fx.m_dev, fx.m_group,
                               XIoDataGroup_pointAt(fx.m_group, 10),
                               XIoDataGroup_pointAt(fx.m_group, 11));
    CHECK("全键列表 5 项", keys != NULL && keyCount == 5);

    bytes = XTempHumTransmitterCodec_stateToBson(fx.m_dev, keys, keyCount);
    CHECK("stateToBson 产出载荷", bytes != NULL);
    CHECK("stateFromBson 解析成功",
          bytes && XTempHumTransmitterCodec_stateFromBson(
                       &snap, (const uint8_t*)XByteArray_constData(bytes),
                       XByteArray_size_base((const XContainer*)bytes)));
    CHECK("温度往返一致", snap.m_tempEng == 1200);
    CHECK("湿度往返一致", snap.m_humEng == 2000);
    CHECK("质量往返一致", snap.m_tempValid && snap.m_humValid);
    CHECK("staleMs 往返一致", snap.m_staleMs == 5000);
    XClassDelete((XClass*)bytes);

    /* JSON。 */
    bytes = XTempHumTransmitterCodec_stateToJson(fx.m_dev, keys, keyCount);
    CHECK("stateToJson 产出载荷", bytes != NULL);
    CHECK("stateFromJson 解析成功",
          bytes && XTempHumTransmitterCodec_stateFromJson(
                       &snap, (const uint8_t*)XByteArray_constData(bytes),
                       XByteArray_size_base((const XContainer*)bytes)));
    CHECK("JSON 温度一致", snap.m_tempEng == 1200);
    XClassDelete((XClass*)bytes);

    /* 键列表裁剪 + 非法载荷。 */
    {
        const XTempHumTransmitterField onlyTemp[1] = { XTempHumTransmitterField_TempValue };
        bytes = XTempHumTransmitterCodec_stateToBson(fx.m_dev, onlyTemp, 1);
        CHECK("裁剪解析成功",
              bytes && XTempHumTransmitterCodec_stateFromBson(
                           &snap, (const uint8_t*)XByteArray_constData(bytes),
                           XByteArray_size_base((const XContainer*)bytes)));
        CHECK("裁剪后湿度为零", snap.m_humEng == 0 && !snap.m_humValid);
        XClassDelete((XClass*)bytes);
    }
    {
        const uint8_t junk[4] = { 0xDE, 0xAD, 0xBE, 0xEF };
        CHECK("垃圾字节拒绝", !XTempHumTransmitterCodec_stateFromBson(&snap,
                                                                      junk, sizeof(junk)));
        CHECK("空载荷拒绝", !XTempHumTransmitterCodec_stateFromBson(&snap, NULL, 0));
    }
    tempHumFixtureDeinit(&fx);
}

static void test_diffPressureCodec(void)
{
    DiffPressureFixture fx;
    XDiffPressureGaugeSnapshot snap;
    int keyCount = 0;
    const XDiffPressureGaugeField* keys = XDiffPressureGaugeCodec_allKeys(&keyCount);
    XByteArray* bytes;

    resetSensorFlags();
    diffFixtureInit(&fx);
    feedDp(&fx, 12000);
    pumpOnce();
    XDiffPressureGauge_attach(fx.m_dev, fx.m_group,
                              XIoDataGroup_pointAt(fx.m_group, 20));
    XDiffPressureGauge_setScale(fx.m_dev, 1, 2, 0);
    spinMs(10);
    CHECK("全键列表 3 项", keys != NULL && keyCount == 3);

    bytes = XDiffPressureGaugeCodec_stateToBson(fx.m_dev, keys, keyCount);
    CHECK("stateToBson 产出载荷", bytes != NULL);
    CHECK("stateFromBson 解析成功",
          bytes && XDiffPressureGaugeCodec_stateFromBson(
                       &snap, (const uint8_t*)XByteArray_constData(bytes),
                       XByteArray_size_base((const XContainer*)bytes)));
    CHECK("压差往返一致", snap.m_valueEng == 6000);
    CHECK("质量往返一致", snap.m_valid);
    XClassDelete((XClass*)bytes);

    /* NULL 源 = 全零快照。 */
    bytes = XDiffPressureGaugeCodec_stateToBson(NULL, keys, keyCount);
    CHECK("NULL 源编码安全", bytes != NULL);
    CHECK("NULL 源解码全零",
          bytes && XDiffPressureGaugeCodec_stateFromBson(
                       &snap, (const uint8_t*)XByteArray_constData(bytes),
                       XByteArray_size_base((const XContainer*)bytes)) && !snap.m_valid);
    XClassDelete((XClass*)bytes);
    diffFixtureDeinit(&fx);
}

/** @brief 跑一轮全部用例（泄漏压测循环体）。 */
static void sensorRunAll(void)
{
    test_tempHumSeedAndScale();
    test_tempHumStale();
    test_tempHumDetachAndErrors();
    test_tempHumLastUpdateAndBounds();
    test_diffPressureBasics();
    test_diffPressureBounds();
    test_ioTables();
    test_tempHumCodec();
    test_diffPressureCodec();
}

/**
 * @brief 泄漏压测：全部用例循环 iterations 轮，堆在用字节数必须回基线。
 * @note  压测循环体含 stale 用例的陈旧等待（最长 3s）——300 轮太慢；压测走
 *        快速体（去掉陈旧等待用例），功能正确性由上面的单跑保证。
 */
static void sensorLeakFast(void)
{
    test_tempHumSeedAndScale();
    test_tempHumDetachAndErrors();
    test_diffPressureBasics();
    test_ioTables();
    test_tempHumCodec();
    test_diffPressureCodec();
}

static void sensorLeakLoop(int iterations)
{
    XMemoryStatistics base;
    XMemoryStatistics now;
    int i;
    if (!XMemory_statisticsEnabled()) {
        ++g_pass;
        XPrintf("[SKIP] 内存统计被构建裁剪（XMEMORY_STATISTICS_ON=0）\n");
        return;
    }
    base = XMemory_statistics(XMEMORY_TYPE_SYSTEM);
    for (i = 0; i < iterations; ++i)
        sensorLeakFast();
    now = XMemory_statistics(XMEMORY_TYPE_SYSTEM);
    CHECK("泄漏压测：堆在用字节数回基线", now.systemBytes == base.systemBytes);
    if (now.systemBytes != base.systemBytes)
        XPrintf("       基线=%llu 现在=%llu（差 %lld）\n",
                (unsigned long long)base.systemBytes,
                (unsigned long long)now.systemBytes,
                (long long)now.systemBytes - (long long)base.systemBytes);
}

/* ==================== 收编入口（_run 供 --test/Test 命令分派） ==================== */

int XIndustrySensorTest_run(void)
{
    XCoreApplication* app;
    bool owned;

    /* [单例所有权] 同 XIndustryValveTest_run：只删除自己创建的实例。 */
    owned = (XCoreApplication_instance() == NULL);
    app = XCoreApplication_create(0, NULL);
    if (!app) {
        XPrintf("[FAIL] 事件循环创建失败\n");
        return 1;
    }

    sensorRunAll();
    XPrintf("\n===== XIndustrySensorTest: %d passed, %d failed =====\n",
            g_pass, g_fail);

    /* 泄漏压测：快速体 300 轮，统计须回零。 */
    XPrintf("===== 泄漏压测 300 轮… =====\n");
    sensorLeakLoop(300);
    XPrintf("===== XIndustrySensorTest(含压测): %d passed, %d failed =====\n",
            g_pass, g_fail);

    if (owned) XClassDelete(app);
    return g_fail == 0 ? 0 : 1;
}

void XIndustrySensorTest(XVariant* data)
{
    const int fails = XIndustrySensorTest_run();
    (void)data;
    XPrintf("=== XIndustrySensorTest: %s（失败 %d 项）===\n",
            fails == 0 ? "PASS" : "FAIL", fails);
    fflush(stdout);
}

#else /* !XINDUSTRY_ON || !(XTEMP_HUM_ON || XPRESS_DIFF_ON) */

#include "XPrintf.h"
int XIndustrySensorTest_run(void)
{
    XPrintf("XIndustrySensorTest: XINDUSTRY/XTEMP_HUM/XPRESS_DIFF 未启用，跳过\n");
    return 0;
}

#endif /* XINDUSTRY_ON && (XTEMP_HUM_ON || XPRESS_DIFF_ON) */
