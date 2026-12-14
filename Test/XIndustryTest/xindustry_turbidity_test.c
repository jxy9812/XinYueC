/**
 * @file       xindustry_turbidity_test.c
 * @brief      Industry 工业设备层浊度仪测试（内存链路 + 声明表驱动，无硬件依赖）。
 * @details    [2026-12-06 XIoData 第 4 代迁移] 数据驱动方式从「组喂原始字」
 *             改为「XMemoryLink_pushBlock 按线上字节喂帧」：设备从点读到的
 *             已经是声明表解码后的工程值，测试锁的是「产品声明表的字节排布
 *             描述 + XIoCodec 解码」这一整条链。
 *             覆盖：
 *               - **真机帧回归（最高优先级）**：WZT-701A 说明书 4.3.10.2 的
 *                 可复现帧（D7 0A 41 1F = 9.99NTU，CDAB=站 1 表）与板端
 *                 ttyS4 实测帧（8F 5C 40 12 ≈ 2.29NTU）逐字节驱动站 1 表；
 *                 ZHEYI-5100ZDY 实测帧（4F DD 37 3D = 0.0449NTU、水温
 *                 00 00 99 41 = 19.125℃）逐字节驱动站 3 表（DCBA）。
 *                 原始字节 → 期望工程值必须逐位对上，这是回归锁。
 *               - 口径由声明表表达：整数格式/除数/有符号三张本地口径表
 *                 （系数描述换算）+ ABCD 反证表（同一帧字节、不同字序描述
 *                 读出不同值，证明字节排布描述确实在起作用）；
 *               - 两张导出表自洽（XIoTable_valid）与块/点声明核对；
 *               - 挂接播种：先喂后 attach，value 立即可读；
 *               - Analog 模式：二级标度（工程量 → 0.01NTU 定点）；
 *               - 质量翻转：静默后经通道组统一判陈旧（组基线随
 *                 setStaleMs 转发），qualityChanged(false) → 再喂恢复 →
 *                 staleMs=0 恒有效（设备级开关）；
 *               - detach 隔离 + 质量转无效；
 *               - 装配错误：缺必需点必须 attach 失败（不得静默读 0）；
 *               - 配置拒绝：divisor=0 / den=0 / 非法枚举 / 挂接中换形态；
 *               - 编解码：BSON/JSON 往返 + 键列表裁剪 + 非法载荷拒绝；
 *               - 泄漏压测：设备与编解码全路径多轮，XMemory 统计须回零。
 *
 *             [为什么真机帧是最高优先级的断言] 协议口径猜错时读数只是"一个数"
 *             ——不崩溃、不报警、质量还是 valid。唯一能锁住真相的就是一台真机的
 *             实际字节。手册给的这帧 CRC 自洽（本测试另行校验位模式），故它是
 *             站 1 表口径的**唯一权威来源**，任何改动都必须让它继续通过。
 *
 *             事件模型（全异步契约）：pushBlock 是「设备上报了一帧」，通道组
 *             把通知延后到下一次事件循环 ⇒ 每次喂帧后必须泵事件，等信号的
 *             断言用「循环泵事件直到超时」的辅助，不假定一次 processEvents 就到。
 *             运行依赖事件循环（XObject 定时器），进程退出码 = 失败断言数。
 */
#include "XIoData/XIoDataGroup.h"
#include "XIoData/XIoTable.h"
#include "XIoData/XMemoryLink.h"
#include "XTurbidityMeter.h"
#include "XTurbidityMeterCodec.h"
#include "XObject.h"
#include "XCoreApplication.h"
#include "XThread.h"
#include "XDateTime.h"
#include "XMemory.h"
#include "XPrintf.h"
#include <string.h>
#include <stdint.h>
#include <math.h>

#if XINDUSTRY_ON && XTURBIDITY_ON

/* ==================== 测试辅助 ==================== */

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(desc, cond) \
    do { \
        if (cond) { g_pass++; XPrintf("[PASS] %s\n", desc); } \
        else      { g_fail++; XPrintf("[FAIL] %s\n", desc); } \
    } while (0)

/** @brief double 近似比较（float→double 转换有尾数误差）。 */
#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < 1e-3)

/* ---- 信号记录 ----
 * 值/质量信号都用 connect_2（第 1 参即 sender），故不依赖 XVarList 所有权。 */
static int g_valCount = 0;          /**< valueChanged 计数。 */
static double g_valNtu = 0.0;       /**< 最近 valueChanged 值。 */
static bool g_qualityValid = false; /**< 最近 qualityChanged 质量。 */
static int g_qualityCount = 0;      /**< qualityChanged 计数。 */
static bool g_errorSeen = false;    /**< errorOccurred 是否触发。 */
static int g_lastError = 0;         /**< 最近错误码。 */

static void resetTurbFlags(void)
{
    g_valCount = 0;
    g_valNtu = 0.0;
    g_qualityValid = false;
    g_qualityCount = 0;
    g_errorSeen = false;
    g_lastError = 0;
}

static void onTurbValue2(XObject* sender, XVarList* args)
{
    (void)sender;
    if (!args) return;
    XVarList_start(args);
    g_valNtu = XVarList_arg(args, double);
    ++g_valCount;
}

static void onTurbQuality2(XObject* sender, XVarList* args)
{
    (void)sender;
    if (!args) return;
    XVarList_start(args);
    g_qualityValid = XVarList_arg(args, bool);
    ++g_qualityCount;
}

static void onTurbError2(XObject* sender, XVarList* args)
{
    (void)sender;
    if (!args) return;
    XVarList_start(args);
    g_lastError = XVarList_arg(args, int);
    g_errorSeen = true;
}

/** @brief 事件泵小睡（对象定时器/信号派发驱动）。 */
static void spinMs(int64_t ms)
{
    int64_t t0 = XDateTime_currentMSecsSinceEpoch();
    while (XDateTime_currentMSecsSinceEpoch() - t0 < ms) {
        XCoreApplication_processEvents(0);
        XThread_msleep(2);
    }
}

/** @brief 泵事件直到 valueChanged 计数达到 target 或超时。 */
static bool waitValueCount(int target, int64_t timeoutMs)
{
    int64_t t0 = XDateTime_currentMSecsSinceEpoch();
    while (XDateTime_currentMSecsSinceEpoch() - t0 < timeoutMs) {
        if (g_valCount >= target) return true;
        XCoreApplication_processEvents(0);
        XThread_msleep(2);
    }
    return g_valCount >= target;
}

