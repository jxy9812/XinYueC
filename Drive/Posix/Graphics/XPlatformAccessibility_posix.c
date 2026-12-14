/**
 * @file       XPlatformAccessibility_posix.c
 * @brief      Linux AT-SPI D-Bus 辅助功能桥接。
 * @details    本后端在 AT-SPI bus 可用时注册 application root，并公开
 *              org.a11y.atspi.Accessible/Application/Component 的基础查询
 *              面；无 AT-SPI registry 的普通桌面会话退化为 session D-Bus
 *              服务，方便诊断与后续 registry 启动后重连。
 */
#include "XPlatformAccessibility.h"

#if XWINDOW_ON && XACCESSIBLE_ON && XPLATFORMACCESSIBILITY_ATSPI_ON && \
    defined(__linux__) && defined(XINYUE_C_HAS_DBUS)

#include "XGuiApplication.h"
#if XWIDGET_ON
#include "XApplication.h"
#include "XWidget.h"
#endif
#include "XWindow.h"
#include "XMemory.h"
#include <dbus/dbus.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define XPA_BUS_NAME "org.xinyue.XGui.Accessibility"
#define XPA_ROOT_PATH "/org/a11y/atspi/accessible/root"
#define XPA_WINDOW_PREFIX "/org/a11y/atspi/accessible/window/"
#define XPA_FOREIGN_WINDOW_PREFIX "/org/a11y/atspi/accessible/foreign/"
#define XPA_WIDGET_PREFIX "/org/a11y/atspi/accessible/widget/"
#define XPA_NULL_PATH "/org/a11y/atspi/accessible/null"
/** @brief 控件内子对象（页签/滚动按钮）路径尾巴。
 *  @details 对标 Qt 的 AT-SPI 桥「一个可访问接口一个 object path」
 *           （pathForInterface 按接口 id 生成，atspiadaptor.cpp:1749-1757）；
 *           本框架的页签子对象挂在所属控件路径下（`.../widget/<ptr>/tab/<n>`），
 *           与控件自身的路径同前缀，便于 GetParent/GetIndexInParent 反解。 */
#define XPA_TAB_SUFFIX "/tab/"

typedef struct XPlatformAccessibilityPosix
{
    DBusConnection* connection;
    XPlatformAccessibility* bridge;
    bool active;
} XPlatformAccessibilityPosix;

static const char g_xpaIntrospection[] =
    "<node>"
    "<interface name='org.a11y.atspi.Accessible'>"
    "<method name='GetName'><arg type='s' direction='out'/></method>"
    "<method name='GetDescription'><arg type='s' direction='out'/></method>"
    "<method name='GetRole'><arg type='u' direction='out'/></method>"
    "<method name='GetChildCount'><arg type='i' direction='out'/></method>"
    "<method name='GetChildAtIndex'><arg type='i' direction='in'/>"
    "<arg type='(so)' direction='out'/></method>"
    "<method name='GetChildren'><arg type='a(so)' direction='out'/></method>"
    "<method name='GetParent'><arg type='(so)' direction='out'/></method>"
    "<method name='GetIndexInParent'><arg type='i' direction='out'/></method>"
    "<method name='GetRoleName'><arg type='s' direction='out'/></method>"
    "<method name='GetState'><arg type='au' direction='out'/></method>"
    "</interface>"
    "<interface name='org.a11y.atspi.Application'>"
    "<method name='GetToolkitName'><arg type='s' direction='out'/></method>"
    "<method name='GetVersion'><arg type='s' direction='out'/></method>"
    "</interface>"
    "<interface name='org.a11y.atspi.Component'>"
    "<method name='GetExtents'><arg type='u' direction='in'/>"
    "<arg type='i' direction='out'/><arg type='i' direction='out'/>"
    "<arg type='i' direction='out'/><arg type='i' direction='out'/></method>"
    "</interface>"
    "<interface name='org.a11y.atspi.Action'>"
    "<method name='DoAction'><arg type='i' direction='in'/>"
    "<arg type='b' direction='out'/></method>"
    "<method name='GetActions'><arg type='a(sss)' direction='out'/></method>"
    "<method name='GetActionNames'><arg type='as' direction='out'/></method>"
    "</interface>"
    "<interface name='org.freedesktop.DBus.Introspectable'>"
    "<method name='Introspect'><arg type='s' direction='out'/></method>"
    "</interface>"
    "</node>";

static unsigned int xpa_atspiRole(XAccessibleRole role)
{
    /* AT-SPI Role 枚举：application=75、window=68、button=13、text=60。 */
    switch (role) {
    case XAccessibleRole_Application: return 75u;
    case XAccessibleRole_Window: return 68u;
    case XAccessibleRole_Button: return 13u;
    case XAccessibleRole_Text: return 60u;
    case XAccessibleRole_List: return 33u;
    case XAccessibleRole_Table: return 54u;
    default: return 0u;
    }
}

static const char* xpa_roleName(XAccessibleRole role)
{
    switch (role) {
    case XAccessibleRole_Application: return "application";
    case XAccessibleRole_Window: return "frame";
    case XAccessibleRole_Client: return "panel";
    case XAccessibleRole_Button: return "push button";
    case XAccessibleRole_Text: return "text";
    case XAccessibleRole_List: return "list";
    case XAccessibleRole_Table: return "table";
    default: return "unknown";
    }
}

/* ---------------- 控件内子对象（页签）的 AT-SPI 角色 ----------------
 * 角色**名**与 Qt 的 AT-SPI 桥逐字一致（qspiaccessiblebridge.cpp:170/182/218
 * 的 "page tab" / "push button" / "page tab list"）。
 * 角色**编号**取 AT-SPI2 `AtspiRole` 枚举序号：
 *   ATSPI_ROLE_PAGE_TAB=36、ATSPI_ROLE_PAGE_TAB_LIST=37、
 *   ATSPI_ROLE_PUSH_BUTTON=42。
 * ⚠ 本机未安装 at-spi2-core 头（无 /usr/include/at-spi-2.0），这三个数值
 *   未能用本机头文件核对；目标机型若装了 at-spi2-core，应改为
 *   `#include <atspi/atspi-constants.h>` 直接使用 ATSPI_ROLE_* 命名常量
 *   （Qt 就是这样做的）。GetRoleName 不受影响（名字已核对）。 */
#define XPA_ATSPI_ROLE_PAGE_TAB 36u
#define XPA_ATSPI_ROLE_PAGE_TAB_LIST 37u
#define XPA_ATSPI_ROLE_PUSH_BUTTON 42u

static unsigned int xpa_atspiChildRole(int role)
{
    switch ((XAccessibleChildRole)role) {
    case XAccessibleChildRole_PageTab: return XPA_ATSPI_ROLE_PAGE_TAB;
    case XAccessibleChildRole_PageTabList: return XPA_ATSPI_ROLE_PAGE_TAB_LIST;
    case XAccessibleChildRole_Button: return XPA_ATSPI_ROLE_PUSH_BUTTON;
    default: return 0u;
    }
}

static const char* xpa_childRoleName(int role)
{
    switch ((XAccessibleChildRole)role) {
    case XAccessibleChildRole_PageTab: return "page tab";
    case XAccessibleChildRole_PageTabList: return "page tab list";
    case XAccessibleChildRole_Button: return "push button";
    default: return "unknown";
    }
}

