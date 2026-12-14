/******************************************************************************
 * @file       XWidget.h
 * @brief      XWidget 控件基类（对标 Qt 6.8 QWidget 的嵌入式 C 适配）。
 * @details    XWidget 继承 XObject，是整个控件体系的基类，提供已覆盖的
 *             Qt 6.8 QWidget 语义；未覆盖的桌面扩展通过总开关继续接入：
 *             - 控件属性（XWidgetAttribute，数值与 Qt 6.8 Qt::WidgetAttribute
 *               完全一致）与窗口标志/类型（复用 XWindowType/XWindowFlags，
 *               数值与 Qt 6.8 Qt::WindowFlags 完全一致）；
 *             - 几何体系：pos/size/rect/geometry/frameGeometry、move/resize/
 *               setGeometry/setFixedSize、normalGeometry；
 *             - 尺寸约束：minimumSize/maximumSize/baseSize/sizeIncrement/
 *               sizeHint/minimumSizeHint 与 XWidgetSizePolicy（对标 QSizePolicy，
 *               支持水平/垂直策略、控件类型、双向拉伸与 heightForWidth）；
 *             - 控件树：parentWidget/setParent/childAt/childrenRect/
 *               childrenRegion/isAncestorOf/window/窗口句柄；
 *             - 可见性与窗口状态：setVisible/show/hide/showNormal/
 *               showMinimized/showMaximized/showFullScreen、windowState、
 *               模态 windowModality、激活 activateWindow、close；窗口
 *               图标 windowIcon/setWindowIcon（顶层刷新桥接窗口、子控件
 *               沿父链回链解析）与顶层几何序列化 saveGeometry/
 *               restoreGeometry（XByteArray 文本承载）；
 *             - 可用性与焦点：setEnabled/isEnabledTo、focusPolicy/setFocus/
 *               clearFocus/hasFocus/focusWidget、focusProxy/setFocusProxy、
 *               nextInFocusChain/previousInFocusChain；
 *             - 光标/提示/调色板：cursor/setCursor/unsetCursor（光标沿
 *               父链上溯）、toolTip/setToolTip、palette/setPalette、
 *               backgroundRole/foregroundRole（沿父链上溯 + 角色变更
 *               向下传播）、font/setFont（应用默认字体回落 + 父链解析 +
 *               向子控件传播）；
 *             - 区域与位图：mask/setMask（区域版 + XBitmap 位图版）/
 *               clearMask、visibleRegion/childrenRegion（深拷贝版 +
 *               只读借用版）、setMask 变更时向父控件补画让出区域；
 *             - 绘制闭环：update/updateRect/updateRegion -> PAINT 事件 ->
 *               paintEvent 虚函数 -> XBackingStore 离屏缓冲递归合成 -> flush；
 *             - 23 个事件虚函数（对标 QWidget protected 事件处理函数）：
 *               paintEvent/resizeEvent/moveEvent/closeEvent/focusInEvent/
 *               focusOutEvent/enterEvent/leaveEvent/keyPressEvent/
 *               keyReleaseEvent/inputMethodEvent/dragEnterEvent/dragMoveEvent/
 *               dragLeaveEvent/dropEvent/mousePressEvent/mouseReleaseEvent/
 *               mouseDoubleClickEvent/mouseMoveEvent/wheelEvent/showEvent/
 *               hideEvent/changeEvent，由 XWidget_event_base 统一按事件类型
 *               分派；
 *             - 焦点遍历与显隐扩展点（对标 QWidget protected 虚函数）：
 *               focusNextPrevChild_base（子类可接管焦点遍历顺序）/
 *               setVisible（对话框/浮层类可接管显隐时机），经虚表分派；
 *             - 原生窗口句柄与 polish：nativeWindow/windowHandle/winId/
 *               effectiveWinId/ensurePolished（控件级 polish 链 +
 *               CHILD_POLISHED 通知）；
 *             - 顶层控件内嵌 XWidgetWindow（XWindow 子类，内部实现）桥接
 *               平台窗口与事件分发；子控件事件经命中测试自动换算局部坐标。
 *             本模块不依赖任何平台 API；窗口/后备存储/平台差异全部由
 *             XWindow/XBackingStore 与 Drive 后端隔离，嵌入式可用。
 * @note       本头文件的公共函数均采用“用途、参数、返回值”中文注释；
 *             新增 API 必须同步补全参数说明。当前未覆盖 Qt 的原生绘制
 *             引擎、完整复合控件焦点链和平台专用窗口扩展（焦点代理按
 *             Qt 语义提供“代理接收焦点”行为，但不重排复合控件焦点链）；
 *             显式 Tab 链（setTabOrder）与子控件 Z 序（raise/lower/
 *             stackUnder）已按 Qt 6.8 QWidget 行为对齐并通过回归；导航
 *             nextInFocusChain/previousInFocusChain 已提供查询入口；
 *             状态提示、What's This、无障碍名称/描述、窗口角色、输入法提示、
 *             样式表文本和窗口图标文本已提供存储/查询；窗口图标
 *             windowIcon/setWindowIcon 与顶层几何序列化
 *             saveGeometry/restoreGeometry 已按 Qt 6.8 对齐；mask()/setMask()/
 *             clearMask() 提供区域遮罩并作用于命中测试与绘制裁剪；
 *             visibleRegion() 提供祖先裁剪的可见区域计算；鼠标/键盘抓取
 *             grabMouse/grabKeyboard 已按同级窗口事件直投语义对齐。未以
 *             C 适配入口伪造剩余桌面扩展。
 * @note       模块总开关 XWIDGET_ON 定义于 XGuiConfig.h；置 0 时裁剪
 *             整个 XWidget 公共 API。XWidget 依赖 XWINDOW_ON；子能力
 *             XCURSOR_ON/XBACKINGSTORE_ON/XGUIAPPLICATION_ON/XAPPLICATION_ON
 *             关闭时对应接口按回退语义退化为空实现或空指针。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XWIDGET_H
#define XWIDGET_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"

/* 控件级自定义标题条开关：取值唯一权威 = XGuiConfig.h（XGUI_CUSTOM_
 * TITLEBAR_ON，窗口/装饰相关宏区）。【2026-10-31 重复宏合并】本头文件
 * 原 #ifndef 兜底已删除（位于主配置之后、从未生效）。置 0 时成员与
 * 两条公开 API 整体裁剪，XDockWidget 自有标题条 API 回归原实现。 */

#if XPAINTDEVICE_ON
#include "XPaintDevice.h"
#endif
#include "XClass.h"
#include "XObject.h"
#include "XMemory.h"
#include "XTypes.h"
#include "XGeometry.h"
#include "XEvent.h"
#include "XKeySequence.h" /* grabShortcut 族入参类型（对标 QKeySequence）。 */
#include "XString.h"
#include "XFont.h"
#if XWINDOW_ON
#include "XWindow.h"
#endif /* XWINDOW_ON */
#if XWINDOW_ON && XACCESSIBLE_ON
#include "XAccessible.h"
#endif /* XWINDOW_ON && XACCESSIBLE_ON */

#if XWINDOWEVENT_ON
#include "XWindowEvent.h"
#endif /* XWINDOWEVENT_ON */

#if XBACKINGSTORE_ON
#include "XBackingStore.h"
#endif /* XBACKINGSTORE_ON */

/* XBackingStore.h 裁剪时仍保留指针型 API 的不透明类型，避免
 * XWidget 结构体和 backingStore()/paintDevice() 声明失去类型。 */
#if !(XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON)
typedef struct XBackingStore XBackingStore;
#endif

#include "XPalette.h"
#include "XIcon.h"
#include "XCursor.h"
#if XINPUTMETHOD_ON
#include "XInputMethod.h"
#endif /* XINPUTMETHOD_ON */
/* ==================== 依赖类型前向声明（避免循环包含） ==================== */
/** @brief XApplication 前向声明；XWidget.c 内部完成焦点登记联动。 */
typedef struct XApplication XApplication;
/** @brief XImage 前向声明（paintDevice 返回值；具体 API 由 XImage.h 提供）。 */
typedef struct XImage XImage;
/** @brief XPainter 前向声明（内容缓存绘制回调；具体 API 由 XPainter.h 提供）。 */
typedef struct XPainter XPainter;
/** @brief XGraphicsEffect 前向声明（graphicsEffect/setGraphicsEffect；
 *  完整定义见 XGraphicsEffect.h，避免 XWidget/XGraphicsEffect 循环包含）。 */
typedef struct XGraphicsEffect XGraphicsEffect;
/** @brief XWidget 控件对象前向声明（XWidgetEventSlot / 虚表枚举早于完整定义）。 */
typedef struct XWidget XWidget;
/** @brief XWidgetWindow 顶层桥接窗口前向声明（XWindow 子类，内部实现）。 */
typedef struct XWidgetWindow XWidgetWindow;
/** @brief XGestureRecognizer 前向声明（手势识别器订阅列表元素；完整
 *  定义见 XGui/Gesture/XGestureRecognizer.h，XWidget 只借用不拥有）。 */
typedef struct XGestureRecognizer XGestureRecognizer;
/** @brief XAction 前向声明（actions/addAction 动作列表元素；XWidget 只借用
 *  指针、不拥有动作；完整定义见 XAction.h）。 */
typedef struct XAction XAction;
/** @brief XStyle 前向声明（style/setStyle 借用指针；完整定义见 XStyle.h）。 */
typedef struct XStyle XStyle;
/** @brief XScreen 前向声明（screen/setScreen 借用指针；完整定义见
 *  XScreen.h，避免 XWidget 头文件拉入 XImage/XPixmap 依赖链）。 */
typedef struct XScreen XScreen;
/** @brief XPixmap 前向声明（保留给后续像素图映射类 API；XWidget_grab
 *  返回 XImage，完整定义见 XPixmap.h）。 */
typedef struct XPixmap XPixmap;
/* XBitmap 前向声明（单色位图；setMask 位图重载用）由 XPixmap.h 提供
 * （`typedef struct XBitmap XBitmap;`），本头经 XIcon.h → XPixmap.h 间接
 * 引入——此处不重复声明，避免同名 typedef 重复定义。 */
/** @brief XByteArray 前向声明（saveGeometry/restoreGeometry 的承载类型；
 *  完整定义见 XByteArray.h）。 */
typedef struct XByteArray XByteArray;
/** @brief 控件按宽度计算高度的回调（对标 QWidget::heightForWidth）。 */
typedef int (*XWidgetHeightForWidthHandler)(XWidget* widget, int width,
                                            void* userData);
/** @brief XLayout 抽象布局前向声明（XLAYOUT_ON=1 时 m_layout 字段与
 *  布局 API 需要该类型；完整定义见 XLayout.h，避免 XWidget/XLayout 循环包含）。 */
#if XLAYOUT_ON
typedef struct XLayout XLayout;
#endif /* XLAYOUT_ON */

#if XWIDGET_ON

/* ==================== 尺寸上限常量（对标 Qt QWINDOWSIZE_MAX） ==================== */

/**
 * @brief 控件/布局尺寸上限（16777215 像素，与 Qt QWINDOWSIZE_MAX 一致）。
 * @details 布局系统（XLayoutItem 的最大尺寸默认值、盒式/网格的最大尺寸
 *          累加上限）与 XWidget 的 setMaximumSize 钳位共用该常量；任何
 *          尺寸值都不应超过此上限。
 */
#define XWIDGET_MAX_SIZE 16777215

/* ==================== 依赖子模块回退定义（保持裁剪后可编译） ==================== */

/** @brief 窗口标志位组合（对标 Qt::WindowFlags）。
 * @details XWINDOW_ON 打开时直接复用 XWindowFlags；XWINDOW_ON 关闭时
 *          XWidget 一并裁剪，仅留别名保证头文件语法完整。 */
typedef uint32_t XWidgetFlags;

#if !XWINDOW_ON
/** @brief 窗口类型枚举回退定义（XWINDOW_ON=0 时的最小子集，保证编译）。 */
typedef enum XWindowType
{
    XWindowType_Widget = 0x00000000, /**< Widget 类型（无窗口外壳）。 */
    XWindowType_Window = 0x00000001  /**< 普通顶层窗口。 */
} XWindowType;
#endif /* !XWINDOW_ON */

#if !XWINDOWEVENT_ON
/** @brief 焦点原因枚举回退定义（XWINDOWEVENT_ON=0 时的最小子集，保证编译）。 */
typedef enum XFocusReason
{
    XFocusReason_Mouse = 0,   /**< 鼠标点击引起的焦点变化。 */
    XFocusReason_Tab,         /**< Tab 键向前导航引起的焦点变化。 */
    XFocusReason_Backtab,     /**< 反向 Tab（Shift+Tab）导航引起的焦点变化。 */
    XFocusReason_ActiveWindow,/**< 活动窗口切换引起的焦点变化。 */
    XFocusReason_Popup,       /**< 弹出窗口切换引起的焦点变化。 */
    XFocusReason_Shortcut,    /**< 快捷键引起的焦点变化。 */
    XFocusReason_MenuBar,     /**< 菜单栏导航引起的焦点变化。 */
    XFocusReason_Other,       /**< 其他程序原因。 */
    XFocusReason_NoReason     /**< 无原因。 */
} XFocusReason;
#endif /* !XWINDOWEVENT_ON */

/* ==================== 枚举类型（对标 Qt 6.8 qnamespace.h） ==================== */

/** @brief 控件属性位集合（对标 Qt 6.8 Qt::WidgetAttribute，公开位数值一致，
 *         XGui 扩展位迁至 Qt WA_AttributeCount 之上）。
 * @details 【批5 missed#2 2026-11-06】Qt 6.8.3 qnamespace.h:416-421 已用
 *          130=WA_ContentsMarginsRespectsSafeArea、131=WA_StyleSheetTarget、
 *          132=WA_AttributeCount；原注「数值完全一致」「Qt 最大位值 129」
 *          失实——X 的三个扩展位 130/131/132 与 Qt 一一相撞，移植代码
 *          setAttribute(130..132) 会命中 X 扩展语义。扩展位迁到
 *          136/137/138（m_bits[2] 上限 191，留 133-135 空隙），
 *          AttributeCount 同步为 139。公开 0..129 位仍与 Qt 逐一对应。
 *          属性用 192 位位集（3×uint64_t）保存：位 0..63 存 m_bits[0]、
 *          64..127 存 m_bits[1]、128..191 存 m_bits[2]；属性访问统一走
 *          XWidget_setAttribute/XWidget_testAttribute，内部常量与
 *          XWidget.c 的 XWidget_attrSet/XWidget_attrTest 配套。 */
typedef struct XWidgetAttributes
{
    uint64_t m_bits[3]; /**< 位段数组；m_bits[i] 覆盖位 [i*64, i*64+63]。 */
} XWidgetAttributes;

/** @brief 控件属性（对标 Qt 6.8 Qt::WidgetAttribute）。
 * @note  仅列出对嵌入式/桌面控件有直接语义的属性；其余平台专用属性
 *        （Mac/Windows 窗口类型提示等）暂不展开，位保留。 */
typedef enum XWidgetAttribute
{
    XWidgetAttribute_Disabled                = 0,   /**< 控件被禁用（对标 WA_Disabled）。 */
    XWidgetAttribute_UnderMouse              = 1,   /**< 指针位于控件上（对标 WA_UnderMouse）。 */
    XWidgetAttribute_MouseTracking           = 2,   /**< 无需按下按键即接收鼠标移动（对标 WA_MouseTracking）。 */
    XWidgetAttribute_OpaquePaintEvent        = 4,   /**< 绘制事件完全覆盖背景（对标 WA_OpaquePaintEvent）。 */
    XWidgetAttribute_StaticContents          = 5,   /**< 内容为静态位图（对标 WA_StaticContents）。 */
    XWidgetAttribute_LaidOut                 = 7,   /**< 已按布局排布（对标 WA_LaidOut）。 */
    XWidgetAttribute_PaintOnScreen           = 8,   /**< 直接绘制到屏幕（对标 WA_PaintOnScreen）。 */
    XWidgetAttribute_NoSystemBackground      = 9,   /**< 不绘制系统背景（对标 WA_NoSystemBackground）。 */
    XWidgetAttribute_UpdatesDisabled         = 10,  /**< 更新被禁用（对标 WA_UpdatesDisabled）。 */
    XWidgetAttribute_Mapped                  = 11,  /**< 控件已映射（对标 WA_Mapped）。 */
    XWidgetAttribute_InputMethodEnabled      = 14,  /**< 输入法已启用（对标 WA_InputMethodEnabled）。 */
    XWidgetAttribute_WState_Visible          = 15,  /**< 内部：可见状态位。 */
    XWidgetAttribute_WState_Hidden           = 16,  /**< 内部：隐藏状态位。 */
    XWidgetAttribute_ForceDisabled           = 32,  /**< 强制禁用（对标 WA_ForceDisabled）。 */
    XWidgetAttribute_PendingResizeEvent      = 35,  /**< 隐藏期内容矩形变化挂起的 Resize 事件（对标
                                                *   WA_PendingResizeEvent，Qt 6.8
                                                *   qnamespace.h:303 / qwidget.cpp:7678、
                                                *   7968-7971 show 兑现）。批5 fix-verify#8：
                                                *   setContentsMargins 不可见时置位，show 时
                                                *   以 crect.size() 补派 Resize 后清位。 */
    XWidgetAttribute_SetCursor               = 38,  /**< 已设置自定义光标（对标 WA_SetCursor）。 */
    XWidgetAttribute_WindowModified          = 41,  /**< 窗口内容已修改（对标 WA_WindowModified）。 */
    XWidgetAttribute_Resized                 = 42,  /**< 内部：尺寸已变化。 */
    XWidgetAttribute_Moved                   = 43,  /**< 内部：位置已变化。 */
    XWidgetAttribute_PendingUpdate           = 44,  /**< 内部：有待处理更新。 */
    XWidgetAttribute_TransparentForMouseEvents = 51,/**< 鼠标事件穿透（对标 WA_TransparentForMouseEvents）。 */
    XWidgetAttribute_PaintUnclipped          = 52,  /**< 绘制不裁剪（对标 WA_PaintUnclipped）。 */
    XWidgetAttribute_NoMouseReplay           = 54,  /**< 弹层关闭时最近一次鼠标按下不重放
                                                *   （对标 WA_NoMouseReplay）。
                                                *   Qt 6.8 qnamespace.h:321 的
                                                *   WA_NoMouseReplay = 54（P3-22
                                                *   落位以本机 Qt 6.8.3 源码为准；
                                                *   整改台账原文记「Qt 值 19」系笔
                                                *   误——19 位在 Qt 属其它属性）。
                                                *   置位方：XMenu 在「关闭性点击落
                                                *   在 setNoReplayFor 目标矩形内」
                                                *   时给自己置位（qmenu.cpp:2902-2904
                                                *   同构）；清位方：本弹层收到下一
                                                *   次鼠标 release 时清位（Qt 由内核
                                                *   在弹层收到新鼠标事件时清除）。 */
    XWidgetAttribute_DeleteOnClose           = 55,  /**< 关闭后删除对象（对标 WA_DeleteOnClose）。 */
    XWidgetAttribute_RightToLeft             = 56,  /**< 从右到左布局（对标 WA_RightToLeft）。 */
    XWidgetAttribute_SetLayoutDirection      = 57,  /**< 已设置布局方向（对标 WA_SetLayoutDirection）。 */
    XWidgetAttribute_WState_OwnSizePolicy   = 68,  /**< 内部：尺寸策略由 setFrameStyle 等按形状接管（对标
                                                    WA_WState_OwnSizePolicy，数值与 Qt 6.8 一致）。 */
    XWidgetAttribute_ExplicitShowHide        = 69,  /**< setVisible 被显式调用过
                                                *   （对标 WA_WState_ExplicitShowHide）。
                                                *   置位后 setVisible 在"目标状态
                                                *   与当前显式状态一致"时早退，避免
                                                *   重复调用重跑整条显隐流程。 */
    XWidgetAttribute_ShowModal               = 70,  /**< 显示为模态（对标 WA_ShowModal，历史属性）。 */
    XWidgetAttribute_MouseNoMask             = 71,  /**< 带遮罩控件仍按整矩形命中（对标 WA_MouseNoMask）。
                                                *   Qt 6.8 语义：置位后该控件的遮罩不参与命中测试
                                                *   （含子控件命中），事件仍投递给控件本体。 */
    XWidgetAttribute_NoMousePropagation      = 73,  /**< 不向父传播鼠标事件（对标 WA_NoMousePropagation）。 */
    XWidgetAttribute_Hover                   = 74,  /**< 悬停时接收 paint（对标 WA_Hover）。 */
    XWidgetAttribute_QuitOnClose             = 76,  /**< 关闭时退出应用（对标 WA_QuitOnClose）。 */
    XWidgetAttribute_KeyboardFocusChange     = 77,  /**< 键盘可改变焦点（对标 WA_KeyboardFocusChange）。 */
    XWidgetAttribute_AcceptDrops             = 78,  /**< 接受拖放（对标 WA_AcceptDrops）。 */
    XWidgetAttribute_WindowPropagation       = 80,  /**< 窗口级属性传播（对标 WA_WindowPropagation）。 */
    XWidgetAttribute_AlwaysShowToolTips      = 84,  /**< 始终显示工具提示（对标 WA_AlwaysShowToolTips）。 */
    XWidgetAttribute_LayoutUsesWidgetRect    = 92,  /**< 布局使用控件矩形（对标 WA_LayoutUsesWidgetRect）。 */
    XWidgetAttribute_ShowWithoutActivating   = 98,  /**< 显示但不激活（对标 WA_ShowWithoutActivating）。 */
    XWidgetAttribute_NativeWindow            = 100, /**< 强制本地原生窗口（对标 WA_NativeWindow）。 */
    XWidgetAttribute_DontShowOnScreen        = 103, /**< 仅逻辑显示不画屏（对标 WA_DontShowOnScreen）。 */
    XWidgetAttribute_SetWindowModality       = 118, /**< 窗口模态已设置（对标 WA_SetWindowModality）。 */
    XWidgetAttribute_TranslucentBackground   = 120, /**< 半透明背景（对标 WA_TranslucentBackground）。 */
    XWidgetAttribute_AcceptTouchEvents       = 121, /**< 接受触摸事件（对标 WA_AcceptTouchEvents）。 */
    XWidgetAttribute_TabletTracking          = 129, /**< 板绘跟踪（对标 WA_TabletTracking）。 */
    XWidgetAttribute_HitEdgeBand             = 136, /**< 贴边交互件参与边缘带命中（非 Qt 对标，
                                                *   CSD 扩展）：声明后，窗口四缘改尺寸带
                                                *   内按下时装饰模块让位树派发——用于贴边
                                                *   停靠的分割条/把手类控件（未声明的内容
                                                *   区维持 WM parity 带内接管口径）。 */
    XWidgetAttribute_FocusOwnerQuiet         = 137, /**< 焦点变化免宿主补 update（非 Qt 对标，
                                                *   脏区收窄 2026-10-15）：声明本位的焦点
                                                *   代理宿主，其 paintEvent 不读 HasFocus
                                                *   态（滚区/条目视图族——焦点视觉由当前
                                                *   格高亮等子矩形路径自管），焦点迁移时
                                                *   setFocusReason 的宿主补 update 循环
                                                *   跳过它，免整件失效进顶层脏区。 */
    XWidgetAttribute_RetainSizeWhenHiddenChanged = 138, /**< 内部：retainSizeWhenHidden
                                                *   策略位本次刚翻转（对标 Qt 6.8
                                                *   QWidgetPrivate::retainSizeWhenHiddenChanged，
                                                *   qwidget.cpp:141；非 Qt 公开属性）。
                                                *   仅在 setSizePolicy 翻转 retain 位
                                                *   期间置位：令隐藏控件的 updateGeometry
                                                *   守卫（isHidden && !retain &&
                                                *   !retainChanged）放行——隐藏但保留
                                                *   尺寸语义刚变化的控件仍占布局空间，
                                                *   必须通知布局重算（qwidget.cpp:
                                                *   10379-10392 同口径），调用后即清位。 */
    /* 【批5 missed#2 2026-11-06】130/131/132 为 Qt 6.8.3 已占用位
     * （WA_ContentsMarginsRespectsSafeArea/WA_StyleSheetTarget/
     * WA_AttributeCount），保持空缺不与 X 扩展语义混淆；X 扩展位
     * 自 136 起。 */
    XWidgetAttribute_AttributeCount          = 139  /**< 属性计数（位上限；覆盖扩展位 138）。 */
} XWidgetAttribute;

/** @brief 键盘焦点策略（对标 Qt 6.8 Qt::FocusPolicy，数值一致）。 */
typedef enum XWidgetFocusPolicy
{
    XWidgetFocusPolicy_NoFocus     = 0x00, /**< 不接受焦点。 */
    XWidgetFocusPolicy_TabFocus    = 0x01, /**< Tab 键可聚焦。 */
    XWidgetFocusPolicy_ClickFocus  = 0x02, /**< 点击可聚焦。 */
    XWidgetFocusPolicy_StrongFocus = 0x0b, /**< Tab + 点击 + 方向键可聚焦。 */
    XWidgetFocusPolicy_WheelFocus  = 0x0f  /**< 强焦点 + 滚轮可聚焦。 */
} XWidgetFocusPolicy;

/** @brief 右键菜单策略（对标 Qt 6.8 Qt::ContextMenuPolicy）。 */
typedef enum XWidgetContextMenuPolicy
{
    XWidgetContextMenuPolicy_NoContextMenu   = 0, /**< 无上下文菜单。 */
    XWidgetContextMenuPolicy_DefaultContextMenu = 1, /**< 调用控件默认上下文菜单处理器。 */
    XWidgetContextMenuPolicy_ActionsContextMenu = 2, /**< 使用控件动作构造上下文菜单。 */
    XWidgetContextMenuPolicy_CustomContextMenu  = 3, /**< 发射 customContextMenuRequested。 */
    XWidgetContextMenuPolicy_PreventContextMenu = 4  /**< 禁止上下文菜单。 */
} XWidgetContextMenuPolicy;

/** @brief 布局方向（对标 Qt 6.8 Qt::LayoutDirection）。 */
typedef enum XWidgetLayoutDirection
{
    XWidgetLayoutDirection_LeftToRight = 0, /**< 从左到右。 */
    XWidgetLayoutDirection_RightToLeft = 1  /**< 从右到左。 */
} XWidgetLayoutDirection;

