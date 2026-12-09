/******************************************************************************
 * @file       XGuiApplication.h
 * @brief      XGuiApplication GUI 应用类（对标 Qt 6.8 QGuiApplication 全部公开 API）。
 * @details    XGuiApplication 继承 XCoreApplication，是进程内唯一的 GUI 应用
 *             单例（xGuiApp 宏），统一管理：窗口注册表（allWindows /
 *             topLevelWindows / topLevelAt）、屏幕（primaryScreen / screens /
 *             screenAt / devicePixelRatio）、焦点（focusWindow / focusObject /
 *             modalWindow）、光标覆盖栈（setOverrideCursor 系列）、字体/
 *             调色板（font / palette）、样式提示与剪贴板单例（styleHints /
 *             clipboard）、键盘鼠标状态、布局方向、应用状态、DPI 取整策略、
 *             会话信息，以及 Qt QGuiApplication 的全部 14 个信号。
 *             本模块不依赖任何平台 API：窗口/屏幕由平台接入钩子
 *             （XGuiApplication_addWindow / screenAdded 等）程序化登记，
 *             事件分发沿用 XCoreApplication 虚表（notify/event）。
 *             平台层：inputMethod()/platformNativeInterface()/
 *             platformFunction()/sync() 对接 XPlatformIntegration
 *             （XPLATFORMINTEGRATION_ON 关闭时按 Qt 允许返回 NULL 的语义
 *             退化为 NULL/空实现）。
 * @note       模块总开关 XGUIAPPLICATION_ON 定义于 XGuiConfig.h；置 0 时
 *             裁剪整个 XGuiApplication 公共 API。子模块 XSTYLEHINTS_ON /
 *             XCLIPBOARD_ON / XMIMEDATA_ON / XPALETTE_ON / XCURSOR_ON 关闭
 *             时对应能力退化为空实现/返回 NULL；XWINDOW_ON / XSCREEN_ON 关闭
 *             时窗口/屏幕 API 退化为空实现。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XGUIAPPLICATION_H
#define XGUIAPPLICATION_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XClass.h"
#include "XObject.h"
#include "XMemory.h"
#include "XCoreApplication.h"
#include "XGeometry.h"
#include "XFont.h"
#include "XString.h"
#include "XVector.h"
#include "XWidget.h"
#include "XWindow.h"
#include "XScreen.h"
#include "XIcon.h"
#include "XStyleHints.h"
#include "XClipboard.h"
#include "XPalette.h"
#include "XTimer.h"
#if XPLATFORMINTEGRATION_ON
#include "XPlatformIntegration.h"
#else /* !XPLATFORMINTEGRATION_ON */
/** @brief XPlatformIntegration 前向声明回退（开关关闭时平台接口返回 NULL）。 */
typedef struct XPlatformIntegration XPlatformIntegration;
/** @brief XPlatformNativeInterface 前向声明回退（开关关闭时 platformNativeInterface() 返回 NULL）。 */
typedef struct XPlatformNativeInterface XPlatformNativeInterface;
#endif /* XPLATFORMINTEGRATION_ON */

#if XINPUTMETHOD_ON
#include "XInputMethod.h"
#else /* !XINPUTMETHOD_ON */
/** @brief XInputMethod 前向声明回退（开关关闭时 inputMethod() 返回 NULL）。 */
typedef struct XInputMethod XInputMethod;
#endif /* XINPUTMETHOD_ON */

#if XVIRTUALKEYBOARD_ON
#include "XVirtualKeyboard.h"
#else /* !XVIRTUALKEYBOARD_ON */
/** @brief XVirtualKeyboard 前向声明回退（开关关闭时 virtualKeyboard() 返回 NULL）。
 *  XGui 扩展单例，Qt 无 QGuiApplication 级等价物——Qt 虚拟键盘的
 *  InputPanel 归 QML 层。 */
typedef struct XVirtualKeyboard XVirtualKeyboard;
/* XWidget 形参（virtualKeyboardNotifyPress）不再依赖本分支的回退
 * typedef：本头已无条件引入 XWidget.h（其 typedef 不受 XVIRTUALKEYBOARD_ON
 * 裁剪），回退重定义会与 XWidget.h 的同名 typedef 构成 C99 约束违规。 */
#endif /* XVIRTUALKEYBOARD_ON */

#if XCURSOR_ON
#include "XCursor.h"
#endif

#if XGUIAPPLICATION_ON

/* ==================== 依赖子模块回退定义 ==================== *//** @brief 声明 XGuiApplication 虚函数枚举：继承 XCoreApplication 全部槽位。 */
XCLASS_DEFINE_BEGING(XGuiApplication)
XCLASS_DEFINE_EXTEND_END(XGuiApplication, XCoreApplication)



/**
 * @brief      XWindow 不透明前向声明回退。
 * @details    仅当 XWINDOW_ON=0 时启用，使 XGuiApplication.h 中的窗口指针
 *             类型仍可编译；此时窗口相关 API 在 XGuiApplication.c 中退化为
 *             空实现。
 */
#if !XWINDOW_ON
typedef struct XWindow XWindow;
#endif /* !XWINDOW_ON */

/**
 * @brief      XScreen 不透明前向声明回退。
 * @details    仅当 XSCREEN_ON=0 时启用，使 XGuiApplication.h 中的屏幕指针
 *             类型仍可编译；此时屏幕相关 API 在 XGuiApplication.c 中退化为
 *             空实现。
 */
#if !XSCREEN_ON
typedef struct XScreen XScreen;
#endif /* !XSCREEN_ON */

/**
 * @brief      XCursor 不透明前向声明回退。
 * @details    仅当 XCURSOR_ON=0 时启用，使覆盖光标 API 的指针类型仍可编译；
 *             此时光标相关 API 在 XGuiApplication.c 中退化为空实现。
 */
#if XGUIAPPLICATION_ON && !XCURSOR_ON
typedef struct XCursor XCursor;
#endif /* XGUIAPPLICATION_ON && !XCURSOR_ON */

/**
 * @brief      XStyleHints / XClipboard 不透明前向声明回退。
 * @details    仅当子开关关闭时启用，使结构体成员指针类型仍可编译；此时
 *             styleHints()/clipboard() 在 XGuiApplication.c 中返回 NULL。
 */
#if XGUIAPPLICATION_ON && !XSTYLEHINTS_ON
typedef struct XStyleHints XStyleHints;
#endif /* XGUIAPPLICATION_ON && !XSTYLEHINTS_ON */
#if XGUIAPPLICATION_ON && !XCLIPBOARD_ON
typedef struct XClipboard XClipboard;
#endif /* XGUIAPPLICATION_ON && !XCLIPBOARD_ON */


/* ==================== 枚举类型（对标 Qt::LayoutDirection 等） ==================== */

/** @brief 布局方向（对标 Qt 6.8 Qt::LayoutDirection，取值一致）。 */
typedef enum XGuiLayoutDirection
{
    XGuiLayoutDirection_LeftToRight = 0, /**< 从左到右。 */
    XGuiLayoutDirection_RightToLeft,     /**< 从右到左。 */
    XGuiLayoutDirection_Auto             /**< 自动（跟随区域设置）。 */
} XGuiLayoutDirection;

/** @brief 应用状态（对标 Qt 6.8 Qt::ApplicationState，取值一致，可与位运算）。 */
typedef enum XGuiApplicationState
{
    XGuiApplicationState_Suspended = 0x00000000, /**< 应用挂起。 */
    XGuiApplicationState_Hidden    = 0x00000001, /**< 应用隐藏。 */
    XGuiApplicationState_Inactive  = 0x00000002, /**< 应用非活动。 */
    XGuiApplicationState_Active    = 0x00000004  /**< 应用活动。 */
} XGuiApplicationState;

