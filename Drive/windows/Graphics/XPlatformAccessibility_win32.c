/**
 * @file       XPlatformAccessibility_win32.c
 * @brief      Windows UI Automation 辅助功能桥接。
 * @details    使用系统 HWND host provider 公开每个 XWindow；Windows 的
 *              UIA 客户端可通过 UI Automation Core 查询窗口名称、角色和
 *              几何。窗口对象树/属性变化以 LayoutInvalidated 通知刷新。
 *             [2026-12-12 草案] 追加 UIA fragment 片段树：窗口根 provider
 *             + 控件/控件内子槽位（XAccessibleChildProvider）provider，
 *             per-tab NameChanged/Selection/Focus 定位到子 provider；
 *             WM_GETOBJECT/UiaRootObjectId 由
 *             XPlatformAccessibilityWin32_handleGetObject 返回根 provider。
 */
#include "XPlatformAccessibility.h"

#if XWINDOW_ON && XACCESSIBLE_ON && XPLATFORMACCESSIBILITY_UIA_ON && \
    defined(_WIN32)

#include "XWindow.h"
#include "XAccessible.h"
#include "XWidget.h"
#include "XString.h"
#include "XPlatformNativeWindow.h"
#include "XMemory.h"
#include <windows.h>
#include <ole2.h>
#include <oleauto.h>
#include <UIAutomation.h>
#include <stddef.h>
#include <string.h>
#include "XStringUtils.h"   /* XStrlen 原型（size_t 返回，别靠隐式 int）。 */

/* [本机 SDK 兼容 2026-12-14] SDK 10.0.26100 的 UIAutomationCore.h 对这三个
 * 名字只有 enum/struct 标签、没有 typedef（C 模式下裸名字不可用，编译报
 * C2081「形参表中的名称非法」）；带 typedef 的 SDK 上这三个 typedef 会在
 * C11 下合法（重复 typedef 仅 C99 报错），届时可删。 */
typedef enum ProviderOptions ProviderOptions;
typedef enum NavigateDirection NavigateDirection;
typedef struct UiaRect UiaRect;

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
    XMemset(state, 0, sizeof(*state));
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


/* =========================================================================
 * 2026-12-12 Windows 批次草案：UIA per-tab 子 provider
 * -------------------------------------------------------------------------
 * 此前本后端只有窗口级 UiaHostProviderFromHwnd：XAccessibleChildProvider
 * 的 childIndex 虽被读出，但 UIA 侧没有「子对象 provider」，NameChanged /
 * Selection / Focus 只能退化为窗口级 LayoutInvalidated。本段按 Qt
 * qwindowsuiamainprovider.cpp 的形状补一个 **IRawElementProviderFragment
 * / FragmentRoot 片段树**：
 *   - 窗口节点 = fragment root（WM_GETOBJECT/UiaRootObjectId 返回它）；
 *   - 控件节点（XAccessible）与控件内子槽位（页签/滚动按钮，来自
 *     XAccessibleChildProvider）各是 root 下的 fragment；
 *   - 页签子槽位额外实现 IInvokeProvider + ISelectionItemProvider；
 *   - 事件按 childIndex 定位到子 provider（NameChanged 用
 *     UiaRaiseAutomationPropertyChangedEvent，Selection/Focus 用
 *     UiaRaiseAutomationEvent；结构变化用 UiaRaiseStructureChangedEvent）。
 *
 * 生命周期：provider 是**按需创建**的 COM 对象（ref=1 交给 UIA），
 * XAccessible* 是借用指针；UIA 只在 GUI 线程同步回调内使用本表，
 * 控件销毁与无障碍树重建也在 GUI 线程，故不另建弱引用注册表。真机验证时
 * 需重点观察控件销毁后 provider 的悬垂（Qt 用 QAccessibleInterface 的
 * isValid 兜底；本草案按同一线程前提先不加重型生命周期层）。
 * ========================================================================= */

typedef struct XWinUiaProvider XWinUiaProvider;

struct XWinUiaProvider
{
    /* 三个接口都内嵌在同一对象里：ifaceRoot 位于偏移 0，Simple/Fragment/
     * FragmentRoot 共用它的 vtable（派生 vtable 以基接口前缀布局）；
     * Invoke/SelectionItem 各自有独立 vtable，用 offsetof 反查对象。 */
    IRawElementProviderFragmentRoot ifaceRoot;
    IInvokeProvider ifaceInvoke;
    ISelectionItemProvider ifaceSelection;
    LONG ref;
    XPlatformAccessibilityWin32* state; /**< 借用；可为 NULL（WM_GETOBJECT）。 */
    HWND hwnd;                          /**< 借用；窗口根节点用。 */
    XAccessible* accessible;            /**< 借用；窗口/控件节点。 */
    XWidget* widget;                    /**< 借用；控件节点或子槽位的父控件。 */
    int childIndex;                     /**< -1=节点自身；>=0=子槽位。 */
    bool isRoot;                        /**< true=窗口 fragment root。 */
};

#define XWUA_FROM_ROOT(p)   ((XWinUiaProvider*)(p))
#define XWUA_FROM_INVOKE(p) ((XWinUiaProvider*)((char*)(p) - \
                             offsetof(XWinUiaProvider, ifaceInvoke)))
#define XWUA_FROM_SELECT(p) ((XWinUiaProvider*)((char*)(p) - \
                             offsetof(XWinUiaProvider, ifaceSelection)))

static HRESULT STDMETHODCALLTYPE xwua_QueryInterface(
    IRawElementProviderFragmentRoot* self, REFIID riid, void** ppv);
static ULONG STDMETHODCALLTYPE xwua_AddRef(
    IRawElementProviderFragmentRoot* self);
static ULONG STDMETHODCALLTYPE xwua_Release(
    IRawElementProviderFragmentRoot* self);
static HRESULT STDMETHODCALLTYPE xwua_get_ProviderOptions(
    IRawElementProviderSimple* self, ProviderOptions* pRetVal);