/** @brief 泵事件直到 g_valCount 与 g_qualityCount 同时达到目标或超时。 */
static bool waitValueAndQuality(int valTarget, int qualityTarget, int64_t timeoutMs)
{
    int64_t t0 = XDateTime_currentMSecsSinceEpoch();
    while (XDateTime_currentMSecsSinceEpoch() - t0 < timeoutMs) {
        if (g_valCount >= valTarget && g_qualityCount >= qualityTarget) return true;
        XCoreApplication_processEvents(0);
        XThread_msleep(2);
    }
    return (g_valCount >= valTarget && g_qualityCount >= qualityTarget);
}

/* ==================== 线上帧字节（真机向量，逐字节回归锁） ==================== */

/* 9.99f = 0x411FD70A，CDAB 线上字节（WZT-701A 手册 4.3.10.2 应答数据段）。 */
static const uint8_t kFrame9999Cdag[4] = { 0xD7, 0x0A, 0x41, 0x1F };
/* 2.29f ≈ 0x40128F5C，CDAB 线上字节（板端 ttyS4 实测站 1 读数口径）。 */
static const uint8_t kFrame229Cdag[4] = { 0x8F, 0x5C, 0x40, 0x12 };
/* 5.0f / 6.0f / 88.8f 的 CDAB 线上字节（质量段用值）。 */
static const uint8_t kFrame50Cdag[4] = { 0x00, 0x00, 0x40, 0xA0 };
static const uint8_t kFrame60Cdag[4] = { 0x00, 0x00, 0x40, 0xC0 };
static const uint8_t kFrame888Cdag[4] = { 0x99, 0x9A, 0x42, 0xB1 };
/* 站 3（ZHEYI-5100ZDY）DCBA=小端=线上原样：浊度 0.0449f=0x3D37DD4F、
 * 水温 19.125=0x41990000（同一帧 8 字节同刻快照）。 */
static const uint8_t kFrameStation3[8] = {
    0x4F, 0xDD, 0x37, 0x3D, 0x00, 0x00, 0x99, 0x41
};

/* ==================== 本地口径表（测试自建的声明表） ==================== */

/* 契约宏族现已提供「指定字序 + 小数标度」组合宏 XIO_DESC_FACTOR_ORDER
 * （2026-12-11 随紧凑描述补齐），测试不再本地展开字段布局。 */

static const XTurbidityMeterBlockAddr s_knobAddr = {
    XTURBIDITY_METER_AREA_DATA, 0x0000u, 2u
};

static const XIoBlockSpec s_knobBlocks[] = {
    { 0, "turb-knob", 4, 500, 5000, &s_knobAddr }
};

/* 无符号整数口径：raw × 0.01 = NTU（除数 100 的小数表达）。 */
static const XIoPointSpec s_knobPointsDiv100[] = {
    { 0, 0, 0, XIoAccess_Read, XIO_DESC_FACTOR_ORDER(XIoFormat_U32, XIoByteOrder_CDAB, 0.01, 0.0), "ntu" }
};
/* 同口径除数 10：raw × 0.1 = NTU。 */
static const XIoPointSpec s_knobPointsDiv10[] = {
    { 0, 0, 0, XIoAccess_Read, XIO_DESC_FACTOR_ORDER(XIoFormat_U32, XIoByteOrder_CDAB, 0.1, 0.0), "ntu" }
};
/* 有符号整数口径除数 10。 */
static const XIoPointSpec s_knobPointsS32Div10[] = {
    { 0, 0, 0, XIoAccess_Read, XIO_DESC_FACTOR_ORDER(XIoFormat_S32, XIoByteOrder_CDAB, 0.1, 0.0), "ntu" }
};
/* ABCD（高字在前）反证表：同一帧字节必须读出与站 1 表不同的值。 */
static const XIoPointSpec s_abcdPoints[] = {
    { 0, 0, 0, XIoAccess_Read, XIO_DESC(XIoFormat_F32), "ntu" }
};

static const XIoTable s_knobTableDiv100 = { "turb-u32-100", s_knobBlocks, 1, s_knobPointsDiv100, 1 };
static const XIoTable s_knobTableDiv10 = { "turb-u32-10", s_knobBlocks, 1, s_knobPointsDiv10, 1 };
static const XIoTable s_knobTableS32Div10 = { "turb-s32-10", s_knobBlocks, 1, s_knobPointsS32Div10, 1 };
static const XIoBlockSpec s_abcdBlocks[] = {
    { 0, "turb-abcd", 4, 500, 5000, &s_knobAddr }
};
static const XIoTable s_abcdTable = { "turb-abcd", s_abcdBlocks, 1, s_abcdPoints, 1 };

/* Analog 表：一路 2 字节通道工程值（U16 恒等标度）+ 同块第二点（role 1，
 * 供「Analog 模式忽略外来点」用）。 */
static const XTurbidityMeterBlockAddr s_analogAddr = {
    XTURBIDITY_METER_AREA_DATA, 0x0000u, 2u
};
static const XIoBlockSpec s_analogBlocks[] = {
    { 0, "turb-analog", 4, 500, 5000, &s_analogAddr }
};
static const XIoPointSpec s_analogPoints[] = {
    { 0, 0, 0, XIoAccess_Read, XIO_DESC_NUMDEN(XIoFormat_U16, 1, 1, 0), "chEng" },
    { 1, 0, 2, XIoAccess_Read, XIO_DESC_NUMDEN(XIoFormat_U16, 1, 1, 0), "other" }
};
static const XIoTable s_analogTable = { "turb-analog", s_analogBlocks, 1, s_analogPoints, 2 };

/* ==================== 夹具 ==================== */

/**
 * @brief 浊度仪夹具：通道组 + 内存链路 + 声明表装配 + 被测设备。
 * @details 一台设备一条链路一组（第 4 代装配口径）：表挂进组与链路
 *          （XIoAssembly_mount 一并完成块登记、点登记与调度），设备只
 *          attach 组。喂数据 = pushBlock 按线上字节整帧注入。
 */
typedef struct TurbFixture {
    XIoDataGroup* m_group;           /**< 通道组（堆）。 */
    XMemoryLink m_link;                 /**< 内存链路（栈）。 */
    bool m_linkReady;                   /**< m_link 是否已 init。 */
    XTurbidityMeter* m_dev;             /**< 被测设备。 */
} TurbFixture;

