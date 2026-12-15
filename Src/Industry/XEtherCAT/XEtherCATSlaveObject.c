/**
 * @file       XEtherCATSlaveObject.c
 * @brief      EtherCAT 从站协议栈的 XObject 包装实现（定时器 run + 信号）。
 * @details    [2026-12-14 S13] 钩子桥：协议栈的三类回调（AL 状态切换/EMCY
 *             受理/SYNC 脉冲）转成信号发射；run 定时器到期即调
 *             XEtherCATSlave_run（同一 run 入口，语义与手工推进一致）。
 */
#include "XEtherCATSlaveObject.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_OBJECT_ON

#include <string.h>

/* ==================== 钩子桥（协议栈回调 → 信号） ==================== */

static void xethercatSlaveObjectOnAl(void* ctx, XEtherCATState from, XEtherCATState to)
{
    XEtherCATSlaveObject* obj;
    (void)from;
    (void)to;
    obj = (XEtherCATSlaveObject*)ctx;
    if (!obj) return;
    XEtherCATSlaveObject_stateChanged_signal(obj);
}

static void xethercatSlaveObjectOnEmcy(void* ctx, uint16_t code, uint8_t reg,
                                       const uint8_t* data, uint8_t len)
{
    XEtherCATSlaveObject* obj;
    (void)code;
    (void)reg;
    (void)data;
    (void)len;
    obj = (XEtherCATSlaveObject*)ctx;
    if (!obj) return;
    XEtherCATSlaveObject_emergencyRaised_signal(obj);
}

static void xethercatSlaveObjectOnSync(void* ctx, uint8_t syncIndex, uint32_t count)
{
    XEtherCATSlaveObject* obj;
    obj = (XEtherCATSlaveObject*)ctx;
    if (!obj) return;
    XEtherCATSlaveObject_syncPulse_signal(obj, syncIndex, count);
}

/* ==================== 定时器 ==================== */

static void VXEtherCATSlaveObject_timerEvent(XObject* object, XTimerEvent* event)
{
    XEtherCATSlaveObject* obj = (XEtherCATSlaveObject*)object;
    XTimerId id;

    if (!obj || !event) return;
    id = XTimerEvent_timerId(event);
    if (id != obj->m_runTimer) {
        XClass_Parent(XObject, EXObject_TimerEvent,
                      void (*)(XObject*, XTimerEvent*))((XObject*)obj, event);
        return;
    }
    /* 同一 run 入口：定时器只是替调用方调 XEtherCATSlave_run（无循环、无阻塞）。 */
    XEtherCATSlave_run(&obj->m_slave);
}

/* ==================== 类四件套 ==================== */

/* 析构虚槽（EXClass_Deinit）：堆形态由 XClassDelete 调用（析构+回收），
 * 栈形态由持有方 XClassDeinit 调用（只析构）。不自写公开 _deinit/_delete
 * ——仓库约定（同 XAutoController 收口嵌入 XCircularQueue 的方式）。 */
static void VXEtherCATSlaveObject_deinit(XObject* obj)
{
    XEtherCATSlaveObject* self = (XEtherCATSlaveObject*)obj;
    if (!self) return;
    XEtherCATSlaveObject_stopRun(self);
    XClassDeinit(&self->m_slave.m_emcy.m_queue);
    XClass_Deinit_Parent(XObject, obj);
}

XVtable* XEtherCATSlaveObject_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XEtherCATSlaveObject)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXEtherCATSlaveObject_timerEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXEtherCATSlaveObject_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(XEtherCATSlaveObject);
    return XVTABLE_DEFAULT;
}

bool XEtherCATSlaveObject_init(XEtherCATSlaveObject* obj, const XEtherCATSlaveOd* od,
                               const XEtherCATSlaveEscOps* ops, void* ctx)
{
    if (!obj) return false;
    memset(obj, 0, sizeof(*obj));
    XObject_init((XObject*)obj);
    XClassGetVtable(obj) = XEtherCATSlaveObject_class_init();
    obj->m_runTimer = XTIMER_INVALID_ID;
    if (!XEtherCATSlave_init(&obj->m_slave, od, ops, ctx)) {
        XClass_Deinit_Parent(XObject, (XObject*)obj);
        memset(obj, 0, sizeof(*obj));
        return false;
    }
    /* 桥接三类回调（应用自己的 AL/输出/SYNC 钩子经转发接口注册会被覆盖——
     * 需要原始回调的场合直接用 XEtherCATSlaveObject_slave 拿普通结构体）。 */
    XEtherCATSlave_setAlHook(&obj->m_slave, xethercatSlaveObjectOnAl, obj);
    XEtherCATSlave_setEmcyHook(&obj->m_slave, xethercatSlaveObjectOnEmcy, obj);
    XEtherCATSlave_setSyncHook(&obj->m_slave, xethercatSlaveObjectOnSync, obj);
    return true;
}