/** @brief 高分屏缩放因子取整策略（对标 Qt 6.8 Qt::HighDpiScaleFactorRoundingPolicy）。 */
typedef enum XGuiDpiRoundingPolicy
{
    XGuiDpiRoundingPolicy_Unset = 0,          /**< 未指定（由平台决定）。 */
    XGuiDpiRoundingPolicy_Round,              /**< 四舍五入。 */
    XGuiDpiRoundingPolicy_Ceil,               /**< 向上取整。 */
    XGuiDpiRoundingPolicy_Floor,              /**< 向下取整。 */
    XGuiDpiRoundingPolicy_RoundPreferFloor,   /**< 四舍五入且优先向下。 */
    XGuiDpiRoundingPolicy_PassThrough         /**< 透传（不缩放）。 */
} XGuiDpiRoundingPolicy;

/**
 * @brief      会话管理器不透明句柄（对标 QSessionManager）。
 * @details    当前仅作为 commitDataRequest / saveStateRequest 信号的参数
 *             类型占位；本实现不接会话管理器，发射时传 NULL。
 */
typedef struct XSessionManager XSessionManager;

/**
 * @brief      XGuiApplication GUI 应用对象；m_class 必须是第一个成员。
 * @details    XCoreApplication 已处理的字段见 XCoreApplication 定义；尾部
 *             GUI 字段由本类拥有并释放。调用方不得手工修改任何字段。
 */
typedef struct XGuiApplication
{
    XCoreApplication m_class;             /**< 基类成员（必须是第一个）。 */
    XString* m_displayName;               /**< 应用显示名（拥有）。 */
    XString* m_desktopFileName;           /**< 桌面文件名（拥有）。 */
    XString* m_platformName;              /**< 平台名（拥有，恒 "xiniyue-embedded"）。 */
    XString* m_sessionId;                 /**< 会话 ID（拥有）。 */
    XString* m_sessionKey;                /**< 会话键（拥有）。 */
    XIcon*   m_windowIcon;                /**< 应用窗口图标（拥有堆拷贝）。 */
    XFont*   m_font;                      /**< 应用字体（拥有堆拷贝）。 */
#if XPALETTE_ON
    XPalette m_palette;                   /**< 应用调色板（值类型）。 */
    bool m_paletteExplicitlySet;          /**< 显式 setPalette 标志（对标 Qt::AA_SetPalette，置位后 theme 不再覆盖调色板）。 */
    bool m_paletteSchemeFollow;           /**< 调色板随颜色方案联动开关（默认 true；对标 Qt 6.5 深浅色跟随语义）。 */
#endif /* XPALETTE_ON */
    XVector* m_overrideStack;             /**< 光标覆盖栈（XCursor* 堆拷贝）。 */
    XVector* m_windows;                   /**< 窗口注册表（XWindow* 借用指针）。 */
    XVector* m_topLevelWidgets;           /**< 顶层控件注册表（XWidget* 借用指针）。
                                           *   调色板变化广播用（对标
                                           *   QApplication::topLevelWidgets）。
                                           *   [2026-10-26 下沉] 原属 XApplication
                                           *   子类——只创建 XGuiApplication 的应用
                                           *   （demo/嵌入式）注册表恒空，调色板
                                           *   广播静默失效（换肤不重绘根因），故
                                           *   下沉到基类，XApplication 同名 API
                                           *   转发本表。 */
    XWindow* m_focusWindow;               /**< 焦点窗口（借用指针）。 */
    XWindow* m_modalWindow;               /**< 模态窗口（借用指针）。 */
    XObject* m_focusObject;               /**< 焦点对象（借用指针）。 */
    XGuiLayoutDirection  m_layoutDirection;    /**< 当前有效布局方向（恒为 LTR 或 RTL）。 */
    XGuiLayoutDirection  m_requestedLayoutDirection; /**< 调用方请求方向；Auto 时由平台语言解析。 */
    char m_platformLocale[64];            /**< 平台区域设置名（BCP 47/POSIX，WSI 注入；空串表示未知）。 */
    XGuiApplicationState m_applicationState;   /**< 应用状态。 */
    XGuiDpiRoundingPolicy m_dpiPolicy;         /**< 高分屏缩放取整策略。 */
    XKeyboardModifiers   m_keyboardModifiers;  /**< 当前键盘修饰键。 */
    XMouseButton         m_mouseButtons;       /**< 当前按下的鼠标键。 */
    int64_t  m_badgeNumber;               /**< 应用徽标数。 */
    bool m_desktopSettingsAware;          /**< 是否感知桌面设置（默认 true）。 */
    bool m_quitOnLastWindowClosed;        /**< 最后窗口关闭时退出（默认 true）。 */
    bool m_isSessionRestored;             /**< 是否从会话恢复。 */
    bool m_isSavingSession;               /**< 是否正在保存会话。 */
    XStyleHints* m_styleHints;            /**< 样式提示惰性单例（拥有）。 */
    XClipboard*  m_clipboard;             /**< 剪贴板惰性单例（拥有）。 */
#if XPLATFORMINTEGRATION_ON
    XPlatformIntegration* m_platformIntegration; /**< 平台集成层（拥有，init 时创建）。 */
    XHandle m_nativeEventPump; /**< 主事件分发器中的原生事件泵登记句柄。 */
#endif /* XPLATFORMINTEGRATION_ON */
#if XPLATFORMINTEGRATION_ON && XGPU_ON
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
#if XINPUTMETHOD_ON
    XInputMethod* m_inputMethod;          /**< 输入法惰性单例（拥有，与集成层双向绑定）。 */
#endif /* XINPUTMETHOD_ON */
    XTimer* m_powerPolicyTimer;           /**< 电源策略巡检定时器（拥有，init 时创建、
                                           *   deinit 时释放）：周期调用
                                           *   XPlatformPower_tick 推进熄屏/挂起
                                           *   超时判定。**不做每帧轮询**——框架自有
                                           *   定时器抽象（XTimer），判定节奏 1Hz 与
                                           *   分钟级超时匹配，空闲时几乎零开销。 */
#if XVIRTUALKEYBOARD_ON
    XVirtualKeyboard* m_virtualKeyboard;         /**< 虚拟键盘默认面板惰性单例（拥有，见
                                               XGuiApplication_virtualKeyboard）。 */
#endif /* XVIRTUALKEYBOARD_ON */
    bool m_virtualKeyboardEnabled;        /**< 虚拟键盘总开关（XGui 扩展，默认 true；
                                               见 XGuiApplication_setVirtualKeyboardEnabled）。 */
} XGuiApplication;

/** @brief 获取全局 XGuiApplication 实例的便捷宏（对标 qGuiApp）。 */
#define xGuiApp XGuiApplication_instance()

/* ==================== 生命周期管理 ==================== */

/**
 * @brief      初始化 XGuiApplication 类虚函数表（继承 XCoreApplication 全部
 *             虚槽，仅重载析构；notify/event 沿用父类分发）。
 * @return     共享 XVtable 指针。
 */
XVtable* XGuiApplication_class_init(void);

/**
 * @brief      获取全局 XGuiApplication 实例（对标 QGuiApplication::instance）。
 * @return     全局实例指针；未初始化时返回 NULL。
 */
