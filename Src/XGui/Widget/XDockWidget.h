/******************************************************************************
 * @file       XDockWidget.h
 * @brief      XDockWidget 停靠面板控件（对标 Qt 6.8 QDockWidget 全部
 *             公共 API）。
 * @details    功能范围：
 *             - setWidget/widget（内容控件，归 dock 所有）；
 *             - Features 位标志（Closable/Movable/Floatable/
 *               VerticalTitleBar，数值对齐）；
 *             - setFloating/isFloating（真实浮动：转独立顶层窗口，
 *               标题栏可拖动、可关闭；对标 QDockWidget 拖出主窗成
 *               独立顶层窗的行为）；
 *             - setAllowedAreas/allowedAreas（XDockWidgetArea 位掩码）；
 *             - setTitleBarWidget/titleBarWidget（自定义标题条；
 *               XGUI_CUSTOM_TITLEBAR_ON=1 时承载于父类控件级通用槽
 *               XWidget::m_titleBarWidget：设置=父类挂载语义+本类停靠
 *               钉位薄包装、查询宏映射 XWidget_titleBarWidget 纯读槽；
 *               =0 时保留本类自有成员与实现。**替换/析构语义对齐 Qt
 *               6.8**：堆条由 dock 接管——替换时旧条不删除、只隐藏，且
 *               仍为面板的子控件（Qt qdockwidget.cpp:408-425
 *               `old->hide(); removeWidget(old);`——removeWidget 只删布局
 *               项、不动父链），面板析构时随 QObject 父子链级联释放
 *               （X 框架按 Class_IsHeap 分流，XObject.c:125-128）；栈条
 *               是 X 扩展（Qt 无栈上 QWidget），替换/析构时摘父链归还
 *               调用方，避免级联对栈对象 deinit 造成双重析构）；
 *             - toggleViewAction()（显示/隐藏切换动作，真实绑定
 *               visible 翻转并随显隐同步 checked）；
 *             - 信号：featuresChanged/topLevelChanged/
 *               allowedAreasChanged/visibilityChanged。
 * @note       模块总开关 XDOCKWIDGET_ON 定义于 XGuiConfig.h。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XDOCKWIDGET_H
#define XDOCKWIDGET_H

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

#if XWIDGET_ON && XDOCKWIDGET_ON

/** @brief 停靠区域（对标 Qt::DockWidgetArea，数值一致）。 */
typedef enum XDockWidgetArea
{
    XDockWidgetArea_NoDockWidgetArea = 0x0, /**< 不停靠（浮动态；对标
                                              *   Qt::NoDockWidgetArea）。 */
    XDockWidgetArea_Left = 0x1,             /**< 主窗口左侧停靠区。 */
    XDockWidgetArea_Right = 0x2,            /**< 主窗口右侧停靠区。 */
    XDockWidgetArea_Top = 0x4,              /**< 主窗口顶部停靠区。 */
    XDockWidgetArea_Bottom = 0x8,           /**< 主窗口底部停靠区。 */
    XDockWidgetArea_All = 0xf               /**< 全部区域组合（掩码）。 */
} XDockWidgetArea;

/** @brief 停靠特性位（对标 QDockWidget::DockWidgetFeature，数值一致）。 */
typedef enum XDockWidgetFeature
{
    XDockWidgetFeature_NoDockWidgetFeatures = 0x0, /**< 关闭/移动/浮动全禁用。 */
    XDockWidgetFeature_Closable = 0x1,  /**< 可关闭：标题条显示关闭钮。 */
    XDockWidgetFeature_Movable = 0x2,   /**< 可移动：标题条可拖动。 */
    XDockWidgetFeature_Floatable = 0x4, /**< 可浮动：可拖出成独立顶层窗口。 */
    XDockWidgetFeature_VerticalTitleBar = 0x8, /**< 标题条垂直排布（仅位定义）。 */
    XDockWidgetFeature_FeatureMask = 0xf /**< 有效特性位掩码。 */
} XDockWidgetFeature;

XCLASS_DEFINE_BEGING(XDockWidget)
XCLASS_DEFINE_EXTEND_END(XDockWidget, XWidget)

