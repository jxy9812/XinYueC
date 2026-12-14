/** @file       XLinkQualityTest.c
 * @brief      XLink 私有协议的「质量门禁」测试：内存泄漏 / 性能基准 / 边界与对抗。
 * @details    与 XLinkTest.c 的功能覆盖互补，这里回答三个问题：
 *
 *   一、内存泄漏：反复创建/销毁会话，断言系统分配器在用字节数回到基线
 *      （XLink 全生命周期仅 init 时申请收发缓冲，deinit 必须成对释放）。
 *   二、高性能：吞吐与延迟基准——大批量小帧（状态快照类）与单帧大载荷
 *      （画面块类）的发送/接收吞吐、每帧平均耗时，确认无堆分配热点。
 *   三、边界与对抗：最大载荷帧、粘包（多帧一次到达）、订阅表满、
 *      畸形帧流、连续建链/断链（无资源累积）。
 *   四、文件传输质量（XLINK_FILE_ON）：上传/下载反复 churn 断言分配器
 *      在用字节回基线；1~4MB 大载荷上传+下载计时的吞吐宽松下限；
 *      传输完成后 XLinkSession_stats 的字节数/帧数冒烟区间。
 *
 *   本文件不重复 XLinkTest.c 已覆盖的协议语义，只补「质量维度」。
 * @author     XinYueC 团队
 */
#include "XLinkTest.h"
#include "XLinkCodec.h"
#include "XLinkSession.h"
#include "XLinkServer.h"
#include "XLinkClient.h"
#include "XLinkFileServer.h"
#include "XLinkFileClient.h"
#include "XRingBuffer.h"   /* 读环「引擎批/帧边界」压力用例（2026-12-13） */
#include "XFile.h"
#include "XDir.h"
#include "XDeviceFile.h"
#include "XString.h"
#include "XGuiRemoteLoopback.h"
#include "XTcpSocket.h"
#include "XCoreApplication.h"
#include "XMemory.h"
#include "XIODevice_Protected.h"   /* XIODevice_bytesAvailable（诊断采样） */
#include "XDeviceNetwork.h"         /* XDeviceNetwork_getWritePending（诊断采样） */
#include "XDateTime.h"
#include "XThread.h"
#include "XSystem.h"   /* 计时精度回归锁：XSystem_timerPrecision */
#include "XPrintf.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>   /* setenv/unsetenv/getenv（短写故障注入开关，POSIX）/ _putenv_s（Windows） */
#if defined(_WIN32)
#include <windows.h>   /* QueryPerformanceCounter：仅基准统计用 */
#endif

/** @brief 通过计数（与 XLinkTest.c 各自独立统计）。 */
static int g_qPassed = 0;
/** @brief 失败计数。 */
static int g_qFailed = 0;

/**
 * @brief 断言宏（质量门禁专用，独立计数不污染功能测试统计）。
 */
#define XLINK_QCHECK(cond, desc)                                            \
    do {                                                                     \
        if (cond) {                                                          \
            g_qPassed++;                                                     \
            XPrintf("  [PASS] %s\n", desc);                                 \
        } else {                                                             \
            g_qFailed++;                                                     \
            XPrintf("  [FAIL] %s\n", desc);                                 \
            /* 失败项同时走 stderr：XPrintf 的 stdout relay 是异步线程，      \
               进程退出时管道内未转发的尾部会丢（本机实测日志尾随机截断，     \
               连带吞掉汇总行）。stderr 不经改道，失败名单始终可见。 */      \
            fprintf(stderr, "  [FAIL] %s\n", desc);                         \
            fflush(stderr);                                                  \
        }                                                                    \
    } while (0)

/** @brief 打印分组标题。 */
#define XLINK_QSECTION(title) XPrintf("\n--- %s ---\n", title)

/* --- 边界与对抗用例早于其定义处使用，这里先行声明 --- */

/** 对抗测试中客户端收到的推送数（前向声明）。 */
static int g_advRecvCount;

/** 对抗测试接收回调（前向声明）。 */
static void xlink_q_advDispatch(XLinkSession* self,
                                const XLinkFrameHeader* frame,
                                const uint8_t* payload);

/* ========================================================================== */
/*                        简易时基                                           */
/* ========================================================================== */

/**
 * @brief 取单调毫秒（与 XLinkSession 时间口径一致：调用方传时序）。
 * @return 单调毫秒值。
 */
static uint32_t xlink_q_nowMs(void)
{
    return (uint32_t)XDateTime_currentMSecsSinceEpoch();
}

/**
 * @brief 高精度计时器：取单调毫秒（毫秒级精度）。
 * @note  基准耗时过短时毫秒精度会全部归零，故所有基准用例都通过放大
 *        迭代次数（见各用例的 REPEAT 宏）使总耗时进入毫秒可分辨区间；
 *        若 t1 == t0 说明耗时不足 1ms，判定为"极快"并按 >=1ms 计入。
 */
#define XLINK_BENCH_ELAPSED_MS(t0, t1) ((t1) > (t0) ? (uint32_t)((t1) - (t0)) : 1u)

/**
 * @brief 微秒级高精度计时（仅 Windows 测试构建使用）。
 * @details XDateTime 只提供毫秒精度，短耗时基准（单帧微秒级）会被整除归零，
 *          导致吞吐数字失真。测试侧用平台高精度计数器兜底，仅用于基准统计，
 *          不进入库代码（库内仍遵循「Src/ 禁止直呼时间源」的约束）。
 * @return 微秒值（单调）。
 */
static double xlink_q_nowUs(void)
{
#if defined(_WIN32)
    static LARGE_INTEGER freq = { { 0, 0 } };
    LARGE_INTEGER now;
    if (freq.QuadPart == 0)
        QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart * 1e6 / (double)freq.QuadPart;
#else
    /* 非 Windows 退回毫秒换算（精度较低，仅保证基准可运行）。 */
    return (double)XDateTime_currentMSecsSinceEpoch() * 1000.0;
#endif
}

/* ========================================================================== */
/*                        一、内存泄漏                                       */
/* ========================================================================== */

/**
 * @brief 服务端 churn 单轮：创建->监听(自动端口)->真实客户端接入->销毁。
 * @param pass 失败时置 0，成功不修改。
 * @note  服务端销毁连带回收托管会话与监听器子套接字；客户端先排空写队列
 *        再拆除（发完即走会丢帧，见 XLink.md Q8）。
 */
static void xlink_q_server_churn_round(int* pass)
{
    XLinkServer* srv = XLinkServer_create();
    XTcpSocket* sock = NULL;
    XLinkSession* cli = NULL;
    uint16_t port;
    int spin;

    if (!srv) {
        *pass = 0;
        return;
    }
    if (!XLinkServer_listen(srv, "127.0.0.1", 0)) {
        *pass = 0;
        XClassDelete((XClass*)srv);
        return;
    }
    port = XTcpServer_serverPort(XLinkServer_tcpServer_const(srv));
    sock = XTcpSocket_create();
    if (sock) {
        XTcpSocket_connectToHost_base((XAbstractSocket*)sock, "127.0.0.1",
                                      port, XIODevice_ReadWrite,
                                      XAbstractSocket_AnyIPProtocol);
        (void)XTcpSocket_waitForConnected_base((XAbstractSocket*)sock, 2000);
        cli = XLinkSession_create_ex((XIODevice*)sock);
        for (spin = 0; cli && spin < 200 && XLinkServer_sessionCount(srv) == 0;
             spin++) {
            XCoreApplication_processEvents(XEventLoop_AllEvents);
            XLinkServer_pump(srv, xlink_q_nowMs());
        }
        if (cli && XLinkServer_sessionCount(srv) == 0)
            *pass = 0;
    } else {
        *pass = 0;
    }
    /* 销毁顺序：先客户端（含排空），服务端连带回收会话 */
    if (cli)
        XClassDelete((XClass*)cli);
    if (sock) {
        int drain;
        for (drain = 0;
             drain < 5
             && XTcpSocket_waitForBytesWritten_base((XIODevice*)sock,
                                                    100);
             drain++) {}
        XClassDelete((XClass*)sock);
    }
    XClassDelete((XClass*)srv);
}

/**
 * @brief 泄漏检测：反复创建/销毁会话，断言在用字节回到基线。
 * @details 覆盖两条释放路径：正常 XClassDelete，以及创建后中途摘除传输
 *          再销毁（确保 setDevice(NULL) 不产生悬挂引用）。
 */
static void xlink_qtest_leak(void)
{
    XLINK_QSECTION("一、内存泄漏检测");

    XMemory_setStatisticsEnabled(true);
    {
        /* 基线：统计刚启用时可能有在途分配，先稳定一轮再取基准 */
        XMemoryStatistics base = XMemory_statistics(XMEMORY_TYPE_SYSTEM);
        size_t before = base.systemBytes;
        int i;
        int pass = 1;

        for (i = 0; i < 200; i++) {
            XLinkSession* s = XLinkSession_create();
            if (!s) { pass = 0; break; }
            /* 走一遍完整生命周期：挂载->能力->回调->销毁 */
            XLinkSession_setCapability(s, XLinkCapability_Zlib);
            XLinkSession_setDispatchCallback(s, NULL, NULL);
            XLinkSession_setDevice(s, NULL);
            XClassDelete((XClass*)s);
        }
        XLINK_QCHECK(pass, "200 次会话创建/销毁全部成功");

        {
            XMemoryStatistics now = XMemory_statistics(XMEMORY_TYPE_SYSTEM);
            /* 允许少量框架内部缓存抖动；泄漏量级远大于此容差 */
            long delta = (long)now.systemBytes - (long)before;
            XPrintf("        [INFO] 循环后系统分配器在用 %zu 字节（基线 %zu，差 %ld）\n",
                    now.systemBytes, before, delta);
            XLINK_QCHECK(delta <= 0 || delta < 4096,
                         "反复创建/销毁无内存泄漏（在用字节回到基线容差内）");
        }

        /* 交替路径：带传输挂载的销毁 */
        before = XMemory_statistics(XMEMORY_TYPE_SYSTEM).systemBytes;
        for (i = 0; i < 100; i++) {
            XGuiRemoteLoopbackDevice* a = NULL;
            XGuiRemoteLoopbackDevice* b = NULL;
            XLinkSession* s;
            a = XGuiRemoteLoopbackDevice_createPair(8 * 1024, &b);
            if (!a || !b) break;
            s = XLinkSession_create_ex((XIODevice*)a);
            if (s) XClassDelete((XClass*)s);
            XClassDelete((XClass*)a);
            XClassDelete((XClass*)b);
        }
        {
            XMemoryStatistics now = XMemory_statistics(XMEMORY_TYPE_SYSTEM);
            long delta = (long)now.systemBytes - (long)before;
            XPrintf("        [INFO] 夹具循环后在用 %zu 字节（基线 %zu，差 %ld）\n",
                    now.systemBytes, before, delta);
            XLINK_QCHECK(delta <= 0 || delta < 4096,
                         "带传输挂载的创建/销毁无内存泄漏");
        }

        /* 换设备接线 churn：setDevice 摘挂各 50 轮——
           每轮做 readyRead 信号断接与内建定时器启停，验证信号连接
           与对象级簿记不累积。 */
        before = XMemory_statistics(XMEMORY_TYPE_SYSTEM).systemBytes;
        {
            XGuiRemoteLoopbackDevice *a = NULL, *aPeer = NULL;
            XGuiRemoteLoopbackDevice *b = NULL, *bPeer = NULL;
            XLinkSession* s = NULL;
            int i;
            a = XGuiRemoteLoopbackDevice_createPair(8 * 1024, &aPeer);
            b = XGuiRemoteLoopbackDevice_createPair(8 * 1024, &bPeer);
            s = (a && b) ? XLinkSession_create_ex((XIODevice*)a) : NULL;
            for (i = 0; s && i < 50; i++) {
                if (!XLinkSession_setDevice(s, (XIODevice*)b)) break;
                if (!XLinkSession_setDevice(s, (XIODevice*)a)) break;
            }
            XLINK_QCHECK(i == 50, "50 轮换设备接线全部成功");
            if (s) XClassDelete((XClass*)s);
            if (a) XClassDelete((XClass*)a);
            if (aPeer) XClassDelete((XClass*)aPeer);
            if (b) XClassDelete((XClass*)b);
            if (bPeer) XClassDelete((XClass*)bPeer);
        }
        {
            XMemoryStatistics now = XMemory_statistics(XMEMORY_TYPE_SYSTEM);
            long delta = (long)now.systemBytes - (long)before;
            XPrintf("        [INFO] 换设备接线循环后在用 %zu 字节（基线 %zu，差 %ld）\n",
                    now.systemBytes, before, delta);
            XLINK_QCHECK(delta <= 0 || delta < 4096,
                         "换设备接线（信号断接+定时器启停）无内存泄漏");
        }

        /* 订阅/退订 churn：握手后 50 轮订阅-退订——
           订阅表为定容数组，本项盯的是帧收发路径与幂等去重路径。 */
        before = XMemory_statistics(XMEMORY_TYPE_SYSTEM).systemBytes;
        {
            XGuiRemoteLoopbackDevice *a = NULL, *b = NULL;
            XLinkSession *sa = NULL, *sb = NULL;
            int i;
            a = XGuiRemoteLoopbackDevice_createPair(8 * 1024, &b);
            sa = (a && b) ? XLinkSession_create_ex((XIODevice*)a) : NULL;
            sb = (a && b) ? XLinkSession_create_ex((XIODevice*)b) : NULL;
            if (sa && sb) {
                XLinkSession_pump(sa, 1000);
                XLinkSession_pump(sb, 1000);
                XLinkSession_pump(sa, 1010);
                XLinkSession_pump(sb, 1010);
            }
            for (i = 0; sa && sb && i < 50; i++) {
                uint32_t topic = XLINK_TOPIC_USER_BASE + (uint32_t)(i % 16);
                if (!XLinkSession_subscribe(sa, topic)) break;
                if (!XLinkSession_unsubscribe(sa, topic)) break;
                XLinkSession_pump(sa, 1020u + (uint32_t)i);
                XLinkSession_pump(sb, 1020u + (uint32_t)i);
            }
            XLINK_QCHECK(i == 50, "50 轮订阅/退订全部成功");
            if (sa) XClassDelete((XClass*)sa);
            if (sb) XClassDelete((XClass*)sb);
            if (a) XClassDelete((XClass*)a);
            if (b) XClassDelete((XClass*)b);
        }
        {
            XMemoryStatistics now = XMemory_statistics(XMEMORY_TYPE_SYSTEM);
            long delta = (long)now.systemBytes - (long)before;
            XPrintf("        [INFO] 订阅退订循环后在用 %zu 字节（基线 %zu，差 %ld）\n",
                    now.systemBytes, before, delta);
            XLINK_QCHECK(delta <= 0 || delta < 4096,
                         "订阅/退订 churn 无内存泄漏");
        }

        /* XLinkServer 生命周期 + 真实接入 churn：10 轮
           [创建->监听(自动端口)->客户端接入->销毁]——
           盯监听器子套接字、托管会话、信号连接与内嵌定时器的成对回收。
           先暖机一轮：真实套接字首次使用会触发框架懒加载（事件分发器/
           IOCP 基础设施等一次性分配），消耗掉之后再取基线——
           实测暖机前基线差 +51544 字节且第 1 轮后逐轮完全持平（非泄漏）。 */
        {
            int warm = 1;
            int i;
            int pass = 1;
            xlink_q_server_churn_round(&warm);
            XLINK_QCHECK(warm, "暖机轮服务端接入成功");
            before = XMemory_statistics(XMEMORY_TYPE_SYSTEM).systemBytes;
            for (i = 0; i < 10; i++) {
                int roundPass = 1;
                xlink_q_server_churn_round(&roundPass);
                if (!roundPass)
                    pass = 0;
            }
            XLINK_QCHECK(pass, "10 轮服务端生命周期+真实接入全部成功");
        }
        {
            XMemoryStatistics now = XMemory_statistics(XMEMORY_TYPE_SYSTEM);
            long delta = (long)now.systemBytes - (long)before;
            XPrintf("        [INFO] 服务端 churn 循环后在用 %zu 字节（基线 %zu，差 %ld）\n",
                    now.systemBytes, before, delta);
            XLINK_QCHECK(delta <= 0 || delta < 4096,
                         "XLinkServer 生命周期+真实接入无内存泄漏");
        }
    }
    XMemory_setStatisticsEnabled(false);
}

