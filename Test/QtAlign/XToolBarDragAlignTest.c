/**
 * @file       XToolBarDragAlignTest.c
 * @brief      XToolBar × Qt 6.8 QToolBar 拖动/浮动体系对齐契约测试（B8）。
 * @details    对齐依据：Qt 6.8 原文
 *             /home/xinyue/Qt-src/6.8.3/Src/qtbase/src/widgets/widgets/
 *             qtoolbar.cpp（本机 6.8.3 源码，与 jsdelivr v6.8.0 同口径）。
 *             - movable（qtoolbar.cpp:557-571）：setMovable 置位并发
 *               movableChanged；消费点在 mousePressEvent 的
 *               `if (!layout->movable()) return;`（262-263）——movable=false
 *               拒绝起拖；
 *             - floatable（qtoolbar.cpp:579-589）：消费点**只在 endDrag**
 *               的 plug 失败分支 `if (q->isFloatable()) { restore();
 *               setWindowState(true); } else layout->revert(...)`
 *               （219-228）——floatable=false 照常拔出浮空预览（startDrag
 *               的 unplug 无 floatable 闸，187-190），plug 失败才 revert
 *               回原停靠位（qmainwindowlayout.cpp:2457-2470）；plug 成功
 *               的换位/原位停靠在 isFloatable 判定之前（:219），不问
 *               floatable；
 *             - 浮动态（qtoolbar.cpp:599-602）：isFloating()==isWindow()；
 *               浮/停切换发 topLevelChanged（setWindowState，124-143）；
 *             - 拖动阈值 manhattanLength > startDragDistance（317）；
 *             - **allowedAreas 拖拽落点校验**（QMainWindowLayout::hover，
 *               qmainwindowlayout.cpp:3121-3127）：落点分区（停靠工具栏
 *               行包含 ⇒ Top，qtoolbararealayout.cpp:449-459；其余三分
 *               分区，中央带=无 gap 空路径）后调 isAreaAllowed——不被
 *               允许 ⇒ plug 失败 ⇒ endDrag 按 isFloatable 收口（真=
 *               restore 保持浮动、假=revert 回原位，qtoolbar.cpp:
 *               219-228），非法落点不吞；
 *             - **把手空间随 movable/宿主收缩**（QToolBarLayout::
 *               movable() = isMovable() && 父是 QMainWindow，
 *               qtoolbarlayout.cpp:212-219 ⇒ 浮动态 extent 0）。
 *             本测试用 XCoreApplication_sendEvent 投递合成鼠标事件，
 *             验证开关真消费、浮动/归位与信号计数（复用 B4 发射点）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XACTION_ON && XTOOLBUTTON_ON && XTOOLBAR_ON

#include "XToolBar.h"
#include "XWidget.h"
#include "XObject.h"
#include "XClass.h"
#include "XVarList.h"
#include "XEvent.h"
#include "XStyle.h"
#include "XCoreApplication.h"
#include "XApplication.h"
#if XMAINWINDOW_ON
#include "XMainWindow.h"
#endif

/* ==================== 信号采样 ==================== */

static int g_dragTopLevelCount;
static bool g_dragLastTopLevel;
static int g_dragMovableCount;

static void xtbDragResetSignals(void)
{
    g_dragTopLevelCount = 0;
    g_dragLastTopLevel = false;
    g_dragMovableCount = 0;
}

static void xtbDragTopLevelSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, bool, topLevel);
    ++g_dragTopLevelCount;
    g_dragLastTopLevel = topLevel != 0;
}

static void xtbDragMovableSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, bool, movable);
    (void)movable;
    ++g_dragMovableCount;
}

static void xtbDragConnect(XToolBar* bar)
{
    XObject_connect((XObject*)bar, XSignal(XToolBar_topLevelChanged_signal),
                    (XObject*)bar, xtbDragTopLevelSlot,
                    XConnectionType_Direct);
    XObject_connect((XObject*)bar, XSignal(XToolBar_movableChanged_signal),
                    (XObject*)bar, xtbDragMovableSlot,
                    XConnectionType_Direct);
}

/* ==================== 事件注入 ==================== */

/** @brief 合成鼠标事件（局部坐标 + 全局坐标，同 XGuiDockDragTest 口径）。 */
static void xtbDragPointer(XWidget* w, XEventType type, XMouseButton button,
                           XMouseButton buttons, int globalX, int globalY)
{
    XMouseEvent me;
    XPoint local;
    XPoint global;
    XPoint zero;
    XPoint origin;
    XPoint_init(&zero, 0, 0);
    origin = XWidget_mapToGlobal(w, &zero);
    XPoint_init(&local, globalX - origin.x, globalY - origin.y);
    XPoint_init(&global, globalX, globalY);
    XMouseEvent_init(&me, type, button, 0, local);
    XMouseEvent_setButtons(&me, buttons);
    XMouseEvent_setGlobalPosition(&me, &global);
    (void)XCoreApplication_sendEvent((XObject*)w, (XEvent*)&me);
}

/* 把手在工具栏最左 3px（XCommonStyle SE_ToolBarHandle，x>0 越界则不响应）。
 * 用 x=1（把手内）、y=工具栏高/2 作为按下点，全局坐标取 host 原点 + 局部。 */

/* ==================== ① movable=false 不响应拖动 ==================== */

