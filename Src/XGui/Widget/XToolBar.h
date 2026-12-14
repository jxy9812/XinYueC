/**
 * @file       XToolBar.h
 * @brief      XToolBar 工具栏控件（对标 Qt 6.8 QToolBar 全部公共 API）。
 * @details    功能范围：
 *             - 动作管理：addAction(text)（内部创建动作与工具按钮）、
 *               addAction(action)（外部动作）、addSeparator、
 *               insertAction/insertWidget、removeAction、clear、actions；
 *             - movable/floatable/orientation/allowedAreas/iconSize/
 *               toolButtonStyle 存取（默认 movable=true、floatable=true、
 *               水平、AllAreas、图标 24x24（**构造时向样式取
 *               PM_ToolBarIconSize**，无度量时回落 24；Qt 口径见
 *               qtoolbar.cpp:65-66 `int e = style->pixelMetric(
 *               QStyle::PM_ToolBarIconSize, nullptr, q); iconSize =
 *               QSize(e, e);`、qcommonstyle.cpp:4797-4802）、按钮风格
 *               IconOnly——对标
 *               QToolBarPrivate 的 `toolButtonStyle(Qt::ToolButtonIconOnly)`，
 *               qtoolbar_p.h:39）；iconSize 宽高逐轴承载（QSize 口径），
 *               setter 逐按钮下发 XAbstractButton_setIconSize（P3-29/30）
 *               **并驱动按钮排布**（条目主轴长度取按钮内在尺寸
 *               sizeHint，对标 Qt QToolBarLayout::layoutActions 按 item
 *               sizeHint 定行高与条目几何，qtoolbarlayout.cpp:460/463/508，
 *               入口 setGeometry→layoutActions 见 346/365）；
 *               **movable/floatable 已在拖动体系与布局双路消费**（B8：
 *               把手按下→越阈值拖出→顶层浮动 / 拖回主窗按落点分区归位，
 *               movable=false 拒绝起拖、floatable=false 拒绝浮出；顶层化/
 *               归位复用 XWidget_setParent + 主窗重排，见
 *               XToolBar_setMovable 与 VX_toolBar_mouse*Event）；
 *               **movable 同时是布局量**——把手空间（xtb_handleExtent =
 *               `movable() ? PM_ToolBarHandleExtent : 0`，Qt
 *               qtoolbarlayout.cpp:234-235/415-416/561-562；movable()
 *               还要求父是 QMainWindow，qtoolbarlayout.cpp:212-219）
 *               驱动条目主轴起点、sizeHint 与 actionGeometry/actionAt
 *               命中区间，setMovable 即同步重排；
 *               allowedAreas 已在**两处真实消费**——
 *               XMainWindow_addToolBar 挂载点（拒收不允许区）与
 *               XMainWindow_plugToolBarAt 拖拽落点（落点区不被允许 ⇒
 *               plug 失败 ⇒ 保持浮动，Qt qmainwindowlayout.cpp:
 *               3121-3127 口径），orientation/iconSize/toolButtonStyle
 *               均已接消费路径——逐条见各接口 @details；
 *             - toggleViewAction()（显示/隐藏工具栏的动作）；
 *             - 信号：actionTriggered(action)/actionHovered(action)/
 *               orientationChanged(bool)/movableChanged(bool)/
 *               visibilityChanged(bool)/topLevelChanged(bool)（**真发射**：
 *               工具栏在「停靠区 ↔ 独立顶层」之间切换时发一次，见
 *               XToolBar_topLevelChanged_signal 的 @details）；
 *             - 布局：横排（水平）动作按钮与控件，竖排（垂直）竖列；
 *               按钮呈现复用 XToolButton + setDefaultAction。
 *             动作与按钮归工具栏所有；外部动作 add 后同样接管呈现，
 *             但动作对象所有权归调用方（对标 Qt QAction 所有权）。
 * @note       模块总开关 XTOOLBAR_ON 定义于 XGuiConfig.h；=0 时裁剪
 *             全部公共 API。依赖 XWIDGET_ON、XACTION_ON、XTOOLBUTTON_ON。
 * @author     XinYueC 团队
 */
#ifndef XTOOLBAR_H
#define XTOOLBAR_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "XGuiConfig.h"
#include "XWidget.h"
#include "XString.h"
#if XACTION_ON
#include "XAction.h"
#endif
#if XTOOLBUTTON_ON
#include "XToolButton.h"
#endif

