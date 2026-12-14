/******************************************************************************
 * @file       xgui_demo_apitest_containers.c
 * @brief      控件 API 测试族：containers（容器族）。
 * @details    覆盖 XTabBar / XTabWidget / XStackedWidget / XSplitter /
 *             XScrollArea / XScrollBar / XAbstractScrollArea / XToolBox /
 *             XMdiArea（含 XMdiSubWindow）/ XDockWidget / XMainWindow
 *             十一个控件类的公开 API（对标 Qt 6.8.3 同名控件）：
 *             - 属性 setter/getter 往返一致；
 *             - Qt 6.8.3 对齐默认值（有文档依据的直接断言，无依据的写
 *               注释不硬断言防误报）；
 *             - 信号发射与状态迁移（currentChanged/tabMoved/clicked/
 *               valueChanged/splitterMoved 等经 XObject_event_base 直发
 *               合成事件或槽调用触发，与真实输入同路径）；
 *             - 边界（空串/NULL/0/极大值/重复 set/未 show 直接调 API）。
 *             全套件无头运行：控件栈上构造、从不 show（契约「控件不
 *             show 也可调绝大多数 API」口径），注入坐标一律控件本地
 *             坐标；几何/map 状态可断言，渲染效果不在断言职责内。
 * @note       文件所有权：仅本翻译单元，不改契约头、主文件与 Src/。
 * @author     XinYueC 团队
 ******************************************************************************/
#include <string.h>
#include "XObject_Protected.h"

#include "xgui_demo_apitest.h"

#include "XObject.h"
#include "XEvent.h"
#include "XVarList.h"
#include "XString.h"
#if XWIDGET_ON
#include "XAlignment.h"
#endif

#if XWIDGET_ON && XTABBAR_ON
#include "XTabBar.h"
#endif
#if XWIDGET_ON && XTABBAR_ON && XTABWIDGET_ON
#include "XTabWidget.h"
#include "XCoreApplication.h" /* sendPostedEvents：无头套件显式冲刷 DeferredDelete。 */
#endif
#if XWIDGET_ON && XSTATUSBAR_ON
#include "XStatusBar.h"
#include "XCoreApplication.h" /* processEvents：消息超时定时器实走派发。 */
#include "XDateTime.h"       /* 忙等泵的墙钟上界。 */
#endif
#if XWIDGET_ON && XFRAME_ON && XLAYOUT_ON && XLAYOUT_STACKED_ON && \
    XSTACKEDWIDGET_ON
#include "XStackedWidget.h"
#endif
#if XWIDGET_ON && XFRAME_ON && XSPLITTER_ON
#include "XSplitter.h"
#include "XSplitterHandle.h" /* [rename 2026-10-18] handle() 返回把手部件
                             * 完整类型，几何经 XWidget_geometry 读回。 */
#if XSTYLE_ON
#include "XStyle.h" /* [对齐 2026-10-18] PM_SplitterWidth 哨兵回落断言。 */
#endif
#endif
#if XByteArray_ON /* [死宏修正 2026-10-18] 误拼 XBYTEARRAY_ON 使本块与
                   * F 区 8 条快照断言从未编译（审计 1018 登记），改回
                   * XByteArray.h:33 的正确拼写。 */
#include "XByteArray.h"
#endif
#if XWIDGET_ON && XFRAME_ON && XSCROLLBAR_ON && XABSTRACTSCROLLAREA_ON && \
    XSCROLLAREA_ON
#include "XScrollArea.h"
#endif
#if XWIDGET_ON && XABSTRACTSLIDER_ON && XSCROLLBAR_ON
#include "XScrollBar.h"
#endif
#if XWIDGET_ON && XFRAME_ON && XSCROLLBAR_ON && XABSTRACTSCROLLAREA_ON
#include "XAbstractScrollArea.h"
#endif
#if XWIDGET_ON && XFRAME_ON && XTOOLBOX_ON
#include "XToolBox.h"
#endif
#if XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XMDIAREA_ON
#include "XMdiArea.h"
#endif
#if XWIDGET_ON && XDOCKWIDGET_ON
#include "XDockWidget.h"
#endif
#if XACTION_ON
#include "XAction.h"
#endif
#if XWIDGET_ON && XMAINWINDOW_ON
#include "XMainWindow.h"
#endif
#if XMENUBAR_ON
#include "XMenuBar.h"
#endif
#if XTOOLBAR_ON
#include "XToolBar.h"
#endif
#if XMENU_ON
#include "XMenu.h"
#endif
#if XWIDGET_ON && XABSTRACTBUTTON_ON
#include "XAbstractButton.h"
#endif
#if XWINDOWEVENT_ON
#include "XWindowEvent.h"
#endif
#if XWIDGET_ON && XFOCUSFRAME_ON
#include "XFocusFrame.h"
#endif

/* ==================== 信号记录器（对标 QSignalSpy 的最小等价物） ==================== */

/*---- XTabBar：currentChanged/tabBarClicked/tabBarDoubleClicked/tabMoved/tabCloseRequested ---- */
#if XWIDGET_ON && XTABBAR_ON
static int g_tbCurrentChanged;
static int g_tbLastCurrent;
static int g_tbClicked;
static int g_tbLastClicked;
static int g_tbDoubleClicked;
static int g_tbMoved;
static int g_tbMovedFrom;
static int g_tbMovedTo;
static int g_tbCloseRequested;
static int g_tbLastClose;

static void ctb_tbReset(void)
{
    g_tbCurrentChanged = 0;
    g_tbLastCurrent = -100;
    g_tbClicked = 0;
    g_tbLastClicked = -100;
    g_tbDoubleClicked = 0;
    g_tbMoved = 0;
    g_tbMovedFrom = -100;
    g_tbMovedTo = -100;
    g_tbCloseRequested = 0;
    g_tbLastClose = -100;
}

static void ctb_tbCurrentSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, index);
    ++g_tbCurrentChanged;
    g_tbLastCurrent = index;
}
static void ctb_tbClickedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, index);
    ++g_tbClicked;
    g_tbLastClicked = index;
}
static void ctb_tbDoubleClickedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, index);
    ++g_tbDoubleClicked;
}
static void ctb_tbMovedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_2(args, int, from, int, to);
    ++g_tbMoved;
    g_tbMovedFrom = from;
    g_tbMovedTo = to;
}
static void ctb_tbCloseSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, index);
    ++g_tbCloseRequested;
    g_tbLastClose = index;
}

static void ctb_tbConnect(XObject* sender)
{
    XObject_connect(sender, XSignal(XTabBar_currentChanged_signal),
                      sender, ctb_tbCurrentSlot, XConnectionType_Direct);
    XObject_connect(sender, XSignal(XTabBar_tabBarClicked_signal),
                      sender, ctb_tbClickedSlot, XConnectionType_Direct);
    XObject_connect(sender, XSignal(XTabBar_tabBarDoubleClicked_signal),
                      sender, ctb_tbDoubleClickedSlot,
                      XConnectionType_Direct);
    XObject_connect(sender, XSignal(XTabBar_tabMoved_signal),
                      sender, ctb_tbMovedSlot, XConnectionType_Direct);
    XObject_connect(sender, XSignal(XTabBar_tabCloseRequested_signal),
                      sender, ctb_tbCloseSlot, XConnectionType_Direct);
}
#endif /* XWIDGET_ON && XTABBAR_ON */

/*---- XTabWidget：currentChanged/tabBarClicked/tabCloseRequested ---- */
#if XWIDGET_ON && XTABBAR_ON && XTABWIDGET_ON
static int g_twCurrentChanged;
static int g_twLastCurrent;
static int g_twBarClicked;
static int g_twCloseRequested;
static int g_twLastClose;

static void ctb_twReset(void)
{
    g_twCurrentChanged = 0;
    g_twLastCurrent = -100;
    g_twBarClicked = 0;
    g_twCloseRequested = 0;
    g_twLastClose = -100;
}

static void ctb_twCurrentSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, index);
    ++g_twCurrentChanged;
    g_twLastCurrent = index;
}
static void ctb_twClickedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, index);
    ++g_twBarClicked;
}
static void ctb_twCloseSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, index);
    ++g_twCloseRequested;
    g_twLastClose = index;
}

static void ctb_twConnect(XObject* sender)
{
    XObject_connect(sender, XSignal(XTabWidget_currentChanged_signal),
                      sender, ctb_twCurrentSlot, XConnectionType_Direct);
    XObject_connect(sender, XSignal(XTabWidget_tabBarClicked_signal),
                      sender, ctb_twClickedSlot, XConnectionType_Direct);
    XObject_connect(sender,
                      XSignal(XTabWidget_tabCloseRequested_signal),
                      sender, ctb_twCloseSlot, XConnectionType_Direct);
}
#endif /* XWIDGET_ON && XTABBAR_ON && XTABWIDGET_ON */

/*---- XStackedWidget：currentChanged/widgetRemoved ---- */
#if XWIDGET_ON && XFRAME_ON && XLAYOUT_ON && XLAYOUT_STACKED_ON && \
    XSTACKEDWIDGET_ON
static int g_swCurrentChanged;
static int g_swLastCurrent;
static int g_swWidgetRemoved;
static int g_swLastRemoved;

static void ctb_swReset(void)
{
    g_swCurrentChanged = 0;
    g_swLastCurrent = -100;
    g_swWidgetRemoved = 0;
    g_swLastRemoved = -100;
}

static void ctb_swCurrentSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, index);
    ++g_swCurrentChanged;
    g_swLastCurrent = index;
}
static void ctb_swRemovedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, index);
    ++g_swWidgetRemoved;
    g_swLastRemoved = index;
}

static void ctb_swConnect(XObject* sender)
{
    XObject_connect(sender,
                      XSignal(XStackedWidget_currentChanged_signal),
                      sender, ctb_swCurrentSlot, XConnectionType_Direct);
    XObject_connect(sender,
                      XSignal(XStackedWidget_widgetRemoved_signal),
                      sender, ctb_swRemovedSlot, XConnectionType_Direct);
}
#endif /* XSTACKEDWIDGET_ON 守卫组 */

/*---- XStatusBar：messageChanged（showMessage 超时/同文早退采样） ---- */
#if XWIDGET_ON && XSTATUSBAR_ON
/** @brief 定时器到期驱动：墙钟走满 ms 内持续泵送（原「忙等绕过」折中
 *  已废弃——2026-11-01 maxtime 兑现根修后，processEventsWithMaxTime
 *  按 deadline 真实等待+泵送，定时器随真实时间兑现，直接委托即可）。 */
static void ctb_pumpMs(int ms)
{
    XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, ms);
}

static int g_sbmMessageChanged;
static int g_sbmLastLen;

static void ctb_sbmReset(void)
{
    g_sbmMessageChanged = 0;
    g_sbmLastLen = -1;
}

static void ctb_sbmMessageSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XString*, text);
    ++g_sbmMessageChanged;
    g_sbmLastLen = text ? (int)XString_size((const XContainer*)text) : 0;
}

static void ctb_sbmConnect(XObject* sender)
{
    XObject_connect(sender,
                      XSignal(XStatusBar_messageChanged_signal),
                      sender, ctb_sbmMessageSlot, XConnectionType_Direct);
}
#endif /* XWIDGET_ON && XSTATUSBAR_ON */

/*---- XObject：destroyed（所有权移交销毁采样） ---- */
static int g_ctbDestroyed;

static void ctb_destroyedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_ctbDestroyed;
}

/*---- XScrollBar：valueChanged/actionTriggered/sliderPressed/sliderReleased ---- */
#if XWIDGET_ON && XABSTRACTSLIDER_ON && XSCROLLBAR_ON
static int g_sbValueChanged;
static int g_sbLastValue;
static int g_sbActionTriggered;
static int g_sbLastAction;
static int g_sbPressed;
static int g_sbReleased;

static void ctb_sbReset(void)
{
    g_sbValueChanged = 0;
    g_sbLastValue = -100;
    g_sbActionTriggered = 0;
    g_sbLastAction = -100;
    g_sbPressed = 0;
    g_sbReleased = 0;
}

static void ctb_sbValueSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, value);
    ++g_sbValueChanged;
    g_sbLastValue = value;
}
static void ctb_sbActionSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, action);
    ++g_sbActionTriggered;
    g_sbLastAction = action;
}
static void ctb_sbPressedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_sbPressed;
}
static void ctb_sbReleasedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_sbReleased;
}

static void ctb_sbConnect(XObject* sender)
{
    XObject_connect(sender,
                      XSignal(XAbstractSlider_valueChanged_signal),
                      sender, ctb_sbValueSlot, XConnectionType_Direct);
    XObject_connect(sender,
                      XSignal(XAbstractSlider_actionTriggered_signal),
                      sender, ctb_sbActionSlot, XConnectionType_Direct);
    XObject_connect(sender,
                      XSignal(XAbstractSlider_sliderPressed_signal),
                      sender, ctb_sbPressedSlot, XConnectionType_Direct);
    XObject_connect(sender,
                      XSignal(XAbstractSlider_sliderReleased_signal),
                      sender, ctb_sbReleasedSlot, XConnectionType_Direct);
}
#endif /* XWIDGET_ON && XABSTRACTSLIDER_ON && XSCROLLBAR_ON */

/*---- XToolBox：currentChanged ---- */
#if XWIDGET_ON && XFRAME_ON && XTOOLBOX_ON
static int g_tboxCurrentChanged;
static int g_tboxLastCurrent;

static void ctb_tboxReset(void)
{
    g_tboxCurrentChanged = 0;
    g_tboxLastCurrent = -100;
}

static void ctb_tboxCurrentSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, index);
    ++g_tboxCurrentChanged;
    g_tboxLastCurrent = index;
}

static void ctb_tboxConnect(XObject* sender)
{
    XObject_connect(sender, XSignal(XToolBox_currentChanged_signal),
                      sender, ctb_tboxCurrentSlot, XConnectionType_Direct);
}
#endif /* XWIDGET_ON && XFRAME_ON && XTOOLBOX_ON */

/*---- XMdiArea/XMdiSubWindow：subWindowActivated/aboutToActivate/windowStateChanged ---- */
#if XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XMDIAREA_ON
static int g_mdiActivated;
static XMdiSubWindow* g_mdiLastActivated;
static int g_mdiAboutToActivate;
static int g_mdiStateChanged;

static void ctb_mdiReset(void)
{
    g_mdiActivated = 0;
    g_mdiLastActivated = NULL;
    g_mdiAboutToActivate = 0;
    g_mdiStateChanged = 0;
}

static void ctb_mdiActivatedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XMdiSubWindow*, window);
    ++g_mdiActivated;
    g_mdiLastActivated = (XMdiSubWindow*)window;
}
static void ctb_mdiAboutSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_mdiAboutToActivate;
}
static void ctb_mdiStateSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_2(args, int, oldState, int, newState);
    (void)oldState;
    (void)newState;
    ++g_mdiStateChanged;
}

static void ctb_mdiConnectArea(XObject* sender)
{
    XObject_connect(sender, XSignal(XMdiArea_subWindowActivated_signal),
                      sender, ctb_mdiActivatedSlot, XConnectionType_Direct);
}
static void ctb_mdiConnectSub(XObject* sender)
{
    XObject_connect(sender,
                      XSignal(XMdiSubWindow_aboutToActivate_signal),
                      sender, ctb_mdiAboutSlot, XConnectionType_Direct);
    XObject_connect(sender,
                      XSignal(XMdiSubWindow_windowStateChanged_signal),
                      sender, ctb_mdiStateSlot, XConnectionType_Direct);
}
#endif /* XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XMDIAREA_ON */

/*---- XDockWidget：featuresChanged/topLevelChanged/allowedAreasChanged ---- */
#if XWIDGET_ON && XDOCKWIDGET_ON
static int g_dkFeaturesChanged;
static int g_dkLastFeatures;
static int g_dkTopLevelChanged;
static bool g_dkLastTopLevel;
static int g_dkAllowedChanged;
static int g_dkLastAllowed;

static void ctb_dkReset(void)
{
    g_dkFeaturesChanged = 0;
    g_dkLastFeatures = -100;
    g_dkTopLevelChanged = 0;
    g_dkLastTopLevel = false;
    g_dkAllowedChanged = 0;
    g_dkLastAllowed = -100;
}

static void ctb_dkFeaturesSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, features);
    ++g_dkFeaturesChanged;
    g_dkLastFeatures = features;
}
static void ctb_dkTopLevelSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, bool, topLevel);
    ++g_dkTopLevelChanged;
    g_dkLastTopLevel = topLevel;
}
static void ctb_dkAllowedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, areas);
    ++g_dkAllowedChanged;
    g_dkLastAllowed = areas;
}

static void ctb_dkConnect(XObject* sender)
{
    XObject_connect(sender, XSignal(XDockWidget_featuresChanged_signal),
                      sender, ctb_dkFeaturesSlot, XConnectionType_Direct);
    XObject_connect(sender,
                      XSignal(XDockWidget_topLevelChanged_signal),
                      sender, ctb_dkTopLevelSlot, XConnectionType_Direct);
    XObject_connect(sender,
                      XSignal(XDockWidget_allowedAreasChanged_signal),
                      sender, ctb_dkAllowedSlot, XConnectionType_Direct);
}
#endif /* XWIDGET_ON && XDOCKWIDGET_ON */

/*---- XMainWindow：iconSizeChanged/toolButtonStyleChanged/tabifiedDockWidgetActivated ---- */
#if XWIDGET_ON && XMAINWINDOW_ON
static int g_mwIconSizeChanged;
static int g_mwLastIconSize;
static int g_mwStyleChanged;
static int g_mwLastStyle;
static int g_mwTabifiedActivated;

static void ctb_mwReset(void)
{
    g_mwIconSizeChanged = 0;
    g_mwLastIconSize = -100;
    g_mwStyleChanged = 0;
    g_mwLastStyle = -100;
    g_mwTabifiedActivated = 0;
}

static void ctb_mwIconSizeSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_2(args, int, width, int, height);
    ++g_mwIconSizeChanged;
    g_mwLastIconSize = width;
    (void)height;
}
static void ctb_mwStyleSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, style);
    ++g_mwStyleChanged;
    g_mwLastStyle = style;
}
static void ctb_mwTabifiedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_mwTabifiedActivated;
}

static void ctb_mwConnect(XObject* sender)
{
    XObject_connect(sender,
                      XSignal(XMainWindow_iconSizeChanged_signal),
                      sender, ctb_mwIconSizeSlot, XConnectionType_Direct);
    XObject_connect(sender,
                      XSignal(XMainWindow_toolButtonStyleChanged_signal),
                      sender, ctb_mwStyleSlot, XConnectionType_Direct);
    XObject_connect(sender,
                      XSignal(XMainWindow_tabifiedDockWidgetActivated_signal),
                      sender, ctb_mwTabifiedSlot, XConnectionType_Direct);
}
#endif /* XWIDGET_ON && XMAINWINDOW_ON */

/* ==================== 合成事件注入（XObject_event_base 直发，与真实输入同路径） ==================== */

#if XWIDGET_ON
static void ctb_injectMouse(XWidget* target, XEventType type, int x, int y)
{
    XMouseEvent me;
    XPoint pos;
    if (!target) return;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, type, XMouseButton_LeftButton, 0, pos);
    XObject_event_base((XObject*)target, (XEvent*)&me);
}
#endif /* XWIDGET_ON */

#if XWIDGET_ON && XABSTRACTSLIDER_ON && XSCROLLBAR_ON
/** @brief 注入一次键盘按键（对标 QKeyEvent 直发；滚动条基类键盘步进）。 */
static void ctb_injectKey(XWidget* target, XEventType type, int key)
{
    XKeyEvent ke;
    if (!target) return;
    XKeyEvent_init(&ke, type, key, 0);
    XObject_event_base((XObject*)target, (XEvent*)&ke);
}

#if XWINDOWEVENT_ON
/** @brief 注入一次滚轮事件（angleDelta.y 为主，对标 QWheelEvent）。 */
static void ctb_injectWheel(XWidget* target, int angleY)
{
    XWheelEvent we;
    XPoint pos;
    XPoint gpos;
    XPoint delta;
    if (!target) return;
    XPoint_init(&pos, 5, 5);
    XPoint_init(&gpos, 5, 5);
    XPoint_init(&delta, 0, angleY);
    XWheelEvent_init(&we, XEVENT_TYPE_WHEEL, &pos, &gpos, &delta,
                     XMouseButton_NoButton, 0);
    XObject_event_base((XObject*)target, (XEvent*)&we);
}
#endif /* XWINDOWEVENT_ON */
#endif /* XWIDGET_ON && XABSTRACTSLIDER_ON && XSCROLLBAR_ON */

/* ==================== XTabBar：选项卡条（对标 QTabBar） ==================== */

#if XWIDGET_ON && XTABBAR_ON