XGuiApplication* XGuiApplication_instance(void);

/**
 * @brief      创建 XGuiApplication 实例（堆分配；进程内唯一）。
 * @param      memory 对象内存类型。
 * @param      argc 命令行参数个数。
 * @param      argv 命令行参数数组。
 * @return     新实例指针；已存在实例时返回已有实例，失败返回 NULL。
 */
XGuiApplication* XGuiApplication_create_ex(XMemoryType memory, int argc, char** argv);

/**
 * @brief      初始化 XGuiApplication 实例（栈分配用；进程内唯一）。
 * @param      app  待初始化指针。
 * @param      argc 命令行参数个数。
 * @param      argv 命令行参数数组。
 * @note       必须先初始化 XCoreApplication 基类再套用本类虚表，本函数内部
 *             完成该顺序；释放时用 XClassDeinit。
 */
void XGuiApplication_init(XGuiApplication* app, int argc, char** argv);

/** @brief 通过 XClass 虚表释放 XGuiApplication 资源（栈/外部存储对象使用）。 */
/** @brief 删除堆上的 XGuiApplication 对象。 */

/* ==================== 应用元信息（对标 QGuiApplication） ==================== */

/**
 * @brief      设置应用显示名（对标 QGuiApplication::setApplicationDisplayName）。
 * @param      name UTF-8 显示名；可为 NULL（清空）。
 */
void XGuiApplication_setApplicationDisplayName(const XString* name);

/**
 * @brief      设置应用显示名（UTF-8 兼容重载，转发主版本）。
 * @param      name UTF-8 显示名；可为 NULL（清空）。
 */
void XGuiApplication_setApplicationDisplayName_2(const char* name);

/**
 * @brief      获取应用显示名（对标 QGuiApplication::applicationDisplayName）。
 * @return     内部借用指针；未设置时返回 NULL。
 */
const XString* XGuiApplication_applicationDisplayName(void);

/**
 * @brief      设置桌面文件名（对标 QGuiApplication::setDesktopFileName）。
 * @param      name UTF-8 文件名（可带 .desktop 后缀）；可为 NULL。
 */
void XGuiApplication_setDesktopFileName(const XString* name);

/**
 * @brief      设置桌面文件名（UTF-8 兼容重载，转发主版本）。
 * @param      name UTF-8 文件名（可带 .desktop 后缀）；可为 NULL。
 */
void XGuiApplication_setDesktopFileName_2(const char* name);

/**
 * @brief      获取桌面文件名（对标 QGuiApplication::desktopFileName）。
 * @return     内部借用指针；未设置时返回 NULL。
 */
const XString* XGuiApplication_desktopFileName(void);

/**
 * @brief      获取平台名（对标 QGuiApplication::platformName）。
 * @return     内部借用指针；恒为 "xiniyue-embedded"。
 */
const XString* XGuiApplication_platformName(void);

/**
 * @brief      设置应用徽标数（对标 QGuiApplication::setBadgeNumber）。
 * @param      number 徽标数；0 表示清除徽标。
 */
void XGuiApplication_setBadgeNumber(int64_t number);

/**
 * @brief      获取应用徽标数（对标 QGuiApplication::badgeNumber）。
 * @return     徽标数。
 */
int64_t XGuiApplication_badgeNumber(void);

/* ==================== 窗口注册表（对标 QGuiApplication::allWindows 等） ==================== */

/**
 * @brief      返回全部已登记窗口（对标 QGuiApplication::allWindows）。
 * @note       含子窗口；顺序按登记时间。
 * @return     新建的 XVector（元素为 XWindow* 借用指针），调用方用
 *             XClassDelete 释放；无窗口时返回空列表。
 */
XVector* XGuiApplication_allWindows(void);

/**
 * @brief      返回全部顶层窗口（对标 QGuiApplication::topLevelWindows）。
 * @details    过滤无父窗口的登记窗口（XWindow_parent 无结果）。
 * @return     新建的 XVector（元素为 XWindow* 借用指针），调用方释放。
 */
XVector* XGuiApplication_topLevelWindows(void);

/**
 * @brief      返回指定点所在的顶层窗口（对标 QGuiApplication::topLevelAt）。
 * @details    按登记逆序查找包含该点的顶层窗口（后登记的视为更上层），
 *             优先可见窗口；不可见窗口查到也返回（勿释放）。
 * @param      pos 全局坐标点。
 * @return     顶层窗口借用指针；无匹配返回 NULL。
 */
XWindow* XGuiApplication_topLevelAt(const XPoint* pos);

/**
 * @brief      平台/测试接入钩子：登记窗口（对标 QGuiApplication 内部 addWindow）。
 * @details    幂等：同一窗口重复登记是 no-op。窗口销毁前调用方必须
 *             调用 XGuiApplication_removeWindow，否则出现悬挂借用指针。
 * @param      win 目标窗口；可为 NULL。
 */
void XGuiApplication_addWindow(XWindow* win);

/** @brief 将注册表中的借用窗口指针原子替换为新对象（移动语义使用）。 */
bool XGuiApplication_replaceWindow(XWindow* oldWindow, XWindow* newWindow);

/**
 * @brief      平台/测试接入钩子：注销窗口（对标 QGuiApplication 内部 removeWindow）。
 * @details    移除最后一个顶层窗口时发射 lastWindowClosed；若
 *             quitOnLastWindowClosed 为 true，再请求退出事件循环。
 * @param      win 目标窗口；可为 NULL。
 */
void XGuiApplication_removeWindow(XWindow* win);

/**
 * @brief      顶层可见性收敛后的 lastWindowClosed→退出策略检查（共享单点）。
 * @details    对标 Qt QGuiApplicationPrivate::emitLastWindowClosed 的调用
 *             时机——不只窗口注销（removeWindow），顶层**隐藏**
 *             （QWindow::setVisible(false)，CSD ✕ 的 XWidget_close 即此
 *             路径）同样触发。遍历窗口注册表：无剩余可见顶层 ⇒ 发射
 *             lastWindowClosed；若 quitOnLastWindowClosed 为 true，先收
 *             敛仍阻塞的应用模态对话框再请求退出事件循环。
 */
void XGuiApplication_notifyLastWindowClosedIfLast(void);

/* ==================== 图标（对标 QGuiApplication::setWindowIcon / windowIcon） ==================== */

/**
 * @brief      设置应用窗口图标（对标 QGuiApplication::setWindowIcon）。
 * @param      icon 源图标；可为 NULL（清空）。
 */
void XGuiApplication_setWindowIcon(const XIcon* icon);

/**
 * @brief      获取应用窗口图标（对标 QGuiApplication::windowIcon）。
 * @return     新建 XIcon 堆拷贝；未设置返回 NULL，调用方用 XClassDelete
 *             释放。
 */
XIcon* XGuiApplication_windowIcon(void);

/* ==================== 焦点 / 模态（对标 QGuiApplication::focusWindow 等） ==================== */

/**
 * @brief      获取焦点窗口（对标 QGuiApplication::focusWindow）。
 * @return     借用指针；无焦点窗口返回 NULL。
 */
XWindow* XGuiApplication_focusWindow(void);

/**
 * @brief      获取焦点对象（对标 QGuiApplication::focusObject）。
 * @return     借用指针；无焦点对象返回 NULL。
 */
XObject* XGuiApplication_focusObject(void);

/**
 * @brief      获取顶层模态窗口（对标 QGuiApplication::modalWindow）。
 * @return     借用指针；无模态窗口返回 NULL。
 */