#if XWIDGET_ON && XACTION_ON && XTOOLBUTTON_ON && XTOOLBAR_ON

/** @brief 工具栏允许停靠区域（对标 Qt::ToolBarArea，数值一致）。 */
typedef enum XToolBarArea
{
    XToolBarArea_Left = 0x1,   /**< 左侧停靠。 */
    XToolBarArea_Right = 0x2,  /**< 右侧停靠。 */
    XToolBarArea_Top = 0x4,    /**< 顶部停靠。 */
    XToolBarArea_Bottom = 0x8,  /**< 底部停靠。 */
    /** 全部停靠区位掩码（对标 Qt::ToolBarArea_Mask = 0xf，qnamespace.h:
     *  1220）：setAllowedAreas 先按本掩码裁剪再比较/存储/发射。 */
    XToolBarArea_Mask = 0xf,
    /** 允许全部停靠区（对标 Qt::AllToolBarAreas = ToolBarArea_Mask）。 */
    XToolBarArea_AllToolBarAreas = 0xf
} XToolBarArea;

XCLASS_DEFINE_BEGING(XToolBar)
XCLASS_DEFINE_EXTEND_END(XToolBar, XWidget)

/**
 * @brief      XToolBar 控件对象；m_base 必须是第一个成员。
 */
typedef struct XToolBar
{
    XWidget m_base;          /**< 基类成员；必须是第一个。 */
    /* 指针组（8B 对齐）。 */
    XVector* m_actions;      /**< 动作数组（XAction*；内部创建的归工具栏）。 */
    XVector* m_buttons;      /**< 与动作顺序对应的按钮（XToolButton*）。 */
    XVector* m_bridges;      /**< 与动作顺序对应的桥（XTBBridge*，拥有）。 */
    XVector* m_widgets;      /**< 与动作顺序对应的附加控件（XWidget*，借用；
                                  平行数组，无控件位为 NULL）。 */
    XAction* m_toggleAction; /**< 显示/隐藏工具栏的动作（对标 toggleViewAction）。 */
    int m_allowedAreas;      /**< 允许停靠区域（XToolBarArea 位集；写入时
                                  已按 XToolBarArea_Mask 裁剪，读回不会是
                                  越界位组合）。 */
    /* [内存治理 2026-10-11] 标志位字：2 个 bool 合并 1 字。isFloating 不再
       使用独立存储位——Qt 定义为 isWindow()（qtoolbar.cpp:599-602）。 */
    uint32_t m_movable : 1;   /**< 可移动（默认 true）。 */
    uint32_t m_floatable : 1; /**< 可浮动（默认 true）。 */
    uint32_t m_lastFloating : 1; /**< 上次观测到的浮动态（isWindow 口径）；
                                   topLevelChanged 的变化检测基准（换父
                                   后与当前 isWindow 比对，见
                                   XToolBar_topLevelChanged_signal）。 */
    uint32_t m_toolBarFlagsUnused : 29; /**< 保留位。 */
    /* [内存治理 2026-10-11] 窄整型：方向 1/2、按钮风格 0..4
       （XToolButtonStyle）收 uint8_t；图标尺寸逐轴承载（对标
       QToolBar::iconSize 的 QSize，宽高可不同，gaps 202）。 */
    uint8_t m_orientation;    /**< 方向（1=水平 2=垂直，默认水平）。 */
    uint8_t m_buttonStyle;    /**< 按钮风格（默认 IconOnly，对标
                                   QToolBarPrivate 的 Qt::ToolButtonIconOnly）。 */
    uint16_t m_iconWidth;     /**< 图标宽（默认 24，Qt PM_ToolBarIconSize）。 */
    uint16_t m_iconHeight;    /**< 图标高（默认 24，Qt PM_ToolBarIconSize）。 */
    /* [B8 拖动体系] 以下字段**一律尾部追加**（结构体位置初始化器串位铁律：
     * 中段插字段会平移后续初值——XPad/XPainterState 两次实锅）。拖动状态机
     * 对标 Qt QToolBarPrivate::DragState（qtoolbar.cpp:145-206）与
     * XDockWidget 的 m_dragging/m_dragOffset 同款口径；init 经 XMemset
     * 全零清零，下方另有显式置零（MSVC /RTC1 纪律）。 */
    XWidget* m_dragHost;      /**< 起拖时的宿主主窗口（借用；停靠态父控件）。 */
    XPoint m_dragPressPos;    /**< 按下点（工具栏局部坐标，对标 pressPos）。 */
    XPoint m_dragPressGlobal; /**< 按下点全局坐标（越阈值判定基准）。 */
    XPoint m_dragOriginGlobal;/**< 按下时工具栏全局原点（跟指偏移基准）。 */
    uint32_t m_dragging : 1;  /**< 拖动序列进行中（按下已抓取，未释放）。 */
    uint32_t m_dragUnused : 31; /**< 保留位。 */
    /* [Qt6.8 对齐 2026-11-22] explicitIconSize：iconSize 是否由调用方
     * 显式设置（对标 QToolBarPrivate::explicitIconSize，qtoolbar.cpp:
     * 712）。显式尺寸不被主窗口的 PM 尺寸回填覆盖（Qt 的
     * `_q_updateIconSize` 只在 !explicitIconSize 时 setIconSize）。
     * 尾部追加（结构体初值串位铁律）。 */
    uint32_t m_explicitIconSize : 1; /**< setIconSize 以**合法**尺寸调用过；
                                         构造/无效尺寸调用后为 0。 */
    /* [Qt6.8 对齐 2026-11-22] explicitToolButtonStyle：按钮风格是否由调用方
     * 显式设置（对标 QToolBarPrivate::explicitToolButtonStyle，qtoolbar_p.h:
     * 53；`_q_updateToolButtonStyle` 只在未显式时覆盖，qtoolbar.cpp:98-105）。
     * 尾部追加（结构体初值串位铁律）。 */
    uint32_t m_explicitToolButtonStyle : 1; /**< setToolButtonStyle 调用过；
                                                 主窗回填不覆盖。 */
    uint32_t m_iconFlagsUnused : 30; /**< 保留位。 */
    /* [Qt6.8 对齐 2026-11-28] 登记宿主回链（XDockWidget::m_host 同款
     * QPointer 纪律）：浮动工具栏 parent==NULL（B8 顶层化即换父），重新
     * 按下把手要能找回宿主才能「再拖回归停靠区」（Qt 浮动 QToolBar 的
     * 拖动仍以 QMainWindow 宿主为前提，qtoolbar.cpp:151-154 initDrag 的
     * `Q_ASSERT(win != nullptr)`；Qt 靠 parent 不断链取宿主，X 的浮动即
     * 换父架构以本回链承载同一语义）。addToolBar 登记时建立；宿主析构
     * 经 destroyed 信号自动摘链（防悬垂）；尾部追加（结构体初值串位
     * 铁律：中段插字段会平移后续初值）。 */
    XWidget* m_dockHost;
    /* [Qt6.8 对齐 TOOLBARFLOAT 2026-12-10] 起拖时是否已是浮动窗（按下
     * 那一刻的 isWindow 快照）。floatable=false 的 plug 失败收口是
     * revert 回**原停靠位**（Qt qtoolbar.cpp:225-227 layout->revert；
     * qmainwindowlayout.cpp:2457-2470 layoutState=savedState 后重 plug），
     * 而起拖即浮的栏在 Qt 的 savedState 停靠布局里无条目 ⇒ revert
     * 早退、保持浮动（qmainwindowlayout.cpp:2457-2463）——以本位承载
     * 「revert 去处」判据，浮出预览（移动帧顶层化）不改变它。尾部追加
     * （结构体初值串位铁律：中段插字段会平移后续初值）。 */
    uint32_t m_dragWasFloating : 1; /**< 按下时已是顶层浮动态。 */
    uint32_t m_dragFloatUnused : 31; /**< 保留位。 */
} XToolBar;