static int containers_tabbar(void)
{
    int failures = 0;
    XTabBar bar;
    XTabBar bar2;
    XTabBar bar3;
    XRect rect;
    XRect r0;
    XRect r1;
    XRect r2;
    XPoint pt; /* [P2-55] tabIndexAt 删除后组点直调 tabAt 用。 */

    /* ================================================================
     * A. 默认值（Qt 6.8 QTabBar 构造默认）。
     * ================================================================ */
    XTabBar_init(&bar, NULL, 0);
    ctb_tbConnect((XObject*)&bar);

    XAPI_EXPECT(XTabBar_count(&bar) == 0 && XTabBar_currentIndex(&bar) == -1,
                "XTabBar 空条 count=0 且 currentIndex=-1");
    XAPI_EXPECT(XTabBar_count(&bar) == 0,
                "XTabBar 空条 count=0（isEmpty 已删 P2-56）");
    XAPI_EXPECT(!XTabBar_isMovable(&bar), "XTabBar 默认 isMovable=false（Qt 同）");
    XAPI_EXPECT(!XTabBar_tabsClosable(&bar),
                "XTabBar 默认 tabsClosable=false（Qt 同）");
    XAPI_EXPECT(XTabBar_usesScrollButtons(&bar),
                "XTabBar 默认 usesScrollButtons=true（Qt 同）");
    XAPI_EXPECT(!XTabBar_documentMode(&bar),
                "XTabBar 默认 documentMode=false（Qt 同）");
    XAPI_EXPECT(XTabBar_drawBase(&bar), "XTabBar 默认 drawBase=true（Qt 同）");
    XAPI_EXPECT(XTabBar_expanding(&bar), "XTabBar 默认 expanding=true（Qt 同）");
    XAPI_EXPECT(!XTabBar_autoHide(&bar), "XTabBar 默认 autoHide=false（Qt 同）");
    XAPI_EXPECT(!XTabBar_changeCurrentOnDrag(&bar),
                "XTabBar 默认 changeCurrentOnDrag=false（Qt 同）");
    XAPI_EXPECT(XTabBar_shape(&bar) == 0,
                "XTabBar 默认 shape=Rounded(0)（Qt 同）");
    XAPI_EXPECT(XTabBar_selectionBehaviorOnRemove(&bar) == 1,
                "XTabBar 默认 selectionBehaviorOnRemove=SelectRightTab(1)"
                "（qtabbar_p.h:80；Qt 6.8 探针同值）");
    /* elideMode 的 Qt 默认值随样式（文档口径 default depends on style），
     * 不硬断言防误报；仅做 setter/getter 往返（下文 E 段）。 */
    /* iconSize 的 Qt 默认随样式；本库 0=默认尺寸占位，不硬断言默认值。 */

    /* ================================================================
     * B. 增删/当前索引与 currentChanged 信号（对标 addTab/insertTab/
     *    removeTab/setCurrentIndex；首项经 setCurrentIndex 走发射路径，
     *    qtabbar.cpp:967-971）。
     * ================================================================ */
    XAPI_EXPECT(XTabBar_addTab_2(&bar, "一") == 0,
                "XTabBar addTab 首签返回索引 0");
    XAPI_EXPECT(XTabBar_count(&bar) == 1 && XTabBar_currentIndex(&bar) == 0,
                "XTabBar 首签加入后自动成为当前页（Qt 同）");
    XAPI_EXPECT(g_tbCurrentChanged == 1 && g_tbLastCurrent == 0,
                "XTabBar 首项插入发射 currentChanged(0)（对标 qtabbar.cpp:968-969 经 setCurrentIndex）");
    XTabBar_addTab_2(&bar, "二");
    XAPI_EXPECT(XTabBar_count(&bar) == 2 && XTabBar_currentIndex(&bar) == 0,
                "XTabBar 追加第二签不改变当前页（Qt 同）");
    XAPI_EXPECT(strcmp(xapi_cstr(XTabBar_tabText_2(&bar, 1)), "二") == 0,
                "XTabBar tabText 读回追加签文本");
    XAPI_EXPECT(XTabBar_insertTab_2(&bar, 1, "插") == 1,
                "XTabBar insertTab(1) 返回实际插入位 1");
    XAPI_EXPECT(XTabBar_count(&bar) == 3 &&
                    strcmp(xapi_cstr(XTabBar_tabText_2(&bar, 1)), "插") == 0 &&
                    strcmp(xapi_cstr(XTabBar_tabText_2(&bar, 2)), "二") == 0,
                "XTabBar 中部插入后右侧文本顺移");
    XAPI_EXPECT(XTabBar_insertTab_2(&bar, 99, "越界") == 3 &&
                    XTabBar_count(&bar) == 4,
                "XTabBar insertTab 越界索引收敛为追加（Qt 同）");
    XAPI_EXPECT(XTabBar_insertTab_2(&bar, -5, "负") == 4 &&
                    XTabBar_count(&bar) == 5 &&
                    strcmp(xapi_cstr(XTabBar_tabText_2(&bar, 4)), "负") == 0,
                "XTabBar insertTab 负索引收敛为追加（对标 qtabbar.cpp:957-959 validIndex 判据）");
    XAPI_EXPECT(XTabBar_addTab_2(&bar, NULL) == -1,
                "XTabBar addTab(NULL) 返回 -1（本库契约；Qt 允许空标题）");
    XTabBar_setCurrentIndex(&bar, 2);
    XAPI_EXPECT(XTabBar_currentIndex(&bar) == 2 && g_tbCurrentChanged == 2 &&
                    g_tbLastCurrent == 2,
                "XTabBar setCurrentIndex 迁移并发射 currentChanged(2)");
    XTabBar_setCurrentIndex(&bar, 2);
    XAPI_EXPECT(g_tbCurrentChanged == 2,
                "XTabBar setCurrentIndex 同值不重发信号（Qt 同）");
    XTabBar_setCurrentIndex(&bar, 99);
    XTabBar_setCurrentIndex(&bar, -1);
    XAPI_EXPECT(XTabBar_currentIndex(&bar) == 2 && g_tbCurrentChanged == 2,
                "XTabBar setCurrentIndex 越界索引被忽略（Qt 同）");
    /* 对标 Qt 6.8 qtabbar.cpp:970-971：在当前项之前/同位插入时当前索引
     * 静默右移（不发 currentChanged）；XTabBarTest「首次添加当前=0」已
     * 同步改为 1。 */
    XTabBar_removeTab(&bar, 2);
    XAPI_EXPECT(XTabBar_count(&bar) == 4 && XTabBar_currentIndex(&bar) == 2 &&
                    strcmp(xapi_cstr(XTabBar_tabText_2(&bar, 2)), "越界") == 0,
                "XTabBar 移除当前签后按缺省 SelectRightTab 选右邻"
                "（qtabbar_p.h:80；原实现 SelectLeftTab 已迁移）");
    XTabBar_removeTab(&bar, 99);
    XTabBar_removeTab(&bar, -1);
    XAPI_EXPECT(XTabBar_count(&bar) == 4,
                "XTabBar removeTab 越界索引为无操作");
    while (XTabBar_count(&bar) > 0) XTabBar_removeTab(&bar, 0);
    XAPI_EXPECT(XTabBar_count(&bar) == 0 && XTabBar_currentIndex(&bar) == -1,
                "XTabBar 清空后 count=0 且 currentIndex=-1");

    /* ================================================================
     * C. 点击/双击/拖拽换位/关闭请求（合成鼠标事件直发，坐标为本地
     *    坐标；400px 宽 3 签为单行自然宽布局，expanding 时总宽铺满
     *    条宽；各签宽随字体实测，注入坐标一律由 tabRect 动态取）。
     * ================================================================ */
    XTabBar_init(&bar3, NULL, 0);
    ctb_tbConnect((XObject*)&bar3);
    ctb_tbReset();
    XWidget_setGeometry((XWidget*)&bar3, 0, 0, 400, 24);
    XTabBar_addTab_2(&bar3, "甲");
    XTabBar_addTab_2(&bar3, "乙");
    XTabBar_addTab_2(&bar3, "丙");
    r0 = XTabBar_tabRect(&bar3, 0);
    r1 = XTabBar_tabRect(&bar3, 1);
    r2 = XTabBar_tabRect(&bar3, 2);
    XAPI_EXPECT(!XRect_isNull(&r0) && !XRect_isNull(&r1) &&
                    !XRect_isNull(&r2),
                "XTabBar 三签矩形均可读");
    XAPI_EXPECT(r0.y == 0 && r0.height == 24 &&
                    r1.x == r0.x + r0.width &&
                    r2.x == r1.x + r1.width &&
                    r0.width + r1.width + r2.width == 400,
                "XTabBar 单行自然宽布局：签首尾相接且 expanding 铺满 400"
                "（qtabbar.cpp layoutTabs；gap 274）");
    /* [P2-54] tabWidth 已删：首签布局宽直接取 tabRect(0,&r0) 的
     * r0.width（tabWidth 原本就是该值的便捷查询）。 */
    XAPI_EXPECT(r0.width > 0 && XTabBar_tabHeight(&bar3) == 24,
                "XTabBar 首签布局宽>0（tabRect 口径）、tabHeight=24");
    /* [P2-55] tabIndexAt 已删：组 XPoint 直调 tabAt（原 tabIndexAt
     * 就是组点转调同一内部函数）。 */
    XPoint_init(&pt, r0.x + r0.width / 2, 12);
    XAPI_EXPECT(XTabBar_tabAt(&bar3, &pt) == 0, "XTabBar tabAt 命中签 0");
    XPoint_init(&pt, 400 + 10, 12);
    XAPI_EXPECT(XTabBar_tabAt(&bar3, &pt) == -1, "XTabBar tabAt 越界返回 -1");
    /* movable=false 时拖拽不换位（Qt movable 默认关）。 */
    ctb_injectMouse((XWidget*)&bar3, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                    r0.x + r0.width / 2, r0.y + r0.height / 2);
    ctb_injectMouse((XWidget*)&bar3, XEVENT_TYPE_MOUSE_MOVE,
                    r1.x + r1.width / 2, r1.y + r1.height / 2);
    ctb_injectMouse((XWidget*)&bar3, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                    r1.x + r1.width / 2, r1.y + r1.height / 2);
    XAPI_EXPECT(g_tbMoved == 0 && strcmp(xapi_cstr(XTabBar_tabText_2(&bar3, 0)), "甲") == 0,
                "XTabBar movable=false 拖拽不换位且无 tabMoved");
    ctb_tbReset();
    /* 点击签 1（其矩形中心）→ tabBarClicked + currentChanged。 */
    ctb_injectMouse((XWidget*)&bar3, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                    r1.x + r1.width / 2, r1.y + r1.height / 2);
    XAPI_EXPECT(g_tbClicked == 1 && g_tbLastClicked == 1,
                "XTabBar 点击签发射 tabBarClicked(1)");
    XAPI_EXPECT(XTabBar_currentIndex(&bar3) == 1 && g_tbCurrentChanged == 1 &&
                    g_tbLastCurrent == 1,
                "XTabBar 点击未选中签迁移当前页并发射 currentChanged");
    /* 双击签 2（其矩形中心）→ tabBarDoubleClicked。 */
    ctb_injectMouse((XWidget*)&bar3, XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK,
                    r2.x + r2.width / 2, r2.y + r2.height / 2);
    XAPI_EXPECT(g_tbDoubleClicked == 1,
                "XTabBar 双击签发射 tabBarDoubleClicked");
    /* [2026-11-22 Qt 对齐] 双击后**复派 mousePressEvent**（qtabbar.cpp:2359）
     * ⇒ 当前页切到双击签；旧的后续「禁用签不迁移」用例隐含依赖
     * 「双击不切页」，这里按 Qt 语义显式锁住并复位。 */
    XAPI_EXPECT(XTabBar_currentIndex(&bar3) == 2,
                "双击复派 press ⇒ 当前页切到双击签（Qt 同）");
    XTabBar_setCurrentIndex(&bar3, 1);
    /* 禁用签：点击仍发 tabBarClicked 但不迁移当前页（Qt 同）。 */
    XTabBar_setTabEnabled(&bar3, 2, false);
    ctb_tbReset();
    ctb_injectMouse((XWidget*)&bar3, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                    r2.x + r2.width / 2, r2.y + r2.height / 2);
    XAPI_EXPECT(g_tbClicked == 1 && XTabBar_currentIndex(&bar3) == 1 &&
                    g_tbCurrentChanged == 0,
                "XTabBar 点击禁用签发 clicked 不迁移当前页（Qt 同）");
    XTabBar_setTabEnabled(&bar3, 2, true);
    /* movable=true：按下签 0 拖到签 1 半区即 moveTab + tabMoved。 */
    XTabBar_setMovable(&bar3, true);
    XAPI_EXPECT(XTabBar_isMovable(&bar3), "XTabBar setMovable(true) 往返");
    ctb_tbReset();
    ctb_injectMouse((XWidget*)&bar3, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                    r0.x + r0.width / 2, r0.y + r0.height / 2);
    ctb_injectMouse((XWidget*)&bar3, XEVENT_TYPE_MOUSE_MOVE,
                    r1.x + r1.width / 2, r1.y + r1.height / 2);
    XAPI_EXPECT(g_tbMoved == 1 && g_tbMovedFrom == 0 && g_tbMovedTo == 1,
                "XTabBar 拖拽跨签发射 tabMoved(0,1)");
    XAPI_EXPECT(strcmp(xapi_cstr(XTabBar_tabText_2(&bar3, 0)), "乙") == 0 &&
                    strcmp(xapi_cstr(XTabBar_tabText_2(&bar3, 1)), "甲") == 0,
                "XTabBar 拖拽后签序换位为 乙/甲/丙");
    /* Qt 口径：SH_TabBar_SelectMouseType 默认=按下即选中，拖拽签 0 在
     * 按下时已成当前页；随后 moveTab(0,1) 命中 currentIndex==from →
     * 当前页随迁到 to=1（Qt calculateNewPosition 同口径）。 */
    XAPI_EXPECT(XTabBar_currentIndex(&bar3) == 1,
                "XTabBar 拖拽签按下即选中，换位后当前页随迁新位（Qt 同）");
    ctb_injectMouse((XWidget*)&bar3, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                    r1.x + r1.width / 2, r1.y + r1.height / 2);
    /* tabsClosable：关闭按钮是每页真实子控件（Qt QTabBarPrivate 同款），
     * 点击按钮发 tabCloseRequested 且不迁移当前页；不再走「页签右侧
     * 12px 命中区」（该路径已移除）。 */
    XTabBar_setTabsClosable(&bar3, true);
    XAPI_EXPECT(XTabBar_tabsClosable(&bar3),
                "XTabBar setTabsClosable(true) 往返");
    ctb_tbReset();
    {
        XAbstractButton* closeBtn = XTabBar_tabButtonRight(&bar3, 0);
        XAPI_EXPECT(closeBtn != NULL &&
                        XWidget_parentWidget((XWidget*)closeBtn) ==
                            (XWidget*)&bar3,
                    "XTabBar 关闭按钮为页签条真实子控件（Qt 同）");
        if (closeBtn) XAbstractButton_click(closeBtn);
    }
    XAPI_EXPECT(g_tbCloseRequested == 1 && g_tbLastClose == 0,
                "XTabBar 关闭按钮点击发射 tabCloseRequested(0)");
    /* Qt 口径：关闭按钮点击只发 tabCloseRequested——不发 tabBarClicked、
     * 不改当前页；当前页保持拖拽后的 甲@1。 */
    XAPI_EXPECT(g_tbClicked == 0 && XTabBar_currentIndex(&bar3) == 1,
                "XTabBar 关闭按钮点击不改当前页不发 tabBarClicked");
    /* tabsClosable/movable 关闭为纯开关（getter 往返，Qt 同默认关）。 */
    XTabBar_setTabsClosable(&bar3, false);
    XTabBar_setMovable(&bar3, false);

    /* ================================================================
     * D. 溢出滚动（usesScrollButtons + isOverflowed/scrollOffset/
     *    barHeightHint；400 宽 3 签自然总宽未溢出，收窄到 60 溢出）。
     * ================================================================ */
    XAPI_EXPECT(!XTabBar_isOverflowed(&bar3),
                "XTabBar 400 宽 3 签未溢出 isOverflowed=false");
    XAPI_EXPECT(XTabBar_scrollOffset(&bar3) == 0,
                "XTabBar 非溢出态 scrollOffset=0");
    XWidget_resize((XWidget*)&bar3, 60, 24);
    XAPI_EXPECT(XTabBar_isOverflowed(&bar3),
                "XTabBar 60 宽 3 签溢出 isOverflowed=true"
                "（每签最小自然宽 24，总宽 > 60）");
    XAPI_EXPECT(XTabBar_barHeightHint(&bar3, 100) == 24,
                "XTabBar 溢出滚动模式高度提示恒单行 24");
    XAPI_EXPECT(XTabBar_barHeightHint(&bar3, 400) == 24,
                "XTabBar 非溢出单行高度提示 24");
    XTabBar_setUsesScrollButtons(&bar3, false);
    XAPI_EXPECT(!XTabBar_usesScrollButtons(&bar3),
                "XTabBar setUsesScrollButtons(false) 往返");
    XAPI_EXPECT(XTabBar_isOverflowed(&bar3),
                "XTabBar isOverflowed 与滚动按钮开关无关（头文件口径）");
    XAPI_EXPECT(XTabBar_barHeightHint(&bar3, 100) == 24,
                "XTabBar 关滚动按钮后仍为单行高度 24（Qt QTabBar 无换行布局）");
    XTabBar_setUsesScrollButtons(&bar3, true);
    XWidget_resize((XWidget*)&bar3, 400, 24);

    /* ================================================================
     * E. 逐签属性往返（文本/颜色/图标/提示/帮助/无障碍/数据/角按钮/
     *    可见/elide/形状/文档模式等；fresh bar2 双签）。
     * ================================================================ */
    XTabBar_init(&bar2, NULL, 0);
    ctb_tbConnect((XObject*)&bar2); /* 信号记录器接此实例：缺此则 E 段
        moveTab 编程断言（g_tbMoved 采样）全空采。 */
    XWidget_setGeometry((XWidget*)&bar2, 0, 0, 400, 24);
    XTabBar_addTab_2(&bar2, "阿尔法");
    XTabBar_addTab_2(&bar2, "贝塔");
    XTabBar_setTabText_2(&bar2, 1, "改名");
    XAPI_EXPECT(strcmp(xapi_cstr(XTabBar_tabText_2(&bar2, 1)), "改名") == 0,
                "XTabBar setTabText/tabText 往返");
    {
        XString* copied = XTabBar_tabText(&bar2, 0);
        XAPI_EXPECT(copied != NULL &&
                        strcmp(xapi_u8(copied), "阿尔法") == 0,
                    "XTabBar tabText(XString) 返回副本");
        if (copied) XClassDelete((XClass*)copied);
    }
    XAPI_EXPECT(XTabBar_tabText(&bar2, 9) == NULL &&
                    strcmp(xapi_cstr(XTabBar_tabText_2(&bar2, 9)), "") == 0,
                "XTabBar 越界索引文本返回 NULL/空串（边界）");
    XAPI_EXPECT(XTabBar_isTabEnabled(&bar2, 0),
                "XTabBar 新签默认启用（Qt 同）");
    XTabBar_setTabEnabled(&bar2, 0, false);
    XAPI_EXPECT(!XTabBar_isTabEnabled(&bar2, 0),
                "XTabBar setTabEnabled(false) 往返");
    XTabBar_setTabEnabled(&bar2, 0, true);
    XTabBar_setTabIcon_2(&bar2, 0, "ico.png");
    XAPI_EXPECT(strcmp(xapi_cstr(XTabBar_tabIcon_2(&bar2, 0)), "ico.png") == 0,
                "XTabBar setTabIcon/tabIcon 往返");
    XAPI_EXPECT(XTabBar_tabIcon(&bar2, 9) == NULL,
                "XTabBar 越界索引图标返回 NULL（边界）");
    XTabBar_setTabIcon_2(&bar2, 0, NULL);
    XTabBar_setTabTextColor(&bar2, 0, 0xFF112233u);
    XAPI_EXPECT(XTabBar_tabTextColor(&bar2, 0) == 0xFF112233u,
                "XTabBar setTabTextColor/tabTextColor 往返");
    XTabBar_setTabToolTip_2(&bar2, 0, "提示");
    XAPI_EXPECT(strcmp(xapi_cstr(XTabBar_tabToolTip_2(&bar2, 0)), "提示") == 0,
                "XTabBar setTabToolTip/tabToolTip 往返");
    XTabBar_setTabWhatsThis_2(&bar2, 0, "帮助");
    XAPI_EXPECT(strcmp(xapi_cstr(XTabBar_tabWhatsThis_2(&bar2, 0)), "帮助") == 0 &&
                    strcmp(xapi_cstr(XTabBar_tabToolTip_2(&bar2, 0)), "提示") == 0,
                "XTabBar tabWhatsThis 与 tabToolTip 独立存储");
    XTabBar_setAccessibleTabName_2(&bar2, 0, "无障碍甲");
    XAPI_EXPECT(strcmp(xapi_cstr(XTabBar_accessibleTabName_2(&bar2, 0)), "无障碍甲") == 0,
                "XTabBar setAccessibleTabName 往返");
    XAPI_EXPECT(XTabBar_tabWhatsThis(&bar2, 9) == NULL &&
                    XTabBar_accessibleTabName(&bar2, 9) == NULL,
                "XTabBar 越界索引帮助/无障碍返回 NULL（边界）");
    XTabBar_setTabData_2(&bar2, 1, "载荷");
    XAPI_EXPECT(strcmp(xapi_cstr(XTabBar_tabData_2(&bar2, 1)), "载荷") == 0,
                "XTabBar setTabData/tabData 往返");
#if XWIDGET_ON && XABSTRACTBUTTON_ON
    /* 角按钮双槽位（对标 QTabBar::ButtonPosition + setTabButton 接管
     * 语义，qtabbar.cpp:2791-2815）：reparent 归页签条并 show；堆建
     * 按钮，随 bar2 析构父子链级联释放（本测试不再手工释放）。 */
    {
        XAbstractButton* rightBtn = XAbstractButton_create(NULL, 0);
        XAbstractButton* leftBtn = XAbstractButton_create(NULL, 0);
        XAPI_EXPECT(rightBtn != NULL && leftBtn != NULL,
                    "XTabBar 角按钮堆对象创建成功");
        XTabBar_setTabButton(&bar2, 1, XTabBarButtonPosition_LeftSide,
                             leftBtn);
        XAPI_EXPECT(XTabBar_tabButton(&bar2, 1,
                                      XTabBarButtonPosition_LeftSide) ==
                            leftBtn &&
                        XWidget_parentWidget((XWidget*)leftBtn) ==
                            (XWidget*)&bar2,
                    "XTabBar setTabButton(LeftSide) 挂接且 reparent 归页签条（Qt 接管语义）");
        XTabBar_setTabButtonRight(&bar2, 1, rightBtn); /* RightSide 便捷版。 */
        XAPI_EXPECT(XTabBar_tabButtonRight(&bar2, 1) == rightBtn &&
                        XTabBar_tabButton(&bar2, 1,
                                          XTabBarButtonPosition_RightSide) ==
                            rightBtn,
                    "XTabBar setTabButtonRight(RightSide 便捷版) 与 setTabButton 同槽");
        XTabBar_setTabButton(&bar2, 1, XTabBarButtonPosition_LeftSide, NULL);
        XAPI_EXPECT(XTabBar_tabButton(&bar2, 1,
                                      XTabBarButtonPosition_LeftSide) ==
                            NULL,
                    "XTabBar setTabButton(NULL) 清除 LeftSide 槽位");
        XTabBar_setTabButtonRight(&bar2, 1, NULL);
        XAPI_EXPECT(XTabBar_tabButtonRight(&bar2, 1) == NULL,
                    "XTabBar setTabButtonRight(NULL) 清除 RightSide 槽位");
        /* rightBtn/leftBtn 已归 bar2 父子链：随 XClassDeinit(&bar2)
         * 级联释放，此处不再手工删除（Qt 同接管契约）。 */
    }
#endif
    XTabBar_setTabVisible(&bar2, 0, false);
    XAPI_EXPECT(!XTabBar_isTabVisible(&bar2, 0),
                "XTabBar setTabVisible(false) 往返");
    XAPI_EXPECT(XTabBar_isTabVisible(&bar2, 0) == false &&
                    XTabBar_isTabVisible(&bar2, 1) == true,
                "XTabBar 新签默认可见（平行数组口径）");
    /* [Qt 6.8] 隐藏当前页改选右邻并发 currentChanged（qtabbar.cpp:
     * 1149-1166；本机探针 current 0→1）。 */
    XAPI_EXPECT(XTabBar_currentIndex(&bar2) == 1,
                "XTabBar 隐藏当前签后改选右邻（Qt setTabVisible 语义）");
    XTabBar_setTabVisible(&bar2, 0, true);
    /* 外观/状态开关往返。 */
    XTabBar_setElideMode(&bar2, 2);
    XAPI_EXPECT(XTabBar_elideMode(&bar2) == 2, "XTabBar setElideMode 往返");
    XTabBar_setElideMode(&bar2, 1);
    XTabBar_setShape(&bar2, 1);
    XAPI_EXPECT(XTabBar_shape(&bar2) == 1,
                "XTabBar setShape(Triangular) 往返（渲染层同外观仅存状态）");
    XTabBar_setShape(&bar2, 0);
    XTabBar_setDocumentMode(&bar2, true);
    XAPI_EXPECT(XTabBar_documentMode(&bar2), "XTabBar setDocumentMode 往返");
    XTabBar_setDocumentMode(&bar2, false);
    XTabBar_setDrawBase(&bar2, false);
    XAPI_EXPECT(!XTabBar_drawBase(&bar2), "XTabBar setDrawBase(false) 往返");
    XTabBar_setDrawBase(&bar2, true);
    XTabBar_setExpanding(&bar2, false);
    XAPI_EXPECT(!XTabBar_expanding(&bar2), "XTabBar setExpanding(false) 往返");
    XTabBar_setExpanding(&bar2, true);
    XTabBar_setAutoHide(&bar2, true);
    XAPI_EXPECT(XTabBar_autoHide(&bar2), "XTabBar setAutoHide 往返");
    XTabBar_setAutoHide(&bar2, false);
    XTabBar_setChangeCurrentOnDrag(&bar2, true);
    XAPI_EXPECT(XTabBar_changeCurrentOnDrag(&bar2),
                "XTabBar setChangeCurrentOnDrag 往返（仅存状态）");
    XTabBar_setChangeCurrentOnDrag(&bar2, false);
    XTabBar_setIconSize(&bar2, 24);
    XAPI_EXPECT(XTabBar_iconSize(&bar2) == 24,
                "XTabBar setIconSize(24) 方边值往返");
    XTabBar_setIconSize(&bar2, 0);
    XTabBar_setSelectionBehaviorOnRemove(&bar2, 2);
    XAPI_EXPECT(XTabBar_selectionBehaviorOnRemove(&bar2) == 2,
                "XTabBar setSelectionBehaviorOnRemove(SelectPrevious) 往返");
    XTabBar_setSelectionBehaviorOnRemove(&bar2, 0);
    /* moveTab 编程接口：发射 tabMoved 且当前页跟随（Qt 同）；当前
     * 索引变化时补发 currentChanged（对标 qtabbar.cpp:2087-2089）。 */
    ctb_tbReset();
    /* 上一段「隐藏当前页改选右邻」已把 current 置 1；这里真实迁移回 0
     * （发一次 currentChanged），随后复位探针，只让 moveTab 的补发计入。 */
    XTabBar_setCurrentIndex(&bar2, 0);
    XAPI_EXPECT(XTabBar_currentIndex(&bar2) == 0,
                "XTabBar moveTab 前置：current 已切回 0");
    ctb_tbReset();
    XTabBar_moveTab(&bar2, 0, 1);
    XAPI_EXPECT(g_tbMoved == 1 && g_tbMovedFrom == 0 && g_tbMovedTo == 1,
                "XTabBar moveTab 编程换位发射 tabMoved(0,1)");
    XAPI_EXPECT(strcmp(xapi_cstr(XTabBar_tabText_2(&bar2, 1)), "阿尔法") == 0 &&
                    XTabBar_currentIndex(&bar2) == 1,
                "XTabBar moveTab 后当前页跟随换位（Qt 同）");
    XAPI_EXPECT(g_tbCurrentChanged == 1 && g_tbLastCurrent == 1,
                "XTabBar moveTab 当前页随迁补发 currentChanged(1)（对标 qtabbar.cpp:2087-2089；"
                "前置同位早退不发，仅 moveTab 补发 1 次）");
    XTabBar_moveTab(&bar2, 0, 0);
    XAPI_EXPECT(g_tbMoved == 1, "XTabBar moveTab 同位为无操作不发信号");
    XTabBar_moveTab(&bar2, -1, 5);
    XAPI_EXPECT(g_tbMoved == 1 && XTabBar_count(&bar2) == 2,
                "XTabBar moveTab 越界参数为无操作（边界）");
    rect = XTabBar_tabRect(&bar2, 9);
    XAPI_EXPECT(XRect_isNull(&rect),
                "XTabBar tabRect 越界索引返回零矩形（边界）");

    /* autoHide 显隐随增删重算（对标 QTabBarPrivate::autoHideTabs，
     * qtabbar.cpp:762-768；调用点 insertTab:999/removeTab:1082/
     * setAutoHide:2746）。 */
    XWidget_setGeometry((XWidget*)&bar2, 0, 0, 400, 24);
    XTabBar_setAutoHide(&bar2, true);
    XAPI_EXPECT(XTabBar_autoHide(&bar2) && !XWidget_isHidden((XWidget*)&bar2),
                "XTabBar setAutoHide(true) 双签仍显（count>1，Qt 同）");
    XTabBar_removeTab(&bar2, 0);
    XAPI_EXPECT(XWidget_isHidden((XWidget*)&bar2),
                "XTabBar autoHide 下 removeTab 至单签自动隐藏");
    XTabBar_addTab_2(&bar2, "补充");
    XAPI_EXPECT(!XWidget_isHidden((XWidget*)&bar2),
                "XTabBar autoHide 下 insertTab 至双签自动恢复显示");
    XTabBar_setAutoHide(&bar2, false);
    XAPI_EXPECT(!XWidget_isHidden((XWidget*)&bar2),
                "XTabBar setAutoHide(false) 恢复常显（对标 qtabbar.cpp:2748）");

    /* ================================================================
     * F. NULL 口径（头文件：查询族 NULL 返回默认值）。
     * ================================================================ */
    XAPI_EXPECT(XTabBar_count(NULL) == 0 && XTabBar_currentIndex(NULL) == -1,
                "XTabBar NULL 查询 count/currentIndex 返回默认值");
    XAPI_EXPECT(!XTabBar_isOverflowed(NULL) && XTabBar_scrollOffset(NULL) == 0,
                "XTabBar NULL 查询溢出态/偏移返回默认值");
    XAPI_EXPECT(XTabBar_shape(NULL) == 0 && !XTabBar_autoHide(NULL),
                "XTabBar NULL 查询 shape/autoHide 返回默认值");

    XClassDeinit(&bar2);
    XClassDeinit(&bar3);
    XClassDeinit(&bar);
    return failures;
}

#endif /* XWIDGET_ON && XTABBAR_ON */

/* ==================== XTabWidget：选项卡容器（对标 QTabWidget） ==================== */

#if XWIDGET_ON && XTABBAR_ON && XTABWIDGET_ON