XQ_TEST(XToolBarDrag, movableFalseNoDrag)
{
#if XMAINWINDOW_ON
    XMainWindow* win = XMainWindow_create(NULL, 0);
    XToolBar* bar;
    XWidget* host;
    XPoint origin;
    XPoint zero;
    XQ_REQUIRE(win != NULL);
    XWidget_setGeometry((XWidget*)win, 0, 0, 800, 600);
    XWidget_show((XWidget*)win);
    bar = (XToolBar*)XMainWindow_addToolBar_3(win, "tb");
    XQ_REQUIRE(bar != NULL);
    host = (XWidget*)bar;
    xtbDragResetSignals();
    xtbDragConnect(bar);

    XToolBar_setMovable(bar, false);
    XQ_CHECK(!XToolBar_isMovable(bar));
    XQ_EQ_I64(g_dragMovableCount, 1);

    XPoint_init(&zero, 0, 0);
    origin = XWidget_mapToGlobal(host, &zero);

    /* 把手按下 → 越阈值移动 → 释放；movable=false 全程不应起拖/浮动。 */
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   XMouseButton_LeftButton, XMouseButton_LeftButton,
                   origin.x + 1, origin.y + 8);
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                   XMouseButton_LeftButton, origin.x + 200, origin.y + 200);
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                   XMouseButton_LeftButton, XMouseButton_NoButton,
                   origin.x + 200, origin.y + 200);
    XQ_CHECK(!XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 0);

    XClassDelete(win);
#endif
}

/* ==================== ② floatable=false：拔出预览 + plug 失败 revert ==== */

/* [TOOLBARFLOAT 2026-12-10 订正] 旧 floatableFalseNoFloat 锁的是旧错行为
 * 「移动帧拒绝浮出」（旧 XToolBar.c 在 move 帧判 !m_floatable 直接吞事
 * 件 ⇒ floatable=false 完全拖不动）。Qt 的 floatable **只在 endDrag 消
 * 费**（qtoolbar.cpp:219-228）：startDrag 的 unplug（:187-190）与浮空
 * 跟指（:333-343）都没有 floatable 闸 ⇒ floatable=false 同样拔出浮空
 * 预览；plug 失败（中央带/非法落点）才按 floatable 收口——真=restore
 * 保持浮动、假=revert 回原停靠位（qmainwindowlayout.cpp:2457-2470
 * layoutState=savedState 后重 plug；X 以「回宿主重排」承载，登记区未
 * 被落点改写即回原位）。本用例三段断言各自能杀死旧行为：
 *   - 移动帧 isFloating 真 + count==1：杀死旧「移动帧拒绝」（旧行为
 *     count==0、始终不顶层化）；
 *   - 释放后 !isFloating + count==2 + last=false + 区域仍 Top：杀死旧
 *     「plug 失败一律保持浮动」与任何「floatable=false 悬浮无主」的
 *     回潮。 */
XQ_TEST(XToolBarDrag, floatableFalsePreviewThenRevert)
{
#if XMAINWINDOW_ON
    XMainWindow* win = XMainWindow_create(NULL, 0);
    XToolBar* bar;
    XWidget* host;
    XPoint origin;
    XPoint zero;
    XPoint winOrigin;
    XQ_REQUIRE(win != NULL);
    XWidget_setGeometry((XWidget*)win, 0, 0, 800, 600);
    XWidget_show((XWidget*)win);
    bar = (XToolBar*)XMainWindow_addToolBar_3(win, "tb");
    XQ_REQUIRE(bar != NULL);
    host = (XWidget*)bar;
    xtbDragResetSignals();
    xtbDragConnect(bar);

    XToolBar_setFloatable(bar, false);
    XQ_CHECK(!XToolBar_isFloatable(bar));

    XPoint_init(&zero, 0, 0);
    origin = XWidget_mapToGlobal(host, &zero);
    winOrigin = XWidget_mapToGlobal((XWidget*)win, &zero);

    /* 拖出（越阈值大幅移动）：floatable=false 也必须顶层化浮空预览。 */
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   XMouseButton_LeftButton, XMouseButton_LeftButton,
                   origin.x + 1, origin.y + 8);
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                   XMouseButton_LeftButton, origin.x + 500, origin.y + 500);
    XQ_CHECK(XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 1);
    XQ_CHECK(g_dragLastTopLevel);

    /* 释放点 = 中央带（800x600 双中带 (400,300)，无落点）⇒ plug 失败
     * ⇒ floatable=false ⇒ revert 回原停靠位（不浮）。 */
    xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                   XMouseButton_LeftButton, XMouseButton_NoButton,
                   winOrigin.x + 400, winOrigin.y + 300);
    XQ_CHECK(!XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 2);
    XQ_CHECK(!g_dragLastTopLevel);
    /* revert 落回原登记区（未被落点改写）。 */
    XQ_EQ_I64(XMainWindow_toolBarArea(win, (XWidget*)bar),
              (int)XDockWidgetArea_Top);

    XClassDelete(win);
#endif
}

/* ============ ②-b floatable=false：合法落点归位不被 floatable 拦 ======== */

/* 换位/原位停靠都在 Qt 的 isFloatable 判定**之前**（plug 调用
 * qtoolbar.cpp:219）⇒ floatable=false 拖出后落到合法区（纵外 1/3 顶
 * 落点，缺省 allowedAreas 全区允许）必须成功归位，不得被 floatable
 * 拦截、也不得保持浮动。 */
XQ_TEST(XToolBarDrag, floatableFalseLegalDropReDocks)
{
#if XMAINWINDOW_ON
    XMainWindow* win = XMainWindow_create(NULL, 0);
    XToolBar* bar;
    XWidget* host;
    XPoint origin;
    XPoint zero;
    XPoint winOrigin;
    XQ_REQUIRE(win != NULL);
    XWidget_setGeometry((XWidget*)win, 0, 0, 800, 600);
    XWidget_show((XWidget*)win);
    bar = (XToolBar*)XMainWindow_addToolBar_3(win, "tb");
    XQ_REQUIRE(bar != NULL);
    host = (XWidget*)bar;
    xtbDragResetSignals();
    xtbDragConnect(bar);

    XToolBar_setFloatable(bar, false);
    XQ_CHECK(!XToolBar_isFloatable(bar));

    XPoint_init(&zero, 0, 0);
    origin = XWidget_mapToGlobal(host, &zero);
    winOrigin = XWidget_mapToGlobal((XWidget*)win, &zero);

    /* 拖出浮空预览。 */
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   XMouseButton_LeftButton, XMouseButton_LeftButton,
                   origin.x + 1, origin.y + 8);
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                   XMouseButton_LeftButton, origin.x + 500, origin.y + 500);
    XQ_CHECK(XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 1);

    /* 释放点 = 纵外 1/3 顶落点（合法区）⇒ plug 成功归位。 */
    xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                   XMouseButton_LeftButton, XMouseButton_NoButton,
                   winOrigin.x + 400, winOrigin.y + 60);
    XQ_CHECK(!XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 2);
    XQ_CHECK(!g_dragLastTopLevel);
    XQ_EQ_I64(XMainWindow_toolBarArea(win, (XWidget*)bar),
              (int)XDockWidgetArea_Top);

    XClassDelete(win);
