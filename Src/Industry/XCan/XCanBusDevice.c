#include "XCan_config.h"
#include "XDeviceCan.h"
#include "XAbstractEventDispatcher.h"
#if XPROTOCOL_ON
#if XCAN_ON
#if XCAN_DEVICE_ON
#include "XCanBusDevice.h"
#include "XCanBusDevice_Protected.h"
#include "XMemory.h"
#include "XString.h"
#include "XVariant.h"
#include "XMutex.h"
#include "XThread.h"
#include "XCoreApplication.h"
#include <string.h>

// =============== 虚函数前置声明 ===============
static void VXCanBusDevice_deinit(XCanBusDevice* dev);
static bool VXCanBusDevice_writeFrame(XCanBusDevice* dev, const XCanBusFrame* frame);
static XString* VXCanBusDevice_interpretErrorFrame(XCanBusDevice* dev, const XCanBusFrame* errorFrame);
static void VXCanBusDevice_resetController(XCanBusDevice* dev);
static bool VXCanBusDevice_hasBusStatus(const XCanBusDevice* dev);
static XCanBusDevice_CanBusStatus VXCanBusDevice_busStatus(XCanBusDevice* dev);
static bool VXCanBusDevice_deviceInfo(XCanBusDevice* dev, XCanBusDeviceInfo* info);

// =============== 辅助函数 ===============
static const char* errorToString(XCanBusDevice_Error err)
{
    switch (err) {
    case XCanBusDevice_NoError:             return "No error";
    case XCanBusDevice_ReadError:           return "Read error";
    case XCanBusDevice_WriteError:          return "Write error";
    case XCanBusDevice_ConnectionError:     return "Connection error";
    case XCanBusDevice_ConfigurationError:  return "Configuration error";
    case XCanBusDevice_UnknownError:        return "Unknown error";
    case XCanBusDevice_OperationError:      return "Operation error";
    case XCanBusDevice_TimeoutError:        return "Timeout error";
    default:                                return "Undefined error";
    }
}

// =============== 配置条目辅助函数 ===============
/* 元素析构/拷贝回调：条目持有 XVariant* m_value（属主为条目），容器
   清表/深拷贝时逐条释放或克隆，防按位浅拷共享 m_value 指针（泄漏战役
   恢复：远端按 base 态"无调用点"审计删除，本地 init 注册使其实际复活）。 */
static void configEntryDeinit(void* entry)
{
    XCanBusDevice_ConfigEntry* e = (XCanBusDevice_ConfigEntry*)entry;
    if (e->m_value) {
        XClassDelete((XVariant*)e->m_value);
        e->m_value = NULL;
    }
}

static void configEntryCopy(void* dest, const void* src)
{
    const XCanBusDevice_ConfigEntry* s = (const XCanBusDevice_ConfigEntry*)src;
    XCanBusDevice_ConfigEntry* d = (XCanBusDevice_ConfigEntry*)dest;
    d->m_key = s->m_key;
    if (s->m_value)
        d->m_value = XVariant_create_copy((const XVariant*)s->m_value);
    else
        d->m_value = NULL;
}

// =============== XDeviceCan 门面后端（默认虚槽实现的硬件路径） ===============
/* 帧转换：XCanBusFrame（Qt 风格）-> XCanFrame（设备层）。错误帧不可发送。 */
static bool nativeToPlatform(const XCanBusFrame* frame, XCanFrame* out)
{
    const XByteArray* payload;
    size_t length;
    XCanBusFrame_FrameType type;
    if (!frame || !out) return false;
    type = XCanBusFrame_frameType(frame);
    if (type == XCanBusFrame_ErrorFrame) return false;
    payload = XCanBusFrame_payload_const(frame);
    length = payload ? XByteArray_size_base(payload) : 0u;
    if (length > XCAN_CLASSIC_DATA_LENGTH) return false;   /* CAN FD 未支持 */
    XMemset(out, 0, sizeof(*out));
    out->m_id = XCanBusFrame_frameId(frame) &
                (XCanBusFrame_hasExtendedFrameFormat(frame) ?
                 XCAN_EXTENDED_ID_MAX : XCAN_STANDARD_ID_MAX);
    out->m_idFormat = XCanBusFrame_hasExtendedFrameFormat(frame)
                          ? XCanIdFormat_Extended : XCanIdFormat_Standard;
    out->m_type = type == XCanBusFrame_RemoteRequestFrame
                      ? XCanFrameType_Remote : XCanFrameType_Data;
    out->m_dlc = XCAN_DLC_AUTO;
    out->m_length = (uint8_t)length;
    if (length > 0u && payload)
        XMemcpy(out->m_data, XByteArray_data((XByteArray*)(uintptr_t)payload), length);
    return true;
}

/* 帧转换：XCanFrame（设备层）-> XCanBusFrame（Qt 风格，堆分配）。 */
static XCanBusFrame* nativeFromPlatform(const XCanFrame* in)
{
    XCanBusFrame* frame;
    if (!in) return NULL;
    if (in->m_type == XCanFrameType_Remote)
        frame = XCanBusFrame_create(XCanBusFrame_RemoteRequestFrame);
    else if (in->m_type == XCanFrameType_Error)
        frame = XCanBusFrame_create(XCanBusFrame_ErrorFrame);
    else
        frame = XCanBusFrame_create_with_data(in->m_id, in->m_data, in->m_length);
    if (!frame) return NULL;
    XCanBusFrame_setFrameId(frame, in->m_id);
    XCanBusFrame_setExtendedFrameFormat(
        frame, in->m_idFormat == XCanIdFormat_Extended);
    return frame;
}

