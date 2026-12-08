/**
 * @file       XPlatformAccessibility.h
 * @brief      辅助功能平台桥接契约（公共层无平台 API）。
 * @details    该对象拥有进程级 XAccessible 应用根，并把对象树变化交给
 *              Drive 的平台实现。Linux 后端可映射为 AT-SPI/D-Bus，Windows
 *             后端可映射为 UI Automation；嵌入式后端是零副作用存根。
 *             事件面含**子槽位**（XAccessibleEvent + childIndex，对标
 *             QAccessibleEvent::setChild）：控件内的可访问子对象（页签条
 *             的页签/滚动按钮）由 XAccessibleChildProvider 建模，事件经
 *             XPlatformAccessibility_notifyWidgetChild 携带子槽位派发；
 *             测试观察者走 XPlatformAccessibility_installUpdateHandler
 *             （对标 QAccessible::installUpdateHandler）。
 */
#ifndef XPLATFORMACCESSIBILITY_H
#define XPLATFORMACCESSIBILITY_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include "XGuiConfig.h"
#include "XClass.h"
#include "XObject.h"
#include "XMemory.h"
#include "XAccessible.h"

#if XWINDOW_ON && XACCESSIBLE_ON

typedef enum XAccessibleEvent
{
    XAccessibleEvent_ObjectCreated = 1,
    XAccessibleEvent_ObjectDestroyed,
    XAccessibleEvent_NameChanged,
    XAccessibleEvent_DescriptionChanged,
    XAccessibleEvent_LocationChanged,
    XAccessibleEvent_StateChanged,
    /* [页签子对象 2026-11-28][isActive 闸 2026-11-29] 追加值**不重排**既有
     * 1..6（平台后端的映射表按既有编号）。对标 QAccessible::Selection /
     * QAccessible::Focus（qaccessible_base.h 的 Event 枚举）；
     * QTabBar::setCurrentIndex 正是用这两条携带 per-tab child 派发
     * （qtabbar.cpp:1428-1438：整块先过 `if (QAccessible::isActive())` 闸，
     * 闸开时 `selectionEvent.setChild(index)`）。 */
    XAccessibleEvent_Selection,
    XAccessibleEvent_Focus
} XAccessibleEvent;

/**
 * @brief 控件内子对象角色（对标 QAccessible::Role 的页签族）。
 * @details XAccessibleRole（XAccessible.h）只覆盖 应用/窗口/控件 三层，
 *          **控件内**子对象（页签、页签条的滚动按钮）需要自己的角色。
 *          编号是**本仓的控件内子对象角色表**（1 起的小值域），与
 *          AT-SPI/UIA 的编号无关——平台后端负责翻译（posix 见
 *          xpa_atspiChildRole，AT-SPI 角色名 "page tab"/"page tab list"/
 *          "push button" 与 Qt 的 AT-SPI 桥同名，
 *          qspiaccessiblebridge.cpp:170/182/218）。
 */
typedef enum XAccessibleChildRole
{
    XAccessibleChildRole_None = 0,        /**< 无子对象（槽位为空）。 */
    XAccessibleChildRole_Button = 1,      /**< 按钮（滚动按钮）。 */
    XAccessibleChildRole_PageTab = 2,     /**< 页签。 */
    XAccessibleChildRole_PageTabList = 3  /**< 页签条。 */
} XAccessibleChildRole;

/**
 * @brief 控件内子对象快照（对标 QAccessibleInterface 的子对象面）。
 * @details 字段与 Qt 6.8 `QAccessibleTabButton`（complexwidgets.cpp:57-160）
 *          的对外面逐条对应：role/name/description/help/rect/state 与
 *          press 动作；几何为**全局坐标**（对标
 *          `QAccessibleInterface::rect()` 返回全局矩形）。
 * @note 三个文本字段（name/description/help）由提供者**新建**，调用方取完
 *       必须 `XClassDelete`（NULL 表示该槽位无此文本）。
 */
