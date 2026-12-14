/**
 * @file       xindustry_valve_test.c
 * @brief      Industry 工业设备层电磁阀状态机测试（内存链路喂块，无硬件依赖）。
 * @details    [2026-12-06 XIoData 第 4 代迁移] 覆盖（旧断言意图逐条保留）：
 *             XIoPoint 基础（声明驱动 tag/读写方向/role 占用与越界拒绝）、
 *             None 口径写落定到位、DualLimit 口径限位推进与播种、双限位
 *             矛盾、在途超时转故障、写请求当场拒绝、写落定失败、未挂接
 *             拒绝、解挂信号隔离。
 *             驱动方式：组 + 声明表（XIoTable）+ 进程内假链路
 *             （XMemoryLink）——限位经 XMemoryLink_pushBlock 喂块（等价
 *             设备上报一帧），动作出口写经 writeBool 落到链路写记录
 *             （writeAt 读回校验）。
 *             [全异步契约] 组把链路事件**延后到下一次事件循环**才发射
 *             （通知晚于当前调用栈）⇒ 每次喂块 / 写受理后必须泵事件再断言
 *             （spinMs）；「完成晚于写调用返回」本身是断言项（open 返回后
 *             先断言仍在途，泵事件后才到位）。
 *             [口径变化] 旧 test_ioPointBasics 的「点可配置类型/role」迁移为
 *             声明表口径（点不再可配置：类型/role 全在 XIoPointSpec）；
 *             同步链路特判（写调用栈内到位）随契约删除。
 *             运行依赖事件循环（XObject 定时器 + 延后发射），进程退出码
 *             0=全绿。
 */
#include "XIoData/XIoDataGroup.h"
#include "XIoData/XIoPoint.h"
#include "XIoData/XIoTable.h"
#include "XIoData/XMemoryLink.h"

#include "XSolenoidValve.h"
#include "XObject.h"
#include "XCoreApplication.h"
#include "XThread.h"
#include "XDateTime.h"
#include "XPrintf.h"
#include <string.h>
#include <stdint.h>

#if XINDUSTRY_ON && XSOLENOID_VALVE_ON

/* ==================== 测试辅助 ==================== */

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(desc, cond) \
    do { \
        if (cond) { g_pass++; XPrintf("[PASS] %s\n", desc); } \
        else      { g_fail++; XPrintf("[FAIL] %s\n", desc); } \
    } while (0)

/* 电磁阀信号记录（connect_2：第 1 参即 sender） */
static XSolenoidValveState g_lastState = XSolenoidValveState_Unknown;
static bool g_opened = false;
static bool g_closed = false;
static bool g_timedOut = false;
static bool g_errorSeen = false;
static int g_lastError = 0;

static void resetFlags(void)
{
    g_lastState = XSolenoidValveState_Unknown;
    g_opened = false;
    g_closed = false;
    g_timedOut = false;
    g_errorSeen = false;
    g_lastError = 0;
}

static void onStateChanged2(XObject* sender, XVarList* args)
{
    (void)sender;
    XVarList_start(args);
    g_lastState = XVarList_arg(args, XSolenoidValveState);
}

static void onOpened2(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    g_opened = true;
}

static void onClosed2(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    g_closed = true;
}

static void onTimeout2(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    g_timedOut = true;
}

static void onError2(XObject* sender, XVarList* args)
{
    (void)sender;
    XVarList_start(args);
    g_lastError = XVarList_arg(args, int);
    g_errorSeen = true;
}

/**
 * @brief 循环泵事件直到超时（一次 pump 不保证延后信号到齐，不假定单次即达）。
 */
static void spinMs(int64_t ms)
{
    int64_t t0 = XDateTime_currentMSecsSinceEpoch();
    while (XDateTime_currentMSecsSinceEpoch() - t0 < ms) {
        XCoreApplication_processEvents(0);
        XThread_msleep(2);   /* 非阻塞拍 + 小睡：对象定时器泵法同相位回归测试 */
    }
}

/* ==================== 夹具（组 + 声明表 + 内存链路） ==================== */

/* 块 0 = 动作出口（只写、不轮询）；块 1 = 双限位（喂块驱动）。周期 0 =
 * 不周期采集 ⇒ 块质量只在 BlockData 时翻 Good、不按时间判陈旧，测试
 * 时序与机器快慢解耦。原生地址用非空占位（内存链路不读；声明表校验
 * 要求非 NULL）。 */