#endif
}

/* ============ ②-c 起拖即浮 + floatable=false：plug 失败保持浮动 ======== */

/* 起拖时已是浮动态的工具栏在 Qt 的 savedState 停靠布局里**无条目** ⇒
 * revert 早退（qmainwindowlayout.cpp:2457-2463）⇒ plug 失败保持浮动。
 * X 以 m_dragWasFloating（按下时刻 isWindow 快照）承载同一判据——红判
 * 据：漏快照的实现会对浮出预览后的释放一律回宿主停靠 ⇒ isFloating 假
 * 且 topLevelChanged 多发一次。 */
XQ_TEST(XToolBarDrag, floatableFalseFloatingStartStaysFloating)
{
#if XMAINWINDOW_ON
    XMainWindow* win = XMainWindow_create(NULL, 0);
    XToolBar* bar;
    XWidget* host;
    XPoint origin;
    XPoint zero;
    XPoint winOrigin;
    XQ_REQUIRE(win != NULL);
    XWidget_setGeometry((XWidget*)win, 0, 0, 800, 600);
    XWidget_show((XWidget*)win);
    bar = (XToolBar*)XMainWindow_addToolBar_3(win, "tb");
    XQ_REQUIRE(bar != NULL);
    host = (XWidget*)bar;
    xtbDragResetSignals();
    xtbDragConnect(bar);
    XPoint_init(&zero, 0, 0);
    origin = XWidget_mapToGlobal(host, &zero);
    winOrigin = XWidget_mapToGlobal((XWidget*)win, &zero);

    /* 第一段（floatable=true）：拖出成浮动，中央带释放 ⇒ 保持浮动。 */
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   XMouseButton_LeftButton, XMouseButton_LeftButton,
                   origin.x + 1, origin.y + 8);
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                   XMouseButton_LeftButton, origin.x + 900, origin.y + 700);
    XQ_CHECK(XToolBar_isFloating(bar));
    xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                   XMouseButton_LeftButton, XMouseButton_NoButton,
                   winOrigin.x + 400, winOrigin.y + 300);
    XQ_CHECK(XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 1);

    /* 运行中置 floatable=false（程序化路径），再从**浮动态**起拖。 */
    XToolBar_setFloatable(bar, false);
    XQ_CHECK(!XToolBar_isFloatable(bar));
    {
        XPoint floatOrigin = XWidget_mapToGlobal((XWidget*)bar, &zero);
        xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                       XMouseButton_LeftButton, XMouseButton_LeftButton,
                       floatOrigin.x + 1, floatOrigin.y + 8);
        xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_MOVE,
                       XMouseButton_NoButton, XMouseButton_LeftButton,
                       floatOrigin.x + 150, floatOrigin.y + 150);
        XQ_CHECK(XToolBar_isFloating(bar));
        /* 中央带释放：plug 失败，起拖即浮 ⇒ revert 无位可回 ⇒ 保持浮动
         *（不发 topLevelChanged）。 */
        xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                       XMouseButton_LeftButton, XMouseButton_NoButton,
                       winOrigin.x + 400, winOrigin.y + 300);
    }
    XQ_CHECK(XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 1);

    /* 浮动工具栏 parent==NULL，不随主窗析构回收——显式释放。 */
    XClassDelete(win);
    XClassDelete(bar);
#endif
}

/* ==================== ③ 默认可浮动，拖出 isFloating=true 且信号一次 ======== */

XQ_TEST(XToolBarDrag, floatOutSignalsOnce)
{
#if XMAINWINDOW_ON
    XMainWindow* win = XMainWindow_create(NULL, 0);
    XToolBar* bar;
    XWidget* host;
    XPoint origin;
    XPoint zero;
    XQ_REQUIRE(win != NULL);
    XWidget_setGeometry((XWidget*)win, 0, 0, 800, 600);
    XWidget_show((XWidget*)win);
    bar = (XToolBar*)XMainWindow_addToolBar_3(win, "tb");
    XQ_REQUIRE(bar != NULL);
    host = (XWidget*)bar;
    xtbDragResetSignals();
    xtbDragConnect(bar);

    XQ_CHECK(XToolBar_isMovable(bar));
    XQ_CHECK(XToolBar_isFloatable(bar));
    XQ_CHECK(!XToolBar_isFloating(bar));

    XPoint_init(&zero, 0, 0);
    origin = XWidget_mapToGlobal(host, &zero);

    xtbDragPointer(host, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   XMouseButton_LeftButton, XMouseButton_LeftButton,
                   origin.x + 1, origin.y + 8);
    /* 两次越阈值移动：只应在第一次顶层化，topLevelChanged 恰发一次。 */
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                   XMouseButton_LeftButton, origin.x + 150, origin.y + 150);
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                   XMouseButton_LeftButton, origin.x + 900, origin.y + 700);
    XQ_CHECK(XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 1);
    XQ_CHECK(g_dragLastTopLevel);

    /* 释放点在主窗外：保持浮动。 */
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                   XMouseButton_LeftButton, XMouseButton_NoButton,
                   origin.x + 900, origin.y + 700);
    XQ_CHECK(XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 1);

    /* 浮动态工具栏 parent=NULL，不随主窗析构回收——须显式释放（否则
     * 泄漏门报账）。先删主窗（m_toolBars 向量只销毁容器不解引用元素），
     * 再删独立浮窗工具栏。 */
    XClassDelete(win);
    XClassDelete(bar);