/* 收帧泵（dispatcher pollCallback）：非阻塞抽干门面队列，批量入队发信号。 */
static void VXCanBusDevice_pumpFrames(XCanBusDevice* dev)
{
    XVector* batch;
    int burst;
    if (!dev || dev->m_nativeFd == XFD_INVALID) return;
    batch = XVector_Create(XCanBusFrame*);
    if (!batch) return;
    for (burst = 0; burst < 16; ++burst) {
        XCanFrame xframe = XCAN_FRAME_INIT;
        XCanBusFrame* frame;
        if (XDeviceCan_receive(dev->m_nativeFd, &xframe, 0) != XCanIoResult_Success)
            break;
        frame = nativeFromPlatform(&xframe);
        if (!frame) break;
        {
            XCanBusFrame* slot = frame;
            XVector_push_back_1_base(batch, &slot);
        }
    }
    if (XVector_size_base(batch) > 0u)
        XCanBusDevice_enqueueReceivedFrames(dev, batch);   /* 内部深拷贝 + 发信号 */
    {
        size_t i;
        size_t count = XVector_size_base(batch);
        for (i = 0u; i < count; ++i) {
            XCanBusFrame** frame = (XCanBusFrame**)XVector_at_base(batch, i);
            if (frame && *frame) XCanBusFrame_delete(*frame);
        }
        XClassDelete(batch);
    }
}

static bool VXCanBusDevice_pumpTrampoline(void* userData)
{
    VXCanBusDevice_pumpFrames((XCanBusDevice*)userData);
    return true;
}

/* 打开默认实现：配置键 -> XDeviceCanOpenOptions -> 门面 open（即启动）。
 * 成功后 setState(Connected) 并注册收帧泵。 */
static bool VXCanBusDevice_open(XCanBusDevice* dev)
{
    XDeviceCanOpenOptions options;
    void* variant;
    uint32_t bitrate = 500000u;
    bool loopback = false;
    int openError = 0;
    XString* target;

    if (!dev || dev->m_nativeFd != XFD_INVALID) return false;

    variant = XCanBusDevice_configurationParameter(dev, XCanBusDevice_BitRateKey);
    if (variant) {
        uint32_t value = XVariant_toUint32((const XVariant*)variant);
        XClassDelete(variant);
        if (value != 0u) bitrate = value;
    }
    variant = XCanBusDevice_configurationParameter(dev, XCanBusDevice_LoopbackKey);
    if (variant) {
        loopback = XVariant_toBool((const XVariant*)variant) != false;
        XClassDelete(variant);
    }

    variant = XCanBusDevice_configurationParameter(dev, XCanBusDevice_InterfaceNameKey);
    if (variant) {
        /* 接口名经 XVariantType_ByteArray 打包（UTF-8 字节串，含结尾 '\0'，
         * 由写入口径保证）；读出后转 XString 交给门面 target。
         * 注意 ifname 指向本拷贝件的内部缓冲，必须先建 target 再释放
         * 拷贝件（先删后用=UAF，Debug 堆 0xDD 填充直接 AV——E 段实锅）。 */
        const char* ifname = (const char*)XVariant_data((XVariant*)variant);
        const size_t ifsize = XVariant_dataSize((XVariant*)variant);
        if (ifname && ifsize > 0u)
            target = XString_create_utf8(ifname);
        else
            target = XString_create_utf8("can0");
        XClassDelete(variant);
    }
    else {
        target = XString_create_utf8("can0");
    }

    XDeviceCanOpenOptions_init(&options);
    options.m_bitrate = bitrate;
    options.m_mode = loopback ? XCanMode_Loopback : XCanMode_Normal;
    options.m_base.m_target = target;
    /* 采样点：默认 875‰；部分廉价模块的控制器需更早采样（中盛模块实测
     * 750‰ 才应答——2026-12-05 采样点兼容性实锅），经配置键指定。 */
    options.m_samplePointPermille = 875u;
    variant = XCanBusDevice_configurationParameter(dev, XCanBusDevice_SamplePointKey);
    if (variant) {
        uint32_t sp = XVariant_toUint32((const XVariant*)variant);
        XClassDelete(variant);
        if (sp >= 500u && sp <= 1000u) options.m_samplePointPermille = sp;
    }
    dev->m_nativeFd = XDeviceCan_open(&options, &openError);
    XClassDelete(target);
    if (dev->m_nativeFd == XFD_INVALID) {
        XCanBusDevice_setError(dev, XCanBusDevice_ConnectionError,
                               "can: 打开 CAN 设备失败（未插入/接口不存在）");
        return false;
    }
    dev->m_pollHandle = XAbstractEventDispatcher_addPollCallback(
        VXCanBusDevice_pumpTrampoline, dev);
    if (dev->m_pollHandle == NULL) {
        /* 裸环境（无 dispatcher）：泵注册失败不阻断——receive 等待路径
         * 由设备层兜底泵完成包，调用方仍可轮询 framesAvailable。 */
        dev->m_pollHandle = NULL;
    }
    XCanBusDevice_setState(dev, XCanBusDevice_ConnectedState);
    return true;
}

