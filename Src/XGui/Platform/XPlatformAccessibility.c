/** @file XPlatformAccessibility.c @brief 公共辅助功能桥接实现，无平台 API。 */
#if XGUI_ON

#include "XPlatformAccessibility.h"

/* 可达性桥接依赖 XWindow/XAccessible 类型体系;上游关闭时整个实现
   无从谈起,整体不编译(类型本体在头文件同条件守卫内)。 */
#if XWINDOW_ON && XACCESSIBLE_ON

#include "XMemory.h"

#include "XAlgorithm.h"
#if XWINDOW_ON && XACCESSIBLE_ON
#include "XWindow.h"
#include "XWidget.h"

static XPlatformAccessibility* g_platformAccessibility;
static unsigned int g_platformAccessibilityNotifyDepth;
/** @brief 已安装的事件观察者（对标 QAccessible::updateHandler）。 */
static XPlatformAccessibilityUpdateHandler g_platformAccessibilityUpdateHandler;
static void* g_platformAccessibilityUpdateUserData;
/** @brief 控件内子对象提供者注册表（类型级；见
 *         XPlatformAccessibility_registerChildProvider）。 */
static const XAccessibleChildProvider*
    g_platformAccessibilityProviders[XPLATFORMACCESSIBILITY_MAX_PROVIDERS];

static void VXPlatformAccessibility_deinit(XPlatformAccessibility* self)
{
    if (!self) return;
    if (g_platformAccessibility == self) g_platformAccessibility = NULL;
    if (self->m_nativeState) {
        XPlatformAccessibilityDriver_stop(self->m_nativeState);
        self->m_nativeState = NULL;
    }
    self->m_active = false;
    if (self->m_root) XClassDelete(self->m_root);
    self->m_root = NULL;
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

XVtable* XPlatformAccessibility_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XPlatformAccessibility)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXPlatformAccessibility_deinit);
    return XVTABLE_DEFAULT;
}

XPlatformAccessibility* XPlatformAccessibility_create_ex(XMemoryType memory)
{
    XPlatformAccessibility* self = (XPlatformAccessibility*)XMemory_malloc(
        sizeof(*self), memory);
    if (!self) return NULL;
    XMemset(self, 0, sizeof(*self));
    XObject_init((XObject*)self);
    XClassSetVtable(self, XPlatformAccessibility);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    self->m_eventChild = -1;
    self->m_root = XAccessible_createApplication_ex(memory);
    self->m_active = XPlatformAccessibilityDriver_start(self,
                                                         &self->m_nativeState);
    g_platformAccessibility = self;
    return self;
}

XAccessible* XPlatformAccessibility_root(const XPlatformAccessibility* self)
{ return self ? self->m_root : NULL; }

bool XPlatformAccessibility_isActive(const XPlatformAccessibility* self)
{
    /* [Qt 6.8 isActive 闸 2026-11-29] QAccessible::isActive() 直读平台
     * 旗标（qaccessible.cpp:859-863 → qplatformaccessibility.cpp:37-40
     * 的 m_active）；本框架在「有平台后端」时加一道后端连通性 AND
     * （会话总线掉线 ⇒ 不再声称已接入），headless（无后端）时旗标即
     * 唯一事实源（对标无桥接插件平台：setActive 可独立置位）。 */
    return self && self->m_active &&
           (!self->m_nativeState ||
            XPlatformAccessibilityDriver_isActive(self->m_nativeState));
}

XPlatformAccessibility* XPlatformAccessibility_instance(void)
{ return g_platformAccessibility; }

bool XPlatformAccessibility_isDispatchActive(void)
{
    /* 对标 QAccessible::isActive() 的调用侧闸（qtabbar.cpp:1428 等）：
     * 全局桥接存在且已接入才放行周期性状态类事件；无桥接 ⇒ 未激活。 */
    return XPlatformAccessibility_isActive(g_platformAccessibility);
}

void XPlatformAccessibility_notify(XPlatformAccessibility* self,
                                   XAccessibleEvent event,
                                   XAccessible* accessible)
{
    XPlatformAccessibility_notifyChild(self, event, accessible, -1);
}

void XPlatformAccessibility_notifyChild(XPlatformAccessibility* self,
                                        XAccessibleEvent event,
                                        XAccessible* accessible,
                                        int childIndex)
{
    if (!self || !accessible) return;
    /* 子槽位经 bridge 字段交给后端：Driver_notify 的签名里没有 child 通道，
     * 后端在回调期间用 XPlatformAccessibility_eventChild 读回（对标
     * QAccessibleEvent::child）。驱动器内部不得重入派发，故这里无需栈。 */
    self->m_eventChild = childIndex;
    XPlatformAccessibilityDriver_notify(self->m_nativeState, event, accessible);
    self->m_eventChild = -1;
    /* [Qt 6.8 isActive 闸 2026-11-29] 有平台后端才按后端回报刷新接入态；
     * headless（无后端）旗标是唯一事实源——setActive(true) 不能被
     * 「后端回报 false」冲掉（对标 QPlatformAccessibility::setActive 的
     * 旗标语义，qplatformaccessibility.cpp:102-106）。 */
    if (self->m_nativeState)
        self->m_active =
            XPlatformAccessibilityDriver_isActive(self->m_nativeState);
}