/* ==================== 生命周期 ==================== */

XVtable* XToolBar_class_init(void);
void XToolBar_init(XToolBar* self, XWidget* parent, XWidgetFlags flags);
#define XToolBar_create(parent, flags) XToolBar_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
XToolBar* XToolBar_create_ex(XMemoryType memory, XWidget* parent,
                             XWidgetFlags flags);

/* ==================== 属性（对标 QToolBar public API） ==================== */

/**
 * @brief      设置工具栏是否可移动（对标 QToolBar::setMovable）。
 * @details    Qt 的 movable 有**两路消费**：
 *             ① 拖动路径：mousePressEvent 的
 *                `if (!layout->movable()) return;`（qtoolbar.cpp:262-263）
 *                ——m_movable=false 时 XToolBar 同样拒绝起拖，拖动中改值
 *                亦即时生效；
 *             ② **布局路径**：QToolBarLayout 的 handleExtent 只在
 *                movable() 时取 PM_ToolBarHandleExtent、否则收缩为 0
 *                （qtoolbarlayout.cpp:234-235/415-416/561-562），条目
 *                主轴起点 `margins + handleExtent + a[j].pos`（:495）与
 *                sizeHint `hint += handleExtent`（:302）随之变化。X 侧
 *                setMovable 置位后**同步重排**（xtb_refreshSizeHint +
 *                xtb_relayout，对标 Qt 的 `d->layout->invalidate()`，
 *                qtoolbar.cpp:560-561）并发 movableChanged——条目整体
 *                前移/后移，不是只翻状态位。movable() 的完整口径含
 *                「父是 QMainWindow」（qtoolbarlayout.cpp:212-219）：
 *                浮动工具栏与未挂主窗的工具栏**不占把手空间**。
 *             缺省 true（Qt 文档缺省，init 里按 SH_ToolBar_Movable 再定，
 *             qtoolbar.cpp:73）。
 * @param self 目标工具栏；可为 NULL。
 * @param movable true 表示可移动。
 */
