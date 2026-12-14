#include "XDeviceTimer.h"
#if XDEVICE_ON && XDEVICE_TIMER_ON
#include "XDeviceTimerPrivate.h"
#include "XAbstractEventDispatcher.h"
#include "XAbstractEventDispatcher_Protected.h" /* 解引用 m_d_ptr->m_hrtimerGroup（高精度定时器注册） */
#include "XCoreApplication.h"
#include "XDateTime.h"
#include "XFileDescriptor.h"
#include "XHrTimerGroup.h"
#include "XMemory.h"
#include "XTimerData.h"
#include "XTimeWheelGroup.h"
#include "XVarList.h"
#include "XVariant.h"
#include <string.h>

static XDeviceTimer g_deviceTimer;
/* HrTimerGroup 刻度源：XDateTime 单调纳秒。XHighResTimeFunc 契约返回
 * uint64_t，而 XDateTime_currentNSecsSinceEpoch 返回 int64_t——单调纳秒
 * 在 uint64 量程内恒正，包一层显式定宽转换消函数签名失配。 */
static uint64_t device_timer_nsecs_source(void)
{
    return (uint64_t)XDateTime_currentNSecsSinceEpoch();
}
static XDeviceTimerOpenOptions g_defaultTimerOptions = {
    .m_base = { 0 },
    .m_callback = NULL,
    .m_userData = NULL,
    .m_intervalNs = 0,
    .m_timerType = XTimerType_CoarseTimer,
    .m_singleShot = 0,
    .m_reserved = 0
};
static bool g_deviceTimerInitialized = false;
static bool g_deviceTimerRegistered = false;

static XDeviceContext* VXDeviceTimer_open(XDevice* self,
    const XDeviceOpenOptions* options, int* error);
static void VXDeviceTimer_close(XDevice* self, XDeviceContext* handle);
static bool VXDeviceTimer_setProperty(XDevice* self, XDeviceContext* handle,
    uint32_t property, const XVariant* value);
static bool VXDeviceTimer_getProperty(XDevice* self, XDeviceContext* handle,
    uint32_t property, XVariant* value);
static bool VXDeviceTimer_control(XDevice* self, XDeviceContext* handle,
    uint32_t command, const XVarList* in, XVarList* out);

static XDeviceTimerContext* timerContext(XDeviceContext* handle)
{
    return (XDeviceTimerContext*)handle;
}

static bool timerSetError(XDeviceTimerContext* context, XDeviceError error)
{
    if (context) context->m_base.m_lastError = (int16_t)error;
    return false;
}

static bool timerTypeValid(XTimerType type)
{
    return type == XTimerType_PreciseTimer || type == XTimerType_CoarseTimer ||
        type == XTimerType_VeryCoarseTimer;
}

static void timerExpired(void* userData, XTimerData* timer)
{
    XDeviceTimerContext* context = (XDeviceTimerContext*)userData;
    bool singleShot;
    XDeviceTimerCallback callback;
    void* callbackData;

    if (!context || context->m_base.m_state == (uint16_t)XDeviceState_Closing)
        return;

    singleShot = context->m_singleShot != 0;
    callback = context->m_callback;
    callbackData = context->m_userData;
    if (singleShot) {
        context->m_active = false;
        /* 时间轮会在单次回调后回收节点；红黑树需要先标记删除，
         * 由当前 tick 的收尾阶段释放节点。 */
        if ((XTimerType)context->m_backendType == XTimerType_PreciseTimer)
            (void)XDeviceTimer_cancel(context->m_dispatcher,
                (XTimerType)context->m_backendType, context->m_backendHandle);
        context->m_backendHandle = NULL;
    }
    if (callback) {
        (void)timer;
        callback(callbackData);
    }
}

static bool timerStop(XDeviceTimerContext* context)
{
    bool cancelled = true;
    if (!context) return false;
    if (context->m_backendHandle) {
        cancelled = XDeviceTimer_cancel(context->m_dispatcher,
            (XTimerType)context->m_backendType, context->m_backendHandle);
        context->m_backendHandle = NULL;
    }
    context->m_active = false;
    return cancelled;
}