int XPlatformAccessibility_eventChild(const XPlatformAccessibility* self)
{ return self ? self->m_eventChild : -1; }

void XPlatformAccessibility_installUpdateHandler(
    XPlatformAccessibilityUpdateHandler handler, void* userData)
{
    g_platformAccessibilityUpdateHandler = handler;
    g_platformAccessibilityUpdateUserData = handler ? userData : NULL;
}

/** @brief 单一派发漏斗（对标 QAccessible::updateAccessibility，qaccessible.cpp:920-943）。
 * @details ① 已安装观察者 ⇒ 只交给观察者并返回（Qt 同款短路，平台后端
 *             不再收事件；Qt 的 QTestAccessibility 依赖该语义抓事件）；
 *          ② 无全局桥接 ⇒ 静默返回（headless/未装桌面无障碍服务）；
 *          ③ 重入闸 ⇒ 后端在自己的 notify 里再触发事件时不递归。 */
static void xpacc_dispatch(XAccessibleEvent event, XAccessible* accessible,
                          int childIndex)
{
    if (!accessible) return;
    if (g_platformAccessibilityUpdateHandler) {
        g_platformAccessibilityUpdateHandler(
            event, accessible, childIndex,
            g_platformAccessibilityUpdateUserData);
        return;
    }
    if (!g_platformAccessibility ||
        g_platformAccessibilityNotifyDepth != 0) return;
    ++g_platformAccessibilityNotifyDepth;
    XPlatformAccessibility_notifyChild(g_platformAccessibility, event,
                                       accessible, childIndex);
    --g_platformAccessibilityNotifyDepth;
}

void XPlatformAccessibility_processEvents(XPlatformAccessibility* self)
{
    if (!self) return;
    XPlatformAccessibilityDriver_processEvents(self->m_nativeState);
    if (self->m_nativeState) /* headless 旗标不被后端回报冲掉（同 notifyChild）。 */
        self->m_active =
            XPlatformAccessibilityDriver_isActive(self->m_nativeState);
}

void XPlatformAccessibility_notifyWindow(XAccessibleEvent event, XWindow* window)
{
    XAccessible* accessible;
    if (!window) return;
    accessible = (XAccessible*)XWindow_accessibleRoot(window);
    if (accessible) xpacc_dispatch(event, accessible, -1);
}

void XPlatformAccessibility_notifyWidget(XAccessibleEvent event, XWidget* widget)
{
    XPlatformAccessibility_notifyWidgetChild(event, widget, -1);
}

void XPlatformAccessibility_notifyWidgetChild(XAccessibleEvent event,
                                              XWidget* widget,
                                              int childIndex)
{
#if XWIDGET_ON
    if (!widget) return;
    if (widget->m_accessible) xpacc_dispatch(event, widget->m_accessible,
                                             childIndex);
#else
    (void)event;
    (void)widget;
    (void)childIndex;
#endif
}

bool XPlatformAccessibility_registerChildProvider(
    const XAccessibleChildProvider* provider)
{
    int i;
    if (!provider || !provider->supports || !provider->childCount ||
        !provider->childInfo) return false;
    for (i = 0; i < XPLATFORMACCESSIBILITY_MAX_PROVIDERS; ++i) {
        if (g_platformAccessibilityProviders[i] == provider) return true;
        if (!g_platformAccessibilityProviders[i]) {
            g_platformAccessibilityProviders[i] = provider;
            return true;
        }
    }
    return false; /* 注册表满：显式失败，不静默丢弃。 */
}

const XAccessibleChildProvider* XPlatformAccessibility_childProviderFor(
    const XWidget* widget)
{
    int i;
    if (!widget) return NULL;
    for (i = 0; i < XPLATFORMACCESSIBILITY_MAX_PROVIDERS; ++i) {
        const XAccessibleChildProvider* provider =
            g_platformAccessibilityProviders[i];
        if (provider && provider->supports(widget)) return provider;
    }
    return NULL;
}

#endif /* XWINDOW_ON && XACCESSIBLE_ON */

/* ==================== Task 2.16：setActive/initialize/cleanup =========== */

void XPlatformAccessibility_setActive(XPlatformAccessibility* self,
                                      bool active)
{
    /* [Qt 6.8 isActive 闸 2026-11-29] 落真：写接入旗标（对标
     * QPlatformAccessibility::setActive，qplatformaccessibility.cpp:102-106）。
     * headless（无后端）时旗标由本入口独占管理；有后端时后端回报仍会在
     * notifyChild/processEvents 刷新在线态。 */
    if (self) self->m_active = active;
}

void XPlatformAccessibility_initialize(const XPlatformAccessibility* self)
{
    (void)self;
}

void XPlatformAccessibility_cleanup(const XPlatformAccessibility* self)
{
    (void)self;
}

#endif /* XWINDOW_ON && XACCESSIBLE_ON */

#endif /* XGUI_ON */