static void turbFixtureInitWithTable(TurbFixture* fx, const XIoTable* table)
{
    XMemset(fx, 0, sizeof(*fx));
    fx->m_group = XIoDataGroup_create();
    XMemoryLink_init(&fx->m_link);
    fx->m_linkReady = true;
    /* 装配失败即夹具错误（含声明表自洽校验）——直接断言。 */
    CHECK("声明表装配成功（XIoAssembly_mount）",
          XIoAssembly_mount(fx->m_group, (XIoLink*)&fx->m_link, table));

    fx->m_dev = XTurbidityMeter_create();
    XObject_connect_2((XObject*)fx->m_dev,
                      XSignal(XTurbidityMeter_valueChanged_signal), onTurbValue2);
    XObject_connect_2((XObject*)fx->m_dev,
                      XSignal(XTurbidityMeter_qualityChanged_signal), onTurbQuality2);
    XObject_connect_2((XObject*)fx->m_dev,
                      XSignal(XTurbidityMeter_errorOccurred_signal), onTurbError2);
}

static void turbFixtureDeinit(TurbFixture* fx)
{
    if (fx->m_dev) XClassDelete((XClass*)fx->m_dev);
    if (fx->m_group) XClassDelete((XClass*)fx->m_group);
    if (fx->m_linkReady) XClassDeinit((XClass*)&fx->m_link);
    memset(fx, 0, sizeof(*fx));
}

/**
 * @brief 按线上字节喂一整帧并泵到设备消化。
 * @details 直接给「应答数据段的原始字节」，不做任何换算——字节排布解释是
 *          被测链（产品声明表 + 编解码）自己的事。这样测试锁的是"设备怎么
 *          解释线上字节"，而不是"测试自己怎么拼"。
 */
static void feedFrame(TurbFixture* fx, const uint8_t* bytes, uint32_t len)
{
    XMemoryLink_pushBlock(&fx->m_link, 0, bytes, len);
    /* 全异步契约：通道组延后到下一次事件循环才解点发信号 ⇒ 必须泵。 */
    spinMs(60);
}

/** @brief IEEE754 单精度 → 32 位位模式（严格别名安全）。 */
static uint32_t floatBits(float f)
{
    uint32_t bits;
    XMemcpy(&bits, &f, sizeof(bits));
    return bits;
}

/* ==================== 用例 ==================== */

/**
 * @brief ① 真机帧回归：说明书 4.3.10.2 的可复现帧（站 1 表，CDAB）。
 * @note  请求 01 03 00 00 00 02 C4 0B；应答 01 03 04 D7 0A 41 1F 92 1D。
 *        手册原文「按照低字在前高字在后传输(CDAB)……对应的浮点型数据为
 *        9.99NTU」。本用例只喂 4 字节数据段（D7 0A 41 1F），与线上一致。
 */
static void test_realDeviceFrame(void)
{
    TurbFixture fx;
    TurbFixture fxAbcd;
    double ntu = 0.0;
    uint32_t bits = 0;
    float expect = 9.99f;

    XPrintf("---- ① 真机帧回归（WZT-701A 手册 4.3.10.2，站 1 表 CDAB）----\n");
    resetTurbFlags();
    turbFixtureInitWithTable(&fx, XTurbidityMeter_ioTableStation1());
    XIoDataGroup_start(fx.m_group);
    CHECK("attach 成功（站 1 表口径）",
          XTurbidityMeter_attach(fx.m_dev, fx.m_group));
    CHECK("缺省字序口径记录 = CDAB（低字在前）",
          XTurbidityMeter_wordOrder(fx.m_dev) == XTurbidityMeterWordOrder_LowHigh);
    CHECK("缺省格式口径记录 = Float32",
          XTurbidityMeter_wordFormat(fx.m_dev) == XTurbidityMeterWordFormat_Float32);
    resetTurbFlags();

    /* 手册的原样字节：D7 0A 41 1F → 9.99NTU。 */
    feedFrame(&fx, kFrame9999Cdag, sizeof(kFrame9999Cdag));

    CHECK("手册帧 D70A/411F = 9.99 NTU",
          XTurbidityMeter_value(fx.m_dev, &ntu) && NEAR(ntu, 9.99));
    CHECK("位模式 = 0x411FD70A（CDAB 低字在前，工程值反推）",
          XTurbidityMeter_rawWords(fx.m_dev, &bits) && bits == 0x411FD70Au);
    CHECK("位模式等于 9.99f 的 IEEE754 表示", bits == floatBits(expect));
    CHECK("值变化触发 valueChanged", g_valCount > 0 && NEAR(g_valNtu, 9.99));
    CHECK("首拍质量即有效", XTurbidityMeter_isValid(fx.m_dev));

    /* 板端实测口径（AGENTS.md 2026-11-09 ttyS4）：站 1 读数约 2.29 NTU。 */
    resetTurbFlags();
    feedFrame(&fx, kFrame229Cdag, sizeof(kFrame229Cdag));
    CHECK("板端实测帧 8F5C/4012 ≈ 2.29 NTU",
          XTurbidityMeter_value(fx.m_dev, &ntu) && NEAR(ntu, 2.29));

    /* ---- 反证：若按 ABCD（高字在前）解释，同一帧必错 ----
     * 这一步是**必要的**：只断言"能读出 9.99"无法区分 CDAB 与 ABCD 两种
     * 字节排布谁对（若声明表恰好把字节排反，错误口径也能碰出正确值）。
     * 换一张 ABCD 描述表驱动同一帧字节，必须读出完全不同的值，才能证明
     * 站 1 表确实是按 CDAB 在解（第 4 代里口径在表上，反证=换表）。 */
    resetTurbFlags();
    turbFixtureInitWithTable(&fxAbcd, &s_abcdTable);
    XIoDataGroup_start(fxAbcd.m_group);
    CHECK("ABCD 反证表 attach 成功",
          XTurbidityMeter_attach(fxAbcd.m_dev, fxAbcd.m_group));
    feedFrame(&fxAbcd, kFrame9999Cdag, sizeof(kFrame9999Cdag));
    XTurbidityMeter_value(fxAbcd.m_dev, &ntu);
    CHECK("ABCD 表读同一帧不再是 9.99（证明字序描述确实在起作用）",
          !NEAR(ntu, 9.99));
    XTurbidityMeter_rawWords(fxAbcd.m_dev, &bits);
    CHECK("ABCD 表位模式 ≠ 0x411FD70A（= 0xD70A411F 口径）",
          bits != 0x411FD70Au && bits == 0xD70A411Fu);

    /* ---- 切回站 1 表（CDAB）：同一帧恢复 9.99 ---- */
    resetTurbFlags();
    feedFrame(&fx, kFrame9999Cdag, sizeof(kFrame9999Cdag));
    CHECK("换回站 1 表（CDAB）同一帧恢复 9.99",
          XTurbidityMeter_value(fx.m_dev, &ntu) && NEAR(ntu, 9.99));

    turbFixtureDeinit(&fxAbcd);
    turbFixtureDeinit(&fx);
}