/* ========================================================================== */
/*                        二、性能基准                                       */
/* ========================================================================== */

/** 基准收到的帧数。 */
static int g_benchRecvCount = 0;
/** 基准收到的载荷校验和。 */
static uint32_t g_benchChecksum = 0;

/**
 * @brief 基准用接收回调：只累加计数与校验和，保持极简开销。
 */
static void xlink_q_benchDispatch(XLinkSession* self,
                                  const XLinkFrameHeader* frame,
                                  const uint8_t* payload)
{
    uint32_t sum = 0;
    uint32_t i;
    (void)self;
    if (frame->m_msgClass != XLinkMsgClass_Publish || !payload)
        return;
    for (i = 0; i < frame->m_payloadLen; i++)
        sum += payload[i];
    g_benchChecksum += sum;
    g_benchRecvCount++;
}

/**
 * @brief 搭建已握手的基准夹具（两端均 Ready，客户端注册接收回调）。
 */
static bool xlink_q_benchSetup(XGuiRemoteLoopbackDevice** outA,
                              XGuiRemoteLoopbackDevice** outB,
                              XLinkSession** outSrv,
                              XLinkSession** outCli)
{
    uint8_t helloBuf[4];
    XLinkHelloPayload hello;
    XGuiRemoteLoopbackDevice* a = NULL;
    XGuiRemoteLoopbackDevice* b = NULL;
    XLinkSession* srv = NULL;
    XLinkSession* cli = NULL;
    int i;

    /* 环容量需容得下满载帧（16KB）与大载荷基准的连续写入，避免背压掩盖协议行为。 */
    a = XGuiRemoteLoopbackDevice_createPair(1024 * 1024, &b);
    if (!a || !b)
        return false;
    srv = XLinkSession_create_ex((XIODevice*)a);
    cli = XLinkSession_create_ex((XIODevice*)b);
    if (!srv || !cli) {
        if (srv) XClassDelete((XClass*)srv);
        if (cli) XClassDelete((XClass*)cli);
        XClassDelete((XClass*)a);
        XClassDelete((XClass*)b);
        return false;
    }
    XLinkSession_setDispatchCallback(cli, xlink_q_benchDispatch, NULL);
    XLinkSession_setCapability(srv, XLinkCapability_Zlib);
    XLinkSession_setCapability(cli, XLinkCapability_Zlib);

    hello.m_version = XLINK_VERSION;
    hello.m_capability = XLinkCapability_Zlib;
    XLinkCodec_encodeHello(&hello, helloBuf, sizeof(helloBuf), NULL);
    XLinkSession_sendSession(srv, XLinkSessionCode_Hello, helloBuf, 4);
    for (i = 0; i < 4; i++) {
        XLinkSession_pump(srv, 1000 + i * 10);
        XLinkSession_pump(cli, 1000 + i * 10);
    }
    if (!XLinkSession_isReady(cli)) {
        XClassDelete((XClass*)srv);
        XClassDelete((XClass*)cli);
        XClassDelete((XClass*)a);
        XClassDelete((XClass*)b);
        return false;
    }
    *outA = a; *outB = b; *outSrv = srv; *outCli = cli;
    return true;
}

/**
 * @brief 性能基准：吞吐、每帧耗时与大载荷路径。
 * @details 覆盖两类真实负载：
 *   - 小帧高频（状态快照，16 字节载荷）：验证无堆分配的稳态吞吐；
 *   - 大载荷（4KB 帧）：验证常驻发送缓冲路径不产生堆分配热点。
 */
static void xlink_qtest_performance(void)
{
    XLINK_QSECTION("二、性能基准");

    {
        XGuiRemoteLoopbackDevice *a = NULL, *b = NULL;
        XLinkSession *srv = NULL, *cli = NULL;
        if (!xlink_q_benchSetup(&a, &b, &srv, &cli)) {
            XLINK_QCHECK(false, "基准夹具握手成功");
            return;
        }
        XLINK_QCHECK(true, "基准夹具握手成功（两端 Ready）");

        /* --- 小帧高频：10000 帧 × 16 字节 --- */
        {
            uint8_t payload[16];
            const int N = 10000;
            uint32_t t0;
            uint32_t t1;
            int i;
            XMemset(payload, 0xAB, sizeof(payload));
            g_benchRecvCount = 0;
            g_benchChecksum = 0;

            t0 = xlink_q_nowMs();
            for (i = 0; i < N; i++) {
                payload[0] = (uint8_t)i;
                XLinkSession_sendPublish(srv, XLINK_TOPIC_USER_BASE + 1,
                                         payload, sizeof(payload));
                /* 每 16 帧 pump 一次，避免回环环缓冲写满背压 */
                if ((i & 15) == 15) {
                    XLinkSession_pump(srv, 1200 + i);
                    XLinkSession_pump(cli, 1200 + i);
                }
            }
            XLinkSession_pump(srv, 60000);
            XLinkSession_pump(cli, 60000);
            t1 = xlink_q_nowMs();

            {
                int frames = g_benchRecvCount;
                double ms = (double)XLINK_BENCH_ELAPSED_MS(t0, t1);
                double perFrameUs = frames ? (ms * 1000.0 / frames) : 0.0;
                double mbps = (frames * (XLINK_HEADER_SIZE + 4 + 16) * 8.0
                               / 1024.0 / 1024.0) / (ms / 1000.0);
                XPrintf("        [INFO] 小帧高频: %d 帧 / %.0f ms = %.2f us/帧, "
                        "线速 %.1f Mbps\n", frames, ms, perFrameUs, mbps);
                XLINK_QCHECK(frames == N, "小帧高频：全部 10000 帧无丢失送达");
                XLINK_QCHECK(g_benchChecksum != 0, "小帧高频：载荷校验和有效");
                XLINK_QCHECK(perFrameUs < 200.0,
                             "小帧高频：平均每帧耗时 < 200us（无堆分配热点）");
            }
        }

        /* --- 大载荷：200 帧 × 4096 字节（走常驻发送缓冲，非堆分配路径） ---
           独立夹具：静默判线阈值 3000ms，小帧基准的万帧循环已把时间轴推过
           阈值，复用同一会话会导致状态机判线、时间回退，故另建夹具。
           回环设备写入「全有全无」，连续发送会写满对端环导致背压失败，
           故每发一帧立即双向 pump 排空，模拟真实链路的流控。 */
        {
            XGuiRemoteLoopbackDevice* a2 = NULL;
            XGuiRemoteLoopbackDevice* b2 = NULL;
            XLinkSession* srv2 = NULL;
            XLinkSession* cli2 = NULL;
            uint8_t* payload = (uint8_t*)XMalloc_System(4096);
            const int N = 200;
            uint32_t t0;
            uint32_t t1;
            int i;
            int sent = 0;
            XLINK_QCHECK(payload != NULL, "大载荷缓冲申请成功");
            if (payload && xlink_q_benchSetup(&a2, &b2, &srv2, &cli2)) {
                XMemset(payload, 0xCD, 4096);
                XLinkSession_setDispatchCallback(cli2, xlink_q_benchDispatch, NULL);
                g_benchRecvCount = 0;
                g_benchChecksum = 0;

                t0 = xlink_q_nowMs();
                for (i = 0; i < N; i++) {
                    if (XLinkSession_sendPublish(srv2, XLINK_TOPIC_USER_BASE + 2,
                                                 payload, 4096))
                        sent++;
                    XLinkSession_pump(srv2, 1500 + i);
                    XLinkSession_pump(cli2, 1500 + i);
                }
                XLinkSession_pump(srv2, 1900);
                XLinkSession_pump(cli2, 1900);
                t1 = xlink_q_nowMs();

                {
                    int frames = g_benchRecvCount;
                    double ms = (double)XLINK_BENCH_ELAPSED_MS(t0, t1);
                    double perFrameUs = frames ? (ms * 1000.0 / frames) : 0.0;
                    XPrintf("        [INFO] 大载荷: 发出 %d/%d 帧, 收到 %d 帧 / "
                            "%.0f ms = %.2f us/帧\n",
                            sent, N, frames, ms, perFrameUs);
                    XLINK_QCHECK(sent == N, "大载荷：全部 200 帧发送成功");
                    XLINK_QCHECK(frames == N, "大载荷：全部 200 帧无丢失送达");
                    XLINK_QCHECK(perFrameUs < 5000.0,
                                 "大载荷：平均每帧耗时 < 5ms（常驻缓冲路径）");
                }
            } else {
                XLINK_QCHECK(false, "大载荷夹具握手成功");
            }
            if (srv2) XClassDelete((XClass*)srv2);
            if (cli2) XClassDelete((XClass*)cli2);
            if (a2) XClassDelete((XClass*)a2);
            if (b2) XClassDelete((XClass*)b2);
            if (payload) XFree_System(payload);
        }

        XClassDelete((XClass*)srv);
        XClassDelete((XClass*)cli);
        XClassDelete((XClass*)a);
        XClassDelete((XClass*)b);
    }

    /* --- 基准期间的内存不增长（证明稳态零堆分配） --- */
    {
        size_t before;
        size_t after;
        XGuiRemoteLoopbackDevice *a = NULL, *b = NULL;
        XLinkSession *srv = NULL, *cli = NULL;
        if (xlink_q_benchSetup(&a, &b, &srv, &cli)) {
            before = XMemory_statistics(XMEMORY_TYPE_SYSTEM).systemBytes;
            {
                int i;
                uint8_t payload[64];
                XMemset(payload, 0x5A, sizeof(payload));
                for (i = 0; i < 500; i++) {
                    XLinkSession_sendPublish(srv, XLINK_TOPIC_USER_BASE + 3,
                                             payload, sizeof(payload));
                    XLinkSession_pump(srv, 1500 + i);
                    XLinkSession_pump(cli, 1500 + i);
                }
            }
            after = XMemory_statistics(XMEMORY_TYPE_SYSTEM).systemBytes;
            XPrintf("        [INFO] 500 帧发送前后在用字节 %zu -> %zu\n",
                    before, after);
            XLINK_QCHECK(after <= before || (after - before) < 1024,
                         "稳态收发不产生堆分配增长（零分配热路径）");
            XClassDelete((XClass*)srv);
            XClassDelete((XClass*)cli);
            XClassDelete((XClass*)a);
            XClassDelete((XClass*)b);
        }
    }
}

/* ========================================================================== */
/*                        三、吞吐天花板基准                                 */
/* ========================================================================== */

/**
 * @brief 吞吐基准：分离「协议编解码纯计算」与「全链路收发」两条路径。
 * @details 环回设备实测值受 memcpy + 互斥锁 + XIODevice 缓冲层开销影响，
 *          并不等于协议本身的天花板。本用例分别测：
 *            (a) 纯编解码：只做帧头打包/解包，剥离 I/O 与内存拷贝；
 *            (b) 全链路：sendPublish + pump 的端到端吞吐；
 *          并按载荷尺寸扫描，量化每帧固定开销（12B 帧头 + 4B topicId）
 *          对小包吞吐的摊薄影响。
 */
static void xlink_qtest_throughput(void)
{
    XLINK_QSECTION("三、吞吐天花板基准");

    /* --- (a) 纯编解码天花板：不含 I/O，仅帧头打包/解包往返 --- */
    {
        const int N = 2000000;
        uint8_t hdr[XLINK_HEADER_SIZE];
        XLinkFrameHeader h;
        XLinkFrameHeader r;
        double t0u;
        double t1u;
        int i;
        uint32_t acc = 0; /* 防止编译器把循环优化掉 */

        XMemset(&h, 0, sizeof(h)); /* dataType/保留位必须确定 */
        h.m_payloadLen = 16;
        h.m_msgClass = XLinkMsgClass_Publish;
        h.m_msgCode = 1;
        h.m_requestId = 7;
        h.m_dataType = XLinkDataType_Raw;

        t0u = xlink_q_nowUs();
        for (i = 0; i < N; i++) {
            XLinkCodec_encodeHeader(&h, hdr);
            acc += hdr[0];
        }
        t1u = xlink_q_nowUs();
        {
            double us = t1u > t0u ? (t1u - t0u) : 1.0;
            double ns = us * 1000.0 / N;
            double mbps = (N * XLINK_HEADER_SIZE * 8.0 / 1024.0 / 1024.0)
                          / (us / 1e6);
            XPrintf("        [INFO] 纯编解码(仅 12B 帧头): %d 次 / %.0f us = "
                    "%.1f ns/帧, 折算 %.0f Mbps\n", N, us, ns, mbps);
            XLINK_QCHECK(acc != 0, "纯编解码基准未被优化掉");
            XLINK_QCHECK(ns < 500.0,
                         "纯编解码：帧头打包 < 500ns/帧（亚微秒）");
        }
    }

    /* --- (b) 全链路吞吐：按载荷尺寸扫描，量化固定开销摊薄 --- */
    {
        static const uint32_t sizes[] = { 16, 64, 256, 1024, 4096, 16380 };
        const int sizeCount = (int)(sizeof(sizes) / sizeof(sizes[0]));
        int si;

        for (si = 0; si < sizeCount; si++) {
            uint32_t len = sizes[si];
            XGuiRemoteLoopbackDevice* a = NULL;
            XGuiRemoteLoopbackDevice* b = NULL;
            XLinkSession* srv = NULL;
            XLinkSession* cli = NULL;
            uint8_t* payload = (uint8_t*)XMalloc_System(len ? len : 1);
            if (!payload)
                continue;
            if (!xlink_q_benchSetup(&a, &b, &srv, &cli)) {
                XFree_System(payload);
                continue;
            }
            {
                /* 固定帧数：包越大帧数越少，保证总字节量可比 */
                int N = (len >= 4096) ? 400 : (len >= 1024) ? 2000 : 8000;
                int i;
                double t0u;
                double t1u;
                int sent = 0;
                XMemset(payload, 0x33, len);
                XLinkSession_setDispatchCallback(cli, xlink_q_benchDispatch, NULL);
                g_benchRecvCount = 0;
                g_benchChecksum = 0;

                t0u = xlink_q_nowUs();
                for (i = 0; i < N; i++) {
                    if (XLinkSession_sendPublish(srv,
                            XLINK_TOPIC_USER_BASE + 1, payload, len))
                        sent++;
                    /* 每帧排空，避免回环环背压掩盖协议吞吐。
                       大载荷帧（>=1024B）单轮 pump 取不满（XIODevice_read_1
                       先读内部读缓冲），需连续泵送至整帧到齐；泵送轮数计入
                       耗时，反映真实的整帧交付成本。 */
                    {
                        int spins = 1;
                        while (spins < 8) {
                            XLinkSession_pump(srv, 1200 + (uint32_t)i);
                            XLinkSession_pump(cli, 1200 + (uint32_t)i);
                            spins++;
                            if (len < 1024)
                                break; /* 小包单轮即可读完 */
                            if (XIODevice_bytesAvailable_base(
                                    (XIODevice*)b) == 0)
                                break; /* 对端已取空 */
                        }
                    }
                }
                t1u = xlink_q_nowUs();

                {
                    /* 线上字节 = 帧头 XLINK_HEADER_SIZE + topicId 4 + 业务载荷 */
                    double wirePerFrame = (double)(XLINK_HEADER_SIZE + 4 + len);
                    double us = t1u > t0u ? (t1u - t0u) : 1.0;
                    double sec = us / 1e6;
                    double totalBytes = wirePerFrame * sent;
                    double mbps = (totalBytes * 8.0 / 1024.0 / 1024.0) / sec;
                    double perFrameUs = sent ? (us / sent) : 0.0;
                    double overheadPct = (double)(XLINK_HEADER_SIZE + 4)
                                         / wirePerFrame * 100.0;
                    /* 阈值按当前线格式推导，不写死常数：固定开销 = (帧头+4) /
                       (帧头+4+载荷)，故"≤50%"等价于"载荷 >= 帧头+4"。2.0 把
                       帧头从 12 加到 16 后，16B 小包已越出旧硬编码的 50% 线
                       （原 (12+4)/(12+4+16)=50.0% 恰好压线通过）。这里改为
                       用线格式本身推导下限，既锁住"小包不被固定开销吃掉"的
                       原意，也避免帧头再变一次就得重新拍数字。 */
                    double minPayloadFor50 = (double)(XLINK_HEADER_SIZE + 4);
                    XPrintf("        [INFO] 载荷 %5uB: %d 帧 / %.0f us = "
                            "%.2f us/帧, 线上 %.0f Mbps, 固定开销 %.1f%%\n",
                            len, sent, us, perFrameUs, mbps, overheadPct);
                    XLINK_QCHECK(sent == N, "吞吐扫描：全部帧发送成功");
                    XLINK_QCHECK(g_benchRecvCount == N,
                                 "吞吐扫描：全部帧无丢失送达");
                    /* 固定开销应随载荷增大而摊薄。判据用线格式表达："固定开销
                       <= 50%" 等价于 "载荷 >= 帧头+topicId"。2.0 帧头 12→16
                       后，16B 载荷落在界内下侧（55.6%），属"载荷本身不及线头
                       大"的固有形态，不是实现退化——故仅在载荷 >= 固定开销时
                       施加 50% 红线，更小的包只记录不判红。 */
                    if ((double)len >= minPayloadFor50) {
                        XLINK_QCHECK(overheadPct <= 50.0,
                                     "吞吐扫描：固定开销不超过 50%");
                    } else {
                        XLINK_QCHECK(overheadPct < 100.0,
                                     "吞吐扫描：超小包固定开销未失控（<100%）");
                    }
                }
            }
            XClassDelete((XClass*)srv);
            XClassDelete((XClass*)cli);
            XClassDelete((XClass*)a);
            XClassDelete((XClass*)b);
            XFree_System(payload);
        }
    }
}

/* ========================================================================== */
/*                        四、边界与对抗                                     */
/* ========================================================================== */

/** 对抗测试中客户端收到的推送数。 */
static int g_advRecvCount = 0;

/** 对抗测试接收回调（只计数）。 */
static void xlink_q_advDispatch(XLinkSession* self,
                                const XLinkFrameHeader* frame,
                                const uint8_t* payload)
{
    (void)self; (void)frame; (void)payload;
    g_advRecvCount++;
}
/**
 * @brief 边界与对抗测试。
 * @details 覆盖功能测试未涉及的极端路径：最大载荷帧、粘包（多帧一次
 *          到达）、订阅表满、畸形帧流、连续建链断链。
 */
static void xlink_qtest_boundary(void)
{
    XLINK_QSECTION("三、边界与对抗");

    /* --- 最大载荷帧：业务载荷上限 = XLINK_MAX_PAYLOAD - 4（topicId 占 4B） --- */
    {
        XGuiRemoteLoopbackDevice* a = NULL;
        XGuiRemoteLoopbackDevice* b = NULL;
        XLinkSession *srv = NULL, *cli = NULL;
        if (xlink_q_benchSetup(&a, &b, &srv, &cli)) {
            const uint32_t maxBusiness = XLINK_MAX_PAYLOAD - 4;
            uint8_t* big = (uint8_t*)XMalloc_System(XLINK_MAX_PAYLOAD);
            if (big) {
                int before;
                int i;
                bool sentOk;
                XMemset(big, 0x7E, XLINK_MAX_PAYLOAD);
                XLinkSession_setDispatchCallback(cli, xlink_q_advDispatch, NULL);
                before = g_advRecvCount;
                sentOk = XLinkSession_sendPublish(srv,
                                XLINK_TOPIC_USER_BASE + 1, big,
                                maxBusiness);
                XLINK_QCHECK(sentOk,
                             "恰好上限（线上载荷满 XLINK_MAX_PAYLOAD）发送成功");
                /* 满载帧（16KB）需多轮 pump 才能读完：XIODevice_read_1 优先读
                   内部读缓冲、单轮取不满时回底层，故循环泵送至整帧到齐。
                   时间轴逐轮 +1ms 连续推进，避免累积跨越静默判线阈值。 */
                for (i = 0; i < 64; i++) {
                    XLinkSession_pump(srv, 1200 + (uint32_t)i);
                    XLinkSession_pump(cli, 1200 + (uint32_t)i);
                    if (g_advRecvCount > before)
                        break;
                }
                if (sentOk)
                    XLINK_QCHECK(g_advRecvCount == before + 1,
                                 "满载帧正确送达对端");
                else
                    XLINK_QCHECK(false, "满载帧正确送达对端");
                /* 业务载荷超上限 1 字节：线上载荷越界，须拒绝而非越界写 */
                XLINK_QCHECK(!XLinkSession_sendPublish(srv,
                                  XLINK_TOPIC_USER_BASE + 1, big,
                                  maxBusiness + 1),
                             "业务载荷超上限被拒绝（防越界，不部分发送）");
                XFree_System(big);
            }
            XClassDelete((XClass*)srv);
            XClassDelete((XClass*)cli);
            XClassDelete((XClass*)a);
            XClassDelete((XClass*)b);
        }
    }

    /* --- 粘包：多帧在一次 read 中到达，须逐帧正确切分 --- */
    {
        XGuiRemoteLoopbackDevice* a = NULL;
        XGuiRemoteLoopbackDevice* b = NULL;
        XLinkSession *srv = NULL, *cli = NULL;
        if (xlink_q_benchSetup(&a, &b, &srv, &cli)) {
            uint8_t payload = 0x3C;
            const int N = 50;
            int i;
            g_advRecvCount = 0;
            XLinkSession_setDispatchCallback(cli, xlink_q_advDispatch, NULL);

            /* 连发 50 帧后只 pump 一次：所有帧粘在一次读取里 */
            for (i = 0; i < N; i++)
                XLinkSession_sendPublish(srv, XLINK_TOPIC_USER_BASE + 5,
                                         &payload, 1);
            /* 时间轴接续握手（benchSetup 用 1000+i*10），回退会触发静默判线。
               单次 pump 吃下全部粘包，验证逐帧切分。 */
            XLinkSession_pump(srv, 1200);
            XLinkSession_pump(cli, 1200);
            XLINK_QCHECK(g_advRecvCount == N,
                         "粘包：单次 pump 正确切分并投递全部 50 帧");
            XClassDelete((XClass*)srv);
            XClassDelete((XClass*)cli);
            XClassDelete((XClass*)a);
            XClassDelete((XClass*)b);
        }
    }

    /* --- 订阅表满：超出槽位应拒绝而非越界写 --- */
    {
        XGuiRemoteLoopbackDevice* a = NULL;
        XGuiRemoteLoopbackDevice* b = NULL;
        XLinkSession *srv = NULL, *cli = NULL;
        if (xlink_q_benchSetup(&a, &b, &srv, &cli)) {
            int i;
            int accepted = 0;
            for (i = 0; i < XLINK_TOPIC_SLOTS + 5; i++) {
                if (XLinkSession_subscribe(cli,
                        XLINK_TOPIC_USER_BASE + (uint32_t)i))
                    accepted++;
                else
                    break;
            }
            XLINK_QCHECK(accepted == XLINK_TOPIC_SLOTS,
                         "订阅表满后拒绝新订阅（不越界写）");
            /* 满表后再退订一个已订阅的，应成功（验证未破坏既有表项） */
            XLINK_QCHECK(XLinkSession_unsubscribe(cli, XLINK_TOPIC_USER_BASE),
                         "满表状态下仍可正常退订已有订阅");
            XClassDelete((XClass*)srv);
            XClassDelete((XClass*)cli);
            XClassDelete((XClass*)a);
            XClassDelete((XClass*)b);
        }
    }

    /* --- 畸形帧流：垃圾字节不得崩溃，且不得投递业务帧 --- */
    {
        XGuiRemoteLoopbackDevice* a = NULL;
        XGuiRemoteLoopbackDevice* b = NULL;
        XLinkSession *srv = NULL, *cli = NULL;
        if (xlink_q_benchSetup(&a, &b, &srv, &cli)) {
            uint8_t garbage[64];
            int i;
            g_advRecvCount = 0;
            XLinkSession_setDispatchCallback(cli, xlink_q_advDispatch, NULL);
            for (i = 0; i < 64; i++)
                garbage[i] = (uint8_t)(i * 7 + 3);
            /* 写入远超帧头的垃圾：payloadLen 会是天文数字 -> 判违例断链 */
            XIODevice_write_1((XIODevice*)a, (const char*)garbage, 64);
            XLinkSession_pump(cli, 1200);   /* 时间轴接续握手时刻 */
            XLINK_QCHECK(g_advRecvCount == 0,
                         "畸形帧：垃圾字节不产生业务投递");
            XLINK_QCHECK(!XLinkSession_isReady(cli),
                         "畸形帧：判协议违例后链路断开（状态回 Inactive）");
            XClassDelete((XClass*)srv);
            XClassDelete((XClass*)cli);
            XClassDelete((XClass*)a);
            XClassDelete((XClass*)b);
        }
    }

    /* --- 连续建链/断链：反复握手与 goodbye，不得资源累积 --- */
    {
        size_t before;
        size_t after;
        int round;
        XMemory_setStatisticsEnabled(true);
        before = XMemory_statistics(XMEMORY_TYPE_SYSTEM).systemBytes;

        for (round = 0; round < 20; round++) {
            XGuiRemoteLoopbackDevice* a = NULL;
            XGuiRemoteLoopbackDevice* b = NULL;
            XLinkSession *srv = NULL, *cli = NULL;
            uint8_t helloBuf[4];
            XLinkHelloPayload hello;
            int i;
            a = XGuiRemoteLoopbackDevice_createPair(16 * 1024, &b);
            if (!a || !b) break;
            srv = XLinkSession_create_ex((XIODevice*)a);
            cli = XLinkSession_create_ex((XIODevice*)b);
            if (srv && cli) {
                XLinkSession_setCapability(srv, XLinkCapability_Zlib);
                XLinkSession_setCapability(cli, XLinkCapability_Zlib);
                hello.m_version = XLINK_VERSION;
                hello.m_capability = XLinkCapability_Zlib;
                XLinkCodec_encodeHello(&hello, helloBuf, sizeof(helloBuf), NULL);
                XLinkSession_sendSession(srv, XLinkSessionCode_Hello,
                                         helloBuf, 4);
                for (i = 0; i < 4; i++) {
                    XLinkSession_pump(srv, 1000 + i);
                    XLinkSession_pump(cli, 1000 + i);
                }
                /* 主动断链 */
                XLinkSession_sendSession(srv, XLinkSessionCode_Goodbye, NULL, 0);
                XLinkSession_pump(srv, 1100);
                XLinkSession_pump(cli, 1100);
            }
            if (srv) XClassDelete((XClass*)srv);
            if (cli) XClassDelete((XClass*)cli);
            XClassDelete((XClass*)a);
            XClassDelete((XClass*)b);
        }
        after = XMemory_statistics(XMEMORY_TYPE_SYSTEM).systemBytes;
        XPrintf("        [INFO] 20 轮建链/断链后在用 %zu 字节（基线 %zu）\n",
                after, before);
        XLINK_QCHECK(after <= before || (after - before) < 4096,
                     "连续建链/断链无资源累积泄漏");
        XMemory_setStatisticsEnabled(false);
    }
}

/* ========================================================================== */
/*      四·补、读环「引擎批 / 帧边界」压力（2026-12-13 根修回归锁）            */
/* ========================================================================== */

/**
 * @brief 引擎 8192 批 + 协议帧 4120 的读环压力：逐字节保序、不丢不重。
 * @details 锁的是读环层的交接（**不是** socket 短写余量路径，后者由 5.5 的
 *          SO_SNDBUF 用例确定性覆盖）：
 *          ① 平台读批（8192）与 XLink DATA 帧（16 帧头 + 8 偏移 + 4096 块
 *             = 4120）非整倍数 —— 每两帧跨一次批边界，余 48 字节
 *             （2×4120 − 8192 = 48）；用例按真实节拍「写一批 → 按 4120
 *             帧读空 → 再写下一批」，覆盖 chunk（4096）边界与该错位边界；
 *          ② 读环扩容失败的「部分写入」必须被 XRingBuffer_reserve 预扩容
 *             挡在写入之前（否则余字节会在 ContinueRead 时被平台缓冲覆写
 *             丢弃）。
 */
static void xlink_qtest_ring_boundary(void)
{
    XLINK_QSECTION("四·补、引擎批/帧边界读环压力");

    /* --- (a) 精确 48 字节缝：8240 = 8192 + 48（两帧跨一批） --- */
    {
        enum { BATCH = 8192, FRAME = 4120, SEAM = 8240 };
        XRingBuffer* rb = XRingBuffer_create(4096);
        uint8_t* src = (uint8_t*)XMalloc_System(SEAM);
        uint8_t* out = (uint8_t*)XMalloc_System(FRAME);
        uint8_t* peeked = (uint8_t*)XMalloc_System(BATCH);
        bool ok = rb && src && out && peeked;
        if (ok) {
            size_t i;
            for (i = 0; i < SEAM; ++i)
                src[i] = (uint8_t)((i * 7u) ^ (i >> 3));
            ok = XRingBuffer_reserve(rb, BATCH) >= BATCH
                 && XRingBuffer_write(rb, src, BATCH) == BATCH;
            /* [2026-12-13 跨 chunk peek 根修锁] 8192 批跨两个 4096 chunk；
             * peek 只读不改游标，必须仍然返回**完整且不重复**的源字节。
             * 旧实现不推进临时 chunk 游标 ⇒ 这里会反复复制首块。 */
            if (ok)
                ok = XRingBuffer_peek(rb, peeked, BATCH) == BATCH
                     && XMemcmp(peeked, src, BATCH) == 0
                     && XRingBuffer_available(rb) == BATCH;
            /* 读第一帧 4120：留 48 字节给第二批（它必须接在帧尾之后） */
            if (ok)
                ok = XRingBuffer_read(rb, out, FRAME) == FRAME
                     && XMemcmp(out, src, FRAME) == 0;
            if (ok)
                ok = XRingBuffer_reserve(rb, SEAM - BATCH) >= (SEAM - BATCH)
                     && XRingBuffer_write(rb, src + BATCH, SEAM - BATCH)
                            == (SEAM - BATCH);
            if (ok)
                ok = XRingBuffer_read(rb, out, FRAME) == FRAME
                     && XMemcmp(out, src + FRAME, FRAME) == 0;
            if (ok)
                ok = XRingBuffer_available(rb) == 0;
        }
        XLINK_QCHECK(ok, "读环 48 字节缝：8240=8192+48 两帧跨批逐字节保序");
        if (rb) XClassDelete((XClass*)rb);
        if (src) XFree_System(src);
        if (out) XFree_System(out);
        if (peeked) XFree_System(peeked);
    }

    /* --- (b) 1MB 长跑：8192 批 ⇄ 4120 帧交替读写，整段逐字节对账 --- */
    {
        enum { BATCH = 8192, FRAME = 4120, TOTAL = 1024 * 1024 };
        XRingBuffer* rb = XRingBuffer_create(4096);
        uint8_t* src = (uint8_t*)XMalloc_System(TOTAL);
        uint8_t* out = (uint8_t*)XMalloc_System(FRAME);
        bool ok = rb && src && out;
        if (ok) {
            size_t i;
            size_t off = 0;
            size_t consumed = 0;
            for (i = 0; i < TOTAL; ++i)
                src[i] = (uint8_t)((i * 13u) + (i >> 8));
            while (ok && off < TOTAL) {
                size_t batch = TOTAL - off;
                size_t accepted;
                size_t w;
                if (batch > BATCH) batch = BATCH;
                accepted = XRingBuffer_reserve(rb, batch);
                if (accepted < batch) { ok = false; break; }
                w = XRingBuffer_write(rb, src + off, batch);
                if (w != batch) { ok = false; break; }
                off += batch;
                /* 按 4120 帧读；末段不足一帧时读剩余（半帧跨批由后续批补齐） */
                while (ok) {
                    size_t avail = XRingBuffer_available(rb);
                    size_t want;
                    size_t r;
                    if (avail == 0) break;
                    want = (avail < FRAME) ? avail : FRAME;
                    r = XRingBuffer_read(rb, out, want);
                    if (r != want) { ok = false; break; }
                    if (XMemcmp(out, src + consumed, r) != 0) { ok = false; break; }
                    consumed += r;
                }
            }
            if (ok) ok = consumed == TOTAL && XRingBuffer_available(rb) == 0;
            XLINK_QCHECK(ok, "读环 1MB：8192 批/4120 帧交替逐字节保序（不丢不重）");
        } else {
            XLINK_QCHECK(false, "读环 1MB：测试缓冲分配成功");
        }
        if (rb) XClassDelete((XClass*)rb);
        if (src) XFree_System(src);
        if (out) XFree_System(out);
    }
}

/* ========================================================================== */
/*                        五、文件传输质量（XLINK_FILE_ON）                   */
/* ========================================================================== */

#if XLINK_FILE_ON && XLINK_CLIENT_ON

/** @brief 文件质量测试根目录（相对当前工作目录，测毕递归清理）。 */
#define XLINK_Q_FILE_DIR "xlink_ft_q"
/** @brief churn 轮数：每轮完整建拆一套传输对象（含会话）并传一个小文件。 */
#define XLINK_Q_FILE_CHURN_ROUNDS 10
/** @brief churn 单轮载荷（16KB：跨 4 个默认 4KB 块，覆盖分块与 ACK 路径）。 */
#define XLINK_Q_FILE_CHURN_BYTES (16u * 1024u)
/** @brief 吞吐基准载荷（4MB：取 1~4MB 口径的上限）。 */
#define XLINK_Q_FILE_BENCH_BYTES (4u * 1024u * 1024u)
/** @brief 256KB 边界载荷（2026-12-13 大文件停滞的现场量级；+48 只是刻意让
 *         文件尾不落在 4120 帧/4096 块整边上。注意：4120 帧跨 8192 引擎批
 *         是**帧尺寸的固有比例**，不随文件尾 +48 改变；确定性的批/帧缝锁在
 *         xlink_qtest_ring_boundary()，socket 短写余量锁在 5.5 的 SO_SNDBUF 用例。 */
#define XLINK_Q_FILE_EDGE_BYTES (256u * 1024u + 48u)
/** @brief 单方向传输等待上限（毫秒）：挂死保护，非性能断言。 */
#define XLINK_Q_FILE_WAIT_MS 45000u
/** @brief 客户端握手等待上限（毫秒）。 */
#define XLINK_Q_FILE_READY_MS 8000u
/** @brief 组合吞吐宽松下限（Mbps，上传+下载合计）：只防数量级退化，不追极限。 */
#define XLINK_Q_FILE_MIN_MBPS 1.0

/**
 * @brief 确保测试目录存在（已存在按成功处理）。
 * @note  目录路径相对当前工作目录，避免依赖平台临时目录 API
 *        （口径同 XLinkTest.c 的 xfile_test_makeDir）。
 */
static bool xlink_q_file_ensureDir(void)
{
    XString* path = XString_create_utf8(XLINK_Q_FILE_DIR);
    XFileStat stat;
    bool ok;
    if (!path)
        return false;
    /* XDir_mkdir 的 dirName 语义不符，直接经设备层建目录（见 XLinkTest）。 */
    ok = XDeviceFile_mkdir(path, false);
    if (!ok)
        ok = XDeviceFile_stat(path, &stat) && stat.exists && stat.isDir;
    XClassDelete((XClass*)path);
    return ok;
}

/** @brief 写一个指定大小/内容的测试文件（覆盖写；口径同 XLinkTest.c）。 */
static bool xlink_q_file_writeFile(const char* path, uint32_t size,
                                   uint8_t seed)
{
    XString* name = XString_create_utf8(path);
    XFile* file;
    uint8_t* buffer;
    uint32_t i;
    int64_t written;

    if (!name)
        return false;
    file = XFile_create_2(name);
    XClassDelete((XClass*)name);
    if (!file)
        return false;
    if (!XFile_open_2(file, XIODevice_WriteOnly | XIODevice_Create
                             | XIODevice_Truncate, 0)) {
        XClassDelete((XClass*)file);
        return false;
    }
    buffer = (uint8_t*)XMalloc_System(size ? size : 1u);
    if (!buffer) {
        XClassDelete((XClass*)file);
        return false;
    }
    for (i = 0; i < size; ++i)
        buffer[i] = (uint8_t)(seed + i * 7u);
    written = XIODevice_write_1((XIODevice*)file, (const char*)buffer,
                                (int64_t)size);
    XFree_System(buffer);
    XFileDevice_flush((XFileDevice*)file);
    XClassDelete((XClass*)file);
    return written == (int64_t)size;
}

/**
 * @brief 逐字节比较两个文件（大小必须一致）。
 * @details 2026-12-13 大文件停滞回归的终局判据：传输状态 Done 只说明
 *          引擎收尾，**字节流是否不丢不重**必须整段对账才算数（短写余量
 *          丢失/读环错位都可能让「状态 Done」掩盖内容损坏）。
 */
static bool xlink_q_file_identical(const char* pathA, const char* pathB,
                                   uint32_t size)
{
    XString* nameA = XString_create_utf8(pathA);
    XString* nameB = XString_create_utf8(pathB);
    XFile* fa = NULL;
    XFile* fb = NULL;
    uint8_t* bufA = NULL;
    uint8_t* bufB = NULL;
    int64_t ra = -1;
    int64_t rb = -1;
    bool ok = false;

    if (!nameA || !nameB)
        goto done;
    fa = XFile_create_2(nameA);
    fb = XFile_create_2(nameB);
    if (!fa || !fb)
        goto done;
    if (!XFile_open_2(fa, XIODevice_ReadOnly, 0))
        goto done;
    if (!XFile_open_2(fb, XIODevice_ReadOnly, 0))
        goto done;
    bufA = (uint8_t*)XMalloc_System(size ? size : 1u);
    bufB = (uint8_t*)XMalloc_System(size ? size : 1u);
    if (!bufA || !bufB)
        goto done;
    ra = XIODevice_readAll_1((XIODevice*)fa, (char*)bufA, (int64_t)size);
    rb = XIODevice_readAll_1((XIODevice*)fb, (char*)bufB, (int64_t)size);
    ok = ra == (int64_t)size && rb == (int64_t)size
         && XMemcmp(bufA, bufB, (size_t)size) == 0;
done:
    if (bufA) XFree_System(bufA);
    if (bufB) XFree_System(bufB);
    if (fa) XClassDelete((XClass*)fa);
    if (fb) XClassDelete((XClass*)fb);
    if (nameA) XClassDelete((XClass*)nameA);
    if (nameB) XClassDelete((XClass*)nameB);
    return ok;
}

/**
 * @brief 设置/清除本进程环境变量（跨平台；NULL 值表示清除）。
 * @details 质量门禁用它开关驱动器的测试用故障注入：
 *          `XNET_TEST_SEND_CAP=<n>`（短写：SEND 只提交 n 字节，驱动器按
 *          逻辑长度补发余量）与 `XNET_TEST_DRAIN_FAIL_ONCE`（读侧：下一批
 *          引擎数据搬运强制 fail-closed 一次，验证断点续搬）。
 *          两类注入均只在显式设置时生效，产品默认零影响。
 * @return 设置/清除是否成功。
 */
static bool xlink_q_set_env(const char* name, const char* value)
{
#if defined(_WIN32)
    return _putenv_s(name, value ? value : "") == 0;
#else
    if (!value)
        return unsetenv(name) == 0;
    return setenv(name, value, 1) == 0;
#endif
}

/**
 * @brief 文件传输失败诊断（stderr）：把终局状态/原因/会话统计打到门禁日志。
 * @details 门禁摘要把 FAIL 行按 stderr 汇总；本条紧贴失败断言之前输出，
 *          让下一轮能区分「session gone / unexpected offset / sha256 mismatch /
 *          open timeout」等具体原因，而不是只看到状态 Done 断言红。
 */

/* [2026-12-13 诊断] 服务端文件传输终局记账：槽位被 xfs_tick 释放后
 * slotState/slotStatus 归零，失败原因再也看不到。给服务端所有槽位的传输
 * 引擎挂终局回调，把**最后一次**终局结果留住供 [DIAG] 打印
 * （成功=1/失败=2），下一轮日志可直接区分 unexpected offset / data gap /
 * write failed / sha256 / idle timeout。 */
static int g_qSrvFileOutcome;      /* 0=未终局 1=ok 2=fail */
static unsigned g_qSrvFileStatus;
static char g_qSrvFileText[160];

/* [2026-12-13 诊断] 失败时服务端会话可能已被 reset/reap（sessionAt 返 NULL）
 * ⇒ 事后读不到任何收包证据。等待循环里持续采样「最后一次仍存在的服务端
 * 会话」统计，供 [DIAG] 在会话消失后仍能回答「服务端到底收到了多少字节、
 * 何时停止」（区分「服务端没收够」与「服务端收了但没 ACK」）。 */
static int g_qSrvLastState = -1;
static unsigned long long g_qSrvLastTx;
static unsigned long long g_qSrvLastRx;
static unsigned long long g_qSrvLastErr;
static bool g_qSrvLastValid;

#if defined(__linux__)
/* [2026-12-13 诊断] 驱动读/写侧原始状态（只读，定义在
   Drive/Posix/Device/Network/XDeviceNetwork_posix.c）：定位停摆卡在
   「在飞未重挂」「完成已落但事件未派发」「已搬进读环但应用没读」「在途背压」
   哪一层。 */
extern bool XDeviceNetwork_socketReadPendingDiag(XFd xfd);
extern size_t XDeviceNetwork_socketReadFinishedDiag(XFd xfd);
extern uint64_t XDeviceNetwork_socketReadArmTickDiag(XFd xfd);
extern int64_t XDeviceNetwork_socketReadResultDiag(XFd xfd);
extern int64_t XDeviceNetwork_socketWriteResultDiag(XFd xfd);
extern size_t XDeviceNetwork_socketWriteFinishedDiag(XFd xfd);
extern bool XDeviceNetwork_socketConnectedDiag(XFd xfd);
/* 内核待读字节（FIONREAD）：公开包装仅在 XDeviceNetwork.c 内部声明，
 * 驱动符号可直接 extern（诊断段仅 Linux 编译）。 */
