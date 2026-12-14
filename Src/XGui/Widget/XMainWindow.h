/******************************************************************************
 * @file       XMainWindow.h
 * @brief      XMainWindow 主窗口控件（对标 Qt 6.8 QMainWindow 核心
 *             公共 API）。
 * @details    功能范围：
 *             - menuBar()/setMenuBar()、menuWidget()/setMenuWidget()
 *               （惰性创建内置 XMenuBar / 接管任意位置控件）；
 *             - createPopupMenu()（新建停靠/工具栏右键菜单，归调用方）；
 *             - statusBar()/setStatusBar()（惰性创建内置 XStatusBar）；
 *             - addToolBar(area, toolbar)/addToolBar_2(title)（创建）、
 *               insertToolBar/removeToolBar、
 *               insertToolBarBreak/removeToolBarBreak/toolBarBreak、
 *               iconSize/setIconSize、setToolButtonStyle/toolButtonStyle；
 *             - setCentralWidget/centralWidget/takeCentralWidget；
 *             - addDockWidget(area, dock)/removeDockWidget、
 *               splitDockWidget/tabifyDockWidget/tabifiedDockWidgets/
 *               restoreDockWidget/resizeDocks、isSeparator；
 *             - setDockOptions/dockOptions（VerticalTabs 即时重排；
 *               AnimatedDocks/AllowNestedDocks/ForceTabbedDocks 落到
 *               拖放落点与落位动画路径，2026-11-28 dock-options 起；
 *               GroupedDragging 落到整组浮窗拖出/放回路径，SP-08b 起）；
 *             - 布局：菜单栏(顶) → 工具栏区 → 中央控件 → 停靠区 →
 *               状态栏(底)，resizeEvent 触发重排。
 * @note       模块总开关 XMAINWINDOW_ON 定义于 XGuiConfig.h。
 * @note       停靠体系为简化模型 + 布局内核（2026-11-24 GAP-08 起）：
 *             四个停靠区（左/右两条停靠列 + Top/Bottom 两条停靠行）参与
 *             几何布局——列内可见面板按登记顺序行堆叠（行高可经
 *             resizeDocks 覆盖，列宽默认 160 像素），行内可见面板按登记
 *             顺序横排（宽度可经 resizeDocks 覆盖，行高默认 100 像素）；
 *             四角归属（setCorner/corner，缺省 Top/Top/Bottom/Bottom）是
 *             四区根的角裁剪输入：角归行 ⇒ 该行横跨到这一侧边缘、列让位；
 *             角归列 ⇒ 该列纵跨到这一侧边缘、行让位（对标
 *             QDockAreaLayout::setGrid，qdockarealayout.cpp:2896-2980；
 *             也决定区根分隔带的命中范围）；
 *             标签组只记录分组与活动面板。区**内部**分割由停靠布局内核
 *             XDockAreaLayout（m_dockTree，QDockAreaLayout 的 C 等价物）
 *             单实现承担：平铺态树=区根直挂普通叶、sep=0，几何与旧简化
 *             布局逐位一致；嵌套 CELL 与兄弟分隔条由内核树表达（isSeparator
 *             可命中，页签化区返回空）；splitDockWidget 真二分接线于
 *             2026-11-24 GAP-09 落地——after 为普通叶时才二分，在标签组
 *             命中组叶时改走 tabifyDockWidget（second 进组当新页签、不
 *             切分；对齐 qmainwindow.cpp:1072-1090 文档原句），嵌套 CELL
 *             兄弟分隔条与区根边界带均可鼠标拖动
 *             （拖动写兄弟槽位差/四区厚度，同 resizeDocks 通道）；
 *             saveState/restoreState v4 + restoreDockWidget 表项恢复
 *             于同日 GAP-10 落地（快照扩展 topLevelRect/树形状段 n、
 *             saveState 侧落表 placeholder 恢复）。隐藏
 *             面板的空间让给同区其余
 *             面板，但隐藏前尺寸经 XDockWidget 的 m_keptSize 记账，
 *             重新显示后的第一次布局按该尺寸兑现（Qt
 *             QDockAreaLayoutItem::KeepSize 同义，qdockarealayout.cpp:
 *             3487-3495/576-611）。浮动（setFloating(true)）面板脱离
 *             主窗布局，成独立顶层窗口。相关接口的 @note 逐条注明与
 *             Qt 6.8.3 的差异。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XMAINWINDOW_H
#define XMAINWINDOW_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "XGuiConfig.h"
#include "XWidget.h"
#if XDOCKWIDGET_ON
#include "XDockWidget.h"
#include "XToolBar.h"
#endif

/* 停靠区布局内核（定义见 XDockAreaLayout.h；本结构体只持指针，前置
 * 声明避免与内核头互相包含。2026-11-24 GAP-08 起步。） */
typedef struct XDockAreaLayout XDockAreaLayout;
typedef struct XDockAreaItem XDockAreaItem;
#if XMENU_ON
#include "XMenu.h"
#endif

#if XWIDGET_ON && XMAINWINDOW_ON

/** @brief 主窗口停靠选项（对标 QMainWindow::DockOption，数值一致）。 */
typedef enum XMainWindowDockOption
{
    XMainWindowDockOption_AnimatedDocks = 0x01,
    XMainWindowDockOption_AllowNestedDocks = 0x02,
    XMainWindowDockOption_AllowTabbedDocks = 0x04,
    XMainWindowDockOption_ForceTabbedDocks = 0x08,
    XMainWindowDockOption_VerticalTabs = 0x10,
    XMainWindowDockOption_GroupedDragging = 0x20
} XMainWindowDockOption;

/** @brief 停靠面板落位动画条目（[dock-options 2026-11-28] AnimatedDocks
 *         真消费；对标 QWidgetAnimator 的 per-widget QPropertyAnimation
 *         映射，qwidgetanimator.cpp:70-96）。
 * @details 值结构体（m_dockAnims 向量元素）：停靠布局落位时目标几何 !=
 *          当前几何且 AnimatedDocks 开启 ⇒ 以当前几何为起点插值推进
 *          （InOutQuad，时长=样式提示 SH_Widget_Animation_Duration）；
 *          到点即贴齐目标并出列。 */
typedef struct XmwDockAnim
{
    XDockWidget* m_dock; /**< 动画面板（借用）。 */
    XRect m_from;        /**< 起始几何（面板当时几何；重启时刷新）。 */
    XRect m_to;          /**< 目标几何（布局落位矩形）。 */
    int64_t m_startMs;   /**< 起始时刻（毫秒纪元；墙钟口径同 XTreeView
                          *   B25 动画）。 */
    uint8_t m_active;    /**< 在途标记（出列即删条目，本位仅过渡）。 */
} XmwDockAnim;