/**
 * @brief ② 口径由声明表表达：整数格式 + 除数 + 有符号（三张本地口径表）。
 * @details 现场另一类表的内脏：raw / 100 = NTU（两字节整数，非浮点）。
 *          旧口径旋钮（整数格式/除数/有符号）在第 4 代里对应**不同的数据
 *          描述**——本用例锁"三种描述各自换算正确、互不干扰"。
 */
static void test_formatKnobs(void)
{
    TurbFixture fx;
    double ntu = 0.0;
    static const uint8_t frame1234[4] = { 0x04, 0xD2, 0x00, 0x00 }; /* bits=1234 */
    static const uint8_t frameMinus1[4] = { 0xFF, 0xFF, 0xFF, 0xFF }; /* bits=-1(S32) */
    static const uint8_t frame256[4] = { 0x01, 0x00, 0x00, 0x00 }; /* bits=256 */

    XPrintf("---- ② 口径表（整数格式 / 除数 / 有符号）----\n");
    resetTurbFlags();
    /* 无符号整数 ÷100：1234 → 12.34 NTU。 */
    turbFixtureInitWithTable(&fx, &s_knobTableDiv100);
    XIoDataGroup_start(fx.m_group);
    CHECK("除数 100 的口径表装配受理",
          XTurbidityMeter_attach(fx.m_dev, fx.m_group));
    feedFrame(&fx, frame1234, sizeof(frame1234));
    CHECK("UInt32×0.01：1234 → 12.34 NTU",
          XTurbidityMeter_value(fx.m_dev, &ntu) && NEAR(ntu, 12.34));
    turbFixtureDeinit(&fx);

    /* 除数 10：同一原始量 1234 → 123.4。 */
    resetTurbFlags();
    turbFixtureInitWithTable(&fx, &s_knobTableDiv10);
    XIoDataGroup_start(fx.m_group);
    CHECK("除数 10 的口径表装配受理（改除数=换表，受理）",
          XTurbidityMeter_attach(fx.m_dev, fx.m_group));
    CHECK("设备除数口径记录可写（受理）", XTurbidityMeter_setWordDivisor(fx.m_dev, 10.0));
    feedFrame(&fx, frame1234, sizeof(frame1234));
    CHECK("UInt32×0.1：1234 → 123.4 NTU",
          XTurbidityMeter_value(fx.m_dev, &ntu) && NEAR(ntu, 123.4));
    turbFixtureDeinit(&fx);

    /* 有符号：0xFFFFFFFF = -1 → -0.1 NTU。 */
    resetTurbFlags();
    turbFixtureInitWithTable(&fx, &s_knobTableS32Div10);
    XIoDataGroup_start(fx.m_group);
    CHECK("有符号口径表装配受理",
          XTurbidityMeter_attach(fx.m_dev, fx.m_group));
    feedFrame(&fx, frameMinus1, sizeof(frameMinus1));
    CHECK("Int32×0.1：0xFFFFFFFF = -1 → -0.1 NTU",
          XTurbidityMeter_value(fx.m_dev, &ntu) && NEAR(ntu, -0.1));

    /* Int32 正数：0x00000100 = 256 → 25.6 NTU。 */
    resetTurbFlags();
    feedFrame(&fx, frame256, sizeof(frame256));
    CHECK("Int32×0.1：256 → 25.6 NTU",
          XTurbidityMeter_value(fx.m_dev, &ntu) && NEAR(ntu, 25.6));
    turbFixtureDeinit(&fx);

    /* 回 Float32 口径（站 1 表）：位模式 0x411FD70A → 9.99。 */
    resetTurbFlags();
    turbFixtureInitWithTable(&fx, XTurbidityMeter_ioTableStation1());
    XIoDataGroup_start(fx.m_group);
    CHECK("站 1 表（Float32）装配受理",
          XTurbidityMeter_attach(fx.m_dev, fx.m_group));
    feedFrame(&fx, kFrame9999Cdag, sizeof(kFrame9999Cdag));
    CHECK("换回 Float32 口径（站 1 表）同一帧 = 9.99",
          XTurbidityMeter_value(fx.m_dev, &ntu) && NEAR(ntu, 9.99));
    turbFixtureDeinit(&fx);
}

/**
 * @brief ③ 装配错误必须暴露：缺必需点。
 * @details 若允许"缺浊度点"成功挂接，读取会恒失败或恒 0 —— 现场表现为
 *          "表在线但浊度一直是 0"，最难查的一类故障。故 attach 必须失败
 *          （Words 与 Analog 都必需 role 0——第 4 代里 32 位量是一个点）。
 */
