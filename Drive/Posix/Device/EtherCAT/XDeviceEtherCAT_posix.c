/**
 * @file       XDeviceEtherCAT_posix.c
 * @brief      EtherCAT 原始以太网平台钩子（Linux AF_PACKET/SOCK_RAW）。
 * @details    只做打开/关闭/非阻塞收发/MAC 查询，不含 EtherCAT 协议语义。
 *             网口来自 XDeviceEtherCATOpenOptions.m_base.m_target（UTF-8）。
 *             事件循环由上层适配器（XEtherCATPortDevice）的 dispatcher poll 回调
 *             抽干：每次 receive 取一帧，无帧返回 0。
 */
#include "XDeviceEtherCAT.h"

#if XDEVICE_ON && XDEVICE_ETHERCAT_ON && XDEVICE_ETHERCAT_PLATFORM_ON && \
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
#include <linux/if_ether.h>
#include <arpa/inet.h>

#define XDEVICE_ETHERCAT_ETHERTYPE 0x88A4u

typedef struct XDeviceEtherCATPosix {
    char m_ifName[64];
    int m_fd;
    uint32_t m_ifIndex;
    uint8_t m_mac[6];
    uint8_t m_open;
    uint8_t m_reserved[5];
} XDeviceEtherCATPosix;

/* ==================== 钩子 ==================== */

void* XDeviceEtherCAT_platformCreateContext(const XDeviceEtherCATOpenOptions* options,
                                        int* error)
{
    XDeviceEtherCATPosix* platform;
    const char* name = NULL;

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
    platform = (XDeviceEtherCATPosix*)XCalloc_System(1, sizeof(*platform));
    if (!platform) {
        if (error) *error = (int)XDeviceError_OutOfMemory;
        return NULL;
    }
    platform->m_fd = -1;
    {
        size_t n = strlen(name);
        if (n >= sizeof(platform->m_ifName)) n = sizeof(platform->m_ifName) - 1u;
        memcpy(platform->m_ifName, name, n);
        platform->m_ifName[n] = '\0';
    }
    if (error) *error = (int)XDeviceError_None;
    return platform;
}

void XDeviceEtherCAT_platformDeleteContext(void* platform)
{
    if (platform) XFree_System(platform);
}

bool XDeviceEtherCAT_platformOpen(void* platform)
{
    XDeviceEtherCATPosix* self = (XDeviceEtherCATPosix*)platform;
    struct sockaddr_ll addr;
    struct ifreq ifr;
    int fd;

    if (!self || self->m_open) return false;
    self->m_ifIndex = if_nametoindex(self->m_ifName);
    if (self->m_ifIndex == 0u) return false;

    fd = socket(AF_PACKET, SOCK_RAW, htons((uint16_t)XDEVICE_ETHERCAT_ETHERTYPE));
    if (fd < 0) return false;
    {
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
#ifdef PACKET_IGNORE_OUTGOING
    {
        int one = 1;
        setsockopt(fd, SOL_PACKET, PACKET_IGNORE_OUTGOING, &one, sizeof(one));
    }
#endif
    memset(&addr, 0, sizeof(addr));
    addr.sll_family = AF_PACKET;
    addr.sll_protocol = htons((uint16_t)XDEVICE_ETHERCAT_ETHERTYPE);
    addr.sll_ifindex = (int)self->m_ifIndex;
    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd);
        return false;
    }
    memset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, self->m_ifName, sizeof(ifr.ifr_name) - 1u);
    if (ioctl(fd, SIOCGIFHWADDR, &ifr) == 0)
        memcpy(self->m_mac, ifr.ifr_hwaddr.sa_data, 6u);

    self->m_fd = fd;
    self->m_open = 1u;
    return true;
}

void XDeviceEtherCAT_platformClose(void* platform)
{
    XDeviceEtherCATPosix* self = (XDeviceEtherCATPosix*)platform;
    if (!self) return;
    if (self->m_fd >= 0) {
        close(self->m_fd);
        self->m_fd = -1;
    }
    self->m_open = 0u;
}

bool XDeviceEtherCAT_platformSend(void* platform, const uint8_t* frame, uint32_t len)
{
    XDeviceEtherCATPosix* self = (XDeviceEtherCATPosix*)platform;
    struct sockaddr_ll addr;
    ssize_t n;

    if (!self || self->m_fd < 0 || !frame || len < 14u || len > 1518u)
        return false;
    memset(&addr, 0, sizeof(addr));
    addr.sll_family = AF_PACKET;
    addr.sll_protocol = htons((uint16_t)XDEVICE_ETHERCAT_ETHERTYPE);
    addr.sll_ifindex = (int)self->m_ifIndex;
    addr.sll_halen = 6u;
    memcpy(addr.sll_addr, frame, 6u);
    n = sendto(self->m_fd, frame, len, 0, (struct sockaddr*)&addr, sizeof(addr));
    return n == (ssize_t)len;
}

int32_t XDeviceEtherCAT_platformReceive(void* platform, uint8_t* buf, uint32_t cap)
{
    XDeviceEtherCATPosix* self = (XDeviceEtherCATPosix*)platform;
    ssize_t n;

    if (!self || self->m_fd < 0 || !buf || cap == 0u) return -1;
    n = recvfrom(self->m_fd, buf, cap, 0, NULL, NULL);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            return 0;
        return -1;
    }
    return (int32_t)n;
}

bool XDeviceEtherCAT_platformGetMac(void* platform, uint8_t mac[6])
{
    XDeviceEtherCATPosix* self = (XDeviceEtherCATPosix*)platform;
    if (!self || !mac) return false;
    memcpy(mac, self->m_mac, 6u);
    return true;
}

#endif /* XDEVICE_ON && XDEVICE_ETHERCAT_ON && XDEVICE_ETHERCAT_PLATFORM_ON && XPLATFORM_POSIX */
