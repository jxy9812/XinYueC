/**
 * @file       valve_modulate_probe.c
 * @brief      两路输出电动球阀「模拟调节阀」开度定位探针（独立可执行
 *             ValveModulateProbe）。
 *
 * 现场口径（2026-12-02）：
 *   - 2 路输出：1/1 = 开阀驱动，0/0 = 关阀驱动，0/1（一个 0 一个 1）
 *     = 切断电机电源，电机停转且阀位保持（现场实测）；
 *   - 2 路输入：DI0 = 开到位，DI1 = 关到位；中间位置两个限位都不吸。
 *
 * 原理（开环定位）：
 *   - 阀没有绝对位置传感器，中间开度靠“驱动时间”估算：
 *       duration = startDeadMs + delta% * (fullStrokeMs - startDeadMs) / 100
 *     其中 fullStrokeMs 是 0→100%（含启动死区）的实测总时间，
 *     startDeadMs 是电机启动死区（命令发出到阀真正开始动的延时）。
 *   - 到达目标时间后写 0/1 切断电源，阀停在中间位；下一次动作再按
 *     当前估算位置计算方向/时长。0% / 100% 用限位开关校准。
 *   - 没有位置反馈 ⇒ 中间位是“估算调节”，重复精度取决于行程时间
 *     稳定性/负载；限位点每次都会重新校准。
 *
 * 安全：
 *   - 任何驱动超时 / 通信失败 / 切电源失败 ⇒ 立即尝试 0/1 切电源，
 *     失败重试 3 次并明确提示人工断电。
 *   - 定位前必须回零（关到 DI1）或全开（DI0）建立位置基准。
 *
 * 用法：
 *   # 本机模拟（无硬件）：0→25→50→75→100→0
 *   ValveModulateProbe --sim --full-ms 2000 --start-ms 150 ^
 *       --seq 0,25,50,75,100,0 --hold-ms 200
 *
 *   # 模拟启动死区与控制器不一致（看开度误差）
 *   ValveModulateProbe --sim --full-ms 2000 --start-ms 0 --sim-start-ms 300
 *
 *   # 模拟卡阀：目标 100 时到不了开限位 ⇒ 超时切电源
 *   ValveModulateProbe --sim --full-ms 2000 --sim-stuck 40 --seq 50,100 --expect-timeout
 *
 *   # 真机（明天通电后）：先校时（全开/全关各一次，打印 full-ms）
 *   ValveModulateProbe --port COM17 --unit 10 --calibrate
 *
 *   # 再用校时值依次定位（启动会先写 0/1 安全输出）
 *   ValveModulateProbe --port COM17 --unit 10 --full-ms 9000 --start-ms 150 ^
 *       --seq 0,25,50,75,100,0 --hold-ms 2000
 *
 *   # 真机交互：输入目标开度，h=回零 o=全开 c=关 q=退出
 *   ValveModulateProbe --port COM17 --unit 10 --interactive
 *
 * 退出码：0=全部到位且无故障；2=故障/精度超限。
 */
#include <stdio.h>
#include "XMemory.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <signal.h>

#include "XCoreApplication.h"
#include "XEventLoop.h"
#include "XDateTime.h"
#include "XModbusClient.h"
#include "XModbusDevice.h"
#include "XModbusReply.h"
#include "XModbusDataUnit.h"
#include "XModbusRtuSerialClient.h"
#include "XSerialPort.h"
#include "XByteArray.h"
#include "XVariant.h"

#if defined(_WIN32)
#include <windows.h>
#define MOD_SLEEP_1MS() Sleep(1)
#else
#include <unistd.h>
#define MOD_SLEEP_1MS() usleep(1000)
#endif

#define POS_MAX        100000   /* 0.001% 单位 */
#define MOD_DEADBAND   500      /* 0.5% 内不动作 */
#define DI_COUNT       8
#define REQ_WAIT_MS    4000
#define CUT_RETRIES    3
#define DI_POLL_MS     50      /* 驱动中限位轮询间隔（校时精度 vs 总线占用） */