#endif
}

/* ==================== ④ 拖回主窗 isFloating=false ==================== */

XQ_TEST(XToolBarDrag, dockBackNoFloat)
{
#if XMAINWINDOW_ON
    XMainWindow* win = XMainWindow_create(NULL, 0);
    XToolBar* bar;
    XWidget* host;
    XPoint origin;
    XPoint zero;
    XQ_REQUIRE(win != NULL);
    XWidget_setGeometry((XWidget*)win, 0, 0, 800, 600);
    XWidget_show((XWidget*)win);
    bar = (XToolBar*)XMainWindow_addToolBar_3(win, "tb");
    XQ_REQUIRE(bar != NULL);
    host = (XWidget*)bar;
    xtbDragResetSignals();
    xtbDragConnect(bar);

    XPoint_init(&zero, 0, 0);
    origin = XWidget_mapToGlobal(host, &zero);

    /* 拖出。 */
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   XMouseButton_LeftButton, XMouseButton_LeftButton,
                   origin.x + 1, origin.y + 8);
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                   XMouseButton_LeftButton, origin.x + 900, origin.y + 700);
    XQ_CHECK(XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 1);

    /* 浮窗此时是顶层，继续按住把手拖动：press 点取浮窗当前原点。 */
    {
        XPoint floatOrigin = XWidget_mapToGlobal((XWidget*)bar, &zero);
        xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_MOVE,
                       XMouseButton_NoButton, XMouseButton_LeftButton,
                       floatOrigin.x + 100, floatOrigin.y + 100);
        /* 释放点落回主窗内 ⇒ 归位。 */
        {
            XPoint winOrigin = XWidget_mapToGlobal((XWidget*)win, &zero);
            xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                           XMouseButton_LeftButton, XMouseButton_NoButton,
                           winOrigin.x + 300, winOrigin.y + 100);
        }
    }
    XQ_CHECK(!XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 2);
    XQ_CHECK(!g_dragLastTopLevel);

    XClassDelete(win);
#endif
}

/* ==================== ⑤ 点击非把手区不起拖（默认零漂移） ==================== */

XQ_TEST(XToolBarDrag, nonHandleClickNoDrag)
{
#if XMAINWINDOW_ON
    XMainWindow* win = XMainWindow_create(NULL, 0);
    XToolBar* bar;
    XWidget* host;
    XPoint origin;
    XPoint zero;
    XQ_REQUIRE(win != NULL);
    XWidget_setGeometry((XWidget*)win, 0, 0, 800, 600);
    XWidget_show((XWidget*)win);
    bar = (XToolBar*)XMainWindow_addToolBar_3(win, "tb");
    XQ_REQUIRE(bar != NULL);
    host = (XWidget*)bar;
    xtbDragResetSignals();
    xtbDragConnect(bar);
    XPoint_init(&zero, 0, 0);
    origin = XWidget_mapToGlobal(host, &zero);

    /* 把手宽 3px，x=20 属于按钮区，不起拖。 */
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   XMouseButton_LeftButton, XMouseButton_LeftButton,
                   origin.x + 20, origin.y + 8);
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                   XMouseButton_LeftButton, origin.x + 300, origin.y + 300);
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                   XMouseButton_LeftButton, XMouseButton_NoButton,
                   origin.x + 300, origin.y + 300);
    XQ_CHECK(!XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 0);

    XClassDelete(win);
#endif
}

/* ==================== ⑥ 落点区不被 allowedAreas 允许 ⇒ 弹回（保持浮动） == */

#if XMAINWINDOW_ON
XQ_TEST(XToolBarDrag, dropDisallowedAreaStaysFloating)
{
    /* 对标 QMainWindowLayout::hover 的落点校验（qmainwindowlayout.cpp:
     * 3121-3127）：`allowed = tb->isAreaAllowed(toToolBarArea(path.at(1)))`
     * 为假 ⇒ 落点路径清空 ⇒ plug 失败 ⇒ endDrag 的 isFloatable 分支
     * （qtoolbar.cpp:219-227 restore + 保持顶层）——非法落点不吞。 */
    XMainWindow* win = XMainWindow_create(NULL, 0);
    XToolBar* bar;
    XAction* a;
    XWidget* host;
    XPoint origin;
    XPoint zero;
    XPoint winOrigin;
    XRect geo;
    int metric;
    XQ_REQUIRE(win != NULL);
    XWidget_setGeometry((XWidget*)win, 0, 0, 800, 600);
    XWidget_show((XWidget*)win);
    bar = (XToolBar*)XMainWindow_addToolBar_3(win, "tb");
    XQ_REQUIRE(bar != NULL);
    a = XToolBar_addAction_2(bar, "打开");
    XQ_REQUIRE(a != NULL);
    metric = XStyle_pixelMetric_base(XWidget_style((XWidget*)bar),
                                     XStylePM_ToolBarHandleExtent, NULL);
    if (metric <= 0) metric = 8;
    host = (XWidget*)bar;
    XToolBar_setAllowedAreas(bar, (int)XToolBarArea_Top);
    xtbDragResetSignals();
    xtbDragConnect(bar);
    XPoint_init(&zero, 0, 0);
    origin = XWidget_mapToGlobal(host, &zero);
    winOrigin = XWidget_mapToGlobal((XWidget*)win, &zero);

    /* 拖出成浮动。 */
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   XMouseButton_LeftButton, XMouseButton_LeftButton,
                   origin.x + 1, origin.y + 8);
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                   XMouseButton_LeftButton, origin.x + 900, origin.y + 700);
    XQ_CHECK(XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 1);
    /* 浮动态把手空间收缩（Qt QToolBarLayout::movable() 含 QMainWindow
     * 父判定，qtoolbarlayout.cpp:212-219 ⇒ 浮动把手 extent 0）。 */
    geo = XToolBar_actionGeometry(bar, a);
    XQ_EQ_I64(geo.x, 2);

    /* 释放点 = 左外 1/3（Left 落点）但 allowedAreas=Top ⇒ plug 失败 ⇒
     * 保持浮动，登记区不被落点改写。 */
    xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                   XMouseButton_LeftButton, XMouseButton_NoButton,
                   winOrigin.x + 60, winOrigin.y + 300);
    XQ_CHECK(XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 1);
    XQ_EQ_I64(XMainWindow_toolBarArea(win, (XWidget*)bar),
              (int)XDockWidgetArea_Top);

    /* 再拖到顶部落点（Top 区在允许集内）⇒ plug 成功归位。 */
    {
        XPoint floatOrigin = XWidget_mapToGlobal((XWidget*)bar, &zero);
        xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                       XMouseButton_LeftButton, XMouseButton_LeftButton,
                       floatOrigin.x + 1, floatOrigin.y + 8);
        xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_MOVE,
                       XMouseButton_NoButton, XMouseButton_LeftButton,
                       floatOrigin.x + 150, floatOrigin.y + 150);
        xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                       XMouseButton_LeftButton, XMouseButton_NoButton,
                       winOrigin.x + 400, winOrigin.y + 60);
    }
    XQ_CHECK(!XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 2);
    XQ_CHECK(!g_dragLastTopLevel);
    XQ_EQ_I64(XMainWindow_toolBarArea(win, (XWidget*)bar),
              (int)XDockWidgetArea_Top);
    /* 归位后把手空间恢复（停靠 + movable ⇒ extent=PM）。 */
    geo = XToolBar_actionGeometry(bar, a);
    XQ_EQ_I64(geo.x, 2 + metric);

    XClassDelete(win);
}
#endif /* XMAINWINDOW_ON */