XWindow* XGuiApplication_modalWindow(void);

/**
 * @brief      平台接入钩子：设置焦点窗口与焦点对象。
 * @details    变更时依次发射 focusWindowChanged / focusObjectChanged；
 *             focusObject 可为 NULL（默认取窗口自身，与 XWindow_focusObject
 *             语义一致）。
 * @param      window 焦点窗口；可为 NULL。
 * @param      object 焦点对象；可为 NULL。
 */
void XGuiApplication_setFocusWindow(XWindow* window, XObject* object);

/**
 * @brief      窗口销毁时转移焦点登记（内部收口，destroy 时机专用）。
 * @details    对标 Qt 6.8.3 QWindowPrivate::destroy()（qwindow.cpp:2112
 *             `focus_window = q->parent()`）：裸赋值、不发射
 *             focusWindowChanged——destroy 可处于半拆状态（平台窗已拆、
 *             桥接窗 deleteLater 待兑现），信号槽重入即崩。仅当 win
 *             恰为当前焦点窗口时转移给 fallback（通常取父窗，无父为
 *             NULL），焦点对象同步随之。
 * @param      win 正在销毁的窗口。
 * @param      fallback 焦点转移目标；可为 NULL。
 */
void XGuiApplication_transferFocusWindowForDestroy(XWindow* win,
                                                   XWindow* fallback);

/**
 * @brief      设置焦点对象（对标 QGuiApplication::focusObjectChanged）。
 * @details    控件级焦点变化经此收口（XApplication_setFocusWidget 调
 *             用）：变更时发射 focusObjectChanged 并联动平台输入上下文
 *             setFocusObject 的 IME 链——虚拟键盘 hints/包围文本查询的
 *             焦点控件事实源。此前只有窗口级桥（object 缺省=窗口自身），
 *             控件级 hints 永远到不了输入上下文。
 * @param      object 焦点对象（通常为持焦控件）；可为 NULL。
 */
void XGuiApplication_setFocusObject(XObject* object);

/**
 * @brief      平台接入钩子：设置顶层模态窗口。
 * @param      window 模态窗口；NULL 清除。
 */
void XGuiApplication_setModalWindow(XWindow* window);

/* ==================== 屏幕（对标 QGuiApplication::primaryScreen / screens 等） ==================== */

/**
 * @brief      获取主屏幕（对标 QGuiApplication::primaryScreen）。
 * @return     借用指针；未设置返回 NULL。
 */
XScreen* XGuiApplication_primaryScreen(void);

/**
 * @brief      获取全部注册屏幕（对标 QGuiApplication::screens）。
 * @return     新建的 XVector（元素为 XScreen* 借用指针），调用方释放。
 */
XVector* XGuiApplication_screens(void);

/**
 * @brief      返回包含指定点的屏幕（对标 QGuiApplication::screenAt）。
 * @param      pos 全局坐标点；可为 NULL。
 * @return     借用指针；无匹配返回 NULL。
 */
XScreen* XGuiApplication_screenAt(const XPoint* pos);

/**
 * @brief      获取应用设备像素比（对标 QGuiApplication::devicePixelRatio）。
 * @details    返回当前所有屏幕 devicePixelRatio 的最大值；未登记屏幕时返回 1.0。
 * @return     应用 devicePixelRatio。
 */
float XGuiApplication_devicePixelRatio(void);

/**
 * @brief      平台接入钩子：登记屏幕并发射 screenAdded（对标 QGuiApplication::screenAdded）。
 * @details    内部调用 XScreen_register 保持与 XScreen 注册表一致。屏幕
 *             所有权归平台层（本入口只登记借用）；返回 false 时未登记，
 *             调用方必须回收 screen（delete），否则泄漏。
 * @param      screen 目标屏幕；可为 NULL。
 * @return     已登记并发射信号返回 true；无应用单例/注册表分配失败/
 *             screen 为 NULL 返回 false。
 */
bool XGuiApplication_screenAdded(XScreen* screen);

/**
 * @brief      平台接入钩子：注销屏幕并发射 screenRemoved。
 * @param      screen 目标屏幕；可为 NULL。
 */
void XGuiApplication_screenRemoved(XScreen* screen);

/**
 * @brief      平台接入钩子：设置主屏幕并发射 primaryScreenChanged。
 * @param      screen 目标屏幕；可为 NULL（清空主屏）。
 */
void XGuiApplication_setPrimaryScreen(XScreen* screen);

/* ==================== 光标覆盖栈（对标 QGuiApplication::overrideCursor 等） ==================== */

/**
 * @brief      获取当前覆盖光标（对标 QGuiApplication::overrideCursor）。
 * @return     栈顶借用指针（勿释放）；栈空返回 NULL。
 */
XCursor* XGuiApplication_overrideCursor(void);

/**
 * @brief      压入覆盖光标（对标 QGuiApplication::setOverrideCursor）。
 * @details    深拷贝入栈；恢复顺序与入栈相反。
 * @param      cursor 源光标；可为 NULL（等价入栈默认箭头）。
 */
void XGuiApplication_setOverrideCursor(const XCursor* cursor);

/**
 * @brief      替换栈顶覆盖光标（对标 QGuiApplication::changeOverrideCursor）。
 * @details    栈非空时替换栈顶；栈空时等价 setOverrideCursor。
 * @param      cursor 源光标；可为 NULL。
 */
void XGuiApplication_changeOverrideCursor(const XCursor* cursor);

/**
 * @brief      弹出覆盖光标（对标 QGuiApplication::restoreOverrideCursor）。
 * @details    栈空时 no-op。
 */
void XGuiApplication_restoreOverrideCursor(void);

/* ==================== 字体 / 调色板（对标 QGuiApplication::font / palette） ==================== */

/**
 * @brief      设置应用字体（对标 QGuiApplication::setFont）。
 * @details    深拷贝保存并发射已弃用的 fontChanged 信号。
 * @param      font 源字体；可为 NULL（清空）。
 */
void XGuiApplication_setFont(const XFont* font);

/**
 * @brief      获取应用字体（对标 QGuiApplication::font）。
 * @return     新建 XFont 堆拷贝；未设置返回 NULL，调用方用 XClassDelete
 *             释放。
 */
XFont* XGuiApplication_font(void);

#if XPALETTE_ON
/**
 * @brief      设置应用调色板（对标 QGuiApplication::setPalette）。
 * @details    值拷贝保存并发射已弃用的 paletteChanged 信号，同时向全部
 *             顶层控件广播 ApplicationPaletteChange 并触发重绘（对标
 *             QApplicationPrivate::handlePaletteChanged 传播）。本次或
 *             此前任意一次调用（含 NULL 重置）都会置位显式调色板标志
 *             （对标 Qt::AA_SetPalette）：此后系统颜色方案（theme）变化
 *             不再覆盖用户调色板，直到进程结束。
 * @param      palette 源调色板；可为 NULL（显式重置为默认浅色主题，
 *             同样冻结联动）。
 */
void XGuiApplication_setPalette(const XPalette* palette);

/**
 * @brief      获取应用调色板（对标 QGuiApplication::palette）。
 * @return     调色板值副本。
 */
XPalette XGuiApplication_palette(void);