/* 关闭默认实现：停泵 + 关门面句柄。 */
static void VXCanBusDevice_close(XCanBusDevice* dev)
{
    if (!dev) return;
    if (dev->m_pollHandle != NULL) {
        XAbstractEventDispatcher_removePollCallback(dev->m_pollHandle);
        dev->m_pollHandle = NULL;
    }
    if (dev->m_nativeFd != XFD_INVALID) {
        XDeviceCan_canClose(dev->m_nativeFd);
        dev->m_nativeFd = XFD_INVALID;
    }
    XCanBusDevice_setState(dev, XCanBusDevice_UnconnectedState);
}

// =============== 类初始化 ===============
XVtable* XCanBusDevice_class_init()
{
    XVTABLE_INIT_DEFAULT(XCanBusDevice)
    // 继承 XObject
    XVTABLE_INHERIT_XCLASS(XObject);
    void* table[] = {
        NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL
    };
    XVTABLE_ADD_FUNC_LIST_DEFAULT(table);
    // 重载析构函数
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXCanBusDevice_deinit);
    // open/close 默认实现直通 XDeviceCan 门面（特殊后端可子类重载覆盖）
    XVTABLE_OVERLOAD_DEFAULT(EXCanBusDevice_Open, VXCanBusDevice_open);
    XVTABLE_OVERLOAD_DEFAULT(EXCanBusDevice_Close, VXCanBusDevice_close);
    // 重载虚函数（提供默认实现）
    XVTABLE_OVERLOAD_DEFAULT(EXCanBusDevice_WriteFrame, VXCanBusDevice_writeFrame);
    XVTABLE_OVERLOAD_DEFAULT(EXCanBusDevice_InterpretErrorFrame, VXCanBusDevice_interpretErrorFrame);
    XVTABLE_OVERLOAD_DEFAULT(EXCanBusDevice_ResetController, VXCanBusDevice_resetController);
    XVTABLE_OVERLOAD_DEFAULT(EXCanBusDevice_HasBusStatus, VXCanBusDevice_hasBusStatus);
    XVTABLE_OVERLOAD_DEFAULT(EXCanBusDevice_BusStatus, VXCanBusDevice_busStatus);
    XVTABLE_OVERLOAD_DEFAULT(EXCanBusDevice_DeviceInfo, VXCanBusDevice_deviceInfo);

    XCLASS_SHOW_SIZE_DEFAULT(XCanBusDevice);
    return XVTABLE_DEFAULT;
}

// =============== 创建/初始化 ===============
XCanBusDevice* XCanBusDevice_create_ex(XMemoryType memory)
{
    XCanBusDevice* dev = (XCanBusDevice*)XMemory_malloc(sizeof(XCanBusDevice), memory);
    if (dev) {
        XCanBusDevice_init(dev);
        Set_Class_Memory(dev, memory); Set_Class_IsHeap(dev, true);
    }
    return dev;
}

void XCanBusDevice_init(XCanBusDevice* dev)
{
    if (!dev) return;

    // 初始化基类
    XObject_init((XObject*)dev);
    XClassGetVtable(dev) = XCanBusDevice_class_init();

    // 初始化成员
    dev->m_state = XCanBusDevice_UnconnectedState;
    dev->m_error = XCanBusDevice_NoError;
    dev->m_errorString = NULL;

    // 初始化帧队列
    dev->m_incomingFrames = XVector_Create(XCanBusFrame*);
    dev->m_outgoingFrames = XVector_Create(XCanBusFrame*);

    // 初始化配置参数列表
    dev->m_configOptions = XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, sizeof(XCanBusDevice_ConfigEntry), false);
    /* 注册元素析构：条目持有 XVariant* m_value（属主为条目），
       设备析构清表时逐条释放，防 m_value 整批泄漏 */
    XContainerSetDataDeinitMethod(dev->m_configOptions, configEntryDeinit);
    /* 元素拷贝同步登记（同 XCanMessageDescription 元素回调模式）：
       深拷贝容器时逐条目克隆变体，杜绝按位浅拷共享 m_value 指针 */
    XContainerSetDataCopyMethod(dev->m_configOptions, configEntryCopy);

    dev->m_waitForReceivedEntered = false;
    dev->m_waitForWrittenEntered = false;
    dev->m_nativeFd = XFD_INVALID;
    dev->m_pollHandle = NULL;

    // 初始化接收帧队列互斥锁
    dev->m_incomingFramesGuard = XMutex_create(XLock_NonRecursive);
}

// =============== 析构函数 ===============
static void VXCanBusDevice_deinit(XCanBusDevice* dev)
{
    if (!dev) return;
    VXCanBusDevice_close(dev);   /* 幂等：停泵 + 关门面句柄 */

    // 释放错误字符串
    if (dev->m_errorString) {
        XClassDelete(dev->m_errorString);
        dev->m_errorString = NULL;
    }

    // 释放接收帧队列
    if (dev->m_incomingFrames) {
        size_t inCount = XVector_size_base(dev->m_incomingFrames);
        for (size_t i = 0; i < inCount; i++) {
            XCanBusFrame** frame = (XCanBusFrame**)XVector_at_base(dev->m_incomingFrames, i);
            if (frame && *frame) {
                XCanBusFrame_delete(*frame);
            }
        }
        XClassDelete(dev->m_incomingFrames);
        dev->m_incomingFrames = NULL;
    }

    // 释放发送帧队列
    if (dev->m_outgoingFrames) {
        size_t outCount = XVector_size_base(dev->m_outgoingFrames);
        for (size_t i = 0; i < outCount; i++) {
            XCanBusFrame** frame = (XCanBusFrame**)XVector_at_base(dev->m_outgoingFrames, i);
            if (frame && *frame) {
                XCanBusFrame_delete(*frame);
            }
        }
        XClassDelete(dev->m_outgoingFrames);
        dev->m_outgoingFrames = NULL;
    }

    // 释放配置参数
    if (dev->m_configOptions) {
        XClassDelete(dev->m_configOptions);
        dev->m_configOptions = NULL;
    }

    // 释放互斥锁
    if (dev->m_incomingFramesGuard) {
        XMutex_delete(dev->m_incomingFramesGuard);
        dev->m_incomingFramesGuard = NULL;
    }

    // 调用基类析构
    XClass_Deinit_Parent(XObject, dev);
}

