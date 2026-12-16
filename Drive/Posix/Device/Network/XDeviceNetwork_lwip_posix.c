/**
 * @file XDeviceNetwork_lwip_posix.c
 * @brief lwIP Linux 平台 TAP 虚拟网卡实现（数据面统一走 XDeviceEth）
 *
 * 对标 Windows XDeviceNetwork_lwip_win32.c（Npcap 虚拟网卡实现）。
 *
 * 核心功能：
 *   1. 经 XDeviceEth（kind=TAP：/dev/net/tun + TUNSETIFF IFF_TAP|IFF_NO_PI）
 *      打开 TAP 虚拟网卡——收发与 L2 会话统一走 XDeviceEth 门面（与
 *      EtherCAT 主站同层、同一平台后端）
 *   2. 创建回环网卡 lo0 (127.0.0.1)
 *   3. 为每个 TAP 创建 lwIP netif
 *   4. 对可发送数据包的网卡启用 DHCP 客户端
 *   5. 使用 XRandomGenerator 生成随机 MAC 地址（lwIP 侧 ARP 应答用）
 *
 * 依赖内核 TUN/TAP 驱动（CONFIG_TUN）；TAP 口不存在时由 TUNSETIFF 创建
 * （需 root/CAP_NET_ADMIN）。仅 Linux——utun/BSD 分支随数据面统一退役
 * （XDeviceEth posix 后端只覆盖 Linux）。旧的 LWIP_USE_PHYSICAL（libpcap
 * 直连物理网卡）模式已退役（2026-12-15）：Linux 物理网卡如需 lwIP 直连，
 * 用 XDeviceEth kind=PACKET + 混杂（AF_PACKET），不再引入 libpcap 依赖。
 */

#if defined(__linux__)

#include "XNetwork_config.h"
#if defined(XNETWORK_USE_LWIP)

/* ================================================================
 * 系统头文件
 * ================================================================ */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <net/if.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "XDeviceNetwork.h"
#include "XDeviceEth.h"
#if defined(XAbstractNetIoRing_ON) && XAbstractNetIoRing_ON
#include "XAbstractNetIoRing.h"
#endif

/* 仅供 lwIP 平台网卡实现使用；不暴露到 XDeviceNetwork 公共头。 */
struct netif* XDeviceNetworkLwip_platform_init(void);
void XDeviceNetworkLwip_platform_deinit(void);
struct netif* XDeviceNetworkLwip_defaultNetif(void);
void XDeviceNetworkLwip_setDefaultNetif(struct netif* netif);
void XDeviceNetworkLwip_pollPcap(void);
#include "XMemory.h"
#include "XThread.h"
#include "XPrintf.h"
#include "XRandomGenerator.h"
#include "lwip/netif.h"

#ifndef NETIF_FLAG_LOOPBACK
#define NETIF_FLAG_LOOPBACK 0x200
#endif
#include "lwip/ip_addr.h"
#include "lwip/init.h"
#include "lwip/timeouts.h"
#include "lwip/err.h"
#include "lwip/etharp.h"
#include "lwip/dhcp.h"
#include "lwip/dns.h"
#include "lwip/tcpip.h"
#include "lwip/pbuf.h"
#include "netif/ethernet.h"

/* Netif input function */
#if NO_SYS
#define XNETIF_INPUT_FN  ethernet_input
#else
#define XNETIF_INPUT_FN  tcpip_input
#endif

/* ================================================================
 * 网络适配方式
 *
 * 选择一种模式（取消注释即可）：
 *   - LWIP_USE_DHCP:        DHCP 模式（默认），使用主机预先创建的 TAP 设备 + dnsmasq
 *   - LWIP_USE_STATIC_IP:   静态 IP 模式，自动创建 TAP 设备（显式命名 tap0..tap3）
 *
 * 数据面统一经 XDeviceEth（kind=TAP，/dev/net/tun + IFF_TAP|IFF_NO_PI）。
 * 旧的 LWIP_USE_PHYSICAL（libpcap 直连物理网卡）模式已退役（2026-12-15）：
 * 物理网卡直连用 XDeviceEth kind=PACKET + 混杂（AF_PACKET），不再引入
 * libpcap 依赖。
 *
 * 注意：两种模式只能启用一种，同时启用多个或都不启用会触发编译错误。
 * ================================================================ */