XEtherCATSlaveObject* XEtherCATSlaveObject_create(const XEtherCATSlaveOd* od,
                                                  const XEtherCATSlaveEscOps* ops,
                                                  void* ctx)
{
    XEtherCATSlaveObject* obj;
    obj = (XEtherCATSlaveObject*)XMemory_calloc(1, sizeof(XEtherCATSlaveObject),
                                                XCLASS_DEFAULT_MEMORY_TYPE);
    if (!obj) return NULL;
    if (!XEtherCATSlaveObject_init(obj, od, ops, ctx)) {
        XMemory_free(obj, XCLASS_DEFAULT_MEMORY_TYPE);
        return NULL;
    }
    Set_Class_Memory((XObject*)obj, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap((XObject*)obj, 1);
    return obj;
}

/* ==================== 定时器驱动 ==================== */

bool XEtherCATSlaveObject_startRun(XEtherCATSlaveObject* obj, uint32_t runMs)
{
    if (!obj) return false;
    if (obj->m_runTimer != XTIMER_INVALID_ID) return false; /* 已在跑：不静默换周期 */
    if (runMs == 0u || runMs > 1000u) return false;
    obj->m_runMs = runMs;
    obj->m_runTimer = XObject_startTimer((XObject*)obj, runMs, XTimerType_PreciseTimer);
    return obj->m_runTimer != XTIMER_INVALID_ID;
}

void XEtherCATSlaveObject_stopRun(XEtherCATSlaveObject* obj)
{
    if (!obj) return;
    if (obj->m_runTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)obj, obj->m_runTimer);
        obj->m_runTimer = XTIMER_INVALID_ID;
    }
    obj->m_runMs = 0u;
}

bool XEtherCATSlaveObject_running(const XEtherCATSlaveObject* obj)
{
    return obj && obj->m_runTimer != XTIMER_INVALID_ID;
}

/* ==================== 协议栈转发 ==================== */

XEtherCATSlave* XEtherCATSlaveObject_slave(XEtherCATSlaveObject* obj)
{
    return obj ? &obj->m_slave : NULL;
}

void XEtherCATSlaveObject_setIdentity(XEtherCATSlaveObject* obj, uint32_t vendorId,
                                      uint32_t productCode, uint32_t revisionNo,
                                      uint32_t serialNo)
{
    if (!obj) return;
    XEtherCATSlave_setIdentity(&obj->m_slave, vendorId, productCode, revisionNo, serialNo);
}

void XEtherCATSlaveObject_setOutputHook(XEtherCATSlaveObject* obj,
                                        XEtherCATSlaveOutputHook hook, void* ctx)
{
    if (!obj) return;
    XEtherCATSlave_setOutputHook(&obj->m_slave, hook, ctx);
}

void XEtherCATSlaveObject_setTimeFn(XEtherCATSlaveObject* obj,
                                    XEtherCATSlaveTimeFn fn, void* ctx)
{
    if (!obj) return;
    XEtherCATSlave_setTimeFn(&obj->m_slave, fn, ctx);
}

bool XEtherCATSlaveObject_setInputs(XEtherCATSlaveObject* obj, const uint8_t* data,
                                    uint32_t len)
{
    if (!obj) return false;
    return XEtherCATSlave_setInputs(&obj->m_slave, data, len);
}

bool XEtherCATSlaveObject_raiseEmergency(XEtherCATSlaveObject* obj, uint16_t code,
                                         uint8_t reg, const uint8_t* data, uint8_t len)
{
    if (!obj) return false;
    return XEtherCATSlave_raiseEmergency(&obj->m_slave, code, reg, data, len);
}

XEtherCATState XEtherCATSlaveObject_state(const XEtherCATSlaveObject* obj)
{
    return obj ? XEtherCATSlave_state(&obj->m_slave) : XEtherCATState_Init;
}

uint16_t XEtherCATSlaveObject_stateCode(const XEtherCATSlaveObject* obj)
{
    return obj ? XEtherCATSlave_stateCode(&obj->m_slave) : 0u;
}

/* ==================== 信号 ==================== */

void* XEtherCATSlaveObject_stateChanged_signal(XEtherCATSlaveObject* obj)
{
    XEmitSignal(obj, XEtherCATSlaveObject_stateChanged_signal, NULL, NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

void* XEtherCATSlaveObject_emergencyRaised_signal(XEtherCATSlaveObject* obj)
{
    XEmitSignal(obj, XEtherCATSlaveObject_emergencyRaised_signal, NULL, NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

void* XEtherCATSlaveObject_syncPulse_signal(XEtherCATSlaveObject* obj, uint8_t syncIndex,
                                            uint32_t count)
{
    XEmitSignal(obj, XEtherCATSlaveObject_syncPulse_signal,
                XVarList_Create(XVar(uint8_t, syncIndex), XVar(uint32_t, count)), NULL,
                NULL, XEVENT_PRIORITY_NORMAL);
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_OBJECT_ON */
