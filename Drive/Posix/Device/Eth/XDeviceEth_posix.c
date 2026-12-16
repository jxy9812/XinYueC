/**
 * @file       XDeviceEth_posix.c
 * @brief      二层原始以太网平台钩子（Linux 双形态：AF_PACKET + TAP）。
 * @details    按打开选项 m_kind 选择形态：
 *               - PACKET：AF_PACKET/SOCK_RAW 绑定网口（EtherCAT 主站等直连
 *                 物理网口；m_etherType 协议过滤，0 = ETH_P_ALL 收全部）；
 *               - TAP：/dev/net/tun + TUNSETIFF(IFF_TAP|IFF_NO_PI)（lwip
 *                 netif 等用户态协议栈；口不存在时创建，需 root/CAP_NET_ADMIN；
 *                 读到的即主机写入本口的完整以太网帧，无 tun_pi 头）。
 *               AUTO 按口名判定（"tap*" 前缀 -> TAP，否则 PACKET）。
 *             网口名来自 XDeviceEthOpenOptions.m_base.m_target（UTF-8）。
 *             收发全非阻塞；事件循环由上层适配器（XEtherCATPortDevice /
 *             lwip poll）抽干：每次 receive 取一帧，无帧返回 0。
 */
#include "XDeviceEth.h"

#if XDEVICE_ON && XDEVICE_ETH_ON && XDEVICE_ETH_PLATFORM_ON && \
    XPLATFORM_POSIX && defined(__linux__)

#include "XMemory.h"
#include "XString.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <linux/if_packet.h>
#include <linux/if_tun.h>
#include <linux/if_ether.h>
#include <arpa/inet.h>

typedef struct XDeviceEthPosix {
    char m_ifName[64];
    int m_fd;
    uint32_t m_ifIndex;     /* 仅 PACKET 形态（AF_PACKET bind）；TAP 恒 0。 */
    uint16_t m_etherType;   /* AF_PACKET 协议绑定；0 = ETH_P_ALL（收全部）。 */
    uint8_t m_mac[6];
    uint8_t m_kind;         /* XDEVICE_ETH_KIND_*（AUTO 已解析为具体形态）。 */
    uint8_t m_open;
    uint8_t m_promisc;      /* 仅 PACKET 形态：已把网口置混杂（PACKET_ADD_MEMBERSHIP）。 */
    uint8_t m_reserved[2];
} XDeviceEthPosix;

/* ==================== 钩子 ==================== */

/* TAP 形态名判定（AUTO 缺省规则）：不区分大小写的 "tap" 前缀。 */
static bool posixNameLooksTap(const char* name)
{
    return (name[0] == 't' || name[0] == 'T')
        && (name[1] == 'a' || name[1] == 'A')
        && (name[2] == 'p' || name[2] == 'P');
}

void* XDeviceEth_platformCreateContext(const XDeviceEthOpenOptions* options,
                                        int* error)
{
    XDeviceEthPosix* platform;
    const char* name = NULL;
    uint8_t kind;

    if (!options) {
        if (error) *error = (int)XDeviceError_InvalidArgument;
        return NULL;
    }
    if (options->m_base.m_target) {
        const char* u8 = XString_toUtf8(options->m_base.m_target);
        if (u8 && u8[0]) name = u8;
    }
    if (!name) {
        if (error) *error = (int)XDeviceError_InvalidArgument;
        return NULL;
    }
    switch (options->m_kind) {
    case XDEVICE_ETH_KIND_AUTO:
        kind = posixNameLooksTap(name) ? (uint8_t)XDEVICE_ETH_KIND_TAP
                                       : (uint8_t)XDEVICE_ETH_KIND_PACKET;
        break;
    case XDEVICE_ETH_KIND_PACKET:
    case XDEVICE_ETH_KIND_TAP:
        kind = (uint8_t)options->m_kind;
        break;
    default:
        if (error) *error = (int)XDeviceError_InvalidArgument;
        return NULL;
    }
    platform = (XDeviceEthPosix*)XCalloc_System(1, sizeof(*platform));
    if (!platform) {
        if (error) *error = (int)XDeviceError_OutOfMemory;
        return NULL;
    }
    platform->m_fd = -1;
    platform->m_kind = kind;
    /* 0 = 不限协议（收全部）；非 0 按消费方指定（EtherCAT = 0x88A4）。 */
    platform->m_etherType = options->m_etherType;
    platform->m_promisc = (uint8_t)((options->m_flags & 0x1u) != 0u ? 1u : 0u);
    {
        size_t n = strlen(name);
        if (n >= sizeof(platform->m_ifName)) n = sizeof(platform->m_ifName) - 1u;
        memcpy(platform->m_ifName, name, n);
        platform->m_ifName[n] = '\0';
    }
    if (error) *error = (int)XDeviceError_None;
    return platform;
}

void XDeviceEth_platformDeleteContext(void* platform)
{
    if (platform) XFree_System(platform);
}