#define LWIP_USE_DHCP
//#define LWIP_USE_STATIC_IP

/* 互斥检查：确保且仅启用一种模式 */
#if defined(LWIP_USE_DHCP) && defined(LWIP_USE_STATIC_IP)
#error "XDeviceNetwork_lwip_posix: 不能同时启用 LWIP_USE_DHCP 和 LWIP_USE_STATIC_IP"
#endif
#if !defined(LWIP_USE_DHCP) && !defined(LWIP_USE_STATIC_IP)
#error "XDeviceNetwork_lwip_posix: 必须启用 LWIP_USE_DHCP 或 LWIP_USE_STATIC_IP 中的一种"
#endif

/* ================================================================
 * 静态 IP 配置（仅 LWIP_USE_STATIC_IP 模式使用）
 * ================================================================ */
#ifdef LWIP_USE_STATIC_IP
#define LWIP_STATIC_IP_ADDR    PP_HTONL(LWIP_MAKEU32(192,168,200,2))
#define LWIP_STATIC_MASK_ADDR  PP_HTONL(LWIP_MAKEU32(255,255,255,0))
#define LWIP_STATIC_GW_ADDR    PP_HTONL(LWIP_MAKEU32(192,168,200,1))
#endif

/* ================================================================
 * DHCP 配置（仅 LWIP_USE_DHCP 模式使用）
 * ================================================================ */
#ifdef LWIP_USE_DHCP
/* 主机预先创建的 TAP 设备名称（需在运行程序前创建并配置好 IP） */
#define LWIP_TAP_DEVICE_NAME   "lwip0"
#endif

#define TAP_MAX_ADAPTERS    8
#define TAP_MTU             1500

/* ================================================================
 * TAP 上下文
 * ================================================================ */

typedef struct tap_ctx_t {
    struct netif* netif;         /* lwIP 网络接口 */
    XFd           fd;            /* 统一 L2 帧口（XDeviceEth，kind=TAP） */
    char          if_name[IFNAMSIZ]; /* 接口名称 (tap0, tap1, ...) */
    char          winDesc[64];   /* 描述字符串 */
    bool          canSend;       /* 是否可以发送数据包 */
    bool          dhcpEnabled;   /* 是否已启用 DHCP */
    uint32_t      dhcpStartTime; /* DHCP 启动时间 */
    int           index;         /* 上下文索引 */
    int           m_isPacket;    /* 1 = AF_PACKET 绑真实网口（deinit **不得**
                                     tap_delete——会删掉用户的真实网卡！）
                                     [PACKET 形态 2026-12-16] */
    /* [被动等待通道 2026-12-15 posix 补齐] 与 win32 Npcap 同款：惰性注册
     * 就绪事件到事件环，收包由 notify 驱动；pollPcap 保留兜底抽干。 */
    intptr_t      waitToken;     /* XDeviceEth_waitable 返回的令牌（posix=裸 fd） */
    int           waitRegistered;/* 1 = 已注册（幂等：重复注册不再登记） */
    int           waitFailed;    /* 1 = 确定失败（永久回落轮询，不再重试） */
} tap_ctx_t;

/* ================================================================
 * 全局状态
 * ================================================================ */

static tap_ctx_t  g_tapCtxs[TAP_MAX_ADAPTERS];
static int        g_tapCtxCount = 0;
static bool       g_dhcpStarted = false;
static struct     netif* g_loopbackNetif = NULL;
static struct netif* g_defaultLwipNetif = NULL;

/* ================================================================
 * 前方声明
 * ================================================================ */

static err_t tap_if_init(struct netif* netif);
static err_t tap_link_output(struct netif* netif, struct pbuf* p);
static void   gen_lwip_mac(uint8_t* mac);

/* ================================================================
 * 辅助函数
 * ================================================================ */

/**
 * @brief 生成随机 MAC 地址
 * 使用本地管理的单播地址（bit1=1, bit0=0），避免与真实网卡 MAC 冲突。
 */
static void gen_lwip_mac(uint8_t* mac)
{
    /* 安全随机数填充（对齐 win32 版；此前误用单例指针截断——六字节全同）。 */
    XRandomGenerator_fillSecure(mac, 6);
    mac[0] = (uint8_t)((mac[0] & 0xFE) | 0x02);
}