/**
 * @brief      开关「调色板随颜色方案联动」（XGui 扩展守卫，对标
 *             Qt 6.5 StandardPalette 深浅跟随语义 + AA_SetPalette 守卫）。
 * @details    默认开启：系统颜色方案（XStyleHints colorScheme）深浅翻转时
 *             应用调色板自动切到内置深色/浅色标准组。关闭适用于嵌入主题
 *             自管理场景（theme 深浅不再触碰调色板）。重新开启且用户未
 *             显式 setPalette 过时，立即按当前方案对齐一次；显式
 *             setPalette 置位的标志不受本开关影响（联动开启也不会覆盖
 *             用户调色板，两道守卫取交集）。
 * @param      on true 开启联动（默认），false 关闭。
 */
void XGuiApplication_setPaletteColorSchemeFollowEnabled(bool on);

/**
 * @brief      查询「调色板随颜色方案联动」开关（默认 true）。
 * @return     联动开启返回 true。
 */
bool XGuiApplication_paletteColorSchemeFollowEnabled(void);
#endif /* XPALETTE_ON */

/* ==================== 输入状态（对标 QGuiApplication::keyboardModifiers 等） ==================== */

/**
 * @brief      获取当前键盘修饰键（对标 QGuiApplication::keyboardModifiers）。
 * @details    GUI 应用实例存在时读应用对象字段（VXGuiApplication_notify
 *             在鼠标/键盘事件派发时更新，同 Qt QGuiApplicationPrivate 的
 *             modifier 状态）；纯 XCoreApplication 宿主没有该字段 ⇒ 回退到
 *             进程级缓存（由 setKeyboardModifiers 写入，保证无 GUI 应用
 *             的宿主/回归也能表达修饰键状态）。
 * @return     修饰键位掩码。
 */
XKeyboardModifiers XGuiApplication_keyboardModifiers(void);

/**
 * @brief      查询键盘修饰键（对标 QGuiApplication::queryKeyboardModifiers）。
 * @details    经 XPlatformIntegration 查询原生输入设备的即时状态；无原生
 *             后端或后端不可用时回退到最后一个已派发事件的程序化状态
 *             （无 GUI 应用时回退到进程级缓存，见 keyboardModifiers）。
 * @return     修饰键位掩码。
 */
XKeyboardModifiers XGuiApplication_queryKeyboardModifiers(void);

/**
 * @brief      设置键盘修饰键（平台注入接口，无对应 Qt 公开 setter）。
 * @details    有 GUI 应用实例时写应用对象字段，同时写进程级缓存（无 GUI
 *             应用的宿主由缓存承载）；非平台注入场景也可作为回归/测试的
 *             状态注入点（Qt 无对应公开 setter）。
 * @param      modifiers 修饰键位掩码。
 */
void XGuiApplication_setKeyboardModifiers(XKeyboardModifiers modifiers);

/**
 * @brief      获取当前按下的鼠标键（对标 QGuiApplication::mouseButtons）。
 * @return     鼠标键位掩码。
 */
XMouseButton XGuiApplication_mouseButtons(void);

/**
 * @brief      设置当前按下的鼠标键（平台注入接口）。
 * @param      buttons 鼠标键位掩码。
 */
void XGuiApplication_setMouseButtons(XMouseButton buttons);

/* ==================== 布局方向（对标 QGuiApplication::layoutDirection 等） ==================== */

/**
 * @brief      设置布局方向（对标 QGuiApplication::setLayoutDirection）。
 * @details    Auto 不作为可观察的布局结果保存；它会按平台输入上下文的当前
 *             语言解析为有效 LTR/RTL，并且仅在有效方向变化时发射信号。
 * @param      direction 目标方向。
 */
void XGuiApplication_setLayoutDirection(XGuiLayoutDirection direction);

/**
 * @brief      通知平台输入方向已改变。
 * @details    仅由 XPlatformInputContext 等平台抽象层调用。当应用请求方向为
 *             Auto 时，重新解析有效 LTR/RTL，并且仅在有效方向变化时发射
 *             layoutDirectionChanged；显式 LTR/RTL 请求不会受此通知影响。
 *             应用业务代码不应直接调用本函数。
 */
void XGuiApplication_notifyPlatformInputDirectionChanged(void);

/**
 * @brief      获取布局方向（对标 QGuiApplication::layoutDirection）。
 * @return     当前有效方向，恒为 LeftToRight 或 RightToLeft。
 */
XGuiLayoutDirection XGuiApplication_layoutDirection(void);

/** @brief 是否从右到左（对标 isRightToLeft）。 */
bool XGuiApplication_isRightToLeft(void);

/** @brief 是否从左到右（对标 isLeftToRight）。 */
bool XGuiApplication_isLeftToRight(void);

/* ==================== 平台区域设置（对标 QLocale::setDefault / LocaleChange 注入态） ==================== */

/**
 * @brief      设置平台区域设置名（平台注入接口；对标 Qt 内部
 *             QGuiApplicationPrivate 对 QLocale::setDefault 的同步）。
 * @details    XGui 未建立 XLocale 类型，区域设置沿用控件层的 BCP 47 /
 *             POSIX 名称字符串约定（见 XWidget_setLocale 注释）。落位
 *             后当请求方向为 Auto 时按新区域重解析有效布局方向
 *             （RTL 语言族 ar/he/fa/ur 等识别为 RTL；值变化时内部发射
 *             layoutDirectionChanged），显式 LTR/RTL 请求不受影响。
 *             localeUtf8 为 NULL/空串表示清除（回到未知，Auto 解析退回
 *             平台输入上下文）。
 * @param      localeUtf8 区域设置名（UTF-8）；可为 NULL。超长截断。
 */
void XGuiApplication_setPlatformLocaleUtf8(const char* localeUtf8);

/**
 * @brief      查询平台区域设置名（WSI handleLocaleChange 注入态）。
 * @return     内部缓冲借用指针；未注入或已清除时返回空串（非 NULL），
 *             入参非法（无应用实例）返回 NULL。
 */
const char* XGuiApplication_platformLocaleUtf8(void);

/* ==================== 样式提示 / 剪贴板 / 输入法（对标 QGuiApplication 单例访问器） ==================== */

/**
 * @brief      获取样式提示单例（对标 QGuiApplication::styleHints）。
 * @return     内部单例借用指针；XSTYLEHINTS_ON=0 时返回 NULL，本对象由
 *             XGuiApplication 拥有并可随应用销毁。
 */
XStyleHints* XGuiApplication_styleHints(void);

/**
 * @brief      获取剪贴板单例（对标 QGuiApplication::clipboard）。
 * @return     内部单例借用指针；XCLIPBOARD_ON=0 时返回 NULL，本对象由
 *             XGuiApplication 拥有并可随应用销毁。
 */
XClipboard* XGuiApplication_clipboard(void);

/**
 * @brief      获取输入法对象（对标 QGuiApplication::inputMethod；惰性单例）。
 * @details    首次调用创建 XInputMethod 并与集成层输入上下文双向绑定；
 *             网络层转发经 XPlatformInputContext 承载。
 * @return     XInputMethod* 借用指针；未初始化或 XINPUTMETHOD_ON=0 返回 NULL。
 */
XInputMethod* XGuiApplication_inputMethod(void);

