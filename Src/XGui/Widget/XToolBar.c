/**
 * @file       XToolBar.c
 * @brief      工具栏控件实现（对标 Qt 6.8 QToolBar 全部公共 API）。
 * @details    与同名头文件的公共 API 一一对应；内部实现细节见
 *             头文件 @note 与函数级 Doxygen 注释。
 * @author     XinYueC 团队
 */

#if XGUI_ON

#include "XToolBar.h"
#include "XStyle.h"
#include "XStyleOption.h"
#include "XMemory.h"
#include "XEvent.h"
#include "XVarList.h"
#include "XPainter.h"
#include "XGuiConfig.h"

#include "XAlgorithm.h"
#include "XWidget_Protected.h"
#include "XApplication.h"     /* XApplication_startDragDistance（拖动阈值）。 */
#if XMAINWINDOW_ON
#include "XMainWindow.h"      /* 浮动/归位换父后的宿主重排。 */
#include "XMainWindow_Protected.h" /* XMainWindow_updateDockLayout。 */
#endif

#if XWIDGET_ON && XACTION_ON && XTOOLBUTTON_ON && XTOOLBAR_ON

/* 动作所有权判定（复扫 R-19；定义见「动作与控件管理」节）。 */
static bool xtb_ownsAction(const XToolBar* self, const XAction* action);

/* 断开动作属性变化监听（析构 VX_toolBar_deinit 先于定义调用；
 * 定义见「动作与控件管理」节，与 xtb_trackChanged 成对）。 */
static void xtb_untrackChanged(XToolBar* self, XAction* action);

/* 拖动体系内部函数（B8；定义见「事件处理」节）。 */
static bool xtb_handleDragPress(XToolBar* bar, XEvent* event);
static bool xtb_handleDragMove(XToolBar* bar, XEvent* event);
static bool xtb_handleDragRelease(XToolBar* bar, XEvent* event);
static void xtb_cancelDrag(XToolBar* bar);
static void xtb_revertToHost(XToolBar* bar, XWidget* host);

/* ==================== 内部桥接（per-action 转发） ==================== */

XCLASS_DEFINE_BEGING(XTBBridge)
XCLASS_DEFINE_EXTEND_END(XTBBridge, XObject)

typedef struct XTBBridge
{
    XObject m_base;      /**< 基类成员；必须是第一个。 */
    XToolBar* m_bar;     /**< 所属工具栏（借用）。 */
    XAction* m_action;   /**< 桥接动作（借用）。 */
} XTBBridge;

static XVtable* XTBBridge_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XTBBridge)
    XVTABLE_INHERIT_XCLASS(XObject);
    return XVTABLE_DEFAULT;
}