static bool timerStart(XDeviceTimerContext* context)
{
    XTimerData data;
    XTimerType actualType;
    XHandle handle = NULL;

    if (!context || !context->m_dispatcher || !context->m_callback ||
        context->m_intervalNs <= 0 ||
        !timerTypeValid((XTimerType)context->m_timerType))
        return false;
    if (context->m_active) return true;

    /* Precise 单次节点会在触发后保持一个可取消的脱离状态；重启前先把它
     * 从上一轮生命周期中释放。 */
    if (context->m_backendHandle && !timerStop(context))
        return false;

    XMemset(&data, 0, sizeof(data));
    XTimerData_setTimerId(&data, (XTimerId)context->m_base.m_fd);
    XTimerData_setTimerCallback(&data, timerExpired);
    XTimerData_setUserData(&data, context);
    XTimerData_setSingleShot(&data, context->m_singleShot != 0);
    XTimerData_setAutoDelete(&data, false);

    if (!XDeviceTimer_schedule(context->m_dispatcher, &data, context->m_intervalNs,
            (XTimerType)context->m_timerType, &actualType, &handle) || !handle)
        return false;

    context->m_backendType = (uint32_t)actualType;
    context->m_backendHandle = handle;
    context->m_active = true;
    context->m_base.m_lastError = (int16_t)XDeviceError_None;
    XAbstractEventDispatcher_wakeUp_base(context->m_dispatcher);
    return true;
}

XVtable* XDeviceTimer_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XDeviceTimer)
    XVTABLE_INHERIT_XCLASS(XDevice);
    XVTABLE_OVERLOAD_DEFAULT(EXDevice_Open, VXDeviceTimer_open);
    XVTABLE_OVERLOAD_DEFAULT(EXDevice_Close, VXDeviceTimer_close);
    XVTABLE_OVERLOAD_DEFAULT(EXDevice_SetProperty, VXDeviceTimer_setProperty);
    XVTABLE_OVERLOAD_DEFAULT(EXDevice_GetProperty, VXDeviceTimer_getProperty);
    XVTABLE_OVERLOAD_DEFAULT(EXDevice_Control, VXDeviceTimer_control);
    XCLASS_SET_CLASS_NAME_DEFAULT("timer");
    XCLASS_SHOW_SIZE_DEFAULT(XDeviceTimer);
    return XVTABLE_DEFAULT;
}

void XDeviceTimer_init(XDeviceTimer* self)
{
    if (!self) return;
    XMemset(((XDevice*)self) + 1, 0, sizeof(*self) - sizeof(XDevice));
    XDevice_init(&self->m_base);
    XClassSetVtable(self, XDeviceTimer);
    self->m_base.m_type = XDeviceType_Timer;
    self->m_base.m_capabilities = XDeviceCap_Async;
    self->m_base.m_defaultOpenOptions = &g_defaultTimerOptions.m_base;
    self->m_timeWheel = XTimeWheelGroup_global();
}

XDeviceTimer* XDeviceTimer_create(void)
{
    XDeviceTimer* self = (XDeviceTimer*)XClass_Malloc(XDeviceTimer);
    if (!self) return NULL;
    XDeviceTimer_init(self);
    Set_Class_IsHeap(self, true);
    return self;
}

bool XDeviceTimer_register(void)
{
    if (!g_deviceTimerInitialized) {
        XDeviceTimer_init(&g_deviceTimer);
        g_deviceTimerInitialized = true;
    }
    if (g_deviceTimerRegistered) return true;
    if (!g_deviceTimer.m_timeWheel || !XDevice_register(&g_deviceTimer.m_base))
        return false;
    g_deviceTimerRegistered = true;
    return true;
}

XTimeWheelGroup* XDeviceTimer_timeWheel(void)
{
    if (!g_deviceTimerInitialized && !XDeviceTimer_register())
        return NULL;
    return g_deviceTimer.m_timeWheel;
}