/** @brief 输入法提示位（对标 Qt 6.8 Qt::InputMethodHint；Qt 6.8 数值一致）。 */
typedef enum XInputMethodHint
{
    XInputMethodHint_None              = 0x0,        /**< 无提示。 */
    XInputMethodHint_HiddenText        = 0x1,        /**< 隐藏文本。 */
    XInputMethodHint_SensitiveData     = 0x2,        /**< 敏感数据。 */
    XInputMethodHint_NoAutoUppercase   = 0x4,        /**< 不自动大写。 */
    XInputMethodHint_PreferNumbers     = 0x8,        /**< 偏好数字。 */
    XInputMethodHint_PreferUppercase   = 0x10,       /**< 偏好大写。 */
    XInputMethodHint_PreferLowercase   = 0x20,       /**< 偏好小写。 */
    XInputMethodHint_NoPredictiveText  = 0x40,       /**< 不预测文本。 */
    XInputMethodHint_Date              = 0x80,       /**< 日期输入。 */
    XInputMethodHint_Time              = 0x100,      /**< 时间输入。 */
    XInputMethodHint_PreferLatin       = 0x200,      /**< 偏好拉丁。 */
    XInputMethodHint_MultiLine         = 0x400,      /**< 多行文本。 */
    XInputMethodHint_NoEditMenu        = 0x800,      /**< 无编辑菜单。 */
    XInputMethodHint_NoTextHandles     = 0x1000,     /**< 无文本手柄。 */
    XInputMethodHint_DigitsOnly        = 0x10000,    /**< 仅数字。 */
    XInputMethodHint_FormattedNumbersOnly = 0x20000, /**< 仅格式化数字。 */
    XInputMethodHint_UppercaseOnly     = 0x40000,    /**< 仅大写。 */
    XInputMethodHint_LowercaseOnly     = 0x80000,    /**< 仅小写。 */
    XInputMethodHint_DialableCharactersOnly = 0x100000, /**< 仅可拨号字符。 */
    XInputMethodHint_EmailCharactersOnly   = 0x200000, /**< 仅电子邮件字符。 */
    XInputMethodHint_UrlCharactersOnly     = 0x400000, /**< 仅 URL 字符。 */
    XInputMethodHint_LatinOnly          = 0x800000,   /**< 仅拉丁字符。 */
    XInputMethodHint_ExclusiveInputMask = 0xffff0000 /**< 排他输入掩码。 */
} XInputMethodHint;
typedef uint32_t XInputMethodHints;

/** @brief 渲染标志位组合（对标 QWidget::RenderFlags）。 */
typedef enum XWidgetRenderFlag
{
    XWidgetRenderFlag_DrawWindowBackground = 0x01, /**< 绘制窗口背景。 */
    XWidgetRenderFlag_DrawChildren         = 0x02, /**< 绘制子控件。 */
    XWidgetRenderFlag_IgnoreMask           = 0x04  /**< 忽略遮罩。 */
} XWidgetRenderFlag;
typedef uint32_t XWidgetRenderFlags;

/* ==================== 尺寸策略（对标 Qt 6.8 QSizePolicy） ==================== */

/** @brief 尺寸策略（对标 QSizePolicy::Policy，数值一致）。 */
typedef enum XWidgetSizePolicyPolicy
{
    XWidgetSizePolicy_Fixed             = 0x00, /**< 固定尺寸。 */
    XWidgetSizePolicy_Minimum           = 0x01, /**< 最小尺寸即最优。 */
    XWidgetSizePolicy_ExpandingBase     = 0x02, /**< 位值：可扩展（内部）。 */
    XWidgetSizePolicy_MinimumExpanding  = 0x03, /**< 最小且可扩展。 */
    XWidgetSizePolicy_Maximum           = 0x04, /**< 最大尺寸即最优。 */
    XWidgetSizePolicy_Preferred         = 0x05, /**< 首选尺寸。 */
    XWidgetSizePolicy_Expanding         = 0x07, /**< 可扩展。 */
    XWidgetSizePolicy_IgnoreFlag        = 0x08, /**< 位值：忽略尺寸提示（内部）。 */
    XWidgetSizePolicy_Ignored           = 0x0d  /**< 忽略尺寸提示。 */
} XWidgetSizePolicyPolicy;

/** @brief 尺寸策略控件类型位组合（对标 QSizePolicy::ControlType）。 */
typedef enum XWidgetSizePolicyControlType
{
    XWidgetSizePolicyControl_DefaultType = 0x00000001, /**< 默认类型。 */
    XWidgetSizePolicyControl_ButtonBox   = 0x00000002, /**< 按钮盒。 */
    XWidgetSizePolicyControl_CheckBox    = 0x00000004, /**< 复选框。 */
    XWidgetSizePolicyControl_ComboBox    = 0x00000008, /**< 组合框。 */
    XWidgetSizePolicyControl_Frame       = 0x00000010, /**< 框架。 */
    XWidgetSizePolicyControl_GroupBox    = 0x00000020, /**< 分组框。 */
    XWidgetSizePolicyControl_Label       = 0x00000040, /**< 标签。 */
    XWidgetSizePolicyControl_Line        = 0x00000080, /**< 线条。 */
    XWidgetSizePolicyControl_LineEdit    = 0x00000100, /**< 单行编辑框。 */
    XWidgetSizePolicyControl_PushButton  = 0x00000200, /**< 推送按钮。 */
    XWidgetSizePolicyControl_RadioButton = 0x00000400, /**< 单选按钮。 */
    XWidgetSizePolicyControl_Slider      = 0x00000800, /**< 滑块。 */
    XWidgetSizePolicyControl_SpinBox     = 0x00001000, /**< 数值框。 */
    XWidgetSizePolicyControl_TabWidget   = 0x00002000, /**< 页签控件。 */
    XWidgetSizePolicyControl_ToolButton  = 0x00004000  /**< 工具按钮。 */
} XWidgetSizePolicyControlType;
typedef uint32_t XWidgetSizePolicyControlTypes;

/**
 * @brief      尺寸策略值类型（对标 QSizePolicy）。
 * @details    与 QSizePolicy 对应字段一致：水平/垂直策略各 4 位、控件类型
 *             5 位编码、双向拉伸各 8 位、heightForWidth/widthForHeight/
 *             retainSizeWhenHidden 各 1 位。控件默认 Preferred/Preferred、
 *             DefaultType、拉伸 0。 */
typedef struct XWidgetSizePolicy
{
    uint8_t m_horizontalPolicy;     /**< 水平策略（XWidgetSizePolicyPolicy）。 */
    uint8_t m_verticalPolicy;       /**< 垂直策略（XWidgetSizePolicyPolicy）。 */
    uint8_t m_controlType;          /**< 控件类型编码索引（0~14，对应 ControlType 位）。 */
    uint8_t m_horizontalStretch;    /**< 水平拉伸因子 [0,255]。 */
    uint8_t m_verticalStretch;      /**< 垂直拉伸因子 [0,255]。 */
    bool    m_hasHeightForWidth;    /**< 支持高度随宽度计算。 */
    bool    m_hasWidthForHeight;    /**< 支持宽度随高度计算。 */
    bool    m_retainSizeWhenHidden; /**< 隐藏时保留尺寸。 */
} XWidgetSizePolicy;

/** @brief 使用默认策略创建尺寸策略（Preferred/Preferred）。 */
XWidgetSizePolicy XWidgetSizePolicy_create(void);
/**
 * @brief      使用指定策略创建尺寸策略（对标 QSizePolicy(Policy, Policy, ControlType)）。
 * @param      horizontal 水平策略。
 * @param      vertical 垂直策略。
 * @param      controlType 控件类型；可传 0 表示 DefaultType。
 */
XWidgetSizePolicy XWidgetSizePolicy_create_ex(
    XWidgetSizePolicyPolicy horizontal, XWidgetSizePolicyPolicy vertical,
    XWidgetSizePolicyControlType controlType);
/** @brief 水平策略查询。 */
XWidgetSizePolicyPolicy XWidgetSizePolicy_horizontalPolicy(const XWidgetSizePolicy* self);
/** @brief 垂直策略查询。 */
XWidgetSizePolicyPolicy XWidgetSizePolicy_verticalPolicy(const XWidgetSizePolicy* self);
/** @brief 设置水平策略。 */
void XWidgetSizePolicy_setHorizontalPolicy(XWidgetSizePolicy* self, XWidgetSizePolicyPolicy policy);
/** @brief 设置垂直策略。 */
void XWidgetSizePolicy_setVerticalPolicy(XWidgetSizePolicy* self, XWidgetSizePolicyPolicy policy);
/** @brief 控件类型查询（返回位标志，对标 QSizePolicy::controlType）。 */
XWidgetSizePolicyControlType XWidgetSizePolicy_controlType(const XWidgetSizePolicy* self);
/** @brief 设置控件类型（对标 QSizePolicy::setControlType）。 */
void XWidgetSizePolicy_setControlType(XWidgetSizePolicy* self, XWidgetSizePolicyControlType type);
/** @brief 可扩展方向位（0=无；1=水平；2=垂直；3=双向），对标 expandingDirections。 */
int XWidgetSizePolicy_expandingDirections(const XWidgetSizePolicy* self);
/** @brief 查询 heightForWidth（对标 hasHeightForWidth）。 */
bool XWidgetSizePolicy_hasHeightForWidth(const XWidgetSizePolicy* self);
/** @brief 设置 heightForWidth（对标 setHeightForWidth）。 */
void XWidgetSizePolicy_setHeightForWidth(XWidgetSizePolicy* self, bool enabled);
/** @brief 查询 widthForHeight（对标 hasWidthForHeight）。 */
bool XWidgetSizePolicy_hasWidthForHeight(const XWidgetSizePolicy* self);
/** @brief 设置 widthForHeight（对标 setWidthForHeight）。 */
void XWidgetSizePolicy_setWidthForHeight(XWidgetSizePolicy* self, bool enabled);
/** @brief 水平拉伸因子查询（对标 horizontalStretch）。 */
int XWidgetSizePolicy_horizontalStretch(const XWidgetSizePolicy* self);
/** @brief 垂直拉伸因子查询（对标 verticalStretch）。 */
int XWidgetSizePolicy_verticalStretch(const XWidgetSizePolicy* self);
/** @brief 设置水平拉伸因子（钳位 [0,255]，对标 setHorizontalStretch）。 */
void XWidgetSizePolicy_setHorizontalStretch(XWidgetSizePolicy* self, int stretch);
/** @brief 设置垂直拉伸因子（钳位 [0,255]，对标 setVerticalStretch）。 */
void XWidgetSizePolicy_setVerticalStretch(XWidgetSizePolicy* self, int stretch);
/** @brief 隐藏时保留尺寸（对标 retainSizeWhenHidden）。 */
bool XWidgetSizePolicy_retainSizeWhenHidden(const XWidgetSizePolicy* self);
/** @brief 设置隐藏时保留尺寸（对标 setRetainSizeWhenHidden）。 */
void XWidgetSizePolicy_setRetainSizeWhenHidden(XWidgetSizePolicy* self, bool retain);
/** @brief 转置策略（横纵互换，对标 QSizePolicy::transposed）。 */
XWidgetSizePolicy XWidgetSizePolicy_transposed(const XWidgetSizePolicy* self);
/** @brief 判断两个策略是否相等。 */
bool XWidgetSizePolicy_isEqual(const XWidgetSizePolicy* a, const XWidgetSizePolicy* b);

/* ==================== 虚函数表（对标 QWidget protected 事件虚函数） ==================== */

/** @brief 控件事件槽函数签名。 */
typedef void (*XWidgetEventSlot)(XWidget* self, XEvent* event);

/**
 * @brief XWidget 虚函数表枚举。
 * @details 前 3 个槽位继承自 XClass（Copy/Move/Deinit）；XObject 的
 *          Event/EventFilter/ChildEvent/... 槽位由 XVTABLE_INHERIT_XCLASS
 *          (XObject) 继承；下述 26 个新槽位从 XCLASS_VTABLE_GET_SIZE(XObject)
 *          开始追加，分别对标 QWidget 的 paintEvent / resizeEvent / ... /
 *          hideEvent / changeEvent / touchEvent / tabletEvent，末尾的
 *          InputMethodQuery 对标
 *          QWidget::inputMethodQuery 虚函数（仅 XINPUTMETHOD_ON 时启用槽位，
 *          类初始化按同一条件注册默认实现，各编译配置下槽位序号自洽）；
 *          最末追加的 TouchDragEvent 为 XGui 扩展槽（无 Qt 对标，触摸手势
 *          统一通知/判定通道），恒注册。 */
XCLASS_DEFINE_BEGING(XWidget)
XCLASS_DEFINE_ENUM(XWidget, PaintEvent) = XCLASS_VTABLE_GET_SIZE(XObject),
XCLASS_DEFINE_ENUM(XWidget, ResizeEvent),
XCLASS_DEFINE_ENUM(XWidget, MoveEvent),
XCLASS_DEFINE_ENUM(XWidget, CloseEvent),
XCLASS_DEFINE_ENUM(XWidget, FocusInEvent),
XCLASS_DEFINE_ENUM(XWidget, FocusOutEvent),
XCLASS_DEFINE_ENUM(XWidget, EnterEvent),
XCLASS_DEFINE_ENUM(XWidget, LeaveEvent),
XCLASS_DEFINE_ENUM(XWidget, KeyPressEvent),
XCLASS_DEFINE_ENUM(XWidget, KeyReleaseEvent),
XCLASS_DEFINE_ENUM(XWidget, InputMethodEvent),
XCLASS_DEFINE_ENUM(XWidget, DragEnterEvent),
XCLASS_DEFINE_ENUM(XWidget, DragMoveEvent),
XCLASS_DEFINE_ENUM(XWidget, DragLeaveEvent),
XCLASS_DEFINE_ENUM(XWidget, DropEvent),
XCLASS_DEFINE_ENUM(XWidget, MousePressEvent),
XCLASS_DEFINE_ENUM(XWidget, MouseReleaseEvent),
XCLASS_DEFINE_ENUM(XWidget, MouseDoubleClickEvent),
XCLASS_DEFINE_ENUM(XWidget, MouseMoveEvent),
XCLASS_DEFINE_ENUM(XWidget, WheelEvent),
XCLASS_DEFINE_ENUM(XWidget, ShowEvent),
XCLASS_DEFINE_ENUM(XWidget, HideEvent),
    XCLASS_DEFINE_ENUM(XWidget, ChangeEvent),
    XCLASS_DEFINE_ENUM(XWidget, ContextMenuEvent),
    XCLASS_DEFINE_ENUM(XWidget, TouchEvent),   /**< 触摸事件槽（对标 QWidget::touchEvent）。 */
    XCLASS_DEFINE_ENUM(XWidget, TabletEvent),  /**< 数位板事件槽（对标 QWidget::tabletEvent）。 */
#if XINPUTMETHOD_ON
    XCLASS_DEFINE_ENUM(XWidget, InputMethodQuery),
#endif /* XINPUTMETHOD_ON */
    XCLASS_DEFINE_ENUM(XWidget, TouchDragEvent), /**< 触摸手势槽（XGui 扩展：
                                      XEVENT_TYPE_TOUCH_DRAG 分派；单击/双击/
                                      长按通知 + 按住拖动判定，默认忽略→沿父
                                      链传播，接受=控件认领该手势）。 */
    XCLASS_DEFINE_ENUM(XWidget, GestureEvent), /**< 手势事件槽（对标
                                      QWidget::gestureEvent；XEVENT_TYPE_GESTURE
                                      分派，载荷 XGestureEvent——手势识别器
                                      识别成功后经事件循环投递，默认忽略→
                                      沿父链传播）。 */
    XCLASS_DEFINE_ENUM(XWidget, SizeHint), /**< 首选尺寸查询槽（对标
                                      QWidget::sizeHint 虚函数）。默认读
                                      m_sizeHint 缓存（既有控件推送式兼容）；
                                      内容驱动的控件（XLabel 等）覆盖本槽
                                      实时计算，避免缓存落后于文本。 */
    XCLASS_DEFINE_ENUM(XWidget, MinimumSizeHint), /**< 最小尺寸查询槽（对标
                                      QWidget::minimumSizeHint 虚函数）。 */
    XCLASS_DEFINE_ENUM(XWidget, FocusNextPrevChild), /**< 焦点遍历扩展槽（对标
                                      QWidget::focusNextPrevChild 虚函数，签名
                                      bool(XWidget*, bool next)）。默认实现把
                                      遍历决定权上交所在顶层窗口；子类可覆写
                                      接管焦点遍历（如复合控件内部自定义顺序）。 */
    XCLASS_DEFINE_ENUM(XWidget, SetVisible), /**< 显隐扩展槽（对标
                                      QWidget::setVisible 虚函数，签名
                                      void(XWidget*, bool visible)）。默认实现
                                      走基类显隐逻辑；对话框/浮层类可覆写
                                      接管显隐时机。 */
    XCLASS_DEFINE_ENUM(XWidget, SetWindowModality), /**< 窗口模态扩展槽
                                      （【2026-12-10 尾部追加】对标
                                      QWidget::setWindowModality；Qt 中
                                      QMessageBox 以同名成员函数遮蔽基类
                                      （qmessagebox.cpp:2721-2730，无平台
                                      守卫：setParent(Sheet/Dialog) 全量
                                      换 flags + 重设默认按钮），C 侧经
                                      本虚槽分派兑现该遮蔽。签名
                                      void(XWidget*, XWindowModality)；
                                      默认实现走基类存档逻辑。槽位只在
                                      枚举尾部追加，既有槽位序不变。 */
XCLASS_DEFINE_END(XWidget)

/**
 * @brief      XWidget 控件对象；m_class 必须是第一个成员（嵌 XObject）。
 * @details    字段含义：
 *             - m_attributes：控件属性位集（XWidgetAttributes）；
 *             - m_windowFlags：窗口标志（XWindowFlags，默认 Widget=0）；
 *             - m_focusPolicy：键盘焦点策略（默认 NoFocus）；
 *             - m_isWindow：顶层控件标志（无父对象或 Window 位）；
 *             - m_visible / m_explicitShow：生效可见状态与 setVisible 显式状态；
 *             - m_enabled / m_updatesEnabled：启用与更新使能；
 *             - m_windowRect：几何矩形（父坐标系，对标 QWidgetData::wrect）；
 *             - m_contentsRect：客户区（自身坐标，对标 QWidgetData::crect）；
 *             - m_minimumSize/m_maximumSize/m_baseSize/m_sizeIncrement：
 *               尺寸约束（QT 语义下最大默认 XWINDOW_MAX_SIZE）；
 *             - m_sizePolicy：尺寸策略（默认 Preferred/Preferred）；
 *             - m_normalGeometry：正常态几何（最小化/最大化时保存，对标
 *               QWidget::normalGeometry；未进入特殊状态前与 m_windowRect 一致）；
 *             - m_toolTipDuration：工具提示时长（毫秒，-1=按文本长度动态）；
 *             - m_windowOpacity：窗口不透明度（默认 1.0，同步到桥接窗口）；
 *             - m_mouseTracking / m_tabletTracking / m_acceptDrops：
 *               鼠标跟踪/板绘跟踪/接受拖放状态位；
 *             - m_toolTip：工具提示文本（拥有）；
 *             - m_windowTitle：顶层控件标题（同步到桥接窗口；拥有）；
 *             - m_icon：窗口图标（值类型，refcount 共享，对标 windowIcon）；
 *             - m_palette：控件调色板（值类型；仅 m_paletteSet=1 时覆盖应用调色板）；
 *             - m_dirty：待重绘区域；m_staticContents：静态内容区域；
 *             - m_windowHandle：顶层控件内嵌 XWidgetWindow（拥有，内部类）；
 *             - m_titleBarWidget：控件级自定义标题条槽（借用；仅
 *               XGUI_CUSTOM_TITLEBAR_ON=1 时存在，见
 *               XWidget_setTitleBarWidget）；
 *             - m_backingStore：顶层控件离屏后备存储（拥有）；
 *             - m_actions：动作列表容器（拥有容器、借用 XAction* 元素）；
 *             - m_style：控件级样式（借用；NULL=默认样式）；
 *             - m_associatedScreen：显式关联屏幕（借用；仅顶层控件）；
 *             - m_locale/m_localeSet：显式区域设置名称与设置位（拥有/状态位）；
 *             - m_offscreenTarget/m_offscreenOrigin/m_offscreenFlags：
 *               render/grab 期间的离屏渲染目标、原点偏移与 RenderFlags
 *               （借用；调用结束即复位，见 XWidget_render）；
 *             - m_paintHints：控件级渲染提示位集合（XWidget_setPaintHints；
 *               0=不干预；对标 QPainter::renderHints 的控件级镜像，见字段注）；
 *             - m_polished/m_styleSet：ensurePolished 与 setStyle 的状态位。
 *             调用方不得手工修改任何字段；几何/属性读写一律走公开 API。
 */