void XToolBar_setMovable(XToolBar* self, bool movable);
/** @brief 查询工具栏是否可移动（对标 QToolBar::isMovable）。
 * @details 回读 m_movable 存储位；该位同时被把手拖动路径与**布局**
 *          （把手空间 handleExtent）真实消费（见 XToolBar_setMovable 的
 *          @details）。
 * @param self 目标工具栏；可为 NULL。
 * @return 可移动返回 true。
 */
bool XToolBar_isMovable(const XToolBar* self);
/**
 * @brief      设置工具栏是否可浮动（对标 QToolBar::setFloatable）。
 * @details    Qt 的 floatable 决定「用户能否把工具栏拖出停靠区成为独立
 *             顶层窗口」（消费点在 endDrag 的
 *             `if (q->isFloatable()) { ... setWindowState(true); }`，
 *             qtoolbar.cpp:219-227；无 floatableChanged 信号）。X 侧同口径：
 *             本位置位（不发信号，Qt 侧亦无该信号），**并由拖动收口消费**
 *             ——拖出主窗时 floatable=false 则拒绝浮出、停在原停靠位
 *             （对标 qtoolbar.cpp:225-227 的 revert 分支）。缺省 true。
 * @param self 目标工具栏；可为 NULL。
 * @param floatable true 表示可浮动。
 */
void XToolBar_setFloatable(XToolBar* self, bool floatable);
/** @brief 查询工具栏是否可浮动（对标 QToolBar::isFloatable）。
 * @details 回读 m_floatable 存储位；该位同时被拖动收口真实消费（见
 *          XToolBar_setFloatable 的 @details）。
 * @param self 目标工具栏；可为 NULL。
 * @return 可浮动返回 true。
 */
bool XToolBar_isFloatable(const XToolBar* self);
void XToolBar_setOrientation(XToolBar* self, int orientation);
int XToolBar_orientation(const XToolBar* self);
/**
 * @brief      登记工具栏的宿主主窗口回链（XDockWidget_setHost 同款）。
 * @details    浮动工具栏 parent==NULL（B8 顶层化即换父），重新按下把手
 *             起拖时靠本回链找回宿主，释放落点才能经
 *             XMainWindow_plugToolBarAt 归位（Qt 浮动 QToolBar 的拖动仍
 *             以 QMainWindow 宿主为前提，qtoolbar.cpp:151-154）。QPointer
 *             防悬垂纪律（对标 XDockWidget.c:2029-2048）：宿主析构经
 *             destroyed 信号自动把 m_dockHost 摘成 NULL；换宿主先断旧
 *             链；工具栏析构摘监听。addToolBar 登记时建立；调用方可为
 *             NULL（摘链）。
 * @param self 目标工具栏；可为 NULL。
 * @param host 宿主主窗口借用指针；可为 NULL（摘链）。
 */
