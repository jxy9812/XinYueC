/**
 * @file       XDeviceEth_win32.c
 * @brief      二层帧口（XDeviceEth）Windows 平台钩子——NpcapSession 薄壳。
 * @details    [2026-12-15 抽取] 此前本文件自带 wpcap.dll 动态加载 + 函数指针
 *             表 + 设备名解析；收编进 NpcapSession（EtherCAT 与 lwip netif
 *             共用的会话层）后，本文件只剩"选项 → 会话配置 → 委托"三步。
 *             - 无过滤口径：EtherCAT 历史行为是收全帧（上层 PortDevice 消费），
 *               故不挂 BPF；lwip 消费方经 NpcapSession_setFilter 挂内核 BPF。
 *             - MAC：沿用历史口径——本地管理地址 02:00:00:00:00:01（EtherCAT
 *               目的地址用广播，源 MAC 只影响交换机学习；上层可显式设置源 MAC）。
 *             事件循环由上层适配器（XEtherCATPortDevice）的 dispatcher poll
 *             回调抽干（每次 receive 取一帧）。
 */
#include "XDeviceEth.h"
#include "NpcapSession.h"

#if XDEVICE_ON && XDEVICE_ETH_ON && XDEVICE_ETH_PLATFORM_ON && XPLATFORM_WINDOWS

#include "XMemory.h"
#include "XString.h"
#include "XStringUtils.h"

#include <string.h>

/** @brief win32 平台句柄：一个 Npcap 会话 + 网口名副本 + 本地管理 MAC。 */
typedef struct XDeviceEthWin32 {
    NpcapSession m_session;       /**< Npcap 会话（open 后有效）。 */
    char m_deviceName[256];       /**< 打开选项里的网口名/描述（resolve 前原文）。 */
    uint8_t m_mac[6];             /**< 生效 MAC（本地管理占位，历史口径）。 */
    uint8_t m_open;
    uint8_t m_reserved[3];
} XDeviceEthWin32;

/* ==================== 钩子 ==================== */

void* XDeviceEth_platformCreateContext(const XDeviceEthOpenOptions* options,
                                       int* error)
{
    XDeviceEthWin32* platform;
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
    platform = (XDeviceEthWin32*)XCalloc_System(1, sizeof(*platform));
    if (!platform) {
        if (error) *error = (int)XDeviceError_OutOfMemory;
        return NULL;
    }
    {
        size_t n = strlen(name);
        if (n >= sizeof(platform->m_deviceName)) n = sizeof(platform->m_deviceName) - 1u;
        memcpy(platform->m_deviceName, name, n);
        platform->m_deviceName[n] = '\0';
    }
    if (error) *error = (int)XDeviceError_None;
    return platform;
}

void XDeviceEth_platformDeleteContext(void* platform)
{
    XDeviceEthWin32* self = (XDeviceEthWin32*)platform;
    if (!self) return;
    XDeviceEth_platformClose(platform);
    NpcapSession_unload();
    XFree_System(self);
}

bool XDeviceEth_platformOpen(void* platform)
{
    XDeviceEthWin32* self = (XDeviceEthWin32*)platform;
    char resolved[256];

    if (!self || self->m_open) return false;
    if (!NpcapSession_load()) return false;
    /* 名字/描述解析（findalldevs 精确匹配；无匹配原样使用）。 */
    (void)NpcapSession_resolveDevice(self->m_deviceName, resolved, sizeof(resolved));
    /* EtherCAT 历史口径：不过滤（收全帧）；快照 65536、混杂、1ms 读超时。 */
    if (!NpcapSession_open(&self->m_session, resolved, 65536u, 1u, 1u, NULL))
        return false;
    /* Npcap 路径不去解析真实网卡 MAC：EtherCAT 目的地址用广播，源地址只影响
     * 交换机学习；用本地管理地址即可（上层也可显式设置源 MAC）。 */
    self->m_mac[0] = 0x02u;
    self->m_mac[1] = 0x00u;
    self->m_mac[2] = 0x00u;
    self->m_mac[3] = 0x00u;
    self->m_mac[4] = 0x00u;
    self->m_mac[5] = 0x01u;
    self->m_open = 1u;
    return true;
}