typedef struct XWidget
{
    XObject                 m_class;          /**< 基类成员；必须是第一个。 */
    XWidgetAttributes       m_attributes;     /**< 控件属性位集。 */
    XWidgetFlags            m_windowFlags;    /**< 窗口标志位组合。 */
    uint8_t m_focusPolicy;    /**< 键盘焦点策略。 */
    uint32_t                m_contextMenuPolicy : 4; /**< 右键菜单策略（XWidgetContextMenuPolicy）。 */
    uint32_t                m_layoutDirection : 2;   /**< 布局方向（XWidgetLayoutDirection）。 */
    uint32_t                m_isWindow : 1;          /**< 顶层控件标志。 */
    uint32_t                m_isClosing : 1;         /**< 正在执行 close()。 */
    uint32_t                m_deiniting : 1;         /**< 正在执行析构（VXWidget_deinit 入口置位；
                                                         析构链内的任何重绘请求一律早退，见
                                                         XWidget_postPaintEvent 注）。 */
    uint32_t                m_inShow : 1;            /**< show 递归保护。 */
    uint32_t                m_inPaintEvent : 1;      /**< 绘制重入保护。 */
    uint32_t                m_visible : 1;           /**< 生效可见状态（含父链）。 */
    uint32_t                m_explicitShow : 1;      /**< setVisible 显式状态。 */
    uint32_t                m_enabled : 1;           /**< 启用状态。 */
    uint32_t                m_updatesEnabled : 1;    /**< 更新使能（默认 true）。 */
    uint32_t                m_autoFillBackground : 1;/**< 自动填充背景。 */
    uint32_t                m_isOpaque : 1;          /**< 绘制后不留缝（缓存；对标 QWidgetPrivate::isOpaque）。 */
    uint32_t                m_dirtyOpaque : 1;       /**< 不透明度缓存待重算（对标 dirtyOpaqueChildren 的置脏位）。 */
    uint32_t                m_paletteSet : 1;        /**< 是否已设置控件级调色板。 */
    uint32_t                m_mouseTracking : 1;     /**< 鼠标跟踪（无需按键即发移动事件）。 */
    uint32_t                m_tabletTracking : 1;    /**< 板绘跟踪。 */
    uint32_t                m_acceptDrops : 1;       /**< 接受拖放。 */
    uint32_t                m_localeSet : 1;         /**< 已显式设置区域设置（对标 WA_SetLocale）。 */
    uint32_t                m_styleSet : 1;          /**< 已设置控件级样式（对标 WA_SetStyle）。 */
    uint32_t                m_fontSet : 1;           /**< 已显式 setFont（对标 Qt
                                                *   font() 的父链解析：本控件未
                                                *   显式设字体时取最近祖先的字体，
                                                *   链上全无则回落应用默认字体）。 */
    uint32_t                m_polished : 1;          /**< 已完成 ensurePolished（对标 QWidgetPrivate::polished）。 */
    XRect                   m_windowRect;      /**< 几何矩形（父坐标系）。 */
    XRect                   m_contentsRect;    /**< 客户区（自身坐标）。 */
    XMargins                m_contentsMargins; /**< 内容边距（对标 QWidget::contentsMargins）。 */
    uint8_t m_backgroundRole;  /**< 背景颜色角色（NoRole=未设置哨兵；getter 链尾回落 Window，对标 backgroundRole）。 */
    uint8_t m_foregroundRole;  /**< 前景颜色角色（默认 NoRole，对标 foregroundRole）。 */
    XSize                   m_minimumSize;     /**< 最小尺寸。 */
    XSize                   m_maximumSize;     /**< 最大尺寸。 */
    XSize                   m_baseSize;        /**< 基准尺寸。 */
    XSize                   m_sizeIncrement;   /**< 尺寸步进。 */
    XSize                   m_sizeHint;        /**< 尺寸提示（布局子系统接入前的存储位）。 */
    XSize                   m_minimumSizeHint; /**< 最小尺寸提示（存储位）。 */
    XWidgetSizePolicy       m_sizePolicy;      /**< 尺寸策略。 */
    XRect                   m_normalGeometry;  /**< 正常态几何（无边框矩形的正常位置尺寸）。 */
    XWindowStates           m_windowState;     /**< 窗口状态位（XWindowStates；顶层控件同步到桥接窗口）。 */
    uint8_t m_windowModality;  /**< 窗口模态（XWindowModality；默认 NonModal）。 */
    int                     m_toolTipDuration; /**< 工具提示时长（毫秒；-1=按文本长度
                                                *   动态时长，对标 Qt 6.8 默认值
                                                *   qwidget.cpp:11743-11749）。 */
    float                   m_windowOpacity;   /**< 窗口不透明度（默认 1.0）。 */
    XInputMethodHints       m_inputMethodHints;/**< 输入法提示位（默认 0，对标 inputMethodHints）。 */
    XString*                m_toolTip;         /**< 工具提示文本（拥有）。 */
    XString*                m_windowTitle;     /**< 顶层标题（拥有）。 */
    XString*                m_windowTitleDerived; /**< filePath 派生的标题
                                                *   缓存（拥有；未显式设标题
                                                *   且设了 filePath 时由
                                                *   XWidget_windowTitle 派生，
                                                *   按借用指针返回）。 */
    XString*                m_windowIconText; /**< 窗口图标文本（拥有；Qt 6.1+ 已废弃，仅存储不推送）。 */
    XString*                m_windowFilePath;  /**< 窗口文件路径（拥有）。 */
    XString*                m_statusTip;       /**< 状态提示文本（拥有）。 */
    XString*                m_whatsThis;       /**< What's This 帮助文本（拥有）。 */
    XString*                m_accessibleName;  /**< 无障碍名称（拥有）。 */
    XString*                m_accessibleDescription; /**< 无障碍描述（拥有）。 */
    XString*                m_windowRole;      /**< 窗口角色（拥有；仅桌面 X11 有效）。 */
    XString*                m_styleSheet;      /**< 样式表文本（拥有；嵌入式只存储不解释）。 */
    XString*                m_locale;          /**< 显式区域设置名称（拥有；NULL=未显式设置，
                                                *   查询时沿父链解析，对标 QWidget::locale）。 */
    XVector*                m_actions;         /**< 动作列表（元素为 XAction* 借用指针；容器惰性创建、
                                                *   由控件拥有，动作对象本身不归控件所有，
                                                *   对标 QWidget::actions）。 */
    XVector*                m_gestureRecognizers; /**< 手势识别器列表（元素为
                                                *   XGestureRecognizer* 借用指针；容器惰性创建、
                                                *   由控件拥有，识别器对象本身不归控件
                                                *   所有，对标 QWidget::grabGesture 订阅
                                                *   关系）。 */
    XStyle*                 m_style;           /**< 控件级样式（借用；NULL 表示使用 XStyle_defaultStyle，
                                                *   对标 QWidget::setStyle/style）。 */
    XScreen*                m_associatedScreen;/**< 显式关联屏幕（借用；仅顶层控件有效，
                                                *   对标 QWidget::setScreen/screen）。 */
    XCursor*                m_cursor;          /**< 自定义光标（拥有；仅 XCURSOR_ON）。 */
    XIcon                   m_icon;            /**< 窗口图标（值类型 refcount 共享）。 */
    XPalette*               m_palette;         /**< 控件级调色板（拥有；NULL=未显式设置，
                                                *   palette() 回落应用全局调色板——Qt
                                                *   惰性模型：多数控件零调色板内存，
                                                *   [内存治理 2026-10-11] 值成员 1408B
                                                *   每控件改懒指针）。 */
    XFont                   m_font;            /**< 控件字体（值类型；对标 QWidget::font）。 */
    XRegion                 m_dirty;           /**< 待重绘区域（拥有）。 */
    XRegion                 m_staticContents;  /**< 静态内容区域（拥有）。 */
    XRegion                 m_visibleRegionCache; /**< visibleRegion 只读借用版的
                                                *   内部缓存（拥有；每次调用
                                                *   XWidget_visibleRegion_const
                                                *   覆写，供调用方借用读取）。 */
    XRegion                 m_childrenRegionCache; /**< childrenRegion 只读借用版
                                                *   的内部缓存（拥有；同上）。 */
    XWidgetWindow*          m_windowHandle;    /**< 顶层桥接窗口（拥有；内部类）。 */
#if XGUI_CUSTOM_TITLEBAR_ON
    XWidget*                m_titleBarWidget;  /**< 控件级自定义标题条槽（借用；
                                                    *   释放责任归创建方，本控件
                                                    *   只摆位与清指针，见
                                                    *   XWidget_setTitleBarWidget）。 */
#endif /* XGUI_CUSTOM_TITLEBAR_ON */
#if XWINDOW_ON && XACCESSIBLE_ON
    XAccessible*            m_accessible;      /**< 控件可访问节点（拥有）。 */
#endif /* XWINDOW_ON && XACCESSIBLE_ON */
    XBackingStore*          m_backingStore;    /**< 顶层后备存储（拥有）。 */
    XImage*                 m_contentCache;    /**< 控件内容离屏缓存（拥有；NULL=未启用/未分配）。 */
    XImage*                 m_staticLayer;     /**< 控件子树静态层画布（拥有；NULL=未启用/未分配或预算拒绝）。
                                                *   启用后整棵子树只在失效时重绘一次，其余帧由
                                                *   XWidget_setStaticLayerEnabled 的绘制闭环整块 blit
                                                *   （GPU 会话下即一次纹理 quad）。 */
    XRegion                 m_staticLayerDirtyRegion; /**< 静态层**局部**失效矩形（层坐标）。
                                                *   m_staticLayerDirty=false 且本区非空时只重建
                                                *   这些矩形（增量）；整层失效/尺寸变化仍走全量。 */
    XImage*                 m_offscreenTarget; /**< 离屏渲染目标图像（借用；仅 render/grab 调用期间非 NULL，
                                                *   生效时子树绘制重定向到该图像，坐标系原点为本控件
                                                *   局部原点 + m_offscreenOrigin）。 */
    XPoint                  m_offscreenOrigin; /**< 离屏渲染原点偏移（m_offscreenTarget 有效时叠加到
                                                *   子树绘制偏移；render 为 targetOffset，grab 为
                                                *   -rectangle.topLeft()）。 */
    XWidgetRenderFlags      m_offscreenFlags;  /**< 离屏渲染标志位（m_offscreenTarget 有效时生效；
                                                *   XWidget_render_3/XWidget_render_device 写其显式
                                                *   RenderFlags，XWidget_grab/grab_2 写 Qt grab 口径
                                                *   DrawWindowBackground|DrawChildren|IgnoreMask，
                                                *   其余入口按 Qt 缺省 DrawWindowBackground|
                                                *   DrawChildren；本控件是重定向根时 IgnoreMask
                                                *   跳过自身遮罩、缺 DrawChildren 时不绘制子控件，
                                                *   见 xwidget_paintTreeRec）。内部位
                                                *   XWIDGET_RENDER_FLAG_INTERNAL_FILL_WINDOW
                                                *   （0x80000000，仅本字段）只有公开
                                                *   render/grab 入口置位：置位且带
                                                *   DrawWindowBackground 时重定向根在
                                                *   paintEvent 前回填 palette Window 底；
                                                *   静态层/效果源等内部取图不置位
                                                *   （见 XWidget_grab 注）。 */
    XAtomic_Int32         m_paintEventPosted; /**< 内部：PAINT 事件已占位/已投递。 */
    bool                    m_contentCacheDirty; /**< 内容或几何变更后置脏，等待重建。 */
    bool                    m_staticLayerEnabled; /**< 子树静态层启用（显式 opt-in；见
                                                *   XWidget_setStaticLayerEnabled）。 */
    bool                    m_staticLayerDirty; /**< 静态层内容失效（自身或后代标脏/几何
                                                *   变更后置位；下一次绘制整层重建）。 */
    bool                    m_staticLayerBuilding; /**< 静态层重建中（防重入：重建期间的
                                                *   子树绘制必须走直画，不得再命中自己）。 */
    XWidgetHeightForWidthHandler m_heightForWidthHandler; /**< hfw 回调（借用）。 */
    void*                   m_heightForWidthUserData; /**< hfw 回调上下文（借用）。 */
    XWidget*               m_focusNext;          /**< 显式 Tab 链下一个控件（setTabOrder；NULL 表示文档序）。 */
    XWidget*               m_focusPrev;          /**< 显式 Tab 链上一个控件（setTabOrder；NULL 表示文档序）。 */
    XRegion                 m_mask;            /**< 控件形状遮罩（拥有；空=无遮罩，对标 QRegion mask）。 */
    XWidget*               m_focusProxy;      /**< 焦点代理（借用；代理销毁时自动摘除悬空指针）。 */
#if XLAYOUT_ON
    XLayout*                m_layout;          /**< 当前挂接的顶层布局（借用；
                                                *   对标 QWidgetPrivate::layout；
                                                *   控件销毁不释放布局对象）。 */
#endif /* XLAYOUT_ON */
#if XPAINTDEVICE_ON
    XPaintDevice            m_paintDevice;     /**< 绘制设备描述（内嵌；对标
                                                *   QWidget 作为 QPaintDevice
                                                *   的度量来源）。 */
#endif /* XPAINTDEVICE_ON */
    XGraphicsEffect*        m_graphicsEffect;  /**< 图形效果（拥有；对标
                                                *   QWidget::graphicsEffect；
                                                *   setGraphicsEffect 时旧效果
                                                *   释放，控件销毁一并释放；
                                                *   渲染应用为后续扩展）。 */
    void*                   m_sssStyleCache;   /**< QSS 控件身份规则表缓存
                                                 *   块（XsssWidgetCache，
                                                 *   见 XStyleSheetStyle.h；
                                                 *   样式侧绘制查询路径懒分
                                                 *   配、本控件拥有并随析构
                                                 *   归还；键失配原位重填；
                                                 *   NULL=未建。XWidget 仅管
                                                 *   生命周期，不解释内容）。 */
    uint32_t                m_paintHints;      /**< 控件绘制渲染提示位集合
                                                 *   （XPainterRenderHints 位
                                                 *   集合；0=不干预，绘制器保持
                                                 *   缺省）。**Qt 没有 QWidget
                                                 *   级 renderHints**（Qt 6.8
                                                 *   qwidget.h 无该成员；控件提示
                                                 *   由各 paintEvent 内自建
                                                 *   QPainter 就地设定）——本
                                                 *   字段是 QPainter::renderHints
                                                 *   的**控件级镜像**（XGui 扩展），
                                                 *   承载"本控件绘制时使用的
                                                 *   提示集合"这一事实，供两处
                                                 *   消费：
                                                 *   ① paintTree 派发本控件
                                                 *      paintEvent 期间置为环境
                                                 *      提示（XWidget_currentPaintHints），
                                                 *      框架自有绘制器（内容缓存）
                                                 *      与控件自建绘制器经
                                                 *      XWidget_applyPaintHints
                                                 *      逐位应用；
                                                 *   ② 效果控件源取源
                                                 *      （XGraphicsEffect_drawWidget）
                                                 *      据此填 ctx->m_renderHints，
                                                 *      补齐 W4 的控件源继承缺口
                                                 *      （图形项源路径见
                                                 *      qgraphicsitem.cpp:11114
                                                 *      `pixmapPainter.setRenderHints
                                                 *      (info->painter->renderHints())`）。
                                                 *   缺省 0 ⇒ 既有绘制逐位不变。 */
} XWidget;

/* ==================== 类与实例生命周期 ==================== */

/**
 * @brief      初始化 XWidget 类虚函数表并返回共享表指针。
 * @return     XWidget 类的共享 XVtable 指针。
 */
XVtable* XWidget_class_init(void);

/**
 * @brief      初始化 XWidget（对标 QWidget 构造）。
 * @details    初始化 XObject 基类并登记父子关系；parent 为 NULL 且 flags
 *             未含 Window 位时自动补 Window 位形成顶层控件（Qt 语义）。
 *             调用方负责生命周期结束后的 deinit_base。
 * @param      self   待初始化对象；不可为 NULL。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags  窗口标志（可传 0 表示 Widget 类型）。
 */
void XWidget_init(XWidget* self, XWidget* parent, XWidgetFlags flags);

/** @brief 使用默认内存类型创建控件（headless 父对象语义同 init）。 */
#define XWidget_create(parent, flags)  XWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
/**
 * @brief      使用指定内存类型创建控件。
 * @param      memory 对象内存类型。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags  窗口标志。
 * @return     新对象指针；失败返回 NULL。
 */
XWidget* XWidget_create_ex(XMemoryType memory, XWidget* parent, XWidgetFlags flags);

/** @brief 通过 XClass 虚表释放 XWidget 资源（栈/外部存储对象使用）。 */
/** @brief 删除堆上的 XWidget 对象。 */

/* ==================== 属性与窗口标志（对标 QWidget） ==================== */

/**
 * @brief      设置控件属性（对标 QWidget::setAttribute）。
 * @param      self 目标控件；可为 NULL。
 * @param      attribute 属性。
 * @param      on 置 1 打开、置 0 关闭。默认 on=true。
 * @return     无返回值；属性无效或控件为 NULL 时不执行操作。
 */
void XWidget_setAttribute(XWidget* self, XWidgetAttribute attribute, bool on);
/**
 * @brief      查询控件属性（对标 QWidget::testAttribute）。
 * @param      self 目标控件；可为 NULL。
 * @param      attribute 要查询的属性。
 * @return     属性已置位返回 true；控件为 NULL 或属性无效返回 false。
 */
bool XWidget_testAttribute(const XWidget* self, XWidgetAttribute attribute);

/**
 * @brief      查询是否顶层控件（对标 QWidget::isWindow）。
 * @param      self 目标控件；可为 NULL。
 * @return     控件为窗口类型时返回 true，否则返回 false。
 */
bool XWidget_isWindow(const XWidget* self);
/**
 * @brief      查询是否顶层控件（对标已废弃的 QWidget::isTopLevel）。
 * @param      self 目标控件；可为 NULL。
 * @return     顶层控件返回 true，空指针或子控件返回 false。
 */
bool XWidget_isTopLevel(const XWidget* self);
/**
 * @brief      查询窗口类型（对标 QWidget::windowType，低 8 位）。
 * @param      self 目标控件；可为 NULL。
 * @return     窗口类型；空指针返回 Widget 类型。
 */
XWindowType XWidget_windowType(const XWidget* self);
/**
 * @brief      查询窗口标志（对标 QWidget::windowFlags）。
 * @param      self 目标控件；可为 NULL。
 * @return     当前窗口标志组合；空指针返回 0。
 */
XWidgetFlags XWidget_windowFlags(const XWidget* self);
/**
 * @brief      设置窗口标志（对标 QWidget::setWindowFlags）。
 * @param      self 目标控件；可为 NULL。
 * @param      flags 新窗口标志组合。
 * @return     无返回值；窗口类型变化时同步控件父子/桥接状态。
 */
void XWidget_setWindowFlags(XWidget* self, XWidgetFlags flags);
/**
 * @brief      覆盖窗口标志且不重建窗口（对标 QWidget::overrideWindowFlags）。
 * @param      self 目标控件；可为 NULL。
 * @param      flags 要覆盖的窗口标志组合。
 * @return     无返回值；仅更新逻辑标志，不请求平台窗口重建。
 */
void XWidget_overrideWindowFlags(XWidget* self, XWidgetFlags flags);
/**
 * @brief      设置或清除单个窗口标志（对标 QWidget::setWindowFlag）。
 * @param      self 目标控件；可为 NULL。
 * @param      flag 要修改的窗口标志位。
 * @param      on 为 true 设置标志，为 false 清除标志。
 * @return     无返回值；窗口标志变化按 setWindowFlags 的语义处理。
 */
void XWidget_setWindowFlag(XWidget* self, XWidgetFlags flag, bool on);

/* ==================== 几何（对标 QWidget 几何体系） ==================== */

/** @brief 返回 X 坐标（对标 QWidget::x）。 */
int XWidget_x(const XWidget* self);
/** @brief 返回 Y 坐标（对标 QWidget::y）。 */
int XWidget_y(const XWidget* self);
/** @brief 返回位置（对标 QWidget::pos）。 */
XPoint XWidget_pos(const XWidget* self);
/** @brief 返回宽度（对标 QWidget::width）。 */
int XWidget_width(const XWidget* self);
/** @brief 返回高度（对标 QWidget::height）。 */
int XWidget_height(const XWidget* self);
/** @brief 返回尺寸（对标 QWidget::size）。 */
XSize XWidget_size(const XWidget* self);
/**
 * @brief      返回控件自身矩形 (0,0,w,h)（对标 QWidget::rect）。
 * @details    Qt 语义：rect() 恒为**控件全幅**矩形、原点恒在 (0,0)，
 *             与内容边距无关（qwidget.h:890-891）；扣除边距的客户区由
 *             XWidget_contentsRect 提供。本实现此前误返回内容矩形，
 *             已按 Qt 口径修正。
 * @param      self 目标控件；可为 NULL。
 * @return     控件全幅矩形；入参非法返回 (0,0,0,0)。
 */
XRect XWidget_rect(const XWidget* self);
/**
 * @brief      返回内容矩形（对标 QWidget::contentsRect）。
 * @details    Qt 语义：contentsRect() = rect() 扣除四边内容边距
 *             （qwidget.cpp:7705-7708），即 (left, top, w-l-r, h-t-b)。
 * @param      self 目标控件；可为 NULL。
 * @return     内容矩形；入参非法返回 (0,0,0,0)。
 */
XRect XWidget_contentsRect(const XWidget* self);
/** @brief 返回内容边距（对标 QWidget::contentsMargins）。 */
XMargins XWidget_contentsMargins(const XWidget* self);
/**
 * @brief      设置内容边距（对标 QWidget::setContentsMargins）。
 * @param      self 目标控件；可为 NULL。
 * @param      left 左边距（像素）。
 * @param      top 上边距（像素）。
 * @param      right 右边距（像素）。
 * @param      bottom 下边距（像素）。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_setContentsMargins(XWidget* self, int left, int top, int right, int bottom);
/**
 * @brief      设置内容边距（边距对象重载；对标 QWidget::setContentsMargins(
 *             const QMargins&)）。
 * @details    与四参版同语义：边距值相同时不动作；变更后按 Qt 口径派发
 *             RESIZE 与 CONTENTS_RECT_CHANGE 事件并重算内容矩形。
 * @param      self 目标控件；可为 NULL。
 * @param      margins 新边距对象（借用指针）；可为 NULL（等价四参全 0）。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_setContentsMargins_2(XWidget* self, const XMargins* margins);
/** @brief 清除内容边距（对标 QWidget::unsetContentsMargins）。 */
void XWidget_unsetContentsMargins(XWidget* self);
/** @brief 返回几何矩形（父坐标系，对标 QWidget::geometry）。 */
XRect XWidget_geometry(const XWidget* self);
/** @brief 返回框架几何（顶层控件=geometry；子控件=geometry，对标 frameGeometry）。 */
XRect XWidget_frameGeometry(const XWidget* self);
/** @brief 返回框架尺寸（对标 QWidget::frameSize）。 */
XSize XWidget_frameSize(const XWidget* self);
/* 【冗余 API 清理 2026-11-11】原 XWidget_framePos 已删除：头注释曾写
 * 「对标 QWidget::framePos」，但 Qt 6.8 的 qwidget.h 没有 framePos
 * （只有 frameGeometry/frameSize/normalGeometry）；本函数仅是
 * XWidget_frameGeometry 取左上角的投影，全仓库零调用。位置请直接用
 * XWidget_frameGeometry(self).x/.y 或 XWidget_pos。 */
/** @brief 返回正常几何（最小化/最大化时保存的几何，对标 normalGeometry）。 */
XRect XWidget_normalGeometry(const XWidget* self);

/**
 * @brief      设置几何矩形（对标 QWidget::setGeometry(int,int,int,int)）。
 * @details    尺寸按最小/最大约束钳位；顶层控件同步到桥接窗口并触发
 *             resize/move 事件；子控件直接更新并在变化时派发事件。
 * @param      self 目标控件；可为 NULL。
 * @param      x 新左上角 X 坐标，使用父控件坐标系。
 * @param      y 新左上角 Y 坐标，使用父控件坐标系。
 * @param      w 请求宽度，会按尺寸约束钳位。
 * @param      h 请求高度，会按尺寸约束钳位。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_setGeometry(XWidget* self, int x, int y, int w, int h);
/**
 * @brief      设置几何矩形（对标 QWidget::setGeometry(const QRect&)）。
 * @param      self 目标控件；可为 NULL。
 * @param      rect 新几何矩形；可为 NULL。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_setGeometryRect(XWidget* self, const XRect* rect);
/**
 * @brief      通知布局系统几何或尺寸约束可能变化（对标 QWidget::updateGeometry）。
 * @details    对齐 Qt 6.8（qwidget.cpp:10506 updateGeometry_helper 原样移植）：
 *             **显式隐藏且未保留隐藏尺寸**（retainSizeWhenHidden，且 retain
 *             策略位未在本次 setSizePolicy 中刚翻转）的控件，本函数是
 *             **真 no-op**——Qt 文档原话："For explicitly hidden widgets,
 *             updateGeometry() is a no-op. The layout system will be
 *             notified as soon as the widget is shown."。布局欠账由
 *             XWidget_setVisible 的 show 分支补齐（wasHidden → 失效父布局
 *             + 自身激活 + 沿可见父链激活，对标 qwidget.cpp:8335-8361）。
 *             可见控件：失效直接父布局（其失效收口沿布局链自动上推并按
 *             门控投递 LayoutRequest），并按宿主可见性同步激活布局（XGui
 *             同步扩展，闸口径与 LayoutRequest 消费端一致）。
 * @param      self 目标控件；可为 NULL。
 * @return     无返回值；已挂接布局时请求重新布局。
 */
void XWidget_updateGeometry(XWidget* self);
/**
 * @brief      移动位置（对标 QWidget::move(int,int)）。
 * @param      self 目标控件；可为 NULL。
 * @param      x 新左上角 X 坐标，使用父控件坐标系。
 * @param      y 新左上角 Y 坐标，使用父控件坐标系。
 * @return     无返回值；尺寸保持不变。
 */
void XWidget_move(XWidget* self, int x, int y);
/**
 * @brief      移动位置（对标 QWidget::move(const QPoint&)）。
 * @details    Qt 的 move 是重载族（int,int 与 QPoint 两版）；C 侧按本库
 *             重载约定以 _2 后缀区分，本函数即 QPoint 版。
 * @param      self 目标控件；可为 NULL。
 * @param      pos 新左上角坐标；可为 NULL。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_move_2(XWidget* self, const XPoint* pos);
/**
 * @brief      调整尺寸（对标 QWidget::resize(int,int)）。
 * @param      self 目标控件；可为 NULL。
 * @param      w 请求宽度，会按尺寸约束钳位。
 * @param      h 请求高度，会按尺寸约束钳位。
 * @return     无返回值；位置保持不变。
 */
void XWidget_resize(XWidget* self, int w, int h);
/**
 * @brief      调整尺寸（对标 QWidget::resize(const QSize&)）。
 * @param      self 目标控件；可为 NULL。
 * @param      size 请求尺寸；可为 NULL。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_resizeSize(XWidget* self, const XSize* size);
/**
 * @brief      固定为指定尺寸（min=max=size，对标 QWidget::setFixedSize）。
 * @param      self 目标控件；可为 NULL。
 * @param      w 固定宽度，按合法尺寸范围钳位。
 * @param      h 固定高度，按合法尺寸范围钳位。
 * @return     无返回值；当前尺寸在约束外时按固定尺寸调整。
 */
void XWidget_setFixedSize(XWidget* self, int w, int h);
/**
 * @brief      固定为指定尺寸（尺寸对象版本）。
 * @param      self 目标控件；可为 NULL。
 * @param      size 固定尺寸；可为 NULL。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_setFixedSizeSize(XWidget* self, const XSize* size);
/**
 * @brief      固定控件宽度（对标 QWidget::setFixedWidth）。
 * @param      self 目标控件；可为 NULL。
 * @param      width 固定宽度，按最小/最大约束钳位。
 * @return     无返回值；高度约束和当前高度保持不变。
 */
void XWidget_setFixedWidth(XWidget* self, int width);
/**
 * @brief      固定控件高度（对标 QWidget::setFixedHeight）。
 * @param      self 目标控件；可为 NULL。
 * @param      height 固定高度，按最小/最大约束钳位。
 * @return     无返回值；宽度约束和当前宽度保持不变。
 */
void XWidget_setFixedHeight(XWidget* self, int height);
/**
 * @brief      调整内容到尺寸提示（对标 QWidget::adjustSize）。
 * @details    有效尺寸提示优先使用尺寸提示；提示无效时按子控件外接矩形
 *             计算，必要时应用 heightForWidth 规则。
 * @param      self 目标控件；可为 NULL。
 * @return     无返回值；没有有效提示且没有子控件时保持当前尺寸。
 */
void XWidget_adjustSize(XWidget* self);

/* ==================== 窗口几何序列化（对标 QWidget::saveGeometry/restoreGeometry） ==================== */

/**
 * @brief      序列化顶层窗口几何与窗口状态（对标 QWidget::saveGeometry）。
 * @details    承载类型沿用仓库惯例（同 XSplitter_saveState）：返回新建的
 *             XByteArray（文本格式：魔数 "XWG1" + 9 个空格分隔的十进制
 *             字段，依次为 frameGeometry x/y/w/h、正常态几何 x/y/w/h、
 *             窗口状态标志 Maximized|FullScreen；对标 Qt 的 magic+version+
 *             frameGeometry+normalGeometry+savedState，最小化为瞬态不保存）。
 *             调用方用 XClassDelete 释放返回对象。
 * @param      self 目标顶层控件；可为 NULL。
 * @return     序列化字节串（堆对象，调用方拥有）；非顶层控件、空指针或
 *             分配失败返回 NULL。
 */
#if XByteArray_ON
XByteArray* XWidget_saveGeometry(const XWidget* self);
/**
 * @brief      恢复 saveGeometry 序列化的窗口几何与状态（对标 QWidget::restoreGeometry）。
 * @details    校验魔数/版本/字段与尾部数据，损坏、截断、尺寸非法或状态位
 *             越界一律返回 false 且不改动控件。恢复次序对齐 Qt：先恢复
 *             窗口状态标志（最大化/全屏，含桥接窗口同步），再恢复当前
 *             几何，最后写回保存时的正常态几何。简化项：不做 Qt 的屏幕
 *             可用区域夹取，尺寸由 setGeometry 按最小/最大约束钳位。
 * @param      self 目标顶层控件；可为 NULL。
 * @param      geometry XWidget_saveGeometry 返回的字节串；可为 NULL。
 * @return     恢复成功返回 true；非顶层控件、空指针或数据损坏返回 false。
 */
bool XWidget_restoreGeometry(XWidget* self, const XByteArray* geometry);
#endif /* XByteArray_ON */

/* ==================== 尺寸约束与提示（对标 QWidget） ==================== */

/**
 * @brief      查询最小尺寸（对标 QWidget::minimumSize）。
 * @param      self 目标控件；可为 NULL。
 * @return     最小尺寸；空指针返回 (0,0)。
 */
XSize XWidget_minimumSize(const XWidget* self);
/**
 * @brief      设置最小尺寸（对标 QWidget::setMinimumSize）。
 * @param      self 目标控件；可为 NULL。
 * @param      w 最小宽度；QWIDGETSIZE_MAX 语义映射为未设置。
 * @param      h 最小高度；QWIDGETSIZE_MAX 语义映射为未设置。
 * @return     无返回值；当前尺寸小于新下限时会自动增大。
 */
void XWidget_setMinimumSize(XWidget* self, int w, int h);
/**
 * @brief      设置最小尺寸（尺寸对象版本）。
 * @param      self 目标控件；可为 NULL。
 * @param      size 最小尺寸；可为 NULL。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_setMinimumSizeSize(XWidget* self, const XSize* size);
/** @brief 查询最小宽度（对标 minimumWidth）。 */
int XWidget_minimumWidth(const XWidget* self);
/** @brief 查询最小高度（对标 minimumHeight）。 */
int XWidget_minimumHeight(const XWidget* self);
/** @brief 设置最小宽度（对标 setMinimumWidth）。 */
void XWidget_setMinimumWidth(XWidget* self, int w);
/** @brief 设置最小高度（对标 setMinimumHeight）。 */
void XWidget_setMinimumHeight(XWidget* self, int h);
/**
 * @brief      查询最大尺寸（对标 QWidget::maximumSize）。
 * @param      self 目标控件；可为 NULL。
 * @return     最大尺寸；空指针返回 XWIDGET_MAX_SIZE。
 */
XSize XWidget_maximumSize(const XWidget* self);
/**
 * @brief      设置最大尺寸（对标 QWidget::setMaximumSize）。
 * @param      self 目标控件；可为 NULL。
 * @param      w 最大宽度，按合法尺寸范围钳位。
 * @param      h 最大高度，按合法尺寸范围钳位。
 * @return     无返回值；当前尺寸大于新上限时会自动缩小。
 */
void XWidget_setMaximumSize(XWidget* self, int w, int h);
/**
 * @brief      设置最大尺寸（尺寸对象版本）。
 * @param      self 目标控件；可为 NULL。
 * @param      size 最大尺寸；可为 NULL。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_setMaximumSizeSize(XWidget* self, const XSize* size);
/** @brief 查询最大宽度（对标 maximumWidth）。 */
int XWidget_maximumWidth(const XWidget* self);
/** @brief 查询最大高度（对标 maximumHeight）。 */
int XWidget_maximumHeight(const XWidget* self);
/** @brief 设置最大宽度（对标 setMaximumWidth）。 */
void XWidget_setMaximumWidth(XWidget* self, int w);
/** @brief 设置最大高度（对标 setMaximumHeight）。 */
void XWidget_setMaximumHeight(XWidget* self, int h);
/**
 * @brief      查询基准尺寸（对标 baseSize）。
 * @details    Qt 6.8 口径：默认 (0,0)（"未设置"与"设置为 0"同义，
 *             qwidget.cpp:3896-3901）。
 * @param      self 目标控件；可为 NULL。
 * @return     基准尺寸；入参非法返回 (0,0)。
 */