void XToolBar_setDockHost(XToolBar* self, XWidget* host);
/** @brief 查询登记宿主回链（可为 NULL：未登记或宿主已析构）。
 * @param self 目标工具栏；可为 NULL。
 * @return 宿主借用指针；不拥有，不得释放。
 */
XWidget* XToolBar_dockHost(const XToolBar* self);
/**
 * @brief      设置允许停靠区域。
 * @details    **先掩码后比较/存储/发射**（对标 QToolBar::setAllowedAreas，
 *             qtoolbar.cpp:618-624：
 *             `areas &= Qt::ToolBarArea_Mask; if (areas == d->allowedAreas)
 *             return; d->allowedAreas = areas; emit allowedAreasChanged(
 *             d->allowedAreas);`，Qt::ToolBarArea_Mask = 0xf）。因此传入含
 *             越界位（如 0x10）的值只保留 0x1..0x8，读回与信号载荷都是
 *             裁剪后的值；全越界值（0xF0）落成 0。
 *             **消费点（两处，均为真实几何/流程消费）**：
 *             ① XMainWindow_addToolBar 挂载点按本掩码校验目标停靠区
 *                ——不允许则**拒收**该次挂载（X 的移植口径，见
 *                XMainWindow_addToolBar 的实现注）；
 *             ② **拖拽落点真实校验（Qt 原生口径）**：XToolBar 的拖动
 *                释放路径经 XMainWindow_plugToolBarAt 对落点分区判定的
 *                区域调 XToolBar_isAreaAllowed——不被允许 ⇒ plug 失败
 *                ⇒ 工具栏**保持浮动**（弹回/拒绝，对标 QMainWindowLayout::
 *                hover 的 `allowed = tb->isAreaAllowed(
 *                toToolBarArea(path.at(1)))`，qmainwindowlayout.cpp:
 *                3121-3127，非法落点不吞）。
 */
void XToolBar_setAllowedAreas(XToolBar* self, int areas);
/**
 * @brief      获取允许停靠区域。
 */
int XToolBar_allowedAreas(const XToolBar* self);
/** @brief 查询指定停靠区是否允许（对标 QToolBar::isAreaAllowed）。
 * @param self 目标工具栏指针；传入 NULL 时返回 false。
 * @param area 停靠区位掩码（单个位）。
 * @return area 在 allowedAreas 位掩码内返回 true。
 */
bool XToolBar_isAreaAllowed(const XToolBar* self, int area);
/** @brief 查询是否浮动（对标 QToolBar::isFloating）。
 * @details Qt 定义为 `isWindow()`（qtoolbar.cpp:599-602），本实现同口径：
 *          工具栏当前是否为独立顶层窗口（无父控件创建/被拖出停靠时真）。
 *          浮动态的变化（挂到主窗口 ⇒ 由顶层变子控件）会触发
 *          topLevelChanged 发射，见 XToolBar_topLevelChanged_signal。
 * @param self 目标工具栏指针；传入 NULL 时返回 false。
 * @return 浮动返回 true。
 */
bool XToolBar_isFloating(const XToolBar* self);
/** @brief 设置方形图标尺寸（便捷重载：宽高同值，委托 _2）。
 * @details 旧单值入口：按方边（宽=高）转发 XToolBar_setIconSize_2。
 *          <=0 按 Qt 的「无效 QSize」处理（见 _2）：回退主窗 iconSize /
 *          样式度量，而不是被静默忽略；同时清 explicitIconSize。
 */
