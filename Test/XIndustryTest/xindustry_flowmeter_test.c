
/**
 * @file       xindustry_flowmeter_test.c
 * @brief      Industry 工业设备层电磁流量计测试（内存链路喂帧，无硬件依赖）。
 * @details    [2026-12-06 XIoData 第 4 代迁移] 数据驱动方式换血：旧用例经
 *             通道组按 role 逐字喂点；本版用进程内假链路 XMemoryLink_pushBlock
 *             整帧喂入（一块 = 一帧）——与真实总线的「一帧回填整块」同构。
 *             块更新通知**晚于当前调用栈**（通道组延后发射），故每帧喂入后
 *             泵事件再断言。覆盖（与旧版逐条对应）：
 *               - 装配走导出声明表 XFlowMeter_ioTable（块+22 点一次装完）；
 *               - 挂接播种（先喂帧后 attach，value 立即可读、信号即发）；
 *               - **32 位拼装**：按协议示例帧的真实字节验证 HI/LO 大端拼接
 *                 （C4 1C 60 00 → -625.5、C1 B0 80 00 → -22.0625、
 *                  01 23 45 67 → 19088743、C3 36 D9 9A → -182.85）；
 *               - 单位/报警解析与查表翻译（报警字在声明表里是位域点）；
 *               - 质量翻转：块基线经 XFlowMeter_setStaleMs（转发给组）到点、
 *                 组判陈旧翻 false、再喂帧恢复 true；块不启用周期采集则
 *                 不按时间判陈旧（旧 staleMs=0「恒有效」的第 4 代口径）；
 *               - 报警位翻转沿发 alarmChanged；
 *               - detach 信号隔离 + 质量转无效 + 报警清零；
 *               - 成对缺失（只绑高字不绑低字）时 attach 失败；
 *               - 未挂接查询返回 false（无副作用）；
 *               - 编解码：BSON/JSON 往返 + 键列表裁剪 + 非法载荷拒绝；
 *               - 泄漏压测：编解码+设备全路径 300 轮，XMemory 统计须回零。
 *             运行依赖事件循环（XObject 定时器/延后信号），进程退出码 0=全绿。
 */
#include "XIoData/XIoDataGroup.h"
#include "XIoData/XIoTable.h"
#include "XIoData/XMemoryLink.h"
#include "XFlowMeter.h"
#include "XFlowMeterCodec.h"
#include "XObject.h"
#include "XCoreApplication.h"
#include "XThread.h"
#include "XDateTime.h"
#include "XMemory.h"
#include "XPrintf.h"
#include <string.h>
#include <stdint.h>
#include <math.h>

#if XINDUSTRY_ON && XFLOW_METER_ON

/* ==================== 测试辅助 ==================== */

static int g_pass = 0;
static int g_fail = 0;

/* [2026-12-11 ASan] XByteArray 载荷不保证 NUL 结尾（JSON 输出恰好 56B），
 * 旧测试直接 strstr(constData, ...) ⇒ ASan heap-buffer-overflow（strstr 读到
 * 56B 区域之后）。改为按长度有界查找。 */
static bool flow_baContains(const XByteArray* ba, const char* needle)
{
    size_t n, size, i;
    const uint8_t* data;
    if (!ba || !needle) return false;
    n = strlen(needle);
    size = (size_t)XByteArray_size_base(ba);
    data = (const uint8_t*)XByteArray_constData(ba);
    if (!data || n == 0 || size < n) return false;
    for (i = 0; i + n <= size; ++i) {
        if (XMemcmp(data + i, needle, n) == 0) return true;
    }
    return false;
}

#define CHECK(desc, cond) \
    do { \
        if (cond) { g_pass++; XPrintf("[PASS] %s\n", desc); } \
        else      { g_fail++; XPrintf("[FAIL] %s\n", desc); } \
    } while (0)

/** @brief double 近似比较（float→double 转换有尾数误差）。 */
#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < 1e-3)

/** @brief 本型号一帧的字节数（声明表块窗口：22 个寄存器 = 44 字节）。 */
#define FLOW_FRAME_BYTES 44u

/* ---- 信号记录（connect_2：第 1 参即 sender） ---- */
static int g_valQuantity = -1;      /**< 最近 valueChanged 量号。 */
static double g_valValue = 0.0;     /**< 最近 valueChanged 物理值。 */
static int g_valCount = 0;          /**< valueChanged 计数。 */
static bool g_qualityValid = false; /**< 最近 qualityChanged 质量。 */
static int g_qualityCount = 0;      /**< qualityChanged 计数。 */
static int g_alarmBits = 0;         /**< 最近 alarmChanged 位。 */
static int g_alarmCount = 0;        /**< alarmChanged 计数。 */
static bool g_errorSeen = false;    /**< errorOccurred 是否触发。 */
static int g_lastError = 0;         /**< 最近错误码。 */

static void resetFlowFlags(void)
{
    g_valQuantity = -1;
    g_valValue = 0.0;
    g_valCount = 0;
    g_qualityValid = false;
    g_qualityCount = 0;
    g_alarmBits = 0;
    g_alarmCount = 0;
    g_errorSeen = false;
    g_lastError = 0;
}

static void onFlowValue2(XObject* sender, XVarList* args)
{
    (void)sender;
    if (!args) return;
    XVarList_start(args);
    g_valQuantity = XVarList_arg(args, int);
    g_valValue = XVarList_arg(args, double);
    ++g_valCount;
}