typedef struct ModValve {
    /* 控制器参数 */
    int unit;
    int fullStrokeMs;   /* 0->100% 总时间（含启动死区） */
    int startDeadMs;    /* 启动死区补偿 */
    int curMilli;       /* 估算位置（0..POS_MAX） */
    int known;          /* 位置基准已知 */
    int fault;
    int timeoutFault;   /* 本次 fault 是「驱动超时未到限位」 */
    int do0, do1;       /* 最近一次命令输出 */
    int di0, di1;       /* 最近一次 DI 反馈 */
    /* 模拟模型 */
    int sim;
    int simPosMilli;    /* 真实/模拟位置 */
    int simFullMs;
    int simStartMs;
    int simStartPos;
    int simMoving;      /* +1/-1/0 */
    int simStuckMilli;  /* >=0: 卡在此位置 */
    int64_t simMoveStartMs;
    /* 真机 */
    XModbusRtuSerialClient* rtu;
} ModValve;

static ModValve g_mv;
static volatile sig_atomic_t g_abortFlag = 0;
static int g_lastDriveMs = 0;

#if defined(_WIN32)
static BOOL WINAPI modCtrlHandler(DWORD type)
{
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT ||
        type == CTRL_CLOSE_EVENT) {
        g_abortFlag = 1;
        return TRUE;   /* 自己收尾：驱动循环看到标志后切 0/1 再退出 */
    }
    return FALSE;
}
#else
static void modSigHandler(int sig)
{
    (void)sig;
    g_abortFlag = 1;
}
#endif

static int64_t nowMs(void) { return XDateTime_currentMSecsSinceEpoch(); }

static void pump(int ms)
{
    int64_t deadline = nowMs() + ms;
    while (nowMs() < deadline) {
        XCoreApplication_processEvents(XEventLoop_AllEvents);
        MOD_SLEEP_1MS();
    }
}

/** @brief 模拟模型推进：按驱动时长/死区积分位置。 */
static void simTick(int64_t now)
{
    ModValve* m = &g_mv;
    int64_t elapsed;
    int64_t moveMs;
    int64_t total;
    int pos;
    if (!m->sim || m->simMoving == 0) return;
    elapsed = now - m->simMoveStartMs;
    if (elapsed <= m->simStartMs) {
        m->simPosMilli = m->simStartPos;
        return;
    }
    moveMs = elapsed - m->simStartMs;
    if (moveMs > 1000000) moveMs = 1000000;
    if (m->simFullMs <= m->simStartMs) m->simFullMs = m->simStartMs + 1;
    total = (int64_t)POS_MAX * moveMs / (m->simFullMs - m->simStartMs);
    pos = m->simStartPos + m->simMoving * (int)total;
    if (pos < 0) pos = 0;
    if (pos > POS_MAX) pos = POS_MAX;
    if (m->simStuckMilli >= 0) {
        if (m->simMoving > 0 && pos >= m->simStuckMilli) {
            pos = m->simStuckMilli;
            m->simMoving = 0;
        } else if (m->simMoving < 0 && pos <= m->simStuckMilli) {
            pos = m->simStuckMilli;
            m->simMoving = 0;
        }
    }
    if (pos <= 0 || pos >= POS_MAX) pos = (pos <= 0) ? 0 : POS_MAX;
    m->simPosMilli = pos;
    m->di0 = (pos >= POS_MAX - 100) ? 1 : 0;
    m->di1 = (pos <= 100) ? 1 : 0;
}

static void simStartDrive(int dir, int64_t now)
{
    ModValve* m = &g_mv;
    m->simMoving = dir;
    m->simMoveStartMs = now;
    m->simStartPos = m->simPosMilli;
}

static void simCut(void)
{
    ModValve* m = &g_mv;
    m->simMoving = 0;
}

/** @brief 发一条请求并等待收口（真机）。 */
static XModbusReply* reqWait(const XModbusDataUnit* unit, int isWrite)
{
    ModValve* m = &g_mv;
    XModbusReply* r;
    int64_t deadline;
    if (!m->rtu) return NULL;
    r = isWrite
        ? XModbusClient_sendWriteRequest((XModbusClient*)m->rtu, unit,
                                         m->unit, XModbusRequestPriority_Normal)
        : XModbusClient_sendReadRequest((XModbusClient*)m->rtu, unit,
                                        m->unit, XModbusRequestPriority_Normal);
    if (!r) return NULL;
    deadline = nowMs() + REQ_WAIT_MS;
    while (!XModbusReply_isFinished(r) && nowMs() < deadline) {
        pump(2);
    }
    if (!XModbusReply_isFinished(r)) {
        printf("  [ERR] 请求 %dms 内未收口（站 %d）\n", REQ_WAIT_MS, m->unit);
        return r; /* 不删：客户端仍可能持有；进程退出 */
    }
    return r;
}