XCLASS_DEFINE_BEGING(XMainWindow)
/** @brief 右键弹出菜单虚槽（对标 QMainWindow::createPopupMenu **virtual**，
 *         qmainwindow.h:153；〔2026-11-21 开放〕）。
 *  @details Qt 里主窗口在用户激活上下文菜单时调用本函数（右键停靠面板或
 *           工具栏，qmainwindow.cpp:1423），要自定义弹出菜单就**重新实现**
 *           它并返回新建菜单（所有权转交调用方，qmainwindow.cpp:1445-1449）。
 *           本框架缺省实现与 Qt 同款：先挂各停靠面板的 toggleViewAction、
 *           再加分隔条、最后挂各工具栏的 toggleViewAction；既无停靠面板
 *           也无工具栏时返回 NULL（对齐 Qt 返回 nullptr）。
 *           〔2026-11-21 开放〕此前本入口是普通函数、不在虚表 ⇒ 派生主
 *           窗口无法覆写 ⇒ 矩阵 §2 登记的「能力面缺口」。现提为虚槽，
 *           派生类在 `XVTABLE_OVERLOAD_DEFAULT(EXMainWindow_CreatePopupMenu,
 *           …)` 挂自己的实现即可；槽内要回落基类口径用
 *           `XClass_Parent(XMainWindow, EXMainWindow_CreatePopupMenu,
 *           XMenu*(*)(XMainWindow*))`。
 *  @note    槽号追加在父类（XWidget）之后、既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XMainWindow, CreatePopupMenu) = XCLASS_VTABLE_GET_SIZE(XWidget),
XCLASS_DEFINE_END(XMainWindow)

typedef struct XMainWindow
{
    XWidget m_base;              /**< 基类成员；必须是第一个。 */
    /* ---- 指针组（8 字节对齐，置顶） ---- */
    XWidget* m_menuBar;          /**< 菜单栏（XMenuBar*，拥有或外部）。 */
    XWidget* m_statusBar;        /**< 状态栏（XStatusBar*，拥有或外部）。 */
    XWidget* m_central;          /**< 中央控件（借用）。 */
    XVector* m_toolBars;         /**< 工具栏数组（XToolBar*，借用）。 */
    XVector* m_toolBarAreas;     /**< 工具栏停靠区域（int）。 */
    XVector* m_docks;            /**< 停靠面板数组（XDockWidget*，借用）。 */
    XVector* m_dockAreas;        /**< 停靠面板区域（int）。 */
    XVector* m_dockHeights;      /**< 停靠面板跨向尺寸覆盖（int，与
                                  *   m_docks 同长；语义随区域：左/右列
                                  *   面板 = 行高覆盖，Top/Bottom 行面板
                                  *   = 宽度覆盖；0 = 自动均分；对标
                                  *   resizeDocks 的结果存储）。 */
    XVector* m_dockTabGroups;    /**< 停靠面板标签组（元素为 XVector*，
                                  *   组内为 XDockWidget* 借用指针；仅记录
                                  *   成组关系；页签条渲染见 m_dockTabBars）。 */
    XVector* m_dockTabBars;      /**< 标签组页签条（元素为 XTabBar*，与
                                  *   m_dockTabGroups 按下标平行；使 tab 化
                                  *   结果可见可切换，对标 Qt 每标签组的
                                  *   QTabBar）。 */
    XWidget* m_activeTabifiedDock; /**< 最近激活的标签化停靠面板（借用）。 */
    XWidget* m_dropIndicator;  /**< 拖放落点指示器（XRubberBand*，惰性
                                *   创建的主窗口子控件，随父级联销毁、
                                *   创建一次后跨拖拽复用；对标 Qt
                                *   QMainWindowLayout::gapIndicator 的
                                *   QRubberBand(QRubberBand::Rectangle,
                                *   parentWidget())，qmainwindowlayout.cpp
                                *   :2963-2964）。 */
    XVector* m_dockTabBarPool; /**< 回收页签条池（XTabBar* 数组；组解散
                                *   时页签条只隐藏不销毁——拖放回调链内
                                *   删除会经析构级联触发事件分发崩溃——
                                *   入池待复用，避免反复拖出/停靠每次
                                *   遗弃一个隐藏页签条子控件线性累积）。
                                *   池中条目仍为主窗口子控件，随主窗级
                                *   联销毁；本向量仅持指针。 */
    /* ---- 2 字节组 ---- */
    int16_t m_leftDockWidth;     /**< 左侧停靠列宽度（像素；默认 160，
                                  *   可经 resizeDocks 横向调整）。 */
    int16_t m_rightDockWidth;    /**< 右侧停靠列宽度（像素；默认 160，
                                  *   可经 resizeDocks 横向调整）。 */
    int16_t m_topDockHeight;     /**< 顶部停靠行高度（像素；默认 100，
                                  *   可经 resizeDocks 纵向调整）。 */
    int16_t m_bottomDockHeight;  /**< 底部停靠行高度（像素；默认 100，
                                  *   可经 resizeDocks 纵向调整）。 */
    uint16_t m_iconSizeW;        /**< 工具栏图标宽（像素；缺省取样式度量
                                  *   PM_ToolBarIconSize（公共风格 24），
                                  *   无度量回落 24；对标
                                  *   QMainWindow::iconSize().width()，
                                  *   qmainwindow.cpp:123-125）。 */
    uint16_t m_iconSizeH;        /**< 工具栏图标高（像素；缺省同宽，见
                                  *   m_iconSizeW）。 */
    uint16_t m_corner;           /**< 角控件位置位集（对标 corner；4 角
                                  *   × 4 位半字节，每半字节为停靠区域码；
                                  *   缺省 0x8844 = Top/Top/Bottom/Bottom，
                                  *   对标 qdockarealayout.cpp:2374-2377）。 */
    uint16_t m_stateVersion;     /**< 应用侧状态版本（对标 Qt
                                  *   saveState(version)/restoreState(
                                  *   state, version) 的 version 参数：
                                  *   应用自定义的存档代次，用于判定陈旧
                                  *   存档；框架内建格式版本另计）。 */
    /* ---- 1 字节组 ---- */
    uint8_t m_dockOptions;       /**< 停靠选项（XMainWindowDockOption 位
                                  *   组合，最大 0x20）。 */
    uint8_t m_toolButtonStyle;   /**< 全局工具按钮样式（XToolButtonStyle
                                  *   取值，0..4）。 */
    uint8_t m_dropAreaShown;     /**< 指示器当前展示的区域码（0=隐藏；
                                  *   hoverDrop 幂等门——区域未变时不重复
                                  *   setGeometry/show/raise，拖动中每条
                                  *   移动都调用 hoverDrop，冗余的同步
                                  *   SetWindowPos 往返会放大呈现压力）。 */
    uint8_t m_tabShape;          /**< 页签形状（对标 tabShape；0=Rounded，
                                  *   1=Triangular）。 */
    uint8_t m_tabPositions[4];   /**< 逐停靠区页签位置（对标 Qt
                                  *   QMainWindowLayout::tabPositions[]：
                                  *   下标序=左/右/顶/底，**缺省全 South(1)**
                                  *   （qmainwindowlayout.cpp:2710-2712），
                                  *   setTabPosition 按区域掩码逐区写入、
                                  *   tabPosition 按区读取；Qt 语义为逐区
                                  *   而非全局单值）。 */
    /* ---- 位域组（6 个布尔打包 1 字节） ---- */
    uint8_t m_menuBarOwned : 1;  /**< 菜单栏是否内部创建。 */
    uint8_t m_statusBarOwned : 1;/**< 状态栏是否内部创建。 */
    uint8_t m_inTabSync : 1;     /**< 页签条同步重入保护：xmw_layout 回填
                                  *   current 下标时置位，抑制 currentChanged
                                  *   槽递归重排。 */
    uint8_t m_inGroupSync : 1;   /**< 标签组同步重入保护：dockGroupSync 修改
                                  *   面板可见性触发 show/hide 事件 → 回触
                                  *   updateDockLayout → 递归 dockGroupSync，
                                  *   防止递归破坏停靠状态。 */
    uint8_t m_documentMode : 1;  /**< 文档模式（对标 documentMode）。 */
    uint8_t m_unifiedTitleAndToolBarOnMac : 1; /**< 统一标题栏（仅 macOS 生效；
                                                  非 Apple 构建 setter 无操作、
                                                  getter 恒 false，对齐 Qt 裁剪）。 */
    /* 位域组：6 个布尔打包 1 字节。animated/dockNestingEnabled 不入本组
       ——它们是 m_dockOptions 的 AnimatedDocks/AllowNestedDocks 位
       （对标 Qt，P0-87/P0-88）。 */
    /* [Qt6.8 对齐 2026-11-22] explicitIconSize：iconSize 是否由调用方
     * **显式**设置（对标 QMainWindowPrivate::explicitIconSize，
     * qmainwindow.cpp:47/54/422）。无效 QSize 调用同样按入参清位；样式
     * 变化事件可据此决定是否重查 PM_ToolBarIconSize（Qt :1283）。尾部
     * 追加（结构体初值串位铁律）。 */
    uint8_t m_explicitIconSize;  /**< setIconSize 以**合法**尺寸调用过；
                                      构造/无效尺寸调用后为 0。 */
    /* [停靠布局内核 2026-11-24 GAP-08] 尾部追加（结构体初值串位铁律）；
     * 公共头结构体改动 ⇒ 必须全量重编（AGENTS 2026-11-14 实锅同款）。 */
    XDockAreaLayout* m_dockTree; /**< 停靠区布局树（内核拥有，init 创建/
                                  *   deinit 销毁；区根内部分割与嵌套分隔
                                  *   条的单一事实源，见 XDockAreaLayout.h）。 */
    XVector* m_savedEntries;     /**< saveState 侧落表面板表（元素
                                  *   XmwSavedDockEntry 值结构体；GAP-10
                                  *   restoreDockWidget/saveState v4 消费，
                                  *   本轮仅平行登记占位）。 */
    /* [GAP-09 可拖分隔条 2026-11-24] 尾部追加（串位铁律同上）。分隔条
     * 拖动会话（press 命中记录、move 写槽位差、release 收口；非拖动态
     * 恒零/NULL）。 */
    XDockAreaItem* m_sepDragCell;  /**< 拖动中的分隔条所在 CELL（借用；
                                    *   NULL=当前未拖嵌套分隔条）。 */
    int m_sepDragIndexA;           /**< 分隔条左/上侧条目子下标。 */
    int m_sepDragIndexB;           /**< 分隔条右/下侧条目子下标。 */
    int m_sepDragPos0;             /**< 按下点沿拖动轴坐标（客户区）。 */
    int m_sepDragFirst;            /**< 按下时前块尺寸（沿拖动轴）。 */
    int m_sepDragSecond;           /**< 按下时后块尺寸（沿拖动轴）。 */
    int m_sepDragBand;             /**< 区根边界带拖动（0=非边界带；
                                    *   1=Left 2=Right 3=Top 4=Bottom，
                                    *   同 xmw_dockAreaIndex 序+1）。 */
    int m_sepDragBandPos0;         /**< 边界带按下点坐标（Left/Right 带
                                    *   取 x，Top/Bottom 带取 y）。 */
    int m_sepDragBandSize0;        /**< 边界带按下时对应区厚度（列宽/行高）。 */
    uint8_t m_sepDragActive;       /**< 拖动会话进行中（含边界带）。 */
    /* [dock-options 2026-11-28] 尾部追加（结构体初值串位铁律；公共头结
     * 构体改动 ⇒ 必须全量重编——AGENTS 2026-11-14 实锅同款）。停靠落位
     * 动画（AnimatedDocks 真消费，对标 QWidgetAnimator）。 */
    XVector* m_dockAnims;          /**< 在途落位动画（元素 XmwDockAnim 值
                                    *   结构体；无在途动画时为 NULL/空）。 */
    XTimerId m_dockAnimTimerId;    /**< 动画帧定时器（XTIMER_INVALID_ID=
                                    *   未挂；16ms 帧步进同 XTreeView B25）。 */
    uint8_t m_dockAnimArm;         /**< 本轮布局落位按动画推进（1=落位提
                                    *   交路径置位，apply 写几何处消费后
                                    *   清零；Qt relayout 的 animate=false
                                    *   路径——resize/分隔条拖动——不置
                                    *   位，几何照旧直贴）。 */
    XDockWidget* m_dockAnimSkip;   /**< 本轮豁免动画的面板（借用；落位提
                                    *   交里刚从浮动态接回的面板——Qt 对
                                    *   它的动画是「浮窗几何飞向落点再回
                                    *   嫁」（qmainwindowlayout.cpp:2621-
                                    *   2624 animationFinished 回调），
                                    *   X 直接回嫁落位，该面板本轮直贴；
                                    *   让位邻板的 move 仍动画）。 */
    /* [GroupedDragging 组浮窗容器 2026-12-06 SP-08b] 尾部追加（结构体初
     * 值串位铁律；公共头结构体改动 ⇒ 必须全量重编——AGENTS 2026-11-14
     * 实锅同款）。组浮窗容器窗口（对标 QDockWidgetGroupWindow，文档
     * qmainwindowlayout.cpp:172-201：承载多个 QDockWidget 浮在一起、
     * 组内成员 isFloating()==false、单成员容器只许临时存在）。元素为
     * XWidget*（本框架拥有：无父即顶层窗；成员面板仍登记在本主窗口，
     * 父链暂挂容器）。 */
    XVector* m_dockFloatGroups;    /**< 组浮窗容器窗口表（XWidget*；空表
                                    *   = 无浮窗组）。 */
    /* [第六波 MAINWIN 2026-12-11] 尾部追加（结构体初值串位铁律；公共头
     * 结构体改动 ⇒ 必须全量重编——AGENTS 2026-11-14 实锅同款）。 */
    XVector* m_tabifiedOthers;    /**< tabifiedDockWidgets 的借用结果缓冲
                                    *   （元素 XDockWidget*，主窗口拥有：
                                    *   init 创建/deinit 释放；每次调用先
                                    *   清空再重填，只含 dock 之外的同组
                                    *   成员，独占标签条时为空表）。 */
} XMainWindow;