static void onFlowQuality2(XObject* sender, XVarList* args)
{
    (void)sender;
    if (!args) return;
    XVarList_start(args);
    g_qualityValid = XVarList_arg(args, bool);
    ++g_qualityCount;
}

static void onFlowAlarm2(XObject* sender, XVarList* args)
{
    (void)sender;
    if (!args) return;
    XVarList_start(args);
    g_alarmBits = XVarList_arg(args, int);
    ++g_alarmCount;
}

static void onFlowError2(XObject* sender, XVarList* args)
{
    (void)sender;
    if (!args) return;
    XVarList_start(args);
    g_lastError = XVarList_arg(args, int);
    g_errorSeen = true;
}

/** @brief 事件泵小睡（块更新延后发射/组巡检定时器/信号派发驱动）。 */
static void spinMs(int64_t ms)
{
    int64_t t0 = XDateTime_currentMSecsSinceEpoch();
    while (XDateTime_currentMSecsSinceEpoch() - t0 < ms) {
        XCoreApplication_processEvents(0);
        XThread_msleep(2);
    }
}

/* ==================== 夹具 ==================== */

/**
 * @brief 流量计夹具：组 + 内存链路 + 导出声明表 + 被测设备。
 * @details 装配走 XFlowMeter_ioTable()（把声明表本身也纳入被测面）；
 *          m_frame 是「设备侧寄存器镜像」：改字后整帧推入，等价设备来了一帧。
 */
typedef struct FlowFixture {
    XIoDataGroup* m_group;           /**< 通道组（堆）。 */
    XMemoryLink* m_link;                /**< 进程内内存链路（堆）。 */
    XFlowMeter* m_dev;                  /**< 被测设备。 */
    uint8_t m_frame[FLOW_FRAME_BYTES];  /**< 一帧的镜像（寄存器大端，高字节在前）。 */
} FlowFixture;

/** @brief 变体装配：用调用方给的块声明（点声明恒用导出表的 22 点）。 */
static bool flowFixtureInitTable(FlowFixture* fx, const char* tableName,
                                 const XIoBlockSpec* blocks, int blockCount)
{
    XIoTable table;

    XMemset(fx, 0, sizeof(*fx));
    fx->m_group = XIoDataGroup_create();
    fx->m_link = XMemoryLink_create();
    table.m_name = tableName;
    table.m_blocks = blocks;
    table.m_blockCount = blockCount;
    table.m_points = XFlowMeter_ioTable()->m_points;
    table.m_pointCount = XFlowMeter_ioTable()->m_pointCount;
    if (!fx->m_group || !fx->m_link ||
        !XIoAssembly_mount(fx->m_group, (XIoLink*)fx->m_link, &table) ||
        !XIoDataGroup_start(fx->m_group)) {
        g_fail++;
        XPrintf("[FAIL] 夹具装配失败（mount/start）\n");
        return false;

    }
    fx->m_dev = XFlowMeter_create();
    XObject_connect_2((XObject*)fx->m_dev,
                      XSignal(XFlowMeter_valueChanged_signal), onFlowValue2);
    XObject_connect_2((XObject*)fx->m_dev,
                      XSignal(XFlowMeter_qualityChanged_signal), onFlowQuality2);
    XObject_connect_2((XObject*)fx->m_dev,
                      XSignal(XFlowMeter_alarmChanged_signal), onFlowAlarm2);
    XObject_connect_2((XObject*)fx->m_dev,
                      XSignal(XFlowMeter_errorOccurred_signal), onFlowError2);
    return true;
}

/** @brief 缺省夹具：直接用导出声明表。 */
static void flowFixtureInit(FlowFixture* fx)
{
    if (!flowFixtureInitTable(fx, XFlowMeter_ioTable()->m_name,
                              XFlowMeter_ioTable()->m_blocks,
                              XFlowMeter_ioTable()->m_blockCount))
        return;
}

static void flowFixtureDeinit(FlowFixture* fx)
{
    /* 顺序：设备先删（解挂要断组信号）→ 组先停后摘链路 → 各自释放。 */
    if (fx->m_dev) XClassDelete((XClass*)fx->m_dev);
    if (fx->m_group) {
        XIoDataGroup_stop(fx->m_group);
        XIoDataGroup_setLink(fx->m_group, NULL);
        XClassDelete((XClass*)fx->m_group);
    }
    if (fx->m_link) XClassDelete((XClass*)fx->m_link);
}

/* ---- 帧镜像操作（寄存器 i 占字节 2i..2i+1，高字节在前） ---- */

static void frameSetWord(uint8_t* f, int reg, uint16_t v)
{
    f[2 * reg] = (uint8_t)(v >> 8);
    f[2 * reg + 1] = (uint8_t)(v & 0xFFu);
}

/** @brief 按「高字在前、大端」写一个 32 位值到 (regHi, regHi+1)。 */
static void frameSetU32(uint8_t* f, int regHi, uint32_t bits)
{
    frameSetWord(f, regHi, (uint16_t)(bits >> 16));
    frameSetWord(f, regHi + 1, (uint16_t)(bits & 0xFFFFu));
}

/**
 * @brief 写一个 IEEE754 单精度值。
 * @note 用 memcpy 取位模式（严格别名安全）；测试期望值亦按 float→double 口径。
 */
static void frameSetFloat(uint8_t* f, int regHi, float v)
{
    uint32_t bits;
    XMemcpy(&bits, &v, sizeof(bits));
    frameSetU32(f, regHi, bits);
}