static int realWritePair(int v0, int v1)
{
    ModValve* m = &g_mv;
    XModbusDataUnit u;
    XModbusReply* r;
    int ok = 0;
    XModbusDataUnit_init_ex(&u, XModbusCoils, 0, 2);
    XModbusDataUnit_setValue(&u, 0, v0 ? 1u : 0u);
    XModbusDataUnit_setValue(&u, 1, v1 ? 1u : 0u);
    r = reqWait(&u, 1);
    if (r) {
        ok = XModbusReply_isFinished(r) &&
             XModbusReply_error(r) == XModbusDevice_NoError;
        if (XModbusReply_isFinished(r)) XObject_deleteLater((XObject*)r);
    }
    XClassDeinit((XClass*)&u);
    if (ok) {
        m->do0 = v0 ? 1 : 0;
        m->do1 = v1 ? 1 : 0;
    }
    return ok;
}

static int realReadDI(void)
{
    ModValve* m = &g_mv;
    XModbusDataUnit u;
    XModbusReply* r;
    int ok = 0;
    XModbusDataUnit_init_ex(&u, XModbusDiscreteInputs, 0, DI_COUNT);
    r = reqWait(&u, 0);
    if (r) {
        if (XModbusReply_isFinished(r) &&
            XModbusReply_error(r) == XModbusDevice_NoError) {
            const XModbusDataUnit* res = XModbusReply_result_const(r);
            if (res && XModbusDataUnit_valueCount(res) >= 2) {
                m->di0 = XModbusDataUnit_value(res, 0) ? 1 : 0;
                m->di1 = XModbusDataUnit_value(res, 1) ? 1 : 0;
                ok = 1;
            }
        }
        if (XModbusReply_isFinished(r)) XObject_deleteLater((XObject*)r);
    }
    XClassDeinit((XClass*)&u);
    return ok;
}

static int diRead(void)
{
    if (g_mv.sim) {
        simTick(nowMs());
        return 1;
    }
    return realReadDI();
}

/** @brief 0/1 切电源（一个 0 一个 1），失败重试。 */
static int cutPower(void)
{
    ModValve* m = &g_mv;
    int i;
    if (m->sim) {
        simCut();
        m->do0 = 0;
        m->do1 = 1;
        return 1;
    }
    for (i = 0; i < CUT_RETRIES; ++i) {
        m->do0 = 0;
        m->do1 = 1;
        if (realWritePair(0, 1)) return 1;
        printf("  [WARN] 切电源写失败（第 %d/%d 次）\n", i + 1, CUT_RETRIES);
        pump(200);
    }
    m->fault = 1;
    printf("  [FAIL] 切电源失败，请人工断电！\n");
    return 0;
}

/** @brief 驱动输出（1/1 开 / 0/0 关）。 */
static int driveOutput(int dir)
{
    ModValve* m = &g_mv;
    if (m->sim) {
        simStartDrive(dir, nowMs());
        m->do0 = dir > 0 ? 1 : 0;
        m->do1 = dir > 0 ? 1 : 0;
        return 1;
    }
    m->do0 = dir > 0 ? 1 : 0;
    m->do1 = dir > 0 ? 1 : 0;
    if (!realWritePair(dir > 0 ? 1 : 0, dir > 0 ? 1 : 0)) {
        printf("  [FAIL] 站 %d %s驱动写失败\n", m->unit, dir > 0 ? "开" : "关");
        m->fault = 1;
        return 0;
    }
    return 1;
}

