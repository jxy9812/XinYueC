/******************************************************************************
 * @file       XMainWindow_Protected.h
 * @brief      XMainWindow 主窗口保护接口（仅供 XDockWidget 与
 *             XMainWindow 内部实现使用）。
 * @details    集中声明停靠面板向宿主主窗口回触重排的内部接口；
 *             普通用户代码不应直接包含或调用（对标 Qt 中
 *             QDockWidget 触发 QMainWindowLayout::update 的私有路径）。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XMAINWINDOW_PROTECTED_H
#define XMAINWINDOW_PROTECTED_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include "XMainWindow.h"

#if XWIDGET_ON && XMAINWINDOW_ON

/**
 * @brief      请求主窗口按当前停靠登记重排布局（内部接口）。
 * @details    停靠面板浮动/回归停靠、显隐变化时由 XDockWidget 经宿主
 *             回链调用；重复调用安全（重排幂等）。
 * @param      self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @return     无返回值。
 */
void XMainWindow_updateDockLayout(XMainWindow* self);

/**
 * @brief      拖动落点预览（对标 QMainWindowLayout::hover 的拖动中
 *             衔接点，qdockwidget.cpp:1051-1052）。
 * @details    供 XDockWidget 拖动链调用：按全局落点更新宿主主窗口的
 *             落点指示器（橡皮筋矩形，覆盖目标停靠分区）。落点在宿
 *             主客户区内且目标区域被 allowedAreas 允许时显示/移动指
 *             示器并返回目标区域码；落点在宿主中央带时返回
 *             XDockWidgetArea_All（调用方落地为 tab 化）；落点在宿
 *             主之外或区域不被允许时隐藏指示器并返回
 *             XDockWidgetArea_NoDockWidgetArea。重复调用安全（幂等）。
 * @param      self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @param      dock 拖动中的停靠面板（借用；用于 allowedAreas 过滤）。
 * @param      globalPos 拖动点全局坐标（应用全局坐标，非局部）。
 * @return     目标区域码：Left/Right/Top/Bottom、All=中央带（tab 化）、
 *             NoDockWidgetArea=无落点（保持浮动）。
 */
int XMainWindow_hoverDrop(XMainWindow* self, XWidget* dock,
                          const XPoint* globalPos);

/**
 * @brief      结束拖放：按当前落点把面板落位并隐藏指示器（内部接口，
 *             对标 QMainWindowLayout::plug）。
 * @details    落位含两种：分区落点按 addDockWidget 语义移动/回归（内
 *             部完成脱离浮动态）；中央带（hoverDrop 返回 All）按
 *             tabifyDockWidget 语义与现有可见面板编组（无可编组面板
 *             时回退分区落位）。无有效落点时不动作并返回
 *             XDockWidgetArea_NoDockWidgetArea（面板保持浮动态，由调
 *             用方收尾）。重复调用安全（落位幂等）。
 * @param      self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @param      dock 拖动中的停靠面板（借用）。
 * @param      globalPos 释放点全局坐标。
 * @return     实际落位区域码；未落位返回
 *             XDockWidgetArea_NoDockWidgetArea。
 */
int XMainWindow_finishDrop(XMainWindow* self, XWidget* dock,
                           const XPoint* globalPos);

/* ==================== [GroupedDragging 组浮窗容器 2026-12-06 SP-08b] ====
 * 对标 Qt QDockWidgetGroupWindow 体系（文档 qmainwindowlayout.cpp:172-201
 * ——组浮窗承载多个 QDockWidget 浮在一起、组内成员 isFloating()==false、
 * 单成员容器只许临时存在；unplugGroup qmainwindowlayout.cpp:2784-2802
 * ——整组拔出为浮窗；destroyIfSingleItemLeft :701-737——最后成员移出自
 * 毁；isAreaAllowed 的组窗分支 :1644-1668——单成员组读该成员 allowed、
 * 多成员组任意区）。以下四接口为 XDockWidget 拖动链与主窗口之间的内部
 * 服务（对标 Qt 私有类路径），普通用户代码不应调用。 */

/**
 * @brief      查询面板所在的组浮窗容器（内部接口）。
 * @param      self 目标主窗口；可为 NULL。
 * @param      dock 面板借用指针；可为 NULL。
 * @return     面板当前父链所在的组容器窗口借用指针；不在容器内或参数
 *             无效返回 NULL。
 */