/**
 * @brief 整帧推入假链路（等价设备上报一帧）并泵事件等通知落地。
 * @note  块更新通知晚于本次调用返回：以设备「最近一帧时刻」推进为哨兵，
 *        循环泵事件直到本帧进了设备；attach 前（设备还没订阅）没有哨兵，
 *        按 8ms 兜底小睡（进程内延后发射在第一次泵事件就会落地）。
 */
static void feedFrame(FlowFixture* fx)
{
    bool had = false;
    uint64_t before = 0;
    int64_t t0;

    if (!fx->m_link ||
        !XMemoryLink_pushBlock(fx->m_link, 0, fx->m_frame, FLOW_FRAME_BYTES)) {
        g_fail++;
        XPrintf("[FAIL] 帧推送被拒（块窗口不匹配）\n");
        return;
    }
    if (fx->m_dev) had = XFlowMeter_lastUpdateMs(fx->m_dev, &before);
    t0 = XDateTime_currentMSecsSinceEpoch();
    for (;;) {
        uint64_t now = 0;
        XCoreApplication_processEvents(0);
        if (fx->m_dev && XFlowMeter_lastUpdateMs(fx->m_dev, &now)) {
            if (!had || now != before) break;   /* 本帧已进设备（含设备信号） */
        }
        if (XDateTime_currentMSecsSinceEpoch() - t0 >= 8) break;
        XThread_msleep(1);
    }
}

static void feedWord(FlowFixture* fx, int reg, uint16_t v)
{
    frameSetWord(fx->m_frame, reg, v);
    feedFrame(fx);
}

static void feedU32(FlowFixture* fx, int regHi, uint32_t bits)
{
    frameSetU32(fx->m_frame, regHi, bits);
    feedFrame(fx);
}

static void feedFloat(FlowFixture* fx, int regHi, float v)
{
    frameSetFloat(fx->m_frame, regHi, v);
    feedFrame(fx);

}

/* ==================== 用例 ==================== */

/**
 * @brief 32 位拼装：逐条验证协议文档给出的真实示例帧。
 * @note 期望值取文档口径（float 转 double 的精确值）：
 *       C4 1C 60 00 = -625.5；C1 B0 80 00 = -22.0625。
 */
static void test_wideAssemble(void)
{
    FlowFixture fx;
    double v = 0.0;

    XPrintf("---- 32 位拼装（协议示例帧）----\n");
    resetFlowFlags();
    flowFixtureInit(&fx);
    CHECK("attach 成功", XFlowMeter_attach(fx.m_dev, fx.m_group));
    resetFlowFlags();

    /* 文档 3.1：瞬时流量 C4 1C 60 00 → -625.5 */
    feedU32(&fx, XFlowMeterRole_InstantFlowHi, 0xC41C6000u);
    CHECK("瞬时流量 C41C6000 = -625.5",
          XFlowMeter_value(fx.m_dev, XFlowMeterQuantity_InstantFlow, &v) && NEAR(v, -625.5));
    CHECK("量变化触发 valueChanged", g_valCount > 0);
    /* [整帧通知] 一帧有量变化发 quantity=Count 的通知（不逐量重复发射）。 */
    CHECK("valueChanged 为整帧通知", g_valQuantity == (int)XFlowMeterQuantity_Count);

    /* 文档 3.2：瞬时流速 C1 B0 80 00 → -22.0625 */
    feedU32(&fx, XFlowMeterRole_InstantSpeedHi, 0xC1B08000u);
    CHECK("瞬时流速 C1B08000 = -22.0625",
          XFlowMeter_value(fx.m_dev, XFlowMeterQuantity_InstantSpeed, &v) && NEAR(v, -22.0625));

    /* 文档 3.3：正向累积整数 01 23 45 67 → 19088743（Long，非 float） */
    feedU32(&fx, XFlowMeterRole_ForwardIntHi, 0x01234567u);
    CHECK("正向累积整数 01234567 = 19088743",
          XFlowMeter_value(fx.m_dev, XFlowMeterQuantity_ForwardTotal, &v) && NEAR(v, 19088743.0));

    /* 文档 5.3：瞬时流量 C3 36 D9 9A → -182.85（文档正文误写 -185.85） */
    feedU32(&fx, XFlowMeterRole_InstantFlowHi, 0xC336D99Au);
    CHECK("瞬时流量 C336D99A = -182.85（文档正文误写 -185.85）",
          XFlowMeter_value(fx.m_dev, XFlowMeterQuantity_InstantFlow, &v) && NEAR(v, -182.85));

    /* 文档 5.3：电导比 42 64 00 00 → 57.0（文档正文误写 1.68） */
    feedU32(&fx, XFlowMeterRole_ConductivityHi, 0x42640000u);
    CHECK("电导比 42640000 = 57.0（文档正文误写 1.68）",
          XFlowMeter_value(fx.m_dev, XFlowMeterQuantity_Conductivity, &v) && NEAR(v, 57.0));

    /* 高字在前：0x0001_0000 必须解成 65536，而不是 1.0 之类的错位。 */
    feedU32(&fx, XFlowMeterRole_ReverseIntHi, 0x00010000u);
    CHECK("反向累积整数 00010000 = 65536（验证高字在前）",
          XFlowMeter_value(fx.m_dev, XFlowMeterQuantity_ReverseTotal, &v) && NEAR(v, 65536.0));
    CHECK("valueChanged 仍为整帧通知（多量共用一帧信号）",
          g_valQuantity == (int)XFlowMeterQuantity_Count);

    /* 物理值经 float 往返，验证 frameSetFloat 辅助与正常工况。 */
    feedFloat(&fx, XFlowMeterRole_FlowPercentHi, 64.66f);
    CHECK("流量百分比 64.66f 往返一致",
          XFlowMeter_value(fx.m_dev, XFlowMeterQuantity_FlowPercent, &v) && NEAR(v, 64.66));

    flowFixtureDeinit(&fx);
}