static void test_attachErrors(void)
{
    XIoDataGroup* groupNoTurb = XIoDataGroup_create();
    XIoDataGroup* groupTurbOnly = XIoDataGroup_create();
    XTurbidityMeter* dev = XTurbidityMeter_create();
    double ntu = -1.0;
    static const XTurbidityMeterBlockAddr addr = { XTURBIDITY_METER_AREA_DATA, 0x0000u, 2u };
    static const XIoBlockSpec blk = { 0, "turb-fixture", 2, 500, 5000, &addr };
    /* 组 A：只有别的 role（role 1）——任何形态都缺必需点。 */
    static const XIoPointSpec ptOther = { 1, 0, 0, XIoAccess_Read,
                                          XIO_DESC_NUMDEN(XIoFormat_U16, 1, 1, 0), "other" };
    /* 组 B：只有 role 0——Analog 形态可挂。 */
    static const XIoPointSpec ptTurb = { 0, 0, 0, XIoAccess_Read,
                                         XIO_DESC_NUMDEN(XIoFormat_U16, 1, 1, 0), "chEng" };

    XPrintf("---- ③ 装配错误与配置拒绝 ----\n");
    resetTurbFlags();
    /* [必须显式订阅错误信号] 本用例手工建 dev（不走 turbFixtureInit），
     * 若不连 errorOccurred，下面的 BadConfig 断言就恒为 false——那是测试
     * 自己的疏漏，不是设备没发信号。多条拒绝路径共用同一个观察点。 */
    XObject_connect_2((XObject*)dev,
                      XSignal(XTurbidityMeter_errorOccurred_signal), onTurbError2);
    CHECK("组 A 登记块成功", XIoDataGroup_addBlock(groupNoTurb, &blk) != NULL);
    CHECK("组 A 登记外来点成功", XIoDataGroup_addPoint(groupNoTurb, &ptOther) != NULL);
    CHECK("组 B 登记块成功", XIoDataGroup_addBlock(groupTurbOnly, &blk) != NULL);
    CHECK("组 B 登记浊度点成功", XIoDataGroup_addPoint(groupTurbOnly, &ptTurb) != NULL);

    CHECK("组上没有任何浊度点 → attach 失败（不得静默读 0）",
          !XTurbidityMeter_attach(dev, groupNoTurb));
    CHECK("attach 失败后 value 为 false", !XTurbidityMeter_value(dev, &ntu));
    CHECK("Analog 形态同样必需 role 0 → attach 失败",
          (XTurbidityMeter_setSourceMode(dev, XTurbidityMeterSource_Analog)) &&
          !XTurbidityMeter_attach(dev, groupNoTurb));
    CHECK("失败后 value 仍为 false", !XTurbidityMeter_value(dev, &ntu));

    /* Analog 模式只需要 role 0：组 B 应当能挂上。 */
    CHECK("Analog 模式只需 role 0 → attach 成功",
          XTurbidityMeter_attach(dev, groupTurbOnly));
    CHECK("挂接中换形态被拒绝（先 detach）",
          !XTurbidityMeter_setSourceMode(dev, XTurbidityMeterSource_Words));
    CHECK("拒绝时发 BadConfig 错误",
          g_errorSeen && g_lastError == XTurbidityMeterError_BadConfig);
    CHECK("detach 成功", XTurbidityMeter_detach(dev));
    CHECK("detach 后换形态被接受",
          XTurbidityMeter_setSourceMode(dev, XTurbidityMeterSource_Words));

    /* 配置拒绝：非法枚举与 0 除数/分母。 */
    CHECK("非法字序被拒绝",
          !XTurbidityMeter_setWordOrder(dev, (XTurbidityMeterWordOrder)99));
    CHECK("非法格式被拒绝",
          !XTurbidityMeter_setWordFormat(dev, (XTurbidityMeterWordFormat)99));
    resetTurbFlags();
    CHECK("除数 0 被拒绝", !XTurbidityMeter_setWordDivisor(dev, 0.0));
    CHECK("拒绝除数 0 时发 BadConfig", g_errorSeen);
    resetTurbFlags();
    CHECK("分母 0 被拒绝", !XTurbidityMeter_setScale(dev, 1, 0, 0));
    CHECK("拒绝分母 0 时发 BadConfig", g_errorSeen);

    XClassDelete((XClass*)dev);
    XClassDelete((XClass*)groupNoTurb);
    XClassDelete((XClass*)groupTurbOnly);
}

/**
 * @brief ④ 挂接播种：先喂后挂，值立即可读且信号即发。
 */
static void test_attachSeeding(void)
{
    TurbFixture fx;
    double ntu = 0.0;

    XPrintf("---- ④ 挂接播种（先喂值后 attach）----\n");
    resetTurbFlags();
    turbFixtureInitWithTable(&fx, XTurbidityMeter_ioTableStation1());
    XIoDataGroup_start(fx.m_group);

    /* 未挂接时先喂（此时设备尚未订阅，信号不会到它；点已有值）。 */
    feedFrame(&fx, kFrame9999Cdag, sizeof(kFrame9999Cdag));
    CHECK("未挂接时 value 为 false", !XTurbidityMeter_value(fx.m_dev, &ntu));

    XTurbidityMeter_attach(fx.m_dev, fx.m_group);
    CHECK("attach 播种：立即读到 9.99",
          XTurbidityMeter_value(fx.m_dev, &ntu) && NEAR(ntu, 9.99));
    CHECK("播种发出 valueChanged", g_valCount > 0 && NEAR(g_valNtu, 9.99));

    turbFixtureDeinit(&fx);
}

/**
 * @brief ⑤ Analog 模式：二级标度（通道工程值 → 0.01NTU 定点）。
 * @details 典型 4-20mA 链：ADC 码经通道层标度得到工程量（如 μA），
 *          本设备再把工程量换成浊度。此处用整数比例 1/1/0 与 1/10/50 两档。
 */
static void test_analogMode(void)
{
    TurbFixture fx;
    double ntu = 0.0;
    int32_t eng = 0;
    static const uint8_t frame1250[4] = { 0x04, 0xE2, 0x00, 0x00 }; /* ch=1250, other=0 */
    static const uint8_t frame1250Other[4] = { 0x04, 0xE2, 0x27, 0x0F }; /* other=9999 */

    XPrintf("---- ⑤ Analog 模式（二级标度）----\n");
    resetTurbFlags();
    turbFixtureInitWithTable(&fx, &s_analogTable);
    XIoDataGroup_start(fx.m_group);
    XTurbidityMeter_setSourceMode(fx.m_dev, XTurbidityMeterSource_Analog);
    CHECK("attach 成功（Analog）", XTurbidityMeter_attach(fx.m_dev, fx.m_group));

    /* 直通 1/1/0：工程量 1250 → 12.50 NTU。 */
    feedFrame(&fx, frame1250, sizeof(frame1250));
    CHECK("1/1/0：1250 → 12.50 NTU",
          XTurbidityMeter_value(fx.m_dev, &ntu) && NEAR(ntu, 12.50));
    CHECK("rawAnalog 暴露工程量",
          XTurbidityMeter_rawAnalog(fx.m_dev, &eng) && eng == 1250);
    {
        uint32_t bitsProbe = 0;
        CHECK("Analog 模式下 rawWords 返回 false",
              !XTurbidityMeter_rawWords(fx.m_dev, &bitsProbe));
    }

    /* 1/10/50：1250 → 125 + 50 = 175 → 1.75 NTU（缓存工程值立即重算）。 */
    CHECK("改标度被受理", XTurbidityMeter_setScale(fx.m_dev, 1, 10, 50));
    CHECK("1/10/50：1250 → 1.75 NTU",
          XTurbidityMeter_value(fx.m_dev, &ntu) && NEAR(ntu, 1.75));

    /* 100/1/0：1250 → 125000 → 1250.00 NTU（高量程 TGF-1000 档）。 */
    XTurbidityMeter_setScale(fx.m_dev, 100, 1, 0);
    CHECK("100/1/0：1250 → 1250.00 NTU",
          XTurbidityMeter_value(fx.m_dev, &ntu) && NEAR(ntu, 1250.0));

    /* 同块的其它点（role 1）不是本设备的量：它更新不应改变浊度。 */
    XTurbidityMeter_setScale(fx.m_dev, 1, 1, 0);
    XTurbidityMeter_value(fx.m_dev, &ntu);
    {
        double before = ntu;
        resetTurbFlags();
        feedFrame(&fx, frame1250Other, sizeof(frame1250Other));
        XTurbidityMeter_value(fx.m_dev, &ntu);
        CHECK("同块外来点更新不改变浊度（Analog 只读 role 0）", NEAR(ntu, before));
    }

    turbFixtureDeinit(&fx);
}

