/**
 * @file       XDeviceEth.c
 * @brief      EtherCAT 二层原始以太网设备门面实现（平台无关）。
 * @details    全部能力委托 XDeviceEth_platform* 钩子（Drive 侧实现）。
 *             本文件只做打开选项组装、XFd 生命周期、直接收发转发与 MAC
 *             查询；不包含任何平台头文件/平台 API。
 */
#include "XDeviceEth.h"

#if XDEVICE_ON && XDEVICE_ETH_ON

#include "XMemory.h"
#include "XFileDescriptor.h"
#include <string.h>

/* ==================== 虚槽实现 ==================== */

static void ethercatSetOpenError(int* error, int code)
{
    if (error) *error = code;
}

static XDeviceContext* VXDeviceEth_open(XDevice* self,
                                         const XDeviceOpenOptions* options,
                                         int* error)
{
    const XDeviceEthOpenOptions* ethercatOptions;
    XDeviceEthContext* context;
    static const uint8_t broadcast[6] = { 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu };

    (void)self;
    if (!options) {
        ethercatSetOpenError(error, (int)XDeviceError_InvalidArgument);
        return NULL;
    }
    ethercatOptions = (const XDeviceEthOpenOptions*)options;

    context = (XDeviceEthContext*)XCalloc_System(1, sizeof(*context));
    if (!context) {
        ethercatSetOpenError(error, (int)XDeviceError_OutOfMemory);
        return NULL;
    }
    context->m_base.m_fd = XFd_alloc(XFD_TYPE_CLASS, &context->m_base, NULL);
    if (context->m_base.m_fd == XFD_INVALID) {
        XFree_System(context);
        ethercatSetOpenError(error, (int)XDeviceError_OutOfMemory);
        return NULL;
    }

    context->m_platform = XDeviceEth_platformCreateContext(ethercatOptions, error);
    if (!context->m_platform) {
        XFd_free(context->m_base.m_fd);
        XFree_System(context);
        return NULL;
    }
    if (!XDeviceEth_platformOpen(context->m_platform)) {
        XDeviceEth_platformDeleteContext(context->m_platform);
        XFd_free(context->m_base.m_fd);
        XFree_System(context);
        if (error && *error == 0) *error = (int)XDeviceError_IoFail;
        return NULL;
    }

    memcpy(context->m_sourceMac, ethercatOptions->m_sourceMac, 6u);
    memcpy(context->m_destinationMac, ethercatOptions->m_destinationMac, 6u);
    if (memcmp(context->m_destinationMac, "\0\0\0\0\0\0", 6u) == 0)
        memcpy(context->m_destinationMac, broadcast, 6u);
    if (memcmp(context->m_sourceMac, "\0\0\0\0\0\0", 6u) == 0)
        (void)XDeviceEth_platformGetMac(context->m_platform, context->m_sourceMac);

    context->m_base.m_device = self;
    context->m_base.m_state = (uint16_t)XDeviceState_Active;
    context->m_base.m_ioMode = (uint16_t)XDeviceIoMode_Sync;
    context->m_base.m_lastError = (int16_t)XDeviceError_None;
    if (error) *error = (int)XDeviceError_None;
    return &context->m_base;
}

static void VXDeviceEth_close(XDevice* self, XDeviceContext* handle)
{
    XDeviceEthContext* context = (XDeviceEthContext*)handle;
    (void)self;
    if (!context) return;
    if (context->m_platform) {
        XDeviceEth_platformClose(context->m_platform);
        XDeviceEth_platformDeleteContext(context->m_platform);
        context->m_platform = NULL;
    }
    XFree_System(context); /* fd 由 XDevice_close 统一回收 */
}

/* ==================== 类四件套 ==================== */

XVtable* XDeviceEth_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XDeviceEth)
    XVTABLE_INHERIT_XCLASS(XDevice);
    XVTABLE_OVERLOAD_DEFAULT(EXDevice_Open, VXDeviceEth_open);
    XVTABLE_OVERLOAD_DEFAULT(EXDevice_Close, VXDeviceEth_close);
    XCLASS_SET_CLASS_NAME_DEFAULT("eth");
    XCLASS_SHOW_SIZE_DEFAULT(XDeviceEth);
    return XVTABLE_DEFAULT;
}