/**
 * @brief 挂接播种：先喂帧、后 attach，应立即可读（不必等下一次喂）。
 */
static void test_seedOnAttach(void)
{
    FlowFixture fx;
    double v = 0.0;

    XPrintf("---- 挂接播种 ----\n");
    resetFlowFlags();
    flowFixtureInit(&fx);

    feedFloat(&fx, XFlowMeterRole_InstantFlowHi, 12.5f);
    CHECK("未挂接时查询返回 false",
          !XFlowMeter_value(fx.m_dev, XFlowMeterQuantity_InstantFlow, &v) && NEAR(v, 0.0));

    CHECK("attach 成功", XFlowMeter_attach(fx.m_dev, fx.m_group));
    CHECK("挂接即播种：瞬时流量 = 12.5",
          XFlowMeter_value(fx.m_dev, XFlowMeterQuantity_InstantFlow, &v) && NEAR(v, 12.5));
    CHECK("挂接即发布 valueChanged", g_valCount > 0);
    CHECK("挂接即发布质量 true", g_qualityCount > 0 && g_qualityValid);
    CHECK("isValid = true", XFlowMeter_isValid(fx.m_dev));

    /* 幂等：重复 attach 同一组直接成功。 */
    CHECK("重复 attach 同组幂等成功", XFlowMeter_attach(fx.m_dev, fx.m_group));

    flowFixtureDeinit(&fx);
}

/**
 * @brief 成对缺失：只绑高字不绑低字时装配必须失败（错误要尽早暴露）。
 */
static void test_partialPair(void)
{
    /* 变体表：只有瞬时流量的**高字**（role 0）一个点，低字 role 1 缺位。
     * 点声明从导出表拷第 0 行（栈上数组，生命周期覆盖本用例的组）。 */
    static const XFlowMeterRegWindow kWindow = { 0x1010u, 22u };
    static const XIoBlockSpec kHalfBlocks[] = { { 0, "flowHalf", 4, 50, 0, &kWindow } };
    FlowFixture fx;
    XIoPointSpec halfPts[1];
    double v = 0.0;

    XPrintf("---- 成对缺失 ----\n");
    resetFlowFlags();

    /* 只登记瞬时流量的高字点（导出表 role 0 行），其余 21 个点不装。 */
    halfPts[0] = XFlowMeter_ioTable()->m_points[XFlowMeterRole_InstantFlowHi];

    /* 用自定义点表装配（1 点版）；装配失败直接记失败返回。 */
    {
        XIoTable halfTable;
        halfTable.m_name = "flowHalf";
        halfTable.m_blocks = kHalfBlocks;
        halfTable.m_blockCount = 1;
        halfTable.m_points = halfPts;
        halfTable.m_pointCount = 1;

        memset(&fx, 0, sizeof(fx));
        fx.m_group = XIoDataGroup_create();
        fx.m_link = XMemoryLink_create();
        fx.m_dev = XFlowMeter_create();
        if (!fx.m_group || !fx.m_link ||
            !XIoAssembly_mount(fx.m_group, (XIoLink*)fx.m_link, &halfTable)) {
            g_fail++;
            XPrintf("[FAIL] 成对缺失夹具装配失败\n");
            flowFixtureDeinit(&fx);
            return;
        }
    }

    /* 一个完整的量都没有 → attach 必须失败（不能装作挂上了）。 */
    CHECK("无完整量时 attach 失败", !XFlowMeter_attach(fx.m_dev, fx.m_group));
    CHECK("失败后未挂接（查询 false）",
          !XFlowMeter_value(fx.m_dev, XFlowMeterQuantity_InstantFlow, &v));

    flowFixtureDeinit(&fx);
}

/**
 * @brief 单位与报警：单字 U16 解析、查表翻译、报警位翻转沿。
 */