/** @brief 报告一次定位结果（elapsedMs=本段驱动实际用时，0=未驱动）。 */
static void reportMove(const char* what, int targetMilli, int elapsedMs)
{
    ModValve* m = &g_mv;
    int err = 0;
    if (m->sim) {
        err = m->simPosMilli - m->curMilli;
        printf("  [%s] target=%.1f%% est=%.1f%% actual=%.1f%% err=%+.1f%% "
               "elapsed=%dms DI=%d/%d cmdDO=%d/%d\n",
               what, targetMilli / 1000.0, m->curMilli / 1000.0,
               m->simPosMilli / 1000.0, err / 1000.0, elapsedMs,
               m->di0, m->di1, m->do0, m->do1);
    } else {
        printf("  [%s] target=%.1f%% est=%.1f%% actual=-- elapsed=%dms "
               "DI=%d/%d cmdDO=%d/%d\n",
               what, targetMilli / 1000.0, m->curMilli / 1000.0,
               elapsedMs, m->di0, m->di1, m->do0, m->do1);
    }
}

/**
 * @brief 驱动 dir 方向 durationMs，限位/超时收口，最后切 0/1。
 * @param expectLimit 1=目标 0/100，用限位提前停；0=中间位，纯时间。
 */
static int driveFor(int dir, int durationMs, int expectLimit, int targetMilli)
{
    ModValve* m = &g_mv;
    int64_t start;
    int64_t lastPoll = 0;
    int reachedLimit = 0;
    int timeoutMs = durationMs;

    m->timeoutFault = 0;

    /* 已经在该方向限位上：不再驱动，直接切电源（避免电机顶着限位通电） */
    if (expectLimit) {
        if (diRead()) {
            if (dir > 0 && m->di0) {
                m->curMilli = POS_MAX;
                cutPower();
                reportMove("LIMIT", targetMilli, 0);
                return !m->fault;
            }
            if (dir < 0 && m->di1) {
                m->curMilli = 0;
                cutPower();
                reportMove("LIMIT", targetMilli, 0);
                return !m->fault;
            }
        }
    }

    if (!driveOutput(dir)) {
        cutPower();
        return 0;
    }
    start = nowMs();
    while (nowMs() - start < timeoutMs) {
        int64_t elapsed = nowMs() - start;
        if (g_abortFlag) {
            printf("  [ABORT] 收到中断，停止驱动并切电源\n");
            m->fault = 1;
            break;
        }
        if (m->sim) {
            simTick(nowMs());
        } else {
            /* 驱动期间没有在途请求；只泵事件，最后 20ms 忙等保证时长精度 */
            XCoreApplication_processEvents(XEventLoop_AllEvents);
        }
        if (expectLimit && nowMs() - lastPoll >= DI_POLL_MS) {
            lastPoll = nowMs();
            if (!diRead()) {
                printf("  [ERR] 站 %d 读 DI 失败，切电源\n", m->unit);
                m->fault = 1;
                break;
            }
            if (dir > 0 && m->di0) { reachedLimit = 1; break; }
            if (dir < 0 && m->di1) { reachedLimit = 1; break; }
        }
        /* Windows Sleep(1) 实际可能 15.6ms；最后 20ms 忙等，否则模拟开度
         * 会系统性多走 1~2%。真机 9s 行程下这点误差可忽略，但模拟要准。 */
        if (timeoutMs - elapsed > 20) MOD_SLEEP_1MS();
    }
    if (expectLimit && !reachedLimit && !m->fault) {
        printf("  [FAIL] 站 %d 动作超时（%dms 未到位），切电源\n",
               m->unit, timeoutMs);
        m->fault = 1;
        m->timeoutFault = 1;
    }
    if (m->sim) simTick(nowMs());
    g_lastDriveMs = (int)(nowMs() - start);
    if (reachedLimit) {
        m->curMilli = dir > 0 ? POS_MAX : 0;
    } else if (!m->fault) {
        m->curMilli = targetMilli;
    }
    if (!cutPower()) return 0;
    /* 切电源后再读一次 DI/实际位置（模拟） */
    if (m->sim) simTick(nowMs()); else (void)diRead();
    reportMove(expectLimit ? "LIMIT" : "MOVE", targetMilli, g_lastDriveMs);
    return !m->fault;
}