// =============== 配置参数 API ===============
void XCanBusDevice_setConfigurationParameter(XCanBusDevice* dev,
    XCanBusDevice_ConfigurationKey key, XVariant* value)
{
    if (!dev || !value) return;

    // 查找是否已存在相同键
    size_t count = XVector_size_base(dev->m_configOptions);
    for (size_t i = 0; i < count; i++) {
        XCanBusDevice_ConfigEntry* entry = (XCanBusDevice_ConfigEntry*)
            XVector_at_base(dev->m_configOptions, i);
        if (entry && entry->m_key == key) {
            // 更新现有值
            if (entry->m_value) {
                XClassCopy((XVariant*)entry->m_value, (const XVariant*)value);
            } else {
                entry->m_value = XVariant_create_copy((const XVariant*)value);
            }
            return;
        }
    }

    // 添加新条目
    XCanBusDevice_ConfigEntry newEntry;
    newEntry.m_key = key;
    newEntry.m_value = XVariant_create_copy((const XVariant*)value);
    /* 容器经元素拷贝回调接管条目副本；本地原件（含堆上 m_value）
     * 无论插入成败都由本函数收尾，防副本之外的原件泄漏 */
    XVector_push_back_1_base(dev->m_configOptions, &newEntry);
    configEntryDeinit(&newEntry);
}

XVariant* XCanBusDevice_configurationParameter(const XCanBusDevice* dev,
    XCanBusDevice_ConfigurationKey key)
{
    if (!dev) return NULL;

    size_t count = XVector_size_base(dev->m_configOptions);
    for (size_t i = 0; i < count; i++) {
        XCanBusDevice_ConfigEntry* entry = (XCanBusDevice_ConfigEntry*)
            XVector_at_base(dev->m_configOptions, i);
        if (entry && entry->m_key == key && entry->m_value) {
            return XVariant_create_copy((const XVariant*)entry->m_value);
        }
    }
    return NULL;
}

XVector* XCanBusDevice_configurationKeys(const XCanBusDevice* dev)
{
    if (!dev) return XVector_Create(int);

    XVector* keys = XVector_Create(int);
    size_t count = XVector_size_base(dev->m_configOptions);
    for (size_t i = 0; i < count; i++) {
        XCanBusDevice_ConfigEntry* entry = (XCanBusDevice_ConfigEntry*)
            XVector_at_base(dev->m_configOptions, i);
        if (entry) {
            int key = (int)entry->m_key;
            XVector_push_back_1_base(keys, &key);
        }
    }
    return keys;
}

// =============== 帧收发 API ===============
// 默认实现：纯虚函数，返回 false
static bool VXCanBusDevice_writeFrame(XCanBusDevice* dev, const XCanBusFrame* frame)
{
    XCanFrame xframe;
    if (!dev || dev->m_nativeFd == XFD_INVALID) {
        XCanBusDevice_setError(dev, XCanBusDevice_OperationError,
                               "can: 未连接不能发送");
        return false;
    }
    if (!nativeToPlatform(frame, &xframe)) {
        XCanBusDevice_setError(dev, XCanBusDevice_WriteError,
                               "can: 帧不可发送（错误帧/负载超 8 字节）");
        return false;
    }
    if (XDeviceCan_send(dev->m_nativeFd, &xframe, 100) != XCanIoResult_Success) {
        XCanBusDevice_setError(dev, XCanBusDevice_WriteError, "can: 发送失败");
        return false;
    }
    XCanBusDevice_framesWritten_signal(dev, 1);
    return true;
}

bool XCanBusDevice_writeFrame(XCanBusDevice* dev, const XCanBusFrame* frame)
{
    if (!dev || !frame) return false;
    bool (*write_func)(XCanBusDevice*, const XCanBusFrame*) =
        XClassGetVirtualFunc(dev, EXCanBusDevice_WriteFrame,
            bool(*)(XCanBusDevice*, const XCanBusFrame*));
    if (write_func) {
        return write_func(dev, frame);
    }
    return false;
}

// =============== Fix 1+2: readFrame/readAllFrames 添加 ConnectedState 检查 ===============
XCanBusFrame* XCanBusDevice_readFrame(XCanBusDevice* dev)
{
    if (!dev || !dev->m_incomingFrames) return NULL;

    // Qt 行为：未连接时设置 OperationError 并返回无效帧
    if (dev->m_state != XCanBusDevice_ConnectedState) {
        XCanBusDevice_setError(dev, XCanBusDevice_OperationError,
            "Cannot read frame as device is not connected.");
        return NULL;
    }

    XCanBusDevice_clearError(dev);

    // 线程安全：加锁保护接收队列
    if (dev->m_incomingFramesGuard)
        XMutex_lock(dev->m_incomingFramesGuard);

    size_t count = XVector_size_base(dev->m_incomingFrames);
    if (count == 0) {
        if (dev->m_incomingFramesGuard)
            XMutex_unlock(dev->m_incomingFramesGuard);
        return NULL;
    }

    // 取出第一个帧
    XCanBusFrame** frame = (XCanBusFrame**)XVector_at_base(dev->m_incomingFrames, 0);
    XCanBusFrame* result = *frame;
    *frame = NULL; // 防止被释放

    // 从队列中移除
    XVector_removeAt_base(dev->m_incomingFrames, 0);

    if (dev->m_incomingFramesGuard)
        XMutex_unlock(dev->m_incomingFramesGuard);

    return result;
}