typedef struct XAccessibleChildInfo
{
    int index;             /**< 子槽位下标（= 在父内的索引）。 */
    XAccessibleChildRole role; /**< 子对象角色（页签=PageTab）。 */
    XString* name;         /**< 名称（拥有；对标 QAccessible::Name）。 */
    XString* description;  /**< 描述（拥有；对标 QAccessible::Description）。 */
    XString* help;         /**< 帮助（拥有；对标 QAccessible::Help）。 */
    int x;                 /**< 全局矩形 x（对标 rect().x()）。 */
    int y;                 /**< 全局矩形 y。 */
    int width;             /**< 全局矩形宽。 */
    int height;            /**< 全局矩形高。 */
    uint64_t state;        /**< XAccessibleState 位集合（XAccessible.h）。 */
    bool actionable;       /**< 支持 press 动作（对标 QAccessibleActionInterface）。 */
} XAccessibleChildInfo;

/**
 * @brief 控件内子对象提供者（对标 QAccessibleTabBar/QAccessibleTabButton 的
 *        子对象模型；由控件实现、平台层消费）。
 * @details 平台后端拿到**控件节点**后，经
 *          XPlatformAccessibility_childProviderFor 查本表，把控件内子对象
 *          （页签、页签条的滚动按钮）作为可访问对象公开：
 *          childCount/childInfo 供 GetChildCount/GetChildAtIndex/GetName/
 *          GetRole/GetState/GetExtents 取值，pressChild 供
 *          `org.a11y.atspi.Action.DoAction("press")` 转发。
 *          [事实接入面 2026-11-29] 当前**实际消费方 = posix 的 AT-SPI 后端**
 *          （子槽位独立对象路径 `…/tab/<n>` + 标准事件，
 *          XPlatformAccessibility_posix.c）；win32 的 UIA 后端事件粒度是
 *          窗口级（UIA 侧需 per-object provider 片段树才能真 per-tab，
 *          该后端在通知里读子槽位但不定位，见
 *          XPlatformAccessibility_win32.c）；安卓虚拟视图树暂未消费本表
 *          （按 View 粒度公开，接入子槽位是后续波次）；unsupported 是
 *          显式 no-op。
 * @note 提供者实例由控件**静态常驻**（类型级，非实例级）：回调收到控件
 *       指针，回避「按实例注册表 + 控件销毁后悬垂」的整类问题。
 */
typedef struct XAccessibleChildProvider
{
    /** 该控件是否由本提供者建模（返回 false ⇒ 按普通控件处理）。 */
    bool (*supports)(const XWidget* widget);
    /** 子槽位数（对标 QAccessibleInterface::childCount；0=无）。 */
    int (*childCount)(const XWidget* widget);
    /**
     * 填充第 index 个子槽位快照（对标 child()/text()/rect()/state()）。
     * @return false = 该槽位不存在（平台层按「无此子对象」处理）。
     */
    bool (*childInfo)(const XWidget* widget, int index,
                      XAccessibleChildInfo* info);
    /** 执行 press 动作（对标 QAccessibleActionInterface::doAction）。 */
    bool (*pressChild)(XWidget* widget, int index);
    /**
     * 可选：控件自身的容器角色（如页签条 = XAccessibleChildRole_PageTabList，
     * 对标 QAccessibleTabBar 的 PageTabList）。返回
     * XAccessibleChildRole_None/0 ⇒ 按普通控件角色（XAccessibleRole）报。
     * 允许为 NULL（老提供者），平台层按字段存在与否判空。
     */
    int (*containerRole)(const XWidget* widget);
} XAccessibleChildProvider;

typedef struct XPlatformAccessibility XPlatformAccessibility;

XCLASS_DEFINE_BEGING(XPlatformAccessibility)
XCLASS_DEFINE_EXTEND_END(XPlatformAccessibility, XObject)

struct XPlatformAccessibility
{
    XObject m_class;
    XAccessible* m_root;     /**< 应用根（拥有）。 */
    void* m_nativeState;     /**< Drive 平台状态（拥有，不透明）。 */
    bool m_active;           /**< 系统辅助功能服务是否已实际接入。 */
    int m_eventChild;        /**< 正在派发事件的子槽位（-1=事件对象自身；
                                  对标 QAccessibleEvent::child，见
                                  XPlatformAccessibility_eventChild）。 */
};

XVtable* XPlatformAccessibility_class_init(void);
XPlatformAccessibility* XPlatformAccessibility_create_ex(XMemoryType memory);
#define XPlatformAccessibility_create() \
    XPlatformAccessibility_create_ex(XCLASS_DEFAULT_MEMORY_TYPE)