static bool xpa_pathFor(const XAccessible* accessible, char* path,
                        size_t capacity)
{
    XWindow* window;
    if (!accessible || !path || capacity == 0) return false;
#if XWIDGET_ON
    if (XAccessible_widget(accessible)) {
        snprintf(path, capacity, "%s%llu", XPA_WIDGET_PREFIX,
                 (unsigned long long)(uintptr_t)XAccessible_widget(accessible));
        return true;
    }
#endif
    window = XAccessible_window(accessible);
    if (!window) {
        snprintf(path, capacity, "%s", XPA_ROOT_PATH);
        return true;
    }
    if ((XWindow_type(window) & XWindowType_TypeMask) ==
        XWindowType_ForeignWindow) {
        snprintf(path, capacity, "%s%llu", XPA_FOREIGN_WINDOW_PREFIX,
                 (unsigned long long)(uintptr_t)window);
    } else {
        snprintf(path, capacity, "%s%llu", XPA_WINDOW_PREFIX,
                 (unsigned long long)XWindow_winId(window));
    }
    return true;
}

/** @brief 子槽位路径：控件路径 + `/tab/<n>`（childIndex < 0 回落节点路径）。 */
static bool xpa_pathForChild(const XAccessible* accessible, int childIndex,
                             char* path, size_t capacity)
{
    int written;
    if (childIndex < 0) return xpa_pathFor(accessible, path, capacity);
    if (!accessible || !path || capacity == 0) return false;
#if XWIDGET_ON
    if (XAccessible_widget(accessible)) {
        written = snprintf(path, capacity, "%s%llu%s%d", XPA_WIDGET_PREFIX,
                           (unsigned long long)(uintptr_t)
                               XAccessible_widget(accessible),
                           XPA_TAB_SUFFIX, childIndex);
        return written > 0 && (size_t)written < capacity;
    }
#endif
    return false; /* 只有控件节点才有子对象。 */
}

/** @brief 解析后的目标：控件/窗口/根节点，或它的某个子槽位。 */
typedef struct XpaTarget
{
    XAccessible* accessible; /**< 事件对象（控件/窗口/根）；借用。 */
    int childIndex;          /**< -1 = 节点自身；>=0 = 子槽位（页签）。 */
} XpaTarget;

/** @brief 取控件节点的子对象提供者（无控件/无提供者返回 NULL）。 */
static const XAccessibleChildProvider* xpa_providerFor(
    const XAccessible* accessible)
{
    XWidget* widget;
    if (!accessible) return NULL;
    widget = XAccessible_widget(accessible);
    if (!widget) return NULL;
    return XPlatformAccessibility_childProviderFor(widget);
}

/** @brief 取子槽位快照（提供者未覆盖该槽位返回 false）。 */
static bool xpa_providerInfo(const XAccessible* accessible, int childIndex,
                             XAccessibleChildInfo* info)
{
    const XAccessibleChildProvider* provider = xpa_providerFor(accessible);
    if (!provider || !info || childIndex < 0) return false;
    return provider->childInfo(XAccessible_widget(accessible), childIndex,
                               info);
}

/** @brief 释放子槽位快照里由提供者新建的三个文本。 */
static void xpa_childInfoFree(XAccessibleChildInfo* info)
{
    if (!info) return;
    if (info->name) { XClassDelete((XClass*)info->name); info->name = NULL; }
    if (info->description) {
        XClassDelete((XClass*)info->description);
        info->description = NULL;
    }
    if (info->help) { XClassDelete((XClass*)info->help); info->help = NULL; }
}

/** @brief 节点子对象数：有提供者时按提供者（页签条 = 页签 + 2 滚动按钮），
 *         否则回落 XAccessible 的应用根→窗口子节点口径。 */
static int xpa_childCountFor(const XAccessible* accessible)
{
    const XAccessibleChildProvider* provider = xpa_providerFor(accessible);
    if (provider)
        return provider->childCount(XAccessible_widget(accessible));
    return (int)XAccessible_childCount(accessible);
}

/** @brief 控件声明的容器角色（0 = 未声明，按 XAccessibleRole 报）。
 * @details 页签条声明 PageTabList（对标 QAccessibleTabBar 的角色），
 *          子槽位则是 PageTab —— 与 Qt 的「列表含页签」层级一致。 */
static int xpa_containerRoleFor(const XAccessible* accessible)
{
    const XAccessibleChildProvider* provider = xpa_providerFor(accessible);
    if (provider && provider->containerRole)
        return provider->containerRole(XAccessible_widget(accessible));
    return 0;
}

/* xpa_registerChildPaths 定义在 g_xpaVTable 之后（需要该 vtable 才能登记
 * 子槽位对象路径）。 */
static void xpa_registerChildPaths(XPlatformAccessibilityPosix* state,
                                   const XAccessible* accessible);

#if XWIDGET_ON && XAPPLICATION_ON && XGUIAPPLICATION_ON
static XAccessible* xpa_findWidget(XWidget* widget, uintptr_t target)
{
    const XVector* children;
    size_t i;
    if (!widget) return NULL;
    if ((uintptr_t)widget == target) return widget->m_accessible;
    children = XObject_children((const XObject*)widget);
    if (!children) return NULL;
    for (i = 0; i < XVector_size_base((const XContainer*)children); ++i) {
        XObject* child = XVector_At_Base(children, (int64_t)i, XObject*);
        XAccessible* result;
        if (!child || !XObject_isWidgetType(child)) continue;
        result = xpa_findWidget((XWidget*)child, target);
        if (result) return result;
    }
    return NULL;
}
#endif

static XAccessible* xpa_accessibleForPath(XPlatformAccessibilityPosix* state,
                                          const char* path)
{
    XAccessible* root;
    XVector* windows;
    unsigned long long id;
    char* end;
    size_t i;
    if (!state || !path || !(root = XPlatformAccessibility_root(state->bridge)))
        return NULL;
    if (strcmp(path, XPA_ROOT_PATH) == 0) return root;
#if XWIDGET_ON && XAPPLICATION_ON && XGUIAPPLICATION_ON
    if (strncmp(path, XPA_WIDGET_PREFIX, strlen(XPA_WIDGET_PREFIX)) == 0) {
        XVector* widgets = XApplication_topLevelWidgets();
        uintptr_t target = (uintptr_t)strtoull(
            path + strlen(XPA_WIDGET_PREFIX), &end, 10);
        XAccessible* result = NULL;
        if (!end || *end != '\0' || !widgets) {
            if (widgets) XClassDelete((XClass*)widgets);
            return NULL;
        }
        for (i = 0; i < XVector_size_base((const XContainer*)widgets) && !result; ++i) {
            XWidget* widget = XVector_At_Base(widgets, (int64_t)i, XWidget*);
            result = xpa_findWidget(widget, target);
        }
        XClassDelete((XClass*)widgets);
        return result;
    }
#endif
    if (strncmp(path, XPA_FOREIGN_WINDOW_PREFIX,
                strlen(XPA_FOREIGN_WINDOW_PREFIX)) == 0) {
        uintptr_t target = (uintptr_t)strtoull(
            path + strlen(XPA_FOREIGN_WINDOW_PREFIX), &end, 10);
        if (!end || *end != '\0') return NULL;
        windows = XGuiApplication_allWindows();
        if (!windows) return NULL;
        for (i = 0; i < XVector_size_base((const XContainer*)windows); ++i) {
            XWindow* window = XVector_At_Base(windows, (int64_t)i, XWindow*);
            if (window && (uintptr_t)window == target) {
                XAccessible* result = (XAccessible*)XWindow_accessibleRoot(window);
                XClassDelete((XClass*)windows);
                return result;
            }
        }
        XClassDelete((XClass*)windows);
        return NULL;
    }
    if (strncmp(path, XPA_WINDOW_PREFIX, strlen(XPA_WINDOW_PREFIX)) != 0)
        return NULL;
    id = strtoull(path + strlen(XPA_WINDOW_PREFIX), &end, 10);
    if (!end || *end != '\0') return NULL;
    windows = XGuiApplication_allWindows();
    if (!windows) return NULL;
    for (i = 0; i < XVector_size_base((const XContainer*)windows); ++i) {
        XWindow* window = XVector_At_Base(windows, (int64_t)i, XWindow*);
        if (window && (unsigned long long)XWindow_winId(window) == id) {
            XAccessible* result = (XAccessible*)XWindow_accessibleRoot(window);
            XClassDelete((XClass*)windows);
            return result;
        }
    }
    XClassDelete((XClass*)windows);
    return NULL;
}