XVector* XCanBusDevice_readAllFrames(XCanBusDevice* dev)
{
    if (!dev || !dev->m_incomingFrames) return XVector_Create(XCanBusFrame*);

    // Qt 行为：未连接时设置 OperationError 并返回空列表
    if (dev->m_state != XCanBusDevice_ConnectedState) {
        XCanBusDevice_setError(dev, XCanBusDevice_OperationError,
            "Cannot read frame as device is not connected.");
        return XVector_Create(XCanBusFrame*);
    }

    XCanBusDevice_clearError(dev);

    // 线程安全：加锁保护接收队列
    if (dev->m_incomingFramesGuard)
        XMutex_lock(dev->m_incomingFramesGuard);

    // 移动所有帧到新列表
    XVector* frames = XVector_create_move(dev->m_incomingFrames);
    /* 被搬空的旧外壳仍由创建者（本对象）释放（move 后源对象的清理责任） */
    XClassDelete((XClass*)dev->m_incomingFrames);
    dev->m_incomingFrames = XVector_Create(XCanBusFrame*);

    if (dev->m_incomingFramesGuard)
        XMutex_unlock(dev->m_incomingFramesGuard);

    return frames;
}

int64_t XCanBusDevice_framesAvailable(const XCanBusDevice* dev)
{
    if (!dev || !dev->m_incomingFrames) return 0;

    // 线程安全：加锁保护
    int64_t count = 0;
    if (dev->m_incomingFramesGuard)
        XMutex_lock(dev->m_incomingFramesGuard);

    count = (int64_t)XVector_size_base(dev->m_incomingFrames);

    if (dev->m_incomingFramesGuard)
        XMutex_unlock(dev->m_incomingFramesGuard);

    return count;
}

int64_t XCanBusDevice_framesToWrite(const XCanBusDevice* dev)
{
    if (!dev || !dev->m_outgoingFrames) return 0;
    return (int64_t)XVector_size_base(dev->m_outgoingFrames);
}

// =============== 控制器管理 API ===============
static void VXCanBusDevice_resetController(XCanBusDevice* dev)
{
    if (dev && dev->m_nativeFd != XFD_INVALID)
        (void)XDeviceCan_recoverBus(dev->m_nativeFd);
}

void XCanBusDevice_resetController(XCanBusDevice* dev)
{
    if (!dev) return;
    void (*reset_func)(XCanBusDevice*) =
        XClassGetVirtualFunc(dev, EXCanBusDevice_ResetController,
            void(*)(XCanBusDevice*));
    if (reset_func) {
        reset_func(dev);
    }
}

static bool VXCanBusDevice_hasBusStatus(const XCanBusDevice* dev)
{
    return dev && dev->m_nativeFd != XFD_INVALID;
}

bool XCanBusDevice_hasBusStatus(const XCanBusDevice* dev)
{
    if (!dev) return false;
    bool (*has_func)(const XCanBusDevice*) =
        XClassGetVirtualFunc(dev, EXCanBusDevice_HasBusStatus,
            bool(*)(const XCanBusDevice*));
    if (has_func) {
        return has_func(dev);
    }
    return false;
}

static XCanBusDevice_CanBusStatus VXCanBusDevice_busStatus(XCanBusDevice* dev)
{
    XCanStatus status;
    if (!dev || dev->m_nativeFd == XFD_INVALID)
        return XCanBusDevice_CanBusStatus_Unknown;
    if (!XDeviceCan_getStatus(dev->m_nativeFd, &status))
        return XCanBusDevice_CanBusStatus_Unknown;
    switch (status.m_state) {
    case XCanBusState_ErrorActive:  return XCanBusDevice_CanBusStatus_Good;
    case XCanBusState_ErrorWarning: return XCanBusDevice_CanBusStatus_Warning;
    case XCanBusState_ErrorPassive: return XCanBusDevice_CanBusStatus_Error;
    case XCanBusState_BusOff:       return XCanBusDevice_CanBusStatus_BusOff;
    default:                        return XCanBusDevice_CanBusStatus_Unknown;
    }
}

XCanBusDevice_CanBusStatus XCanBusDevice_busStatus(XCanBusDevice* dev)
{
    if (!dev) return XCanBusDevice_CanBusStatus_Unknown;
    XCanBusDevice_CanBusStatus (*status_func)(XCanBusDevice*) =
        XClassGetVirtualFunc(dev, EXCanBusDevice_BusStatus,
            XCanBusDevice_CanBusStatus(*)(XCanBusDevice*));
    if (status_func) {
        return status_func(dev);
    }
    return XCanBusDevice_CanBusStatus_Unknown;
}