XWidget* XMainWindow_floatGroupWindowOf(XMainWindow* self,
                                        const XWidget* dock);

/**
 * @brief      整组拔出为浮窗（对标 unplugGroup，qmainwindowlayout.cpp:
 *             2784-2802；内部接口）。
 * @details    门控（逐条 fail-closed，任一不满足返回 NULL，调用方回落
 *             既有单面板浮出）：① 宿主 dockOptions 含 GroupedDragging；
 *             ② 面板非浮动态；③ 面板所在标签组成员 >= 2（Qt 的
 *             parentItem.subinfo->tabbed 判据 :2787）。已在容器内时直接
 *             返回该容器（Qt unplug 的 "dragging a floating window as
 *             it" 分支 :2844-2852——面板不动、整组随行）。新建容器时：
 *             容器几何 = 被抓成员的全局矩形（对标 :2796 组块矩形平移到
 *             全局；X 口径组块矩形 = 活动成员矩形），组内全部成员换父
 *             进容器（组内成员浮动态归组：有父 ⇒ isFloating()==false，
 *             Qt 文档 :176-177）、活动成员可见其余隐藏（页签化组显示口
 *             径）。返回容器窗口借用指针。
 * @param      self 目标主窗口；可为 NULL。
 * @param      dock 发起拖动的面板（组内当前活动成员）。
 * @return     容器窗口借用指针；未成组/门控不满足/分配失败返回 NULL。
 */
XWidget* XMainWindow_floatGroupUnplug(XMainWindow* self,
                                      XDockWidget* dock);

/**
 * @brief      组容器自毁检查（对标 destroyOrHideIfEmpty :439-475 +
 *             destroyIfSingleItemLeft :701-737；内部接口）。
 * @details    按容器内现存成员数收口：0 成员 ⇒ 容器自毁（Qt
 *             deleteLater ≡ 本框架即时销毁——此时容器已无子面板，无析构
 *             级联）；恰 1 成员 ⇒ 末员按容器全局几何自立为单浮窗、脱离
 *             标签组，容器自毁（Qt :709-736 同款：末员 setGeometry(组窗
 *             几何) + 浮出）；>=2 成员 ⇒ 无成员可见时隐藏容器、有则显示
 *             （Qt destroyOrHideIfEmpty 的 hide/show 两支）。容器指针随
 *             本调用可能失效，调用方此后不得再解引用。
 * @param      self 目标主窗口；可为 NULL。
 * @param      container 组容器窗口借用指针；可为 NULL（无操作）。
 * @return     无返回值。
 */
void XMainWindow_floatGroupSync(XMainWindow* self, XWidget* container);

/**
 * @brief      整组落回主窗口（对标组窗项 plug，qmainwindowlayout.cpp:
 *             1183-1198/3093 apply；内部接口）。
 * @details    落点判定复用三分区计划链（xmw_dropPlanAt：EmptyDropArea
 *             条带 + per-item 计划），allowedAreas 按 Qt 组窗口径
 *             （:1644-1668）：单成员组读该成员 allowed；多成员组任意区。
 *             无落点 ⇒ 不动作返回 NoDockWidgetArea（整组保持浮动，Qt
 *             plug 失败分支）；分区落点 ⇒ 逐成员 addDockWidget 到落点区
 *             （标签组登记原样保留）；页签化落点（All）⇒ 逐成员并入命
 *             中组的标签组。落回后容器空 ⇒ 自毁。失败不假成功：容器保
 *             持浮动态。
 * @param      self 目标主窗口；可为 NULL。
 * @param      dock 发起拖动的面板（几何代表；多成员组的 allowed 闸按
 *             Qt 口径放开）。
 * @param      container 组容器窗口借用指针。
 * @param      globalPos 释放点全局坐标。
 * @return     实际落位区域码；未落位返回 XDockWidgetArea_NoDockWidgetArea。
 */
int XMainWindow_finishGroupDrop(XMainWindow* self, XDockWidget* dock,
                                XWidget* container, const XPoint* globalPos);

#endif /* XWIDGET_ON && XMAINWINDOW_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XMAINWINDOW_PROTECTED_H */