/** @brief XMainWindowclassinit（对标 Qt 同名接口）。
 * @return 返回对象指针；无效时返回 NULL。
 */
XVtable* XMainWindow_class_init(void);
void XMainWindow_init(XMainWindow* self, XWidget* parent,
                      XWidgetFlags flags);
#define XMainWindow_create(parent, flags) XMainWindow_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
XMainWindow* XMainWindow_create_ex(XMemoryType memory, XWidget* parent,
                                   XWidgetFlags flags);

/* ==================== 菜单栏与状态栏 ==================== */

/** @brief 返回内置菜单栏（不存在则惰性创建；对标 menuBar()）。 */
XWidget* XMainWindow_menuBar(XMainWindow* self);
/** @brief 设置外部菜单栏（对标 setMenuBar）。 */
void XMainWindow_setMenuBar(XMainWindow* self, XWidget* menuBar);
/** @brief 查询菜单栏位置控件（对标 QMainWindow::menuWidget）。
 * @details 与 menuBar() 不同：本函数不惰性创建，直接返回 setMenuWidget/
 *          setMenuBar 放置在该位置的控件（可能是非菜单栏控件）。
 * @param self 目标主窗口；可为 NULL。
 * @return 菜单栏位置控件借用指针；未设置或 self 为 NULL 时返回 NULL。
 */
XWidget* XMainWindow_menuWidget(const XMainWindow* self);
/** @brief 设置菜单栏位置控件（对标 QMainWindow::setMenuWidget）。
 * @details Qt 中 setMenuBar 即转发 setMenuWidget，两者完全等价；本函数与
 *          XMainWindow_setMenuBar 行为一致：**旧控件（内部惰性创建或
 *          外部传入）替换即销毁**（Qt deleteLater ≡ 本框架即时销毁，
 *          qmainwindow.cpp:527-534），传入控件经 setParent 归本主窗口
 *          所有（Qt 同款接管，「QMainWindow takes ownership」）——
 *          此后不得再由调用方删除，NULL 表示清空该位置；随后重排。
 * @param self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @param menuWidget 菜单栏位置控件指针（所有权随本调用转交主窗口）；
 *        可为 NULL 表示清空该位置。
 * @return 无返回值。
 */
void XMainWindow_setMenuWidget(XMainWindow* self, XWidget* menuWidget);
#if XMENU_ON
/** @brief 新建停靠面板/工具栏右键弹出菜单（对标 createPopupMenu
 *         **virtual**，qmainwindow.h:153）。
 * @details 新建 XMenu 并把父对象设为本主窗口（未释放时随主窗口析构
 *          级联销毁）；随菜单按「停靠面板 toggleViewAction → 分隔条 →
 *          工具栏 toggleViewAction」顺序填充（qmainwindow.cpp:1478；
 *          XMenu_insertAction 借用挂接，动作本体仍归原控件，Qt 同语义）。
 *          **浮动面板**（XDockWidget_isFloating）不参与填充、也不计入
 *          「可填充项」（Qt 以 dockAreaLayout.indexOf 过滤，
 *          qmainwindow.cpp:1465-1471）。
 *          〔2026-11-21 开放〕本入口现为**虚槽分派入口**：派生主窗口在
 *          `XVTABLE_OVERLOAD_DEFAULT(EXMainWindow_CreatePopupMenu, …)`
 *          挂自己的实现即可接管（Qt 同款：重实现并返回新建菜单，所有权
 *          转交调用方，qmainwindow.cpp:1445-1449）；未挂表时走基类缺省
 *          （VXMainWindow_createPopupMenu，行为与改造前逐条一致）。
 * @param self 目标主窗口；可为 NULL。
 * @return 新建的 XMenu 指针，所有权归调用方，必须用 XClassDelete
 *         释放；self 为 NULL、无工具栏且无停靠面板（无可填充项，对齐
 *         Qt 返回 nullptr）或分配失败时返回 NULL。
 */
XMenu* XMainWindow_createPopupMenu(XMainWindow* self);
#endif /* XMENU_ON */
/** @brief 返回内置状态栏（不存在则惰性创建；对标 statusBar()）。 */
XWidget* XMainWindow_statusBar(XMainWindow* self);
/** @brief 设置外部状态栏（对标 setStatusBar）。 */
void XMainWindow_setStatusBar(XMainWindow* self, XWidget* statusBar);

/* ==================== 中央控件与工具栏 ==================== */