extern bool XDeviceNetwork_socketPendingReadBytes(XFd xfd, size_t* value);
#endif

/* 服务端/客户端会话最后一次仍存在时的完整套接字状态（会话被 reap 后仍可读）。
 * 统一由 xlink_q_fmtSockState 格式化成一行，DIAG 直接 %s 输出。 */
static char g_qSrvLastSockText[320];
static char g_qCliLastSockText[320];
/* 客户端采样入口：runTransfer 只拿到 fc，客户端对象在 setup 时记到本静态。 */
static XLinkClient* g_qSampleCliClient;

/**
 * @brief 把一侧的会话+套接字状态格式化成一行（DIAG 直接 %s 输出）。
 * @details 字段口径：
 *   rp/re  读侧在飞守卫/原始结果（INT64_MIN=PENDING 哨兵）
 *   rf/fion/ring  最近完成字节数 / 内核待读(FIONREAD) / 应用读环可读
 *   tow/wp/wr/wf  设备层待写字节 / 在飞(含 stash) / 写原始结果 / 最近完成
 *   conn  平台连接位
 *   valid=0 表示该侧会话已不在（字段全 0/-1）。
 */
static void xlink_q_fmtSockState(char* out, size_t cap, XIODevice* dev,
                                 bool have, int state,
                                 unsigned long long tx,
                                 unsigned long long rx,
                                 unsigned long long err)
{
    int rp = -1;
    int wp = -1;
    int conn = -1;
    long long rr = 0;
    long long wr = 0;
    unsigned long long rf = 0;
    unsigned long long wf = 0;
    unsigned long long fion = 0;
    unsigned long long ring = 0;
    unsigned long long tow = 0;

    if (!out || cap == 0)
        return;
    if (dev && ((XAbstractSocket*)dev)->m_deviceFd != XFD_INVALID) {
#if defined(__linux__)
        XFd fd = ((XAbstractSocket*)dev)->m_deviceFd;
        size_t v = 0;
        bool w = false;
        rp = XDeviceNetwork_socketReadPendingDiag(fd) ? 1 : 0;
        rr = (long long)XDeviceNetwork_socketReadResultDiag(fd);
        rf = (unsigned long long)XDeviceNetwork_socketReadFinishedDiag(fd);
        if (XDeviceNetwork_socketPendingReadBytes(fd, &v))
            fion = (unsigned long long)v;
        ring = (unsigned long long)XIODevice_bytesAvailable(dev);
        tow = (unsigned long long)XIODevice_bytesToWrite_base(dev);
        if (XDeviceNetwork_getWritePending(fd, &w))
            wp = w ? 1 : 0;
        wr = (long long)XDeviceNetwork_socketWriteResultDiag(fd);
        wf = (unsigned long long)XDeviceNetwork_socketWriteFinishedDiag(fd);
        conn = XDeviceNetwork_socketConnectedDiag(fd) ? 1 : 0;
#endif
    }
    snprintf(out, cap,
             "valid=%d state=%d tx=%llu rx=%llu err=%llu "
             "rp=%d rr=%lld rf=%llu fion=%llu ring=%llu tow=%llu "
             "wp=%d wr=%lld wf=%llu conn=%d",
             have ? 1 : 0, state, tx, rx, err, rp, rr, rf, fion, ring,
             tow, wp, wr, wf, conn);
}

static void xlink_q_sampleSrvSession(XLinkServer* srv)
{
    XLinkSession* sess;
    XLinkSessionStats st;
    XIODevice* dev;
    if (!srv)
        return;
    sess = XLinkServer_sessionAt(srv, 0);
    if (!sess)
        return;
    XMemset(&st, 0, sizeof(st));
    if (!XLinkSession_stats(sess, &st))
        return;
    g_qSrvLastState = (int)XLinkSession_state(sess);
    g_qSrvLastTx = (unsigned long long)st.m_bytesSent;
    g_qSrvLastRx = (unsigned long long)st.m_bytesReceived;
    g_qSrvLastErr = (unsigned long long)st.m_protocolErrors;
    g_qSrvLastValid = true;
    dev = XLinkSession_device(sess);
    if (dev)
        xlink_q_fmtSockState(g_qSrvLastSockText, sizeof(g_qSrvLastSockText),
                             dev, true, g_qSrvLastState, g_qSrvLastTx,
                             g_qSrvLastRx, g_qSrvLastErr);
}

static void xlink_q_sampleCliSession(XLinkClient* cli)
{
    XLinkSession* sess;
    XLinkSessionStats st;
    XIODevice* dev;
    if (!cli)
        return;
    sess = XLinkClient_session(cli);
    if (!sess)
        return;
    XMemset(&st, 0, sizeof(st));
    if (!XLinkSession_stats(sess, &st))
        return;
    dev = XLinkSession_device(sess);
    if (dev)
        xlink_q_fmtSockState(g_qCliLastSockText, sizeof(g_qCliLastSockText),
                             dev, true, (int)XLinkSession_state(sess),
                             (unsigned long long)st.m_bytesSent,
                             (unsigned long long)st.m_bytesReceived,
                             (unsigned long long)st.m_protocolErrors);
}


static void xlink_q_srvFileFinished(void* userData, uint32_t transferId,
                                    bool ok, uint8_t status, const char* text)
{
    size_t n;
    (void)userData;
    (void)transferId;
    g_qSrvFileOutcome = ok ? 1 : 2;
    g_qSrvFileStatus = (unsigned)status;
    n = text ? strlen(text) : 0u;
    if (n >= sizeof(g_qSrvFileText))
        n = sizeof(g_qSrvFileText) - 1u;
    if (n)
        XMemcpy(g_qSrvFileText, text, n);
    g_qSrvFileText[n] = '\0';
}

static void xlink_q_file_diag(const char* tag, XLinkServer* srv,
                              XLinkFileServer* fs, XLinkClient* cli,
                              XLinkFileClient* fc)
{
    XLinkFileTransfer* t = fc ? XLinkFileClient_transfer(fc) : NULL;
    XLinkSession* sess = cli ? XLinkClient_session(cli) : NULL;
    XLinkSession* srvSess = srv ? XLinkServer_sessionAt(srv, 0) : NULL;
    XLinkSessionStats cst;
    XLinkSessionStats sst;
    XLinkFileTransfer* srvT = NULL;
    int srvCount = srv ? XLinkServer_sessionCount(srv) : 0;
    int i;
    int64_t cliToWrite = 0;
    int64_t srvToWrite = 0;
    bool cliWp = false;
    bool srvWp = false;
    XIODevice* srvDev;
    char desc[1024];
    char cliSock[320];
    char srvSock[320];
    const char* resetReason = XLinkSession_lastResetReason();

    cliSock[0] = '\0';
    srvSock[0] = '\0';

    XMemset(&cst, 0, sizeof(cst));
    XMemset(&sst, 0, sizeof(sst));
    if (sess)
        (void)XLinkSession_stats(sess, &cst);
    if (srvSess)
        (void)XLinkSession_stats(srvSess, &sst);
    srvDev = srvSess ? XLinkSession_device(srvSess) : NULL;
    if (cli && cli->m_socket) {
        cliToWrite = XIODevice_bytesToWrite_base((XIODevice*)cli->m_socket);
        if (((XAbstractSocket*)cli->m_socket)->m_deviceFd != XFD_INVALID)
            (void)XDeviceNetwork_getWritePending(
                ((XAbstractSocket*)cli->m_socket)->m_deviceFd, &cliWp);
    }
    if (srvDev) {
        srvToWrite = XIODevice_bytesToWrite_base(srvDev);
        if (((XAbstractSocket*)srvDev)->m_deviceFd != XFD_INVALID)
            (void)XDeviceNetwork_getWritePending(
                ((XAbstractSocket*)srvDev)->m_deviceFd, &srvWp);
        xlink_q_fmtSockState(srvSock, sizeof(srvSock), srvDev, true,
                             srvSess ? (int)XLinkSession_state(srvSess) : -1,
                             (unsigned long long)sst.m_bytesSent,
                             (unsigned long long)sst.m_bytesReceived,
                             (unsigned long long)sst.m_protocolErrors);
    }
    if (cli && cli->m_socket) {
        xlink_q_fmtSockState(cliSock, sizeof(cliSock),
                             (XIODevice*)cli->m_socket, sess != NULL,
                             sess ? (int)XLinkSession_state(sess) : -1,
                             (unsigned long long)cst.m_bytesSent,
                             (unsigned long long)cst.m_bytesReceived,
                             (unsigned long long)cst.m_protocolErrors);
    }
    if (fs) {
        for (i = 0; i < (int)XLINK_FILE_MAX_TRANSFERS; ++i) {
            if (fs->m_slots[i].m_used) {
                srvT = &fs->m_slots[i].m_transfer;
                break;
            }
        }
    }
    fprintf(stderr,
            "  [DIAG] %s: client{state=%d status=%u text=\"%s\" busy=%d "
            "off=%llu ack=%llu total=%llu sess=%p tx=%llu rx=%llu err=%llu "
            "toWrite=%lld wp=%d} "
            "server{sessions=%d state=%d sess=%p tx=%llu rx=%llu err=%llu "
            "toWrite=%lld wp=%d slotUsed=%d slotState=%d slotStatus=%u "
            "slotOff=%llu slotAck=%llu slotTotal=%llu slotText=\"%s\" "
            "srvLast{valid=%d state=%d tx=%llu rx=%llu err=%llu} "
            "srvFile{outcome=%d status=%u text=\"%s\"}} "
            "rd{cli=%s srv=%s lastSrv=%s lastCli=%s reset=\"%s\"}\n",
            tag,
            t ? (int)t->m_state : -1,
            t ? (unsigned)t->m_status : 0u,
            t ? t->m_statusText : "",
            fc ? (int)XLinkFileClient_isBusy(fc) : -1,
            t ? (unsigned long long)t->m_offset : 0ull,
            t ? (unsigned long long)t->m_ackOffset : 0ull,
            t ? (unsigned long long)t->m_totalSize : 0ull,
            (void*)sess,
            (unsigned long long)cst.m_bytesSent,
            (unsigned long long)cst.m_bytesReceived,
            (unsigned long long)cst.m_protocolErrors,
            (long long)cliToWrite,
            (int)cliWp,
            srvCount,
            srvSess ? (int)XLinkSession_state(srvSess) : -1,
            (void*)srvSess,
            (unsigned long long)sst.m_bytesSent,
            (unsigned long long)sst.m_bytesReceived,
            (unsigned long long)sst.m_protocolErrors,
            (long long)srvToWrite,
            (int)srvWp,
            fs ? (int)fs->m_slots[0].m_used : -1,
            srvT ? (int)srvT->m_state : -1,
            srvT ? (unsigned)srvT->m_status : 0u,
            srvT ? (unsigned long long)srvT->m_offset : 0ull,
            srvT ? (unsigned long long)srvT->m_ackOffset : 0ull,
            srvT ? (unsigned long long)srvT->m_totalSize : 0ull,
            srvT ? srvT->m_statusText : "",
            g_qSrvLastValid, g_qSrvLastState, g_qSrvLastTx, g_qSrvLastRx,
            g_qSrvLastErr,
            g_qSrvFileOutcome, g_qSrvFileStatus, g_qSrvFileText,
            cliSock, srvSock, g_qSrvLastSockText, g_qCliLastSockText,
            resetReason);
    fflush(stderr);
    /* 再以动态 FAIL 文案进入门禁摘要：即使门禁只保留 CHECK 行，也能看到
     * 具体终局原因（session gone / unexpected offset / sha256 mismatch …）。 */
    snprintf(desc, sizeof(desc),
             "文件传输失败诊断 %s：client{state=%d status=%u text=\"%s\" "
             "session=%s off=%llu ack=%llu total=%llu err=%llu toWrite=%lld "
             "wp=%d} server{sessions=%d state=%d rx=%llu err=%llu toWrite=%lld "
             "wp=%d slotState=%d slotStatus=%u slotOff=%llu slotText=\"%s\" "
             "srvLast{valid=%d state=%d tx=%llu rx=%llu err=%llu} "
             "srvFile{outcome=%d status=%u text=\"%s\"}} "
             "rd{cli=%s srv=%s lastSrv=%s lastCli=%s reset=\"%s\"}",
             tag,
             t ? (int)t->m_state : -1,
             t ? (unsigned)t->m_status : 0u,
             t ? t->m_statusText : "",
             sess ? "alive" : "gone",
             t ? (unsigned long long)t->m_offset : 0ull,
             t ? (unsigned long long)t->m_ackOffset : 0ull,
             t ? (unsigned long long)t->m_totalSize : 0ull,
             (unsigned long long)cst.m_protocolErrors,
             (long long)cliToWrite,
             (int)cliWp,
             srvCount,
             srvSess ? (int)XLinkSession_state(srvSess) : -1,
             (unsigned long long)sst.m_bytesReceived,
             (unsigned long long)sst.m_protocolErrors,
             (long long)srvToWrite,
             (int)srvWp,
             srvT ? (int)srvT->m_state : -1,
             srvT ? (unsigned)srvT->m_status : 0u,
             srvT ? (unsigned long long)srvT->m_offset : 0ull,
             srvT ? srvT->m_statusText : "",
             g_qSrvLastValid, g_qSrvLastState, g_qSrvLastTx, g_qSrvLastRx,
             g_qSrvLastErr,
             g_qSrvFileOutcome, g_qSrvFileStatus, g_qSrvFileText,
             cliSock, srvSock, g_qSrvLastSockText, g_qCliLastSockText,
             resetReason);
    XLINK_QCHECK(false, desc);
}

/** @brief 删除测试目录（尽力而为；先恢复可写权限，见 XLinkTest.c 说明）。 */
static void xlink_q_file_cleanup(void)
{
    XString* path = XString_create_utf8(XLINK_Q_FILE_DIR);
    XDir* handle;
    XFileStat stat;
    if (!path)
        return;
    if (XDeviceFile_stat(path, &stat) && stat.exists && stat.isFile)
        (void)XDeviceFile_setPermissions(path, (XFilePermissions)0666);
    handle = XDir_create_2(path);
    if (handle) {
        (void)XDir_removeRecursively(handle);
        XClassDelete((XClass*)handle);
    }
    XClassDelete((XClass*)path);
}

/**
 * @brief 拆除一套传输四件套（NULL 安全；顺序沿 XLinkTest.c 端到端用例）。
 * @note  先断客户端链路，再拆文件客户端、文件服务端、客户端，最后关停服务端；
 *        对象建拆的内存对称性正是 churn 项要盯的。
 */