/* [第六波 2026-12-11] 程序化 addToolBar 的 allowedAreas 挂载点差异本轮
 * skipped：订正须同批改 Test/QtAlign/XToolBarAlignTest.c:777 的
 * mainWindowRejectsDisallowedArea（旧行为锁、scope 外），拖拽落点校验由
 * 上方 ⑥ 独立锁定、不受影响。 */

/* ==================== ⑦ 中央带落点无 gap ⇒ 保持浮动 ==================== */

#if XMAINWINDOW_ON
XQ_TEST(XToolBarDrag, dropCenterBandStaysFloating)
{
    /* 对标 Qt：落点在中央带（双中带）时 QToolBarAreaLayout::gapIndex
     * 返回空路径（qtoolbararealayout.cpp:995-1011，空 dock 感知距离
     * 80 也够不到）⇒ hover 清路径（qmainwindowlayout.cpp:3133-3137）
     * ⇒ plug 失败 ⇒ isFloatable ⇒ 保持浮动。 */
    XMainWindow* win = XMainWindow_create(NULL, 0);
    XToolBar* bar;
    XWidget* host;
    XPoint origin;
    XPoint zero;
    XPoint winOrigin;
    XQ_REQUIRE(win != NULL);
    XWidget_setGeometry((XWidget*)win, 0, 0, 800, 600);
    XWidget_show((XWidget*)win);
    bar = (XToolBar*)XMainWindow_addToolBar_3(win, "tb");
    XQ_REQUIRE(bar != NULL);
    host = (XWidget*)bar;
    xtbDragResetSignals();
    xtbDragConnect(bar);
    XPoint_init(&zero, 0, 0);
    origin = XWidget_mapToGlobal(host, &zero);
    winOrigin = XWidget_mapToGlobal((XWidget*)win, &zero);

    /* 拖出成浮动，释放点 = 中央带（800x600 的双中带：x∈[267,533)、
     * y∈[200,400)，取 (400,300)）⇒ 无落点 ⇒ 保持浮动。 */
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   XMouseButton_LeftButton, XMouseButton_LeftButton,
                   origin.x + 1, origin.y + 8);
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                   XMouseButton_LeftButton, origin.x + 900, origin.y + 700);
    XQ_CHECK(XToolBar_isFloating(bar));
    xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                   XMouseButton_LeftButton, XMouseButton_NoButton,
                   winOrigin.x + 400, winOrigin.y + 300);
    XQ_CHECK(XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 1);

    /* 浮动不是死锁：再拖到顶部落点（纵外 1/3）⇒ 归位。 */
    {
        XPoint floatOrigin = XWidget_mapToGlobal((XWidget*)bar, &zero);
        xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                       XMouseButton_LeftButton, XMouseButton_LeftButton,
                       floatOrigin.x + 1, floatOrigin.y + 8);
        xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_MOVE,
                       XMouseButton_NoButton, XMouseButton_LeftButton,
                       floatOrigin.x + 150, floatOrigin.y + 150);
        xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                       XMouseButton_LeftButton, XMouseButton_NoButton,
                       winOrigin.x + 400, winOrigin.y + 60);
    }
    XQ_CHECK(!XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 2);

    XClassDelete(win);
}
#endif /* XMAINWINDOW_ON */

/* ==================== ⑦ 派生主窗宿主：plug 落点与基类同 Qt ============ */

#if XMAINWINDOW_ON
/* 派生主窗（拖拽面）：登记照 XClassAlignTest.c 的 XQClassDerived 套路。
 * Qt 的落点 plug 由 QToolBarLayout::movable() 的
 * `qobject_cast<QMainWindow*>(parentWidget())` 门控
 * （qtoolbarlayout.cpp:217-218），endDrag 归位走
 * QMainWindowLayout::hover 的落点分区 + isAreaAllowed
 * （qmainwindowlayout.cpp:3121-3127）——**派生主窗同样命中**；X 侧
 * xtb_handleDragRelease 的 plug 分支判宿主必须走
 * XObject_isA_class（qobject_cast 等价，XObject.h:287-293），
 * 旧的全等判据会把派生宿主误入「释放点在宿主矩形内即归位」旧路
 * （中央带非法落点也被吞）。 */