void XToolBar_setIconSize(XToolBar* self, int size);
/** @brief 设置图标尺寸（对标 QToolBar::setIconSize(const QSize&)：宽高可不同）。
 * @details 逐轴语义**逐条对齐 qtoolbar.cpp:678-713**：
 *          ① 无效尺寸（任一轴 <= 0；Qt 的 QSize::isValid 边界在 X 的
 *             int 入口收紧为「非正即无效」，避免 0px 图标）**回退**：
 *             先取父主窗口的 iconSize（qtoolbar.cpp:682-694 的
 *             `mw->iconSize()` 分支），再不行取样式度量
 *             PM_ToolBarIconSize（:696-699），无度量回落 24；
 *          ② 尺寸真的变化时更新各按钮、重排、`setMinimumSize(0,0)`
 *             （qtoolbar.cpp:705）并发 iconSizeChanged；
 *          ③ 无论是否变化都记录 explicitIconSize =（入参有效）
 *             （qtoolbar.cpp:712；主窗口回填只在未显式设置时覆盖）。
 *          宽高逐轴保存、逐按钮下发 XAbstractButton_setIconSize（P3-29/30，
 *          新建按钮按当前尺寸初始化）**并重排按钮**（对标 Qt
 *          QToolBarLayout::layoutActions 按 item sizeHint 定行高与条目
 *          几何，qtoolbarlayout.cpp:460/463/508），同时刷新工具栏自身的
 *          sizeHint（高度随图标高增长，使承载布局能给出足够行高）。
 * @param self 目标工具栏指针；NULL 时无动作。
 * @param width 图标宽（px；<=0 视为无效并回退）。
 * @param height 图标高（px；<=0 视为无效并回退）。
 */
void XToolBar_setIconSize_2(XToolBar* self, int width, int height);
/** @brief 应用主窗口的图标尺寸（对标 QToolBarPrivate::_q_updateIconSize，
 *         qtoolbar.cpp:88-96）。
 * @details Qt 在 `QMainWindow::addToolBar`/`insertToolBar` 挂载时调用
 *          `_q_updateIconSize(d->iconSize)`，并在主窗 iconSizeChanged 信号
 *          到达时再次调用；该槽**只在工具栏自身未显式设置**时
 *          `q->setIconSize(sz)`，随后把 explicitIconSize 复位 false
 *          （qtoolbar.cpp:91-94，避免内部回填被记成显式设置）。
 *          XMainWindow 的 addToolBar/setIconSize 走同一入口。
 * @param self 目标工具栏；可为 NULL（无动作）。
 * @param size 主窗口当前图标尺寸（两轴）。
 * @return 无返回值。
 */
void XToolBar_applyParentIconSize(XToolBar* self, XSize size);
/** @brief 查询图标尺寸的宽（方形便捷视图，旧单值入口）。
 *  @note  Qt 无 int 版 iconSize；非方形时返回宽，二维尺寸用
 *         XToolBar_iconSize_2 读取。
 *  @param self 目标工具栏指针；NULL 时返回 24（缺省口径，
 *         Qt PM_ToolBarIconSize）。
 *  @return 图标宽像素值。 */
int XToolBar_iconSize(const XToolBar* self);
/** @brief 查询图标尺寸（对标 QToolBar::iconSize() 的 QSize 返回）。
 * @param self 目标工具栏指针；可为 NULL（此时输出缺省 24×24，与
 *        XToolBar_iconSize(NULL) 同口径）。
 * @param width 输出宽；可为 NULL。
 * @param height 输出高；可为 NULL。 */
void XToolBar_iconSize_2(const XToolBar* self, int* width, int* height);
void XToolBar_setToolButtonStyle(XToolBar* self, int style);
/** @brief 应用主窗口的按钮风格（对标 QToolBarPrivate::
 *         _q_updateToolButtonStyle，qtoolbar.cpp:98-105）。
 * @details Qt 在 `QMainWindow::addToolBar`/`insertToolBar` 挂载时调用
 *          `_q_updateToolButtonStyle(d->toolButtonStyle)`，并在主窗
 *          toolButtonStyleChanged 信号到达时再次调用；该槽**只在工具栏
 *          自身未显式设置**时 `q->setToolButtonStyle(style)`，随后把
 *          explicitToolButtonStyle 复位 false（qtoolbar.cpp:101-103）。
 *          XMainWindow 的 addToolBar/setToolButtonStyle 走同一入口。
 * @param self 目标工具栏；可为 NULL（无动作）。
 * @param style XToolButtonStyle 取值。
 * @return 无返回值。
 */
void XToolBar_applyParentToolButtonStyle(XToolBar* self, int style);
int XToolBar_toolButtonStyle(const XToolBar* self);

/* ==================== 动作与控件管理 ==================== */

/** @brief 追加动作（对标 addAction(QAction*)；动作与按钮归工具栏）。 */
void XToolBar_addAction(XToolBar* self, XAction* action);
/** @brief 以文本创建动作并追加（对标 addAction(const QString&)；
 *         返回的动作归工具栏所有）。 */
