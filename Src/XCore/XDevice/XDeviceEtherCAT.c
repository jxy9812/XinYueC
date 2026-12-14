/**
 * @file       XDeviceEtherCAT.c
 * @brief      EtherCAT 二层原始以太网设备门面实现（平台无关）。
 * @details    全部能力委托 XDeviceEtherCAT_platform* 钩子（Drive 侧实现）。
 *             本文件只做打开选项组装、XFd 生命周期、直接收发转发与 MAC
 *             查询；不包含任何平台头文件/平台 API。
 */
#include "XDeviceEtherCAT.h"

#if XDEVICE_ON && XDEVICE_ETHERCAT_ON

#include "XMemory.h"
#include "XFileDescriptor.h"
#include <string.h>

/* ==================== 虚槽实现 ==================== */

static void ethercatSetOpenError(int* error, int code)
{
    if (error) *error = code;
}

static XDeviceContext* VXDeviceEtherCAT_open(XDevice* self,
                                         const XDeviceOpenOptions* options,
                                         int* error)
{
    const XDeviceEtherCATOpenOptions* ethercatOptions;
    XDeviceEtherCATContext* context;
    static const uint8_t broadcast[6] = { 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu };

    (void)self;
    if (!options) {
        ethercatSetOpenError(error, (int)XDeviceError_InvalidArgument);
        return NULL;
    }
    ethercatOptions = (const XDeviceEtherCATOpenOptions*)options;

    context = (XDeviceEtherCATContext*)XCalloc_System(1, sizeof(*context));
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

    context->m_platform = XDeviceEtherCAT_platformCreateContext(ethercatOptions, error);
    if (!context->m_platform) {
        XFd_free(context->m_base.m_fd);
        XFree_System(context);
        return NULL;
    }
    if (!XDeviceEtherCAT_platformOpen(context->m_platform)) {
        XDeviceEtherCAT_platformDeleteContext(context->m_platform);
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
        (void)XDeviceEtherCAT_platformGetMac(context->m_platform, context->m_sourceMac);

    context->m_base.m_device = self;
    context->m_base.m_state = (uint16_t)XDeviceState_Active;
    context->m_base.m_ioMode = (uint16_t)XDeviceIoMode_Sync;
    context->m_base.m_lastError = (int16_t)XDeviceError_None;
    if (error) *error = (int)XDeviceError_None;
    return &context->m_base;
}

static void VXDeviceEtherCAT_close(XDevice* self, XDeviceContext* handle)
{
    XDeviceEtherCATContext* context = (XDeviceEtherCATContext*)handle;
    (void)self;
    if (!context) return;
    if (context->m_platform) {
        XDeviceEtherCAT_platformClose(context->m_platform);
        XDeviceEtherCAT_platformDeleteContext(context->m_platform);
        context->m_platform = NULL;
    }
    XFree_System(context); /* fd 由 XDevice_close 统一回收 */
}

/* ==================== 类四件套 ==================== */

XVtable* XDeviceEtherCAT_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XDeviceEtherCAT)
    XVTABLE_INHERIT_XCLASS(XDevice);
    XVTABLE_OVERLOAD_DEFAULT(EXDevice_Open, VXDeviceEtherCAT_open);
    XVTABLE_OVERLOAD_DEFAULT(EXDevice_Close, VXDeviceEtherCAT_close);
    XCLASS_SET_CLASS_NAME_DEFAULT("ethercat");
    XCLASS_SHOW_SIZE_DEFAULT(XDeviceEtherCAT);
    return XVTABLE_DEFAULT;
}

void XDeviceEtherCAT_init(XDeviceEtherCAT* self)
{
    if (!self) return;
    memset(((XDevice*)self) + 1, 0, sizeof(*self) - sizeof(XDevice));
    XDevice_init(&self->m_base);
    XClassGetVtable(self) = XDeviceEtherCAT_class_init();
    self->m_base.m_type = XDeviceType_Class;
    self->m_base.m_capabilities = XDeviceCap_None;
}

XDeviceEtherCAT* XDeviceEtherCAT_create(void)
{
    XDeviceEtherCAT* device = (XDeviceEtherCAT*)XMalloc_System(sizeof(*device));
    if (!device) return NULL;
    XDeviceEtherCAT_init(device);
    Set_Class_Memory(device, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(device, true);
    return device;
}

bool XDeviceEtherCAT_register(void)
{
    static bool registered = false;
    static XDeviceEtherCAT g_deviceEtherCAT;
    if (registered) return true;
    XDeviceEtherCAT_init(&g_deviceEtherCAT);
    if (!XDevice_register(&g_deviceEtherCAT.m_base)) return false;
    registered = true;
    return true;
}

/* ==================== 选项 ==================== */

void XDeviceEtherCATOpenOptions_init(XDeviceEtherCATOpenOptions* options)
{
    static const uint8_t broadcast[6] = { 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu };
    if (!options) return;
    memset(options, 0, sizeof(*options));
    memcpy(options->m_destinationMac, broadcast, 6u);
}

/* ==================== 便捷 API ==================== */

static XDeviceEtherCATContext* ethercatContext(XFd fd)
{
    XDevice* device = XDevice_class(fd);
    if (!device || device->m_type != XDeviceType_Class) return NULL;
    return (XDeviceEtherCATContext*)XDevice_handle(fd);
}

bool XDeviceEtherCAT_send(XFd fd, const uint8_t* frame, uint32_t len, int32_t timeoutMs)
{
    XDeviceEtherCATContext* context;
    (void)timeoutMs;
    if (!frame || len == 0u) return false;
    context = ethercatContext(fd);
    if (!context || !context->m_platform) return false;
    return XDeviceEtherCAT_platformSend(context->m_platform, frame, len);
}

int32_t XDeviceEtherCAT_receive(XFd fd, uint8_t* buf, uint32_t cap, int32_t timeoutMs)
{
    XDeviceEtherCATContext* context;
    (void)timeoutMs;
    if (!buf || cap == 0u) return -1;
    context = ethercatContext(fd);
    if (!context || !context->m_platform) return -1;
    return XDeviceEtherCAT_platformReceive(context->m_platform, buf, cap);
}

bool XDeviceEtherCAT_getMac(XFd fd, uint8_t mac[6])
{
    XDeviceEtherCATContext* context;
    if (!mac) return false;
    context = ethercatContext(fd);
    if (!context) return false;
    memcpy(mac, context->m_sourceMac, 6u);
    return true;
}

#endif /* XDEVICE_ON && XDEVICE_ETHERCAT_ON */
