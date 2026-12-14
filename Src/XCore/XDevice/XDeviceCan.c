/**
 * @file       XDeviceCan.c
 * @brief      CAN 总线统一设备类实现（XDevice 体系薄门面）。
 * @details    全部能力委托平台钩子 XDeviceCan_platform*（本文件只声明，
 *             Drive/<平台>/Device/Can/ 实现；Unsupported 提供安全桩）。
 *             本文件只做：
 *               - OpenOptions -> XCanConfig 组装
 *               - open/close 虚槽生命周期（XFd 分配/平台句柄创建销毁）
 *               - Control 命令分派（帧收发/启停/过滤/状态）
 *               - 便捷 API 的 XVarList 打包转发（同 XDeviceUsbHost 口径）
 *             read/write 字节流虚槽不重载（CAN 是帧语义设备，能力位声明
 *             XDeviceCap_None，属性与命令经 control 访问）。
 */
#include "XDeviceCan.h"

#if XDEVICE_ON && XDEVICE_CAN_ON

#include "XMemory.h"
#include "XVarList.h"
#include "XFileDescriptor.h"
#include "XString.h"
#include <stdio.h>
#include <string.h>

#define XDEVICE_CAN_BITRATE_DEF       500000u
#define XDEVICE_CAN_SAMPLEPOINT_DEF   875u

/* ==========================================================================
 * 虚槽实现（V 前缀，框架命名套路）
 * ========================================================================== */
static XDeviceContext* VXDeviceCan_open(XDevice* self, const XDeviceOpenOptions* options, int* error);
static void VXDeviceCan_close(XDevice* self, XDeviceContext* handle);
static bool VXDeviceCan_control(XDevice* self, XDeviceContext* handle, uint32_t command,
                                const XVarList* input, XVarList* output);

static void canSetOpenError(int* error, int code)
{
    if (error) *error = code;
}

static XDeviceCanContext* canContext(XDeviceContext* handle)
{
    return (XDeviceCanContext*)handle;
}

/* 打开：组装 XCanConfig -> 钩子 CreateContext/Open/Start 一气呵成（连接即参与总线，
 * 与 Qt QCanBusDevice connect 语义一致；Stop/Start 命令可再控停）。 */
static XDeviceContext* VXDeviceCan_open(XDevice* self, const XDeviceOpenOptions* options, int* error)
{
    const XDeviceCanOpenOptions* canOptions;
    XDeviceCanContext* context;
    XCanConfig config = XCAN_CONFIG_INIT;
    uint32_t bitrate;

    (void)self;
    if (!options) { canSetOpenError(error, (int)XDeviceError_InvalidArgument); return NULL; }
    canOptions = (const XDeviceCanOpenOptions*)options;
    bitrate = canOptions->m_bitrate ? canOptions->m_bitrate : XDEVICE_CAN_BITRATE_DEF;

    context = (XDeviceCanContext*)XCalloc_System(1, sizeof(*context));
    if (!context) { canSetOpenError(error, (int)XDeviceError_OutOfMemory); return NULL; }
    context->m_base.m_fd = XFd_alloc(XFD_TYPE_CLASS, &context->m_base, NULL);
    if (context->m_base.m_fd == XFD_INVALID) {
        XFree_System(context);
        canSetOpenError(error, (int)XDeviceError_OutOfMemory);
        return NULL;
    }

    XMemset(&config, 0, sizeof(config));
    config = (XCanConfig)XCAN_CONFIG_INIT;
    config.m_channel.m_channel = canOptions->m_channel;
    config.m_nominalTiming.m_bitrate = bitrate;
    config.m_nominalTiming.m_samplePointPermille =
        canOptions->m_samplePointPermille ? canOptions->m_samplePointPermille
                                          : XDEVICE_CAN_SAMPLEPOINT_DEF;
    config.m_mode = canOptions->m_mode;
    config.m_frameFormat = canOptions->m_frameFormat;
    config.m_rxQueueLength = canOptions->m_rxQueueLength;
    config.m_txQueueLength = canOptions->m_txQueueLength;
    config.m_flags = canOptions->m_flags;
    context->m_config = config;

    {
        char nameUtf8[32];
        const char* namePtr = NULL;
        nameUtf8[0] = '\0';
        if (canOptions->m_base.m_target) {
            const char* u8 = XString_toUtf8(canOptions->m_base.m_target);
            if (u8 && u8[0]) {
                size_t len = strlen(u8);
                if (len >= sizeof(nameUtf8)) len = sizeof(nameUtf8) - 1u;
                XMemcpy(nameUtf8, u8, len);
                nameUtf8[len] = '\0';
                namePtr = nameUtf8;
            }
        }
        context->m_platform = XDeviceCan_platformCreateContext(&config, namePtr, error);
    }
    if (!context->m_platform) {
        XFd_free(context->m_base.m_fd);
        XFree_System(context);
        return NULL;   /* 平台钩子已填 error（原生码透传） */
    }
    if (!XDeviceCan_platformOpen(context->m_platform) ||
        !XDeviceCan_platformStart(context->m_platform)) {
        XDeviceCan_platformClose(context->m_platform);
        XDeviceCan_platformDeleteContext(context->m_platform);
        XFd_free(context->m_base.m_fd);
        XFree_System(context);
        if (error && *error == 0) *error = (int)XDeviceError_IoFail;
        return NULL;
    }

    context->m_base.m_device = self;
    context->m_base.m_state = (uint16_t)XDeviceState_Active;
    context->m_base.m_ioMode = (uint16_t)XDeviceIoMode_Sync;
    context->m_base.m_lastError = (int16_t)XDeviceError_None;
    if (error) *error = (int)XDeviceError_None;
    return &context->m_base;
}