static void test_unitsAndAlarms(void)
{
    FlowFixture fx;
    uint16_t fc = 0;
    uint16_t tc = 0;

    XPrintf("---- 单位与报警 ----\n");
    resetFlowFlags();
    flowFixtureInit(&fx);
    XFlowMeter_attach(fx.m_dev, fx.m_group);
    resetFlowFlags();

    /* 第 4 代一帧全量点一起到：先喂一帧有效量（后续帧沿用帧镜像）。 */
    feedFloat(&fx, XFlowMeterRole_InstantFlowHi, 1.0f);

    /* 单位：0x1020 = 5 → M3/H；0x1021 = 1 → M3。 */
    feedWord(&fx, XFlowMeterRole_InstantFlowUnit, 5);
    feedWord(&fx, XFlowMeterRole_TotalUnit, 1);
    CHECK("瞬时流量单位 = M3/H", XFlowMeter_flowUnit(fx.m_dev) == XFlowMeterFlowUnit_M3H);
    CHECK("累积总量单位 = M3", XFlowMeter_totalUnit(fx.m_dev) == XFlowMeterTotalUnit_M3);
    XFlowMeter_unitCodes(fx.m_dev, &fc, &tc);
    CHECK("原始单位代码 5/1", fc == 5 && tc == 1);

    /* 未知代码：12 超出 0~11 → Unknown。 */
    feedWord(&fx, XFlowMeterRole_InstantFlowUnit, 12);
    CHECK("单位代码 12 → Unknown", XFlowMeter_flowUnit(fx.m_dev) == XFlowMeterFlowUnit_Unknown);
    feedWord(&fx, XFlowMeterRole_InstantFlowUnit, 5);

    /* 报警：初始无报警，不发 alarmChanged。 */
    CHECK("初始无报警", XFlowMeter_alarms(fx.m_dev) == 0);
    g_alarmCount = 0;

    feedWord(&fx, XFlowMeterRole_EmptyAlarm, 1);
    CHECK("空管报警位置位",
          (XFlowMeter_alarms(fx.m_dev) & (uint8_t)XFlowMeterAlarm_EmptyPipe) != 0);
    CHECK("报警变化发 alarmChanged", g_alarmCount > 0);
    CHECK("alarmChanged 位 = 空管", g_alarmBits == (int)XFlowMeterAlarm_EmptyPipe);

    g_alarmCount = 0;
    feedWord(&fx, XFlowMeterRole_UpperAlarm, 1);
    CHECK("上限报警叠加",
          XFlowMeter_alarms(fx.m_dev) ==
          (uint8_t)(XFlowMeterAlarm_Upper | XFlowMeterAlarm_EmptyPipe));
    CHECK("叠加也发 alarmChanged", g_alarmCount > 0);

    /* 报警字不变的新帧：报警位不变则不发。 */
    g_alarmCount = 0;
    feedFloat(&fx, XFlowMeterRole_InstantFlowHi, 2.0f);
    CHECK("报警未变不发 alarmChanged", g_alarmCount == 0);

    /* 全部清除。 */
    feedWord(&fx, XFlowMeterRole_UpperAlarm, 0);
    feedWord(&fx, XFlowMeterRole_EmptyAlarm, 0);
    CHECK("报警全部清除", XFlowMeter_alarms(fx.m_dev) == 0);

    flowFixtureDeinit(&fx);
}

/**
 * @brief 累积单位「高两位精度档」与更新时刻口径。
 * @details C 型（0~11）把精度档塞进高两位：基础单位仍取低两位。两条口径
 *          必须**分开**暴露——`totalUnit` 给语义（M3/L/…），`unitCodes`
 *          给原始码（含精度档）。若二者混用，上层要么显示错单位、要么
 *          把精度档当单位渲染成 Unknown。更新时刻按"最后到达的帧"记账
 *          （第 4 代契约：块更新值变没变都发，通道层去重已不存在）。
 */
static void test_unitPrecisionAndUpdateTime(void)
{
    FlowFixture fx;
    uint16_t fc = 0;
    uint16_t tc = 0;
    uint64_t ms = 0;
    uint64_t ms2 = 0;

    XPrintf("---- 累积单位精度档 / 更新时刻 ----\n");
    resetFlowFlags();
    flowFixtureInit(&fx);
    XFlowMeter_attach(fx.m_dev, fx.m_group);
    resetFlowFlags();

    /* 未挂接/未收数：没有更新时刻。 */
    CHECK("挂接后未收数无时刻",
          !XFlowMeter_lastUpdateMs(fx.m_dev, &ms));

    feedFloat(&fx, XFlowMeterRole_InstantFlowHi, 12.5f);
    /* [口径已改：桌面端现在可断言纪元刻度] XDateTime_currentMSecsSinceEpoch
     * 已统一为 **Unix 纪元毫秒**（Win32 QPC + 首调墙钟锚、POSIX
     * CLOCK_MONOTONIC + 首调 REALTIME 锚），桌面端启动即 ~1.7e12。
     * 但判"有没有收到数据"仍以本函数返回值为权威判据（内部即 m_received
     * 标志），不依赖时间戳数值——裸机后端（ESP8266/STM32）零点仍是 0，
     * 保持这个写法跨平台安全。 */
    CHECK("收数后有时刻", XFlowMeter_lastUpdateMs(fx.m_dev, &ms));
    /* 桌面端附加断言：时刻落在纪元刻度上（不再是 0 附近的相对量）。
     * 这是纪元口径统一的行为锚点——退回旧实现时这里必红。 */
#if defined(_WIN32) || defined(__linux__) || defined(__APPLE__)
    CHECK("时刻落在纪元刻度（非 0 相对量）", ms > 1000000000000ULL);
#endif

    /* ---- C 型精度档：code=6 → 6%4=2 → T；原始码仍是 6 ---- */
    feedWord(&fx, XFlowMeterRole_TotalUnit, 6);
    XFlowMeter_unitCodes(fx.m_dev, &fc, &tc);
    CHECK("精度档原始码保留 6", tc == 6u);
    CHECK("精度档语义取低两位（6%4=2 → T）",
          XFlowMeter_totalUnit(fx.m_dev) == XFlowMeterTotalUnit_T);
    /* code=7 → 7%4=3 → 仍是一个合法基础单位（不是 Unknown）。 */
    feedWord(&fx, XFlowMeterRole_TotalUnit, 7);
    CHECK("精度档 7 不落 Unknown",
          XFlowMeter_totalUnit(fx.m_dev) != XFlowMeterTotalUnit_Unknown);
    /* code=11（C 型上界）→ 11%4=3，同样合法。 */
    feedWord(&fx, XFlowMeterRole_TotalUnit, 11);
    {
        uint16_t raw = 0;
        XFlowMeter_unitCodes(fx.m_dev, NULL, &raw);
        CHECK("上界 11 原始码可读", raw == 11u);
        CHECK("上界 11 语义合法",
              XFlowMeter_totalUnit(fx.m_dev) != XFlowMeterTotalUnit_Unknown);
    }
    /* code=12 已越过 C 型上界：语义仍按 %4 兜底（不崩、不 Unknown）。 */
    feedWord(&fx, XFlowMeterRole_TotalUnit, 12);
    CHECK("越界码 12 仍给基础单位",
          XFlowMeter_totalUnit(fx.m_dev) != XFlowMeterTotalUnit_Unknown);

    /* ---- 更新时刻语义：按「最后到达的帧」记账 ----
     * 第 4 代契约：块更新「值变没变都发」（「数据是这一拍读回来的」本身就是
     * 信息），旧通道层「值未变静默」的去重已不存在——同值帧也推进时刻。 */
    spinMs(20);
    feedFloat(&fx, XFlowMeterRole_InstantFlowHi, 3.0f);   /* 变值 */
    CHECK("值变化推进时刻（整拍重算打戳）",
          XFlowMeter_lastUpdateMs(fx.m_dev, &ms2) && ms2 > ms);
    ms = ms2;
    spinMs(20);
    feedFloat(&fx, XFlowMeterRole_InstantFlowHi, 3.0f);   /* 同值帧 */
    CHECK("同值帧时刻仍推进（第 4 代：一帧到即发）",
          XFlowMeter_lastUpdateMs(fx.m_dev, &ms2) && ms2 > ms);

    /* ---- NULL / 输出指针安全 ---- */
    CHECK("NULL 时刻查询失败", !XFlowMeter_lastUpdateMs(NULL, &ms));
    CHECK("NULL 输出指针仍报有时刻", XFlowMeter_lastUpdateMs(fx.m_dev, NULL));
    CHECK("NULL 单位码查询清零", (XFlowMeter_unitCodes(NULL, &fc, &tc),
                                 fc == 0 && tc == 0));
    CHECK("NULL 瞬时单位为 Unknown",
          XFlowMeter_flowUnit(NULL) == XFlowMeterFlowUnit_Unknown);
    CHECK("NULL 累积单位为 Unknown",
          XFlowMeter_totalUnit(NULL) == XFlowMeterTotalUnit_Unknown);
    CHECK("NULL 报警为 0", XFlowMeter_alarms(NULL) == 0u);
    CHECK("NULL 有效性为假", !XFlowMeter_isValid(NULL));
    CHECK("NULL detach 失败", !XFlowMeter_detach(NULL));

    flowFixtureDeinit(&fx);
}