static int containers_tabwidget(void)
{
    int failures = 0;
    XTabWidget tw;
    XTabWidget tw2;
    XWidget* page1;
    XWidget* page2;
    XWidget* page3;
    XWidget* pageA;
    XWidget* pageB;
    XWidget* corner;
    XRect rect;
    XTabBar* tabBar;

    page1 = XWidget_create(NULL, 0);
    page2 = XWidget_create(NULL, 0);
    page3 = XWidget_create(NULL, 0);
    pageA = XWidget_create(NULL, 0);
    pageB = XWidget_create(NULL, 0);
    corner = XWidget_create(NULL, 0);
    if (!page1 || !page2 || !page3 || !pageA || !pageB || !corner) {
        if (page1) XClassDelete((XClass*)page1);
        if (page2) XClassDelete((XClass*)page2);
        if (page3) XClassDelete((XClass*)page3);
        if (pageA) XClassDelete((XClass*)pageA);
        if (pageB) XClassDelete((XClass*)pageB);
        if (corner) XClassDelete((XClass*)corner);
        return 0;
    }

    /* ================================================================
     * A. 默认值（Qt QTabWidget 构造默认：无页、North、全部开关关）。
     * ================================================================ */
    XTabWidget_init(&tw, NULL, 0);
    ctb_twConnect((XObject*)&tw);
    ctb_twReset();
    XAPI_EXPECT(XTabWidget_count(&tw) == 0 && XTabWidget_currentIndex(&tw) == -1,
                "XTabWidget 空容器 count=0 且 currentIndex=-1");
    XAPI_EXPECT(XTabWidget_currentWidget(&tw) == NULL,
                "XTabWidget 空容器 currentWidget=NULL");
    XAPI_EXPECT(XTabWidget_tabPosition(&tw) == 0,
                "XTabWidget 默认 tabPosition=North(0)（Qt 同）");
    XAPI_EXPECT(!XTabWidget_tabsClosable(&tw) && !XTabWidget_isMovable(&tw),
                "XTabWidget 默认 tabsClosable/movable=false（Qt 同）");
    XAPI_EXPECT(!XTabWidget_tabBarAutoHide(&tw),
                "XTabWidget 默认 tabBarAutoHide=false（Qt 同）");
    XAPI_EXPECT(!XTabWidget_documentMode(&tw),
                "XTabWidget 默认 documentMode=false（Qt 同）");

    /* ================================================================
     * B. 页增删/当前页/查找（对标 addTab/insertTab/widget/indexOf）。
     * ================================================================ */
    XAPI_EXPECT(XTabWidget_addTab_2(&tw, page1, "页一") == 0,
                "XTabWidget addTab 首页返回索引 0");
    XAPI_EXPECT(XTabWidget_count(&tw) == 1 && XTabWidget_currentIndex(&tw) == 0 &&
                    XTabWidget_currentWidget(&tw) == page1,
                "XTabWidget 首页加入后自动成为当前页（Qt 同）");
    XAPI_EXPECT(g_twCurrentChanged == 1 && g_twLastCurrent == 0,
                "XTabWidget 首页加入经页签条 setCurrentIndex 发射 currentChanged(0)（对标 qtabbar.cpp:968-969）");
    XAPI_EXPECT(XTabWidget_indexOf(&tw, page1) == 0,
                "XTabWidget indexOf 返回页索引");
    XAPI_EXPECT(XTabWidget_addTab_2(&tw, page2, "页二") == 1,
                "XTabWidget addTab 追加返回索引 1");
    XTabWidget_setCurrentIndex(&tw, 1);
    XAPI_EXPECT(XTabWidget_currentIndex(&tw) == 1 && g_twCurrentChanged == 2,
                "XTabWidget setCurrentIndex 迁移并转发 currentChanged");
    XAPI_EXPECT(XTabWidget_insertTab_2(&tw, 1, page3, "插入") == 1,
                "XTabWidget insertTab(1) 返回实际索引 1");
    XAPI_EXPECT(XTabWidget_count(&tw) == 3 && XTabWidget_widget(&tw, 1) == page3 &&
                    XTabWidget_widget(&tw, 2) == page2,
                "XTabWidget 中部插入后右侧页面顺移");
    XAPI_EXPECT(XTabWidget_indexOf(&tw, page3) == 1,
                "XTabWidget indexOf 命中插入页");
    /* 对标 Qt 6.8：在当前项之前/同位插入时当前索引静默右移，当前页
     * 跟随原控件（qtabbar.cpp:970-971；本机 Qt 6.8.0 offscreen 探针
     * current=1 时 insertTab(1) → currentIndex=2、currentWidget 不变）。 */
    XAPI_EXPECT(XTabWidget_currentIndex(&tw) == 2 &&
                    XTabWidget_currentWidget(&tw) == page2,
                "XTabWidget 当前项之前插入后当前页跟随原控件（索引右移，Qt 同）");
    XTabWidget_setCurrentWidget(&tw, page3);
    XAPI_EXPECT(XTabWidget_currentIndex(&tw) == 1 &&
                    XTabWidget_currentWidget(&tw) == page3,
                "XTabWidget setCurrentWidget 按页指针迁移（Qt 同）");
    XTabWidget_setCurrentIndex(&tw, 99);
    XTabWidget_setCurrentIndex(&tw, -1);
    XAPI_EXPECT(XTabWidget_currentIndex(&tw) == 1,
                "XTabWidget setCurrentIndex 越界被忽略（Qt 同）");
    XAPI_EXPECT(strcmp(xapi_cstr(XTabWidget_tabText_2(&tw, 1)), "插入") == 0,
                "XTabWidget tabText 读回页签文本");
    XTabWidget_setTabText_2(&tw, 1, "改名");
    XAPI_EXPECT(strcmp(xapi_cstr(XTabWidget_tabText_2(&tw, 1)), "改名") == 0,
                "XTabWidget setTabText 往返");
    XAPI_EXPECT(XTabWidget_widget(&tw, 99) == NULL &&
                    XTabWidget_indexOf(&tw, NULL) == -1,
                "XTabWidget 越界 widget/indexOf 返回 NULL/-1（边界）");
    XAPI_EXPECT(XTabWidget_addTab_2(&tw, NULL, "空") == -1,
                "XTabWidget addTab(NULL 页) 返回 -1（边界）");
    XTabWidget_setTabEnabled(&tw, 2, false);
    XAPI_EXPECT(!XTabWidget_isTabEnabled(&tw, 2),
                "XTabWidget setTabEnabled(false) 往返");
    XTabWidget_setTabEnabled(&tw, 2, true);

    /* ================================================================
     * C. 页签条转发属性（对标 QTabWidget 向内部 QTabBar 的转发语义）。
     * ================================================================ */
    tabBar = XTabWidget_tabBar(&tw);
    XAPI_EXPECT(tabBar != NULL, "XTabWidget tabBar 返回内部页签条");
    XTabWidget_setTabsClosable(&tw, true);
    XAPI_EXPECT(XTabWidget_tabsClosable(&tw) && XTabBar_tabsClosable(tabBar),
                "XTabWidget setTabsClosable 转发页签条（Qt 同）");
    XTabWidget_setMovable(&tw, true);
    XAPI_EXPECT(XTabWidget_isMovable(&tw) && XTabBar_isMovable(tabBar),
                "XTabWidget setMovable 转发页签条（Qt 同）");
    XTabWidget_setTabsClosable(&tw, false);
    XTabWidget_setMovable(&tw, false);
    XTabWidget_setElideMode(&tw, 0);
    XAPI_EXPECT(XTabWidget_elideMode(&tw) == 0 && XTabBar_elideMode(tabBar) == 0,
                "XTabWidget setElideMode 转发页签条");
    XTabWidget_setTabShape(&tw, 1);
    XAPI_EXPECT(XTabWidget_tabShape(&tw) == 1,
                "XTabWidget setTabShape 往返");
    XTabWidget_setTabShape(&tw, 0);
    XTabWidget_setUsesScrollButtons(&tw, false);
    XAPI_EXPECT(!XTabWidget_usesScrollButtons(&tw),
                "XTabWidget setUsesScrollButtons 转发往返");
    XTabWidget_setUsesScrollButtons(&tw, true);
    XTabWidget_setIconSize(&tw, 24);
    XAPI_EXPECT(XTabWidget_iconSize(&tw) == 24,
                "XTabWidget setIconSize 方边值往返");
    XTabWidget_setIconSize(&tw, 0);
    XTabWidget_setDocumentMode(&tw, true);
    XAPI_EXPECT(XTabWidget_documentMode(&tw),
                "XTabWidget setDocumentMode 转发往返");
    XTabWidget_setDocumentMode(&tw, false);
    XTabWidget_setTabBarAutoHide(&tw, true);
    XAPI_EXPECT(XTabWidget_tabBarAutoHide(&tw) &&
                    !XWidget_isHidden((XWidget*)XTabWidget_tabBar(&tw)),
                "XTabWidget setTabBarAutoHide 往返（三签条仍显，count>1）");
    XTabWidget_setTabBarAutoHide(&tw, false);
    XTabWidget_setTabToolTip_2(&tw, 0, "页提示");
    {
        const XString* tip = XTabWidget_tabToolTip(&tw, 0);
        XAPI_EXPECT(tip != NULL && strcmp(xapi_u8(tip), "页提示") == 0,
                    "XTabWidget setTabToolTip/tabToolTip 往返");
    }
    /* 独立存储（对标 QTabWidget::tabWhatsThis → QTabBar::tabWhatsThis）：
     * 只设 tabToolTip 时帮助文本为空。 */
    XAPI_EXPECT(XTabWidget_tabWhatsThis(&tw, 0) == NULL &&
                    XTabWidget_tabToolTip(&tw, 0) != NULL,
                "XTabWidget tabWhatsThis 与 tabToolTip 独立存储"
                "（未设帮助返回 NULL）");
    XTabWidget_setTabIcon_2(&tw, 0, "tab.png");
    XAPI_EXPECT(strcmp(xapi_cstr(XTabWidget_tabIcon_2(&tw, 0)), "tab.png") == 0,
                "XTabWidget setTabIcon/tabIcon 往返");
    /* [Qt 6.8] 隐藏当前页会改选右邻（qtabbar.cpp:1149-1166，经页签条
     * currentChanged 同步容器）；先切到非当前页 0，再验可见位往返。 */
    XTabWidget_setCurrentIndex(&tw, 0);
    XTabWidget_setTabVisible(&tw, 1, false);
    XAPI_EXPECT(!XTabWidget_isTabVisible(&tw, 1),
                "XTabWidget setTabVisible(false) 转发往返");
    XTabWidget_setTabVisible(&tw, 1, true);
    XTabWidget_setCurrentIndex(&tw, 1);

    /* ================================================================
     * D. 角部件（对标 setCornerWidget/cornerWidget，Qt::Corner 四角）。
     * ================================================================ */
    XAPI_EXPECT(XTabWidget_cornerWidget(&tw, XTABWIDGET_CORNER_TOPLEFT) == NULL,
                "XTabWidget 默认角部件为空");
    XTabWidget_setCornerWidget(&tw, corner, XTABWIDGET_CORNER_TOPRIGHT);
    XAPI_EXPECT(XTabWidget_cornerWidget(&tw, XTABWIDGET_CORNER_TOPRIGHT) ==
                    corner,
                "XTabWidget setCornerWidget 借用往返");
    XAPI_EXPECT(XTabWidget_cornerWidget(&tw, 5) == NULL,
                "XTabWidget cornerWidget 越界角返回 NULL（边界）");
    XTabWidget_setCornerWidget(&tw, NULL, XTABWIDGET_CORNER_TOPRIGHT);
    XAPI_EXPECT(XTabWidget_cornerWidget(&tw, XTABWIDGET_CORNER_TOPRIGHT) == NULL,
                "XTabWidget setCornerWidget(NULL) 清除角部件");

    /* ================================================================
     * E. 页签条点击转发（合成事件直发内部页签条，坐标为页签条本地
     *    坐标；640 宽 3 签单行自然宽，签宽随字体实测，坐标由 tabRect
     *    动态取）。
     * ================================================================ */
    ctb_twReset();
    if (tabBar) {
        rect = XTabBar_tabRect(tabBar, 2);
        ctb_injectMouse((XWidget*)tabBar, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                        rect.x + rect.width / 2, rect.y + rect.height / 2);
    }
    XAPI_EXPECT(g_twBarClicked == 1,
                "XTabWidget 页签点击转发 tabBarClicked");
    XAPI_EXPECT(XTabWidget_currentIndex(&tw) == 2 && g_twCurrentChanged >= 1,
                "XTabWidget 页签点击迁移当前页并转发 currentChanged");
    /* 关闭按钮是页签条每页真实子控件（Qt QTabBarPrivate 同款）：点击
     * 按钮 → tabCloseRequested 转发（发射点在 XTabBar 侧）。 */
    XTabWidget_setTabsClosable(&tw, true);
    ctb_twReset();
    if (tabBar) {
        XAbstractButton* closeBtn = XTabBar_tabButtonRight(tabBar, 1);
        XAPI_EXPECT(closeBtn != NULL,
                    "XTabWidget 关闭按钮为页签条真实子控件");
        if (closeBtn) XAbstractButton_click(closeBtn);
    }
    XAPI_EXPECT(g_twCloseRequested == 1 && g_twLastClose == 1,
                "XTabWidget 关闭按钮点击转发 tabCloseRequested(1)");
    XTabWidget_setTabsClosable(&tw, false);

    /* ================================================================
     * E2. 可拖动换位页数组重排 + 页签位置四向布局（对标
     *     QTabWidgetPrivate::tabMoved 与 updateTabBarPosition）。
     * ================================================================ */
    XTabWidget_setMovable(&tw, true);
    ctb_twReset();
    if (tabBar) {
        /* 经容器页签条编程换位（XTabBar::moveTab）触发 tabMoved：
           页/内容数组须随换位重排，否则页签 i 显示的是另一页。 */
        XObject_connect((XObject*)tabBar, XSignal(XTabBar_tabMoved_signal),
                          (XObject*)tabBar, ctb_tbMovedSlot,
                          XConnectionType_Direct);
        XTabBar_moveTab(tabBar, 0, 2);
        /* [断言口径修正 2026-11-05] tabBar 同时挂着 ctb_connectTabBarSlots
         * （helper）与下方显式 connect 两份同槽连接 → 一发两记（Qt 一份
         * 订阅发一次；计数为测试侧订阅拓扑决定）。 */
        XAPI_EXPECT(g_tbMoved == 2 && g_tbMovedFrom == 0 && g_tbMovedTo == 2,
                    "XTabWidget 页签条 moveTab 发射 tabMoved(0,2)（双份订阅记 2）");
        XAPI_EXPECT(XTabWidget_widget(&tw, 2) == page1 &&
                        XTabWidget_indexOf(&tw, page1) == 2 &&
                        XTabWidget_widget(&tw, 0) == page3,
                    "XTabWidget tabMoved 转发后页数组随换位重排（对标 QTabWidgetPrivate::tabMoved）");
        XAPI_EXPECT(XTabWidget_currentIndex(&tw) ==
                        XTabBar_currentIndex(tabBar),
                    "XTabWidget 换位后容器当前索引与页签条一致");
        XTabBar_moveTab(tabBar, 2, 0); /* 恢复原页序，后续段落前提不变。 */
        XAPI_EXPECT(XTabWidget_widget(&tw, 0) == page1,
                    "XTabWidget 换位还原后页数组复位");
    }
    XTabWidget_setMovable(&tw, false);

    /* 页签位置四向布局（对标 setTabPosition → updateTabBarPosition →
     * setUpLayout：setter 立即重排）。 */
    XWidget_setGeometry((XWidget*)&tw, 0, 0, 640, 480);
    XTabWidget_setTabPosition(&tw, 1); /* South */
    XAPI_EXPECT(XWidget_y((XWidget*)XTabWidget_tabBar(&tw)) == 480 - 24 &&
                    XWidget_y(XTabWidget_currentWidget(&tw)) == 0,
                "XTabWidget setTabPosition(South) 页签条沉底页面区上移（24=单行条高）");
    XTabWidget_setTabPosition(&tw, 2); /* West */
    XAPI_EXPECT(XWidget_x((XWidget*)XTabWidget_tabBar(&tw)) == 0 &&
                    XWidget_x(XTabWidget_currentWidget(&tw)) == 0,
                "XTabWidget setTabPosition(West) 条贴左缘（页为页容器子"
                "恒 (0,0) 铺满，对标 Qt stacked 子坐标域）");
    XTabWidget_setTabPosition(&tw, 3); /* East */
    XAPI_EXPECT(XWidget_x((XWidget*)XTabWidget_tabBar(&tw)) == 640 - 24 &&
                    XWidget_x(XTabWidget_currentWidget(&tw)) == 0,
                "XTabWidget setTabPosition(East) 条贴右缘页面区占左余");
    XTabWidget_setTabPosition(&tw, 0); /* North 复位。 */
    XAPI_EXPECT(XWidget_y((XWidget*)XTabWidget_tabBar(&tw)) == 0 &&
                    XWidget_y(XTabWidget_currentWidget(&tw)) == 0,
                "XTabWidget setTabPosition(North) 复位条在顶（页为页容器"
                "子恒 (0,0) 铺满，对标 Qt stacked 子坐标域）");
    XTabWidget_setTabPosition(&tw, 7); /* 越界忽略。 */
    XAPI_EXPECT(XTabWidget_tabPosition(&tw) == 0,
                "XTabWidget setTabPosition 越界为无操作（边界）");

    /* ================================================================
     * F. setWidget 替换语义（fresh tw2；对标 Qt setWidget 家族替换）。
     * ================================================================ */
    XTabWidget_init(&tw2, NULL, 0);
    XTabWidget_addTab_2(&tw2, pageA, "甲");
    XTabWidget_setWidget(&tw2, pageB);
    XAPI_EXPECT(XTabWidget_widget(&tw2, 0) == pageB &&
                    XTabWidget_currentWidget(&tw2) == pageB,
                "XTabWidget setWidget 装入新内容为当前页内容");
    XAPI_EXPECT(XWidget_parentWidget(pageA) == NULL,
                "XTabWidget setWidget 旧内容摘除父链归还调用方（Qt 同）");
    XTabWidget_setWidget(&tw2, pageB);
    XAPI_EXPECT(XTabWidget_widget(&tw2, 0) == pageB,
                "XTabWidget setWidget 同指针幂等忽略");
    XClassDelete((XClass*)pageA); /* 已归还，调用方释放。 */
    pageA = NULL;

    /* autoHide 在 insert/remove 重算（对标 QTabBarPrivate::autoHideTabs
     * 的 qtabbar.cpp:999/1082 调用点；此前仅 setter 调用当刻生效）：
     * tw2 单页设 autoHide → 条隐藏；增至双页 → 条恢复。 */
    XTabWidget_setTabBarAutoHide(&tw2, true);
    XAPI_EXPECT(XWidget_isHidden((XWidget*)XTabWidget_tabBar(&tw2)),
                "XTabWidget autoHide 单页页签条自动隐藏（增删随动修复）");
    {
        XWidget* pageC = XWidget_create(NULL, 0);
        if (pageC) {
            XTabWidget_addTab_2(&tw2, pageC, "乙二");
            XAPI_EXPECT(!XWidget_isHidden(
                            (XWidget*)XTabWidget_tabBar(&tw2)),
                        "XTabWidget autoHide 增至双签条恢复显示");
        }
    }

    /* ================================================================
     * G. 移除与清空（对标 QTabWidget::removeTab：页内容控件不销毁、
     *    隐藏、**仍以容器为父**）。Qt 只隐藏、页父对象仍是内部 QStackedWidget
     *    （qtabwidget.cpp:627-632 → qstackedlayout.cpp:231-252；本机
     *    Qt 6.8 探针：removeTab 后 parent 不变、isHidden=1），页随容器析构。
     *    [2026-11-18 Qt 对齐] 本库页容器逐页延迟销毁，故 removeTab 把页
     *    reparent 到**容器本体**（= Qt 里「页栈的父」这一层级的等价物），
     *    不再是旧口径的「摘父归还调用方」。 */
    XTabWidget_removeTab(&tw, 1); /* 页容器销毁；page3 仍挂容器并隐藏。 */
    XAPI_EXPECT(XTabWidget_count(&tw) == 2 && XTabWidget_widget(&tw, 1) == page2,
                "XTabWidget removeTab 后右侧页面顺移");
    XAPI_EXPECT(XWidget_parentWidget(page3) == (XWidget*)&tw &&
                    XWidget_isHidden(page3),
                "XTabWidget removeTab 页内容控件仍以容器为父并隐藏"
                "（Qt：页留在内部页栈上、只 hide ⇒ 随容器析构；"
                "qtabwidget.cpp:627-632 + qstackedlayout.cpp:231-252）");
    XTabWidget_removeTab(&tw, 99);
    XAPI_EXPECT(XTabWidget_count(&tw) == 2,
                "XTabWidget removeTab 越界为无操作（边界）");
    XTabWidget_clear(&tw);
    XAPI_EXPECT(XTabWidget_count(&tw) == 0 && XTabWidget_currentIndex(&tw) == -1,
                "XTabWidget clear 清空全部页（Qt clear 对标）");
    XAPI_EXPECT(XWidget_parentWidget(page1) == (XWidget*)&tw &&
                    XWidget_parentWidget(page2) == (XWidget*)&tw &&
                    XWidget_isHidden(page1) && XWidget_isHidden(page2),
                "XTabWidget clear 页内容控件全部保持挂在容器上并隐藏"
                "（Qt clear 同：不删页、只 hide）");
    /* removeTab/clear 的页容器走 deleteLater 延迟删除；显式冲刷
     * DeferredDelete 让页容器经 XClass_delete_base 归还堆存储。页内容
     * 控件已无页容器承载，由调用方（本测试）释放（删除时自动摘父链）。 */
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XClassDelete((XClass*)page1);
    XClassDelete((XClass*)page2);
    XClassDelete((XClass*)page3);
    page1 = NULL;
    page2 = NULL;
    page3 = NULL;

    XClassDeinit(&tw2); /* pageB/pageC 仍挂 tw2 页容器，随级联释放。 */
    XClassDeinit(&tw);
    /* corner 已被 setCornerWidget reparent 为本控件子部件，随容器析构
     * 级联释放（Qt setCornerWidget 同语义："All widgets set here will
     * be deleted by the tab widget when it is destroyed unless you
     * separately reparent the widget"）——此处再 delete 即双重释放
     * （曾致 glibc "corrupted size vs. prev_size" abort）。 */
    return failures;
}

#endif /* XWIDGET_ON && XTABBAR_ON && XTABWIDGET_ON */

/* ==================== XStackedWidget：堆叠容器（对标 QStackedWidget） ==================== */

#if XWIDGET_ON && XFRAME_ON && XLAYOUT_ON && XLAYOUT_STACKED_ON && \
    XSTACKEDWIDGET_ON

static int containers_stacked(void)
{
    int failures = 0;
    XStackedWidget sw;
    XWidget* w1;
    XWidget* w2;
    XWidget* w3;
    XWidget* outsider;

    w1 = XWidget_create(NULL, 0);
    w2 = XWidget_create(NULL, 0);
    w3 = XWidget_create(NULL, 0);
    outsider = XWidget_create(NULL, 0);
    if (!w1 || !w2 || !w3 || !outsider) {
        if (w1) XClassDelete((XClass*)w1);
        if (w2) XClassDelete((XClass*)w2);
        if (w3) XClassDelete((XClass*)w3);
        if (outsider) XClassDelete((XClass*)outsider);
        return 0;
    }

    /* ================================================================
     * A. 默认值（Qt QStackedWidget 构造默认：无页、当前 -1）。
     * ================================================================ */
    XStackedWidget_init(&sw, NULL, 0);
    ctb_swConnect((XObject*)&sw);
    ctb_swReset();
    XAPI_EXPECT(XStackedWidget_count(&sw) == 0 &&
                    XStackedWidget_currentIndex(&sw) == -1,
                "XStackedWidget 空容器 count=0 且 currentIndex=-1");
    XAPI_EXPECT(XStackedWidget_currentWidget(&sw) == NULL,
                "XStackedWidget 空容器 currentWidget=NULL");

    /* ================================================================
     * B. 页管理与当前页迁移（对标 addWidget/insertWidget/indexOf）。
     * ================================================================ */
    XAPI_EXPECT(XStackedWidget_addWidget(&sw, w1) == 0,
                "XStackedWidget addWidget 首页返回索引 0");
    XAPI_EXPECT(XStackedWidget_count(&sw) == 1 &&
                    XStackedWidget_currentIndex(&sw) == 0 &&
                    XStackedWidget_currentWidget(&sw) == w1,
                "XStackedWidget 首页加入后自动成为当前页（Qt 同）");
    XAPI_EXPECT(g_swCurrentChanged == 1 && g_swLastCurrent == 0,
                "XStackedWidget 首页加入发射 currentChanged(0)（Qt 同）");
    XAPI_EXPECT(XStackedWidget_addWidget(&sw, w2) == 1 &&
                    XStackedWidget_currentIndex(&sw) == 0,
                "XStackedWidget 追加不改变当前页（Qt 同）");
    XAPI_EXPECT(XStackedWidget_insertWidget(&sw, 0, w3) == 0,
                "XStackedWidget insertWidget(0) 返回实际索引 0");
    XAPI_EXPECT(XStackedWidget_indexOf(&sw, w3) == 0 &&
                    XStackedWidget_indexOf(&sw, w1) == 1,
                "XStackedWidget 前插后原页顺移（Qt 同）");
    XAPI_EXPECT(XStackedWidget_currentIndex(&sw) == 1 &&
                    XStackedWidget_currentWidget(&sw) == w1,
                "XStackedWidget 前插后当前页跟随原控件（Qt 同）");
    XStackedWidget_setCurrentIndex(&sw, 2);
    XAPI_EXPECT(XStackedWidget_currentIndex(&sw) == 2 &&
                    g_swCurrentChanged == 2 && g_swLastCurrent == 2,
                "XStackedWidget setCurrentIndex 迁移并发射 currentChanged");
    XStackedWidget_setCurrentIndex(&sw, 99);
    XStackedWidget_setCurrentIndex(&sw, -1);
    XAPI_EXPECT(XStackedWidget_currentIndex(&sw) == 2,
                "XStackedWidget setCurrentIndex 越界被忽略（Qt 同）");
    {
        int before = g_swCurrentChanged;
        XStackedWidget_setCurrentIndex(&sw, 2);
        XAPI_EXPECT(g_swCurrentChanged == before,
                    "XStackedWidget setCurrentIndex 同值不重发信号（Qt 同）");
    }
    XStackedWidget_setCurrentWidget(&sw, w3);
    XAPI_EXPECT(XStackedWidget_currentIndex(&sw) == 0 &&
                    XStackedWidget_currentWidget(&sw) == w3,
                "XStackedWidget setCurrentWidget 按页指针迁移（Qt 同）");
    XStackedWidget_setCurrentWidget(&sw, outsider);
    XAPI_EXPECT(XStackedWidget_currentIndex(&sw) == 0,
                "XStackedWidget setCurrentWidget 非本容器页面忽略（Qt 同）");
    XAPI_EXPECT(XStackedWidget_widget(&sw, 99) == NULL &&
                    XStackedWidget_widget(&sw, -1) == NULL,
                "XStackedWidget 越界 widget 返回 NULL（边界）");
    XAPI_EXPECT(XStackedWidget_indexOf(&sw, NULL) == -1 &&
                    XStackedWidget_indexOf(&sw, outsider) == -1,
                "XStackedWidget indexOf(NULL/外部页) 返回 -1（边界）");
    XAPI_EXPECT(XStackedWidget_addWidget(&sw, NULL) == -1 &&
                    XStackedWidget_insertWidget(&sw, 0, NULL) == -1,
                "XStackedWidget addWidget/insertWidget(NULL) 返回 -1（边界）");

    /* ================================================================
     * C. 移除（removeWidget 只摘布局条目：控件仍是容器子控件并隐藏，
     *    Qt QStackedWidget::removeWidget 文档「Parent object and parent
     *    widget ... will remain」；widgetRemoved 信号同发）。
     * ================================================================ */
    ctb_swReset();
    XStackedWidget_removeWidget(&sw, w2);
    XAPI_EXPECT(XStackedWidget_count(&sw) == 2 &&
                    XStackedWidget_indexOf(&sw, w2) == -1,
                "XStackedWidget removeWidget 后页移出容器");
    XAPI_EXPECT(g_swWidgetRemoved == 1 && g_swLastRemoved == 2,
                "XStackedWidget removeWidget 发射 widgetRemoved(2)（Qt 同）");
    XAPI_EXPECT(XWidget_parentWidget(w2) == (XWidget*)&sw,
                "XStackedWidget removeWidget 保留父对象（Qt 同；"
                "qstackedwidget.cpp removeWidget 文档）");
    XStackedWidget_removeWidget(&sw, w2);
    XAPI_EXPECT(XStackedWidget_count(&sw) == 2 && g_swWidgetRemoved == 1,
                "XStackedWidget 重复 removeWidget 为无操作不重发信号");
    XStackedWidget_removeWidget(&sw, outsider);
    XAPI_EXPECT(XStackedWidget_count(&sw) == 2,
                "XStackedWidget removeWidget 非本容器页面为无操作");

    XClassDeinit(&sw); /* w1/w3/w2 仍挂父子链，随级联释放（w2 已摘布局
                        * 但保留父对象，不得再单独删除）。 */
    XClassDelete((XClass*)outsider);
    return failures;
}

#endif /* XWIDGET_ON && XFRAME_ON && XLAYOUT_ON && XLAYOUT_STACKED_ON && XSTACKEDWIDGET_ON */

/* ==================== XSplitter：分割器（对标 QSplitter） ==================== */

#if XWIDGET_ON && XFRAME_ON && XSPLITTER_ON