XSize XWidget_baseSize(const XWidget* self);
/**
 * @brief      设置基准尺寸（对标 setBaseSize）。
 * @details    窗口控件会把该值转发给平台窗口（XWindow_setBaseSize），
 *             进入平台窗口的 size hints（对标 Qt qwidget.cpp:4083-4090）。
 * @param      self 目标控件；可为 NULL。
 * @param      w 基准宽度（像素）。
 * @param      h 基准高度（像素）。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_setBaseSize(XWidget* self, int w, int h);
/** @brief 设置基准尺寸（尺寸对象版本）。 */
void XWidget_setBaseSizeSize(XWidget* self, const XSize* size);
/** @brief 查询尺寸步进（对标 sizeIncrement）。 */
XSize XWidget_sizeIncrement(const XWidget* self);
/**
 * @brief      设置尺寸步进（对标 setSizeIncrement）。
 * @details    窗口控件会把该值转发给平台窗口（XWindow_setSizeIncrement），
 *             进入平台窗口的 size hints（对标 Qt qwidget.cpp:4083-4090）。
 * @param      self 目标控件；可为 NULL。
 * @param      w 步进宽度（像素）。
 * @param      h 步进高度（像素）。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_setSizeIncrement(XWidget* self, int w, int h);
/** @brief 设置尺寸步进（尺寸对象版本）。 */
void XWidget_setSizeIncrementSize(XWidget* self, const XSize* size);
/**
 * @brief      查询尺寸提示（虚函数**调度入口**，对标 QWidget::sizeHint）。
 * @details    《api命名风格》`*_base` 契约：本函数只查虚表分派
 *             （EXWidget_SizeHint 槽，基类默认槽 VXWidget_sizeHint，
 *             子类可覆盖），不承载业务逻辑。子类覆盖槽内需回落基类值
 *             时用 `XClass_Parent(XWidget, EXWidget_SizeHint,
 *             XSize (*)(const XWidget*))(self)`，不得调本函数（经自身
 *             虚表再入 → 无限递归）。
 * @param      self 目标控件；可为 NULL。
 * @return     挂接布局的总尺寸提示，或控件保存的尺寸提示；空指针/无槽位返回 (-1,-1)。
 */
XSize XWidget_sizeHint_base(const XWidget* self);

/**
 * @brief      查询尺寸提示（非虚快捷入口：等同 sizeHint_base，供布局等
 *             内部模块免虚表语义直取；2026-11-13 合并补声明——远端 qt-align
 *             施工的 XLayout.c qSmartMinSize 依赖本原型而提交漏带）。
 * @param      self 目标控件；可为 NULL。
 * @return     控件保存的尺寸提示；空指针/无槽位返回 (-1,-1)。
 */
XSize XWidget_sizeHint(const XWidget* self);

/**
 * @brief      查询最小尺寸提示（虚函数**调度入口**，对标
 *             QWidget::minimumSizeHint；`*_base` 契约同上）。
 * @param      self 目标控件；可为 NULL。
 * @return     挂接布局的总最小尺寸提示，或控件保存的提示；空指针/无槽位返回 (-1,-1)。
 */
XSize XWidget_minimumSizeHint_base(const XWidget* self);

/**
 * @brief      查询最小尺寸提示（非虚快捷入口，契约同 minimumSizeHint_base；
 *             2026-11-13 合并补声明，出处同上）。
 * @param      self 目标控件；可为 NULL。
 * @return     控件保存的最小尺寸提示；空指针/无槽位返回 (-1,-1)。
 */
XSize XWidget_minimumSizeHint(const XWidget* self);
/**
 * @brief      查询控件按宽度计算的高度（对标 QWidget::heightForWidth）。
 * @param      self 目标控件；可为 NULL。
 * @param      width 用于计算高度的宽度。
 * @return     计算后的高度；不支持按宽度计算或参数无效时返回 -1。
 */
int XWidget_heightForWidth(const XWidget* self, int width);
/**
 * @brief      查询首选高度是否依赖宽度（对标 QWidget::hasHeightForWidth）。
 * @param      self 目标控件；可为 NULL。
 * @return     控件布局、回调或尺寸策略支持按宽度计算高度时返回 true。
 */
bool XWidget_hasHeightForWidth(const XWidget* self);

/** @brief 查询尺寸策略（对标 QWidget::sizePolicy）。 */
XWidgetSizePolicy XWidget_sizePolicy(const XWidget* self);
/**
 * @brief      设置尺寸策略（对标 QWidget::setSizePolicy(Policy,Policy)）。
 * @details    与 Qt 同构（qwidget.h:908-909）：等价于先构造**全新**策略
 *             ——对标 QSizePolicy(hor, ver)（qsizepolicy.h:62-65，
 *             stretch / heightForWidth / widthForHeight /
 *             retainSizeWhenHidden 全部复位为 0/false，controlType=
 *             DefaultType）——再整体走 XWidget_setSizePolicyFull
 *             （qwidget.cpp:10380-10385 单参重载语义：先置
 *             WA_WState_OwnSizePolicy，再按 operator== 全字段比较同值
 *             早退）。故已带 stretch/hfw/retain 的控件调本接口时，
 *             即使两轴不变，其余字段也会被复位并通知布局。
 *             需要「只调两轴、保留其余字段」的增量口径时，先取
 *             XWidget_sizePolicy、改两轴字段后走
 *             XWidget_setSizePolicyFull。
 * @param      self 目标控件；可为 NULL。
 * @param      horizontal 水平策略。
 * @param      vertical 垂直策略。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_setSizePolicy(XWidget* self,
                           XWidgetSizePolicyPolicy horizontal,
                           XWidgetSizePolicyPolicy vertical);
/**
 * @brief      设置完整尺寸策略（对标 QWidget::setSizePolicy(const QSizePolicy&)）。
 * @param      self 目标控件；可为 NULL。
 * @param      policy 新尺寸策略；可为 NULL。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_setSizePolicyFull(XWidget* self, const XWidgetSizePolicy* policy);

/* ==================== 控件树与命中测试（对标 QWidget） ==================== */

/**
 * @brief      返回父控件（对标 QWidget::parentWidget）。
 * @note       父对象带 m_is_widget 校验：绕过控件 API 直接挂到非控件 XObject
 *             之下时返回 NULL，保证调用方可安全解引用返回值。
 * @warning    返回值是**内部借用指针**（可能是可变 XWidget*）：调用方不得
 *             释放；如需修改父控件请显式走 XWidget_setParent 等公开 API。
 */
XWidget* XWidget_parentWidget(const XWidget* self);
/**
 * @brief      设置父控件（对标 QWidget::setParent(QWidget*, WindowFlags)）。
 * @details    parent 为 NULL 时自动补 Window 位形成顶层控件。
 *             可见性对齐 Qt 6.8 `QWidget::setParent`（qwidget.cpp:
 *             10694-10740）：换父时**已生效可见**的控件先 hide，且清
 *             WA_WState_ExplicitShowHide 等价位——即使新父可见也**不会**
 *             自动恢复，调用方须显式 XWidget_show；本机 Qt 6.8.0 实测
 *             可见子件换挂到可见新父后 isVisible()=0、isHidden()=1。
 */
void XWidget_setParent(XWidget* self, XWidget* parent, XWidgetFlags flags);
/**
 * @brief      设置父控件并保留非窗口类型标志（对标 QWidget::setParent(
 *             QWidget*) 的两参重载）。
 * @details    与三参版 XWidget_setParent 的差别仅在窗口类型位：本重载
 *             调用前清除现有窗口类型位（对标 Qt：setParent(QWidget*)
 *             传 Qt::WindowType_Mask 之外的全部标志）；当父控件未改变
 *             时不产生任何状态变化。
 * @param      self 控件实例。
 * @param      parent 新的父控件，传入 NULL 表示设置为顶层控件。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_setParent_2(XWidget* self, XWidget* parent);
/**
 * @brief      返回子坐标命中控件（对标 QWidget::childAt(const QPoint&)）。
 * @warning    返回值是**内部借用指针**：调用方不得释放、不得修改。
 */
XWidget* XWidget_childAt(const XWidget* self, const XPoint* point);
/**
 * @brief      返回子坐标命中控件（整数坐标版本）。
 * @warning    返回值是**内部借用指针**：调用方不得释放、不得修改。
 */
XWidget* XWidget_childAt_2(const XWidget* self, int x, int y);
/**
 * @brief      返回全局坐标命中控件（遍历顶层控件，对标 QWidget::childAt 全局语义）。
 * @warning    返回值是**内部借用指针**：调用方不得释放、不得修改。
 */
XWidget* XWidget_childAtGlobal(const XWidget* self, const XPoint* globalPoint);
/**
 * @brief      返回控件形状遮罩（对标 QWidget::mask）。
 * @param      self 目标控件；可为 NULL。
 * @return     遮罩区域深拷贝（空区域表示未设置掩码）；调用方需使用
 *             XRegion_deinit 释放。
 */
XRegion XWidget_mask(const XWidget* self);
/**
 * @brief      返回控件形状遮罩的**只读借用**（与 XWidget_mask 成对）。
 * @details    返回控件内部遮罩区域的借用指针；调用方**不得释放、不得修改**。
 *             指针在 XWidget_setMask/setMask_2/clearMask 调用后失效。
 * @param      self 目标控件；可为 NULL。
 * @return     内部遮罩区域的借用指针（const）；入参非法返回 NULL。
 * @warning    返回值归对象所有：调用方不得释放、不得修改。
 */
const XRegion* XWidget_mask_const(const XWidget* self);
/**
 * @brief      判断控件是否设置了形状遮罩（对标 mask().isEmpty()）。
 * @param      self 目标控件；可为 NULL。
 * @return     遮罩非空返回 true，否则返回 false。
 */
bool XWidget_hasMask(const XWidget* self);
/**
 * @brief      设置控件形状遮罩（对标 QWidget::setMask(const QRegion&)）。
 * @details    遮罩影响命中测试与绘制裁剪：区域外的点不命中该控件及后代，
 *             绘制递归时区域按遮罩裁剪。顶层控件在拥有窗口句柄时同步
 *             推送 XWindow_setMask（原生窗口遮罩）。传入 NULL 或空区域
 *             等价于清除遮罩。
 * @param      self 目标控件；可为 NULL。
 * @param      region 遮罩区域（控件自身坐标）；可为 NULL 清除。
 * @return     无返回值。
 */
void XWidget_setMask(XWidget* self, const XRegion* region);
/**
 * @brief      设置控件形状遮罩（单色位图重载；对标 QWidget::setMask(
 *             const QBitmap&)）。
 * @details    按 qwidget.cpp:13193（Qt 6.8）语义：位图中**置位像素**
 *             （color1，黑色）构成遮罩区域，透明/未置位像素不参与遮罩。
 *             转换后与区域版 setMask 走同一路径（命中测试/绘制裁剪/原生
 *             窗口同步）。位图为空（NULL 或尺寸为 0）时等价清除遮罩。
 * @param      self 目标控件；可为 NULL。
 * @param      bitmap 单色位图借用指针；可为 NULL（等价清除遮罩）。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_setMask_2(XWidget* self, const XBitmap* bitmap);
/**
 * @brief      清除控件形状遮罩（对标 QWidget::clearMask）。
 * @param      self 目标控件；可为 NULL。
 * @return     无返回值。
 */
void XWidget_clearMask(XWidget* self);
/**
 * @brief      返回所有子控件外接矩形（对标 QWidget::childrenRect）。
 * @param      self 目标控件；可为 NULL。
 * @return     可见非窗口子控件的外接矩形；没有符合条件的子控件返回空矩形。
 */
XRect XWidget_childrenRect(const XWidget* self);
/**
 * @brief      返回所有子控件区域并集（对标 QWidget::childrenRegion）。
 * @param      self 目标控件；可为 NULL。
 * @return     可见非窗口子控件区域的深拷贝；调用方需使用 XRegion_deinit 释放。
 */
XRegion XWidget_childrenRegion(const XWidget* self);
/**
 * @brief      返回所有子控件区域并集的**只读借用**（与 XWidget_childrenRegion
 *             成对）。
 * @details    返回内部缓存区域的借用指针；调用方**不得释放、不得修改**。
 *             指针在下一次调用本接口或控件销毁后失效。
 * @param      self 目标控件；可为 NULL。
 * @return     内部缓存区域的借用指针（const）；入参非法返回 NULL。
 * @warning    返回值归对象所有：调用方不得释放、不得修改，也不得在
 *             下一次调用本接口后继续持有。
 */
const XRegion* XWidget_childrenRegion_const(const XWidget* self);
/**
 * @brief      判断 child 是否为本控件的后代（对标 QWidget::isAncestorOf）。
 * @param      self 作为祖先的控件；可为 NULL。
 * @param      child 待判断的控件；可为 NULL。
 * @return     child 等于 self 或位于同一窗口的后代链时返回 true，否则返回 false。
 */
bool XWidget_isAncestorOf(const XWidget* self, const XWidget* child);

/**
 * @brief      模态阻断单源谓词（对标 QGuiApplicationPrivate::isWindowBlocked
 *             的 blockingWindow 返回形态；2026-11-24 窗口模态收口批）。
 * @details    应用模态在册（XWidget_setApplicationModalWidget）时优先按
 *             应用模态口径：返回模态顶层自身以外的阻断窗（原口径不变）；
 *             缺位时按 WindowModal 在册表（窗形态控件可见且
 *             windowModality==WindowModal 时自动在册）——阻断窗口为
 *             「模态窗父窗子树内、非模态窗子树」的窗（Qt 文档口径：
 *             blocks its parent window, all its ancestors, and all their
 *             children；模态窗自身/后代/异根孤窗不阻断）。输入门
 *             （VXWidgetWindow_event/XWindowSystemInterface 悬停门）经
 *             本谓词取阻断窗；Popup 豁免留在各门调用点（历史口径）。
 * @param      top 待判定的顶层控件；可为 NULL（返回 NULL）。
 * @return     阻断 top 的模态窗口（借用指针）；不阻断返回 NULL。
 */
XWidget* XWidget_modalityBlockingTopFor(XWidget* top);
/* ==================== Z 序（对标 QWidget::raise/lower/stackUnder） ==================== */

/**
 * @brief      将控件提升到父控件的 Z 序顶部（对标 QWidget::raise）。
 * @details    顶层控件会请求原生窗口提升；普通子控件按绘制顺序移到
 *             兄弟控件最后，触发父控件按新顺序重绘并发送 ZOrderChange。
 * @param      self 目标控件；可为 NULL。
 * @return     无返回值。
 */
void XWidget_raise(XWidget* self);

/**
 * @brief      将控件降至父控件的 Z 序底部（对标 QWidget::lower）。
 * @details    顶层控件会请求原生窗口降低；普通子控件按绘制顺序移到
 *             兄弟控件最前，触发父控件按新顺序重绘并发送 ZOrderChange。
 * @param      self 目标控件；可为 NULL。
 * @return     无返回值。
 */
void XWidget_lower(XWidget* self);

/**
 * @brief      将控件放置到兄弟控件 other 之下（对标 QWidget::stackUnder）。
 * @param      self 目标控件；可为 NULL。
 * @param      other 同父控件；必须与 self 是同父兄弟，否则无操作。
 * @return     无返回值。
 */
void XWidget_stackUnder(XWidget* self, XWidget* other);

/**
 * @brief      返回所在顶层控件（对标 QWidget::window）。
 * @warning    返回值是**内部借用指针**：调用方不得释放、不得修改。
 */
XWidget* XWidget_window(const XWidget* self);
/** @brief 返回顶层控件窗口句柄（对标 QWidget::windowHandle；未显示前可为 NULL）。 */
XWindow* XWidget_nativeWindow(const XWidget* self);
/** @brief 返回顶层控件窗口句柄（别名，与 Qt 命名一致的 C 入口）。 */
XWindow* XWidget_windowHandle(const XWidget* self);
/**
 * @brief      返回控件的原生窗口 id（对标 QWidget::winId）。
 * @details    沿 nativeWindow → XWindow 两级跳转取原生窗口 id；顶层控件
 *             的桥接窗口尚未创建时，XWindow_winId 会惰性建柄（与 Qt
 *             winId() 强制建窗的语义一致）。【批5 new-code#9
 *             2026-11-06】实现恒沿顶层句柄取值（非顶层子控件亦取所在
 *             顶层窗口的原生 id，非 0）；无已建柄顶层时返回 0。
 *             原注释「非顶层控件返回 0」与实现相反，已订正。
 * @param      self 目标控件；可为 NULL。
 * @return     顶层原生窗口 id；无已建柄顶层或参数非法返回 0。
 * @note       与 Qt 的差异（架构性）：Qt 的 winId() 对 alien 子控件会
 *             **把该子控件变成 native**并返回它自己的 id；X 侧一棵树
 *             只有一个原生窗口（子控件画在顶层后备存储里），故 winId()
 *             恒沿顶层句柄取值。控件**自有**标识见
 *             XWidget_internalWinId，强制建窗见 XWidget_createWinId。
 */
XWindowId XWidget_winId(const XWidget* self);
/**
 * @brief      返回**已存在**的原生窗口 id，不创建窗口（对标 QWidget 的
 *             winId 只读变体）。
 * @details    沿 nativeWindow → XWindow 两级跳转调用 XWindow_winIdIfCreated；
 *             桥接窗口尚未创建时返回 0（不产生建窗副作用）。
 * @param      self 目标控件；可为 NULL。
 * @return     已存在的原生窗口 id；无句柄或参数非法返回 0。
 */
XWindowId XWidget_effectiveWinId(const XWidget* self);

/**
 * @brief      确保控件拥有窗口系统标识（对标 QWidget::createWinId，
 *             qwidget.cpp:2461 → QWidgetPrivate::createWinId :2390）。
 * @details    语义照 Qt：让控件「被窗口系统认识」（拿到窗口系统标识）。
 *             - 顶层控件：建桥接窗口 + 建原生句柄 ⇒ 之后
 *               XWidget_internalWinId 返回真实 id（posix = X11 Window
 *               id；win32 = HWND；无平台后端时框架回落自增虚拟 WId，
 *               见 XWindow.c:973 的既有降级口径）。
 *             - 子控件：**平台层无「子控件自有原生窗口」抽象**（X 架构
 *               一棵树只有一个原生窗口，子控件画在顶层后备存储里）⇒
 *               本入口确保其**所在顶层**的原生窗口存在，控件自有的
 *               标识仍为 0（对标 Qt 的 alien 子控件 data->winid==0）。
 *               该项登记为平台层缺口（见缺口台账），不硬造空壳。
 * @param      self 目标控件；可为 NULL（无操作）。
 */
void XWidget_createWinId(XWidget* self);

/**
 * @brief      返回控件**自有**的窗口系统标识（对标 QWidget::internalWinId，
 *             qwidget.h:220 行内实现 `return data->winid;`）。
 * @details    Qt 语义：控件自有原生窗口的标识；控件尚未创建时为 0。
 *             X 侧：只有顶层控件拥有自有原生窗口 ⇒ 顶层控件返回其
 *             桥接窗口已建柄的原生 id（**不建柄**，未建则 0）；子控件
 *             恒返回 0（X 无子控件自有原生窗口，平台层缺口）。
 * @param      self 目标控件；可为 NULL。
 * @return     控件自有的窗口系统标识；无自有原生窗口或参数非法返回 0。
 */
XWindowId XWidget_internalWinId(const XWidget* self);

/** @brief 返回最近的、具有系统窗口标识的祖先控件（对标 QWidget::nativeParentWidget）。
 * @details 本适配仅在顶层控件创建桥接窗口句柄后认为其具有系统标识；最近祖先
 *          句柄为空时返回 NULL（对标 Qt 对未创建本地窗口祖先的行为）。
 */
XWidget* XWidget_nativeParentWidget(const XWidget* self);
/**
 * @brief      返回顶层控件（对标已废弃的 QWidget::topLevelWidget，等价于 window()）。
 * @warning    返回值是**内部借用指针**：调用方不得释放、不得修改。
 */
XWidget* XWidget_topLevelWidget(const XWidget* self);

/* ==================== 屏幕归属（对标 QWidget::screen/setScreen） ==================== */

/**
 * @brief      返回控件所属屏幕（对标 QWidget::screen）。
 * @details    解析次序对齐 Qt 6.8（qwidget.cpp `QWidget::screen()`）：
 *             ① 本控件显式 XWidget_setScreen 过的屏幕；
 *             ② 所在顶层控件显式设置过的屏幕；
 *             ③ 顶层桥接窗口的屏幕（XWindow_screen，含平台上报）；
 *             ④ 进程主屏幕（XScreen_primaryScreen）。
 *             Qt 的 `screen()` 在没有任何显式归属时同样回落到
 *             `QGuiApplication::primaryScreen()`——即**恒有结果**（除进程
 *             连主屏幕都没有的极端情形）。
 * @param      self 目标控件；可为 NULL。
 * @return     屏幕借用指针；XSCREEN_ON=0 或入参非法返回 NULL。
 * @warning    返回值是**借用指针**：调用方不得释放；屏幕对象生命周期由
 *             屏幕注册表（XScreen_register）管理。
 */
XScreen* XWidget_screen(const XWidget* self);

/**
 * @brief      显式指定控件所属屏幕（对标 QWidget::setScreen）。
 * @details    Qt 6.8 语义：屏幕归属是**控件级**属性（QWidgetPrivate::
 *             associatedScreen），子控件经 `screen()` 沿父链/顶层解析自然
 *             继承；顶层控件另有桥接窗口（XWindow）的屏幕归属，本实现
 *             在顶层控件上同步转发 XWindow_setScreen，使窗口系统侧的屏幕
 *             与控件侧一致。传 NULL 清除显式归属（`screen()` 回落到顶层/
 *             主屏幕），与 Qt「setScreen(nullptr) 清空关联」一致。
 * @param      self 目标控件；可为 NULL。
 * @param      screen 屏幕借用指针；可为 NULL（清除显式归属）。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_setScreen(XWidget* self, XScreen* screen);

/* ==================== 坐标映射（对标 QWidget mapTo/mapFrom） ==================== */

/** @brief 映射本地坐标到全局（对标 QWidget::mapToGlobal）。 */
XPoint XWidget_mapToGlobal(const XWidget* self, const XPoint* local);
/** @brief 映射全局坐标到本地（对标 QWidget::mapFromGlobal）。 */
XPoint XWidget_mapFromGlobal(const XWidget* self, const XPoint* global);
/**
 * @brief      映射本地坐标到父控件（对标 QWidget::mapToParent）。
 * @param      self 目标控件；可为 NULL。
 * @param      local 目标控件本地坐标；可为 NULL。
 * @return     父控件坐标；参数无效时返回 (0,0)。
 */
XPoint XWidget_mapToParent(const XWidget* self, const XPoint* local);
/**
 * @brief      映射父控件坐标到本地（对标 QWidget::mapFromParent）。
 * @param      self 目标控件；可为 NULL。
 * @param      parent 父控件坐标；可为 NULL。
 * @return     目标控件本地坐标；参数无效时返回 (0,0)。
 */
XPoint XWidget_mapFromParent(const XWidget* self, const XPoint* parent);
/** @brief 映射本控件坐标到 target 控件（对标 QWidget::mapTo）。 */
XPoint XWidget_mapTo(const XWidget* self, const XWidget* target, const XPoint* local);
/** @brief 从 target 控件坐标映射到本控件（对标 QWidget::mapFrom）。 */
XPoint XWidget_mapFrom(const XWidget* self, const XWidget* source, const XPoint* local);

/* ==================== 窗口内容旋转（2026-10-18 新增） ==================== */

/**
 * @brief      设置顶层窗口的内容旋转角（0/90/180/270，顺时针）。
 * @details    转发到 XWindow_setContentRotation（只落请求角 + 发信号），
 *             本函数额外负责**重绘节奏**：置整帧脏闩并把整窗矩形
 *             （含 CSD 标题栏条带，m_contentsRect 已被边距扣掉）入脏区，
 *             等下一帧 PAINT 自然消费。刻意**不**同步调 flushBackingStore：
 *              - 层级不倒置（XWindow 低层不回调 XWidget 高层）；
 *              - 避开 flush 的 `!m_isWindow` / `!m_visible` 两个守卫
 *                （未建窗/隐藏时脏区自然积压，show 时与既有整窗 update
 *                一起补上）；
 *              - 不在 setter 里跑 paintEvent + present。
 *             返回 false 表示平台不支持或角度非法（此时无任何副作用）。
 * @param      self 目标控件（取其顶层窗口）；可为 NULL。
 * @param      deg   请求角度。
 * @return      生效返回 true；入参非法/平台不支持返回 false。
 */
bool XWidget_setContentRotation(XWidget* self, int deg);

/**
 * @brief      返回顶层窗口的**有效**内容旋转角（0/90/180/270）。
 * @details    转发 XWindow_contentRotationDegrees（纯读：平台不支持时
 *             返回 0，条件后来满足自动恢复）。
 * @param      self 目标控件；可为 NULL。
 * @return      有效角度；入参非法返回 0。
 */
int XWidget_contentRotationDegrees(const XWidget* self);

/* ==================== 可见性与窗口状态（对标 QWidget） ==================== */

/** @brief 查询生效可见状态（对标 QWidget::isVisible）。 */
bool XWidget_isVisible(const XWidget* self);
/** @brief 查询显式隐藏状态（对标 QWidget::isHidden）。 */
bool XWidget_isHidden(const XWidget* self);
/** @brief 相对指定祖先判断可见（对标 QWidget::isVisibleTo）。 */
bool XWidget_isVisibleTo(const XWidget* self, const XWidget* ancestor);
/**
 * @brief      设置显式可见状态（对标 QWidget::setVisible）。
 * @details    经 SetVisible 虚槽分派（子类可接管显隐时机，对标 Qt 的
 *             public virtual QWidget::setVisible）；show()/hide()/
 *             setHidden() 均走同一虚槽。
 * @param      self 目标控件；可为 NULL。
 * @param      visible true=显示，false=隐藏。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_setVisible(XWidget* self, bool visible);
/**
 * @brief      显示控件（对标 QWidget::show）。
 * @details    经 SetVisible 虚槽分派。窗口控件首次显示时按平台默认窗口态
 *             分流（XPlatformIntegration_defaultWindowState）。
 * @param      self 目标控件；可为 NULL。
 * @return     无返回值。
 */
void XWidget_show(XWidget* self);
/**
 * @brief      隐藏控件（对标 QWidget::hide）。
 * @details    经 SetVisible 虚槽分派。
 * @param      self 目标控件；可为 NULL。
 * @return     无返回值。
 */
void XWidget_hide(XWidget* self);
/**
 * @brief      按隐藏标志设置可见性（对标 QWidget::setHidden）。
 * @param      self 目标控件；可为 NULL。
 * @param      hidden 为 true 隐藏，为 false 显示。
 * @return     无返回值。
 */