static void VXDeviceCan_close(XDevice* self, XDeviceContext* handle)
{
    XDeviceCanContext* context = canContext(handle);
    (void)self;
    if (!context) return;
    if (context->m_platform) {
        XDeviceCan_platformStop(context->m_platform);
        XDeviceCan_platformClose(context->m_platform);
        XDeviceCan_platformDeleteContext(context->m_platform);
        context->m_platform = NULL;
    }
    XFree_System(context);   /* fd 由 XDevice_close 统一回收 */
}

/* Control 命令分派（解包顺序与便捷函数打包顺序逐参一致）。 */
static bool VXDeviceCan_control(XDevice* self, XDeviceContext* handle, uint32_t command,
                                const XVarList* input, XVarList* output)
{
    XDeviceCanContext* context = canContext(handle);
    void* platform;
    bool ok = false;
    (void)self;
    if (!context) return false;
    platform = context->m_platform;
    if (!platform) return false;
    if (!input && command != XDeviceCanCommand_Start &&
        command != XDeviceCanCommand_Stop &&
        command != XDeviceCanCommand_RecoverBus &&
        command != XDeviceCanCommand_ClearTransmitQueue &&
        command != XDeviceCanCommand_ClearReceiveQueue &&
        command != XDeviceCanCommand_GetStatus &&
        command != XDeviceCanCommand_GetFeatures)
        return false;

    switch (command) {
    case XDeviceCanCommand_Start:
        ok = XDeviceCan_platformStart(platform);
        break;
    case XDeviceCanCommand_Stop:
        XDeviceCan_platformStop(platform);
        ok = true;
        break;
    case XDeviceCanCommand_SendFrame: {
        const XCanFrame* frame;
        int32_t timeoutMs;
        if (!input || input->m_size != sizeof(frame) + sizeof(timeoutMs)) break;
        XVarList_start(input);
        frame = XVarList_arg(input, const XCanFrame*);
        timeoutMs = XVarList_arg(input, int32_t);
        ok = XDeviceCan_platformSend(platform, frame, timeoutMs) == XCanIoResult_Success;
        break;
    }
    case XDeviceCanCommand_ReceiveFrame: {
        int32_t timeoutMs;
        XCanFrame frame = XCAN_FRAME_INIT;
        XCanFrame* slot;
        XCanIoResult* resultSlot;
        XCanIoResult platformResult;
        if (!input || !output || input->m_size != sizeof(timeoutMs) ||
            output->m_size != sizeof(XCanFrame*) + sizeof(XCanIoResult*))
            break;
        XVarList_start(input);
        timeoutMs = XVarList_arg(input, int32_t);
        platformResult = XDeviceCan_platformReceive(platform, &frame, timeoutMs);
        XVarList_start(output);
        slot = XVarList_arg(output, XCanFrame*);
        resultSlot = XVarList_arg(output, XCanIoResult*);
        if (slot) *slot = frame;
        if (resultSlot) *resultSlot = platformResult;
        ok = platformResult == XCanIoResult_Success;
        break;
    }
    case XDeviceCanCommand_AddFilter: {
        const XCanFilter* filter;
        uint32_t filterId = 0u;
        uint32_t* slot;
        if (!input || !output || input->m_size != sizeof(filter) ||
            output->m_size != sizeof(filterId))
            break;
        XVarList_start(input);
        filter = XVarList_arg(input, const XCanFilter*);
        ok = XDeviceCan_platformAddFilter(platform, filter, &filterId);
        if (ok) {
            XVarList_start(output);
            slot = XVarList_arg(output, uint32_t*);
            if (slot) *slot = filterId;
        }
        break;
    }
    case XDeviceCanCommand_RemoveFilter: {
        uint32_t filterId;
        if (!input || input->m_size != sizeof(filterId)) break;
        XVarList_start(input);
        filterId = XVarList_arg(input, uint32_t);
        ok = XDeviceCan_platformRemoveFilter(platform, filterId);
        break;
    }
    case XDeviceCanCommand_RecoverBus:
        ok = XDeviceCan_platformRecoverBus(platform);
        break;
    case XDeviceCanCommand_GetStatus: {
        XCanStatus status;
        XCanStatus* slot;
        if (!output || output->m_size != sizeof(XCanStatus*)) break;
        ok = XDeviceCan_platformGetStatus(platform, &status);
        if (ok) {
            XVarList_start(output);
            slot = XVarList_arg(output, XCanStatus*);
            if (slot) *slot = status;
        }
        break;
    }
    case XDeviceCanCommand_GetFeatures: {
        XCanFeatures features;
        XCanFeatures* slot;
        if (!output || output->m_size != sizeof(XCanFeatures*)) break;
        features = XDeviceCan_platformFeatures(platform);
        XVarList_start(output);
        slot = XVarList_arg(output, XCanFeatures*);
        if (slot) *slot = features;
        ok = true;
        break;
    }
    case XDeviceCanCommand_ClearTransmitQueue:
        ok = XDeviceCan_platformClearTransmitQueue(platform);
        break;
    case XDeviceCanCommand_ClearReceiveQueue:
        ok = XDeviceCan_platformClearReceiveQueue(platform);
        break;
    case XDeviceCanCommand_ClearFilters:
        XDeviceCan_platformClearFilters(platform);
        ok = true;
        break;
    default:
        break;
    }
    return ok;
}