void XDeviceEth_init(XDeviceEth* self)
{
    if (!self) return;
    memset(((XDevice*)self) + 1, 0, sizeof(*self) - sizeof(XDevice));
    XDevice_init(&self->m_base);
    XClassGetVtable(self) = XDeviceEth_class_init();
    self->m_base.m_type = XDeviceType_Class;
    self->m_base.m_capabilities = XDeviceCap_None;
}

XDeviceEth* XDeviceEth_create(void)
{
    XDeviceEth* device = (XDeviceEth*)XMalloc_System(sizeof(*device));
    if (!device) return NULL;
    XDeviceEth_init(device);
    Set_Class_Memory(device, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(device, true);
    return device;
}

bool XDeviceEth_register(void)
{
    static bool registered = false;
    static XDeviceEth g_deviceEtherCAT;
    if (registered) return true;
    XDeviceEth_init(&g_deviceEtherCAT);
    if (!XDevice_register(&g_deviceEtherCAT.m_base)) return false;
    registered = true;
    return true;
}

/* ==================== 选项 ==================== */

void XDeviceEthOpenOptions_init(XDeviceEthOpenOptions* options)
{
    static const uint8_t broadcast[6] = { 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu };
    if (!options) return;
    memset(options, 0, sizeof(*options));
    memcpy(options->m_destinationMac, broadcast, 6u);
    options->m_etherType = XDEVICE_ETH_ETHERTYPE_DEFAULT;
}

/* ==================== 便捷 API ==================== */

static XDeviceEthContext* ethercatContext(XFd fd)
{
    XDevice* device = XDevice_class(fd);
    if (!device || device->m_type != XDeviceType_Class) return NULL;
    return (XDeviceEthContext*)XDevice_handle(fd);
}

bool XDeviceEth_send(XFd fd, const uint8_t* frame, uint32_t len, int32_t timeoutMs)
{
    XDeviceEthContext* context;
    (void)timeoutMs;
    if (!frame || len == 0u) return false;
    context = ethercatContext(fd);
    if (!context || !context->m_platform) return false;
    return XDeviceEth_platformSend(context->m_platform, frame, len);
}

bool XDeviceEth_setMacFilter(XFd fd, const uint8_t mac[6])
{
    XDeviceEthContext* context = ethercatContext(fd);
    if (!context || !context->m_platform) return false;
    return XDeviceEth_platformSetMacFilter(context->m_platform, mac);
}

int XDeviceEth_dispatchBatch(XFd fd, XDeviceEthPktCb cb, void* user, int maxPackets)
{
    XDeviceEthContext* context = ethercatContext(fd);
    if (!context || !context->m_platform || !cb) return -1;
    return XDeviceEth_platformDispatchBatch(context->m_platform, cb, user, maxPackets);
}

intptr_t XDeviceEth_waitable(XFd fd)
{
    XDeviceEthContext* context = ethercatContext(fd);
    if (!context || !context->m_platform) return -1;
    return XDeviceEth_platformWaitable(context->m_platform);
}

int32_t XDeviceEth_receive(XFd fd, uint8_t* buf, uint32_t cap, int32_t timeoutMs)
{
    XDeviceEthContext* context;
    (void)timeoutMs;
    if (!buf || cap == 0u) return -1;
    context = ethercatContext(fd);
    if (!context || !context->m_platform) return -1;
    return XDeviceEth_platformReceive(context->m_platform, buf, cap);
}

bool XDeviceEth_getMac(XFd fd, uint8_t mac[6])
{
    XDeviceEthContext* context;
    if (!mac) return false;
    context = ethercatContext(fd);
    if (!context) return false;
    memcpy(mac, context->m_sourceMac, 6u);
    return true;
}

#endif /* XDEVICE_ON && XDEVICE_ETH_ON */