/* ================================================================
 * 主机侧 TAP 环境策略（IP/UP 配置；帧收发已统一走 XDeviceEth，见
 * platform_init 的 XDeviceEth_open——tap_create 不再存在）
 * ================================================================ */

static void tap_set_iface_addr(const char* ifName, const char* ipStr, const char* maskStr)
{
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) return;

    struct ifreq ifr;
    struct sockaddr_in* addr;

    XMemset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, ifName, IFNAMSIZ - 1);
    addr = (struct sockaddr_in*)&ifr.ifr_addr;
    addr->sin_family = AF_INET;
    inet_pton(AF_INET, ipStr, &addr->sin_addr);
    ioctl(sock, SIOCSIFADDR, &ifr);

    XMemset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, ifName, IFNAMSIZ - 1);
    addr = (struct sockaddr_in*)&ifr.ifr_netmask;
    addr->sin_family = AF_INET;
    inet_pton(AF_INET, maskStr, &addr->sin_addr);
    ioctl(sock, SIOCSIFNETMASK, &ifr);

    XMemset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, ifName, IFNAMSIZ - 1);
    ioctl(sock, SIOCGIFFLAGS, &ifr);
    ifr.ifr_flags |= IFF_UP | IFF_RUNNING;
    ioctl(sock, SIOCSIFFLAGS, &ifr);

    close(sock);
}

static void tap_delete(const char* ifName)
{
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) return;

    struct ifreq ifr;
    XMemset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, ifName, IFNAMSIZ - 1);
    ioctl(sock, SIOCGIFFLAGS, &ifr);
    ifr.ifr_flags &= ~(IFF_UP | IFF_RUNNING);
    ioctl(sock, SIOCSIFFLAGS, &ifr);

    XMemset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, ifName, IFNAMSIZ - 1);
    struct sockaddr_in* addr = (struct sockaddr_in*)&ifr.ifr_addr;
    addr->sin_family = AF_INET;
    addr->sin_addr.s_addr = INADDR_ANY;
    ioctl(sock, SIOCSIFADDR, &ifr);

    close(sock);
}

/* ================================================================
 * 测试发送能力
 * ================================================================ */

static bool test_tap_send(XFd fd)
{
    if (fd == XFD_INVALID) return false;

    uint8_t testFrame[60];
    XMemset(testFrame, 0, sizeof(testFrame));
    XMemset(testFrame, 0xFF, 6);           /* 目标 MAC：广播 */
    gen_lwip_mac(testFrame + 6);          /* 源 MAC：随机 */
    testFrame[12] = 0x08;                 /* 以太网类型：IPv4 */
    testFrame[13] = 0x00;

    if (!XDeviceEth_send(fd, testFrame, sizeof(testFrame), 0)) {
        LWIP_DBG("[TAP] 发送测试失败\n");
        return false;
    }
    LWIP_DBG("[TAP] 发送测试成功: 写入 %u 字节\n", (unsigned)sizeof(testFrame));
    return true;
}

/* ================================================================
 * lwIP 网卡回调
 * ================================================================ */

static err_t tap_if_init(struct netif* netif)
{
    netif->name[0] = 't';
    netif->name[1] = 'a';

    gen_lwip_mac(netif->hwaddr);
    netif->hwaddr_len = 6;

    netif->mtu = TAP_MTU;
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;
    netif->output = etharp_output;
    netif->linkoutput = tap_link_output;
    netif->state = NULL;

    LWIP_DBG("[TAP] 网卡初始化: %c%c%d MAC=%02X:%02X:%02X:%02X:%02X:%02X\n",
             netif->name[0], netif->name[1], netif->num,
             netif->hwaddr[0], netif->hwaddr[1], netif->hwaddr[2],
             netif->hwaddr[3], netif->hwaddr[4], netif->hwaddr[5]);
    return ERR_OK;
}