/* ==========================================================================
 * 类四件套
 * ========================================================================== */
XCLASS_DEFINE_BEGING(XDeviceCan)
XCLASS_DEFINE_EXTEND_END(XDeviceCan, XDevice)

XVtable* XDeviceCan_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XDeviceCan)
    XVTABLE_INHERIT_XCLASS(XDevice);
    XVTABLE_OVERLOAD_DEFAULT(EXDevice_Open, VXDeviceCan_open);
    XVTABLE_OVERLOAD_DEFAULT(EXDevice_Close, VXDeviceCan_close);
    XVTABLE_OVERLOAD_DEFAULT(EXDevice_Control, VXDeviceCan_control);
    XCLASS_SET_CLASS_NAME_DEFAULT("can");
    XCLASS_SHOW_SIZE_DEFAULT(XDeviceCan);
    return XVTABLE_DEFAULT;
}

void XDeviceCan_init(XDeviceCan* self)
{
    if (!self) return;
    XMemset(((XDevice*)self) + 1, 0, sizeof(*self) - sizeof(XDevice));
    XDevice_init(self);
    XClassGetVtable(self) = XDeviceCan_class_init();
    self->m_base.m_type = XDeviceType_Class;
    self->m_base.m_capabilities = XDeviceCap_None;   /* 帧语义：属性+命令访问 */
}