static DBusMessage* xpa_error(DBusMessage* call, const char* name)
{
    return dbus_message_new_error(call, DBUS_ERROR_UNKNOWN_METHOD, name);
}

static bool xpa_appendReference(DBusMessage* reply, DBusConnection* connection,
                                const XAccessible* accessible)
{
    DBusMessageIter outer, tuple;
    char path[128];
    const char* busName;
    const char* pathArg;
    if (!reply || !connection) return false;
    if (accessible && !xpa_pathFor(accessible, path, sizeof(path))) return false;
    if (!accessible) snprintf(path, sizeof(path), "%s", XPA_NULL_PATH);
    busName = dbus_bus_get_unique_name(connection);
    pathArg = path;
    dbus_message_iter_init_append(reply, &outer);
    if (!dbus_message_iter_open_container(&outer, DBUS_TYPE_STRUCT, NULL, &tuple))
        return false;
    dbus_message_iter_append_basic(&tuple, DBUS_TYPE_STRING, &busName);
    dbus_message_iter_append_basic(&tuple, DBUS_TYPE_OBJECT_PATH, &pathArg);
    return dbus_message_iter_close_container(&outer, &tuple);
}

static XAccessible* xpa_parentFor(XPlatformAccessibilityPosix* state,
                                  XAccessible* accessible)
{
    XAccessible* parent;
    if (!state || !accessible || accessible->m_applicationRoot) return NULL;
    parent = XAccessible_parent(accessible);
    return parent ? parent : XPlatformAccessibility_root(state->bridge);
}

static int xpa_indexInParentFor(XPlatformAccessibilityPosix* state,
                                XAccessible* accessible)
{
    XAccessible* parent = xpa_parentFor(state, accessible);
    size_t i;
    if (!parent || !accessible) return -1;
    for (i = 0; i < XAccessible_childCount(parent); ++i)
        if (XAccessible_childAtIndex(parent, i) == accessible) return (int)i;
    return -1;
}

/** @brief 解析路径（节点路径或 `.../tab/<n>` 子槽位路径）。
 * @details 子槽位路径 = 控件路径 + XPA_TAB_SUFFIX + 下标；父路径反解与
 *          Qt 的 AT-SPI 桥一致（一个可访问接口一个 object path，
 *          atspiadaptor.cpp:1749-1757）。
 * @return true = 解析成功（out->accessible 非空）。 */
static bool xpa_targetForPath(XPlatformAccessibilityPosix* state,
                              const char* path, XpaTarget* out)
{
    const char* suffix;
    char head[128];
    size_t headLen;
    char* end = NULL;
    long index;
    if (!out) return false;
    out->accessible = NULL;
    out->childIndex = -1;
    if (!state || !path) return false;
    suffix = strstr(path, XPA_TAB_SUFFIX);
    if (suffix) {
        index = strtol(suffix + strlen(XPA_TAB_SUFFIX), &end, 10);
        if (!end || *end != '\0' || index < 0 || index > 1000000) return false;
        headLen = (size_t)(suffix - path);
        if (headLen == 0 || headLen >= sizeof(head)) return false;
        XMemcpy(head, path, headLen);
        head[headLen] = '\0';
        out->accessible = xpa_accessibleForPath(state, head);
        if (!out->accessible) return false;
        out->childIndex = (int)index;
        return true;
    }
    out->accessible = xpa_accessibleForPath(state, path);
    return out->accessible != NULL;
}

/** @brief 子槽位的动作面（`org.a11y.atspi.Action`）。
 * @details 对标 QAccessibleActionInterface：页签 press ⇒ setCurrentIndex
 *          （complexwidgets.cpp:152-157），滚动按钮 press ⇒ 步进。动作名
 *          "press" 与 Qt 的 pressAction() 同名。
 * @return 应答消息（调用方 send/unref）；NULL = 该成员不支持（主分发按
 *         「不支持的方法」报错）。 */
static DBusMessage* xpa_childActionCall(DBusMessage* call, const char* member,
                                        const XpaTarget* target)
{
    const XAccessibleChildProvider* provider =
        target ? xpa_providerFor(target->accessible) : NULL;
    DBusMessage* reply;
    dbus_int32_t actionIndex = 0;
    const char* actionName = "press";
    const char* actionDescription = "";
    const char* actionKey = "";
    if (!provider || !target) return NULL;
    reply = dbus_message_new_method_return(call);
    if (!reply) return NULL;
    if (strcmp(member, "DoAction") == 0) {
        dbus_bool_t done;
        if (!dbus_message_get_args(call, NULL, DBUS_TYPE_INT32, &actionIndex,
                                   DBUS_TYPE_INVALID) || actionIndex != 0) {
            dbus_message_unref(reply);
            return xpa_error(call, "Unsupported action");
        }
        done = provider->pressChild
                   ? provider->pressChild(
                         XAccessible_widget(target->accessible),
                         target->childIndex)
                   : FALSE;
        dbus_message_append_args(reply, DBUS_TYPE_BOOLEAN, &done,
                                 DBUS_TYPE_INVALID);
        return reply;
    }
    if (strcmp(member, "GetActionNames") == 0) {
        DBusMessageIter outer;
        DBusMessageIter names;
        dbus_message_iter_init_append(reply, &outer);
        dbus_message_iter_open_container(&outer, DBUS_TYPE_ARRAY, "s", &names);
        dbus_message_iter_append_basic(&names, DBUS_TYPE_STRING, &actionName);
        dbus_message_iter_close_container(&outer, &names);
        return reply;
    }
    if (strcmp(member, "GetActions") == 0) {
        DBusMessageIter outer;
        DBusMessageIter actions;
        DBusMessageIter tuple;
        dbus_message_iter_init_append(reply, &outer);
        dbus_message_iter_open_container(&outer, DBUS_TYPE_ARRAY, "(sss)",
                                         &actions);
        dbus_message_iter_open_container(&actions, DBUS_TYPE_STRUCT, NULL,
                                         &tuple);
        dbus_message_iter_append_basic(&tuple, DBUS_TYPE_STRING, &actionName);
        dbus_message_iter_append_basic(&tuple, DBUS_TYPE_STRING,
                                       &actionDescription);
        dbus_message_iter_append_basic(&tuple, DBUS_TYPE_STRING, &actionKey);
        dbus_message_iter_close_container(&actions, &tuple);
        dbus_message_iter_close_container(&outer, &actions);
        return reply;
    }
    if (strcmp(member, "GetName") == 0) {
        dbus_message_append_args(reply, DBUS_TYPE_STRING, &actionName,
                                 DBUS_TYPE_INVALID);
        return reply;
    }
    if (strcmp(member, "GetDescription") == 0 ||
        strcmp(member, "GetKeyBinding") == 0) {
        const char* text = "";
        dbus_message_append_args(reply, DBUS_TYPE_STRING, &text,
                                 DBUS_TYPE_INVALID);
        return reply;
    }
    dbus_message_unref(reply);
    return NULL;
}