static err_t tap_link_output(struct netif* netif, struct pbuf* p)
{
    tap_ctx_t* ctx = NULL;
    for (int i = 0; i < g_tapCtxCount; i++) {
        if (g_tapCtxs[i].netif == netif) {
            ctx = &g_tapCtxs[i];
            break;
        }
    }
    if (!ctx || ctx->fd == XFD_INVALID) return ERR_IF;

    /* A TAP write is one complete Ethernet frame.  pbuf chains commonly
     * split link/IP/TCP headers and payload; writing every segment separately
     * turns them into malformed packets on the host side. */
    uint8_t frame[TAP_MTU + 18];
    if (p->tot_len == 0 || p->tot_len > sizeof(frame)) return ERR_BUF;
    if (pbuf_copy_partial(p, frame, p->tot_len, 0) != p->tot_len) return ERR_BUF;

    /* 统一 L2 发送（非阻塞；队列满等失败统一按 ERR_IF 回，lwIP 重传兜底）。 */
    if (!XDeviceEth_send(ctx->fd, frame, (uint32_t)p->tot_len, 0)) return ERR_IF;
    return ERR_OK;
}

/* dispatchBatch 逐帧回调：帧 -> pbuf -> netif。TAP 无需软 MAC 过滤：
 * 读到的即主机写入本口的帧（无回环、无混杂问题）。 */
static void tapif_input_callback(void* user, const uint8_t* data, uint32_t len)
{
    tap_ctx_t* ctx = (tap_ctx_t*)user;
    struct pbuf* p;

    if (!ctx || !ctx->netif || !data || len < 14u) return;
    p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
    if (!p) return;
    if (pbuf_take(p, data, (u16_t)len) == ERR_OK) {
        if (ctx->netif->input(p, ctx->netif) != ERR_OK) {
            pbuf_free(p);
        }
    } else {
        pbuf_free(p);
    }
}

#if !LWIP_HAVE_LOOPIF
static err_t loop_if_init(struct netif* netif)
{
    netif->name[0] = 'l';
    netif->name[1] = 'o';
    netif->mtu = 65536;
    netif->flags = NETIF_FLAG_UP | NETIF_FLAG_LOOPBACK | NETIF_FLAG_LINK_UP;
    netif->output = etharp_output;
    netif->linkoutput = NULL;
    return ERR_OK;
}
#endif

static void tap_status_callback(struct netif* netif)
{
    LWIP_DBG("[网卡] 状态变更: %c%c%d up=%d link=%d\n",
             netif->name[0], netif->name[1], netif->num,
             netif_is_up(netif), netif_is_link_up(netif));
}

/* ================================================================
 * 平台初始化
 * ================================================================ */

struct netif* XDeviceNetworkLwip_platform_init(void)
{
    LWIP_DBG("[平台初始化] 开始...\n");

    g_tapCtxCount = 0;
    XMemset(g_tapCtxs, 0, sizeof(g_tapCtxs));

    /* lwIP already creates its own loopback interface when LWIP_HAVE_LOOPIF
     * is enabled.  Do not register a second one or promote it to the default
     * route: an unavailable TAP must fail routing cleanly, not emit Ethernet
     * frames with a zero-length MAC address through loopback. */
#if !LWIP_HAVE_LOOPIF
    /* 第一步：创建回环网卡 */
    {
        struct netif* lnif = (struct netif*)XMalloc_System(sizeof(struct netif));
        if (lnif) {
            XMemset(lnif, 0, sizeof(struct netif));
            ip4_addr_t ipaddr, netmask, gw;
            IP4_ADDR(&gw, 127, 0, 0, 1);
            IP4_ADDR(&ipaddr, 127, 0, 0, 1);
            IP4_ADDR(&netmask, 255, 0, 0, 0);
            struct netif* result = netif_add(lnif, &ipaddr, &netmask, &gw, NULL,
                                             loop_if_init, XNETIF_INPUT_FN);
            if (result) {
                netif_set_up(result);
                netif_set_link_up(result);
                netif_set_default(result);
                g_loopbackNetif = result;
                g_defaultLwipNetif = result;
                XDeviceNetworkLwip_setDefaultNetif(result);
                LWIP_DBG("[回环] 创建回环网卡: %c%c%d\n",
                         result->name[0], result->name[1], result->num);
            } else {
                XFree_System(lnif);
            }
        }
    }
#endif