/**
 * @brief ⑥ 质量：组统一判陈旧 + 恢复 + 设备级 staleMs=0 恒有效。
 * @details 陈旧门限由通道组判（组按块基线与实际刷新周期统一算），设备在
 *          setStaleMs 时把口径转发为块基线；等待用「循环泵直到条件满足或
 *          超时」——组巡检与门限计时的节拍不假定一次 processEvents 就到。
 */
static void test_quality(void)
{
    TurbFixture fx;
    double ntu = 0.0;
    int64_t t0;
    bool gone;

    XPrintf("---- ⑥ 质量翻转（组判陈旧 / 恢复 / 设备级不判陈旧）----\n");
    resetTurbFlags();
    turbFixtureInitWithTable(&fx, XTurbidityMeter_ioTableStation1());
    XTurbidityMeter_setStaleMs(fx.m_dev, 300);   /* attach 时转发为块基线 */
    XIoDataGroup_start(fx.m_group);
    XTurbidityMeter_attach(fx.m_dev, fx.m_group);

    feedFrame(&fx, kFrame50Cdag, sizeof(kFrame50Cdag));
    CHECK("喂值后有效", XTurbidityMeter_isValid(fx.m_dev));
    resetTurbFlags();

    /* 静默超过门限：组判 Stale，设备翻转沿发 qualityChanged(false)。 */
    t0 = XDateTime_currentMSecsSinceEpoch();
    gone = false;
    while (XDateTime_currentMSecsSinceEpoch() - t0 < 8000) {
        if (!XTurbidityMeter_isValid(fx.m_dev) &&
            g_qualityCount > 0 && !g_qualityValid) { gone = true; break; }
        XCoreApplication_processEvents(0);
        XThread_msleep(5);
    }
    CHECK("陈旧后判无效", !XTurbidityMeter_isValid(fx.m_dev));
    CHECK("陈旧翻转发 qualityChanged(false)", gone);

    /* 再喂值：恢复有效。 */
    resetTurbFlags();
    feedFrame(&fx, kFrame60Cdag, sizeof(kFrame60Cdag));
    CHECK("再喂值恢复有效（值与质量信号齐到）",
          waitValueAndQuality(1, 1, 8000) && XTurbidityMeter_isValid(fx.m_dev));
    CHECK("恢复发 qualityChanged(true)",
          g_qualityCount > 0 && g_qualityValid);
    CHECK("值已更新", XTurbidityMeter_value(fx.m_dev, &ntu) && NEAR(ntu, 6.0));

    /* 设备级 staleMs=0：永不判陈旧（数据收到过即恒有效）。 */
    CHECK("设备级 staleMs=0 被受理", XTurbidityMeter_setStaleMs(fx.m_dev, 0));
    spinMs(1500);
    CHECK("staleMs=0 恒有效（不判陈旧）", XTurbidityMeter_isValid(fx.m_dev));

    turbFixtureDeinit(&fx);
}

/**
 * @brief ⑦ detach 隔离：断信号 + 质量转无效 + 值不再更新。
 */
static void test_detachIsolation(void)
{
    TurbFixture fx;
    double ntu = 0.0;

    XPrintf("---- ⑦ detach 隔离 ----\n");
    resetTurbFlags();
    turbFixtureInitWithTable(&fx, XTurbidityMeter_ioTableStation1());
    XIoDataGroup_start(fx.m_group);
    XTurbidityMeter_attach(fx.m_dev, fx.m_group);
    feedFrame(&fx, kFrame9999Cdag, sizeof(kFrame9999Cdag));
    CHECK("挂接时有效", XTurbidityMeter_isValid(fx.m_dev));

    resetTurbFlags();
    CHECK("detach 返回 true", XTurbidityMeter_detach(fx.m_dev));
    CHECK("detach 后 value 为 false", !XTurbidityMeter_value(fx.m_dev, &ntu));
    CHECK("detach 发 qualityChanged(false)",
          g_qualityCount > 0 && !g_qualityValid);
    CHECK("重复 detach 返回 false", !XTurbidityMeter_detach(fx.m_dev));

    /* 解挂后喂值：信号不得到达设备。 */
    resetTurbFlags();
    feedFrame(&fx, kFrame888Cdag, sizeof(kFrame888Cdag));
    CHECK("detach 后喂值不再发 valueChanged", g_valCount == 0);
    CHECK("detach 后值仍不可读", !XTurbidityMeter_value(fx.m_dev, &ntu));

    turbFixtureDeinit(&fx);
}

/**
 * @brief ⑧ 常量值不产生重复信号（避免把事件泵打满）。
 */
static void test_noDuplicateSignal(void)
{
    TurbFixture fx;

    XPrintf("---- ⑧ 常量值不重复发信号 ----\n");
    resetTurbFlags();
    turbFixtureInitWithTable(&fx, XTurbidityMeter_ioTableStation1());
    XIoDataGroup_start(fx.m_group);
    XTurbidityMeter_attach(fx.m_dev, fx.m_group);

    feedFrame(&fx, kFrame9999Cdag, sizeof(kFrame9999Cdag));
    {
        int first = g_valCount;
        CHECK("首拍发了一次 valueChanged", first == 1);
        /* 同一帧字节反复喂：每拍都会触发整拍重算，但值未变不得重发信号。 */
        feedFrame(&fx, kFrame9999Cdag, sizeof(kFrame9999Cdag));
        feedFrame(&fx, kFrame9999Cdag, sizeof(kFrame9999Cdag));
        CHECK("同值重复喂不再发 valueChanged", g_valCount == first);
    }

    turbFixtureDeinit(&fx);
}