void XMainWindow_setCentralWidget(XMainWindow* self, XWidget* widget);
/** @brief XMainWindowcentral控件（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
XWidget* XMainWindow_centralWidget(const XMainWindow* self);
/** @brief XMainWindowtakeCentral控件（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
XWidget* XMainWindow_takeCentralWidget(XMainWindow* self);
/** @brief XMainWindowadd工具条（对标 Qt 同名接口）。
 * @details 对标 QMainWindow::addToolBar(area, toolbar)：工具栏**已登记**
 *          时按「移动」处理——只改其停靠区域，不新增登记条目（Qt 的
 *          QToolBarAreaLayout 以指针为键，本机 Qt 6.8.0 实测
 *          toolBarArea 随每次 addToolBar 返回最新区域）；重复登记会使
 *          toolBarArea/toolBarBreak 读到最旧条目、并把同一工具栏摆两次。
 *          **两处拒收**（均为可观测：告警 + 不登记，toolBarArea 保持 0）：
 *          ① 区域参数非法（对标 Qt checkToolBarArea，qmainwindow.cpp:
 *             664-677，告警文案与 Qt 同为 "QMainWindow::addToolBar:
 *             invalid 'area' argument"）；
 *          ② 目标停靠区不在工具栏的 allowedAreas 内（**allowedAreas 的
 *             挂载点消费**）——Qt 的 isAreaAllowed 原生消费点在**拖拽
 *             落点**（qmainwindowlayout.cpp:3121-3127；addToolBar 本身
 *             不校验，本机 Qt 6.8.0 探针：allowed=Top 时
 *             addToolBar(Bottom) 仍成功、toolBarArea 返回 8）。X 现已
 *             补齐落点消费（XMainWindow_plugToolBarAt：落点区不被允许
 *             ⇒ plug 失败 ⇒ 保持浮动）+ 本挂载点拒收——挂载点校验是
 *             X 的移植口径（比 Qt 严一档），保留以约束程序化挂载。
 *             〔第六波 2026-12-11〕该第二道与 Qt 不符，订正须同批改
 *             XToolBarAlignTest.c 的旧行为锁（scope 外），本轮 skipped。
 *          **挂载后继承主窗属性**（对标 qmainwindow.cpp:740-744）：
 *          对 XToolBar 调 XToolBar_applyParentIconSize(m_iconSize) 与
 *          XToolBar_applyParentToolButtonStyle(m_toolButtonStyle)——
 *          仅工具栏未显式设置时覆盖；已登记工具栏再次 addToolBar（移动）
 *          同样重放（Qt 每次都会 disconnect→update→connect）。
 * @param self 目标控件指针。
 * @param area 区域枚举（Left=1/Right=2/Top=4/Bottom=8）。
 * @param toolbar 工具栏指针。
 * @return 无返回值。
 */
void XMainWindow_addToolBar(XMainWindow* self, int area, XWidget* toolbar);
/** @brief X主窗口addToolBar（对标 Qt QMainWindow::addToolBar(QToolBar*)）。
 * @details 无区域重载：工具栏加入顶部区域（对标 Qt：缺省加到
 *          Qt::TopToolBarArea）。
 * @param self 目标主窗口。
 * @param toolbar 工具栏控件（借用；挂入本窗口）。
 * @return 无返回值。
 */
void XMainWindow_addToolBar_2(XMainWindow* self, XWidget* toolbar);
/** @brief XMainWindowadd工具条2（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param utf8Title const char 参数。
 * @return 返回对象指针；无效时返回 NULL。
 */
XWidget* XMainWindow_addToolBar_3(XMainWindow* self, const char* utf8Title);
/** @brief 查询全局工具栏图标尺寸（对标 QMainWindow::iconSize）。
 * @param self 目标主窗口；可为 NULL。
 * @return 图标宽像素值（缺省取样式 PM_ToolBarIconSize，公共风格 24；
 *         非方形时取宽）；self 为 NULL 时返回 24。
 * @note 兼容旧签名：Qt 返回 QSize；本接口按方边（宽=高）视图取值。
 *       需要 Qt 的二维尺寸用 XMainWindow_iconSize_2。
 */
int XMainWindow_iconSize(const XMainWindow* self);
/** @brief 查询全局工具栏图标尺寸（QSize 语义重载，对标
 *         QMainWindow::iconSize 的 QSize 返回类型）。
 * @details 与 XMainWindow_iconSize 读同一份尺寸记录：用
 *          XMainWindow_setIconSize（方边）设置时宽=高；用
 *          XMainWindow_setIconSize_2 设置时按给定宽高分别保存。
 * @param self 目标主窗口；可为 NULL。
 * @return (width,height)；self 为 NULL 时返回 (24,24)（公共风格
 *         PM_ToolBarIconSize 缺省）。
 */
XSize XMainWindow_iconSize_2(const XMainWindow* self);
/** @brief 设置全局工具栏图标尺寸（对标 QMainWindow::setIconSize）。
 * @details 对齐 Qt qmainwindow.cpp:410-422：入参任一轴 <= 0 视为**无效
 *          QSize** ⇒ 先回退样式缺省（重查 PM_ToolBarIconSize，<=0→24）；
 *          与当前值不同才更新并真发射 iconSizeChanged；无论是否变化都按
 *          **入参**有效性记录 m_explicitIconSize。尺寸经
 *          XToolBar_applyParentIconSize 下发给已登记工具栏（工具栏自身
 *          显式设置过者不被覆盖）。
 * @param self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @param size 图标方边像素；<= 0 按 Qt 无效尺寸回退样式缺省。
 * @return 无返回值。
 */
void XMainWindow_setIconSize(XMainWindow* self, int size);
/** @brief 按二维尺寸设置全局工具栏图标尺寸（QSize 语义重载，对标
 *         QMainWindow::setIconSize(const QSize&)）。
 * @details 记录宽高两维、按**宽高两维**同步到所有未显式设置的工具栏
 *          （XToolBar_applyParentIconSize，非方形不丢高），并真发射
 *          iconSizeChanged(width,height)。任一轴 <= 0 ⇒ 按 Qt 无效尺寸
 *          回退样式缺省（PM_ToolBarIconSize，<=0→24），explicit 位清 0。
 * @param self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @param size 图标尺寸；宽或高任一 <= 0 时回退样式缺省（Qt 同款）。
 * @return 无返回值。
 */
void XMainWindow_setIconSize_2(XMainWindow* self, XSize size);
/** @brief 在 before 工具栏之前插入断行（对标 insertToolBarBreak）。
 * @param self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @param before 基准工具栏借用指针；未登记时无动作（对齐 Qt 找不到基准
 *               即返回）；该工具栏前已有断行时无动作。
 * @return 无返回值。
 * @note XGui 用 m_toolBars/m_toolBarAreas 中的哨兵条目（NULL 工具栏 +
 *       区域 0，由 addToolBarBreak 写入）表示断行，不额外维护平行标志
 *       数组，避免与既有 addToolBarBreak/insertToolBar/removeToolBar 的
 *       数组同步逻辑形成双份事实来源。
 * @note [工具栏断行 2026-12-03] 断行已产生几何效果：布局按哨兵把顶部
 *       工具栏分行（对标 Qt QToolBarAreaLayoutInfo::insertToolBarBreak
 *       把行一分为二，qtoolbararealayout.cpp:309-335），插入后立即重排
 *       （Qt 同函数末尾 invalidate，qmainwindowlayout.cpp:1497-1503）。
 */
void XMainWindow_insertToolBarBreak(XMainWindow* self, XWidget* before);
/** @brief 移除 before 工具栏之前的断行（对标 removeToolBarBreak）。
 * @param self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @param before 基准工具栏借用指针；未登记或其前一项不是断行时无动作。
 * @return 无返回值。
 * @note [工具栏断行 2026-12-03] 删哨兵后其后工具栏并回上一行（除非行
 *       宽溢出触发本库的换行简化，见 XMainWindow.c 的 xmw_toolBarRowAt），
 *       立即重排（Qt 同函数 invalidate，qmainwindowlayout.cpp:1505-1511）。
 */
void XMainWindow_removeToolBarBreak(XMainWindow* self, XWidget* before);
/** @brief 查询工具栏之前是否有断行（对标 QMainWindow::toolBarBreak）。
 * @param self 目标主窗口；可为 NULL。
 * @param toolbar 工具栏借用指针；可为 NULL。
 * @return 该工具栏登记项之前存在断行时返回 true；未登记、位于首个断行
 *         段（对齐 Qt 的 j > 0 判定）或参数无效时返回 false。
 * @note 查询语义不变（登记表哨兵判定）；[工具栏断行 2026-12-03] 查到的
 *       断行现在**产生几何效果**——该工具栏从新行开始排（对标 Qt
 *       QToolBarAreaLayout::toolBarBreak 的 `j > 0 && k == 0`，
 *       qtoolbararealayout.cpp:905-921）。
 */
bool XMainWindow_toolBarBreak(const XMainWindow* self, const XWidget* toolbar);
/** @brief 设置全局工具按钮样式（对标 setToolButtonStyle）。
 * @details 与当前值相同时不发射信号；变化时真发射
 *          toolButtonStyleChanged(toolButtonStyle)，并对已登记工具栏
 *          逐个 XToolBar_applyParentToolButtonStyle（Qt 经
 *          toolButtonStyleChanged 连接各工具栏 _q_updateToolButtonStyle，
 *          qmainwindow.cpp:742/788；工具栏显式设置过者不被覆盖）。
 * @param self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @param toolButtonStyle XToolButtonStyle 取值。
 * @return 无返回值。
 */