/** @brief 控件内子对象提供者注册表容量（类型级，非实例级；页签条是唯一的
 *         内置提供者，留出余量给后续控件）。 */
#define XPLATFORMACCESSIBILITY_MAX_PROVIDERS 8

/**
 * @brief      返回进程级辅助功能应用根（对标 QAccessible::rootObject）。
 * @param      self 目标桥接对象；可为 NULL。
 * @return     应用根借用指针；对象拥有该根，调用方不得释放；入参非法或
 *             未创建时返回 NULL。
 */
XAccessible* XPlatformAccessibility_root(const XPlatformAccessibility* self);
/**
 * @brief      查询系统辅助功能服务是否已实际接入（对标 QAccessible::isActive
 *             直读平台旗标的口径，qaccessible.cpp:859-863）。
 * @details    [Qt 6.8 isActive 闸 2026-11-29] 旗标语义 = 旗标本身 AND（无
 *             平台后端 ∨ 后端回报在线）。无平台后端（headless 测试宿主，
 *             nativeState=NULL）时**旗标即唯一事实源**——对标 Qt 上无桥接
 *             插件的平台（QPlatformAccessibility 只有 m_active 旗标，
 *             qplatformaccessibility.cpp:37-40，桥接插件经 setActive 置位）；
 *             有后端时后端掉线 ⇒ 不再声称已接入。
 * @param      self 目标桥接对象；可为 NULL。
 * @return     桥接有效且（无后端或后端在线）且旗标置位返回 true；否则 false。
 */
bool XPlatformAccessibility_isActive(const XPlatformAccessibility* self);
/**
 * @brief      启用/禁用辅助功能（对标 QPlatformAccessibility::setActive，
 *             qplatformaccessibility.cpp:102-106）。
 * @details    [Qt 6.8 isActive 闸 2026-11-29] 落真实现：直接写接入旗标
 *             （此前是 const 占位 no-op，旗标只能由后端回报）。读屏器接入/
 *             退出、测试宿主模拟激活（QTestAccessibility 场景）都走本入口；
 *             QTabBar::setCurrentIndex 的 Focus/Selection 无障碍块由
 *             XPlatformAccessibility_isDispatchActive 按本旗标闸门
 *             （对标 qtabbar.cpp:1428 `if (QAccessible::isActive())`）。
 * @param      self 目标桥接对象；可为 NULL（不执行）。
 * @param      active true 请求启用；false 请求禁用。
 * @return     无。
 */
void XPlatformAccessibility_setActive(XPlatformAccessibility* self,
                                      bool active);
/**
 * @brief      初始化辅助功能后端（对标 initialize；幂等）。
 * @note       公共层当前为占位实现；后端起用在 create 时完成。
 * @param      self 目标桥接对象；可为 NULL。
 * @return     无。
 */
void XPlatformAccessibility_initialize(const XPlatformAccessibility* self);
/**
 * @brief      清理辅助功能后端（对标 cleanup；幂等）。
 * @note       公共层当前为占位实现；资源随对象 deinit 释放。
 * @param      self 目标桥接对象；可为 NULL。
 * @return     无。
 */
void XPlatformAccessibility_cleanup(const XPlatformAccessibility* self);
/**
 * @brief      向平台后端通知辅助功能对象树变化（对标 QAccessible
 *             updateAccessibility 的平台通知）。
 * @param      self 目标桥接对象；可为 NULL（不执行）。
 * @param      event 对象树事件类型。
 * @param      accessible 发生变化的辅助功能对象借用指针；不能为 NULL。
 * @return     无。通知后按后端回报刷新接入状态。
 */
void XPlatformAccessibility_notify(XPlatformAccessibility* self,
                                   XAccessibleEvent event,
                                   XAccessible* accessible);
/**
 * @brief      带子槽位地向平台后端通知（per-tab 事件的主通道）。
 * @details    与 XPlatformAccessibility_notify 的唯一差别是子槽位：
 *             driver 在调用期间经 XPlatformAccessibility_eventChild(self)
 *             读回 `childIndex`，把事件落到子对象路径（AT-SPI 的
 *             `PropertyChange:accessible-name` 必须发在**子对象**路径上，
 *             见 atspiadaptor.cpp:995-1011）。
 * @param      self 目标桥接对象；可为 NULL（不执行）。
 * @param      event 事件类型。
 * @param      accessible 事件对象（控件/窗口节点）借用指针；不能为 NULL。
 * @param      childIndex 子槽位下标；-1 = 事件对象自身。
 * @return     无。通知后按后端回报刷新接入状态。
 */