static int containers_splitter(void)
{
    int failures = 0;
    XSplitter sp;
    XWidget w1;
    XWidget w2;
    XWidget w3;
    int sizes[4];
    int setBuf[2];
    int lo;
    int hi;
#if XByteArray_ON /* [死宏修正 2026-10-18] 同 ：53，恢复 F 区编译。 */
    XByteArray* saved;
    XByteArray garbage;
#endif

    XWidget_init(&w1, NULL, 0);
    XWidget_init(&w2, NULL, 0);
    XWidget_init(&w3, NULL, 0);

    /* ================================================================
     * A. 默认值（Qt QSplitter 构造默认：水平、opaqueResize 开、
     *    childrenCollapsible 开；handleWidth 缺省 -1 哨兵，按样式
     *    PM_SplitterWidth 回落，样式度量 <=0 时兜底 4）。
     * ================================================================ */
    XSplitter_init(&sp, NULL, 0);
    XAPI_EXPECT(XSplitter_orientation(&sp) == 1,
                "XSplitter 默认方向=水平(1)（Qt 同）");
    XAPI_EXPECT(XSplitter_opaqueResize(&sp),
                "XSplitter 默认 opaqueResize=true（Qt 同）");
    XSplitter_setOpaqueResize(&sp, false);
    XAPI_EXPECT(!XSplitter_opaqueResize(&sp),
                "XSplitter setOpaqueResize(false) 往返（非透明拖动已接线）");
    XSplitter_setOpaqueResize(&sp, true);
    XAPI_EXPECT(XSplitter_opaqueResize(&sp),
                "XSplitter setOpaqueResize(true) 复原默认");
    XAPI_EXPECT(XSplitter_childrenCollapsible(&sp),
                "XSplitter 默认 childrenCollapsible=true（Qt 同）");
    XAPI_EXPECT(XSplitter_count(&sp) == 0, "XSplitter 空分割器 count=0");
    {
        XSplitter vsp;
        XSplitter_init_2(&vsp, 2, NULL, 0);
        XAPI_EXPECT(XSplitter_orientation(&vsp) == 2,
                    "XSplitter init_2(垂直) 带方向构造往返");
        XClassDeinit(&vsp);
    }

    /* ================================================================
     * B. 子控件管理与均分布局（顶层 640 宽 - 1*4 把手 = 636 可分）。
     * ================================================================ */
    XSplitter_addWidget(&sp, &w1);
    XAPI_EXPECT(XSplitter_count(&sp) == 1 && XSplitter_widget(&sp, 0) == &w1,
                "XSplitter addWidget 后可按索引取回");
    XAPI_EXPECT(XSplitter_indexOf(&sp, &w1) == 0,
                "XSplitter indexOf 返回页序");
    XSplitter_addWidget(&sp, &w2);
    XAPI_EXPECT(XSplitter_count(&sp) == 2, "XSplitter 双页 count=2");
    XSplitter_sizes(&sp, sizes, 2);
    XAPI_EXPECT(sizes[0] == 318 && sizes[1] == 318,
                "XSplitter 默认均分 sizes={318,318}（640-1*4=636）");
    /* setSizes 按比例归一化（Qt setSizes 归一语义）。 */
    setBuf[0] = 100;
    setBuf[1] = 200;
    XSplitter_setSizes(&sp, setBuf, 2);
    XSplitter_sizes(&sp, sizes, 2);
    XAPI_EXPECT(sizes[0] == 212 && sizes[1] == 424,
                "XSplitter setSizes({100,200}) 归一化为 {212,424}（636 基）");
    setBuf[0] = 0;
    setBuf[1] = 0;
    XSplitter_setSizes(&sp, setBuf, 2);
    XSplitter_sizes(&sp, sizes, 2);
    XAPI_EXPECT(sizes[0] == 0 && sizes[1] == 0,
                "XSplitter setSizes({0,0}) 两页 0 尺寸=不可见（Qt 文档："
                "a size of 0 → the widget will be invisible）");
    XSplitter_setSizes(&sp, NULL, 2);
    XSplitter_setSizes(&sp, setBuf, 0);
    XSplitter_setSizes(&sp, setBuf, -1);
    XSplitter_sizes(&sp, sizes, 2);
    XAPI_EXPECT(sizes[0] == 0 && sizes[1] == 0,
                "XSplitter setSizes(NULL/0/负 count) 为无操作（边界，保持"
                "全零态）");
    /* [Qt 对齐 2026-10-18] sizes 出参契约（qsplitter.cpp:1560-1574）：
       count 超过页数时完全不写入，其余槽位保持调用方原值。 */
    sizes[2] = 7;
    XSplitter_sizes(&sp, sizes, 3);
    XAPI_EXPECT(sizes[2] == 7,
                "XSplitter sizes count>页数不写入（Qt 同契约）");
    setBuf[0] = 300;
    setBuf[1] = 300;
    XSplitter_setSizes(&sp, setBuf, 2);
    XSplitter_refresh(&sp);
    XSplitter_sizes(&sp, sizes, 2);
    XAPI_EXPECT(sizes[0] == 318 && sizes[1] == 318,
                "XSplitter refresh 重算布局回归均分（Qt refresh 对标，636 基）");

    /* ================================================================
     * C. 把手几何与拖动范围（对标 handle/getRange；每页最小贡献统一
     *    qSmartMinSize，对标 qsplitter.cpp:541-554）。[rename 2026-10-18]
     *    handle 改 Qt 形返回 XSplitterHandle*（qsplitter.h:67），矩形
     *    经 XWidget_geometry(把手) 读回，期望值不变。
     * ================================================================ */
    {
        XSplitterHandle* hp = XSplitter_handle(&sp, 0);
        XAPI_EXPECT(hp != NULL &&
                        XWidget_x((XWidget*)hp) ==
                            XWidget_x(&w1) + XWidget_width(&w1) &&
                        XWidget_width((XWidget*)hp) ==
                            XSplitter_handleWidth(&sp),
                    "XSplitter handle(0) 位于页 0 几何之后宽=handleWidth");
    }
    XAPI_EXPECT(XSplitter_handle(&sp, 1) == NULL,
                "XSplitter handle(1) 越界（两页仅 0 号分隔点）返回 NULL");
    XAPI_EXPECT(XSplitter_handle(&sp, -1) == NULL,
                "XSplitter handle 负索引返回 NULL（边界）");
    XAPI_EXPECT(XSplitter_getRange(&sp, 0, &lo, &hi) && lo == 0 && hi == 636,
                "XSplitter getRange(0) 可折叠双页范围 [0,636]（640-1*4）");
    XSplitter_setCollapsible(&sp, 0, false);
    XAPI_EXPECT(!XSplitter_isCollapsible(&sp, 0) &&
                    XSplitter_isCollapsible(&sp, 1),
                "XSplitter setCollapsible 逐页覆写生效");
    /* [Qt 对齐 2026-10-18] 最小贡献一律 qSmartMinSize（qsplitter.cpp:
       541-554）：可折叠/不可折叠页同判据，不可折叠页不再叠加「当前
       尺寸」代理。本族几何断言在无头环境整体失配（顶层构造页带
       Hidden 位、不参与布局与 getRange 贡献，基线中同族 636/318 断言
       即因此失败），故先显式 show 再验 smartMin 贡献，验完复位。 */
    XWidget_setVisible(&w1, true);
    XAPI_EXPECT(XSplitter_getRange(&sp, 0, &lo, &hi) && lo == 0,
                "XSplitter 不可折叠页下限同为 smartMin（页 0 未设最小尺寸→0）");
    XWidget_setMinimumSize(&w1, 100, 0);
    XAPI_EXPECT(XSplitter_getRange(&sp, 0, &lo, &hi) && lo == 100,
                "XSplitter getRange 下限取该页 smartMin=100");
    XWidget_setMinimumSize(&w1, 0, 0);
    XWidget_setVisible(&w1, false);
    XSplitter_setChildrenCollapsible(&sp, false);
    XAPI_EXPECT(!XSplitter_isCollapsible(&sp, 1),
                "XSplitter setChildrenCollapsible(false) 全局回退生效");
    /* [Qt 对齐 2026-10-18] 越界索引告警 + 早退（qsplitter.cpp:
       1040-1043）：页数之外的覆写不再静默成功。 */
    XSplitter_setCollapsible(&sp, 9, true);
    XAPI_EXPECT(!XSplitter_isCollapsible(&sp, 9),
                "XSplitter setCollapsible 越界索引早退（不落覆写）");
    XSplitter_setCollapsible(&sp, -1, true);
    XSplitter_setChildrenCollapsible(&sp, true);
    XSplitter_setCollapsible(&sp, 0, true);

    /* ================================================================
     * D. 替换子控件（对标 replaceWidget：旧控件交还调用方并隐藏，
     *    新控件挂入分割器父子链并继承几何）。
     * ================================================================ */
    XAPI_EXPECT(XSplitter_replaceWidget(&sp, 1, &w3) == &w2,
                "XSplitter replaceWidget 返回被替换旧控件");
    XAPI_EXPECT(XSplitter_widget(&sp, 1) == &w3 && XSplitter_indexOf(&sp, &w3) == 1,
                "XSplitter 替换后新控件占位原索引");
    XAPI_EXPECT(XWidget_parentWidget(&w2) == NULL && XWidget_isHidden(&w2),
                "XSplitter 被替换控件脱离父链并隐藏（Qt 同）");
    XAPI_EXPECT(XSplitter_replaceWidget(&sp, 0, &w1) == NULL,
                "XSplitter replaceWidget 同控件替换返回 NULL（Qt 护栏）");
    XAPI_EXPECT(XSplitter_replaceWidget(&sp, 0, &w3) == NULL,
                "XSplitter replaceWidget 兄弟子控件替换返回 NULL（Qt 护栏）");
    XAPI_EXPECT(XSplitter_replaceWidget(&sp, 9, &w2) == NULL,
                "XSplitter replaceWidget 越界索引返回 NULL（边界）");
    XAPI_EXPECT(XSplitter_replaceWidget(&sp, 0, NULL) == NULL,
                "XSplitter replaceWidget(NULL) 返回 NULL（边界）");

    /* ================================================================
     * E. 方向与把手宽度（setOrientation 立即重排，对标 Qt）。
     * ================================================================ */
    /* [夹具复位 2026-11-05] C 区 smartMin 验证把页 0 复位为隐藏，而
     * setOrientation 立即重排——复位必须在 setOrientation 之前，否则
     * 重排按隐藏页口径落 {0,476}（480-缺省把手 4），后续 show 不再
     * 重算（g26 布局投递：几何落定在 layout 时刻）。垂直均分断言要求
     * 两页可见。 */
    XWidget_setVisible(&w1, true);
    XWidget_setVisible(&w3, true);
    XSplitter_setOrientation(&sp, 2);
    XAPI_EXPECT(XSplitter_orientation(&sp) == 2,
                "XSplitter setOrientation(垂直) 往返");
    XSplitter_sizes(&sp, sizes, 2);
    XAPI_EXPECT(sizes[0] == 238 && sizes[1] == 238,
                "XSplitter 垂直方向按高度均分 {238,238}（480-1*4=476）");
    XSplitter_setOrientation(&sp, 1);
    XSplitter_setHandleWidth(&sp, 8);
    XAPI_EXPECT(XSplitter_handleWidth(&sp) == 8,
                "XSplitter setHandleWidth(8) 往返");
    XSplitter_setHandleWidth(&sp, 5);
    /* [对齐 2026-11-11] -1=样式哨兵（PM_SplitterWidth 回落，qsplitter.cpp:
     * 1614-1629）：XCommonStyle 的 PM_SplitterWidth 度量是 0（QCommonStyle
     * 未定义该度量），XSplitter 对 <=0 兜底 4（Fusion 同为 4）；<-1 拒绝、
     * 显式值保持。 */
#if XSTYLE_ON
    {
        int splitterMetric;
        XSplitter_setHandleWidth(&sp, -1);
        splitterMetric = XStyle_pixelMetric_base(XStyle_defaultStyle(),
                                                 XStylePM_SplitterWidth, NULL);
        XAPI_EXPECT(XSplitter_handleWidth(&sp) ==
                        (splitterMetric > 0 ? splitterMetric : 4),
                    "XSplitter setHandleWidth(-1) 哨兵回落样式 PM_SplitterWidth"
                    "（度量 <=0 时兜底 4）");
    }
    XSplitter_setHandleWidth(&sp, 5);
    XSplitter_setHandleWidth(&sp, -2);
    XAPI_EXPECT(XSplitter_handleWidth(&sp) == 5,
                "XSplitter setHandleWidth(<-1) 拒绝（保持显式 5）");
#endif
    XSplitter_setHandleWidth(&sp, 5);

    /* ================================================================
     * F. 状态序列化（对标 saveState/restoreState 版本化快照）。
     *    [死宏修正 2026-10-18] 本块守卫由误拼 XBYTEARRAY_ON 改回
     *    XByteArray_ON，8 条断言自此真正编译执行（审计 1018 登记：
     *    此前整块从未参与编译）。
     * ================================================================ */
#if XByteArray_ON
    /* [显式 show 定式 2026-10-18] 同 C 区（:1558-1566）：顶层构造页带
     * Hidden 位、不参与布局，快照内尺寸/恢复后尺寸断言会整体失配——
     * 先显式 show 双页并 refresh 走布局，验完复位（子页显隐不自动驱动
     * 分割器重排，见 F3 注）。show 后均分口径：640 宽 - 相邻槽位 1 条
     * 把手 5（E 段显式设定）= 635 可分，整除归 317、末页吸收余量 318。 */
    XWidget_setVisible(&w1, true);
    XWidget_setVisible(&w3, true);
    XSplitter_refresh(&sp);
    saved = XSplitter_saveState(&sp);
    /* [Qt QDataStream 字节流 2026-11-20] saveState 已产 Qt 流（qsplitter.
     * cpp:1655-1679）：前 4 字节 = 大端 qint32 magic 0xff（本机 Qt 6.8.0
     * offscreen 探针逐字节 dump 实证）。 */
    XAPI_EXPECT(saved != NULL &&
                    ((const uint8_t*)XByteArray_constData(saved))[0] == 0x00 &&
                    ((const uint8_t*)XByteArray_constData(saved))[1] == 0x00 &&
                    ((const uint8_t*)XByteArray_constData(saved))[2] == 0x00 &&
                    ((const uint8_t*)XByteArray_constData(saved))[3] == 0xff,
                "XSplitter saveState 快照为 Qt QDataStream 流（大端 magic 0xff）");
    XSplitter_setOrientation(&sp, 2);
    XAPI_EXPECT(XSplitter_restoreState(&sp, saved),
                "XSplitter restoreState 接受自身快照");
    XAPI_EXPECT(XSplitter_orientation(&sp) == 1,
                "XSplitter restoreState 恢复快照内方向=水平");
    XSplitter_sizes(&sp, sizes, 2);
    XAPI_EXPECT(sizes[0] == 317 && sizes[1] == 318,
                "XSplitter restoreState 恢复快照内尺寸均分（635=317+318；"
                "E 段显式 handleWidth=5）");
    XWidget_setVisible(&w1, false);
    XWidget_setVisible(&w3, false);
    XAPI_EXPECT(!XSplitter_restoreState(&sp, NULL),
                "XSplitter restoreState(NULL) 返回 false（Qt 同）");
    XByteArray_init(&garbage, false);
    XByteArray_append_utf8(&garbage, "XYZ");
    XAPI_EXPECT(!XSplitter_restoreState(&sp, &garbage),
                "XSplitter restoreState 损坏快照返回 false（Qt 同）");
    XClassDeinit(&garbage);
    /* [Qt 对齐 2026-10-18 / Qt 流 2026-11-20] 截断快照返回 false，不越界
       读：喂 Qt 流前 16 字节（magic+version+count=2+首个尺寸，缺第 2 页
       尺寸与全部尾字段）。X 比 Qt 严——Qt 对截断流不查 stream 状态、
       零值填充后仍返回 true（探针实测），X 按长度全检拒绝。 */
    XByteArray_init(&garbage, false);
    {
        static const uint8_t truncated[] = {0x00, 0x00, 0x00, 0xff, 0x00,
                                            0x00, 0x00, 0x01, 0x00, 0x00,
                                            0x00, 0x02, 0x00, 0x00, 0x00,
                                            0x32};
        size_t bi;
        for (bi = 0; bi < sizeof(truncated); ++bi)
            XByteArray_push_back_1(&garbage, truncated[bi]);
    }
    XAPI_EXPECT(!XSplitter_restoreState(&sp, &garbage),
                "XSplitter restoreState 截断快照返回 false（长度校验）");
    XClassDeinit(&garbage);
    /* [Qt 对齐 2026-10-18] 快照字段补齐：把手宽 + 子页可折叠随快照
       往返（对标 qsplitter.cpp:1642-1679 的 saveState 字段集）。 */
    XSplitter_setHandleWidth(&sp, 7);
    XSplitter_setChildrenCollapsible(&sp, false);
    if (saved) XClassDelete((XClass*)saved);
    saved = XSplitter_saveState(&sp);
    XSplitter_setHandleWidth(&sp, 5);
    XSplitter_setChildrenCollapsible(&sp, true);
    XAPI_EXPECT(saved != NULL && XSplitter_restoreState(&sp, saved) &&
                    XSplitter_handleWidth(&sp) == 7 &&
                    !XSplitter_childrenCollapsible(&sp),
                "XSplitter 快照往返恢复 handleWidth/childrenCollapsible");
    XSplitter_setHandleWidth(&sp, 5);
    XSplitter_setChildrenCollapsible(&sp, true);
    if (saved) XClassDelete((XClass*)saved);
#endif /* XByteArray_ON */
    /* splitterMoved 信号发射点为分隔条拖动；内部把手拖动交互路径为
     * 预留项（头文件 @note），无头环境不硬断言发射，仅验证信号标识。 */
    XAPI_EXPECT(XSplitter_splitterMoved_signal(&sp, 100, 0) != NULL,
                "XSplitter splitterMoved 信号标识有效");

    /* ================================================================
     * F2. 拉伸因子（对标 QSplitter::setStretchFactor，qsplitter.cpp:
     *     1751-1762 越界早退 + getWidgetSize 的 sizer*=sf 加权；
     *     fresh sp2：未设定意图页按 stretch 加权，全 0 均分）。
     * ================================================================ */
    {
        XSplitter sp2;
        XWidget w4;
        XWidget w5;
        int s2[2];
        XWidget_init(&w4, NULL, 0);
        XWidget_init(&w5, NULL, 0);
        XSplitter_init(&sp2, NULL, 0);
        XWidget_setGeometry((XWidget*)&sp2, 0, 0, 640, 480);
        XSplitter_addWidget(&sp2, &w4);
        XSplitter_addWidget(&sp2, &w5);
        XSplitter_sizes(&sp2, s2, 2);
        XAPI_EXPECT(s2[0] == 318 && s2[1] == 318,
                    "XSplitter 拉伸因子前置：未设定页均分 {318,318}（636 基）");
        XSplitter_setStretchFactor(&sp2, 0, 2);
        XSplitter_setStretchFactor(&sp2, 1, 1);
        XSplitter_sizes(&sp2, s2, 2);
        XAPI_EXPECT(s2[0] == 424 && s2[1] == 212,
                    "XSplitter setStretchFactor(2,1) 未设定页按 2:1 加权分配（636 基）");
        XSplitter_setStretchFactor(&sp2, 9, 5);
        XSplitter_setStretchFactor(&sp2, -1, 5);
        XSplitter_sizes(&sp2, s2, 2);
        XAPI_EXPECT(s2[0] == 424 && s2[1] == 212,
                    "XSplitter setStretchFactor 越界/负索引为无操作（对标 qsplitter.cpp:1754-1755）");
        XSplitter_setStretchFactor(&sp2, 0, 0);
        XSplitter_setStretchFactor(&sp2, 1, 0);
        XSplitter_sizes(&sp2, s2, 2);
        XAPI_EXPECT(s2[0] == 318 && s2[1] == 318,
                    "XSplitter stretch 全 0 退化为均分（636 基）");
        XClassDeinit(&sp2); /* w4/w5 栈子控件随级联 deinit。 */
    }

    /* ================================================================
     * F3. 空间不足回落 + 隐藏页把手条带（[Qt 语义 2026-10-18] 冒烟根修
     *     两条，均以比例/相对量断言，不依赖控件实际像素尺寸——本族几何
     *     断言在本环境整体失配（见基线）。
     * ================================================================ */
    {
        XSplitter sp3;
        XWidget a1;
        XWidget a2;
        XRect band;
        int got2[2];
        XWidget_init(&a1, NULL, 0);
        XWidget_init(&a2, NULL, 0);
        XSplitter_init(&sp3, NULL, 0);
        XWidget_setGeometry((XWidget*)&sp3, 0, 0, 400, 300);
        XSplitter_addWidget(&sp3, &a1);
        XSplitter_addWidget(&sp3, &a2);
        XWidget_setVisible(&a1, true);
        XWidget_setVisible(&a2, true);
        /* 定宽意图按权重落位：两页均未设最小尺寸（smartMin=0）⇒ 无
         * smartMin 钳位，sizer 110/285 直接按 contentLen 归一
         * （contentLen=400-1*4=396，缺省 handleWidth 兜底 4）⇒ 页 0
         * 拿到 396*110/395=110（整数截断），末页吸收余量 286。 */
        {
            int want[2];
            want[0] = 110;
            want[1] = 285;
            XSplitter_setSizes(&sp3, want, 2);
            XSplitter_sizes(&sp3, got2, 2);
        }
        XAPI_EXPECT(got2[0] == 110,
                    "XSplitter setSizes 定宽意图按权重落位（页 0 保持 110）");
        /* 隐藏页：紧邻把手条带保留在窗口缘，可见页从条带之后起排（收起
         * 态点边缘可展开 = 冒烟 ③ 的根修）。子页 hide/show(由隐转显) 两
         * 方向均不自动驱动分割器重排（Qt 经 childEvent/Show-Hide 通知→
         * LayoutRequest 异步重排，qwidget.cpp:8405-8411/:8344-8348，
         * 属 missingInXgui 登记项、事件链阶段落地），故两方向均以显式
         * refresh 走布局，与 demo 收起路径（navUpdatePanel→setSizes）等价。
         * [rename 2026-10-18] 把手条带即把手部件几何，经
         * XWidget_geometry 读回，期望值不变。 */
        XWidget_hide(&a1);
        XSplitter_refresh(&sp3);
        {
            XSplitterHandle* hp = XSplitter_handle(&sp3, 0);
            bool bandOk = hp != NULL;
            if (hp) band = XWidget_geometry((XWidget*)hp);
            XAPI_EXPECT(bandOk && band.x == 0 &&
                            band.width == XSplitter_handleWidth(&sp3),
                        "XSplitter 隐藏页后紧邻把手条带保留在窗口缘（x=0 宽=handleWidth）");
        }
        XAPI_EXPECT(XWidget_x(&a2) == XSplitter_handleWidth(&sp3),
                    "XSplitter 隐藏页后可见页从把手条带之后起排（条带不被盖住）");
        /* 隐藏页位于**末槽**（右/下停靠的等价格式）：条带必须由前一槽
         * 承接并落在控件**内侧**，否则可见页铺满全轴把条带顶出控件，收起
         * 态点边缘无效（冒烟：右/下停靠收起后右缘/底缘灰行 0、点击
         * 4/3 次全无效）。 */
        XWidget_show(&a1);
        XSplitter_refresh(&sp3);
        XWidget_hide(&a2);
        XSplitter_refresh(&sp3);
        {
            XSplitterHandle* hp = XSplitter_handle(&sp3, 0);
            bool bandOk = hp != NULL;
            int axis = XWidget_width((XWidget*)&sp3);
            if (hp) band = XWidget_geometry((XWidget*)hp);
            XAPI_EXPECT(bandOk &&
                            band.x + band.width == axis,
                        "XSplitter 隐藏页位于末槽时条带落在控件末端内侧（可点可拖）");
            XAPI_EXPECT(XWidget_width(&a1) + XWidget_x(&a1) == band.x,
                        "XSplitter 末槽隐藏页：可见页让出末端条带");
        }
        XClassDeinit(&sp3);
    }

    /* ================================================================
     * G. NULL 口径。
     * ================================================================ */
    XAPI_EXPECT(XSplitter_count(NULL) == 0 && XSplitter_indexOf(NULL, &w1) == -1,
                "XSplitter NULL 查询 count/indexOf 返回默认值");
    XAPI_EXPECT(XSplitter_orientation(NULL) == 1 &&
                    XSplitter_widget(NULL, 0) == NULL,
                "XSplitter NULL 查询 orientation/widget 返回默认值");

    XClassDeinit(&sp); /* w1/w3 仍为子控件，随级联析构。 */
    XClassDeinit(&w2);   /* 被替换归还的栈上控件自行析构。 */
    return failures;
}

#endif /* XWIDGET_ON && XFRAME_ON && XSPLITTER_ON */

/* ==================== XScrollArea：滚动区域（对标 QScrollArea） ==================== */

#if XWIDGET_ON && XFRAME_ON && XSCROLLBAR_ON && XABSTRACTSCROLLAREA_ON && \
    XSCROLLAREA_ON

static int containers_scrollarea(void)
{
    int failures = 0;
    XScrollArea area;
    XWidget* content;
    XScrollBar* hbar;
    XScrollBar* vbar;

    content = XWidget_create(NULL, 0);
    if (!content) return 0;

    /* ================================================================
     * A. 默认值（Qt QScrollArea 构造默认：widgetResizable=false、
     *    alignment 空掩码、无内容）。
     * ================================================================ */
    XScrollArea_init(&area, NULL, 0);
    XAPI_EXPECT(!XScrollArea_widgetResizable(&area),
                "XScrollArea 默认 widgetResizable=false（Qt 同）");
    XAPI_EXPECT(XScrollArea_widget(&area) == NULL,
                "XScrollArea 默认无内容控件");
    XAPI_EXPECT(XScrollArea_alignment(&area) == 0,
                "XScrollArea 默认对齐=0（Qt 同空掩码）");
    XAPI_EXPECT(XScrollArea_widget(NULL) == NULL,
                "XScrollArea NULL 查询返回 NULL");

    /* ================================================================
     * B. 内容管理（对标 setWidget/takeWidget：接管并 reparent 到视
     *    口；同指针幂等）。
     * ================================================================ */
    XScrollArea_setWidget(&area, content);
    XAPI_EXPECT(XScrollArea_widget(&area) == content,
                "XScrollArea setWidget 后 widget 往返");
    XAPI_EXPECT(XWidget_parentWidget(content) ==
                    XAbstractScrollArea_viewport(
                        (const XAbstractScrollArea*)&area),
                "XScrollArea 内容 reparent 到视口（Qt 同）");
    XScrollArea_setWidget(&area, content);
    XAPI_EXPECT(XScrollArea_widget(&area) == content,
                "XScrollArea setWidget 同指针幂等（Qt 同）");
    XScrollArea_setWidget(&area, NULL);
    XAPI_EXPECT(XScrollArea_widget(&area) == content,
                "XScrollArea setWidget(NULL) 为无操作（Qt 同："
                "qscrollarea.cpp:234 `|| !widget` 早退；本机探针 widget 不变）");

    /* ================================================================
     * C. 属性往返（widgetResizable/alignment）。
     * ================================================================ */
    XScrollArea_setWidgetResizable(&area, true);
    XAPI_EXPECT(XScrollArea_widgetResizable(&area),
                "XScrollArea setWidgetResizable(true) 往返");
    XScrollArea_setWidgetResizable(&area, false);
    XScrollArea_setAlignment(&area, (int)XAlignment_HCenter);
    XAPI_EXPECT(XScrollArea_alignment(&area) == (int)XAlignment_HCenter,
                "XScrollArea setAlignment(HCenter) 往返");
    XScrollArea_setAlignment(&area, 0);

    /* ================================================================
     * D. 滚动定位（ensureVisible 按边距求目标并钳位到范围；内容
     *    500x300 视口 200x150 → 水平范围 [0,300]、垂直 [0,250]）。
     * ================================================================ */
    hbar = XAbstractScrollArea_horizontalScrollBar(
        (const XAbstractScrollArea*)&area);
    vbar = XAbstractScrollArea_verticalScrollBar(
        (const XAbstractScrollArea*)&area);
    XAbstractScrollArea_setContentSize((XAbstractScrollArea*)&area, 500, 400);
    XScrollArea_ensureVisible(&area, 500, 400, 0, 0);
    /* [断言口径修正 2026-11-11] 条厚改按条 sizeHint（16，Qt 的
     * layoutChildren/maximumViewportSize 同口径）：内容 500x400 超视口
     * 使双条 AsNeeded 显形——视口 184x134 → 范围 (316, 266)。 */
    XAPI_EXPECT(hbar && vbar && XScrollBar_value(hbar) == 316 &&
                    XScrollBar_value(vbar) == 266,
                "XScrollArea ensureVisible 钳位到滚动范围末端（316/266，"
                "扣双条）");
    XWidget_move(content, 100, 100);
    XScrollArea_ensureWidgetVisible(&area, content, 0, 0);
    /* [定性修正 2026-11-05] 目标=内容控件本体：isAncestorOf(自身)=false
     * → Qt（qscrollarea.cpp:450-451）同样早退不滚。此前按「负向滚动
     * 残余缺陷」登记 §8.2 系目标选型的误判（真负向最小滚动应对子控件
     * 调用）。断言保留未滚动行为、期望值随扣条口径（316/266）。 */
    XAPI_EXPECT(XScrollBar_value(hbar) == 316 && XScrollBar_value(vbar) == 266,
                "XScrollArea ensureWidgetVisible(内容本体) 早退不滚"
                "（qscrollarea.cpp:450 isAncestorOf 门，Qt 同）");
    XScrollArea_ensureVisible(&area, 5, 5, 10, 10);
    XAPI_EXPECT(XScrollBar_value(hbar) == 0 && XScrollBar_value(vbar) == 0,
                "XScrollArea ensureVisible 负目标收敛为 0（边界）");
    XScrollArea_ensureWidgetVisible(&area, NULL, 0, 0);
    XAPI_EXPECT(XScrollBar_value(hbar) == 0,
                "XScrollArea ensureWidgetVisible(NULL) 为无操作（边界）");

    /* ================================================================
     * E. takeWidget 取回所有权（对标 takeWidget：parent 置 NULL）。
     * ================================================================ */
    XAPI_EXPECT(XScrollArea_takeWidget(&area) == content &&
                    XScrollArea_widget(&area) == NULL &&
                    XWidget_parentWidget(content) == NULL,
                "XScrollArea takeWidget 取回内容并脱离视口（Qt 同）");
    XAPI_EXPECT(XScrollArea_takeWidget(&area) == NULL,
                "XScrollArea 无内容时 takeWidget 返回 NULL（边界）");

    /* ================================================================
     * F. 替换即销毁旧内容（对标 qscrollarea.cpp:231-238 首行
     *    `delete d->widget`：所有权移交滚动区，装新件前销毁旧件）。
     * ================================================================ */
    {
        XWidget* first = XWidget_create(NULL, 0);
        XWidget* second = XWidget_create(NULL, 0);
        if (first && second) {
            g_ctbDestroyed = 0;
            XObject_connect((XObject*)first,
                              XSignal(XObject_destroyed_signal),
                              (XObject*)first, ctb_destroyedSlot,
                              XConnectionType_Direct);
            XScrollArea_setWidget(&area, first);
            XAPI_EXPECT(XScrollArea_widget(&area) == first,
                        "XScrollArea setWidget 装入第一件");
            XScrollArea_setWidget(&area, second);
            XAPI_EXPECT(g_ctbDestroyed == 1,
                        "XScrollArea setWidget 替换即销毁旧内容（对标 qscrollarea.cpp:237 delete d->widget）");
            XAPI_EXPECT(XScrollArea_widget(&area) == second,
                        "XScrollArea setWidget 替换后新内容生效");
            XScrollArea_setWidget(&area, second); /* 同指针幂等不销毁。 */
            XAPI_EXPECT(g_ctbDestroyed == 1,
                        "XScrollArea setWidget 同指针幂等不触发销毁");
            XScrollArea_takeWidget(&area); /* second 归还调用方。 */
            XClassDelete((XClass*)second);
        } else {
            if (first) XClassDelete((XClass*)first);
            if (second) XClassDelete((XClass*)second);
        }
    }

    XClassDeinit(&area);
    XClassDelete((XClass*)content);
    return failures;
}