    /* 第二步：经 XDeviceEth（kind=TAP）打开 TAP 虚拟网卡。
     * 口不存在时 TUNSETIFF 创建（需 root/CAP_NET_ADMIN）；DHCP 模式用主机
     * 预建口（lwip0），静态模式显式命名 tap0..tapN（已附着的口 open 失败，
     * 直接换下一个名字）。 */
    int tapCount = 0;
    /* [缺省形态 2026-12-16 用户定案：Linux 上 lwip 缺省走 PACKET 真网卡，
     * win32 Npcap 同款架构] 形态选择四级：
     *   ① 环境变量 XNETWORK_LWIP_DEV=<网口名> → 绑指定网口（PACKET）；
     *   ② 未设置 → getifaddrs 枚举：取首个 UP/RUNNING、有 IPv4、非 lo
     *      的口（桌面/板端即 ens33/eth0）；
     *   ③ XNETWORK_LWIP_TAP=1 → 强制 TAP（沙箱/无网卡环境显式要求）；
     *   ④ 枚举不到可用口 → 回落 TAP（容器/沙箱兜底，行为与旧版一致）。 */
    const char* packetDev = getenv("XNETWORK_LWIP_DEV");
    const char* tapEnv = getenv("XNETWORK_LWIP_TAP");
    int forceTap = (tapEnv != NULL && tapEnv[0] == '1');
    char autoDev[IFNAMSIZ];
    autoDev[0] = '\0';
    if (!packetDev && !forceTap) {
        /* 枚举：首个 UP/RUNNING、有 IPv4、非 lo 的网口（getifaddrs 顺序即
         * 内核序，桌面/板端首口即默认口）。 */
        struct ifaddrs* ifa = NULL;
        if (getifaddrs(&ifa) == 0) {
            struct ifaddrs* it;
            for (it = ifa; it != NULL; it = it->ifa_next) {
                if (!it->ifa_name || !it->ifa_addr) continue;
                if (it->ifa_addr->sa_family != AF_INET) continue;
                if (strncmp(it->ifa_name, "lo", 2) == 0) continue;
                if ((it->ifa_flags & IFF_UP) == 0u ||
                    (it->ifa_flags & IFF_RUNNING) == 0u) continue;
                snprintf(autoDev, sizeof(autoDev), "%s", it->ifa_name);
                break;
            }
            freeifaddrs(ifa);
        }
    }
    const char* packetDev2 = packetDev;
    if (packetDev2 == NULL && autoDev[0] != '\0') packetDev2 = autoDev;
    int packetMode = (!forceTap && packetDev2 != NULL && packetDev2[0] != '\0');
    if (packetMode)
        LWIP_DBG("[NIC] lwip 缺省 PACKET 形态：绑定网口 %s%s\n",
                 packetDev2, packetDev ? "（XNETWORK_LWIP_DEV 指定）" : "（枚举首口）");
#if defined(LWIP_USE_DHCP)
    /* DHCP 模式：只使用一个 TAP 设备（由主机预先创建） */
    #define TAP_MAX_CREATE 1
#elif defined(LWIP_USE_STATIC_IP)
    /* 静态 IP 模式：创建多个 TAP 设备 */
    #define TAP_MAX_CREATE 4
#endif
    for (int i = 0; i < TAP_MAX_ADAPTERS && tapCount < TAP_MAX_CREATE; i++) {
        tap_ctx_t* ctx = &g_tapCtxs[tapCount];
        char ifName[IFNAMSIZ];
        XDeviceEthOpenOptions ethOptions;
        XString* devTarget;
        int openErr = 0;
        XFd ethFd;

        XMemset(ctx, 0, sizeof(tap_ctx_t));
        ctx->fd = XFD_INVALID;

#if defined(LWIP_USE_DHCP)
        (void)i;
        snprintf(ifName, sizeof(ifName), "%s", LWIP_TAP_DEVICE_NAME);
#else
        snprintf(ifName, sizeof(ifName), "tap%d", tapCount);
#endif

        int isPacket = packetMode && tapCount == 0;
        if (isPacket)
            snprintf(ifName, sizeof(ifName), "%s", packetDev2);

        devTarget = XString_create_utf8(ifName);
        XDeviceEthOpenOptions_init(&ethOptions);
        if (devTarget) ethOptions.m_base.m_target = devTarget;
        ethOptions.m_kind = isPacket ? XDEVICE_ETH_KIND_PACKET
                                     : XDEVICE_ETH_KIND_TAP;
        ethOptions.m_etherType = 0u;   /* 不限协议（TAP fd 收主机写入的全部帧） */
        if (isPacket) {
            ethOptions.m_flags = XDEVICE_ETH_OPENFLAG_PROMISCUOUS;
            /* 随机本地管理 MAC（gen_lwip_mac，win32 同款）：真网卡 MAC 已
             * 归主机栈，DHCP 服务器按 MAC 记忆会把主机那个 IP 再发给 lwip
             * ⇒ 同线双栈 IP 冲突；随机 MAC 让 lwip 独立成第二身份，混杂
             * 模式保证广播/多播（ARP/DHCP）照收。 */
            gen_lwip_mac(ethOptions.m_sourceMac);
        }
        ethFd = XDeviceEth_open(&ethOptions, &openErr);
        XClassDelete(devTarget);
        if (ethFd == XFD_INVALID) {
            LWIP_DBG("[TAP] XDeviceEth_open(%s) 失败 (err=%d)；需内核加载 tun "
                     "模块且具备 root/CAP_NET_ADMIN\n", ifName, openErr);
            break;
        }

        ctx->fd = ethFd;
        strncpy(ctx->if_name, ifName, sizeof(ctx->if_name) - 1);
        ctx->if_name[sizeof(ctx->if_name) - 1] = '\0';
        snprintf(ctx->winDesc, sizeof(ctx->winDesc),
                 isPacket ? "NIC-%s" : "TAP-%s", ifName);
        ctx->index = tapCount;
        ctx->m_isPacket = isPacket;

        /* 设置主机侧 TAP 接口 IP 地址（PACKET 形态跳过：真实网口的 IP 归
         * 主机栈，lwip 侧地址走 DHCP/静态配置，与 win32 真网卡同款） */
        if (!isPacket)
            tap_set_iface_addr(ifName, "192.168.200.1", "255.255.255.0");

        struct netif* n = (struct netif*)XMalloc_System(sizeof(struct netif));
        if (n) {
            XMemset(n, 0, sizeof(struct netif));
            ip4_addr_t ipaddr, netmask, gw;
            IP4_ADDR(&ipaddr, 0, 0, 0, 0);
            IP4_ADDR(&netmask, 0, 0, 0, 0);
            IP4_ADDR(&gw, 0, 0, 0, 0);
            struct netif* result = netif_add(n, &ipaddr, &netmask, &gw, ctx,
                                             tap_if_init, XNETIF_INPUT_FN);
            if (result) {
                ctx->netif = result;
                netif_set_up(result);
                netif_set_link_up(result);
                netif_set_status_callback(result, tap_status_callback);
                g_tapCtxCount++;
                tapCount++;
                if (packetMode) {
                    /* [PACKET 形态 2026-12-16] 只用指定真实网口一个口：
                     * netif 建好即收口（静态模式的多 TAP 会带出主机路由
                     * 污染；open 失败时下面的失败分支本就 break——不静默
                     * 回落成 TAP，用户点名的是真实网口）。 */
                    LWIP_DBG("[NIC] 使用真实网口 %s（PACKET 形态）\n", ifName);
                    break;
                }
                LWIP_DBG("[TAP] 创建虚拟网卡: %c%c%d (if_name=%s)\n",
                         result->name[0], result->name[1], result->num, ifName);

                if (g_loopbackNetif) {
                    netif_set_default(result);
                    g_defaultLwipNetif = result;
                    XDeviceNetworkLwip_setDefaultNetif(result);
                }
            } else {
                LWIP_DBG("[TAP] netif_add 失败\n");
                XFree_System(n);
                XDeviceEth_close(ctx->fd);
                ctx->fd = XFD_INVALID;
            }
        } else {
            LWIP_DBG("[TAP] XMalloc_System 分配 netif 失败\n");
            XDeviceEth_close(ctx->fd);
            ctx->fd = XFD_INVALID;
        }
    }

