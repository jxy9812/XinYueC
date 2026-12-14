/**
 * @file       valve_rtu_stress.c
 * @brief      两路 2DI+2DO 电动球阀 Modbus-RTU 长稳压测探针（独立可执行 ValveRtuStress）。
 * @details    现场口径（2026-12-01）：
 *              - CH343 USB-485，COM17 @115200 8N1；
 *              - 两个继电器/阀控模块，站号 10、11；
 *              - 每站 2 路输出：两路同时置 1 = 开，同时置 0 = 关；
 *              - 每站 2 路输入：DI0 = 开到位，DI1 = 关到位。
 *
 *             本探针只做一件事：**尽可能长时间地反复开关两个站，同时把
 *             RTU 客户端的健康画像打出来**，用来复现「跑一段时间后 485 不动」
 *             的现场故障。诊断重点：
 *               - 请求数/应答数/错误数是否停止增长；
 *               - 是否有在途 Reply 悬挂（m_currentReply != NULL 且超时定时器
 *                 已不在）；
 *               - fd 表（128 槽）是否被定时器/设备占满（定时器没归还）；
 *               - 接收缓冲是否残留半帧/陈帧。
 *
 *             卡死判据：单次请求超过 timeout*(retries+2)+2000ms 仍未 finished
 *             ⇒ 打印 [STALL] 全量画像并退出码 2（保留现场，不自动恢复）。
 *
 *             用法：
 *               ValveRtuStress [--port COM17] [--baud 115200]
 *                              [--units 10,11] [--poll 100]
 *                              [--feedback-ms 15000] [--cycle-ms 60000]
 *                              [--seconds 600] [--no-write]
 *             退出码：0=正常跑完；2=捕获到卡死；3=串口打开失败。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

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
#include "XFileDescriptor.h"
#include "XVariant.h"
#include "XMemory.h"

#define RTU_TIMEOUT_MS      1000
#define RTU_RETRIES         3
#define MAX_UNITS           8
#define DI_COUNT            8   /* 该模块 qty<8 会回非标短帧，统一按 8 点读 */
#define COIL_COUNT          8

typedef struct UnitStat {
    int      unit;
    int      target;          /* 1=开(输出全1)，0=关(输出全0) */
    int      openCount;       /* 已下发的开命令数 */
    int      closeCount;      /* 已下发的关命令数 */
    int      fbTimeoutCount;  /* 到位反馈超时次数 */
    int      commErrorCount;  /* 通信失败（超时/CRC/异常）次数 */
    int64_t  lastFeedbackMs;  /* 最近一次到位反馈耗时（-1=无） */
    uint16_t di[DI_COUNT];    /* 最近一次 DI 回读 */
    uint16_t coils[COIL_COUNT];
} UnitStat;

static XModbusRtuSerialClient* g_client = NULL;
static UnitStat g_stats[MAX_UNITS];
static int      g_unitCount = 2;
static int      g_pollMs = 100;
static int      g_feedbackMs = 15000;
static int      g_cycleMs = 60000;
static int      g_seconds = 600;
static bool     g_noWrite = false;
static char     g_port[64] = "COM17";
static int      g_baud = 115200;

static int g_reqCount = 0;
static int g_replyOk = 0;
static int g_timeoutCount = 0;
static int g_crcCount = 0;
static int g_protoCount = 0;
static int g_otherErrCount = 0;
static int64_t g_startMs = 0;

static int64_t nowMs(void)
{
    return XDateTime_currentMSecsSinceEpoch();
}

/** @brief 泵事件指定毫秒（单线程事件循环；串口应答靠事件循环派发）。 */
static void pump(int ms)
{
    int64_t deadline = nowMs() + (int64_t)ms;
    while (nowMs() < deadline) {
        XCoreApplication_processEvents(XEventLoop_AllEvents);
        int64_t spin = nowMs() + 1;
        while (nowMs() < spin) { }
    }
}

