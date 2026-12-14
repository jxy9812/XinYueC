/**
 * @file       XDeviceEtherCAT_win32.c
 * @brief      EtherCAT 原始以太网平台钩子（Windows Npcap，动态加载 wpcap.dll）。
 * @details    Winsock 不支持 Ethernet 层原始帧，EtherType 0x88A4 的 EtherCAT
 *             帧必须经 Npcap/WinPcap 收发。本文件只在运行期 LoadLibrary
 *             "wpcap.dll"，不依赖 Npcap SDK 头/导入库；缺少 Npcap 时 open
 *             明确失败。
 *
 *             仍只做打开/关闭/非阻塞收发/MAC 查询；事件循环由上层适配器
 *             的 dispatcher poll 回调抽干（每次 receive 取一帧）。
 */
#include "XDeviceEtherCAT.h"

#if XDEVICE_ON && XDEVICE_ETHERCAT_ON && XDEVICE_ETHERCAT_PLATFORM_ON && XPLATFORM_WINDOWS

#include "XMemory.h"
#include "XString.h"
#include "XStringUtils.h"

#include <winsock2.h>
#include <windows.h>
#include <string.h>
#include <stdlib.h>

/* ---- 最小 libpcap 声明（不依赖 SDK 头/库） ---- */
typedef struct pcap pcap_t;
typedef struct pcap_pkthdr {
    struct timeval ts;
    uint32_t caplen;
    uint32_t len;
} pcap_pkthdr;
typedef struct pcap_if {
    struct pcap_if* next;
    char* name;
    char* description;
    void* addresses;
    uint32_t flags;
} pcap_if_t;

typedef pcap_t* (*pcap_open_live_fn)(const char*, int, int, int, char*);
typedef int (*pcap_setnonblock_fn)(pcap_t*, int, char*);
typedef int (*pcap_next_ex_fn)(pcap_t*, pcap_pkthdr**, const unsigned char**);
typedef int (*pcap_sendpacket_fn)(pcap_t*, const unsigned char*, int);
typedef void (*pcap_close_fn)(pcap_t*);
typedef int (*pcap_findalldevs_fn)(pcap_if_t**, char*);
typedef void (*pcap_freealldevs_fn)(pcap_if_t*);

typedef struct XDeviceEtherCATWin32 {
    char m_deviceName[256];
    HMODULE m_lib;
    pcap_t* m_pcap;
    pcap_open_live_fn m_openLive;
    pcap_setnonblock_fn m_setNonblock;
    pcap_next_ex_fn m_nextEx;
    pcap_sendpacket_fn m_sendPacket;
    pcap_close_fn m_closePcap;
    pcap_findalldevs_fn m_findAll;
    pcap_freealldevs_fn m_freeAll;
    uint8_t m_mac[6];
    uint8_t m_open;
    uint8_t m_reserved[1];
} XDeviceEtherCATWin32;

static void ethercatWin32Unload(XDeviceEtherCATWin32* self)
{
    if (!self) return;
    if (self->m_pcap && self->m_closePcap) {
        self->m_closePcap(self->m_pcap);
        self->m_pcap = NULL;
    }
    if (self->m_lib) {
        FreeLibrary(self->m_lib);
        self->m_lib = NULL;
    }
    self->m_open = 0u;
}

/* ==================== 钩子 ==================== */