    LWIP_DBG("[平台初始化] 共创建 %d 个 TAP 虚拟网卡\n", g_tapCtxCount);

    /* 第三步：应用静态 IP 地址（如果配置了静态 IP） */
#ifdef LWIP_USE_STATIC_IP
    LWIP_DBG("[静态IP] 应用静态 IP 地址...\n");
    for (int i = 0; i < g_tapCtxCount; i++) {
        tap_ctx_t* ctx = &g_tapCtxs[i];
        struct netif* n = ctx->netif;
        if (!n) continue;
        ip4_addr_t ipaddr, netmask, gw;
        ipaddr.addr = LWIP_STATIC_IP_ADDR;
        netmask.addr = LWIP_STATIC_MASK_ADDR;
        gw.addr = LWIP_STATIC_GW_ADDR;
        netif_set_addr(n, &ipaddr, &netmask, &gw);
        /* 配置 DNS 服务器 */
        {
            ip_addr_t dns_server;
            IP_ADDR4(&dns_server, 8, 8, 8, 8);  /* 备用 DNS：Google */
            dns_setserver(0, &dns_server);
            IP_ADDR4(&dns_server, 114, 114, 114, 114);  /* 备用 DNS：114DNS */
            dns_setserver(1, &dns_server);
        }
        {
            char ipbuf[4][16];
            ip4addr_ntoa_r(&ipaddr, ipbuf[0], sizeof(ipbuf[0]));
            ip4addr_ntoa_r(&netmask, ipbuf[1], sizeof(ipbuf[1]));
            ip4addr_ntoa_r(&gw, ipbuf[2], sizeof(ipbuf[2]));
            LWIP_DBG("[静态IP] %c%c%d -> %s/%s gw=%s\n",
                     n->name[0], n->name[1], n->num,
                     ipbuf[0], ipbuf[1], ipbuf[2]);
        }
    }
#endif