/** @brief fd 表画像。 */
static void fdStats(int* used, int* timers, int* nClient, int* nPort, int* nOther)
{
    int i;
    void* pClient = (void*)g_client;
    void* pPort = g_client
        ? (void*)XModbusRtuSerialClient_serialPort(g_client) : NULL;
    *used = *timers = *nClient = *nPort = *nOther = 0;
    for (i = 0; i < XFD_TABLE_SIZE; ++i) {
        XFileDescriptor* d = XFd_get((XFd)i);
        if (!d) continue;
        ++(*used);
        if (XFd_type((XFd)i) != XFD_TYPE_TIMER) continue;
        ++(*timers);
        if (d->object == pClient) ++(*nClient);
        else if (d->object == pPort) ++(*nPort);
        else ++(*nOther);
    }
}

/** @brief 卡死/超时现场画像。 */
static void dumpStall(const char* where, int unit, int isWrite, int64_t elapsedMs)
{
    int used = 0, timers = 0, nClient = 0, nPort = 0, nOther = 0;
    printf("\n[STALL] %s unit=%d %s 已在途 %lld ms 仍未收口\n",
           where, unit, isWrite ? "写" : "读", (long long)elapsedMs);
    if (g_client) {
        printf("  [STALL] 定时器：帧间=%d 请求超时=%d 重试=%d 在途=%s 设备态=%d 设备错误=%d\n",
               (int)g_client->m_interFrameTimer,
               (int)((XModbusClient*)g_client)->m_timeoutTimer,
               (int)g_client->m_retryCount,
               g_client->m_currentReply ? "有" : "无",
               (int)XModbusDevice_state((XModbusDevice*)g_client),
               (int)XModbusDevice_error((XModbusDevice*)g_client));
        fdStats(&used, &timers, &nClient, &nPort, &nOther);
        printf("  [STALL] fd 表 %d/%d（定时器 %d：客户端 %d / 串口 %d / 其他 %d）\n",
               used, (int)XFD_TABLE_SIZE, timers, nClient, nPort, nOther);
        if (g_client->m_receiveBuffer) {
            size_t n = (size_t)XByteArray_size_base(
                (const XContainer*)g_client->m_receiveBuffer);
            printf("  [STALL] 接收缓冲残留 %u 字节：", (unsigned)n);
            if (n > 0) {
                const unsigned char* p = (const unsigned char*)XContainerDataAddr(
                    (const XContainer*)g_client->m_receiveBuffer);
                size_t i;
                for (i = 0; i < n && i < 24; ++i) printf(" %02X", p[i]);
            }
            printf("\n");
        }
    }
    printf("  [STALL] 累计：请求=%d 成功=%d 超时=%d CRC=%d 协议=%d 其他=%d\n",
           g_reqCount, g_replyOk, g_timeoutCount, g_crcCount,
           g_protoCount, g_otherErrCount);
    fflush(stdout);
}

static bool replyErrorIsCrc(XModbusDevice_Error e)
{
    return e == XModbusDevice_ResponseCrcError;
}

static bool replyErrorIsTimeout(XModbusDevice_Error e)
{
    return e == XModbusDevice_TimeoutError;
}

static void accountReply(XModbusReply* reply)
{
    XModbusDevice_Error e;
    if (!reply) { ++g_otherErrCount; return; }
    e = XModbusReply_error(reply);
    if (e == XModbusDevice_NoError) { ++g_replyOk; return; }
    if (replyErrorIsTimeout(e)) ++g_timeoutCount;
    else if (replyErrorIsCrc(e)) ++g_crcCount;
    else if (e == XModbusDevice_ProtocolError) ++g_protoCount;
    else ++g_otherErrCount;
}

/**
 * @brief 发一条请求并泵到 finished；卡死则打印画像并退出。
 * @return finished 的 reply（调用者 deleteLater）；发送失败返回 NULL。
 */