#endif /* XWIDGET_ON && XFRAME_ON && XSCROLLBAR_ON && XABSTRACTSCROLLAREA_ON && XSCROLLAREA_ON */

/* ==================== XStatusBar：状态栏消息槽（对标 QStatusBar） ==================== */

#if XWIDGET_ON && XSTATUSBAR_ON

static int containers_statusbar(void)
{
    int failures = 0;
    XStatusBar sb;

    XStatusBar_init(&sb, NULL, 0);
    ctb_sbmConnect((XObject*)&sb);

    /* ================================================================
     * A. timeout<=0 取消在跑的自动清除定时器（对标 qstatusbar.cpp:
     *    494-503 else 分支）：先起 30ms 定时，再以 0 超时换消息——
     *    此前缺 else 分支，第二条消息会在剩余定时内被清空。
     * ================================================================ */
    XStatusBar_showMessage(&sb, "临时甲", 30);
    XStatusBar_showMessage(&sb, "常驻乙", 0);
    ctb_pumpMs(120); /* 越过 30ms 定时到期窗（修复后定时器已被取消）。 */
    XAPI_EXPECT(strcmp(XStatusBar_currentMessage(&sb), "常驻乙") == 0,
                "XStatusBar showMessage(timeout=0) 取消在跑定时器，消息不被清空（对标 qstatusbar.cpp:500-503）");

    /* ================================================================
     * B. 对照组：timeout>0 到期自动清除（验证定时器派发链路有效，
     *    排除 A 段因链路失效而假通过）。
     * ================================================================ */
    XStatusBar_showMessage(&sb, "自动清除", 30);
    ctb_pumpMs(150);
    XAPI_EXPECT(XStatusBar_currentMessage(&sb)[0] == '\0',
                "XStatusBar showMessage(timeout>0) 到期自动清除（对照组）");

    /* ================================================================
     * C. 同文早退不重发 messageChanged（对标 qstatusbar.cpp:504-505）。
     * ================================================================ */
    ctb_sbmReset();
    XStatusBar_showMessage(&sb, "同文", 0);
    XAPI_EXPECT(g_sbmMessageChanged == 1,
                "XStatusBar showMessage 新文发射 messageChanged");
    XStatusBar_showMessage(&sb, "同文", 0);
    XAPI_EXPECT(g_sbmMessageChanged == 1,
                "XStatusBar showMessage 同文早退不重发 messageChanged（Qt 同）");
    XStatusBar_showMessage(&sb, "异文", 0);
    XAPI_EXPECT(g_sbmMessageChanged == 2,
                "XStatusBar showMessage 异文重发 messageChanged");

    XClassDeinit(&sb);
    return failures;
}

#endif /* XWIDGET_ON && XSTATUSBAR_ON */

/* ==================== XScrollBar：滚动条（对标 QScrollBar） ==================== */

#if XWIDGET_ON && XABSTRACTSLIDER_ON && XSCROLLBAR_ON

static int containers_scrollbar(void)
{
    int failures = 0;
    XScrollBar sb;
    XScrollBar hsb;

    /* ================================================================
     * A. 默认值（QScrollBar 文档默认：0..99、singleStep 1、pageStep
     *    10、value 0、tracking 开；无方向构造默认垂直）。
     * ================================================================ */
    XScrollBar_init(&sb, NULL, 0);
    ctb_sbConnect((XObject*)&sb);
    ctb_sbReset();
    XAPI_EXPECT(XScrollBar_orientation(&sb) == 2,
                "XScrollBar 无方向构造默认垂直（Qt 同）");
    XAPI_EXPECT(XScrollBar_minimum(&sb) == 0 && XScrollBar_maximum(&sb) == 99,
                "XScrollBar 默认范围 0..99（Qt 文档同）");
    XAPI_EXPECT(XScrollBar_value(&sb) == 0, "XScrollBar 默认 value=0");
    XAPI_EXPECT(XScrollBar_singleStep(&sb) == 1 &&
                    XScrollBar_pageStep(&sb) == 10,
                "XScrollBar 默认 singleStep=1/pageStep=10（Qt 文档同）");
    XAPI_EXPECT(XAbstractSlider_hasTracking((XAbstractSlider*)&sb),
                "XScrollBar 默认 hasTracking=true（Qt 同，基类转发）");
    XAPI_EXPECT(!XScrollBar_isSliderDown(&sb),
                "XScrollBar 默认 sliderDown=false（Qt 同）");
    {
        XSize hint = XScrollBar_sizeHint(&sb);
        XAPI_EXPECT(hint.width == 16 && hint.height == 41,
                    "XScrollBar 竖直 sizeHint=16x41（Qt 公式"
                    " PM_ScrollBarExtent*2+PM_ScrollBarSliderMin，横竖互换）");
    }

    /* ================================================================
     * B. 方向与范围（setRange 收敛语义对标 Qt qBound）。
     * ================================================================ */
    XScrollBar_init_2(&hsb, (int)XGuiOrientation_Horizontal, NULL, 0);
    XAPI_EXPECT(XScrollBar_orientation(&hsb) == 1,
                "XScrollBar init_2(水平) 带方向构造往返");
    XScrollBar_setOrientation(&hsb, 2);
    XAPI_EXPECT(XScrollBar_orientation(&hsb) == 2,
                "XScrollBar setOrientation 往返");
    XScrollBar_setRange(&sb, 10, 20);
    XAPI_EXPECT(XScrollBar_minimum(&sb) == 10 && XScrollBar_maximum(&sb) == 20,
                "XScrollBar setRange(10,20) 往返");
    XScrollBar_setMinimum(&sb, 15);
    /* Qt 口径：QAbstractSlider::setMinimum(15) 于 10..20 → setRange(15,
     * qMax(max,15)=20)，范围 15..20 不塌缩（仅 min>max 时 setRange 内
     * 部才把 max 收敛为 min）；实现 XAbstractSlider.c 同口径。 */
    XAPI_EXPECT(XScrollBar_minimum(&sb) == 15 && XScrollBar_maximum(&sb) == 20,
                "XScrollBar setMinimum(15) 后范围 15..20（Qt qMax 口径不塌缩）");
    XScrollBar_setRange(&sb, 0, 99);
    XScrollBar_setValue(&sb, 500);
    XAPI_EXPECT(XScrollBar_value(&sb) == 99,
                "XScrollBar setValue 超上限钳位（Qt 同）");
    XScrollBar_setValue(&sb, -5);
    XAPI_EXPECT(XScrollBar_value(&sb) == 0,
                "XScrollBar setValue 低于下限钳位（Qt 同）");
    ctb_sbReset(); /* setRange/钳位路径已发过 valueChanged，重置计数隔离。 */
    XScrollBar_setValue(&sb, 50);
    XAPI_EXPECT(g_sbValueChanged == 1 && g_sbLastValue == 50,
                "XScrollBar setValue 变化发射 valueChanged(50)");
    XScrollBar_setValue(&sb, 50);
    XAPI_EXPECT(g_sbValueChanged == 1,
                "XScrollBar setValue 同值不重发 valueChanged（Qt 同）");

    /* ================================================================
     * C. 动作与步进（triggerAction 数值与 Qt SliderAction 一致）。
     * ================================================================ */
    XScrollBar_setSingleStep(&sb, 5);
    XScrollBar_setPageStep(&sb, 20);
    XAPI_EXPECT(XScrollBar_singleStep(&sb) == 5 && XScrollBar_pageStep(&sb) == 20,
                "XScrollBar setSingleStep/setPageStep 往返");
    XAbstractSlider_triggerAction((XAbstractSlider*)&sb,
                                  XAbstractSliderSliderAction_PageStepAdd);
    XAPI_EXPECT(XScrollBar_value(&sb) == 70 && g_sbActionTriggered >= 1 &&
                    g_sbLastAction == (int)XAbstractSliderSliderAction_PageStepAdd,
                "XScrollBar triggerAction(PageStepAdd) 前进一页并发 actionTriggered");
    XAbstractSlider_triggerAction((XAbstractSlider*)&sb,
                                  XAbstractSliderSliderAction_ToMaximum);
    XAPI_EXPECT(XScrollBar_value(&sb) == 99,
                "XScrollBar triggerAction(ToMaximum) 跳到上限");
    XAbstractSlider_triggerAction((XAbstractSlider*)&sb,
                                  XAbstractSliderSliderAction_ToMinimum);
    XAPI_EXPECT(XScrollBar_value(&sb) == 0,
                "XScrollBar triggerAction(ToMinimum) 跳到下限");
    /* 键盘步进（基类 keyPressEvent：垂直条 Key_Up 单步增，Qt 同向）。 */
    ctb_sbReset();
    XScrollBar_setValue(&sb, 10);
    ctb_sbReset();
    ctb_injectKey((XWidget*)&sb, XEVENT_TYPE_KEY_PRESS, XKey_Up);
    /* [断言口径修正 2026-11-05] QScrollBar 构造 invertedControls=true
     * （qscrollbar.cpp:348，"the scrollbar is inverted"）——Key_Up 走
     * SingleStepSub：10 → 5（此前期望 +15 是普通滑杆口径）。 */
    XAPI_EXPECT(XScrollBar_value(&sb) == 5 && g_sbActionTriggered == 1,
                "XScrollBar Key_Up 按单步 5 后退（invertedControls，Qt 同）");
#if XWINDOWEVENT_ON
    /* 滚轮步进（120 角度=1 单步，余数累积；正角度单步增）。 */
    ctb_sbReset();
    ctb_injectWheel((XWidget*)&sb, 120);
    /* [断言口径修正 2026-11-05] offset=1 → steps=wheelScrollLines(3)×
     * 1×5=15，invertedControls 取负 -15 → 5-15 钳下限 0。 */
    XAPI_EXPECT(XScrollBar_value(&sb) == 0,
                "XScrollBar 滚轮 +120 三行步退并钳下限（invertedControls，"
                "Qt 同）");
    ctb_injectWheel((XWidget*)&sb, -240);
    /* [断言口径修正 2026-11-05] offset=-2 → steps=3×(-2)×5=-30，inverted
     * 取负 +30 → 单次滚动钳一页 pageStep(20) → 0+20。 */
    XAPI_EXPECT(XScrollBar_value(&sb) == 20,
                "XScrollBar 滚轮 -240 前进钳一页 20（3 行/格 + inverted + "
                "pageStep 钳，Qt 同）");
#endif /* XWINDOWEVENT_ON */

    /* ================================================================
     * D. 按下状态与翻转（setSliderDown 切换发射 pressed/released）。
     * ================================================================ */
    ctb_sbReset();
    XScrollBar_setSliderDown(&sb, true);
    XAPI_EXPECT(XScrollBar_isSliderDown(&sb) && g_sbPressed == 1,
                "XScrollBar setSliderDown(true) 发射 sliderPressed（Qt 同）");
    XScrollBar_setSliderDown(&sb, false);
    XAPI_EXPECT(!XScrollBar_isSliderDown(&sb) && g_sbReleased == 1,
                "XScrollBar setSliderDown(false) 发射 sliderReleased（Qt 同）");
    XAbstractSlider_setInvertedAppearance((XAbstractSlider*)&sb, true);
    XAPI_EXPECT(XAbstractSlider_invertedAppearance((XAbstractSlider*)&sb),
                "XScrollBar setInvertedAppearance 往返");
    XAbstractSlider_setInvertedAppearance((XAbstractSlider*)&sb, false);
    XAbstractSlider_setInvertedControls((XAbstractSlider*)&sb, true);
    XAPI_EXPECT(XAbstractSlider_invertedControls((XAbstractSlider*)&sb),
                "XScrollBar setInvertedControls 往返");
    XAbstractSlider_setInvertedControls((XAbstractSlider*)&sb, false);
    XAbstractSlider_setTracking((XAbstractSlider*)&sb, false);
    XAPI_EXPECT(!XAbstractSlider_hasTracking((XAbstractSlider*)&sb),
                "XScrollBar setTracking(false) 往返（基类转发）");
    XAbstractSlider_setTracking((XAbstractSlider*)&sb, true);

    /* ================================================================
     * E. 右键标准菜单（对标 contextMenuEvent 标准菜单；所有权转移
     *    调用方；NULL 入参返回 NULL）。
     * ================================================================ */
#if XMENU_ON
    {
        XMenu* menu = XScrollBar_createStandardContextMenu(&sb);
        XAPI_EXPECT(menu != NULL,
                    "XScrollBar createStandardContextMenu 返回菜单（Qt 对标）");
        if (menu) XClassDelete((XClass*)menu);
        XAPI_EXPECT(XScrollBar_createStandardContextMenu(NULL) == NULL,
                    "XScrollBar createStandardContextMenu(NULL) 返回 NULL");
    }
#endif /* XMENU_ON */

    /* ================================================================
     * F. NULL 口径。
     * ================================================================ */
    XAPI_EXPECT(XScrollBar_minimum(NULL) == 0 && XScrollBar_maximum(NULL) == 99 &&
                    XScrollBar_value(NULL) == 0,
                "XScrollBar NULL 查询返回默认范围/值");
    XAPI_EXPECT(XScrollBar_orientation(NULL) == 1 &&
                    !XScrollBar_isSliderDown(NULL),
                "XScrollBar NULL 查询方向/按下态返回默认值");

    XClassDeinit(&hsb);
    XClassDeinit(&sb);
    return failures;
}

#endif /* XWIDGET_ON && XABSTRACTSLIDER_ON && XSCROLLBAR_ON */

/* ==================== XAbstractScrollArea：滚动区域基类 ==================== */

#if XWIDGET_ON && XFRAME_ON && XSCROLLBAR_ON && XABSTRACTSCROLLAREA_ON

static int containers_abstractscrollarea(void)
{
    int failures = 0;
    XAbstractScrollArea area;
    XWidget cornerWidget;
    XWidget sbWidget;
    XWidget* newViewport;
    XScrollBar* newVBar;
    const XWidget** sbList;
    int i;
    int sbCount;

    XWidget_init(&cornerWidget, NULL, 0);
    XWidget_init(&sbWidget, NULL, 0);

    /* ================================================================
     * A. 结构与默认值（Qt QAbstractScrollArea 默认 AsNeeded 双策略；
     *    视口/双滚动条惰性齐备）。
     * ================================================================ */
    XAbstractScrollArea_init(&area, NULL, 0);
    XAPI_EXPECT(XAbstractScrollArea_viewport(&area) != NULL,
                "XAbstractScrollArea 内建视口非空");
    XAPI_EXPECT(XAbstractScrollArea_verticalScrollBar(&area) != NULL &&
                XAbstractScrollArea_horizontalScrollBar(&area) != NULL,
                "XAbstractScrollArea 内建垂直/水平滚动条非空");
    XAPI_EXPECT((const XWidget*)XAbstractScrollArea_viewport(&area) !=
                    (const XWidget*)XAbstractScrollArea_verticalScrollBar(&area),
                "XAbstractScrollArea 视口与滚动条为独立子控件");
    XAPI_EXPECT(XScrollBar_orientation(XAbstractScrollArea_verticalScrollBar(&area)) == 2 &&
                    XScrollBar_orientation(XAbstractScrollArea_horizontalScrollBar(&area)) == 1,
                "XAbstractScrollArea 垂直/水平滚动条方向各就各位");
    XAPI_EXPECT(XAbstractScrollArea_verticalScrollBarPolicy(&area) ==
                    XScrollBarPolicy_AsNeeded &&
                XAbstractScrollArea_horizontalScrollBarPolicy(&area) ==
                    XScrollBarPolicy_AsNeeded,
                "XAbstractScrollArea 默认双策略 AsNeeded（Qt 同）");
    {
        XSize hint = XWidget_sizeHint_base((const XWidget*)&area);
        XAPI_EXPECT(hint.width == 256 && hint.height == 192,
                    "XAbstractScrollArea sizeHint=256x192（本库基准提示）");
    }
    XAPI_EXPECT(XAbstractScrollArea_sizeAdjustPolicy(&area) ==
                    XAbstractScrollAreaSizeAdjustPolicy_AdjustIgnored,
                "XAbstractScrollArea 默认 sizeAdjustPolicy=AdjustIgnored（Qt 同）");
    XAPI_EXPECT(XAbstractScrollArea_cornerWidget(&area) == NULL,
                "XAbstractScrollArea 默认无右下角控件");

    /* ================================================================
     * B. 策略往返与几何响应（AlwaysOn 后垂直条贴右缘，条厚=条 sizeHint
     *    16——Qt layoutChildren 同口径；几何/map 状态断言口径）。
     * ================================================================ */
    XAbstractScrollArea_setVerticalScrollBarPolicy(
        &area, XScrollBarPolicy_AlwaysOn);
    XAPI_EXPECT(XAbstractScrollArea_verticalScrollBarPolicy(&area) ==
                    XScrollBarPolicy_AlwaysOn,
                "XAbstractScrollArea setVerticalScrollBarPolicy(AlwaysOn) 往返");
    XAPI_EXPECT(XScrollBar_orientation(XAbstractScrollArea_verticalScrollBar(&area)) ==
                        2 &&
                    XWidget_x((XWidget*)XAbstractScrollArea_verticalScrollBar(&area)) ==
                        XWidget_width((XWidget*)&area) - 16,
                "XAbstractScrollArea AlwaysOn 后垂直条贴右缘（宽 16 布局，"
                "条 sizeHint 竖直流向宽）");
    XAbstractScrollArea_setHorizontalScrollBarPolicy(
        &area, XScrollBarPolicy_AlwaysOff);
    XAPI_EXPECT(XAbstractScrollArea_horizontalScrollBarPolicy(&area) ==
                    XScrollBarPolicy_AlwaysOff,
                "XAbstractScrollArea setHorizontalScrollBarPolicy(AlwaysOff) 往返");
    XAbstractScrollArea_setHorizontalScrollBarPolicy(
        &area, XScrollBarPolicy_AsNeeded);

    /* ================================================================
     * C. 内容尺寸驱动滚动范围（对标 Qt range = content - viewport）。
     * ================================================================ */
    XAbstractScrollArea_setContentSize(&area, 500, 300);
    /* [断言口径修正 2026-11-11] 条厚=条 sizeHint 16（Qt 口径）：内容
     * 500 宽超视口 → 水平条 AsNeeded 显形，挤压视口高
     * 150-16=134 → 垂直 max=300-134=166（与下方水平 max=316 同口径）。 */
    XAPI_EXPECT(XScrollBar_maximum(XAbstractScrollArea_verticalScrollBar(&area)) == 166,
                "XAbstractScrollArea 内容 300 视口 134（扣常显水平条）→ "
                "垂直 max=166");
    /* B 段已置垂直条 AlwaysOn：视口宽 = 200-16 = 184（resizeEvent 布局
     * 口径，对标 Qt 常显垂直条挤压视口）→ 水平 max = 500-184 = 316。 */
    XAPI_EXPECT(XScrollBar_maximum(XAbstractScrollArea_horizontalScrollBar(&area)) == 316,
                "XAbstractScrollArea 内容 500 宽视口 184（扣 AlwaysOn 垂直条）→ 水平 max=316");
    XAbstractScrollArea_setContentSize(&area, 100, 100);
    XAPI_EXPECT(XScrollBar_maximum(XAbstractScrollArea_verticalScrollBar(&area)) == 0 &&
                    XScrollBar_maximum(XAbstractScrollArea_horizontalScrollBar(&area)) == 0,
                "XAbstractScrollArea 内容小于视口 → 范围归零不可滚（Qt 同）");

    /* ================================================================
     * D. 最大视口与角控件/附加控件。
     * ================================================================ */
    {
        XSize mv;
        XAbstractScrollArea_setVerticalScrollBarPolicy(
            &area, XScrollBarPolicy_AlwaysOn);
        mv = XAbstractScrollArea_maximumViewportSize(&area);
        XAPI_EXPECT(mv.width == XWidget_width((XWidget*)&area) - 16 &&
                        mv.height == XWidget_height((XWidget*)&area),
                    "XAbstractScrollArea 最大视口扣除常显垂直条宽 16（条 sizeHint）");
        XAbstractScrollArea_setVerticalScrollBarPolicy(
            &area, XScrollBarPolicy_AsNeeded);
        mv = XAbstractScrollArea_maximumViewportSize(&area);
        XAPI_EXPECT(mv.width == XWidget_width((XWidget*)&area) &&
                        mv.height == XWidget_height((XWidget*)&area),
                    "XAbstractScrollArea 无常显条时最大视口=控件矩形");
    }
    XAbstractScrollArea_setCornerWidget(&area, &cornerWidget);
    XAPI_EXPECT(XAbstractScrollArea_cornerWidget(&area) == &cornerWidget,
                "XAbstractScrollArea setCornerWidget/cornerWidget 往返");
    /* 接管语义（对标 qabstractscrollarea.cpp:709-728）：repaint 归滚动
     * 区并 show；替换时旧件隐藏不销毁。 */
    XAPI_EXPECT(XWidget_parentWidget(&cornerWidget) == (XWidget*)&area,
                "XAbstractScrollArea setCornerWidget reparent 归滚动区（Qt 接管语义）");
    {
        XWidget* corner2 = XWidget_create(NULL, 0);
        if (corner2) {
            XAbstractScrollArea_setCornerWidget(&area, corner2);
            XAPI_EXPECT(XAbstractScrollArea_cornerWidget(&area) == corner2 &&
                            XWidget_parentWidget(corner2) == (XWidget*)&area &&
                            XWidget_isHidden(&cornerWidget),
                        "XAbstractScrollArea setCornerWidget 替换：旧角件隐藏、新角件挂接");
            /* 先清槽再销毁（Qt 同接管语义下槽位指针归滚动区管理）。 */
            XAbstractScrollArea_setCornerWidget(&area, NULL);
            XClassDelete((XClass*)corner2);
            XAbstractScrollArea_setCornerWidget(&area, &cornerWidget);
        }
    }
    /* 视口边距（对标 setViewportMargins，qabstractscrollarea.h:71-72）：
     * 视口/最大视口按收边矩形推导。 */
    XAbstractScrollArea_setViewportMargins(&area, 10, 6, 0, 0);
    XAPI_EXPECT(XAbstractScrollArea_viewport(&area) &&
                    XWidget_x(XAbstractScrollArea_viewport(&area)) == 10 &&
                    XWidget_y(XAbstractScrollArea_viewport(&area)) == 6,
                "XAbstractScrollArea setViewportMargins 视口按边距内收");
    {
        XSize mv = XAbstractScrollArea_maximumViewportSize(&area);
        XAPI_EXPECT(mv.width == XWidget_width((XWidget*)&area) - 10 &&
                        mv.height == XWidget_height((XWidget*)&area) - 6,
                    "XAbstractScrollArea setViewportMargins 最大视口扣除边距");
    }
    /* 负值边距：Qt 原样存储、等价向外扩边，**不钳 0**
     * （qabstractscrollarea.cpp:819-827 无钳位；本机 Qt 6.8.0 + offscreen
     * 探针：setViewportMargins(-5,-5,-5,-5) 后视口 geometry 变为
     * (-4,-4,208,158)，即向外各扩 5px）。X 侧无帧宽，视口
     * (-5,-5,210,160)。 */
    XAbstractScrollArea_setViewportMargins(&area, -5, -5, -5, -5);
    XAPI_EXPECT(XWidget_x(XAbstractScrollArea_viewport(&area)) == -5 &&
                    XWidget_y(XAbstractScrollArea_viewport(&area)) == -5 &&
                    XWidget_width(XAbstractScrollArea_viewport(&area)) ==
                        XWidget_width((XWidget*)&area) + 10,
                "XAbstractScrollArea setViewportMargins 负值向外扩边（Qt 同，"
                "不钳 0）");
    XAbstractScrollArea_addScrollBarWidget(&area, &sbWidget,
                                           (int)XAlignment_Left);
    sbList = XAbstractScrollArea_scrollBarWidgets(&area, (int)XAlignment_Left);
    sbCount = 0;
    if (sbList) {
        for (i = 0; i < 8; ++i) {
            if (!sbList[i]) break;
            ++sbCount;
        }
    }
    XAPI_EXPECT(sbCount == 1 && sbList && sbList[0] == &sbWidget,
                "XAbstractScrollArea addScrollBarWidget 挂靠并可枚举");
    XAPI_EXPECT(XAbstractScrollArea_scrollBarWidgets(NULL, 0) == NULL,
                "XAbstractScrollArea scrollBarWidgets(NULL) 返回 NULL（边界）");

    /* ================================================================
     * E. 视口与滚动条替换（对标 setViewport/setVerticalScrollBar：
     *    接管新对象并删除旧对象）。
     * ================================================================ */
    newViewport = XWidget_create(NULL, 0);
    if (newViewport) {
        XWidget* repl;
        XAbstractScrollArea_setViewport(&area, newViewport);
        XAPI_EXPECT(XAbstractScrollArea_viewport(&area) == newViewport,
                    "XAbstractScrollArea setViewport 替换视口");
        /* 对标 QAbstractScrollArea::setViewport（qabstractscrollarea.cpp:
         * 491-514）：`if (!widget) widget = new QWidget;`——NULL 入参
         * **新建缺省视口**（旧视口随换装销毁），不是无操作。本机 Qt 6.8.0
         * + offscreen 探针：setViewport(nullptr) 后 viewport() 变为新对象
         * 且 parentWidget()==滚动区。 */
        XAbstractScrollArea_setViewport(&area, NULL);
        repl = XAbstractScrollArea_viewport(&area);
        XAPI_EXPECT(repl != NULL && repl != newViewport &&
                        XWidget_parentWidget(repl) == (XWidget*)&area,
                    "XAbstractScrollArea setViewport(NULL) 新建缺省视口（Qt 同）");
    }
    /* P2 批次起对标 Qt：setVerticalScrollBar(NULL) 被拒绝（Qt 首行
     * 判空返回），现有滚动条保持不变。 */
    XAbstractScrollArea_setVerticalScrollBar(&area, NULL);
    XAPI_EXPECT(XAbstractScrollArea_verticalScrollBar(&area) != NULL,
                "setVerticalScrollBar(NULL) 被拒绝（对标 Qt 判空返回）");
    newVBar = XScrollBar_create_2((int)XGuiOrientation_Vertical,
                                  NULL, 0);
    if (newVBar) {
        XAbstractScrollArea_setVerticalScrollBar(&area, newVBar);
        XAPI_EXPECT(XAbstractScrollArea_verticalScrollBar(&area) == newVBar,
                    "XAbstractScrollArea setVerticalScrollBar 接管新条");
    }

    /* ================================================================
     * F. 尺寸自适应策略与 NULL 口径。
     * ================================================================ */
    XAbstractScrollArea_setSizeAdjustPolicy(
        &area, XAbstractScrollAreaSizeAdjustPolicy_AdjustToContents);
    XAPI_EXPECT(XAbstractScrollArea_sizeAdjustPolicy(&area) ==
                    XAbstractScrollAreaSizeAdjustPolicy_AdjustToContents,
                "XAbstractScrollArea setSizeAdjustPolicy 往返");
    XAbstractScrollArea_setSizeAdjustPolicy(
        &area, XAbstractScrollAreaSizeAdjustPolicy_AdjustIgnored);
    XAPI_EXPECT(XAbstractScrollArea_viewport(NULL) == NULL &&
                    XAbstractScrollArea_verticalScrollBar(NULL) == NULL &&
                    XAbstractScrollArea_cornerWidget(NULL) == NULL,
                "XAbstractScrollArea NULL 查询返回 NULL");

    XClassDeinit(&area); /* newVBar 与当前视口均为其子控件随级联释放；
                          * 被换下的 newViewport 已 deleteLater，析构时
                          * 连同挂起删除事件一并收口。 */
    return failures;
}

#endif /* XWIDGET_ON && XFRAME_ON && XSCROLLBAR_ON && XABSTRACTSCROLLAREA_ON */