    /* 第四步：启动 DHCP */

#ifdef LWIP_USE_DHCP
    if (!g_dhcpStarted && g_tapCtxCount > 0) {
        g_dhcpStarted = true;
        LWIP_DBG("[DHCP] 检测到 %d 个虚拟网卡，开始检测发送能力...\n", g_tapCtxCount);

        int dhcpCount = 0;
        for (int i = 0; i < g_tapCtxCount && dhcpCount < 4; i++) {
            tap_ctx_t* ctx = &g_tapCtxs[i];
            struct netif* n = ctx->netif;
            if (!n) continue;

            ctx->canSend = test_tap_send(ctx->fd);
            if (!ctx->canSend) {
                LWIP_DBG("[DHCP] %c%c%d (%s) 发送测试失败，跳过 DHCP\n",
                         n->name[0], n->name[1], n->num, ctx->winDesc);
                continue;
            }

            ctx->dhcpEnabled = true;
            ctx->dhcpStartTime = 0;
            LWIP_DBG("[DHCP] 网卡 %c%c%d (%s) 启动 DHCP\n",
                     n->name[0], n->name[1], n->num, ctx->winDesc);
            err_t dhcp_err = dhcp_start(n);
            LWIP_DBG("[DHCP] %c%c%d dhcp_start 返回=%d (0=OK)\n",
                     n->name[0], n->name[1], n->num, (int)dhcp_err);
            dhcpCount++;
        }
        LWIP_DBG("[DHCP] 共启动 %d 个 DHCP 客户端\n", dhcpCount);
    }
#endif

    LWIP_DBG("[平台初始化] 完成\n");

    /* The TAP interface is the external lwIP route.  Returning loopback here
     * makes XDeviceNetwork_ensureInitialized() overwrite the TAP default netif,
     * sending DHCP/ARP frames through a non-Ethernet loopback interface. */
    if (g_tapCtxCount > 0 && g_tapCtxs[0].netif) return g_tapCtxs[0].netif;
    if (g_loopbackNetif) return g_loopbackNetif;
    return NULL;
}

/* ================================================================
 * 平台清理
 * ================================================================ */

void XDeviceNetworkLwip_platform_deinit(void)
{
    LWIP_DBG("[平台清理] 开始关闭 %d 个 TAP 虚拟网卡...\n", g_tapCtxCount);

    for (int i = 0; i < g_tapCtxCount; i++) {
        tap_ctx_t* ctx = &g_tapCtxs[i];
        if (ctx->fd != XFD_INVALID) {
#if defined(XAbstractNetIoRing_ON) && XAbstractNetIoRing_ON
            /* 先注销再关 fd（被动通道纪律：close 后 notify 回调会摸已释放
             * 的令牌）。注册从未成功就无需撤。 */
            if (ctx->waitRegistered) {
                XAbstractNetIoRing* ring = XAbstractNetIoRing_global();
                if (ring)
                    (void)XAbstractNetIoRing_unregisterPassiveWaitable_base(
                        ring, ctx->waitToken);
            }
            ctx->waitRegistered = 0;
            ctx->waitToken = 0;
#endif
            /* PACKET 形态绑的是**真实网口**，绝不可 tap_delete（那会删掉
             * 用户的网卡——本形态的安全红线） */
            if (!ctx->m_isPacket)
                tap_delete(ctx->if_name);
            XDeviceEth_close(ctx->fd);
            ctx->fd = XFD_INVALID;
        }
    }

    g_tapCtxCount = 0;
    g_dhcpStarted = false;

    if (g_loopbackNetif) {
        XFree_System(g_loopbackNetif);
        g_loopbackNetif = NULL;
    }

    g_defaultLwipNetif = NULL;
    LWIP_DBG("[平台清理] 完成\n");
}

