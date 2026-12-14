/**
 * @file XDeviceCan_unsupported.c
 * @brief 没有 CAN 平台实现时的 XDeviceCan 钩子安全桩。
 * @details 所有钩子返回失败/Unsupported（生命周期查询保持确定性），保证
 *          XDEVICE_CAN_ON 开启但平台无实现（如桌面 Linux 未接 SocketCAN、
 *          裸机未适配 bxCAN）时整库仍可链接、open 明确失败不误报成功。
 *          Windows（XDEVICE_CAN_PLATFORM_ON=1）由
 *          Drive/windows/Device/Can/XDeviceCan_win32.c 提供真实钩子。
 */
#include "XDeviceCan.h"

#if XDEVICE_ON && XDEVICE_CAN_ON && !XDEVICE_CAN_PLATFORM_ON

#include "XMemory.h"
#include <string.h>
#include <stdint.h>

/* 桩的"平台句柄"只记录 open/started 状态，保持 isOpen/isStarted 查询确定。 */
typedef struct XDeviceCanStub {
    bool m_open;
    bool m_started;
} XDeviceCanStub;

void* XDeviceCan_platformCreateContext(const XCanConfig* config,
                                       const char* interfaceName_utf8, int* error)
{
    XDeviceCanStub* stub;
    (void)config;
    (void)interfaceName_utf8;
    stub = (XDeviceCanStub*)XCalloc_System(1u, sizeof(*stub));
    if (!stub) {
        if (error) *error = (int)XDeviceError_OutOfMemory;
        return NULL;
    }
    if (error) *error = (int)XDeviceError_None;
    return stub;
}

void XDeviceCan_platformDeleteContext(void* platform)
{
    if (platform) XFree_System(platform);
}

bool XDeviceCan_platformOpen(void* platform)
{
    XDeviceCanStub* stub = (XDeviceCanStub*)platform;
    if (!stub || stub->m_open) return false;
    stub->m_open = true;   /* 打开态可模拟，硬件操作一律 Unsupported */
    return true;
}

void XDeviceCan_platformClose(void* platform)
{
    XDeviceCanStub* stub = (XDeviceCanStub*)platform;
    if (stub) {
        stub->m_open = false;
        stub->m_started = false;
    }
}

bool XDeviceCan_platformStart(void* platform)
{
    (void)platform;
    return false;   /* Unsupported */
}

void XDeviceCan_platformStop(void* platform)
{
    XDeviceCanStub* stub = (XDeviceCanStub*)platform;
    if (stub) stub->m_started = false;
}

XCanIoResult XDeviceCan_platformSend(void* platform, const XCanFrame* frame, int32_t timeoutMs)
{
    (void)platform; (void)frame; (void)timeoutMs;
    return XCanIoResult_Error;
}

XCanIoResult XDeviceCan_platformReceive(void* platform, XCanFrame* frame, int32_t timeoutMs)
{
    (void)platform; (void)frame; (void)timeoutMs;
    return XCanIoResult_Error;
}

bool XDeviceCan_platformGetStatus(void* platform, XCanStatus* status)
{
    XDeviceCanStub* stub = (XDeviceCanStub*)platform;
    if (!status) return false;
    XMemset(status, 0, sizeof(*status));
    status->m_state = stub && stub->m_started ? XCanBusState_Stopped
                                              : XCanBusState_Unknown;
    status->m_receiveErrorCount = UINT32_MAX;
    status->m_transmitErrorCount = UINT32_MAX;
    status->m_rxPending = UINT32_MAX;
    status->m_txPending = UINT32_MAX;
    return true;
}

XCanFeatures XDeviceCan_platformFeatures(void* platform)
{
    (void)platform;
    return XCanFeature_None;
}

bool XDeviceCan_platformAddFilter(void* platform, const XCanFilter* filter, uint32_t* filterId)
{
    (void)platform; (void)filter; (void)filterId;
    return false;
}

bool XDeviceCan_platformRemoveFilter(void* platform, uint32_t filterId)
{
    (void)platform; (void)filterId;
    return false;
}

bool XDeviceCan_platformRecoverBus(void* platform)
{
    (void)platform;
    return false;
}

bool XDeviceCan_platformClearTransmitQueue(void* platform)
{
    (void)platform;
    return false;
}

bool XDeviceCan_platformClearReceiveQueue(void* platform)
{
    (void)platform;
    return false;
}

void XDeviceCan_platformClearFilters(void* platform)
{
    (void)platform;
}

#endif /* XDEVICE_ON && XDEVICE_CAN_ON && !XDEVICE_CAN_PLATFORM_ON */