static XModbusReply* requestWait(const XModbusDataUnit* unit, int slave,
                                 bool isWrite)
{
    XModbusReply* reply;
    int64_t t0 = nowMs();
    int64_t hardDeadline;
    ++g_reqCount;
    reply = isWrite
        ? XModbusClient_sendWriteRequest((XModbusClient*)g_client, unit, slave,
                                         XModbusRequestPriority_Normal)
        : XModbusClient_sendReadRequest((XModbusClient*)g_client, unit, slave,
                                        XModbusRequestPriority_Normal);
    if (!reply) {
        ++g_otherErrCount;
        return NULL;
    }
    hardDeadline = t0 + (int64_t)RTU_TIMEOUT_MS * (RTU_RETRIES + 2) + 2000;
    while (!XModbusReply_isFinished(reply)) {
        pump(2);
        if (nowMs() > hardDeadline) {
            dumpStall("requestWait", slave, isWrite ? 1 : 0, nowMs() - t0);
            XClassDelete((XClass*)reply);
            pump(20);
            exit(2);
        }
    }
    accountReply(reply);
    return reply;
}

/** @brief 读 8 位（DI 或线圈），成功时回填 out。 */
static bool readBits(int slave, XModbusRegisterType type, uint16_t* out)
{
    XModbusDataUnit unit;
    XModbusReply* reply;
    bool ok = false;
    XModbusDataUnit_init_ex(&unit, type, 0, DI_COUNT);
    reply = requestWait(&unit, slave, false);
    if (reply) {
        if (XModbusReply_error(reply) == XModbusDevice_NoError) {
            const XModbusDataUnit* res = XModbusReply_result_const(reply);
            if (res) {
                size_t n = XModbusDataUnit_valueCount(res);
                size_t i;
                if (n > DI_COUNT) n = DI_COUNT;
                for (i = 0; i < n; ++i)
                    out[i] = XModbusDataUnit_value(res, i);
                ok = true;
            }
        }
        XClassDelete((XClass*)reply);
    }
    XClassDeinit((XClass*)&unit);
    pump(1);
    return ok;
}

/** @brief 同时写两个输出（1=开，0=关，FC15）。 */
static bool writePair(int slave, int on)
{
    XModbusDataUnit unit;
    XModbusReply* reply;
    bool ok = false;
    XModbusDataUnit_init_ex(&unit, XModbusCoils, 0, 2);
    XModbusDataUnit_setValue(&unit, 0, on ? 1u : 0u);
    XModbusDataUnit_setValue(&unit, 1, on ? 1u : 0u);
    reply = requestWait(&unit, slave, true);
    if (reply) {
        ok = XModbusReply_error(reply) == XModbusDevice_NoError;
        XClassDelete((XClass*)reply);
    }
    XClassDeinit((XClass*)&unit);
    pump(1);
    return ok;
}

static void printStatus(void)
{
    int used = 0, timers = 0, nClient = 0, nPort = 0, nOther = 0;
    int i;
    fdStats(&used, &timers, &nClient, &nPort, &nOther);
    XMemoryStatistics ms = XMemory_statistics_2(XMEMORY_TYPE_MULTIPOOL);
    printf("t=%llds req=%d ok=%d err=%d fd=%d/%d timers=%d pending=%d pool=%zu/%zu",
           (long long)((nowMs() - g_startMs) / 1000),
           g_reqCount, g_replyOk,
           g_timeoutCount + g_crcCount + g_protoCount + g_otherErrCount,
           used, (int)XFD_TABLE_SIZE, timers,
           (g_client && g_client->m_currentReply) ? 1 : 0,
           ms.poolUsedBytes, ms.poolTotalBytes);
    for (i = 0; i < g_unitCount; ++i) {
        printf(" | u%d 开%d 关%d 超时%d 错%d 反馈%lldms",
               g_stats[i].unit,
               g_stats[i].openCount, g_stats[i].closeCount,
               g_stats[i].fbTimeoutCount, g_stats[i].commErrorCount,
               (long long)g_stats[i].lastFeedbackMs);
    }
    printf("\n");
    fflush(stdout);
}

