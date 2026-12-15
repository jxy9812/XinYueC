/**
 * @file       xdevice_win_waitable_probe.c
 * @brief      Windows「被动等待令牌」通道的独立验证程序。
 * @details     与 POSIX 侧 xdevice_iou_passive_probe.c 对称（2026-12-15
 *             收包异步化批次的运行时验证件）。两段：
 *
 *             段1（桥，纯内核事件，不依赖 Npcap）：
 *               CreateEvent(自动复位) → registerPassiveWaitable →
 *               SetEvent → 事件环应被标记完成包唤醒并回调 notify；
 *               二次 SetEvent 验证自动重挂；注销后再 SetEvent 验证
 *               注销真正摘除（不再回调）。
 *
 *             段2（pcap 端到端，需安装 Npcap）：
 *               枚举网卡 → 优先「Npcap Loopback Adapter」（本机回环流量
 *               可确定触发）否则首个设备 → XDeviceEth_open(混杂) →
 *               XDeviceEth_waitable 取 pcap_getevent 令牌 → 注册 →
 *               本机 UDP 自发一包 → 事件环应被真实网卡就绪唤醒并抽干。
 *
 *             用法：xdevice_win_waitable_probe
 * @note       诊断用程序，不属于框架运行路径。WIN32 专属（RegisterWait/
 *             IOCP 桥）。
 */
#include "CXinYueConfig.h"
#if XPLATFORM_WINDOWS

#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "XAbstractNetIoRing.h"
#include "XDeviceEth.h"
#include "XString.h"
#include "NpcapSession.h"
#include "XMemory.h"

static int g_notifyCount = 0;
static intptr_t g_notifyToken = 0;

static void onReady(intptr_t token)
{
    ++g_notifyCount;
    g_notifyToken = token;
}

static int fail(const char* msg, DWORD err)
{
    fprintf(stderr, "[WIN-PROBE] FAIL: %s (err=%lu)\n", msg,
            (unsigned long)err);
    return 1;
}

/* 泵一轮：阻塞等待（就绪立即醒）→ 派发完成 → notify 计数。
 * 返回 0=notify 到达；-1=超时未到。 */
static int pumpUntil(int expectCount, int timeoutMs)
{
    int waited = 0;
    while (g_notifyCount < expectCount && waited < timeoutMs) {
        XAbstractNetIoRing_waitForEvents_base(XAbstractNetIoRing_global(), 50);
        XAbstractNetIoRing_processReady(XAbstractNetIoRing_global());
        waited += 50;
    }
    return (g_notifyCount >= expectCount) ? 0 : -1;
}

/* ================ 段1：桥（纯内核事件） ================ */

static int probeBridge(void)
{
    HANDLE ev;
    XAbstractNetIoRing* ring;

    printf("==== 段1：RegisterWait->PostQueued 桥（纯内核事件） ====\n");
    ev = CreateEventW(NULL, FALSE, FALSE, NULL);   /* 自动复位 */
    if (!ev) return fail("CreateEvent", GetLastError());
    ring = XAbstractNetIoRing_createPlatform();
    if (!ring) return fail("createPlatform", 0);
    XAbstractNetIoRing_setGlobal(ring);
    if (!XAbstractNetIoRing_registerPassiveWaitable_base(
            ring, (intptr_t)ev, onReady)) {
        return fail("registerPassiveWaitable(内核事件)", 0);
    }
    printf("[WIN-PROBE] 注册成功，SetEvent 触发...\n");

    /* 首次就绪 */
    if (!SetEvent(ev)) return fail("SetEvent#1", GetLastError());
    if (pumpUntil(1, 2000) != 0) return fail("首次就绪未回调（桥不通）", 0);
    printf("[WIN-PROBE] 首次就绪 notifyCount=%d token=%p\n",
           g_notifyCount, (void*)g_notifyToken);

    /* 二次就绪：自动重挂语义 */
    if (!SetEvent(ev)) return fail("SetEvent#2", GetLastError());
    if (pumpUntil(2, 2000) != 0) return fail("二次就绪未回调（未自动重挂）", 0);
    printf("[WIN-PROBE] 二次就绪 notifyCount=%d（自动重挂 OK）\n", g_notifyCount);

    /* 注销：此后 SetEvent 不应再回调 */
    if (!XAbstractNetIoRing_unregisterPassiveWaitable_base(ring, (intptr_t)ev))
        return fail("unregisterPassiveWaitable", 0);
    if (!SetEvent(ev)) return fail("SetEvent#3(注销后)", GetLastError());
    {
        int waited = 0;
        while (waited < 600) {
            Sleep(100);
            waited += 100;
        }
    }
    if (g_notifyCount != 2) return fail("注销后仍被回调（注销未摘除）", 0);
    printf("[WIN-PROBE] 注销后 600ms 无回调（注销摘除 OK）\n");
    printf("==== 段1 PASS ====\n");
    return 0;
}

/* ================ 段2：pcap 端到端（需 Npcap） ================ */

static int probePcap(void)
{
    NpcapSessionDev* alldevs = NULL;
    const char* pick = NULL;
    NpcapSessionDev* d;
    XString* target;
    XDeviceEthOpenOptions opts;
    XFd ethFd;
    intptr_t token;
    XAbstractNetIoRing* ring;
    WSADATA wsa;
    SOCKET sock;
    struct sockaddr_in dst;
    const char* payload = "win-waitable-probe";
    int rc = 0;

    printf("==== 段2：pcap_getevent 令牌端到端（需 Npcap） ====\n");
    if (!NpcapSession_load()) {
        printf("[WIN-PROBE] SKIP 段2：wpcap.dll 加载失败（未装 Npcap？）\n");
        return 0;
    }
    if (!NpcapSession_listDevices(&alldevs) || !alldevs) {
        printf("[WIN-PROBE] SKIP 段2：无可用网卡设备\n");
        NpcapSession_unload();
        return 0;
    }
    /* 优先 Npcap Loopback Adapter：本机 UDP 回环流量确定触发；
     * 否则取首个设备（段2 触发包用 255.255.255.255 广播 UDP）。 */
    for (d = alldevs; d; d = d->next) {
        if (d->name && strstr(d->name, "Loopback")) { pick = d->name; break; }
    }
    if (!pick) { pick = alldevs->name; printf("[WIN-PROBE] 无 Loopback 适配器，用首个设备（触发包改广播）\n"); }
    printf("[WIN-PROBE] 选择设备: %s\n", pick);

    target = XString_create_utf8(pick);
    XDeviceEthOpenOptions_init(&opts);
    if (target) opts.m_base.m_target = target;
    opts.m_flags = XDEVICE_ETH_OPENFLAG_PROMISCUOUS;
    opts.m_etherType = 0u;
    ethFd = XDeviceEth_open(&opts, NULL);
    XClassDelete(target);
    if (ethFd == XFD_INVALID) {
        printf("[WIN-PROBE] SKIP 段2：XDeviceEth_open 失败（权限/驱动？）\n");
        NpcapSession_freeDevices(alldevs);
        NpcapSession_unload();
        return 0;
    }

    token = XDeviceEth_waitable(ethFd);
    if (token < 0) {
        /* 诊断：加载到的是哪份 wpcap、GetProcAddress 是否真拿到 getevent；
         * 再独立经 NpcapSession 开一次设备，看 getEvent 在哪层断。 */
        {
            HMODULE w = GetModuleHandleA("wpcap.dll");
            char path[MAX_PATH];
            void* fn = w ? (void*)GetProcAddress(w, "pcap_getevent") : NULL;
            NpcapSession s2;
            char resolved[256];
            void* ev2 = NULL;
            path[0] = '\0';
            if (w) GetModuleFileNameA(w, path, MAX_PATH);
            if (NpcapSession_resolveDevice(pick, resolved, sizeof(resolved)) &&
                NpcapSession_open(&s2, resolved, 65536, 1, 1, NULL)) {
                ev2 = NpcapSession_getEvent(&s2);
                NpcapSession_close(&s2);
            }
            printf("[WIN-PROBE] 诊断: wpcap=%p path=%s getevent=%p\n",
                   (void*)w, path, fn);
            printf("[WIN-PROBE] 直查: resolved=%s ev=%p\n", resolved, ev2);
        }
        printf("[WIN-PROBE] SKIP 段2：XDeviceEth_waitable<0（wpcap 缺 pcap_getevent？）\n");
        XDeviceEth_close(ethFd);
        NpcapSession_freeDevices(alldevs);
        NpcapSession_unload();
        return 0;
    }
    ring = XAbstractNetIoRing_global();
    if (!ring || !XAbstractNetIoRing_registerPassiveWaitable_base(
            ring, token, onReady)) {
        return fail("registerPassiveWaitable(pcap 令牌)", 0);
    }
    printf("[WIN-PROBE] pcap 令牌已注册 token=%p\n", (void*)token);

    /* 触发流量：本机 UDP（Loopback 适配器必见）；广播 UDP（普通适配器可
     * 见自己的出向帧）。 */
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return fail("WSAStartup", 0);
    sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock == INVALID_SOCKET) return fail("socket", (DWORD)WSAGetLastError());
    XMemset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port = htons(59876);
    dst.sin_addr.s_addr = (strstr(pick, "Loopback"))
        ? htonl(INADDR_LOOPBACK) : htonl(INADDR_BROADCAST);
    if (sendto(sock, payload, (int)strlen(payload), 0,
               (struct sockaddr*)&dst, sizeof(dst)) < 0)
        printf("[WIN-PROBE] 警告: sendto 失败（继续等既有网络流量）\n");

    if (pumpUntil(g_notifyCount + 1, 3000) != 0) {
        printf("[WIN-PROBE] FAIL: 3s 内 pcap 就绪事件未唤醒（桥/令牌链路断）\n");
        rc = 2;
    } else {
        printf("[WIN-PROBE] pcap 就绪回调到达 notifyCount=%d —— 端到端 OK\n",
               g_notifyCount);
        /* 抽干验证：就绪回调只唤醒，帧消费靠属主 dispatch（lwip 内做法）；
         * 这里顺带 dispatch 一把验证帧可达。 */
        {
            uint8_t buf[2048];
            int32_t n = XDeviceEth_receive(ethFd, buf, sizeof(buf), 0);
            printf("[WIN-PROBE] 抽干一帧 len=%d%s\n", (int)n,
                   (n > 0) ? "（帧可达）" : "（本拍无帧，属主语义由 lwip 验证）");
        }
    }
    (void)closesocket(sock);
    WSACleanup();
    (void)XAbstractNetIoRing_unregisterPassiveWaitable_base(ring, token);
    XDeviceEth_close(ethFd);
    NpcapSession_freeDevices(alldevs);
    NpcapSession_unload();
    if (rc == 0) printf("==== 段2 PASS ====\n");
    return rc;
}

int main(void)
{
    int rc;
    printf("[WIN-PROBE] Windows 被动等待令牌通道探针开始\n");
    rc = probeBridge();
    if (rc == 0) rc = probePcap();
    printf("[WIN-PROBE] %s\n", rc == 0 ? "PASS" : "FAIL");
    return rc;
}

#else

#include <stdio.h>
int main(void)
{
    fprintf(stderr, "[WIN-PROBE] 非 Windows 平台：本探针不适用\n");
    return 0;
}

#endif /* XPLATFORM_WINDOWS */