XCLASS_DEFINE_BEGING(XTBDragDerivedMW)
XCLASS_DEFINE_EXTEND_END(XTBDragDerivedMW, XMainWindow)

typedef struct XTBDragDerivedMW
{
    XMainWindow m_base;
} XTBDragDerivedMW;

static XVtable* XTBDragDerivedMW_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XTBDragDerivedMW)
    XVTABLE_INHERIT_XCLASS(XMainWindow);
    return XVTABLE_DEFAULT;
}

static XTBDragDerivedMW* XTBDragDerivedMW_create(void)
{
    XTBDragDerivedMW* d = (XTBDragDerivedMW*)XMemory_malloc(
        sizeof(XTBDragDerivedMW), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!d) return NULL;
    XMainWindow_init(&d->m_base, NULL, 0);
    XClassGetVtable(d) = XTBDragDerivedMW_class_init();
    Set_Class_Memory(d, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(d, true);
    return d;
}

XQ_TEST(XToolBarDrag, derivedHostPlugLandingFollowsQt)
{
    XTBDragDerivedMW* dwin = XTBDragDerivedMW_create();
    XMainWindow* win;
    XToolBar* bar;
    XWidget* host;
    XPoint origin;
    XPoint zero;
    XPoint winOrigin;
    XQ_REQUIRE(dwin != NULL);
    win = (XMainWindow*)dwin;
    /* 前置实证：派生类表沿父链命中 XMainWindow，但表指针与基类**不等**
     * （旧全等判据漏派生宿主的根因）。 */
    XQ_CHECK(XObject_isA_class((XObject*)dwin, XMainWindow_class_init()));
    XQ_CHECK(XClassGetVtable((XObject*)dwin) != XMainWindow_class_init());
    XWidget_setGeometry((XWidget*)win, 0, 0, 800, 600);
    XWidget_show((XWidget*)win);
    bar = (XToolBar*)XMainWindow_addToolBar_3(win, "tb");
    XQ_REQUIRE(bar != NULL);
    host = (XWidget*)bar;
    xtbDragResetSignals();
    xtbDragConnect(bar);
    XPoint_init(&zero, 0, 0);
    origin = XWidget_mapToGlobal(host, &zero);
    winOrigin = XWidget_mapToGlobal((XWidget*)win, &zero);

    /* 拖出成浮动，释放点 = 中央带（800x600 双中带 (400,300)，同
     * dropCenterBandStaysFloating）⇒ plug 失败 ⇒ 保持浮动——派生宿主
     * 不落「矩形内即归位」旧路（非法落点不吞）。 */
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   XMouseButton_LeftButton, XMouseButton_LeftButton,
                   origin.x + 1, origin.y + 8);
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                   XMouseButton_LeftButton, origin.x + 900, origin.y + 700);
    XQ_CHECK(XToolBar_isFloating(bar));
    xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                   XMouseButton_LeftButton, XMouseButton_NoButton,
                   winOrigin.x + 400, winOrigin.y + 300);
    XQ_CHECK(XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 1);

    /* 浮动不是死锁：再拖到顶部落点（纵外 1/3）⇒ plug 成功归位
     * （XMainWindow_plugToolBarAt + updateDockLayout 对派生宿主同样
     * 生效）。 */
    {
        XPoint floatOrigin = XWidget_mapToGlobal((XWidget*)bar, &zero);
        xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                       XMouseButton_LeftButton, XMouseButton_LeftButton,
                       floatOrigin.x + 1, floatOrigin.y + 8);
        xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_MOVE,
                       XMouseButton_NoButton, XMouseButton_LeftButton,
                       floatOrigin.x + 150, floatOrigin.y + 150);
        xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                       XMouseButton_LeftButton, XMouseButton_NoButton,
                       winOrigin.x + 400, winOrigin.y + 60);
    }
    XQ_CHECK(!XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 2);
    XQ_CHECK(!g_dragLastTopLevel);

    XClassDelete(win);
}
#endif /* XMAINWINDOW_ON */

/* ============ ⑧ 拖动中宿主销毁：m_dragHost 摘链，move/release 不悬垂 ==== */