/** @brief 追加 AT-SPI `GetState` 的 `au` 位掩码（按 32 位分段）。
 * @details 位序对齐 GNOME at-spi2-core 的 AtspiStateType（ACTIVE=1<<0 …），
 *          与 XAccessibleState 的位定义同源，故逐段直译即可。 */
static void xpa_appendState(DBusMessage* reply, XAccessibleState st)
{
    DBusMessageIter outer;
    DBusMessageIter states;
    dbus_uint32_t chunk[2];
    int chunkCount = 1;
    chunk[0] = (dbus_uint32_t)(st & 0xffffffffULL);
    if (st >> 32) {
        chunk[1] = (dbus_uint32_t)((st >> 32) & 0xffffffffULL);
        chunkCount = 2;
    }
    dbus_message_iter_init_append(reply, &outer);
    dbus_message_iter_open_container(&outer, DBUS_TYPE_ARRAY, "u", &states);
    {
        int i;
        for (i = 0; i < chunkCount; ++i)
            dbus_message_iter_append_basic(&states, DBUS_TYPE_UINT32,
                                           &chunk[i]);
    }
    dbus_message_iter_close_container(&outer, &states);
}

/** @brief 子槽位（页签 / 滚动按钮）的方法分发。
 * @details 子槽位是**独立可访问对象**：名字/角色/描述/几何/状态/父与索引/
 *          press 动作各自可查，与 Qt 的 QAccessibleTabButton（独立
 *          QAccessibleInterface，complexwidgets.cpp:57-160）同面。
 * @return 应答消息；NULL = 该接口成员不支持（调用方按不支持报错）。 */
static DBusMessage* xpa_childCall(XPlatformAccessibilityPosix* state,
                                  DBusConnection* connection,
                                  DBusMessage* call, const char* interface,
                                  const char* member, const XpaTarget* target)
{
    XAccessibleChildInfo info;
    DBusMessage* reply = NULL;
    if (!state || !connection || !call || !interface || !member || !target)
        return NULL;
    if (!xpa_providerInfo(target->accessible, target->childIndex, &info))
        return NULL; /* 槽位不存在（提供者不覆盖）。 */
    if (strcmp(interface, "org.a11y.atspi.Action") == 0) {
        reply = xpa_childActionCall(call, member, target);
        xpa_childInfoFree(&info);
        return reply;
    }
    if (strcmp(interface, "org.a11y.atspi.Component") == 0 &&
        strcmp(member, "GetExtents") == 0) {
        dbus_int32_t x = info.x;
        dbus_int32_t y = info.y;
        dbus_int32_t width = info.width;
        dbus_int32_t height = info.height;
        reply = dbus_message_new_method_return(call);
        if (reply)
            dbus_message_append_args(reply, DBUS_TYPE_INT32, &x,
                                     DBUS_TYPE_INT32, &y, DBUS_TYPE_INT32,
                                     &width, DBUS_TYPE_INT32, &height,
                                     DBUS_TYPE_INVALID);
        xpa_childInfoFree(&info);
        return reply;
    }
    if (strcmp(interface, "org.a11y.atspi.Accessible") != 0) {
        xpa_childInfoFree(&info);
        return NULL;
    }
    if (strcmp(member, "GetName") == 0) {
        const char* text = info.name ? XString_toUtf8(info.name) : "";
        reply = dbus_message_new_method_return(call);
        if (reply)
            dbus_message_append_args(reply, DBUS_TYPE_STRING, &text,
                                     DBUS_TYPE_INVALID);
    } else if (strcmp(member, "GetDescription") == 0) {
        const char* text = info.description ? XString_toUtf8(info.description)
                                            : "";
        reply = dbus_message_new_method_return(call);
        if (reply)
            dbus_message_append_args(reply, DBUS_TYPE_STRING, &text,
                                     DBUS_TYPE_INVALID);
    } else if (strcmp(member, "GetRole") == 0) {
        dbus_uint32_t role = (dbus_uint32_t)xpa_atspiChildRole(info.role);
        reply = dbus_message_new_method_return(call);
        if (reply)
            dbus_message_append_args(reply, DBUS_TYPE_UINT32, &role,
                                     DBUS_TYPE_INVALID);
    } else if (strcmp(member, "GetRoleName") == 0) {
        const char* roleName = xpa_childRoleName(info.role);
        reply = dbus_message_new_method_return(call);
        if (reply)
            dbus_message_append_args(reply, DBUS_TYPE_STRING, &roleName,
                                     DBUS_TYPE_INVALID);
    } else if (strcmp(member, "GetChildCount") == 0) {
        dbus_int32_t count = 0; /* 页签/滚动按钮是叶子（Qt 同：childCount=0）。 */
        reply = dbus_message_new_method_return(call);
        if (reply)
            dbus_message_append_args(reply, DBUS_TYPE_INT32, &count,
                                     DBUS_TYPE_INVALID);
    } else if (strcmp(member, "GetChildren") == 0) {
        DBusMessageIter array;
        DBusMessageIter children;
        reply = dbus_message_new_method_return(call);
        if (reply) {
            dbus_message_iter_init_append(reply, &array);
            dbus_message_iter_open_container(&array, DBUS_TYPE_ARRAY, "(so)",
                                             &children);
            dbus_message_iter_close_container(&array, &children);
        }
    } else if (strcmp(member, "GetChildAtIndex") == 0) {
        reply = dbus_message_new_error(call, DBUS_ERROR_INVALID_ARGS,
                                       "Child has no children");
    } else if (strcmp(member, "GetParent") == 0) {
        reply = dbus_message_new_method_return(call);
        if (reply)
            (void)xpa_appendReference(reply, connection, target->accessible);
    } else if (strcmp(member, "GetIndexInParent") == 0) {
        dbus_int32_t index = (dbus_int32_t)target->childIndex;
        reply = dbus_message_new_method_return(call);
        if (reply)
            dbus_message_append_args(reply, DBUS_TYPE_INT32, &index,
                                     DBUS_TYPE_INVALID);
    } else if (strcmp(member, "GetState") == 0) {
        reply = dbus_message_new_method_return(call);
        if (reply) xpa_appendState(reply, (XAccessibleState)info.state);
    }
    xpa_childInfoFree(&info);
    return reply;
}