static HRESULT STDMETHODCALLTYPE xwua_GetPatternProvider(
    IRawElementProviderSimple* self, PATTERNID idPattern, IUnknown** pRetVal);
static HRESULT STDMETHODCALLTYPE xwua_GetPropertyValue(
    IRawElementProviderSimple* self, PROPERTYID idProp, VARIANT* pRetVal);
static HRESULT STDMETHODCALLTYPE xwua_get_HostRawElementProvider(
    IRawElementProviderSimple* self, IRawElementProviderSimple** pRetVal);
static HRESULT STDMETHODCALLTYPE xwua_Navigate(
    IRawElementProviderFragment* self, NavigateDirection direction,
    IRawElementProviderFragment** pRetVal);
static HRESULT STDMETHODCALLTYPE xwua_GetRuntimeId(
    IRawElementProviderFragment* self, SAFEARRAY** pRetVal);
static HRESULT STDMETHODCALLTYPE xwua_get_BoundingRectangle(
    IRawElementProviderFragment* self, UiaRect* pRetVal);
static HRESULT STDMETHODCALLTYPE xwua_GetEmbeddedFragmentRoots(
    IRawElementProviderFragment* self, SAFEARRAY** pRetVal);
static HRESULT STDMETHODCALLTYPE xwua_SetFocus(
    IRawElementProviderFragment* self);
static HRESULT STDMETHODCALLTYPE xwua_get_FragmentRoot(
    IRawElementProviderFragment* self, IRawElementProviderFragmentRoot** pRetVal);
static HRESULT STDMETHODCALLTYPE xwua_ElementProviderFromPoint(
    IRawElementProviderFragmentRoot* self, double x, double y,
    IRawElementProviderFragment** pRetVal);
static HRESULT STDMETHODCALLTYPE xwua_GetFocus(
    IRawElementProviderFragmentRoot* self,
    IRawElementProviderFragment** pRetVal);

static HRESULT STDMETHODCALLTYPE xwua_invoke_QueryInterface(
    IInvokeProvider* self, REFIID riid, void** ppv);
static ULONG STDMETHODCALLTYPE xwua_invoke_AddRef(IInvokeProvider* self);
static ULONG STDMETHODCALLTYPE xwua_invoke_Release(IInvokeProvider* self);
static HRESULT STDMETHODCALLTYPE xwua_Invoke(IInvokeProvider* self);

static HRESULT STDMETHODCALLTYPE xwua_select_QueryInterface(
    ISelectionItemProvider* self, REFIID riid, void** ppv);
static ULONG STDMETHODCALLTYPE xwua_select_AddRef(ISelectionItemProvider* self);
static ULONG STDMETHODCALLTYPE xwua_select_Release(ISelectionItemProvider* self);
static HRESULT STDMETHODCALLTYPE xwua_Select(ISelectionItemProvider* self);
static HRESULT STDMETHODCALLTYPE xwua_AddToSelection(
    ISelectionItemProvider* self);
static HRESULT STDMETHODCALLTYPE xwua_RemoveFromSelection(
    ISelectionItemProvider* self);
static HRESULT STDMETHODCALLTYPE xwua_get_IsSelected(
    ISelectionItemProvider* self, BOOL* pRetVal);
static HRESULT STDMETHODCALLTYPE xwua_get_SelectionContainer(
    ISelectionItemProvider* self, IRawElementProviderSimple** pRetVal);

/* IRawElementProviderFragmentRootVtbl = IUnknown + Simple + Fragment + Root。 */
/* [本机 SDK 兼容 2026-12-14] SDK 10.0.26100 的 IRawElementProviderFragmentRootVtbl
 * 只声明 IUnknown(3) + 本接口新增(2) 共 5 个成员，**不含** Simple/Fragment 的
 * 10 个继承成员；而 UIAutomationCore.dll 运行时按「完整扁平 15 项」ABI 调用
 * （与 C++ 继承顺序一致）。C 模式下按 15 项初始化 SDK 类型必报 C2078，故
 * 这里自带一份同 ABI 的私有 vtbl 类型；赋给 ifaceRoot.lpVtbl 时收窄转换
 * （见 xwua_create）。若未来 SDK 恢复全量成员声明，可删掉本类型并还原。 */
typedef struct XWUARootVtblFull {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(
        IRawElementProviderFragmentRoot* self, REFIID riid, void** ppv);
    ULONG (STDMETHODCALLTYPE *AddRef)(IRawElementProviderFragmentRoot* self);
    ULONG (STDMETHODCALLTYPE *Release)(IRawElementProviderFragmentRoot* self);
    HRESULT (STDMETHODCALLTYPE *get_ProviderOptions)(
        IRawElementProviderSimple* self, ProviderOptions* pRetVal);
    HRESULT (STDMETHODCALLTYPE *GetPatternProvider)(
        IRawElementProviderSimple* self, PATTERNID idPattern, IUnknown** pRetVal);
    HRESULT (STDMETHODCALLTYPE *GetPropertyValue)(
        IRawElementProviderSimple* self, PROPERTYID idProp, VARIANT* pRetVal);
    HRESULT (STDMETHODCALLTYPE *get_HostRawElementProvider)(
        IRawElementProviderSimple* self, IRawElementProviderSimple** pRetVal);
    HRESULT (STDMETHODCALLTYPE *Navigate)(
        IRawElementProviderFragment* self, NavigateDirection direction,
        IRawElementProviderFragment** pRetVal);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeId)(
        IRawElementProviderFragment* self, SAFEARRAY** pRetVal);
    HRESULT (STDMETHODCALLTYPE *get_BoundingRectangle)(
        IRawElementProviderFragment* self, UiaRect* pRetVal);
    HRESULT (STDMETHODCALLTYPE *GetEmbeddedFragmentRoots)(
        IRawElementProviderFragment* self, SAFEARRAY** pRetVal);
    HRESULT (STDMETHODCALLTYPE *SetFocus)(IRawElementProviderFragment* self);
    HRESULT (STDMETHODCALLTYPE *get_FragmentRoot)(
        IRawElementProviderFragment* self,
        IRawElementProviderFragmentRoot** pRetVal);
    HRESULT (STDMETHODCALLTYPE *ElementProviderFromPoint)(
        IRawElementProviderFragmentRoot* self, double x, double y,
        IRawElementProviderFragment** pRetVal);
    HRESULT (STDMETHODCALLTYPE *GetFocus)(
        IRawElementProviderFragmentRoot* self,
        IRawElementProviderFragment** pRetVal);
} XWUARootVtblFull;