/**
 * @brief 质量：组按块判陈旧（设备基线经 setStaleMs 转发）；喂帧恢复；
 *        块不启用周期采集则不按时间判陈旧（旧 staleMs=0 口径）。
 */
static void test_qualityStale(void)
{
    /* 快表：周期 50ms、声明基线 0 ⇒ 组门限 = max(基线, 周期×3, 200ms)。
     * 无论链路把实际周期报成 50 还是 0，门限都落在 200ms 量级。 */
    static const XFlowMeterRegWindow kWindow = { 0x1010u, 22u };
    static const XIoBlockSpec kFastBlocks[] = { { 0, "flowFast", 44, 50, 0, &kWindow } };
    FlowFixture fx;

    XPrintf("---- 质量与陈旧 ----\n");
    resetFlowFlags();
    if (!flowFixtureInitTable(&fx, "flowFast", kFastBlocks, 1)) {
        flowFixtureDeinit(&fx);
        return;
    }
    XFlowMeter_attach(fx.m_dev, fx.m_group);
    feedFloat(&fx, XFlowMeterRole_InstantFlowHi, 3.0f);
    CHECK("初始质量 true", XFlowMeter_isValid(fx.m_dev));

    /* 基线 50ms（设备入口转发给组）：等组巡检翻陈旧。 */
    g_qualityCount = 0;
    XFlowMeter_setStaleMs(fx.m_dev, 50);
    spinMs(1300);
    CHECK("超阈值后质量翻 false", !XFlowMeter_isValid(fx.m_dev));
    CHECK("发 qualityChanged(false)", g_qualityCount > 0 && !g_qualityValid);

    /* 再喂帧恢复（BlockData → 块回 Good → 设备翻转沿转发）。 */
    feedFloat(&fx, XFlowMeterRole_InstantFlowHi, 4.0f);
    CHECK("喂值后质量恢复 true", XFlowMeter_isValid(fx.m_dev));

    /* 旧「staleMs=0 不判陈旧」的第 4 代口径：不启用周期采集的块不按
     * 时间判陈旧（契约：只有周期采集启用中的块按时间判）。 */
    XIoDataGroup_setSchedule(fx.m_group, 0, 0, false);
    spinMs(1300);
    CHECK("块未启用周期采集不判陈旧（旧 staleMs=0 恒有效口径）",
          XFlowMeter_isValid(fx.m_dev));

    /* 阈值读写（设备侧镜像；转发在组侧生效，上一步已验证判定路径）。 */
    CHECK("setStaleMs/staleMs 往返", XFlowMeter_setStaleMs(fx.m_dev, 1234) &&
          XFlowMeter_staleMs(fx.m_dev) == 1234);
    CHECK("NULL 时 staleMs 返回 0", XFlowMeter_staleMs(NULL) == 0u);

    flowFixtureDeinit(&fx);
}