void XMainWindow_setToolButtonStyle(XMainWindow* self, int toolButtonStyle);
/** @brief 查询全局工具按钮样式（对标 toolButtonStyle）。
 * @param self 目标主窗口；可为 NULL。
 * @return XToolButtonStyle 取值（默认 IconOnly）；self 为 NULL 时返回
 *         XToolButtonStyle_IconOnly。
 */
int XMainWindow_toolButtonStyle(const XMainWindow* self);

/* ==================== 停靠面板 ==================== */

/** @brief 把 dock 停靠到主窗口的指定区域（对标 QMainWindow::
 *         addDockWidget）。
 * @details 四区几何（对标 Qt）：Left/Right 为纵向停靠列（列内面板按
 *          登记顺序行堆叠，列宽默认 160），Top/Bottom 为横向停靠行
 *          （行内面板按登记顺序横排，行高默认 100，位于工具栏之下/
 *          状态栏之上）；登记后面板显示并立即重排。重复登记同一面板时
 *          按 Qt 语义视为移动：仅更新区域，不产生重复条目。面板当前
 *          处于浮动状态时先回归停靠（对标 Qt addDockWidget 会把浮动
 *          面板重新停靠）。
 * @param self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @param area 停靠区域码（XDockWidgetArea 单个位）。
 * @param dock 停靠面板指针（XDockWidget*，借用）。
 * @return 无返回值。
 */
void XMainWindow_addDockWidget(XMainWindow* self, int area,
                               XWidget* dock);
/** @brief X主窗口addDockWidget（对标 Qt QMainWindow::addDockWidget(area,
 *             dockwidget, orientation)）。
 * @details 拆分布局重载：面板先按区域接入，再与同区中位于它之前的
 *          那个面板按指定跨向拆分（对标 Qt：面板被拆到同区前一个面板
 *          旁边）。同区无前序面板时退化为普通 addDockWidget。
 * @param self 目标主窗口。
 * @param area 停靠区域码（XDockWidgetArea_*）。
 * @param dock 停靠面板控件。
 * @param orientation 跨向（0=纵向、1=横向，对标 Qt::Orientation）。
 * @return 无返回值。
 */
void XMainWindow_addDockWidget_2(XMainWindow* self, int area, XWidget* dock,
                                 int orientation);
/** @brief XMainWindowremove停靠控件（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param dock 停靠窗指针。
 * @return 无返回值。
 */
void XMainWindow_removeDockWidget(XMainWindow* self, XWidget* dock);
/** @brief XMainWindowset停靠Options（对标 Qt 同名接口）。
 * @details Qt 缺省值为 `AnimatedDocks | AllowTabbedDocks`（0x05，
 *          qmainwindowlayout.cpp:2687）；init 同口径。
 *          [dock-options 2026-11-28] 行为位消费：同值早退（Qt :2729）；
 *          VerticalTabs 变化即时重排页签条形状（Qt :2735）；AnimatedDocks
 *          =拖放落位提交路径的 per-widget 插值动画（Qt apply(animate)/
 *          QWidgetAnimator）；AllowNestedDocks=嵌套插入点门（Qt gapIndex/
 *          dockPosHelper：嵌套关 ⇒ 仅排列向兄弟插入、开 ⇒ 跨向包格）；
 *          ForceTabbedDocks=落点强制页签化（Qt ForceTabs ⇒ 嵌套关）；
 *          GroupedDragging=整组浮窗拖拽（[SP-08b 2026-12-06 最小闭环]
 *          同页签组从主窗标题条拖出 ⇒ 生成组浮窗容器（
 *          XMainWindow_floatGroupUnplug，XWidget 顶层容器等价于
 *          QDockWidgetGroupWindow：成员保持页签登记、浮动态归组；拖回
 *          经 XMainWindow_finishGroupDrop 整组落位/并入页签组；末员
 *          移出容器自毁）。残余有界差异：容器内无独立页签条/组内
 *          布局（仅活动成员可见）、拖中不保留 savedState gap、组窗
 *          不持久化——详见 XMainWindow_Protected.h 的组窗接口注）。 */
void XMainWindow_setDockOptions(XMainWindow* self, int options);
/** @brief XMainWindowdockOptions（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应数值；无效时返回 0 或 -1（视接口语义）。
 */
int XMainWindow_dockOptions(const XMainWindow* self);
/** @brief 把 dock 停靠到 after 的相邻位置（对标 splitDockWidget）。
 * @details [GAP-09 2026-11-24 真二分；2026-12-10 页签基准对齐 Qt] 仅 after
 *          为普通叶时按以下真二分：after 所在**块**与 dock 沿 orientation
 *          在 after 所在停靠区**内部**切分；after 在标签组（xdl_findDockPath
 *          命中组叶）时改走 XMainWindow_tabifyDockWidget（second 进组当新
 *          页签、不切分，对齐 qmainwindow.cpp:1072-1090）。orientation==所在 CELL 方向
 *          ⇒ dock 叶插为块叶的兄弟叶（区根兄弟 sep=0、嵌套格兄弟
 *          sep=4 可拖分隔条）；否则包成新 CELL（children=[原块叶,
 *          dock 叶]），兄弟间生成可拖分隔条。真二分扣 sep 写两块槽位：
 *          S=原块 fit 尺寸（在未登记面板先 addDockWidget 的中间重排前
 *          预捕获），after=(S−sep)−((S−sep)/2)、dock=(S−sep)/2——其余
 *          兄弟自动项不受影响。dock 未登记时先按 after 的区域登记（对
 *          齐 Qt 会把它接入主窗口），随后挪到 after 之后的登记序位；
 *          dock 已在标签组中时先脱离原组（自身成块）。
 * @param self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @param after 基准停靠面板借用指针；未登记或为 NULL 时无动作（对齐 Qt
 *              找不到基准即不动作）。
 * @param dock 待切分的停靠面板借用指针；为 NULL 或与 after 相同时无动作。
 * @param orientation 切分方向（1 = Horizontal 水平，2 = Vertical 垂直，
 *                    数值对齐 Qt::Orientation）；其余值无效不动作。
 * @return 无返回值。
 * @note 与 Qt 差异：区根（四区顶层）兄弟间无分隔条（sep=0，平铺口径不
 *       变）——只有嵌套 CELL 内的切分生成可拖分隔条（isSeparator 命中、
 *       鼠标拖动写两块槽位差）；切分固定发生在 after 所在区内部（旧实
 *       现「Horizontal 落到相邻左/右列」的跨区跳列口径随真二分废除）。
 *       after 命中组叶时不二分而改走 tabifyDockWidget，second 进组当新页签
 *       （Qt 文档原句 qmainwindow.cpp:1082-1084；组叶单块无组内分栏表达力
 *       的有界近似；回归锁 splitDockWidgetTrueBisection §A）。
 */
void XMainWindow_splitDockWidget(XMainWindow* self, XDockWidget* after,
                                 XDockWidget* dock, int orientation);
/** @brief 把 second 与 first 放进同一标签组（对标 tabifyDockWidget）。
 * @details first 未登记时无动作（对齐 Qt）；second 未登记时先按 first 的
 *          区域登记；随后 second 加入 first 所在标签组并被激活（同组其它
 *          面板隐藏，对齐 Qt 只有当前标签可见），同时真发射
 *          tabifiedDockWidgetActivated(second)，并把 second 记为
 *          m_activeTabifiedDock。
 * @param self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @param first 基准停靠面板借用指针；未登记或为 NULL 时无动作。
 * @param second 待标签化的停靠面板借用指针；为 NULL 或与 first 相同时
 *               无动作。
 * @return 无返回值。
 * @note 发射点与 Qt 同源：tabifyDockWidget 激活 second 时发射
 *       tabifiedDockWidgetActivated；用户点真实页签条切换当前标签
 *       （currentChanged，对标 qmainwindowlayout.cpp:2162-2174
 *       tabChanged()）同样发射。
 */
void XMainWindow_tabifyDockWidget(XMainWindow* self, XDockWidget* first,
                                  XDockWidget* second);
/** @brief 返回与 dock 同标签组的停靠面板（对标 tabifiedDockWidgets）。
 * @param self 目标主窗口；可为 NULL。
 * @param dock 停靠面板借用指针；可为 NULL。
 * @return 主窗口内部借用结果缓冲（元素为 XDockWidget*，**只含 dock 之外
 *         的同组成员**；组内仅 dock 自身时为空表而非 NULL）；dock 未成组
 *         （含组已解散）或参数无效时返回 NULL。返回值随
 *         addDockWidget/removeDockWidget/tabifyDockWidget 及**下一次本函数
 *         调用**失效，调用方不得释放或长期持有。
 * @note [第六波 2026-12-11] Qt 原文 qmainwindowlayout.cpp:2077-2087：
 *       结果集剔除 dock 自身（buddies.removeOne(dockWidget)），独占标签条
 *       返回空 QList。XGui 以结构尾部新增的借用 XVector 承载同一结果集
 *       （含空表），调用方无需再按指针跳过自身。保留的差异：Qt 对未成组
 *       面板同样返回空表，X 仍返回 NULL 以区分「无组」（既有三态契约，
 *       供 xgui_regression/apitest 的成组判定使用）。
 */