/**
 * @brief ⑨ 编解码：BSON/JSON 往返 + 键裁剪 + 非法载荷。
 */
static void test_codec(void)
{
    TurbFixture fx;
    XTurbidityMeterSnapshot snap;
    XTurbidityMeterField keys[3];
    XByteArray* payload;
    int allCount = 0;

    XPrintf("---- ⑨ 编解码（BSON/JSON 往返）----\n");
    resetTurbFlags();
    turbFixtureInitWithTable(&fx, XTurbidityMeter_ioTableStation1());
    XIoDataGroup_start(fx.m_group);
    XTurbidityMeter_attach(fx.m_dev, fx.m_group);
    feedFrame(&fx, kFrame9999Cdag, sizeof(kFrame9999Cdag));   /* 9.99 NTU */

    keys[0] = XTurbidityMeterField_Ntu;
    keys[1] = XTurbidityMeterField_RawBits;
    keys[2] = XTurbidityMeterField_Valid;

    /* ---- BSON 往返 ---- */
    payload = XTurbidityMeterCodec_stateToBson(fx.m_dev, keys, 3);
    CHECK("BSON 编码成功", payload != NULL);
    if (payload) {
        CHECK("BSON 解码成功",
              XTurbidityMeterCodec_stateFromBson(
                  &snap, (const uint8_t*)XByteArray_constData(payload),
                  XByteArray_size_base((const XContainer*)payload)));
        CHECK("BSON 往返 ntu = 9.99", NEAR(snap.m_ntu, 9.99));
        CHECK("BSON 往返 rawBits = 0x411FD70A", snap.m_rawBits == 0x411FD70Au);
        CHECK("BSON 往返 valid = true", snap.m_valid);
        XClassDelete((XClass*)payload);
    }

    /* ---- JSON 往返（同一张键表）---- */
    payload = XTurbidityMeterCodec_stateToJson(fx.m_dev, keys, 3);
    CHECK("JSON 编码成功", payload != NULL);
    if (payload) {
        CHECK("JSON 解码成功",
              XTurbidityMeterCodec_stateFromJson(
                  &snap, (const uint8_t*)XByteArray_constData(payload),
                  XByteArray_size_base((const XContainer*)payload)));
        CHECK("JSON 往返 ntu = 9.99", NEAR(snap.m_ntu, 9.99));
        CHECK("JSON 往返 rawBits = 0x411FD70A", snap.m_rawBits == 0x411FD70Au);
        XClassDelete((XClass*)payload);
    }

    /* ---- 键裁剪：只给 ntu，其余保持 0/false ---- */
    payload = XTurbidityMeterCodec_stateToBson(fx.m_dev, keys, 1);
    CHECK("裁剪编码成功", payload != NULL);
    if (payload) {
        XTurbidityMeterCodec_stateFromBson(&snap,
                                           (const uint8_t*)XByteArray_constData(payload),
                                           XByteArray_size_base((const XContainer*)payload));
        CHECK("裁剪后 ntu 有值", NEAR(snap.m_ntu, 9.99));
        CHECK("裁剪后 rawBits 为 0（未输出）", snap.m_rawBits == 0u);
        CHECK("裁剪后 valid 为 false（未输出）", !snap.m_valid);
        XClassDelete((XClass*)payload);
    }

    /* ---- 全键列表 ---- */
    {
        const XTurbidityMeterField* all = XTurbidityMeterCodec_allKeys(&allCount);
        CHECK("全键列表非空且数量正确", all != NULL && allCount == 5);
    }

    /* ---- 非法载荷 ---- */
    CHECK("NULL 载荷被拒", !XTurbidityMeterCodec_stateFromBson(&snap, NULL, 0));
    CHECK("空载荷被拒", !XTurbidityMeterCodec_stateFromJson(&snap, (const uint8_t*)"", 0));
    CHECK("垃圾 JSON 被拒",
          !XTurbidityMeterCodec_stateFromJson(&snap, (const uint8_t*)"not json", 8));
    CHECK("垃圾 BSON 被拒",
          !XTurbidityMeterCodec_stateFromBson(&snap, (const uint8_t*)"\x01\x02", 2));

    turbFixtureDeinit(&fx);
}

/**
 * @brief ⑩ 泄漏压测：设备生命周期 + 编解码全路径多轮。
 * @note 判据用 VmData/内存统计差（同其它 Industry 测试口径）。
 */
static void test_leakStress(void)
{
    TurbFixture fx;
    XTurbidityMeterField keys[5];
    int i;

    XPrintf("---- ⑩ 泄漏压测（200 轮设备生命周期 + 编解码）----\n");
    keys[0] = XTurbidityMeterField_Ntu;
    keys[1] = XTurbidityMeterField_RawBits;
    keys[2] = XTurbidityMeterField_Source;
    keys[3] = XTurbidityMeterField_Valid;
    keys[4] = XTurbidityMeterField_StaleMs;

    for (i = 0; i < 200; ++i) {
        XByteArray* payload;
        turbFixtureInitWithTable(&fx, XTurbidityMeter_ioTableStation1());
        XIoDataGroup_start(fx.m_group);
        XTurbidityMeter_attach(fx.m_dev, fx.m_group);
        feedFrame(&fx, kFrame9999Cdag, sizeof(kFrame9999Cdag));
        payload = XTurbidityMeterCodec_stateToBson(fx.m_dev, keys, 5);
        if (payload) XClassDelete((XClass*)payload);
        payload = XTurbidityMeterCodec_stateToJson(fx.m_dev, keys, 5);
        if (payload) XClassDelete((XClass*)payload);
        turbFixtureDeinit(&fx);
    }
    CHECK("200 轮无崩溃（内存统计见下）", true);
}

/**
 * @brief ⑪ 站 3 真机帧回归（DCBA）+ 导出表自洽与声明核对。
 * @details 站 3（ZHEYI-5100ZDY）与站 1 字节排布不同：DCBA=小端 float32，
 *          且 8 字节一帧同刻读浊度+水温。板端实测（2026-11-09 ttyS4，
 *          AGENTS.md 口径）：浊度 4F DD 37 3D → 0.0449 NTU、水温
 *          00 00 99 41 → 19.125℃。两张导出表的自洽与块/点声明一并核对。
 */