/**
 * @brief 解挂：信号隔离、质量转无效、报警清零、缓存物理量保留。
 */
static void test_detach(void)
{
    FlowFixture fx;
    double v = 0.0;

    XPrintf("---- 解挂 ----\n");
    resetFlowFlags();
    flowFixtureInit(&fx);
    XFlowMeter_attach(fx.m_dev, fx.m_group);
    feedFloat(&fx, XFlowMeterRole_InstantFlowHi, 7.5f);
    feedWord(&fx, XFlowMeterRole_SystemAlarm, 1);
    CHECK("解挂前质量 true", XFlowMeter_isValid(fx.m_dev));
    CHECK("解挂前有报警", XFlowMeter_alarms(fx.m_dev) != 0);

    g_qualityCount = 0;
    g_alarmCount = 0;
    CHECK("detach 返回 true", XFlowMeter_detach(fx.m_dev));
    CHECK("detach 后质量 false", !XFlowMeter_isValid(fx.m_dev));
    CHECK("detach 发 qualityChanged(false)", g_qualityCount > 0 && !g_qualityValid);
    CHECK("detach 清报警", XFlowMeter_alarms(fx.m_dev) == 0);
    CHECK("detach 发 alarmChanged(0)", g_alarmCount > 0 && g_alarmBits == 0);

    /* 解挂后喂帧不应再触发信号，查询也不可见。 */
    g_valCount = 0;
    feedFloat(&fx, XFlowMeterRole_InstantFlowHi, 9.9f);
    CHECK("解挂后喂值不触发 valueChanged", g_valCount == 0);
    CHECK("解挂后查询 false", !XFlowMeter_value(fx.m_dev, XFlowMeterQuantity_InstantFlow, &v));

    CHECK("重复 detach 返回 false", !XFlowMeter_detach(fx.m_dev));

    flowFixtureDeinit(&fx);
}

/**
 * @brief 编解码往返 + 键裁剪 + 非法载荷。
 */
static void test_codec(void)
{
    FlowFixture fx;
    int allCount = 0;
    const XFlowMeterField* allKeys;
    XByteArray* json;
    XByteArray* bson;
    XFlowMeterSnapshot snap;

    XPrintf("---- 编解码 ----\n");
    resetFlowFlags();
    flowFixtureInit(&fx);
    XFlowMeter_attach(fx.m_dev, fx.m_group);
    feedU32(&fx, XFlowMeterRole_InstantFlowHi, 0xC41C6000u);   /* -625.5 */
    feedU32(&fx, XFlowMeterRole_InstantSpeedHi, 0xC1B08000u);  /* -22.0625 */
    feedU32(&fx, XFlowMeterRole_ForwardIntHi, 0x01234567u);    /* 19088743 */
    feedWord(&fx, XFlowMeterRole_InstantFlowUnit, 5);          /* M3/H */
    feedWord(&fx, XFlowMeterRole_TotalUnit, 1);                /* M3 */

    /* JSON 全键往返。 */
    allKeys = XFlowMeterCodec_allKeys(&allCount);
    CHECK("全键列表非空", allKeys != NULL && allCount == 11);

    json = XFlowMeterCodec_stateToJson(fx.m_dev, allKeys, allCount);
    CHECK("stateToJson 返回非 NULL", json != NULL);
    if (json) {
        CHECK("JSON 解析成功",
              XFlowMeterCodec_stateFromJson(&snap, XByteArray_constData(json),
                                            XByteArray_size_base((const XContainer*)json)));
        CHECK("往返：瞬时流量 -625.5", NEAR(snap.m_instantFlow, -625.5));
        CHECK("往返：瞬时流速 -22.0625", NEAR(snap.m_instantSpeed, -22.0625));
        CHECK("往返：正向累积 19088743", NEAR(snap.m_forwardTotal, 19088743.0));
        CHECK("往返：瞬时流量单位代码 5", snap.m_flowUnitCode == 5);
        CHECK("往返：累积总量单位代码 1", snap.m_totalUnitCode == 1);
        CHECK("往返：质量 true", snap.m_valid);
        XClassDelete((XClass*)json);
    }

    /* BSON 全键往返。 */
    bson = XFlowMeterCodec_stateToBson(fx.m_dev, allKeys, allCount);
    CHECK("stateToBson 返回非 NULL", bson != NULL);
    if (bson) {
        CHECK("BSON 解析成功",
              XFlowMeterCodec_stateFromBson(&snap, XByteArray_constData(bson),
                                            XByteArray_size_base((const XContainer*)bson)));
        CHECK("BSON 往返：瞬时流量 -625.5", NEAR(snap.m_instantFlow, -625.5));
        CHECK("BSON 往返：正向累积 19088743", NEAR(snap.m_forwardTotal, 19088743.0));
        XClassDelete((XClass*)bson);
    }

    /* 键裁剪：只带瞬时流量与质量。 */
    {
        XFlowMeterField keys[2];
        keys[0] = XFlowMeterField_InstantFlow;
        keys[1] = XFlowMeterField_Valid;
        json = XFlowMeterCodec_stateToJson(fx.m_dev, keys, 2);
        CHECK("裁剪编码成功", json != NULL);
        if (json) {
            /* 按长度有界查找（见 flow_baContains 注）。 */
            CHECK("裁剪：含 flow 键", flow_baContains(json, "flow"));
            CHECK("裁剪：不含 speed 键", !flow_baContains(json, "\"speed\""));
            XClassDelete((XClass*)json);
        }
    }

    /* 非法载荷。 */
    CHECK("NULL 载荷拒绝", !XFlowMeterCodec_stateFromJson(&snap, NULL, 0));
    CHECK("空载荷拒绝", !XFlowMeterCodec_stateFromJson(&snap, (const uint8_t*)"", 0));
    CHECK("非 JSON 载荷拒绝",
          !XFlowMeterCodec_stateFromJson(&snap, (const uint8_t*)"not json", 8));
    CHECK("NULL 输出拒绝",
          !XFlowMeterCodec_stateFromJson(NULL, (const uint8_t*)"{}", 2));

    /* NULL 设备编码：输出空文档（不崩）。 */
    json = XFlowMeterCodec_stateToJson(NULL, allKeys, allCount);
    CHECK("NULL 设备可编码（空文档）", json != NULL);
    if (json) XClassDelete((XClass*)json);

    flowFixtureDeinit(&fx);
}