static XTBBridge* xtb_bridgeCreate(XToolBar* bar, XAction* action)
{
    XTBBridge* bridge =
        (XTBBridge*)XMemory_malloc(sizeof(*bridge),
                                   XCLASS_DEFAULT_MEMORY_TYPE);
    if (!bridge) return NULL;
    XMemset(bridge, 0, sizeof(*bridge));
    XObject_init(&bridge->m_base);
    XClassSetVtable(bridge, XTBBridge);
    Set_Class_Memory(bridge, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(bridge, true);
    bridge->m_bar = bar;
    bridge->m_action = action;
    return bridge;
}

static void xtb_emitAction(XToolBar* bar, size_t signal, XAction* action)
{
    XVarList* args = XVarList_Create(XVar(XAction*, action));
    if (!args) return;
    if (bar && ((XObject*)bar)->m_signalSlot) {
        XObject_emitSignal((XObject*)bar, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

static void xtb_emitVoid(XToolBar* bar, size_t signal, int orientation)
{
    XVarList* args = XVarList_Create(XVar(int, orientation));
    if (!args) return;
    if (bar && ((XObject*)bar)->m_signalSlot) {
        XObject_emitSignal((XObject*)bar, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/**
 * @brief      发射无参信号（真正无参版本）。
 * @param      bar 目标工具栏；NULL 或无已连接槽时不发射。
 * @param      signal 信号标识。
 * @return     无返回值。
 */
/* [死码清理] xtb_emitSignalVoid 已删除：全仓无调用点（见审计清单）。
 */

/**
 * @brief      发射 bool 载荷信号（visibilityChanged(bool) 等）。
 * @param      bar 目标工具栏；NULL 或无已连接槽时不发射。
 * @param      signal 信号标识。
 * @param      value bool 载荷。
 * @return     无返回值。
 */
static void xtb_emitBool(XToolBar* bar, size_t signal, bool value)
{
    XVarList* args = XVarList_Create(XVar(bool, value));
    if (!args) return;
    if (bar && ((XObject*)bar)->m_signalSlot) {
        XObject_emitSignal((XObject*)bar, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

static void xtb_bridgeTriggeredSlot(XObject* receiver, XVarList* args)
{
    XTBBridge* bridge = (XTBBridge*)receiver;
    if (!bridge || !bridge->m_bar) return;
    if (args)
        XVarList_args_1(args, bool, checkedIgnored);
    xtb_emitAction(bridge->m_bar,
                   (size_t)XToolBar_actionTriggered_signal,
                   bridge->m_action);
}

static void xtb_bridgeHoveredSlot(XObject* receiver, XVarList* args)
{
    XTBBridge* bridge = (XTBBridge*)receiver;
    if (!bridge || !bridge->m_bar) return;
    if (args)
        XVarList_args_1(args, bool, checkedIgnored);
    xtb_emitAction(bridge->m_bar,
                   (size_t)XToolBar_actionHovered_signal,
                   bridge->m_action);
}

/* ==================== 内部排布（横排/竖排；条目长度取内在尺寸） ==================== */

/** @brief 工具栏交叉轴（垂直于主轴）的可用长度（像素）。
 *  @details 交叉可用长 = 交叉尺寸 - 6（历史口径：条目在交叉轴上留白
 *           合计 6px；保持与既有几何逐值一致，附属控件的落位不受本轮
 *           排布改动影响）。交叉尺寸过小时回落 20（历史兜底值）。 */
static int xtb_crossAvail(int cross)
{
    if (cross > 6) return cross - 6;
    return 20;
}

/** @brief 工具栏把手占用的主轴长度（像素；不可拖时为 0）。
 *  @details 对标 Qt QToolBarLayout 的 handleExtent（qtoolbarlayout.cpp:
 *           234-235/415-416/561-562）：
 *           `const int handleExtent = movable()
 *               ? style->pixelMetric(QStyle::PM_ToolBarHandleExtent,
 *                 &opt, tb) : 0;`
 *           —— movable=false 时**把手空间收缩为 0**，条目起点、sizeHint
 *           主轴长度与既有条目几何随之重算（xtb_relayout/
 *           xtb_actionRectAt/xtb_actionAt/xtb_refreshSizeHint 四处消费，
 *           不是只翻状态位）。
 *           movable() 的 Qt 口径是 `tb->isMovable() && 父是 QMainWindow`
 *           （qtoolbarlayout.cpp:212-219）——浮动工具栏与未挂到主窗的
 *           工具栏**都不占把手空间**（Qt 探针：独立工具栏 movable=true
 *           但 QToolBarLayout::movable()==false）。X 同口径：父控件为
 *           XMainWindow 才给把手空间。度量取 PM_ToolBarHandleExtent
 *           （公共风格 8，qcommonstyle.cpp:4681-4683 `dpiScaled(8)`；
 *           样式无该度量回落 8）。 */
static int xtb_handleExtent(const XToolBar* bar)
{
    int metric = 8;
#if XMAINWINDOW_ON
    XWidget* parent;
#endif
    if (!bar || !bar->m_movable) return 0;
#if XMAINWINDOW_ON
    parent = XWidget_parentWidget((const XWidget*)bar);
    /* 宿主判定按 qobject_cast 语义（XObject_isA_class 沿父链比对类表
     * 指针，XObject.h:287-293；同款先例 XTabBar.c/XDialogButtonBox.c）：
     * 派生主窗命中（Qt 的 qobject_cast<QMainWindow*> 同语义，
     * qtoolbarlayout.cpp:217-218）；旧的全等判据漏派生宿主。 */
    if (!parent ||
        !XObject_isA_class((XObject*)parent, XMainWindow_class_init()))
        return 0;
#else
    /* 无主窗模块 ⇒ 恒无 QMainWindow 父 ⇒ Qt movable() 恒 false ⇒ 0。 */
    return 0;
#endif
#if XSTYLE_ON
    metric = XStyle_pixelMetric_base(XWidget_style((XWidget*)bar),
                                     XStylePM_ToolBarHandleExtent, NULL);
    if (metric <= 0) metric = 8;
#endif
    return metric;
}

/**
 * @brief      取工具栏第 index 项的（主轴长度, 交叉轴长度）。
 * @details    **排布与几何查询的唯一口径**（xtb_relayout 与
 *             xtb_actionRectAt 共用，避免两把尺导致 actionGeometry 与
 *             按钮实几何错位——XToolBar.c 竖排旧缺陷即此根因）。
 *             口径：
 *             - 附加控件（addWidget/insertWidget 登记）：沿用历史口径
 *               ——主轴长度取控件自身宽度、竖排不换轴（控件保持自身
 *               (ww,wh) 原尺寸落位，只排位置）；
 *             - 工具按钮：**主轴长度取按钮内在尺寸 sizeHint**
 *               （XToolButton 的 sizeHint 由图标尺寸驱动：
 *               IconOnly 下 = 图标尺寸 + 两侧留白 8px，与 Qt 探针实测
 *               一致——24px 图标 ⇒ 按钮 32 宽，见 qtoolbutton.cpp:333-336
 *               与本机 Qt 6.8 探针 button sizeHint=32x31），交叉轴长度
 *               取 sizeHint 高并**不超过**工具栏交叉可用长度（不溢出）。
 *               对标 Qt：QToolBarLayout::layoutActions 按 item sizeHint
 *               定行高与条目几何（qtoolbarlayout.cpp:460/463/508，入口
 *               setGeometry→layoutActions 见 346/365）。
 * @param      bar 目标工具栏；可为 NULL。
 * @param      index 条目下标（对 m_buttons/m_widgets 平行数组）。
 * @param      outMain 输出主轴长度；不可为 NULL。
 * @param      outCross 输出交叉轴长度；不可为 NULL。
 */
static void xtb_itemExtents(const XToolBar* bar, int64_t index,
                            int* outMain, int* outCross)
{
    XWidget* wid = NULL;
    XToolButton** btn = NULL;
    XSize hint;
    int horiz;
    int cross;
    int main = 48;
    int crossLen = 20;
    if (!outMain || !outCross) return;
    *outMain = main;
    *outCross = crossLen;
    if (!bar) return;
    horiz = bar->m_orientation != 2;
    cross = horiz ? XWidget_height((XWidget*)bar)
                  : XWidget_width((XWidget*)bar);
    if (bar->m_widgets && index < (int64_t)XVector_size_base(
                              (const XContainer*)bar->m_widgets))
        wid = *(XWidget**)XVector_at_base((const XContainer*)bar->m_widgets,
                                          index);
    if (wid) {
        /* 附加控件：主轴长度取控件自身宽度（历史口径，竖排同样按宽度
           排布、不换轴）；交叉轴横排用工具栏交叉可用长度、竖排用控件
           自身高度（与 xtb_relayout 历史行为逐值一致）。 */
        main = XWidget_width(wid);
        if (horiz)
            crossLen = xtb_crossAvail(cross);
        else
            crossLen = XWidget_height(wid);
        *outMain = main;
        *outCross = crossLen;
        return;
    }
    if (!bar->m_buttons) return;
    btn = (XToolButton**)XVector_at_base(bar->m_buttons, index);
    if (!btn || !*btn) return;
    /* 工具按钮：内在尺寸（sizeHint）——随图标尺寸变化（iconSize 真消费）。 */
    hint = XWidget_sizeHint_base((XWidget*)*btn);
    if (horiz) {
        main = hint.width > 0 ? hint.width : 48;
        crossLen = hint.height > 0 ? hint.height : 20;
        if (crossLen > xtb_crossAvail(cross)) crossLen = xtb_crossAvail(cross);
    } else {
        main = hint.height > 0 ? hint.height : 48;
        crossLen = hint.width > 0 ? hint.width : 20;
        if (crossLen > xtb_crossAvail(cross)) crossLen = xtb_crossAvail(cross);
    }
    *outMain = main;
    *outCross = crossLen;
}

/** @brief 取第 index 条目的动作；越界/缺表返回 NULL。 */
static XAction* xtb_itemAction(const XToolBar* bar, int64_t index)
{
    XAction** item;
    if (!bar || !bar->m_actions || index < 0 ||
        index >= (int64_t)XVector_size_base(
                     (const XContainer*)bar->m_actions))
        return NULL;
    item = (XAction**)XVector_at_base(bar->m_actions, index);
    return item ? *item : NULL;
}

/** @brief 条目是否为空（对标 QToolBarItem::isEmpty，
 *         qtoolbarlayout.cpp:39-42：
 *         `return action == nullptr || !action->isVisible();`）。
 *         空条目在布局里不占位、条目控件隐藏——动作的 setVisible 是
 *         工具栏条目显隐的唯一开关（qtoolbar.cpp:786-787/805-806 文档
 *         契约：「Using QWidget::setVisible() … does not work」）。 */
static bool xtb_itemEmpty(const XAction* action)
{
    return action == NULL || !XAction_isVisible(action);
}

/** @brief 取第 index 条目的呈现控件：附加控件本身，工具按钮条目则是
 *         呈现按钮（Qt QToolBarItem::widget()，qtoolbarlayout.cpp:34-37）。
 *         用于排布时的显隐同步（Qt setGeometry 的 hideWidgets/
 *         showWidgets，qtoolbarlayout.cpp:488-491/508-514/540-543）。 */
static XWidget* xtb_itemWidget(const XToolBar* bar, int64_t index)
{
    XWidget* wid = NULL;
    XToolButton** btn;
    if (!bar || !bar->m_buttons || index < 0 ||
        index >= (int64_t)XVector_size_base(
                     (const XContainer*)bar->m_buttons))
        return NULL;
    if (bar->m_widgets && index < (int64_t)XVector_size_base(
                              (const XContainer*)bar->m_widgets))
        wid = *(XWidget**)XVector_at_base((const XContainer*)bar->m_widgets,
                                          index);
    if (wid) return wid;
    btn = (XToolButton**)XVector_at_base(bar->m_buttons, index);
    return (btn && *btn) ? (XWidget*)*btn : NULL;
}

static void xtb_relayout(XToolBar* bar)
{
    int64_t i;
    int64_t n;
    int horiz = bar->m_orientation != 2;
    int ext;
    int x = 2;
    int y = 2;
    if (!bar || !bar->m_buttons) return;
    /* 把手空间真消费（对标 Qt QToolBarLayout::layoutActions 的
     * `rpick(o, pos) = margins + handleExtent + a[j].pos`，
     * qtoolbarlayout.cpp:495）：条目主轴起点 = 留白 2 + 把手长度；
     * movable=false（或浮动/未挂主窗）时把手长度 0 ⇒ 起点回到 2
     * （把手空间收缩，条目整体前移）。交叉轴不动（Qt 只加主轴）。 */
    ext = xtb_handleExtent(bar);
    if (horiz)
        x += ext;
    else
        y += ext;
    n = XVector_size_base((const XContainer*)bar->m_buttons);
    for (i = 0; i < n; ++i) {
        XWidget* wid = NULL;
        XToolButton** btn;
        XRect r;
        int main = 48;
        int cross = 20;
        if (bar->m_widgets && i < (int64_t)XVector_size_base(
                                  (const XContainer*)bar->m_widgets))
            wid = *(XWidget**)XVector_at_base(
                      (const XContainer*)bar->m_widgets, i);
        /* [Qt6.8 对齐 2026-12-10] 空条目跳过 + 条目控件显隐同步：
         * QToolBarItem::isEmpty（qtoolbarlayout.cpp:39-42）⇒ 布局跳过
         * （游标不前进、后续条目前移收拢，qtoolbarlayout.cpp:443
         * `if (a[i].empty) continue;`），条目控件进 hideWidgets/showWidgets
         * （qtoolbarlayout.cpp:488-491/508-514/540-543）。 */
        if (xtb_itemEmpty(xtb_itemAction(bar, i))) {
            XWidget* itemWidget = xtb_itemWidget(bar, i);
            if (itemWidget && !XWidget_isHidden(itemWidget))
                XWidget_setVisible(itemWidget, false);
            continue;
        }
        {
            XWidget* itemWidget = xtb_itemWidget(bar, i);
            if (itemWidget && XWidget_isHidden(itemWidget))
                XWidget_setVisible(itemWidget, true);
        }
        xtb_itemExtents(bar, i, &main, &cross);
        if (wid) {
            int ww = XWidget_width(wid);
            int wh = XWidget_height(wid);
            /* 无反馈铁律（对标 Qt QToolBarLayout::layoutActions）：条目主轴
             * 长度必须取自控件**内在尺寸**（Qt 取 item sizeHint，
             * qtoolbarlayout.cpp:460/463/508，入口 setGeometry→layoutActions
             * 见 346/365），写回的矩形不得改写该
             * 来源。竖排分支旧写法把交叉尺寸 bh 写进控件宽度
             * （(y,x,bh,ww)）⇒ 下一次排布/actionGeometry 再读同一宽度时
             * 读到的是上次写的 bh——横竖来回翻转后按钮位置与
             * actionGeometry 各算各的（XToolBarAlignTest:332
             * geo.y=40 vs btnGeo.y=240 的根因）。故竖排按控件自身
             * (ww,wh) 原尺寸落位，只排位置不换轴。 */
            if (horiz)
                XRect_init(&r, x, y, ww, cross);
            else
                XRect_init(&r, y, x, ww, wh);
            XWidget_setGeometryRect(wid, &r);
            x += ww + 4;
            continue;
        }
        btn = (XToolButton**)XVector_at_base(bar->m_buttons, i);
        if (!btn || !*btn) continue;
        if (horiz)
            XRect_init(&r, x, y, main, cross);
        else
            XRect_init(&r, y, x, cross, main);
        XWidget_setGeometryRect((XWidget*)*btn, &r);
        x += main + 4;
    }
}

/**
 * @brief      按当前图标尺寸刷新工具栏自身的尺寸提示。
 * @details    高度随图标高增长：行高 = max(30, 图标高 + 6)（6px 为交叉
 *             轴留白，与 xtb_crossAvail 的口径同源⇒图标恰好放得下）；
 *             宽度维持历史值 200。**为什么要有**：XMainWindow 的工具栏
 *             行高取工具栏自身的 sizeHint（不写死），图标变大时行高随
 *             之增长，否则大图标会被行高裁掉。对标 Qt：QToolBar 的
 *             sizeHint 随 iconSize 变化（本机 Qt 6.8 探针：24px 图标
 *             ⇒ 工具栏 sizeHint 40x39）。
 * @param      bar 目标工具栏；可为 NULL。
 */
static void xtb_refreshSizeHint(XToolBar* bar)
{
    XSize hint;
    int h;
    int ext;
    int horiz;
    if (!bar) return;
    h = (int)bar->m_iconHeight + 6;
    if (h < 30) h = 30;
    /* 对标 Qt QToolBarLayout::updateGeomArray 的 `rpick(o, that->hint) +=
     * handleExtent`（qtoolbarlayout.cpp:302）：sizeHint 主轴长度含把手
     * 空间——movable=false 时收缩回净内容长度（横排=宽、竖排=高）；
     * 交叉轴不含（Qt 只加主轴）。 */
    ext = xtb_handleExtent(bar);
    horiz = bar->m_orientation != 2;
    if (horiz)
        XSize_init(&hint, 200 + ext, h);
    else
        XSize_init(&hint, 200, h + ext);
    XWidget_setSizeHint((XWidget*)bar, &hint);
    /* [minimumSizeHint 补齐 2026-10-27 框架对齐] minimumSizeHint 不低于
     * sizeHint：布局竖排收缩有真实下界，此前 min=0 控件可被压塌至
     * 不可见。 */
    XWidget_setMinimumSizeHint((XWidget*)bar, &hint);
    /* 尺寸提示变更即失效几何（框架惯例：改完 sizeHint 调
     * XWidget_updateGeometry 让父布局重测，XLabel.c:3255-3258 同款）——
     * 否则放在普通布局里的工具栏改图标尺寸后，父布局不会重测、行高不
     * 随之增长。主窗口路径另有 iconSizeChanged 槽补 xmw_layout。 */
    XWidget_updateGeometry((XWidget*)bar);
}

/**
 * @brief      同步浮动态；状态真实变化时发 topLevelChanged。
 * @details    浮动口径 = isWindow()（Qt qtoolbar.cpp:599-602）；基准位
 *             m_lastFloating 在构造时按当时的 isWindow 初始化。
 *             换父（XEVENT_TYPE_PARENT_CHANGE）是框架内唯一能改变该
 *             状态的路径——主窗口挂载工具栏即换父（顶层窗口 ⇒ 子控件），
 *             触发 topLevelChanged(false)（Qt 在拖出/拖回时发同一信号，
 *             qtoolbar.cpp:126-142）。
 * @param      bar 目标工具栏；可为 NULL。
 */
static void xtb_syncFloatingState(XToolBar* bar)
{
    bool floating;
    if (!bar) return;
    floating = XWidget_isWindow((XWidget*)bar) ? true : false;
    if (floating == (bar->m_lastFloating ? true : false)) return;
    bar->m_lastFloating = floating ? 1u : 0u;
    XToolBar_topLevelChanged_signal(bar, floating);
}

/* ==================== 拖动 / 浮动体系（B8） ==================== */

/** @brief 宿主销毁槽：宿主（主窗或任意父容器）释放时摘除回链（XDockWidget
 *  的 xdw_hostDestroyedSlot 同款，XDockWidget.c:2029-2034；对标 Qt 的
 *  QPointer 防悬空语义——浮动工具栏已脱离宿主控件树，宿主析构必须
 *  显式摘链，否则重新按下把手时解引用已释放的宿主）。
 *  [FIX-UAF 2026-12-05] 建链面从 setDockHost（主窗）扩到任意 parent：
 *  XToolBar_init 对构造 parent、VX_toolBar_event 的 PARENT_CHANGE 分支
 *  对后续换父各建一次监听（普通容器如 demo 的 mbPage 无 setDockHost）。
 *  [SP-08 复核修复] 除 m_dockHost 外**同时摘 m_dragHost**：起拖时
 *  m_dragHost 快照宿主（:543），浮出后宿主析构只清 m_dockHost ⇒ 后续
 *  move/release 仍以 m_dragHost 调 XObject_isA_class 解引用已释放宿主
 *  （UAF，XObject.c:1997-2012 读对象 vtable）。Qt 侧 endDrag 每次按
 *  q->parentWidget() **现取**宿主（qtoolbar.cpp:213-216），不缓存裸
 *  指针；本库以 destroyed 信号摘链等价 QPointer 语义。 */
static void xtb_hostDestroyedSlot(XObject* receiver, XVarList* args)
{
    XToolBar* bar = (XToolBar*)receiver;
    const XObject* destroyed = NULL;
    if (!bar) return;
    if (args) {
        XVarList_args_1(args, XObject*, obj);
        destroyed = obj;
    }
    /* 两个借用回链**各自按来源摘**（[FIX-UAF 2026-12-05]）：父容器监听
     * 已从 setDockHost 专用扩到任意 parent 变化，m_dragHost 快照的宿主
     * 与 m_dockHost 当前登记的宿主可能不是同一个（拖动中程序化换父）；
     * 无条件清 m_dockHost 会把仍存活的新宿主误摘。参数缺失（OOM 退化
     * 路径）时保守两字段一并清空——同源，清空不会误伤。 */
    if (!destroyed || (const XObject*)bar->m_dockHost == destroyed)
        bar->m_dockHost = NULL;
    if (!destroyed || (const XObject*)bar->m_dragHost == destroyed)
        bar->m_dragHost = NULL;
}
/*
 * 对标 Qt 6.8 QToolBar 的用户拖动路径（qtoolbar.cpp:145-369）：
 *   - mousePressEvent：只有命中工具栏把手（SE_ToolBarHandle）且左键且
 *     movable 才 initDrag（262-266）；
 *   - mouseMoveEvent：越过 startDragDistance 且是停靠态（!isWindow）
 *     时 startDrag——沿主轴在宿主内移动（moving），或脱靠成浮动拖动
 *     （dragging，qtoolbar.cpp:316-326）；
 *   - mouseReleaseEvent：endDrag——能重新 plug 则归位（换位停靠不问
 *     floatable），否则 isFloatable 真保持浮动、假 revert 回原停靠位
 *     （qtoolbar.cpp:208-233 的 plug 失败两分支）。
 * X 侧复用既有原语，不自造窗口管理：
 *   - 顶层化 / 归位：XWidget_setParent(NULL, Tool 标志) /
 *     XWidget_setParent(host, Widget)（与 XDockWidget 同款，见
 *     xdw_setFloatingImpl，XDockWidget.c:1698-1788）；
 *   - 宿主重排：XMainWindow_updateDockLayout（XMainWindow_Protected.h）；
 *   - 浮动态发射：仍集中在 xtb_syncFloatingState 的换父事件里，
 *     本路径换父即触发，**不重复发射** topLevelChanged。
 * 差异（如实登记）：X 无 QMainWindowLayout 的 unplug/plug/hover 橡皮筋
 * 与平台拖拽（QToolBarPrivate::startDrag 的 performPlatformWidgetDrag），
 * 故“归位”落到原登记停靠区的重排，而非按释放点三分分区重选新停靠区。
 * 默认零漂移：仅把手区按下 + 越阈值 + 左键才进入拖动，普通按钮点击、
 * demo 与既有用例几何不变。
 */

/** @brief 取指针全局坐标；程序合成事件无全局坐标时按局部折算（同
 *  XDockWidget 的 xdw_pointerGlobal 口径）。 */
static XPoint xtb_pointerGlobal(const XToolBar* bar, const XMouseEvent* me,
                                const XPoint* local)
{
    XPoint g = XMouseEvent_globalPosition(me);
    if (g.x == 0 && g.y == 0)
        g = XWidget_mapToGlobal((const XWidget*)bar, local);
    return g;
}

/** @brief 工具栏把手矩形（对标 QToolBarPrivate::mousePressEvent 的
 *  subElementRect(SE_ToolBarHandle)，qtoolbar.cpp:238-240）。X 公共风格
 *  返回宽 3、高=工具栏高的最左条（XCommonStyle.c:4794-4797）。 */
static XRect xtb_handleRect(const XToolBar* bar)
{
    XStyleOption opt;
    XRect r;
    XStyle* style;
    XRect_init(&r, 0, 0, 0, 0);
    if (!bar) return r;
    style = XWidget_style((const XWidget*)bar);
    if (!style) {
        int h = XWidget_height((const XWidget*)bar);
        XRect_init(&r, 0, 0, 3, h > 0 ? h : 1);
        return r;
    }
    XStyleOption_init(&opt, XStyleOptionType_ToolBar);
    {
        XRect full;
        XRect_init(&full, 0, 0, XWidget_width((const XWidget*)bar),
                   XWidget_height((const XWidget*)bar));
        opt.m_rect = full;
    }
    return XStyle_subElementRect_base(style, XStyleSE_ToolBarHandle, &opt,
                                      (const XWidget*)bar);
}

/** @brief 终止拖动并释放鼠标抓取（对标 QToolBarPrivate::endDrag 的
 *  releaseMouse，qtoolbar.cpp:213）。 */
static void xtb_cancelDrag(XToolBar* bar)
{
    if (!bar) return;
    if (!bar->m_dragging) return;
    bar->m_dragging = false;
    bar->m_dragHost = NULL;
    XWidget_releaseMouse((XWidget*)bar);
}

/** @brief revert：plug 失败且 floatable=false 的收口——回宿主停靠位（Qt
 *  qtoolbar.cpp:225-227 的 layout->revert；登记区未被落点改写，回宿主
 *  重排即回原位）。调用方先以 m_dragWasFloating 排除「起拖即浮」（Qt
 *  的 savedState 停靠布局无浮动栏 ⇒ revert 早退，
 *  qmainwindowlayout.cpp:2457-2463）。 */
static void xtb_revertToHost(XToolBar* bar, XWidget* host)
{
    if (!bar || !host) return;
    XWidget_setParent((XWidget*)bar, host,
                      (XWidgetFlags)XWindowType_Widget);
    XWidget_show((XWidget*)bar);
#if XMAINWINDOW_ON
    if (XObject_isA_class((XObject*)host, XMainWindow_class_init()))
        XMainWindow_updateDockLayout((XMainWindow*)host);
#endif
}

/**
 * @brief 按下：命中把手 + 左键 + movable 才起拖（对标 qtoolbar.cpp:235-267）。
 * @details `if (!layout->movable()) return;`（262-263）由 m_movable 消费；
 *          浮动态（顶层）工具栏的把手同样可起拖（Qt 浮窗把手拖动重停靠），
 *          但 X 无平台拖拽，故浮窗跟随由 move 路径承载，按下只记起点。
 */
static bool xtb_handleDragPress(XToolBar* bar, XEvent* event)
{
    XMouseEvent* me;
    XPoint pos;
    XRect handle;
    XWidget* host;
    if (!bar || !event || XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS)
        return false;
    me = (XMouseEvent*)event;
    if (XMouseEvent_button(me) != XMouseButton_LeftButton) return false;
    /* movable 真消费：false 时拒绝起拖（Qt qtoolbar.cpp:262-263）。 */
    if (!bar->m_movable) return false;
    pos = XMouseEvent_position(me);
    handle = xtb_handleRect(bar);
    if (pos.x < handle.x || pos.x >= handle.x + handle.width ||
        pos.y < handle.y || pos.y >= handle.y + handle.height)
        return false;
    /* 记录起点与抓取偏移（对标 DragState::pressPos）。 */
    host = XWidget_parentWidget((XWidget*)bar);
    if (!host)
        host = bar->m_dockHost; /* 浮动态（parent==NULL）：登记宿主回链
                                   找回宿主——否则再拖永远无法归位（Qt
                                   浮动 QToolBar 拖动仍断言有 QMainWindow
                                   宿主，qtoolbar.cpp:151-154）。宿主若
                                   已析构，回链经 destroyed 信号已摘成
                                   NULL ⇒ 保持浮动，不悬垂。 */
    bar->m_dragPressPos = pos;
    bar->m_dragPressGlobal = xtb_pointerGlobal(bar, me, &pos);
    {
        XPoint zero;
        XPoint_init(&zero, 0, 0);
        bar->m_dragOriginGlobal = XWidget_mapToGlobal((XWidget*)bar, &zero);
    }
    bar->m_dragHost = host;
    /* 起拖态快照（Qt 无此位——它以 savedState 判 revert 去处，
     * qmainwindowlayout.cpp:2457-2463；X 以 1 位承载同一语义，见
     * XToolBar.h m_dragWasFloating 注释）。 */
    bar->m_dragWasFloating = XWidget_isWindow((XWidget*)bar) ? 1u : 0u;
    bar->m_dragging = true;
    XWidget_grabMouse((XWidget*)bar);
    XEvent_accept(event);
    return true;
}

/**
 * @brief 移动：越过 startDragDistance 后按浮/停两态跟指（对标
 *  qtoolbar.cpp:293-369）。
 * @details 停靠态（!isWindow）越阈值即顶层化跟指——Qt 的拔出（unplug，
 *  qtoolbar.cpp:187-190）与浮空跟指（:333-343）都**没有** floatable 闸，
 *  floatable 只在 endDrag 消费（:219-228：plug 失败时真=restore 保持
 *  浮动、假=revert 回原停靠位）。故 floatable=false 同样拔出浮空预览，
 *  终态（浮/回）由释放分支按 floatable 收口。顶层化复用
 *  XWidget_setParent(NULL, Tool|Frameless)，归位由释放点决定。
 */
static bool xtb_handleDragMove(XToolBar* bar, XEvent* event)
{
    XMouseEvent* me;
    XPoint g;
    XPoint org;
    int dist;
    int dx;
    int dy;
    int w;
    int h;
    if (!bar || !event || XEvent_type(event) != XEVENT_TYPE_MOUSE_MOVE)
        return false;
    if (!bar->m_dragging) return false;
    /* 注意：浮动态工具栏已是顶层窗（parent==NULL），不能用「当前 parent
     * 为空」判宿主丢失——起拖时快照的 m_dragHost 才是宿主凭据（下方
     * 顶层化分支与重排用它）。 */
    me = (XMouseEvent*)event;
    {
        XPoint pos = XMouseEvent_position(me);
        g = xtb_pointerGlobal(bar, me, &pos);
    }
    dist = (int)(g.x - bar->m_dragPressGlobal.x);
    if (dist < 0) dist = -dist;
    {
        int dy0 = (int)(g.y - bar->m_dragPressGlobal.y);
        if (dy0 < 0) dy0 = -dy0;
        dist += dy0; /* manhattanLength（对标 qtoolbar.cpp:317）。 */
    }
    if (dist <= XApplication_startDragDistance()) {
        XEvent_accept(event);
        return true; /* 未越阈值，保持等待。 */
    }
    org = bar->m_dragOriginGlobal;
    dx = (int)(g.x - org.x);
    dy = (int)(g.y - org.y);
    w = XWidget_width((XWidget*)bar);
    h = XWidget_height((XWidget*)bar);
    if (!XWidget_isWindow((XWidget*)bar)) {
        /* 停靠态 → 顶层化浮空预览：floatable 不在此消费（Qt 的 startDrag
         * unplug 无 floatable 闸，qtoolbar.cpp:187-190；它只在 endDrag
         * 分支收口，:219-228）。[TOOLBARFLOAT 2026-12-10] 删旧的移动帧
         * !m_floatable 拒绝——那会让 floatable=false 完全拖不动，而 Qt
         * 允许其拔出预览、终态才按 floatable 回收。 */
        /* 顶层化：复用 XWidget_setParent(NULL, Tool|Frameless)，与
         * XDockWidget 拖出同款（xdw_setFloatingImpl，XDockWidget.c:1713-1742），
         * 换父事件里 xtb_syncFloatingState 自动发 topLevelChanged(true)。 */
        XWidget_setParent((XWidget*)bar, NULL,
                          (XWidgetFlags)(XWindowType_Tool |
                                         XWindowType_FramelessWindowHint));
        XWidget_setGeometry((XWidget*)bar, org.x + dx, org.y + dy, w, h);
        XWidget_show((XWidget*)bar);
        XWidget_raise((XWidget*)bar);
        XWidget_activateWindow((XWidget*)bar);
        if (bar->m_dragHost &&
            XObject_isA_class((XObject*)bar->m_dragHost,
                              XMainWindow_class_init()))
            XMainWindow_updateDockLayout((XMainWindow*)bar->m_dragHost);
    } else {
        /* 浮动态：纯跟指移动（对标 qtoolbar.cpp:333-343 的 q->move(pos)）。 */
        XWidget_move((XWidget*)bar, org.x + dx, org.y + dy);
    }
    XEvent_accept(event);
    return true;
}

/**
 * @brief 释放：收口拖动；浮动态按落点分区归位（对标 qtoolbar.cpp:269-291
 *  endDrag 的 plug/isFloatable 两分支）。
 * @details 宿主是 XMainWindow 时走 XMainWindow_plugToolBarAt——拖拽落点
 *  处真实校验 allowedAreas（对标 QMainWindowLayout::hover 的
 *  `allowed = tb->isAreaAllowed(toToolBarArea(path.at(1)))`，
 *  qmainwindowlayout.cpp:3121-3127）：
 *  - 落点区在 allowedAreas 内 ⇒ plug 成功归位——**换位停靠不问
 *    floatable**（Qt 的 plug 调用在 isFloatable 判定之前，
 *    qtoolbar.cpp:219）；
 *  - 落点区**不被允许**或落点在中央带（Qt 无 gap 路径）⇒ plug 失败 ⇒
 *    按 floatable 收口（qtoolbar.cpp:220-227）：真=保持浮动（restore，
 *    非法落点不吞，浮出态保留给用户再拖）；假=revert 回**原停靠位**
 *    （qmainwindowlayout.cpp:2457-2470 layoutState=savedState 后重
 *    plug——X 以「回宿主重排」承载：登记区未被落点改写，重排即回原
 *    位）。起拖即浮的栏 revert 无位可回（Qt savedState 停靠布局无该
 *    栏 ⇒ revert 早退，:2457-2463）⇒ 同保持浮动。
 *  非 XMainWindow 宿主保留旧「释放点在宿主内即归位」口径；宿主外释放
 *  即 plug 失败，同上按 floatable 收口（[TOOLBARFLOAT 2026-12-10] 起：
 *  旧口径「floatable=false 即便拖出也从未顶层化、无需归位」随移动帧
 *  拒绝的删除一并作废——浮出后必须收口，不得悬浮无主）。
 */
static bool xtb_handleDragRelease(XToolBar* bar, XEvent* event)
{
    XWidget* host;
    XMouseEvent* me;
    XPoint g;
    XPoint local;
    XRect r;
    if (!bar || !event) return false;
    if (XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_RELEASE)
        return false;
    if (!bar->m_dragging) return false;
    host = bar->m_dragHost;
    /* 顶层态 + 有宿主：按落点分区决定归位/弹回。 */
    if (host && XWidget_isWindow((XWidget*)bar)) {
        me = (XMouseEvent*)event;
        {
            XPoint pos = XMouseEvent_position(me);
            g = xtb_pointerGlobal(bar, me, &pos);
        }
#if XMAINWINDOW_ON
        /* qobject_cast 语义判宿主（XObject_isA_class）：派生主窗走
         * plug 分支（落点分区 + allowedAreas 校验），不落「矩形内即
         * 归位」旧路（Qt endDrag isFloatable 分支同语义）。 */
        if (XObject_isA_class((XObject*)host, XMainWindow_class_init())) {
            /* plug 成功 ⇒ 归位（落点合法区，换位/原位停靠都不问
             * floatable——Qt 的 plug 调用在 isFloatable 判定之前，
             * qtoolbar.cpp:219）。 */
            if (XMainWindow_plugToolBarAt((XMainWindow*)host,
                                          (XWidget*)bar, &g)) {
                xtb_cancelDrag(bar);
                XEvent_accept(event);
                return true;
            }
            /* plug 失败（中央带无落点/落点区不被 allowedAreas 允许）⇒
             * 按 floatable 收口（Qt qtoolbar.cpp:220-227）：floatable=true
             * 保持浮动、不吞落点（restore 分支，既有口径）；floatable=false
             * revert 回原停靠位——但起拖即浮的栏无位可回（Qt savedState
             * 停靠布局无该栏 ⇒ revert 早退，qmainwindowlayout.cpp:
             * 2457-2463）⇒ 同保持浮动（m_dragWasFloating 排除）。 */
            if (!bar->m_floatable && !bar->m_dragWasFloating) {
                xtb_revertToHost(bar, host);
                xtb_cancelDrag(bar);
                XEvent_accept(event);
                return true;
            }
        } else
#endif
        {
            local = XWidget_mapFromGlobal(host, &g);
            r = XWidget_rect(host);
            if (local.x >= 0 && local.x < r.width &&
                local.y >= 0 && local.y < r.height) {
                /* 归位：换父回宿主（isWindow→false，换父事件发
                 * topLevelChanged(false)），交主窗重排。 */
                XWidget_setParent((XWidget*)bar, host,
                                  (XWidgetFlags)XWindowType_Widget);
                XWidget_show((XWidget*)bar);
                if (XObject_isA_class((XObject*)host,
                                      XMainWindow_class_init()))
                    XMainWindow_updateDockLayout((XMainWindow*)host);
            } else if (!bar->m_floatable && !bar->m_dragWasFloating) {
                /* 非 XMainWindow 宿主 + 释放点在宿主外 = plug 失败：
                 * floatable=false 不得悬浮无主，revert 回宿主（Qt
                 * qtoolbar.cpp:225-227；起拖即浮同上排除）。 */
                xtb_revertToHost(bar, host);
            }
        }
    }
    xtb_cancelDrag(bar);
    XEvent_accept(event);
    return true;
}

/* ==================== 事件处理 ==================== */

static void VX_toolBar_resizeEvent(XWidget* self, XEvent* event)
{
    (void)event;
    xtb_relayout((XToolBar*)self);
}

/* 鼠标三槽（B8 拖动体系）：先跑拖动状态机，未认领的事件交回父类默认
 * 处理（XWidget_ignoreEvent_default——按钮子控件各自处理自己的点击）。
 * 对标 QToolBar::event 的 MouseButtonPress/Move/Release 转发 d->mouse*Event
 * （qtoolbar.cpp:1046/1066），未命中把手时返回 false。 */
static void VX_toolBar_mousePressEvent(XWidget* self, XEvent* event)
{
    if (xtb_handleDragPress((XToolBar*)self, event)) return;
    XClass_Parent(XWidget, EXWidget_MousePressEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

static void VX_toolBar_mouseMoveEvent(XWidget* self, XEvent* event)
{
    if (xtb_handleDragMove((XToolBar*)self, event)) return;
    XClass_Parent(XWidget, EXWidget_MouseMoveEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

static void VX_toolBar_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    if (xtb_handleDragRelease((XToolBar*)self, event)) return;
    XClass_Parent(XWidget, EXWidget_MouseReleaseEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/**
 * @brief      控件事件入口：换父时同步浮动态（发 topLevelChanged）。
 * @details    对标 Qt：工具栏在「停靠区 ↔ 独立顶层」之间切换时发
 *             topLevelChanged（qtoolbar.cpp:126-142
 *             `QToolBarPrivate::setWindowState`：`if (floating !=
 *             wasFloating) emit q->topLevelChanged(floating);`）。浮动态口径
 *             = isWindow()；本框架的换父路径有两条：主窗口挂载/摘挂
 *             （XMainWindow_addToolBar/removeToolBar）与 B8 拖出/归位
 *             （XWidget_setParent）。两者都在换父事件里经
 *             xtb_syncFloatingState 同步并发一次信号，无重复发射。
 */
static bool VX_toolBar_event(XWidget* self, XEvent* event)
{
    bool result;
    XEventType type;
    if (!self || !event) return false;
    type = XEvent_type(event);
    if (type == XEVENT_TYPE_PARENT_CHANGE) {
        /* [FIX-UAF 2026-12-05] 任意 parent 变化都重挂宿主销毁监听：
         * 原监听只在 setDockHost（主窗 addToolBar）建立，工具栏被
         * parent 到普通容器时无监听 ⇒ 浮出拖动中容器析构后 m_dragHost
         * 悬垂。父非空即换挂到新父；浮出（parent==NULL）**保留**对原
         * 宿主的监听——拖动窗口期正是要靠它摘链的时刻。 */
        {
            XToolBar* bar = (XToolBar*)self;
            XWidget* newParent = XWidget_parentWidget(self);
            if (newParent) {
                /* [FIX-UAF 复核 2026-12-05] 拖动中程序化换父：m_dragHost
                 * 是「当前宿主」快照，必须跟随现父——下面 setDockHost 会
                 * 把 destroyed 监听从旧父 A 摘到新父 B，若 m_dragHost 仍
                 * 快照 A，A 之后析构无人摘链 ⇒ move/release 解引用已释放
                 * 的 A（残余 UAF）。Qt endDrag 每次按 parentWidget() 现取
                 * 宿主、不缓存裸指针（qtoolbar.cpp:213-216），此处同义。 */
                if (bar->m_dragging)
                    bar->m_dragHost = newParent;
                if (XToolBar_dockHost(bar) != newParent)
                    XToolBar_setDockHost(bar, newParent);
            }
        }
        xtb_syncFloatingState((XToolBar*)self);
        /* 把手空间随宿主重算（xtb_handleExtent 的父控件判定）：挂到
         * 主窗 ⇒ movable 且挂主窗才有把手空间；浮动/换到普通父 ⇒ 收缩
         * 为 0，条目起点与 sizeHint 主轴长度同步重排。对标 Qt
         * QToolBarLayout::movable() 的 QMainWindow 父判定
         * （qtoolbarlayout.cpp:212-219）——浮动态把手空间为 0。 */
        xtb_refreshSizeHint((XToolBar*)self);
        xtb_relayout((XToolBar*)self);
    }
    /* 调用父类 Event 槽（VXWidget_event），避免经对象虚表再次进入
     * VX_toolBar_event 造成递归。 */
    result = XClass_Parent(XWidget, EXObject_Event,
                           bool(*)(XObject*, XEvent*))((XObject*)self, event);
    return result;
}

static void VX_toolBar_paintEvent(XWidget* self, XEvent* event)
{
    XToolBar* bar = (XToolBar*)self;
    XPainter painter;
    XImage* image;
    XPoint offset;
    XRect line;
    uint32_t mid;
    int w;
    int h;
    if (!bar || !event) return;
    w = XWidget_width(self);
    h = XWidget_height(self);
    image = XWidget_paintImage(self);
    if (!image) return;
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, image)) {
        XPainter_deinit(&painter);
        return;
    }
    offset = XWidget_paintOffset(self);
    if (offset.x != 0 || offset.y != 0)
        XPainter_translate(&painter, (float)offset.x, (float)offset.y);
#if XPALETTE_ON
    {
        XPalette palette = XWidget_palette(self);
        XColor c = XPalette_color(&palette,
                                   XPaletteColorGroup_Current,
                                   XPaletteColorRole_Mid);
        mid = XColor_rgba(&c);
    }
#else
    mid = 0xFF808080u;
#endif /* XPALETTE_ON */
#if XSTYLE_ON
    if (XWidget_style((const XWidget*)self) != NULL) {
        /* Fusion/公共风格接管：工具栏面板走 PE_PanelToolBar。 */
        XStyle* style = XWidget_style((const XWidget*)self);
        XStyleOption opt;
        XStyleOption_init(&opt, XStylePE_PanelToolBar);
        {
            XRect pr;
            XRect_init(&pr, 0, 0, w, h);
            opt.m_rect = pr;
        }
        opt.m_state = XWidget_isEnabled(self) ? XStyleState_Enabled : 0;
#if XPALETTE_ON
        opt.m_palette = XWidget_palette(self);
#endif
        XStyle_drawPrimitive_base(style, XStylePE_PanelToolBar, &opt, &painter,
                             self);
        XPainter_deinit(&painter);
        return;
    }
#endif /* XSTYLE_ON */
    XRect_init(&line, 0, h - 1, w, 1);
    XPainter_fillRect(&painter, &line, mid);
    XPainter_deinit(&painter);
}

/* P2-44/45：XToolBar_setTitle / XToolBar_title 的本体与过渡别名宏均已删除
 * ——两者都是纯转发（XWidget_setWindowTitle_2 / XWidget_windowTitle），Qt 侧
 * QToolBar 也没有自己的 setTitle/title（工具栏标题就是 windowTitle）。
 * 原 3 处调用点已全部迁移到基类等价口：
 * Src/XGui/Widget/XMainWindow.c（setTitle → XWidget_setWindowTitle_2，
 * 保留 (utf8) ? (utf8) : "" 空指针三态）、
 * Test/XGuiDemo/xgui_demo_apitest_menus.c（set + read 两句 →
 * XWidget_setWindowTitle_2 / XString_toUtf8(XWidget_windowTitle(...))）。 */

/* ==================== 生命周期与虚表 ==================== */

static void VX_toolBar_deinit(XToolBar* self)
{
    int64_t i;
    int64_t n;
    if (!self) return;
    /* [B8] 拖动中被销毁：先释放抓取，避免全局鼠标靶悬挂（同
     * XDockWidget setFloating 首行的 endDrag 收口纪律）。 */
    if (self->m_dragging) {
        self->m_dragging = false;
        self->m_dragHost = NULL;
        XWidget_releaseMouse((XWidget*)self);
    }
    if (self->m_actions) {
        n = XVector_size_base((const XContainer*)self->m_actions);
        for (i = 0; i < n; ++i) {
            XAction** item =
                (XAction**)XVector_at_base(self->m_actions, i);
            /* 先断开属性变化监听（借用动作在析构后继续存活），并归还
             * 本栏的关联登记（等价 QWidget 析构的 associatedObjects
             * 摘除，qwidget.cpp:1473-1478）。 */
            if (item && *item) {
                xtb_untrackChanged(self, *item);
                XAction_removeAssociatedObject(*item);
            }
            /* 仅销毁工具栏自建动作（QObject 父=本栏）；外部注入的借用
             * 动作归调用方/其父对象，析构只摘除不释放——防悬垂/双重
             * 释放（复扫 R-19，比照 XMenuBar 借用语义）。显式删除时
             * 动作会自摘出本栏 XObject 子列表，后续基类级联不重删。 */
            if (item && *item && xtb_ownsAction(self, *item))
                XClassDelete(*item);
        }
        XClassDelete(self->m_actions);
        self->m_actions = NULL;
    }
    if (self->m_buttons) {
        XClassDelete(self->m_buttons);
        self->m_buttons = NULL;
    }
    if (self->m_bridges) {
        n = XVector_size_base((const XContainer*)self->m_bridges);
        for (i = 0; i < n; ++i) {
            XTBBridge** b =
                (XTBBridge**)XVector_at_base(self->m_bridges, i);
            if (b && *b)
                XClassDelete((XClass*)*b);
        }
        XClassDelete(self->m_bridges);
        self->m_bridges = NULL;
    }
    if (self->m_widgets) {
        /* 附加控件归调用方，仅释放容器。 */
        XClassDelete(self->m_widgets);
        self->m_widgets = NULL;
    }
    if (self->m_dockHost) {
        /* 析构时摘除宿主销毁监听（XToolBar_setDockHost 建立的回链；
         * XDockWidget deinit 同款，XDockWidget.c:1495-1501）。 */
        XObject_disconnect((XObject*)self->m_dockHost,
                           XSignal(XObject_destroyed_signal),
                           (XObject*)self, xtb_hostDestroyedSlot);
    }
    self->m_dockHost = NULL;
    if (self->m_toggleAction) {
        XClassDelete(self->m_toggleAction);
        self->m_toggleAction = NULL;
    }
    XClass_Deinit_Parent(XWidget, (XWidget*)self);
}

/** @brief 显示事件：同步开关动作选中态并发射 visibilityChanged(true)。
 *  对标 Qt 6.8 qtoolbar.cpp QToolBar::event 的 Show 分支：
 *  d->toggleViewAction->setChecked(true)。 */
static void VX_toolBar_showEvent(XWidget* self, XEvent* event)
{
    if (self) {
        if (((XToolBar*)self)->m_toggleAction)
            XAction_setChecked(((XToolBar*)self)->m_toggleAction, true);
        xtb_emitBool((XToolBar*)self,
                     (size_t)XToolBar_visibilityChanged_signal, true);
    }
    XClass_Parent(XWidget, EXWidget_ShowEvent,
                  void(*)(XWidget*, XEvent*))(self, event);
}

/** @brief 隐藏事件：同步开关动作选中态并发射 visibilityChanged(false)。
 *  对标 Qt 6.8 qtoolbar.cpp QToolBar::event 的 Hide 分支：
 *  d->toggleViewAction->setChecked(false)。 */
static void VX_toolBar_hideEvent(XWidget* self, XEvent* event)
{
    if (self) {
        if (((XToolBar*)self)->m_toggleAction)
            XAction_setChecked(((XToolBar*)self)->m_toggleAction, false);
        xtb_emitBool((XToolBar*)self,
                     (size_t)XToolBar_visibilityChanged_signal, false);
    }
    XClass_Parent(XWidget, EXWidget_HideEvent,
                  void(*)(XWidget*, XEvent*))(self, event);
}

XVtable* XToolBar_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XToolBar)
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ResizeEvent, VX_toolBar_resizeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_Event, VX_toolBar_event);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent,
                             VX_toolBar_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent,
                             VX_toolBar_mouseMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent,
                             VX_toolBar_mouseReleaseEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VX_toolBar_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ShowEvent, VX_toolBar_showEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_HideEvent, VX_toolBar_hideEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VX_toolBar_deinit);
    return XVTABLE_DEFAULT;
}

void XToolBar_init(XToolBar* self, XWidget* parent, XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XWidget_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XToolBar);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    self->m_actions = XVector_Create(XAction*);
    self->m_buttons = XVector_Create(XToolButton*);
    self->m_bridges = XVector_Create(XTBBridge*);
    self->m_widgets = XVector_Create(XWidget*);
    self->m_movable = true;
    self->m_floatable = true;
    /* [B8 拖动状态显式清零] XMemset 已置零，此处逐字段点名（MSVC /RTC1
     * 纪律：交给框架的结构体逐字段明确初值，不依赖历史布局）。 */
    self->m_dragHost = NULL;
    XPoint_init(&self->m_dragPressPos, 0, 0);
    XPoint_init(&self->m_dragPressGlobal, 0, 0);
    XPoint_init(&self->m_dragOriginGlobal, 0, 0);
    self->m_dragging = false;
    self->m_dragUnused = 0u;
    /* [TOOLBARFLOAT 2026-12-10] 起拖态快照位（MSVC /RTC1 纪律逐字段点名；
     * 按下时在 xtb_handleDragPress 重快照）。 */
    self->m_dragWasFloating = 0u;
    self->m_dragFloatUnused = 0u;
    /* [Qt6.8 对齐 2026-11-28] 登记宿主回链初值 NULL（MSVC /RTC1 纪律：
     * 逐字段点名，不依赖 XMemset）；addToolBar 登记时经
     * XToolBar_setDockHost 建立。
     * [FIX-UAF 2026-12-05] 构造即带 parent 时**立即**建链：工具栏可被
     * parent 到任意普通容器（非 XMainWindow，如 demo xgui_window_demo.c:
     * 7119 的 mbPage），这类路径从不调 setDockHost；浮出拖动后父容器
     * 析构须经 destroyed 摘 m_dragHost/m_dockHost，否则 move/release
     * 解引用已释放宿主（UAF）。之后的换父由 VX_toolBar_event 的
     * PARENT_CHANGE 分支重挂，覆盖任意 parent 变化。 */
    self->m_dockHost = NULL;
    /* 取 XWidget_init 生效后的真实父（非控件父已被其按无父处理），
     * 避免对非控件对象误建 destroyed 监听。 */
    {
        XWidget* initParent = XWidget_parentWidget((XWidget*)self);
        if (initParent)
            XToolBar_setDockHost(self, initParent);
    }
    /* [Qt6.8 对齐 2026-11-22] explicitIconSize 构造为 false（对标
     * QToolBarPrivate 默认值；构造取样式度量不算显式设置）。
     * explicitToolButtonStyle 同理（qtoolbar_p.h:37/53）。 */
    self->m_explicitIconSize = 0u;
    self->m_explicitToolButtonStyle = 0u;
    self->m_iconFlagsUnused = 0u;
    self->m_orientation = 1;
    self->m_allowedAreas = (int)XToolBarArea_Left |
                           (int)XToolBarArea_Right |
                           (int)XToolBarArea_Top |
                           (int)XToolBarArea_Bottom;
    /* 缺省图标尺寸 = 样式度量 PM_ToolBarIconSize（对标 Qt
     * QToolBarPrivate::init，qtoolbar.cpp:65-66：
     *   `int e = style->pixelMetric(QStyle::PM_ToolBarIconSize, nullptr, q);
     *    iconSize = QSize(e, e);`
     * 样式无该度量（度量返回 <= 0）时回落 24——Qt 公共风格缺省亦为 24
     * （qcommonstyle.cpp:4797-4802 `ret = dpiScaled(24)`；P3-29：旧值 16
     * 与 Qt 不符）。 */
#if XSTYLE_ON
    {
        int metric = XStyle_pixelMetric_base(XWidget_style((XWidget*)self),
                                             XStylePM_ToolBarIconSize, NULL);
        if (metric <= 0) metric = 24;
        self->m_iconWidth = (uint16_t)metric;
        self->m_iconHeight = (uint16_t)metric;
    }
#else
    self->m_iconWidth = 24;
    self->m_iconHeight = 24;
#endif /* XSTYLE_ON */
    /* 对标 QToolBarPrivate 缺省 `toolButtonStyle(Qt::ToolButtonIconOnly)`
     * （qtoolbar_p.h:39）；本机 Qt 6.8 探针 toolButtonStyle()==0。旧实现
     * 置 TextOnly 与 Qt 相反（gaps 201）。 */
    self->m_buttonStyle = (int)XToolButtonStyle_IconOnly;
    /* 浮动基准位：浮动口径 = isWindow()（qtoolbar.cpp:599-602），换父
     * 前后据此判定「停靠状态」是否变化（topLevelChanged 发射点）。 */
    self->m_lastFloating = XWidget_isWindow((XWidget*)self) ? 1u : 0u;
    XWidget_resize(self, 200, 30);
    xtb_refreshSizeHint(self);
    /* [minimumSizeHint 补齐 2026-10-27 框架对齐] Qt 同类控件的
     * minimumSizeHint 不低于其 sizeHint（对标 Qt 6.8.3 各控件
     * minimumSizeHint 实现）：补齐后布局竖排收缩有真实下界，
     * 此前 min=0 控件可被压塌至不可见。 */
}

XToolBar* XToolBar_create_ex(XMemoryType memory, XWidget* parent,
                             XWidgetFlags flags)
{
    XToolBar* self = (XToolBar*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XToolBar_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 属性 ==================== */

void XToolBar_setMovable(XToolBar* self, bool movable)
{
    if (!self || self->m_movable == movable) return;
    self->m_movable = movable;
    /* 对标 QToolBar::setMovable 的 `d->layout->invalidate()`（qtoolbar.cpp:
     * 560-561）：把手空间（xtb_handleExtent）随 movable 开合——sizeHint
     * 主轴长度与条目起点/实几何随之重算（Qt 的 invalidate 让下一次布局
     * 通行重算，X 直接同步重排），再发 movableChanged。 */
    xtb_refreshSizeHint(self);
    xtb_relayout(self);
    xtb_emitVoid(self, (size_t)XToolBar_movableChanged_signal, movable);
}

bool XToolBar_isMovable(const XToolBar* self)
{
    return self ? self->m_movable : false;
}

void XToolBar_setFloatable(XToolBar* self, bool floatable)
{
    if (!self) return;
    self->m_floatable = floatable;
}

bool XToolBar_isFloatable(const XToolBar* self)
{
    return self ? self->m_floatable : false;
}

void XToolBar_setOrientation(XToolBar* self, int orientation)
{
    if (!self || self->m_orientation == orientation) return;
    self->m_orientation = orientation;
    xtb_relayout(self);
    xtb_emitVoid(self, (size_t)XToolBar_orientationChanged_signal,
                 orientation);
}

void XToolBar_setDockHost(XToolBar* self, XWidget* host)
{
    if (!self) return;
    /* QPointer 防悬垂纪律（XDockWidget_setHost 同款，XDockWidget.c:
     * 2036-2048）：换宿主先断旧链；新宿主挂 destroyed 监听——宿主析构
     * 时 xtb_hostDestroyedSlot 自动把 m_dockHost 摘成 NULL（浮动工具栏
     * 已脱离宿主控件树，必须显式摘链）。 */
    if (self->m_dockHost) {
        XObject_disconnect((XObject*)self->m_dockHost,
                           XSignal(XObject_destroyed_signal),
                           (XObject*)self, xtb_hostDestroyedSlot);
    }
    self->m_dockHost = host;
    if (host) {
        XObject_connect((XObject*)host,
                        XSignal(XObject_destroyed_signal),
                        (XObject*)self, xtb_hostDestroyedSlot,
                        XConnectionType_Direct);
    }
}

XWidget* XToolBar_dockHost(const XToolBar* self)
{
    return self ? self->m_dockHost : NULL;
}

int XToolBar_orientation(const XToolBar* self)
{
    return self ? self->m_orientation : 1;
}

void XToolBar_setAllowedAreas(XToolBar* self, int areas)
{
    /* 对标 QToolBar::setAllowedAreas（qtoolbar.cpp:618-624）：
     *   `areas &= Qt::ToolBarArea_Mask;`
     *   `if (areas == d->allowedAreas) return;`
     *   `d->allowedAreas = areas; emit allowedAreasChanged(d->allowedAreas);`
     * ——越界位在比较前裁掉，存储与信号载荷都是裁剪后的值
     * （Qt::ToolBarArea_Mask = 0xf，qnamespace.h:1220）。 */
    areas &= (int)XToolBarArea_Mask;
    if (!self || self->m_allowedAreas == areas) return;
    self->m_allowedAreas = areas;
    xtb_emitVoid(self, (size_t)XToolBar_allowedAreasChanged_signal, areas);
}

int XToolBar_allowedAreas(const XToolBar* self)
{
    return self ? self->m_allowedAreas : 0;
}

bool XToolBar_isAreaAllowed(const XToolBar* self, int area)
{
    /* 对标 qtoolbar.h 内联实现 `return (allowedAreas() & area) == area;`
       ——传入多位掩码时要求**全部位**都在允许集内（旧实现按 `!= 0`
       判定，只要命中一位就放行，与 Qt 不符）。 */
    if (!self) return false;
    return (self->m_allowedAreas & area) == area;
}

bool XToolBar_isFloating(const XToolBar* self)
{
    /* 对标 QToolBar::isFloating（qtoolbar.cpp:599-602）：
     *   `bool QToolBar::isFloating() const { return isWindow(); }`
     * ——浮动不是独立存储位，而是当前是否为顶层窗口（本机 Qt 6.8 探针：
     * 无父工具栏 isFloating()==isWindow()==true）。旧实现为恒 false 的
     * 存储位（gaps 203）。 */
    return self ? XWidget_isWindow((const XWidget*)self) : false;
}

void XToolBar_setIconSize(XToolBar* self, int size)
{
    XToolBar_setIconSize_2(self, size, size);
}

/**
 * @brief      解析 setIconSize 的最终尺寸（对标 qtoolbar.cpp:678-699）。
 * @details    Qt 的优先序：合法 QSize 原样 → 主窗口 iconSize
 *             （`mw->iconSize()`，仅当工具栏挂在主窗下）→ 样式度量
 *             PM_ToolBarIconSize → 24（Qt 公共风格缺省）。有效性判据与
 *             QSize::isValid 同边界（qsize.h:127-128，`wd >= 0 &&
 *             ht >= 0`）：**0×0（含任一轴为 0）合法并被原样采纳**，
 *             只有**负轴**才走回退链〔2026-12-10 订正：旧实现把
 *             「任一轴 <= 0」都当无效，0×0 被误回退成样式缺省 24，
 *             与 Qt 不符〕。
 * @param self 目标工具栏借用指针（调用点已保证非 NULL）。
 * @param width 入参宽（可能无效）。
 * @param height 入参高（可能无效）。
 * @param outWidth 输出最终宽；不得为 NULL。
 * @param outHeight 输出最终高；不得为 NULL。
 * @return 无返回值。
 */
static void xtb_resolveIconSize(const XToolBar* self, int width, int height,
                                int* outWidth, int* outHeight)
{
    int metric = 24;
    if (!outWidth || !outHeight) return;
    if (width >= 0 && height >= 0) {
        *outWidth = width;
        *outHeight = height;
        return;
    }
#if XMAINWINDOW_ON
    /* 对标 qtoolbar.cpp:682-694：父对象是 QMainWindow 时取主窗 iconSize。
     * （Qt 还要求工具栏在该主窗布局里；X 以「直接父控件是主窗」为等价
     * 判据——挂载即换父，未挂载的工具不会命中。） */
    if (self) {
        XWidget* parent = XWidget_parentWidget((const XWidget*)self);
        /* qobject_cast 语义判主窗（XObject_isA_class）：派生主窗同样
         * 提供 iconSize 继承（Qt qobject_cast<QMainWindow*> 同语义）。 */
        if (parent &&
            XObject_isA_class((XObject*)parent, XMainWindow_class_init())) {
            XSize mwSize = XMainWindow_iconSize_2((const XMainWindow*)parent);
            /* Qt 的循环按 `!sz.isValid()` 继续（qtoolbar.cpp:690-693）：
             * 主窗值有效（含 0×0，QSize::isValid 是 >=0）即采纳。 */
            if (mwSize.width >= 0 && mwSize.height >= 0) {
                *outWidth = mwSize.width;
                *outHeight = mwSize.height;
                return;
            }
        }
    }
#endif
#if XSTYLE_ON
    /* 对标 qtoolbar.cpp:696-699：`style()->pixelMetric(PM_ToolBarIconSize)`。 */
    metric = XStyle_pixelMetric_base(XWidget_style((XWidget*)self),
                                     XStylePM_ToolBarIconSize, NULL);
#endif
    if (metric <= 0) metric = 24; /* QCommonStyle 缺省 24（qcommonstyle.cpp:
                                    4797-4802）。 */
    *outWidth = metric;
    *outHeight = metric;
}

void XToolBar_setIconSize_2(XToolBar* self, int width, int height)
{
    int resolvedWidth = 0;
    int resolvedHeight = 0;
    bool valid;
    bool changed;
    if (!self) return;
    /* 对标 qtoolbar.cpp:679-699：无效尺寸（负轴，QSize::isValid 是
     * >=0，qsize.h:127-128）先回退（主窗 iconSize → 样式度量），
     * 而不是像旧实现那样静默忽略；0×0 合法、原样采纳。 */
    valid = (width >= 0 && height >= 0);
    xtb_resolveIconSize(self, width, height, &resolvedWidth, &resolvedHeight);
    changed = ((int)self->m_iconWidth != resolvedWidth ||
               (int)self->m_iconHeight != resolvedHeight);
    /* 对标 qtoolbar.cpp:712 `d->explicitIconSize = iconSize.isValid();`
     * ——按**入参**置位（与回退结果无关）；无效调用会清掉显式位。 */
    self->m_explicitIconSize = valid ? 1u : 0u;
    if (!changed) return;
    self->m_iconWidth = (uint16_t)resolvedWidth;
    self->m_iconHeight = (uint16_t)resolvedHeight;
    /* 对标 qtoolbar.cpp:705 `setMinimumSize(0, 0);`：尺寸变化时解除旧尺寸
     * 下的最小尺寸约束（Qt 在改 iconSize 时显式归零）。 */
    XWidget_setMinimumSize((XWidget*)self, 0, 0);
    /* P3-30：尺寸逐按钮下发（对标 QToolBar::setIconSize —— 布局把
     * iconSize 传给每个 QToolButton 的图标区）。 */
    if (self->m_buttons) {
        int64_t i;
        int64_t n = XVector_size_base((const XContainer*)self->m_buttons);
        for (i = 0; i < n; ++i) {
            XToolButton** btn =
                (XToolButton**)XVector_at_base(self->m_buttons, i);
            if (btn && *btn) {
                XSize isz;
                XSize_init(&isz, resolvedWidth, resolvedHeight);
                XAbstractButton_setIconSize((XAbstractButton*)*btn, &isz);
            }
        }
    }
    /* iconSize 真消费：按钮内在尺寸（sizeHint）随图标尺寸变化 ⇒ 重排
     * 后条目主轴长度随之变化（对标 Qt QToolBarLayout::layoutActions 按
     * item sizeHint 定行高与条目几何，qtoolbarlayout.cpp:460/463/508）。 */
    xtb_refreshSizeHint(self);
    xtb_relayout(self);
    if (self && ((XObject*)self)->m_signalSlot) {
        XVarList* args = XVarList_Create(XVar(int, resolvedWidth),
                                         XVar(int, resolvedHeight));
        if (args) {
            XObject_emitSignal((XObject*)self,
                               XSignal(XToolBar_iconSizeChanged_signal),
                               args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
        }
    }
}

void XToolBar_applyParentIconSize(XToolBar* self, XSize size)
{
    if (!self) return;
    /* 对标 qtoolbar.cpp:88-96 `_q_updateIconSize`：仅未显式设置图标尺寸
     * 的工具栏接受主窗口回填。 */
    if (self->m_explicitIconSize) return;
    XToolBar_setIconSize_2(self, size.width, size.height);
    /* Qt 在内部回填后把 explicitIconSize 复位 false（qtoolbar.cpp:94）；
     * setIconSize_2 按入参有效性会置 true，此处复位。 */
    self->m_explicitIconSize = 0u;
}

int XToolBar_iconSize(const XToolBar* self)
{
    return self ? self->m_iconWidth : 24;
}

void XToolBar_iconSize_2(const XToolBar* self, int* width, int* height)
{
    /* 缺省口径与 XToolBar_iconSize 一致（24×24 = Qt PM_ToolBarIconSize
     * 缺省，qcommonstyle.cpp:4797-4802）：Qt 的 iconSize() 恒返回一组合法
     * QSize（缺省取样式 PM_ToolBarIconSize，qtoolbar.cpp:675-676），NULL
     * 查询不回落 (0,0)。 */
    if (width) *width = self ? (int)self->m_iconWidth : 24;
    if (height) *height = self ? (int)self->m_iconHeight : 24;
}

void XToolBar_setToolButtonStyle(XToolBar* self, int style)
{
    int64_t i;
    int64_t n;
    if (!self) return;
    /* 对标 qtoolbar.cpp:730：setToolButtonStyle 一律记显式位（同值也记，
     * explicit 判定在早退之前）。 */
    self->m_explicitToolButtonStyle = 1u;
    if (self->m_buttonStyle == style) return;
    self->m_buttonStyle = style;
    /* 同步既有按钮（对标 QToolBar::setToolButtonStyle 更新全部按钮）。 */
    if (self->m_buttons) {
        n = XVector_size_base((const XContainer*)self->m_buttons);
        for (i = 0; i < n; ++i) {
            XToolButton** btn =
                (XToolButton**)XVector_at_base(self->m_buttons, i);
            if (btn && *btn)
                XToolButton_setToolButtonStyle(*btn,
                    (XToolButtonStyle)style);
        }
    }
    xtb_emitVoid(self, (size_t)XToolBar_toolButtonStyleChanged_signal,
                 style);
}

int XToolBar_toolButtonStyle(const XToolBar* self)
{
    return self ? self->m_buttonStyle : 0;
}

void XToolBar_applyParentToolButtonStyle(XToolBar* self, int style)
{
    if (!self) return;
    /* 对标 qtoolbar.cpp:98-105 `_q_updateToolButtonStyle`：仅未显式设置
     * 按钮风格的工具栏接受主窗口回填。 */
    if (self->m_explicitToolButtonStyle) return;
    XToolBar_setToolButtonStyle(self, style);
    /* Qt 在内部回填后把 explicitToolButtonStyle 复位 false
     * （qtoolbar.cpp:103）。 */
    self->m_explicitToolButtonStyle = 0u;
}

/* ==================== 动作与控件管理 ==================== */

/** @brief 动作属性变化 → 重排（Qt QToolBar::actionEvent 的
 *         QEvent::ActionChanged 分支，qtoolbar.cpp:889-891：
 *         `d->layout->invalidate();`）。
 *  @note  条目显隐的唯一开关是动作 setVisible（XAction_setVisible 会发
 *         changed，XAction.c:465-484）⇒ 空条目收拢/复显经此联动。 */
static void xtb_actionChangedSlot(XObject* receiver, XVarList* args)
{
    XToolBar* bar = (XToolBar*)receiver;
    (void)args;
    if (!bar)
        return;
    xtb_relayout(bar);
    XWidget_update((XWidget*)bar);
}

/** @brief 登记动作属性变化监听（与 xtb_untrackChanged 成对；比照
 *         XMenuBar 的 xmb_trackChanged/xmb_untrackChanged）。 */
static void xtb_trackChanged(XToolBar* self, XAction* action)
{
    if (!self || !action)
        return;
    XObject_connect((XObject*)action, XSignal(XAction_changed_signal),
                      (XObject*)self, xtb_actionChangedSlot,
                      XConnectionType_Direct);
}

/** @brief 断开动作属性变化监听（removeAction/clear/析构路径）。 */
static void xtb_untrackChanged(XToolBar* self, XAction* action)
{
    if (!self || !action)
        return;
    (void)XObject_disconnect((XObject*)action,
                             XSignal(XAction_changed_signal),
                             (XObject*)self, xtb_actionChangedSlot);
}

/** @brief 查询动作是否为工具栏自建所有（复扫 R-19）。
 *  对标 Qt 父子所有权：本类创建的动作以工具栏为 QObject 父对象
 *  （addAction_2/addSeparator/insertSeparator/insertWidget 占位），
 * addAction(XAction*) 注入的外部动作不改父对象、仅为借用——比照
 *  XMenuBar 的 m_actionOwned 语义，借用动作在 removeAction/clear/
 *  析构只摘除、不释放（此前无条件 XClassDelete 产生悬垂/
 *  双重释放可达路径：调用方与父对象树仍各持一份所有权）。 */
static bool xtb_ownsAction(const XToolBar* self, const XAction* action)
{
    return self && action &&
           XObject_parent((XObject*)action) == (XObject*)self;
}

/** @brief 查找动作索引；未找到返回 -1。 */
static int xtb_findIndex(const XToolBar* self, XAction* action)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_actions || !action) return -1;
    n = XVector_size_base((const XContainer*)self->m_actions);
    for (i = 0; i < n; ++i) {
        XAction** item =
            (XAction**)XVector_at_base(self->m_actions, i);
        if (item && *item == action) return (int)i;
    }
    return -1;
}

/** @brief 在指定位置插入 (action, button, bridge, widget) 平行元组；
 *         index<0 或越界时追加。widget 非 NULL 时不创建按钮/桥
 *         （占位动作，对标 QToolBar::insertWidget）。 */
static void xtb_insertAt(XToolBar* self, int index, XAction* action,
                         XWidget* widget)
{
    XToolButton* button = NULL;
    XTBBridge* bridge = NULL;
    int64_t n;
    if (!self || !action || !self->m_actions || !self->m_buttons ||
        !self->m_bridges || !self->m_widgets)
        return;
        if (widget == NULL) {
            button = XToolButton_create(self, 0);
            if (button) {
                /* 工具栏按钮样式下发（对标 QToolBar 创建按钮时应用
                 * toolButtonStyle）：默认 IconOnly 且无图标会画成空框。 */
                XToolButton_setToolButtonStyle(button,
                    (XToolButtonStyle)self->m_buttonStyle);
                /* 图标尺寸下发（P3-29：对标 QToolBar 创建按钮时按
                 * iconSize() 初始化 QToolButton）。 */
                {
                    XSize isz;
                    XSize_init(&isz, (int)self->m_iconWidth,
                               (int)self->m_iconHeight);
                    XAbstractButton_setIconSize((XAbstractButton*)button,
                                                &isz);
                }
                /* P0-16 收尾：文本随动作镜像，不在此二次覆盖——
                 * QToolButton::setDefaultAction 的按钮文本来自
                 * action->iconText()（生成态回落 text 并做 "&&" 转义，
                 * qtoolbutton.cpp:913-931），XToolButton_setDefaultAction
                 * 已按同口径镜像（XToolButton.c toolbutton_mirrorFromAction）；
                 * 此前再用 action->text() 顶掉镜像值，动作 iconText 生效
                 * 的按钮文本会被改回全文。 */
                XToolButton_setDefaultAction(button, action);
            }
        bridge = xtb_bridgeCreate(self, action);
        if (bridge) {
            XObject_connect((XObject*)action,
                              XSignal(XAction_triggered_signal),
                              (XObject*)bridge, xtb_bridgeTriggeredSlot,
                              XConnectionType_Direct);
            XObject_connect((XObject*)action,
                              XSignal(XAction_hovered_signal),
                              (XObject*)bridge, xtb_bridgeHoveredSlot,
                              XConnectionType_Direct);
        }
    }
    n = XVector_size_base((const XContainer*)self->m_actions);
    if (index < 0 || index >= (int)n) {
        XVector_push_back_1_base(self->m_actions, &action);
        XVector_push_back_1_base(self->m_buttons, &button);
        XVector_push_back_1_base(self->m_bridges, &bridge);
        XVector_push_back_1_base(self->m_widgets, &widget);
    } else {
        XVector_Insert(self->m_actions, index, XAction*, action);
        XVector_Insert(self->m_buttons, index, XToolButton*, button);
        XVector_Insert(self->m_bridges, index, XTBBridge*, bridge);
        XVector_Insert(self->m_widgets, index, XWidget*, widget);
    }
    /* 关联登记（对标 QWidget::insertAction → addAssociatedWidget）：
     * 动作也可能归某个菜单所有、被本栏借用；XMenu_clear 的删除判据经
     * 该计数识别「仍有其它动作容器展示」而保留动作本体。 */
    XAction_addAssociatedObject(action);
    if (widget)
        XWidget_setParent(widget, (XWidget*)self, 0);
    /* 动作属性变化（含 setVisible）→ 重排（qtoolbar.cpp:889-891）。 */
    xtb_trackChanged(self, action);
    xtb_relayout(self);
}

void XToolBar_addAction(XToolBar* self, XAction* action)
{
    if (!self || !action) return;
    xtb_insertAt(self, -1, action, NULL);
}

/* ==================== 追加动作与控件管理 ==================== */

XAction* XToolBar_addAction_2(XToolBar* self, const char* utf8)
{
    XAction* action;
    if (!self) return NULL;
    /* 动作以工具栏为 QObject 父（复扫 R-19，对标 Qt addAction(text)
     * 的父子所有权）：所有权判定与析构/clear 的级联删除都以父对象
     * 关系为准；addAction(XAction*) 注入的外部动作则保持借用。 */
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                               (XObject*)self, NULL);
    if (!action) return NULL;
    XAction_setText_2(action, utf8 ? utf8 : "");
    XToolBar_addAction(self, action);
    return action;
}

XAction* XToolBar_addSeparator(XToolBar* self)
{
    XAction* action;
    if (!self) return NULL;
    /* 分隔动作由工具栏创建并以工具栏为 QObject 父（复扫 R-19）。 */
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                               (XObject*)self, NULL);
    if (!action) return NULL;
    XAction_setSeparator(action, true);
    XToolBar_addAction(self, action);
    return action;
}

XAction* XToolBar_insertSeparator(XToolBar* self, XAction* before)
{
    XAction* action;
    int index;
    if (!self) return NULL;
    /* 分隔动作由工具栏创建并以工具栏为 QObject 父（复扫 R-19）。 */
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                               (XObject*)self, NULL);
    if (!action) return NULL;
    XAction_setSeparator(action, true);
    index = xtb_findIndex(self, before);
    xtb_insertAt(self, index, action, NULL);
    return action;
}

XAction* XToolBar_addWidget(XToolBar* self, XWidget* widget)
{
    return XToolBar_insertWidget(self, NULL, widget);
}

XAction* XToolBar_insertWidget(XToolBar* self, XAction* before,
                               XWidget* widget)
{
    XAction* placeholder;
    int index;
    if (!self || !widget) return NULL;
    /* 占位动作由工具栏创建并以工具栏为 QObject 父（复扫 R-19）。
       返回该占位动作（对标 QToolBar::insertWidget 返回 QWidgetAction*，
       qtoolbar.cpp:811+）：调用方可用 XToolBar_widgetForAction 反查控件
       （普通动作反查得呈现按钮，见 widgetForAction 的 P0-84 口径）。 */
    placeholder = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                    (XObject*)self, NULL);
    if (!placeholder) return NULL;
    /* 占位动作缺省可见（XAction 构造 m_visible=true）⇒ 登记的条目非空，
     * 排布时控件按动作可见性显示（xtb_relayout 显隐同步）。此后条目
     * 显隐的唯一开关是动作 setVisible（qtoolbar.cpp:805-806 文档契约）。
     * 〔有界差异〕Qt 的 QWidgetAction::setDefaultWidget 还按控件的
     * 「显式隐藏位」初始化动作可见性（qwidgetaction.cpp:113
     * `setVisible(!widget->isExplicitlyHidden())`）——X 没有对应属性
     * 位（新建顶层控件就带 Hidden 位，与「用户显式 hide」不可分辨），
     * 故按可见登记；预隐藏控件的调用方可在 addWidget 后对返回动作
     * setVisible(false) 达成同一效果。 */
    index = xtb_findIndex(self, before);
    xtb_insertAt(self, index, placeholder, widget);
    return placeholder;
}

XWidget* XToolBar_widgetForAction(XToolBar* self, XAction* action)
{
    int64_t i;
    int64_t n;
    if (!self || !action || !self->m_actions)
        return NULL;
    n = XVector_size_base((const XContainer*)self->m_actions);
    for (i = 0; i < n; ++i) {
        XAction** item =
            (XAction**)XVector_at_base(self->m_actions, i);
        if (item && *item == action) {
            /* P0-84（对标 QToolBar::widgetForAction）：普通动作返回布局
             * 里呈现它的 QToolButton——X 的 m_buttons 与 m_actions 平行
             * 一一对应，命中即 1:1 返回；addWidget/insertWidget 登记的
             * 控件仍优先返回登记控件（Qt 返回 QWidgetAction 的缺省
             * widget）。返回**借用**指针：按钮归工具栏，调用方不得释放
             * （误删即破坏工具栏）。 */
            if (self->m_widgets &&
                i < (int64_t)XVector_size_base(
                        (const XContainer*)self->m_widgets)) {
                XWidget** w = (XWidget**)XVector_at_base(
                    (const XContainer*)self->m_widgets, i);
                if (w && *w) return *w;
            }
            if (self->m_buttons) {
                XToolButton** btn =
                    (XToolButton**)XVector_at_base(self->m_buttons, i);
                if (btn && *btn) return (XWidget*)*btn;
            }
            return NULL;
        }
    }
    return NULL;
}

void XToolBar_removeAction(XToolBar* self, XAction* action)
{
    int64_t i;
    int64_t n;
    if (!self || !action || !self->m_actions) return;
    n = XVector_size_base((const XContainer*)self->m_actions);
    for (i = 0; i < n; ++i) {
        XAction** item =
            (XAction**)XVector_at_base(self->m_actions, i);
        if (item && *item == action) {
            XToolButton** btn =
                (XToolButton**)XVector_at_base(self->m_buttons, i);
            XTBBridge** b =
                (XTBBridge**)XVector_at_base(self->m_bridges, i);
            /* 先断开属性变化监听（动作可能比工具栏活得久——借用动作
             * 归调用方；不断开则悬挂槽）。 */
            xtb_untrackChanged(self, action);
            /* 删除可能处于对象自身事件/信号发射帧，同步删 UAF，延迟
             * 回收（对标 Qt deleteLater 语义）；本函数仅运行期调用，
             * 析构路径（VX_toolBar_deinit）不经此处。 */
            if (btn && *btn) {
                /* 呈现按钮的 XWidget 动作列表也登记过本动作（对标
                 * Qt QToolButton::setDefaultAction → QWidget::addAction，
                 * qtoolbutton.cpp:923-924）。Qt 的 removeAction 同步销毁
                 * 按钮、随之 removeAll 该登记；X 用 deleteLater 延迟回收
                 * 按钮，必须在此同步 XWidget_removeAction 归还登记，否则
                 * 计数残留 ⇒ 拥有者 XMenu_clear 误判「仍被展示」而永不
                 * 销毁借用动作。XWidget_removeAction 还会经 ACTION_REMOVED
                 * 让按钮断开镜像连接（qtoolbutton.cpp:437-443）。 */
                XWidget_removeAction((XWidget*)*btn, action);
                XObject_deleteLater((XObject*)*btn);
            }
            if (b && *b)
                XObject_deleteLater((XObject*)*b);
            XVector_remove_base(self->m_actions, i, 1);
            XVector_remove_base(self->m_buttons, i, 1);
            XVector_remove_base(self->m_bridges, i, 1);
            if (self->m_widgets &&
                i < (int64_t)XVector_size_base(
                        (const XContainer*)self->m_widgets))
                XVector_remove_base(self->m_widgets, i, 1);
            /* 归还本栏的关联登记（动作仍归调用方或其它容器所有）。 */
            XAction_removeAssociatedObject(action);
            /* 对标 QToolBar::removeAction（qtoolbar.cpp:736-741 →
             * QWidget::removeAction）：**只摘除动作与按钮，不删除动作
             * 对象**。工具栏自建动作仍以工具栏为 QObject 父，随工具栏
             * 析构级联回收；外部注入动作归调用方（gaps 200 同源）。 */
            xtb_relayout(self);
            return;
        }
    }
}

void XToolBar_clear(XToolBar* self)
{
    int64_t i;
    int64_t n;
    if (!self) return;
    if (self->m_actions) {
        int64_t j;
        int64_t m;
        /* 对标 QToolBar::clear（qtoolbar.cpp:743-748）：
         *   `const auto actions = this->actions();
         *    for (auto a : actions) removeAction(a);`
         * ——**只 removeAction，不删除动作对象**（动作仍由工具栏作为
         * QObject 父持有，或归外部调用方）。旧实现 deleteLater 掉工具栏
         * 自建动作，与 Qt 相反（gaps 200）。按钮与内部桥是工具栏自己的
         * 呈现物，随清空回收。 */
        m = XVector_size_base((const XContainer*)self->m_actions);
        for (j = 0; j < m; ++j) {
            XAction** item =
                (XAction**)XVector_at_base(self->m_actions, j);
            /* 先断开属性变化监听（动作对象在 clear 后继续存活）。 */
            if (item && *item) {
                xtb_untrackChanged(self, *item);
                /* 归还本栏的关联登记（clear 不删除动作本体）。 */
                XAction_removeAssociatedObject(*item);
                /* 呈现按钮的 XWidget 动作列表也登记过本动作（对标
                 * QToolButton::setDefaultAction → QWidget::addAction）。
                 * Qt 的 clear 经 removeAction 同步销毁按钮并归还该登记；
                 * X 延迟回收按钮，故须在此同步 XWidget_removeAction，
                 * 保证 clear 后关联计数立即归零（否则拥有者菜单误判动作
                 * 仍被展示而永不销毁）。按钮随后在 m_buttons 循环 deleteLater。 */
                if (self->m_buttons &&
                    j < (int64_t)XVector_size_base(
                            (const XContainer*)self->m_buttons)) {
                    XToolButton** btn = (XToolButton**)XVector_at_base(
                        self->m_buttons, j);
                    if (btn && *btn)
                        XWidget_removeAction((XWidget*)*btn, *item);
                }
            }
        }
        XVector_clear_base(self->m_actions);
    }
    if (self->m_buttons) {
        n = XVector_size_base((const XContainer*)self->m_buttons);
        for (i = 0; i < n; ++i) {
            XToolButton** btn =
                (XToolButton**)XVector_at_base(self->m_buttons, i);
            /* 按钮以工具栏为父（XToolButton_create(self)），随工具栏析构；
             * 清空时主动延迟回收，避免不可见按钮滞留。 */
            if (btn && *btn)
                XObject_deleteLater((XObject*)*btn);
        }
        XVector_clear_base(self->m_buttons);
    }
    if (self->m_bridges) {
        n = XVector_size_base((const XContainer*)self->m_bridges);
        for (i = 0; i < n; ++i) {
            XTBBridge** b =
                (XTBBridge**)XVector_at_base(self->m_bridges, i);
            /* 删除可能处于对象自身事件/信号发射帧，同步删 UAF，延迟
             * 回收（对标 Qt deleteLater 语义）；本函数仅运行期调用，
             * 析构路径（VX_toolBar_deinit）不经此处。 */
            if (b && *b)
                XObject_deleteLater((XObject*)*b);
        }
        XVector_clear_base(self->m_bridges);
    }
    if (self->m_widgets) {
        XVector_clear_base(self->m_widgets);
    }
    xtb_relayout(self);
}

int XToolBar_actionCount(const XToolBar* self)
{
    return (self && self->m_actions)
               ? (int)XVector_size_base(
                     (const XContainer*)self->m_actions)
               : 0;
}

XAction* XToolBar_action(const XToolBar* self, int index)
{
    XAction** item;
    if (!self || !self->m_actions || index < 0 ||
        index >= (int)XVector_size_base(
                     (const XContainer*)self->m_actions))
        return NULL;
    item = (XAction**)XVector_at_base(self->m_actions, index);
    return item ? *item : NULL;
}

/* ==================== Task 2.10：几何与开关动作 ===================== */

/** @brief 计算第 index 项的逻辑矩形（与 relayout 同一模型）。
 *  P0-82 根修：主轴按 orientation 分支——横排矩形 (主轴游标,2,宽,交叉高)，
 *  竖排矩形 (2,主轴游标,交叉宽,高)（旧实现恒按 x 轴累加返回 (x,2,iw,bh)，
 *  与 xtb_relayout 竖排的 (y,x,bh,bw) 堆叠错位）。
 *  本轮（iconSize 真消费）进一步统一到 **xtb_itemExtents** 单一口径：
 *  工具按钮的主轴长度取按钮内在尺寸 sizeHint（随图标尺寸变化），
 *  actionGeometry 与按钮实几何继续逐值一致。 */
static XRect xtb_actionRectAt(const XToolBar* bar, int64_t index)
{
    XRect out;
    int64_t i;
    int64_t n;
    int mainPos = 2;
    int horiz;
    XRect_init(&out, 0, 0, 0, 0);
    if (!bar || !bar->m_buttons) return out;
    /* 与 xtb_relayout 同一把尺：条目主轴起点含把手空间
     * （qtoolbarlayout.cpp:495， movable=false ⇒ 收缩为留白 2）。 */
    horiz = bar->m_orientation != 2;
    mainPos += xtb_handleExtent(bar);
    n = XVector_size_base((const XContainer*)bar->m_buttons);
    if (index < 0 || index >= n) return out;
    for (i = 0; i <= index; ++i) {
        XWidget* wid = NULL;
        int main = 48;
        int cross = 20;
        if (bar->m_widgets && i < (int64_t)XVector_size_base(
                                  (const XContainer*)bar->m_widgets))
            wid = *(XWidget**)XVector_at_base(
                      (const XContainer*)bar->m_widgets, i);
        /* 空条目不占位（与 xtb_relayout 同一模型，QToolBarItem::isEmpty
         * qtoolbarlayout.cpp:39-42）：几何为空、后续条目前移——否则
         * actionGeometry 与按钮实几何错位（P0-82/83 口径）。 */
        if (xtb_itemEmpty(xtb_itemAction(bar, i))) {
            if (i == index) return out; /* (0,0,0,0) */
            continue;
        }
        /* 与 xtb_relayout 同源（同一把尺）：工具按钮取 sizeHint，
         * 附属控件取自身宽度（竖排不换轴）。 */
        xtb_itemExtents(bar, i, &main, &cross);
        if (i == index) {
            if (horiz)
                XRect_init(&out, mainPos, 2, main, cross);
            else if (wid)
                XRect_init(&out, 2, mainPos, main, cross);
            else
                XRect_init(&out, 2, mainPos, cross, main);
            return out;
        }
        mainPos += main + 4;
    }
    return out;
}

XAction* XToolBar_actionAt(const XToolBar* self, const XPoint* pos)
{
    int64_t i;
    int64_t n;
    int mainPos = 2;
    int horiz;
    int h;
    int w;
    if (!self || !pos || !self->m_buttons) return NULL;
    horiz = self->m_orientation != 2;
    /* 与 xtb_relayout/xtb_actionRectAt 同一把尺：命中区间起点含把手
     * 空间（movable=false ⇒ 收缩为留白 2）。 */
    mainPos += xtb_handleExtent(self);
    h = XWidget_height((XWidget*)self);
    w = XWidget_width((XWidget*)self);
    /* P0-83（与 xtb_actionRectAt 同一模型）：命中主轴按 orientation
     * 切换——横排比 pos->x、竖排比 pos->y；边界轴（整条 0..尺寸）同步
     * 交换。竖排下旧实现只比 x ⇒ 命中区与实际按钮错位。 */
    if (horiz) {
        if (pos->y < 0 || pos->y >= h) return NULL;
    } else {
        if (pos->x < 0 || pos->x >= w) return NULL;
    }
    n = XVector_size_base((const XContainer*)self->m_buttons);
    for (i = 0; i < n; ++i) {
        XWidget* wid = NULL;
        XToolButton** btn;
        int main = 48;
        int cross = 20;
        int p = horiz ? pos->x : pos->y;
        if (self->m_widgets && i < (int64_t)XVector_size_base(
                                    (const XContainer*)self->m_widgets))
            wid = *(XWidget**)XVector_at_base(
                (const XContainer*)self->m_widgets, i);
        /* 空条目不占命中区（与排布同一模型，QToolBarItem::isEmpty
         * qtoolbarlayout.cpp:39-42）——隐藏动作的位置归它之后的条目。 */
        if (xtb_itemEmpty(xtb_itemAction(self, i)))
            continue;
        /* 与排布同源（xtb_itemExtents）：命中区间按条目主轴长度切分，
           工具按钮长度取内在尺寸 sizeHint（随图标尺寸变化）。 */
        xtb_itemExtents(self, i, &main, &cross);
        if (p >= mainPos && p < mainPos + main) {
            if (wid) {
                XAction** item = (XAction**)XVector_at_base(
                    (const XContainer*)self->m_actions, i);
                return item ? *item : NULL;
            }
            btn = (XToolButton**)XVector_at_base(self->m_buttons, i);
            if (btn && *btn) {
                XAction** item = (XAction**)XVector_at_base(
                    (const XContainer*)self->m_actions, i);
                return item ? *item : NULL;
            }
            return NULL;
        }
        mainPos += main + 4;
    }
    return NULL;
}

XRect XToolBar_actionGeometry(const XToolBar* self, XAction* action)
{
    int64_t i;
    int64_t n;
    XRect out;
    XRect_init(&out, 0, 0, 0, 0);
    if (!self || !action || !self->m_actions) return out;
    n = XVector_size_base((const XContainer*)self->m_actions);
    for (i = 0; i < n; ++i) {
        XAction** item =
            (XAction**)XVector_at_base(self->m_actions, i);
        if (item && *item == action)
            return xtb_actionRectAt(self, i);
    }
    return out;
}

/** @brief toggleViewAction 槽：切换工具栏可见性。
 *  对标 Qt 6.8 qtoolbar.cpp QToolBarPrivate::_q_toggleView(bool)：
 *  动作载荷即目标显隐（true=show/false=close），并以 isHidden()（显式
 *  隐藏位）作冗余守卫——不按 isVisible() 取反（生效可见性含父链，父级
 *  隐藏时取反恒为 show，开关动作会卡死在单方向）。 */
static void xtb_toggleVisibilitySlot(XObject* receiver, XVarList* args)
{
    XToolBar* bar = (XToolBar*)receiver;
    bool show;
    if (!bar || !args) return;
    XVarList_args_1(args, bool, checked);
    show = checked;
    if (show == XWidget_isHidden((XWidget*)bar)) {
        if (show)
            XWidget_show((XWidget*)bar);
        else
            XWidget_close((XWidget*)bar);
    }
}

XAction* XToolBar_toggleViewAction(XToolBar* self)
{
    if (!self) return NULL;
    if (!self->m_toggleAction) {
        self->m_toggleAction =
            XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, NULL);
        if (!self->m_toggleAction) return NULL;
        /* 对标 Qt 6.8：toggleViewAction 为可选中动作，checked 与工具栏
         * 显隐状态联动（Qt 经 Show/Hide 事件同步 setChecked，不变式为
         * checked ⟺ !isHidden）。无头场景无事件流，创建时按同一不变式
         * 取显式隐藏位初始化，保证首个触发即按目标方向动作。 */
        XAction_setCheckable(self->m_toggleAction, true);
        XAction_setChecked(self->m_toggleAction,
                           !XWidget_isHidden((XWidget*)self));
        XObject_connect((XObject*)self->m_toggleAction,
                          XSignal(XAction_triggered_signal),
                          (XObject*)self, xtb_toggleVisibilitySlot,
                          XConnectionType_Direct);
    }
    return self->m_toggleAction;
}

/* ==================== 信号 ==================== */

void* XToolBar_actionTriggered_signal(XToolBar* self, XAction* action)
{
    (void)self;
    (void)action;
    return (void*)(size_t)XToolBar_actionTriggered_signal;
}

void* XToolBar_actionHovered_signal(XToolBar* self, XAction* action)
{
    (void)self;
    (void)action;
    return (void*)(size_t)XToolBar_actionHovered_signal;
}

void* XToolBar_orientationChanged_signal(XToolBar* self, int orientation)
{
    (void)self;
    (void)orientation;
    return (void*)(size_t)XToolBar_orientationChanged_signal;
}

void* XToolBar_movableChanged_signal(XToolBar* self, bool movable)
{
    (void)self;
    (void)movable;
    return (void*)(size_t)XToolBar_movableChanged_signal;
}

void* XToolBar_allowedAreasChanged_signal(XToolBar* self, int areas)
{
    (void)self;
    (void)areas;
    return (void*)(size_t)XToolBar_allowedAreasChanged_signal;
}

void* XToolBar_toolButtonStyleChanged_signal(XToolBar* self, int style)
{
    (void)self;
    (void)style;
    return (void*)(size_t)XToolBar_toolButtonStyleChanged_signal;
}







/**
 * @brief      发射 visibilityChanged(bool) 信号（对标 QToolBar::
 *             visibilityChanged）。
 * @details    显示/隐藏由 showEvent/hideEvent 驱动真发射；本函数供
 *             外部手动触发或连接使用。self 非 NULL 且有已连接槽时经
 *             XObject_emitSignal 同步通知，否则只返回信号标识。
 * @param      self 目标工具栏；可为 NULL。
 * @param      visible true 表示已显示，false 表示已隐藏。
 * @return     不透明的 visibilityChanged 信号标识；返回值不指向可释放
 *             对象，也不得解引用。
 */
void* XToolBar_visibilityChanged_signal(XToolBar* self, bool visible)
{
    if (!self)
        return (void*)(size_t)XToolBar_visibilityChanged_signal;
    xtb_emitBool(self, (size_t)XToolBar_visibilityChanged_signal, visible);
    return (void*)(size_t)XToolBar_visibilityChanged_signal;
}

/**
 * @brief      发射 topLevelChanged(bool) 信号（对标 QToolBar::
 *             topLevelChanged）。
 * @details    Qt 的发射点在停靠布局体系的浮/停切换处（qtoolbar.cpp:
 *             126-142 `QToolBarPrivate::setWindowState`：`if (floating
 *             != wasFloating) emit q->topLevelChanged(floating);`）。
 *             本框架无用户拖出/拖动体系（工具栏不参与主窗口的面板
 *             拖放），改以**停靠状态（isWindow 口径）真实变化**为发射
 *             点：换父事件（XEVENT_TYPE_PARENT_CHANGE）驱动，见
 *             xtb_syncFloatingState——主窗口挂载工具栏（顶层窗口 ⇒
 *             子控件）时发 topLevelChanged(false)。self 非 NULL 且有已
 *             连接槽时经 XObject_emitSignal 同步通知，否则只返回信号
 *             标识。
 * @param      self 目标工具栏；可为 NULL。
 * @param      topLevel true 表示变为顶层（浮动），false 表示已停靠。
 * @return     不透明的 topLevelChanged 信号标识；返回值不指向可释放
 *             对象，也不得解引用。
 */
void* XToolBar_topLevelChanged_signal(XToolBar* self, bool topLevel)
{
    if (!self)
        return (void*)(size_t)XToolBar_topLevelChanged_signal;
    xtb_emitBool(self, (size_t)XToolBar_topLevelChanged_signal, topLevel);
    return (void*)(size_t)XToolBar_topLevelChanged_signal;
}
void* XToolBar_iconSizeChanged_signal(XToolBar* self, int width, int height)
{
    (void)self; (void)width; (void)height;
    return (void*)(size_t)XToolBar_iconSizeChanged_signal;
}







#endif /* XWIDGET_ON && XACTION_ON && XTOOLBUTTON_ON && XTOOLBAR_ON */

#endif /* XGUI_ON */