/**
 * @brief      添加动作。
 */
XAction* XToolBar_addAction_2(XToolBar* self, const char* utf8);
/** @brief 追加分隔条（对标 addSeparator；返回分隔动作）。 */
XAction* XToolBar_addSeparator(XToolBar* self);
/** @brief 在 before 动作之前插入分隔条（对标 insertSeparator；before 为
 *         NULL 时等价追加）。 */
/**
 * @brief      插入分隔条。
 */
XAction* XToolBar_insertSeparator(XToolBar* self, XAction* before);
/** @brief 追加控件（对标 QToolBar::addWidget；控件归工具栏接管）。
 * @details Qt 返回代表该控件的 QWidgetAction*（qtoolbar.cpp:792-799
 *          `new QWidgetAction(this)` + setDefaultWidget + addAction）；
 *          本库以「占位动作 + 平行控件表」承载，返回该占位动作借用
 *          指针（归工具栏所有，调用方不得释放）。
 * @param self 目标工具栏；可为 NULL。
 * @param widget 待追加控件；可为 NULL（无操作）。
 * @return 占位动作借用指针（可用 XToolBar_widgetForAction 反查控件）；
 *         self/widget 为 NULL 或创建失败返回 NULL。
 */
XAction* XToolBar_addWidget(XToolBar* self, XWidget* widget);
/** @brief 在 before 动作之前插入控件（对标 QToolBar::insertWidget；before
 *         为 NULL 时等价追加；控件归工具栏接管，占位动作归工具栏）。
 * @param self 目标工具栏；可为 NULL。
 * @param before 参考动作借用指针；可为 NULL（等价追加）。
 * @param widget 待插入控件；可为 NULL（无操作）。
 * @return 占位动作借用指针；参数无效或创建失败返回 NULL。
 */
XAction* XToolBar_insertWidget(XToolBar* self, XAction* before,
                               XWidget* widget);
/** @brief 查询与动作关联的控件（对标 QToolBar::widgetForAction）。
 * @details addWidget/insertWidget 登记的控件原样返回；普通动作返回布局里
 *          呈现它的 XToolButton（P0-84：m_buttons 与 m_actions 平行一一
 *          对应，Qt 返回该动作的 QToolButton）。返回**借用**指针——按钮
 *          归工具栏所有，调用方不得释放（误删即破坏工具栏）。 */
/**
 * @brief      查询动作关联控件。
 */
XWidget* XToolBar_widgetForAction(XToolBar* self, XAction* action);
/** @brief 移除动作（对标 removeAction：只摘除动作与按钮，**不删除动作
 *         对象**；工具栏自建动作仍以工具栏为 QObject 父，随工具栏析构）。 */
void XToolBar_removeAction(XToolBar* self, XAction* action);
/** @brief 清空全部动作（对标 QToolBar::clear：逐条 removeAction——
 *         只清动作列表，不删除动作对象，qtoolbar.cpp:743-748）。 */
/**
 * @brief      清空内容（对标 Qt 同名槽）。
 */
void XToolBar_clear(XToolBar* self);
/** @brief 动作数量（分隔条计入）。 */
int XToolBar_actionCount(const XToolBar* self);
/** @brief 查询指定索引的动作；越界返回 NULL。 */
XAction* XToolBar_action(const XToolBar* self, int index);
/** @brief 返回局部坐标处的动作（对标 QToolBar::actionAt）。
 * @param self 目标工具栏；可为 NULL。
 * @param pos 局部坐标借用指针；可为 NULL。
 * @return 命中返回对应动作；未命中或参数无效返回 NULL。
 */
XAction* XToolBar_actionAt(const XToolBar* self, const XPoint* pos);
/** @brief 返回动作在局部坐标中的几何（对标 QToolBar::actionGeometry）。
 * @param self 目标工具栏；可为 NULL。
 * @param action 目标动作借用指针；可为 NULL。
 * @return 命中返回动作矩形；未命中返回空矩形 (0,0,0,0)。
 */
XRect XToolBar_actionGeometry(const XToolBar* self, XAction* action);
/** @brief 显示/隐藏工具栏的开关动作（对标 QToolBar::toggleViewAction；
 *         动作由工具栏拥有，触发时切换可见性）。 */
/**
 * @brief      获取切换可见性动作。
 */