typedef struct XDockWidget
{
    XWidget m_base;          /**< 基类成员；必须是第一个。 */
    /* ---- 指针组（8 字节对齐，置顶；#if 条件块整体作为一个单元） ---- */
    XWidget* m_widget;       /**< 内容控件（借用，归 dock）。 */
#if XGUI_CUSTOM_TITLEBAR_ON
    /* 自定义标题条由父类槽位承载：XWidget::m_titleBarWidget（见
     * XWidget_setTitleBarWidget）；本类自有成员 m_titleBar 删除，
     * 内部消费点统一经 XWidget_titleBarWidget 读槽。堆条由 dock 接管
     * （面板析构时随子链级联释放，Qt 同口径）；栈条析构时摘父链归还
     * 调用方（见 XDockWidget_setTitleBarWidget 注）。 */
#else
    XWidget* m_titleBar;     /**< 自定义标题条（堆条归 dock：替换后旧条隐藏
                              *   且仍是面板子控件、随面板析构级联释放；
                              *   栈条替换/析构时摘父链归还调用方）。 */
#endif /* XGUI_CUSTOM_TITLEBAR_ON */
    XString* m_title;       /**< 标题文本（对象拥有）。 */
    XWidget* m_host;         /**< 宿主主窗口（借用；addDockWidget 登记，
                              *   对标 QDockWidget 回链 QMainWindowLayout）。 */
    XAction* m_toggleAction; /**< 显示/隐藏切换动作（拥有；toggleViewAction
                              *   惰性创建，对标 QDockWidget::toggleViewAction）。 */
    /* ---- 4 字节组 ---- */
    int m_allowedAreas;      /**< 允许停靠区域（setAllowedAreas 原样存取
                               *   外部传入值——getter 往返契约，保持 int）。 */
    XPoint m_dragOffset;     /**< 拖动抓取偏移（全局坐标 − 窗口左上角）。 */
    XPoint m_pressGlobal;    /**< 按下点全局坐标（浮动态释放时与当前点
                              *   比较判定是否真实拖动，过滤原地单击误
                              *   触发落位）。 */
    XRect m_undockedGeometry; /**< 最近一次浮动态几何（全局坐标，对标
                              *   QDockWidgetPrivate::undockedGeometry，
                              *   qdockwidget_p.h:88；重新 setFloating(true)
                              *   时恢复，qdockwidget.cpp:1465）。 */
    int m_keptSize;          /**< 隐藏前记录的停靠跨向尺寸（0=无记录；对标
                              *   QDockAreaLayoutItem::KeepSize 保存的
                              *   item.size：Hide 事件里
                              *   QDockAreaLayout::keepSize 置位
                              *   （qdockarealayout.cpp:3487-3495），下一次
                              *   布局 fitItems 消费后清除
                              *   （qdockarealayout.cpp:576-611）；由
                              *   XDockWidget_keptSize 读取、XMainWindow
                              *   停靠布局消费）。 */
    /* ---- 1 字节组 ---- */
    uint8_t m_features;      /**< 特性位标志（默认全开；setFeatures 已按
                               *   XDockWidgetFeature_FeatureMask=0xF 裁剪）。 */
    /* ---- 位域组（5 个布尔打包 1 字节） ---- */
    uint8_t m_floating : 1;  /**< 浮动状态。 */
    uint8_t m_dragging : 1;  /**< 浮动标题栏拖动进行中（内部状态）。 */
    uint8_t m_ctrlDrag : 1;  /**< Ctrl 拖动保持浮动（内部状态）：置位时拖动
                              *   中不吸附宿主落点、释放不落位（对标
                              *   QDockWidgetPrivate::DragState::ctrlDrag，
                              *   qdockwidget_p.h:50；按下时按 Ctrl 修饰键
                              *   判定，qdockwidget.cpp:933-935 的两子句）。 */
    uint8_t m_undockedValid : 1; /**< m_undockedGeometry 是否已记录（对标
                              *   QRect::isValid 的有效性判定，
                              *   qdockwidget.cpp:1466）。 */
    /* [GroupedDragging 组浮窗容器 2026-12-06 SP-08b] 尾部追加（结构体初
     * 值串位铁律；公共头结构体改动 ⇒ 必须全量重编）。组浮窗拖动进行中
     * 的容器窗口（借用；对标 Qt 拖 QDockWidgetGroupWindow 整组随行——
     * unplug 的 "dragging a floating window as it" 分支
     * qmainwindowlayout.cpp:2844-2852：面板不动、组窗跟指）。NULL=本次
     * 拖动拖的是本面板自身（既有单面板拖动）。 */
    XWidget* m_groupWindow;  /**< 组浮窗拖动容器（借用；非拖动态恒 NULL）。 */
} XDockWidget;