static void xlink_q_file_teardown(XLinkServer* srv, XLinkClient* cli,
                                  XLinkFileServer* fs, XLinkFileClient* fc)
{
    if (cli)
        XLinkClient_disconnectFromServer(cli);
    if (fc) {
        XLinkFileClient_abort(fc, XLinkFileStatus_Aborted, "cleanup");
        XClassDelete((XClass*)fc);
    }
    if (fs) {
        XLinkFileServer_deinit(fs);
        XFree_System(fs);
    }
    if (cli)
        XClassDelete((XClass*)cli);
    if (srv) {
        XLinkServer_close(srv);
        XClassDelete((XClass*)srv);
    }
}

/**
 * @brief 搭一套文件传输「四件套」并完成握手（服务端+文件服务端+客户端+文件客户端）。
 * @details 与 XLinkTest.c 端到端用例同口径：服务端自动端口（0）避免并发冲突；
 *          文件能力必须在连接前声明（握手期协商），否则 File 帧被会话层丢弃；
 *          服务端策略放开双方向与覆盖（测试沙箱内自覆盖写，磁盘占用恒定）。
 * @return 全部成功返回 true；失败时已回收全部半成品并输出 NULL。
 */
static bool xlink_q_file_setup(XLinkServer** outSrv, XLinkClient** outCli,
                               XLinkFileServer** outFs,
                               XLinkFileClient** outFc)
{
    XLinkServer* srv;
    XLinkClient* cli;
    XLinkFileServer* fs;
    XLinkFileClient* fc;
    bool ok;

    srv = XLinkServer_create();
    cli = XLinkClient_create();
    fs = (XLinkFileServer*)XMalloc_System(sizeof(XLinkFileServer));
    fc = XLinkFileClient_create();
    if (!srv || !cli || !fs || !fc) {
        /* 未 init 的 fs 不能 deinit，直接释放；其余走析构 */
        if (fc) XClassDelete((XClass*)fc);
        if (fs) XFree_System(fs);
        if (cli) XClassDelete((XClass*)cli);
        if (srv) XClassDelete((XClass*)srv);
        *outSrv = NULL; *outCli = NULL; *outFs = NULL; *outFc = NULL;
        return false;
    }
    XLinkFileServer_init(fs);
    ok = XLinkFileServer_setRootDir(fs, XLINK_Q_FILE_DIR)
         && XLinkFileServer_setFlags(fs, XLINK_FILESRV_ALLOW_UPLOAD
                                          | XLINK_FILESRV_ALLOW_DOWNLOAD
                                          | XLINK_FILESRV_ALLOW_OVERWRITE);
    if (ok) {
        XLinkFileServer_setMaxFileBytes(fs, 0); /* 沙箱内测试文件不限大小 */
        XLinkServer_setCapability(srv, XLinkCapability_Zlib);
        ok = XLinkFileServer_attach(fs, srv);
        if (ok) {
            int slot;
            /* 服务端终局回调（诊断用）：槽位释放后仍能留住最后一次失败原因。 */
            g_qSrvFileOutcome = 0;
            g_qSrvFileStatus = 0;
            g_qSrvFileText[0] = '\0';
            g_qSrvLastState = -1;
            g_qSrvLastTx = 0;
            g_qSrvLastRx = 0;
            g_qSrvLastErr = 0;
            g_qSrvLastValid = false;
            g_qSrvLastSockText[0] = '\0';
            g_qCliLastSockText[0] = '\0';
            g_qSampleCliClient = cli;
            for (slot = 0; slot < (int)XLINK_FILE_MAX_TRANSFERS; ++slot)
                (void)XLinkFileTransfer_setCallbacks(
                    &fs->m_slots[slot].m_transfer, NULL,
                    xlink_q_srvFileFinished, NULL);
        }
    }
    if (ok)
        ok = XLinkServer_listen(srv, "127.0.0.1", 0);
    if (ok) {
        uint16_t port = XTcpServer_serverPort(XLinkServer_tcpServer_const(srv));
        XLinkClient_setHostPort(cli, "127.0.0.1", port);
        XLinkClient_setCapability(cli, XLinkCapability_Zlib
                                            | XLinkCapability_FileTransfer);
        ok = XLinkClient_connectToServer(cli);
    }
    if (ok) {
        uint32_t waited = 0;
        while (!XLinkClient_isReady(cli) && waited < XLINK_Q_FILE_READY_MS) {
            XCoreApplication_processEvents(XEventLoop_AllEvents);
            XLinkServer_pump(srv, xlink_q_nowMs());
            XThread_msleep(2);
            waited += 2;
        }
        ok = XLinkClient_isReady(cli);
    }
    if (ok)
        ok = XLinkFileClient_attach(fc, cli);
    if (!ok) {
        xlink_q_file_teardown(srv, cli, fs, fc);
        *outSrv = NULL; *outCli = NULL; *outFs = NULL; *outFc = NULL;
        return false;
    }
    *outSrv = srv; *outCli = cli; *outFs = fs; *outFc = fc;
    return true;
}

/**
 * @brief 泵到当前传输终局（或超时）；驱动口径同 XLinkTest.c 端到端用例
 *        （事件循环 + 服务端 pump + 文件客户端 pump；环回 TCP 上客户端会话
 *        由 readyRead 信号驱动，文件引擎须按圈手动泵送）。
 * @return 返回时的传输状态；超时则停在最后一个状态（由调用方判 Done）。
 */
static XLinkFileTransferState xlink_q_file_runTransfer(XLinkServer* srv,
                                                       XLinkFileClient* fc,
                                                       uint32_t budgetMs)
{
    uint32_t waited = 0;
    while (XLinkFileClient_isBusy(fc) && waited < budgetMs) {
        XCoreApplication_processEvents(XEventLoop_AllEvents);
        XLinkServer_pump(srv, xlink_q_nowMs());
        xlink_q_sampleSrvSession(srv);
        xlink_q_sampleCliSession(g_qSampleCliClient);
        XLinkFileClient_pump(fc, xlink_q_nowMs());
        XThread_msleep(2);
        waited += 2;
    }
    xlink_q_sampleSrvSession(srv);
    xlink_q_sampleCliSession(g_qSampleCliClient);
    return XLinkFileClient_state(fc);
}

/**
 * @brief 文件 churn 单轮：建四件套 -> 上传小文件 -> 下载回来 -> 全部拆光。
 * @return 1 = 本轮全部成功；0 = 任一步失败。
 * @note  上传/下载均为覆盖写且路径固定（服务端 churn_up.bin / 本地 dl.bin），
 *        磁盘足迹恒定，不随轮数累积。
 */
static int xlink_q_file_churnRound(void)
{
    XLinkServer* srv = NULL;
    XLinkClient* cli = NULL;
    XLinkFileServer* fs = NULL;
    XLinkFileClient* fc = NULL;
    int pass = xlink_q_file_setup(&srv, &cli, &fs, &fc);

    if (pass)
        pass = XLinkFileClient_upload(fc, XLINK_Q_FILE_DIR "/src.bin",
                                      "churn_up.bin", 1, NULL)
               && xlink_q_file_runTransfer(srv, fc, XLINK_Q_FILE_WAIT_MS)
                      == XLinkFileTransferState_Done;
    if (pass)
        pass = XLinkFileClient_download(fc, "churn_up.bin",
                                        XLINK_Q_FILE_DIR "/dl.bin", 1, NULL)
               && xlink_q_file_runTransfer(srv, fc, XLINK_Q_FILE_WAIT_MS)
                      == XLinkFileTransferState_Done;
    if (!pass)
        xlink_q_file_diag("churn round", srv, fs, cli, fc);
    xlink_q_file_teardown(srv, cli, fs, fc);
    return pass ? 1 : 0;
}

/**
 * @brief 文件传输质量门禁：churn 内存回基线 / 大载荷吞吐宽松下限 / 统计冒烟。
 * @details 走真实环回 TCP + 完整对象栈（XLinkServer/XLinkFileServer/
 *          XLinkClient/XLinkFileClient），与 XLinkTest.c 端到端用例同口径。
 */