static const XIoBlockSpec kValveBlocks[] = {
    { 0u, "valveOut", 1u, 0u, 0u, (const void*)1 },
    { 1u, "valveLim", 1u, 0u, 0u, (const void*)2 },
};

/* role 1 = 出口（位 0，可写）；role 2 = 开限位（位 0）；role 3 = 关限位（位 1）。 */
static const XIoPointSpec kValvePoints[] = {
    { 1u, 0u, 0u, XIoAccess_Write, XIO_BIT(0), "out"        },
    { 2u, 1u, 0u, XIoAccess_Read,  XIO_BIT(0), "openLimit"  },
    { 3u, 1u, 0u, XIoAccess_Read,  XIO_BIT(1), "closeLimit" },
};

static const XIoTable kValveTable = { "阀夹具", kValveBlocks, 2, kValvePoints, 3 };

/** @brief 阀夹具：组 + 内存链路 + 声明表整表装配（点由组托管）。 */

typedef struct ValveFixture {
    XIoDataGroup* grp;    /**< 通道组（堆）。 */
    XMemoryLink* link;       /**< 进程内假链路（堆；喂块/写记录入口）。 */
} ValveFixture;

static void fixtureInit(ValveFixture* fx)
{
    XMemset(fx, 0, sizeof(*fx));
    fx->grp = XIoDataGroup_create();
    fx->link = XMemoryLink_create();
    CHECK("夹具装配", fx->grp && fx->link &&
          XIoAssembly_mount(fx->grp, (XIoLink*)fx->link, &kValveTable));
    CHECK("夹具启动", XIoDataGroup_start(fx->grp));

}

static void fixtureDeinit(ValveFixture* fx)
{
    if (fx->grp) {
        XIoDataGroup_stop(fx->grp);
        XClassDelete(fx->grp);
        fx->grp = NULL;
    }
    if (fx->link) {
        XClassDelete((XClass*)fx->link);
        fx->link = NULL;
    }
}

/** @brief 按 role 取夹具点（组托管）。 */
static XIoPoint* fxPoint(ValveFixture* fx, uint16_t role)
{
    return XIoDataGroup_pointAt(fx->grp, role);
}

/**
 * @brief 限位喂块（等价设备上报一帧）：bit0=开限位、bit1=关限位。
 * @note 整块推送：一次喂入即双限位同帧刷新（真实总线一帧一拍口径）。
 */
static void mockLimitsSet(ValveFixture* fx, bool openActive, bool closeActive)
{
    uint8_t byte = (uint8_t)((openActive ? 0x01u : 0u) |
                             (closeActive ? 0x02u : 0u));
    (void)XMemoryLink_pushBlock(fx->link, 1u, &byte, 1u);
}

/**
 * @brief 读第 index 条写记录的首字节（出口线上值；非 0=开阀驱动）。
 * @return 记录存在返回 true 并写 out。
 */
static bool fxWrittenByte(ValveFixture* fx, int index, uint8_t* out)
{
    XIoWriteData hdr;
    uint8_t buf[4] = { 0, 0, 0, 0 };

    if (!XMemoryLink_writeAt(fx->link, index, &hdr, buf, sizeof(buf))) return false;
    *out = buf[0];
    (void)hdr;
    return true;
}

/* ==================== 用例 ==================== */