const XVector* XMainWindow_tabifiedDockWidgets(const XMainWindow* self,
                                               const XDockWidget* dock);
/** @brief 恢复停靠面板（对标 restoreDockWidget）。
 * @details [GAP-10 2026-11-24] 双路径（查 saveState 侧落表
 *          m_savedEntries）：
 *          ① 已登记：脱浮 → 组内激活（现行为）→ 表项有则恢复跨向覆盖
 *          槽位尺寸 → **最后一次性 setVisible(表项.visible)**（含
 *          hidden——Qt 恢复保存显隐口径；浮动/几何/组激活先行、显隐同
 *          帧一次落防闪）。表项 hidden+在组 ⇒ 跳过激活分支（激活会
 *          show 本面板并藏同组其余 ⇒ 组内零可见成员拉锯，评审点③）。
 *          ② 未登记：表项有 ⇒ 按表项 addDockWidget(区域) + 恢复槽位
 *          尺寸 + 浮动(topLevelRect 全局几何) + 显隐，返回 true；表项
 *          无 ⇒ false（既有口径）。
 * @param self 目标主窗口；可为 NULL。
 * @param dock 停靠面板借用指针；可为 NULL。
 * @return 面板属于本主窗口（已登记）或侧表有项并完成恢复返回 true；
 *         self/dock 为 NULL、面板未登记且无侧表项返回 false。
 * @note 与 Qt 差异：Qt 从 saveState 快照恢复上次位置；XGui 的表项由
 *       saveState 落表（v4 含 placeholder 语义：removeDockWidget 保留
 *       表项，摘登记面板可按表项重新入位）——无表项时按“恢复可见性/
 *       浮动状态”实现（既有口径）。
 */
bool XMainWindow_restoreDockWidget(XMainWindow* self, XDockWidget* dock);
/** @brief 按给定尺寸调整停靠面板（对标 resizeDocks）。
 * @details Horizontal：docks[i] 位于左/右列时把该列列宽设为 sizes[i]，
 *          位于 Top/Bottom 行时把该面板的行内宽度覆盖设为 sizes[i]；
 *          Vertical：docks[i] 位于 Top/Bottom 行时把该行行高设为
 *          sizes[i]，位于左/右列时把行高覆盖设为 sizes[i]，未指定覆盖
 *          的面板均分剩余空间。sizes[i] <= 0、面板为 NULL、未登记或处于
 *          浮动状态时跳过该项（对齐 Qt 的跳过语义）。调整后立即重排。
 * @param self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @param docks 停靠面板指针数组（借用，长度为 count）；为 NULL 时不执行
 *              操作。
 * @param sizes 与 docks 一一对应的像素尺寸数组（借用，长度为 count）；
 *              为 NULL 时不执行操作。
 * @param count 数组元素个数；<= 0 时不执行操作。
 * @param orientation 调整方向（1 = Horizontal 调宽度，2 = Vertical 调
 *                    高度，数值对齐 Qt::Orientation）。
 * @return 无返回值。
 * @note 与 Qt 差异：Qt 签名为 QList<QDockWidget*> + QList<int> +
 *       Qt::Orientation，XGui 用裸数组 + count；Qt 尊重
 *       minimumSize/maximumSize 并按权重分配剩余空间，XGui 按“指定值
 *       优先、其余均分、总量超限时按比例压缩”处理。
 */
void XMainWindow_resizeDocks(XMainWindow* self, XDockWidget** docks,
                             const int* sizes, int count, int orientation);
/** @brief 查询坐标是否落在停靠区分隔条上（对标 isSeparator）。
 * @param self 目标主窗口；可为 NULL。
 * @param pos 主窗口坐标系中的坐标借用指针；可为 NULL。
 * @return 命中以下分隔带之一返回 true，否则返回 false：
 *         ① 嵌套 CELL 兄弟间分隔矩形（布局内核 XDockAreaLayout 树内，
 *         精确矩形命中；任一侧为组叶（页签化）⇒ 该对不报——页签化区
 *         返回空）；② 区根边界带：左/右停靠列与中央区域之间的竖直分隔
 *         带（列边界 ±2 像素）、Top/Bottom 停靠行与中央区域之间的水平
 *         分隔带（行边界 ±2 像素）——区根唯一参与块为组叶（页签化区）
 *         时该区边界也不报（页签无独立可拖尺寸语义）。
 * @note [GAP-08 2026-11-24] 行为随布局内核翻转：此前仅有 ② 且页签化区
 *       边界带照报；现页签化区返回空、嵌套分隔条可命中。[GAP-09 同日]
 *       命中的两类分隔带均**可拖**：主窗口覆写鼠标虚槽——嵌套 CELL 兄
 *       弟分隔矩形拖动写两块槽位差（组叶写活动成员槽位），区根边界带
 *       拖动写四区厚度（m_leftDockWidth 等，同 resizeDocks 通道）。
 *       与 Qt 差异：Qt 用 findSeparator 遍历真实分隔条控件；X 无分隔条
 *       控件，嵌套分隔矩形取自内核树 fit 输出（相邻条目矩形间隙），区
 *       根边界带仍按区边界几何判定（±2 像素容差）。
 */
bool XMainWindow_isSeparator(const XMainWindow* self, const XPoint* pos);

/* ==================== Task 2.4：QMainWindow 布局 API ==================== */

/** @brief 查询工具栏停靠区域（对标 QMainWindow::toolBarArea）。
 * @param self 目标主窗口。
 * @param toolbar 工具栏借用指针。
 * @return 区域码；未登记返回 0。
 */
int XMainWindow_toolBarArea(const XMainWindow* self, const XWidget* toolbar);
/** @brief 工具栏拖拽落点收口：分区判定 + allowedAreas 校验 + 归位
 *         （对标 QMainWindowLayout::hover/plug 的工具栏分支）。
 * @details 由 XToolBar 的拖动释放路径调用（宿主为 XMainWindow 时）：
 *          ① 落点分区——停靠工具栏行包含 ⇒ Top（qtoolbararealayout.cpp:
 *             449-459 contains 完美命中分支），其余按三分分区
 *             （横外 1/3=Left、横内 1/3=Right、横中带内纵外 1/3=Top、
 *             纵内 1/3=Bottom、双中带=中央带）；落点在窗外/中央带返回
 *             无落点（Qt gapIndex 空路径，qmainwindowlayout.cpp:
 *             3114-3137）。
 *          ② **allowedAreas 拖拽落点真实校验**——落点区不在工具栏
 *             allowedAreas 内 ⇒ 返回 false（plug 失败），调用方按 Qt
 *             endDrag 的 isFloatable 分支**保持浮动**（弹回/拒绝，非法
 *             落点不吞，qmainwindowlayout.cpp:3121-3127 + qtoolbar.cpp:
 *             219-227）。
 *          ③ plug 归位——落点为 Top 区时重登记区域并重排（X 的工具栏
 *             停靠行只有 Top）；**等价分支残差**：X 的工具栏布局只支持
 *             Top 行（xmw_layout 仅摆 xmw_isTopToolBar 条目），Left/
 *             Right/Bottom 落点无法落位 ⇒ 校验通过也保留原登记区归位
 *             （Qt 会把工具栏摆进落点区，X 不表达非 Top 工具栏行）。
 *          未登记工具栏（直接 setParent 进主窗的）无登记区可谈，按旧
 *          「释放点在宿主内即归位」收口并返回 true。
 * @param self 目标主窗口；可为 NULL。
 * @param toolbar 工具栏借用指针（应为 XToolBar）；可为 NULL。
 * @param globalPos 释放点全局坐标借用指针；可为 NULL。
 * @return 归位成功返回 true；无落点或落点区不被 allowedAreas 允许返回
 *         false（调用方保持工具栏浮出态）。
 */
bool XMainWindow_plugToolBarAt(XMainWindow* self, XWidget* toolbar,
                               const XPoint* globalPos);
/** @brief 查询停靠面板区域（对标 QMainWindow::dockWidgetArea）。
 * @param self 目标主窗口。
 * @param dock 停靠面板借用指针。
 * @return 区域码；未登记返回 0。
 */
int XMainWindow_dockWidgetArea(const XMainWindow* self,
                               const XWidget* dock);
