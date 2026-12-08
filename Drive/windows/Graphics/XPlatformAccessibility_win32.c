/**
 * @file       XPlatformAccessibility_win32.c
 * @brief      Windows UI Automation 辅助功能桥接。
 * @details    使用系统 HWND host provider 公开每个 XWindow；Windows 的
 *              UIA 客户端可通过 UI Automation Core 查询窗口名称、角色和
 *              几何。窗口对象树/属性变化以 LayoutInvalidated 通知刷新。
 */
#include "XPlatformAccessibility.h"

#if XWINDOW_ON && XACCESSIBLE_ON && XPLATFORMACCESSIBILITY_UIA_ON && \
    defined(_WIN32)

#include "XWindow.h"
#include "XMemory.h"
#include <windows.h>
#include <ole2.h>
#include <UIAutomation.h>
#include <string.h>

typedef struct XPlatformAccessibilityWin32
{
    XPlatformAccessibility* bridge; /**< 事件子槽位通道（借用；
                                         XPlatformAccessibility_eventChild）。 */
    bool comInitialized;
    bool active;
} XPlatformAccessibilityWin32;

bool XPlatformAccessibilityDriver_start(XPlatformAccessibility* bridge,
                                        void** nativeState)
{
    HRESULT result;
    XPlatformAccessibilityWin32* state;
    if (nativeState) *nativeState = NULL;
    if (!nativeState) return false;
    state = (XPlatformAccessibilityWin32*)XMalloc_System(sizeof(*state));
    if (!state) return false;
    memset(state, 0, sizeof(*state));
    /* [页签无障碍 2026-11-28] 保存 bridge：UIA 事件要读 per-tab 子槽位
     * （XPlatformAccessibility_eventChild，对标 QAccessibleEvent::child）。 */
    state->bridge = bridge;
    result = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (result == S_OK || result == S_FALSE) {
        state->comInitialized = true;
        state->active = true;
    } else if (result == RPC_E_CHANGED_MODE) {
        /* 调用线程已选定其它 COM apartment；UIA 仍可使用现有 apartment。 */
        state->active = true;
    }
    *nativeState = state;
    return state->active;
}

void XPlatformAccessibilityDriver_stop(void* nativeState)
{
    XPlatformAccessibilityWin32* state = (XPlatformAccessibilityWin32*)nativeState;
    if (!state) return;
    if (state->comInitialized) CoUninitialize();
    XFree_System(state);
}

bool XPlatformAccessibilityDriver_isActive(void* nativeState)
{
    XPlatformAccessibilityWin32* state = (XPlatformAccessibilityWin32*)nativeState;
    return state && state->active;
}

void XPlatformAccessibilityDriver_notify(void* nativeState,
                                         XAccessibleEvent event,
                                         XAccessible* accessible)
{
    XPlatformAccessibilityWin32* state = (XPlatformAccessibilityWin32*)nativeState;
    XWindow* window;
    HWND hwnd;
    IRawElementProviderSimple* provider;
    int childIndex;
    if (!XPlatformAccessibilityDriver_isActive(nativeState) || !accessible)
        return;
    /* [页签无障碍 2026-11-28] per-tab 子槽位（对标 QAccessibleEvent::child）：
     * 读出来是为了**明确不丢**这条信息——本后端的事件粒度是窗口级
     * （UiaHostProviderFromHwnd），UIA 侧没有「子对象 provider」，无法把
     * NameChanged 定位到具体页签；因此子槽位事件按「所属窗口需重读结构」
     * 上报（LayoutInvalidated 与控件自身事件同款）。要真正做到 per-tab，
     * 需要为页签实现 IRawElementProviderSimple + IInvokeProvider 片段树
     * （Qt 的 Windows 桥正是每个可访问接口一个 provider，
     * qwindowsaccessibility.cpp）；本波**未覆盖**这一层，缺口在交付结果里
     * 显式上报，不在此处弱化为「已对接」。 */
    childIndex = state ? XPlatformAccessibility_eventChild(state->bridge) : -1;
    (void)event;
    (void)childIndex;
    window = XAccessible_window(accessible);
    if (!window) return;
    hwnd = (HWND)(uintptr_t)XWindow_winId(window);
    if (!hwnd || !IsWindow(hwnd)) return;
    provider = NULL;
    if (FAILED(UiaHostProviderFromHwnd(hwnd, &provider)) || !provider)
        return;
    /* host provider 从 HWND 读取标题/矩形；这一通知让屏幕阅读器在 XWindow
       的 title、geometry、visible 生命周期变化后重新获取标准属性。 */
    (void)UiaRaiseAutomationEvent(provider, UIA_LayoutInvalidatedEventId);
    provider->lpVtbl->Release(provider);
}

void XPlatformAccessibilityDriver_processEvents(void* nativeState)
{ (void)nativeState; }

#endif /* Windows UIA */
