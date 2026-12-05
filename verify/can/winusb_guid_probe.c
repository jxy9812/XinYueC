/**
 * @file winusb_guid_probe.c
 * @brief 诊断（纯 Win32 API，仅验证用）：用 GUID_DEVINTERFACE_WINUSB 枚举
 *        接口级路径，确认能否打开 candleLight MI_00 并读到 VID/PID。
 * 若成功，则框架 USB Host 层应增加对该接口类的枚举支持。
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <setupapi.h>
#include <winusb.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stddef.h>

/* GUID_DEVINTERFACE_WINUSB = {dee824ef-729b-4a0e-9c14-b7117d33a817} */
static const GUID GUID_DEVINTERFACE_WINUSB_CUSTOM =
    { 0xdee824ef, 0x729b, 0x4a0e, { 0x9c,0x14,0xb7,0x11,0x7d,0x33,0xa8,0x17 } };

int main(void)
{
    HDEVINFO devInfo;
    SP_DEVICE_INTERFACE_DATA iface;
    DWORD i;
    int found = 0;

    printf("=== WinUSB 接口类 GUID 枚举诊断 ===\n");
    devInfo = SetupDiGetClassDevsW(&GUID_DEVINTERFACE_WINUSB_CUSTOM, NULL, NULL,
                                    DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devInfo == INVALID_HANDLE_VALUE) {
        printf("SetupDiGetClassDevsW 失败 err=%lu\n", (unsigned long)GetLastError());
        return 1;
    }
    iface.cbSize = sizeof(iface);
    for (i = 0; ; ++i) {
        SP_DEVICE_INTERFACE_DETAIL_DATA_W* detail;
        DWORD required = 0;
        HANDLE file;
        WINUSB_INTERFACE_HANDLE usbHandle;
        USB_DEVICE_DESCRIPTOR desc;
        ULONG len = 0;
        if (!SetupDiEnumDeviceInterfaces(devInfo, NULL, &GUID_DEVINTERFACE_WINUSB_CUSTOM, i, &iface))
            break;
        if (!SetupDiGetDeviceInterfaceDetailW(devInfo, &iface, NULL, 0, &required, NULL))
            continue;
        detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W*)calloc(1, required);
        if (!detail) continue;
        detail->cbSize = (DWORD)offsetof(SP_DEVICE_INTERFACE_DETAIL_DATA_W, DevicePath) + sizeof(WCHAR);
        if (!SetupDiGetDeviceInterfaceDetailW(devInfo, &iface, detail, required, NULL, NULL)) {
            free(detail); continue;
        }
        file = CreateFileW(detail->DevicePath, GENERIC_WRITE | GENERIC_READ,
                           FILE_SHARE_WRITE | FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_FLAG_OVERLAPPED, NULL);
        if (file != INVALID_HANDLE_VALUE) {
            if (WinUsb_Initialize(file, &usbHandle)) {
                if (WinUsb_GetDescriptor(usbHandle, USB_DEVICE_DESCRIPTOR_TYPE, 0, 0,
                                         (PUCHAR)&desc, sizeof(desc), &len)) {
                    printf("  WinUSB 接口 #%lu: VID=%04X PID=%04X class=%02X\n",
                           (unsigned long)i, desc.idVendor, desc.idProduct, desc.bDeviceClass);
                    if (desc.idVendor == 0x1D50 && desc.idProduct == 0x606F) {
                        printf("    ^^^ candleLight! 用此接口路径可 WinUsb_Initialize 成功\n");
                        found = 1;
                    }
                } else {
                    printf("  WinUSB 接口 #%lu: GetDescriptor 失败 err=%lu\n",
                           (unsigned long)i, (unsigned long)GetLastError());
                }
                WinUsb_Free(usbHandle);
            } else {
                printf("  WinUSB 接口 #%lu: WinUsb_Initialize 失败 err=%lu\n",
                       (unsigned long)i, (unsigned long)GetLastError());
            }
            CloseHandle(file);
        } else {
            printf("  WinUSB 接口 #%lu: CreateFile 失败 err=%lu\n",
                   (unsigned long)i, (unsigned long)GetLastError());
        }
        free(detail);
    }
    SetupDiDestroyDeviceInfoList(devInfo);
    printf("结论: %s\n", found ? "可用 WinUSB GUID 枚举到 candleLight" : "未找到 candleLight");
    return found ? 0 : 2;
}
