/**
 * @file       XEtherCATPortDevice.c
 * @brief      框架设备门面（XDeviceEtherCAT）支撑的 EtherCAT 端口适配器。
 * @details    本文件是**协议层与平台层之间唯一的接线**：只调用
 *             Src/XCore/XDevice/XDeviceEtherCAT.h 的平台无关 API，不含任何
 *             socket/pcap 头文件或平台 API。平台实现在
 *             Drive/<平台>/Device/EtherCAT/ 下，与 XModbus 的
 *             XSerialPort/XTcpSocket 用法同口径。
 *
 *             收帧由框架 dispatcher poll 回调驱动：每个事件循环圈用
 *             XDeviceEtherCAT_receive(..., timeout=0) 非阻塞抽干，逐帧交给
 *             XEtherCATPort_emitFrame。发送直接 XDeviceEtherCAT_send，不阻塞。
 */
#include "XEtherCATPort.h"
#include "XEtherCATPort_Protected.h"
#include "XEtherCATFrame.h"
#include "XDeviceEtherCAT.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XDEVICE_ON && XDEVICE_ETHERCAT_ON

#include "XAbstractEventDispatcher.h"
#include "XMemory.h"
#include "XString.h"
#include <string.h>

XCLASS_DEFINE_BEGING(XEtherCATPortDevice)
XCLASS_DEFINE_EXTEND_END(XEtherCATPortDevice, XEtherCATPort)

typedef struct XEtherCATPortDevice {
    XEtherCATPort m_base;
    XFd m_fd;
    XHandle m_pollHandle;
    uint8_t m_poll;
    uint8_t m_reserved[7];
} XEtherCATPortDevice;

/* ==================== 收帧泵 ==================== */

static bool xethercatPortDevicePoll(void* user)
{
    XEtherCATPortDevice* self = (XEtherCATPortDevice*)user;
    uint8_t buf[XETHERCAT_MAX_FRAME_LEN];
    bool did = false;
    int i;

    if (!self || self->m_fd == XFD_INVALID) return false;
    for (i = 0; i < 64; ++i) {
        int32_t n = XDeviceEtherCAT_receive(self->m_fd, buf, (uint32_t)sizeof(buf), 0);
        if (n < 0) {
            ++self->m_base.m_stats.m_rxErrors;
            break;
        }
        if (n == 0) break;
        if (n < (int32_t)XETHERCAT_ETH_HEADER_LEN) continue;
        /* 过滤本机发出的帧（Npcap 双向抓包；AF_PACKET 另有 IGNORE_OUTGOING）。 */
        if (memcmp(buf + 6u, self->m_base.m_srcMac, 6u) == 0) continue;
        XEtherCATPort_emitFrame(&self->m_base, buf, (uint32_t)n);
        did = true;
    }
    return did;
}

/* ==================== 虚槽 ==================== */

static bool VXEtherCATPortDevice_open(XEtherCATPort* base)
{
    XEtherCATPortDevice* self = (XEtherCATPortDevice*)base;
    XDeviceEtherCATOpenOptions options;
    XString* target;
    XFd fd;
    int err = 0;

    if (!self) return false;
    if (self->m_fd != XFD_INVALID) return true;
    if (!base->m_ifName[0]) {
        XEtherCATPort_setLastError(base, "未指定网口名/设备名");
        return false;
    }
    target = XString_create_utf8(base->m_ifName);
    if (!target) {
        XEtherCATPort_setLastError(base, "接口名分配失败");
        return false;
    }
    XDeviceEtherCATOpenOptions_init(&options);
    options.m_base.m_target = target;
    memcpy(options.m_sourceMac, base->m_srcMac, 6u);
    memcpy(options.m_destinationMac, base->m_dstMac, 6u);

    fd = XDeviceEtherCAT_open(&options, &err);
    XClassDelete(target);
    if (fd == XFD_INVALID) {
        XEtherCATPort_setLastError(base, "XDeviceEtherCAT 打开失败（网口/Npcap 不可用）");
        return false;
    }
    self->m_fd = fd;
    (void)XDeviceEtherCAT_getMac(fd, base->m_srcMac);

    self->m_pollHandle = XAbstractEventDispatcher_addPollCallback(
        xethercatPortDevicePoll, self);
    if (!self->m_pollHandle) {
        XDeviceEtherCAT_close(self->m_fd);
        self->m_fd = XFD_INVALID;
        XEtherCATPort_setLastError(base, "无法注册事件循环收帧回调");
        return false;
    }
    self->m_poll = 1u;
    XEtherCATPort_setLastError(base, "");
    return true;
}