// =============== Fix 3: clear() 添加 ConnectedState 检查 ===============
void XCanBusDevice_clear(XCanBusDevice* dev, XCanBusDevice_Direction direction)
{
    if (!dev) return;

    // Qt 行为：未连接时设置 OperationError 并警告
    if (dev->m_state != XCanBusDevice_ConnectedState) {
        XCanBusDevice_setError(dev, XCanBusDevice_OperationError,
            "Cannot clear buffers as device is not connected.");
        return;
    }

    XCanBusDevice_clearError(dev);

    if (direction & XCanBusDevice_Input) {
        // 线程安全：加锁保护接收队列
        if (dev->m_incomingFramesGuard)
            XMutex_lock(dev->m_incomingFramesGuard);

        size_t count = XVector_size_base(dev->m_incomingFrames);
        for (size_t i = 0; i < count; i++) {
            XCanBusFrame** frame = (XCanBusFrame**)XVector_at_base(dev->m_incomingFrames, i);
            if (frame && *frame) {
                XCanBusFrame_delete(*frame);
            }
        }
        XVector_clear_base(dev->m_incomingFrames);

        if (dev->m_incomingFramesGuard)
            XMutex_unlock(dev->m_incomingFramesGuard);
    }

    if (direction & XCanBusDevice_Output) {
        size_t count = XVector_size_base(dev->m_outgoingFrames);
        for (size_t i = 0; i < count; i++) {
            XCanBusFrame** frame = (XCanBusFrame**)XVector_at_base(dev->m_outgoingFrames, i);
            if (frame && *frame) {
                XCanBusFrame_delete(*frame);
            }
        }
        XVector_clear_base(dev->m_outgoingFrames);
    }
}

// =============== Fix 4: waitForFramesWritten/Received 添加递归保护和状态检查 ===============
bool XCanBusDevice_waitForFramesWritten(XCanBusDevice* dev, int msecs)
{
    if (!dev) return false;

    // Qt 行为：防止递归调用
    if (dev->m_waitForWrittenEntered) {
        XCanBusDevice_setError(dev, XCanBusDevice_OperationError,
            "QCanBusDevice::waitForFramesWritten() must not be called recursively.");
        return false;
    }

    // Qt 行为：检查 ConnectedState
    if (dev->m_state != XCanBusDevice_ConnectedState) {
        XCanBusDevice_setError(dev, XCanBusDevice_OperationError,
            "Cannot wait for frames written as device is not connected.");
        return false;
    }

    if (XCanBusDevice_framesToWrite(dev) == 0)
        return false;

    dev->m_waitForWrittenEntered = true;

    // 简单轮询实现
    int elapsed = 0;
    bool result = false;
    while (elapsed < msecs || msecs < 0) {
        if (XCanBusDevice_framesToWrite(dev) == 0) {
            result = true;
            break;
        }
        XThread_msleep(10);
        elapsed += 10;
    }

    dev->m_waitForWrittenEntered = false;

    if (!result) {
        XCanBusDevice_setError(dev, XCanBusDevice_TimeoutError, NULL);
    } else {
        XCanBusDevice_clearError(dev);
    }

    return result;
}

bool XCanBusDevice_waitForFramesReceived(XCanBusDevice* dev, int msecs)
{
    if (!dev) return false;

    // Qt 行为：防止递归调用
    if (dev->m_waitForReceivedEntered) {
        XCanBusDevice_setError(dev, XCanBusDevice_OperationError,
            "QCanBusDevice::waitForFramesReceived() must not be called recursively.");
        return false;
    }

    // Qt 行为：检查 ConnectedState
    if (dev->m_state != XCanBusDevice_ConnectedState) {
        XCanBusDevice_setError(dev, XCanBusDevice_OperationError,
            "Cannot wait for frames received as device is not connected.");
        return false;
    }

    dev->m_waitForReceivedEntered = true;

    // Qt 行为：等待期间运行事件循环——收帧泵（dispatcher pollCallback）只在
    // 事件派发里被调，纯 msleep 轮询在常驻异步读模型下永远等不到帧
    // （2026-12-04 中盛 readRelays 实锅；Qt 真实现同样在等待中泵事件）。
    // 信号在泵内直连派发：订阅方槽可能当场抽干队列，故泵后再查一次。
    int elapsed = 0;
    bool result = false;
    while (elapsed < msecs || msecs < 0) {
        if (XCanBusDevice_framesAvailable(dev) > 0) {
            result = true;
            break;
        }
        XCoreApplication_processEvents(XEventLoop_AllEvents);
        if (XCanBusDevice_framesAvailable(dev) > 0) {
            result = true;
            break;
        }
        XThread_msleep(10);
        elapsed += 10;
    }

    dev->m_waitForReceivedEntered = false;

    if (!result) {
        XCanBusDevice_setError(dev, XCanBusDevice_TimeoutError, NULL);
    } else {
        XCanBusDevice_clearError(dev);
    }

    return result;
}

// =============== 连接管理 API ===============
bool XCanBusDevice_connectDevice(XCanBusDevice* dev)
{
    if (!dev) return false;

    if (dev->m_state != XCanBusDevice_UnconnectedState) {
        XCanBusDevice_setError(dev, XCanBusDevice_ConnectionError,
            "Can not connect an already connected device.");
        return false;
    }

    XCanBusDevice_setState(dev, XCanBusDevice_ConnectingState);

    // 调用 open() 虚函数
    bool (*open_func)(XCanBusDevice*) = XClassGetVirtualFunc(dev,
        EXCanBusDevice_Open, bool(*)(XCanBusDevice*));
    if (!open_func || !open_func(dev)) {
        XCanBusDevice_setState(dev, XCanBusDevice_UnconnectedState);
        return false;
    }

    XCanBusDevice_clearError(dev);
    // Connected 由后端设置 -> 可能通过事件循环延迟
    return true;
}