/** @brief X停靠控件classinit（对标 Qt 同名接口）。
 * @return 返回对象指针；无效时返回 NULL。
 */
XVtable* XDockWidget_class_init(void);
/**
 * @brief      初始化停靠面板控件（对标 QDockWidget 构造）。
 * @details    默认特性 Closable|Movable|Floatable、允许全部停靠区域、
 *             非浮动；标题文本深拷贝为对象拥有的 XString。栈对象须与
 *             XClassDeinit 成对使用。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @param      utf8Title 标题文本；按 UTF-8 解码；NULL 按空串处理。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @return     无返回值。
 */
void XDockWidget_init(XDockWidget* self, const char* utf8Title,
                      XWidget* parent, XWidgetFlags flags);
/**
 * @brief      以默认内存类型创建 XDockWidget 堆对象（转发
 *             XDockWidget_create_ex）。
 * @param      title 标题文本；按 UTF-8 解码；NULL 按空串处理。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @return     新对象指针，调用方拥有，须 XClassDelete；失败返回 NULL。
 */
#define XDockWidget_create(title, parent, flags) XDockWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (title), (parent), (flags))
/**
 * @brief      以指定内存类型创建 XDockWidget 堆对象。
 * @param      memory 对象内存类型。
 * @param      utf8Title 标题文本；按 UTF-8 解码；NULL 按空串处理。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @return     新对象指针，调用方拥有，须 XClassDelete；失败返回 NULL。
 */
XDockWidget* XDockWidget_create_ex(XMemoryType memory,
                                   const char* utf8Title,
                                   XWidget* parent, XWidgetFlags flags);

/** @brief X停靠控件set控件（对标 Qt 同名接口）。
 * @details 对标 Qt setWidget 的替换语义（qdockwidget.cpp:1385-1389 →
 *          setWidgetForRole:408-417）：首次设置装入内容并立即摆到标题
 *          条以下全部区域；已有内容时二次调用**隐藏旧控件并让出内容槽**
 *          （old->hide() + removeWidget(old)，不改父子关系）——旧件
 *          仍是本面板的隐藏子件：parentWidget() 恒为本面板、随本面板
 *          析构连带释放（QLayout::removeWidget 不写 parent；「旧 widget
 *          由调用方管理」的旧口径与 Qt 相反，2026-12 订正）。
 *          内容矩形随后随面板停靠/浮动/缩放恒跟随（标题条以下全部
 *          区域，经 ResizeEvent 重摆）。
 * @param self 目标控件指针。
 * @param widget 子控件指针；传入与当前内容相同的指针时忽略（对齐 Qt
 *               setWidget 的同指针幂等）；可为 NULL 表示摘除当前内容
 *               （旧内容同样只隐藏、保持挂父）。
 * @return 无返回值。
 */
void XDockWidget_setWidget(XDockWidget* self, XWidget* widget);
/** @brief X停靠控件widget（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
XWidget* XDockWidget_widget(const XDockWidget* self);
/** @brief X停靠控件setFeatures（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param features int 参数。
 * @return 无返回值。
 */
void XDockWidget_setFeatures(XDockWidget* self, int features);
/** @brief X停靠控件features（对标 QDockWidget::features）。
 * @param self 目标控件指针。
 * @return 返回当前特性位集合（XDockWidgetFeature 位组合）。
 */
int XDockWidget_features(const XDockWidget* self);
/** @brief X停靠控件setFloating（对标 Qt QDockWidget::setFloating）。
 * @details floating=true 时面板脱离宿主主窗口布局，转成独立顶层窗口
 *          （对标 Qt：拖出主窗成独立顶层窗；顶层标题栏显示面板标题，
 *          可见时激活窗口）。几何来源对标 Qt qdockwidget.cpp:1464-1468：
 *          曾记录过浮动态几何（m_undockedValid，浮动态 ResizeEvent 记录，
 *          对标 qdockwidget.cpp:1710-1712）则恢复上次浮动几何
 *          （undockedGeometry，qdockwidget_p.h:88），否则保留当前尺寸
 *          并映射全局位置。floating=false 时若登记过宿主则挂回宿主，
 *          几何交还主窗口停靠布局（无宿主登记时仅复位浮动态，不重挂
 *          父对象）。状态变化时真发射 topLevelChanged(bool)——发射不
 *          依赖宿主登记，无宿主面板同享（浮动标题同值时不重建窗口
 *          标题字符串，反复浮/停切换零堆倒腾）。
 * @param self 目标控件指针。
 * @param floating bool 参数。
 * @return 无返回值。
 */