/* 点基础语义：声明驱动（tag/读写方向/role/块归属），role 占用与越界在组登记时拒绝 */
static void test_ioPointBasics(void)
{
    static const XIoBlockSpec blk = { 0u, "p", 1u, 0u, 0u, (const void*)1 };
    static const XIoPointSpec spec = { 7u, 0u, 0u, XIoAccess_Read, XIO_BIT(2), "DI0" };
    static const XIoPointSpec dupSpec = { 7u, 0u, 0u, XIoAccess_Read, XIO_BIT(3), "dup" };
    static const XIoPointSpec oobSpec = { 9999u, 0u, 0u, XIoAccess_Read, XIO_BIT(4), "oob" };
    XIoPoint pt;
    XIoDataGroup* grp;
    XMemoryLink* link;
    bool b = true;

    XIoPoint_init(&pt, &spec);
    CHECK("tag 保存", XIoPoint_tag(&pt) != NULL &&
          strcmp(XIoPoint_tag(&pt), "DI0") == 0);
    CHECK("默认无效", !XIoPoint_hasValue(&pt));
    /* 契约（XIoPoint.h）：按类型取值先过「有值 ∧ 数值」闸；无值时不提供
     * 任何取值入口，out 自然不被触碰（b 保持初值 true）。 */
    CHECK("无值时不提供取值（数值判定 false）",
          !XIoPoint_valueIsNumeric(&pt) && b);
    CHECK("读写方向按声明生效", XIoPoint_readable(&pt) && !XIoPoint_writable(&pt) &&
          XIoPoint_access(&pt) == XIoAccess_Read);
    CHECK("role 按声明生效", XIoPoint_role(&pt) == 7u);
    CHECK("块归属按声明生效", XIoPoint_blockId(&pt) == 0u);
    XClassDeinit((XClass*)&pt);

    /* 组登记口径：role 是组内下标——占用与越界都在 addPoint 暴露。 */
    grp = XIoDataGroup_create();
    link = XMemoryLink_create();
    CHECK("基础夹具装配", grp && link &&
          XIoAssembly_mount(grp, (XIoLink*)link, &kValveTable));
    CHECK("声明点登记组托管", XIoDataGroup_addPoint(grp, &spec) != NULL);
    CHECK("声明点在组内", XIoDataGroup_pointAt(grp, 7u) != NULL);
    CHECK("role 占用拒绝", XIoDataGroup_addPoint(grp, &dupSpec) == NULL);
    CHECK("role 越界拒绝", XIoDataGroup_addPoint(grp, &oobSpec) == NULL);
    XClassDelete(grp);
    XClassDelete((XClass*)link);
}

/* None 口径：出口写落定成功即推断到位（全异步：完成晚于受理） */
static void test_noneModeSync(void)
{
    ValveFixture fx;
    XSolenoidValve* valve = XSolenoidValve_create();
    uint8_t line = 0xFFu;

    fixtureInit(&fx);
    resetFlags();
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_stateChanged_signal), onStateChanged2);
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_opened_signal), onOpened2);
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_closed_signal), onClosed2);

    CHECK("挂接出口", XSolenoidValve_attachOutput(valve, fx.grp, fxPoint(&fx, 1)));
    CHECK("挂接后 Unknown", g_lastState == XSolenoidValveState_Unknown);
    CHECK("开阀受理", XSolenoidValve_open(valve));
    /* 全异步契约：完成晚于写调用返回——受理返回时仍在途，尚未到位。 */
    CHECK("受理时仍在途（完成晚于调用返回）",
          XSolenoidValve_state(valve) == XSolenoidValveState_Opening && !g_opened);
    spinMs(20);
    CHECK("None 口径写落定开到位", g_lastState == XSolenoidValveState_Open && g_opened);
    CHECK("出口已驱动到线上（开）", XMemoryLink_writeCount(fx.link) == 1 &&
          fxWrittenByte(&fx, 0, &line) && line != 0u);
    CHECK("关阀受理", XSolenoidValve_close(valve));
    spinMs(20);
    CHECK("None 口径写落定关到位", g_lastState == XSolenoidValveState_Closed && g_closed);
    CHECK("出口已驱动到线上（关）", XMemoryLink_writeCount(fx.link) == 2 &&
          fxWrittenByte(&fx, 1, &line) && line == 0u);
    /* 此刻阀在 Closed。全异步契约下「立即到位」只在**已开位**上才与幂等
     * 自洽（受理后状态是 Opening，完成晚于调用返回——前段已断言），故先
     * 做一次真实重开（第 3 次驱动）落定到开位，再在开位上验证幂等语义
     * （XSolenoidValve.h：已在开位时 open 幂等返回 true、不重复驱动出口）。 */
    CHECK("关位后重开受理", XSolenoidValve_open(valve));
    spinMs(20);
    CHECK("关位后重开到位", XSolenoidValve_state(valve) == XSolenoidValveState_Open);
    CHECK("开位幂等", XSolenoidValve_open(valve) &&
          XSolenoidValve_state(valve) == XSolenoidValveState_Open);
    spinMs(20);
    CHECK("幂等不重驱动出口", XMemoryLink_writeCount(fx.link) == 3);
    CHECK("isFullyOpen/isFullyClosed", XSolenoidValve_isFullyOpen(valve) == true &&
          XSolenoidValve_isFullyClosed(valve) == false);
    XClassDelete(valve);
    fixtureDeinit(&fx);
}