void XPlatformAccessibility_notifyChild(XPlatformAccessibility* self,
                                        XAccessibleEvent event,
                                        XAccessible* accessible,
                                        int childIndex);
/**
 * @brief      处理平台辅助功能事件队列（对标平台桥接轮询）。
 * @param      self 目标桥接对象；可为 NULL（不执行）。
 * @return     无。处理后按后端回报刷新接入状态。
 */
void XPlatformAccessibility_processEvents(XPlatformAccessibility* self);

/**
 * @brief      供 XWindow 属性与生命周期使用的全局桥接通知入口。
 * @details    无全局桥接、窗口无效或通知重入时静默忽略。
 * @param      event 对象树事件类型。
 * @param      window 目标窗口借用指针；可为 NULL（不执行）。
 * @return     无。
 */
void XPlatformAccessibility_notifyWindow(XAccessibleEvent event, XWindow* window);
/**
 * @brief      供 XWidget 控件生命周期使用的全局桥接通知入口。
 * @details    无全局桥接、控件无效或通知重入时静默忽略。
 * @param      event 对象树事件类型。
 * @param      widget 目标控件借用指针；可为 NULL（不执行）。
 * @return     无。
 */
void XPlatformAccessibility_notifyWidget(XAccessibleEvent event, XWidget* widget);
/**
 * @brief      带子槽位的控件事件入口（对标 QAccessibleEvent::setChild）。
 * @details    `childIndex >= 0` 表示事件属于该控件的第 childIndex 个子对象
 *             （页签条的第 childIndex 个页签，见
 *             XAccessibleChildProvider），与只发控件自身事件的
 *             XPlatformAccessibility_notifyWidget 区分开——per-tab 的
 *             NameChanged/Selection/Focus 必须走本入口，否则读屏器只能拿到
 *             「页签条变了」而不知道变了哪一页。
 *             派发顺序与 Qt 6.8 `QAccessible::updateAccessibility`
 *             （qaccessible.cpp:920-943）一致：已安装观察者（
 *             XPlatformAccessibility_installUpdateHandler）时**只**交给
 *             观察者并返回；否则投平台后端。
 * @param      event 事件类型。
 * @param      widget 目标控件借用指针；可为 NULL（不执行）。
 * @param      childIndex 子槽位下标；-1 表示控件自身。
 * @return     无。
 */
void XPlatformAccessibility_notifyWidgetChild(XAccessibleEvent event,
                                              XWidget* widget,
                                              int childIndex);
/**
 * @brief      返回当前正在派发事件的子槽位（对标 QAccessibleEvent::child）。
 * @details    `XPlatformAccessibilityDriver_notify` 的签名只有
 *             (nativeState, event, accessible)，**没有**子槽位通道；平台后端
 *             在自己 state 里持有 bridge 后经本函数读取当前值，即可把事件
 *             落到子对象路径上（posix 发 `PropertyChange:accessible-name`，
 *             见 XPlatformAccessibility_posix.c）。
 *             只在 Driver_notify 调用期间有效；其余时刻为 -1。
 * @param      self 目标桥接对象；可为 NULL。
 * @return     子槽位下标；-1 = 事件对象自身（或 self 为 NULL）。
 */
int XPlatformAccessibility_eventChild(const XPlatformAccessibility* self);
/**
 * @brief      返回进程级桥接实例（对标 QAccessible 的平台单例）。
 * @details    全局桥接由 XGuiApplication 的平台集成创建
 *             （XPlatformIntegration），或由调用方（测试宿主）显式创建；
 *             deinit 时若删的是当前全局实例则自动清空。返回**借用**指针，
 *             调用方不得释放非自建实例。
 * @return     当前全局桥接借用指针；无则 NULL。
 */