void XWidget_setHidden(XWidget* self, bool hidden);
/** @brief 显示并恢复窗口化（对标 QWidget::showNormal）。 */
void XWidget_showNormal(XWidget* self);
/** @brief 显示并最小化（对标 QWidget::showMinimized）。 */
void XWidget_showMinimized(XWidget* self);
/** @brief 显示并最大化（对标 QWidget::showMaximized）。 */
void XWidget_showMaximized(XWidget* self);
/** @brief 显示并全屏（对标 QWidget::showFullScreen）。 */
void XWidget_showFullScreen(XWidget* self);
/** @brief 查询是否最小化（对标 QWidget::isMinimized）。 */
bool XWidget_isMinimized(const XWidget* self);
/** @brief 查询是否最大化（对标 QWidget::isMaximized）。 */
bool XWidget_isMaximized(const XWidget* self);
/** @brief 查询是否全屏（对标 QWidget::isFullScreen）。 */
bool XWidget_isFullScreen(const XWidget* self);
/** @brief 查询是否活动窗口（对标 QWidget::isActiveWindow）。 */
bool XWidget_isActiveWindow(const XWidget* self);
/**
 * @brief      查询是否模态（对标 QWidget::isModal）。
 * @details    Qt 语义：读**自身**的窗口模态（qwidget.h:818-819）——
 *             普通子控件默认 NonModal，恒返回 false（模态对话框内的
 *             子控件在 Qt 返回 false）。需要"所在窗口是否模态"语义时
 *             请用 XWidget_isWindowModal。
 * @param      self 目标控件；可为 NULL。
 * @return     本控件窗口模态非 NonModal 时返回 true，否则返回 false。
 */
bool XWidget_isModal(const XWidget* self);
/**
 * @brief      查询**所在顶层窗口**是否模态（窗口级模态语义）。
 * @details    本接口是 XWidget_isModal 的窗口级变体：读顶层控件的
 *             windowModality 与 WA_ShowModal 属性位。
 * @param      self 目标控件；可为 NULL。
 * @return     所在顶层窗口为模态时返回 true，否则返回 false。
 */
bool XWidget_isWindowModal(const XWidget* self);
/** @brief 查询窗口状态（对标 QWidget::windowState）。 */
XWindowStates XWidget_windowState(const XWidget* self);
/** @brief 设置窗口状态（对标 QWidget::setWindowState）。 */
void XWidget_setWindowState(XWidget* self, XWindowStates state);
/**
 * @brief      直接覆盖窗口状态（对标 QWidget::overrideWindowState）。
 * @param      self 目标控件；可为 NULL。
 * @param      state 新窗口状态，不向平台窗口请求状态改变。
 * @return     无返回值；normalGeometry 不因本调用改变。
 */
void XWidget_overrideWindowState(XWidget* self, XWindowStates state);
/** @brief 查询窗口模态（对标 QWidget::windowModality）。 */
XWindowModality XWidget_windowModality(const XWidget* self);
/** @brief 设置窗口模态（对标 QWidget::setWindowModality）。
 * @details 【2026-12-10 提为虚槽】经 EXWidget_SetWindowModality 槽位
 *          分派（槽位为空回落基类默认实现）。Qt 6.8 中 QMessageBox 以
 *          同名成员函数遮蔽基类（qmessagebox.cpp:2721-2730：基类收口
 *          → setParent(parent, Sheet/Dialog) 全量替换窗口 flags →
 *          重设默认按钮并移焦点），X 侧由 XMessageBox 覆写本槽兑现。 */
void XWidget_setWindowModality(XWidget* self, XWindowModality modality);
/** @brief 请求激活顶层窗口（对标 QWidget::activateWindow）。 */
void XWidget_activateWindow(XWidget* self);
/** @brief 关闭控件（对标 QWidget::close；closeEvent 未接受时返回 false）。 */
bool XWidget_close(XWidget* self);

/* ==================== 标题/图标/透明度（对标 QWidget 窗口装饰） ==================== */

/**
 * @brief      查询窗口标题（对标 QWidget::windowTitle）。
 * @param      self 目标控件；可为 NULL。
 * @return     内部标题字符串的借用指针；未设置或入参非法返回 NULL。
 * @warning    返回值归对象所有：调用方不得释放、不得修改；控件重新设置
 *             标题后指针失效。
 */
const XString* XWidget_windowTitle(const XWidget* self);
/** @brief 设置窗口标题（对标 QWidget::setWindowTitle；顶层同步到桥接窗口）。 */
void XWidget_setWindowTitle(XWidget* self, const XString* title);
/** @brief 设置窗口标题（UTF-8 便捷重载；2026-10-08 补声明——此前仅在
 *         XWidget.c 定义，MSVC 下调用处触发 C4013 隐式声明）。 */
void XWidget_setWindowTitle_2(XWidget* self, const char* utf8);
/**
 * @brief      查询窗口图标文本（对标已废弃的 QWidget::windowIconText）。
 * @param      self 目标控件；可为 NULL。
 * @return     内部图标文本的借用指针；未设置或入参非法返回 NULL。
 * @warning    返回值归对象所有：调用方不得释放、不得修改；控件重新设置
 *             图标文本后指针失效。
 */
const XString* XWidget_windowIconText(const XWidget* self);
/**
 * @brief      设置窗口图标文本（对标已废弃的 QWidget::setWindowIconText）。
 * @details    值语义（null 与空串相等）同值早退，不派发 IconTextChange、
 *             不发 windowIconTextChanged（qwidget.cpp:6108-6109）；继续
 *             路径存值后向控件派发 IconTextChange、随后发信号，并在
 *             **顶层且有桥接窗口**时把 "[*]" 按 windowModified 展开写入
 *             桥接窗口图标文本（xcb 写 EWMH `_NET_WM_ICON_NAME`），与标题
 *             共用展开口径（qwidget.cpp:6072-6077）。窗口未创建时只存值，
 *             创建期由建窗路径补推（qwidget.cpp:1233-1234）。
 */
void XWidget_setWindowIconText(XWidget* self, const XString* text);
/**
 * @brief      返回窗口图标（对标 QWidget::windowIcon）。
 * @details    生效语义与 Qt 6.8 一致：本控件显式设置过图标时返回自身图标；
 *             否则沿父链向顶层传播解析（子控件回链顶层已设图标）；链上
 *             全部为空时回落应用图标（XGuiApplication_windowIcon），应用
 *             未设置时返回空图标（XIcon_isNull 为真）。顶层控件的图标
 *             显示在标题栏（经桥接窗口 XWindow_setIcon 生效）。
 * @param      self 目标控件；可为 NULL。
 * @return     生效图标的 XIcon 值副本；内部为共享私有数据的引用计数拷贝，
 *             调用方使用完毕必须调用 XClassDeinit 释放（契约同
 *             XWidget_font）；空指针返回空图标。
 */
XIcon XWidget_windowIcon(const XWidget* self);
/**
 * @brief      设置窗口图标（对标 QWidget::setWindowIcon）。
 * @details    顶层控件且桥接窗口已创建时立即刷新平台窗口图标
 *             （XWindow_setIcon，标题栏生效）；窗口未创建时仅存值，惰性
 *             创建时由 XWidget_createWindow 携带。子控件设置只记录在自身
 *             （Qt 6 行为：不改动顶层平台图标），并作为 windowIcon 向上
 *             解析的最近命中点。icon 为 NULL 等价设置空图标（清除）。
 *             图标内容变化时发射 XWidget_windowIconChanged_signal。
 * @param      self 目标控件；可为 NULL。
 * @param      icon 新图标借用指针；可为 NULL 清除图标。
 * @return     无返回值；空指针不执行操作。
 */
void XWidget_setWindowIcon(XWidget* self, const XIcon* icon);
/**
 * @brief      查询窗口文件路径（对标 QWidget::windowFilePath）。
 * @param      self 目标控件；可为 NULL。
 * @return     内部文件路径的借用指针；未设置或入参非法返回 NULL。
 * @warning    返回值归对象所有：调用方不得释放、不得修改；控件重新设置
 *             文件路径后指针失效。
 */
const XString* XWidget_windowFilePath(const XWidget* self);
/** @brief 设置窗口文件路径（对标 QWidget::setWindowFilePath）。 */
void XWidget_setWindowFilePath(XWidget* self, const XString* path);
/** @brief 查询窗口不透明度（对标 QWidget::windowOpacity）。 */
double XWidget_windowOpacity(const XWidget* self);
/** @brief 设置窗口不透明度（对标 QWidget::setWindowOpacity）。 */
void XWidget_setWindowOpacity(XWidget* self, double opacity);
/** @brief 查询窗口已修改标志（对标 QWidget::isWindowModified）。 */
bool XWidget_isWindowModified(const XWidget* self);
/** @brief 设置窗口已修改标志（对标 QWidget::setWindowModified）。 */
void XWidget_setWindowModified(XWidget* self, bool modified);

/* ==================== 控件级自定义标题条（XGUI_CUSTOM_TITLEBAR_ON） ==================== */

#if XGUI_CUSTOM_TITLEBAR_ON
/**
 * @brief      设置控件级自定义标题条（控件级通用槽，任意控件可设）。
 * @details    消费者分层：同一槽位由控件角色决定消费行为——
 *             - 顶层窗口：条由窗口装饰系统接管为窗口标题条（内部联动
 *               XWindowDecoration_syncWindow 重钉几何；该调用对非顶层
 *               自短路）；
 *             - XDockWidget：条作为停靠标题条消费（XDockWidget 经宏
 *               复用本 API，见 XDockWidget_setTitleBarWidget）；
 *             - 无消费者的普通控件：仅存储，框架不做摆位与呈现。
 *             借用语义：bar 所有权不转移，释放责任归创建方；框架只挂载
 *             （挂为子控件并显式 show）与清指针。与 Qt
 *             QDockWidget::setTitleBarWidget 的差异：Qt 语义限于停靠
 *             面板标题条替换，本 API 提升为控件级通用槽并额外覆盖顶层
 *             窗口标题条定制（Qt 改窗口标题栏须经 QProxyStyle/自定义
 *             QStyle）；旧条处理与 Qt 一致——先隐藏，若曾挂到本控件则
 *             摘除父链归还创建方，不释放；传 NULL 摘除自定义条恢复默认。
 * @param      self 目标控件；可为 NULL（不执行任何操作）。
 * @param      bar 新标题条控件借用指针；挂入时其父链改挂到 self、窗口
 *             标志按子控件归一；与当前槽位相同指针时幂等短路；可为
 *             NULL 表示摘除当前条恢复默认标题条。
 * @return     无返回值。
 * @warning    bar 生命周期由创建方负责：宿主控件析构时框架会在级联删子
 *             前把条解挂归还（不随宿主删除），创建方此后自行释放；控件
 *             树槽位不随值拷贝/移动，XClassCopy/XClassMove 后新对象槽位为空。
 * @warning    顶层窗口消费场景（self 为顶层控件）要求 bar 派生自
 *             XTitleBar：装饰路径的类型化操作（命中测试虚槽/活动子控件
 *             注入/选项组装）按 XTitleBar 布局访问条控件，挂载非派生控
 *             件时装饰系统降级为仅摆位与纯子控件放行（无装饰按钮命中、
 *             无按住/悬停状态注入，动态校验见 XTitleBar_isBar）；
 *             XDockWidget 等停靠消费与无消费者普通控件无此类型限制。
 */
void XWidget_setTitleBarWidget(XWidget* self, XWidget* bar);
/**
 * @brief      查询控件级自定义标题条（借用指针）。
 * @param      self 目标控件；可为 NULL。
 * @return     返回当前挂载的自定义标题条借用指针；未设置或空指针返回
 *             NULL。返回指针归创建方所有，调用方不得释放。
 * @warning    借用槽不追踪销毁：创建方释放条控件前必须先以 NULL 调用
 *             XWidget_setTitleBarWidget 清槽，否则本查询返回悬挂指针。
 */
XWidget* XWidget_titleBarWidget(const XWidget* self);
#endif /* XGUI_CUSTOM_TITLEBAR_ON */

/* ==================== 可用性与焦点（对标 QWidget） ==================== */

/**
 * @brief      查询启用状态（对标 QWidget::isEnabled）。
 * @param      self 目标控件；可为 NULL。
 * @return     控件的 WA_Disabled 属性未置位时返回 true，否则返回 false。
 */
bool XWidget_isEnabled(const XWidget* self);
/**
 * @brief      设置启用状态（对标 QWidget::setEnabled）。
 * @param      self 目标控件；可为 NULL。
 * @param      enabled 为 true 启用，为 false 禁用；状态递归传播到子控件。
 * @return     无返回值；显式禁用的子控件在父控件恢复启用时保持禁用。
 */
void XWidget_setEnabled(XWidget* self, bool enabled);
/**
 * @brief      设置禁用状态（对标 QWidget::setDisabled）。
 * @param      self 目标控件；可为 NULL。
 * @param      disabled 为 true 禁用，为 false 启用。
 */
void XWidget_setDisabled(XWidget* self, bool disabled);
/**
 * @brief      相对指定祖先判断启用（对标 QWidget::isEnabledTo）。
 * @param      self 待判断控件；可为 NULL。
 * @param      ancestor 限定检查范围的祖先；可为 NULL 表示检查至顶层。
 * @return     self 及其同一窗口内、截至 ancestor 之前的控件链均未显式禁用时返回 true。
 */
bool XWidget_isEnabledTo(const XWidget* self, const XWidget* ancestor);
/** @brief 查询焦点策略（对标 QWidget::focusPolicy）。 */
XWidgetFocusPolicy XWidget_focusPolicy(const XWidget* self);
/** @brief 设置焦点策略（对标 QWidget::setFocusPolicy）。 */
void XWidget_setFocusPolicy(XWidget* self, XWidgetFocusPolicy policy);
/** @brief 查询是否持有焦点（对标 QWidget::hasFocus）。 */
bool XWidget_hasFocus(const XWidget* self);
/**
 * @brief      返回顶层控件的焦点控件（对标 QWidget::focusWidget）。
 * @warning    返回值是**内部借用指针**：调用方不得释放、不得修改。
 */
XWidget* XWidget_focusWidget(const XWidget* self);
/** @brief 返回焦点链中的下一个控件（对标 QWidget::nextInFocusChain）。
 * @details 先返回显式 setTabOrder 的 next 链接；未设置（或链已失效）时按文档序
 *          返回同窗下一个可 Tab 聚焦控件；不改变焦点。无候选返回 NULL。
 */
XWidget* XWidget_nextInFocusChain(const XWidget* self);
/** @brief 返回焦点链中的上一个控件（对标 QWidget::previousInFocusChain）。
 * @details 语义同 XWidget_nextInFocusChain，方向相反；不改变焦点。
 */
XWidget* XWidget_previousInFocusChain(const XWidget* self);
/**
 * @brief      请求焦点（对标 QWidget::setFocus()，原因为 Other）。
 * @param      self 请求焦点的控件；可为 NULL。
 * @return     无返回值；禁用控件或无顶层窗口时不改变焦点。
 */
void XWidget_setFocus(XWidget* self);
/**
 * @brief      请求焦点并指定原因（对标 QWidget::setFocus(Qt::FocusReason)
 *             的带原因重载）。
 * @details    无参版 XWidget_setFocus 恒以 XFocusReason_Other 调用本接口；
 *             子类若需区分焦点变更原因，覆写/调用本接口即可。
 * @param      self 请求焦点的控件；可为 NULL。
 * @param      reason 焦点变化原因。
 * @return     无返回值；禁用控件或无顶层窗口时不改变焦点。
 */
void XWidget_setFocus_2(XWidget* self, XFocusReason reason);
/**
 * @brief      清除焦点（对标 QWidget::clearFocus）。
 * @param      self 待清除焦点的控件；可为 NULL。
 * @return     无返回值；当前控件不持有焦点时不执行操作。
 */
void XWidget_clearFocus(XWidget* self);
/**
 * @brief      返回焦点代理（对标 QWidget::focusProxy）。
 * @param      self 目标控件；可为 NULL。
 * @return     当前焦点代理；未设置或入参非法返回 NULL。
 */
XWidget* XWidget_focusProxy(const XWidget* self);
/**
 * @brief      设置焦点代理（对标 QWidget::setFocusProxy）。
 * @details    调用 setFocus()/hasFocus()/clearFocus() 时按 Qt 语义操作最深
 *             焦点代理（而非控件自身）；代理销毁时自动摘除，避免悬空引用。
 *             接受 NULL 清除代理；拒绝形成焦点代理环。自有控件的焦点仅
 *             在代理与当前全局焦点为同一控件时保持；本适配不重排焦点链
 *             中复合控件的位置。
 * @param      self 目标控件；可为 NULL。
 * @param      proxy 新的焦点代理；可为 NULL 清除。
 * @return     无返回值。
 */
void XWidget_setFocusProxy(XWidget* self, XWidget* proxy);
/**
 * @brief      把焦点移动到下一个子控件（对标 QWidget::focusNextChild）。
 * @details    Qt 口径：focusNextChild() 是 focusNextPrevChild(true) 的
 *             inline 包装（qwidget.h:728）——遍历决定权上交所在顶层
 *             窗口，以**窗口当前焦点控件**为起点续链（qwidget.cpp:6816-6820
 *             + qapplication.cpp:1975-1977），而非以调用者为起点。
 *             经 FocusNextPrevChild 虚槽分派（子类可接管遍历顺序）。
 * @param      self 发起遍历的控件；可为 NULL。
 * @return     成功切换焦点返回 true，否则返回 false。
 */
bool XWidget_focusNextChild(XWidget* self);
/**
 * @brief      把焦点移动到上一个子控件（对标 QWidget::focusPreviousChild）。
 * @details    Qt 口径：focusPreviousChild() 是 focusNextPrevChild(false) 的
 *             inline 包装（qwidget.h:729），同上以窗口当前焦点控件为起点。
 *             经 FocusNextPrevChild 虚槽分派。
 * @param      self 发起遍历的控件；可为 NULL。
 * @return     成功切换焦点返回 true，否则返回 false。
 */
bool XWidget_focusPreviousChild(XWidget* self);

/**
 * @brief      设置两个控件的 Tab 顺序（对标 QWidget::setTabOrder）。
 * @details    两个控件必须位于同一顶层窗口且焦点策略不为 NoFocus；
 *             链按“first 之后是 second”建立，后续调用会逐段覆盖前次设置。
 *             C 适配实现只维护显式 next/prev 单跳链接，未设置链接的
 *             控件继续按文档顺序导航。
 * @param      first 先获得焦点的控件；可为 NULL。
 * @param      second 紧随 first 获得焦点的控件；可为 NULL。
 * @return     无返回值；参数无效或非同窗时无操作。
 */
void XWidget_setTabOrder(XWidget* first, XWidget* second);

/** @brief 查询鼠标跟踪（对标 QWidget::hasMouseTracking）。 */
bool XWidget_hasMouseTracking(const XWidget* self);
/** @brief 设置鼠标跟踪（对标 QWidget::setMouseTracking）。 */
void XWidget_setMouseTracking(XWidget* self, bool enable);
/**
 * @brief      查询鼠标是否位于控件内（对标 QWidget::underMouse）。
 * @param      self 目标控件；可为 NULL。
 * @return     最近一次进入事件后尚未离开时返回 true，否则返回 false。
 */
bool XWidget_underMouse(const XWidget* self);
/** @brief 查询板绘跟踪（对标 QWidget::hasTabletTracking）。 */
bool XWidget_hasTabletTracking(const XWidget* self);
/** @brief 设置板绘跟踪（对标 QWidget::setTabletTracking）。 */
void XWidget_setTabletTracking(XWidget* self, bool enable);
/** @brief 查询接受拖放（对标 QWidget::acceptDrops）。 */
bool XWidget_acceptDrops(const XWidget* self);
/** @brief 设置接受拖放（对标 QWidget::setAcceptDrops）。 */
void XWidget_setAcceptDrops(XWidget* self, bool enable);

/**
 * @brief      抓取鼠标输入（对标 QWidget::grabMouse）。
 * @details    抓取后该控件所在顶层窗口的指针事件直接投递给抓取控件，不再按命中
 *              测试分派；需控件为可见状态。入参非法或无顶层窗口时不操作。
 * @param      self 目标控件；可为 NULL。
 * @return     无返回值。
 */
void XWidget_grabMouse(XWidget* self);
/**
 * @brief      抓取鼠标输入并指定光标（对标 QWidget::grabMouse 的带光标
 *             重载）。
 * @details    抓取期间套用指定光标（拖拽换光标的嵌入式常用路径）；
 *             releaseMouse 时复位为控件自身光标。抓取语义与无参版一致
 *             （可见性/顶层窗口前置条件同）。
 * @param      self 目标控件；可为 NULL。
 * @param      cursor 抓取期间使用的光标（值拷贝）；可为 NULL（等价无参版，
 *             不改光标）。
 * @return     无返回值；参数无效或无顶层窗口时不操作。
 */
void XWidget_grabMouse_2(XWidget* self, const XCursor* cursor);
/** @brief 释放鼠标抓取（对标 QWidget::releaseMouse；仅当 self 为当前抓取者时生效）。 */
void XWidget_releaseMouse(XWidget* self);
/**
 * @brief      「窗口域」抓取鼠标输入（对标 Qt 弹层的窗口级抓取语义：
 *             QGuiApplicationPrivate::grabForPopup 对弹层原生窗
 *             setMouseGrabEnabled）。
 * @details    与 grabMouse（控件级：抓取控件直投、绕过命中测试）不同，
 *             窗口域只把**其它顶层窗口**收到的指针事件改道进本控件所在
 *             顶层窗口；窗内事件照常按命中测试分派给子控件。供「弹层含
 *             真子控件（复选框/滚动条）、不能吞掉子控件事件、又要点窗口
 *             外收层」的弹层使用（如 HsfMultiSelect 勾选浮层）。
 *             控件级与窗口域两登记同时在位时，控件级抓取优先；两本账
 *             互不清对方（releaseMouse/releaseMouseWindowScope 各管各的）。
 *             需控件为可见状态（与 grabMouse 同前置）。控件隐藏或析构
 *             时登记自动摘除（XWidget_deactivateInputRegistrations）。
 * @param      self 目标控件；可为 NULL。
 * @return     无返回值。
 */
void XWidget_grabMouseWindowScope(XWidget* self);
/** @brief 释放「窗口域」鼠标抓取（仅当 self 为当前窗口域抓取者时生效；
 *         不影响控件级抓取登记，见 grabMouseWindowScope）。 */
void XWidget_releaseMouseWindowScope(XWidget* self);
/**
 * @brief      查询当前「窗口域」鼠标抓取控件。
 * @warning    返回值是**内部借用指针**：调用方不得释放、不得修改。
 */
XWidget* XWidget_mouseGrabberWindowScope(void);
/**
 * @brief      查询当前鼠标抓取控件（对标静态 QWidget::mouseGrabber）。
 * @warning    返回值是**内部借用指针**：调用方不得释放、不得修改。
 */
XWidget* XWidget_mouseGrabber(void);
/**
 * @brief      设置未处理触摸序列的 touch→mouse 仿真开关
 *             （对标 Qt AA_SynthesizeMouseForUnhandledTouchEvents）。
 * @details    默认开启：TouchBegin 未被任何控件接受时合成鼠标按下/
 *             移动/释放序列（坐标同触摸点，复用鼠标命中/派发管线）；
 *             控件显式接受触摸事件则该序列不仿真。切换只影响其后开始
 *             的触摸序列。
 * @param      on true 开启仿真（默认），false 关闭。
 * @return     无返回值。
 */
void XWidget_setTouchMouseSynthesisEnabled(bool on);
/** @brief 查询 touch→mouse 仿真开关（默认开启，见 setTouchMouseSynthesisEnabled）。 */
bool XWidget_touchMouseSynthesisEnabled(void);
/**
 * @brief      抓取键盘输入（对标 QWidget::grabKeyboard）。
 * @details    抓取后该控件所在顶层窗口的按键事件直接投递给抓取控件，优先于焦点控件。
 * @param      self 目标控件；可为 NULL。
 * @return     无返回值。
 */
void XWidget_grabKeyboard(XWidget* self);
/** @brief 释放键盘抓取（对标 QWidget::releaseKeyboard；仅当 self 为当前抓取者时生效）。 */
void XWidget_releaseKeyboard(XWidget* self);
/**
 * @brief      查询当前键盘抓取控件（对标静态 QWidget::keyboardGrabber）。
 * @warning    返回值是**内部借用指针**：调用方不得释放、不得修改。
 */
XWidget* XWidget_keyboardGrabber(void);

/* ==================== 快捷键（grabShortcut 族，对标 QWidget） ==================== */

/**
 * @brief      登记一条快捷键并返回其 id（对标 Qt 6.8
 *             `QWidget::grabShortcut(const QKeySequence &key,
 *             Qt::ShortcutContext context = Qt::WindowShortcut)`，
 *             qwidget.h:450 / qwidget.cpp:11896-11903）。
 * @details    语义：把「序列 + 上下文」登记进**进程内**快捷键表，按键
 *             命中时向本控件投递快捷键事件。本库的快捷键表就是既有的
 *             `XShortcut` 全局注册表（XShortcut.c 的 s_shortcutRegistry），
 *             不另建表：每次 grab 在本控件下创建一个**控件拥有的**
 *             `XShortcut` 子对象（XShortcut_create_3，上下文 = context），
 *             返回值即 `XShortcut_id()`——与 QShortcutMap 的
 *             `--currentId` 同号源（qshortcutmap.cpp:123-140 的
 *             `QShortcutEntry(..., --(d->currentId), true, matcher)`）。
 *             按键路径（XWidget_dispatchKeyEvent）命中后经
 *             `XShortcut_activate_2` 激活；激活槽向本控件投递一条
 *             「快捷键事件」（差异见下条）。
 *
 *             与 Qt 的**已知差异（本库没有 QShortcutEvent 事件类）**：
 *             Qt 的 `QShortcutMap::dispatchEvent` 向 owner 发
 *             `QShortcutEvent(keySequence, id, ambiguous)`
 *             （qshortcutmap.cpp:560-607）；本库没有该事件载荷类型，
 *             故复用既有 `XKeyEvent` 投递 **type ==
 *             XEVENT_TYPE_SHORTCUT 的 XKeyEvent**（`m_key` / `m_modifiers`
 *             = 命中序列首组组合）。接收侧在 `event()` 里按
 *             `XEvent_type(event) == XEVENT_TYPE_SHORTCUT` 判定即可（与
 *             Qt 侧 QAbstractButton/QLabel/QGroupBox/QTabBar 的
 *             `e->type() == QEvent::Shortcut` 写法同形）。**载荷里没有
 *             id / ambiguous 标志 / 完整 keySequence**：同一控件登记了
 *             同一按键的多条快捷键时无法区分是哪一条，歧义派发也无法
 *             置标志；需要这两项的调用方请直接用 `XShortcut` 对象。
 *             **同键多命中（歧义）的派发是真实行为差异，不能记作「与
 *             Qt 一致」**：Qt 6.8.3 的 `QShortcutMap::dispatchEvent` 每次
 *             按键只挑一个「下一个」启用登记件，**只向它的 owner 发一条**
 *             `QShortcutEvent`（qshortcutmap.cpp:560-607；605-606 的
 *             `sendEvent(next->owner, &se)`），ambiguous 位 =
 *             `enabledShortcuts > 1`，并靠 `ambigCount` 在同类登记件间
 *             **轮转**（qshortcutmap.cpp:575-587）。本库的
 *             `XShortcut_activate_2` 在歧义时对 registry 内**每个**命中
 *             登记件发 activatedAmbiguously
 *             （Src/XGui/Widget/XShortcut.c:695-723，歧义分支 709-721），
 *             故本槽**每次按键给每个所属控件各投一条**（集合广播，
 *             不轮转、无 ambiguous 位）。Qt 的 `grabShortcut` 文档注释虽写
 *             "sent to all the widgets"（qwidget.cpp:11880-11883），实现
 *             是轮转单发——按「Qt 实现 + 本机探针为准」以本条差异披露
 *             为准；要轮转单发须改 XShortcut 的派发口径（专项）。
 *
 *             id 语义：与 Qt QShortcutMap 一样按 `--currentId` 单调递减
 *             分配（XShortcut.c 的 s_shortcutNextId），**0 表示失败**、
 *             成功返回**非零**（通常为负）。调用方必须按 `!= 0` 判空，
 *             不要写 `> 0`（Qt 的 `if (id)` 判定同口径）。
 *
 *             context 取值见 XShortcutContext（XShortcut.h；数值与 Qt 6.8
 *             Qt::ShortcutContext 逐项一致）。越界值按缺省
 *             WindowShortcut 登记（Qt 的缺省形参同值）。
 *
 *             空序列返回 0 且不登记（qwidget.cpp:11899-11900
 *             `if (key.isEmpty()) return 0;`）。
 * @note       所有权：返回值是**纯整数 id，无所有权**；内部 XShortcut
 *             对象由本控件作为子对象拥有（随控件析构自动注销），调用方
 *             不要把它取出来释放。用完请配 `XWidget_releaseShortcut`。
 *             Qt 把 entry 的 owner 记为控件并在控件析构时统一摘除
 *             （qwidget.cpp:11920-11925 的告警说明「Qt 会在父控件析构时
 *             自动移除」），本库同构：XShortcut 子对象随对象树销毁，
 *             其析构自动从全局注册表注销。
 * @note       已知限制（沿用 XShortcut 的匹配口径，见 XShortcut.h 文件头
 *             @note）：匹配是**单事件**的，含多组组合的序列（如
 *             "Ctrl+O, Ctrl+S"）可登记但永不触发；本入口**不**启用平台
 *             原生抓键（XShortcut_setGlobal）——Qt 的 grabShortcut 同样
 *             只登记进程内快捷键表，不做全局热键。
 * @param      self 目标控件；可为 NULL（返回 0）。
 * @param      key 键序列借用指针（按值复制进内部对象）；NULL 或空序列
 *             返回 0。
 * @param      context XShortcutContext 枚举值（0..3）。
 * @return     非零 id 表示登记成功；0 表示失败（空序列/参数非法/分配
 *             失败）。
 */