/* DualLimit 口径：限位喂块推进状态机，写落定不直接判到位 */
static void test_dualLimitProgress(void)
{
    ValveFixture fx;
    XSolenoidValve* valve = XSolenoidValve_create();

    fixtureInit(&fx);
    resetFlags();
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_stateChanged_signal), onStateChanged2);
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_opened_signal), onOpened2);
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_closed_signal), onClosed2);
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_errorOccurred_signal), onError2);

    CHECK("双限位挂接", XSolenoidValve_attachFeedback_2(valve, fx.grp,
          fxPoint(&fx, 2), fxPoint(&fx, 3)));
    CHECK("反馈口径切换", XSolenoidValve_setFeedbackMode(valve,
          XSolenoidValveFeedbackMode_DualLimit));
    XSolenoidValve_setTimeoutMs(valve, 0);   /* 本用例关监督，专心测限位 */
    CHECK("挂接出口", XSolenoidValve_attachOutput(valve, fx.grp, fxPoint(&fx, 1)));
    CHECK("播种：双限位无效为 Unknown", g_lastState == XSolenoidValveState_Unknown);

    CHECK("开阀受理进入 Opening", XSolenoidValve_open(valve) &&
          g_lastState == XSolenoidValveState_Opening);
    spinMs(20);   /* 写落定到达：DualLimit 口径不因落定判到位 */
    CHECK("落定不代替限位（仍 Opening）",
          g_lastState == XSolenoidValveState_Opening);
    mockLimitsSet(&fx, true, false);
    spinMs(20);
    CHECK("开到位输入推进 Open", g_lastState == XSolenoidValveState_Open && g_opened);

    CHECK("关阀受理进入 Closing", XSolenoidValve_close(valve) &&
          g_lastState == XSolenoidValveState_Closing);
    spinMs(20);
    mockLimitsSet(&fx, false, false);
    spinMs(20);
    CHECK("在途双无效保持 Closing", g_lastState == XSolenoidValveState_Closing);
    mockLimitsSet(&fx, false, true);
    spinMs(20);
    CHECK("关到位输入推进 Closed", g_lastState == XSolenoidValveState_Closed && g_closed);

    mockLimitsSet(&fx, false, false);
    spinMs(20);
    CHECK("稳态位置丢失转 Unknown", g_lastState == XSolenoidValveState_Unknown);
    mockLimitsSet(&fx, true, false);
    spinMs(20);
    CHECK("外部造成开位同样发布", g_lastState == XSolenoidValveState_Open && g_opened);
    mockLimitsSet(&fx, true, true);
    spinMs(20);
    CHECK("双限位矛盾上报错误", g_errorSeen &&
          g_lastError == XSolenoidValveError_LimitContradiction);
    CHECK("双限位矛盾转 Fault", g_lastState == XSolenoidValveState_Fault);
    XClassDelete(valve);
    fixtureDeinit(&fx);
}

/* 在途动作监督：限位一直不回来 ⇒ 超时守护转 Fault；Fault 可复位重试 */
static void test_commandTimeout(void)
{
    ValveFixture fx;
    XSolenoidValve* valve = XSolenoidValve_create();

    fixtureInit(&fx);
    resetFlags();
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_stateChanged_signal), onStateChanged2);
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_commandTimeout_signal), onTimeout2);
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_errorOccurred_signal), onError2);

    XSolenoidValve_attachFeedback_2(valve, fx.grp, fxPoint(&fx, 2), fxPoint(&fx, 3));
    XSolenoidValve_setFeedbackMode(valve, XSolenoidValveFeedbackMode_DualLimit);
    CHECK("设置监督超时", XSolenoidValve_setTimeoutMs(valve, 60));
    XSolenoidValve_attachOutput(valve, fx.grp, fxPoint(&fx, 1));

    CHECK("开阀受理", XSolenoidValve_open(valve));
    spinMs(300);
    CHECK("超时转 Fault", g_lastState == XSolenoidValveState_Fault);
    CHECK("commandTimeout 信号", g_timedOut);
    CHECK("Timeout 错误上报", g_errorSeen &&
          g_lastError == XSolenoidValveError_Timeout);
    CHECK("Fault 后可复位重试（关阀）", XSolenoidValve_close(valve));
    mockLimitsSet(&fx, false, true);
    spinMs(20);
    CHECK("重试后关到位", g_lastState == XSolenoidValveState_Closed);
    XClassDelete(valve);
    fixtureDeinit(&fx);
}