void XCanBusDevice_disconnectDevice(XCanBusDevice* dev)
{
    if (!dev) return;

    if (dev->m_state == XCanBusDevice_UnconnectedState ||
        dev->m_state == XCanBusDevice_ClosingState) {
        return;
    }

    XCanBusDevice_setState(dev, XCanBusDevice_ClosingState);

    // 调用 close() 虚函数
    void (*close_func)(XCanBusDevice*) = XClassGetVirtualFunc(dev,
        EXCanBusDevice_Close, void(*)(XCanBusDevice*));
    if (close_func) {
        close_func(dev);
    }
}

// =============== 状态/错误查询 API ===============
XCanBusDevice_State XCanBusDevice_state(const XCanBusDevice* dev)
{
    return dev ? dev->m_state : XCanBusDevice_UnconnectedState;
}

XCanBusDevice_Error XCanBusDevice_error(const XCanBusDevice* dev)
{
    return dev ? dev->m_error : XCanBusDevice_UnknownError;
}

// =============== Fix 6: errorString() NoError 返回空字符串 ===============
XString* XCanBusDevice_errorString(const XCanBusDevice* dev)
{
    if (!dev) return XString_create_utf8("Device is NULL");

    // Qt 行为：NoError 时返回空字符串
    if (dev->m_error == XCanBusDevice_NoError)
        return XString_create();

    if (dev->m_errorString) {
        return XString_create_copy(dev->m_errorString);
    }

    return XString_create_fmt_utf8("%s", errorToString(dev->m_error));
}

// 默认实现：纯虚函数
static XString* VXCanBusDevice_interpretErrorFrame(XCanBusDevice* dev, const XCanBusFrame* errorFrame)
{
    (void)dev;
    (void)errorFrame;
    return XString_create();
}

XString* XCanBusDevice_interpretErrorFrame(XCanBusDevice* dev, const XCanBusFrame* errorFrame)
{
    if (!dev || !errorFrame) return XString_create();
    XString* (*interpret_func)(XCanBusDevice*, const XCanBusFrame*) =
        XClassGetVirtualFunc(dev, EXCanBusDevice_InterpretErrorFrame,
            XString*(*)(XCanBusDevice*, const XCanBusFrame*));
    if (interpret_func) {
        return interpret_func(dev, errorFrame);
    }
    return XString_create();
}

static bool VXCanBusNativeDevice_deviceInfoImpl(XCanBusDevice* dev, XCanBusDeviceInfo* info)
{
    if (!dev || !info) return false;
    XCanBusDeviceInfo_init(info);
    info->m_plugin = XString_create_utf8("can");
    info->m_name = XString_create_utf8("can0");
    info->m_description =
        XString_create_utf8("XinYueC native CAN (via XDeviceCan)");
    info->m_channel = 0;
    info->m_hasFlexibleDataRate = false;
    info->m_isVirtual = false;
    return true;
}

static bool VXCanBusDevice_deviceInfo(XCanBusDevice* dev, XCanBusDeviceInfo* info)
{
    return VXCanBusNativeDevice_deviceInfoImpl(dev, info);
}

bool XCanBusDevice_deviceInfo(XCanBusDevice* dev, XCanBusDeviceInfo* info)
{
    if (!dev || !info) return false;
    bool (*info_func)(XCanBusDevice*, XCanBusDeviceInfo*) =
        XClassGetVirtualFunc(dev, EXCanBusDevice_DeviceInfo,
            bool(*)(XCanBusDevice*, XCanBusDeviceInfo*));
    if (info_func) {
        return info_func(dev, info);
    }
    return false;
}

// =============== 受保护的 API（供子类使用）===============
void XCanBusDevice_setState(XCanBusDevice* dev, XCanBusDevice_State newState)
{
    if (!dev || dev->m_state == newState) return;

    dev->m_state = newState;

    // 发射状态改变信号
    XCanBusDevice_stateChanged_signal(dev, newState);
}

void XCanBusDevice_setError(XCanBusDevice* dev, XCanBusDevice_Error error, const char* errorText)
{
    if (!dev) return;

    dev->m_error = error;

    // 释放旧错误字符串
    if (dev->m_errorString) {
        XClassDelete(dev->m_errorString);
        dev->m_errorString = NULL;
    }

    // 设置新错误字符串
    if (errorText) {
        dev->m_errorString = XString_create_fmt_utf8("%s", errorText);
    } else {
        dev->m_errorString = XString_create_fmt_utf8("%s", errorToString(error));
    }

    // 发射错误信号
    XCanBusDevice_errorOccurred_signal(dev, error);
}

void XCanBusDevice_clearError(XCanBusDevice* dev)
{
    if (!dev) return;
    dev->m_error = XCanBusDevice_NoError;
    if (dev->m_errorString) {
        XClassDelete(dev->m_errorString);
        dev->m_errorString = NULL;
    }
}