static const XWUARootVtblFull g_xwuaRootVtbl = {
    xwua_QueryInterface,
    xwua_AddRef,
    xwua_Release,
    xwua_get_ProviderOptions,
    xwua_GetPatternProvider,
    xwua_GetPropertyValue,
    xwua_get_HostRawElementProvider,
    xwua_Navigate,
    xwua_GetRuntimeId,
    xwua_get_BoundingRectangle,
    xwua_GetEmbeddedFragmentRoots,
    xwua_SetFocus,
    xwua_get_FragmentRoot,
    xwua_ElementProviderFromPoint,
    xwua_GetFocus
};

static const IInvokeProviderVtbl g_xwuaInvokeVtbl = {
    xwua_invoke_QueryInterface,
    xwua_invoke_AddRef,
    xwua_invoke_Release,
    xwua_Invoke
};

static const ISelectionItemProviderVtbl g_xwuaSelectionVtbl = {
    xwua_select_QueryInterface,
    xwua_select_AddRef,
    xwua_select_Release,
    xwua_Select,
    xwua_AddToSelection,
    xwua_RemoveFromSelection,
    xwua_get_IsSelected,
    xwua_get_SelectionContainer
};

static XWinUiaProvider* xwua_create(XPlatformAccessibilityWin32* state,
                                    HWND hwnd, XAccessible* accessible,
                                    XWidget* widget, int childIndex,
                                    bool isRoot);
static XWinUiaProvider* xwua_rootForHwnd(HWND hwnd);
static XWinUiaProvider* xwua_parentProvider(XWinUiaProvider* p);
static XWinUiaProvider* xwua_childProvider(XWinUiaProvider* p, int index);
static int xwua_childCount(XWinUiaProvider* p);
static int xwua_indexOf(XWinUiaProvider* p);
static bool xwua_childInfo(XWinUiaProvider* p, int index,
                           XAccessibleChildInfo* info);
static XAccessibleState xwua_state(XWinUiaProvider* p);
static bool xwua_rect(XWinUiaProvider* p, UiaRect* out);
static const XAccessibleChildProvider* xwua_provider(XWinUiaProvider* p);
static void xwua_nameUtf8(XWinUiaProvider* p, char* out, size_t cap);
static BSTR xwua_bstr(const char* utf8);
static LONG xwua_controlType(XWinUiaProvider* p);

static void xwua_addRefObj(XWinUiaProvider* p)
{
    InterlockedIncrement(&p->ref);
}

static ULONG xwua_releaseObj(XWinUiaProvider* p)
{
    LONG ref = InterlockedDecrement(&p->ref);
    if (ref == 0) {
        XFree_System(p);
        return 0;
    }
    return (ULONG)ref;
}

static bool xwua_isIUnknown(REFIID riid)
{
    return IsEqualIID(riid, &IID_IUnknown);
}