/* 写失败两路：当场拒绝（请求号 0）判 Fault；落定非 Ok 在途判 Fault */
static void test_writeFailures(void)
{
    ValveFixture fx;
    XSolenoidValve* valve = XSolenoidValve_create();

    fixtureInit(&fx);
    resetFlags();
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_stateChanged_signal), onStateChanged2);
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_errorOccurred_signal), onError2);
    XSolenoidValve_attachOutput(valve, fx.grp, fxPoint(&fx, 1));

    /* 当场拒绝注入：停组 ⇒ 链路停 ⇒ writeBool 返回 0（链路拒收路径）。 */
    XIoDataGroup_stop(fx.grp);
    CHECK("同步拒绝返回 false", !XSolenoidValve_open(valve));
    CHECK("同步拒绝转 Fault", g_lastState == XSolenoidValveState_Fault);
    CHECK("WriteRejected 上报", g_errorSeen &&
          g_lastError == XSolenoidValveError_WriteRejected);
    XIoDataGroup_start(fx.grp);

    XSolenoidValve_setFeedbackMode(valve, XSolenoidValveFeedbackMode_DualLimit);
    /* 落定失败注入：之后每次写以 Timeout 落定（受理 ≠ 成功）。 */
    XMemoryLink_setWriteResult(fx.link, (int)XIoStatus_Timeout, 0);
    CHECK("异步失败仍算受理", XSolenoidValve_open(valve));
    CHECK("受理时未判故障（完成晚于受理）",
          g_lastState == XSolenoidValveState_Opening);
    spinMs(20);
    CHECK("写落定失败在途判 Fault", g_lastState == XSolenoidValveState_Fault &&
          g_lastError == XSolenoidValveError_WriteFailed);
    XClassDelete(valve);
    fixtureDeinit(&fx);
}

/* 未挂接拒绝 + 解挂后组信号隔离（阀退订后落定/写不再影响状态机） */
static void test_notAttachedAndDetach(void)
{
    ValveFixture fx;
    XSolenoidValve* valve = XSolenoidValve_create();

    fixtureInit(&fx);
    resetFlags();
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_stateChanged_signal), onStateChanged2);
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_errorOccurred_signal), onError2);

    CHECK("未挂接开阀拒绝", !XSolenoidValve_open(valve));
    CHECK("NotAttached 上报", g_errorSeen &&
          g_lastError == XSolenoidValveError_NotAttached);

    CHECK("挂接出口", XSolenoidValve_attachOutput(valve, fx.grp, fxPoint(&fx, 1)));
    CHECK("开阀", XSolenoidValve_open(valve));
    spinMs(20);
    CHECK("开阀已到位", XSolenoidValve_state(valve) == XSolenoidValveState_Open);
    CHECK("解挂出口", XSolenoidValve_detachOutput(valve));
    {
        XSolenoidValveState before = XSolenoidValve_state(valve);
        /* 解挂后出口落定信号仍会经组发射（组内直接写一条），但阀已退订
         * ⇒ 状态机不受影响（隔离）。 */
        (void)XIoDataGroup_writeBool(fx.grp, 1u, false);
        spinMs(20);
        CHECK("解挂后出口信号被隔离",
              XSolenoidValve_state(valve) == before &&
              XSolenoidValve_state(valve) == XSolenoidValveState_Open);
    }
    CHECK("重复解挂返回 false", !XSolenoidValve_detachOutput(valve));
    XClassDelete(valve);
    fixtureDeinit(&fx);
}