static DBusHandlerResult xpa_handleMessage(DBusConnection* connection,
                                           DBusMessage* call, void* userData)
{
    XPlatformAccessibilityPosix* state = (XPlatformAccessibilityPosix*)userData;
    XAccessible* accessible;
    DBusMessage* reply;
    const char* path;
    const char* interface;
    const char* member;
    if (!state || !call || dbus_message_get_type(call) != DBUS_MESSAGE_TYPE_METHOD_CALL)
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    path = dbus_message_get_path(call);
    interface = dbus_message_get_interface(call);
    member = dbus_message_get_member(call);
    if (!path || !interface || !member) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    if (strcmp(interface, "org.freedesktop.DBus.Introspectable") == 0 &&
        strcmp(member, "Introspect") == 0) {
        reply = dbus_message_new_method_return(call);
        if (reply) {
            const char* xml = g_xpaIntrospection;
            dbus_message_append_args(reply, DBUS_TYPE_STRING, &xml,
                                     DBUS_TYPE_INVALID);
            dbus_connection_send(connection, reply, NULL);
            dbus_message_unref(reply);
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    {
        XpaTarget target;
        if (!xpa_targetForPath(state, path, &target)) {
            reply = dbus_message_new_error(call, DBUS_ERROR_UNKNOWN_OBJECT,
                                           "Unknown accessible object");
            if (reply) {
                dbus_connection_send(connection, reply, NULL);
                dbus_message_unref(reply);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (target.childIndex >= 0) {
            /* 子槽位（页签 / 滚动按钮）：独立可访问对象面。 */
            reply = xpa_childCall(state, connection, call, interface, member,
                                  &target);
            if (!reply) reply = xpa_error(call, "Unsupported accessible method");
            if (reply) {
                dbus_connection_send(connection, reply, NULL);
                dbus_message_unref(reply);
            }
            dbus_connection_flush(connection);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        accessible = target.accessible;
    }
    reply = dbus_message_new_method_return(call);
    if (!reply) return DBUS_HANDLER_RESULT_NEED_MEMORY;
    /* 有子对象提供者的控件（页签条）第一次被查询时补登记子槽位路径。 */
    if (strcmp(interface, "org.a11y.atspi.Accessible") == 0 &&
        (strcmp(member, "GetChildCount") == 0 ||
         strcmp(member, "GetChildAtIndex") == 0 ||
         strcmp(member, "GetChildren") == 0))
        xpa_registerChildPaths(state, accessible);
    if (strcmp(interface, "org.a11y.atspi.Accessible") == 0 &&
        strcmp(member, "GetName") == 0) {
        XString* value = XAccessible_name(accessible);
        const char* text = value ? XString_toUtf8(value) : "";
        dbus_message_append_args(reply, DBUS_TYPE_STRING, &text, DBUS_TYPE_INVALID);
        if (value) XClassDelete((XClass*)value);
    } else if (strcmp(interface, "org.a11y.atspi.Accessible") == 0 &&
               strcmp(member, "GetDescription") == 0) {
        XString* value = XAccessible_description(accessible);
        const char* text = value ? XString_toUtf8(value) : "";
        dbus_message_append_args(reply, DBUS_TYPE_STRING, &text, DBUS_TYPE_INVALID);
        if (value) XClassDelete((XClass*)value);
    } else if (strcmp(interface, "org.a11y.atspi.Accessible") == 0 &&
               strcmp(member, "GetRole") == 0) {
        int containerRole = xpa_containerRoleFor(accessible);
        dbus_uint32_t role = (dbus_uint32_t)(
            containerRole != 0
                ? xpa_atspiChildRole(containerRole)
                : xpa_atspiRole(XAccessible_role(accessible)));
        dbus_message_append_args(reply, DBUS_TYPE_UINT32, &role, DBUS_TYPE_INVALID);
    } else if (strcmp(interface, "org.a11y.atspi.Accessible") == 0 &&
               strcmp(member, "GetChildCount") == 0) {
        /* 有子对象提供者的控件按提供者（页签条 = 页签 + 2 滚动按钮，
         * 对标 QAccessibleTabBar::childCount，complexwidgets.cpp:250-254）。 */
        dbus_int32_t count = (dbus_int32_t)xpa_childCountFor(accessible);
        dbus_message_append_args(reply, DBUS_TYPE_INT32, &count, DBUS_TYPE_INVALID);
    } else if (strcmp(interface, "org.a11y.atspi.Accessible") == 0 &&
               strcmp(member, "GetChildAtIndex") == 0) {
        dbus_int32_t index = -1;
        XAccessible* child = NULL;
        const XAccessibleChildProvider* provider = NULL;
        char childPath[128];
        const char* busName;
            DBusMessageIter outer;
            DBusMessageIter tuple;
            const char* childPathArg;
        if (!dbus_message_get_args(call, NULL, DBUS_TYPE_INT32, &index,
                                   DBUS_TYPE_INVALID) || index < 0) {
            dbus_message_unref(reply);
            reply = dbus_message_new_error(call, DBUS_ERROR_INVALID_ARGS,
                                           "Invalid child index");
        } else if ((provider = xpa_providerFor(accessible)) != NULL) {
            /* 控件内子槽位：先按提供者的 childCount 判存在（越界等价 Qt 的
             * child() 返回 nullptr），再给子槽位路径（`.../tab/<n>`）。 */
            if (index >= provider->childCount(XAccessible_widget(accessible)) ||
                !xpa_pathForChild(accessible, (int)index, childPath,
                                  sizeof(childPath))) {
                dbus_message_unref(reply);
                reply = dbus_message_new_error(call, DBUS_ERROR_INVALID_ARGS,
                                               "Invalid child index");
            } else {
                busName = dbus_bus_get_unique_name(connection);
                childPathArg = childPath;
                dbus_message_iter_init_append(reply, &outer);
                dbus_message_iter_open_container(&outer, DBUS_TYPE_STRUCT,
                                                 NULL, &tuple);
                dbus_message_iter_append_basic(&tuple, DBUS_TYPE_STRING,
                                               &busName);
                dbus_message_iter_append_basic(&tuple, DBUS_TYPE_OBJECT_PATH,
                                               &childPathArg);
                dbus_message_iter_close_container(&outer, &tuple);
            }
        } else if (!(child = XAccessible_childAtIndex(accessible,
                                                     (size_t)index)) ||
                   !xpa_pathFor(child, childPath, sizeof(childPath))) {
            dbus_message_unref(reply);
            reply = dbus_message_new_error(call, DBUS_ERROR_INVALID_ARGS,
                                           "Invalid child index");
        } else {
            busName = dbus_bus_get_unique_name(connection);
            childPathArg = childPath;
            dbus_message_iter_init_append(reply, &outer);
            dbus_message_iter_open_container(&outer, DBUS_TYPE_STRUCT, NULL, &tuple);
            dbus_message_iter_append_basic(&tuple, DBUS_TYPE_STRING, &busName);
            dbus_message_iter_append_basic(&tuple, DBUS_TYPE_OBJECT_PATH,
                                           &childPathArg);
            dbus_message_iter_close_container(&outer, &tuple);
        }
    } else if (strcmp(interface, "org.a11y.atspi.Accessible") == 0 &&
               strcmp(member, "GetChildren") == 0) {
        DBusMessageIter array, tuple;
        const XAccessibleChildProvider* provider = xpa_providerFor(accessible);
        size_t i;
        dbus_message_iter_init_append(reply, &array);
        dbus_message_iter_open_container(&array, DBUS_TYPE_ARRAY, "(so)", &tuple);
        if (provider) {
            /* 控件内子槽位（页签 + 滚动按钮）：逐个给子槽位路径。 */
            int count = provider->childCount(XAccessible_widget(accessible));
            int childIndex;
            for (childIndex = 0; childIndex < count; ++childIndex) {
                char childPath[128];
                const char* childPathArg;
                const char* busName;
                DBusMessageIter item;
                if (!xpa_pathForChild(accessible, childIndex, childPath,
                                      sizeof(childPath))) continue;
                childPathArg = childPath;
                busName = dbus_bus_get_unique_name(connection);
                dbus_message_iter_open_container(&tuple, DBUS_TYPE_STRUCT,
                                                 NULL, &item);
                dbus_message_iter_append_basic(&item, DBUS_TYPE_STRING,
                                               &busName);
                dbus_message_iter_append_basic(&item, DBUS_TYPE_OBJECT_PATH,
                                               &childPathArg);
                dbus_message_iter_close_container(&tuple, &item);
            }
        }
        for (i = 0; !provider && i < XAccessible_childCount(accessible); ++i) {
            XAccessible* child = XAccessible_childAtIndex(accessible, i);
            char childPath[128];
            const char* childPathArg;
            const char* busName;
            DBusMessageIter item;
            if (!child || !xpa_pathFor(child, childPath, sizeof(childPath))) continue;
            childPathArg = childPath;
            busName = dbus_bus_get_unique_name(connection);
            dbus_message_iter_open_container(&tuple, DBUS_TYPE_STRUCT, NULL, &item);
            dbus_message_iter_append_basic(&item, DBUS_TYPE_STRING, &busName);
            dbus_message_iter_append_basic(&item, DBUS_TYPE_OBJECT_PATH, &childPathArg);
            dbus_message_iter_close_container(&tuple, &item);
        }
        dbus_message_iter_close_container(&array, &tuple);
    } else if (strcmp(interface, "org.a11y.atspi.Accessible") == 0 &&
               strcmp(member, "GetParent") == 0) {
        (void)xpa_appendReference(reply, connection, xpa_parentFor(state, accessible));
    } else if (strcmp(interface, "org.a11y.atspi.Accessible") == 0 &&
               strcmp(member, "GetIndexInParent") == 0) {
        dbus_int32_t index = (dbus_int32_t)xpa_indexInParentFor(state, accessible);
        dbus_message_append_args(reply, DBUS_TYPE_INT32, &index, DBUS_TYPE_INVALID);
    } else if (strcmp(interface, "org.a11y.atspi.Accessible") == 0 &&
               strcmp(member, "GetRoleName") == 0) {
        int containerRole = xpa_containerRoleFor(accessible);
        const char* roleName = containerRole != 0
                                   ? xpa_childRoleName(containerRole)
                                   : xpa_roleName(XAccessible_role(accessible));
        dbus_message_append_args(reply, DBUS_TYPE_STRING, &roleName, DBUS_TYPE_INVALID);
    } else if (strcmp(interface, "org.a11y.atspi.Accessible") == 0 &&
               strcmp(member, "GetState") == 0) {
        /* AT-SPI2 GetState 返回 uint32 状态位掩码数组（签名 "au"）：每段 32
         * 位，位序对齐 GNOME at-spi2-core 的 AtspiStateType（ACTIVE=1<<0 …），
         * 与 XAccessible_state() 的位集合同源（共用 xpa_appendState）。 */
        xpa_appendState(reply, XAccessible_state(accessible));
    } else if (strcmp(interface, "org.a11y.atspi.Application") == 0 &&
               strcmp(member, "GetToolkitName") == 0) {
        const char* value = "XinYueC";
        dbus_message_append_args(reply, DBUS_TYPE_STRING, &value, DBUS_TYPE_INVALID);
    } else if (strcmp(interface, "org.a11y.atspi.Application") == 0 &&
               strcmp(member, "GetVersion") == 0) {
        const char* value = "1";
        dbus_message_append_args(reply, DBUS_TYPE_STRING, &value, DBUS_TYPE_INVALID);
    } else if (strcmp(interface, "org.a11y.atspi.Component") == 0 &&
               strcmp(member, "GetExtents") == 0) {
        XRect rect = XAccessible_rect(accessible);
        dbus_int32_t x = rect.x, y = rect.y, width = rect.width, height = rect.height;
        dbus_message_append_args(reply, DBUS_TYPE_INT32, &x, DBUS_TYPE_INT32, &y,
                                 DBUS_TYPE_INT32, &width, DBUS_TYPE_INT32, &height,
                                 DBUS_TYPE_INVALID);
    } else {
        dbus_message_unref(reply);
        reply = xpa_error(call, "Unsupported accessible method");
    }
    if (reply) { dbus_connection_send(connection, reply, NULL); dbus_message_unref(reply); }
    dbus_connection_flush(connection);
    return DBUS_HANDLER_RESULT_HANDLED;
}

static const DBusObjectPathVTable g_xpaVTable = {
    .unregister_function = NULL,
    .message_function = xpa_handleMessage,
    .dbus_internal_pad1 = NULL,
    .dbus_internal_pad2 = NULL,
    .dbus_internal_pad3 = NULL,
    .dbus_internal_pad4 = NULL
};

/** @brief 给控件的全部子槽位登记对象路径（页签条只有个位数个子对象，
 *         查询/事件前补登记即可，不做逐事件维护）。 */
static void xpa_registerChildPaths(XPlatformAccessibilityPosix* state,
                                   const XAccessible* accessible)
{
    const XAccessibleChildProvider* provider;
    char path[128];
    int count;
    int i;
    if (!state || !state->connection || !accessible) return;
    provider = xpa_providerFor(accessible);
    if (!provider) return;
    count = provider->childCount(XAccessible_widget(accessible));
    for (i = 0; i < count; ++i) {
        if (!xpa_pathForChild(accessible, i, path, sizeof(path))) continue;
        (void)dbus_connection_try_register_object_path(
            state->connection, path, &g_xpaVTable, state, NULL);
    }
}

#if XWIDGET_ON && XAPPLICATION_ON && XGUIAPPLICATION_ON
static void xpa_registerWidgetTree(XPlatformAccessibilityPosix* state,
                                   XWidget* widget)
{
    const XVector* children;
    size_t i;
    if (!state || !widget || !widget->m_accessible) return;
    {
        char path[128];
        if (xpa_pathFor(widget->m_accessible, path, sizeof(path)))
            dbus_connection_try_register_object_path(state->connection, path,
                                                     &g_xpaVTable, state, NULL);
    }
    children = XObject_children((const XObject*)widget);
    if (!children) return;
    for (i = 0; i < XVector_size_base((const XContainer*)children); ++i) {
        XObject* child = XVector_At_Base(children, (int64_t)i, XObject*);
        if (child && XObject_isWidgetType(child))
            xpa_registerWidgetTree(state, (XWidget*)child);
    }
}
static void xpa_registerAllWidgets(XPlatformAccessibilityPosix* state)
{
    XVector* widgets;
    size_t i;
    if (!state) return;
    widgets = XApplication_topLevelWidgets();
    if (!widgets) return;
    for (i = 0; i < XVector_size_base((const XContainer*)widgets); ++i) {
        XWidget* widget = XVector_At_Base(widgets, (int64_t)i, XWidget*);
        if (widget) xpa_registerWidgetTree(state, widget);
    }
    XClassDelete((XClass*)widgets);
}
#endif

static void xpa_embedInAtspiRegistry(DBusConnection* connection)
{
    DBusMessage* call;
    DBusMessage* reply;
    DBusMessageIter outer;
    DBusMessageIter reference;
    DBusError error;
    const char* busName;
    const char* rootPath = XPA_ROOT_PATH;
    if (!connection) return;
    call = dbus_message_new_method_call("org.a11y.atspi.Registry",
        "/org/a11y/atspi/registry", "org.a11y.atspi.Socket", "Embed");
    if (!call) return;
    busName = dbus_bus_get_unique_name(connection);
    dbus_message_iter_init_append(call, &outer);
    dbus_message_iter_open_container(&outer, DBUS_TYPE_STRUCT, NULL,
                                     &reference);
    dbus_message_iter_append_basic(&reference, DBUS_TYPE_STRING, &busName);
    dbus_message_iter_append_basic(&reference, DBUS_TYPE_OBJECT_PATH,
                                   &rootPath);
    dbus_message_iter_close_container(&outer, &reference);
    dbus_error_init(&error);
    reply = dbus_connection_send_with_reply_and_block(connection, call, 1000,
                                                      &error);
    if (reply) dbus_message_unref(reply);
    if (dbus_error_is_set(&error)) dbus_error_free(&error);
    dbus_message_unref(call);
}

bool XPlatformAccessibilityDriver_start(XPlatformAccessibility* bridge,
                                        void** nativeState)
{
    DBusError error;
    DBusConnection* connection;
    XPlatformAccessibilityPosix* state;
    int requestResult;
    if (nativeState) *nativeState = NULL;
    if (!bridge || !nativeState) return false;
    dbus_error_init(&error);
    connection = dbus_bus_get(DBUS_BUS_SESSION, &error);
    if (dbus_error_is_set(&error) || !connection) {
        dbus_error_free(&error);
        return false;
    }
    dbus_connection_set_exit_on_disconnect(connection, FALSE);
    requestResult = dbus_bus_request_name(connection, XPA_BUS_NAME,
                                           DBUS_NAME_FLAG_DO_NOT_QUEUE, &error);
    if (dbus_error_is_set(&error) ||
        (requestResult != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER &&
         requestResult != DBUS_REQUEST_NAME_REPLY_ALREADY_OWNER &&
         requestResult != DBUS_REQUEST_NAME_REPLY_EXISTS)) {
        dbus_error_free(&error);
        return false;
    }
    state = (XPlatformAccessibilityPosix*)XMalloc_System(sizeof(*state));
    if (!state) return false;
    XMemset(state, 0, sizeof(*state));
    state->connection = connection;
    state->bridge = bridge;
    if (!dbus_connection_register_object_path(connection, XPA_ROOT_PATH,
                                              &g_xpaVTable, state)) {
        XFree_System(state);
        return false;
    }
    state->active = true;
    *nativeState = state;
#if XWIDGET_ON && XAPPLICATION_ON && XGUIAPPLICATION_ON
    xpa_registerAllWidgets(state);
#endif
    /* 标准 AT-SPI Registry 存在时完成 Embed 注册；没有 registry 的会话仍
       保留同一标准对象路径和接口，便于诊断客户端直接访问。 */
    xpa_embedInAtspiRegistry(connection);
    return true;
}

void XPlatformAccessibilityDriver_stop(void* nativeState)
{
    XPlatformAccessibilityPosix* state = (XPlatformAccessibilityPosix*)nativeState;
    if (!state) return;
    if (state->connection) {
        dbus_connection_unregister_object_path(state->connection, XPA_ROOT_PATH);
        dbus_bus_release_name(state->connection, XPA_BUS_NAME, NULL);
        dbus_connection_flush(state->connection);
        dbus_connection_unref(state->connection);
    }
    XFree_System(state);
}

bool XPlatformAccessibilityDriver_isActive(void* nativeState)
{
    XPlatformAccessibilityPosix* state = (XPlatformAccessibilityPosix*)nativeState;
    return state && state->active && state->connection &&
           dbus_connection_get_is_connected(state->connection);
}

/* ---------------- 标准 AT-SPI 事件信号（Event.Object） ----------------
 * 签名固定为 `(s detail, i d1, i d2, v data, a{sv} props)`。Qt 的 AT-SPI 桥
 * 就是这么发的（packDBusSignalArguments(type, data1, data2, variant) +
 * 空属性字典，atspiadaptor.cpp:893-898）：
 *   · NameChanged  ⇒ Object.PropertyChange，detail = "accessible-name"，
 *                    variant = 新名字（atspiadaptor.cpp:995-1011）；
 *   · StateChanged ⇒ Object.StateChanged，detail = 状态名（"selected" …），
 *                    variant = 该对象的引用（:935-940）；
 *   · Focus        ⇒ Event.Focus.FocusChanged（:1032+）。
 * 本后端此前只有自定义的 `org.xinyue.XGui.Accessibility.ObjectChanged`
 * （单个字符串参数），标准读屏器不认；per-tab 事件必须走标准信号，否则
 * 「事件带了子槽位」也到不了 AT 客户端。 */
#define XPA_EVENT_OBJECT_INTERFACE "org.a11y.atspi.Event.Object"
#define XPA_EVENT_FOCUS_INTERFACE "org.a11y.atspi.Event.Focus"

/** @brief 发 Event.Object 的「字符串变体」信号（PropertyChange/Focus）。 */
static bool xpa_sendObjectEventString(XPlatformAccessibilityPosix* state,
                                      const char* path, const char* signalName,
                                      const char* detail, int data1,
                                      const char* value)
{
    DBusMessage* signal;
    DBusMessageIter outer;
    DBusMessageIter variant;
    DBusMessageIter props;
    const char* detailArg = detail ? detail : "";
    const char* text = value ? value : "";
    dbus_int32_t d1 = (dbus_int32_t)data1;
    dbus_int32_t d2 = 0;
    if (!state || !state->connection || !path || !signalName) return false;
    signal = dbus_message_new_signal(path, XPA_EVENT_OBJECT_INTERFACE,
                                     signalName);
    if (!signal) return false;
    dbus_message_iter_init_append(signal, &outer);
    dbus_message_iter_append_basic(&outer, DBUS_TYPE_STRING, &detailArg);
    dbus_message_iter_append_basic(&outer, DBUS_TYPE_INT32, &d1);
    dbus_message_iter_append_basic(&outer, DBUS_TYPE_INT32, &d2);
    dbus_message_iter_open_container(&outer, DBUS_TYPE_VARIANT, "s", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &text);
    dbus_message_iter_close_container(&outer, &variant);
    dbus_message_iter_open_container(&outer, DBUS_TYPE_ARRAY, "{sv}", &props);
    dbus_message_iter_close_container(&outer, &props);
    dbus_connection_send(state->connection, signal, NULL);
    dbus_message_unref(signal);
    return true;
}

/** @brief 发 Event.Object.StateChanged（variant = 该对象的 (so) 引用）。 */
static bool xpa_sendObjectStateChanged(XPlatformAccessibilityPosix* state,
                                       const char* path, const char* detail,
                                       int value)
{
    DBusMessage* signal;
    DBusMessageIter outer;
    DBusMessageIter variant;
    DBusMessageIter tuple;
    DBusMessageIter props;
    const char* detailArg = detail ? detail : "";
    const char* busName;
    const char* pathArg = path;
    dbus_int32_t d1 = (dbus_int32_t)value;
    dbus_int32_t d2 = 0;
    if (!state || !state->connection || !path) return false;
    signal = dbus_message_new_signal(path, XPA_EVENT_OBJECT_INTERFACE,
                                     "StateChanged");
    if (!signal) return false;
    busName = dbus_bus_get_unique_name(state->connection);
    dbus_message_iter_init_append(signal, &outer);
    dbus_message_iter_append_basic(&outer, DBUS_TYPE_STRING, &detailArg);
    dbus_message_iter_append_basic(&outer, DBUS_TYPE_INT32, &d1);
    dbus_message_iter_append_basic(&outer, DBUS_TYPE_INT32, &d2);
    dbus_message_iter_open_container(&outer, DBUS_TYPE_VARIANT, "(so)",
                                     &variant);
    dbus_message_iter_open_container(&variant, DBUS_TYPE_STRUCT, NULL, &tuple);
    dbus_message_iter_append_basic(&tuple, DBUS_TYPE_STRING, &busName);
    dbus_message_iter_append_basic(&tuple, DBUS_TYPE_OBJECT_PATH, &pathArg);
    dbus_message_iter_close_container(&variant, &tuple);
    dbus_message_iter_close_container(&outer, &variant);
    dbus_message_iter_open_container(&outer, DBUS_TYPE_ARRAY, "{sv}", &props);
    dbus_message_iter_close_container(&outer, &props);
    dbus_connection_send(state->connection, signal, NULL);
    dbus_message_unref(signal);
    return true;
}

/** @brief 发 Event.Focus.FocusChanged（控件获焦时把 per-tab 焦点报给 AT）。 */
static bool xpa_sendFocusChanged(XPlatformAccessibilityPosix* state,
                                 const char* path, const char* name)
{
    DBusMessage* signal;
    DBusMessageIter outer;
    DBusMessageIter variant;
    DBusMessageIter props;
    const char* detailArg = "focus";
    const char* text = name ? name : "";
    dbus_int32_t zero = 0;
    if (!state || !state->connection || !path) return false;
    signal = dbus_message_new_signal(path, XPA_EVENT_FOCUS_INTERFACE,
                                     "FocusChanged");
    if (!signal) return false;
    dbus_message_iter_init_append(signal, &outer);
    dbus_message_iter_append_basic(&outer, DBUS_TYPE_STRING, &detailArg);
    dbus_message_iter_append_basic(&outer, DBUS_TYPE_INT32, &zero);
    dbus_message_iter_append_basic(&outer, DBUS_TYPE_INT32, &zero);
    dbus_message_iter_open_container(&outer, DBUS_TYPE_VARIANT, "s", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &text);
    dbus_message_iter_close_container(&outer, &variant);
    dbus_message_iter_open_container(&outer, DBUS_TYPE_ARRAY, "{sv}", &props);
    dbus_message_iter_close_container(&outer, &props);
    dbus_connection_send(state->connection, signal, NULL);
    dbus_message_unref(signal);
    return true;
}

/** @brief 子槽位事件的投递（per-tab）。
 * @details 目标路径 = 控件路径 + `/tab/<n>`，事件发在**子对象**路径上
 *          （Qt 的 AT-SPI 桥按接口取 path，事件天然落在子对象上：
 *          atspiadaptor.cpp:995-1011）。 */
static void xpa_notifyChild(XPlatformAccessibilityPosix* state,
                            XAccessibleEvent event, XAccessible* accessible,
                            int childIndex)
{
    char path[128];
    XAccessibleChildInfo info;
    if (!state || !accessible) return;
    if (!xpa_pathForChild(accessible, childIndex, path, sizeof(path))) return;
    XMemset(&info, 0, sizeof(info));
    if (!xpa_providerInfo(accessible, childIndex, &info)) return;
    /* 事件先落在已登记的子对象路径上（读屏器收到信号会回查该路径）。 */
    (void)dbus_connection_try_register_object_path(state->connection, path,
                                                   &g_xpaVTable, state, NULL);
    switch (event) {
    case XAccessibleEvent_NameChanged: {
        const char* name = info.name ? XString_toUtf8(info.name) : "";
        (void)xpa_sendObjectEventString(state, path, "PropertyChange",
                                        "accessible-name", 0, name);
        break;
    }
    case XAccessibleEvent_Selection:
        (void)xpa_sendObjectStateChanged(state, path, "selected", 1);
        break;
    case XAccessibleEvent_Focus: {
        const char* name = info.name ? XString_toUtf8(info.name) : "";
        (void)xpa_sendFocusChanged(state, path, name);
        break;
    }
    case XAccessibleEvent_DescriptionChanged: {
        const char* text = info.description ? XString_toUtf8(info.description)
                                            : "";
        (void)xpa_sendObjectEventString(state, path, "PropertyChange",
                                        "accessible-description", 0, text);
        break;
    }
    case XAccessibleEvent_StateChanged:
        /* 具体哪一位变了不在此处区分：按 AT-SPI 的「状态变更」通名上报，
         * 客户端会重新 GetState（Qt 对未知状态也是逐位名上报）。 */
        (void)xpa_sendObjectStateChanged(state, path, "", 1);
        break;
    default:
        break;
    }
    xpa_childInfoFree(&info);
    dbus_connection_flush(state->connection);
}

void XPlatformAccessibilityDriver_notify(void* nativeState,
                                         XAccessibleEvent event,
                                         XAccessible* accessible)
{
    XPlatformAccessibilityPosix* state = (XPlatformAccessibilityPosix*)nativeState;
    char path[128];
    DBusMessage* signal;
    const char* eventName;
    if (!XPlatformAccessibilityDriver_isActive(state) || !accessible) return;
    /* per-tab 事件：子槽位通道（对标 QAccessibleEvent::child）。 */
    if (XPlatformAccessibility_eventChild(state->bridge) >= 0) {
        xpa_notifyChild(state, event,
                        accessible,
                        XPlatformAccessibility_eventChild(state->bridge));
        return;
    }
    if (!xpa_pathFor(accessible, path, sizeof(path))) return;
    if (event == XAccessibleEvent_ObjectCreated)
        (void)dbus_connection_try_register_object_path(state->connection, path,
                                                       &g_xpaVTable, state, NULL);
#if XWIDGET_ON
    else if (XAccessible_widget(accessible))
        (void)dbus_connection_try_register_object_path(state->connection, path,
                                                       &g_xpaVTable, state, NULL);
#endif
    eventName = event == XAccessibleEvent_NameChanged ? "NameChanged" :
                event == XAccessibleEvent_LocationChanged ? "LocationChanged" :
                event == XAccessibleEvent_StateChanged ? "StateChanged" :
                event == XAccessibleEvent_ObjectDestroyed ? "ObjectDestroyed" :
                "ObjectCreated";
    signal = dbus_message_new_signal(path, "org.xinyue.XGui.Accessibility",
                                     "ObjectChanged");
    if (signal) {
        dbus_message_append_args(signal, DBUS_TYPE_STRING, &eventName,
                                 DBUS_TYPE_INVALID);
        dbus_connection_send(state->connection, signal, NULL);
        dbus_message_unref(signal);
    }
    /* Keep the handler registered until the connection closes.  The public
       object lookup already returns UnknownObject after destruction, and
       avoiding per-window unregister races keeps the single-threaded D-Bus
       dispatch free of stale-path warnings during application teardown. */
    dbus_connection_flush(state->connection);
}

void XPlatformAccessibilityDriver_processEvents(void* nativeState)
{
    XPlatformAccessibilityPosix* state = (XPlatformAccessibilityPosix*)nativeState;
    if (!XPlatformAccessibilityDriver_isActive(state)) return;
#if XWIDGET_ON && XAPPLICATION_ON && XGUIAPPLICATION_ON
    xpa_registerAllWidgets(state);
#endif
    while (dbus_connection_read_write_dispatch(state->connection, 0) ==
           DBUS_DISPATCH_DATA_REMAINS) { }
}

#endif /* Linux dbus AT-SPI bridge */
