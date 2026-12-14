/**
 * @file       XEtherCATPortVirtual.c
 * @brief      进程内虚拟 EtherCAT 端口实现。
 */
#include "XEtherCATPortVirtual.h"
#include "XEtherCATPort_Protected.h"
#include "XEtherCATFrame.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON

#include "XMemory.h"
#include "XPrintf.h"
#include <string.h>

/* ==================== 虚槽实现 ==================== */

static bool VXEtherCATPortVirtual_open(XEtherCATPort* base)
{
    (void)base;
    return true;
}

static void VXEtherCATPortVirtual_close(XEtherCATPort* base)
{
    XEtherCATPortVirtual* self = (XEtherCATPortVirtual*)base;
    if (!self) return;
    if (self->m_timer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_timer);
        self->m_timer = XTIMER_INVALID_ID;
    }
    self->m_hasPending = 0u;
    self->m_pendingLen = 0u;
}

static bool VXEtherCATPortVirtual_sendFrame(XEtherCATPort* base, const uint8_t* frame, uint32_t len)
{
    XEtherCATPortVirtual* self = (XEtherCATPortVirtual*)base;
    XTimerId id;

    if (!self || !frame) return false;
    if (self->m_hasPending || self->m_timer != XTIMER_INVALID_ID) {
        XEtherCATPort_setLastError(base, "虚拟口上一帧尚未完成（单飞）");
        return false;
    }
    if (len > sizeof(self->m_pending)) {
        XEtherCATPort_setLastError(base, "虚拟口帧过长");
        return false;
    }
    memcpy(self->m_pending, frame, len);
    self->m_pendingLen = len;
    self->m_hasPending = 1u;
    /* 0ms 在框架里按 1ns 注册：下一轮事件循环触发，保证完成晚于受理。 */
    id = XObject_startTimer((XObject*)self, self->m_delayMs, XTimerType_PreciseTimer);
    if (id == XTIMER_INVALID_ID) {
        self->m_hasPending = 0u;
        self->m_pendingLen = 0u;
        XEtherCATPort_setLastError(base, "虚拟口无法启动应答定时器（无事件循环？）");
        return false;
    }
    self->m_timer = id;
    return true;
}

static void VXEtherCATPortVirtual_timerEvent(XObject* obj, XTimerEvent* event)
{
    XEtherCATPortVirtual* self = (XEtherCATPortVirtual*)obj;
    uint8_t response[XETHERCAT_MAX_FRAME_LEN];
    uint32_t responseLen = 0u;

    if (!self || !event) return;
    if (self->m_timer == XTIMER_INVALID_ID ||
        XTimerEvent_timerId(event) != self->m_timer) {
        XClass_Parent(XObject, EXObject_TimerEvent,
                      void (*)(XObject*, XTimerEvent*))((XObject*)self, event);
        return;
    }
    XObject_killTimer(obj, self->m_timer);
    self->m_timer = XTIMER_INVALID_ID;

    if (!self->m_hasPending) return;
    if (self->m_dropCount > 0u) {
        --self->m_dropCount;
        ++self->m_base.m_stats.m_dropped;
        self->m_hasPending = 0u;
        self->m_pendingLen = 0u;
        return;
    }
    if (self->m_slave) {
        responseLen = self->m_slave(self->m_slaveUser, self->m_pending,
                                    self->m_pendingLen, response,
                                    (uint32_t)sizeof(response));
    }
    self->m_hasPending = 0u;
    self->m_pendingLen = 0u;
    if (responseLen > 0u && responseLen <= (uint32_t)sizeof(response))
        XEtherCATPort_emitFrame(&self->m_base, response, responseLen);
}

static void VXEtherCATPortVirtual_deinit(XObject* obj)
{
    XEtherCATPortVirtual* self = (XEtherCATPortVirtual*)obj;
    if (!self) return;
    VXEtherCATPortVirtual_close(&self->m_base);
    XClass_Deinit_Parent(XObject, obj);
}

/* ==================== 类四件套 ==================== */

XVtable* XEtherCATPortVirtual_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XEtherCATPortVirtual)
    XVTABLE_INHERIT_XCLASS(XEtherCATPort);
    XVTABLE_OVERLOAD_DEFAULT(EXEtherCATPort_Open, VXEtherCATPortVirtual_open);
    XVTABLE_OVERLOAD_DEFAULT(EXEtherCATPort_Close, VXEtherCATPortVirtual_close);
    XVTABLE_OVERLOAD_DEFAULT(EXEtherCATPort_SendFrame, VXEtherCATPortVirtual_sendFrame);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXEtherCATPortVirtual_timerEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXEtherCATPortVirtual_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(XEtherCATPortVirtual);
    return XVTABLE_DEFAULT;
}

void XEtherCATPortVirtual_init(XEtherCATPortVirtual* self)
{
    if (!self) return;
    XEtherCATPort_init(&self->m_base);
    memset((uint8_t*)self + sizeof(XEtherCATPort), 0,
           sizeof(*self) - sizeof(XEtherCATPort));
    XClassGetVtable(self) = XEtherCATPortVirtual_class_init();
    self->m_timer = XTIMER_INVALID_ID;
    self->m_delayMs = 0u;
}

XEtherCATPort* XEtherCATPortVirtual_create(void)
{
    XEtherCATPortVirtual* self = (XEtherCATPortVirtual*)XMemory_calloc(
        1, sizeof(XEtherCATPortVirtual), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XEtherCATPortVirtual_init(self);
    Set_Class_Memory((XObject*)self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap((XObject*)self, true);
    return &self->m_base;
}

/* ==================== 配置 ==================== */

void XEtherCATPortVirtual_setSlave(XEtherCATPortVirtual* self,
                               XEtherCATPortVirtualSlaveFn fn, void* user)
{
    if (!self) return;
    self->m_slave = fn;
    self->m_slaveUser = user;
}

void XEtherCATPortVirtual_setDelayMs(XEtherCATPortVirtual* self, uint32_t delayMs)
{
    if (self) self->m_delayMs = delayMs;
}

void XEtherCATPortVirtual_setDropCount(XEtherCATPortVirtual* self, uint32_t count)
{
    if (self) self->m_dropCount = count;
}

bool XEtherCATPortVirtual_injectFrame(XEtherCATPortVirtual* self, const uint8_t* frame,
                                  uint32_t len)
{
    if (!self || !frame || len > XETHERCAT_MAX_FRAME_LEN) return false;
    XEtherCATPort_emitFrame(&self->m_base, frame, len);
    return true;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON */
