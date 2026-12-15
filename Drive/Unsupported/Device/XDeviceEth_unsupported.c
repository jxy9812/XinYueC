/**
 * @file       XDeviceEth_unsupported.c
 * @brief      无 EtherCAT 平台实现时的安全桩。
 * @details    XDEVICE_ETH_ON=1 但平台没有真实钩子（非 Windows/Linux）时，
 *             保证整库可链接；open 明确失败，不误报成功。协议层拿不到
 *             可用设备时应回落到 XEtherCATPortVirtual 做仿真/回归。
 */
#include "XDeviceEth.h"

#if XDEVICE_ON && XDEVICE_ETH_ON && !XDEVICE_ETH_PLATFORM_ON

#include "XMemory.h"
#include <string.h>

typedef struct XDeviceEthStub {
    uint8_t m_open;
} XDeviceEthStub;

void* XDeviceEth_platformCreateContext(const XDeviceEthOpenOptions* options,
                                        int* error)
{
    XDeviceEthStub* stub;
    (void)options;
    stub = (XDeviceEthStub*)XCalloc_System(1, sizeof(*stub));
    if (!stub) {
        if (error) *error = (int)XDeviceError_OutOfMemory;
        return NULL;
    }
    if (error) *error = (int)XDeviceError_None;
    return stub;
}

void XDeviceEth_platformDeleteContext(void* platform)
{
    if (platform) XFree_System(platform);
}

bool XDeviceEth_platformOpen(void* platform)
{
    XDeviceEthStub* stub = (XDeviceEthStub*)platform;
    (void)stub;
    return false; /* 平台无原始以太网能力：明确失败 */
}

void XDeviceEth_platformClose(void* platform)
{
    XDeviceEthStub* stub = (XDeviceEthStub*)platform;
    if (stub) stub->m_open = 0u;
}

bool XDeviceEth_platformSend(void* platform, const uint8_t* frame, uint32_t len)
{
    (void)platform; (void)frame; (void)len;
    return false;
}

int32_t XDeviceEth_platformReceive(void* platform, uint8_t* buf, uint32_t cap)
{
    (void)platform; (void)buf; (void)cap;
    return -1;
}

bool XDeviceEth_platformGetMac(void* platform, uint8_t mac[6])
{
    (void)platform; (void)mac;
    return false;
}

bool XDeviceEth_platformSetMacFilter(void* platform, const uint8_t mac[6])
{
    (void)platform; (void)mac;
    return false;   /* 不支持：消费方按契约退回用户态过滤 */
}

int XDeviceEth_platformDispatchBatch(void* platform, XDeviceEthPktCb cb,
                                     void* user, int maxPackets)
{
    (void)platform; (void)cb; (void)user; (void)maxPackets;
    return -1;
}

intptr_t XDeviceEth_platformWaitable(void* platform)
{
    (void)platform;
    return -1;
}

#endif /* XDEVICE_ON && XDEVICE_ETH_ON && !XDEVICE_ETH_PLATFORM_ON */