/* PACKET 形态：AF_PACKET/SOCK_RAW 绑定网口。 */
static bool posixPacketOpen(XDeviceEthPosix* self)
{
    struct sockaddr_ll addr;
    struct ifreq ifr;
    int fd;

    self->m_ifIndex = if_nametoindex(self->m_ifName);
    if (self->m_ifIndex == 0u) return false;

    fd = socket(AF_PACKET, SOCK_RAW,
                htons(self->m_etherType != 0u ? self->m_etherType : ETH_P_ALL));
    if (fd < 0) return false;
    {
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags >= 0) (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
    /* [PACKET_IGNORE_OUTGOING 移除 2026-12-16] 本机自滤由消费方的源 MAC
     * 软件过滤负责（XEtherCATPortDevice 的 poll 里 memcmp(srcMac)——Npcap
     * 同款口径），这里**不能再开** IGNORE_OUTGOING：内核把 TAP fd 注入的
     * 帧标为 outgoing，同机线端对端（TAP + AF_PACKET 主站）的应答会被这
     * 个选项连回程一起吃掉——2026-12-16 真内核 L2 复验实抓（旁听者
     * ETH_P_ALL 能看到应答、绑协议号的套接字看不到）。
     * 真网卡上多收自己的 TX 帧无害（源 MAC 过滤在消费方）。 */
    memset(&addr, 0, sizeof(addr));
    addr.sll_family = AF_PACKET;
    addr.sll_protocol = htons(self->m_etherType != 0u ? self->m_etherType
                                                      : ETH_P_ALL);
    addr.sll_ifindex = (int)self->m_ifIndex;
    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd);
        return false;
    }
    memset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, self->m_ifName, sizeof(ifr.ifr_name) - 1u);
    if (ioctl(fd, SIOCGIFHWADDR, &ifr) == 0)
        memcpy(self->m_mac, ifr.ifr_hwaddr.sa_data, 6u);

    /* 混杂模式选项：随机 MAC 类消费方（lwip DHCP/ARP）需要 NIC 收下不属于
     * 自己硬件 MAC 的帧（BPF/用户态过滤兜底）。失败不视为 open 失败。 */
    if (self->m_promisc) {
        struct packet_mreq mreq;
        memset(&mreq, 0, sizeof(mreq));
        mreq.mr_type = PACKET_MR_PROMISC;
        mreq.mr_ifindex = (int)self->m_ifIndex;
        setsockopt(fd, SOL_PACKET, PACKET_ADD_MEMBERSHIP,
                   &mreq, sizeof(mreq));
    }

    self->m_fd = fd;
    return true;
}