/** @brief 回零：关到 DI1，建立 0% 基准。 */
static int homeValve(void)
{
    ModValve* m = &g_mv;
    printf("[HOME] 站 %d 回零（关到 DI1）...\n", m->unit);
    m->known = 0;
    m->curMilli = 0;
    if (!driveFor(-1, m->fullStrokeMs * 3 / 2, 1, 0)) return 0;
    if (m->di1) {
        m->curMilli = 0;
        m->known = 1;
        printf("[HOME] 回零完成（DI1=1）\n");
        return 1;
    }
    printf("[HOME] 未见到 DI1，位置基准未建立\n");
    return 0;
}

/** @brief 全开：开到 DI0，建立 100% 基准。 */
static int openFull(void)
{
    ModValve* m = &g_mv;
    printf("[OPEN] 站 %d 全开（到 DI0）...\n", m->unit);
    m->known = 0;
    if (!driveFor(1, m->fullStrokeMs * 3 / 2, 1, POS_MAX)) return 0;
    if (m->di0) {
        m->curMilli = POS_MAX;
        m->known = 1;
        printf("[OPEN] 全开完成（DI0=1）\n");
        return 1;
    }
    printf("[OPEN] 未见到 DI0，位置基准未建立\n");
    return 0;
}

/** @brief 定位到 targetMilli（0..POS_MAX）。 */
static int moveTo(int targetMilli)
{
    ModValve* m = &g_mv;
    int delta;
    int dir;
    int duration;
    int moveMs;
    if (targetMilli < 0) targetMilli = 0;
    if (targetMilli > POS_MAX) targetMilli = POS_MAX;
    if (!m->known) {
        printf("[MOVE] 位置基准未知，请先回零/全开\n");
        return 0;
    }
    if (targetMilli == 0) {
        return driveFor(-1, m->fullStrokeMs * 3 / 2, 1, 0);
    }
    if (targetMilli == POS_MAX) {
        return driveFor(1, m->fullStrokeMs * 3 / 2, 1, POS_MAX);
    }
    delta = targetMilli - m->curMilli;
    if (delta > -MOD_DEADBAND && delta < MOD_DEADBAND) {
        printf("[MOVE] 已在目标附近（%.1f%% vs %.1f%%），不动作\n",
               m->curMilli / 1000.0, targetMilli / 1000.0);
        return 1;
    }
    dir = delta > 0 ? 1 : -1;
    moveMs = (m->fullStrokeMs > m->startDeadMs)
                 ? (m->fullStrokeMs - m->startDeadMs) : 1;
    duration = m->startDeadMs +
               (int)((int64_t)(delta > 0 ? delta : -delta) * moveMs / POS_MAX);
    if (duration < 50) duration = 50;
    printf("[MOVE] target=%.1f%% dir=%s duration=%dms (dead=%dms full=%dms)\n",
           targetMilli / 1000.0, dir > 0 ? "open" : "close", duration,
           m->startDeadMs, m->fullStrokeMs);
    return driveFor(dir, duration, 0, targetMilli);
}

static int parsePercentMilli(const char* s)
{
    double p = atof(s);
    if (p < 0) p = 0;
    if (p > 100) p = 100;
    return (int)(p * 1000.0 + 0.5);
}

static void printHelp(void)
{
    printf("用法: ValveModulateProbe [选项]\n"
           "  --sim                 本机模拟（无串口）\n"
           "  --port COM17          真机串口（缺省 COM17）\n"
           "  --baud 115200         波特率\n"
           "  --unit 10             从站地址\n"
           "  --full-ms 9000        0-100%% 总行程时间（含启动死区）\n"
           "  --start-ms 150        启动死区补偿\n"
           "  --sim-full-ms N       模拟阀总行程（缺省同 --full-ms）\n"
           "  --sim-start-ms N      模拟阀启动死区（缺省同 --start-ms）\n"
           "  --sim-start 0         模拟阀初始开度%%\n"
           "  --sim-stuck 40        模拟卡在 40%%（配合 --seq 100 测超时）\n"
           "  --seq 0,25,50,75,100,0  自动目标序列\n"
           "  --target 50           单目标\n"
           "  --hold-ms 1000        每个目标后停留\n"
           "  --interactive         交互输入目标（h/o/c/q）\n"
           "  --calibrate           全开/全关校时后退出（测 full-ms）\n"
           "  --no-home             不自动回零\n"
           "  --expect-timeout      预期卡阀超时（用于模拟卡阀用例）\n"
           "  --max-err 5           模拟实际/估算误差上限%%（默认 5）\n"
           "说明：cmdDO 是最后下发的命令值，不代表回读；切电源失败会显式报错。\n");
}