/* ================================================================
 * 数据包轮询
 * ================================================================ */

#if defined(XAbstractNetIoRing_ON) && XAbstractNetIoRing_ON
/* 就绪回调（事件环完成分派点 = 主线程）：按令牌找到属主 TAP 并抽干。
 * posix 令牌 = 裸 fd（水平触发），不抽干 = 忙唤醒——纪律与 win32 Npcap
 * 同款。lwIP NO_SYS=1 的单线程契约因此保住：喂栈动作永远发生在主线程。 */
static void lwipTapReadyNotify(intptr_t token)
{
    int i;
    for (i = 0; i < g_tapCtxCount; i++) {
        tap_ctx_t* ctx = &g_tapCtxs[i];
        if (ctx->waitRegistered && ctx->waitToken == token) {
            (void)XDeviceEth_dispatchBatch(ctx->fd, tapif_input_callback, ctx, 0);
            return;
        }
    }
}

/* 惰性注册：环全局单例在事件循环建立时才 setGlobal，可能晚于 TAP 打开
 * ⇒ 每拍在 pollPcap 里试到成功/确定失败为止。两类确定失败（永久回落
 * 轮询）：拿不到令牌 / ring 后端不支持被动通道。 */
static void lwipTapTryRegister(tap_ctx_t* ctx)
{
    XAbstractNetIoRing* ring;
    intptr_t token;
    if (ctx->waitRegistered || ctx->waitFailed) return;
    ring = XAbstractNetIoRing_global();
    if (!ring) return;
    token = XDeviceEth_waitable(ctx->fd);
    if (token < 0) { ctx->waitFailed = 1; return; }
    if (!XAbstractNetIoRing_registerPassiveWaitable_base(ring, token, lwipTapReadyNotify)) {
        ctx->waitFailed = 1;
        return;
    }
    ctx->waitToken = token;
    ctx->waitRegistered = 1;
    LWIP_DBG("[TAP] 就绪事件已挂入事件环（fd=%d），收包走就绪驱动\n", (int)ctx->fd);
}
#endif

void XDeviceNetworkLwip_pollPcap(void)
{
    /* TAP 模式：经 XDeviceEth 批量抽干（非阻塞 recv 语义到 EAGAIN），
     * 逐帧喂 lwIP netif；与 win32 的 Npcap pcap_dispatch 同口径。
     * [被动等待通道 posix 补齐] 注册成功后收包由事件环就绪回调驱动
     * （延迟 ~0），本函数保留兜底抽干（空读立返，零额外开销）+ 惰性
     * 注册重试。 */
    for (int i = 0; i < g_tapCtxCount; i++) {
        tap_ctx_t* ctx = &g_tapCtxs[i];
        if (ctx->fd == XFD_INVALID || !ctx->netif) continue;
#if defined(XAbstractNetIoRing_ON) && XAbstractNetIoRing_ON
        lwipTapTryRegister(ctx);
#endif
        (void)XDeviceEth_dispatchBatch(ctx->fd, tapif_input_callback, ctx, 0);
    }
}

/* ================================================================
 * 默认 netif 管理
 * ================================================================ */

bool XDeviceNetwork_socketConnectLocal(XFd fd, const XString* endpoint,
                                 XDeviceNetworkLocalStreamType streamType,
                                 int timeoutMs,
                                 XDeviceNetworkSocketType sockType)
{
    (void)fd;
    (void)endpoint;
    (void)streamType;
    (void)timeoutMs;
    (void)sockType;
    return false;
}

struct netif* XDeviceNetworkLwip_defaultNetif(void)
{
    return g_defaultLwipNetif;
}

void XDeviceNetworkLwip_setDefaultNetif(struct netif* netif)
{
    g_defaultLwipNetif = netif;
}

#endif /* XNETWORK_USE_LWIP */

#endif /* __linux__ */