static HRESULT STDMETHODCALLTYPE xwua_QueryInterface(
    IRawElementProviderFragmentRoot* self, REFIID riid, void** ppv)
{
    XWinUiaProvider* p = XWUA_FROM_ROOT(self);
    if (!ppv) return E_INVALIDARG;
    *ppv = NULL;
    if (!p) return E_NOINTERFACE;
    if (xwua_isIUnknown(riid) ||
        IsEqualIID(riid, &IID_IRawElementProviderSimple) ||
        IsEqualIID(riid, &IID_IRawElementProviderFragment) ||
        IsEqualIID(riid, &IID_IRawElementProviderFragmentRoot)) {
        *ppv = (void*)&p->ifaceRoot;
        xwua_addRefObj(p);
        return S_OK;
    }
    if (p->childIndex >= 0 && IsEqualIID(riid, &IID_IInvokeProvider)) {
        *ppv = (void*)&p->ifaceInvoke;
        xwua_addRefObj(p);
        return S_OK;
    }
    if (p->childIndex >= 0 && IsEqualIID(riid, &IID_ISelectionItemProvider)) {
        *ppv = (void*)&p->ifaceSelection;
        xwua_addRefObj(p);
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE xwua_AddRef(
    IRawElementProviderFragmentRoot* self)
{
    XWinUiaProvider* p = XWUA_FROM_ROOT(self);
    if (!p) return 0;
    xwua_addRefObj(p);
    return (ULONG)p->ref;
}

static ULONG STDMETHODCALLTYPE xwua_Release(
    IRawElementProviderFragmentRoot* self)
{
    XWinUiaProvider* p = XWUA_FROM_ROOT(self);
    return p ? xwua_releaseObj(p) : 0;
}

static HRESULT STDMETHODCALLTYPE xwua_invoke_QueryInterface(
    IInvokeProvider* self, REFIID riid, void** ppv)
{
    XWinUiaProvider* p = XWUA_FROM_INVOKE(self);
    if (!ppv) return E_INVALIDARG;
    *ppv = NULL;
    if (!p) return E_NOINTERFACE;
    if (xwua_isIUnknown(riid) || IsEqualIID(riid, &IID_IInvokeProvider)) {
        *ppv = (void*)&p->ifaceInvoke;
        xwua_addRefObj(p);
        return S_OK;
    }
    return xwua_QueryInterface(&p->ifaceRoot, riid, ppv);
}

static ULONG STDMETHODCALLTYPE xwua_invoke_AddRef(IInvokeProvider* self)
{
    XWinUiaProvider* p = XWUA_FROM_INVOKE(self);
    if (!p) return 0;
    xwua_addRefObj(p);
    return (ULONG)p->ref;
}

static ULONG STDMETHODCALLTYPE xwua_invoke_Release(IInvokeProvider* self)
{
    XWinUiaProvider* p = XWUA_FROM_INVOKE(self);
    return p ? xwua_releaseObj(p) : 0;
}

static HRESULT STDMETHODCALLTYPE xwua_select_QueryInterface(
    ISelectionItemProvider* self, REFIID riid, void** ppv)
{
    XWinUiaProvider* p = XWUA_FROM_SELECT(self);
    if (!ppv) return E_INVALIDARG;
    *ppv = NULL;
    if (!p) return E_NOINTERFACE;
    if (xwua_isIUnknown(riid) || IsEqualIID(riid, &IID_ISelectionItemProvider)) {
        *ppv = (void*)&p->ifaceSelection;
        xwua_addRefObj(p);
        return S_OK;
    }
    return xwua_QueryInterface(&p->ifaceRoot, riid, ppv);
}

static ULONG STDMETHODCALLTYPE xwua_select_AddRef(ISelectionItemProvider* self)
{
    XWinUiaProvider* p = XWUA_FROM_SELECT(self);
    if (!p) return 0;
    xwua_addRefObj(p);
    return (ULONG)p->ref;
}

static ULONG STDMETHODCALLTYPE xwua_select_Release(ISelectionItemProvider* self)
{
    XWinUiaProvider* p = XWUA_FROM_SELECT(self);
    return p ? xwua_releaseObj(p) : 0;
}

static const XAccessibleChildProvider* xwua_provider(XWinUiaProvider* p)
{
    if (!p || !p->widget) return NULL;
    return XPlatformAccessibility_childProviderFor(p->widget);
}

static int xwua_childCount(XWinUiaProvider* p)
{
    const XAccessibleChildProvider* provider;
    if (!p) return 0;
    if (p->childIndex >= 0) return 0;
    provider = xwua_provider(p);
    if (provider)
        return provider->childCount(p->widget);
    return p->accessible ? (int)XAccessible_childCount(p->accessible) : 0;
}

static bool xwua_childInfo(XWinUiaProvider* p, int index,
                           XAccessibleChildInfo* info)
{
    const XAccessibleChildProvider* provider;
    if (!p || !info || index < 0) return false;
    XMemset(info, 0, sizeof(*info));
    provider = xwua_provider(p);
    if (provider)
        return provider->childInfo(p->widget, index, info);
    return false;
}

static XAccessibleState xwua_state(XWinUiaProvider* p)
{
    XAccessibleChildInfo info;
    if (!p) return 0;
    if (p->childIndex >= 0) {
        if (xwua_childInfo(p, p->childIndex, &info)) {
            XAccessibleState state = info.state;
            if (info.name) XClassDelete((XClass*)info.name);
            if (info.description) XClassDelete((XClass*)info.description);
            if (info.help) XClassDelete((XClass*)info.help);
            return state;
        }
        return 0;
    }
    return p->accessible ? XAccessible_state(p->accessible) : 0;
}

static bool xwua_rect(XWinUiaProvider* p, UiaRect* out)
{
    XAccessibleChildInfo info;
    XRect rect;
    if (!p || !out) return false;
    if (p->childIndex >= 0) {
        if (!xwua_childInfo(p, p->childIndex, &info)) return false;
        out->left = (double)info.x;
        out->top = (double)info.y;
        out->width = (double)info.width;
        out->height = (double)info.height;
        if (info.name) XClassDelete((XClass*)info.name);
        if (info.description) XClassDelete((XClass*)info.description);
        if (info.help) XClassDelete((XClass*)info.help);
        return true;
    }
    if (!p->accessible) return false;
    rect = XAccessible_rect(p->accessible);
    out->left = (double)rect.x;
    out->top = (double)rect.y;
    out->width = (double)rect.width;
    out->height = (double)rect.height;
    return true;
}

static void xwua_nameUtf8(XWinUiaProvider* p, char* out, size_t cap)
{
    XString* text = NULL;
    XAccessibleChildInfo info;
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!p) return;
    if (p->childIndex >= 0) {
        if (xwua_childInfo(p, p->childIndex, &info)) {
            if (info.name) {
                const char* utf8 = XString_toUtf8(info.name);
                if (utf8) {
                    size_t n = XStrlen(utf8);
                    if (n >= cap) n = cap - 1;
                    XMemcpy(out, utf8, n);
                    out[n] = '\0';
                }
                XClassDelete((XClass*)info.name);
            }
            if (info.description) XClassDelete((XClass*)info.description);
            if (info.help) XClassDelete((XClass*)info.help);
        }
        return;
    }
    if (p->accessible) text = XAccessible_name(p->accessible);
    if (text) {
        const char* utf8 = XString_toUtf8(text);
        if (utf8) {
            size_t n = XStrlen(utf8);
            if (n >= cap) n = cap - 1;
            XMemcpy(out, utf8, n);
            out[n] = '\0';
        }
        XClassDelete((XClass*)text);
    }
}

static BSTR xwua_bstr(const char* utf8)
{
    wchar_t* wide;
    int n;
    BSTR bstr;
    if (!utf8 || !utf8[0]) return NULL;
    n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    if (n <= 0) return NULL;
    wide = (wchar_t*)XMalloc_System(sizeof(wchar_t) * (size_t)n);
    if (!wide) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wide, n);
    bstr = SysAllocString(wide);
    XFree_System(wide);
    return bstr;
}

