/**
 * @file       XDeviceEtherCAT_unsupported.c
 * @brief      无 EtherCAT 平台实现时的安全桩。
 * @details    XDEVICE_ETHERCAT_ON=1 但平台没有真实钩子（非 Windows/Linux）时，
 *             保证整库可链接；open 明确失败，不误报成功。协议层拿不到
 *             可用设备时应回落到 XEtherCATPortVirtual 做仿真/回归。
 */
#include "XDeviceEtherCAT.h"

#if XDEVICE_ON && XDEVICE_ETHERCAT_ON && !XDEVICE_ETHERCAT_PLATFORM_ON

#include "XMemory.h"
#include <string.h>

typedef struct XDeviceEtherCATStub {
    uint8_t m_open;
} XDeviceEtherCATStub;

void* XDeviceEtherCAT_platformCreateContext(const XDeviceEtherCATOpenOptions* options,
                                        int* error)
{
    XDeviceEtherCATStub* stub;
    (void)options;
    stub = (XDeviceEtherCATStub*)XCalloc_System(1, sizeof(*stub));
    if (!stub) {
        if (error) *error = (int)XDeviceError_OutOfMemory;
        return NULL;
    }
    if (error) *error = (int)XDeviceError_None;
    return stub;
}

void XDeviceEtherCAT_platformDeleteContext(void* platform)
{
    if (platform) XFree_System(platform);
}

bool XDeviceEtherCAT_platformOpen(void* platform)
{
    XDeviceEtherCATStub* stub = (XDeviceEtherCATStub*)platform;
    (void)stub;
    return false; /* 平台无原始以太网能力：明确失败 */
}

void XDeviceEtherCAT_platformClose(void* platform)
{
    XDeviceEtherCATStub* stub = (XDeviceEtherCATStub*)platform;
    if (stub) stub->m_open = 0u;
}

bool XDeviceEtherCAT_platformSend(void* platform, const uint8_t* frame, uint32_t len)
{
    (void)platform; (void)frame; (void)len;
    return false;
}

int32_t XDeviceEtherCAT_platformReceive(void* platform, uint8_t* buf, uint32_t cap)
{
    (void)platform; (void)buf; (void)cap;
    return -1;
}

bool XDeviceEtherCAT_platformGetMac(void* platform, uint8_t mac[6])
{
    (void)platform; (void)mac;
    return false;
}

#endif /* XDEVICE_ON && XDEVICE_ETHERCAT_ON && !XDEVICE_ETHERCAT_PLATFORM_ON */