bool XDeviceTimer_schedule(XAbstractEventDispatcher* dispatcher, XTimerData* data,
    XDuration intervalNs, XTimerType requestedType, XTimerType* actualType,
    XHandle* backendHandle)
{
    XTimeWheelGroup* wheel;
    uint64_t intervalMs;
    XHandle handle;

    if (!dispatcher || !dispatcher->m_d_ptr || !data || intervalNs <= 0 ||
        !actualType || !backendHandle || !timerTypeValid(requestedType))
        return false;
    *backendHandle = NULL;

    if (requestedType != XTimerType_PreciseTimer) {
        intervalMs = ((uint64_t)intervalNs + 999999ULL) / 1000000ULL;
        if (requestedType == XTimerType_VeryCoarseTimer)
            intervalMs = ((intervalMs + 999ULL) / 1000ULL) * 1000ULL;
        wheel = XDeviceTimer_timeWheel();
        if (wheel && intervalMs > 0 && intervalMs < XTimeWheelGroup_max_time(
                (XTimerGroupBase*)wheel)) {
            XTimerData_setTimeout(data, 0);
            XTimerData_setInterval(data, (size_t)intervalMs);
            handle = XTimeWheelGroup_addTimerMs_base((XTimerGroupBase*)wheel, *data);
            if (handle) {
                *actualType = requestedType;
                *backendHandle = handle;
                return true;
            }
        }
    }

    if (!dispatcher->m_d_ptr->m_hrtimerGroup) {
        dispatcher->m_d_ptr->m_hrtimerGroup = XHrTimerGroup_create(1);
        if (!dispatcher->m_d_ptr->m_hrtimerGroup) return false;
        XHrTimerGroup_setHighResTimeFunc((XTimerGroupBase*)dispatcher->m_d_ptr->m_hrtimerGroup,
            device_timer_nsecs_source);
    }
    XTimerData_setTimeout(data, 0);
    XTimerData_setInterval(data, (size_t)intervalNs);
    handle = XHrTimerGroup_addTimerNs_base(
        (XTimerGroupBase*)dispatcher->m_d_ptr->m_hrtimerGroup, *data);
    if (!handle) return false;
    *actualType = XTimerType_PreciseTimer;
    *backendHandle = handle;
    return true;
}

bool XDeviceTimer_cancel(XAbstractEventDispatcher* dispatcher, XTimerType actualType,
    XHandle backendHandle)
{
    XTimeWheelGroup* wheel;
    if (!dispatcher || !backendHandle) return false;
    if (actualType == XTimerType_PreciseTimer) {
        return dispatcher->m_d_ptr && dispatcher->m_d_ptr->m_hrtimerGroup &&
            XHrTimerGroup_removeTimer_base((XTimerGroupBase*)dispatcher->m_d_ptr->m_hrtimerGroup,
                backendHandle);
    }
    wheel = XDeviceTimer_timeWheel();
    return wheel && XTimeWheelGroup_removeTimer_base((XTimerGroupBase*)wheel,
        backendHandle);
}

void XDeviceTimer_process(XAbstractEventDispatcher* dispatcher, bool processGlobalWheel)
{
    XTimeWheelGroup* wheel;
    if (!dispatcher || !dispatcher->m_d_ptr) return;
    if (processGlobalWheel) {
        wheel = XDeviceTimer_timeWheel();
        /* [轮刻度连续性 2026-10-30] 原实现带 count 门：轮里**没有**定时器
           就不消费时间轮。但轮刻度 m_current_tick 是**绝对时间轴**（刻度源
           = 单调毫秒），必须持续跟随真实时间：定时器到期刻度按
           expire_ticks = m_current_tick + timeout_ticks 计算，刻度落后多少
           就晚多少兑现。
           真机证据（RK3568 从站，Modbus 从站页）：该页无 CoarseTimer ⇒
           count 长期为 0 ⇒ 时间轮从不被消费 ⇒ 轮刻度稳态落后真实时间
           ~195ms（板端日志 [WHEEL] lag=154~254，而 cur 与 tick 仍 1:1
           跟随 ⇒ 是「冻结」不是「失速」）⇒ 板端所有短定时器（帧间静默窗、
           UI 帧泵等）晚 ~200ms 兑现 ⇒ 485 应答出现 120~240ms 尖刺
           （pyserial 直连实测 p99=213ms、p50=2.87ms）。
           去掉 count 门：每圈按真实刻度推进（每圈 ~20 拍，成本仅槽链表
           原子交换 + 空槽扫描），刻度恒等于真实时间，定时器按真实时刻兑现。 */
        if (wheel)
            XTimeWheelGroup_handler_base((XTimerGroupBase*)wheel);
    }
    if (dispatcher->m_d_ptr->m_hrtimerGroup)
        XHrTimerGroup_handler_base((XTimerGroupBase*)dispatcher->m_d_ptr->m_hrtimerGroup);
}