static LONG xwua_controlType(XWinUiaProvider* p)
{
    XAccessibleChildInfo info;
    const XAccessibleChildProvider* provider;
    int containerRole;
    if (!p) return UIA_CustomControlTypeId;
    if (p->isRoot) return UIA_WindowControlTypeId;
    if (p->childIndex >= 0) {
        if (xwua_childInfo(p, p->childIndex, &info)) {
            LONG type = (info.role == XAccessibleChildRole_PageTab)
                            ? UIA_TabItemControlTypeId
                            : (info.role == XAccessibleChildRole_Button
                                   ? UIA_ButtonControlTypeId
                                   : UIA_CustomControlTypeId);
            if (info.name) XClassDelete((XClass*)info.name);
            if (info.description) XClassDelete((XClass*)info.description);
            if (info.help) XClassDelete((XClass*)info.help);
            return type;
        }
        return UIA_CustomControlTypeId;
    }
    provider = xwua_provider(p);
    containerRole = (provider && provider->containerRole)
                        ? provider->containerRole(p->widget) : 0;
    if (containerRole == XAccessibleChildRole_PageTabList)
        return UIA_TabControlTypeId;
    if (!p->accessible) return UIA_CustomControlTypeId;
    switch (XAccessible_role(p->accessible)) {
    case XAccessibleRole_Window: return UIA_WindowControlTypeId;
    case XAccessibleRole_Button: return UIA_ButtonControlTypeId;
    case XAccessibleRole_Text:   return UIA_TextControlTypeId;
    case XAccessibleRole_List:   return UIA_ListControlTypeId;
    case XAccessibleRole_Table:  return UIA_TableControlTypeId;
    default:                     return UIA_CustomControlTypeId;
    }
}