static void parseUnits(const char* text)
{
    const char* p = text;
    g_unitCount = 0;
    while (p && *p && g_unitCount < MAX_UNITS) {
        int u = atoi(p);
        if (u >= 1 && u <= 247)
            g_stats[g_unitCount++].unit = u;
        p = strchr(p, ',');
        if (p) ++p;
    }
    if (g_unitCount == 0) {
        g_stats[0].unit = 10;
        g_stats[1].unit = 11;
        g_unitCount = 2;
    }
}

/** @brief 一个站的“写命令 + 等到位反馈”。 */
static void switchValve(UnitStat* st)
{
    int target = st->target;
    int64_t t0;
    int64_t deadline;
    bool feedbackOk = false;
    int64_t fbMs = -1;

    if (writePair(st->unit, target)) {
        if (target) ++st->openCount;
        else ++st->closeCount;
    } else {
        ++st->commErrorCount;
        st->fbTimeoutCount++;
        st->target = !st->target;
        return;
    }
    t0 = nowMs();
    deadline = t0 + g_feedbackMs;
    while (nowMs() < deadline) {
        if (readBits(st->unit, XModbusDiscreteInputs, st->di)) {
            /* 开到位 = DI0，关到位 = DI1 */
            if (target ? st->di[0] : st->di[1]) {
                feedbackOk = true;
                fbMs = nowMs() - t0;
                break;
            }
        } else {
            ++st->commErrorCount;
        }
        pump(g_pollMs);
    }
    if (feedbackOk) {
        st->lastFeedbackMs = fbMs;
    } else {
        ++st->fbTimeoutCount;
        printf("[FB-TIMEOUT] u%d 目标=%s 等待 %dms，最近 DI0=%u DI1=%u\n",
               st->unit, target ? "开" : "关", g_feedbackMs,
               (unsigned)st->di[0], (unsigned)st->di[1]);
        fflush(stdout);
    }
    st->target = !st->target;
}