/*
 * 统一最近截止查询（§23.4 规划 5）：把全局时间轮内最近的普通定时器到期
 * 并入高精度红黑树的截止，使阻塞等待按"最近一个定时器"唤醒，普通定时器
 * 精度从 20ms 心跳量化提升到时间轮的 1ms 刻度（对标 Qt 6.8 事件分发器的
 * 单一定时器源最小截止语义）。
 * 仅主线程并入时间轮：时间轮为进程级单例，只由主线程消费
 * （XDeviceTimer_process 的 processGlobalWheel 仅主线程为真），工作线程
 * 并入只会按自己无法兑现的截止提前唤醒并空转。查询经
 * XTimeWheelGroup_GlobalExists 门卫，不强制惰性创建全局时间轮，
 * 无任何定时器时维持返回 UINT64_MAX 的既有行为。
 */
uint64_t XDeviceTimer_nextPreciseDeadline(const XAbstractEventDispatcher* dispatcher)
{
    uint64_t deadline = UINT64_MAX;
    if (!dispatcher || !dispatcher->m_d_ptr) return UINT64_MAX;
    if (dispatcher->m_d_ptr->m_hrtimerGroup)
        deadline = XHrTimerGroup_getNextExpireTime(dispatcher->m_d_ptr->m_hrtimerGroup);
    if (XAbstractEventDispatcher_isMainThread((XAbstractEventDispatcher*)dispatcher)
        && XTimeWheelGroup_GlobalExists())
    {
        /* 只读查询，去 const 仅因 isMainThread 形参未声明 const */
        uint64_t wheelDeadline =
            XTimeWheelGroup_getNextExpireTime(XTimeWheelGroup_global());
        if (wheelDeadline < deadline) deadline = wheelDeadline;
    }
    return deadline;
}

void XDeviceTimer_releaseDispatcher(XAbstractEventDispatcher* dispatcher)
{
    if (!dispatcher || !dispatcher->m_d_ptr || !dispatcher->m_d_ptr->m_hrtimerGroup)
        return;
    XClassDelete((XClass*)dispatcher->m_d_ptr->m_hrtimerGroup);
    dispatcher->m_d_ptr->m_hrtimerGroup = NULL;
}

static XDeviceContext* VXDeviceTimer_open(XDevice* self,
    const XDeviceOpenOptions* options, int* error)
{
    const XDeviceTimerOpenOptions* timerOptions =
        (const XDeviceTimerOpenOptions*)options;
    XDeviceTimerContext* context;
    XAbstractEventDispatcher* dispatcher;
    (void)self;

    if (!timerOptions || !timerTypeValid((XTimerType)timerOptions->m_timerType)) {
        if (error) *error = (int)XDeviceError_InvalidArgument;
        return NULL;
    }

    dispatcher = XCoreApplication_eventDispatcher();
    if (!dispatcher) {
        if (error) *error = (int)XDeviceError_NotOpen;
        return NULL;
    }
    context = (XDeviceTimerContext*)XCalloc_System(1, sizeof(*context));
    if (!context) {
        if (error) *error = (int)XDeviceError_OutOfMemory;
        return NULL;
    }
    context->m_base.m_fd = XFd_alloc(XFD_TYPE_CLASS, &context->m_base, NULL);
    if (context->m_base.m_fd == XFD_INVALID) {
        XFree_System(context);
        if (error) *error = (int)XDeviceError_OutOfMemory;
        return NULL;
    }
    context->m_dispatcher = dispatcher;
    context->m_callback = timerOptions->m_callback;
    context->m_userData = timerOptions->m_userData;
    context->m_intervalNs = timerOptions->m_intervalNs;
    context->m_timerType = (uint32_t)timerOptions->m_timerType;
    context->m_backendType = (uint32_t)timerOptions->m_timerType;
    context->m_singleShot = timerOptions->m_singleShot ? 1u : 0u;
    context->m_base.m_state = (uint16_t)XDeviceState_Opening;
    context->m_base.m_ioMode = (uint16_t)XDeviceIoMode_Async;
    context->m_base.m_lastError = (int16_t)XDeviceError_None;
    if (error) *error = (int)XDeviceError_None;
    return &context->m_base;
}