int XWidget_grabShortcut(XWidget* self, const XKeySequence* key, int context);

/**
 * @brief      释放 grabShortcut 登记的快捷键（对标 Qt 6.8
 *             `QWidget::releaseShortcut(int id)`，qwidget.h:451 /
 *             qwidget.cpp:11920-11925）。
 * @details    在本控件的直接子对象里找到 `XShortcut_id()` == id 的
 *             grabShortcut 登记件并销毁——销毁即自动从 XShortcut 全局
 *             注册表注销，此后该序列不再命中本控件（除非还有同序列的
 *             其它快捷键）。**未知 id 一律忽略**（qwidget.cpp:11923-11924
 *             的 `if (id) ...removeShortcut(id, this, 0)` 对表内无此项
 *             时不动任何东西）。
 * @note       所有权：只销毁**本控件通过 grabShortcut 创建**的对象；id
 *             必须来自同一控件的 `XWidget_grabShortcut` 返回值。
 * @param      self 目标控件；可为 NULL（无操作）。
 * @param      id grabShortcut 返回的 id；0 或未知值无操作。
 * @return     无返回值。
 */
void XWidget_releaseShortcut(XWidget* self, int id);

/**
 * @brief      启用/禁用指定 id 的快捷键（对标 Qt 6.8
 *             `QWidget::setShortcutEnabled(int id, bool enable = true)`，
 *             qwidget.h:452 / qwidget.cpp:11939-11944）。
 * @details    转发到内部 XShortcut 的启用位（XShortcut_setEnabled）：
 *             禁用后按键匹配跳过该快捷键（xshortcut_accepts 的 enabled
 *             闸，对标 QShortcutMap::setShortcutEnabled qshortcutmap.cpp:
 *             194-222 只改 entry.enabled）——不激活、不投递快捷键事件；
 *             重新启用即恢复。**未知 id 一律忽略**。
 * @note       所有权：无。id 必须来自本控件的 XWidget_grabShortcut。
 * @param      self 目标控件；可为 NULL（无操作）。
 * @param      id grabShortcut 返回的 id；0 或未知值无操作。
 * @param      enabled true 启用，false 禁用。
 * @return     无返回值。
 */
void XWidget_setShortcutEnabled(XWidget* self, int id, bool enabled);

/**
 * @brief      设置指定 id 的快捷键是否接受自动重复（对标 Qt 6.8
 *             `QWidget::setShortcutAutoRepeat(int id, bool enable = true)`，
 *             qwidget.h:453 / qwidget.cpp:11954-11959）。
 * @details    转发到内部 XShortcut 的 autoRepeat 位（XShortcut_setAutoRepeat）。
 *             该位在按键派发点生效（XWidget_dispatchKeyEvent，对标
 *             QShortcutMap::dispatchEvent 的
 *             `e->isAutoRepeat() && !next->autorepeat` 守卫
 *             qshortcutmap.cpp:588-591）：关闭时**按住不放产生的重复键
 *             不激活该快捷键**（首次按下照常激活），按键本身不被消费，
 *             继续投递给焦点控件。缺省 true（与 Qt 的
 *             `QShortcutEntry(..., true, ...)` 同值）。**未知 id 一律忽略**。
 * @note       所有权：无。id 必须来自本控件的 XWidget_grabShortcut。
 * @param      self 目标控件；可为 NULL（无操作）。
 * @param      id grabShortcut 返回的 id；0 或未知值无操作。
 * @param      on true 允许自动重复（缺省），false 禁止。
 * @return     无返回值。
 */
void XWidget_setShortcutAutoRepeat(XWidget* self, int id, bool on);

/**
 * @brief      查询右键菜单策略（对标 QWidget::contextMenuPolicy）。
 * @param      self 目标控件；可为 NULL。
 * @return     当前上下文菜单策略；空指针返回 NoContextMenu。
 */
XWidgetContextMenuPolicy XWidget_contextMenuPolicy(const XWidget* self);
/**
 * @brief      设置右键菜单策略（对标 QWidget::setContextMenuPolicy）。
 * @param      self 目标控件；可为 NULL。
 * @param      policy 新上下文菜单策略。
 * @return     无返回值。
 */
void XWidget_setContextMenuPolicy(XWidget* self, XWidgetContextMenuPolicy policy);
/**
 * @brief      查询布局方向（对标 QWidget::layoutDirection）。
 * @param      self 目标控件；可为 NULL。
 * @return     当前生效布局方向；空指针返回从左到右。
 */
XWidgetLayoutDirection XWidget_layoutDirection(const XWidget* self);
/**
 * @brief      设置布局方向（对标 QWidget::setLayoutDirection）。
 * @param      self 目标控件；可为 NULL。
 * @param      direction 新布局方向。
 * @return     无返回值；会向未显式设置方向的子控件传播。
 */
void XWidget_setLayoutDirection(XWidget* self, XWidgetLayoutDirection direction);
/**
 * @brief      取消显式布局方向（对标 QWidget::unsetLayoutDirection）。
 * @param      self 目标控件；可为 NULL。
 * @return     无返回值；随后继承父控件方向或应用默认方向。
 */
void XWidget_unsetLayoutDirection(XWidget* self);
/**
 * @brief      查询是否从右到左布局（对标 QWidget::isRightToLeft）。
 * @param      self 目标控件；可为 NULL。
 * @return     布局方向为从右到左时返回 true，否则返回 false。
 */
bool XWidget_isRightToLeft(const XWidget* self);
/**
 * @brief      查询是否从左到右布局（对标 QWidget::isLeftToRight）。
 * @param      self 目标控件；可为 NULL。
 * @return     布局方向不是从右到左时返回 true，否则返回 false。
 */
bool XWidget_isLeftToRight(const XWidget* self);

/* ==================== 光标/提示/调色板（对标 QWidget） ==================== */

/** @brief 查询光标（对标 QWidget::cursor；未设置时返回 ArrowCursor）。 */
XCursor XWidget_cursor(const XWidget* self);
/** @brief 设置光标（对标 QWidget::setCursor；仅在 XCURSOR_ON 时有效）。 */
void XWidget_setCursor(XWidget* self, const XCursor* cursor);
/** @brief 清除自定义光标（对标 QWidget::unsetCursor）。 */
void XWidget_unsetCursor(XWidget* self);
/**
 * @brief      查询工具提示（对标 QWidget::toolTip）。
 * @param      self 目标控件；可为 NULL。
 * @return     内部工具提示文本的借用指针；未设置或入参非法返回 NULL。
 * @warning    返回值归对象所有：调用方不得释放、不得修改；控件重新设置
 *             工具提示后指针失效。
 */
const XString* XWidget_toolTip(const XWidget* self);
/** @brief 设置工具提示（对标 QWidget::setToolTip）。 */
void XWidget_setToolTip(XWidget* self, const XString* tip);
/** @brief 查询工具提示时长（毫秒；-1=按文本长度动态，对标 QWidget::toolTipDuration）。 */
int XWidget_toolTipDuration(const XWidget* self);
/** @brief 设置工具提示时长（对标 QWidget::setToolTipDuration）。 */
void XWidget_setToolTipDuration(XWidget* self, int msec);

/**
 * @brief      查询状态提示（对标 QWidget::statusTip；无则返回 NULL）。
 * @param      self 目标控件；可为 NULL。
 * @return     内部状态提示文本的借用指针；未设置或入参非法返回 NULL。
 * @warning    返回值归对象所有：调用方不得释放、不得修改。
 */
const XString* XWidget_statusTip(const XWidget* self);
/** @brief 设置状态提示（对标 QWidget::setStatusTip）。 */
void XWidget_setStatusTip(XWidget* self, const XString* tip);
/**
 * @brief      查询 What's This 帮助文本（对标 QWidget::whatsThis）。
 * @param      self 目标控件；可为 NULL。
 * @return     内部帮助文本的借用指针；未设置或入参非法返回 NULL。
 * @warning    返回值归对象所有：调用方不得释放、不得修改。
 */
const XString* XWidget_whatsThis(const XWidget* self);
/** @brief 设置 What's This 帮助文本（对标 QWidget::setWhatsThis）。 */
void XWidget_setWhatsThis(XWidget* self, const XString* text);
/**
 * @brief      查询无障碍名称（对标 QWidget::accessibleName）。
 * @param      self 目标控件；可为 NULL。
 * @return     内部无障碍名称的借用指针；未设置或入参非法返回 NULL。
 * @warning    返回值归对象所有：调用方不得释放、不得修改。
 */
const XString* XWidget_accessibleName(const XWidget* self);
/** @brief 设置无障碍名称（对标 QWidget::setAccessibleName）。 */
void XWidget_setAccessibleName(XWidget* self, const XString* name);
/**
 * @brief      查询无障碍描述（对标 QWidget::accessibleDescription）。
 * @param      self 目标控件；可为 NULL。
 * @return     内部无障碍描述的借用指针；未设置或入参非法返回 NULL。
 * @warning    返回值归对象所有：调用方不得释放、不得修改。
 */
const XString* XWidget_accessibleDescription(const XWidget* self);
/** @brief 设置无障碍描述（对标 QWidget::setAccessibleDescription）。 */
void XWidget_setAccessibleDescription(XWidget* self, const XString* description);
/**
 * @brief      查询窗口角色（对标 QWidget::windowRole）。
 * @param      self 目标控件；可为 NULL。
 * @return     内部窗口角色的借用指针；未设置或入参非法返回 NULL。
 * @warning    返回值归对象所有：调用方不得释放、不得修改。
 */
const XString* XWidget_windowRole(const XWidget* self);
/** @brief 设置窗口角色（对标 QWidget::setWindowRole；仅桌面窗口有效）。 */
void XWidget_setWindowRole(XWidget* self, const XString* role);
/** @brief 查询输入法提示位（对标 QWidget::inputMethodHints）。 */
XInputMethodHints XWidget_inputMethodHints(const XWidget* self);
/** @brief 设置输入法提示位（对标 QWidget::setInputMethodHints）。 */
void XWidget_setInputMethodHints(XWidget* self, XInputMethodHints hints);
/**
 * @brief      查询样式表文本（对标 QWidget::styleSheet；嵌入式默认空）。
 * @param      self 目标控件；可为 NULL。
 * @return     内部样式表文本的借用指针；未设置或入参非法返回 NULL。
 * @warning    返回值归对象所有：调用方不得释放、不得修改。
 */
const XString* XWidget_styleSheet(const XWidget* self);
/** @brief 设置样式表文本（对标 QWidget::setStyleSheet）。
 * @details 文本变更（含置空/NULL 清除）时：①废弃样式侧渲染规则缓存
 *          （deferred#4 闭环）；②清 qproperty-『已应用』账本并执行
 *          首次命中应用（对标 Qt setStyleSheet→repolish→polish 重跑
 *          QStyleSheetStyle::setProperties 的 qproperty 动态属性写入，
 *          qstylesheetstyle.cpp v6.8.3:2907-2924）；③调度整控件重绘——
 *          对标 Qt 中 repolish 后控件自我刷新的可见效果。 */
void XWidget_setStyleSheet(XWidget* self, const XString* styleSheet);
#if XSTYLE_ON
/**
 * @brief      应用控件样式表中的 qproperty-<名>:<值> 声明到对象动态属性
 *             （对标 QStyleSheetStyle::setProperties 的 XGui 等价钩子）。
 * @details    幂等：『已应用』账本（对象动态属性
 *             xgui.qss.qproperty.applied，对标 Qt setGeometry 以
 *             _q_stylesheet_* 保留动态属性记账的定式）在位即早退；
 *             XWidget_setStyleSheet 变更路径清账后调用本钩子实现
 *             「首次命中应用+每次样式表重设重置账本」。语义对标 Qt
 *             v6.8.3 qstylesheetstyle.cpp:2655-2714：每名取最终出现、
 *             按最终出现正序写入；末段带伪元素/伪类的规则不参与采集；
 *             值按 XObject 动态属性既有类型约定以字符串变体写入
 *             （Qt default 分支 decl.d->values.at(0).variant 口径，
 *             类型映射按现值元类型分派为本库声明级偏差——动态属性无
 *             元类型轨）。采集范围=控件自身样式表文本；应用级/祖先级
 *             表中的 qproperty 对标由级联 owner 收口。详见 XGui.md
 *             qproperty 战役条目。
 * @param      self 目标控件；可为 NULL（无操作）。
 * @return     无返回值。
 */
void XWidget_applyStyleSheetProperties(XWidget* self);
/**
 * @brief      返回控件当前样式（对标 QWidget::style）。
 * @details    控件级样式（setStyle 设置的借用指针）优先；未设置时回落
 *             XStyle_defaultStyle（安装 QSS 后即样式表样式），与 Qt 中
 *             style() 回落 QApplication::style() 的口径一致。
 * @param      self 目标控件；可为 NULL（返回默认样式）。
 * @return     样式对象借用指针；全局默认样式未就绪时可为 NULL。
 * @warning    返回值归对应样式对象所有，调用方不得释放。
 */
XStyle* XWidget_style(const XWidget* self);
/**
 * @brief      设置控件级样式（对标 QWidget::setStyle）。
 * @details    语义：旧样式 unpolish → 换指针 → 新样式 polish → 置位
 *             m_styleSet（对标 Qt::WA_SetStyle）→ 请求重绘。传 NULL
 *             表示清除控件级样式并回落到默认样式（对默认样式 polish）。
 *             与 Qt 一致，本函数不接管样式对象所有权：调用方负责其生命周期。
 *             注：绘制侧需经 XWidget_style(self) 取样式后才生效；尚未迁移
 *             的绘制点仍直接取 XStyle_defaultStyle。
 * @param      self 目标控件；可为 NULL（无操作）。
 * @param      style 样式对象借用指针；NULL 表示回落默认样式。
 * @return     无返回值。
 */
void XWidget_setStyle(XWidget* self, XStyle* style);
#endif /* XSTYLE_ON */
/**
 * @brief      返回控件字体副本（对标 QWidget::font）。
 * @details    深拷贝语义（Phase 3.2 裁定）：返回独立的 XFont 值对象，
 *             其家族/样式名字符串为独立 XString 对象（底层缓冲按
 *             XString COW 共享）——调用方使用完毕必须调用 XClassDeinit
 *             释放；若需就地改写家族/样式名，请先 XString_create_copy
 *             取得独立缓冲，避免就地改写触发 COW detach 影响他人。
 * @param      self 目标控件；可为 NULL。
 * @return     控件当前字体的独立副本；空指针返回默认构造字体。
 */
XFont XWidget_font(const XWidget* self);
/** @brief 设置控件字体（对标 QWidget::setFont）。 */
void XWidget_setFont(XWidget* self, const XFont* font);
/**
 * @brief      返回控件字体供文本测量（对标 QWidget::fontMetrics 的 C 适配）。
 * @details    Qt 中 QWidget::fontMetrics() 返回以 widget->font() 构造的
 *             QFontMetrics 只读度量对象；本仓库未建立 QFontMetrics 等价类，
 *             字体测量由 XPainter_textWidth/XPainter_textHeight/
 *             XPainter_textAscent 等以 XFont 为入参的自由函数承担，故本
 *             接口返回控件当前字体的 XFont 值拷贝作为测量凭据，调用方把
 *             副本传入上述测量函数即可获得与 Qt 等价的度量能力。控件未
 *             显式 setFont 时返回与 XWidget_font 相同的结果（默认构造字体）。
 * @param      self 目标控件；可为 NULL。
 * @return     控件当前字体的独立 XFont 副本；空指针返回默认构造字体。
 * @note       与 Qt 的承载差异：Qt 返回 QFontMetrics 对象并提供 width()/
 *             height()/ascent() 等度量成员，本适配返回 XFont 值拷贝，测量
 *             由调用方以 XPainter_textWidth/XPainter_textHeight 等接口完成；
 *             副本的家族/样式名为独立 XString 对象（底层缓冲 COW 共享），
 *             若需就地改写请先 XString_create_copy；使用完毕必须调用
 *             XClassDeinit 释放（与 XWidget_font 相同的深拷贝契约）。
 *             fontInfo() 采用同一 XFont 值拷贝方案提供（见
 *             XWidget_fontInfo；本仓库未建立 QFontInfo 等价承载类型）。
 */
XFont XWidget_fontMetrics(const XWidget* self);
/**
 * @brief      返回控件实际生效字体信息（对标 QWidget::fontInfo 的 C 适配）。
 * @details    Qt 中 QWidget::fontInfo() 返回以 widget->font() 交由字体
 *             子系统解析后的 QFontInfo（反映实际匹配到的字体家族/样式）；
 *             本仓库未建立字体替换/匹配引擎，XFont 即光栅化最终使用的
 *             字体描述，解析结果与控件字体一致，故按 XWidget_fontMetrics
 *             相同的 XFont 值拷贝方案返回，测量能力由调用方以
 *             XPainter_textWidth/XPainter_textHeight 等接口完成。
 * @param      self 目标控件；可为 NULL。
 * @return     控件实际生效字体的独立 XFont 副本；空指针返回默认构造字体。
 * @note       与 Qt 的承载差异：Qt 返回 QFontInfo 对象并提供 family()/
 *             pointSize()/italic() 等解析结果查询成员，本适配返回 XFont
 *             值拷贝；副本的家族/样式名为独立 XString 对象（底层缓冲 COW
 *             共享），若需就地改写请先 XString_create_copy；使用完毕必须调用
 *             XClassDeinit 释放（与 XWidget_font 相同的深拷贝契约）。
 */
XFont XWidget_fontInfo(const XWidget* self);
/** @brief 查询调色板（对标 QWidget::palette；未设置时返回应用调色板）。 */
XPalette XWidget_palette(const XWidget* self);
/** @brief 设置调色板（对标 QWidget::setPalette）。 */
void XWidget_setPalette(XWidget* self, const XPalette* palette);
/** @brief 查询背景颜色角色（对标 QWidget::backgroundRole）。 */
XPaletteColorRole XWidget_backgroundRole(const XWidget* self);
/** @brief 设置背景颜色角色（对标 QWidget::setBackgroundRole）。 */
void XWidget_setBackgroundRole(XWidget* self, XPaletteColorRole role);
/** @brief 查询前景颜色角色（对标 QWidget::foregroundRole）。 */
XPaletteColorRole XWidget_foregroundRole(const XWidget* self);
/** @brief 设置前景颜色角色（对标 QWidget::setForegroundRole）。 */
void XWidget_setForegroundRole(XWidget* self, XPaletteColorRole role);

/* ==================== 动作列表（对标 QWidget actions/addAction 族） ==================== */

/**
 * @brief      向动作列表尾部追加动作（对标 QWidget::addAction(QAction*)）。
 * @details    等价 insertAction(NULL, action)；同一动作已在列表中时先移除
 *             旧位置再追加（Qt：一个控件同一动作只保留一份）。追加后与
 *             动作的 destroyed 信号建立内部连接，并在本控件上派发
 *             XEVENT_TYPE_ACTION_ADDED 事件。
 * @param      self 目标控件；可为 NULL。
 * @param      action 动作借用指针；NULL 时不执行操作（Qt 打印告警后返回）。
 * @return     无返回值；动作所有权仍归调用方（控件不释放它）。
 */
void XWidget_addAction(XWidget* self, XAction* action);

/**
 * @brief      创建动作并追加到动作列表（对标 QWidget::addAction(const QString&)）。
 * @details    新建 XAction 并以其文本初始化，随后等价 addAction(action)；
 *             与 Qt 一致，新建动作以本控件为 QObject 父对象（随控件销毁），
 *             其所有权由控件承担。
 * @param      self 目标控件；可为 NULL。
 * @param      text 动作文本；可为 NULL（空文本动作）。
 * @return     新建并已加入列表的动作指针（借用）；self 为 NULL 或分配失败
 *             返回 NULL。
 * @note       返回指针的生命周期由控件（父对象）或调用方显式删除决定；
 *             调用方删除后控件列表会自动摘除该指针（destroyed 连接）。
 */
XAction* XWidget_addAction_2(XWidget* self, const XString* text);

/**
 * @brief      批量追加动作（对标 QWidget::addActions）。
 * @details    按 actions 顺序逐个等价 addAction(action)。
 * @param      self 目标控件；可为 NULL。
 * @param      actions 动作指针向量（元素类型 XAction*）借用指针；可为 NULL。
 * @return     无返回值；元素为 NULL 时跳过该元素。
 */
void XWidget_addActions(XWidget* self, const XVector* actions);

/**
 * @brief      在指定动作前插入动作（对标 QWidget::insertAction）。
 * @details    before 为 NULL 或不在本控件列表中时追加到尾部（Qt 语义）；
 *             同一动作已在列表中时先移除旧位置。插入后与动作的 destroyed
 *             信号建立内部连接，并在本控件上派发 XEVENT_TYPE_ACTION_ADDED
 *             事件。
 * @param      self 目标控件；可为 NULL。
 * @param      before 参照动作借用指针；NULL 表示追加到尾部。
 * @param      action 待插入动作借用指针；NULL 时不执行操作。
 * @return     无返回值；动作所有权仍归调用方。
 * @note       XGui 的 XEvent 无动作负载字段（无 Qt 的 QActionEvent 等价类），
 *             因此事件只携带类型（XEVENT_TYPE_ACTION_ADDED），子类无法从
 *             事件中读取 action/before；需要动作对象可在事件处理中查询
 *             XWidget_actions。
 */
void XWidget_insertAction(XWidget* self, XAction* before, XAction* action);

/**
 * @brief      批量插入动作（对标 QWidget::insertActions）。
 * @details    按 actions 顺序逐个 insertAction(before, action)；由于每次
 *             插入都在同一 before 之前，最终顺序与 actions 一致（Qt 行为）。
 * @param      self 目标控件；可为 NULL。
 * @param      before 参照动作借用指针；NULL 表示追加到尾部。
 * @param      actions 动作指针向量（元素类型 XAction*）借用指针；可为 NULL。
 * @return     无返回值；元素为 NULL 时跳过该元素。
 */
void XWidget_insertActions(XWidget* self, XAction* before, const XVector* actions);

/* ==================== 手势识别器订阅（对标 QWidget::grabGesture） ==================== */
#if XGESTURE_ON

/**
 * @brief      订阅手势识别器（对标 QWidget::grabGesture）。
 * @details    识别器识别成功后经事件循环把 XGestureEvent 投递到本控件，
 *             由本控件的 GestureEvent 虚槽消费（对标 Qt QEvent::Gesture）。
 *             订阅时自动把识别器的目标控件绑定为本控件；重复订阅同一
 *             识别器幂等（不重复入列）。
 * @param      self 目标控件；NULL 无操作。
 * @param recognizer 手势识别器借用指针；NULL 时不执行操作。
 * @return     无返回值；识别器对象所有权仍归调用方（控件只持有引用）。
 * @note       识别器由应用创建与销毁；控件析构时自动解除引用（不销毁
 *             识别器对象）。
 */
void XWidget_grabGesture(XWidget* self,
                         XGestureRecognizer* recognizer);

/**
 * @brief      解除手势识别器订阅（对标 QWidget::ungrabGesture）。
 * @param      self 目标控件；NULL 无操作。
 * @param recognizer 手势识别器借用指针；NULL 或未订阅时不执行操作。
 * @return     无返回值；识别器对象所有权仍归调用方。
 */
void XWidget_ungrabGesture(XWidget* self,
                           XGestureRecognizer* recognizer);

/**
 * @brief      解除本控件的全部手势识别器订阅。
 * @param      self 目标控件；NULL 无操作。
 * @return     无返回值；识别器对象所有权仍归调用方。
 */
void XWidget_clearGestureRecognizers(XWidget* self);
#endif /* XGESTURE_ON */

/**
 * @brief      从动作列表移除动作（对标 QWidget::removeAction）。
 * @details    仅移除列表中的借用指针并断开内部 destroyed 连接，不释放动作
 *             对象（Qt：QWidget 不拥有通过 addAction(QAction*) 加入的动作）；
 *             移除成功后在本控件上派发 XEVENT_TYPE_ACTION_REMOVED 事件。
 * @param      self 目标控件；可为 NULL。
 * @param      action 待移除动作借用指针；NULL 或不在列表中时不派发事件。
 * @return     无返回值。
 */
void XWidget_removeAction(XWidget* self, XAction* action);

/**
 * @brief      查询动作列表（对标 QWidget::actions）。
 * @details    Qt 返回内部动作列表的**值拷贝**（QList<QAction*>）；C 侧对应
 *             返回**新建**的 XVector（元素类型为 XAction* 借用指针）。
 *             控件不拥有通过 addAction 加入的动作对象，本函数也不转移元素
 *             所有权——调用方可安全释放返回的向量，但不得释放其中元素。
 * @param      self 目标控件；可为 NULL。
 * @return     新建的动作指针向量；self 为 NULL 时返回 NULL。
 * @note       **调用方负责**用 XClassDelete 释放返回的向量。
 */
XVector* XWidget_actions(const XWidget* self);

/* ==================== 输入法查询与区域设置（对标 QWidget inputMethodQuery/locale） ==================== */