/** @brief 设置文档模式（对标 setDocumentMode）。
 * @details 对标 Qt（qmainwindow.cpp:958-966 转发布局）：置位后向所有
 *          已存在的标签组页签条下发 XTabBar_setDocumentMode，新页签条
 *          创建时按当前值初始化（页签条的扁平/无基底绘制消费由
 *          XTabBar 承载）。
 * @param self 目标主窗口。
 * @param enable true 开启。
 * @return 无返回值。
 */
void XMainWindow_setDocumentMode(XMainWindow* self, bool enable);
/** @brief 查询文档模式。 @param self 目标主窗口。 @return 开启返回 true。 */
bool XMainWindow_documentMode(const XMainWindow* self);
/** @brief 设置停靠动画（对标 setAnimated）。
 * @details 对标 Qt（qmainwindow.cpp:854-866）：animated 不是独立属性位，
 *          就是 dockOptions 的 AnimatedDocks 位——本函数置位/清位，
 *          isAnimated 读同一位；setDockOptions 会自然改写本查询结果。
 *          [dock-options 2026-11-28] 置位后拖放落位提交路径以插值动画
 *          摆放几何变化的面板（Qt QWidgetAnimator::animate：InOutQuad、
 *          时长=SH_Widget_Animation_Duration、未落位/同目标不播）；
 *          清位后几何直贴（resize/分隔条拖动两路 Qt 也不播）。
 * @param self 目标主窗口。
 * @param enable true 开启。
 * @return 无返回值。
 */
void XMainWindow_setAnimated(XMainWindow* self, bool enable);
/** @brief 查询停靠动画（对标 isAnimated = dockOptions & AnimatedDocks）。
 * @param self 目标主窗口。 @return 开启返回 true。 */
bool XMainWindow_isAnimated(const XMainWindow* self);
/** @brief 设置停靠嵌套（对标 setDockNestingEnabled）。
 * @details 对标 Qt（qmainwindow.cpp:890-902）：dockNestingEnabled 不是
 *          独立属性位，就是 dockOptions 的 AllowNestedDocks 位。
 *          [dock-options 2026-11-28] 置位后拖放落点在占领区内可产生
 *          **跨向包格**（嵌套 CELL，qdockarealayout.cpp dockPosHelper
 *          的十字 1/3 分区）与全向兄弟插入；清位后仅排列向兄弟插入
 *          （Qt :740-750 的中点二分）与页签化中带。
 * @param self 目标主窗口。
 * @param enable true 开启。
 * @return 无返回值。
 */
void XMainWindow_setDockNestingEnabled(XMainWindow* self, bool enable);
/** @brief 查询停靠嵌套（对标 isDockNestingEnabled =
 *         dockOptions & AllowNestedDocks）。
 * @param self 目标主窗口。 @return 开启返回 true。 */
bool XMainWindow_isDockNestingEnabled(const XMainWindow* self);
/** @brief 设置统一标题栏（对标 setUnifiedTitleAndToolBarOnMac）。
 * @note 对齐 Qt 6.8：**非 macOS 编译期裁剪**——setter 整段在
 *       `#ifdef Q_OS_MACOS` 内（qmainwindow.cpp:1329-1354），本库在
 *       非 `__APPLE__` 构建下为无操作（不存值）。
 * @param self 目标主窗口。
 * @param enable true 开启（仅 macOS 生效）。
 * @return 无返回值。
 */
void XMainWindow_setUnifiedTitleAndToolBarOnMac(XMainWindow* self,
                                                bool enable);
/** @brief 查询统一标题栏（对标 unifiedTitleAndToolBarOnMac）。
 * @note 非 macOS 恒 false（qmainwindow.cpp:1356-1362）。
 * @param self 目标主窗口。 @return macOS 下返回存储值，其余平台 false。 */
bool XMainWindow_isUnifiedTitleAndToolBarOnMac(const XMainWindow* self);
/** @brief 查询统一标题栏存储位（对标 QMainWindow::unifiedTitleAndToolBarOnMac）。
 * @param self 目标主窗口；可为 NULL。
 * @return 非 macOS 恒 false（Qt 编译期裁剪）；macOS 下返回存储值。
 * @note 与既有 XMainWindow_isUnifiedTitleAndToolBarOnMac 完全等价，故以
 *       别名宏提供 Qt 原名。2026-11-23 C2 起非 `__APPLE__` 构建
 *       与 Qt 同口径：setter 无操作、getter 恒 false（原「Linux 也维护
 *       存储位」的折中已撤销）。
 */
#define XMainWindow_unifiedTitleAndToolBarOnMac(self) XMainWindow_isUnifiedTitleAndToolBarOnMac((self))
/** @brief 设置页签位置（对标 QMainWindow::setTabPosition(areas, position)）。
 * @details 按停靠区掩码逐区写入（对标 Qt：掩码内每个区的页签位置一并
 *          改写，qmainwindowlayout.cpp:1803-1822）。写入后对已存在的
 *          该区页签条**真消费**：形状按
 *          `XTabBar_shapeFromTabShapePosition(m_tabShape, position)` 重解析
 *          并下发，页签条随位置落到活动面板的对应边（North/South 上下、
 *          West/East 左右，厚度沿用 XMW_TABBAR_H），随后重排主窗口。
 *          **有界差异**：X 的页签条是「每个标签组一条」而非 Qt 的
 *          「每个停靠区一条」（同区多组各自按该区位置落位）；West/East
 *          竖条厚度固定 24px，不随图标尺寸增长（North/South 亦为固定
 *          条高，与改造前一致）。
 * @param self 目标主窗口。
 * @param areas 停靠区域掩码（XDockWidgetArea_* 位组合）。
 * @param position 位置码（0=North/1=South/2=West/3=East）。
 * @return 无返回值。
 */
void XMainWindow_setTabPosition(XMainWindow* self, int areas, int position);
/** @brief 查询页签位置（对标 QMainWindow::tabPosition(area)）。
 * @details 缺省四区全 **South(1)**（对标 QMainWindowLayout 构造
 *          `tabPositions[i] = QTabWidget::South`，qmainwindowlayout.cpp:
 *          2710-2712）；区域非法返回 South（公开 API
 *          QMainWindow::tabPosition 对非法区告警并返回 South，
 *          qmainwindow.cpp:999-1003）。
 * @param self 目标主窗口；可为 NULL（返回 South）。
 * @param area 停靠区域码（XDockWidgetArea_*）。
 * @return 位置码（0=N..3=E）。 */
int XMainWindow_tabPosition(const XMainWindow* self, int area);
/** @brief 设置页签形状（对标 setTabShape）。
 * @details 对标 Qt（qmainwindow.cpp:979-987 转发布局，
 *          qmainwindowlayout.cpp:1828-1857 updateTabBarShapes）：TabShape
 *          码不能直接喂 XTabBar_setShape——必须与**每区当前 tabPosition**
 *          经 `XTabBar_shapeFromTabShapePosition` 合成 QTabBar::Shape
 *          （Triangular + South ⇒ 5，而非 1）后再下发已存在的区域页签条；
 *          新页签条在布局期按同口径初始化。getter 仍返回 TabShape 存储值。
 * @param self 目标主窗口。
 * @param shape 形状码（0=Rounded，1=Triangular）。
 * @return 无返回值。
 */
void XMainWindow_setTabShape(XMainWindow* self, int shape);
/** @brief 查询页签形状。 @param self 目标主窗口。 @return 形状码。 */
int XMainWindow_tabShape(const XMainWindow* self);
/** @brief 设置角控件位置（对标 setCorner）。
 * @details 角位归属决定四区几何的角裁剪（对标 QDockAreaLayout::setGrid，
 *          qdockarealayout.cpp:2896-2980）：角归行 ⇒ 该行横跨到这一侧
 *          边缘、列让位；角归列 ⇒ 该列纵跨到这一侧边缘、行让位。写入后
 *          立即重排（对标 QMainWindowLayout::setCorner 的 invalidate，
 *          qmainwindowlayout.cpp:1679-1687）；同值不重排。非法角位×区域
 *          组合被忽略且不改值（qmainwindow.cpp:629-655）。
 * @param self 目标主窗口。
 * @param corner 角位码（Qt::Corner：0=TopLeft、1=TopRight、2=BottomLeft、
 *        3=BottomRight）。
 * @param area 停靠区域码（该角只接相邻两区：Top/Left、Top/Right、
 *        Bottom/Left、Bottom/Right）。
 * @return 无返回值。
 */
void XMainWindow_setCorner(XMainWindow* self, int corner, int area);
/** @brief 查询角控件位置。 @details 新窗缺省 Top/Top/Bottom/Bottom
 *         （qdockarealayout.cpp:2374-2377）。
 * @param self 目标主窗口；可为 NULL。
 * @param corner 角位码（0..3）；越界返回 0。
 * @return 该角归属的停靠区域码（XDockWidgetArea）。 */