static void xlink_qtest_file(void)
{
    XLINK_QSECTION("五、文件传输质量");

    /* 测试目录与 churn 源文件（一次写入多轮复用；必须在启用分配器统计
       之前准备，避免夹具自身的分配污染基线）。 */
    {
        bool dirOk = xlink_q_file_ensureDir();
        XLINK_QCHECK(dirOk, "文件质量测试目录创建成功");
        if (!dirOk)
            return;
    }
    {
        bool srcOk = xlink_q_file_writeFile(XLINK_Q_FILE_DIR "/src.bin",
                                            XLINK_Q_FILE_CHURN_BYTES, 0x3D);
        XLINK_QCHECK(srcOk, "churn 源文件准备成功（16KB）");
        if (!srcOk) {
            xlink_q_file_cleanup();
            return;
        }
    }

    /* --- 5.1 上传/下载反复 churn：对象与会话建拆多轮，在用字节回基线 --- */
    XMemory_setStatisticsEnabled(true);
    {
        int i;
        int pass = 1;
        size_t before;

        /* 暖机一轮：真实套接字与文件引擎首次使用会触发框架懒加载
           （事件分发器基础设施、根目录规范化等一次性分配），消耗掉之后
           再取基线——口径同泄漏分组的服务端 churn 暖机（该处实测暖机前
           基线差 +51544 字节且逐轮完全持平，非泄漏）。 */
        {
            int warm = xlink_q_file_churnRound();
            XLINK_QCHECK(warm, "文件 churn 暖机轮（上传+下载）成功");
        }
        before = XMemory_statistics(XMEMORY_TYPE_SYSTEM).systemBytes;
        for (i = 0; i < XLINK_Q_FILE_CHURN_ROUNDS; i++) {
            if (!xlink_q_file_churnRound()) {
                pass = 0;
                break;
            }
        }
        XLINK_QCHECK(pass, "10 轮文件传输对象/会话建拆（上传+下载）全部成功");
        {
            XMemoryStatistics now = XMemory_statistics(XMEMORY_TYPE_SYSTEM);
            long delta = (long)now.systemBytes - (long)before;
            XPrintf("        [INFO] 文件 churn 循环后在用 %zu 字节（基线 %zu，差 %ld）\n",
                    now.systemBytes, before, delta);
            XLINK_QCHECK(delta <= 0 || delta < 4096,
                         "文件传输对象/会话建拆 churn 无内存泄漏（在用字节回到基线容差内）");
        }
        XMemory_setStatisticsEnabled(false);
    }

    /* --- 5.2 吞吐基准：4MB 上传+下载计时，断言宽松下限 ---
       计时口径：上传发起到下载终局（含两次传输全程与中间收尾）；
       组合字节数 = 2 × 载荷（帧头/ACK 只增不减，对下限判定有利无害）。 */
    {
        XLinkServer* srv = NULL;
        XLinkClient* cli = NULL;
        XLinkFileServer* fs = NULL;
        XLinkFileClient* fc = NULL;
        bool benchOk = xlink_q_file_writeFile(XLINK_Q_FILE_DIR "/bench.bin",
                                              XLINK_Q_FILE_BENCH_BYTES, 0x5A);
        double t0u;
        double t1u;
        double ms;
        double mbps;
        XLinkFileTransferState state;

        XLINK_QCHECK(benchOk, "吞吐基准源文件准备成功（4MB）");
        if (benchOk)
            benchOk = xlink_q_file_setup(&srv, &cli, &fs, &fc);
        XLINK_QCHECK(benchOk, "吞吐基准夹具握手成功（客户端 Ready）");
        if (!benchOk) {
            xlink_q_file_cleanup();
            return;
        }

        t0u = xlink_q_nowUs();
        state = XLinkFileTransferState_Failed;
        if (XLinkFileClient_upload(fc, XLINK_Q_FILE_DIR "/bench.bin",
                                   "bench_up.bin", 1, NULL))
            state = xlink_q_file_runTransfer(srv, fc, XLINK_Q_FILE_WAIT_MS);
        XLINK_QCHECK(state == XLinkFileTransferState_Done,
                     "4MB 上传完成（状态 Done）");
        if (state != XLinkFileTransferState_Done)
            xlink_q_file_diag("4MB upload", srv, fs, cli, fc);
        state = XLinkFileTransferState_Failed;
        if (XLinkFileClient_download(fc, "bench_up.bin",
                                     XLINK_Q_FILE_DIR "/bench_dl.bin", 1, NULL))
            state = xlink_q_file_runTransfer(srv, fc, XLINK_Q_FILE_WAIT_MS);
        t1u = xlink_q_nowUs();
        XLINK_QCHECK(state == XLinkFileTransferState_Done,
                     "4MB 下载完成（状态 Done）");
        if (state != XLinkFileTransferState_Done)
            xlink_q_file_diag("4MB download", srv, fs, cli, fc);

        ms = (t1u > t0u ? (t1u - t0u) : 1.0) / 1000.0;
        mbps = (2.0 * (double)XLINK_Q_FILE_BENCH_BYTES * 8.0 / 1024.0 / 1024.0)
               / (ms / 1000.0);
        XPrintf("        [INFO] 4MB 上传+下载: %.0f ms, 组合吞吐 %.1f Mbps"
                "（宽松下限 %.1f Mbps）\n",
                ms, mbps, XLINK_Q_FILE_MIN_MBPS);
        XLINK_QCHECK(mbps >= XLINK_Q_FILE_MIN_MBPS,
                     "4MB 上传+下载组合吞吐 >= 1 Mbps（宽松下限，防数量级退化）");

        /* --- 5.2b 4MB 内容对账（2026-12-13 停滞根修回归的终局判据） ---
           「状态 Done」只代表引擎收尾；短写余量丢失/读环错位会让收尾看似
           正常而内容少字节。上传落盘与下载落盘都要与源文件整段逐字节对账。 */
        XLINK_QCHECK(xlink_q_file_identical(XLINK_Q_FILE_DIR "/bench.bin",
                                            XLINK_Q_FILE_DIR "/bench_up.bin",
                                            XLINK_Q_FILE_BENCH_BYTES),
                     "4MB 上传后逐字节一致（短写余量未丢）");
        XLINK_QCHECK(xlink_q_file_identical(XLINK_Q_FILE_DIR "/bench.bin",
                                            XLINK_Q_FILE_DIR "/bench_dl.bin",
                                            XLINK_Q_FILE_BENCH_BYTES),
                     "4MB 下载后逐字节一致（8192 批/4120 帧边界无丢字节）");

        /* --- 5.3 会话统计冒烟：传输完成后字节数/帧数落在合理区间 ---
           区间推演（P=4MB，C=协商块大小帧数 ceil(P/chunk)，默认 4096 块
           时 C=1024）：上行 DATA×C + Open/Finish/Hello，下行 ACK×C +
           Open/Finish——引擎当前为每块必回 ACK（见 XLinkFileTransfer.c
           xft_onData），故帧数约 2C；即使未来改为攒批 ACK 也不低于 C。
           字节数：载荷 P 是绝对下限；线上开销 16B 帧头/帧 × 2C 约 64KB，
           上限给 P + P/8 + 64KB 已足够宽。 */
        {
            XLinkSession* sess = cli ? XLinkClient_session(cli) : NULL;
            XLinkFileTransfer* t = fc ? XLinkFileClient_transfer(fc) : NULL;
            uint32_t chunk = t ? t->m_chunkBytes : XLINK_FILE_CHUNK_BYTES;
            uint64_t dataFrames = chunk
                ? ((uint64_t)XLINK_Q_FILE_BENCH_BYTES + chunk - 1) / chunk
                : 0;
            XLinkSessionStats st;
            bool statsOk;

            XMemset(&st, 0, sizeof(st));
            XLINK_QCHECK(sess != NULL, "统计冒烟：客户端会话可访问");
            statsOk = (sess != NULL) && XLinkSession_stats(sess, &st);
            XLINK_QCHECK(statsOk, "统计冒烟：XLinkSession_stats 读取成功");
            XLINK_QCHECK(st.m_bytesSent >= (uint64_t)XLINK_Q_FILE_BENCH_BYTES,
                         "统计冒烟：发送字节 >= 上传载荷");
            XLINK_QCHECK(st.m_bytesSent
                              <= (uint64_t)XLINK_Q_FILE_BENCH_BYTES
                                     + (uint64_t)XLINK_Q_FILE_BENCH_BYTES / 8
                                     + 65536,
                         "统计冒烟：发送字节在载荷+线头容差内");
            XLINK_QCHECK(st.m_bytesReceived
                              >= (uint64_t)XLINK_Q_FILE_BENCH_BYTES,
                         "统计冒烟：接收字节 >= 下载载荷");
            XLINK_QCHECK(st.m_bytesReceived
                              <= (uint64_t)XLINK_Q_FILE_BENCH_BYTES
                                     + (uint64_t)XLINK_Q_FILE_BENCH_BYTES / 8
                                     + 65536,
                         "统计冒烟：接收字节在载荷+线头容差内");
            XLINK_QCHECK(st.m_framesSent >= dataFrames + 16,
                         "统计冒烟：发送帧数 >= 数据块帧数+握手余量");
            XLINK_QCHECK(st.m_framesSent <= 2 * dataFrames + 256,
                         "统计冒烟：发送帧数 <= 2×数据块帧数+余量（无帧风暴）");
            XLINK_QCHECK(st.m_framesReceived >= dataFrames + 8,
                         "统计冒烟：接收帧数 >= 数据块帧数+握手余量");
            XLINK_QCHECK(st.m_framesReceived <= 2 * dataFrames + 256,
                         "统计冒烟：接收帧数 <= 2×数据块帧数+余量");
            XLINK_QCHECK(st.m_protocolErrors == 0,
                         "统计冒烟：全程无协议违例");
        }

        /* --- 5.4 256KB 边界（现场 demo 量级） ---
           量级对齐 XLinkDemo 的 256KB 用例（原症状：status=8 session gone）；
           传输方向 + 内容逐字节对账都锁。批/帧错位的确定性覆盖在四·补
           （ring 层）与 5.5（socket 短写层），本条只锁现场量级端到端。 */
        {
            bool edgeSrc = xlink_q_file_writeFile(
                XLINK_Q_FILE_DIR "/edge.bin", XLINK_Q_FILE_EDGE_BYTES, 0xC3);
            XLinkFileTransferState edgeState = XLinkFileTransferState_Failed;
            uint32_t settle = 0;

            /* Done 与 busy 清零之间有一拍差：先泵到引擎空闲再发起下一笔
               （口径同 XLinkTest.c 的 settle 段）。 */
            while (XLinkFileClient_isBusy(fc) && settle < 2000u) {
                XCoreApplication_processEvents(XEventLoop_AllEvents);
                XLinkServer_pump(srv, xlink_q_nowMs());
                XLinkFileClient_pump(fc, xlink_q_nowMs());
                XThread_msleep(2);
                settle += 2;
            }

            XLINK_QCHECK(edgeSrc, "256KB(+48) 边界源文件准备成功");
            if (edgeSrc
                && XLinkFileClient_upload(fc, XLINK_Q_FILE_DIR "/edge.bin",
                                          "edge_up.bin", 1, NULL))
                edgeState = xlink_q_file_runTransfer(srv, fc,
                                                    XLINK_Q_FILE_WAIT_MS);
            XLINK_QCHECK(edgeState == XLinkFileTransferState_Done,
                         "256KB(+48) 上传完成（状态 Done）");
            if (edgeState != XLinkFileTransferState_Done)
                xlink_q_file_diag("256KB upload", srv, fs, cli, fc);
            XLINK_QCHECK(edgeSrc
                         && xlink_q_file_identical(
                                XLINK_Q_FILE_DIR "/edge.bin",
                                XLINK_Q_FILE_DIR "/edge_up.bin",
                                XLINK_Q_FILE_EDGE_BYTES),
                         "256KB(+48) 上传后逐字节一致（无短写余量丢失）");

            edgeState = XLinkFileTransferState_Failed;
            if (edgeSrc
                && XLinkFileClient_download(fc, "edge_up.bin",
                                            XLINK_Q_FILE_DIR "/edge_dl.bin",
                                            1, NULL))
                edgeState = xlink_q_file_runTransfer(srv, fc,
                                                    XLINK_Q_FILE_WAIT_MS);
            XLINK_QCHECK(edgeState == XLinkFileTransferState_Done,
                         "256KB(+48) 下载完成（状态 Done）");
            if (edgeState != XLinkFileTransferState_Done)
                xlink_q_file_diag("256KB download", srv, fs, cli, fc);
            XLINK_QCHECK(edgeSrc
                         && xlink_q_file_identical(
                                XLINK_Q_FILE_DIR "/edge.bin",
                                XLINK_Q_FILE_DIR "/edge_dl.bin",
                                XLINK_Q_FILE_EDGE_BYTES),
                         "256KB(+48) 下载后逐字节一致（批/帧边界无丢字节）");
        }

        /* --- 5.5 确定性短写回归（驱动器故障注入：SEND 只完成 2048 < 8192） ---
           4MB/5.4 的短写是否发生取决于内核发送缓冲被填满的时序；本段打开
           驱动器测试钩子 `XNET_TEST_SEND_CAP=2048`（仅截 TCP 异步 SEND 的
           提交长度，bufferSize 仍记逻辑长度），使每笔 8192 staging SEND
           **确定性**只完成 2048 ⇒ 必然走「短写余量 → stash → 优先续发」。
           旧实现（finishedBytes 被覆写后 sent<total 恒不成立）会每笔丢
           6144B ⇒ 下列逐字节对账必红；新实现必须逐字节一致。
           （该钩子只在显式设置环境变量时生效，产品默认零影响。） */
        {
            bool capSet = xlink_q_set_env("XNET_TEST_SEND_CAP", "2048");
            XLinkFileTransferState shortState = XLinkFileTransferState_Failed;
            uint32_t settle2 = 0;
            bool shortSrc;

            XLINK_QCHECK(capSet, "短写回归：XNET_TEST_SEND_CAP=2048 已注入");

            /* 等 5.4 的下载引擎真正空闲（Done 与 busy 清零有一拍差）。 */
            while (XLinkFileClient_isBusy(fc) && settle2 < 2000u) {
                XCoreApplication_processEvents(XEventLoop_AllEvents);
                XLinkServer_pump(srv, xlink_q_nowMs());
                XLinkFileClient_pump(fc, xlink_q_nowMs());
                XThread_msleep(2);
                settle2 += 2;
            }

            shortSrc = xlink_q_file_writeFile(XLINK_Q_FILE_DIR "/short.bin",
                                              XLINK_Q_FILE_EDGE_BYTES, 0xE7);
            XLINK_QCHECK(shortSrc, "短写回归源文件准备成功（256KB+48）");
            if (shortSrc
                && XLinkFileClient_upload(fc, XLINK_Q_FILE_DIR "/short.bin",
                                          "short_up.bin", 1, NULL))
                shortState = xlink_q_file_runTransfer(srv, fc,
                                                     XLINK_Q_FILE_WAIT_MS);
            XLINK_QCHECK(shortState == XLinkFileTransferState_Done,
                         "短写回归：上传完成（部分 SEND 被 stash 补齐）");
            if (shortState != XLinkFileTransferState_Done)
                xlink_q_file_diag("short-write upload", srv, fs, cli, fc);
            XLINK_QCHECK(shortSrc
                         && xlink_q_file_identical(
                                XLINK_Q_FILE_DIR "/short.bin",
                                XLINK_Q_FILE_DIR "/short_up.bin",
                                XLINK_Q_FILE_EDGE_BYTES),
                         "短写回归：上传逐字节一致（短写余量未丢）");

            shortState = XLinkFileTransferState_Failed;
            if (shortSrc
                && XLinkFileClient_download(fc, "short_up.bin",
                                            XLINK_Q_FILE_DIR "/short_dl.bin",
                                            1, NULL))
                shortState = xlink_q_file_runTransfer(srv, fc,
                                                     XLINK_Q_FILE_WAIT_MS);
            XLINK_QCHECK(shortState == XLinkFileTransferState_Done,
                         "短写回归：下载完成（部分 SEND 被 stash 补齐）");
            if (shortState != XLinkFileTransferState_Done)
                xlink_q_file_diag("short-write download", srv, fs, cli, fc);
            XLINK_QCHECK(shortSrc
                         && xlink_q_file_identical(
                                XLINK_Q_FILE_DIR "/short.bin",
                                XLINK_Q_FILE_DIR "/short_dl.bin",
                                XLINK_Q_FILE_EDGE_BYTES),
                         "短写回归：下载逐字节一致（短写余量未丢）");

            /* 门禁结束必须清除注入：同一进程后续用例/其它门禁不得继承。 */
            (void)xlink_q_set_env("XNET_TEST_SEND_CAP", NULL);
            XLINK_QCHECK(getenv("XNET_TEST_SEND_CAP") == NULL,
                         "短写回归：故障注入已清除");
        }

        /* --- 5.6 确定性读侧「批次未搬完」回归 ---
           `XNET_TEST_DRAIN_FAIL_ONCE` 让下一批引擎数据搬运 fail-closed 一次
           （不写读环、保留平台批次、禁止 ContinueRead），验证：
           ① 断点/待搬状态不丢字节（bytesAvailable 扣前缀、批次身份）；
           ② 事件层 readyRead 自愈：应用读路径重试 drain 后从断点续搬；
           ③ 清掉注入后整条链路逐字节一致。旧实现（部分写即 ContinueRead）
           会在这里丢掉平台缓冲里的整批/余量，对账必红。 */
        {
            bool drainInjected = xlink_q_set_env("XNET_TEST_DRAIN_FAIL_ONCE",
                                                 "1");
            XLinkFileTransferState drainState = XLinkFileTransferState_Failed;
            uint32_t settle3 = 0;
            bool drainSrc;

            XLINK_QCHECK(drainInjected,
                         "读侧回归：XNET_TEST_DRAIN_FAIL_ONCE=1 已注入");

            while (XLinkFileClient_isBusy(fc) && settle3 < 2000u) {
                XCoreApplication_processEvents(XEventLoop_AllEvents);
                XLinkServer_pump(srv, xlink_q_nowMs());
                XLinkFileClient_pump(fc, xlink_q_nowMs());
                XThread_msleep(2);
                settle3 += 2;
            }

            drainSrc = xlink_q_file_writeFile(XLINK_Q_FILE_DIR "/drain.bin",
                                              XLINK_Q_FILE_EDGE_BYTES, 0x9B);
            XLINK_QCHECK(drainSrc, "读侧回归源文件准备成功（256KB+48）");
            if (drainSrc
                && XLinkFileClient_upload(fc, XLINK_Q_FILE_DIR "/drain.bin",
                                          "drain_up.bin", 1, NULL))
                drainState = xlink_q_file_runTransfer(srv, fc,
                                                     XLINK_Q_FILE_WAIT_MS);
            XLINK_QCHECK(drainState == XLinkFileTransferState_Done,
                         "读侧回归：上传完成（失败批次续搬后收尾）");
            if (drainState != XLinkFileTransferState_Done)
                xlink_q_file_diag("drain-fail upload", srv, fs, cli, fc);
            XLINK_QCHECK(drainSrc
                         && xlink_q_file_identical(
                                XLINK_Q_FILE_DIR "/drain.bin",
                                XLINK_Q_FILE_DIR "/drain_up.bin",
                                XLINK_Q_FILE_EDGE_BYTES),
                         "读侧回归：上传逐字节一致（平台批次未丢）");

            drainState = XLinkFileTransferState_Failed;
            if (drainSrc
                && XLinkFileClient_download(fc, "drain_up.bin",
                                            XLINK_Q_FILE_DIR "/drain_dl.bin",
                                            1, NULL))
                drainState = xlink_q_file_runTransfer(srv, fc,
                                                     XLINK_Q_FILE_WAIT_MS);
            XLINK_QCHECK(drainState == XLinkFileTransferState_Done,
                         "读侧回归：下载完成（失败批次续搬后收尾）");
            if (drainState != XLinkFileTransferState_Done)
                xlink_q_file_diag("drain-fail download", srv, fs, cli, fc);
            XLINK_QCHECK(drainSrc
                         && xlink_q_file_identical(
                                XLINK_Q_FILE_DIR "/drain.bin",
                                XLINK_Q_FILE_DIR "/drain_dl.bin",
                                XLINK_Q_FILE_EDGE_BYTES),
                         "读侧回归：下载逐字节一致（平台批次未丢）");

            /* 注入应已被第一次搬运消费；无论是否命中都在收尾清除。 */
            XLINK_QCHECK(getenv("XNET_TEST_DRAIN_FAIL_ONCE") == NULL,
                         "读侧回归：故障注入已被消费（批次未搬完路径已命中）");
            (void)xlink_q_set_env("XNET_TEST_DRAIN_FAIL_ONCE", NULL);
        }

        /* --- 5.7 确定性「读完成事件被调度层丢弃」回归 ---
           `XNET_TEST_RECV_LOST_ONCE` 在驱动侧模拟：RECV 提交被 io_uring 短提交
           回滚（io_uring_enter 未接纳）——startAsyncRead 已置 readPending，
           但完成永远不会来，读上下文停在 PENDING 哨兵、finishedBytes=0。旧实现此后所有 ContinueRead 都被在飞闸挡回 ⇒
           读链永久停摆（门禁实测 rx 停在最初几帧、tx 全受理、protoErr=0、
           session 仍活）。新实现必须在下一次 ContinueRead 识别陈旧守卫并
           重挂读；本段用完整传输逐字节对账锁住该自愈。 */
        {
            bool eagainInjected = xlink_q_set_env(
                "XNET_TEST_RECV_LOST_ONCE", "1");
            XLinkFileTransferState egState = XLinkFileTransferState_Failed;
            uint32_t settle4 = 0;
            bool egSrc;

            XLINK_QCHECK(eagainInjected,
                         "读提交丢失回归：XNET_TEST_RECV_LOST_ONCE=1 已注入");

            while (XLinkFileClient_isBusy(fc) && settle4 < 2000u) {
                XCoreApplication_processEvents(XEventLoop_AllEvents);
                XLinkServer_pump(srv, xlink_q_nowMs());
                XLinkFileClient_pump(fc, xlink_q_nowMs());
                XThread_msleep(2);
                settle4 += 2;
            }

            egSrc = xlink_q_file_writeFile(XLINK_Q_FILE_DIR "/egain.bin",
                                           XLINK_Q_FILE_EDGE_BYTES, 0xA5);
            XLINK_QCHECK(egSrc, "读提交丢失回归源文件准备成功（256KB+48）");
            if (egSrc
                && XLinkFileClient_upload(fc, XLINK_Q_FILE_DIR "/egain.bin",
                                          "egain_up.bin", 1, NULL))
                egState = xlink_q_file_runTransfer(srv, fc,
                                                  XLINK_Q_FILE_WAIT_MS);
            XLINK_QCHECK(egState == XLinkFileTransferState_Done,
                         "读提交丢失回归：上传完成（提交丢失看门狗自愈后收尾）");
            if (egState != XLinkFileTransferState_Done)
                xlink_q_file_diag("recv-eagain upload", srv, fs, cli, fc);
            XLINK_QCHECK(egSrc
                         && xlink_q_file_identical(
                                XLINK_Q_FILE_DIR "/egain.bin",
                                XLINK_Q_FILE_DIR "/egain_up.bin",
                                XLINK_Q_FILE_EDGE_BYTES),
                         "读提交丢失回归：上传逐字节一致（读链未停摆）");

            egState = XLinkFileTransferState_Failed;
            if (egSrc
                && XLinkFileClient_download(fc, "egain_up.bin",
                                            XLINK_Q_FILE_DIR "/egain_dl.bin",
                                            1, NULL))
                egState = xlink_q_file_runTransfer(srv, fc,
                                                  XLINK_Q_FILE_WAIT_MS);
            XLINK_QCHECK(egState == XLinkFileTransferState_Done,
                         "读提交丢失回归：下载完成（提交丢失看门狗自愈后收尾）");
            if (egState != XLinkFileTransferState_Done)
                xlink_q_file_diag("recv-eagain download", srv, fs, cli, fc);
            XLINK_QCHECK(egSrc
                         && xlink_q_file_identical(
                                XLINK_Q_FILE_DIR "/egain.bin",
                                XLINK_Q_FILE_DIR "/egain_dl.bin",
                                XLINK_Q_FILE_EDGE_BYTES),
                         "读提交丢失回归：下载逐字节一致（读链未停摆）");

            XLINK_QCHECK(getenv("XNET_TEST_RECV_LOST_ONCE") == NULL,
                         "读提交丢失回归：故障注入已被消费（丢弃路径已命中）");
            (void)xlink_q_set_env("XNET_TEST_RECV_LOST_ONCE", NULL);
        }

        /* --- 5.8 确定性「读完成事件被调度层丢弃」回归 ---
           `XNET_TEST_SWALLOW_READ_EVENT_ONCE` 在驱动侧模拟：读完成已落进上下文
           （result/finishedBytes>0），但设备层没收到事件（调度层 0 字节裁决 /
           投递失败把条目丢了）。旧实现：在飞守卫永挂 + socketDrainFinish 探到
           finishedBytes 未清零而置 sticky ⇒ readData 路径的搬运与 ContinueRead
           全被关掉 ⇒ 读链永久停摆（门禁实测 rx 停在最初几帧、tx 全受理、
           protoErr=0，随后 session gone）。新实现：sticky 分支仍给驱动一次
           幂等 ContinueRead（恢复路径可达），驱动侧于停摆阈值后重投读事件；
           本段用完整传输逐字节对账锁住该自愈（未丢/未重）。 */
        {
            bool swallowInjected = xlink_q_set_env(
                "XNET_TEST_SWALLOW_READ_EVENT_ONCE", "1");
            XLinkFileTransferState swState = XLinkFileTransferState_Failed;
            uint32_t settle5 = 0;
            bool swSrc;

            XLINK_QCHECK(swallowInjected,
                         "丢弃事件回归：XNET_TEST_SWALLOW_READ_EVENT_ONCE=1 已注入");

            while (XLinkFileClient_isBusy(fc) && settle5 < 2000u) {
                XCoreApplication_processEvents(XEventLoop_AllEvents);
                XLinkServer_pump(srv, xlink_q_nowMs());
                XLinkFileClient_pump(fc, xlink_q_nowMs());
                XThread_msleep(2);
                settle5 += 2;
            }

            swSrc = xlink_q_file_writeFile(XLINK_Q_FILE_DIR "/swallow.bin",
                                           XLINK_Q_FILE_EDGE_BYTES, 0xB6);
            XLINK_QCHECK(swSrc, "丢弃事件回归源文件准备成功（256KB+48）");
            if (swSrc
                && XLinkFileClient_upload(fc, XLINK_Q_FILE_DIR "/swallow.bin",
                                          "swallow_up.bin", 1, NULL))
                swState = xlink_q_file_runTransfer(srv, fc,
                                                   XLINK_Q_FILE_WAIT_MS);
            XLINK_QCHECK(swState == XLinkFileTransferState_Done,
                         "丢弃事件回归：上传完成（事件重投后自愈）");
            if (swState != XLinkFileTransferState_Done)
                xlink_q_file_diag("swallow upload", srv, fs, cli, fc);
            XLINK_QCHECK(swSrc
                         && xlink_q_file_identical(
                                XLINK_Q_FILE_DIR "/swallow.bin",
                                XLINK_Q_FILE_DIR "/swallow_up.bin",
                                XLINK_Q_FILE_EDGE_BYTES),
                         "丢弃事件回归：上传逐字节一致（事件重投未丢未重）");

            /* 下载方向再注入一次：上传段的首条读事件可能已把注入消费掉。 */
            swallowInjected = xlink_q_set_env(
                "XNET_TEST_SWALLOW_READ_EVENT_ONCE", "1");
            XLINK_QCHECK(swallowInjected,
                         "丢弃事件回归：下载前再次注入成功");
            swState = XLinkFileTransferState_Failed;
            if (swSrc
                && XLinkFileClient_download(fc, "swallow_up.bin",
                                            XLINK_Q_FILE_DIR "/swallow_dl.bin",
                                            1, NULL))
                swState = xlink_q_file_runTransfer(srv, fc,
                                                   XLINK_Q_FILE_WAIT_MS);
            XLINK_QCHECK(swState == XLinkFileTransferState_Done,
                         "丢弃事件回归：下载完成（事件重投后自愈）");
            if (swState != XLinkFileTransferState_Done)
                xlink_q_file_diag("swallow download", srv, fs, cli, fc);
            XLINK_QCHECK(swSrc
                         && xlink_q_file_identical(
                                XLINK_Q_FILE_DIR "/swallow.bin",
                                XLINK_Q_FILE_DIR "/swallow_dl.bin",
                                XLINK_Q_FILE_EDGE_BYTES),
                         "丢弃事件回归：下载逐字节一致（事件重投未丢未重）");

            XLINK_QCHECK(getenv("XNET_TEST_SWALLOW_READ_EVENT_ONCE") == NULL,
                         "丢弃事件回归：故障注入已被消费（事件丢弃路径已命中）");
            (void)xlink_q_set_env("XNET_TEST_SWALLOW_READ_EVENT_ONCE", NULL);
        }

        /* --- 5.9 确定性「io_uring 提交短提交」回归 ---
           `XNET_TEST_SUBMIT_SHORT_ONCE` 让 ioSubmitEntries 回滚 tail 并返回
           false（模拟 io_uring_enter 一字未提交）。旧实现该函数返回 void：
           调用方仍置 readPending/writePending ⇒ 没有在途请求就没有完成事件
           ⇒ 只能等「提交丢失看门狗」超时断链。新实现按受理结果置位，未受理
           时读链由下一次幂等 ContinueRead 重试、写数据留 stash 下一拍重发；
           本段用完整上传/下载逐字节对账锁住该自愈。 */
        {
            bool shortSubmitInjected = xlink_q_set_env(
                "XNET_TEST_SUBMIT_SHORT_ONCE", "1");
            XLinkFileTransferState ssState = XLinkFileTransferState_Failed;
            uint32_t settle6 = 0;
            bool ssSrc;

            XLINK_QCHECK(shortSubmitInjected,
                         "提交短提交回归：XNET_TEST_SUBMIT_SHORT_ONCE=1 已注入");

            while (XLinkFileClient_isBusy(fc) && settle6 < 2000u) {
                XCoreApplication_processEvents(XEventLoop_AllEvents);
                XLinkServer_pump(srv, xlink_q_nowMs());
                XLinkFileClient_pump(fc, xlink_q_nowMs());
                XThread_msleep(2);
                settle6 += 2;
            }

            ssSrc = xlink_q_file_writeFile(XLINK_Q_FILE_DIR "/shortsubmit.bin",
                                           XLINK_Q_FILE_EDGE_BYTES, 0xC7);
            XLINK_QCHECK(ssSrc, "提交短提交回归源文件准备成功（256KB+48）");
            if (ssSrc
                && XLinkFileClient_upload(fc,
                                          XLINK_Q_FILE_DIR "/shortsubmit.bin",
                                          "shortsubmit_up.bin", 1, NULL))
                ssState = xlink_q_file_runTransfer(srv, fc,
                                                  XLINK_Q_FILE_WAIT_MS);
            XLINK_QCHECK(ssState == XLinkFileTransferState_Done,
                         "提交短提交回归：上传完成（未受理不置在飞、重试后收尾）");
            if (ssState != XLinkFileTransferState_Done)
                xlink_q_file_diag("short-submit upload", srv, fs, cli, fc);
            XLINK_QCHECK(ssSrc
                         && xlink_q_file_identical(
                                XLINK_Q_FILE_DIR "/shortsubmit.bin",
                                XLINK_Q_FILE_DIR "/shortsubmit_up.bin",
                                XLINK_Q_FILE_EDGE_BYTES),
                         "提交短提交回归：上传逐字节一致（未丢未重）");

            ssState = XLinkFileTransferState_Failed;
            if (ssSrc
                && XLinkFileClient_download(fc, "shortsubmit_up.bin",
                                            XLINK_Q_FILE_DIR "/shortsubmit_dl.bin",
                                            1, NULL))
                ssState = xlink_q_file_runTransfer(srv, fc,
                                                  XLINK_Q_FILE_WAIT_MS);
            XLINK_QCHECK(ssState == XLinkFileTransferState_Done,
                         "提交短提交回归：下载完成（读链未停摆）");
            if (ssState != XLinkFileTransferState_Done)
                xlink_q_file_diag("short-submit download", srv, fs, cli, fc);
            XLINK_QCHECK(ssSrc
                         && xlink_q_file_identical(
                                XLINK_Q_FILE_DIR "/shortsubmit.bin",
                                XLINK_Q_FILE_DIR "/shortsubmit_dl.bin",
                                XLINK_Q_FILE_EDGE_BYTES),
                         "提交短提交回归：下载逐字节一致（读链未停摆）");

            XLINK_QCHECK(getenv("XNET_TEST_SUBMIT_SHORT_ONCE") == NULL,
                         "提交短提交回归：故障注入已被消费（短提交路径已命中）");
            (void)xlink_q_set_env("XNET_TEST_SUBMIT_SHORT_ONCE", NULL);
        }

        xlink_q_file_teardown(srv, cli, fs, fc);
    }

    xlink_q_file_cleanup();
}