/**
 * @brief      获取虚拟键盘默认面板单例（XGui 扩展；惰性单例）。
 * @details    首次调用创建 XVirtualKeyboard 顶层面板（parent=NULL；autoPopup
 *             守护随构造启动，显隐经面板 popup/closePopup，守护轮询焦点
 *             跟随不变——编辑控件零绑定，键盘不持有编辑控件引用）。
 *             多视图共享同一面板实例；对象由 XGuiApplication 拥有并随
 *             应用析构释放。设计对应：apiMapping#12 的默认面板单例。
 *             门控：XVIRTUALKEYBOARD_ON（框架核心实现员已注册于
 *             XGuiConfig.h，级联 !XKEYBOARD_ON||!XINPUTMETHOD_ON||
 *             !XPLATFORMINPUTCTX_ON 压 0）。
 *             TODO(parallel)：面板内 engine/context 接线与总开关消费
 *             （守护停弹/已弹层收起）归键盘面板实现员——本访问器只负责
 *             生命周期与创建。
 * @return     XVirtualKeyboard* 借用指针；XVIRTUALKEYBOARD_ON=0 或未初始化应用
 *             返回 NULL。
 */
XVirtualKeyboard* XGuiApplication_virtualKeyboard(void);

/**
 * @brief      探查虚拟键盘默认面板单例（不创建；XGui 扩展）。
 * @details    与 virtualKeyboard() 同一实例，区别仅在缺席语义：单例尚未
 *             惰性创建时返回 NULL 而非触发创建——适用于「面板在场才需要
 *             处理」的旁路场景（宿主 chrome 重排收尾对已弹出面板同步
 *             抬层先例），避免无键盘会话被查询行为副作用创建面板与守护
 *             轮询。弹层状态查询用 XVirtualKeyboard_popupVisible。
 * @return     XVirtualKeyboard* 借用指针；单例缺席（未创建）、
 *             XVIRTUALKEYBOARD_ON=0 或未初始化应用返回 NULL。
 */
XVirtualKeyboard* XGuiApplication_virtualKeyboardPeek(void);

/**
 * @brief      设置虚拟键盘总开关（XGui 扩展；Qt 无直接等价物，diverge）。
 * @details    默认 true。置 false 的生效契约由消费方接线：键盘守护停止
 *             自动弹出、已弹出面板收起、engine 吞掉虚键、commitRequested
 *             无人消费。开关状态为进程级单一事实源，存储于应用实例。
 *             TODO(parallel)：XVirtualKeyboardSettings_setKeyboardEnabled
 *             （框架核心实现员，设计 apiMapping#7）应委托/同步本开关；
 *             守护与收层消费接线归键盘面板实现员。
 * @param      on true 开启（默认），false 关闭。
 */
void XGuiApplication_setVirtualKeyboardEnabled(bool on);

/**
 * @brief      查询虚拟键盘总开关（默认 true）。
 * @return     开关生效值；未初始化应用返回 true（缺省开放）。
 */
bool XGuiApplication_virtualKeyboardEnabled(void);

/**
 * @brief      按下位置驱动虚拟键盘通知（XGui 扩展；XWidget PRESS 汇聚点
 *             转发钩子，标准触摸 UX）。
 * @details    XWidget_dispatchPointerEvent 命中测试后对指针 PRESS 调用，
 *             本函数转发到 XGuiApplication_virtualKeyboard() 默认面板单
 *             例的 XVirtualKeyboard_notifyPress（判据/契约见该函数：命中
 *             受支持编辑框→弹出/重绑，非编辑区域→收起，键盘自身按键不
 *             受影响）。转发门控：XVIRTUALKEYBOARD_DESKTOP_ON=0 时空实
 *             现（非桌面形态无自动弹收，与守护同停）；默认面板单例缺席
 *             （XVIRTUALKEYBOARD_ON=0 级联压 0，或应用未初始化）经
 *             virtualKeyboard() 返回 NULL 自然落空。XWidget 核心经本转
 *             发保持对键盘类型零依赖。
 * @param      hit 指针 PRESS 命中的控件（childAt 结果，借用）；可为 NULL
 *             （按非编辑区域处理）。
 * @return     无返回值。
 */
void XGuiApplication_virtualKeyboardNotifyPress(XWidget* hit);

/**
 * @brief      物理按键转发到虚拟键盘（XGui 扩展；按键转化层入口）。
 * @details    分派入口（XWidget_dispatchKeyEvent，对标 Qt 输入法拦截按
 *             键语义）在按键进焦点控件之前调用：默认面板单例弹出且组
 *             串中时——数字 1..9 选对应编号候选、字母/空格/退格/回车
 *             进组串链（与点按屏幕键同路径）；未消费（英文态打字/面板
 *             未弹/单例缺席）返回 false 放行，按键照常进焦点控件。转
 *             发门控：XVIRTUALKEYBOARD_DESKTOP_ON=0 恒 false（非桌面
 *             形态无转化层）；XVIRTUALKEYBOARD_ON=0 级联压 0。
 * @param      key 键值（XKey_*）。
 * @param      modifiers 修饰键。
 * @return     按键已被键盘转化层消费返回 true（分派终止）；放行 false。
 */
bool XGuiApplication_virtualKeyboardNotifyKey(int key,
                                              XKeyboardModifiers modifiers);

/* ==================== 平台原生快捷键（全局快捷键） ==================== */

/**
 * @brief      在平台层抓取一个全局快捷键组合（X11 XGrabKey /
 *             Win32 RegisterHotKey）。
 * @details    [台账 §B12 2026-11-15] Qt 的 QShortcut/QWidget::grabShortcut
 *             只做**进程内**登记，真正的「应用失焦时仍触发」需要平台
 *             插件配合。本组入口即框架的平台侧：把「修饰位 + 键码」交给
 *             XPlatformNativeWindow_grabShortcut，抓键事件回到窗口事件泵
 *             后仍走标准按键派发链（XShortcut_match_2 →
 *             XShortcut_activate_2）。
 *
 *             失败语义：平台不具备抓键能力（未连接窗口系统 / 嵌入式 /
 *             未检出 X11 头）或组合已被别的客户端抓走 ⇒ 返回 **false**，
 *             调用方（XShortcut_setGlobal）据此退回进程内匹配，不崩、
 *             不抢已注册组合。
 * @param      key 公共键码（XKey 枚举；0 无效）。
 * @param      modifiers 修饰位掩码（XKeyboardModifiers 域）。
 * @param      nativeWindow 归属原生窗口借用指针；可为 NULL（平台缺省）。
 * @return     true 抓键成功；false 冲突或平台不支持。
 */
bool XGuiApplication_grabShortcut(int key, XKeyboardModifiers modifiers,
                                  void* nativeWindow);

/**
 * @brief      释放平台层全局快捷键抓取（与 grabShortcut 成对）。
 * @param      key 公共键码。
 * @param      modifiers 修饰位掩码。
 * @param      nativeWindow 归属原生窗口借用指针；可为 NULL。
 * @return     true 已释放（含幂等情形）；false 入参非法或平台不支持。
 */
bool XGuiApplication_releaseShortcut(int key, XKeyboardModifiers modifiers,
                                     void* nativeWindow);

/**
 * @brief      设置平台层全局快捷键的启用位（对标
 *             QShortcutMap::setShortcutEnabled 的平台侧）。
 * @param      key 公共键码。
 * @param      modifiers 修饰位掩码。
 * @param      enabled true 启用派发，false 静默（抓取保留）。
 * @return     true 已更新；false 该组合未抓取或平台不支持。
 */
bool XGuiApplication_setShortcutEnabled(int key,
                                        XKeyboardModifiers modifiers,
                                        bool enabled);