int XMainWindow_corner(const XMainWindow* self, int corner);
/** @brief 工具栏中断（对标 QMainWindow::addToolBarBreak(area)）。
 * @details 断点归属该区域：其后工具栏自该区起排（对标 Qt 语义）。
 *          [工具栏断行 2026-12-03] 断点已产生几何效果：Top 区域的断行
 *          让其后工具栏**另起一行**（无断行的相邻工具栏并排在同一行，
 *          行高取行内最高者，对标 Qt QToolBarAreaLayoutLine /
 *          QToolBarAreaLayout::insertToolBarBreak，qtoolbararealayout.cpp:
 *          309-335 / :812-815）；登记后立即重排（对齐 Qt 末尾
 *          invalidate()，qmainwindowlayout.cpp:1486-1494）。非 Top 区域
 *          的断行不切顶部行（本库工具栏停靠行只有 Top，等价分支）。
 * @param self 目标主窗口。
 * @param area 断点所属区域码（XDockWidgetArea_*）。
 * @return 无返回值。
 */
void XMainWindow_addToolBarBreak(XMainWindow* self, int area);
/** @brief 工具栏中断（Qt 缺省实参版：area=TopToolBarArea）。
 * @details Qt 声明是 `void addToolBarBreak(Qt::ToolBarArea area =
 *          Qt::TopToolBarArea)`（qmainwindow.h:114）；C 无默认参数，
 *          本重载即该缺省实参形态——等价于
 *          XMainWindow_addToolBarBreak(self, XDockWidgetArea_Top)。
 * @param self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @return 无返回值。
 */
void XMainWindow_addToolBarBreak_2(XMainWindow* self);
/** @brief 插入工具栏（对标 insertToolBar）。
 * @param self 目标主窗口。
 * @param before 插入基准工具栏借用指针。
 * @param toolbar 待插入工具栏借用指针。
 * @return 无返回值。
 */
void XMainWindow_insertToolBar(XMainWindow* self, XWidget* before,
                               XWidget* toolbar);
/** @brief 移除工具栏（对标 removeToolBar；不删除对象）。
 * @param self 目标主窗口。
 * @param toolbar 工具栏借用指针。
 * @return 无返回值。
 */
void XMainWindow_removeToolBar(XMainWindow* self, XWidget* toolbar);
/** @brief 保存窗口布局状态（对标 QMainWindow::saveState；返回新建
 *         XString* 布局快照，调用方负责 delete_base）。
 * @details 快照格式 "XMWSTATE:4;<version>;"：格式版本 3 起头部携带
 *          应用侧状态版本（saveState(version) 的实参，供 restoreState
 *          比对陈旧存档，对标 Qt stream << version）；工具栏登记项
 *          "t<区域>;"（含断行哨兵）、停靠几何
 *          "g<左列宽>,<右列宽>,<顶行高>,<底行高>;"、停靠面板项
 *          "d<区域>:<可见>:<浮动>:<跨向覆盖>;"（按登记顺序；**v4 追加**
 *          浮动几何四元组+有效位 ":<x>,<y>,<w>,<h>,<有效>;"——源
 *          XDockWidget m_undockedGeometry/m_undockedValid，对标 Qt
 *          saveState 持久化 undockedGeometry）、标签组项
 *          "p<成员数>:<下标0>,<下标1>,...;"（v2 追加段，下标为停靠面板
 *          登记顺序；对标 Qt saveState 持久化 tabified groups）、树形状
 *          段 "n<区下标>:<表达式>;"（**v4 追加**；表达式=普通叶
 *          "i<下标>"（组叶以代表面板下标编码）| 嵌套格
 *          "h<方向>,<子数>,<子表达式>…"，restoreState 按段重建布局内
 *          树），覆盖 dock 布局（区域、显隐、浮动状态、尺寸覆盖、
 *          tabify 编组、嵌套形状、浮动几何）。
 *          组内活动标签由 d 条目的显隐位表达（活动标签可见、其余隐藏）。
 *          [GAP-10] 落盘同时按当前登记+快照口径写 saveState 侧落表
 *          m_savedEntries（placeholder 恢复 + restoreState 后重建）。
 * @param self 目标主窗口。
 * @param version 应用侧状态版本（任意 int；restoreState 按此比对）。
 * @return 新建 XString*；失败返回 NULL。
 */
XString* XMainWindow_saveState(XMainWindow* self, int version);
/** @brief 恢复窗口布局状态（对标 QMainWindow::restoreState）。
 * @details 解析 saveState 快照并按登记顺序回放：工具栏区域、停靠面板
 *          区域/显隐/浮动状态/跨向覆盖（v4 另回放浮动几何）、四区几何
 *          尺寸、标签组编组（p 条目按下标重建 tabify 组；旧快照缺 p 段
 *          时恢复为无组，格式向后兼容），随后还原各组活动标签（首个未
 *          隐藏成员）；**v4 另按 n 段重建布局内核树形状**（嵌套 CELL 与
 *          兄弟叶序；组叶由对账按成员叶原位合并），并**按快照口径重建
 *          saveState 侧落表**（v1..v3 老快照 topLevel 置 invalid）⇒
 *          「先 restoreState 后 addDockWidget/restoreDockWidget」同样
 *          有表。恢复前先解散既有编组（对标 Qt restoreState 重建整个
 *          布局），并清各面板保留尺寸（快照槽位为真值源）。浮动面板经
 *          XDockWidget_setFloating 恢复为独立顶层窗口。**版本比对（v3
 *          起）**：快照头部携带的应用侧版本与入参 version 不符时布局
 *          不变并返回 false（对标 Qt `stream >> v; if (v != version)
 *          return false;`）；v1/v2 老快照无该段，保持「不校验」向后兼
 *          容。快照损坏或格式不识别返回 false（对齐 Qt）；**state 为
 *          NULL/空**同样返回 false 且不动布局、不写应用侧版本（对齐
 *          qmainwindow.cpp:1232-1233 `if (state.isEmpty()) return false;`
 *          ——Qt 的新窗不保存任何可「重置」的外加状态，空快照就是失败）。
 * @param self 目标主窗口。
 * @param state 借用 XString* 快照；NULL/空返回 false（对齐 Qt）。
 * @return 恢复成功返回 true；快照无效返回 false。
 */
bool XMainWindow_restoreState(XMainWindow* self, const XString* state,
                              int version);

/* ==================== 信号 ==================== */

/** @brief iconSizeChanged(int,int) 信号（对标 QMainWindow::iconSizeChanged）。
 * @details setIconSize/setIconSize_2 改变尺寸时真发射；载荷为宽、高两维
 *          （QSize 口径：非方形时两者不同）。self 为 NULL 时只返回信号标识，
 *          不发射。
 * @param self 目标主窗口；可为 NULL。
 * @param width 新图标宽度（像素）。
 * @param height 新图标高度（像素）。
 * @return 不透明的信号标识（非 NULL）；返回值不指向可释放对象，也不得
 *         解引用；供 XObject_connect 使用。
 */
void* XMainWindow_iconSizeChanged_signal(XMainWindow* self, int width,
                                         int height);
/** @brief toolButtonStyleChanged(int) 信号（对标 QMainWindow::toolButtonStyleChanged）。
 * @details setToolButtonStyle 改变样式时真发射；self 为 NULL 时只返回
 *          信号标识，不发射。
 * @param self 目标主窗口；可为 NULL。
 * @param toolButtonStyle 新的 XToolButtonStyle 取值。
 * @return 不透明的信号标识（非 NULL）；供 XObject_connect 使用。
 */
void* XMainWindow_toolButtonStyleChanged_signal(XMainWindow* self,
                                                int toolButtonStyle);
/** @brief tabifiedDockWidgetActivated(XDockWidget*) 信号（对标 QMainWindow::tabifiedDockWidgetActivated）。
 * @details tabifyDockWidget/restoreDockWidget 激活标签面板，以及用户点
 *          标签组页签条切换当前标签（currentChanged，Qt 在 qmainwindowlayout
 *          的 tabChanged() 发射）时真发射，并把该面板记为
 *          m_activeTabifiedDock；self 为 NULL 时只返回信号标识，不发射。
 * @param self 目标主窗口；可为 NULL。
 * @param dockWidget 被激活的停靠面板借用指针（以 XWidget* 载荷传递）。
 * @return 不透明的信号标识（非 NULL）；供 XObject_connect 使用。
 */
void* XMainWindow_tabifiedDockWidgetActivated_signal(XMainWindow* self,
                                                     XWidget* dockWidget);

#endif /* XWIDGET_ON && XMAINWINDOW_ON */

#endif /* XGUI_ON */

#endif /* XMAINWINDOW_H */