#if XMAINWINDOW_ON
XQ_TEST(XToolBarDrag, hostDestroyedMidDragNoDangling)
{
    /* [SP-08 复核补锁] 起拖时 m_dragHost 快照宿主（XToolBar.c:543），
     * 浮出后工具栏已脱离宿主控件树（parent==NULL，XToolBar_setDockHost
     * 注释）；宿主析构时 destroyed 槽若只清 m_dockHost，后续 move 的
     * XObject_isA_class 与 release 的 plug 分支会解引用已释放宿主
     * （UAF）。Qt 侧 endDrag 每次按 q->parentWidget() 现取宿主
     * （qtoolbar.cpp:213-216）、不缓存裸指针 ⇒ 本库以 destroyed 信号
     * 同时摘 m_dragHost 等价 QPointer 语义（XToolBar.c:407-431）。
     * 锁：宿主销毁后 m_dragHost/m_dockHost 均为 NULL，后续 move/release
     * 不再触碰宿主、工具栏保持浮动。 */
    XMainWindow* win = XMainWindow_create(NULL, 0);
    XToolBar* bar;
    XWidget* host;
    XPoint origin;
    XPoint zero;
    XQ_REQUIRE(win != NULL);
    XWidget_setGeometry((XWidget*)win, 0, 0, 800, 600);
    XWidget_show((XWidget*)win);
    bar = (XToolBar*)XMainWindow_addToolBar_3(win, "tb");
    XQ_REQUIRE(bar != NULL);
    host = (XWidget*)bar;
    xtbDragResetSignals();
    xtbDragConnect(bar);
    XPoint_init(&zero, 0, 0);
    origin = XWidget_mapToGlobal(host, &zero);

    /* 拖出成浮动：拖动序列仍在进行（m_dragging 真、m_dragHost==win），
     * 工具栏 parent==NULL 已脱离宿主控件树。 */
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   XMouseButton_LeftButton, XMouseButton_LeftButton,
                   origin.x + 1, origin.y + 8);
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                   XMouseButton_LeftButton, origin.x + 900, origin.y + 700);
    XQ_CHECK(XToolBar_isFloating(bar));
    XQ_CHECK(bar->m_dragHost == (XWidget*)win);
    XQ_EQ_I64(g_dragTopLevelCount, 1);

    /* 拖动未收口时销毁宿主主窗口：destroyed 槽必须把两条借用回链
     * （m_dragHost / m_dockHost）一并摘成 NULL（红判据：只清
     * m_dockHost 的旧实现此处 m_dragHost 仍悬垂指向已释放 win）。 */
    XClassDelete(win);
    XQ_CHECK(bar->m_dragHost == NULL);
    XQ_CHECK(bar->m_dockHost == NULL);

    /* 后续 move/release 不得再经已释放宿主（m_dragHost==NULL ⇒ 跳过
     * updateDockLayout/plug）；无宿主可归位 ⇒ 保持浮动。
     * 红态（旧实现仍悬垂）跳过事件注入，避免测试进程在 UAF 上崩溃而
     * 吞掉同批其余用例。 */
    if (bar->m_dragHost == NULL) {
        XPoint floatOrigin = XWidget_mapToGlobal((XWidget*)bar, &zero);
        xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_MOVE,
                       XMouseButton_NoButton, XMouseButton_LeftButton,
                       floatOrigin.x + 120, floatOrigin.y + 120);
        xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                       XMouseButton_LeftButton, XMouseButton_NoButton,
                       floatOrigin.x + 200, floatOrigin.y + 200);
    }
    XQ_CHECK(XToolBar_isFloating(bar));
    XQ_EQ_I64(g_dragTopLevelCount, 1);

    /* 浮动工具栏 parent==NULL，不随主窗析构回收——显式释放。 */
    XClassDelete(bar);
}
#endif /* XMAINWINDOW_ON */

/* ========== ⑨ 普通父容器销毁：任意 parent 变化也摘链（SP-08 leftover②） == */

/* [FIX-UAF 2026-12-05] 工具栏可被 parent 到**非 XMainWindow** 的普通容器
 * （demo xgui_window_demo.c:7119 的 mbPage 形态）。此时 setDockHost 从未
 * 被调用，浮出拖动中 m_dragHost 快照该容器；容器析构若没有 destroyed
 * 监听 ⇒ move 的 XObject_isA_class（XToolBar.c:612-615）与 release 的宿主
 * 分支（XToolBar.c:650）解引用已释放内存，与 test ⑧ 同族 UAF。本用例锁
 * 两条建链路径：①构造时带 parent（init 建链）；②构造后 XWidget_setParent
 * 换父（PARENT_CHANGE 钩子建链）。红态（m_dragHost 仍悬垂）跳过事件注入，
 * 避免测试进程在 UAF 上崩溃而吞掉同批其余用例。 */
XQ_TEST(XToolBarDrag, plainParentDestroyedMidDragNoDangling)
{
    /* ① 构造即挂普通容器（XToolBar_init 的 parent 参数）。 */
    {
        XWidget* page = XWidget_create(NULL, 0);
        XToolBar* bar;
        XWidget* host;
        XPoint origin;
        XPoint zero;
        XQ_REQUIRE(page != NULL);
        XWidget_setGeometry(page, 0, 0, 800, 600);
        XWidget_show(page);
        bar = XToolBar_create(page, 0);
        XQ_REQUIRE(bar != NULL);
        /* 构造期就应挂上父容器的 destroyed 监听并登记宿主回链。 */
        XQ_CHECK(bar->m_dockHost == page);
        host = (XWidget*)bar;
        xtbDragResetSignals();
        xtbDragConnect(bar);
        XPoint_init(&zero, 0, 0);
        origin = XWidget_mapToGlobal(host, &zero);

        /* 拖出成浮动：m_dragHost 快照普通容器 page，工具栏已脱离其控件树。 */
        xtbDragPointer(host, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                       XMouseButton_LeftButton, XMouseButton_LeftButton,
                       origin.x + 1, origin.y + 8);
        xtbDragPointer(host, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                       XMouseButton_LeftButton,
                       origin.x + 900, origin.y + 700);
        XQ_CHECK(XToolBar_isFloating(bar));
        XQ_CHECK(bar->m_dragHost == page);
        XQ_EQ_I64(g_dragTopLevelCount, 1);

        /* 拖动未收口时销毁普通父容器：destroyed 监听须把两条借用回链
         * 一并摘成 NULL（红判据：旧实现 m_dockHost 本为 NULL、m_dragHost
         * 仍悬垂指向已释放 page）。 */
        XClassDelete(page);
        XQ_CHECK(bar->m_dragHost == NULL);
        XQ_CHECK(bar->m_dockHost == NULL);

        if (bar->m_dragHost == NULL) {
            XPoint floatOrigin = XWidget_mapToGlobal((XWidget*)bar, &zero);
            xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_MOVE,
                           XMouseButton_NoButton, XMouseButton_LeftButton,
                           floatOrigin.x + 120, floatOrigin.y + 120);
            xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                           XMouseButton_LeftButton, XMouseButton_NoButton,
                           floatOrigin.x + 200, floatOrigin.y + 200);
        }
        XQ_CHECK(XToolBar_isFloating(bar));
        XQ_EQ_I64(g_dragTopLevelCount, 1);

        /* 浮动工具栏 parent==NULL，不随容器析构回收——显式释放。 */
        XClassDelete(bar);
    }
    /* ② 构造后换父：走 PARENT_CHANGE 钩子（任意 parent 变化）。 */
    {
        XWidget* page = XWidget_create(NULL, 0);
        XToolBar* bar;
        XWidget* host;
        XPoint origin;
        XPoint zero;
        XQ_REQUIRE(page != NULL);
        XWidget_setGeometry(page, 0, 0, 800, 600);
        XWidget_show(page);
        bar = XToolBar_create(NULL, 0);
        XQ_REQUIRE(bar != NULL);
        XWidget_setParent((XWidget*)bar, page, 0);
        XQ_CHECK(!XWidget_isWindow((XWidget*)bar));
        XQ_CHECK(bar->m_dockHost == page);
        host = (XWidget*)bar;
        xtbDragResetSignals();
        xtbDragConnect(bar);
        XPoint_init(&zero, 0, 0);
        origin = XWidget_mapToGlobal(host, &zero);

        xtbDragPointer(host, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                       XMouseButton_LeftButton, XMouseButton_LeftButton,
                       origin.x + 1, origin.y + 8);
        xtbDragPointer(host, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                       XMouseButton_LeftButton,
                       origin.x + 900, origin.y + 700);
        XQ_CHECK(XToolBar_isFloating(bar));
        XQ_CHECK(bar->m_dragHost == page);
        XQ_EQ_I64(g_dragTopLevelCount, 1);

        XClassDelete(page);
        XQ_CHECK(bar->m_dragHost == NULL);
        XQ_CHECK(bar->m_dockHost == NULL);

        if (bar->m_dragHost == NULL) {
            XPoint floatOrigin = XWidget_mapToGlobal((XWidget*)bar, &zero);
            xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_MOVE,
                           XMouseButton_NoButton, XMouseButton_LeftButton,
                           floatOrigin.x + 120, floatOrigin.y + 120);
            xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                           XMouseButton_LeftButton, XMouseButton_NoButton,
                           floatOrigin.x + 200, floatOrigin.y + 200);
        }
        XQ_CHECK(XToolBar_isFloating(bar));
        XQ_EQ_I64(g_dragTopLevelCount, 1);
        XClassDelete(bar);
    }
}