static HRESULT STDMETHODCALLTYPE xwua_get_ProviderOptions(
    IRawElementProviderSimple* self, ProviderOptions* pRetVal)
{
    (void)self;
    if (!pRetVal) return E_INVALIDARG;
    *pRetVal = (ProviderOptions)(ProviderOptions_ServerSideProvider |
                                 ProviderOptions_UseComThreading);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE xwua_GetPatternProvider(
    IRawElementProviderSimple* self, PATTERNID idPattern, IUnknown** pRetVal)
{
    XWinUiaProvider* p = XWUA_FROM_ROOT((IRawElementProviderFragmentRoot*)self);
    if (!pRetVal) return E_INVALIDARG;
    *pRetVal = NULL;
    if (p && p->childIndex >= 0) {
        if (idPattern == UIA_InvokePatternId) {
            *pRetVal = (IUnknown*)&p->ifaceInvoke;
            xwua_addRefObj(p);
            return S_OK;
        }
        if (idPattern == UIA_SelectionItemPatternId) {
            *pRetVal = (IUnknown*)&p->ifaceSelection;
            xwua_addRefObj(p);
            return S_OK;
        }
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE xwua_GetPropertyValue(
    IRawElementProviderSimple* self, PROPERTYID idProp, VARIANT* pRetVal)
{
    XWinUiaProvider* p = XWUA_FROM_ROOT((IRawElementProviderFragmentRoot*)self);
    XAccessibleState state;
    char name[512];
    if (!pRetVal) return E_INVALIDARG;
    VariantInit(pRetVal);
    if (!p) return UIA_E_ELEMENTNOTAVAILABLE;
    state = xwua_state(p);
    /* [本机 SDK 兼容 2026-12-14] UIA_*PropertyId 在 SDK 里是 extern const
     * 全局变量（不是宏），C 模式不能作 case 标签（C2051「case 表达式不是
     * 常量」），改 if/else 链；语义与原 switch 逐一对应。 */
    if (idProp == UIA_ProcessIdPropertyId) {
        pRetVal->vt = VT_I4;
        pRetVal->lVal = (LONG)GetCurrentProcessId();
    } else if (idProp == UIA_ControlTypePropertyId) {
        pRetVal->vt = VT_I4;
        pRetVal->lVal = xwua_controlType(p);
    } else if (idProp == UIA_NamePropertyId) {
        xwua_nameUtf8(p, name, sizeof(name));
        pRetVal->vt = VT_BSTR;
        pRetVal->bstrVal = xwua_bstr(name);
        if (!pRetVal->bstrVal) pRetVal->vt = VT_EMPTY;
    } else if (idProp == UIA_IsEnabledPropertyId) {
        pRetVal->vt = VT_BOOL;
        pRetVal->boolVal = (state & XACCESSIBLE_STATE_ENABLED) ? VARIANT_TRUE
                                                              : VARIANT_FALSE;
    } else if (idProp == UIA_IsKeyboardFocusablePropertyId) {
        pRetVal->vt = VT_BOOL;
        pRetVal->boolVal = (state & XACCESSIBLE_STATE_FOCUSABLE)
                               ? VARIANT_TRUE : VARIANT_FALSE;
    } else if (idProp == UIA_HasKeyboardFocusPropertyId) {
        pRetVal->vt = VT_BOOL;
        pRetVal->boolVal = (state & XACCESSIBLE_STATE_FOCUSED)
                               ? VARIANT_TRUE : VARIANT_FALSE;
    } else if (idProp == UIA_IsOffscreenPropertyId) {
        pRetVal->vt = VT_BOOL;
        pRetVal->boolVal = (state & (XACCESSIBLE_STATE_VISIBLE |
                                     XACCESSIBLE_STATE_SHOWING))
                               ? VARIANT_FALSE : VARIANT_TRUE;
    } else if (idProp == UIA_IsControlElementPropertyId ||
               idProp == UIA_IsContentElementPropertyId) {
        pRetVal->vt = VT_BOOL;
        pRetVal->boolVal = VARIANT_TRUE;
    } else if (idProp == UIA_SelectionItemIsSelectedPropertyId) {
        pRetVal->vt = VT_BOOL;
        pRetVal->boolVal = (state & XACCESSIBLE_STATE_SELECTED)
                               ? VARIANT_TRUE : VARIANT_FALSE;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE xwua_get_HostRawElementProvider(
    IRawElementProviderSimple* self, IRawElementProviderSimple** pRetVal)
{
    XWinUiaProvider* p = XWUA_FROM_ROOT((IRawElementProviderFragmentRoot*)self);
    if (!pRetVal) return E_INVALIDARG;
    *pRetVal = NULL;
    if (p && p->isRoot && p->hwnd)
        return UiaHostProviderFromHwnd(p->hwnd, pRetVal);
    return S_OK;
}

static XWinUiaProvider* xwua_create(XPlatformAccessibilityWin32* state,
                                    HWND hwnd, XAccessible* accessible,
                                    XWidget* widget, int childIndex,
                                    bool isRoot)
{
    XWinUiaProvider* p;
    if (!accessible && !isRoot) return NULL;
    p = (XWinUiaProvider*)XMalloc_System(sizeof(*p));
    if (!p) return NULL;
    XMemset(p, 0, sizeof(*p));
    p->ifaceRoot.lpVtbl = (IRawElementProviderFragmentRootVtbl*)&g_xwuaRootVtbl;
    p->ifaceInvoke.lpVtbl = &g_xwuaInvokeVtbl;
    p->ifaceSelection.lpVtbl = &g_xwuaSelectionVtbl;
    p->ref = 1;
    p->state = state;
    p->hwnd = hwnd;
    p->accessible = accessible;
    p->widget = widget;
    p->childIndex = childIndex;
    p->isRoot = isRoot;
    return p;
}

static XWinUiaProvider* xwua_rootForHwnd(HWND hwnd)
{
    XWindow* window;
    XAccessible* root;
    if (!hwnd) return NULL;
    window = XPlatformNativeWindow_windowForWinId((XWindowId)(uintptr_t)hwnd);
    if (!window) return NULL;
    root = (XAccessible*)XWindow_accessibleRoot(window);
    if (!root) return NULL;
    return xwua_create(NULL, hwnd, root, NULL, -1, true);
}

static XWinUiaProvider* xwua_parentProvider(XWinUiaProvider* p)
{
    XAccessible* parent;
    XWindow* window;
    XAccessible* root;
    if (!p || p->isRoot) return NULL;
    if (p->childIndex >= 0)
        return xwua_create(p->state, p->hwnd, p->accessible, p->widget,
                           -1, false);
    parent = XAccessible_parent(p->accessible);
    if (parent)
        return xwua_create(p->state, p->hwnd, parent,
                           XAccessible_widget(parent), -1, false);
    window = XAccessible_window(p->accessible);
    root = window ? (XAccessible*)XWindow_accessibleRoot(window) : NULL;
    if (!root) return NULL;
    return xwua_create(p->state, p->hwnd, root, NULL, -1, true);
}

static int xwua_indexOf(XWinUiaProvider* p)
{
    XWinUiaProvider* parent;
    int count;
    int i;
    if (!p) return -1;
    if (p->childIndex >= 0) return p->childIndex;
    parent = xwua_parentProvider(p);
    if (!parent) return -1;
    count = xwua_childCount(parent);
    for (i = 0; i < count; ++i) {
        XWinUiaProvider* sibling = xwua_childProvider(parent, i);
        XAccessible* target;
        if (!sibling) continue;
        target = sibling->accessible;
        if (target == p->accessible) {
            xwua_releaseObj(sibling);
            xwua_releaseObj(parent);
            return i;
        }
        xwua_releaseObj(sibling);
    }
    xwua_releaseObj(parent);
    return -1;
}

static XWinUiaProvider* xwua_childProvider(XWinUiaProvider* p, int index)
{
    const XAccessibleChildProvider* provider;
    XAccessible* child;
    if (!p || p->childIndex >= 0 || index < 0) return NULL;
    if (index >= xwua_childCount(p)) return NULL;
    provider = xwua_provider(p);
    if (provider)
        return xwua_create(p->state, p->hwnd, p->accessible, p->widget,
                           index, false);
    child = XAccessible_childAtIndex(p->accessible, (size_t)index);
    if (!child) return NULL;
    return xwua_create(p->state, p->hwnd, child,
                       XAccessible_widget(child), -1, false);
}

static HRESULT STDMETHODCALLTYPE xwua_Navigate(
    IRawElementProviderFragment* self, NavigateDirection direction,
    IRawElementProviderFragment** pRetVal)
{
    XWinUiaProvider* p = XWUA_FROM_ROOT((IRawElementProviderFragmentRoot*)self);
    XWinUiaProvider* target = NULL;
    int count;
    int i;
    if (!pRetVal) return E_INVALIDARG;
    *pRetVal = NULL;
    if (!p) return UIA_E_ELEMENTNOTAVAILABLE;
    switch (direction) {
    case NavigateDirection_Parent:
        target = xwua_parentProvider(p);
        break;
    case NavigateDirection_FirstChild:
        count = xwua_childCount(p);
        for (i = 0; i < count; ++i) {
            target = xwua_childProvider(p, i);
            if (target) break;
        }
        break;
    case NavigateDirection_LastChild:
        count = xwua_childCount(p);
        for (i = count - 1; i >= 0; --i) {
            target = xwua_childProvider(p, i);
            if (target) break;
        }
        break;
    case NavigateDirection_NextSibling:
    case NavigateDirection_PreviousSibling:
    {
        XWinUiaProvider* parent = xwua_parentProvider(p);
        int index = xwua_indexOf(p);
        if (parent && index >= 0) {
            int step = (direction == NavigateDirection_NextSibling) ? 1 : -1;
            for (i = index + step; i >= 0 && i < xwua_childCount(parent);
                 i += step) {
                target = xwua_childProvider(parent, i);
                if (target) break;
            }
        }
        if (parent) xwua_releaseObj(parent);
        break;
    }
    default:
        break;
    }
    if (!target) return S_OK;
    *pRetVal = (IRawElementProviderFragment*)&target->ifaceRoot;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE xwua_GetRuntimeId(
    IRawElementProviderFragment* self, SAFEARRAY** pRetVal)
{
    XWinUiaProvider* p = XWUA_FROM_ROOT((IRawElementProviderFragmentRoot*)self);
    SAFEARRAY* array;
    int ids[2];
    LONG index;
    if (!pRetVal) return E_INVALIDARG;
    *pRetVal = NULL;
    if (!p) return UIA_E_ELEMENTNOTAVAILABLE;
    ids[0] = UiaAppendRuntimeId;
    ids[1] = (int)(((uintptr_t)p->accessible >> 4) ^
                   (uintptr_t)(p->childIndex + 0x1000));
    array = SafeArrayCreateVector(VT_I4, 0, 2);
    if (!array) return E_OUTOFMEMORY;
    for (index = 0; index < 2; ++index)
        SafeArrayPutElement(array, &index, &ids[index]);
    *pRetVal = array;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE xwua_get_BoundingRectangle(
    IRawElementProviderFragment* self, UiaRect* pRetVal)
{
    XWinUiaProvider* p = XWUA_FROM_ROOT((IRawElementProviderFragmentRoot*)self);
    if (!pRetVal) return E_INVALIDARG;
    if (!p || !xwua_rect(p, pRetVal)) return UIA_E_ELEMENTNOTAVAILABLE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE xwua_GetEmbeddedFragmentRoots(
    IRawElementProviderFragment* self, SAFEARRAY** pRetVal)
{
    (void)self;
    if (!pRetVal) return E_INVALIDARG;
    *pRetVal = NULL;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE xwua_SetFocus(
    IRawElementProviderFragment* self)
{
    XWinUiaProvider* p = XWUA_FROM_ROOT((IRawElementProviderFragmentRoot*)self);
    if (!p) return UIA_E_ELEMENTNOTAVAILABLE;
    if (p->childIndex >= 0) {
        const XAccessibleChildProvider* provider = xwua_provider(p);
        if (provider && provider->pressChild &&
            provider->pressChild(p->widget, p->childIndex))
            return S_OK;
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (p->widget) {
        XWidget_setFocus(p->widget);
        return S_OK;
    }
    return UIA_E_ELEMENTNOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE xwua_get_FragmentRoot(
    IRawElementProviderFragment* self,
    IRawElementProviderFragmentRoot** pRetVal)
{
    XWinUiaProvider* p = XWUA_FROM_ROOT((IRawElementProviderFragmentRoot*)self);
    XWinUiaProvider* root;
    if (!pRetVal) return E_INVALIDARG;
    *pRetVal = NULL;
    if (!p) return UIA_E_ELEMENTNOTAVAILABLE;
    if (p->isRoot) {
        *pRetVal = &p->ifaceRoot;
        xwua_addRefObj(p);
        return S_OK;
    }
    root = xwua_rootForHwnd(p->hwnd);
    if (!root) return S_OK;
    *pRetVal = &root->ifaceRoot;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE xwua_ElementProviderFromPoint(
    IRawElementProviderFragmentRoot* self, double x, double y,
    IRawElementProviderFragment** pRetVal)
{
    XWinUiaProvider* p = XWUA_FROM_ROOT(self);
    int count;
    int i;
    if (!pRetVal) return E_INVALIDARG;
    *pRetVal = NULL;
    if (!p) return UIA_E_ELEMENTNOTAVAILABLE;
    count = xwua_childCount(p);
    for (i = 0; i < count; ++i) {
        XWinUiaProvider* child = xwua_childProvider(p, i);
        UiaRect rect;
        bool inside = false;
        if (!child) continue;
        if (xwua_rect(child, &rect)) {
            inside = (x >= rect.left && x < rect.left + rect.width &&
                      y >= rect.top && y < rect.top + rect.height);
        }
        if (inside) {
            *pRetVal = (IRawElementProviderFragment*)&child->ifaceRoot;
            return S_OK;
        }
        xwua_releaseObj(child);
    }
    *pRetVal = (IRawElementProviderFragment*)&p->ifaceRoot;
    xwua_addRefObj(p);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE xwua_GetFocus(
    IRawElementProviderFragmentRoot* self,
    IRawElementProviderFragment** pRetVal)
{
    XWinUiaProvider* p = XWUA_FROM_ROOT(self);
    int count;
    int i;
    if (!pRetVal) return E_INVALIDARG;
    *pRetVal = NULL;
    if (!p) return UIA_E_ELEMENTNOTAVAILABLE;
    count = xwua_childCount(p);
    for (i = 0; i < count; ++i) {
        XWinUiaProvider* child = xwua_childProvider(p, i);
        XAccessibleState state;
        if (!child) continue;
        state = xwua_state(child);
        if (state & (XACCESSIBLE_STATE_FOCUSED | XACCESSIBLE_STATE_SELECTED)) {
            *pRetVal = (IRawElementProviderFragment*)&child->ifaceRoot;
            return S_OK;
        }
        xwua_releaseObj(child);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE xwua_Invoke(IInvokeProvider* self)
{
    XWinUiaProvider* p = XWUA_FROM_INVOKE(self);
    const XAccessibleChildProvider* provider;
    if (!p) return UIA_E_ELEMENTNOTAVAILABLE;
    if (p->childIndex >= 0) {
        provider = xwua_provider(p);
        if (provider && provider->pressChild &&
            provider->pressChild(p->widget, p->childIndex))
            return S_OK;
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (p->widget) {
        XWidget_setFocus(p->widget);
        return S_OK;
    }
    return UIA_E_ELEMENTNOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE xwua_Select(ISelectionItemProvider* self)
{
    XWinUiaProvider* p = XWUA_FROM_SELECT(self);
    const XAccessibleChildProvider* provider;
    if (!p) return UIA_E_ELEMENTNOTAVAILABLE;
    provider = xwua_provider(p);
    if (p->childIndex >= 0 && provider && provider->pressChild &&
        provider->pressChild(p->widget, p->childIndex))
        return S_OK;
    return UIA_E_ELEMENTNOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE xwua_AddToSelection(
    ISelectionItemProvider* self)
{
    (void)self;
    return S_OK; /* 页签条单选：已选中即幂等。 */
}

static HRESULT STDMETHODCALLTYPE xwua_RemoveFromSelection(
    ISelectionItemProvider* self)
{
    (void)self;
    return S_OK; /* 页签条不允许空选（Qt 同：选中态由当前页决定）。 */
}

static HRESULT STDMETHODCALLTYPE xwua_get_IsSelected(
    ISelectionItemProvider* self, BOOL* pRetVal)
{
    XWinUiaProvider* p = XWUA_FROM_SELECT(self);
    if (!pRetVal) return E_INVALIDARG;
    *pRetVal = FALSE;
    if (!p) return UIA_E_ELEMENTNOTAVAILABLE;
    *pRetVal = (xwua_state(p) & XACCESSIBLE_STATE_SELECTED) ? TRUE : FALSE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE xwua_get_SelectionContainer(
    ISelectionItemProvider* self, IRawElementProviderSimple** pRetVal)
{
    XWinUiaProvider* p = XWUA_FROM_SELECT(self);
    XWinUiaProvider* parent;
    if (!pRetVal) return E_INVALIDARG;
    *pRetVal = NULL;
    if (!p) return UIA_E_ELEMENTNOTAVAILABLE;
    parent = xwua_parentProvider(p);
    if (!parent) return S_OK;
    *pRetVal = (IRawElementProviderSimple*)&parent->ifaceRoot;
    return S_OK;
}

/* 2026-12-12：WM_GETOBJECT/UiaRootObjectId 入口（原生窗口过程调用）。
 * 返回真表示已用 UiaReturnRawElementProvider 填写 LRESULT。 */
bool XPlatformAccessibilityWin32_handleGetObject(HWND hwnd, WPARAM wParam,
                                                 LPARAM lParam,
                                                 LRESULT* outResult)
{
    XWinUiaProvider* root;
    if (!outResult || !hwnd) return false;
    if ((int)(INT_PTR)lParam != (int)UiaRootObjectId) return false;
    root = xwua_rootForHwnd(hwnd);
    if (!root) return false;
    *outResult = UiaReturnRawElementProvider(
        hwnd, wParam, lParam, (IRawElementProviderSimple*)&root->ifaceRoot);
    xwua_releaseObj(root);
    return true;
}

/** @brief 子槽位事件定位：返回 true 表示已按 per-tab 发出。 */
static bool xwua_raiseChildEvent(XPlatformAccessibilityWin32* state,
                                 XAccessibleEvent event,
                                 XAccessible* accessible, int childIndex)
{
    XWinUiaProvider* child;
    XWinUiaProvider* root;
    XWidget* widget;
    XAccessibleChildInfo info;
    XWindow* window;
    HWND hwnd;
    char name[512];
    XAccessibleState stateBits;
    if (!accessible || childIndex < 0) return false;
    widget = XAccessible_widget(accessible);
    if (!widget || !XPlatformAccessibility_childProviderFor(widget))
        return false;
    window = XAccessible_window(accessible);
    hwnd = window ? (HWND)(uintptr_t)XWindow_winId(window) : NULL;
    child = xwua_create(state, hwnd, accessible, widget, childIndex, false);
    if (!child) return false;
    XMemset(&info, 0, sizeof(info));
    if (!xwua_childInfo(child, childIndex, &info)) {
        xwua_releaseObj(child);
        return false;
    }
    bool handled = false;
    name[0] = '\0';
    if (info.name) {
        const char* utf8 = XString_toUtf8(info.name);
        if (utf8) {
            size_t n = XStrlen(utf8);
            if (n >= sizeof(name)) n = sizeof(name) - 1;
            XMemcpy(name, utf8, n);
            name[n] = '\0';
        }
    }
    stateBits = info.state;
    if (info.name) XClassDelete((XClass*)info.name);
    if (info.description) XClassDelete((XClass*)info.description);
    if (info.help) XClassDelete((XClass*)info.help);

    switch (event) {
    case XAccessibleEvent_NameChanged:
    {
        VARIANT oldValue;
        VARIANT newValue;
        VariantInit(&oldValue);
        VariantInit(&newValue);
        newValue.vt = VT_BSTR;
        newValue.bstrVal = xwua_bstr(name);
        if (!newValue.bstrVal) {
            newValue.vt = VT_EMPTY;
        } else {
            UiaRaiseAutomationPropertyChangedEvent(
                (IRawElementProviderSimple*)&child->ifaceRoot,
                UIA_NamePropertyId, oldValue, newValue);
            VariantClear(&newValue);
            handled = true;
        }
        break;
    }
    case XAccessibleEvent_Selection:
        UiaRaiseAutomationEvent(
            (IRawElementProviderSimple*)&child->ifaceRoot,
            UIA_SelectionItem_ElementSelectedEventId);
        handled = true;
        break;
    case XAccessibleEvent_Focus:
        UiaRaiseAutomationEvent(
            (IRawElementProviderSimple*)&child->ifaceRoot,
            UIA_AutomationFocusChangedEventId);
        handled = true;
        break;
    case XAccessibleEvent_StateChanged:
    {
        VARIANT oldValue;
        VARIANT newValue;
        VariantInit(&oldValue);
        VariantInit(&newValue);
        newValue.vt = VT_BOOL;
        newValue.boolVal = (stateBits & XACCESSIBLE_STATE_SELECTED)
                               ? VARIANT_TRUE : VARIANT_FALSE;
        UiaRaiseAutomationPropertyChangedEvent(
            (IRawElementProviderSimple*)&child->ifaceRoot,
            UIA_SelectionItemIsSelectedPropertyId, oldValue, newValue);
        handled = true;
        break;
    }
    case XAccessibleEvent_ObjectCreated:
    case XAccessibleEvent_ObjectDestroyed:
        root = xwua_rootForHwnd(hwnd);
        if (root) {
            UiaRaiseStructureChangedEvent(
                (IRawElementProviderSimple*)&root->ifaceRoot,
                StructureChangeType_ChildrenInvalidated, NULL, 0);
            xwua_releaseObj(root);
            handled = true;
        }
        break;
    default:
        break;
    }
    xwua_releaseObj(child);
    return handled;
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
    /* [2026-12-12] per-tab 子槽位：有子对象提供者时按 provider 定位到
     * 具体页签/滚动按钮；失败才回落到窗口级 LayoutInvalidated。 */
    if (childIndex >= 0 && accessible &&
        xwua_raiseChildEvent(state, event, accessible, childIndex))
        return;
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