static void VXDeviceTimer_close(XDevice* self, XDeviceContext* handle)
{
    XDeviceTimerContext* context = timerContext(handle);
    (void)self;
    if (!context) return;
    (void)timerStop(context);
    XFree_System(context);
}

static bool timerVariantInteger(const XVariant* value)
{
    int type = XVariant_type((XVariant*)value);
    return type == XVariantType_Uint8 || type == XVariantType_Uint16 ||
        type == XVariantType_Uint32 || type == XVariantType_Uint64 ||
        type == XVariantType_Int8 || type == XVariantType_Int16 ||
        type == XVariantType_Int32 || type == XVariantType_Int64 ||
        type == XVariantType_Int || type == XVariantType_Size_t;
}

static bool VXDeviceTimer_setProperty(XDevice* self, XDeviceContext* handle,
    uint32_t property, const XVariant* value)
{
    XDeviceTimerContext* context = timerContext(handle);
    XDeviceTimerCallback callback;
    union {
        void* data;
        XDeviceTimerCallback callback;
    } callbackValue;
    XDuration intervalNs;
    XTimerType timerType;
    bool wasActive;
    (void)self;

    if (!context || !value)
        return timerSetError(context, XDeviceError_InvalidArgument);

    switch (property) {
    case XDeviceTimerProperty_TimerType:
        if (!timerVariantInteger(value))
            return timerSetError(context, XDeviceError_InvalidArgument);
        timerType = (XTimerType)XVariant_toInt(value);
        if (!timerTypeValid(timerType))
            return timerSetError(context, XDeviceError_InvalidArgument);
        wasActive = context->m_active != 0;
        if (wasActive && !timerStop(context))
            return timerSetError(context, XDeviceError_IoFail);
        context->m_timerType = (uint32_t)timerType;
        if (wasActive && !timerStart(context))
            return timerSetError(context, XDeviceError_IoFail);
        break;
    case XDeviceTimerProperty_IntervalNs:
        if (!timerVariantInteger(value))
            return timerSetError(context, XDeviceError_InvalidArgument);
        intervalNs = (XDuration)XVariant_toInt64(value);
        if (intervalNs <= 0)
            return timerSetError(context, XDeviceError_InvalidArgument);
        wasActive = context->m_active != 0;
        if (wasActive && !timerStop(context))
            return timerSetError(context, XDeviceError_IoFail);
        context->m_intervalNs = intervalNs;
        if (wasActive && !timerStart(context))
            return timerSetError(context, XDeviceError_IoFail);
        break;
    case XDeviceTimerProperty_Callback:
        if (XVariant_type((XVariant*)value) != XVariantType_Ptr)
            return timerSetError(context, XDeviceError_InvalidArgument);
        callbackValue.data = XVariant_toPtr(value);
        callback = callbackValue.callback;
        if (!callback)
            return timerSetError(context, XDeviceError_InvalidArgument);
        wasActive = context->m_active != 0;
        if (wasActive && !timerStop(context))
            return timerSetError(context, XDeviceError_IoFail);
        context->m_callback = callback;
        if (wasActive && !timerStart(context))
            return timerSetError(context, XDeviceError_IoFail);
        break;
    case XDeviceTimerProperty_UserData:
        if (XVariant_type((XVariant*)value) != XVariantType_Ptr)
            return timerSetError(context, XDeviceError_InvalidArgument);
        wasActive = context->m_active != 0;
        if (wasActive && !timerStop(context))
            return timerSetError(context, XDeviceError_IoFail);
        context->m_userData = XVariant_toPtr(value);
        if (wasActive && !timerStart(context))
            return timerSetError(context, XDeviceError_IoFail);
        break;
    default:
        return timerSetError(context, XDeviceError_NotSupported);
    }
    context->m_base.m_lastError = (int16_t)XDeviceError_None;
    return true;
}

/**
 * @brief 读取定时器属性。
 * @details 与 VXDeviceTimer_setProperty 对称：把上下文中已生效的定时器参数
 *          原样读回，Callback 与 UserData 以借用指针形式返回。
 */