/* ====== ⑩ 拖动中程序化换父：旧宿主销毁不得留下悬垂 m_dragHost（残余 UAF） == */

/* [FIX-UAF 复核 2026-12-05] 拖起后 m_dragHost 快照旧父 A；若拖动序列中
 * 程序化把工具栏换父到 B，PARENT_CHANGE 会把 A 的 destroyed 监听摘到 B
 * （XToolBar_setDockHost 先断旧链）。此时若 m_dragHost 仍快照 A，A 之后
 * 析构就无人摘链 ⇒ move 的 XObject_isA_class（XToolBar.c:619-622）与
 * release 的宿主分支（XToolBar.c:657 起）解引用已释放 A。修法：
 * m_dragging 期间 m_dragHost 跟随现父（Qt endDrag 每次 parentWidget()
 * 现取，qtoolbar.cpp:213-216）。红态（m_dragHost 仍为 A）跳过事件注入，
 * 避免测试进程在 UAF 上崩溃而吞掉同批其余用例。 */
XQ_TEST(XToolBarDrag, midDragReparentThenOldHostDestroyedNoDangling)
{
    XWidget* pageA = XWidget_create(NULL, 0);
    XWidget* pageB = XWidget_create(NULL, 0);
    XToolBar* bar;
    XWidget* host;
    XPoint origin;
    XPoint zero;
    XQ_REQUIRE(pageA != NULL);
    XQ_REQUIRE(pageB != NULL);
    XWidget_setGeometry(pageA, 0, 0, 800, 600);
    XWidget_show(pageA);
    XWidget_setGeometry(pageB, 0, 0, 800, 600);
    XWidget_show(pageB);
    bar = XToolBar_create(pageA, 0);
    XQ_REQUIRE(bar != NULL);
    host = (XWidget*)bar;
    xtbDragResetSignals();
    xtbDragConnect(bar);
    XPoint_init(&zero, 0, 0);
    origin = XWidget_mapToGlobal(host, &zero);

    /* 起拖（尚未浮出）：m_dragHost 快照旧父 A。 */
    xtbDragPointer(host, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   XMouseButton_LeftButton, XMouseButton_LeftButton,
                   origin.x + 1, origin.y + 8);
    XQ_CHECK(bar->m_dragHost == pageA);

    /* 拖动序列进行中程序化换父 A -> B：监听随 setDockHost 移到 B，
     * m_dragHost 必须同时跟随现父 B（红判据：旧实现仍指向 A）。 */
    XWidget_setParent((XWidget*)bar, pageB, 0);
    XQ_CHECK(bar->m_dragHost == pageB);
    XQ_CHECK(bar->m_dockHost == pageB);

    /* 旧父 A 销毁：A 上已无监听；若 m_dragHost 仍快照 A 即悬垂。 */
    XClassDelete(pageA);
    XQ_CHECK(bar->m_dragHost == pageB);
    XQ_CHECK(bar->m_dockHost == pageB);

    /* 安全态再走完拖动：越阈值浮出、释放点远在 B 外 ⇒ 保持浮动不崩。 */
    if (bar->m_dragHost == pageB) {
        origin = XWidget_mapToGlobal(host, &zero);
        xtbDragPointer(host, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                       XMouseButton_LeftButton,
                       origin.x + 900, origin.y + 700);
        XQ_CHECK(XToolBar_isFloating(bar));
        XQ_EQ_I64(g_dragTopLevelCount, 1);
        {
            XPoint floatOrigin = XWidget_mapToGlobal((XWidget*)bar, &zero);
            xtbDragPointer((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                           XMouseButton_LeftButton, XMouseButton_NoButton,
                           floatOrigin.x + 500, floatOrigin.y + 500);
        }
        XQ_CHECK(XToolBar_isFloating(bar));
        XQ_EQ_I64(g_dragTopLevelCount, 1);
    }

    /* 浮动工具栏 parent==NULL，不随 B 析构回收——先删栏再删 B。 */
    XClassDelete(bar);
    XClassDelete(pageB);
}

#endif /* XGUI_ON && ... */