#if XINPUTMETHOD_ON
/**
 * @brief      控件输入法查询虚槽签名（对标 QWidget::inputMethodQuery）。
 * @details    框架输入法路径（XInputMethod_defaultQueryHandler）把查询转发
 *             到焦点控件的 EXWidget_InputMethodQuery 虚槽；控件子类可经
 *             XVTABLE_OVERLOAD_DEFAULT(EXWidget_InputMethodQuery, ...) 重载
 *             以返回真实光标/环绕文本等属性。
 */
typedef XVariant* (*XWidgetInputMethodQuerySlot)(const XWidget* self,
                                                 XInputMethodQuery query);

/**
 * @brief      查询输入法所需信息（对标 QWidget::inputMethodQuery）。
 * @details    虚槽经 EXWidget_InputMethodQuery 分派；基类默认实现与
 *             Qt 6.8 QWidget::inputMethodQuery 默认实现一致：
 *             - XInputMethodQuery_ImCursorRectangle：返回 (width/2, 0, 1, height)
 *               的矩形（XRectF 承载，类型 XVariantType_User）；
 *             - XInputMethodQuery_ImInputItemClipRectangle：返回控件矩形的
 *               浮点副本（XRectF 承载，类型 XVariantType_User）；
 *             - XInputMethodQuery_ImHints：返回 inputMethodHints() 的整型值；
 *             - XInputMethodQuery_ImEnabled：返回 WA_InputMethodEnabled
 *               属性位（编辑控件 init 置位；opt-out=
 *               setAttribute(WA_InputMethodEnabled,false)）；
 *             - 其余查询项返回 NULL（等价 Qt 的无效 QVariant）。
 * @param      self 目标控件；可为 NULL。
 * @param      query 查询项（XInputMethodQuery 取值与 Qt::InputMethodQuery 一致）。
 * @return     新建的 XVariant（调用方用 XClassDelete 释放）；不支持的
 *             查询项、控件为 NULL 或分配失败返回 NULL。
 * @note       与 Qt 的差异：ImFont 返回 NULL（XGui 未建立字体变体类型）、
 *             ImAnchorPosition 不回落 ImCursorPosition（无光标位置概念的
 *             基类控件）、ImEnabled 在基类返回 WA_InputMethodEnabled 属性位
 *             而非无效变体（Qt 基类返回无效 QVariant、由 QEvent::
 *             InputMethodQuery 分发兜底回退 testAttribute(WA_InputMethod-
 *             Enabled)，qwidget.cpp:9064 口径；本适配单层合并该回退）。XGui 的
 *             平台输入法路径经 XInputMethodQueryHandler 回调（XInputMethod.h）；
 *             XGuiApplication_inputMethod() 自动注册的
 *             XInputMethod_defaultQueryHandler 按 focusObject 是否控件把
 *             查询转发到本接口（对标 Qt 向焦点对象发送 QInputMethodQueryEvent）。
 * @note       用户 2026-11-14 定案：虚函数入口只留 `_base`，函数体直接按
 *             EXWidget_InputMethodQuery 虚表槽分派（槽位为空回落基类
 *             默认实现）；不提供无后缀同名公开入口，也不通过另一函数
 *             二级转发。派生类业务实现仍是 static VX* 直挂虚表。
 */
XVariant* XWidget_inputMethodQuery_base(const XWidget* self, XInputMethodQuery query);

/**
 * @brief      请求输入法刷新微焦点（对标 QWidget::updateMicroFocus）。
 * @details    沿用 XWidget_setInputMethodHints 取输入法实例的既有路径，
 *             以查询掩码调用 XInputMethod_update，通知平台输入法刷新
 *             光标矩形/锚点/输入项裁剪矩形等微焦点信息。
 * @param      self 目标控件；可为 NULL。
 * @param      query 需要刷新的查询项（对标 Qt::InputMethodQuery；缺省
 *             语义为全部刷新）。
 * @return     无返回值；参数无效或输入法实例不可用时不执行操作。
 */
void XWidget_updateMicroFocus(XWidget* self, XInputMethodQuery query);
#endif /* XINPUTMETHOD_ON */

/**
 * @brief      查询控件生效的区域设置（对标 QWidget::locale）。
 * @details    XGui 未建立 XLocale 类型，区域设置以 BCP 47 / POSIX 名称
 *             字符串承载：显式设置过（XWidget_setLocale）时返回该名称；
 *             否则沿父链返回父控件解析结果（Qt：未设 WA_SetLocale 时继承
 *             父控件区域设置）；顶层控件未设置时返回 NULL（等价 Qt 的
 *             默认构造 QLocale，表示系统区域）。
 * @param      self 目标控件；可为 NULL。
 * @return     区域设置名称借用指针；未设置且无父控件设置时返回 NULL。
 * @note       返回值可能属于本控件或某祖先控件，调用方不得修改/释放；
 *             需要长期保存请自行 XString_create_copy。
 * @warning    返回值归对象所有：调用方不得释放、不得修改。
 */
const XString* XWidget_locale(const XWidget* self);

/**
 * @brief      设置控件区域设置（对标 QWidget::setLocale）。
 * @details    按深拷贝保存名称并置 WA_SetLocale 位；随后向本控件派发
 *             XEVENT_TYPE_LOCALE_CHANGE（进入 changeEvent）并把新区域设置
 *             传播给未显式设置区域的子控件（Qt 语义）。locale 为 NULL 时
 *             等价 XWidget_unsetLocale。
 * @param      self 目标控件；可为 NULL。
 * @param      locale 区域设置名称借用指针；可为 NULL（清除显式设置）。
 * @return     无返回值；与当前值相同时不动作。
 */
void XWidget_setLocale(XWidget* self, const XString* locale);

/**
 * @brief      清除显式区域设置（对标 QWidget::unsetLocale）。
 * @details    清除 WA_SetLocale 位与保存的名称，重新按父链解析区域设置，
 *             并向未显式设置区域的子控件传播（Qt：unsetLocale 后子控件
 *             跟随父控件）。
 * @param      self 目标控件；可为 NULL。
 * @return     无返回值；未显式设置过区域时不动作。
 */
void XWidget_unsetLocale(XWidget* self);

/* ==================== 绘制闭环（对标 QWidget update/repaint） ==================== */

/** @brief 查询更新使能（对标 QWidget::updatesEnabled）。 */
bool XWidget_updatesEnabled(const XWidget* self);
/** @brief 设置更新使能（对标 QWidget::setUpdatesEnabled）。 */
void XWidget_setUpdatesEnabled(XWidget* self, bool enable);
/** @brief 查询自动填充背景（对标 QWidget::autoFillBackground）。 */
bool XWidget_autoFillBackground(const XWidget* self);
/** @brief 设置自动填充背景（对标 QWidget::setAutoFillBackground）。 */
void XWidget_setAutoFillBackground(XWidget* self, bool enable);

/**
 * @brief      使控件及其子树完成 polish（对标 QWidget::ensurePolished）。
 * @details    顺序照 qwidget.cpp:10209-10235：① 置 m_polished 状态位
 *             （已 polish 则直接返回，幂等）；② 向本控件派发
 *             XEVENT_TYPE_POLISH 事件（子类可在此完成样式/度量准备）；
 *             ③ 递归对子控件执行同样流程（自本控件向下）；④ 向父控件
 *             派发 XEVENT_TYPE_CHILD_POLISHED 事件（通知父级子件已
 *             polish 完成）。消费方：XFrame（POLISH 时重算边框宽度）、
 *             XSplitter（CHILD_POLISHED 时补登记页签）。
 * @param      self 目标控件；可为 NULL。
 * @return     无返回值；参数无效时不执行操作。
 */
void XWidget_ensurePolished(XWidget* self);

/**
 * @brief      调度整控件重绘（对标 QWidget::update()）。
 * @details    updatesEnabled=0 时忽略；区域并入脏区并折算到顶层控件，
 *             随后向顶层桥接窗口投递 PAINT 事件；若未初始化应用/窗口，
 *             仅记录脏区（下次显示时一次性重绘）。
 */
void XWidget_update(XWidget* self);
/** @brief 调度指定矩形重绘（对标 QWidget::update(const QRect&)）。 */
void XWidget_updateRect(XWidget* self, const XRect* rect);
/** @brief 调度指定区域重绘（对标 QWidget::update(const QRegion&)）。 */
void XWidget_updateRegion(XWidget* self, const XRegion* region);
/** @brief 立即重绘整控件（对标 QWidget::repaint()；同步发送 PAINT 事件）。 */
void XWidget_repaint(XWidget* self);
/** @brief 立即重绘指定矩形（对标 QWidget::repaint(const QRect&)）。 */
void XWidget_repaintRect(XWidget* self, const XRect* rect);
/** @brief 立即重绘指定区域（对标 QWidget::repaint(const QRegion&)）。 */
void XWidget_repaintRegion(XWidget* self, const XRegion* region);

/* ==================== 子树静态层缓存（GPU 场景保留，M6） ==================== */
/* 语义：本控件及其全部可见后代只在**失效帧**重绘一次到一张离屏画布；
 * 其余帧整块回贴（GPU 会话下=一次纹理 quad，零子树原语提交）。
 * 正确性依据=Porter-Duff Over 结合律：静态层从全透明起画、只含子树输出，
 * 回贴到任意既有目标内容与逐控件直画等价。失效触发=本控件或任一后代
 * update（沿父链置脏）、显式 invalidate、控件尺寸变化；命中与重建都由
 * 下一次绘制惰性完成（不在 set/invalidate 里同步重绘）。
 * 开关：缺省只对**显式启用**的控件生效；环境变量 XGUI_STATIC_LAYER=0
 * 进程级关闭（回退直画，行为与未启用逐位一致）。 */

/**
 * @brief      启用/停用子树静态层缓存。
 * @details    启用后本控件+可见子树首次绘制建层，之后命中整块回贴；
 *             停用立即释放层画布并恢复逐控件直画。对顶层窗口（m_isWindow）
 *             无效：窗口像素归平台呈现链管理。
 * @param      self 目标控件；可为 NULL。
 * @param      enabled true 启用；false 停用并释放。
 * @return     无返回值；内存预算不足时启用状态保留但建层被拒（绘制回退直画）。
 */
void XWidget_setStaticLayerEnabled(XWidget* self, bool enabled);

/** @brief 查询子树静态层是否已启用（不含预算/环境闸的当前有效性）。 */
bool XWidget_isStaticLayerEnabled(const XWidget* self);

/**
 * @brief      使子树静态层失效（下一次绘制重建一次）。
 * @details    内容发生框架不可见的变化（自绘状态、外部资源）时显式调用；
 *             常规属性/几何/文本变化已经由 update() 链自动失效，无需调用。
 * @param      self 目标控件；可为 NULL（无操作）。
 */
void XWidget_invalidateStaticLayer(XWidget* self);

/** @brief 静态层进程级统计（门禁/回归观测；只读快照）。 */
typedef struct XWidgetStaticLayerStats
{
    unsigned long m_builds; /**< 累计重建次数（全量+增量；失效帧才增长）。 */
    unsigned long m_incrementalBuilds; /**< 其中**局部矩形**增量重建次数。 */
    long long     m_lastRebuildPixels; /**< 最近一次重建实际重绘的像素数
                                        *   （全量=层面积；增量=失效矩形容量和）。 */
    unsigned long m_hits;   /**< 累计命中回贴次数（稳态帧增长）。 */
    size_t        m_bytes;  /**< 当前层画布占用字节（预算记账同源）。 */
} XWidgetStaticLayerStats;

/**
 * @brief      读取静态层进程级统计。
 * @param      out 输出快照；NULL 不执行任何操作。
 */
void XWidget_staticLayerStats(XWidgetStaticLayerStats* out);
/** @brief 清零静态层统计（仅计数清零，不影响已建层与预算）。 */
void XWidget_resetStaticLayerStats(void);

/* [移除全局重绘节流 2026-11-08] 此处原有 XWidget_setMaxRepaintFps /
 * XWidget_maxRepaintFps 两个进程级帧节拍 API。时间闸实测造成两处回归
 * （帧耗时读数被污染成两帧间隔；XWindowType_Popup 弹层首帧被反复推后，
 * 下拉框弹层只见灰框不见选项），且 Qt 本身没有全局帧率闸（update() 只
 * 合并脏区、有脏区就画），故闸与 API 一并移除，见 XWidget.c
 * 「重绘请求收口」注。唯一调用方 HsfUi.c 的 2fps 设定同步删除。 */

/** @brief 计算控件当前实际可见区域（对标 QWidget::visibleRegion）。
 * @details 区域为本控件局部坐标：以自身 content rect 与自身 mask 求交后，沿父链
 *          逐级与祖先 content rect / mask 求交，最终转回局部坐标返回。近似实现
 *          不扣除同层不透明兄弟控件覆盖（Qt 的 subtractOpaqueSiblings），并如实
 *          保留该差异。
 * @param      self 目标控件；可为 NULL。
 * @return     可见区域的**深拷贝**（矩形数组为新分配的堆内存，**所有权转移
 *             给调用方**）；入参非法返回空区域。调用方必须在每一条出口
 *             调用一次 `XRegion_deinit(&region)` 释放，不得直接释放其内部
 *             的 `rects` 指针。
 * @note       高频路径若只需读取而不修改，应优先使用只读借用版接口
 *             XWidget_visibleRegion_const，避免每次调用一次 malloc +
 *             一次 free。
 * @see        约束文档「按值返回带堆资源的结构体：所有权归属」一节。
 */
XRegion XWidget_visibleRegion(const XWidget* self);

/**
 * @brief      返回控件可见区域的**只读借用**（对标 visibleRegion 的零拷贝
 *             读法；与 XWidget_visibleRegion 成对）。
 * @details    返回内部缓存区域的借用指针，调用方**不得释放、不得修改**；
 *             指针在下一次调用本接口或控件销毁后失效（缓存被覆写/释放）。
 *             适用于高频只读路径（绘制裁剪判定），避免每次调用一次
 *             malloc + 一次 free。
 * @param      self 目标控件；可为 NULL。
 * @return     内部缓存区域的借用指针（const）；入参非法返回 NULL。
 * @warning    返回值归对象所有：调用方不得释放、不得修改，也不得在
 *             下一次调用本接口后继续持有。
 */
const XRegion* XWidget_visibleRegion_const(const XWidget* self);

/** @brief 返回顶层控件的后备存储（对标 QWidget::backingStore；无则 NULL）。 */
XBackingStore* XWidget_backingStore(const XWidget* self);

/**
 * @brief      顶层桥接窗口→归属顶层控件反查。
 * @details    虚表同一性判定（仅 XWidgetWindow 桥接窗口有归属）；基类
 *             XWindow/非桥接窗口/悬垂借用一律 NULL。不依赖 XApplication
 *             顶层控件注册表——仅创建 XGuiApplication（未初始化
 *             XApplication 基层）的进程里该注册表恒空。
 * @param      window 桥接窗口指针；可 NULL。
 * @return     归属顶层控件（借用指针）；无归属返回 NULL。
 */
XWidget* XWidget_find(const XWindow* window);

/* ==================== 场景图代理 / 原生窗口嵌入容器（2026-11-23） ====================
 * 两条未实现 API 的真实补齐（对齐 Qt 6.8 qwidget.cpp:12489-12496
 * graphicsProxyWidget 回读、qwindowcontainer.cpp:182-197 createWindowContainer
 * 返回原 widget 或 new 容器）。前置声明在这里打破头文件互含：
 * XGraphicsProxyWidget.h 含本头，本头只前向声明代理类型。
 * 回指不扩 XWidget 结构体（避免公共头全树重编）：经 XObject 动态属性
 * "__xgui_proxy_widget__"（XVariant ptr）承载，键字面量与
 * XGraphicsProxyWidget.c 单一同源。
 */
typedef struct XGraphicsProxyWidget XGraphicsProxyWidget;

/**
 * @brief      场景图代理回读（对标 QWidget::graphicsProxyWidget）。
 * @details    Qt 6.8 qwidget.cpp:12489-12496 从 d->extra->proxyWidget 回读；
 *              X 侧从本控件的代理回指动态属性回读。控件被嵌入场景图（经
 *              XGraphicsProxyWidget_setWidget 挂接）后返回非空代理，未挂接
 *              或代理已撤销返回 NULL。借用指针：返回值归代理对象所有，
 *              调用方不得释放。
 * @param      self 目标控件；可为 NULL。
 * @return     挂接的代理（借用）；无则 NULL。
 */
XGraphicsProxyWidget* XWidget_graphicsProxyWidget(const XWidget* self);

#if XWINDOW_ON
/**
 * @brief      把原生窗口嵌入容器（对标 QWidget::createWindowContainer）。
 * @details    Qt 6.8 qwindowcontainer.cpp:182-197：若 window 是某 QWidget
 *              的原生窗口（QWidgetWindow），先把该 QWidget 重挂到 parent
 *              （`widget->setParent(parent)` :193）再返回它（:194），不建
 *              容器、flags 被忽略；否则 new QWindowContainer 包装。X 侧
 *              同语义：先经 XWidget_find（桥接窗口→归属顶层控件反查）命中
 *              归属控件，parent 非空时按 XWidget_setParent 重挂后再返回；
 *              否则新建 XWindowContainer（XWidget 派生，持有 window）包装。
 * @param      window 待嵌入的窗口（借用传入；新建容器分支所有权转移给
 *                     容器，命中原控件分支不取得所有权）；可为 NULL（返回 NULL）。
 * @param      parent 容器宿主控件借用指针；可为 NULL（命中分支保持原状）。
 * @param      flags  容器窗口标志（作为子控件通常传 0）。
 * @return     归属控件或新建容器（借用指针，归对象树/调用方管理）；失败 NULL。
 */
XWidget* XWidget_createWindowContainer(XWindow* window, XWidget* parent,
                                       XWidgetFlags flags);
#endif /* XWINDOW_ON */

/**
 * @brief      滚动控件内容（对标 QWidget::scroll(int dx, int dy)）。
 * @details    对标 Qt 6.8 语义：把控件可视内容向右平移 dx、向下平移 dy
 *             （负值反向），并把滚动露出/受影响的区域调度重绘。Qt 的
 *             scroll_sys 经平台后备存储做像素 blit 并只重绘露出带；本
 *             适配按任务裁定简化为"平移裁剪区域 + 调度重绘"——XGui 的
 *             绘制闭环由 paintEvent 从头重建、无像素 blit 通道，故把
 *             平移目标带（视口 ∩ 视口平移 (dx,dy)）与露出带
 *             （视口 − 视口平移 (-dx,-dy)）一并并入脏区，由下一次
 *             PAINT 事件重绘；已挂起在本控件的脏区随内容同步平移
 *             （对标 scrollRect 的脏区平移语义）。
 * @param      self 目标控件；可为 NULL。
 * @param      dx 水平滚动像素量；正值向右，负值向左。
 * @param      dy 垂直滚动像素量；正值向下，负值向上。
 * @return     无返回值；控件为 NULL、`(!updatesEnabled && 无子控件)`、
 *             不可见或 dx、dy 同时为 0 时不执行操作（qwidget.cpp:
 *             11089-11093 原文守卫——更新被禁用但**有子件**时仍平移子件）。
 * @note       简化项：无像素 blit，受影响区域整体重绘（不含 Qt 的位块
 *             搬运优化）；子控件按 Qt `QWidgetPrivate::scrollChildren` 口径
 *             随内容平移（Qt 6.8 实测：子控件 (10,10) 在 scroll(5,7) 后位于
 *             (15,17)；**显式隐藏的子控件同样平移**——Qt 只对
 *             `setWSGeometry()` 加 WA_WState_Created 门，crect/MoveEvent
 *             对全部非窗口子件执行），窗口子件不平移。区域版重载见
 *             XWidget_scrollRect（该版**不**移动子控件）。
 */
void XWidget_scroll(XWidget* self, int dx, int dy);

/**
 * @brief      滚动控件内容的指定区域（对标 QWidget::scroll(int, int,
 *             const QRect&)）。
 * @details    Qt 6.8 的 `scroll(int dx, int dy)` 是
 *             `scroll(dx, dy, QRect())` 的等价入口（qwidget.h:526-527），
 *             区域版把滚动/重绘范围收窄到 `rect`（控件局部坐标）。本实现
 *             用 `rect` 取代控件 `rect()` 作为视口：平移目标带
 *             （rect ∩ rect 平移 (dx,dy)）与露出带（rect − rect 平移
 *             (-dx,-dy)）并列入脏区，前置守卫与脏区平移语义同
 *             XWidget_scroll。**与两参版的关键差别**：Qt 6.8
 *             `QWidget::scroll(int,int,const QRect&)` 原文注明
 *             "does not move the children"（qwidget.cpp:11116-11120），
 *             本版同样**不移动子控件**（此前误与两参版共用尾部，
 *             子件被重复位移）。
 * @param      self 目标控件；可为 NULL。
 * @param      dx 水平滚动像素量；正值向右，负值向左。
 * @param      dy 垂直滚动像素量；正值向下，负值向上。
 * @param      rect 滚动区域（控件局部坐标）；为 NULL 或空矩形时视口
 *             回落到控件内容矩形（与两参版的滚动**区域**相同，但本版
 *             仍不移动子控件）。
 * @return     无返回值；控件为 NULL、`(!updatesEnabled && 无子控件)`、
 *             不可见或 dx、dy 同时为 0 时不执行操作（与两参版同一守卫）。
 */
void XWidget_scrollRect(XWidget* self, int dx, int dy, const XRect* rect);

/**
 * @brief      返回控件绘制设备类型（对标 QPaintDevice::devType 的简化入口）。
 * @param      self 目标控件；可为 NULL。
 * @return     有效控件返回 1（Widget，沿用 XPixmap_devType"有效设备返回
 *             1"的既有简化约定）；空指针返回 0。
 * @note       与 XPaintDeviceType 正式枚举的映射：内嵌 XPaintDevice 的
 *             类型码为 XPaintDeviceType_Widget，精确查询可经
 *             XWidget_paintDevice() 取设备后调 XPaintDevice_devType。
 */
int XWidget_devType(const XWidget* self);

/**
 * @brief      控件绘制引擎入口（对标 QWidget::paintEngine）。
 * @details    Qt 6.8（qwidget.cpp:12598-12621）的基类实现**恒告警**并
 *             **返回 nullptr**（「Should no longer be called」）——该函数
 *             仅供子类覆写，不应被显式调用。X 本批对齐此语义：调用即告警
 *             并恒返回 NULL。需要取引擎描述的专有路径改走
 *             XWidget_paintEngineDescriptor。
 * @param      self 目标控件；可为 NULL。
 * @return     恒为 NULL。
 * @note       与 XPixmap_paintEngine/XPicture_paintEngine 的「有设备即返回
 *             指针」口径不同：此处对齐的是 QWidget 基类语义，不是
 *             QPaintDevice 的通用 paintEngine 入口。
 */
void* XWidget_paintEngine(const XWidget* self);

/**
 * @brief      返回控件内嵌绘制引擎描述（专有路径，非 Qt API）。
 * @details    返回控件内嵌 XPaintDevice 的 XPaintEngine 引擎描述借用指针
 *             （XGui 默认 Raster 软件光栅引擎，能力位
 *             XPaintEngineFeature_AllFeatures），与
 *             XPaintDevice_paintEngine(XWidget_paintDevice(self)) 同一对象；
 *             本仓库绘制命令由 XPainter 承担，该描述仅提供
 *             type/isActive/hasFeature 查询。XWidget_paintEngine 按 Qt
 *             语义改为恒告警返回 NULL 后，需要引擎描述的内部/专有路径用
 *             本入口（无对应 QWidget 成员）。
 * @param      self 目标控件；可为 NULL。
 * @return     内部 XPaintEngine 借用指针（void* 承载，调用方按
 *             XPaintEngine* 解释，不得释放）；XPAINTDEVICE_ON 关闭或
 *             参数无效返回 NULL。
 */
void* XWidget_paintEngineDescriptor(const XWidget* self);

/* ==================== 快照与离屏渲染（对标 QWidget grab/render） ==================== */

/**
 * @brief      返回最近一次**整树绘制**的耗时（微秒；性能悬浮层口径）。
 * @details    「整树绘制」= paintTree 根调用覆盖本控件与全部可见子控件的
 *             绘制耗时。顶层控件的 paintEvent 只覆盖自身，子控件在此之后
 *             才由 paintTree 递归绘制；因此本接口在顶层 paintEvent 内读取
 *             时返回的是**上一帧**的完整耗时（帧起点回拨该值即得帧耗时）。
 *             只统计原生顶层窗口的上屏绘制：子控件级的局部重绘、grab/
 *             render 的离屏子树绘制不更新该值。
 * @param      self 目标顶层控件；可为 NULL。
 * @return     耗时（微秒）；self 不是最近一次整树绘制的根（如其它窗口/
 *             弹层刚绘制过）或尚无样本时返回 0。
 * @note       单线程控件模型：只允许在 GUI 线程读取；值随下一次整树绘制
 *             覆盖，不得跨帧缓存。
 */
int64_t XWidget_lastPaintTreeUsecs(const XWidget* self);

/**
 * @brief      抓取控件当前内容为图像（对标 QWidget::grab）。
 * @details    返回新建 XImage（控件全幅尺寸，ARGB32_Premultiplied；无内容
 *             覆盖处为 palette Window 底，见下），调用方以 XClassDelete 释放。
 *             按控件状态择一路径：
 *              - 顶层控件且后备存储已持有同尺寸有效像素（最近一次上屏
 *                内容）→ 经 XBackingStore_toImage 深拷贝，不触发重绘；
 *              - 其余情况（从未上屏、后备数据缺失/尺寸不匹配、子控件）
 *                → 创建临时画布并同步派发一次完整 paintEvent 子树绘制
 *                （XWidget_paintTree 闭环，隐藏子控件不绘制）。
 *             两种路径均不改变控件可见状态，也不向屏幕提交任何内容。
 * @param      self 目标控件；可为 NULL。
 * @return     快照图像（堆对象，调用方拥有）；失败返回 NULL。
 * @note       本接口不接 RenderFlags 参数：内部按 Qt grab 口径显式传
 *             DrawWindowBackground | DrawChildren | IgnoreMask
 *             （qwidget.cpp:5246 `QWidget::grab`）——带遮罩控件的抓图
 *             为整幅矩形（不按遮罩裁剪），但**后代**控件的遮罩恒生效
 *             （qwidget.cpp:5774/5791）。
 * @note       DrawWindowBackground **已消费（2026-11-26 补齐）**：Qt 的 grab
 *             经 render/drawWidget 的 paintBackground 用 Window 刷铺底
 *             （qwidget.cpp:5246 → 5724-5725 → 2288-2303），autoFillBackground
 *             =false 时亦然（qwidget.cpp:5084-5086 枚举文档）。X 侧
 *             grab/grab_2 与公开 render 入口同一条回填链：重定向根在
 *             paintEvent 之前用 palette Window 刷回填本次绘制区域；显式
 *             WA_OpaquePaintEvent / WA_NoSystemBackground 照 Qt 跳过
 *             （qwidget.cpp:5557-5558 的 paintBackground 调用闸）。带启用中
 *             图形效果的根例外：效果分支在
 *             paintBackground 之前返回（qwidget.cpp:5488-5521）⇒ 外层快照
 *             不回填，效果输出以外保持透明；效果源快照自身按 Qt pixmap()
 *             口径只带 DrawChildren（qwidget.cpp:5872-5873）。
 * @note       简化项：目标图像不做 devicePixelRatio 缩放（恒 1:1 逻辑像素）。
 * @note       若在控件自身 paintEvent 内重入抓取，该控件本层的 paintEvent
 *             受 m_inPaintEvent 保护跳过（子控件仍会绘制），内容以外层
 *             正在进行的绘制状态为准。
 */