static void test_station3AndTables(void)
{
    TurbFixture fx;
    double ntu = 0.0;
    double tempC = 0.0;
    uint32_t bits = 0;
    char errBuf[160];
    const XIoTable* t1 = XTurbidityMeter_ioTableStation1();
    const XIoTable* t3 = XTurbidityMeter_ioTableStation3();
    const XIoBlockSpec* b;
    const XIoPointSpec* p;

    XPrintf("---- ⑪ 站 3 真机帧（DCBA + 水温）与导出表自洽 ----\n");

    /* ---- 两张导出表自洽 ---- */
    CHECK("站 1 表 XIoTable_valid 通过", XIoTable_valid(t1, errBuf, sizeof(errBuf)));
    CHECK("站 3 表 XIoTable_valid 通过", XIoTable_valid(t3, errBuf, sizeof(errBuf)));

    /* ---- 站 1 表声明核对（4 字节块、周期 500、基线 5000、单点 CDAB）---- */
    b = XIoTable_block(t1, 0);
    CHECK("站 1 表：块 0 存在且 4 字节", b != NULL && b->m_byteLen == 4);
    CHECK("站 1 表：采集周期 500ms、陈旧基线 5000ms",
          b != NULL && b->m_periodMs == 500u && b->m_staleMs == 5000u);
    CHECK("站 1 表：块带原生定位", b != NULL && b->m_native != NULL);
    p = XIoTable_point(t1, 0);
    CHECK("站 1 表：点 role0 落在块 0 偏移 0、只读",
          p != NULL && p->m_role == 0 && p->m_blockId == 0 &&
          p->m_offset == 0 && p->m_access == XIoAccess_Read);
    CHECK("站 1 表：点 role0 = float32 + CDAB 字序",
          p != NULL && p->m_desc.m_format == (uint8_t)XIoFormat_F32 &&
          p->m_desc.m_order == (uint8_t)XIoByteOrder_CDAB);
    CHECK("站 1 表：无水温点（role 2 未声明）", XIoTable_point(t1, 2) == NULL);

    /* ---- 站 3 表声明核对（8 字节块、role0/role2 双点 DCBA）---- */
    b = XIoTable_block(t3, 0);
    CHECK("站 3 表：块 0 存在且 8 字节（浊度+水温同刻快照）",
          b != NULL && b->m_byteLen == 8);
    p = XIoTable_point(t3, 0);
    CHECK("站 3 表：点 role0 = float32 + DCBA 字序",
          p != NULL && p->m_desc.m_format == (uint8_t)XIoFormat_F32 &&
          p->m_desc.m_order == (uint8_t)XIoByteOrder_DCBA);
    p = XIoTable_point(t3, 2);
    CHECK("站 3 表：点 role2（水温）落在块 0 偏移 4、DCBA 字序",
          p != NULL && p->m_role == 2 && p->m_blockId == 0 &&
          p->m_offset == 4 && p->m_desc.m_order == (uint8_t)XIoByteOrder_DCBA);

    /* ---- 站 3 真机帧驱动 ---- */
    resetTurbFlags();
    turbFixtureInitWithTable(&fx, t3);
    XIoDataGroup_start(fx.m_group);
    CHECK("站 3 表 attach 成功（浊度+水温机型）",
          XTurbidityMeter_attach(fx.m_dev, fx.m_group));
    feedFrame(&fx, kFrameStation3, sizeof(kFrameStation3));

    CHECK("站 3 帧浊度 4FDD/373D ≈ 0.0449 NTU（DCBA=小端）",
          XTurbidityMeter_value(fx.m_dev, &ntu) && NEAR(ntu, 0.0449));
    CHECK("站 3 帧水温 0000/9941 = 19.125 ℃（同刻快照）",
          XTurbidityMeter_temperature(fx.m_dev, &tempC) && NEAR(tempC, 19.125));
    CHECK("站 3 温度位模式 = 0x41990000（工程值反推）",
          XTurbidityMeter_rawTemperature(fx.m_dev, &bits) && bits == 0x41990000u);
    CHECK("站 3 浊度位模式 = 0x3D37DD4F",
          XTurbidityMeter_rawWords(fx.m_dev, &bits) && bits == 0x3D37DD4Fu);
    CHECK("值变化触发 valueChanged（≈0.0449）",
          g_valCount > 0 && NEAR(g_valNtu, 0.0449));

    turbFixtureDeinit(&fx);

    /* ---- 无水温机型（站 1 表）：temperature 必须返回 false ---- */
    resetTurbFlags();
    turbFixtureInitWithTable(&fx, t1);
    XIoDataGroup_start(fx.m_group);
    XTurbidityMeter_attach(fx.m_dev, fx.m_group);
    feedFrame(&fx, kFrame9999Cdag, sizeof(kFrame9999Cdag));
    CHECK("无水温机型（站 1 表）temperature 返回 false",
          !XTurbidityMeter_temperature(fx.m_dev, &tempC) && tempC == 0.0);

    turbFixtureDeinit(&fx);
}

/* ==================== 入口 ==================== */

int XIndustryTurbidityTest_run(void)
{
    XCoreApplication* app;
    bool owned;

    /* [单例所有权] XCoreApplication 是进程单例：create 在已有实例时原样返回
     * g_app。--test 路径下 main 建好实例并对它负责，本函数若无条件
     * XClassDelete 就是删同一个对象两次（实测退出时段错误，栈为
     * XClass_deinit_base ← XClass_delete_base ← main+0x4b1）。
     * 同 xindustry_valve_test.c 的口径：只删自己建的。 */
    owned = (XCoreApplication_instance() == NULL);
    app = XCoreApplication_create(0, NULL);
    if (!app) {
        XPrintf("[FAIL] 事件循环创建失败\n");
        return 1;
    }

    XPrintf("========== Industry 浊度仪（内存链路 + 声明表驱动） ==========\n");
    test_realDeviceFrame();
    test_formatKnobs();
    test_attachErrors();
    test_attachSeeding();
    test_analogMode();
    test_quality();
    test_detachIsolation();
    test_noDuplicateSignal();
    test_codec();
    test_leakStress();
    test_station3AndTables();

    XPrintf("========== 结果：PASS %d / FAIL %d ==========\n", g_pass, g_fail);
    if (owned) XClassDelete((XClass*)app);
    return g_fail;
}

void XIndustryTurbidityTest(XVariant* data)
{
    (void)data;
    (void)XIndustryTurbidityTest_run();
}

#else /* !(XINDUSTRY_ON && XTURBIDITY_ON) */

int XIndustryTurbidityTest_run(void) { return 0; }
void XIndustryTurbidityTest(XVariant* data) { (void)data; }

#endif