#endif /* XLINK_FILE_ON && XLINK_CLIENT_ON */

/* ========================================================================== */
/*                        入口                                               */
/* ========================================================================== */

/**
 * @brief 运行全部 XLink 质量门禁（泄漏 / 性能 / 边界对抗 / 文件传输）。
 * @return 失败计数（0 表示全部通过）。
 */
int XLinkQualityTest_run(void)
{
    XPrintf("========== XLink 质量门禁（泄漏/性能/边界）开始 ==========\n");
    g_qPassed = 0;
    g_qFailed = 0;

    /* 【计时精度回归锁】本门禁的耗时候选（4MB 文件传输、churn 轮次）都以
       XLINK_Q_FILE_WAIT_MS 这类「毫秒预算」为准；而 Windows 默认系统定时器
       粒度 15.625ms 会把每次 Sleep(2) 放大成 15.4ms，使预算实际只兑现约
       1/7.7 的轮次 —— 传输本身正确也会被判「跑不完」。这不是环境噪声，
       而是框架必须兜住的共性问题（XSystem 域的计时精度能力）。
       这里显式断言「精度已生效」，任何回退都会在门禁最前面直接报出来，
       而不是伪装成吞吐不足去误导排查方向。 */
    {
        uint32_t precisionRequests = 0;
        double actualMs = 0.0;
        bool held = XSystem_timerPrecision(&precisionRequests, &actualMs);
        XLINK_QCHECK(held, "计时精度：框架已持有 1ms 级计时精度");
        XLINK_QCHECK(precisionRequests > 0u,
                     "计时精度：请求计数非零（引用计数已建立）");
#if defined(_WIN32)
        XLINK_QCHECK(actualMs > 0.0 && actualMs <= 2.0,
                     "计时精度：平台实际粒度 <= 2ms（非 15.6ms 默认值）");
#else
        XLINK_QCHECK(actualMs > 0.0,
                     "计时精度：平台回报实际粒度（非 0）");
#endif
    }

    xlink_qtest_leak();
    xlink_qtest_performance();
    xlink_qtest_throughput();
    xlink_qtest_boundary();
    xlink_qtest_ring_boundary();
#if XLINK_FILE_ON && XLINK_CLIENT_ON
    xlink_qtest_file();
#endif

    XPrintf("\n========== XLink 质量门禁完成: %d 通过, %d 失败 ==========\n",
            g_qPassed, g_qFailed);
    /* 汇总同时走 stderr（理由同 XLINK_QCHECK 处注）。 */
    fprintf(stderr,
            "========== XLink 质量门禁完成: %d 通过, %d 失败 ==========\n",
            g_qPassed, g_qFailed);
    fflush(stderr);
    return g_qFailed;
}

/**
 * @brief 质量门禁菜单动作（Test 菜单入口）。
 */
void XLinkQualityTest(void)
{
    (void)XLinkQualityTest_run();
}