/**
 * @brief      启动系统级改尺寸会话（对标 QWindow::startSystemResize 的
 *             平台落地，qwindow.cpp:1170-1189）。
 * @details    转发 XPlatformNativeWindow_startSystemResize：X11 发
 *             `_NET_WM_MOVERESIZE` ClientMessage、Win32 走
 *             `WM_SYSCOMMAND`+`SC_SIZE`。边缘合法性（单边或两条直角邻边）
 *             由平台层校验。
 * @param      window 目标窗口借用指针；可为 NULL（返回 false）。
 * @param      edges 边缘组合（XWindowEdges 位，uint32_t 承载以避开
 *             平台契约头的枚举依赖）。
 * @return     true 已发起平台会话；false 入参非法/窗口未建/平台不支持。
 */
bool XGuiApplication_startSystemResize(XWindow* window, uint32_t edges);

/* ==================== 平台接口（对标 QGuiApplication::platformNativeInterface 等） ==================== */

/**
 * @brief      获取平台原生接口（对标 QGuiApplication::platformNativeInterface）。
 * @details    转发集成层内建的 XPlatformNativeInterface；资源表/窗口属性
 *             均可用（见 XPlatformNativeInterface.h）。
 * @return     XPlatformNativeInterface* 借用指针；未初始化或平台开关关闭返回 NULL。
 */
XPlatformNativeInterface* XGuiApplication_platformNativeInterface(void);

/**
 * @brief      按名称解析平台函数指针（对标 QGuiApplication::platformFunction）。
 * @param      functionName UTF-8 函数名；可为 NULL。
 * @return     已注册函数指针；未注册或平台接口不可用时返回 NULL。
 */
void* XGuiApplication_platformFunction(const char* functionName);


/* ==================== 应用程序属性（GUI 语义接线，对标 QGuiApplication::setAttribute / testAttribute） ==================== */

/**
 * @brief      设置应用程序属性（GUI 层包装，对标 QGuiApplication::
 *             setAttribute）。
 * @details    除落位基类 XBitArray 外，对 GUI 语义属性做即时转发：
 *             AA_SynthesizeMouseForUnhandledTouchEvents(false) 关闭
 *             touch→mouse 仿真、(true) 开启（转发到框架开关
 *             XWidget_setTouchMouseSynthesisEnabled）。
 * @param      attribute 属性枚举（XCoreApplicationAttribute）。
 * @param      on true 开启，false 关闭。
 */
void XGuiApplication_setAttribute(XCoreApplicationAttribute attribute, bool on);

/**
 * @brief      查询应用程序属性（GUI 层包装，对标 QGuiApplication::
 *             testAttribute）。
 * @details    AA_SynthesizeMouseForUnhandledTouchEvents 未被显式设置时按
 *             Qt 6 默认值返回 true（默认开）；显式设置后返回落位位值。
 * @param      attribute 属性枚举（XCoreApplicationAttribute）。
 * @return     属性生效值。
 */
bool XGuiApplication_testAttribute(XCoreApplicationAttribute attribute);


/* ==================== 桌面设置 / 退出策略（对标 QGuiApplication） ==================== */

/**
 * @brief      设置是否感知桌面设置（对标 QGuiApplication::setDesktopSettingsAware）。
 * @param      on 布尔值。
 */
void XGuiApplication_setDesktopSettingsAware(bool on);

/**
 * @brief      查询是否感知桌面设置（对标 QGuiApplication::desktopSettingsAware）。
 * @return     布尔值。
 */
bool XGuiApplication_desktopSettingsAware(void);

/**
 * @brief      设置最后窗口关闭时是否退出（对标 QGuiApplication::setQuitOnLastWindowClosed）。
 * @param      quit 布尔值。
 */
void XGuiApplication_setQuitOnLastWindowClosed(bool quit);

/**
 * @brief      查询最后窗口关闭时是否退出（对标 QGuiApplication::quitOnLastWindowClosed）。
 * @return     布尔值。
 */
bool XGuiApplication_quitOnLastWindowClosed(void);

/* ==================== 应用状态 / DPI 策略（对标 QGuiApplication） ==================== */

/**
 * @brief      设置应用状态（平台注入接口；对标 Qt 内部 setApplicationState）。
 * @details    变更时发射 applicationStateChanged。
 * @param      state 目标状态。
 */
void XGuiApplication_setApplicationState(XGuiApplicationState state);

/**
 * @brief      获取应用状态（对标 QGuiApplication::applicationState）。
 * @return     当前状态。
 */
XGuiApplicationState XGuiApplication_applicationState(void);

/**
 * @brief      设置高分屏缩放因子取整策略（对标
 *             QGuiApplication::setHighDpiScaleFactorRoundingPolicy）。
 * @param      policy 目标策略。
 */
void XGuiApplication_setHighDpiScaleFactorRoundingPolicy(XGuiDpiRoundingPolicy policy);

/**
 * @brief      获取高分屏缩放因子取整策略（对标
 *             QGuiApplication::highDpiScaleFactorRoundingPolicy）。
 * @return     当前策略。
 */
XGuiDpiRoundingPolicy XGuiApplication_highDpiScaleFactorRoundingPolicy(void);

/**
 * @brief      对窗口 dpr 应用当前取整策略并钳下限 1（对标
 *             QHighDpiScaling::roundScaleFactor，qhighdpiscaling.cpp:329-367）。
 * @details    **全库单源**：公共层 XBackingStore（xbs_backingStoreDpr 的
 *             策略步）与 Drive 平台 present 1:1 闸（posix
 *             XPlatformNativeWindow_posix.c、win32 XPlatformBackingStore_win32.c /
 *             XPlatformNativeWindow_win32.c）共用本函数，保证「策略把 >1
 *             因子收整到 1（Floor/RoundPreferFloor × 分数 dpr）时」公共层
 *             与平台闸同判逻辑缓冲——B-3 收口（2026-11-14），不得在消费侧
 *             自写策略分支。
 *             下限钳 1 对**全部策略**生效（Qt :358-367：PassThrough/Unset
 *             在 switch 内仅 break、钳 1 位于 switch 之后，Qt 的
 *             PassThrough(0.5)=1.0）——[2026-11-14 复核修订] 对齐 Qt，
 *             旧实现透传分支提前 return 不钳系继承 XBackingStore.c 静态
 *             私有的既有偏差；现有调用点全为 >1 闸判、逐位零变化。
 * @param      dpr 原始设备像素比。**非有限值不在钳内**（NaN 比较恒假、
 *             Inf 经策略分支原样传播）——本函数本体纯策略（Qt 同款分层，
 *             qhighdpiscaling.cpp:495/:628 由调用方 qIsFinite 前置），
 *             **闸式消费方必须自带 isfinite 前置**（三处 present 闸与
 *             公共层 xbs_backingStoreDpr 的 isfinite/≤1 短路同式，否则
 *             Inf 被透传成
 *             >1 误判物理、公共层判逻辑）。
 * @return     策略取整并钳下限 1 后的因子（有限输入恒 ≥1；非有限输入
 *             不受钳约束）。
 */
float XGuiApplication_roundScaleFactor(float dpr);

/**
 * @brief      查询 DPR 渲染层是否启用（进程级，env 单读缓存）。
 * @details    启用（缺省）时高 dpr 平台的后备缓冲=物理像素（逻辑×dpr），
 *             painter 末端折入 scale(dpr) 基础变换、字形按设备像素光栅化、
 *             present 1:1——对标 Qt 6.8 的 QBackingStore devicePixelRatio
 *             模型（qbackingstore.cpp resize/beginPaint/flush ×factor）。
 *             env XGUI_DPR_RENDER 精确 "0" 关闭：回到「逻辑缓冲 + 平台
 *             present 放大」旧链（bisect 用；开关为单源，XBackingStore/
 *             XWidget/win32/posix/Android 五处共用本函数判定，不得各自
 *             读 env）。dpr<=1 平台两种模式逐位等值。
 * @return     true=物理分辨率渲染；false=旧逻辑缓冲链。
 */