/* ==================== XToolBox：工具箱（对标 QToolBox） ==================== */

#if XWIDGET_ON && XFRAME_ON && XTOOLBOX_ON

static int containers_toolbox(void)
{
    int failures = 0;
    XToolBox tb;
    XToolBox tb2;
    XToolBox tb3;
    XWidget* w1;
    XWidget* w2;
    XWidget* w3;
    XWidget* wOnly;
    XWidget* wa;
    XWidget* wb;
    XWidget* wc;

    w1 = XWidget_create(NULL, 0);
    w2 = XWidget_create(NULL, 0);
    w3 = XWidget_create(NULL, 0);
    wOnly = XWidget_create(NULL, 0);
    wa = XWidget_create(NULL, 0);
    wb = XWidget_create(NULL, 0);
    wc = XWidget_create(NULL, 0);
    if (!w1 || !w2 || !w3 || !wOnly || !wa || !wb || !wc) return 0;

    /* ================================================================
     * A. 默认值与首页自动选中（Qt QToolBox 空箱 currentIndex=-1）。
     * ================================================================ */
    XToolBox_init(&tb, NULL, 0);
    ctb_tboxConnect((XObject*)&tb);
    ctb_tboxReset();
    XAPI_EXPECT(XToolBox_count(&tb) == 0 && XToolBox_currentIndex(&tb) == -1,
                "XToolBox 空箱 count=0 且 currentIndex=-1（Qt 同）");
    XAPI_EXPECT(XToolBox_currentWidget(&tb) == NULL,
                "XToolBox 空箱 currentWidget=NULL");
    XAPI_EXPECT(XToolBox_addItem(&tb, w1, "页一") == 0,
                "XToolBox addItem 首条返回索引 0");
    XAPI_EXPECT(XToolBox_count(&tb) == 1 && XToolBox_currentIndex(&tb) == 0 &&
                    g_tboxCurrentChanged == 1,
                "XToolBox 首条加入自动选中并发 currentChanged(0)（Qt 同）");
    XAPI_EXPECT(strcmp(xapi_cstr(XToolBox_itemText(&tb, 0)), "页一") == 0,
                "XToolBox itemText 读回条目文本");
    XToolBox_addItem(&tb, w2, "页二");
    XAPI_EXPECT(XToolBox_count(&tb) == 2 && XToolBox_currentIndex(&tb) == 0,
                "XToolBox 追加条目不改变当前页（Qt 同）");

    /* ================================================================
     * B. 查找与当前页迁移。
     * ================================================================ */
    XAPI_EXPECT(XToolBox_indexOf(&tb, w2) == 1 && XToolBox_widget(&tb, 1) == w2,
                "XToolBox indexOf/widget 往返");
    XAPI_EXPECT(XToolBox_widget(&tb, 9) == NULL && XToolBox_indexOf(&tb, NULL) == -1,
                "XToolBox 越界 widget/NULL indexOf 返回 NULL/-1（边界）");
    ctb_tboxReset();
    XToolBox_setCurrentIndex(&tb, 1);
    XAPI_EXPECT(XToolBox_currentIndex(&tb) == 1 &&
                    XToolBox_currentWidget(&tb) == w2 &&
                    g_tboxCurrentChanged == 1,
                "XToolBox setCurrentIndex 迁移并发射 currentChanged(1)");
    {
        int before = g_tboxCurrentChanged;
        XToolBox_setCurrentIndex(&tb, 99);
        XToolBox_setCurrentIndex(&tb, -1);
        XAPI_EXPECT(XToolBox_currentIndex(&tb) == 1,
                    "XToolBox setCurrentIndex 越界被忽略（Qt 同）");
        XToolBox_setCurrentIndex(&tb, 1);
        XAPI_EXPECT(g_tboxCurrentChanged == before,
                    "XToolBox setCurrentIndex 同值/越界不重发信号");
    }
    XToolBox_setCurrentWidget(&tb, w1);
    XAPI_EXPECT(XToolBox_currentIndex(&tb) == 0,
                "XToolBox setCurrentWidget 按控件迁移（Qt 同）");

    /* ================================================================
     * C. 条目属性（Qt setItemEnabled 语义）。
     * ================================================================ */
    XAPI_EXPECT(XToolBox_isItemEnabled(&tb, 1), "XToolBox 新条目默认启用");
    XToolBox_setItemEnabled(&tb, 1, false);
    XAPI_EXPECT(!XToolBox_isItemEnabled(&tb, 1),
                "XToolBox setItemEnabled(false) 往返");
    XToolBox_setCurrentIndex(&tb, 1);
    /* [Qt 6.8.3 定案 qtoolbox.cpp:387-403 + 110-115] setCurrentIndex 只拦
     * 越界与同页，page(index) 不检查 enabled → **程序化切换允许落在禁用条目
     * 上**；"禁用条目不可点选"是页头按钮 setEnabled(false) 后 clicked 不
     * 发射的交互层语义，API 层不拦截。 */
    XAPI_EXPECT(XToolBox_currentIndex(&tb) == 1,
                "XToolBox 禁用条目仍可被程序化选中（Qt 同：setCurrentIndex 不检查 enabled）");
    XToolBox_setItemEnabled(&tb, 1, true);
    /* 禁用**当前页**时 Qt 自动切到相邻启用页（qtoolbox.cpp:552-571）。 */
    XToolBox_setCurrentIndex(&tb, 0);
    XToolBox_setItemEnabled(&tb, 0, false);
    XAPI_EXPECT(XToolBox_currentIndex(&tb) == 1,
                "XToolBox 禁用当前页自动切到相邻启用页（Qt 同）");
    XToolBox_setItemEnabled(&tb, 0, true);
    XToolBox_setCurrentIndex(&tb, 0);
    XToolBox_setItemText(&tb, 0, "改名");
    XAPI_EXPECT(strcmp(xapi_cstr(XToolBox_itemText(&tb, 0)), "改名") == 0,
                "XToolBox setItemText 往返");
    XAPI_EXPECT(strcmp(xapi_cstr(XToolBox_itemText(&tb, 9)), "") == 0,
                "XToolBox 越界 itemText 返回空串（边界）");
    XToolBox_setItemIcon_2(&tb, 0, "box.png");
    {
        const XString* icon = XToolBox_itemIcon(&tb, 0);
        XAPI_EXPECT(icon != NULL && strcmp(xapi_u8(icon), "box.png") == 0,
                    "XToolBox setItemIcon/itemIcon 往返");
    }
    XAPI_EXPECT(XToolBox_itemIcon(&tb, 9) == NULL,
                "XToolBox 越界 itemIcon 返回 NULL（边界）");
    XToolBox_setItemIcon_2(&tb, 0, NULL);
    XAPI_EXPECT(XToolBox_itemIcon(&tb, 0) == NULL,
                "XToolBox setItemIcon(NULL) 清除图标");
    XToolBox_setItemToolTip_2(&tb, 0, "箱提示");
    {
        const XString* tip = XToolBox_itemToolTip(&tb, 0);
        XAPI_EXPECT(tip != NULL && strcmp(xapi_u8(tip), "箱提示") == 0,
                    "XToolBox setItemToolTip/itemToolTip 往返（仅存状态）");
    }
    XToolBox_setItemToolTip_2(&tb, 0, NULL);

    /* ================================================================
     * D. 插入与移除（insertItem 真插队；removeItem 不销毁控件、保持
     *    父子关系——Qt 同；移除当前页迁移到邻近条目）。
     * ================================================================ */
    XToolBox_insertItem(&tb, 0, w3, "顶部");
    XAPI_EXPECT(XToolBox_count(&tb) == 3 && XToolBox_indexOf(&tb, w3) == 0,
                "XToolBox insertItem(0) 真插队到最前");
    XToolBox_removeItem(&tb, 0);
    XAPI_EXPECT(XToolBox_count(&tb) == 2 && XToolBox_indexOf(&tb, w3) == -1,
                "XToolBox removeItem 移除条目");
    /* 对标 QToolBox::removeItem（qtoolbox.cpp:453-462 → _q_widgetDestroyed
     * qtoolbox.cpp:423-449）：控件**不销毁**且仍以本工具箱为父
     * （`w->setParent(this)`），只是出表并不可见。本机 Qt 6.8.0 +
     * offscreen 探针：removeItem 后 page.parentWidget()==toolbox、
     * isWindow()=0、isVisible()=0。父链保留 ⇒ 随工具箱析构级联释放，
     * 调用方不得再单独 XClassDelete（否则双重释放）。 */
    XAPI_EXPECT(XWidget_parentWidget(w3) == (XWidget*)&tb &&
                    !XWidget_isVisible(w3),
                "XToolBox removeItem 控件不销毁、仍以工具箱为父并不可见"
                "（Qt 同）");
    XToolBox_removeItem(&tb, 9);
    XAPI_EXPECT(XToolBox_count(&tb) == 2,
                "XToolBox removeItem 越界为无操作（边界）");
    /* fresh tb2：空箱负/越界插入收敛为追加，首条自动选中。 */
    XToolBox_init(&tb2, NULL, 0);
    ctb_tboxConnect((XObject*)&tb2);
    XAPI_EXPECT(XToolBox_insertItem(&tb2, -3, wOnly, "唯一") == 0 &&
                    XToolBox_currentIndex(&tb2) == 0 &&
                    strcmp(xapi_cstr(XToolBox_itemText(&tb2, 0)), "唯一") == 0,
                "XToolBox 空箱越界插入收敛为 0 且自动选中");
    XToolBox_removeItem(&tb2, 0);
    XAPI_EXPECT(XToolBox_count(&tb2) == 0 && XToolBox_currentIndex(&tb2) == -1,
                "XToolBox 移除末条后回到空箱态 currentIndex=-1");
    /* fresh tb3：移除当前条目后按 Qt 固定切到索引 0（_q_widgetDestroyed
     * 内 `q->setCurrentIndex(0)`；本机 Qt 6.8.0 探针：3 条当前=1 时
     * removeItem(1) → currentIndex=0，不是原位置也不是后继）。 */
    XToolBox_init(&tb3, NULL, 0);
    ctb_tboxConnect((XObject*)&tb3);
    XToolBox_addItem(&tb3, wa, "甲");
    XToolBox_addItem(&tb3, wb, "乙");
    XToolBox_addItem(&tb3, wc, "丙");
    XToolBox_removeItem(&tb3, 0);
    XAPI_EXPECT(XToolBox_currentIndex(&tb3) == 0 &&
                    XToolBox_currentWidget(&tb3) == wb,
                "XToolBox 移除当前条目后激活索引 0（Qt 同）");

    /* 移除的页仍以工具箱为父（Qt `w->setParent(this)`）⇒ 随各工具箱
     * 析构级联释放；此处**不得**再显式 XClassDelete(w3/wOnly/wa)。 */
    XClassDeinit(&tb3); /* wa（已出表）/wb/wc 均为子控件，随级联释放。 */
    XClassDeinit(&tb2); /* 空箱析构；wOnly（已出表）随级联释放。 */
    XClassDeinit(&tb);  /* w1/w2 仍为子控件、w3 已出表，均随级联释放。 */
    return failures;
}

#endif /* XWIDGET_ON && XFRAME_ON && XTOOLBOX_ON */

/* ==================== XMdiArea / XMdiSubWindow：多文档区域 ==================== */

#if XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XMDIAREA_ON

static int containers_mdi(void)
{
    int failures = 0;
    XMdiArea area;
    XMdiSubWindow solo;
    XMdiSubWindow* sw1;
    XMdiSubWindow* sw2;
    XWidget* content1;
    XWidget* content2;
    const XVector* list;
#if XMENU_ON
    XMenu* menu1;
    XMenu* menu2;
#endif

    content1 = XWidget_create(NULL, 0);
    content2 = XWidget_create(NULL, 0);
    if (!content1 || !content2) return 0;

    /* ================================================================
     * A. 默认值（Qt QMdiArea 构造默认）。
     * ================================================================ */
    XMdiArea_init(&area, NULL, 0);
    ctb_mdiConnectArea((XObject*)&area);
    ctb_mdiReset();
    XAPI_EXPECT(XMdiArea_viewMode(&area) == XMdiAreaViewMode_SubWindowView,
                "XMdiArea 默认视图模式=SubWindowView（Qt 同）");
    XAPI_EXPECT(XMdiArea_activationOrder(&area) ==
                    XMdiAreaWindowOrder_CreationOrder,
                "XMdiArea 默认激活顺序=CreationOrder（Qt 同）");
    XAPI_EXPECT(!XMdiArea_tabsMovable(&area) && !XMdiArea_tabsClosable(&area),
                "XMdiArea 默认 tabsMovable/tabsClosable=false（Qt 同）");
    XAPI_EXPECT(!XMdiArea_documentMode(&area),
                "XMdiArea 默认 documentMode=false（Qt 同）");
    XAPI_EXPECT(XMdiArea_tabPosition(&area) == 0 && XMdiArea_tabShape(&area) == 0,
                "XMdiArea 默认页签位置/形状=North/Rounded");
    /* 〔2026-12-10 订正〕Qt 构造器 setBackground(palette().brush(Dark))
     * （qmdiarea.cpp:1679）⇒ 缺省非 NoBrush（旧断言 =0 锁的是旧行为）。 */
    XAPI_EXPECT(XMdiArea_background(&area) != 0,
                "XMdiArea 默认背景=调色板 Dark（非 NoBrush，Qt qmdiarea.cpp:1679）");
    XAPI_EXPECT(!XMdiArea_testOption(&area,
                                     XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation),
                "XMdiArea 默认选项位全空（Qt 同）");
    XAPI_EXPECT(XMdiArea_subWindowCount(&area) == 0 &&
                    XMdiArea_activeSubWindow(&area) == NULL &&
                    XMdiArea_currentSubWindow(&area) == NULL,
                "XMdiArea 空区域无子窗口无激活");
    list = XMdiArea_subWindowList(&area);
    XAPI_EXPECT(list != NULL &&
                    (int)XVector_size_base((const XContainer*)list) == 0,
                "XMdiArea subWindowList 非空且长度 0");

    /* ================================================================
     * B. 子窗口增删与激活（addSubWindow 不自动激活；激活推迟到区域 show）。
     * ================================================================ */
    sw1 = XMdiArea_addSubWindow(&area, content1);
    XAPI_EXPECT(sw1 != NULL && XMdiArea_subWindowCount(&area) == 1,
                "XMdiArea addSubWindow 返回子窗口并入列");
    if (sw1) ctb_mdiConnectSub((XObject*)sw1); /* C 段 aboutToActivate 采
     * 样需接子窗口自身信号（addSubWindow 堆建对象，非 solo）。 */
    /* 〔2026-12-10 订正〕Qt addSubWindow 只 appendChild、不 show/不激活
     * （qmdiarea.cpp:1944-1977；激活推迟到区域 showEvent :2399-2401）
     * ⇒ add 后 active/current 均为 NULL、subWindowActivated 不发。 */
    XAPI_EXPECT(XMdiArea_activeSubWindow(&area) == NULL,
                "XMdiArea 新增子窗口不自动激活（Qt addSubWindow 不 show/不激活）");
    /* Qt currentSubWindow 在 d->active 为空且区域未激活时回退激活史首项
     * （qmdiarea.cpp:1761-1779：indicesToActivatedChildren[0]）⇒ add 后
     * current 即该子窗；旧断言把 current 与 active 当同义，锁错了行为。 */
    XAPI_EXPECT(XMdiArea_currentSubWindow(&area) == sw1,
                "XMdiArea 未激活时 currentSubWindow 回退激活史首项"
                "（Qt qmdiarea.cpp:1761-1779）");
    XAPI_EXPECT(g_mdiActivated == 0,
                "XMdiArea addSubWindow 不发 subWindowActivated");
    XAPI_EXPECT(XMdiSubWindow_mdiArea(sw1) == &area,
                "XMdiSubWindow mdiArea 反查归属区域（Qt 同）");
    XAPI_EXPECT(XMdiSubWindow_widget(sw1) == content1,
                "XMdiSubWindow setWidget 后内容可查");
    sw2 = XMdiArea_addSubWindow(&area, content2);
    XAPI_EXPECT(XMdiArea_subWindowCount(&area) == 2 &&
                    XMdiArea_activeSubWindow(&area) == NULL,
                "XMdiArea 第二子窗口加入仍不激活（Qt addSubWindow 不 show/不激活）");
    XAPI_EXPECT(XMdiSubWindow_mdiArea(sw2) == &area && sw2 != sw1,
                "XMdiArea 双子窗口独立且均归属区域");

    /* ================================================================
     * C. 激活遍历（activateNext/Previous 循环回绕；setActiveSubWindow
     *    触发 aboutToActivate）。
     * ================================================================ */
    ctb_mdiReset();
    XMdiArea_activateNextSubWindow(&area);
    XAPI_EXPECT(XMdiArea_activeSubWindow(&area) == sw1,
                "XMdiArea activateNext 回绕到首窗（Qt 循环语义）");
    XMdiArea_activatePreviousSubWindow(&area);
    XAPI_EXPECT(XMdiArea_activeSubWindow(&area) == sw2,
                "XMdiArea activatePrevious 回绕到末窗");
    ctb_mdiReset();
    XMdiArea_setActiveSubWindow(&area, sw1);
    XAPI_EXPECT(XMdiArea_activeSubWindow(&area) == sw1 &&
                    g_mdiAboutToActivate >= 1 && g_mdiActivated == 1,
                "XMdiArea setActiveSubWindow 发射 aboutToActivate+activated");
    /* setActiveSubWindow(NULL) 触发失活并发 subWindowActivated(NULL)
     * （对标 qmdiarea.cpp:1805-1811 → activateWindow(nullptr) →
     * resetActiveWindow 的 emit nullptr，qmdiarea.cpp:957-963）。 */
    XMdiArea_setActiveSubWindow(&area, NULL);
    XAPI_EXPECT(XMdiArea_activeSubWindow(&area) == NULL &&
                    g_mdiActivated == 2 && g_mdiLastActivated == NULL,
                "XMdiArea setActiveSubWindow(NULL) 失活并发 subWindowActivated(NULL)（Qt 同）");
    XMdiArea_setActiveSubWindow(&area, NULL);
    XAPI_EXPECT(XMdiArea_activeSubWindow(&area) == NULL &&
                    g_mdiActivated == 2,
                "XMdiArea setActiveSubWindow(NULL) 无活动窗时幂等不重发（对标 activateWindow 空区早退）");

    /* ================================================================
     * D. 关闭路径（closeActiveSubWindow 激活剩余首窗——Qt 同；被关闭
     *    子窗口随级联销毁，此后不再解引用；活动窗移除后发
     *    subWindowActivated 通知，对标 updateActiveWindow）。
     * ================================================================ */
    ctb_mdiReset();
    XMdiArea_setActiveSubWindow(&area, sw1); /* 发 1：activated(sw1)。 */
    XMdiArea_closeActiveSubWindow(&area); /* 关闭 sw1。 */
    XAPI_EXPECT(XMdiArea_subWindowCount(&area) == 1 &&
                    XMdiArea_activeSubWindow(&area) == sw2,
                "XMdiArea closeActive 后激活剩余首窗（Qt 同）");
    XAPI_EXPECT(g_mdiActivated == 2 && g_mdiLastActivated == sw2,
                "XMdiArea closeActive 激活剩余窗发射 subWindowActivated(sw2)");
    XMdiArea_removeSubWindow(&area, content2); /* 传入的是内容件而非子窗。 */
    XAPI_EXPECT(XMdiArea_subWindowCount(&area) == 1 &&
                    XMdiArea_activeSubWindow(&area) == sw2 &&
                    XMdiSubWindow_widget(sw2) == NULL &&
                    XWidget_parentWidget(content2) == NULL,
                "XMdiArea removeSubWindow(内容件) 只摘内容、保留子窗"
                "（qmdiarea.cpp:2004-2016；子窗仍在 subWindowList）");
    XAPI_EXPECT(g_mdiActivated == 2 && g_mdiLastActivated == sw2,
                "XMdiArea removeSubWindow(内容件) 不触发 subWindowActivated"
                "（活动子窗未变）");
    content1 = NULL; /* 随 sw1（closeActive）级联销毁。 */
    XClassDelete((XClass*)content2); /* 已摘链，所有权归还调用方。 */
    content2 = NULL;

    /* ================================================================
     * E. closeAllSubWindows 与排列（closeAll 清空并置空激活；cascade/
     *    tile 重排几何——无头下仅冒烟不崩）。
     *
     *    【为何是 3 个子窗】D 段 removeSubWindow(内容件) 按 Qt 只摘内容、
     *    保留子窗（qmdiarea.cpp:1981-2021；本机 Qt 6.8.0 探针
     *    subWindowList().size() 不变），故本段再 add 两个后列表共 3 个
     *    ——不能再把本段新增的 sw1 当作「首窗」断言贴左缘。
     *
     *    【tile 的 Qt 口径】Qt 文档只承诺 "Arranges all child windows in
     *    a tile pattern"。qmdiarea.cpp:245-284 的 RegularTiler 按
     *    ceil(sqrt(n)) 列铺格，qmdiarea.cpp:892 对 subWindowList 取逆序
     *    （本机 Qt 6.8.0 探针：3 窗 640x480 ⇒ 列表首窗落右下、列表末窗
     *    占满高左列）——具体格位取决于列表下标，不能锚定。另外 Qt 的
     *    rearrange 在区域未 show 时只登记待排（qmdiarea.cpp:880-887），
     *    本套件按「不 show 直接调 API」契约走无头路径，故这里断言无头
     *    平铺实现应满足的文档可推导结构：全部子窗落在视口内、两两不
     *    重叠、有窗口贴视口原点（cascade 的错位偏移被 tile 清掉）。
     * ================================================================ */
    sw1 = XMdiArea_addSubWindow(&area, XWidget_create(NULL, 0));
    sw2 = XMdiArea_addSubWindow(&area, XWidget_create(NULL, 0));
    if (sw1 && sw2) {
        XWidget* vp;
        const XVector* subs;
        XRect vpRect;
        int64_t n;
        int64_t i;
        int64_t j;
        bool allInside = true;
        bool noOverlap = true;
        bool touchesOrigin = false;

        XWidget_setGeometry((XWidget*)&area, 0, 0, 640, 480);
        XMdiArea_cascadeSubWindows(&area);
        XAPI_EXPECT(XWidget_y((XWidget*)sw2) > XWidget_y((XWidget*)sw1),
                    "XMdiArea cascade 层叠时后窗错位下移");
        XMdiArea_tileSubWindows(&area);
        /* 视口与子窗几何都取父级坐标（子窗挂在 viewport 下，Qt 同）。 */
        vp = XAbstractScrollArea_viewport((XAbstractScrollArea*)&area);
        if (!vp) vp = (XWidget*)&area;
        vpRect = XWidget_geometry(vp);
        subs = XMdiArea_subWindowList(&area);
        n = subs ? XVector_size_base((const XContainer*)subs) : 0;
        for (i = 0; i < n; ++i) {
            XMdiSubWindow* a = *(XMdiSubWindow**)XVector_at_base(subs, i);
            XRect ga = XWidget_geometry((XWidget*)a);
            if (!XRect_containsRect(&vpRect, &ga)) allInside = false;
            if (ga.x == 0 && ga.y == 0) touchesOrigin = true;
            for (j = i + 1; j < n; ++j) {
                XMdiSubWindow* b = *(XMdiSubWindow**)XVector_at_base(subs, j);
                XRect gb = XWidget_geometry((XWidget*)b);
                if (XRect_intersects(&ga, &gb)) noOverlap = false;
            }
        }
        XAPI_EXPECT(n == 3,
                    "XMdiArea 排列时子窗数=3（D 段 removeSubWindow 保留子窗，"
                    "qmdiarea.cpp:1981-2021）");
        XAPI_EXPECT(allInside,
                    "XMdiArea tile 后全部子窗落在视口内（Qt 平铺网格语义）");
        XAPI_EXPECT(noOverlap,
                    "XMdiArea tile 后子窗两两不重叠（Qt 平铺网格语义）");
        XAPI_EXPECT(touchesOrigin,
                    "XMdiArea tile 有子窗贴视口原点（cascade 偏移被重置）");
        XMdiArea_closeAllSubWindows(&area);
        XAPI_EXPECT(XMdiArea_subWindowCount(&area) == 0 &&
                        XMdiArea_activeSubWindow(&area) == NULL,
                    "XMdiArea closeAllSubWindows 清空全部子窗口（Qt 同）");
    } else {
        XAPI_EXPECT(sw1 != NULL && sw2 != NULL,
                    "XMdiArea 批量 addSubWindow 成功");
    }

    /* ================================================================
     * F. 视图模式与页签属性/背景/选项（Tabbed 模式属性族往返）。
     * ================================================================ */
    XMdiArea_setViewMode(&area, XMdiAreaViewMode_TabbedView);
    XAPI_EXPECT(XMdiArea_viewMode(&area) == XMdiAreaViewMode_TabbedView,
                "XMdiArea setViewMode(TabbedView) 往返");
    XMdiArea_setViewMode(&area, XMdiAreaViewMode_SubWindowView);
    XMdiArea_setTabsMovable(&area, true);
    XAPI_EXPECT(XMdiArea_tabsMovable(&area), "XMdiArea setTabsMovable 往返");
    XMdiArea_setTabsMovable(&area, false);
    XMdiArea_setTabsClosable(&area, true);
    XAPI_EXPECT(XMdiArea_tabsClosable(&area), "XMdiArea setTabsClosable 往返");
    XMdiArea_setTabsClosable(&area, false);
    XMdiArea_setTabPosition(&area, 1);
    XAPI_EXPECT(XMdiArea_tabPosition(&area) == 1,
                "XMdiArea setTabPosition 往返");
    XMdiArea_setTabPosition(&area, 0);
    XMdiArea_setTabShape(&area, 1);
    XAPI_EXPECT(XMdiArea_tabShape(&area) == 1, "XMdiArea setTabShape 往返");
    XMdiArea_setTabShape(&area, 0);
    XMdiArea_setDocumentMode(&area, true);
    XAPI_EXPECT(XMdiArea_documentMode(&area), "XMdiArea setDocumentMode 往返");
    XMdiArea_setDocumentMode(&area, false);
    XMdiArea_setBackground(&area, 0xFF202020u);
    XAPI_EXPECT(XMdiArea_background(&area) == 0xFF202020u,
                "XMdiArea setBackground ARGB 往返");
    XMdiArea_setBackground(&area, 0);
    XMdiArea_setActivationOrder(&area, XMdiAreaWindowOrder_StackingOrder);
    XAPI_EXPECT(XMdiArea_activationOrder(&area) ==
                    XMdiAreaWindowOrder_StackingOrder,
                "XMdiArea setActivationOrder 往返");
    XMdiArea_setActivationOrder(&area, XMdiAreaWindowOrder_CreationOrder);
    /* [P0-51 2026-11-11] X 独有枚举量 AllowTabbedView 已删除：Qt
     * QMdiArea::AreaOption 只有 DontMaximizeSubWindowOnActivation = 0x1
     * （qmdiarea.h:36-38；页签是 ViewMode 不是 Option），旧 X 位值
     * AllowTabbedView=0x1 / DontMaximize=0x2 与 Qt 冲突。4 行断言改用
     * Qt 唯一选项位。 */
    XMdiArea_setOption(&area,
                       XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation,
                       true);
    XAPI_EXPECT(XMdiArea_testOption(
                    &area,
                    XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation),
                "XMdiArea setOption 置位（Qt testOption 对标）");
    XAPI_EXPECT(XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation == 0x1,
                "XMdiArea AreaOption 位值与 Qt 一致（0x1，P0-51）");
    XMdiArea_setOption(&area,
                       XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation,
                       false);
    XAPI_EXPECT(!XMdiArea_testOption(
                    &area,
                    XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation),
                "XMdiArea setOption(false) 清位");
    XAPI_EXPECT(XMdiArea_activeSubWindow(NULL) == NULL &&
                    XMdiArea_subWindowCount(NULL) == 0,
                "XMdiArea NULL 查询返回默认值");

    /* ================================================================
     * G. XMdiSubWindow 独立实例（标题/键盘步长/选项/折叠/系统菜单）。
     * ================================================================ */
    XMdiSubWindow_init(&solo, NULL, 0);
    ctb_mdiConnectSub((XObject*)&solo);
    ctb_mdiReset();
    XAPI_EXPECT(XMdiSubWindow_mdiArea(&solo) == NULL,
                "XMdiSubWindow 独立实例 mdiArea=NULL（Qt 同）");
    XAPI_EXPECT(XMdiSubWindow_keyboardSingleStep(&solo) == 5 &&
                    XMdiSubWindow_keyboardPageStep(&solo) == 20,
                "XMdiSubWindow 默认键盘步长 5/20（Qt QMdiSubWindowPrivate 同）");
    XMdiSubWindow_setKeyboardSingleStep(&solo, 10);
    XMdiSubWindow_setKeyboardPageStep(&solo, 40);
    XAPI_EXPECT(XMdiSubWindow_keyboardSingleStep(&solo) == 10 &&
                    XMdiSubWindow_keyboardPageStep(&solo) == 40,
                "XMdiSubWindow setKeyboardSingleStep/PageStep 往返");
    XMdiSubWindow_setWindowTitle_2(&solo, "文档甲");
    XAPI_EXPECT(strcmp(xapi_cstr(XMdiSubWindow_windowTitle_2(&solo)), "文档甲") == 0,
                "XMdiSubWindow setWindowTitle/windowTitle 往返");
    XAPI_EXPECT(!XMdiSubWindow_isShaded(&solo),
                "XMdiSubWindow 默认非折叠态");
    /* 对标 QMdiSubWindow::showShaded（qmdisubwindow.cpp:2553-2561）：
     * `if (!parent()) return;`——独立子窗不是 MDI 工作区窗口，折叠语义
     * 不适用（Qt 6.8 探针 isShaded()==0、尺寸不变）。 */
    XMdiSubWindow_showShaded(&solo);
    XAPI_EXPECT(!XMdiSubWindow_isShaded(&solo) && g_mdiStateChanged == 0,
                "XMdiSubWindow 独立实例 showShaded 为无操作（无父直接返回）");
    /* 折叠/取消折叠到有父（area 内）子窗上验证：showShaded 是单向下折，
     * 取消走 showNormal（qmdisubwindow.cpp:1246-1288 setNormalMode）。 */
    {
        XWidget* shadedContent = XWidget_create(NULL, 0);
        XMdiSubWindow* shadedSw =
            shadedContent ? XMdiArea_addSubWindow(&area, shadedContent) : NULL;
        XAPI_EXPECT(shadedSw != NULL, "XMdiArea 折叠用例子窗口创建");
        if (shadedSw) {
            ctb_mdiConnectSub((XObject*)shadedSw);
            ctb_mdiReset();
            XMdiSubWindow_showShaded(shadedSw);
            XAPI_EXPECT(XMdiSubWindow_isShaded(shadedSw) &&
                            g_mdiStateChanged == 1,
                        "有父子窗 showShaded 进入折叠并发 windowStateChanged");
            XMdiSubWindow_showShaded(shadedSw);
            XAPI_EXPECT(XMdiSubWindow_isShaded(shadedSw) &&
                            g_mdiStateChanged == 1,
                        "showShaded 非开关：已折叠再调无操作");
            XWidget_showNormal((XWidget*)shadedSw);
            XAPI_EXPECT(!XMdiSubWindow_isShaded(shadedSw) &&
                            g_mdiStateChanged == 2,
                        "showNormal 取消折叠并发 windowStateChanged");
        } else if (shadedContent) {
            XClassDelete((XClass*)shadedContent);
        }
    }
    XMdiSubWindow_setOption(&solo, XMdiSubWindowOption_RubberBandResize, true);
    XAPI_EXPECT(XMdiSubWindow_testOption(&solo,
                                         XMdiSubWindowOption_RubberBandResize),
                "XMdiSubWindow setOption/testOption 往返");
    XMdiSubWindow_setOption(&solo, XMdiSubWindowOption_RubberBandResize, false);
    XAPI_EXPECT(XMdiSubWindow_maximizedButtonsWidget(&solo) == NULL &&
                    XMdiSubWindow_maximizedSystemMenuIconWidget(&solo) == NULL,
                "XMdiSubWindow 最大化按钮控件恒 NULL（Qt internal 对标位）");
    XMdiSubWindow_setSystemMenu(&solo, NULL);
    XAPI_EXPECT(XMdiSubWindow_systemMenu(&solo) == NULL,
                "XMdiSubWindow setSystemMenu(NULL) 后无系统菜单"
                "（缺省构造自带标准菜单，qmdisubwindow.cpp:2202-2210）");
#if XMENU_ON
    menu1 = XMenu_create();
    XMdiSubWindow_setSystemMenu(&solo, menu1); /* 所有权转移子窗口。 */
    XAPI_EXPECT(XMdiSubWindow_systemMenu(&solo) == menu1,
                "XMdiSubWindow setSystemMenu 接管菜单（Qt 同）");
    menu2 = XMenu_create();
    XMdiSubWindow_setSystemMenu(&solo, menu2); /* 旧菜单随替换释放。 */
    XAPI_EXPECT(XMdiSubWindow_systemMenu(&solo) == menu2,
                "XMdiSubWindow setSystemMenu 替换旧菜单（旧菜单释放）");
    XMdiSubWindow_setSystemMenu(&solo, NULL); /* menu2 随清除释放。 */
#endif /* XMENU_ON */

    /* setWidget 替换语义（对标 QMdiSubWindow::setWidget，qmdisubwindow.cpp:
     * 2257-2287 + removeBaseWidget:985-1005）：同指针幂等；NULL 等价
     * removeBaseWidget（摘除不删）；不同指针先摘旧件再装新件。 */
    {
        XWidget* base1 = XWidget_create(NULL, 0);
        XWidget* base2 = XWidget_create(NULL, 0);
        XMdiSubWindow solo2;
        if (base1 && base2) {
            XMdiSubWindow_init(&solo2, NULL, 0);
            XMdiSubWindow_setWidget(&solo2, base1);
            XMdiSubWindow_setWidget(&solo2, base1);
            XAPI_EXPECT(XMdiSubWindow_widget(&solo2) == base1,
                        "XMdiSubWindow setWidget 同指针幂等忽略（Qt 护栏同）");
            XMdiSubWindow_setWidget(&solo2, base2);
            XAPI_EXPECT(XMdiSubWindow_widget(&solo2) == base2 &&
                            XWidget_parentWidget(base1) == NULL,
                        "XMdiSubWindow setWidget 替换：旧件摘父链归还调用方（对标 removeBaseWidget）");
            XMdiSubWindow_setWidget(&solo2, NULL);
            XAPI_EXPECT(XMdiSubWindow_widget(&solo2) == NULL &&
                            XWidget_parentWidget(base2) == NULL,
                        "XMdiSubWindow setWidget(NULL) 等价 removeBaseWidget");
            XClassDeinit(&solo2);
            XClassDelete((XClass*)base1);
            XClassDelete((XClass*)base2);
        } else {
            if (base1) XClassDelete((XClass*)base1);
            if (base2) XClassDelete((XClass*)base2);
        }
    }
    XClassDeinit(&solo);

    XClassDeinit(&area);
    return failures;
}