XPlatformAccessibility* XPlatformAccessibility_instance(void);
/**
 * @brief      无障碍事件派发是否处于激活口径（对标 QAccessible::isActive()
 *             的调用侧闸，qtabbar.cpp:1428 等 Qt 控件全线
 *             `if (QAccessible::isActive())`）。
 * @details    语义 = 全局桥接存在且 XPlatformAccessibility_isActive 为真；
 *             无桥接（headless 测试宿主未建桥接）⇒ false ⇒ 控件侧的
 *             周期性状态类事件（Focus/Selection）**零派发**——对标 Qt 在
 *             无读屏器时不发事件的开销闸。事件观察者（测试）经
 *             XPlatformAccessibility_setActive 显式激活后即可在本闸下
 *             抓到 per-tab 事件（QTestAccessibility 同款场景）。
 * @return     激活返回 true。
 */
bool XPlatformAccessibility_isDispatchActive(void);
/**
 * @brief      事件观察者（对标 QAccessible::UpdateHandler）。
 * @details    安装后**所有**辅助功能事件只交给观察者，不再投平台后端
 *             （对标 Qt `updateAccessibility`：`if (updateHandler) {
 *             updateHandler(event); return; }`，qaccessible.cpp:936-939）。
 *             与 Qt 同款用途：测试用观察者抓事件序列；Qt 的
 *             QTestAccessibility 就是靠这个钩子（qtestaccessible.cpp）。
 * @param      event 事件类型。
 * @param      accessible 事件对象借用指针。
 * @param      childIndex 子槽位下标（-1=对象自身）。
 * @param      userData 注册时传入的用户数据。
 * @return     无。
 */
typedef void (*XPlatformAccessibilityUpdateHandler)(XAccessibleEvent event,
                                                    XAccessible* accessible,
                                                    int childIndex,
                                                    void* userData);
/**
 * @brief      安装/卸载辅助功能事件观察者（对标 QAccessible::installUpdateHandler）。
 * @param      handler 观察者；NULL = 卸载（恢复投递平台后端）。
 * @param      userData 传给观察者的用户数据（可为 NULL）。
 * @return     无。
 */
void XPlatformAccessibility_installUpdateHandler(
    XPlatformAccessibilityUpdateHandler handler, void* userData);
/**
 * @brief      注册控件内子对象提供者（对标 Qt 的
 *             QAccessibleWidgetFactory 按类型分派 + QAccessibleTabBar）。
 * @details    每个控件类型装一份静态常驻的提供者；重复注册同一指针幂等。
 *             注册表容量上限 XPLATFORMACCESSIBILITY_MAX_PROVIDERS，超限返回
 *             false（不静默丢弃）。
 * @param      provider 静态常驻的提供者；NULL 返回 false。
 * @return     注册成功（或已注册）返回 true。
 */
bool XPlatformAccessibility_registerChildProvider(
    const XAccessibleChildProvider* provider);
/**
 * @brief      查询控件是否有子对象提供者（平台层与测试共用入口）。
 * @param      widget 目标控件；可为 NULL。
 * @return     提供者借用指针；无则 NULL。
 */
const XAccessibleChildProvider* XPlatformAccessibility_childProviderFor(
    const XWidget* widget);

/* Drive 实现契约。公共层仅调用这些纯 C 函数，绝不包含平台头。 */
bool XPlatformAccessibilityDriver_start(XPlatformAccessibility* bridge,
                                        void** nativeState);
void XPlatformAccessibilityDriver_stop(void* nativeState);
bool XPlatformAccessibilityDriver_isActive(void* nativeState);
/**
 * @brief 平台后端的事件投递入口。
 * @details 签名不含子槽位（本波不改四后端的公共符号面，避免 Android /
 *          unsupported 两个不在本次改动范围的实现出现「链接期缺符号」）。
 *          需要子槽位的后端在自己的 state 里保存 start() 收到的
 *          `bridge`，在回调内用 XPlatformAccessibility_eventChild(bridge)
 *          读取；posix 后端据此把事件发到页签子对象路径上。
 */
void XPlatformAccessibilityDriver_notify(void* nativeState,
                                         XAccessibleEvent event,
                                         XAccessible* accessible);
void XPlatformAccessibilityDriver_processEvents(void* nativeState);

#endif /* XWINDOW_ON && XACCESSIBLE_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XPLATFORMACCESSIBILITY_H */
