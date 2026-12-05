/**
 * @file usb_enum_probe.c
 * @brief 诊断：列出框架 XDeviceUsbHost 能枚举到的所有 USB 设备 VID/PID。
 * 用于查明 candleLight (1D50:606F) 为何 open 失败。
 */
#include "XDeviceUsbHost.h"
#include "XDevice.h"
#include <stdio.h>
#include <string.h>

static void on_device(void* controller, const XDeviceUsbDeviceInfo* info, void* userData)
{
    (void)controller; (void)userData;
    printf("  VID=%04X PID=%04X class=%02X/%02X/%02X bus=%u addr=%u speed=%d\n",
           info->m_vendorId, info->m_productId,
           info->m_deviceClass, info->m_deviceSubClass, info->m_deviceProtocol,
           (unsigned)info->m_bus, (unsigned)info->m_address, (int)info->m_speed);
}

int main(void)
{
    XDeviceUsbOpenOptions options;
    XDeviceUsbDeviceSelector selector;
    int err = 0;
    XFd fd;

    printf("=== USB Host 枚举诊断 ===\n");
    memset(&options, 0, sizeof(options));
    memset(&selector, 0, sizeof(selector));
    /* 通配 selector：VID/PID=0 表示任意，class/sub/protocol=0xff 任意 */
    selector.m_deviceClass = 0xFFu;
    selector.m_deviceSubClass = 0xFFu;
    selector.m_deviceProtocol = 0xFFu;
    options.m_selector = selector;

    fd = XDeviceUsbHost_open(&options, &err);
    printf("XDeviceUsbHost_open(任意设备) => fd=%lld err=%d\n", (long long)fd, err);
    if (fd == XFD_INVALID) {
        printf("  通配打开都失败——框架找不到任何 USB 设备接口\n");
        return 1;
    }
    printf("枚举到的设备:\n");
    if (!XDeviceUsbHost_enumerate(fd, on_device, NULL))
        printf("  枚举失败\n");
    XDeviceUsbHost_close(fd);
    return 0;
}