/* 边界补充：单限位挂接、双空拒绝、模式切换推断、关位幂等 */
static void test_feedbackEdgeCases(void)
{
    ValveFixture fx;
    XSolenoidValve* valve = XSolenoidValve_create();

    fixtureInit(&fx);
    resetFlags();
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_stateChanged_signal), onStateChanged2);
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_opened_signal), onOpened2);
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_closed_signal), onClosed2);
    XObject_connect_2((XObject*)valve, XSignal(XSolenoidValve_errorOccurred_signal), onError2);

    CHECK("双空反馈挂接拒绝", !XSolenoidValve_attachFeedback_2(valve, fx.grp, NULL, NULL));
    CHECK("单限位挂接成功", XSolenoidValve_attachFeedback_2(valve, fx.grp,
          fxPoint(&fx, 2), NULL));
    CHECK("反馈口径切换", XSolenoidValve_setFeedbackMode(valve,
          XSolenoidValveFeedbackMode_DualLimit));
    XSolenoidValve_setTimeoutMs(valve, 0);
    CHECK("挂接出口", XSolenoidValve_attachOutput(valve, fx.grp, fxPoint(&fx, 1)));
    CHECK("播种：单限位无效为 Unknown", g_lastState == XSolenoidValveState_Unknown);

    /* DualLimit 下无限位推不开：写落定成功也不判到位 */
    CHECK("开阀受理", XSolenoidValve_open(valve));
    spinMs(20);
    CHECK("DualLimit 下无开限位仍 Opening", g_lastState == XSolenoidValveState_Opening);

    /* 切回 None：口径即时生效，下一条命令由出口落定推断到位 */
    CHECK("切回 None 口径", XSolenoidValve_setFeedbackMode(valve,
          XSolenoidValveFeedbackMode_None));
    CHECK("关阀受理", XSolenoidValve_close(valve));
    spinMs(20);
    CHECK("None 口径关到位", g_lastState == XSolenoidValveState_Closed && g_closed);
    CHECK("关位幂等", XSolenoidValve_close(valve) &&
          g_lastState == XSolenoidValveState_Closed);
    XClassDelete(valve);
    fixtureDeinit(&fx);
}

/* 参数校验与取值器：非法模式/超时往返/NULL 安全/状态谓词自洽 */
static void test_paramsAndGetters(void)
{
    ValveFixture fx;
    XSolenoidValve* valve = XSolenoidValve_create();

    fixtureInit(&fx);
    resetFlags();
    /* 观测 errorOccurred：本段要断言"未挂出口时必须报 NotAttached"，
     * 没有订阅就看不到错误沿（各用例的信号连接不跨作用域）。 */
    XObject_connect_2((XObject*)valve,
                      XSignal(XSolenoidValve_errorOccurred_signal), onError2);

    /* ---- 反馈模式：只接受 None/DualLimit，非法值必须**不改变**当前模式 ---- */
    CHECK("缺省模式 None",
          XSolenoidValve_feedbackMode(valve) == XSolenoidValveFeedbackMode_None);
    CHECK("切 DualLimit", XSolenoidValve_setFeedbackMode(
                              valve, XSolenoidValveFeedbackMode_DualLimit));
    CHECK("模式回读 DualLimit",
          XSolenoidValve_feedbackMode(valve) == XSolenoidValveFeedbackMode_DualLimit);
    {
        /* 非法枚举值（越界）必须被拒且不污染原模式——否则状态机会走进
         * 不存在的分支（既不等限位也不按出口推断 → 永远卡在 Moving）。 */
        const XSolenoidValveFeedbackMode cur = XSolenoidValve_feedbackMode(valve);
        CHECK("非法模式(99)被拒", !XSolenoidValve_setFeedbackMode(
                                      valve, (XSolenoidValveFeedbackMode)99));
        CHECK("非法模式不改变原值", XSolenoidValve_feedbackMode(valve) == cur);
    }
    CHECK("切回 None", XSolenoidValve_setFeedbackMode(
                           valve, XSolenoidValveFeedbackMode_None));

    /* ---- 超时：可设可读，0 = 不设超时 ---- */
    CHECK("超时缺省可读", XSolenoidValve_timeoutMs(valve) > 0u);
    CHECK("设超时 0", XSolenoidValve_setTimeoutMs(valve, 0));
    CHECK("超时回读 0", XSolenoidValve_timeoutMs(valve) == 0u);
    CHECK("设超时 2500", XSolenoidValve_setTimeoutMs(valve, 2500));
    CHECK("超时回读 2500", XSolenoidValve_timeoutMs(valve) == 2500u);

    /* ---- 状态谓词与状态值自洽（都从同一个 m_state 派生） ---- */
    CHECK("初始 Unknown 状态",
          XSolenoidValve_state(valve) == XSolenoidValveState_Unknown);
    CHECK("Unknown 不是全开", !XSolenoidValve_isFullyOpen(valve));
    CHECK("Unknown 不是全关", !XSolenoidValve_isFullyClosed(valve));

    /* ---- NULL 对象：全部安全且不回真 ---- */
    CHECK("NULL 状态为 Unknown", XSolenoidValve_state(NULL) == XSolenoidValveState_Unknown);
    CHECK("NULL 非全开", !XSolenoidValve_isFullyOpen(NULL));
    CHECK("NULL 非全关", !XSolenoidValve_isFullyClosed(NULL));
    CHECK("NULL 模式为 None",
          XSolenoidValve_feedbackMode(NULL) == XSolenoidValveFeedbackMode_None);
    CHECK("NULL 超时为 0", XSolenoidValve_timeoutMs(NULL) == 0u);
    CHECK("NULL 设模式失败", !XSolenoidValve_setFeedbackMode(
                                 NULL, XSolenoidValveFeedbackMode_DualLimit));
    CHECK("NULL 设超时失败", !XSolenoidValve_setTimeoutMs(NULL, 100));
    CHECK("NULL open 失败", !XSolenoidValve_open(NULL));
    CHECK("NULL close 失败", !XSolenoidValve_close(NULL));
    CHECK("NULL 挂出口失败", !XSolenoidValve_attachOutput(NULL, fx.grp,
                                                           fxPoint(&fx, 1)));
    CHECK("NULL 挂反馈失败", !XSolenoidValve_attachFeedback_2(NULL, fx.grp,
                                                              fxPoint(&fx, 2),
                                                              NULL));
    CHECK("NULL 解挂出口失败", !XSolenoidValve_detachOutput(NULL));
    CHECK("NULL 解挂反馈失败", !XSolenoidValve_detachFeedback(NULL));

    /* ---- 未挂出口时 open/close 必须拒绝并报 NotAttached（不得静默受理） ---- */
    resetFlags();
    CHECK("未挂出口 open 拒绝", !XSolenoidValve_open(valve));
    CHECK("未挂出口 open 报 NotAttached",
          g_errorSeen && g_lastError == XSolenoidValveError_NotAttached);
    resetFlags();
    CHECK("未挂出口 close 拒绝", !XSolenoidValve_close(valve));

    XClassDelete(valve);
    fixtureDeinit(&fx);
}