XAction* XToolBar_toggleViewAction(XToolBar* self);

/* ==================== 信号 ==================== */

/**
 * @brief      动作触发信号（真发射）。
 */
void* XToolBar_actionTriggered_signal(XToolBar* self, XAction* action);
void* XToolBar_actionHovered_signal(XToolBar* self, XAction* action);
void* XToolBar_orientationChanged_signal(XToolBar* self, int orientation);
void* XToolBar_movableChanged_signal(XToolBar* self, bool movable);
/** @brief 允许停靠区变化信号（对标 QToolBar::allowedAreasChanged）。
 * @param self 目标工具栏指针；可为 NULL。
 * @param areas 新的允许停靠区位掩码。
 * @return 信号函数标识；供 XObject_connect 使用。
 */
void* XToolBar_allowedAreasChanged_signal(XToolBar* self, int areas);
/** @brief 按钮风格变化信号（对标 QToolBar::toolButtonStyleChanged）。
 * @param self 目标工具栏指针；可为 NULL。
 * @param style 新的按钮风格码。
 * @return 信号函数标识；供 XObject_connect 使用。
 */
void* XToolBar_toolButtonStyleChanged_signal(XToolBar* self, int style);

/**
 * @brief      可见性变化信号（真发射；show/hide 事件驱动，对标
 *             QToolBar::visibilityChanged）。
 * @details    XToolBar 显示时发射 visibilityChanged(true)，隐藏时发射
 *             visibilityChanged(false)；self 非 NULL 且有已连接槽时经
 *             XObject_emitSignal 同步通知，否则只返回信号标识。
 * @param      self 目标工具栏指针；可为 NULL。
 * @param      visible true 表示已显示，false 表示已隐藏。
 * @return     不透明的 visibilityChanged 信号标识；返回值不指向可释放
 *             对象，也不得解引用。
 */
void* XToolBar_visibilityChanged_signal(XToolBar* self, bool visible);
/** @brief iconSizeChanged(int,int) 信号（对标 QToolBar::iconSizeChanged；
 *         载荷：宽,高；当前为方边尺寸 size×size）。 */
void* XToolBar_iconSizeChanged_signal(XToolBar* self, int width, int height);

/**
 * @brief      浮动状态变化信号（对标 QToolBar::topLevelChanged）。
 * @details    Qt 中工具栏被拖出停靠区成为独立顶层窗口时发射
 *             topLevelChanged(true)，重新停靠时发射 false；Qt 的发射点
 *             在停靠布局体系的浮/停切换处（qtoolbar.cpp:126-142
 *             `QToolBarPrivate::setWindowState`：
 *             `if (floating != wasFloating) emit q->topLevelChanged(floating);`）。
 *             发射点与 Qt 一致：浮/停切换（isWindow 真实翻转）时发一次。
 *             工具栏的浮动口径是 `isWindow()`（qtoolbar.cpp:599-602）；
 *             两条路径都会改变它：
 *             ① 用户拖动（B8）：把手拖出主窗→顶层化（isWindow true）⇒
 *                发 topLevelChanged(true)；拖回主窗换父为子控件⇒发 false；
 *             ② 主窗口挂载/摘挂（XMainWindow_addToolBar 换父）：挂载使
 *                isWindow 由 true 变 false ⇒ 发 false；removeToolBar 后
 *                仍为子控件（Qt 探针：isWindow 仍 0）⇒ 不发。
 *             变化检测由换父事件（XEVENT_TYPE_PARENT_CHANGE）驱动，
 *             基准位 m_lastFloating 随结构体清零初始化。
 * @note       发射仍集中在 xtb_syncFloatingState 一处（换父事件驱动），
 *             拖动体系不额外发射，避免重复。
 * @param      self 目标工具栏指针；可为 NULL。
 * @param      topLevel true 表示工具栏变为顶层（浮动），false 表示已
 *             停靠。
 * @return     不透明的 topLevelChanged 信号标识；供 XObject_connect 使用。
 */
void* XToolBar_topLevelChanged_signal(XToolBar* self, bool topLevel);

#ifdef __cplusplus
}
#endif
#endif /* XWIDGET_ON && XACTION_ON && XTOOLBUTTON_ON && XTOOLBAR_ON */

#endif /* XGUI_ON */

#endif /* XTOOLBAR_H */