XImage* XWidget_grab(const XWidget* self);

/**
 * @brief      抓取控件的指定子矩形为图像（对标 QWidget::grab(const QRect&)）。
 * @details    只抓取源矩形范围内的内容（嵌入式常见需求：只抓按钮不抓整窗）。
 *             源矩形以**控件自身坐标**给出；先与 rect() 求交钳位
 *             （对标 Qt qwidget.cpp:5257 `!r.intersects(rect())` 拒绝口径：
 *             仅交叠为空才返回 NULL），再复用现有 renderSubtree 抓取路径
 *             生成快照。返回图像尺寸等于**钳位后的交叠矩形**尺寸，
 *             调用方以 XClassDelete 释放。
 * @param      self 目标控件；可为 NULL。
 * @param      rect 源矩形（控件自身坐标）；可为 NULL 或空/交叠为空时返回 NULL。
 * @return     快照图像（堆对象，调用方拥有）；失败返回 NULL。
 * @note       与 XWidget_grab 同款背景口径：DrawWindowBackground 已消费
 *             （重定向根先回填 palette Window 底；带启用中效果的根走效果
 *             分支不回填，见 XWidget_grab 注）。
 */
XImage* XWidget_grab_2(const XWidget* self, const XRect* rect);

/**
 * @brief      把控件内容渲染到调用方绘制器（对标 QWidget::render）。
 * @details    内部先把控件子树同步绘制到一张控件全幅的临时快照图像
 *             （离屏路径与 XWidget_grab 同源；差异：本入口消费
 *             DrawWindowBackground，缺省先回填 palette Window 底），再经
 *             调用方 painter 以
 *             XPainter_drawImage 输出到 targetRect 左上角所在位置；painter
 *             现有的平移/裁剪/合成属性照常生效。targetRect 为 NULL 时视为
 *             (0,0,控件宽,控件高)。
 * @param      self 目标控件；可为 NULL。
 * @param      painter 目标绘制器；须已 begin（否则绘制失败返回 false）。
 * @param      targetRect 绘制目标矩形（painter 坐标系）；仅尺寸生效，
 *             可为 NULL。
 * @return     渲染并输出成功返回 true；参数非法或尺寸不匹配返回 false。
 * @note       简化项：仅支持等尺寸渲染——targetRect 宽高必须与控件尺寸
 *             完全一致（不支持 Qt 的平移缩放矩阵推导），不一致返回 false；
 *             平移由 targetRect.x/y 承担。不支持 RenderFlags（恒等效
 *             DrawWindowBackground | DrawChildren）与不透明度参数。
 *             DrawWindowBackground 已按 Qt 语义消费：重定向根在 paintEvent
 *             之前用 palette Window 刷回填（qwidget.cpp:5724-5725 → 2288-
 *             2303），autoFillBackground=false 时同样生效（qwidget.cpp:
 *             5084-5086）。
 * @note       简化项：与 grab 相同，隐藏子控件不参与渲染；在控件自身
 *             paintEvent 内重入渲染时本层槽位被 m_inPaintEvent 保护跳过。
 * @note       本函数是早先的简化入口：**只支持与控件等尺寸**的目标矩形。
 *             需要任意源子区域 + 目标偏移的 Qt 对齐语义时用
 *             `XWidget_render_2`（sourceRect/targetOffset 重载）；本函数
 *             保留原行为以维持向后兼容。
 */
bool XWidget_render(XWidget* self, XPainter* painter, const XRect* targetRect);

/**
 * @brief      把控件指定源子区域渲染到调用方绘制器（对标 QWidget::render
 *             的 sourceRegion/targetOffset 重载，qwidget.cpp:5137）。
 * @details    与 XWidget_render 的关系：XWidget_render 只接受与控件等
 *             尺寸的目标矩形（旧简化入口，行为保持不变）；本函数是 Qt
 *             对齐入口——sourceRect 以**控件自身坐标**给出任意源子区域，
 *             targetOffset 指定该子区域左上角在 painter 坐标系中的落点，
 *             两者可任意组合（平移/裁剪由临时快照画布承担，不需要调用方
 *             预先缩放或分块抓图）。
 *             实现与 XWidget_grab_2 同源：按求交钳位后的源区域建
 *             `source.w×source.h` 的快照画布 → `xwidget_renderSubtree`
 *             以 origin=(-source.x,-source.y) 把源区域左上角映射到画布
 *             原点 → 经 painter 以 XPainter_drawImage 输出到 targetOffset。
 *             差异仅在于本入口**消费 DrawWindowBackground**（缺省 flags
 *             下重定向根先回填 palette Window 底；grab 的该位同样已消费，
 *             见 XWidget_grab 注）。
 *             painter 现有的变换/裁剪/合成/不透明度状态照常生效。
 *             源区域先与控件矩形求交钳位，**只拒绝交叠为空**的请求
 *             （Qt QWidget::grab 的 `!r.intersects(rect())` 口径，
 *             qwidget.cpp:5257；QWidget::render 对空 paintRegion 直接返回，
 *             qwidget.cpp:5158/5682）。**越界部分先钳掉，钳位后交叠矩形
 *             的左上角对应 targetOffset**（与 XWidget_grab_2 的钳位口径
 *             一致；Qt 原生 render 不预钳位，越界区域由绘制裁剪承担，
 *             本适配按 X 既有 grab_2 约定统一）。
 * @param      self 目标控件；可为 NULL（返回 false）。
 * @param      painter 目标绘制器；须已 begin（未 begin 时绘制失败返回 false）。
 * @param      targetOffset 源区域左上角在 painter 坐标系中的落点；
 *             可为 NULL（视为 (0,0)，即与 XWidget_render 的 NULL
 *             targetRect 相同）。
 * @param      sourceRect 源矩形（控件自身坐标）；可为 NULL（视为整控件
 *             rect()）。越界/负原点按与控件矩形求交钳位。
 * @return     渲染并输出成功返回 true；参数非法、控件为空尺寸或源区域
 *             与控件矩形交叠为空返回 false。
 * @note       RenderFlags 语义（本入口不接 flags 参数，恒按 Qt 缺省
 *             DrawWindowBackground|DrawChildren 执行；需要显式 flags 时用
 *             `XWidget_render_3`）：
 *              - DrawChildren：paintTree 递归绘制全部可见子控件；隐藏子树
 *                不绘制。缺该位时只绘制控件自身（见 XWidget_render_3）。
 *              - DrawWindowBackground：**已消费**——重定向根在 paintEvent
 *                之前用 palette Window 刷回填本次绘制区域（Qt 把该位映射为
 *                DrawAsRoot，qwidget.cpp:5724-5725；paintBackground 的
 *                DrawAsRoot 分支 qwidget.cpp:2288-2303），与
 *                autoFillBackground 无关（该位缺省开启，qwidget.cpp:
 *                5084-5086）。只对重定向根生效（Qt 递归子控件时
 *                `flags & ~DrawAsRoot`，qwidget.cpp:5655）；回填范围与
 *                重定向根的遮罩裁剪同域（IgnoreMask 时整幅）。
 *                缺该位 ⇒ 快照从全透明起画，仅含 paintEvent/autoFill 内容。
 *              - IgnoreMask（缺省关闭 ⇒ 本入口**按遮罩裁剪**，对标 Qt
 *                qwidget.cpp:5404-5405 `toBePainted &= extra->mask`）：
 *                重定向根自身的遮罩参与求交；后代遮罩恒参与（qwidget.cpp:
 *                5774/5791）。XWidget_grab/grab_2 显式带 IgnoreMask
 *                （qwidget.cpp:5246），故抓图仍是整幅矩形。
 * @note       与 grab/render 相同：在控件自身 paintEvent 内重入渲染时本层
 *             槽位受 m_inPaintEvent 保护跳过（子控件仍绘制）；隐藏子控件
 *             不参与渲染。
 */
bool XWidget_render_2(XWidget* self, XPainter* painter,
                      const XPoint* targetOffset, const XRect* sourceRect);

/**
 * @brief      把控件指定源子区域按显式 RenderFlags 渲染到调用方绘制器
 *             （对标 QWidget::render(QPainter*, QPoint, QRegion,
 *             RenderFlags)，qwidget.cpp:5137-5205）。
 * @details    与 XWidget_render_2 同一条实现路径（源区域求交钳位 →
 *             临时快照画布 → painter 输出），差异只在本函数接收 flags：
 *             flags 写入离屏重定向上下文（m_offscreenFlags），绘制期由
 *             xwidget_paintTreeRec 消费：
 *              - **重定向根自身**的遮罩：仅 `IgnoreMask` 时跳过（对标
 *                QWidgetPrivate::prepareToRender qwidget.cpp:5404-5405：
 *                `if (!(renderFlags & QWidget::IgnoreMask) && extra &&
 *                extra->hasMask) toBePainted &= extra->mask;`）；
 *              - **后代**控件的遮罩：恒参与求交（与 flags 无关，对标
 *                QWidgetPrivate::paintSiblingsRecursive qwidget.cpp:
 *                5774/5791 每次 `wRegion &= wd->extra->mask`）；
 *              - `DrawChildren` 缺省时只绘制控件自身，不派发子控件
 *                （对标 qwidget.cpp:5724-5727 `flags |= DontSubtractOpaque
 *                Children` 不递归）；此时本控件自身也绕开「整子树静态层
 *                回贴」与「图形效果源快照」两条缓存快路径（两者都会把
 *                子控件一并画进缓存）。
 * @param      self 目标控件；可为 NULL（返回 false）。
 * @param      painter 目标绘制器；须已 begin（未 begin 时绘制失败返回 false）。
 * @param      targetOffset 源区域左上角在 painter 坐标系中的落点；
 *             可为 NULL（视为 (0,0)）。
 * @param      sourceRect 源矩形（控件自身坐标）；可为 NULL（视为整控件
 *             rect()）。越界/负原点按与控件矩形求交钳位。
 * @param      flags XWidgetRenderFlag 位组合；传 0 合法（既无背景也无子
 *             控件，仍会绘制本控件 paintEvent——与 Qt 同）。
 * @return     渲染并输出成功返回 true；参数非法、控件为空尺寸或源区域
 *             与控件矩形交叠为空返回 false。
 * @note       DrawWindowBackground 的回落细节（公开入口 vs 内部取图）：
 *             本函数（及 XWidget_render/render_2/render_device 与 grab 族）
 *             把该位映射为「重定向根先回填 palette Window 底」；内部取图
 *             一律不带该位——静态层画布（子树输出 over 透明）与效果源快照
 *             （Qt QWidgetEffectSourcePrivate::pixmap 先 fill(transparent) 再
 *             `render(..., QWidget::DrawChildren)`，qwidget.cpp:5872-5873）
 *             不受本次标志影响。带启用中图形效果的根走效果分支（Qt
 *             drawWidget 在 paintBackground 之前返回，qwidget.cpp:5488-5521）
 *             ⇒ 不回填外层目标（grab 同）。
 * @note       与 render_2 相同：隐藏子控件不参与渲染；在控件自身
 *             paintEvent 内重入渲染时本层槽位受 m_inPaintEvent 保护跳过。
 */
bool XWidget_render_3(XWidget* self, XPainter* painter,
                      const XPoint* targetOffset, const XRect* sourceRect,
                      XWidgetRenderFlags flags);

/**
 * @brief      把控件指定源子区域渲染到绘制设备（对标
 *             QWidget::render(QPaintDevice*, QPoint, QRegion, RenderFlags)，
 *             qwidget.cpp:5117-5122）。
 * @details    Qt 该重载的实现就是 `QPainter p(target); render(&p, targetOffset,
 *             sourceRegion, renderFlags);`——本函数同式：按设备开放入口
 *             建一个内部绘制器（XPainter_init + XPainter_begin；XImage/
 *             XPixmap/XPicture 的 XPaintDevice 均已注册 beginPainter 回调），
 *             转 `XWidget_render_3`，结束（XPainter_end）后销毁内部绘制器。
 *             目标设备已有的设备级状态（图像 dpr 标签等）由 XPainter_begin
 *             按 begin_image 同口径载入。
 * @param      self 目标控件；可为 NULL（返回 false）。
 * @param      target 目标绘制设备；可为 NULL（返回 false）。须是已注册
 *             beginPainter 的设备（XImage_paintDevice / XPixmap_paintDevice /
 *             XPicture_paintDevice）；控件自身的 XPaintDevice 未开放 begin
 *             （Qt QWidget 可作 QPaintDevice 依赖「活动共享绘制器」模型，
 *             X 无该模型）⇒ 传控件设备返回 false 并在头注登记为不支持。
 * @param      targetOffset 源区域左上角在设备坐标中的落点；可为 NULL。
 * @param      sourceRect 源矩形（控件自身坐标）；可为 NULL（整控件）。
 * @param      flags 渲染标志（见 XWidget_render_3）。
 * @return     渲染成功返回 true；设备未开放绘制入口/参数非法/源区域
 *             交叠为空返回 false。
 */
bool XWidget_render_device(XWidget* self, XPaintDevice* target,
                           const XPoint* targetOffset, const XRect* sourceRect,
                           XWidgetRenderFlags flags);

/* ==================== 绘制渲染提示（QPainter::renderHints 的控件级镜像） ====================
 * **取证与口径（Qt 6.8 原文）**：
 * - Qt **没有** QWidget 级 renderHints（`widgets/kernel/qwidget.h` 全文无该
 *   成员/接口）——控件的绘制提示由各 `paintEvent` 内自建 `QPainter` 就地
 *   设定（缺省 `QPainter::TextAntialiasing`，`gui/painting/qpainter.cpp:1830`）。
 *   故本组 API 是 XGui 的**扩展**（声明"本控件绘制所用提示集合"），不是
 *   Qt API 移植；位值与 `QPainter::RenderHint` 逐项相同
 *   （`qpainter.h:51-58`：Antialiasing=0x01/TextAntialiasing=0x02/
 *   SmoothPixmapTransform=0x04/VerticalSubpixelPositioning=0x08/
 *   LosslessImageRendering=0x40/NonCosmeticBrushPatterns=0x80），
 *   与 XPainterRenderHints 的编号一致。
 * - 消费方之一的效果源继承在 Qt 侧只有图形项路径有原文
 *   （`widgets/graphicsview/qgraphicsitem.cpp:11114`
 *   `pixmapPainter.setRenderHints(info ? info->painter->renderHints()
 *   : QPainter::TextAntialiasing)`）；控件源在 Qt 走
 *   `QWidgetEffectSourcePrivate::pixmap`（`widgets/kernel/qwidget.cpp:
 *   5831-5867`）→ `m_widget->render(&pixmap, ...)`，XGui 以本镜像补同口径。
 */

/**
 * @brief      查询控件的绘制渲染提示集合（XGui 扩展；见上段取证）。
 * @param      self 目标控件；可为 NULL。
 * @return     提示位集合（XPainterRenderHints 位；0=不干预/无效控件）。
 */
uint32_t XWidget_paintHints(const XWidget* self);

/**
 * @brief      设置控件的绘制渲染提示集合（XGui 扩展；0=不干预）。
 * @details    值变化时把控件标脏（`XWidget_update`）：提示直接影响绘制
 *             结果（抗锯齿/平滑缩放），不标脏则像素停留旧提示。同值早退
 *             （避免"推送里每拍都调"造成脏区风暴，AGENTS.md §8 纪律）。
 *             非 0 集合的语义是**精确集合**：应用时先清全位再置——与
 *             `QPainter::setRenderHints(hints, true)`（qpainter.cpp:6866-6878）
 *             的位运算口径同式，避免缺省 TextAntialiasing 残留导致
 *             "声明的集合 ≠ 实际集合"。
 * @param      self  目标控件；可为 NULL（空操作）。
 * @param      hints 提示位集合（XPainterRenderHints；0=不干预）。
 */
void XWidget_setPaintHints(XWidget* self, uint32_t hints);

/**
 * @brief      取当前绘制派发期间的环境渲染提示（XGui 扩展）。
 * @details    `XWidget` 的 paintTree 路径在派发某控件 paintEvent 前后
 *             置位/复原该控件的 `m_paintHints`；控件 paintEvent 内可据此
 *             把声明集合应用到自建绘制器（XPainter 必须已 begin）：
 *             @code
 *             XWidget_applyPaintHints(XWidget_currentPaintHints(), &painter);
 *             @endcode
 *             非绘制期间返回 0。
 * @return     环境提示位集合；无绘制派发或未声明返回 0。
 */
uint32_t XWidget_currentPaintHints(void);

/**
 * @brief      把提示集合逐位应用到绘制器（XGui 扩展；0=不干预）。
 * @details    语义对标 `QPainter::setRenderHints(hints, true/false)`：
 *             非 0 时先清全位（`QPainter::setRenderHints(~0, false)` 等价）
 *             再置声明的位，得到与声明**完全相同**的集合；0 时不动绘制器
 *             （保留其缺省 `QPainter::TextAntialiasing`，与 Qt 缺省一致）。
 *             位值与 XPainterRenderHints 一一对应，无转换。
 * @param      hints   提示位集合（XWidget_paintHints/环境提示取值）。
 * @param      painter 目标绘制器；可为 NULL。须已 begin（Qt 同式：
 *                     qpainter.cpp:6870-6873 未激活时告警并忽略）。
 */
void XWidget_applyPaintHints(uint32_t hints, XPainter* painter);

/* ==================== 布局挂接（对标 QWidget::layout/setLayout） ==================== */

/**
 * @brief      返回控件当前挂接的顶层布局（对标 QWidget::layout）。
 * @details    布局对象仅按借用指针持有，不参与所有权；无布局返回 NULL。
 * @param      self 目标控件；可为 NULL。
 * @return     挂接的 XLayout 借用指针；无布局或失败返回 NULL。
 * @warning    返回值归对象所有：调用方**不得释放、不得修改**；指针在
 *             控件重新挂接布局或销毁后失效。
 */
#if XLAYOUT_ON
XLayout* XWidget_layout(const XWidget* self);
/**
 * @brief      返回控件当前挂接的顶层布局（只读借用别名；对标 layout 的
 *             零拷贝读法，与 XWidget_layout 成对）。
 * @details    语义与 XWidget_layout 完全一致（同一内部指针），显式命名为
 *             借用版以符合《获取函数的所有权契约》：带 _const 后缀 = 借用，
 *             调用方不得释放。
 * @param      self 目标控件；可为 NULL。
 * @return     挂接的 XLayout 借用指针；无布局或入参非法返回 NULL。
 * @warning    返回值归对象所有：调用方不得释放、不得修改。
 */
const XLayout* XWidget_layout_const(const XWidget* self);
#endif /* XLAYOUT_ON */

/**
 * @brief      把顶层布局挂接到控件上（对标 QWidget::setLayout）。
 * @details    **借用版**：布局按借用指针保存，控件销毁/删除时**不会**释放
 *             布局对象（所有权仍归调用方）。挂接后立即按控件当前几何执行
 *             一次布局解算，之后控件尺寸变化/显示时自动重新解算。
 *             NULL/重复/异布局三分支逐条对齐 Qt 6.8 `QWidget::setLayout`
 *             （qwidget.cpp:10262-10287 原文，本机 Qt 实测）：
 *             - `layout == NULL` ⇒ 打印 "Cannot set layout to 0" 并**保持
 *               现有布局不变**（Qt 不提供摘挂入口，takeLayout 在
 *               qwidget.h:738 是 private）；
 *             - 已挂同一布局 ⇒ 幂等返回；
 *             - 已挂不同布局 ⇒ 告警并**保留首个**；
 *             - 【2026-12-10】布局已有父布局（经 addLayout 挂进另一布局，
 *               m_parentLayout 非空）⇒ 告警并**拒装**：Qt 对 parent 是
 *               布局（非控件）的子布局同样告警 return
 *               （qwidget.cpp:10305-10316 "when the QLayout already has
 *               a parent"），布局留在父布局、控件 layout() 仍为 NULL；
 *               Qt 只对 parent 是控件的布局 takeLayout() 抢挂。
 * @note       与 Qt 语义的差异（已登记偏差，intentional）：Qt 的
 *             QWidget::setLayout **接管**布局所有权（qwidget.cpp:10284/10322
 *             明确 `l->setParent(this)`，布局随控件销毁）。本适配保留
 *             借用版是因为 C 侧存在**栈内嵌布局**（如
 *             `XWidget_setLayout(w, (XLayout*)&s_page.m_rootLayout)`，
 *             全仓 95 处调用中大量为栈对象，无法交给控件释放）；
 *             需要 Qt 所有权语义的调用方请用 XWidget_setLayout_ref。
 * @param      self 目标控件；可为 NULL。
 * @param      layout 布局借用指针；不可为 NULL（Qt 同口径：告警并忽略）。
 */
#if XLAYOUT_ON
void XWidget_setLayout(XWidget* self, XLayout* layout);
/**
 * @brief      把顶层布局挂接到控件上（**接管所有权**版；对标 Qt
 *             QWidget::setLayout 的所有权语义）。
 * @details    Qt 语义：QWidget 接管布局所有权——挂接后布局的父对象被设为
 *             本控件，随控件销毁而释放（qwidget.cpp:10284/10322
 *             `l->setParent(this)`）。本接口显式承担该所有权转移：
 *             传入的布局对象由控件负责释放——【批5 new-code#10
 *             2026-11-06】XLayout 仅内嵌 XClass（非完整 XObject），
 *             XObject_setParent 对布局对象无效，所有权经**控件析构
 *             时的接管布局登记表**释放（setLayout_ref 登记、
 *             VXWidget_deinit 的 TakeFor 摘账并 XClassDelete），
 *             不走 XObject 父子链。原注释「经 XObject 父子关系
 *             级联」描述的机制不存在，已订正。
 *             与借用版 XWidget_setLayout 的差别即在此：借用版布局归
 *             调用方所有、控件不释放。
 *             NULL/重复/异布局/父布局拒装四分支与借用版同口径（Qt 只有
 *             一个 setLayout，qwidget.cpp:10262-10287）：NULL 告警且不
 *             摘挂、同布局幂等、异布局告警保留首个、已有父布局拒装
 *             （【2026-12-10】qwidget.cpp:10305-10316）。
 * @param      self 目标控件；可为 NULL。
 * @param      layout 待接管的布局指针（所有权转移给控件）；不可为 NULL
 *             （Qt 同口径：告警并忽略）。
 * @return     无返回值；参数无效时不执行操作。
 * @warning    layout 的所有权在调用后转移给 self：调用方不得再释放、
 *             不得继续使用该指针。
 */
void XWidget_setLayout_ref(XWidget* self, XLayout* layout);
#endif /* XLAYOUT_ON */

/* ==================== 图形效果（对标 QWidget::graphicsEffect） ==================== */

/**
 * @brief      返回控件当前装载的图形效果（对标 QWidget::graphicsEffect）。
 * @details    返回控件内部持有的效果对象指针——**借用**，调用方不得释放
 *             （释放会导致二次释放）；控件销毁或重新装载效果后指针失效。
 * @param      self 目标控件；可为 NULL。
 * @return     内部效果对象的借用指针；未装载效果或入参非法返回 NULL。
 * @warning    返回值归对象所有：调用方不得释放、不得修改。
 */
XGraphicsEffect* XWidget_graphicsEffect(const XWidget* self);
/**
 * @brief      设置控件图形效果（对标 QWidget::setGraphicsEffect）。
 * @details    若已有不同效果，先释放旧效果（Qt：QWidget 删除已装效果后
 *             安装新效果并取得所有权）；同一效果重复设置不动作。
 *             两条易漏的生命周期契约（均与本机 Qt 6.8 实测一致）：
 *             ① **一效一主**：effect 若已挂在别的控件上，先从原控件摘下
 *                （Qt 实测：w2.setGraphicsEffect(e) 后 w1.graphicsEffect()
 *                变 NULL）——否则两控件都认为自己拥有它，任一析构 delete
 *                后另一方悬垂并二次释放；
 *             ② **直删自摘**：调用方若绕过本接口直接 XClassDelete 已挂接的
 *                效果，效果析构会反查源控件把本控件槽位清空（Qt 实测：
 *                delete effect 后 w.graphicsEffect() == NULL）。
 *             渲染应用见 XGraphicsEffect.h @note。
 * @param      self 目标控件；可为 NULL。
 * @param      effect 新效果指针；可为 NULL（仅清除旧效果）。
 * @return     无返回值。
 */
void XWidget_setGraphicsEffect(XWidget* self, XGraphicsEffect* effect);
/**
 * @brief      设置控件图形效果（**接管所有权**版）。
 * @details    与 XWidget_setGraphicsEffect 同语义，但按《set* 三态所有权
 *             契约》的 _ref 变体显式表达"指针接管"：传入效果的**所有权
 *             完全转移**给控件（控件在替换/销毁时释放它），调用方调用后
 *             不得再释放、不得再访问该指针。旧名 XWidget_setGraphicsEffect
 *             保留为兼容入口（其所有权语义同样是接管）。
 * @param      self 目标控件；可为 NULL。
 * @param      effect 新效果指针（所有权转移给控件）；可为 NULL（仅清除旧效果）。
 * @return     无返回值。
 * @warning    effect 的所有权在调用后转移给 self：调用方不得再释放、
 *             不得继续使用该指针。
 */
void XWidget_setGraphicsEffect_ref(XWidget* self, XGraphicsEffect* effect);

/* ==================== 通知信号（对标 QWidget 信号） ==================== */

/**
 * @brief      窗口标题变化信号（对标 QWidget::windowTitleChanged）。
 * @param      self 发射信号的控件；NULL 时返回稳定信号标识。
 * @param      title 新标题借用指针；可为 NULL。
 * @return     信号标识或发射结果指针。
 */
void* XWidget_windowTitleChanged_signal(XWidget* self, const XString* title);
/**
 * @brief      窗口图标变化信号（对标 QWidget::windowIconChanged）。
 * @param      self 发射信号的控件；NULL 时返回稳定信号标识。
 * @param      icon 新图标指针；可为 NULL。
 * @return     信号标识或发射结果指针。
 */
void* XWidget_windowIconChanged_signal(XWidget* self, XIcon* icon);
/** @brief 窗口图标文本变化信号（对标已废弃的 QWidget::windowIconTextChanged）。 */
void* XWidget_windowIconTextChanged_signal(XWidget* self, const XString* text);
/**
 * @brief      自定义上下文菜单请求信号（对标 QWidget::customContextMenuRequested）。
 * @param      self 发射信号的控件；NULL 时返回稳定信号标识。
 * @param      pos 菜单请求位置（控件局部坐标）；可为 NULL。
 * @return     信号标识或发射结果指针。
 */
void* XWidget_customContextMenuRequested_signal(XWidget* self, const XPoint* pos);

#endif /* XWIDGET_ON */

#endif /* XGUI_ON */

#endif /* XWIDGET_H */