/* ==================== 收编入口（_run 供 --test/Test 命令分派并回失败数。
 * 进程内自跑，无硬件依赖） ==================== */

int XIndustryValveTest_run(void)
{
    XCoreApplication* app;
    bool owned;

    /* [单例所有权] XCoreApplication 是进程单例：create 在已有实例时**原样
     * 返回 g_app**。--test 路径下 main 已在入口建好实例并对它负责，本函数
     * 若无条件 XClassDelete 会把同一个对象删两次——实测退出时段错误。故只
     * 删除自己创建的实例（创建前 instance() 为空），借用的实例留给 main 收。 */
    owned = (XCoreApplication_instance() == NULL);
    app = XCoreApplication_create(0, NULL);
    if (!app) {
        XPrintf("[FAIL] 事件循环创建失败\n");
        return 1;
    }

    test_ioPointBasics();
    test_noneModeSync();
    test_dualLimitProgress();
    test_commandTimeout();
    test_writeFailures();
    test_notAttachedAndDetach();
    test_feedbackEdgeCases();
    test_paramsAndGetters();

    XPrintf("\n===== XIndustryValveTest: %d passed, %d failed =====\n",
            g_pass, g_fail);
    if (owned) XClassDelete(app);
    return g_fail == 0 ? 0 : 1;
}

void XIndustryValveTest(XVariant* data)
{
    const int fails = XIndustryValveTest_run();
    (void)data;
    XPrintf("=== XIndustryValveTest: %s（失败 %d 项）===\n",
            fails == 0 ? "PASS" : "FAIL", fails);
    fflush(stdout);
}

#else /* !XINDUSTRY_ON || !XSOLENOID_VALVE_ON */

#include "XPrintf.h"
int XIndustryValveTest_run(void)
{
    XPrintf("XIndustryValveTest: XINDUSTRY/XSOLENOID_VALVE 未启用，跳过\n");
    return 0;
}

#endif /* XINDUSTRY_ON && XSOLENOID_VALVE_ON */