static bool VXDeviceTimer_getProperty(XDevice* self, XDeviceContext* handle,
    uint32_t property, XVariant* value)
{
    XDeviceTimerContext* context = timerContext(handle);
    union {
        void* data;
        XDeviceTimerCallback callback;
    } callbackValue;
    (void)self;
    if (!context || !value) return false;
    switch (property) {
    case XDeviceTimerProperty_TimerType:
        XVariant_setValue_int(value, (int)context->m_timerType);
        return true;
    case XDeviceTimerProperty_IntervalNs:
        XVariant_setValue_int64(value, (int64_t)context->m_intervalNs);
        return true;
    case XDeviceTimerProperty_Callback:
        callbackValue.callback = context->m_callback;
        XVariant_setValue_ptr(value, callbackValue.data);
        return true;
    case XDeviceTimerProperty_UserData:
        XVariant_setValue_ptr(value, context->m_userData);
        return true;
    case XDeviceTimerProperty_Active:
        XVariant_setValue_bool(value, context->m_active != 0);
        return true;
    default:
        return false;
    }
}

static bool VXDeviceTimer_control(XDevice* self, XDeviceContext* handle,
    uint32_t command, const XVarList* in, XVarList* out)
{
    XDeviceTimerContext* context = timerContext(handle);
    bool ready;
    (void)self;
    if (!context) return false;

    switch (command) {
    case XDeviceCommand_Poll:
        if (!out || out->m_size != sizeof(ready))
            return timerSetError(context, XDeviceError_InvalidArgument);
        ready = context->m_active != 0;
        XMemcpy(out->data, &ready, sizeof(ready));
        XVarList_start(out);
        return true;
    case XDeviceTimerCommand_Start:
        if (in || out) return timerSetError(context, XDeviceError_InvalidArgument);
        return timerStart(context) || timerSetError(context, XDeviceError_IoFail);
    case XDeviceTimerCommand_Stop:
        if (in || out) return timerSetError(context, XDeviceError_InvalidArgument);
        return timerStop(context) || timerSetError(context, XDeviceError_IoFail);
    case XDeviceTimerCommand_Restart:
        if (in || out) return timerSetError(context, XDeviceError_InvalidArgument);
        if (!timerStop(context)) return timerSetError(context, XDeviceError_IoFail);
        return timerStart(context) || timerSetError(context, XDeviceError_IoFail);
    default:
        return timerSetError(context, XDeviceError_NotSupported);
    }
}

bool XDeviceTimer_start(XFd fd)
{
    return XDevice_control(fd, XDeviceTimerCommand_Start, NULL, NULL);
}

bool XDeviceTimer_stop(XFd fd)
{
    return XDevice_control(fd, XDeviceTimerCommand_Stop, NULL, NULL);
}

bool XDeviceTimer_restart(XFd fd)
{
    return XDevice_control(fd, XDeviceTimerCommand_Restart, NULL, NULL);
}

static bool timerSetVariant(XFd fd, XDeviceTimerProperty property,
    const void* data, size_t size, int type)
{
    XVariant value;
    bool result;
    XMemset(&value, 0, sizeof(value));
    XVariant_init(&value, (void*)data, size, type);
    result = XDevice_setProperty(fd, (XDeviceProperty)property, &value);
    XClassDeinit((XClass*)&value);
    return result;
}

bool XDeviceTimer_setTimerType(XFd fd, XTimerType type)
{
    int value = (int)type;
    return timerSetVariant(fd, XDeviceTimerProperty_TimerType, &value,
        sizeof(value), XVariantType_Int);
}

bool XDeviceTimer_setInterval(XFd fd, XDuration intervalNs)
{
    return timerSetVariant(fd, XDeviceTimerProperty_IntervalNs, &intervalNs,
        sizeof(intervalNs), XVariantType_Int64);
}

bool XDeviceTimer_setCallback(XFd fd, XDeviceTimerCallback callback)
{
    void* value = NULL;
    union {
        void* data;
        XDeviceTimerCallback callback;
    } callbackValue;
    callbackValue.callback = callback;
    value = callbackValue.data;
    return timerSetVariant(fd, XDeviceTimerProperty_Callback, &value,
        sizeof(value), XVariantType_Ptr);
}

bool XDeviceTimer_setUserData(XFd fd, void* userData)
{
    return timerSetVariant(fd, XDeviceTimerProperty_UserData, &userData,
        sizeof(userData), XVariantType_Ptr);
}

#endif /* device switch */