void XDeviceEth_platformClose(void* platform)
{
    XDeviceEthWin32* self = (XDeviceEthWin32*)platform;
    if (!self) return;
    NpcapSession_close(&self->m_session);
}

bool XDeviceEth_platformSend(void* platform, const uint8_t* frame, uint32_t len)
{
    XDeviceEthWin32* self = (XDeviceEthWin32*)platform;
    if (!self || !self->m_open || !frame || len < 14u) return false;
    return NpcapSession_send(&self->m_session, frame, (int)len);
}

int32_t XDeviceEth_platformReceive(void* platform, uint8_t* buf, uint32_t cap)
{
    XDeviceEthWin32* self = (XDeviceEthWin32*)platform;
    NpcapSessionPktHdr* hdr = NULL;
    const uint8_t* data = NULL;
    int rc;

    if (!self || !self->m_open || !buf || cap == 0u) return -1;
    rc = NpcapSession_nextEx(&self->m_session, &hdr, &data);
    if (rc == 0 || rc == -2) return 0;
    if (rc < 0 || !hdr || !data) return -1;
    if (hdr->caplen > cap) return -1;
    memcpy(buf, data, hdr->caplen);
    return (int32_t)hdr->caplen;
}

bool XDeviceEth_platformGetMac(void* platform, uint8_t mac[6])
{
    XDeviceEthWin32* self = (XDeviceEthWin32*)platform;
    if (!self || !mac) return false;
    memcpy(mac, self->m_mac, 6u);
    return true;
}

bool XDeviceEth_platformSetMacFilter(void* platform, const uint8_t mac[6])
{
    XDeviceEthWin32* self = (XDeviceEthWin32*)platform;
    char filter[160];

    if (!self || !self->m_open || !mac) return false;
    /* 内核 BPF：只收 dst==mac / 广播 / 组播，排除本 MAC 源（lwip netif 口径）。 */
    snprintf(filter, sizeof(filter),
             "(ether dst %02x:%02x:%02x:%02x:%02x:%02x or ether broadcast or ether multicast)"
             " and not ether src %02x:%02x:%02x:%02x:%02x:%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return NpcapSession_setFilter(&self->m_session, filter);
}

/* NpcapSession_dispatch 的每包适配：剥掉包头，转通用 (user, data, len) 回调。 */
typedef struct XDeviceEthDispatchCtx {
    XDeviceEthPktCb cb;
    void* user;
} XDeviceEthDispatchCtx;

static void xethercatEthDispatchAdapter(void* user, const NpcapSessionPktHdr* hdr,
                                        const uint8_t* data)
{
    XDeviceEthDispatchCtx* ctx = (XDeviceEthDispatchCtx*)user;
    if (!ctx || !ctx->cb || !hdr || !data) return;
    ctx->cb(ctx->user, data, hdr->caplen);
}

int XDeviceEth_platformDispatchBatch(void* platform, XDeviceEthPktCb cb,
                                     void* user, int maxPackets)
{
    XDeviceEthWin32* self = (XDeviceEthWin32*)platform;
    XDeviceEthDispatchCtx ctx;

    if (!self || !self->m_open || !cb) return -1;
    ctx.cb = cb;
    ctx.user = user;
    return NpcapSession_dispatch(&self->m_session, maxPackets,
                                 xethercatEthDispatchAdapter, (void*)&ctx);
}

intptr_t XDeviceEth_platformWaitable(void* platform)
{
    XDeviceEthWin32* self = (XDeviceEthWin32*)platform;
    void* ev;
    if (!self || !self->m_open) return -1;
    /* pcap_getevent 的内核事件：有帧到达置位、缓冲读空后驱动复位——
     * 「等就绪 → dispatch 抽干 → 再等」纪律与 posix 被动 fd 同款。
     * pcap_t* 本身不是 OS fd 也不是可等待对象（指针当句柄是历史实锅），
     * 等待能力只经此事件句柄出。句柄归 pcap 所有；
     * NULL = 老 wpcap.dll 缺 pcap_getevent → 消费方回落轮询。 */
    ev = NpcapSession_getEvent(&self->m_session);
    if (!ev) return -1;
    return (intptr_t)ev;
}

#endif /* XDEVICE_ON && XDEVICE_ETH_ON && XDEVICE_ETH_PLATFORM_ON && XPLATFORM_WINDOWS */