void XDockWidget_setFloating(XDockWidget* self, bool floating);
/** @brief X停靠控件isFloating（对标 Qt 同名接口）。
 * @details Qt 实现是 `bool isFloating() const { return isWindow(); }`
 *          （qdockwidget.h:56）——**浮动位即窗口位**，不是独立的浮/停
 *          状态位。故无父构造（顶层窗口）的面板报 true（本机 Qt 6.8.0
 *          实测 `QDockWidget lone; lone.isFloating()==1`），被
 *          addDockWidget 挂到主窗口后报 false，setFloating(true) 转顶层
 *          后复报 true。本框架直接返回 XWidget_isWindow，内部停靠布局
 *          的「是否脱离停靠区」判定仍读 m_floating（面板挂在主窗口父链
 *          且带 Window 标志的边角情形，Qt 的 isWindow 判定亦然）。
 * @param self 目标控件指针。
 * @return 面板是顶层窗口（无父或带 Window 标志）返回 true。
 */
bool XDockWidget_isFloating(const XDockWidget* self);
/** @brief X停靠控件setAllowedAreas（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param areas int 参数。
 * @return 无返回值。
 */
void XDockWidget_setAllowedAreas(XDockWidget* self, int areas);
/** @brief X停靠控件allowedAreas（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应数值；无效时返回 0 或 -1（视接口语义）。
 */
int XDockWidget_allowedAreas(const XDockWidget* self);
/** @brief 查询指定停靠区是否允许（对标 QDockWidget::isAreaAllowed）。
 * @details 判定式与 Qt 同源（qdockwidget.h:87-88）：
 *          `(allowedAreas() & area) == area` —— **包含**判定。故
 *          area 为位组合时要求每一位都允许；area 为 NoDockWidgetArea（0）
 *          时恒返回 true（0 是任何掩码的子集，本机 Qt 6.8.0 实测）。
 * @param self 目标控件指针；传入 NULL 时返回 false。
 * @param area 停靠区位掩码（XDockWidgetArea 位组合）。
 * @return area 的每一位都在 allowedAreas 内返回 true。
 */
bool XDockWidget_isAreaAllowed(const XDockWidget* self, int area);
#if XGUI_CUSTOM_TITLEBAR_ON
/* 设置为本类薄包装（父类挂载 + 停靠侧挂载即钉位，见下方函数注）；
 * 查询为纯读槽转发：继承父类已有 API 直接宏复用，不写 C 转发包装
 * （风格指南）。**旧条父链按存储类别处理**：父类槽按「借用归还」把旧条
 * 摘成无父顶层（XWidget_setTitleBarWidget），本类随即把**堆**旧条
 * setParent 回面板并隐藏——与 Qt 的 QDockWidgetLayout::setWidgetForRole
 * 同口径（旧条仍是面板子控件，qdockwidget.cpp:408-425）；**栈**旧条
 * 保持归还结果（不恢复父链，避免面板析构级联对栈对象再 deinit 一次）。
 * 故「借用」只对栈条成立；堆条在替换后归 dock（随面板析构级联释放），
 * 要自管寿命的调用方在替换后自行 XWidget_setParent(old, NULL, 0) 摘除。
 * 消费分层见 XWidget_setTitleBarWidget：本面板即「XDockWidget=停靠标题条」
 * 层。 */