/* TAP 形态：/dev/net/tun + TUNSETIFF。 */
static bool posixTapOpen(XDeviceEthPosix* self)
{
    struct ifreq ifr;
    int fd = open("/dev/net/tun", O_RDWR);
    if (fd < 0) return false;   /* 内核缺 tun 模块（modprobe tun）时在此失败 */

    memset(&ifr, 0, sizeof(ifr));
    ifr.ifr_flags = IFF_TAP | IFF_NO_PI;   /* 以太网帧直读，无 4 字节 tun_pi 头 */
    strncpy(ifr.ifr_name, self->m_ifName, sizeof(ifr.ifr_name) - 1u);
    /* 口不存在则创建（需 root/CAP_NET_ADMIN）；已被其它进程附着则 EBUSY。 */
    if (ioctl(fd, TUNSETIFF, &ifr) < 0) {
        close(fd);
        return false;
    }
    {
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags >= 0) (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
    /* MAC：SIOCGIFHWADDR 是网口 ioctl，经临时 UDP socket 查询，不挑 fd 类型。 */
    {
        int sock = socket(AF_INET, SOCK_DGRAM, 0);
        memset(&ifr, 0, sizeof(ifr));
        strncpy(ifr.ifr_name, self->m_ifName, sizeof(ifr.ifr_name) - 1u);
        if (sock >= 0) {
            if (ioctl(sock, SIOCGIFHWADDR, &ifr) == 0)
                memcpy(self->m_mac, ifr.ifr_hwaddr.sa_data, 6u);
            close(sock);
        }
    }

    self->m_fd = fd;
    return true;
}

bool XDeviceEth_platformOpen(void* platform)
{
    XDeviceEthPosix* self = (XDeviceEthPosix*)platform;

    if (!self || self->m_open) return false;
    if (self->m_kind == XDEVICE_ETH_KIND_TAP) {
        if (!posixTapOpen(self)) return false;
    } else {
        if (!posixPacketOpen(self)) return false;
    }
    self->m_open = 1u;
    return true;
}

void XDeviceEth_platformClose(void* platform)
{
    XDeviceEthPosix* self = (XDeviceEthPosix*)platform;
    if (!self) return;
    if (self->m_fd >= 0) {
        /* PACKET 形态的混杂 membership 随 fd 关闭自动注销，无需显式删。 */
        close(self->m_fd);
        self->m_fd = -1;
    }
    self->m_open = 0u;
}

bool XDeviceEth_platformSend(void* platform, const uint8_t* frame, uint32_t len)
{
    XDeviceEthPosix* self = (XDeviceEthPosix*)platform;
    struct sockaddr_ll addr;
    ssize_t n;

    if (!self || self->m_fd < 0 || !frame || len < 14u || len > 1518u)
        return false;
    if (self->m_kind == XDEVICE_ETH_KIND_TAP) {
        /* TAP：整帧 write 即送达主机内核侧；EAGAIN（队列满）同样按失败回。 */
        n = write(self->m_fd, frame, len);
        return n == (ssize_t)len;
    }
    memset(&addr, 0, sizeof(addr));
    addr.sll_family = AF_PACKET;
    addr.sll_protocol = htons(self->m_etherType != 0u ? self->m_etherType
                                                      : ETH_P_ALL);
    addr.sll_ifindex = (int)self->m_ifIndex;
    addr.sll_halen = 6u;
    memcpy(addr.sll_addr, frame, 6u);
    n = sendto(self->m_fd, frame, len, 0, (struct sockaddr*)&addr, sizeof(addr));
    return n == (ssize_t)len;
}

/* 单帧非阻塞收：PACKET = recvfrom(MSG_DONTWAIT)；TAP = read（fd 已 O_NONBLOCK）。 */
static ssize_t posixRecvOne(const XDeviceEthPosix* self, uint8_t* buf, uint32_t cap)
{
    if (self->m_kind == XDEVICE_ETH_KIND_TAP)
        return read(self->m_fd, buf, cap);
    return recvfrom(self->m_fd, buf, cap, MSG_DONTWAIT, NULL, NULL);
}

/* EAGAIN/EWOULDBLOCK/EINTR = 当前无帧（返回 0）；其余 = 错误（返回 -1）。 */
static int posixRecvError(int err)
{
    return (err == EAGAIN || err == EWOULDBLOCK || err == EINTR) ? 0 : -1;
}

int32_t XDeviceEth_platformReceive(void* platform, uint8_t* buf, uint32_t cap)
{
    XDeviceEthPosix* self = (XDeviceEthPosix*)platform;
    ssize_t n;

    if (!self || self->m_fd < 0 || !buf || cap == 0u) return -1;
    n = posixRecvOne(self, buf, cap);
    if (n < 0) return posixRecvError(errno);
    return (int32_t)n;
}

bool XDeviceEth_platformGetMac(void* platform, uint8_t mac[6])
{
    XDeviceEthPosix* self = (XDeviceEthPosix*)platform;
    if (!self || !mac) return false;
    memcpy(mac, self->m_mac, 6u);
    return true;
}

bool XDeviceEth_platformSetMacFilter(void* platform, const uint8_t mac[6])
{
    /* Linux 的内核级 MAC 过滤需要 cBPF（SO_ATTACH_FILTER）——本后端不内置
     * 生成器（路线 a 缩减）：返回 false = 平台无此能力，消费方（lwip netif
     * 输入回调）按既有契约退回用户态 MAC 过滤。正确性不受影响（混杂 +
     * 用户态过滤）；仅繁忙网络 CPU 开销更高。TAP 形态本就无需内核过滤
     * （读到的即主机写入本口的全部帧）。
     * （参数 mac 保留：后续接入 cBPF 生成器时使用。） */
    (void)platform;
    (void)mac;
    return false;
}

int XDeviceEth_platformDispatchBatch(void* platform, XDeviceEthPktCb cb,
                                     void* user, int maxPackets)
{
    XDeviceEthPosix* self = (XDeviceEthPosix*)platform;
    uint8_t buf[2048];
    int count = 0;
    int unlimited;

    if (!self || self->m_fd < 0 || !cb) return -1;
    unlimited = (maxPackets <= 0);
    while (unlimited || count < maxPackets) {
        ssize_t n = posixRecvOne(self, buf, sizeof(buf));
        if (n < 0) {
            if (posixRecvError(errno) == 0) break;
            return -1;
        }
        if (n == 0) break;
        ++count;
        cb(user, buf, (uint32_t)n);
    }
    return count;
}

intptr_t XDeviceEth_platformWaitable(void* platform)
{
    XDeviceEthPosix* self = (XDeviceEthPosix*)platform;
    if (!self || self->m_fd < 0) return -1;
    /* posix 的 fd 本身即可等待对象：PACKET = AF_PACKET socket、
     * TAP = /dev/net/tun fd，均为普通可 poll 对象（epoll/poll 口径）。 */
    return (intptr_t)self->m_fd;
}

#endif /* XDEVICE_ON && XDEVICE_ETH_ON && XDEVICE_ETH_PLATFORM_ON && XPLATFORM_POSIX */