int main(int argc, char** argv)
{
    int i;
    int sim = 0;
    int noHome = 0;
    int expectTimeout = 0;
    int interactive = 0;
    int calibrate = 0;
    int holdMs = 1000;
    int maxErrMilli = 5000;
    char port[64] = "COM17";
    int baud = 115200;
    const char* seqText = NULL;
    int singleTarget = -1;
    int simStartPct = 0;
    int simStuckPct = -1;
    int simFullMs = 0;
    int simStartMs = -1;
    int fail = 0;

    XMemset(&g_mv, 0, sizeof(g_mv));
    g_mv.unit = 10;
    g_mv.fullStrokeMs = 9000;
    g_mv.startDeadMs = 150;
    g_mv.simStuckMilli = -1;
    g_mv.known = 0;
    g_mv.do0 = 0;
    g_mv.do1 = 1;   /* 安全态：启动即按 0/1 显示 */
#if defined(_WIN32)
    SetConsoleCtrlHandler(modCtrlHandler, TRUE);
#else
    signal(SIGINT, modSigHandler);
    signal(SIGTERM, modSigHandler);
#endif

    for (i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--sim") == 0) sim = 1;
        else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc)
            snprintf(port, sizeof(port), "%s", argv[++i]);
        else if (strcmp(argv[i], "--baud") == 0 && i + 1 < argc)
            baud = atoi(argv[++i]);
        else if (strcmp(argv[i], "--unit") == 0 && i + 1 < argc)
            g_mv.unit = atoi(argv[++i]);
        else if (strcmp(argv[i], "--full-ms") == 0 && i + 1 < argc)
            g_mv.fullStrokeMs = atoi(argv[++i]);
        else if (strcmp(argv[i], "--start-ms") == 0 && i + 1 < argc)
            g_mv.startDeadMs = atoi(argv[++i]);
        else if (strcmp(argv[i], "--sim-full-ms") == 0 && i + 1 < argc)
            simFullMs = atoi(argv[++i]);
        else if (strcmp(argv[i], "--sim-start-ms") == 0 && i + 1 < argc)
            simStartMs = atoi(argv[++i]);
        else if (strcmp(argv[i], "--sim-start") == 0 && i + 1 < argc)
            simStartPct = atoi(argv[++i]);
        else if (strcmp(argv[i], "--sim-stuck") == 0 && i + 1 < argc)
            simStuckPct = atoi(argv[++i]);
        else if (strcmp(argv[i], "--seq") == 0 && i + 1 < argc)
            seqText = argv[++i];
        else if (strcmp(argv[i], "--target") == 0 && i + 1 < argc)
            singleTarget = parsePercentMilli(argv[++i]);
        else if (strcmp(argv[i], "--hold-ms") == 0 && i + 1 < argc)
            holdMs = atoi(argv[++i]);
        else if (strcmp(argv[i], "--max-err") == 0 && i + 1 < argc)
            maxErrMilli = (int)(atof(argv[++i]) * 1000.0);
        else if (strcmp(argv[i], "--interactive") == 0) interactive = 1;
        else if (strcmp(argv[i], "--calibrate") == 0) calibrate = 1;
        else if (strcmp(argv[i], "--no-home") == 0) noHome = 1;
        else if (strcmp(argv[i], "--expect-timeout") == 0) expectTimeout = 1;
        else if (strcmp(argv[i], "--help") == 0) { printHelp(); return 0; }
        else { printf("未知参数: %s\n", argv[i]); printHelp(); return 64; }
    }

    if (g_mv.fullStrokeMs < 200) g_mv.fullStrokeMs = 200;
    if (g_mv.startDeadMs < 0) g_mv.startDeadMs = 0;
    if (g_mv.startDeadMs >= g_mv.fullStrokeMs) g_mv.startDeadMs = g_mv.fullStrokeMs / 4;
    if (simFullMs <= 0) simFullMs = g_mv.fullStrokeMs;
    if (simStartMs < 0) simStartMs = g_mv.startDeadMs;
    if (simStartMs >= simFullMs) simStartMs = simFullMs / 4;

    g_mv.sim = sim;
    g_mv.simFullMs = simFullMs;
    g_mv.simStartMs = simStartMs;
    g_mv.simPosMilli = simStartPct * 1000;
    if (simStuckPct >= 0) g_mv.simStuckMilli = simStuckPct * 1000;
    g_mv.di0 = g_mv.simPosMilli >= POS_MAX - 100;
    g_mv.di1 = g_mv.simPosMilli <= 100;

    printf("=== 模拟调节阀开度定位探针 ===\n");
    printf("模式=%s 站号=%d full=%dms dead=%dms",
           sim ? "SIM" : port, g_mv.unit, g_mv.fullStrokeMs, g_mv.startDeadMs);
    if (sim) printf(" sim_full=%dms sim_dead=%dms sim_start=%.1f%%",
                    g_mv.simFullMs, g_mv.simStartMs,
                    g_mv.simPosMilli / 1000.0);
    printf("\n");
    fflush(stdout);

    XCoreApplication_create(0, NULL);

    if (!sim) {
        XVariant* v;
        g_mv.rtu = XModbusRtuSerialClient_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        if (!g_mv.rtu) { printf("[FAIL] RTU 客户端创建失败\n"); return 2; }
        v = XVariant_create_utf8_str(port);
        XModbusDevice_setConnectionParameter((XModbusDevice*)g_mv.rtu,
            XModbusDevice_SerialPortNameParameter, v);
        XClassDelete((XClass*)v);
        v = XVariant_create_int(baud);
        XModbusDevice_setConnectionParameter((XModbusDevice*)g_mv.rtu,
            XModbusDevice_SerialBaudRateParameter, v);
        XClassDelete((XClass*)v);
        v = XVariant_create_int((int)XSerialPort_Data8);
        XModbusDevice_setConnectionParameter((XModbusDevice*)g_mv.rtu,
            XModbusDevice_SerialDataBitsParameter, v);
        XClassDelete((XClass*)v);
        v = XVariant_create_int((int)XSerialPort_NoParity);
        XModbusDevice_setConnectionParameter((XModbusDevice*)g_mv.rtu,
            XModbusDevice_SerialParityParameter, v);
        XClassDelete((XClass*)v);
        v = XVariant_create_int((int)XSerialPort_OneStop);
        XModbusDevice_setConnectionParameter((XModbusDevice*)g_mv.rtu,
            XModbusDevice_SerialStopBitsParameter, v);
        XClassDelete((XClass*)v);
        XModbusClient_setTimeout((XModbusClient*)g_mv.rtu, 500);
        XModbusClient_setNumberOfRetries((XModbusClient*)g_mv.rtu, 1);
        XModbusClient_setAutoReconnect((XModbusClient*)g_mv.rtu, false);
        if (!XModbusDevice_connectDevice((XModbusDevice*)g_mv.rtu)) {
            printf("[FAIL] 串口 %s 打开失败，错误=%d\n", port,
                   (int)XModbusDevice_error((XModbusDevice*)g_mv.rtu));
            XObject_deleteLater((XObject*)g_mv.rtu);
            pump(50);
            return 2;
        }
        printf("[OK] %s 已打开\n", port);
        fflush(stdout);
        pump(50);
    }

    /* 启动先落到安全态 0/1：防止上一次运行/异常退出把输出留在 1/1 或 0/0 */
    printf("[SAFE] 初始输出 0/1 切电源...\n");
    fflush(stdout);
    if (!cutPower()) {
        printf("[FAIL] 初始切电源失败\n");
        fail = 1;
        goto done;
    }

    if (!noHome) {
        if (!homeValve()) {
            printf("[FAIL] 回零失败\n");
            fail = 1;
            goto done;
        }
    }

    if (calibrate) {
        int openMs;
        int closeMs;
        printf("[CAL] 全行程校时（先回零，再全开/全关各一次）...\n");
        if (!homeValve()) { fail = 1; goto done; }
        if (!openFull()) { fail = 1; goto done; }
        openMs = g_lastDriveMs;
        if (!homeValve()) { fail = 1; goto done; }
        closeMs = g_lastDriveMs;
        printf("[CAL] 全开=%dms 全关=%dms 平均=%dms（含启动死区；"
               "用 --full-ms 平均 重跑）\n",
               openMs, closeMs, (openMs + closeMs) / 2);
        fail = 0;
        goto done;
    }

    if (interactive) {
        char line[128];
        for (;;) {
            printf("\n目标开度%% (0-100，h=回零 o=全开 c=关 q=退出): ");
            fflush(stdout);
            if (!fgets(line, sizeof(line), stdin)) break;
            if (strcmp(line, "\n") == 0) continue;
            if (line[0] == 'q') break;
            if (line[0] == 'h') { if (!homeValve()) fail = 1; continue; }
            if (line[0] == 'o') { if (!openFull()) fail = 1; continue; }
            if (line[0] == 'c') { if (!moveTo(0)) fail = 1; continue; }
            {
                int t = parsePercentMilli(line);
                if (!moveTo(t)) fail = 1;
            }
            if (g_mv.fault) break;
        }
        goto done;
    }

    {
        int targets[32];
        int count = 0;
        char buf[256];
        if (singleTarget >= 0) {
            targets[count++] = singleTarget;
        } else if (seqText) {
            char* p;
            snprintf(buf, sizeof(buf), "%s", seqText);
            p = buf;
            while (p && *p && count < 32) {
                char* comma = strchr(p, ',');
                if (comma) *comma = '\0';
                targets[count++] = parsePercentMilli(p);
                if (!comma) break;
                p = comma + 1;
            }
        }
        if (count == 0) {
            int defs[] = {0, 25, 50, 75, 100, 0};
            int k;
            for (k = 0; k < 6; ++k) targets[count++] = defs[k];
        }
        for (i = 0; i < count; ++i) {
            int t = targets[i];
            if (g_abortFlag) {
                printf("[ABORT] 收到中断，停止序列\n");
                fail = 1;
                break;
            }
            printf("\n[SEQ %d/%d] 目标 %.1f%%\n", i + 1, count, t / 1000.0);
            fflush(stdout);
            if (!moveTo(t)) {
                if (g_mv.fault) {
                    if (expectTimeout && g_mv.timeoutFault) {
                        printf("[EXPECT] 已按预期触发超时并切电源\n");
                        fail = 0;
                    } else {
                        fail = 1;
                    }
                    break;
                }
                fail = 1;
            }
            if (g_mv.sim && !expectTimeout) {
                int err = g_mv.simPosMilli - g_mv.curMilli;
                if (err < 0) err = -err;
                if (err > maxErrMilli) {
                    printf("[FAIL] 模拟误差 %.1f%% 超过上限 %.1f%%\n",
                           err / 1000.0, maxErrMilli / 1000.0);
                    fail = 1;
                }
            }
            if (holdMs > 0) {
                int64_t end = nowMs() + holdMs;
                while (nowMs() < end && !g_abortFlag) {
                    if (g_mv.sim) simTick(nowMs()); else pump(20);
                    MOD_SLEEP_1MS();
                }
            }
            if (g_abortFlag) {
                printf("[ABORT] 收到中断，停止序列\n");
                fail = 1;
                break;
            }
        }
    }

done:
    printf("\n=== 结束：%s ===\n", fail ? "FAIL" : "PASS");
    if (g_mv.sim) {
        printf("最终模拟位置=%.1f%% 估算=%.1f%% DI=%d/%d cmdDO=%d/%d\n",
               g_mv.simPosMilli / 1000.0, g_mv.curMilli / 1000.0,
               g_mv.di0, g_mv.di1, g_mv.do0, g_mv.do1);
    } else {
        printf("最终估算=%.1f%% DI=%d/%d cmdDO=%d/%d（命令值，不代表回读）\n",
               g_mv.curMilli / 1000.0, g_mv.di0, g_mv.di1,
               g_mv.do0, g_mv.do1);
    }
    if (g_mv.rtu) {
        XModbusDevice_disconnectDevice((XModbusDevice*)g_mv.rtu);
        XObject_deleteLater((XObject*)g_mv.rtu);
        pump(50);
    }
    return fail ? 2 : 0;
}