// =============== Fix 5: enqueueReceivedFrames 添加线程安全保护 ===============
void XCanBusDevice_enqueueReceivedFrames(XCanBusDevice* dev, const XVector* newFrames)
{
    if (!dev || !newFrames || !dev->m_incomingFrames) return;

    // 线程安全：加锁保护接收队列
    if (dev->m_incomingFramesGuard)
        XMutex_lock(dev->m_incomingFramesGuard);

    size_t count = XVector_size_base(newFrames);
    for (size_t i = 0; i < count; i++) {
        XCanBusFrame** frame = (XCanBusFrame**)XVector_at_base(newFrames, i);
        if (frame && *frame) {
            XCanBusFrame* copy = XCanBusFrame_create_copy(*frame);
            if (copy) {
                XVector_push_back_1_base(dev->m_incomingFrames, &copy);
            }
        }
    }

    if (dev->m_incomingFramesGuard)
        XMutex_unlock(dev->m_incomingFramesGuard);

    // 发射帧接收信号
    XCanBusDevice_framesReceived_signal(dev);
}

void XCanBusDevice_enqueueOutgoingFrame(XCanBusDevice* dev, const XCanBusFrame* newFrame)
{
    if (!dev || !newFrame || !dev->m_outgoingFrames) return;

    XCanBusFrame* copy = XCanBusFrame_create_copy(newFrame);
    if (copy) {
        XVector_push_back_1_base(dev->m_outgoingFrames, &copy);
    }
}

XCanBusFrame* XCanBusDevice_dequeueOutgoingFrame(XCanBusDevice* dev)
{
    if (!dev || !dev->m_outgoingFrames) return NULL;

    size_t count = XVector_size_base(dev->m_outgoingFrames);
    if (count == 0) return NULL;

    XCanBusFrame** frame = (XCanBusFrame**)XVector_at_base(dev->m_outgoingFrames, 0);
    XCanBusFrame* result = *frame;
    *frame = NULL;
    XVector_removeAt_base(dev->m_outgoingFrames, 0);
    return result;
}

bool XCanBusDevice_hasOutgoingFrames(const XCanBusDevice* dev)
{
    return dev && dev->m_outgoingFrames &&
        XVector_size_base(dev->m_outgoingFrames) > 0;
}

// =============== 静态工厂方法：创建设备信息 ===============
void XCanBusDevice_createDeviceInfo(XCanBusDeviceInfo* info,
    const char* plugin, const char* name,
    bool isVirtual, bool isFlexibleDataRateCapable)
{
    if (!info) return;
    XCanBusDeviceInfo_init(info);
    if (plugin)  info->m_plugin = XString_create_utf8(plugin);
    if (name)    info->m_name = XString_create_utf8(name);
    info->m_isVirtual = isVirtual;
    info->m_hasFlexibleDataRate = isFlexibleDataRateCapable;
}

void XCanBusDevice_createDeviceInfo_full(XCanBusDeviceInfo* info,
    const char* plugin, const char* name,
    const char* serialNumber, const char* description,
    const char* alias, int channel,
    bool isVirtual, bool isFlexibleDataRateCapable)
{
    if (!info) return;
    XCanBusDeviceInfo_init(info);
    if (plugin)        info->m_plugin = XString_create_utf8(plugin);
    if (name)          info->m_name = XString_create_utf8(name);
    if (serialNumber)  info->m_serialNumber = XString_create_utf8(serialNumber);
    if (description)   info->m_description = XString_create_utf8(description);
    if (alias)         info->m_alias = XString_create_utf8(alias);
    info->m_channel = channel;
    info->m_isVirtual = isVirtual;
    info->m_hasFlexibleDataRate = isFlexibleDataRateCapable;
}

// =============== 虚函数调用接口 ===============
bool XCanBusDevice_open_base(XCanBusDevice* dev)
{
    if (!dev || !XClassGetVtable(dev)) return false;
    bool (*open_func)(XCanBusDevice*) = XClassGetVirtualFunc(dev,
        EXCanBusDevice_Open, bool(*)(XCanBusDevice*));
    if (open_func) return open_func(dev);
    return false;
}

void XCanBusDevice_close_base(XCanBusDevice* dev)
{
    if (!dev || !XClassGetVtable(dev)) return;
    void (*close_func)(XCanBusDevice*) = XClassGetVirtualFunc(dev,
        EXCanBusDevice_Close, void(*)(XCanBusDevice*));
    if (close_func) close_func(dev);
}

// =============== 信号发射 ===============
void* XCanBusDevice_errorOccurred_signal(XCanBusDevice* dev, XCanBusDevice_Error error)
{
    XEmitSignal(dev, XCanBusDevice_errorOccurred_signal,
        XVarList_Create(XVar(XCanBusDevice_Error, error)), NULL,
        NULL, XEVENT_PRIORITY_NORMAL);
}

void* XCanBusDevice_framesReceived_signal(XCanBusDevice* dev)
{
    XEmitSignal(dev, XCanBusDevice_framesReceived_signal,
        NULL, NULL,
        NULL, XEVENT_PRIORITY_NORMAL);
}

void* XCanBusDevice_framesWritten_signal(XCanBusDevice* dev, int64_t framesCount)
{
    XEmitSignal(dev, XCanBusDevice_framesWritten_signal,
        XVarList_Create(XVar(int64_t, framesCount)), NULL,
        NULL, XEVENT_PRIORITY_NORMAL);
}

void* XCanBusDevice_stateChanged_signal(XCanBusDevice* dev, XCanBusDevice_State state)
{
    XEmitSignal(dev, XCanBusDevice_stateChanged_signal,
        XVarList_Create(XVar(XCanBusDevice_State, state)), NULL,
        NULL, XEVENT_PRIORITY_NORMAL);
}

#endif /* XCAN_DEVICE_ON */
#endif /* XCAN_ON */
#endif /* XPROTOCOL_ON */