#endif /* XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XMDIAREA_ON */

/* ==================== XDockWidget：停靠面板（对标 QDockWidget） ==================== */

#if XWIDGET_ON && XDOCKWIDGET_ON

static int containers_dock(void)
{
    int failures = 0;
    XDockWidget dock;
    XWidget* w1;
    XWidget* w2;
    XWidget titleBar;
#if XACTION_ON
    XAction* action;
#endif

    w1 = XWidget_create(NULL, 0);
    w2 = XWidget_create(NULL, 0);
    if (!w1 || !w2) return 0;
    XWidget_init(&titleBar, NULL, 0);

    /* ================================================================
     * A. 默认值（Qt QDockWidget 默认：Closable|Movable|Floatable、
     *    allowedAreas=All、无内容；无父构造即顶层窗 ⇒ isFloating=true）。
     * ================================================================ */
    XDockWidget_init(&dock, "面板甲", NULL, 0);
    ctb_dkConnect((XObject*)&dock);
    ctb_dkReset();
    XAPI_EXPECT(XDockWidget_features(&dock) ==
                    (0x1 | 0x2 | 0x4),
                "XDockWidget 默认特性=Closable|Movable|Floatable（Qt 同）");
    XAPI_EXPECT(XDockWidget_allowedAreas(&dock) == (int)XDockWidgetArea_All,
                "XDockWidget 默认允许全部停靠区（Qt 同）");
    XAPI_EXPECT(XDockWidget_isFloating(&dock),
                "无父构造即顶层窗口 ⇒ isFloating=true（Qt qdockwidget.h:56"
                " `return isWindow();`；探针 lone=1）");
    XAPI_EXPECT(XDockWidget_widget(&dock) == NULL &&
                    XDockWidget_titleBarWidget(&dock) == NULL,
                "XDockWidget 默认无内容无自定义标题条");

    /* ================================================================
     * B. 内容管理（setWidget 替换语义：Qt setWidgetForRole → removeWidget
     *    只摘布局并 hide，**不写 parent**——旧控件父链仍归面板、随面板
     *    析构；旧断言「归还调用方（parent NULL）」是 Qt 反向，2026-12-11
     *    按 qdockwidget.cpp:408-417 + qlayout.cpp:1323-1336 订正）。
     * ================================================================ */
    XDockWidget_setWidget(&dock, w1);
    XAPI_EXPECT(XDockWidget_widget(&dock) == w1 &&
                    XWidget_parentWidget(w1) == (XWidget*)&dock,
                "XDockWidget setWidget 接管并挂到面板（Qt 同）");
    XDockWidget_setWidget(&dock, w1);
    XAPI_EXPECT(XDockWidget_widget(&dock) == w1,
                "XDockWidget setWidget 同指针幂等（Qt 同）");
    XDockWidget_setWidget(&dock, w2);
    XAPI_EXPECT(XDockWidget_widget(&dock) == w2 &&
                    XWidget_parentWidget(w1) == (XWidget*)&dock &&
                    !XWidget_isVisible(w1),
                "XDockWidget setWidget 替换后旧控件仅摘布局并隐藏、父链仍归"
                "面板（Qt setWidgetForRole → removeWidget）");
    XClassDelete((XClass*)w1);
    XDockWidget_setWidget(&dock, NULL);
    XAPI_EXPECT(XDockWidget_widget(&dock) == NULL &&
                    XWidget_parentWidget(w2) == (XWidget*)&dock &&
                    !XWidget_isVisible(w2),
                "XDockWidget setWidget(NULL) 摘布局并隐藏、父链仍归面板"
                "（Qt 同）");
    XClassDelete((XClass*)w2);

    /* ================================================================
     * C. 特性与允许区域（featuresChanged/allowedAreasChanged 真发射）。
     * ================================================================ */
    XDockWidget_setFeatures(&dock, 0);
    XAPI_EXPECT(XDockWidget_features(&dock) == 0 && g_dkFeaturesChanged == 1 &&
                    g_dkLastFeatures == 0,
                "XDockWidget setFeatures(0) 迁移并发射 featuresChanged");
    XDockWidget_setFeatures(&dock, 0);
    XAPI_EXPECT(g_dkFeaturesChanged == 1,
                "XDockWidget setFeatures 同值不重发信号");
    XDockWidget_setFeatures(&dock, 0x1 | 0x2 | 0x4);
    XDockWidget_setAllowedAreas(&dock,
                                (int)XDockWidgetArea_Left |
                                    (int)XDockWidgetArea_Right);
    XAPI_EXPECT(XDockWidget_allowedAreas(&dock) ==
                    ((int)XDockWidgetArea_Left | (int)XDockWidgetArea_Right),
                "XDockWidget setAllowedAreas(Left|Right) 往返");
    XAPI_EXPECT(XDockWidget_isAreaAllowed(&dock, (int)XDockWidgetArea_Left) &&
                    !XDockWidget_isAreaAllowed(&dock, (int)XDockWidgetArea_Top),
                "XDockWidget isAreaAllowed 按位掩码判定（Qt 对标）");
    XAPI_EXPECT(g_dkAllowedChanged == 1,
                "XDockWidget setAllowedAreas 发射 allowedAreasChanged");
    /* [Qt 行为对标 2026-10-31] Qt setAllowedAreas 先按
       Qt::DockWidgetArea_Mask 裁剪高位（qdockwidget.cpp:1518），高位
       垃圾不进记账。 */
    XDockWidget_setAllowedAreas(&dock, (int)XDockWidgetArea_All | 0xF0);
    XAPI_EXPECT(XDockWidget_allowedAreas(&dock) == (int)XDockWidgetArea_All,
                "XDockWidget setAllowedAreas 按区域掩码裁剪高位（Qt 同）");
    XDockWidget_setAllowedAreas(&dock, (int)XDockWidgetArea_All);

    /* ================================================================
     * D. 浮动（setFloating 真迁移并发射 topLevelChanged；同值短路）。
     *    isFloating() 对标 Qt isWindow()：要让 setFloating(false) 观察到
     *    「回到停靠态」，面板须先登记到主窗口（无宿主时 false 分支按
     *    Qt 语义只翻 m_floating、不把顶层窗变子控件）。
     * ================================================================ */
#if XWIDGET_ON && XMAINWINDOW_ON
    {
        XMainWindow dockHost;
        XMainWindow_init(&dockHost, NULL, 0);
        XMainWindow_addDockWidget(&dockHost, (int)XDockWidgetArea_Left,
                                  (XWidget*)&dock);
        XAPI_EXPECT(!XDockWidget_isFloating(&dock),
                    "XDockWidget 挂到主窗后为停靠态（isWindow=false）");
        ctb_dkReset();
        XDockWidget_setFloating(&dock, true);
        XAPI_EXPECT(XDockWidget_isFloating(&dock) &&
                        g_dkTopLevelChanged == 1 && g_dkLastTopLevel,
                    "XDockWidget setFloating(true) 迁移并发射 topLevelChanged(true)");
        XDockWidget_setFloating(&dock, true);
        XAPI_EXPECT(g_dkTopLevelChanged == 1,
                    "XDockWidget setFloating 同值短路不重发信号");
        XDockWidget_setFloating(&dock, false);
        XAPI_EXPECT(!XDockWidget_isFloating(&dock) &&
                        g_dkTopLevelChanged == 2 && !g_dkLastTopLevel,
                    "XDockWidget setFloating(false) 回归停靠并发 topLevelChanged(false)");
        XDockWidget_setFloating(&dock, false);
        XMainWindow_removeDockWidget(&dockHost, (XWidget*)&dock);
        XClassDeinit(&dockHost);
    }
#else
    XDockWidget_setFloating(&dock, true);
    XAPI_EXPECT(XDockWidget_isFloating(&dock) && g_dkTopLevelChanged == 1 &&
                    g_dkLastTopLevel,
                "XDockWidget setFloating(true) 发射 topLevelChanged(true)");
    XDockWidget_setFloating(&dock, true);
    XAPI_EXPECT(g_dkTopLevelChanged == 1,
                "XDockWidget setFloating 同值短路不重发信号");
    /* 无主窗口模块：无宿主面板 setFloating(false) 只翻内部浮动位并发信号，
     * 仍是顶层窗口 ⇒ isFloating()（=isWindow）保持 true（Qt 同）。 */
    XDockWidget_setFloating(&dock, false);
    XAPI_EXPECT(XDockWidget_isFloating(&dock) && g_dkTopLevelChanged == 2 &&
                    !g_dkLastTopLevel,
                "XDockWidget 无宿主 setFloating(false) 发射 topLevelChanged(false)");
    XDockWidget_setFloating(&dock, false);
#endif

    /* ================================================================
     * E. 自定义标题条与切换动作（toggleViewAction 惰性单例、可选中、
     *    文本随面板标题；triggered 翻转显隐）。
     * ================================================================ */
    XDockWidget_setTitleBarWidget(&dock, &titleBar);
    XAPI_EXPECT(XDockWidget_titleBarWidget(&dock) == &titleBar,
                "XDockWidget setTitleBarWidget/titleBarWidget 往返");
    XDockWidget_setTitleBarWidget(&dock, NULL);
    XAPI_EXPECT(XDockWidget_titleBarWidget(&dock) == NULL,
                "XDockWidget setTitleBarWidget(NULL) 还原内置标题条");
#if XACTION_ON
    action = XDockWidget_toggleViewAction(&dock);
    XAPI_EXPECT(action != NULL, "XDockWidget toggleViewAction 惰性创建");
    XAPI_EXPECT(XAction_isCheckable(action),
                "XDockWidget 切换动作可选中（Qt 同）");
    XAPI_EXPECT(!XAction_isChecked(action),
                "XDockWidget 未显示时切换动作未选中（Qt checked 随显隐）");
    XAPI_EXPECT(XDockWidget_toggleViewAction(&dock) == action,
                "XDockWidget toggleViewAction 单例（Qt 同）");
    /* [Qt 行为对标 2026-10-31] Qt 的切换动作可用意随 Closable 特性联动
     *（qdockwidget.cpp:1413：面板不可关闭时禁用「显示/隐藏」入口）。 */
    XAPI_EXPECT(XAction_isEnabled(action),
                "XDockWidget 切换动作在 Closable 特性下可用（Qt 同）");
    XDockWidget_setFeatures(&dock, 0x2 | 0x4); /* 去 Closable */
    XAPI_EXPECT(!XAction_isEnabled(action),
                "XDockWidget 去 Closable 后切换动作禁用（Qt 同）");
    XDockWidget_setFeatures(&dock, 0x1 | 0x2 | 0x4);
    {
        XString* text = XAction_text(action);
        XAPI_EXPECT(text != NULL && strcmp(xapi_u8(text), "面板甲") == 0,
                    "XDockWidget 切换动作文本=面板标题（Qt 同）");
        if (text) XClassDelete((XClass*)text);
    }
    XAction_trigger(action);
    XAPI_EXPECT(!XWidget_isHidden((XWidget*)&dock),
                "XDockWidget 触发切换动作翻转面板显隐（Qt triggered 桥接）");
    XAction_trigger(action);
#endif /* XACTION_ON */

    /* ================================================================
     * F. visibilityChanged/topLevelChanged 真发射链说明：显隐广播由
     *    showEvent/hideEvent 驱动，无头环境下 effective visible 恒
     *    false、不硬断言广播（防误报），仅验证信号标识存在。
     * ================================================================ */
    XAPI_EXPECT(XDockWidget_visibilityChanged_signal(&dock, true) != NULL &&
                    XDockWidget_dockLocationChanged_signal(&dock, 0x1) != NULL,
                "XDockWidget visibilityChanged/dockLocationChanged 信号标识有效");
    XAPI_EXPECT(!XDockWidget_isAreaAllowed(NULL, (int)XDockWidgetArea_Left) &&
                    XDockWidget_features(NULL) == 0,
                "XDockWidget NULL 查询返回默认值");

    XClassDeinit(&dock);
    /* 栈上 titleBar 已被 setTitleBarWidget(NULL) 摘父链归还（不随 dock
     * 级联），按头文件契约显式 deinit_base 收尾（VXWidget_deinit 自动
     * 从顶层注册表摘项，单独 deinit 无 double-free）。 */
    XClassDeinit(&titleBar);
    return failures;
}

#endif /* XWIDGET_ON && XDOCKWIDGET_ON */

/* ==================== XMainWindow：主窗口（对标 QMainWindow） ==================== */

#if XWIDGET_ON && XMAINWINDOW_ON && XDOCKWIDGET_ON