void* XDeviceEtherCAT_platformCreateContext(const XDeviceEtherCATOpenOptions* options,
                                        int* error)
{
    XDeviceEtherCATWin32* platform;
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
    platform = (XDeviceEtherCATWin32*)XCalloc_System(1, sizeof(*platform));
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

void XDeviceEtherCAT_platformDeleteContext(void* platform)
{
    XDeviceEtherCATWin32* self = (XDeviceEtherCATWin32*)platform;
    if (!self) return;
    ethercatWin32Unload(self);
    XFree_System(self);
}

bool XDeviceEtherCAT_platformOpen(void* platform)
{
    XDeviceEtherCATWin32* self = (XDeviceEtherCATWin32*)platform;
    char errbuf[256];
    char resolved[256];

    if (!self || self->m_open) return false;
    self->m_lib = LoadLibraryA("wpcap.dll");
    if (!self->m_lib) return false;
    self->m_openLive = (pcap_open_live_fn)(void*)GetProcAddress(self->m_lib, "pcap_open_live");
    self->m_setNonblock = (pcap_setnonblock_fn)(void*)GetProcAddress(self->m_lib, "pcap_setnonblock");
    self->m_nextEx = (pcap_next_ex_fn)(void*)GetProcAddress(self->m_lib, "pcap_next_ex");
    self->m_sendPacket = (pcap_sendpacket_fn)(void*)GetProcAddress(self->m_lib, "pcap_sendpacket");
    self->m_closePcap = (pcap_close_fn)(void*)GetProcAddress(self->m_lib, "pcap_close");
    self->m_findAll = (pcap_findalldevs_fn)(void*)GetProcAddress(self->m_lib, "pcap_findalldevs");
    self->m_freeAll = (pcap_freealldevs_fn)(void*)GetProcAddress(self->m_lib, "pcap_freealldevs");
    if (!self->m_openLive || !self->m_setNonblock || !self->m_nextEx ||
        !self->m_sendPacket || !self->m_closePcap) {
        ethercatWin32Unload(self);
        return false;
    }

    XStrncpy(resolved, self->m_deviceName, sizeof(resolved) - 1u);
    resolved[sizeof(resolved) - 1u] = '\0';
    if (self->m_findAll && self->m_freeAll) {
        pcap_if_t* all = NULL;
        pcap_if_t* it;
        memset(errbuf, 0, sizeof(errbuf));
        if (self->m_findAll(&all, errbuf) == 0) {
            for (it = all; it; it = it->next) {
                if ((it->name && strcmp(it->name, self->m_deviceName) == 0) ||
                    (it->description && strcmp(it->description, self->m_deviceName) == 0)) {
                    if (it->name && strlen(it->name) < sizeof(resolved))
                        XStrcpy(resolved, it->name);
                    break;
                }
            }
            self->m_freeAll(all);
        }
    }

    memset(errbuf, 0, sizeof(errbuf));
    self->m_pcap = self->m_openLive(resolved, 65536, 1, 1, errbuf);
    if (!self->m_pcap) {
        ethercatWin32Unload(self);
        return false;
    }
    memset(errbuf, 0, sizeof(errbuf));
    if (self->m_setNonblock(self->m_pcap, 1, errbuf) != 0) {
        ethercatWin32Unload(self);
        return false;
    }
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

void XDeviceEtherCAT_platformClose(void* platform)
{
    XDeviceEtherCATWin32* self = (XDeviceEtherCATWin32*)platform;
    if (!self) return;
    ethercatWin32Unload(self);
}

bool XDeviceEtherCAT_platformSend(void* platform, const uint8_t* frame, uint32_t len)
{
    XDeviceEtherCATWin32* self = (XDeviceEtherCATWin32*)platform;
    if (!self || !self->m_pcap || !self->m_sendPacket || !frame || len < 14u)
        return false;
    return self->m_sendPacket(self->m_pcap, frame, (int)len) == 0;
}

int32_t XDeviceEtherCAT_platformReceive(void* platform, uint8_t* buf, uint32_t cap)
{
    XDeviceEtherCATWin32* self = (XDeviceEtherCATWin32*)platform;
    pcap_pkthdr* hdr = NULL;
    const unsigned char* data = NULL;
    int rc;

    if (!self || !self->m_pcap || !self->m_nextEx || !buf || cap == 0u)
        return -1;
    rc = self->m_nextEx(self->m_pcap, &hdr, &data);
    if (rc == 0 || rc == -2) return 0;
    if (rc < 0 || !hdr || !data) return -1;
    if (hdr->caplen > cap) return -1;
    memcpy(buf, data, hdr->caplen);
    return (int32_t)hdr->caplen;
}

bool XDeviceEtherCAT_platformGetMac(void* platform, uint8_t mac[6])
{
    XDeviceEtherCATWin32* self = (XDeviceEtherCATWin32*)platform;
    if (!self || !mac) return false;
    memcpy(mac, self->m_mac, 6u);
    return true;
}

#endif /* XDEVICE_ON && XDEVICE_ETHERCAT_ON && XDEVICE_ETHERCAT_PLATFORM_ON && XPLATFORM_WINDOWS */