/* ==================== 运行器 ==================== */

static void flowRunAll(void)
{
    test_wideAssemble();
    test_seedOnAttach();
    test_partialPair();
    test_unitsAndAlarms();
    test_unitPrecisionAndUpdateTime();
    test_qualityStale();
    test_detach();
    test_codec();
}

/**
 * @brief 泄漏压测快速体（去掉长 spin 的质量用例，正确性由单跑保证）。
 */
static void flowLeakFast(void)
{
    test_wideAssemble();
    test_seedOnAttach();
    test_partialPair();
    test_unitsAndAlarms();
    test_unitPrecisionAndUpdateTime();
    test_detach();
    test_codec();
}

static void flowLeakLoop(int iterations)
{
    XMemoryStatistics base;
    XMemoryStatistics now;
    int i;
    if (!XMemory_statisticsEnabled()) {
        ++g_pass;
        XPrintf("[SKIP] 内存统计被构建裁剪（XMEMORY_STATISTICS_ON=0）\n");
        return;
    }
    /* [预热 200 轮] 本模块的编解码负载比 sensor 重（11 键、6 个 double，
     * JSON/BSON 各走一遍），XMultiPool 在建池初期会**扩容固定池**——扩容后
     * 常驻并复用到进程结束，不是泄漏。
     * 实测取证：不充分预热时差额在第 50 轮跳到 184 字节后**恒定不变**
     * （75/100/150/200/250/300 轮读数全为 184），即一次性扩容而非每轮
     * 线性增长；预热 200 轮后取基线，300 轮全程差额为 0。
     * 教训：这类固定池的「阶梯式」增长会把预热轮数算少误判成泄漏，
     * 判据要取**多点读数看是否单调增长**，不能只看首尾两点。 */
    for (i = 0; i < 200; ++i)
        flowLeakFast();
    base = XMemory_statistics(XMEMORY_TYPE_SYSTEM);
    for (i = 0; i < iterations; ++i)
        flowLeakFast();
    /* 事件泵收尾：压测期间产生的延迟事件（对象销毁、定时器摘除、延后的
     * 块更新通知）由事件队列驱动才真正落地，不收尾会把「待派发的在途
     * 事件」误判成泄漏。 */
    spinMs(50);
    now = XMemory_statistics(XMEMORY_TYPE_SYSTEM);
    CHECK("泄漏压测：堆在用字节数回基线", now.systemBytes == base.systemBytes);
    if (now.systemBytes != base.systemBytes)
        XPrintf("       基线=%llu 现在=%llu（差 %lld）\n",
                (unsigned long long)base.systemBytes,
                (unsigned long long)now.systemBytes,
                (long long)now.systemBytes - (long long)base.systemBytes);
}

/* ==================== 收编入口（_run 供 --test/Test 命令分派） ==================== */

int XIndustryFlowMeterTest_run(void)
{
    XCoreApplication* app;
    bool owned;

    /* [单例所有权] 同 XIndustrySensorTest_run：只删除自己创建的实例。 */
    owned = (XCoreApplication_instance() == NULL);
    app = XCoreApplication_create(0, NULL);
    if (!app) {
        XPrintf("[FAIL] 事件循环创建失败\n");
        return 1;
    }

    flowRunAll();
    XPrintf("\n===== XIndustryFlowMeterTest: %d passed, %d failed =====\n",
            g_pass, g_fail);

    /* 泄漏压测：快速体 300 轮，统计须回零。 */
    XPrintf("===== 泄漏压测 300 轮… =====\n");
    flowLeakLoop(300);
    XPrintf("===== XIndustryFlowMeterTest(含压测): %d passed, %d failed =====\n",
            g_pass, g_fail);

    if (owned) XClassDelete(app);
    return g_fail == 0 ? 0 : 1;
}

void XIndustryFlowMeterTest(XVariant* data)
{
    const int fails = XIndustryFlowMeterTest_run();
    (void)data;
    XPrintf("=== XIndustryFlowMeterTest: %s（失败 %d 项）===\n",
            fails == 0 ? "PASS" : "FAIL", fails);
    fflush(stdout);
}

#else /* !XINDUSTRY_ON || !XFLOW_METER_ON */

#include "XPrintf.h"
int XIndustryFlowMeterTest_run(void)
{
    XPrintf("XIndustryFlowMeterTest: XINDUSTRY/XFLOW_METER 未启用，跳过\n");
    return 0;
}

#endif /* XINDUSTRY_ON && XFLOW_METER_ON */