int main(int argc, char** argv)
{
    int i;
    int64_t lastPrint = 0;

    /* 缺省站号 10/11（现场两路电动球阀）；--units 缺省时不走 parseUnits。 */
    XMemset(g_stats, 0, sizeof(g_stats));
    g_stats[0].unit = 10;
    g_stats[1].unit = 11;
    g_unitCount = 2;

    for (i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            snprintf(g_port, sizeof(g_port), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--baud") == 0 && i + 1 < argc) {
            g_baud = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--units") == 0 && i + 1 < argc) {
            parseUnits(argv[++i]);
        } else if (strcmp(argv[i], "--poll") == 0 && i + 1 < argc) {
            g_pollMs = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--feedback-ms") == 0 && i + 1 < argc) {
            g_feedbackMs = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--cycle-ms") == 0 && i + 1 < argc) {
            g_cycleMs = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
            g_seconds = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--no-write") == 0) {
            g_noWrite = true;
        } else if (strcmp(argv[i], "--help") == 0) {
            printf("用法: ValveRtuStress [--port COM17] [--baud 115200]\n"
                   "       [--units 10,11] [--poll 100] [--feedback-ms 15000]\n"
                   "       [--cycle-ms 60000] [--seconds 600] [--no-write]\n");
            return 0;
        }
    }
    if (g_pollMs < 10) g_pollMs = 10;
    if (g_cycleMs < 0) g_cycleMs = 0;
    if (g_feedbackMs < 1000) g_feedbackMs = 1000;
    if (g_seconds <= 0) g_seconds = 3600;

    for (i = 0; i < g_unitCount; ++i) {
        g_stats[i].target = 1;          /* 首轮先开 */
        g_stats[i].lastFeedbackMs = -1;
    }

    g_startMs = nowMs();
    printf("=== 两路电动球阀 RTU 长稳压测 ===\n");
    printf("串口=%s 波特=%d 8N1 站数=%d", g_port, g_baud, g_unitCount);
    for (i = 0; i < g_unitCount; ++i) printf(" %d", g_stats[i].unit);
    printf(" 轮询=%dms 反馈上限=%dms 动作间隔=%dms 写=%s 时长=%ds\n",
           g_pollMs, g_feedbackMs, g_cycleMs, g_noWrite ? "否" : "是", g_seconds);
    fflush(stdout);

    XCoreApplication_create(0, NULL);

    g_client = XModbusRtuSerialClient_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!g_client) {
        printf("[FAIL] RTU 客户端创建失败\n");
        return 3;
    }
    {
        XVariant* v;
        v = XVariant_create_utf8_str(g_port);
        XModbusDevice_setConnectionParameter((XModbusDevice*)g_client,
            XModbusDevice_SerialPortNameParameter, v);
        XClassDelete((XClass*)v);
        v = XVariant_create_int(g_baud);
        XModbusDevice_setConnectionParameter((XModbusDevice*)g_client,
            XModbusDevice_SerialBaudRateParameter, v);
        XClassDelete((XClass*)v);
        v = XVariant_create_int((int)XSerialPort_Data8);
        XModbusDevice_setConnectionParameter((XModbusDevice*)g_client,
            XModbusDevice_SerialDataBitsParameter, v);
        XClassDelete((XClass*)v);
        v = XVariant_create_int((int)XSerialPort_NoParity);
        XModbusDevice_setConnectionParameter((XModbusDevice*)g_client,
            XModbusDevice_SerialParityParameter, v);
        XClassDelete((XClass*)v);
        v = XVariant_create_int((int)XSerialPort_OneStop);
        XModbusDevice_setConnectionParameter((XModbusDevice*)g_client,
            XModbusDevice_SerialStopBitsParameter, v);
        XClassDelete((XClass*)v);
    }
    XModbusClient_setTimeout((XModbusClient*)g_client, RTU_TIMEOUT_MS);
    XModbusClient_setNumberOfRetries((XModbusClient*)g_client, RTU_RETRIES);
    XModbusClient_setAutoReconnect((XModbusClient*)g_client, true);
    XModbusClient_setReconnectInterval((XModbusClient*)g_client, 2000);

    if (!XModbusDevice_connectDevice((XModbusDevice*)g_client)) {
        printf("[FAIL] 串口 %s 打开失败（被占用/不存在/权限不足），错误=%d\n",
               g_port, (int)XModbusDevice_error((XModbusDevice*)g_client));
        XObject_deleteLater((XObject*)g_client);
        pump(50);
        return 3;
    }
    printf("[OK] %s 已打开，开始轮询\n", g_port);
    fflush(stdout);
    pump(50);

    while ((nowMs() - g_startMs) < (int64_t)g_seconds * 1000) {
        int u;
        for (u = 0; u < g_unitCount; ++u) {
            UnitStat* st = &g_stats[u];
            if (!readBits(st->unit, XModbusDiscreteInputs, st->di)) {
                ++st->commErrorCount;
            }
            if (!readBits(st->unit, XModbusCoils, st->coils)) {
                ++st->commErrorCount;
            }
            if (!g_noWrite) {
                switchValve(st);
                pump(g_cycleMs);
            } else {
                pump(g_pollMs);
            }
        }
        if (nowMs() - lastPrint >= 1000) {
            lastPrint = nowMs();
            printStatus();
        }
    }

    printf("\n=== 压测结束（无卡死）===\n");
    printStatus();
    XModbusDevice_disconnectDevice((XModbusDevice*)g_client);
    XObject_deleteLater((XObject*)g_client);
    g_client = NULL;
    pump(50);
    return 0;
}