XDeviceCan* XDeviceCan_create(void)
{
    XDeviceCan* device = (XDeviceCan*)XMalloc_System(sizeof(*device));
    if (!device) return NULL;
    XDeviceCan_init(device);
    Set_Class_Memory(device, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(device, true);
    return device;
}

bool XDeviceCan_register(void)
{
    static bool registered = false;
    static XDeviceCan g_deviceCan;
    if (registered) return true;
    XDeviceCan_init(&g_deviceCan);
    if (!XDevice_register(&g_deviceCan.m_base)) return false;
    registered = true;
    return true;
}

void XDeviceCanOpenOptions_init(XDeviceCanOpenOptions* options)
{
    if (!options) return;
    XMemset(options, 0, sizeof(*options));
    options->m_bitrate = XDEVICE_CAN_BITRATE_DEF;
    options->m_samplePointPermille = XDEVICE_CAN_SAMPLEPOINT_DEF;
    options->m_mode = XCanMode_Normal;
    options->m_frameFormat = XCanFrameFormat_Classical;
}

/* ==========================================================================
 * 便捷 API（XVarList 打包 -> XDevice_control；同 XDeviceUsbHost 口径）
 * ========================================================================== */
static bool canControl(XFd fd, uint32_t command, const XVarList* input, XVarList* output)
{
    return XDevice_control(fd, command, input, output);
}

XCanIoResult XDeviceCan_send(XFd fd, const XCanFrame* frame, int32_t timeoutMs)
{
    XVarList* input;
    bool ok;
    if (!frame) return XCanIoResult_Error;
    input = XVarList_Create(XVar(const XCanFrame*, frame), XVar(int32_t, timeoutMs));
    if (!input) return XCanIoResult_Error;
    ok = canControl(fd, XDeviceCanCommand_SendFrame, input, NULL);
    XVarList_delete(input);
    return ok ? XCanIoResult_Success : XCanIoResult_Error;
}

XCanIoResult XDeviceCan_receive(XFd fd, XCanFrame* frame, int32_t timeoutMs)
{
    XVarList* input;
    XVarList* output;
    XCanIoResult result = XCanIoResult_Error;
    XCanIoResult* resultSlot = &result;
    bool ok;
    if (!frame) return XCanIoResult_Error;
    input = XVarList_Create(XVar(int32_t, timeoutMs));
    output = XVarList_Create(XVar(XCanFrame*, frame), XVar(XCanIoResult*, resultSlot));
    if (!input || !output) {
        if (input) XVarList_delete(input);
        if (output) XVarList_delete(output);
        return XCanIoResult_Error;
    }
    ok = canControl(fd, XDeviceCanCommand_ReceiveFrame, input, output);
    XVarList_delete(output);
    XVarList_delete(input);
    return ok ? XCanIoResult_Success : result;
}

bool XDeviceCan_start(XFd fd)
{
    return canControl(fd, XDeviceCanCommand_Start, NULL, NULL);
}

bool XDeviceCan_stop(XFd fd)
{
    return canControl(fd, XDeviceCanCommand_Stop, NULL, NULL);
}

bool XDeviceCan_getStatus(XFd fd, XCanStatus* status)
{
    XVarList* output;
    bool ok;
    if (!status) return false;
    output = XVarList_Create(XVar(XCanStatus*, status));
    if (!output) return false;
    ok = canControl(fd, XDeviceCanCommand_GetStatus, NULL, output);
    XVarList_delete(output);
    return ok;
}

XCanFeatures XDeviceCan_features(XFd fd)
{
    XVarList* output;
    XCanFeatures features = XCanFeature_None;
    XCanFeatures* slot = &features;
    output = XVarList_Create(XVar(XCanFeatures*, slot));
    if (!output) return XCanFeature_None;
    (void)canControl(fd, XDeviceCanCommand_GetFeatures, NULL, output);
    XVarList_delete(output);
    return features;
}

bool XDeviceCan_addFilter(XFd fd, const XCanFilter* filter, uint32_t* filterId)
{
    XVarList* input;
    XVarList* output;
    uint32_t* slot = filterId;
    bool ok;
    if (!filter) return false;
    input = XVarList_Create(XVar(const XCanFilter*, filter));
    output = XVarList_Create(XVar(uint32_t*, slot));
    if (!input || !output) {
        if (input) XVarList_delete(input);
        if (output) XVarList_delete(output);
        return false;
    }
    ok = canControl(fd, XDeviceCanCommand_AddFilter, input, output);
    XVarList_delete(output);
    XVarList_delete(input);
    return ok;
}

bool XDeviceCan_removeFilter(XFd fd, uint32_t filterId)
{
    XVarList* input;
    bool ok;
    input = XVarList_Create(XVar(uint32_t, filterId));
    if (!input) return false;
    ok = canControl(fd, XDeviceCanCommand_RemoveFilter, input, NULL);
    XVarList_delete(input);
    return ok;
}

bool XDeviceCan_recoverBus(XFd fd)
{
    return canControl(fd, XDeviceCanCommand_RecoverBus, NULL, NULL);
}

void XDeviceCan_clearFilters(XFd fd)
{
    (void)canControl(fd, XDeviceCanCommand_ClearFilters, NULL, NULL);
}

#endif /* XDEVICE_ON && XDEVICE_CAN_ON */