bool XGuiApplication_highDpiRenderingEnabled(void);

/* ==================== 事件循环 / 通知（对标 QGuiApplication::exec / notify） ==================== */

/** @brief 复用 XCoreApplication 的事件循环 API，不重复声明转发函数。 */
#define XGuiApplication_exec XCoreApplication_exec
#define XGuiApplication_quit XCoreApplication_quit

/** @brief 复用 XCoreApplication 的通知入口。 */
#define XGuiApplication_notify XCoreApplication_notify_base

/* ==================== 事件发送/投递（直接复用 XCoreApplication） ==================== */

#define XGuiApplication_sendEvent XCoreApplication_sendEvent
#define XGuiApplication_postEvent XCoreApplication_postEvent
#define XGuiApplication_sendPostedEvents XCoreApplication_sendPostedEvents
#define XGuiApplication_removePostedEvents XCoreApplication_removePostedEvents
#define XGuiApplication_sendSpontaneousEvent XCoreApplication_sendSpontaneousEvent

/**
 * @brief      处理等待中的事件（对标 QCoreApplication::processEvents）。
 * @details    先泵空平台原生事件源（X11 XNextEvent / Win32 PeekMessage），
 *             再处理 XCoreApplication 公共事件队列，形成「平台注入 -> 事件
 *             分发 -> 窗口重绘（XBackingStore）-> 上屏」闭环。
 * @param      flags 处理标志位组合（XEventLoopProcessEventsFlags）。
 */
void XGuiApplication_processEvents(XEventLoopProcessEventsFlags flags);

/**
 * @brief      阻塞等待平台原生事件就绪并处理一批（对标事件分发器的
 *             processEvents(WaitForMoreEvents)）。
 * @details    X11 用 poll(XConnectionNumber)，Win32 用
 *             MsgWaitForMultipleObjects(QS_ALLINPUT)；提供给自绘窗口主循环
 *             作为「无系统事件循环」时的阻塞事件源，避免忙轮询空转 CPU。
 *             超时/无窗口系统返回 false，就绪返回 true（已泵空一批并注入
 *             窗口事件）。返回后调用方一般应立即调用 XGuiApplication_
 *             processEvents 完成重绘/上屏处理。
 * @param      maxMilliseconds 最大阻塞毫秒；0 表示只做一次立即探测，
 *             负数表示无限等待（不推荐用于 UI 主循环）。
 * @return     true 已就绪并处理平台原生事件；false 超时、被打断或平台
 *             窗口系统不可用。
 */
bool XGuiApplication_waitForEvents(int maxMilliseconds);

/* ==================== 会话（对标 QGuiApplication::isSessionRestored 等） ==================== */

/** @brief 是否从会话恢复（对标 isSessionRestored）。 */
bool XGuiApplication_isSessionRestored(void);

/** @brief 获取会话 ID（对标 sessionId）；返回内部借用指针。 */
const XString* XGuiApplication_sessionId(void);

/** @brief 获取会话键（对标 sessionKey）；返回内部借用指针。 */
const XString* XGuiApplication_sessionKey(void);

/** @brief 是否正在保存会话（对标 isSavingSession）。 */
bool XGuiApplication_isSavingSession(void);

/**
 * @brief      平台注入：设置会话恢复/保存状态（XString 主版本）。
 * @param      restored 是否从会话恢复。
 * @param      saving   是否正在保存会话。
 * @param      id       会话 ID（借用 XString*；可为 NULL）。
 * @param      key      会话键（借用 XString*；可为 NULL）。
 */
void XGuiApplication_setSessionState(bool restored, bool saving,
                                     const XString* id, const XString* key);

/**
 * @brief      平台注入：设置会话恢复/保存状态（UTF-8 兼容重载，转发主版本）。
 * @param      restored 是否从会话恢复。
 * @param      saving   是否正在保存会话。
 * @param      id       会话 ID（UTF-8；可为 NULL）。
 * @param      key      会话键（UTF-8；可为 NULL）。
 */
void XGuiApplication_setSessionState_2(bool restored, bool saving,
                                       const char* id, const char* key);

/* ==================== 同步（对标 QGuiApplication::sync） ==================== */

/**
 * @brief      同步窗口系统状态（对标 QGuiApplication::sync）。
 * @details    依次处理应用事件、调用具备 SyncState 能力的平台同步、再次
 *             处理应用事件并冲刷窗口系统事件队列，与 Qt 6.8 的 sync 顺序
 *             一致；无平台同步能力时仅完成首轮应用事件处理。
 */
void XGuiApplication_sync(void);

/* ==================== 信号（14 个，对标 QGuiApplication 全部信号） ==================== */

/** @brief 字体数据库变化信号（对标 fontDatabaseChanged）。 */
void* XGuiApplication_fontDatabaseChanged_signal(XGuiApplication* app);

/** @brief 屏幕登记信号（对标 screenAdded）。 */
void* XGuiApplication_screenAdded_signal(XGuiApplication* app, XScreen* screen);

/** @brief 屏幕注销信号（对标 screenRemoved）。 */
void* XGuiApplication_screenRemoved_signal(XGuiApplication* app, XScreen* screen);

/** @brief 主屏幕变化信号（对标 primaryScreenChanged）。 */
void* XGuiApplication_primaryScreenChanged_signal(XGuiApplication* app, XScreen* screen);

/** @brief 最后窗口关闭信号（对标 lastWindowClosed）。 */
void* XGuiApplication_lastWindowClosed_signal(XGuiApplication* app);

/** @brief 焦点对象变化信号（对标 focusObjectChanged）。 */
void* XGuiApplication_focusObjectChanged_signal(XGuiApplication* app, XObject* focusObject);

/** @brief 焦点窗口变化信号（对标 focusWindowChanged）。 */
void* XGuiApplication_focusWindowChanged_signal(XGuiApplication* app, XWindow* focusWindow);

/** @brief 应用状态变化信号（对标 applicationStateChanged）。 */
void* XGuiApplication_applicationStateChanged_signal(XGuiApplication* app, XGuiApplicationState state);

/** @brief 布局方向变化信号（对标 layoutDirectionChanged）。 */
void* XGuiApplication_layoutDirectionChanged_signal(XGuiApplication* app, XGuiLayoutDirection direction);

/** @brief 提交数据请求信号（对标 commitDataRequest；参数恒为 NULL）。 */
void* XGuiApplication_commitDataRequest_signal(XGuiApplication* app, XSessionManager* sessionManager);

/** @brief 保存状态请求信号（对标 saveStateRequest；参数恒为 NULL）。 */
void* XGuiApplication_saveStateRequest_signal(XGuiApplication* app, XSessionManager* sessionManager);

/** @brief 应用显示名变化信号（对标 applicationDisplayNameChanged）。 */
void* XGuiApplication_applicationDisplayNameChanged_signal(XGuiApplication* app);

/** @brief 调色板变化信号（对标已弃用的 paletteChanged）。 */
void* XGuiApplication_paletteChanged_signal(XGuiApplication* app, XPalette* palette);

/** @brief 字体变化信号（对标已弃用的 fontChanged）。 */
void* XGuiApplication_fontChanged_signal(XGuiApplication* app, XFont* font);

#endif /* XGUIAPPLICATION_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XGUIAPPLICATION_H */