static void VXEtherCATPortDevice_close(XEtherCATPort* base)
{
    XEtherCATPortDevice* self = (XEtherCATPortDevice*)base;
    if (!self) return;
    if (self->m_poll && self->m_pollHandle) {
        XAbstractEventDispatcher_removePollCallback(self->m_pollHandle);
        self->m_pollHandle = NULL;
        self->m_poll = 0u;
    }
    if (self->m_fd != XFD_INVALID) {
        XDeviceEtherCAT_close(self->m_fd);
        self->m_fd = XFD_INVALID;
    }
}

static bool VXEtherCATPortDevice_sendFrame(XEtherCATPort* base, const uint8_t* frame, uint32_t len)
{
    XEtherCATPortDevice* self = (XEtherCATPortDevice*)base;
    if (!self || self->m_fd == XFD_INVALID) return false;
    return XDeviceEtherCAT_send(self->m_fd, frame, len, 0);
}

static void VXEtherCATPortDevice_deinit(XObject* obj)
{
    XEtherCATPortDevice* self = (XEtherCATPortDevice*)obj;
    if (!self) return;
    VXEtherCATPortDevice_close(&self->m_base);
    XClass_Deinit_Parent(XObject, obj);
}

/* ==================== 类四件套 ==================== */

static XVtable* XEtherCATPortDevice_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XEtherCATPortDevice)
    XVTABLE_INHERIT_XCLASS(XEtherCATPort);
    XVTABLE_OVERLOAD_DEFAULT(EXEtherCATPort_Open, VXEtherCATPortDevice_open);
    XVTABLE_OVERLOAD_DEFAULT(EXEtherCATPort_Close, VXEtherCATPortDevice_close);
    XVTABLE_OVERLOAD_DEFAULT(EXEtherCATPort_SendFrame, VXEtherCATPortDevice_sendFrame);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXEtherCATPortDevice_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(XEtherCATPortDevice);
    return XVTABLE_DEFAULT;
}

static void XEtherCATPortDevice_init(XEtherCATPortDevice* self)
{
    if (!self) return;
    XEtherCATPort_init(&self->m_base);
    memset((uint8_t*)self + sizeof(XEtherCATPort), 0,
           sizeof(*self) - sizeof(XEtherCATPort));
    XClassGetVtable(self) = XEtherCATPortDevice_class_init();
    self->m_fd = XFD_INVALID;
}

XEtherCATPort* XEtherCATPortDevice_create(const char* ifName)
{
    XEtherCATPortDevice* self;
    if (!ifName || ifName[0] == '\0') return NULL;
    self = (XEtherCATPortDevice*)XMemory_calloc(1, sizeof(XEtherCATPortDevice),
                                            XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XEtherCATPortDevice_init(self);
    Set_Class_Memory((XObject*)self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap((XObject*)self, true);
    if (!XEtherCATPort_setInterfaceName(&self->m_base, ifName)) {
        XClassDelete((XClass*)self);
        return NULL;
    }
    return &self->m_base;
}

#else /* 平台设备门面被裁剪：工厂返回 NULL，调用方回落到虚拟口 */

XEtherCATPort* XEtherCATPortDevice_create(const char* ifName)
{
    (void)ifName;
    return NULL;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XDEVICE_ON && XDEVICE_ETHERCAT_ON */