static int containers_mainwindow(void)
{
    int failures = 0;
    XMainWindow mw;
    XWidget central;
    XDockWidget dock1;
    XDockWidget dock2;
    XDockWidget dock3;
    XPoint probe;
    XWidget* tb1 = NULL;
    XWidget* tb2 = NULL;
#if XTOOLBAR_ON && XACTION_ON && XTOOLBUTTON_ON
    XWidget* tb3 = NULL;
#endif
    XDockWidget* docks[1];
    int sizesBuf[1];
#if XMENUBAR_ON && XMENU_ON
    XMenuBar* extBar = NULL;
#endif
    XString* state = NULL;
    const char* stateUtf8;

    XWidget_init(&central, NULL, 0);
    XDockWidget_init(&dock1, "停靠甲", NULL, 0);
    XDockWidget_init(&dock2, "停靠乙", NULL, 0);
    XDockWidget_init(&dock3, "停靠丙", NULL, 0);
    XMainWindow_init(&mw, NULL, 0);
    ctb_mwConnect((XObject*)&mw);
    ctb_mwReset();
    XWidget_setGeometry((XWidget*)&mw, 0, 0, 800, 600);

    /* ================================================================
     * A. 默认值（Qt QMainWindow 构造默认）。
     * [2026-11-22 改断言] Qt QMainWindowPrivate::init 取样式度量
     * PM_ToolBarIconSize（qmainwindow.cpp:123-125，缺省 24），旧「本库
     * 基准 16」作废；dockOptions 缺省补齐 AllowTabbedDocks=0x05
     * （qmainwindowlayout.cpp:2687）。
     * ================================================================ */
    XAPI_EXPECT(XMainWindow_iconSize(&mw) == 24,
                "XMainWindow 默认 iconSize=24（样式 PM_ToolBarIconSize）");
    XAPI_EXPECT(XMainWindow_toolButtonStyle(&mw) == 0,
                "XMainWindow 默认 toolButtonStyle=IconOnly(0)（Qt 同）");
    XAPI_EXPECT(XMainWindow_dockOptions(&mw) ==
                    ((int)XMainWindowDockOption_AnimatedDocks |
                     (int)XMainWindowDockOption_AllowTabbedDocks),
                "XMainWindow 默认 dockOptions=AnimatedDocks|AllowTabbedDocks（Qt 同）");
    XAPI_EXPECT(XMainWindow_isAnimated(&mw),
                "XMainWindow 默认 animated=true（Qt 同）");
    XAPI_EXPECT(!XMainWindow_isDockNestingEnabled(&mw),
                "XMainWindow 默认 dockNestingEnabled=false（Qt 同）");
    XAPI_EXPECT(!XMainWindow_documentMode(&mw),
                "XMainWindow 默认 documentMode=false（Qt 同）");
    XAPI_EXPECT(XMainWindow_isUnifiedTitleAndToolBarOnMac(&mw) == false &&
                    !XMainWindow_unifiedTitleAndToolBarOnMac(&mw),
                "XMainWindow 统一标题栏非 macOS 恒 false（Qt 编译期裁剪）");
    XAPI_EXPECT(XMainWindow_centralWidget(&mw) == NULL,
                "XMainWindow 默认无中央控件");
    XAPI_EXPECT(XMainWindow_iconSize(NULL) == 24,
                "XMainWindow NULL 查询 iconSize 返回 24（样式缺省口径）");

    /* ================================================================
     * B. 中央控件（setCentralWidget/centralWidget/takeCentralWidget）。
     * ================================================================ */
    XMainWindow_setCentralWidget(&mw, &central);
    XAPI_EXPECT(XMainWindow_centralWidget(&mw) == &central &&
                    XWidget_parentWidget(&central) == (XWidget*)&mw,
                "XMainWindow setCentralWidget 挂载为中央控件（Qt 同）");
    XAPI_EXPECT(XMainWindow_takeCentralWidget(&mw) == &central &&
                    XMainWindow_centralWidget(&mw) == NULL &&
                    XWidget_parentWidget(&central) == NULL,
                "XMainWindow takeCentralWidget 取回并脱离父链（Qt 同）");
    XAPI_EXPECT(XMainWindow_takeCentralWidget(&mw) == NULL,
                "XMainWindow 无中央控件时 take 返回 NULL（边界）");
    XMainWindow_setCentralWidget(&mw, &central);
    /* [Qt 行为对标 2026-10-31] 替换中央控件时**旧控件隐藏并销毁**
     * （qmainwindow.cpp:594-602：旧控件 hide + deleteLater；本框架用
     * 等价即时销毁——控件析构即从父链摘除）。 */
    {
        XWidget* heapCentral = XWidget_create(NULL, 0);
        XMainWindow_setCentralWidget(&mw, heapCentral);
        XMainWindow_setCentralWidget(&mw, &central);
        XAPI_EXPECT(XMainWindow_centralWidget(&mw) == &central,
                    "XMainWindow 替换中央控件：旧控件销毁、新控件接管"
                    "（Qt 同）");
    }

    /* ================================================================
     * C. 工具栏（addToolBar_2 创建登记 / toolBarArea / 断行 / 插入移
     *    除 / 全局图标尺寸与按钮样式信号）。
     * ================================================================ */
#if XTOOLBAR_ON && XACTION_ON && XTOOLBUTTON_ON
    tb1 = XMainWindow_addToolBar_3(&mw, "工具甲");
    tb2 = XMainWindow_addToolBar_3(&mw, "工具乙");
    XAPI_EXPECT(tb1 != NULL && tb2 != NULL,
                "XMainWindow addToolBar_2 按标题创建工具栏");
    XAPI_EXPECT(XMainWindow_toolBarArea(&mw, tb1) == (int)XDockWidgetArea_Top,
                "XMainWindow addToolBar_2 默认登记顶部区");
    tb3 = (XWidget*)XToolBar_create(NULL, 0);
    XMainWindow_addToolBar(&mw, (int)XDockWidgetArea_Left, tb3);
    XAPI_EXPECT(XMainWindow_toolBarArea(&mw, tb3) == (int)XDockWidgetArea_Left,
                "XMainWindow addToolBar(Left) 登记区域可查");
    /* 头文件口径：toolBarBreak 对处于首个断行段的登记项返回 false
     * （对齐 Qt 的 j > 0 判定），首登记项之前无可断行——断行打在第二
     * 项 tb2 上才有可观测往返。 */
    XMainWindow_insertToolBarBreak(&mw, tb2);
    XAPI_EXPECT(XMainWindow_toolBarBreak(&mw, tb2),
                "XMainWindow insertToolBarBreak(tb2) 后 toolBarBreak=true");
    XMainWindow_removeToolBarBreak(&mw, tb2);
    XAPI_EXPECT(!XMainWindow_toolBarBreak(&mw, tb2),
                "XMainWindow removeToolBarBreak 后断行撤销");
    XAPI_EXPECT(!XMainWindow_toolBarBreak(&mw, NULL),
                "XMainWindow toolBarBreak(NULL) 返回 false（边界）");
    XMainWindow_insertToolBar(&mw, tb2, tb3);
    XMainWindow_removeToolBar(&mw, tb3);
    XAPI_EXPECT(XMainWindow_toolBarArea(&mw, tb3) == 0,
                "XMainWindow removeToolBar 后区域查询归 0（不销毁对象）");
    if (tb3) XClassDelete((XClass*)tb3);
    tb3 = NULL;
#endif /* XTOOLBAR_ON && XACTION_ON && XTOOLBUTTON_ON */
    ctb_mwReset();
    /* [2026-11-22 改断言] 缺省已是 24 ⇒ 用 32 走真变更路径；无效尺寸
     * 按 Qt qmainwindow.cpp:410-422 回退样式缺省（24）并发射。 */
    XMainWindow_setIconSize(&mw, 32);
    XAPI_EXPECT(XMainWindow_iconSize(&mw) == 32 && g_mwIconSizeChanged == 1 &&
                    g_mwLastIconSize == 32,
                "XMainWindow setIconSize 迁移并发射 iconSizeChanged(32,32)");
    XMainWindow_setIconSize(&mw, 32);
    XAPI_EXPECT(g_mwIconSizeChanged == 1,
                "XMainWindow setIconSize 同值不重发信号");
    /* 〔2026-12-10 订正〕QSize::isValid 是 >=0（qsize.h:127-128）⇒
     * setIconSize(0) 采纳 0×0（旧断言回退 24 锁的是旧行为）；负轴仍回退。 */
    XMainWindow_setIconSize(&mw, 0);
    XAPI_EXPECT(XMainWindow_iconSize(&mw) == 0 &&
                    g_mwIconSizeChanged == 2 && g_mwLastIconSize == 0,
                "XMainWindow setIconSize(0) 采纳 0×0 并发射（Qt QSize::isValid 口径）");
    XMainWindow_setIconSize(&mw, -5);
    XAPI_EXPECT(XMainWindow_iconSize(&mw) == 24 &&
                    g_mwIconSizeChanged == 3 && g_mwLastIconSize == 24,
                "XMainWindow setIconSize(-5) 负轴回退 24 并发射（0->24 真变更）");
    XMainWindow_setToolButtonStyle(&mw, 2 /* TextBesideIcon */);
    XAPI_EXPECT(XMainWindow_toolButtonStyle(&mw) == 2 &&
                    g_mwStyleChanged == 1 && g_mwLastStyle == 2,
                "XMainWindow setToolButtonStyle 迁移并发射 toolButtonStyleChanged");
    XMainWindow_setToolButtonStyle(&mw, 2);
    XAPI_EXPECT(g_mwStyleChanged == 1,
                "XMainWindow setToolButtonStyle 同值不重发信号");
    XMainWindow_setToolButtonStyle(&mw, 0);

    /* ================================================================
     * D. 停靠面板（addDockWidget 登记与移动/重复登记去重/remove 后
     *    区域归 0/resizeDocks 列宽/isSeparator 分隔带几何）。
     * ================================================================ */
    XMainWindow_addDockWidget(&mw, (int)XDockWidgetArea_Left,
                              (XWidget*)&dock1);
    XAPI_EXPECT(XMainWindow_dockWidgetArea(&mw, (XWidget*)&dock1) ==
                    (int)XDockWidgetArea_Left,
                "XMainWindow addDockWidget(Left) 区域可查");
    XAPI_EXPECT(XWidget_parentWidget((XWidget*)&dock1) == (XWidget*)&mw,
                "XMainWindow addDockWidget 面板挂到主窗口（Qt 同）");
    XMainWindow_addDockWidget(&mw, (int)XDockWidgetArea_Right,
                              (XWidget*)&dock1);
    XAPI_EXPECT(XMainWindow_dockWidgetArea(&mw, (XWidget*)&dock1) ==
                    (int)XDockWidgetArea_Right,
                "XMainWindow 重复登记视为移动仅改区域（Qt 同）");
    XMainWindow_addDockWidget(&mw, (int)XDockWidgetArea_Left,
                              (XWidget*)&dock1);
    XMainWindow_addDockWidget(&mw, (int)XDockWidgetArea_Bottom,
                              (XWidget*)&dock2);
    XAPI_EXPECT(XMainWindow_dockWidgetArea(&mw, (XWidget*)&dock2) ==
                    (int)XDockWidgetArea_Bottom,
                "XMainWindow addDockWidget(Bottom) 区域可查");
    docks[0] = &dock1;
    sizesBuf[0] = 240;
    XMainWindow_resizeDocks(&mw, docks, sizesBuf, 1, 1 /* 水平=调宽度 */);
    XAPI_EXPECT(XWidget_width((XWidget*)&dock1) == 240,
                "XMainWindow resizeDocks(Horizontal) 左列面板宽度生效");
    /* 左列宽 240：分隔带在 x∈[238,242]（中央区任意 y）——几何口径。 */
    XPoint_init(&probe, 240, 300);
    XAPI_EXPECT(XMainWindow_isSeparator(&mw, &probe),
                "XMainWindow isSeparator 命中左列边界 ±2 分隔带");
    XPoint_init(&probe, 400, 300);
    XAPI_EXPECT(!XMainWindow_isSeparator(&mw, &probe),
                "XMainWindow isSeparator 中央区未命中");
    XPoint_init(&probe, 400, 500);
    XAPI_EXPECT(XMainWindow_isSeparator(&mw, &probe),
                "XMainWindow isSeparator 命中底部行边界分隔带");
    XAPI_EXPECT(!XMainWindow_isSeparator(&mw, NULL),
                "XMainWindow isSeparator(NULL) 返回 false（边界）");

    /* ================================================================
     * E. 标签化停靠（tabifyDockWidget 成组 + tabifiedDockWidgetActivated
     *    真发射；独占面板不成组返回 NULL）。
     * ================================================================ */
    ctb_mwReset();
    XMainWindow_addDockWidget(&mw, (int)XDockWidgetArea_Bottom,
                              (XWidget*)&dock3);
    XMainWindow_tabifyDockWidget(&mw, &dock2, &dock3);
    XAPI_EXPECT(XMainWindow_tabifiedDockWidgets(&mw, &dock2) != NULL,
                "XMainWindow tabify 后组面板可查（>=2 成员）");
    XAPI_EXPECT(XMainWindow_tabifiedDockWidgets(&mw, &dock1) == NULL,
                "XMainWindow 独占面板不成组返回 NULL（Qt 同判定）");
    XAPI_EXPECT(g_mwTabifiedActivated == 1,
                "XMainWindow tabify 激活发射 tabifiedDockWidgetActivated");
    XMainWindow_tabifyDockWidget(&mw, &dock2, &dock3);
    XAPI_EXPECT(g_mwTabifiedActivated >= 1,
                "XMainWindow 重复 tabify 幂等不崩");
    XMainWindow_tabifyDockWidget(&mw, NULL, &dock3);
    XMainWindow_tabifyDockWidget(&mw, &dock2, &dock2);
    XAPI_EXPECT(XMainWindow_dockWidgetArea(&mw, (XWidget*)&dock3) ==
                    (int)XDockWidgetArea_Bottom,
                "XMainWindow tabify NULL/自参为无操作（边界）");
    XMainWindow_restoreDockWidget(&mw, &dock2);
    XAPI_EXPECT(XMainWindow_restoreDockWidget(&mw, &dock2),
                "XMainWindow restoreDockWidget 已登记面板返回 true");
    XMainWindow_removeDockWidget(&mw, (XWidget*)&dock3);
    XAPI_EXPECT(XMainWindow_dockWidgetArea(&mw, (XWidget*)&dock3) == 0,
                "XMainWindow removeDockWidget 后区域查询归 0");
    /* [回归锁 apitest-containers 泄漏] 本库 removeDockWidget 契约：
     * XMainWindow.c:3098 XWidget_setParent(dock,NULL,0) 把面板摘出父链
     * （升为顶层窗，与 Qt 只摘布局不 reparent 有意偏离，见 XMainWindow.c
     * 3074-3082 头注）⇒ 函数尾 XClassDeinit(&mw) 的级联覆盖不到 dock3，
     * 须显式 XClassDeinit(&dock3) 收尾，否则其内部堆分配全数泄漏
     * （改前 LSan 实测 1250B/11 处）。本断言钉住「已脱离父链」前提，
     * 前提一旦变化收尾方式须同步复核。 */
    XAPI_EXPECT(XWidget_parentWidget((XWidget*)&dock3) == NULL,
                "XMainWindow removeDockWidget 后面板已脱离父链（XMainWindow.c:3098 setParent(NULL)），收尾须显式 deinit、不得靠主窗级联");
    XAPI_EXPECT(!XMainWindow_restoreDockWidget(&mw, &dock3),
                "XMainWindow 未登记面板 restoreDockWidget 返回 false");

    /* ================================================================
     * F. 布局快照（saveState/restoreState 往返；损坏快照拒收）。
     * ================================================================ */
    state = XMainWindow_saveState(&mw, 0);
    XAPI_EXPECT(state != NULL, "XMainWindow saveState 返回快照");
    stateUtf8 = state ? xapi_u8(state) : NULL;
    XAPI_EXPECT(stateUtf8 && strncmp(stateUtf8, "XMWSTATE:", 9) == 0,
                "XMainWindow saveState 快照带 XMWSTATE 魔数");
    XMainWindow_addDockWidget(&mw, (int)XDockWidgetArea_Right,
                              (XWidget*)&dock1);
    XAPI_EXPECT(XMainWindow_dockWidgetArea(&mw, (XWidget*)&dock1) ==
                    (int)XDockWidgetArea_Right,
                "XMainWindow 快照后移动 dock1 到右列");
    XAPI_EXPECT(XMainWindow_restoreState(&mw, state, 0),
                "XMainWindow restoreState 接受自身快照");
    XAPI_EXPECT(XMainWindow_dockWidgetArea(&mw, (XWidget*)&dock1) ==
                    (int)XDockWidgetArea_Left,
                "XMainWindow restoreState 恢复 dock1 原区域（Qt 同）");
    /* [Qt 6.8 对齐 2026-11-26] 空快照（NULL）返回 false 且不动布局
     * （qmainwindow.cpp:1232-1233 `if (state.isEmpty()) return false;`）。 */
    XAPI_EXPECT(!XMainWindow_restoreState(&mw, NULL, 0),
                "XMainWindow restoreState(NULL) 返回 false（Qt 同：空快照即失败）");
    {
        XString* junk = XString_create_utf8("junk-state");
        XAPI_EXPECT(junk && !XMainWindow_restoreState(&mw, junk, 0),
                    "XMainWindow restoreState 损坏快照返回 false（Qt 同）");
        if (junk) XClassDelete((XClass*)junk);
    }
    if (state) XClassDelete((XClass*)state);
    state = NULL;

    /* ================================================================
     * G. 选项/杂项属性往返与菜单栏状态栏惰性创建。
     * ================================================================ */
    XMainWindow_setDockOptions(&mw,
                               (int)XMainWindowDockOption_AllowTabbedDocks |
                                   (int)XMainWindowDockOption_AnimatedDocks);
    XAPI_EXPECT(XMainWindow_dockOptions(&mw) ==
                    ((int)XMainWindowDockOption_AllowTabbedDocks |
                     (int)XMainWindowDockOption_AnimatedDocks),
                "XMainWindow setDockOptions 位组合往返");
    XMainWindow_setDockOptions(&mw, (int)XMainWindowDockOption_AnimatedDocks);
    XMainWindow_setAnimated(&mw, false);
    XAPI_EXPECT(!XMainWindow_isAnimated(&mw),
                "XMainWindow setAnimated(false) 往返");
    XMainWindow_setAnimated(&mw, true);
    XMainWindow_setDockNestingEnabled(&mw, true);
    XAPI_EXPECT(XMainWindow_isDockNestingEnabled(&mw),
                "XMainWindow setDockNestingEnabled 往返");
    XMainWindow_setDockNestingEnabled(&mw, false);
    XMainWindow_setUnifiedTitleAndToolBarOnMac(&mw, true);
    XAPI_EXPECT(!XMainWindow_unifiedTitleAndToolBarOnMac(&mw),
                "XMainWindow setUnifiedTitleAndToolBarOnMac 非 macOS 不生效（Qt 编译期裁剪：setter 无操作、getter 恒 false）");
    XMainWindow_setUnifiedTitleAndToolBarOnMac(&mw, false);
    XMainWindow_setDocumentMode(&mw, true);
    XAPI_EXPECT(XMainWindow_documentMode(&mw),
                "XMainWindow setDocumentMode 往返");
    XMainWindow_setDocumentMode(&mw, false);
    /* setTabPosition/tabPosition 逐区语义（对标 Qt：按停靠区掩码写入、
       按区读取）。[2026-11-22 改断言] 四区缺省 South=1
       （qmainwindowlayout.cpp:2711），旧「未写区=North 0」作废。 */
    XMainWindow_setTabPosition(&mw, (int)XDockWidgetArea_Left, 1);
    XAPI_EXPECT(XMainWindow_tabPosition(&mw, (int)XDockWidgetArea_Left) == 1 &&
                    XMainWindow_tabPosition(&mw, (int)XDockWidgetArea_Right) == 1,
                "XMainWindow setTabPosition 逐区写入/读取往返（未写区缺省 South）");
    XMainWindow_setTabPosition(&mw, (int)XDockWidgetArea_Left, 0);
    XMainWindow_setTabShape(&mw, 1);
    XAPI_EXPECT(XMainWindow_tabShape(&mw) == 1,
                "XMainWindow setTabShape 往返");
    XMainWindow_setTabShape(&mw, 0);
    /* [Qt 行为对标 2026-10-31 / 缺省改 2026-11-26] Qt setCorner 校验角位×
     * 区域组合，非法组合忽略（qmainwindow.cpp:setCorner：TopLeft 只接
     * Top/Left、TopRight 只接 Top/Right、BottomLeft 只接 Bottom/Left、
     * BottomRight 只接 Bottom/Right，非法即告警不改布局）。新窗缺省角
     * 为 Top/Top/Bottom/Bottom（qdockarealayout.cpp:2374-2377）⇒ 本段
     * 以「缺省 Top」为基线断言非法组合不改值。 */
    XAPI_EXPECT(XMainWindow_corner(&mw, 0) == (int)XDockWidgetArea_Top,
                "XMainWindow corner 缺省 Top（qdockarealayout.cpp:2374-2377）");
    XMainWindow_setCorner(&mw, 0 /* TopLeft */, (int)XDockWidgetArea_Bottom);
    XAPI_EXPECT(XMainWindow_corner(&mw, 0) == (int)XDockWidgetArea_Top,
                "XMainWindow setCorner 非法角位×区域组合被忽略（Qt 同）");
    XMainWindow_setCorner(&mw, 0 /* TopLeft */, (int)XDockWidgetArea_Left);
    XAPI_EXPECT(XMainWindow_corner(&mw, 0) == (int)XDockWidgetArea_Left,
                "XMainWindow setCorner/corner 合法组合往返（Qt 同）");
    XMainWindow_setCorner(&mw, 0, 0);
    /* menuWidget 不惰性创建（Qt menuWidget 对标位）。 */
    XAPI_EXPECT(XMainWindow_menuWidget(&mw) == NULL,
                "XMainWindow 未设置时 menuWidget=NULL（Qt 对标位）");
#if XMENUBAR_ON
    {
        XWidget* lazyBar = XMainWindow_menuBar(&mw);
        XAPI_EXPECT(lazyBar != NULL && lazyBar == XMainWindow_menuBar(&mw),
                    "XMainWindow menuBar 惰性创建且幂等（Qt 同）");
        XAPI_EXPECT(XMainWindow_menuWidget(&mw) == lazyBar,
                    "XMainWindow menuWidget 反映惰性菜单栏");
#if XMENUBAR_ON && XMENU_ON
        extBar = XMenuBar_create(NULL, 0);
        XMainWindow_setMenuBar(&mw, (XWidget*)extBar);
        XAPI_EXPECT(XMainWindow_menuWidget(&mw) == (XWidget*)extBar,
                    "XMainWindow setMenuBar 外部菜单栏接管位置（Qt 同）");
        XMainWindow_setMenuBar(&mw, NULL);
        XAPI_EXPECT(XMainWindow_menuWidget(&mw) == NULL,
                    "XMainWindow setMenuBar(NULL) 清空菜单栏位置");
        /* [Qt 行为对标 2026-10-31] 替换时旧菜单栏由框架销毁（Qt
         * deleteLater ≡ 本框架即时销毁，qmainwindow.cpp:527-534）——
         * extBar 已被 setMenuBar(NULL) 销毁，此处不得再释放。 */
#endif /* XMENUBAR_ON && XMENU_ON */
    }
#endif /* XMENUBAR_ON */
#if XSTATUSBAR_ON
    {
        XWidget* lazyStatus = XMainWindow_statusBar(&mw);
        XAPI_EXPECT(lazyStatus != NULL &&
                        lazyStatus == XMainWindow_statusBar(&mw),
                    "XMainWindow statusBar 惰性创建且幂等（Qt 同）");
    }
#endif /* XSTATUSBAR_ON */
#if XMENU_ON
    {
        XMenu* popup = XMainWindow_createPopupMenu(&mw);
        /* 对标 QMainWindow::createPopupMenu：填充工具栏/停靠面板的
           toggleViewAction（本时点 tb1/tb2 + dock1/dock2 → 4 项；
           XMenu_insertAction 借用挂接）。此前因缺通道恒返回空菜单。 */
        XAPI_EXPECT(popup != NULL && !XMenu_isEmpty(popup) &&
                        XMenu_actions(popup) &&
                        XVector_size_base(
                            (const XContainer*)XMenu_actions(popup)) >= 2,
                    "XMainWindow createPopupMenu 填充 toggleViewAction（对标 Qt；此前恒为空菜单）");
        if (popup) XClassDelete((XClass*)popup);
    }
#endif /* XMENU_ON */

    XClassDeinit(&mw);
    /* dock1/dock2/central 随父子链级联析构；dock3 已于上方
     * removeDockWidget 摘出父链（XMainWindow.c:3098 setParent(NULL)），
     * 父链不再级联，须显式收尾（回归锁见 removeDockWidget 处断言；
     * 顺序与同文件 :3231-:3302 remove 后显式 deinit(dock) 范式一致，
     * 且 dock3 已不在 m_docks/停靠组/m_children 中，无双重析构）。 */
    XClassDeinit(&dock3);
    return failures;
}

#endif /* XWIDGET_ON && XMAINWINDOW_ON && XDOCKWIDGET_ON */

/* ==================== XMenu：加入/摘除既有动作（对标 QWidget::
   addAction/insertAction/removeAction） ==================== */

#if XMENU_ON && XACTION_ON

static int containers_menu_actions(void)
{
    int failures = 0;
    XMenu* menu;
    XAction* own1;
    XAction* ext1;
    XAction* ext2;
    const XVector* actions;

    menu = XMenu_create();
    own1 = XMenu_addAction_2(menu, "自建");
    ext1 = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, "外部甲");
    ext2 = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, "外部乙");
    if (!menu || !own1 || !ext1 || !ext2) {
        if (menu) XClassDelete((XClass*)menu);
        if (own1) XClassDelete((XClass*)own1);
        if (ext1) XClassDelete((XClass*)ext1);
        if (ext2) XClassDelete((XClass*)ext2);
        return 0;
    }

    /* ================================================================
     * A. 加入通道（对标 qmenu.h:42 `using QWidget::addAction` +
     *    qwidget.h:559-563）：insertAction(NULL,..) 追加、before 定位
     *    插入；动作仅为借用（菜单不取得所有权）。
     * ================================================================ */
    XMenu_insertAction(menu, NULL, ext1); /* 等价 addAction(action)：追加。 */
    XMenu_insertAction(menu, own1, ext2); /* before=own1：插到其前。 */
    actions = XMenu_actions(menu);
    XAPI_EXPECT(actions &&
                    XVector_size_base((const XContainer*)actions) == 3 &&
                    *(XAction**)XVector_at_base(actions, 0) == ext2 &&
                    *(XAction**)XVector_at_base(actions, 1) == own1 &&
                    *(XAction**)XVector_at_base(actions, 2) == ext1,
                "XMenu insertAction before 定位插入/NULL 追加（对标 QWidget::insertAction）");
    /* 重复加入移动语义：ext1 先摘除再插到最前。 */
    XMenu_insertAction(menu, NULL, ext1);
    actions = XMenu_actions(menu);
    XAPI_EXPECT(actions &&
                    XVector_size_base((const XContainer*)actions) == 3 &&
                    *(XAction**)XVector_at_base(actions, 0) == ext2 &&
                    *(XAction**)XVector_at_base(actions, 2) == ext1,
                "XMenu insertAction 已在菜单内先摘再插（移动语义，Qt 同口径）");

    /* ================================================================
     * B. 摘除通道：removeAction 仅摘除不释放（所有权归还调用方）。
     * ================================================================ */
    XMenu_removeAction(menu, own1);
    actions = XMenu_actions(menu);
    XAPI_EXPECT(actions &&
                    XVector_size_base((const XContainer*)actions) == 2,
                "XMenu removeAction 摘除自有动作出列表");
    g_ctbDestroyed = 0;
    XObject_connect((XObject*)own1, XSignal(XObject_destroyed_signal),
                      (XObject*)own1, ctb_destroyedSlot,
                      XConnectionType_Direct);
    XMenu_removeAction(menu, own1); /* 已摘除：非成员为无操作。 */
    XMenu_removeAction(menu, NULL);
    actions = XMenu_actions(menu);
    XAPI_EXPECT(actions &&
                    XVector_size_base((const XContainer*)actions) == 2,
                "XMenu removeAction 非成员/NULL 为无操作（边界）");

    /* ================================================================
     * C. 所有权边界：clear/析构只销毁菜单自建动作，借用动作存活。
     * ================================================================ */
    g_ctbDestroyed = 0;
    XObject_connect((XObject*)ext1, XSignal(XObject_destroyed_signal),
                      (XObject*)ext1, ctb_destroyedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)ext2, XSignal(XObject_destroyed_signal),
                      (XObject*)ext2, ctb_destroyedSlot,
                      XConnectionType_Direct);
    XMenu_clear(menu); /* 仅删除菜单自建动作（own1 已摘除，无自建余留）。 */
    XClassDelete((XClass*)menu); /* 析构亦只清自有。 */
    XAPI_EXPECT(g_ctbDestroyed == 0,
                "XMenu clear/析构不销毁 insertAction 注入的借用动作（对标 QWidget::addAction 不取得所有权）");
    XClassDelete((XClass*)ext1);
    XClassDelete((XClass*)ext2);
    XAPI_EXPECT(g_ctbDestroyed == 2,
                "XMenu 借用动作由调用方释放（destroyed 采样核对）");
    XClassDelete((XClass*)own1);
    return failures;
}

#endif /* XMENU_ON && XACTION_ON */

/* ==================== XFocusFrame：焦点框几何跟随 ==================== */

#if XWIDGET_ON && XFOCUSFRAME_ON
#include "XCoreApplication.h" /* processEvents：无头事件派发兜底泵。 */
#include "XDateTime.h"       /* 忙等泵的墙钟上界。 */

static void ctb_ffPump(void)
{
    int64_t start = XDateTime_currentMSecsSinceEpoch();
    while (XDateTime_currentMSecsSinceEpoch() - start < 120)
        XCoreApplication_processEvents(XEventLoop_AllEvents);
}

static int containers_focusframe(void)
{
    int failures = 0;
    XFocusFrame ff;
    XWidget* root;
    XWidget* target;

    root = XWidget_create(NULL, 0);
    target = XWidget_create(root, 0);
    if (!root || !target) {
        if (root) XClassDelete((XClass*)root);
        return 0;
    }
    XWidget_setGeometry(root, 0, 0, 400, 300);
    XWidget_setGeometry(target, 50, 40, 120, 80);
    XFocusFrame_init(&ff, NULL, 0);

    /* 几何跟随（对标 QFocusFrame::setWidget 的 installEventFilter +
     * eventFilter 跟踪，qfocusframe.cpp:149-205、243-300；实现侧已改为
     * 事件过滤器同步跟随——Move/Resize 事件当场贴合，不再轮询）：框
     * 挂到目标父控件并贴合目标矩形外扩样式边距（PM_FocusFrameVMargin/
     * HMargin，XCommonStyle/XFusionStyle 均为 2px）。 */
    XFocusFrame_setWidget(&ff, target);
    XAPI_EXPECT(XFocusFrame_widget(&ff) == target,
                "XFocusFrame setWidget 往返");
    XAPI_EXPECT(XWidget_parentWidget((XWidget*)&ff) == root,
                "XFocusFrame 框挂到目标父控件（对标 frameParent）");
    XAPI_EXPECT(XWidget_x((XWidget*)&ff) == 48 && XWidget_y((XWidget*)&ff) == 38 &&
                    XWidget_width((XWidget*)&ff) == 124 &&
                    XWidget_height((XWidget*)&ff) == 84,
                "XFocusFrame 框贴合目标矩形外扩 2px（50,40,120,80 → 48,38,124,84）");
    /* 随目标 Move/Resize 贴合（事件过滤器同步生效；泵仅兜底派发）。 */
    XWidget_move(target, 10, 20);
    ctb_ffPump();
    XAPI_EXPECT(XWidget_x((XWidget*)&ff) == 8 && XWidget_y((XWidget*)&ff) == 18,
                "XFocusFrame 随目标 move 贴合（installEventFilter 跟随）");
    XWidget_resize(target, 200, 100);
    ctb_ffPump();
    XAPI_EXPECT(XWidget_width((XWidget*)&ff) == 204 &&
                    XWidget_height((XWidget*)&ff) == 104,
                "XFocusFrame 随目标 resize 贴合（installEventFilter 跟随）");
    /* 目标销毁自动解除（对标 Destroy → setWidget(nullptr)）。 */
    XClassDelete((XClass*)target);
    target = NULL;
    XAPI_EXPECT(XFocusFrame_widget(&ff) == NULL,
                "XFocusFrame 目标销毁自动解除关联（对标 eventFilter Destroy 分支）");
    /* 解除关联后目标移动不再跟随（fresh target 验证摘链）。 */
    target = XWidget_create(root, 0);
    if (target) {
        XWidget_setGeometry(target, 60, 60, 40, 20);
        XFocusFrame_setWidget(&ff, target);
        XFocusFrame_setWidget(&ff, NULL);
        XAPI_EXPECT(XFocusFrame_widget(&ff) == NULL,
                    "XFocusFrame setWidget(NULL) 解除关联");
        XWidget_move(target, 300, 300);
        ctb_ffPump();
        XAPI_EXPECT(XWidget_x((XWidget*)&ff) == 58,
                    "XFocusFrame 解除后不再跟随目标");
    }
    XClassDeinit(&ff);
    XClassDelete((XClass*)target);
    XClassDelete((XClass*)root);
    return failures;
}

#endif /* XWIDGET_ON && XFOCUSFRAME_ON */

/* ==================== 族入口 ==================== */

int xapi_containers_run(void)
{
    int failures = 0;

#if XWIDGET_ON && XTABBAR_ON
    failures += containers_tabbar();
    XPrintf("XGuiApiTest: [容器族 XTabBar] %s\n",
            failures == 0 ? "PASS" : "FAIL");
#endif
#if XWIDGET_ON && XTABBAR_ON && XTABWIDGET_ON
    failures += containers_tabwidget();
    XPrintf("XGuiApiTest: [容器族 XTabWidget] %s\n",
            failures == 0 ? "PASS" : "FAIL");
#endif
#if XWIDGET_ON && XFRAME_ON && XLAYOUT_ON && XLAYOUT_STACKED_ON && \
    XSTACKEDWIDGET_ON
    failures += containers_stacked();
    XPrintf("XGuiApiTest: [容器族 XStackedWidget] %s\n",
            failures == 0 ? "PASS" : "FAIL");
#endif
#if XWIDGET_ON && XFRAME_ON && XSPLITTER_ON
    failures += containers_splitter();
    XPrintf("XGuiApiTest: [容器族 XSplitter] %s\n",
            failures == 0 ? "PASS" : "FAIL");
#endif
#if XWIDGET_ON && XFRAME_ON && XSCROLLBAR_ON && XABSTRACTSCROLLAREA_ON && \
    XSCROLLAREA_ON
    failures += containers_scrollarea();
    XPrintf("XGuiApiTest: [容器族 XScrollArea] %s\n",
            failures == 0 ? "PASS" : "FAIL");
#endif
#if XWIDGET_ON && XSTATUSBAR_ON
    failures += containers_statusbar();
    XPrintf("XGuiApiTest: [容器族 XStatusBar] %s\n",
            failures == 0 ? "PASS" : "FAIL");
#endif
#if XWIDGET_ON && XABSTRACTSLIDER_ON && XSCROLLBAR_ON
    failures += containers_scrollbar();
    XPrintf("XGuiApiTest: [容器族 XScrollBar] %s\n",
            failures == 0 ? "PASS" : "FAIL");
#endif
#if XWIDGET_ON && XFRAME_ON && XSCROLLBAR_ON && XABSTRACTSCROLLAREA_ON
    failures += containers_abstractscrollarea();
    XPrintf("XGuiApiTest: [容器族 XAbstractScrollArea] %s\n",
            failures == 0 ? "PASS" : "FAIL");
#endif
#if XWIDGET_ON && XFRAME_ON && XTOOLBOX_ON
    failures += containers_toolbox();
    XPrintf("XGuiApiTest: [容器族 XToolBox] %s\n",
            failures == 0 ? "PASS" : "FAIL");
#endif
#if XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XMDIAREA_ON
    failures += containers_mdi();
    XPrintf("XGuiApiTest: [容器族 XMdiArea] %s\n",
            failures == 0 ? "PASS" : "FAIL");
#endif
#if XMENU_ON && XACTION_ON
    failures += containers_menu_actions();
    XPrintf("XGuiApiTest: [容器族 XMenu 动作通道] %s\n",
            failures == 0 ? "PASS" : "FAIL");
#endif
#if XWIDGET_ON && XFOCUSFRAME_ON
    failures += containers_focusframe();
    XPrintf("XGuiApiTest: [容器族 XFocusFrame] %s\n",
            failures == 0 ? "PASS" : "FAIL");
#endif
#if XWIDGET_ON && XDOCKWIDGET_ON
    failures += containers_dock();
    XPrintf("XGuiApiTest: [容器族 XDockWidget] %s\n",
            failures == 0 ? "PASS" : "FAIL");
#endif
#if XWIDGET_ON && XMAINWINDOW_ON && XDOCKWIDGET_ON
    failures += containers_mainwindow();
    XPrintf("XGuiApiTest: [容器族 XMainWindow] %s\n",
            failures == 0 ? "PASS" : "FAIL");
#endif

    XPrintf("XGuiApiTest: [容器族 containers] %s\n",
            failures == 0 ? "PASS" : "FAIL");
    return failures;
}