#define XDockWidget_titleBarWidget(self) XWidget_titleBarWidget((const XWidget*)(self))
#else
/* 宏关分支：本类自有成员 m_titleBar 与自有实现（替换/析构语义与宏开分支一致）。 */
#endif /* XGUI_CUSTOM_TITLEBAR_ON */
/** @brief X停靠控件set标题条控件（对标 Qt QDockWidget::setTitleBarWidget）。
 * @details XGUI_CUSTOM_TITLEBAR_ON=1 时为本类薄包装：挂载/解挂语义统一交
 *          父类 XWidget_setTitleBarWidget（控件级通用槽），随后补停靠侧
 *          摆位——挂载即把条钉满标题条区（父类只挂载不摆位，摆位归消费
 *          方；不等待面板下一次 resizeEvent）；=0 时为自有实现。
 *          **所有权对齐 Qt 6.8**（对齐依据 qdockwidget.cpp:1837-1846 →
 *          QDockWidgetLayout::setWidgetForRole:408-425）：
 *          · **堆条**（XWidget_create；Qt 里唯一存在的形态）由 dock 接管：
 *            替换时旧条 `hide()` 且**不摘父链**（仍 parent 在本面板上、退出
 *            标题条区布局，是否再 show 由调用方决定），新条挂为面板子控件
 *            并 show；面板析构时标题条随 QObject 父子链级联释放
 *            （qobject.cpp:1138 `d->deleteChildren()`；X 框架按 Class_IsHeap
 *            分流，XObject.c:125-128）——锁：删 dock ⇒ 堆条已释放。
 *          · **栈条**（X 扩展；Qt 没有栈上 QWidget）维持「借用归还」：
 *            替换/析构时摘父链交还调用方，不会被面板级联 deinit（否则
 *            调用方随后再 deinit 即双重析构）。要自管堆条寿命的调用方
 *            请在挂载后显式 XWidget_setParent(bar, NULL, 0) 摘除。
 *          传 NULL 摘除自定义条恢复内置标题条（当前条按上述类别处理）。
 * @param self 目标控件指针。
 * @param widget 新标题条控件指针；替换点不释放旧条（生命周期口径见
 *        @details：堆条归 dock、栈条归还调用方），可为 NULL。
 * @return 无返回值。
 */
void XDockWidget_setTitleBarWidget(XDockWidget* self, XWidget* widget);
#if !XGUI_CUSTOM_TITLEBAR_ON
/** @brief X停靠控件title条控件（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
XWidget* XDockWidget_titleBarWidget(const XDockWidget* self);
#endif /* !XGUI_CUSTOM_TITLEBAR_ON */
/** @brief X停靠控件toggleView动作（对标 QDockWidget::toggleViewAction）。
 * @details 返回惰性创建的显示/隐藏切换动作：可选中，checked 随面板显隐
 *          同步（对标 Qt 的 syncViewAction），triggered 时翻转面板可见性；
 *          动作归面板所有（随面板析构释放）。面板显隐由 show/hide 事件
 *          驱动 visibilityChanged(bool) 真发射，并经宿主回链触发主窗口
 *          停靠区重排。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
XAction* XDockWidget_toggleViewAction(XDockWidget* self);

/* ==================== 信号 ==================== */

/** @brief X停靠控件features变更 信号地址（发射经 XObject_emitSignal）。
 * @param self 目标控件指针。
 * @param features 变化后的特性位集合（XDockWidgetFeature 位组合）。
 * @return 返回信号标识地址。
 */
void* XDockWidget_featuresChanged_signal(XDockWidget* self, int features);
/** @brief X停靠控件topLevel变更 信号地址（发射经 XObject_emitSignal）。
 * @param self 目标控件指针。
 * @param topLevel bool 参数。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XDockWidget_topLevelChanged_signal(XDockWidget* self, bool topLevel);
/** @brief X停靠控件allowedAreas变更 信号地址（发射经 XObject_emitSignal）。
 * @param self 目标控件指针。
 * @param areas int 参数。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XDockWidget_allowedAreasChanged_signal(XDockWidget* self, int areas);
/** @brief X停靠控件visibility变更 信号地址（发射经 XObject_emitSignal）。
 * @details 显隐由 showEvent/hideEvent 驱动真发射（对标 QDockWidget::
 *          visibilityChanged 随真实可见状态变化），并同步
 *          toggleViewAction 的 checked 位。
 * @param self 目标控件指针。
 * @param visible bool：true 可见。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XDockWidget_visibilityChanged_signal(XDockWidget* self, bool visible);
/** @brief dockLocationChanged(int) 信号（对标 QDockWidget::dockLocationChanged；
 *         载荷：停靠区域码。转浮动时携带 NoDockWidgetArea、回归停靠时
 *         携带宿主登记区域（xdw_setFloatingImpl 与浮/停切���成对发射，
 *         对标 qdockwidget.cpp:1234-1242）。 */
void* XDockWidget_dockLocationChanged_signal(XDockWidget* self, int area);

#endif /* XWIDGET_ON && XDOCKWIDGET_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XDOCKWIDGET_H */
