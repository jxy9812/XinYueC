/**
 * @file       XMainWindowAlignTest.c
 * @brief      XMainWindow × Qt 6.8 QMainWindow 对齐契约测试。
 * @details    对齐依据：/opt/Qt/6.8.3/gcc_64/include/QtWidgets/qmainwindow.h
 *             与 Qt 6.8 源码 src/widgets/widgets/qmainwindowlayout.cpp
 *             （jsdelivr v6.8.0 原文）。关键行为用本机 Qt 6.8.0
 *             （QT_QPA_PLATFORM=offscreen）探针实测：
 *             - 中心控件所有权：setCentralWidget 替换时旧控件被隐藏并删除
 *               （探测脚本 flush deferred-delete 后 QPointer 为空），
 *               setCentralWidget(nullptr) 同样删除旧控件，takeCentralWidget
 *               摘父链且不删除（探针「taken parent=(nil)」）；
 *             - 菜单栏/状态栏惰性且唯一：menuWidget()==menuBar()，替换旧栏
 *               被删除（探针 oldalive=0）；
 *             - 工具栏**重复 addToolBar 是移动**：addToolBar(Left,tb) →
 *               addToolBar(Bottom,tb) → addToolBar(tb) 之后 toolBarArea(tb)
 *               依次为 1 / 8 / 4（恒单条登记）；
 *             - removeToolBar 之后 toolBarArea 归 0（NoToolBarArea）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XMAINWINDOW_ON

#include "XMainWindow.h"
#include "XWidget.h"
#include "XObject.h"
#include "XClass.h"
#include "XContainer.h"
#include "XString.h"
#if XDOCKWIDGET_ON
#include "XDockWidget.h"
/* [GAP-08 2026-11-24] 停靠布局内核白盒驱动 + Protected 宿主回触：嵌套分隔
 * 条用例以内核 API 直测（xdl_split/xdl_separatorRectAt——GAP-09 起公共
 * splitDockWidget 也走 xdl_split，锁内两种口径并用）；updateDockLayout
 * 是 XDockWidget.c 浮动/显隐链同款的宿主回触内部接口（内核 mutate 后
 * 触发真实 fit）。 */
#include "XDockAreaLayout.h"
#include "XMainWindow_Protected.h"
#include "XObject_Protected.h" /* XObject_event_base（合成鼠标注入路径）。 */
#include "XEvent.h"            /* XMouseEvent/XEVENT_TYPE_MOUSE_*（拖动合成）。 */
#endif
#if XTOOLBAR_ON
#include "XToolBar.h"
#endif
/* [工具栏断行 2026-12-03] XWidget_setSizeHint：给测试工具栏一个确定的
 * sizeHint 宽（顶部工具栏并排/断行几何用例的输入，基类缺省 (-1,-1)）。 */
#include "XWidget_Protected.h"
#if XSTYLE_ON
#include "XStyle.h"
#endif
#if XTABBAR_ON
#include "XTabBar.h"
#endif
#if XMENU_ON
#include "XMenu.h"
#endif
#include "XAction.h"
#include "XVector.h"
#include "XVarList.h"
#include "XStringUtils.h" /* XStrcmp（页签条类名指纹）。 */
#include "XCoreApplication.h" /* [SP-08b 组浮窗] XCoreApplication_sendEvent（带全局坐标的合成鼠标）。 */
#include "XThread.h"          /* [SP-08b 组浮窗] XThread_msleep（拖动跟随节流 16ms 门外等待）。 */

/* ==================== ① 构造默认值 + 惰性菜单栏/状态栏唯一性 ============ */

XQ_TEST(XMainWindow, lazyMenuBarAndStatusBar)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XQ_REQUIRE(mw != NULL);

    /* Qt：menuWidget()/statusBar() 之外没有「已存在栏」的惰性创建——
     * 未调用过前 menuWidget() 为 nullptr（qmainwindow.h:82-89）。 */
    XQ_CHECK(XMainWindow_menuWidget(mw) == NULL);
#if XMENUBAR_ON
    XQ_CHECK(XMainWindow_menuBar(mw) != NULL);
    /* 二次调用返回同一实例（唯一性）。 */
    XQ_CHECK(XMainWindow_menuBar(mw) == XMainWindow_menuWidget(mw));
    XQ_CHECK(XMainWindow_menuBar(mw) == XMainWindow_menuBar(mw));
#else
    /* 裁剪配置（XMENUBAR_ON=0）：惰性创建不可用，恒 NULL。 */
    XQ_CHECK(XMainWindow_menuBar(mw) == NULL);
#endif

#if XSTATUSBAR_ON
    XQ_CHECK(XMainWindow_statusBar(mw) != NULL);
    XQ_CHECK(XMainWindow_statusBar(mw) == XMainWindow_statusBar(mw));
#else
    XQ_CHECK(XMainWindow_statusBar(mw) == NULL);
#endif

    /* 外部栏接管：setMenuWidget 与 setMenuBar 等价（Qt 同）。 */
    {
        XWidget* ext = XWidget_create(NULL, 0);
        XQ_REQUIRE(ext != NULL);
        XMainWindow_setMenuWidget(mw, ext);
        XQ_CHECK(XMainWindow_menuWidget(mw) == ext);
        XQ_CHECK(XWidget_parentWidget(ext) == (XWidget*)mw);
        /* 摘回（NULL 清空位置）：外部控件随替换被删除（Qt 探测
         * oldalive=0；本框架 2026-12 对齐后走 hide+deleteLater 延迟
         * 销毁，宿主收尾的 DeferredDelete 拍兑现），故此后不得再解
         * 引用 ext。 */
        XMainWindow_setMenuWidget(mw, NULL);
        XQ_CHECK(XMainWindow_menuWidget(mw) == NULL);
    }

    XClassDelete(mw);
}

/* ============ ①-b 构造恒顶层（Qt flags|Window，parent 非空也顶层） ======
 * Qt 原文 qmainwindow.cpp:327-331：
 *   `QMainWindow::QMainWindow(QWidget *parent, Qt::WindowFlags flags)
 *    : QWidget(..., parent, flags | Qt::Window)`
 * 文档 :323-326 "QMainWindow sets the Qt::Window flag itself, and will
 * hence always be created as a top-level widget."
 * 旧 X 直接把 flags=0 转给 XWidget_init（有父 ⇒ m_isWindow=0），主窗口被
 * 当作子控件——本用例的 isWindow/Window 位断言杀掉该旧行为。 */
XQ_TEST(XMainWindow, constructorForcesWindowFlagWithParent)
{
    XWidget* host = XWidget_create(NULL, 0);
    XMainWindow* mw;
    XMainWindow* mwEx;
    XQ_REQUIRE(host != NULL);
    mw = XMainWindow_create(host, 0);
    mwEx = XMainWindow_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, host, 0);
    XQ_REQUIRE(mw != NULL && mwEx != NULL);

    XQ_CHECK(XWidget_isWindow((XWidget*)mw));
    XQ_CHECK(XWidget_isWindow((XWidget*)mwEx));
    /* 父链保持传入者（不是被改成 NULL 来"伪造"顶层）。 */
    XQ_CHECK(XWidget_parentWidget((XWidget*)mw) == host);
    XQ_CHECK(XWidget_parentWidget((XWidget*)mwEx) == host);
    /* 补的是 Window 标志位本身（不是只翻 m_isWindow 一位）。 */
    XQ_CHECK((XWidget_windowFlags((XWidget*)mw) &
              (XWidgetFlags)XWindowType_Window) != 0);
    XQ_CHECK((XWidget_windowFlags((XWidget*)mwEx) &
              (XWidgetFlags)XWindowType_Window) != 0);

    XClassDelete(mw);
    XClassDelete(mwEx);
    XClassDelete(host);
}

/* ==================== ② 中心控件所有权（替换删除 / take 摘父链） ======= */

XQ_TEST(XMainWindow, centralWidgetOwnership)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XWidget* c1;
    XWidget* c2;
    XWidget* taken;
    XQ_REQUIRE(mw != NULL);
    XQ_CHECK(XMainWindow_centralWidget(mw) == NULL);

    c1 = XWidget_create(NULL, 0);
    c2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(c1 != NULL && c2 != NULL);

    XMainWindow_setCentralWidget(mw, c1);
    XQ_CHECK(XMainWindow_centralWidget(mw) == c1);
    XQ_CHECK(XWidget_parentWidget(c1) == (XWidget*)mw);

    /* 替换：旧中心控件销毁（2026-12 对齐后 = hide + deleteLater 延迟
     * 销毁，宿主收尾 DeferredDelete 拍兑现； Qt qmainwindow.cpp:598-601
     * 原句），新控件接管父链。c1 指针此后为悬垂值，只做指针比较不再
     * 解引用。 */
    XMainWindow_setCentralWidget(mw, c2);
    XQ_CHECK(XMainWindow_centralWidget(mw) == c2);
    XQ_CHECK(XWidget_parentWidget(c2) == (XWidget*)mw);

    /* takeCentralWidget：摘父链、区域清空、对象仍归调用方
     * （本机 Qt 6.8 实测 taken->parentWidget()==nullptr）。 */
    taken = XMainWindow_takeCentralWidget(mw);
    XQ_CHECK(taken == c2);
    XQ_CHECK(XWidget_parentWidget(c2) == NULL);
    XQ_CHECK(XMainWindow_centralWidget(mw) == NULL);

    /* 再次 take（已空）返回 NULL，不崩。 */
    XQ_CHECK(XMainWindow_takeCentralWidget(mw) == NULL);

    XClassDelete(c2);
    XClassDelete(mw);
}

/* ==================== ②-b set*Bar：旧条延迟销毁 + 新条显式隐藏闸 ======== */

/* Qt 6.8 口径（本机源码原句）：
 * - 替换旧条：hide() + deleteLater()（qmainwindow.cpp:571-573
 *   setStatusBar / :598-601 setCentralWidget / :527-532 setMenuBar）
 *   ——同帧再触碰旧条安全，兑现拍（DeferredDelete）才真正销毁；
 * - 新条显示：needShow = !isExplicitlyHidden()（qlayout.cpp:862-867
 *   addChildWidget 排队 _q_showIfNotHidden；qmainwindowlayout.cpp:
 *   2745-2746；qwidget.cpp:8431-8435）——显式 hide 过的新条保持隐藏；
 *   主窗可见性时机由 setVisible 的父链语义覆盖（挂到不可见父只生效
 *   于父 show 后），顶层新建新条照常 show。 */

/** @brief 遍历 mw 子表按指针找对象（不解引用目标；xsbTest_findGrip 同款）。 */
static bool xmwTest_childPresent(const XMainWindow* mw, const void* obj)
{
    const XObject* object = (const XObject*)(const void*)mw;
    int i;
    int count;
    if (!object || !object->m_children) return false;
    count = XVector_size_base((const XContainer*)object->m_children);
    for (i = 0; i < count; ++i) {
        XObject* const* children =
            (XObject* const*)XContainerDataAddr(object->m_children);
        if (children[i] == (XObject*)(const void*)obj) return true;
    }
    return false;
}

XQ_TEST(XMainWindow, setBarsDeferredDeleteAndExplicitHiddenGate)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XWidget* sb1;
    XWidget* sb2;
    XWidget* sb3;
    XWidget* sbFresh;
    XWidget* cOld;
    XWidget* cNew;
    XQ_REQUIRE(mw != NULL);
    XWidget_show((XWidget*)mw); /* 主窗在场：新条 show 时机放行。 */

    sb1 = XWidget_create(NULL, 0);
    sb2 = XWidget_create(NULL, 0);
    sb3 = XWidget_create(NULL, 0);
    sbFresh = XWidget_create(NULL, 0);
    XQ_REQUIRE(sb1 != NULL && sb2 != NULL && sb3 != NULL &&
               sbFresh != NULL);

    /* 首条入位：顶层新建、从未 show/hide 过 = 非显式隐藏，show 生效。 */
    XMainWindow_setStatusBar(mw, sb1);
    XQ_CHECK(XMainWindow_statusBar(mw) == sb1);
    XQ_CHECK(!XWidget_isHidden(sb1));

    /* 替换：旧条 hide + 延迟销毁——同帧仍挂父链（Qt :571-573；旧实现
     * 同步 XClassDelete 在此帧已摘父亡故，本断言锁死旧行为）。 */
    XMainWindow_setStatusBar(mw, sb2);
    XQ_CHECK(XMainWindow_statusBar(mw) == sb2);
    XQ_CHECK(XWidget_parentWidget(sb1) == (XWidget*)mw);
    XQ_CHECK(XWidget_isHidden(sb1));
    /* 新条未被显式隐藏：show 生效（闸不误伤，对照组）。 */
    XQ_CHECK(!XWidget_isHidden(sb2));

    /* 新条显式 hide 过：保持隐藏（qlayout.cpp:862 isExplicitlyHidden
     * 闸；旧实现无条件 show 强翻显示——本断言锁死旧行为）。 */
    XWidget_hide(sb3);
    XMainWindow_setStatusBar(mw, sb3);
    XQ_CHECK(XMainWindow_statusBar(mw) == sb3);
    XQ_CHECK(XWidget_isHidden(sb3));

    /* 顶层新建、从未 show/hide 过的新条不算显式隐藏：照常 show。 */
    XMainWindow_setStatusBar(mw, sbFresh);
    XQ_CHECK(XMainWindow_statusBar(mw) == sbFresh);
    XQ_CHECK(!XWidget_isHidden(sbFresh));

    /* 中央控件同款：旧件延迟销毁 + 显式隐藏闸。 */
    cOld = XWidget_create(NULL, 0);
    cNew = XWidget_create(NULL, 0);
    XQ_REQUIRE(cOld != NULL && cNew != NULL);
    XMainWindow_setCentralWidget(mw, cOld);
    XMainWindow_setCentralWidget(mw, cNew);
    XQ_CHECK(XMainWindow_centralWidget(mw) == cNew);
    XQ_CHECK(XWidget_parentWidget(cOld) == (XWidget*)mw);
    XQ_CHECK(XWidget_isHidden(cOld));
    XQ_CHECK(!XWidget_isHidden(cNew));

    /* 兑现拍（Qt execCleanup 同款；宿主收尾亦兜底）：DeferredDelete
     * 派发后旧条/旧件销毁并摘父——按指针查子表（不解引用已亡对象）。 */
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_CHECK(!xmwTest_childPresent(mw, sb1));
    XQ_CHECK(!xmwTest_childPresent(mw, sb2));
    XQ_CHECK(!xmwTest_childPresent(mw, sb3));
    XQ_CHECK(!xmwTest_childPresent(mw, cOld));
    /* 在位条目不受兑现拍牵连。 */
    XQ_CHECK(xmwTest_childPresent(mw, sbFresh));
    XQ_CHECK(xmwTest_childPresent(mw, cNew));

    XClassDelete(mw);
}

/* ==================== ③ 工具栏重复登记 = 移动（Qt 实测 1/8/4） ======= */

XQ_TEST(XMainWindow, toolBarAddMovesInsteadOfDuplicating)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XWidget* tb;
    XQ_REQUIRE(mw != NULL);
    tb = XWidget_create(NULL, 0);
    XQ_REQUIRE(tb != NULL);

    /* 本机 Qt 6.8 实测：Left=1 → Bottom=8 → addToolBar(tb)=Top=4。 */
    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Left, tb);
    XQ_EQ_I64(XMainWindow_toolBarArea(mw, tb), (int)XDockWidgetArea_Left);
    XQ_CHECK(XWidget_parentWidget(tb) == (XWidget*)mw);

    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Bottom, tb);
    XQ_EQ_I64(XMainWindow_toolBarArea(mw, tb), (int)XDockWidgetArea_Bottom);

    XMainWindow_addToolBar_2(mw, tb);
    XQ_EQ_I64(XMainWindow_toolBarArea(mw, tb), (int)XDockWidgetArea_Top);

    /* 同区重复添加幂等（仍单条、区域不变）。 */
    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Top, tb);
    XQ_EQ_I64(XMainWindow_toolBarArea(mw, tb), (int)XDockWidgetArea_Top);

    /* removeToolBar：Qt 探测 remove 后 toolBarArea==0（NoToolBarArea）。 */
    XMainWindow_removeToolBar(mw, tb);
    XQ_EQ_I64(XMainWindow_toolBarArea(mw, tb),
              (int)XDockWidgetArea_NoDockWidgetArea);

    /* tb 仍挂在主窗父链上（removeToolBar 只摘登记并隐藏，不删对象——
     * qmainwindowlayout.cpp:1524-1537），随主窗析构级联释放。 */
    XQ_CHECK(XWidget_parentWidget(tb) == (XWidget*)mw);
    XClassDelete(mw);
}

/* ============ ③-b tabifiedDockWidgets 结果剔除自身 + 借用缓冲 ==========
 * Qt 原文 qmainwindowlayout.cpp:2077-2087：
 *   `QList<QDockWidget*> buddies = bar->dockWidgets();
 *    // Return only other dock widgets associated with dockWidget in a tab
 *    // bar. If dockWidget is alone in a tab bar, return an empty list.
 *    buddies.removeOne(dockWidget); return buddies;`
 * 旧 X 返回内部组数组本身（含 dock 自身、组内 <2 成员返回 NULL）——本
 * 用例逐条杀掉这两点。 */
#if XDOCKWIDGET_ON
XQ_TEST(XMainWindow, tabifiedDockWidgetsReturnsOthersOnly)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget *d1, *d2, *d3, *solo;
    const XVector* others;
    XQ_REQUIRE(mw != NULL);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    d3 = XDockWidget_create("d3", NULL, 0);
    solo = XDockWidget_create("solo", NULL, 0);
    XQ_REQUIRE(d1 && d2 && d3 && solo);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)d2);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)d3);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)solo);

    /* 未成组仍返回 NULL（既有三态契约，xgui_regression/apitest 依赖）。 */
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, solo) == NULL);

    XMainWindow_tabifyDockWidget(mw, d1, d2);
    others = XMainWindow_tabifiedDockWidgets(mw, d1);
    XQ_REQUIRE(others != NULL);
    XQ_EQ_I64(XVector_size_base((const XContainer*)others), 1);
    XQ_CHECK(XVector_At_Base(others, 0, XDockWidget*) == d2);
    XQ_CHECK(XVector_At_Base(others, 0, XDockWidget*) != d1);

    /* 三员组：只含其它两名，自身不在结果里。 */
    XMainWindow_tabifyDockWidget(mw, d1, d3);
    others = XMainWindow_tabifiedDockWidgets(mw, d1);
    XQ_REQUIRE(others != NULL);
    XQ_EQ_I64(XVector_size_base((const XContainer*)others), 2);
    XQ_CHECK(XVector_indexOf(others, &d1, 0) < 0);
    XQ_CHECK(XVector_indexOf(others, &d2, 0) >= 0);
    XQ_CHECK(XVector_indexOf(others, &d3, 0) >= 0);

    /* 借用缓冲复用：换一个成员查询，上一次的指针内容同步改写（不累积）。 */
    {
        const XVector* again = XMainWindow_tabifiedDockWidgets(mw, d2);
        XQ_CHECK(again == others);
        XQ_EQ_I64(XVector_size_base((const XContainer*)again), 2);
        XQ_CHECK(XVector_indexOf(again, &d2, 0) < 0);
        XQ_CHECK(XVector_indexOf(again, &d1, 0) >= 0);
        XQ_CHECK(XVector_indexOf(again, &d3, 0) >= 0);
    }

    XClassDelete(solo);
    XClassDelete(d3);
    XClassDelete(d2);
    XClassDelete(d1);
    XClassDelete(mw);
}
#endif /* XDOCKWIDGET_ON */

/* ==================== ④ 停靠面板登记：重复添加视为移动 ================= */

#if XDOCKWIDGET_ON
XQ_TEST(XMainWindow, dockWidgetRegistrationMoves)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget* dock;
    XQ_REQUIRE(mw != NULL);
    dock = XDockWidget_create("dock", NULL, 0);
    XQ_REQUIRE(dock != NULL);

    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)dock),
              (int)XDockWidgetArea_NoDockWidgetArea);

    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)dock);
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)dock),
              (int)XDockWidgetArea_Left);
    XQ_CHECK(XWidget_parentWidget((XWidget*)dock) == (XWidget*)mw);

    /* 重复登记同一面板按 Qt 语义视为移动（不产生第二条登记）。 */
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Right, (XWidget*)dock);
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)dock),
              (int)XDockWidgetArea_Right);

    XMainWindow_removeDockWidget(mw, (XWidget*)dock);
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)dock),
              (int)XDockWidgetArea_NoDockWidgetArea);

    XClassDelete(dock);
    XClassDelete(mw);
}

/* ==================== ⑤ saveState/restoreState 往返 ==================== */

XQ_TEST(XMainWindow, saveStateRoundTrip)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XString* state;
    XQ_REQUIRE(mw != NULL);

    state = XMainWindow_saveState(mw, 0);
    XQ_CHECK_PTR(state);
    if (state) {
        /* 快照非空（Qt 返回非空 QByteArray；本库为 "XMWSTATE:" 前缀串）。 */
        XQ_CHECK(XString_size((const XContainer*)state) > 0);
        XQ_CHECK(XMainWindow_restoreState(mw, state, 0));
        XClassDelete((XClass*)state);
    }
    /* [Qt 6.8 对齐 2026-11-26] 空快照（本库以 NULL 表达）返回 false 且
     * 不动布局、不写应用侧版本（qmainwindow.cpp:1232-1233
     * `if (state.isEmpty()) return false;`）。旧口径「NULL=重置、返回
     * true」与 Qt 不符，也不再沿用。 */
    {
        XString* v5 = XMainWindow_saveState(mw, 5);
        XQ_REQUIRE(v5 != NULL);
        XQ_CHECK(XMainWindow_restoreState(mw, v5, 5));
        XQ_EQ_I64(mw->m_stateVersion, 5);
        XQ_CHECK(!XMainWindow_restoreState(mw, NULL, 9));
        XQ_EQ_I64(mw->m_stateVersion, 5); /* 空快照不写应用侧版本 */
        XClassDelete((XClass*)v5);
    }
    XQ_CHECK(!XMainWindow_restoreState(mw, NULL, 0));

    XClassDelete(mw);
}

/* ==================== ⑤b saveState/restoreState 版本比对（P0-50） ====== */
/* Qt 6.8 qmainwindow.cpp:1230-1244：`stream >> v; if (v != version)
 * return false;`——版本不符时布局不变并返回 false。X v3 起快照头部
 * "XMWSTATE:3;<version>;" 携带应用侧版本；v1/v2 老快照无该段，保持
 * 「不校验」向后兼容（任务裁定）。 */

static bool xmwTestContains(const XString* s, const char* needle)
{
    const char* p;
    if (!s || !needle) return false;
    p = XString_toUtf8(s);
    return p != NULL && strstr(p, needle) != NULL;
}

XQ_TEST(XMainWindow, saveStateVersionCompare)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XString* state7;
    XString* v2 = NULL;
    XString* v1 = NULL;
    XString* badV3 = NULL;
    XQ_REQUIRE(mw != NULL);

    /* v3 起头部写格式版本 + 应用侧版本两段（GAP-10 起格式版本翻 4）。 */
    state7 = XMainWindow_saveState(mw, 7);
    XQ_REQUIRE(state7 != NULL);
    XQ_CHECK(xmwTestContains(state7, "XMWSTATE:4;7;"));

    /* 同版本恢复成功；版本不符返回 false。 */
    XQ_CHECK(XMainWindow_restoreState(mw, state7, 7));
    XQ_CHECK(!XMainWindow_restoreState(mw, state7, 8));

    /* v1/v2 老快照缺版本段：不校验（向后兼容），任何入参版本都接收。 */
    v2 = XString_create_utf8("XMWSTATE:2;g160,160,100,100;");
    v1 = XString_create_utf8("XMWSTATE:1;");
    XQ_CHECK_PTR(v2);
    XQ_CHECK_PTR(v1);
    if (v2) {
        XQ_CHECK(XMainWindow_restoreState(mw, v2, 12345));
        XQ_CHECK(XMainWindow_restoreState(mw, v2, -1));
    }
    if (v1) XQ_CHECK(XMainWindow_restoreState(mw, v1, 99));

    /* 损坏的 v3（缺版本段）拒绝：格式损坏仍走 false 路径。 */
    badV3 = XString_create_utf8("XMWSTATE:3;");
    XQ_CHECK_PTR(badV3);
    if (badV3) XQ_CHECK(!XMainWindow_restoreState(mw, badV3, 0));

    /* 失败路径不改布局：版本不符时与快照内几何无关（先按 v2 写入
     * 160/160/100/100，再做一次版本不符的恢复）。 */
    if (v2) XQ_CHECK(XMainWindow_restoreState(mw, v2, 0));
    {
        XString* mismatch = XMainWindow_saveState(mw, 3);
        XQ_REQUIRE(mismatch != NULL);
        XQ_CHECK(!XMainWindow_restoreState(mw, mismatch, 4));
        XClassDelete((XClass*)mismatch);
    }

    if (badV3) XClassDelete((XClass*)badV3);
    if (v2) XClassDelete((XClass*)v2);
    if (v1) XClassDelete((XClass*)v1);
    XClassDelete((XClass*)state7);
    XClassDelete(mw);
}

/* ==================== ⑤d setCorner 缺省与四区角裁剪（Qt 6.8） ========== */
/*
 * Qt 口径（本用例所锁，全部来自 Qt 6.8 源码）：
 *   - 新窗四角缺省 Top/Top/Bottom/Bottom
 *     （qdockarealayout.cpp:2374-2377）；旧实现四角恒
 *     NoDockWidgetArea ⇒ corner(0..3) 全 0，本用例锁缺省真值。
 *   - 四区几何按角归属裁剪（QDockAreaLayout::setGrid，
 *     qdockarealayout.cpp:2896-2980）：角归行 ⇒ 行横跨到该侧边缘、列为
 *     它让位；角归列 ⇒ 列纵跨到该侧边缘、行为它让位。
 *   - setCorner 写入即重排（QMainWindowLayout::setCorner，
 *     qmainwindowlayout.cpp:1679-1687）；非法角位×区域组合被忽略且不改值
 *     （qmainwindow.cpp:629-655）。
 *   - 区根分隔带随角归属门控（列带只在列的竖跨内、行带只在行的横跨内）。
 * 缺省角下四区几何与旧实现逐像素等价（行满宽、列夹在行之间）——用例 ②
 * 与 ⑦ 以「缺省几何 == 旧口径关系」锁零扰动。
 */
XQ_TEST(XMainWindow, cornerDefaultsAndGridClipping)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget* dL;
    XDockWidget* dR;
    XDockWidget* dT;
    XDockWidget* dB;
    XRect gT;
    XRect gB;
    XRect gL;
    XRect gR;
    XRect g;
    XPoint probe;
    XQ_REQUIRE(mw != NULL);

    /* ① 缺省四角 = Top/Top/Bottom/Bottom（Qt 缺省），越界角位返回 0。 */
    XQ_EQ_I64(XMainWindow_corner(mw, 0), (int)XDockWidgetArea_Top);
    XQ_EQ_I64(XMainWindow_corner(mw, 1), (int)XDockWidgetArea_Top);
    XQ_EQ_I64(XMainWindow_corner(mw, 2), (int)XDockWidgetArea_Bottom);
    XQ_EQ_I64(XMainWindow_corner(mw, 3), (int)XDockWidgetArea_Bottom);
    XQ_EQ_I64(XMainWindow_corner(mw, -1), 0);
    XQ_EQ_I64(XMainWindow_corner(mw, 4), 0);

    XWidget_resize((XWidget*)mw, 600, 450);
    dL = XDockWidget_create("L", NULL, 0);
    dR = XDockWidget_create("R", NULL, 0);
    dT = XDockWidget_create("T", NULL, 0);
    dB = XDockWidget_create("B", NULL, 0);
    XQ_REQUIRE(dL && dR && dT && dB);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)dL);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Right, (XWidget*)dR);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Top, (XWidget*)dT);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Bottom, (XWidget*)dB);
    gT = XWidget_geometry((XWidget*)dT);
    gB = XWidget_geometry((XWidget*)dB);
    gL = XWidget_geometry((XWidget*)dL);
    gR = XWidget_geometry((XWidget*)dR);

    /* ② 缺省几何 = 旧口径（行满宽、列夹在上下行之间）——零扰动基线。 */
    XQ_EQ_I64(gL.y, gT.y + gT.height);
    XQ_EQ_I64(gR.y, gT.y + gT.height);
    XQ_EQ_I64(gL.height, gB.y - (gT.y + gT.height));
    XQ_EQ_I64(gR.height, gB.y - (gT.y + gT.height));
    XQ_EQ_I64(gT.x, gL.x);                    /* Top 行从内容左缘起 */
    XQ_EQ_I64(gB.x, gL.x);
    XQ_EQ_I64(gT.x + gT.width, gR.x + gR.width); /* 行横跨到内容右缘 */
    XQ_EQ_I64(gB.x + gB.width, gR.x + gR.width);

    /* ③ setCorner(TopLeft, Left)：左列吃到内容顶，Top 行让出左列宽。 */
    XMainWindow_setCorner(mw, 0, (int)XDockWidgetArea_Left);
    XQ_EQ_I64(XMainWindow_corner(mw, 0), (int)XDockWidgetArea_Left);
    g = XWidget_geometry((XWidget*)dL);
    XQ_EQ_I64(g.y, gT.y);                 /* 列上端 = 内容顶 */
    XQ_EQ_I64(g.height, gB.y - gT.y);     /* 下端 = 下行上缘（BL 仍归 Bottom） */
    XQ_EQ_I64(g.width, gL.width);         /* 列宽不变 */
    g = XWidget_geometry((XWidget*)dT);
    XQ_EQ_I64(g.x, gL.x + gL.width);      /* 行让出左列 */
    XQ_EQ_I64(g.width, gT.width - gL.width);
    g = XWidget_geometry((XWidget*)dR);   /* 左角不影响右列 */
    XQ_EQ_I64(g.y, gR.y);
    XQ_EQ_I64(g.height, gR.height);

    /* ④ setCorner(TopRight, Right)：右列吃到内容顶，Top 行再让出右列宽。 */
    XMainWindow_setCorner(mw, 1, (int)XDockWidgetArea_Right);
    g = XWidget_geometry((XWidget*)dR);
    XQ_EQ_I64(g.y, gT.y);
    XQ_EQ_I64(g.height, gB.y - gT.y);
    g = XWidget_geometry((XWidget*)dT);
    XQ_EQ_I64(g.width, gT.width - gL.width - gR.width);
    XQ_EQ_I64(g.x + g.width, gR.x);       /* 行右端贴右列 */

    /* ⑤ 下角同理：BottomLeft/BottomRight 归列 ⇒ 列吃到内容底、行让位。 */
    XMainWindow_setCorner(mw, 2, (int)XDockWidgetArea_Left);
    g = XWidget_geometry((XWidget*)dL);
    XQ_EQ_I64(g.height, gB.y + gB.height - gT.y);
    g = XWidget_geometry((XWidget*)dB);
    XQ_EQ_I64(g.x, gL.x + gL.width);
    XQ_EQ_I64(g.width, gB.width - gL.width);
    XMainWindow_setCorner(mw, 3, (int)XDockWidgetArea_Right);
    g = XWidget_geometry((XWidget*)dR);
    XQ_EQ_I64(g.height, gB.y + gB.height - gT.y);
    g = XWidget_geometry((XWidget*)dB);
    XQ_EQ_I64(g.x + g.width, gR.x);

    /* ⑥ 区根分隔带按角归属门控：此刻 TL/BL 归左列 ⇒ 左列边界带通高；
     *    行带只在两列之间（左列内同一 y 不再命中断行带）。 */
    XPoint_init(&probe, gL.x + gL.width, gT.y + 4);
    XQ_CHECK(XMainWindow_isSeparator(mw, &probe));
    XPoint_init(&probe, gL.x + gL.width / 2, gT.y + gT.height);
    XQ_CHECK(!XMainWindow_isSeparator(mw, &probe));

    /* ⑦ 四角回缺省 ⇒ 几何逐值恢复旧口径，门控同步翻转。 */
    XMainWindow_setCorner(mw, 0, (int)XDockWidgetArea_Top);
    XMainWindow_setCorner(mw, 1, (int)XDockWidgetArea_Top);
    XMainWindow_setCorner(mw, 2, (int)XDockWidgetArea_Bottom);
    XMainWindow_setCorner(mw, 3, (int)XDockWidgetArea_Bottom);
    g = XWidget_geometry((XWidget*)dT);
    XQ_EQ_I64(g.x, gT.x);
    XQ_EQ_I64(g.y, gT.y);
    XQ_EQ_I64(g.width, gT.width);
    XQ_EQ_I64(g.height, gT.height);
    g = XWidget_geometry((XWidget*)dB);
    XQ_EQ_I64(g.x, gB.x);
    XQ_EQ_I64(g.y, gB.y);
    XQ_EQ_I64(g.width, gB.width);
    XQ_EQ_I64(g.height, gB.height);
    g = XWidget_geometry((XWidget*)dL);
    XQ_EQ_I64(g.y, gL.y);
    XQ_EQ_I64(g.height, gL.height);
    g = XWidget_geometry((XWidget*)dR);
    XQ_EQ_I64(g.y, gR.y);
    XQ_EQ_I64(g.height, gR.height);
    /* 缺省角：Top 行满宽 ⇒ 行内 x=列宽 处不是左列带；行带覆盖全宽。 */
    XPoint_init(&probe, gL.x + gL.width, gT.y + 4);
    XQ_CHECK(!XMainWindow_isSeparator(mw, &probe));
    XPoint_init(&probe, gL.x + gL.width / 2, gT.y + gT.height);
    XQ_CHECK(XMainWindow_isSeparator(mw, &probe));

    /* ⑧ 非法角位×区域组合被忽略且不改值（qmainwindow.cpp:629-655）。 */
    XMainWindow_setCorner(mw, 0, (int)XDockWidgetArea_Right);
    XQ_EQ_I64(XMainWindow_corner(mw, 0), (int)XDockWidgetArea_Top);
    XMainWindow_setCorner(mw, 3, (int)XDockWidgetArea_Left);
    XQ_EQ_I64(XMainWindow_corner(mw, 3), (int)XDockWidgetArea_Bottom);

    XClassDelete((XClass*)dL);
    XClassDelete((XClass*)dR);
    XClassDelete((XClass*)dT);
    XClassDelete((XClass*)dB);
    XClassDelete(mw);
}

/* ==================== ⑤c animated/nesting 与 dockOptions 同源（P0-87/88） = */

XQ_TEST(XMainWindow, animatedAndNestingMirrorDockOptions)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XQ_REQUIRE(mw != NULL);

    /* 缺省 dockOptions = AnimatedDocks | AllowTabbedDocks（0x05，Qt
     * QMainWindowLayout 构造初值 qmainwindowlayout.cpp:2687）
     * ⇒ isAnimated()=true、嵌套=false。2026-11-22 由 0x01 迁移（Qt 缺省
     * 含 AllowTabbedDocks，旧期望只有 AnimatedDocks）。 */
    XQ_EQ_I64(XMainWindow_dockOptions(mw),
              (int)(XMainWindowDockOption_AnimatedDocks |
                    XMainWindowDockOption_AllowTabbedDocks));
    XQ_CHECK(XMainWindow_isAnimated(mw));
    XQ_CHECK(!XMainWindow_isDockNestingEnabled(mw));

    /* Qt 口径：isAnimated = dockOptions & AnimatedDocks ⇒ 清空
     * dockOptions 后必须同时变 false（旧独立位实现此处仍 true）。 */
    XMainWindow_setDockOptions(mw, 0);
    XQ_CHECK(!XMainWindow_isAnimated(mw));
    XQ_CHECK(!XMainWindow_isDockNestingEnabled(mw));

    /* setter 改写 dockOptions 的对应位（而非独立字段）。 */
    XMainWindow_setAnimated(mw, true);
    XQ_EQ_I64(XMainWindow_dockOptions(mw),
              (int)XMainWindowDockOption_AnimatedDocks);
    XQ_CHECK(XMainWindow_isAnimated(mw));
    XMainWindow_setDockNestingEnabled(mw, true);
    XQ_EQ_I64(XMainWindow_dockOptions(mw),
              (int)(XMainWindowDockOption_AnimatedDocks |
                    XMainWindowDockOption_AllowNestedDocks));
    XQ_CHECK(XMainWindow_isDockNestingEnabled(mw));

    /* 反向：setDockOptions 直接改写查询结果（P0-87/88 双向同源）。 */
    XMainWindow_setDockOptions(mw,
                               (int)XMainWindowDockOption_AllowNestedDocks);
    XQ_CHECK(!XMainWindow_isAnimated(mw));
    XQ_CHECK(XMainWindow_isDockNestingEnabled(mw));

    /* 清位路径。 */
    XMainWindow_setAnimated(mw, false);
    XMainWindow_setDockNestingEnabled(mw, false);
    XQ_EQ_I64(XMainWindow_dockOptions(mw), 0);

    /* NULL 防御（getter 缺省口径保持：isAnimated=true）。 */
    XQ_CHECK(XMainWindow_isAnimated(NULL));
    XQ_CHECK(!XMainWindow_isDockNestingEnabled(NULL));
    XMainWindow_setAnimated(NULL, true);
    XMainWindow_setDockNestingEnabled(NULL, true);

    XClassDelete(mw);
}

/* ==================== ⑤d 页签条切换发射 + documentMode/tabShape 下发 ===== */
/* P0-49：Qt 在页签条 currentChanged 时发 tabifiedDockWidgetActivated
 * （qmainwindowlayout.cpp:2162-2174 tabChanged()）；X 此前只在
 * tabifyDockWidget/restoreDockWidget 发。
 * P3-49/50：setDocumentMode 遍历 m_dockTabBars 下发；setTabShape 按每区
 * tabPosition 经 XTabBar_shapeFromTabShapePosition 解析后下发（2026-11-22
 * 由「直接喂 TabShape 码」迁移），新条按当前值初始化（qmainwindow.cpp:
 * 958-966/979-987 转发布局）。 */

#if XTABBAR_ON
static int g_mwTabActivated;
static XWidget* g_mwTabLast;
static int g_mwTabBarIndex;

static void xmwTestActivatedSlot(XObject* receiver, XVarList* args)
{
    XWidget* w = NULL;
    (void)receiver;
    if (args) {
        XVarList_start(args);
        w = XVarList_arg(args, XWidget*);
    }
    ++g_mwTabActivated;
    g_mwTabLast = w;
}

/** @brief 在父控件的子对象里按虚表类名找第一个 XTabBar。 */
static XTabBar* xmwTestFindTabBar(XWidget* parent)
{
    const XVector* children;
    int64_t i;
    int64_t n;
    if (!parent) return NULL;
    children = XObject_children((XObject*)parent);
    if (!children) return NULL;
    n = XVector_size_base((const XContainer*)children);
    for (i = 0; i < n; ++i) {
        XObject* obj = *(XObject**)XVector_at_base(children, i);
        XVtable* vt;
        if (!obj) continue;
        vt = XClassGetVtable((XClass*)obj);
        if (vt && XVTABLE_GET_NAME(vt) &&
            XStrcmp(XVTABLE_GET_NAME(vt), "XTabBar") == 0)
            return (XTabBar*)obj;
    }
    return NULL;
}

XQ_TEST(XMainWindow, tabBarCurrentChangedActivates)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget* d1;
    XDockWidget* d2;
    XTabBar* bar;
    XQ_REQUIRE(mw != NULL);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    XQ_REQUIRE(d1 != NULL && d2 != NULL);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)d2);
    XObject_connect((XObject*)mw,
                      XSignal(XMainWindow_tabifiedDockWidgetActivated_signal),
                      (XObject*)mw, xmwTestActivatedSlot,
                      XConnectionType_Direct);

    /* tabifyDockWidget 激活 second ⇒ 首次发射（既有行为）。 */
    g_mwTabActivated = 0;
    g_mwTabLast = NULL;
    XMainWindow_tabifyDockWidget(mw, d1, d2);
    XQ_EQ_I64(g_mwTabActivated, 1);
    XQ_CHECK(g_mwTabLast == (XWidget*)d2);

    /* 页签条已由布局惰性创建：组内 [d1, d2]，当前下标 1。 */
    bar = xmwTestFindTabBar((XWidget*)mw);
    XQ_CHECK_PTR(bar);
    if (!bar) {
        XClassDelete((XClass*)mw);
        return;
    }
    XQ_EQ_I64(XTabBar_count(bar), 2);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 1);

    /* 用户点 0 号页签（setCurrentIndex 即 currentChanged 派发路径）：
     * 必须发射 tabifiedDockWidgetActivated 且载荷为组内成员 d1。 */
    g_mwTabActivated = 0;
    g_mwTabLast = NULL;
    XTabBar_setCurrentIndex(bar, 0);
    XQ_EQ_I64(g_mwTabActivated, 1);
    XQ_CHECK(g_mwTabLast == (XWidget*)d1);
    /* 布局回填后活动窗与页签一致（重入由 m_inTabSync 抑制，不叠发）。 */
    XQ_EQ_I64(XTabBar_currentIndex(bar), 0);
    XQ_EQ_I64(g_mwTabActivated, 1);

    /* 再次点同一页签：currentChanged 不发射 ⇒ 信号不叠发。 */
    XTabBar_setCurrentIndex(bar, 0);
    XQ_EQ_I64(g_mwTabActivated, 1);

    XClassDelete((XClass*)mw);
}

XQ_TEST(XMainWindow, documentModeAndTabShapeReachDockTabBars)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget* d1;
    XDockWidget* d2;
    XTabBar* bar;
    XQ_REQUIRE(mw != NULL);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    XQ_REQUIRE(d1 != NULL && d2 != NULL);

    /* 建条前先设属性：新条在布局期按主窗当前值初始化。
     * 2026-11-22 迁移：TabShape 是 Rounded(0)/Triangular(1) 两值，必须与
     * 该区 tabPosition（缺省 South=1）经 _q_tb_tabBarShapeFrom 合成
     * QTabBar::Shape（qmainwindowlayout.cpp:1828-1857）——Triangular +
     * South ⇒ 5（旧实现直接把 TabShape 码喂 XTabBar_setShape，期望 4/1
     * 是错误口径）。 */
    XMainWindow_setDocumentMode(mw, true);
    XMainWindow_setTabShape(mw, 1); /* Triangular */
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)d2);
    XMainWindow_tabifyDockWidget(mw, d1, d2);

    bar = xmwTestFindTabBar((XWidget*)mw);
    XQ_CHECK_PTR(bar);
    if (bar) {
        XQ_CHECK(XTabBar_documentMode(bar));
        XQ_EQ_I64(XTabBar_shape(bar), 5); /* Triangular + South */
        /* 运行期 setter 下发既有条。 */
        XMainWindow_setDocumentMode(mw, false);
        XQ_CHECK(!XTabBar_documentMode(bar));
        XMainWindow_setTabShape(mw, 0); /* Rounded */
        XQ_EQ_I64(XTabBar_shape(bar), 1); /* Rounded + South */
        XMainWindow_setTabShape(mw, 1);
        XQ_EQ_I64(XTabBar_shape(bar), 5);
    }
    XQ_CHECK(!XMainWindow_documentMode(mw));
    XQ_EQ_I64(XMainWindow_tabShape(mw), 1);

    XClassDelete((XClass*)mw);
}

/* ==================== ⑤e dockOptions.VerticalTabs 真消费 =================
 * Qt：QMainWindowLayout::setDockOptions 的 VerticalTabs 位经
 * setVerticalTabsEnabled（qmainwindowlayout.cpp:1768-1775/2727-2739）
 * 触发 updateTabBarShapes；后者在 verticalTabsEnabled 时按
 * vertical[] = {West, East, North, South} 逐区覆盖 tabPositions
 * （qmainwindowlayout.cpp:1828-1857）。vertical[] 下标序 =
 * QInternal::DockPosition 枚举序（qnamespace.h:1854-1860
 * LeftDock=0/RightDock=1/TopDock=2/BottomDock=3）⇒ 左→West(2)/
 * 右→East(3)/顶→North(0)/底→South(1)。公共 QMainWindow::tabPosition
 * 仍返回存储值（qmainwindowlayout.cpp:1794-1801 不看
 * verticalTabsEnabled）⇒ 本库 getter 口径不变；未置位时保持「按存储
 * 位置解析」的既有行为。 */
XQ_TEST(XMainWindow, verticalTabsOverridesAreaTabPosition)
{
    static const struct {
        int area;
        int verticalPos; /* 置位后的有效位置（Rounded 形状码同值） */
        int barAlong;    /* 1=竖条（宽 24）0=横条（高 24） */
    } cases[4] = {
        {(int)XDockWidgetArea_Left,   2, 1}, /* West  */
        {(int)XDockWidgetArea_Right,  3, 1}, /* East  */
        {(int)XDockWidgetArea_Top,    0, 0}, /* North */
        {(int)XDockWidgetArea_Bottom, 1, 0}  /* South */
    };
    const int withVertical =
        (int)(XMainWindowDockOption_AnimatedDocks |
              XMainWindowDockOption_AllowTabbedDocks |
              XMainWindowDockOption_VerticalTabs);
    int i;
    for (i = 0; i < 4; ++i) {
        XMainWindow* mw = XMainWindow_create(NULL, 0);
        XDockWidget* d1;
        XDockWidget* d2;
        XTabBar* bar;
        XQ_REQUIRE(mw != NULL);
        XWidget_resize((XWidget*)mw, 600, 450);
        d1 = XDockWidget_create("d1", NULL, 0);
        d2 = XDockWidget_create("d2", NULL, 0);
        XQ_REQUIRE(d1 != NULL && d2 != NULL);
        XMainWindow_addDockWidget(mw, cases[i].area, (XWidget*)d1);
        XMainWindow_addDockWidget(mw, cases[i].area, (XWidget*)d2);
        XMainWindow_tabifyDockWidget(mw, d1, d2);
        bar = xmwTestFindTabBar((XWidget*)mw);
        XQ_CHECK_PTR(bar);
        if (bar) {
            XRect br;
            /* 未置位：按存储位置（四区缺省 South(1)）——旧口径不回归。 */
            XQ_EQ_I64(XTabBar_shape(bar), 1);
            /* 置位：形状立即按 vertical[] 重解析（无须再等下一次布局）。 */
            XMainWindow_setDockOptions(mw, withVertical);
            XQ_EQ_I64(XTabBar_shape(bar), cases[i].verticalPos);
            /* 公共 getter 仍返回存储值（Qt tabPosition() 同口径）。 */
            XQ_EQ_I64(XMainWindow_tabPosition(mw, cases[i].area), 1);
            /* 几何随有效位置落边：West/East 竖条宽 24，North/South 横条高 24。 */
            br = XWidget_geometry((XWidget*)bar);
            if (cases[i].barAlong)
                XQ_EQ_I64(br.width, 24);
            else
                XQ_EQ_I64(br.height, 24);
            /* 清位：回到存储位置 South(1)。 */
            XMainWindow_setDockOptions(
                mw, (int)(XMainWindowDockOption_AnimatedDocks |
                          XMainWindowDockOption_AllowTabbedDocks));
            XQ_EQ_I64(XTabBar_shape(bar), 1);
        }
        XClassDelete((XClass*)mw);
    }

    /* setTabPosition 末尾的 updateTabBarShapes 同样受 VerticalTabs 覆盖
     * （qmainwindowlayout.cpp:1803-1822）：置位期间写存储位置不改形状，
     * getter 立即反映存储值；TabShape 仍与该**有效**位置合成；清位后
     * 形状才跟存储位置。 */
    {
        XMainWindow* mw = XMainWindow_create(NULL, 0);
        XDockWidget* d1;
        XDockWidget* d2;
        XTabBar* bar;
        XQ_REQUIRE(mw != NULL);
        XWidget_resize((XWidget*)mw, 600, 450);
        d1 = XDockWidget_create("d1", NULL, 0);
        d2 = XDockWidget_create("d2", NULL, 0);
        XQ_REQUIRE(d1 != NULL && d2 != NULL);
        XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                                  (XWidget*)d1);
        XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                                  (XWidget*)d2);
        XMainWindow_tabifyDockWidget(mw, d1, d2);
        bar = xmwTestFindTabBar((XWidget*)mw);
        XQ_CHECK_PTR(bar);
        XMainWindow_setDockOptions(mw, withVertical);
        if (bar) {
            XQ_EQ_I64(XTabBar_shape(bar), 2); /* Left + VerticalTabs = West */
            XMainWindow_setTabPosition(mw, (int)XDockWidgetArea_Left,
                                       0 /* North */);
            /* 有效位置仍是 West ⇒ 形状不变；getter 已记 North。 */
            XQ_EQ_I64(XTabBar_shape(bar), 2);
            XQ_EQ_I64(XMainWindow_tabPosition(
                          mw, (int)XDockWidgetArea_Left), 0);
            /* Triangular 与**有效**位置合成：Triangular + West ⇒ 6。 */
            XMainWindow_setTabShape(mw, 1);
            XQ_EQ_I64(XTabBar_shape(bar), 6);
            XMainWindow_setTabShape(mw, 0);
            /* 清位后才按存储位置 North(0) 解析。 */
            XMainWindow_setDockOptions(mw, 0);
            XQ_EQ_I64(XTabBar_shape(bar), 0);
            /* 再置位：自定义存储位置（North）同样被 vertical[] 覆盖。 */
            XMainWindow_setDockOptions(mw, withVertical);
            XQ_EQ_I64(XTabBar_shape(bar), 2);
        }
        XClassDelete((XClass*)mw);
    }
}
#endif /* XTABBAR_ON */
#endif /* XDOCKWIDGET_ON */

/* ==================== ⑥ iconSize 的 QSize 语义 ========================= */

XQ_TEST(XMainWindow, iconSizeQSizeSemantics)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XSize s;
    int metric = 24;
    XQ_REQUIRE(mw != NULL);

    /* 缺省取样式度量 PM_ToolBarIconSize（对标 QMainWindowPrivate::init，
     * qmainwindow.cpp:123-125；公共风格 24，qcommonstyle.cpp:4797-4802）。
     * 2026-11-22 由固定 16 迁移（旧期望 16 与 Qt 不符）。 */
#if XSTYLE_ON
    metric = XStyle_pixelMetric_base(XWidget_style((XWidget*)mw),
                                     XStylePM_ToolBarIconSize, NULL);
    if (metric <= 0) metric = 24;
#endif
    s = XMainWindow_iconSize_2(mw);
    XQ_EQ_I64(s.width, metric);
    XQ_EQ_I64(s.height, metric);
    XQ_EQ_I64(XMainWindow_iconSize(mw), metric);

    /* QSize 非方边可表达（旧签名只有单 int）。 */
    XSize_init(&s, 24, 18);
    XMainWindow_setIconSize_2(mw, s);
    s = XMainWindow_iconSize_2(mw);
    XQ_EQ_I64(s.width, 24);
    XQ_EQ_I64(s.height, 18);
    /* 兼容方边视图取宽度（Qt 无 int 版，二维用 iconSize_2）。 */
    XQ_EQ_I64(XMainWindow_iconSize(mw), 24);

    /* 同值幂等。非法尺寸**回退样式缺省**（Qt qmainwindow.cpp:413-417：
     * `if (!sz.isValid()) … PM_ToolBarIconSize …`；2026-11-22 由「忽略」
     * 迁移——Qt 对无效 QSize 不是 no-op）。 */
    XMainWindow_setIconSize_2(mw, s);
    s = XMainWindow_iconSize_2(mw);
    XQ_EQ_I64(s.width, 24);
    XQ_EQ_I64(s.height, 18);
    /* 0×0 合法（QSize::isValid 是 >=0，qsize.h:127-128）：原样采纳 +
     * explicit 置位（2026-12-10 订正：旧断言按「0 轴回退样式度量」
     * 锁定，与 Qt 不符——Qt 对 {0,10} 采纳且 explicitIconSize=true）。 */
    XSize_init(&s, 0, 10);
    XMainWindow_setIconSize_2(mw, s);
    s = XMainWindow_iconSize_2(mw);
    XQ_EQ_I64(s.width, 0);
    XQ_EQ_I64(s.height, 10);
    XQ_CHECK(mw->m_explicitIconSize);
    /* 负轴仍无效 ⇒ 回退样式缺省并按**入参**清显式位
     * （qmainwindow.cpp:413-417/:422）。 */
    XSize_init(&s, -1, 10);
    XMainWindow_setIconSize_2(mw, s);
    s = XMainWindow_iconSize_2(mw);
    XQ_EQ_I64(s.width, metric);
    XQ_EQ_I64(s.height, metric);
    XQ_CHECK(!mw->m_explicitIconSize);
    XSize_init(&s, 20, 20);
    XMainWindow_setIconSize_2(mw, s);
    XQ_CHECK(mw->m_explicitIconSize);

    /* 旧方边 setter 仍工作（宽=高）。 */
    XMainWindow_setIconSize(mw, 20);
    s = XMainWindow_iconSize_2(mw);
    XQ_EQ_I64(s.width, 20);
    XQ_EQ_I64(s.height, 20);

    /* NULL 防御（无对象可查样式 ⇒ 公共风格缺省 24）。 */
    s = XMainWindow_iconSize_2(NULL);
    XQ_EQ_I64(s.width, 24);
    XQ_EQ_I64(s.height, 24);
    XQ_EQ_I64(XMainWindow_iconSize(NULL), 24);
    XMainWindow_setIconSize_2(NULL, s);

    XClassDelete(mw);
}

/* ==================== ⑥b addToolBar 继承主窗 iconSize（6256/6257） =====
 * Qt QMainWindow::addToolBar 挂载后调 `_q_updateIconSize(d->iconSize)`
 * （qmainwindow.cpp:740），QToolBarPrivate::_q_updateIconSize 只在工具栏
 * 自身 !explicitIconSize 时 setIconSize（qtoolbar.cpp:88-96）；工具栏显式
 * setIconSize 过的尺寸不被主窗覆盖。 */
#if XTOOLBAR_ON
XQ_TEST(XMainWindow, iconSizeInheritanceOnAddToolBar)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XToolBar* inheritBar;
    XToolBar* explicitBar;
    XSize s;
    int w = 0;
    int h = 0;
    int metric = 24;
    XQ_REQUIRE(mw != NULL);

#if XSTYLE_ON
    metric = XStyle_pixelMetric_base(XWidget_style((XWidget*)mw),
                                     XStylePM_ToolBarIconSize, NULL);
    if (metric <= 0) metric = 24;
#endif

    /* 主窗先设尺寸，再挂一条未显式设置的工具栏 ⇒ 挂载即继承。 */
    XSize_init(&s, 40, 36);
    XMainWindow_setIconSize_2(mw, s);
    inheritBar = XToolBar_create(NULL, 0);
    XQ_REQUIRE(inheritBar != NULL);
    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Top,
                           (XWidget*)inheritBar);
    XToolBar_iconSize_2(inheritBar, &w, &h);
    XQ_EQ_I64(w, 40);
    XQ_EQ_I64(h, 36);
    XQ_CHECK(!inheritBar->m_explicitIconSize);

    /* 主窗后续变化 → 未显式工具栏跟随（Qt 的 iconSizeChanged 连接）。 */
    XSize_init(&s, 48, 32);
    XMainWindow_setIconSize_2(mw, s);
    XToolBar_iconSize_2(inheritBar, &w, &h);
    XQ_EQ_I64(w, 48);
    XQ_EQ_I64(h, 32);

    /* 工具栏显式 setIconSize 后挂载：不被主窗覆盖。 */
    explicitBar = XToolBar_create(NULL, 0);
    XQ_REQUIRE(explicitBar != NULL);
    XToolBar_setIconSize_2(explicitBar, 16, 12);
    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Top,
                           (XWidget*)explicitBar);
    XToolBar_iconSize_2(explicitBar, &w, &h);
    XQ_EQ_I64(w, 16);
    XQ_EQ_I64(h, 12);
    XQ_CHECK(explicitBar->m_explicitIconSize);
    XSize_init(&s, 56, 40);
    XMainWindow_setIconSize_2(mw, s);
    XToolBar_iconSize_2(explicitBar, &w, &h);
    XQ_EQ_I64(w, 16); /* 显式位保护 */
    XQ_EQ_I64(h, 12);

    /* 主窗 0×0 合法（QSize::isValid 是 >=0）：原样采纳 + explicit 置位，
     * 并沿 iconSizeChanged 下发——继承者跟到 {0,0}；显式工具栏不动
     * （2026-12-10 订正：旧断言按「0×0 无效回退样式缺省」锁定，与 Qt
     * 不符；下发路径 = applyParentIconSize，0×0 不再被拦）。 */
    XSize_init(&s, 0, 0);
    XMainWindow_setIconSize_2(mw, s);
    XQ_CHECK(mw->m_explicitIconSize);
    s = XMainWindow_iconSize_2(mw);
    XQ_EQ_I64(s.width, 0);
    XQ_EQ_I64(s.height, 0);
    XToolBar_iconSize_2(inheritBar, &w, &h);
    XQ_EQ_I64(w, 0);
    XQ_EQ_I64(h, 0);
    XQ_CHECK(!inheritBar->m_explicitIconSize);
    XToolBar_iconSize_2(explicitBar, &w, &h);
    XQ_EQ_I64(w, 16);
    XQ_EQ_I64(h, 12);
    /* 负轴仍非法 ⇒ 回退样式缺省并下发给继承者；显式工具栏仍不动
     * （Qt qmainwindow.cpp:413-422）。 */
    XSize_init(&s, -1, -1);
    XMainWindow_setIconSize_2(mw, s);
    XQ_CHECK(!mw->m_explicitIconSize);
    XToolBar_iconSize_2(inheritBar, &w, &h);
    XQ_EQ_I64(w, metric);
    XQ_EQ_I64(h, metric);
    XToolBar_iconSize_2(explicitBar, &w, &h);
    XQ_EQ_I64(w, 16);
    XQ_EQ_I64(h, 12);

    XClassDelete((XClass*)mw); /* 两工具栏随主窗级联释放 */
}

/* ==================== ⑥c setToolButtonStyle 随 addToolBar 生效（6259） ==
 * Qt addToolBar 调 `_q_updateToolButtonStyle(d->toolButtonStyle)`
 * （qmainwindow.cpp:741）且 QToolBarPrivate::_q_updateToolButtonStyle 仅在
 * 工具栏非显式时覆盖（qtoolbar.cpp:98-105）。 */
XQ_TEST(XMainWindow, toolButtonStyleInheritance)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XToolBar* bar;
    XToolBar* explicitBar;
    XQ_REQUIRE(mw != NULL);

    /* 先设主窗风格，再挂工具栏 ⇒ 挂载即跟随。 */
    XMainWindow_setToolButtonStyle(mw, (int)XToolButtonStyle_TextOnly);
    bar = XToolBar_create(NULL, 0);
    XQ_REQUIRE(bar != NULL);
    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Top, (XWidget*)bar);
    XQ_EQ_I64(XToolBar_toolButtonStyle(bar),
              (int)XToolButtonStyle_TextOnly);
    XQ_CHECK(!bar->m_explicitToolButtonStyle);

    /* 主窗运行期改风格 ⇒ 未显式工具栏跟随。 */
    XMainWindow_setToolButtonStyle(mw, (int)XToolButtonStyle_TextBesideIcon);
    XQ_EQ_I64(XToolBar_toolButtonStyle(bar),
              (int)XToolButtonStyle_TextBesideIcon);

    /* 工具栏显式设置风格后不被主窗覆盖。 */
    explicitBar = XToolBar_create(NULL, 0);
    XQ_REQUIRE(explicitBar != NULL);
    XToolBar_setToolButtonStyle(explicitBar, (int)XToolButtonStyle_TextUnderIcon);
    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Top,
                           (XWidget*)explicitBar);
    XQ_EQ_I64(XToolBar_toolButtonStyle(explicitBar),
              (int)XToolButtonStyle_TextUnderIcon);
    XQ_CHECK(explicitBar->m_explicitToolButtonStyle);
    XMainWindow_setToolButtonStyle(mw, (int)XToolButtonStyle_IconOnly);
    XQ_EQ_I64(XToolBar_toolButtonStyle(explicitBar),
              (int)XToolButtonStyle_TextUnderIcon);
    XQ_EQ_I64(XToolBar_toolButtonStyle(bar),
              (int)XToolButtonStyle_IconOnly);

    XClassDelete((XClass*)mw);
}
#endif /* XTOOLBAR_ON */

/* ==================== ⑥d tabPosition 缺省 / setTabPosition 真消费 ======
 * Qt 四区缺省 South（qmainwindowlayout.cpp:2710-2712），公开 getter 对
 * 非法区返回 South（qmainwindow.cpp:999-1003）；setTabPosition 末尾
 * updateTabBarShapes 按 position 重解析已存在页签条形状
 * （qmainwindowlayout.cpp:1803-1857）。 */
XQ_TEST(XMainWindow, tabPositionDefaultsAndApplies)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XQ_REQUIRE(mw != NULL);

    /* 缺省四区全 South(1)。 */
    XQ_EQ_I64(XMainWindow_tabPosition(mw, (int)XDockWidgetArea_Left), 1);
    XQ_EQ_I64(XMainWindow_tabPosition(mw, (int)XDockWidgetArea_Right), 1);
    XQ_EQ_I64(XMainWindow_tabPosition(mw, (int)XDockWidgetArea_Top), 1);
    XQ_EQ_I64(XMainWindow_tabPosition(mw, (int)XDockWidgetArea_Bottom), 1);
    /* 非法区 / NULL self 同口径返回 South。 */
    XQ_EQ_I64(XMainWindow_tabPosition(mw, 0), 1);
    XQ_EQ_I64(XMainWindow_tabPosition(mw, 3), 1);
    XQ_EQ_I64(XMainWindow_tabPosition(NULL, (int)XDockWidgetArea_Left), 1);

    /* 掩码写入逐区生效（左/右不动）。 */
    XMainWindow_setTabPosition(mw,
                               (int)(XDockWidgetArea_Left |
                                     XDockWidgetArea_Bottom),
                               2 /* West */);
    XQ_EQ_I64(XMainWindow_tabPosition(mw, (int)XDockWidgetArea_Left), 2);
    XQ_EQ_I64(XMainWindow_tabPosition(mw, (int)XDockWidgetArea_Bottom), 2);
    XQ_EQ_I64(XMainWindow_tabPosition(mw, (int)XDockWidgetArea_Right), 1);
    XQ_EQ_I64(XMainWindow_tabPosition(mw, (int)XDockWidgetArea_Top), 1);
    XMainWindow_setTabPosition(mw, (int)XDockWidgetArea_Right, 3 /* East */);
    XQ_EQ_I64(XMainWindow_tabPosition(mw, (int)XDockWidgetArea_Right), 3);

#if XTABBAR_ON && XDOCKWIDGET_ON
    /* setTabPosition 真消费：已存在页签条随区位置重解析形状。
     * 组在 Left 区：Rounded + North=0 / South=1 / West=2 / East=3；
     * Triangular + 同位置 = 4..7。 */
    {
        XDockWidget* d1 = XDockWidget_create("d1", NULL, 0);
        XDockWidget* d2 = XDockWidget_create("d2", NULL, 0);
        XTabBar* bar;
        XQ_REQUIRE(d1 != NULL && d2 != NULL);
        XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                                  (XWidget*)d1);
        XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                                  (XWidget*)d2);
        XMainWindow_tabifyDockWidget(mw, d1, d2);
        bar = xmwTestFindTabBar((XWidget*)mw);
        XQ_CHECK_PTR(bar);
        if (bar) {
            /* Left 区当前 West(2)、TabShape 缺省 Rounded ⇒ 2。 */
            XQ_EQ_I64(XTabBar_shape(bar), 2);
            XMainWindow_setTabPosition(mw, (int)XDockWidgetArea_Left,
                                       0 /* North */);
            XQ_EQ_I64(XTabBar_shape(bar), 0);
            XMainWindow_setTabPosition(mw, (int)XDockWidgetArea_Left,
                                       1 /* South */);
            XQ_EQ_I64(XTabBar_shape(bar), 1);
            XMainWindow_setTabPosition(mw, (int)XDockWidgetArea_Left,
                                       3 /* East */);
            XQ_EQ_I64(XTabBar_shape(bar), 3);
            /* TabShape=Triangular 叠加位置：East ⇒ 7。 */
            XMainWindow_setTabShape(mw, 1);
            XQ_EQ_I64(XTabBar_shape(bar), 7);
            XMainWindow_setTabShape(mw, 0);
            XQ_EQ_I64(XTabBar_shape(bar), 3);
            /* 页签条几何落到 East 边：x 在活动面板右半、宽为条厚 24。 */
            {
                XRect br = XWidget_geometry((XWidget*)bar);
                XQ_EQ_I64(br.width, 24);
                XQ_CHECK(br.x > 0);
            }
            /* 其他区的位置变化不影响本组（Right 区掩码单独写入）。 */
            XMainWindow_setTabPosition(mw, (int)XDockWidgetArea_Right,
                                       0 /* North */);
            XQ_EQ_I64(XTabBar_shape(bar), 3);
        }
    }
#endif /* XTABBAR_ON && XDOCKWIDGET_ON */

#if XTABBAR_ON && XDOCKWIDGET_ON
    /* Triangular × 四方位（North/South/West/East）⇒ 4/5/6/7：
     * 至少锁住 setTabShape(1) 后 South 区形状 == 5（625_ 映射口径）。 */
    {
        XMainWindow* mw2 = XMainWindow_create(NULL, 0);
        XDockWidget* a = XDockWidget_create("a", NULL, 0);
        XDockWidget* b = XDockWidget_create("b", NULL, 0);
        XTabBar* bar;
        static const int posToShape[4] = {4, 5, 6, 7};
        int i;
        XQ_REQUIRE(mw2 != NULL && a != NULL && b != NULL);
        XMainWindow_addDockWidget(mw2, (int)XDockWidgetArea_Top,
                                  (XWidget*)a);
        XMainWindow_addDockWidget(mw2, (int)XDockWidgetArea_Top,
                                  (XWidget*)b);
        XMainWindow_tabifyDockWidget(mw2, a, b);
        bar = xmwTestFindTabBar((XWidget*)mw2);
        XQ_CHECK_PTR(bar);
        XMainWindow_setTabShape(mw2, 1);
        for (i = 0; i < 4; ++i) {
            XMainWindow_setTabPosition(mw2, (int)XDockWidgetArea_Top, i);
            XQ_EQ_I64(XTabBar_shape(bar), posToShape[i]);
        }
        XClassDelete((XClass*)mw2);
    }
#endif /* XTABBAR_ON && XDOCKWIDGET_ON */

    XClassDelete((XClass*)mw);
}

#if XTOOLBAR_ON
XQ_TEST(XMainWindow, iconSizePropagatesToToolBars)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XToolBar* bar;
    XSize s;
    int w = 0;
    int h = 0;
    XQ_REQUIRE(mw != NULL);
    bar = XToolBar_create(NULL, 0);
    XQ_REQUIRE(bar != NULL);
    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Top, (XWidget*)bar);
    XSize_init(&s, 32, 24);
    XMainWindow_setIconSize_2(mw, s);
    /* 工具栏侧按宽高两维同步（QSize 口径：非方形不再丢高）。 */
    XToolBar_iconSize_2(bar, &w, &h);
    XQ_EQ_I64(w, 32);
    XQ_EQ_I64(h, 24);
    XQ_EQ_I64(XToolBar_iconSize(bar), 32); /* int 视图取宽 */
    /* 再改一次：两维都跟随（高单独变化也算变化）。 */
    XSize_init(&s, 32, 40);
    XMainWindow_setIconSize_2(mw, s);
    XToolBar_iconSize_2(bar, &w, &h);
    XQ_EQ_I64(w, 32);
    XQ_EQ_I64(h, 40);
    XClassDelete(mw); /* 工具栏随主窗级联释放（登记时已挂父链） */
}
#endif /* XTOOLBAR_ON */

/* ==================== ⑦ addToolBarBreak 缺省区域 ====================== */

XQ_TEST(XMainWindow, addToolBarBreakDefaultArea)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XWidget* tb1;
    XWidget* tb2;
    XQ_REQUIRE(mw != NULL);
    tb1 = XWidget_create(NULL, 0);
    tb2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(tb1 != NULL && tb2 != NULL);

    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Top, tb1);
    /* Qt 缺省实参 area=TopToolBarArea（qmainwindow.h:114）。 */
    XMainWindow_addToolBarBreak_2(mw);
    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Top, tb2);

    /* 断行落在 tb1 之后、tb2 之前：toolBarBreak(tb2)=true、tb1=false。 */
    XQ_CHECK(XMainWindow_toolBarBreak(mw, tb2));
    XQ_CHECK(!XMainWindow_toolBarBreak(mw, tb1));

    /* 显式 area 版本与缺省版等价（新窗口同构）。 */
    {
        XMainWindow* mw2 = XMainWindow_create(NULL, 0);
        XWidget* a = XWidget_create(NULL, 0);
        XWidget* b = XWidget_create(NULL, 0);
        XQ_REQUIRE(mw2 != NULL && a != NULL && b != NULL);
        XMainWindow_addToolBar(mw2, (int)XDockWidgetArea_Top, a);
        XMainWindow_addToolBarBreak(mw2, (int)XDockWidgetArea_Top);
        XMainWindow_addToolBar(mw2, (int)XDockWidgetArea_Top, b);
        XQ_CHECK(XMainWindow_toolBarBreak(mw2, b));
        XClassDelete((XClass*)mw2);
    }

    XClassDelete((XClass*)mw);
}

/* ==================== ⑦b 顶部工具栏并排 + 断行分行几何 =================
 * [工具栏断行 2026-12-03] 对齐 Qt 6.8 的 QToolBarAreaLayoutLine 语义：
 * 同一区域内无断行的工具栏**并排在同一行**（行高=行内 sizeHint 高最大
 * 值），addToolBarBreak/insertToolBarBreak 让其后的工具栏**另起一行**，
 * removeToolBarBreak 把行并回去。Qt 源码依据（qtoolbararealayout.cpp）：
 * - QToolBarAreaLayoutLine::sizeHint :70-100（行内主轴取 sizeHint 累加、
 *   交叉轴取条目 sizeHint 高最大值）；
 * - QToolBarAreaLayout::apply :842-895（条目左缘 = 行左缘 + 行内累计宽，
 *   条目纵向取整行高）；
 * - QToolBarAreaLayoutInfo::insertToolBarBreak :309-335（断行把行一分为
 *   二，其后条目从新行开始）、removeToolBarBreak :337-356（并回上一行）、
 *   addToolBarBreak 追加空行 :812-815（空行 skip :152-160 不占高）；
 * - QToolBarAreaLayout::toolBarBreak :905-921（查询 = 行号>0 且行首）。
 * 旧口径「每个顶部工具栏各占一行、断行不改变几何」在 ①/②/③ 的首批
 * 断言下必红（A/B 取证见施工返回）。 */

/** @brief 测试用顶部工具栏：确定 sizeHint（w,h）的裸 XWidget。
 *  @details addToolBar 接受任意 XWidget（非 XToolBar 不参与图标尺寸/
 *           按钮风格继承，主窗口布局只读 sizeHint），裸控件尺寸不被
 *           工具栏内部布局重算，几何可精确断言。 */
static XWidget* xmwTestSizedBar(int w, int h)
{
    XWidget* bar = XWidget_create(NULL, 0);
    XSize hint;
    if (!bar) return NULL;
    XSize_init(&hint, w, h);
    XWidget_setSizeHint(bar, &hint);
    return bar;
}

XQ_TEST(XMainWindow, toolBarLinesSideBySideAndBreaksSplitRows)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XWidget* tb1;
    XWidget* tb2;
    XWidget* tb3;
    XRect g1;
    XRect g2;
    XRect g3;

    XQ_REQUIRE(mw != NULL);
    XWidget_resize((XWidget*)mw, 600, 450);
    tb1 = xmwTestSizedBar(120, 32);
    tb2 = xmwTestSizedBar(140, 36);
    tb3 = xmwTestSizedBar(160, 40);
    XQ_REQUIRE(tb1 != NULL && tb2 != NULL && tb3 != NULL);

    /* ① 两个无断行顶部工具栏：同一行（y 相同）、x 递增且首尾相接；
     *    行高 = 行内最大 sizeHint 高（36），不是各自 hint。旧「每个工具
     *    栏各占一行」口径下 tb2.y > tb1.y，本组断言即翻转锁。 */
    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Top, tb1);
    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Top, tb2);
    g1 = XWidget_geometry(tb1);
    g2 = XWidget_geometry(tb2);
    XQ_EQ_I64(g1.y, g2.y);
    XQ_CHECK(g2.x > g1.x);
    XQ_EQ_I64(g2.x, g1.x + g1.width);
    XQ_EQ_I64(g1.width, 120);
    XQ_EQ_I64(g2.width, 140);
    XQ_EQ_I64(g1.height, 36);
    XQ_EQ_I64(g2.height, 36);

    /* ② addToolBarBreak 后新增的第三个工具栏另起一行：y 大于前两者、
     *    x 回到行首。toolBarBreak 查询语义不变（tb3=true、tb2=false）。 */
    XMainWindow_addToolBarBreak(mw, (int)XDockWidgetArea_Top);
    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Top, tb3);
    g1 = XWidget_geometry(tb1);
    g2 = XWidget_geometry(tb2);
    g3 = XWidget_geometry(tb3);
    XQ_CHECK(g3.y > g2.y);
    XQ_EQ_I64(g3.y, g1.y + g1.height);
    XQ_EQ_I64(g3.x, g1.x);
    XQ_EQ_I64(g3.width, 160);
    XQ_EQ_I64(g3.height, 40);
    XQ_CHECK(XMainWindow_toolBarBreak(mw, tb3));
    XQ_CHECK(!XMainWindow_toolBarBreak(mw, tb2));

    /* ③ 先移除 ② 的断行（三工具栏回到单行），再 insertToolBarBreak(tb2)：
     *    tb2 另起一行（y 变大、x 回行首），tb3 跟随其后并排（与 tb2 同
     *    y、x 紧接 tb2 右缘）；removeToolBarBreak(tb2)：并回上一行（y 恢
     *    复与 tb1 相同、x 紧接 tb1 右缘）。 */
    XMainWindow_removeToolBarBreak(mw, tb3);
    g1 = XWidget_geometry(tb1);
    g2 = XWidget_geometry(tb2);
    g3 = XWidget_geometry(tb3);
    XQ_EQ_I64(g2.y, g1.y); /* 断行移除 ⇒ 三工具栏单行并排 */
    XQ_EQ_I64(g3.y, g1.y);

    XMainWindow_insertToolBarBreak(mw, tb2);
    XQ_CHECK(XMainWindow_toolBarBreak(mw, tb2));
    g1 = XWidget_geometry(tb1);
    g2 = XWidget_geometry(tb2);
    g3 = XWidget_geometry(tb3);
    XQ_CHECK(g2.y > g1.y);
    XQ_EQ_I64(g2.x, g1.x);
    XQ_EQ_I64(g3.y, g2.y);
    XQ_EQ_I64(g3.x, g2.x + g2.width);

    XMainWindow_removeToolBarBreak(mw, tb2);
    XQ_CHECK(!XMainWindow_toolBarBreak(mw, tb2));
    g1 = XWidget_geometry(tb1);
    g2 = XWidget_geometry(tb2);
    XQ_EQ_I64(g2.y, g1.y);
    XQ_EQ_I64(g2.x, g1.x + g1.width);

    /* ④ 连续 addToolBarBreak 等效一个断行（Qt 末行已空不再追加空行、
     *    空行不占高）：只推进一行。 */
    {
        XMainWindow* mw2 = XMainWindow_create(NULL, 0);
        XWidget* a = xmwTestSizedBar(100, 30);
        XWidget* b = xmwTestSizedBar(100, 30);
        XRect ga;
        XRect gb;
        XQ_REQUIRE(mw2 != NULL && a != NULL && b != NULL);
        XWidget_resize((XWidget*)mw2, 600, 450);
        XMainWindow_addToolBar(mw2, (int)XDockWidgetArea_Top, a);
        XMainWindow_addToolBarBreak(mw2, (int)XDockWidgetArea_Top);
        XMainWindow_addToolBarBreak(mw2, (int)XDockWidgetArea_Top);
        XMainWindow_addToolBar(mw2, (int)XDockWidgetArea_Top, b);
        ga = XWidget_geometry(a);
        gb = XWidget_geometry(b);
        XQ_EQ_I64(gb.y, ga.y + ga.height); /* 只多一行，不多出空行 */
        XQ_EQ_I64(gb.x, ga.x);
        XClassDelete((XClass*)mw2);
    }

    /* ⑤ 行宽溢出换行（本库对 Qt「同行压缩/末项拉伸」的简化，见
     *    XMainWindow.c 的 xmw_toolBarRowAt 头注）：600 宽窗内两条 400 宽
     *    工具栏 ⇒ 第二条另起一行、x 回行首；单条 400 不被压窄。 */
    {
        XMainWindow* mw3 = XMainWindow_create(NULL, 0);
        XWidget* big1 = xmwTestSizedBar(400, 30);
        XWidget* big2 = xmwTestSizedBar(400, 30);
        XRect a;
        XRect b;
        XQ_REQUIRE(mw3 != NULL && big1 != NULL && big2 != NULL);
        XWidget_resize((XWidget*)mw3, 600, 450);
        XMainWindow_addToolBar(mw3, (int)XDockWidgetArea_Top, big1);
        XMainWindow_addToolBar(mw3, (int)XDockWidgetArea_Top, big2);
        a = XWidget_geometry(big1);
        b = XWidget_geometry(big2);
        XQ_EQ_I64(a.width, 400); /* 未超可用宽：保持 sizeHint 宽 */
        XQ_CHECK(b.y > a.y);     /* 溢出 ⇒ 换行 */
        XQ_EQ_I64(b.x, a.x);
        XClassDelete((XClass*)mw3);
    }

    XClassDelete((XClass*)mw);
}

/* ==================== ⑧ createPopupMenu 无可填充项返回 NULL =============
 * Qt 6.8 原文 qmainwindow.cpp:1453-1496：menu 以 nullptr 起步，
 * dock/toolbar 皆空则直接返回 nullptr（不建空菜单）；dock 非空时
 * 在其动作后 addSeparator（:1478），再追加 toolbar 动作。本机 Qt
 * 6.8.0 offscreen 探针四例实测：empty=nullptr / toolbar=1 action /
 * dock=2 actions(dock+separator) / dock+tb=3 actions(中间 separator)。 */
#if XMENU_ON
XQ_TEST(XMainWindow, createPopupMenuNullWhenEmpty)
{
    XMainWindow* mw;
    XMenu* popup;

    /* NULL self 恒返回 NULL（边界）。 */
    XQ_CHECK(XMainWindow_createPopupMenu(NULL) == NULL);

    /* 空主窗（无工具栏/无停靠面板）⇒ 返回 NULL，不建空菜单。 */
    mw = XMainWindow_create(NULL, 0);
    XQ_REQUIRE(mw != NULL);
    popup = XMainWindow_createPopupMenu(mw);
    XQ_CHECK(popup == NULL);
    if (popup) XClassDelete((XClass*)popup);
    XClassDelete((XClass*)mw);
}

XQ_TEST(XMainWindow, createPopupMenuContentAndSeparator)
{
    XMainWindow* mw;
    XMenu* popup;
    XDockWidget* dock;
    const XVector* acts;

#if XDOCKWIDGET_ON
    /* 仅停靠面板：dock toggleViewAction + 分隔条（共 2 项，Qt :1478）。 */
    mw = XMainWindow_create(NULL, 0);
    XQ_REQUIRE(mw != NULL);
    dock = XDockWidget_create("dock", NULL, 0);
    XQ_REQUIRE(dock != NULL);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)dock);
    popup = XMainWindow_createPopupMenu(mw);
    XQ_REQUIRE(popup != NULL);
    acts = XMenu_actions(popup);
    XQ_CHECK(acts != NULL);
    if (acts) {
        XQ_EQ_I64(XVector_size_base((const XContainer*)acts), 2);
        /* 第 0 项非分隔条（dock toggleViewAction），第 1 项为分隔条。 */
        if (XVector_size_base((const XContainer*)acts) >= 2) {
            XAction* a0 = XVector_At_Base(acts, 0, XAction*);
            XAction* a1 = XVector_At_Base(acts, 1, XAction*);
            XQ_CHECK(a0 != NULL && !XAction_isSeparator(a0));
            XQ_CHECK(a1 != NULL && XAction_isSeparator(a1));
        }
    }
    XClassDelete((XClass*)popup);
    XClassDelete((XClass*)mw); /* dock 随父链级联释放。 */
#endif /* XDOCKWIDGET_ON */

#if XTOOLBAR_ON
    /* 仅工具栏：1 个 toolbar toggleViewAction，无分隔条。 */
    {
        XMainWindow* mw2 = XMainWindow_create(NULL, 0);
        XToolBar* bar;
        XQ_REQUIRE(mw2 != NULL);
        bar = XToolBar_create(NULL, 0);
        XQ_REQUIRE(bar != NULL);
        XMainWindow_addToolBar(mw2, (int)XDockWidgetArea_Top, (XWidget*)bar);
        popup = XMainWindow_createPopupMenu(mw2);
        XQ_REQUIRE(popup != NULL);
        acts = XMenu_actions(popup);
        XQ_CHECK(acts != NULL);
        if (acts) {
            XQ_EQ_I64(XVector_size_base((const XContainer*)acts), 1);
        }
        XClassDelete((XClass*)popup);
        XClassDelete((XClass*)mw2);
    }
#endif /* XTOOLBAR_ON */

#if XDOCKWIDGET_ON && XTOOLBAR_ON
    /* 停靠面板 + 工具栏：dock 动作 → 分隔条 → toolbar 动作（3 项，
       分隔条在中间，对齐 qmainwindow.cpp:1478）。 */
    {
        XMainWindow* mw3 = XMainWindow_create(NULL, 0);
        XDockWidget* d3;
        XToolBar* t3;
        XQ_REQUIRE(mw3 != NULL);
        d3 = XDockWidget_create("dock", NULL, 0);
        t3 = XToolBar_create(NULL, 0);
        XQ_REQUIRE(d3 != NULL && t3 != NULL);
        XMainWindow_addDockWidget(mw3, (int)XDockWidgetArea_Left, (XWidget*)d3);
        XMainWindow_addToolBar(mw3, (int)XDockWidgetArea_Top, (XWidget*)t3);
        popup = XMainWindow_createPopupMenu(mw3);
        XQ_REQUIRE(popup != NULL);
        acts = XMenu_actions(popup);
        XQ_CHECK(acts != NULL);
        if (acts) {
            XQ_EQ_I64(XVector_size_base((const XContainer*)acts), 3);
            if (XVector_size_base((const XContainer*)acts) >= 3) {
                XAction* b0 = XVector_At_Base(acts, 0, XAction*);
                XAction* b1 = XVector_At_Base(acts, 1, XAction*);
                XAction* b2 = XVector_At_Base(acts, 2, XAction*);
                XQ_CHECK(b0 && !XAction_isSeparator(b0));
                XQ_CHECK(b1 && XAction_isSeparator(b1));
                XQ_CHECK(b2 && !XAction_isSeparator(b2));
            }
        }
        XClassDelete((XClass*)popup);
        XClassDelete((XClass*)mw3);
    }
#endif /* XDOCKWIDGET_ON && XTOOLBAR_ON */
}

/* 浮动面板不进弹出菜单（2026-12-10 lane MAINWIN-MDI-MENU）：
 * Qt QMainWindow::createPopupMenu 以 findChildren<QDockWidget*> 后按
 * `d->layout->layoutState.dockAreaLayout.indexOf(dockWidget).isEmpty()`
 * 过滤——setFloating(true) 的面板已不在停靠布局 ⇒ 不挂 toggleViewAction
 * （qmainwindow.cpp:1453-1496）。X 旧实现遍历 m_docks 时不看浮动态
 * ⇒ 浮动面板的 toggleViewAction 也被填入。
 * 〔有界差异〕Qt 的菜单存在性按 findChildren 的子控件数判定（浮动的
 * 子件仍在计数内，全浮动时返回「仅分隔条」的菜单）；X 以 m_docks 登记集
 * + 父链为模型（浮出即脱离主窗父链）⇒ 全浮动时返回 NULL，与本仓库
 * 「无可填充项 ⇒ NULL」的既有契约一致。 */
#if XDOCKWIDGET_ON
XQ_TEST(XMainWindow, createPopupMenuSkipsFloatingDocks)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget* docked;
    XDockWidget* floating;
    XMenu* popup;
    const XVector* acts;

    XQ_REQUIRE(mw != NULL);
    docked = XDockWidget_create("docked", NULL, 0);
    floating = XDockWidget_create("floating", NULL, 0);
    XQ_REQUIRE(docked != NULL && floating != NULL);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)docked);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)floating);
    XDockWidget_setFloating(floating, true);
    XQ_CHECK(XDockWidget_isFloating(floating));

    /* 填充：停靠面板 toggleViewAction + 分隔条 = 2（浮动面板跳过）。
     * 旧实现把浮动面板也挂上 ⇒ 3 项，本断言即杀死旧行为。 */
    popup = XMainWindow_createPopupMenu(mw);
    XQ_REQUIRE(popup != NULL);
    acts = XMenu_actions(popup);
    XQ_REQUIRE(acts != NULL);
    XQ_EQ_I64(XVector_size_base((const XContainer*)acts), 2);
    if (XVector_size_base((const XContainer*)acts) >= 2) {
        XAction* a0 = XVector_At_Base(acts, 0, XAction*);
        XAction* a1 = XVector_At_Base(acts, 1, XAction*);
        XQ_CHECK(a0 == XDockWidget_toggleViewAction(docked));
        XQ_CHECK(a1 != NULL && XAction_isSeparator(a1));
    }
    XClassDelete((XClass*)popup);

    /* 仅剩浮动面板：无可填充项 ⇒ NULL（旧实现返回非空菜单）。 */
    XDockWidget_setFloating(docked, true);
    XQ_CHECK(XDockWidget_isFloating(docked));
    popup = XMainWindow_createPopupMenu(mw);
    XQ_CHECK(popup == NULL);
    if (popup) XClassDelete((XClass*)popup);

    /* 清理：浮动态归位后再销毁（与既有浮动用例的清理序一致）。 */
    XDockWidget_setFloating(floating, false);
    XDockWidget_setFloating(docked, false);
    XClassDelete((XClass*)docked);
    XClassDelete((XClass*)floating);
    XClassDelete((XClass*)mw);
}
#endif /* XDOCKWIDGET_ON */
#endif /* XMENU_ON */

/* ==================== ⑨ createPopupMenu 虚槽（2026-11-21 开放） ========== */

#if XMENU_ON
/* 派生主窗口：重载 createPopupMenu 虚槽（对标 Qt `virtual QMenu
 * *createPopupMenu()`，qmainwindow.h:153）。〔2026-11-21 开放〕此前该入口
 * 是普通函数、不在虚表 ⇒ 派生主窗口无法自定义右键菜单（矩阵 §2「能力面
 * 缺口」）。 */
XCLASS_DEFINE_BEGING(XQPopupMainWindow)
XCLASS_DEFINE_EXTEND_END(XQPopupMainWindow, XMainWindow)

typedef struct XQPopupMainWindow
{
    XMainWindow m_base;
} XQPopupMainWindow;

/** @brief 派生实现被调次数（证明分派真的落到派生实现）。 */
static int g_xqPopupCalls;
/** @brief 派生实现是否回落父类口径（true ⇒ 走 XClass_Parent）。 */
static bool g_xqPopupFallback;

static XMenu* xqPopupMainWindow_createPopupMenu(XMainWindow* self)
{
    ++g_xqPopupCalls;
    if (g_xqPopupFallback) {
        /* 父类回落：XClass_Parent 查**基类虚表槽**（不经对象虚表）。 */
        return XClass_Parent(XMainWindow, EXMainWindow_CreatePopupMenu,
                             XMenu* (*)(XMainWindow*))(self);
    }
    /* 自定义弹出菜单（Qt 同款：重实现并返回新建菜单，所有权转交调用方）。
     * 这里不挂父控件 ⇒ 所有权完全归调用方，测试显式释放。 */
    return XMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, "xq-popup");
}

static void xqPopupMainWindow_deinit(XQPopupMainWindow* self)
{
    if (!self) return;
    XClass_Parent(XMainWindow, EXClass_Deinit,
                  void (*)(XMainWindow*))(&self->m_base);
}

/* 命名必须与 XClassSetVtable(XQPopupMainWindow) 展开的符号逐字一致。 */
static XVtable* XQPopupMainWindow_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQPopupMainWindow)
    XVTABLE_INHERIT_XCLASS(XMainWindow);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xqPopupMainWindow_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXMainWindow_CreatePopupMenu,
                             xqPopupMainWindow_createPopupMenu);
    return XVTABLE_DEFAULT;
}

static void xqPopupMainWindow_init(XQPopupMainWindow* self)
{
    if (!self) return;
    XMainWindow_init(&self->m_base, NULL, 0);
    XClassSetVtable(self, XQPopupMainWindow);
}

/**
 * @brief      createPopupMenu 是**虚槽**（派生主窗口可覆写）且缺省口径不变。
 * @details    对标 Qt `virtual QMenu *createPopupMenu()`（qmainwindow.h:153）：
 *             - 基类缺省：按「停靠面板 toggleViewAction → 分隔条 → 工具栏
 *               toggleViewAction」填充；无可填充项时返回 NULL（对齐 Qt 的
 *               nullptr，qmainwindow.cpp:1453-1496）；
 *             - 派生覆写后经 `XMainWindow_createPopupMenu` 分派**生效**
 *               （返回值与副作用可观测）。
 * @note       〔2026-11-21 开放〕本用例锁住「槽已注册 + 覆写生效 +
 *               父类回落可用 + 缺省不变」四件事。
 */
XQ_TEST(XMainWindow, createPopupMenuIsVirtual)
{
    XMainWindow* base = XMainWindow_create(NULL, 0);
    XQPopupMainWindow derived;
    XMenu* popup;
    XQ_REQUIRE(base != NULL);

    /* ① 槽已注册（能力面：派生可覆写）。 */
    XQ_CHECK(XClassGetVirtualFunc(base, EXMainWindow_CreatePopupMenu,
                                  XMenu*) != NULL);
    /* ② 基类缺省口径不变：空主窗 ⇒ NULL（Qt 同款 nullptr）。 */
    XQ_CHECK(XMainWindow_createPopupMenu(base) == NULL);

    /* ③ 派生覆写经公开入口分派生效：返回自己的菜单 + 计数递增。 */
    xqPopupMainWindow_init(&derived);
#if XTOOLBAR_ON
    /* 挂一条工具栏：基类缺省实现会为它挂 toggleViewAction ⇒ 与派生
     * 自定义菜单（0 动作）可区分，用于验证父类回落真的落到基类实现。 */
    {
        XToolBar* bar = XToolBar_create(NULL, 0);
        XQ_REQUIRE(bar != NULL);
        XMainWindow_addToolBar(&derived.m_base, (int)XDockWidgetArea_Top,
                                (XWidget*)bar);
    }
#endif /* XTOOLBAR_ON */
    g_xqPopupCalls = 0;
    g_xqPopupFallback = false;
    popup = XMainWindow_createPopupMenu(&derived.m_base);
    XQ_CHECK(popup != NULL);
    XQ_EQ_I64(g_xqPopupCalls, 1);
    if (popup) {
        /* 自定义菜单没有动作 ⇒ 与基类「挂 toggleViewAction」的菜单可区分。 */
        const XVector* acts = XMenu_actions(popup);
        XQ_CHECK(acts != NULL);
        if (acts) XQ_EQ_I64(XVector_size_base((const XContainer*)acts), 0);
        XClassDelete((XClass*)popup);
    }

    /* ④ 父类回落可用：派生槽内 XClass_Parent 回到基类实现
     *    （有工具栏 ⇒ 基类返回非 NULL 的 toggleViewAction 菜单）。 */
    g_xqPopupFallback = true;
    popup = XMainWindow_createPopupMenu(&derived.m_base);
    XQ_EQ_I64(g_xqPopupCalls, 2);
#if XTOOLBAR_ON
    XQ_CHECK(popup != NULL);
    if (popup) {
        const XVector* acts = XMenu_actions(popup);
        XQ_CHECK(acts != NULL);
        if (acts) XQ_EQ_I64(XVector_size_base((const XContainer*)acts), 1);
        XClassDelete((XClass*)popup);
    }
#else
    /* 无工具栏模块 ⇒ 基类缺省无可填充项，返回 NULL（Qt 同款 nullptr）。 */
    XQ_CHECK(popup == NULL);
    if (popup) XClassDelete((XClass*)popup);
#endif /* XTOOLBAR_ON */
    XClassDeinit((XClass*)&derived);

    XClassDelete((XClass*)base);
}
#endif /* XMENU_ON */

/* ==================== ⑦ GAP-08 isSeparator：页签化区返回空 + 嵌套分隔
 *                        条可命中（2026-11-24 布局内核翻转） ============ */
/*
 * 行为翻转前的口径（README 坑点条目 8 记录的旧差距）：isSeparator 只报
 * 四条区根边界带（列/行边界 ±2px），页签化区边界带照报、嵌套分隔条不
 * 存在。翻转后：
 *   ① 页签化区返回空——tabify 后区根唯一参与叶为组叶，该区边界带不报
 *     （Qt 口径：页签化面板间无独立可拖尺寸语义）；
 *   ② 嵌套分隔条可命中——内核树嵌套 CELL 兄弟间 sep 间隙精确矩形命中
 *     （任一侧组叶 ⇒ 跳过；区根 sep=0 恒不产生）。
 * 白盒说明见文件头 include 处注释（splitDockWidget 真二分属 GAP-09，
 * 本用例以内核 xdl_split 驱动同一树编辑）。
 */
#if XDOCKWIDGET_ON
XQ_TEST(XMainWindow, isSeparatorTabbedAreaEmptyNestedSeparatorHit)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget* d1;
    XDockWidget* d2;
    XDockWidget* d3;
    XDockWidget* d4;
    XPoint probe;
    XRect sepRect;
    XRect g1;
    XRect g4;
    XRect g3;
    int rowBandY;
    int gapX;
    int midY = 200; /* 竖向中区任意一行（列带/分隔矩形的 y 取样点）。 */
    XQ_REQUIRE(mw != NULL);
    /* 固定 600x450：左列宽/右列宽 160、Top/Bottom 行高 100（缺省口径）。
     * 探点一律由实时几何推导（不硬编码原点，CSD 让位/平台差异自动适配）。 */
    XWidget_resize((XWidget*)mw, 600, 450);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    d3 = XDockWidget_create("d3", NULL, 0);
    d4 = XDockWidget_create("d4", NULL, 0);
    XQ_REQUIRE(d1 != NULL && d2 != NULL && d3 != NULL && d4 != NULL);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Bottom, (XWidget*)d2);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Bottom, (XWidget*)d3);
    /* Bottom 行顶边界 = 中央/底行分隔带中心（带 = 该 y±2）。 */
    g3 = XWidget_geometry((XWidget*)d3);
    rowBandY = g3.y;
    XQ_REQUIRE(rowBandY > 0);

    /* ① 平铺基线（与 apitest containers D 段探点同口径）：Bottom 行边界
     *    带与左列边界带（x = 列宽 160±2）命中，中央不命中。 */
    XPoint_init(&probe, 300, rowBandY);
    XQ_CHECK(XMainWindow_isSeparator(mw, &probe));
    XPoint_init(&probe, 160, midY);
    XQ_CHECK(XMainWindow_isSeparator(mw, &probe));
    XPoint_init(&probe, 300, midY);
    XQ_CHECK(!XMainWindow_isSeparator(mw, &probe));

    /* ② 页签化区返回空：tabify(d2,d3) ⇒ Bottom 区根唯一参与叶为组叶 ⇒
     *    原边界带（行高仍保留 100）不再命中；左区普通叶边界带不受影响。 */
    XMainWindow_tabifyDockWidget(mw, d2, d3);
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, d2) != NULL);
    XPoint_init(&probe, 300, rowBandY);
    XQ_CHECK(!XMainWindow_isSeparator(mw, &probe));
    XPoint_init(&probe, 160, midY);
    XQ_CHECK(XMainWindow_isSeparator(mw, &probe));

    /* ③ 嵌套分隔条可命中：内核 xdl_split 在 Left 列（纵排 CELL）内横切
     *    （Qt::Horizontal）⇒ 包成新 CELL（children=[d1,d4]，sep=4）。
     *    fit 真二分扣 sep：两叶各 (列宽-4)/2=78，间隙恰 4。 */
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)d4);
    XQ_REQUIRE(mw->m_dockTree != NULL);
    /* baseSize=-1：d4 已登记、无中间扰动布局 ⇒ 兜底读树矩形（与扰动
     * 场景的预捕获口径等价，见 xdl_split 契约）。 */
    XQ_CHECK(xdl_split(mw->m_dockTree, d1, d4, 1 /* Qt::Horizontal */, -1));
    XMainWindow_updateDockLayout(mw); /* 触发 fit（含登记对账）。 */
    g1 = XWidget_geometry((XWidget*)d1);
    g4 = XWidget_geometry((XWidget*)d4);
    gapX = g1.x + g1.width;
    XQ_EQ_I64(g1.width, 78);
    XQ_EQ_I64(g4.width, 78);
    XQ_EQ_I64(g4.x - gapX, 4); /* 兄弟间分隔条缺省厚度（XDL_SEP_DEFAULT）。 */
    /* 分隔矩形中心命中（x=gapX+2 ∈ [gapX,gapX+4)），内核出参矩形=两叶
     * 间隙（x=gapX、宽=4）。 */
    XPoint_init(&probe, gapX + 2, midY);
    XQ_CHECK(XMainWindow_isSeparator(mw, &probe));
    sepRect = xdl_separatorRectAt(mw->m_dockTree, gapX + 2, midY);
    XQ_CHECK(!XRect_isNull(&sepRect));
    XQ_EQ_I64(sepRect.x, gapX);
    XQ_EQ_I64(sepRect.width, 4);
    /* 两叶内部不命中。 */
    XPoint_init(&probe, g1.x + g1.width / 2, midY);
    XQ_CHECK(!XMainWindow_isSeparator(mw, &probe));
    XPoint_init(&probe, g4.x + g4.width / 2, midY);
    XQ_CHECK(!XMainWindow_isSeparator(mw, &probe));
    /* 区根边界带在嵌套后照常（Left 区根含普通参与块）；页签化 Bottom
     * 边界带仍返回空。 */
    XPoint_init(&probe, 160, midY);
    XQ_CHECK(XMainWindow_isSeparator(mw, &probe));
    XPoint_init(&probe, 300, rowBandY);
    XQ_CHECK(!XMainWindow_isSeparator(mw, &probe));

    XClassDelete((XClass*)d1);
    XClassDelete((XClass*)d2);
    XClassDelete((XClass*)d3);
    XClassDelete((XClass*)d4);
    XClassDelete((XClass*)mw);
}
#endif /* XDOCKWIDGET_ON */

/* ==================== ⑧ GAP-09 splitDockWidget 真二分 + 可拖分隔条 ====== */
/*
 * 验收口径（2026-11-24 设计第二步）：
 *   A. after 在标签组**不再退化 tabify**——整组作块切分，dock 不入组、
 *     原组保持，切分落在 after 所在区内部（根兄弟 sep=0：二分扣 0）；
 *   B. 异向切分包成嵌套 CELL，兄弟间生成 sep=4 可拖分隔条——「两块矩形
 *     + 其间分隔条矩形 == 原块」（并集含 sep 条，非裸并集）、两槽位和
 *     == 原块尺寸 − sep、isSeparator 命中分隔条中心；
 *   E. 同向切分插兄弟叶（嵌套格内，任意相对位置之一）；
 *   C. 拖动分隔条（合成鼠标 press/move/release）——两块尺寸变化且和
 *     不变，release 后 move 不再改尺寸；
 *   D. 区根边界带拖动——写四区厚度（m_leftDockWidth 通道）。
 * 未登记 dock 走「先 addDockWidget 再挪入」路径：原块 fit 尺寸 S 在该
 * 中间重排**之前**预捕获（扰动会把树矩形重写成插入后的均分值，事后读
 * 不再等于原块尺寸——二分会退化成 S/2 假二分）。
 */

/** @brief 合成鼠标事件注入（XTabBarAlignTest tb_mouseButton 同款路径）。 */
static void xmwTestMouse(XWidget* target, XEventType type,
                         XMouseButton button, int x, int y)
{
    XMouseEvent me;
    XPoint pos;
    if (!target) return;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, type, button, XKeyboardModifier_NoModifier, pos);
    XObject_event_base((XObject*)target, (XEvent*)&me);
}

/** @brief 读面板的跨向覆盖槽位（m_docks/m_dockHeights 平行登记按下标）。 */
static int xmwTestSlotOf(XMainWindow* mw, XDockWidget* d)
{
    int64_t i;
    int64_t n;
    if (!mw || !mw->m_docks || !d) return -1;
    n = XVector_size_base((const XContainer*)mw->m_docks);
    for (i = 0; i < n; ++i) {
        if (XVector_At_Base(mw->m_docks, i, XDockWidget*) == d) {
            if (!mw->m_dockHeights) return 0;
            return XVector_At_Base(mw->m_dockHeights, i, int);
        }
    }
    return -1;
}

#if XDOCKWIDGET_ON
XQ_TEST(XMainWindow, splitDockWidgetTrueBisection)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget *d1, *d2, *d3, *d4, *d5, *d6;
    XRect g1, g3, g4, g5, g6, sepRect, preD1;
    XPoint probe;
    int rowBandY;
    int midY = 200;
    int gapX;
    XQ_REQUIRE(mw != NULL);
    XWidget_resize((XWidget*)mw, 600, 450);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    d3 = XDockWidget_create("d3", NULL, 0);
    d4 = XDockWidget_create("d4", NULL, 0);
    d5 = XDockWidget_create("d5", NULL, 0);
    d6 = XDockWidget_create("d6", NULL, 0);
    XQ_REQUIRE(d1 && d2 && d3 && d4 && d5 && d6);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Bottom, (XWidget*)d2);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Bottom, (XWidget*)d3);
    g3 = XWidget_geometry((XWidget*)d3);
    rowBandY = g3.y;
    XQ_REQUIRE(rowBandY > 0);

    /* ---- A. after 在标签组：second 进组当新页签（2026-12 按 Qt 订正） ---- */
    /* Qt 文档 Note 原句（qmainwindow.cpp:1082-1084）："if first is
     * currently in a tabbed docked area, second will be added as a new
     * tab, not as a neighbor of first"；qdockarealayout.cpp:3245-3257
     * splitDockWidget 的 info=path 容器即页签组 ⇒ split 发生在组内。
     * 旧实现「整组作块、d4 落组旁 300/300 二分」锁的是旧（错）行为，
     * 已按 Qt 订正为本段。 */
    XMainWindow_tabifyDockWidget(mw, d2, d3);
    g3 = XWidget_geometry((XWidget*)d3); /* 活动页签矩形 = 组块矩形 */
    XMainWindow_splitDockWidget(mw, d2, d4, 1 /* Horizontal */);
    /* d4 进组：与 d2/d3 同组页签；d2 的组保持。 */
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, d4) != NULL);
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, d2) != NULL);
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)d4),
              (int)XDockWidgetArea_Bottom);
    /* 组块不再二分：d4 为进组后的活动页签，矩形 == 组块矩形。 */
    g4 = XWidget_geometry((XWidget*)d4);
    XQ_EQ_I64(g4.x, g3.x);
    XQ_EQ_I64(g4.y, g3.y);
    XQ_EQ_I64(g4.width, g3.width);
    XQ_EQ_I64(g4.height, g3.height);

    /* ---- B. 异向切分包成嵌套 CELL：真二分扣 sep=4 ---- */
    preD1 = XWidget_geometry((XWidget*)d1);
    XMainWindow_splitDockWidget(mw, d1, d5, 1 /* Horizontal */);
    g1 = XWidget_geometry((XWidget*)d1);
    g5 = XWidget_geometry((XWidget*)d5);
    gapX = g1.x + g1.width;
    XQ_EQ_I64(g1.width, 78);
    XQ_EQ_I64(g5.width, 78);
    XQ_EQ_I64(g5.x, gapX + 4);
    XQ_EQ_I64(g1.y, preD1.y);
    XQ_EQ_I64(g1.height, preD1.height);
    XQ_EQ_I64(g5.y, preD1.y);
    XQ_EQ_I64(g5.height, preD1.height);
    /* 并集含 sep 条 == 原块（左缘/顶/底对齐 + 右缘含 sep 闭合）。 */
    XQ_EQ_I64(g1.x, preD1.x);
    sepRect = xdl_separatorRectAt(mw->m_dockTree, gapX + 2, midY);
    XQ_CHECK(!XRect_isNull(&sepRect));
    XQ_EQ_I64(sepRect.x, gapX);
    XQ_EQ_I64(sepRect.width, 4);
    XQ_EQ_I64(sepRect.y, preD1.y);
    XQ_EQ_I64(sepRect.height, preD1.height);
    /* 两槽位和 == 原块尺寸 − sep。 */
    XQ_EQ_I64(xmwTestSlotOf(mw, d1) + xmwTestSlotOf(mw, d5),
              preD1.width - 4);
    /* isSeparator 命中分隔条中心。 */
    XPoint_init(&probe, gapX + 2, midY);
    XQ_CHECK(XMainWindow_isSeparator(mw, &probe));

    /* ---- E. 同向切分插兄弟叶（嵌套格内，任意相对位置） ---- */
    XMainWindow_splitDockWidget(mw, d1, d6, 1 /* Horizontal */);
    g1 = XWidget_geometry((XWidget*)d1);
    g6 = XWidget_geometry((XWidget*)d6);
    g5 = XWidget_geometry((XWidget*)d5);
    /* S=d1 旧宽 78 ⇒ d1=37 / d6=37（扣 sep 4）；d5 槽位 78 保持。 */
    XQ_EQ_I64(g1.width, 37);
    XQ_EQ_I64(g6.x, g1.x + g1.width + 4);
    XQ_EQ_I64(g6.width, 37);
    XQ_EQ_I64(g5.x, g6.x + g6.width + 4);
    XQ_EQ_I64(g1.width + g6.width + g5.width + 8, preD1.width);
    XQ_EQ_I64(g5.width, 78);

    /* ---- C. 拖动分隔条：两块尺寸变化且和不变 ---- */
    xmwTestMouse((XWidget*)mw, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                 XMouseButton_LeftButton, 80, midY); /* d6|d5 分隔条中心 */
    xmwTestMouse((XWidget*)mw, XEVENT_TYPE_MOUSE_MOVE,
                 XMouseButton_LeftButton, 100, midY); /* delta=+20 */
    g6 = XWidget_geometry((XWidget*)d6);
    g5 = XWidget_geometry((XWidget*)d5);
    XQ_EQ_I64(g6.width, 57); /* 37+20 */
    XQ_EQ_I64(g5.width, 58); /* 78−20 */
    XQ_EQ_I64(g5.x, g6.x + g6.width + 4);
    xmwTestMouse((XWidget*)mw, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                 XMouseButton_LeftButton, 100, midY);
    /* release 后 move 不再改尺寸（会话已收口）。 */
    xmwTestMouse((XWidget*)mw, XEVENT_TYPE_MOUSE_MOVE,
                 XMouseButton_LeftButton, 160, midY);
    g6 = XWidget_geometry((XWidget*)d6);
    XQ_EQ_I64(g6.width, 57);
    /* 新分隔条中心仍命中。 */
    XPoint_init(&probe, g6.x + g6.width + 2, midY);
    XQ_CHECK(XMainWindow_isSeparator(mw, &probe));

    /* ---- D. 区根边界带拖动：写四区厚度 ---- */
    xmwTestMouse((XWidget*)mw, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                 XMouseButton_LeftButton, 160, midY); /* 左列边界带 */
    xmwTestMouse((XWidget*)mw, XEVENT_TYPE_MOUSE_MOVE,
                 XMouseButton_LeftButton, 220, midY); /* delta=+60 */
    xmwTestMouse((XWidget*)mw, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                 XMouseButton_LeftButton, 220, midY);
    XQ_EQ_I64((int)mw->m_leftDockWidth, 220);
    XPoint_init(&probe, 220, midY);
    XQ_CHECK(XMainWindow_isSeparator(mw, &probe));
    XPoint_init(&probe, 160, midY);
    XQ_CHECK(!XMainWindow_isSeparator(mw, &probe));

    XClassDelete((XClass*)d1);
    XClassDelete((XClass*)d2);
    XClassDelete((XClass*)d3);
    XClassDelete((XClass*)d4);
    XClassDelete((XClass*)d5);
    XClassDelete((XClass*)d6);
    XClassDelete((XClass*)mw);
}
#endif /* XDOCKWIDGET_ON */

/* ==================== ⑨ GAP-10 saveState v4 + restoreDockWidget 表项
 *                        恢复（2026-11-24） ==================== */
/*
 * 验收口径：saveState 扩展 placeholder/topLevelRect/hidden，
 * restoreDockWidget 往返恢复几何与可见性。
 *   ① saveStateV4RoundTripGeometryVisibility：split（嵌套 CELL）+
 *     tabify（组）+ hide + float 四态并存 → saveState（v4 头 + n 段 +
 *     侧表落笔）→ 状态扰动（停靠/浮出/显示/入区）→ restoreState →
 *     逐面板 rect/显隐/浮动/组/树形状往返相等。
 *   ② restoreDockWidgetPlaceholderRestore：saveState → removeDockWidget
 *     （表项保留——评审点①修订版）→ restoreDockWidget=true 且区域/
 *     隐藏态/浮动几何还原。
 */
#if XDOCKWIDGET_ON
XQ_TEST(XMainWindow, saveStateV4RoundTripGeometryVisibility)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget *d1, *d2, *d3, *d4, *d5, *d6;
    XString* state;
    XRect g1pre, g4pre, g3pre, g6pre;
    XRect g1, g3, g4;
    XDockAreaItem* shapeChild;
    XQ_REQUIRE(mw != NULL);
    XWidget_resize((XWidget*)mw, 600, 450);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    d3 = XDockWidget_create("d3", NULL, 0);
    d4 = XDockWidget_create("d4", NULL, 0);
    d5 = XDockWidget_create("d5", NULL, 0);
    d6 = XDockWidget_create("d6", NULL, 0);
    XQ_REQUIRE(d1 && d2 && d3 && d4 && d5 && d6);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Bottom, (XWidget*)d2);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Bottom, (XWidget*)d3);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)d4);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Top, (XWidget*)d5);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Top, (XWidget*)d6);
    /* 四态并存：split（左列嵌套 CELL）+ tabify（底行组）+ hide（d5）+
     * float（d6）。 */
    XMainWindow_splitDockWidget(mw, d1, d4, 1 /* Horizontal */);
    XMainWindow_tabifyDockWidget(mw, d2, d3);
    XWidget_hide((XWidget*)d5);
    XDockWidget_setFloating(d6, true);
    g1pre = XWidget_geometry((XWidget*)d1);
    g4pre = XWidget_geometry((XWidget*)d4);
    g3pre = XWidget_geometry((XWidget*)d3);
    g6pre = XWidget_geometry((XWidget*)d6);
    XQ_REQUIRE(g4pre.width == 78 && g1pre.width == 78); /* 真二分在位 */

    state = XMainWindow_saveState(mw, 42);
    XQ_REQUIRE(state != NULL);
    XQ_CHECK(xmwTestContains(state, "XMWSTATE:4;42;"));

    /* 扰动到**不同**状态（证明 restore 真还原而非巧合）。 */
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Right, (XWidget*)d1);
    XDockWidget_setFloating(d3, true); /* d3 浮出 ⇒ 组散、d2 显示 */
    XWidget_show((XWidget*)d5);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Top, (XWidget*)d6);

    XQ_CHECK(XMainWindow_restoreState(mw, state, 42));
    /* 浮动往返：d6 浮动态 + 几何（topLevelRect 经面板自带 undocked 系
     * 还原）。 */
    XQ_CHECK(XDockWidget_isFloating(d6));
    g1 = XWidget_geometry((XWidget*)d6);
    XQ_EQ_I64(g1.x, g6pre.x);
    XQ_EQ_I64(g1.y, g6pre.y);
    XQ_EQ_I64(g1.width, g6pre.width);
    XQ_EQ_I64(g1.height, g6pre.height);
    /* 隐藏往返：d5 回到隐藏（visible 位）且区域保持 Top。 */
    XQ_CHECK(XWidget_isHidden((XWidget*)d5));
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)d5),
              (int)XDockWidgetArea_Top);
    /* 组往返：d2 回到隐藏非活动成员、d3 回到可见活动成员、编组在。 */
    XQ_CHECK(XWidget_isHidden((XWidget*)d2));
    XQ_CHECK(!XWidget_isHidden((XWidget*)d3));
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, d2) != NULL);
    g3 = XWidget_geometry((XWidget*)d3);
    XQ_EQ_I64(g3.x, g3pre.x);
    XQ_EQ_I64(g3.width, g3pre.width);
    /* 嵌套 CELL 往返：d1/d4 回到真二分几何（78/4/78）。 */
    XQ_CHECK(!XDockWidget_isFloating(d1));
    g1 = XWidget_geometry((XWidget*)d1);
    g4 = XWidget_geometry((XWidget*)d4);
    XQ_EQ_I64(g1.x, g1pre.x);
    XQ_EQ_I64(g1.width, g1pre.width);
    XQ_EQ_I64(g4.x, g4pre.x);
    XQ_EQ_I64(g4.width, g4pre.width);
    XQ_EQ_I64(g4.x, g1.x + g1.width + 4);
    /* 树形状往返：左区根首子为嵌套格且双子（n 段重建证据）。 */
    XQ_REQUIRE(mw->m_dockTree != NULL && mw->m_dockTree->m_areas[0] != NULL);
    shapeChild =
        XVector_At_Base(mw->m_dockTree->m_areas[0]->m_children, 0,
                        XDockAreaItem*);
    XQ_CHECK(shapeChild != NULL &&
             shapeChild->m_type == XDockAreaItemType_Cell);
    if (shapeChild && shapeChild->m_children)
        XQ_EQ_I64(XVector_size_base((const XContainer*)shapeChild->m_children),
                  2);

    /* 浮动面板归位后再清理（与 XDockWidgetAlignTest 的 float→dock→delete
     * 同款清理序；浮动态原生窗资源不走停靠析构路径）。 */
    XDockWidget_setFloating(d6, false);

    if (state) XClassDelete((XClass*)state);
    XClassDelete((XClass*)d1);
    XClassDelete((XClass*)d2);
    XClassDelete((XClass*)d3);
    XClassDelete((XClass*)d4);
    XClassDelete((XClass*)d5);
    XClassDelete((XClass*)d6);
    XClassDelete((XClass*)mw);
}

XQ_TEST(XMainWindow, restoreDockWidgetPlaceholderRestore)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget *d1, *d2, *d3;
    XRect g3pre, g3;
    XQ_REQUIRE(mw != NULL);
    XWidget_resize((XWidget*)mw, 600, 450);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    d3 = XDockWidget_create("d3", NULL, 0);
    XQ_REQUIRE(d1 && d2 && d3);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Right, (XWidget*)d2);
    XWidget_hide((XWidget*)d2); /* 保存时隐藏态（visible=0 落表） */
    /* 浮动几何态：d3 停靠后浮出（undocked 系记录 → v4 四元组落盘）。 */
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Bottom, (XWidget*)d3);
    XDockWidget_setFloating(d3, true);
    g3pre = XWidget_geometry((XWidget*)d3);

    {
        XString* snap = XMainWindow_saveState(mw, 9);
        XQ_CHECK(snap != NULL); /* 侧表落笔 */
        if (snap) XClassDelete((XClass*)snap);
    }
    /* 摘登记（对象归调用方、不销毁——表项保留，评审点①修订版）。 */
    XMainWindow_removeDockWidget(mw, (XWidget*)d1);
    XMainWindow_removeDockWidget(mw, (XWidget*)d2);
    XMainWindow_removeDockWidget(mw, (XWidget*)d3);
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)d1), 0);
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)d2), 0);
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)d3), 0);

    /* placeholder 恢复：可见面板按表项区域回位。 */
    XQ_CHECK(XMainWindow_restoreDockWidget(mw, d1));
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)d1),
              (int)XDockWidgetArea_Left);
    XQ_CHECK(!XWidget_isHidden((XWidget*)d1));
    /* 隐藏面板按表项回位且保持隐藏（显隐还原）。 */
    XQ_CHECK(XMainWindow_restoreDockWidget(mw, d2));
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)d2),
              (int)XDockWidgetArea_Right);
    XQ_CHECK(XWidget_isHidden((XWidget*)d2));
    /* 浮动面板按表项回浮且几何还原（topLevelRect）。 */
    XQ_CHECK(XMainWindow_restoreDockWidget(mw, d3));
    XQ_CHECK(XDockWidget_isFloating(d3));
    g3 = XWidget_geometry((XWidget*)d3);
    XQ_EQ_I64(g3.x, g3pre.x);
    XQ_EQ_I64(g3.y, g3pre.y);
    XQ_EQ_I64(g3.width, g3pre.width);
    XQ_EQ_I64(g3.height, g3pre.height);

    /* 浮动面板归位后再清理（同上）。 */
    XDockWidget_setFloating(d3, false);

    XClassDelete((XClass*)d1);
    XClassDelete((XClass*)d2);
    XClassDelete((XClass*)d3);
    XClassDelete((XClass*)mw);
}

/* ==================== ⑨ dockOptions 落点消费（Qt gapIndex 口径，
 *    [dock-options 2026-11-28]） ==================== */
/*
 * 锁（Qt 6.8.3 qdockarealayout.cpp dockPosHelper :651-751 /
 * QDockAreaLayout::gapIndex :2473-2521 / insertGap :1153-1290 的 X 等价）：
 *   A. 嵌套关（缺省）：占领区命中项上 1/2=前插兄弟、下 1/2=后插兄弟、
 *      排列向中带（1/6..5/6）=页签化（AllowTabbedDocks 缺省开）、中央区
 *      （无占领根/无条带）=无落点（Qt：路径空 ⇒ 保持浮动）——旧「整停靠
 *      区三分分区 + 中央带必页签化」口径废除；
 *   B. 嵌套开（setDockNestingEnabled）：十字 1/3 分区生效——纵排列（左
 *      列）命中项中带的左半=跨向包格（Horizontal 新 CELL、新面板在左）、
 *      右半=跨向包格（右）；落位后命中项叶进入嵌套 CELL（树形锁）；
 *   C. ForceTabbedDocks：嵌套强制关（Qt :2485-2486）且任意点位皆页签化
 *      （Qt dockPosHelper :656-657 ForceTabs 短路）；
 *   D. AnimatedDocks 真消费：落位提交轮武装动画——让位邻板有在途条目
 *      （Qt QWidgetAnimator::animate 口径：目标=新布局矩形、本帧未推进
 *      ⇒ 当前几何仍是旧位）、刚回嫁的拖动面板豁免（Qt 对它播浮窗飞入，
 *      qmainwindowlayout.cpp:2621-2624）；setAnimated(false) 后同一落位
 *      直贴（无条目、几何即终态）。
 * 探点一律由面板实时几何推导（同 ⑥ 用例口径，CSD 让位自动适配）。
 */

/** @brief 宿主局部坐标 → 全局落点（拖放链入参口径）。 */
static XPoint xmwTestDropPoint(XMainWindow* mw, int lx, int ly)
{
    XPoint zero;
    XPoint org;
    XPoint gp;
    XPoint_init(&zero, 0, 0);
    org = XWidget_mapToGlobal((XWidget*)mw, &zero);
    XPoint_init(&gp, org.x + lx, org.y + ly);
    return gp;
}

/* ==================== ⑨-前 dockPosHelper 边界口径锁（Qt 6.8.3，
 *    [dock-options 2026-11-29]） ==================== */
/*
 * Qt qdockarealayout.cpp dockPosHelper :651-751 逐分支等价（这里只测
 * 内核函数，绕开 hover 的图层几何，专锁非整除尺寸的边界）：
 *   - ForceTabs ⇒ 任意点 DockCount(4)；
 *   - 嵌套中央矩形 = QRect(w/6, h/6, 2*w/3, 2*h/3).contains(pos)，
 *     右下点含端点 ⇒ 上界（开区间）= w/6 + 2*w/3（不是 ceil 域的
 *     w - w/6）；取 w=100,h=101 ⇒ x 上界 82、y 上界 83；x=83 已
 *     越界 ⇒ 落右边带（RightDock=1）；旧乘法式会把它仍算作中央(4)。
 *   - 嵌套边带 = 整除比较 x<w/3 / x>2*w/3 / y<h/3 / y>2*h/3；
 *     取 w=100 ⇒ 左界 x=32（在左）、x=33（不在左）；旧式 x*3<w
 *     把 x=33 也算左 ⇒ 偏一格。
 *   - 非嵌套 = 仅排列向中点二分 x<w/2 / y<h/2（整数除法）。
 */
XQ_TEST(XMainWindow, dockPosHelperBoundaryMatchesQt68)
{
    XRect r;
    XRect_init(&r, 10, 20, 100, 101); /* 非 3/6 整除，专测边界。 */

    /* ForceTabs 短路：任意点皆页签化。 */
    XQ_EQ_I64(xdl_dockPosHelper(&r, 10, 20, XDL_HORIZONTAL, true,
                                XDL_TABMODE_FORCE_TABS), 4);
    XQ_EQ_I64(xdl_dockPosHelper(&r, 109, 120, XDL_VERTICAL, false,
                                XDL_TABMODE_FORCE_TABS), 4);

    /* 嵌套中央：左上边界含(52,36)；x=92=w/6+2w/3 越右界 ⇒ Right(1)。 */
    XQ_EQ_I64(xdl_dockPosHelper(&r, 10 + 100 / 6, 20 + 101 / 6,
                                XDL_HORIZONTAL, true, XdlTabMode_AllowTabs), 4);
    XQ_EQ_I64(xdl_dockPosHelper(&r, 10 + 100 / 6 + (2 * 100) / 3,
                                20 + 101 / 3,
                                XDL_HORIZONTAL, true, XdlTabMode_AllowTabs), 1);
    /* y 越下界 ⇒ Bottom(3)（x 仍在中带列）。 */
    XQ_EQ_I64(xdl_dockPosHelper(&r, 10 + 50, 20 + 101 / 6 + (2 * 101) / 3,
                                XDL_HORIZONTAL, true, XdlTabMode_AllowTabs), 3);

    /* 嵌套左/右 1/3：x=32(=w/3-1)→Left(0)、x=33(=w/3)→中带列。 */
    XQ_EQ_I64(xdl_dockPosHelper(&r, 10 + 32, 20 + 5,
                                XDL_HORIZONTAL, true, XdlTabMode_NoTabs), 0);
    XQ_EQ_I64(xdl_dockPosHelper(&r, 10 + 33, 20 + 5,
                                XDL_HORIZONTAL, true, XdlTabMode_NoTabs), 2);
    /* 非嵌套 H：中点二分 x<w/2。 */
    XQ_EQ_I64(xdl_dockPosHelper(&r, 10 + 49, 20 + 5,
                                XDL_HORIZONTAL, false, XdlTabMode_NoTabs), 0);
    XQ_EQ_I64(xdl_dockPosHelper(&r, 10 + 50, 20 + 5,
                                XDL_HORIZONTAL, false, XdlTabMode_NoTabs), 1);
    /* 非嵌套 V：中点二分 y<h/2 严格小于（h=101 ⇒ h/2=50 ⇒ y=49 在
     * 上、y=50 即落下方），与 Qt `y < h/2` 逐值同。 */
    XQ_EQ_I64(xdl_dockPosHelper(&r, 10 + 5, 20 + 49,
                                XDL_VERTICAL, false, XdlTabMode_NoTabs), 2);
    XQ_EQ_I64(xdl_dockPosHelper(&r, 10 + 5, 20 + 50,
                                XDL_VERTICAL, false, XdlTabMode_NoTabs), 3);
}

XQ_TEST(XMainWindow, dropPlanNestingOffSiblingAndNoCenterDrop)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget *d1, *d2;
    XRect g1;
    XPoint gp;
    XQ_REQUIRE(mw != NULL);
    XWidget_resize((XWidget*)mw, 600, 450);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    XQ_REQUIRE(d1 && d2);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d1);
    g1 = XWidget_geometry((XWidget*)d1);
    XQ_REQUIRE(g1.width > 40 && g1.height > 60);
    /* 嵌套关（缺省 dockOptions=AnimatedDocks|AllowTabbedDocks）。 */
    XQ_CHECK(!XMainWindow_isDockNestingEnabled(mw));

    /* 上半（y 中点二分）：前插兄弟 → 区域码仍 Left（Qt :746-748
     * `y < h/2 → TopDock` + gapIndex `<< item_index` 同向分支）。 */
    gp = xmwTestDropPoint(mw, g1.x + g1.width / 2, g1.y + 8);
    XQ_EQ_I64(XMainWindow_hoverDrop(mw, (XWidget*)d2, &gp),
              (int)XDockWidgetArea_Left);
    /* 下半：后插兄弟 → Left（Qt :748-749）。 */
    gp = xmwTestDropPoint(mw, g1.x + g1.width / 2,
                          g1.y + g1.height - 8);
    XQ_EQ_I64(XMainWindow_hoverDrop(mw, (XWidget*)d2, &gp),
              (int)XDockWidgetArea_Left);
    /* 排列向中带（1/6..5/6，Qt :701-702）：页签化 → All。 */
    gp = xmwTestDropPoint(mw, g1.x + g1.width / 2,
                          g1.y + g1.height / 2);
    XQ_EQ_I64(XMainWindow_hoverDrop(mw, (XWidget*)d2, &gp),
              (int)XDockWidgetArea_All);
    /* 中央区（中央控件上方，无占领根命中、无条带命中）：无落点——
     * Qt 同（QDockAreaLayout::gapIndex 两轮都不命中 ⇒ 空路径 ⇒ hover
     * 清路径保持浮动，qdockarealayout.cpp:2491-2520）。 */
    gp = xmwTestDropPoint(mw, 300, 260);
    XQ_EQ_I64(XMainWindow_hoverDrop(mw, (XWidget*)d2, &gp),
              (int)XDockWidgetArea_NoDockWidgetArea);
    /* 嵌套关 ⇒ 跨向包格不可达：左列内任意点位只产 Top/Bottom 兄弟或
     * 页签化（x 判定不参与——Qt 非嵌套 V 分支只看 y）。 */
    gp = xmwTestDropPoint(mw, g1.x + 4, g1.y + 8);
    XQ_EQ_I64(XMainWindow_hoverDrop(mw, (XWidget*)d2, &gp),
              (int)XDockWidgetArea_Left);

    XClassDelete((XClass*)d2);
    XClassDelete((XClass*)d1);
    XClassDelete((XClass*)mw);
}

XQ_TEST(XMainWindow, dropNestingOnCrossWrapLands)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget *d1, *d2;
    XRect g1;
    XRect g2;
    XRect g1b;
    XPoint gp;
    XDockAreaItem* leaf;
    XDockAreaItem* parent;
    int idx = -1;
    XQ_REQUIRE(mw != NULL);
    XWidget_resize((XWidget*)mw, 600, 450);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    XQ_REQUIRE(d1 && d2);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d1);
    /* 关动画：本用例锁落位几何与树形（动画用例见下）。 */
    XMainWindow_setAnimated(mw, false);
    XMainWindow_setDockNestingEnabled(mw, true);
    g1 = XWidget_geometry((XWidget*)d1);
    XQ_REQUIRE(g1.width > 40 && g1.height > 60);
    /* 嵌套开的纵排列（左列）命中项：x 左 1/6 内 + y 中带——中央 2/3×2/3
     * 矩形（Qt :678-680）先判，故跨向左包格点必须 x < w/6（Qt :736-737
     * `x < w/2 → LeftDock` 的边带 + gapIndex `<< item_index << 0` 跨向
     * 分支）⇒ 区域码仍 Left（跨向包格不换区）。 */
    gp = xmwTestDropPoint(mw, g1.x + g1.width / 8,
                          g1.y + g1.height / 2);
    XQ_EQ_I64(XMainWindow_hoverDrop(mw, (XWidget*)d2, &gp),
              (int)XDockWidgetArea_Left);
    /* 落位：d2 占命中项矩形左半（全高），d1 退右半（Qt insertGap 的
     * make-it 分支：新 H 子布局 [gap, 原项]）。 */
    XQ_EQ_I64(XMainWindow_finishDrop(mw, (XWidget*)d2, &gp),
              (int)XDockWidgetArea_Left);
    g2 = XWidget_geometry((XWidget*)d2);
    g1b = XWidget_geometry((XWidget*)d1);
    XQ_EQ_I64(g2.x, g1.x);
    XQ_EQ_I64(g2.y, g1.y);
    XQ_CHECK(g2.width < g1.width);          /* 半宽（自动均分）。 */
    XQ_EQ_I64(g2.height, g1.height);        /* 包格内全高。 */
    XQ_CHECK(g1b.x >= g2.x + g2.width);     /* d1 在 d2 右侧。 */
    XQ_EQ_I64(g1b.height, g1.height);
    /* 树形：d1 的叶已进入嵌套 CELL（不再直挂区根；格向=Horizontal）。 */
    XQ_REQUIRE(mw->m_dockTree != NULL);
    leaf = xdl_findDockPath(mw->m_dockTree, d1, &parent, &idx);
    XQ_REQUIRE(leaf != NULL && parent != NULL);
    XQ_EQ_I64(parent->m_type, (int)XDockAreaItemType_Cell);
    XQ_EQ_I64(parent->m_orient, XDL_HORIZONTAL);
    XQ_CHECK(parent != mw->m_dockTree->m_areas[0]);
    /* 兄弟序：CrossBefore ⇒ d2 叶在前（左）、d1 叶在后。 */
    XQ_EQ_I64(idx, 1);

    XClassDelete((XClass*)d2);
    XClassDelete((XClass*)d1);
    XClassDelete((XClass*)mw);
}

XQ_TEST(XMainWindow, forceTabbedDocksForcesTabAndDisablesNesting)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget *d1, *d2;
    XRect g1;
    XPoint gp;
    const XVector* group;
    XQ_REQUIRE(mw != NULL);
    XWidget_resize((XWidget*)mw, 600, 450);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    XQ_REQUIRE(d1 && d2);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d1);
    XMainWindow_setAnimated(mw, false);
    /* AllowNestedDocks 位保持置位（Qt 的 isDockNestingEnabled 只是位查
     * 询，:890-893；ForceTabs 的嵌套压制发生在**落点路径** :2485-2486
     * ——这正是本用例锁的行为面）。 */
    XMainWindow_setDockOptions(mw,
                               (int)XMainWindowDockOption_AnimatedDocks |
                                   (int)XMainWindowDockOption_AllowTabbedDocks |
                                   (int)XMainWindowDockOption_AllowNestedDocks |
                                   (int)XMainWindowDockOption_ForceTabbedDocks);
    XQ_CHECK(XMainWindow_isDockNestingEnabled(mw));
    g1 = XWidget_geometry((XWidget*)d1);
    /* 上 1/3 点位（嵌套开时本应前插兄弟）：ForceTabs ⇒ 页签化（嵌套
     * 压制的可观测面）。 */
    gp = xmwTestDropPoint(mw, g1.x + g1.width / 2, g1.y + 8);
    XQ_EQ_I64(XMainWindow_hoverDrop(mw, (XWidget*)d2, &gp),
              (int)XDockWidgetArea_All);
    /* 落位=与命中面板编组（Qt 负下标路径：命中项的 tabbed 子布局）。 */
    XQ_EQ_I64(XMainWindow_finishDrop(mw, (XWidget*)d2, &gp),
              (int)XDockWidgetArea_Left);
    group = XMainWindow_tabifiedDockWidgets(mw, d1);
    XQ_CHECK(group != NULL);

    XClassDelete((XClass*)d2);
    XClassDelete((XClass*)d1);
    XClassDelete((XClass*)mw);
}

XQ_TEST(XMainWindow, dropCommitAnimatesOnlyWithAnimatedDocks)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget *d1, *d2, *d3;
    XRect g1pre;
    XRect g1;
    XPoint gp;
    int64_t i;
    int64_t n;
    int d1Entry = 0;
    int d2Entry = 0;
    int d3Entry = 0;
    int staleEntry = 0;
    XmwDockAnim* e1 = NULL;
    XQ_REQUIRE(mw != NULL);
    XWidget_resize((XWidget*)mw, 600, 450);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    d3 = XDockWidget_create("d3", NULL, 0);
    XQ_REQUIRE(d1 && d2 && d3);
    /* AnimatedDocks 缺省开（Qt 缺省 0x05）。 */
    XQ_CHECK(XMainWindow_isAnimated(mw));
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d2);
    g1pre = XWidget_geometry((XWidget*)d1);
    /* 计划落位（嵌套关：d1 上半=前插兄弟）→ 提交轮武装动画。 */
    gp = xmwTestDropPoint(mw, g1pre.x + g1pre.width / 2, g1pre.y + 8);
    XQ_EQ_I64(XMainWindow_finishDrop(mw, (XWidget*)d3, &gp),
              (int)XDockWidgetArea_Left);
    /* 在途条目：让位邻板 d1/d2 各一条（几何被三成员重分）；刚回嫁的
     * d3 豁免（Qt 对它播浮窗飞入，X 直嫁）。同步提交段无定时器推进 ⇒
     * 条目目标=新布局矩形、面板几何仍是旧位（动画未起播）。 */
    XQ_REQUIRE(mw->m_dockAnims != NULL);
    n = XVector_size_base((const XContainer*)mw->m_dockAnims);
    for (i = 0; i < n; ++i) {
        XmwDockAnim* a =
            (XmwDockAnim*)XVector_at_base(mw->m_dockAnims, i);
        if (!a || !a->m_active) continue;
        if (a->m_dock == d1) { ++d1Entry; e1 = a; }
        else if (a->m_dock == d2) ++d2Entry;
        else if (a->m_dock == d3) ++d3Entry;
        else ++staleEntry;
    }
    XQ_EQ_I64(d1Entry, 1);
    XQ_EQ_I64(d2Entry, 1);
    XQ_EQ_I64(d3Entry, 0);
    XQ_EQ_I64(staleEntry, 0);
    XQ_REQUIRE(e1 != NULL);
    g1 = XWidget_geometry((XWidget*)d1);
    XQ_CHECK(e1->m_to.height != g1.height || e1->m_to.y != g1.y);
    XQ_CHECK(XWidget_height((XWidget*)d1) == g1pre.height);

    /* AnimatedDocks 关：同一落位直贴（Qt relayout 的 animate=false 口
     * 径）——无在途条目、邻板几何即终态。 */
    {
        XMainWindow* mw2 = XMainWindow_create(NULL, 0);
        XDockWidget *b1, *b2, *b3;
        XRect pre;
        XRect post;
        XQ_REQUIRE(mw2 != NULL);
        XWidget_resize((XWidget*)mw2, 600, 450);
        XMainWindow_setAnimated(mw2, false);
        b1 = XDockWidget_create("b1", NULL, 0);
        b2 = XDockWidget_create("b2", NULL, 0);
        b3 = XDockWidget_create("b3", NULL, 0);
        XQ_REQUIRE(b1 && b2 && b3);
        XMainWindow_addDockWidget(mw2, (int)XDockWidgetArea_Left,
                                  (XWidget*)b1);
        XMainWindow_addDockWidget(mw2, (int)XDockWidgetArea_Left,
                                  (XWidget*)b2);
        pre = XWidget_geometry((XWidget*)b1);
        gp = xmwTestDropPoint(mw2, pre.x + pre.width / 2, pre.y + 8);
        XQ_EQ_I64(XMainWindow_finishDrop(mw2, (XWidget*)b3, &gp),
                  (int)XDockWidgetArea_Left);
        XQ_CHECK(mw2->m_dockAnims == NULL);
        post = XWidget_geometry((XWidget*)b1);
        XQ_CHECK(post.height != pre.height); /* 直贴：几何已终态。 */
        XClassDelete((XClass*)b3);
        XClassDelete((XClass*)b2);
        XClassDelete((XClass*)b1);
        XClassDelete(mw2);
    }

    XClassDelete((XClass*)d3);
    XClassDelete((XClass*)d2);
    XClassDelete((XClass*)d1);
    XClassDelete((XClass*)mw);
}

/* ==================== ⑨-续 setDockOptions 清 AnimatedDocks 位 ⇒ 落位直贴
 *    （[dock-options 2026-11-28] 位真消费回归锁） ==================== */
/*
 * Qt 口径：拖放落位的 animate 实参 = `dockOptions & AnimatedDocks`
 * （qmainwindowlayout.cpp:3219/2501/2547）。setDockOptions 清掉该位后
 * 同一落位必须直贴——几何当场终态、零在途条目；setDockOptions 再置位
 * 则恢复动画（per-widget InOutQuad 条目）。
 * 本用例专锁**位本身**（而非 setAnimated 快捷入口）的消费：此前动画门
 * 只看 m_dockAnimArm、不看 m_dockOptions 的位，setDockOptions 清位仍会
 * 建条目 ⇒ 与本锁对立的红。这样 §⑨ 的四个 API 全被覆盖。
 */
XQ_TEST(XMainWindow, setDockOptionsClearsAnimatedDocksBitStopsAnim)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget *d1, *d2, *d3;
    XRect pre, post;
    XPoint gp;
    int optsAnimated;
    XQ_REQUIRE(mw != NULL);
    XWidget_resize((XWidget*)mw, 600, 450);
    /* Qt 缺省位集 = AnimatedDocks | AllowTabbedDocks（0x05）。 */
    optsAnimated = (int)(XMainWindowDockOption_AnimatedDocks |
                         XMainWindowDockOption_AllowTabbedDocks);
    XQ_EQ_I64(XMainWindow_dockOptions(mw), optsAnimated);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    d3 = XDockWidget_create("d3", NULL, 0);
    XQ_REQUIRE(d1 && d2 && d3);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)d2);

    /* ① 通过 setDockOptions 清 AnimatedDocks 位（保留 AllowTabbedDocks）：
     *    同一落位（d1 上半前插兄弟）必须直贴——无在途条目、几何即终态。 */
    XMainWindow_setDockOptions(mw,
                               (int)XMainWindowDockOption_AllowTabbedDocks);
    XQ_CHECK(!XMainWindow_isAnimated(mw));
    pre = XWidget_geometry((XWidget*)d1);
    gp = xmwTestDropPoint(mw, pre.x + pre.width / 2, pre.y + 8);
    XQ_EQ_I64(XMainWindow_finishDrop(mw, (XWidget*)d3, &gp),
              (int)XDockWidgetArea_Left);
    XQ_CHECK(mw->m_dockAnims == NULL);          /* 位清 ⇒ 零在途条目。 */
    post = XWidget_geometry((XWidget*)d1);
    XQ_CHECK(post.height != pre.height);        /* 几何当场终态（无插值）。 */

    /* ② 再通过 setDockOptions 置回 AnimatedDocks 位：另一落位应恢复动画
     *    （让位邻板重建在途条目，未推进时几何仍停在旧位）。 */
    XMainWindow_setDockOptions(mw, optsAnimated);
    XQ_CHECK(XMainWindow_isAnimated(mw));
    {
        XDockWidget* d4 = XDockWidget_create("d4", NULL, 0);
        XRect pre2, now2;
        XPoint gp2;
        XQ_REQUIRE(d4 != NULL);
        pre2 = XWidget_geometry((XWidget*)d1);
        gp2 = xmwTestDropPoint(mw, pre2.x + pre2.width / 2,
                               pre2.y + 8);
        XQ_EQ_I64(XMainWindow_finishDrop(mw, (XWidget*)d4, &gp2),
                  (int)XDockWidgetArea_Left);
        XQ_REQUIRE(mw->m_dockAnims != NULL);
        now2 = XWidget_geometry((XWidget*)d1);
        XQ_EQ_I64(now2.height, pre2.height); /* 未推进 ⇒ 仍停旧位（动画接管）。 */
        XClassDelete((XClass*)d4);
    }

    XClassDelete((XClass*)d3);
    XClassDelete((XClass*)d2);
    XClassDelete((XClass*)d1);
    XClassDelete((XClass*)mw);
}
#endif /* XDOCKWIDGET_ON */

/* ==================== ⑪ GroupedDragging 组浮窗容器（SP-08b 2026-12-06）
 * 对标 Qt 6.8 qmainwindowlayout.cpp：
 *   - :172-201 QDockWidgetGroupWindow 文档（组浮窗承载多个 QDockWidget、
 *     组内成员 isFloating()==false、单成员容器只许临时存在）；
 *   - :2784-2802 unplugGroup（整组拔出：createTabbedDockWindow + 组块
 *     矩形平移到全局 + 组员归属随组迁移 + 保留 gap）；
 *   - :2844-2852 unplug 的 "dragging a floating window as it" 分支；
 *   - :701-737 destroyIfSingleItemLeft（最后成员移出：末员按组窗几何
 *     自立为单浮窗 + 组窗自毁）；
 *   - :439-475 destroyOrHideIfEmpty（空容器自毁 / 无可见成员收起）；
 *   - :1644-1668 isAreaAllowed 的组窗分支（单成员组读该成员 allowed、
 *     多成员组任意区）——X 落点经既有三分区计划链 + 组窗 allowed 口径。
 * 验收口径：
 *   A. 整组拖出/放回（真合成鼠标走 XDockWidget 拖链）：拖出后组员归属
 *      容器、isFloating()==false、容器=顶层浮窗；放回后组员回归主窗、
 *      标签组归属与活动标签保留、容器自毁；
 *   B. 最后成员移出（Ctrl 单体拔出=DragScope::Widget 口径）：末员按
 *      容器几何自立浮窗、容器销毁、标签组解散；
 *   C. 组落点 allowedAreas 按 Qt 组窗口径：多成员组落在成员 allowed
 *      禁止的分区仍落位（任意区）；中央带无落点 ⇒ 整组保持浮动；
 *   D. GroupedDragging 选项关：同一手势回落既有单面板浮出（无容器、
 *      组解散、余员恢复）——行为对比锁。
 */

/** @brief 带全局坐标/修饰键的合成鼠标注入（XToolBarDragAlignTest 的
 *         xtbDragPointer 同款路径；全局坐标必须显式给——xdw_pointerGlobal
 *         优先读事件全局位，容器随行阶段局部坐标跨原生窗失效）。 */
static void xmwTestDockPointer(XWidget* w, XEventType type,
                               XMouseButton button,
                               XKeyboardModifier mods, XMouseButton buttons,
                               int globalX, int globalY)
{
    XMouseEvent me;
    XPoint local;
    XPoint global;
    XPoint zero;
    XPoint origin;
    if (!w) return;
    XPoint_init(&zero, 0, 0);
    origin = XWidget_mapToGlobal(w, &zero);
    XPoint_init(&local, globalX - origin.x, globalY - origin.y);
    XPoint_init(&global, globalX, globalY);
    XMouseEvent_init(&me, type, button, mods, local);
    XMouseEvent_setButtons(&me, buttons);
    XMouseEvent_setGlobalPosition(&me, &global);
    (void)XCoreApplication_sendEvent((XObject*)w, (XEvent*)&me);
}

/** @brief 面板标题条按下点全局坐标（标题条 21px 高带内取 (20,10)）。 */
static XPoint xmwTestTitlePress(XWidget* w)
{
    XPoint zero;
    XPoint org;
    XPoint_init(&zero, 0, 0);
    org = XWidget_mapToGlobal(w, &zero);
    XPoint_init(&org, org.x + 20, org.y + 10);
    return org;
}

#if XDOCKWIDGET_ON

/* ---- A. 整组拖出/放回：组员归属与浮动态（A/B 摘组归属的靶用例） ---- */

XQ_TEST(XMainWindow, groupedDraggingUnplugGroupAndPutBack)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget *d1, *d2;
    XWidget* container;
    XPoint press;
    XPoint rel;
    XQ_REQUIRE(mw != NULL);
    XWidget_setGeometry((XWidget*)mw, 0, 0, 600, 450);
    XWidget_show((XWidget*)mw);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    XQ_REQUIRE(d1 && d2);
    /* AnimatedDocks | AllowTabbedDocks | GroupedDragging（0x25）。 */
    XMainWindow_setDockOptions(mw,
        (int)XMainWindowDockOption_AnimatedDocks |
        (int)XMainWindowDockOption_AllowTabbedDocks |
        (int)XMainWindowDockOption_GroupedDragging);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d2);
    XMainWindow_tabifyDockWidget(mw, d1, d2);
    XQ_REQUIRE(XMainWindow_tabifiedDockWidgets(mw, d2) != NULL);
    XQ_EQ_I64(XVector_size_base(
                  (const XContainer*)mw->m_dockFloatGroups), 0);

    /* 拖出：按下活动成员（d2，页签组只显活动标签）标题条 → 越阈值移动
     * （同一移动事件内整组拔出 + 容器随行）。 */
    press = xmwTestTitlePress((XWidget*)d2);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                       XMouseButton_LeftButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x, press.y);
    XThread_msleep(20); /* 拖动跟随 16ms 节流门外（首条移动必达）。 */
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_MOVE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x + 200, press.y);

    /* 拖出后（qmainwindowlayout.cpp:176-177/2784-2802）：组员归属容器、
     * 浮动态归组（isFloating()==false）、容器=顶层浮窗且可见。 */
    XQ_EQ_I64(XVector_size_base(
                  (const XContainer*)mw->m_dockFloatGroups), 1);
    container = XVector_At_Base(mw->m_dockFloatGroups, 0, XWidget*);
    XQ_REQUIRE(container != NULL);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d1) == container);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d2) == container);
    XQ_CHECK(!XDockWidget_isFloating(d1));
    XQ_CHECK(!XDockWidget_isFloating(d2));
    XQ_CHECK(XWidget_isWindow(container));
    XQ_CHECK(XWidget_isVisible(container));

    /* 放回：释放于左区条带（组随行使左区塌缩 → EmptyDropArea 条带落点）
     * → 整组落回原区。 */
    rel = xmwTestDropPoint(mw, 40, 300);
    XThread_msleep(20);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_NoButton, rel.x, rel.y);

    XQ_EQ_I64(XVector_size_base(
                  (const XContainer*)mw->m_dockFloatGroups), 0);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d1) == (XWidget*)mw);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d2) == (XWidget*)mw);
    XQ_CHECK(!XDockWidget_isFloating(d1));
    XQ_CHECK(!XDockWidget_isFloating(d2));
    /* 标签组归属与活动标签保留（Qt 组窗项 plug=页签布局整体回主窗）。 */
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, d2) != NULL);
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)d1),
              (int)XDockWidgetArea_Left);
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)d2),
              (int)XDockWidgetArea_Left);
    XQ_CHECK(XWidget_isVisible((XWidget*)d2)); /* 活动标签可见 */
    XQ_CHECK(XWidget_isHidden((XWidget*)d1));  /* 非活动标签隐藏 */

    XClassDelete((XClass*)d1);
    XClassDelete((XClass*)d2);
    XClassDelete((XClass*)mw);
}

/* ---- B. 最后成员移出：末员自立 + 容器自毁（destroyIfSingleItemLeft） ---- */

XQ_TEST(XMainWindow, groupedDraggingLastMemberExitDestroysContainer)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget *d1, *d2;
    XWidget* container;
    XRect containerRect;
    XPoint press;
    XPoint rel;
    XQ_REQUIRE(mw != NULL);
    XWidget_setGeometry((XWidget*)mw, 0, 0, 600, 450);
    XWidget_show((XWidget*)mw);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    XQ_REQUIRE(d1 && d2);
    XMainWindow_setDockOptions(mw,
        (int)XMainWindowDockOption_AnimatedDocks |
        (int)XMainWindowDockOption_AllowTabbedDocks |
        (int)XMainWindowDockOption_GroupedDragging);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d2);
    XMainWindow_tabifyDockWidget(mw, d1, d2);

    /* 第一段：整组拖出并保持浮动（释放点在主窗外=无落点，Qt plug 失败
     * 分支——组浮窗留在桌面）。 */
    press = xmwTestTitlePress((XWidget*)d2);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                       XMouseButton_LeftButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x, press.y);
    XThread_msleep(20);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_MOVE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x + 200, press.y);
    XQ_EQ_I64(XVector_size_base(
                  (const XContainer*)mw->m_dockFloatGroups), 1);
    container = XVector_At_Base(mw->m_dockFloatGroups, 0, XWidget*);
    XQ_REQUIRE(container != NULL);
    containerRect = XWidget_geometry(container);
    rel = xmwTestDropPoint(mw, 700, 600); /* 窗外 */
    XThread_msleep(20);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_NoButton, rel.x, rel.y);
    XQ_EQ_I64(XVector_size_base(
                  (const XContainer*)mw->m_dockFloatGroups), 1);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d1) == container);

    /* 第二段：Ctrl 拖活动成员 d2=单体拔出（Qt DragScope::Widget 口径）
     * ⇒ d2 自身浮出、容器余 1 成员 → 末员 d1 按容器几何自立浮窗 + 容器
     * 自毁（qmainwindowlayout.cpp:701-737）。 */
    press = xmwTestTitlePress((XWidget*)d2);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                       XMouseButton_LeftButton,
                       XKeyboardModifier_ControlModifier,
                       XMouseButton_LeftButton, press.x, press.y);
    XThread_msleep(20);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_MOVE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x + 200, press.y);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_NoButton, press.x + 200, press.y);

    XQ_EQ_I64(XVector_size_base(
                  (const XContainer*)mw->m_dockFloatGroups), 0);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d1) == NULL);
    XQ_CHECK(XDockWidget_isFloating(d1)); /* 末员自立为单浮窗 */
    XQ_CHECK(XWidget_parentWidget((XWidget*)d2) == NULL);
    XQ_CHECK(XDockWidget_isFloating(d2));
    {
        /* 末员几何 = 容器全局矩形（Qt :722 setGeometry(geometry())）。 */
        XRect g1 = XWidget_geometry((XWidget*)d1);
        XQ_EQ_I64(g1.x, containerRect.x);
        XQ_EQ_I64(g1.y, containerRect.y);
        XQ_EQ_I64(g1.width, containerRect.width);
        XQ_EQ_I64(g1.height, containerRect.height);
    }
    /* 标签组解散（两员各自独立浮窗，Qt 组窗自毁后无组可谈）。 */
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, d1) == NULL);
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, d2) == NULL);

    XClassDelete((XClass*)d1);
    XClassDelete((XClass*)d2);
    XClassDelete((XClass*)mw);
}

/* ---- C. 组落点 allowedAreas 按 Qt 组窗口径（:1644-1668） ---- */

XQ_TEST(XMainWindow, groupedDraggingAllowedAreasGroupRule)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget *d1, *d2;
    XWidget* container;
    XPoint press;
    XPoint rel;
    XQ_REQUIRE(mw != NULL);
    XWidget_setGeometry((XWidget*)mw, 0, 0, 600, 450);
    XWidget_show((XWidget*)mw);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    XQ_REQUIRE(d1 && d2);
    XMainWindow_setDockOptions(mw,
        (int)XMainWindowDockOption_AnimatedDocks |
        (int)XMainWindowDockOption_AllowTabbedDocks |
        (int)XMainWindowDockOption_GroupedDragging);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d2);
    XMainWindow_tabifyDockWidget(mw, d1, d2);
    /* 两成员都只允许 Left（右区按单面板口径必拒——组窗多成员口径放行）。 */
    XDockWidget_setAllowedAreas(d1, (int)XDockWidgetArea_Left);
    XDockWidget_setAllowedAreas(d2, (int)XDockWidgetArea_Left);

    /* 整组拖出（保持浮动，释放窗外）。 */
    press = xmwTestTitlePress((XWidget*)d2);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                       XMouseButton_LeftButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x, press.y);
    XThread_msleep(20);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_MOVE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x + 200, press.y);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_NoButton, press.x + 200, press.y + 500);
    XQ_EQ_I64(XVector_size_base(
                  (const XContainer*)mw->m_dockFloatGroups), 1);
    container = XVector_At_Base(mw->m_dockFloatGroups, 0, XWidget*);
    XQ_REQUIRE(container != NULL);

    /* ① 中央带（双中带）无落点 ⇒ 整组保持浮动（Qt gapIndex 空路径）。 */
    rel = xmwTestDropPoint(mw, 300, 225);
    XQ_EQ_I64(XMainWindow_finishGroupDrop(mw, d2, container, &rel),
              (int)XDockWidgetArea_NoDockWidgetArea);
    XQ_EQ_I64(XVector_size_base(
                  (const XContainer*)mw->m_dockFloatGroups), 1);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d2) == container);

    /* ② 右区条带：成员 allowed 只含 Left，多成员组按 Qt 组窗分支任意区
     * ⇒ 落位 Right（若按单面板 allowed 闸会拒 ⇒ 本断言红）。预览与
     * 落位同源：hoverDrop 也必须按组窗口径报 Right（此前预览按单面板
     * allowed 判会报无落点，与松手落位不一致）。 */
    rel = xmwTestDropPoint(mw, 560, 200); /* 右条带（>600-80）。 */
    XQ_EQ_I64(XMainWindow_hoverDrop(mw, (XWidget*)d2, &rel),
              (int)XDockWidgetArea_Right);
    XQ_EQ_I64(XMainWindow_finishGroupDrop(mw, d2, container, &rel),
              (int)XDockWidgetArea_Right);
    XQ_EQ_I64(XVector_size_base(
                  (const XContainer*)mw->m_dockFloatGroups), 0);
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)d1),
              (int)XDockWidgetArea_Right);
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)d2),
              (int)XDockWidgetArea_Right);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d1) == (XWidget*)mw);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d2) == (XWidget*)mw);
    XQ_CHECK(!XDockWidget_isFloating(d1));
    XQ_CHECK(!XDockWidget_isFloating(d2));
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, d2) != NULL);

    XClassDelete((XClass*)d1);
    XClassDelete((XClass*)d2);
    XClassDelete((XClass*)mw);
}

/* ---- C2. 整组拖出后并入另一页签组：All 落点（组窗项 plug） ---- */

/* 对齐 Qt 6.8 qmainwindowlayout.cpp:647-655（QDockWidgetGroupWindow::
 * apply 的最终 plug=整组布局并入目标页签化区）与 :1183-1198
 * （QMainWindowLayoutState::plug）：拖动中的组浮窗落在另一现有页签组
 * 上时，组内全部成员进该页签组，成员一个不丢；本用例同时锁
 * 「拖回重新页签化」与「组内成员不丢」两条验收面。 */
XQ_TEST(XMainWindow, groupedDraggingDropOntoTabbedGroupMerges)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget *d1, *d2, *d3, *d4;
    XWidget* container;
    XRect g4;
    XPoint press;
    XPoint rel;
    const XVector* merged;
    int64_t i;
    XQ_REQUIRE(mw != NULL);
    XWidget_setGeometry((XWidget*)mw, 0, 0, 600, 450);
    XWidget_show((XWidget*)mw);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    d3 = XDockWidget_create("d3", NULL, 0);
    d4 = XDockWidget_create("d4", NULL, 0);
    XQ_REQUIRE(d1 && d2 && d3 && d4);
    XMainWindow_setDockOptions(mw,
        (int)XMainWindowDockOption_AnimatedDocks |
        (int)XMainWindowDockOption_AllowTabbedDocks |
        (int)XMainWindowDockOption_GroupedDragging);
    /* 左组 {d1,d2}（拖出源）、右组 {d3,d4}（落点目标）。 */
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d2);
    XMainWindow_tabifyDockWidget(mw, d1, d2);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Right,
                              (XWidget*)d3);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Right,
                              (XWidget*)d4);
    XMainWindow_tabifyDockWidget(mw, d3, d4);
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, d4) != NULL);
    g4 = XWidget_geometry((XWidget*)d4); /* 右组活动块（落点基准）。 */

    /* 整组拖出：标题条按下 → 越阈值移动 ⇒ 容器成组随行。 */
    press = xmwTestTitlePress((XWidget*)d2);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                       XMouseButton_LeftButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x, press.y);
    XThread_msleep(20);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_MOVE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x + 200, press.y);
    XQ_EQ_I64(XVector_size_base(
                  (const XContainer*)mw->m_dockFloatGroups), 1);
    container = XVector_At_Base(mw->m_dockFloatGroups, 0, XWidget*);
    XQ_REQUIRE(container != NULL);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d1) == container);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d2) == container);

    /* 松手在右组活动块中心（非嵌套纵排列的中带 ⇒ 页签化 All 落点）：
     * finishGroupDrop 把组内全部成员并入右组。 */
    rel = xmwTestDropPoint(mw, g4.x + g4.width / 2,
                           g4.y + g4.height / 2);
    XThread_msleep(20);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_MOVE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, rel.x, rel.y);
    XThread_msleep(20);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_NoButton, rel.x, rel.y);

    /* 容器清空自毁（组已整体并入右组）。 */
    XQ_EQ_I64(XVector_size_base(
                  (const XContainer*)mw->m_dockFloatGroups), 0);
    /* 组内成员一个不丢：四员全部回主窗、非浮动、登记区为右区。 */
    XQ_EQ_I64(XVector_size_base((const XContainer*)mw->m_docks), 4);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d1) == (XWidget*)mw);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d2) == (XWidget*)mw);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d3) == (XWidget*)mw);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d4) == (XWidget*)mw);
    XQ_CHECK(!XDockWidget_isFloating(d1));
    XQ_CHECK(!XDockWidget_isFloating(d2));
    XQ_CHECK(!XDockWidget_isFloating(d3));
    XQ_CHECK(!XDockWidget_isFloating(d4));
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)d1),
              (int)XDockWidgetArea_Right);
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)d2),
              (int)XDockWidgetArea_Right);
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)d3),
              (int)XDockWidgetArea_Right);
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)d4),
              (int)XDockWidgetArea_Right);
    /* 重新页签化：两组合并为一组（d1 的其它成员恰为 d2/d3/d4 三员）。 */
    merged = XMainWindow_tabifiedDockWidgets(mw, d1);
    XQ_REQUIRE(merged != NULL);
    XQ_EQ_I64(XVector_size_base((const XContainer*)merged), 3);
    for (i = 0; i < 3; ++i) {
        XDockWidget* other = XVector_At_Base(merged, i, XDockWidget*);
        XQ_CHECK(other == d2 || other == d3 || other == d4);
    }
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, d2) != NULL);
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, d3) != NULL);
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, d4) != NULL);
    /* 页签活动态：末次 tabify 激活 d2，同组其余隐藏。 */
    XQ_CHECK(XWidget_isVisible((XWidget*)d2));
    XQ_CHECK(XWidget_isHidden((XWidget*)d1));
    XQ_CHECK(XWidget_isHidden((XWidget*)d3));
    XQ_CHECK(XWidget_isHidden((XWidget*)d4));

    XClassDelete((XClass*)d1);
    XClassDelete((XClass*)d2);
    XClassDelete((XClass*)d3);
    XClassDelete((XClass*)d4);
    XClassDelete((XClass*)mw);
}

/* ---- D. GroupedDragging 选项关：回落既有单面板浮出（行为对比锁） ---- */

XQ_TEST(XMainWindow, groupedDraggingDisabledFallsBackToSingleFloat)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget *d1, *d2;
    XPoint press;
    XPoint rel;
    XQ_REQUIRE(mw != NULL);
    XWidget_setGeometry((XWidget*)mw, 0, 0, 600, 450);
    XWidget_show((XWidget*)mw);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    XQ_REQUIRE(d1 && d2);
    /* 缺省 0x05（AnimatedDocks | AllowTabbedDocks），无 GroupedDragging。 */
    XQ_EQ_I64(XMainWindow_dockOptions(mw) &
                  (int)XMainWindowDockOption_GroupedDragging,
              0);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d2);
    XMainWindow_tabifyDockWidget(mw, d1, d2);

    press = xmwTestTitlePress((XWidget*)d2);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                       XMouseButton_LeftButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x, press.y);
    XThread_msleep(20);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_MOVE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x + 200, press.y);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_NoButton, press.x + 200, press.y + 500);

    /* 无组浮窗容器；被拖面板单员浮出；标签组解散、余员 d1 恢复显示
     * （既有"浮动成员脱离编组"口径，qmainwindowlayout.cpp:2887 的
     * GroupedDragging 门关闭路径）。 */
    XQ_EQ_I64(XVector_size_base(
                  (const XContainer*)mw->m_dockFloatGroups), 0);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d2) == NULL);
    XQ_CHECK(XDockWidget_isFloating(d2));
    XQ_CHECK(XWidget_parentWidget((XWidget*)d1) == (XWidget*)mw);
    XQ_CHECK(!XDockWidget_isFloating(d1));
    XQ_CHECK(XWidget_isVisible((XWidget*)d1));
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, d1) == NULL);

    XClassDelete((XClass*)d1);
    XClassDelete((XClass*)d2);
    XClassDelete((XClass*)mw);
}

/* ---- E. 容器成员双击标题条浮出：单体退出 + 组窗余量同步（复核修复锁，
 *    Qt destroyIfSingleItemLeft「单成员容器只许临时存在」：701-737） ---- */

XQ_TEST(XMainWindow, groupedDraggingTitleToggleSingleExitSyncsContainer)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget *d1, *d2;
    XWidget* container;
    XRect containerRect;
    XMouseEvent me;
    XPoint press;
    XPoint rel;
    XQ_REQUIRE(mw != NULL);
    XWidget_setGeometry((XWidget*)mw, 0, 0, 600, 450);
    XWidget_show((XWidget*)mw);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    XQ_REQUIRE(d1 && d2);
    XMainWindow_setDockOptions(mw,
        (int)XMainWindowDockOption_AnimatedDocks |
        (int)XMainWindowDockOption_AllowTabbedDocks |
        (int)XMainWindowDockOption_GroupedDragging);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d2);
    XMainWindow_tabifyDockWidget(mw, d1, d2);

    /* 整组拖出并保持浮动（释放窗外）。 */
    press = xmwTestTitlePress((XWidget*)d2);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                       XMouseButton_LeftButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x, press.y);
    XThread_msleep(20);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_MOVE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x + 200, press.y);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_NoButton, press.x + 200, press.y + 500);
    XQ_EQ_I64(XVector_size_base(
                  (const XContainer*)mw->m_dockFloatGroups), 1);
    container = XVector_At_Base(mw->m_dockFloatGroups, 0, XWidget*);
    XQ_REQUIRE(container != NULL);
    containerRect = XWidget_geometry(container);

    /* 双击活动成员（d2）标题带 → toggleTopLevel 单体浮出（XdockWidget
     * mouseDoubleClickEvent 的 setFloating toggle 路径）⇒ 组窗余量同步
     * （复核修复前：容器永存 + 余员隐藏态 = 空白浮窗）。 */
    {
        XPoint local;
        XPoint_init(&local, 20, 10); /* 标题带内（xdw_titleHit 命中带）。 */
        XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK,
                         XMouseButton_LeftButton,
                         XKeyboardModifier_NoModifier, local);
        (void)XCoreApplication_sendEvent((XObject*)d2, (XEvent*)&me);
    }

    XQ_EQ_I64(XVector_size_base(
                  (const XContainer*)mw->m_dockFloatGroups), 0);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d2) == NULL);
    XQ_CHECK(XDockWidget_isFloating(d2)); /* 双击者单体浮出 */
    XQ_CHECK(XWidget_parentWidget((XWidget*)d1) == NULL);
    XQ_CHECK(XDockWidget_isFloating(d1)); /* 末员按容器几何自立 */
    {
        XRect g1 = XWidget_geometry((XWidget*)d1);
        XQ_EQ_I64(g1.x, containerRect.x);
        XQ_EQ_I64(g1.y, containerRect.y);
        XQ_EQ_I64(g1.width, containerRect.width);
        XQ_EQ_I64(g1.height, containerRect.height);
    }
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, d1) == NULL);
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, d2) == NULL);

    XClassDelete((XClass*)d1);
    XClassDelete((XClass*)d2);
    XClassDelete((XClass*)mw);
}

/* ---- F. 容器成员关闭：成员离组回主窗（隐藏态）+ 组窗余量同步（复核
 *    修复锁，Qt 组窗 eventFilter Close → reparent + setFloating(false)
 *    qmainwindowlayout.cpp:680-686 → ChildRemoved → destroyIfSingleItemLeft
 *    :701-737） ---- */

XQ_TEST(XMainWindow, groupedDraggingCloseMemberSyncsContainer)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget *d1, *d2;
    XWidget* container;
    XRect containerRect;
    XPoint press;
    XPoint rel;
    XQ_REQUIRE(mw != NULL);
    XWidget_setGeometry((XWidget*)mw, 0, 0, 600, 450);
    XWidget_show((XWidget*)mw);
    d1 = XDockWidget_create("d1", NULL, 0);
    d2 = XDockWidget_create("d2", NULL, 0);
    XQ_REQUIRE(d1 && d2);
    XMainWindow_setDockOptions(mw,
        (int)XMainWindowDockOption_AnimatedDocks |
        (int)XMainWindowDockOption_AllowTabbedDocks |
        (int)XMainWindowDockOption_GroupedDragging);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d2);
    XMainWindow_tabifyDockWidget(mw, d1, d2);

    /* 整组拖出并保持浮动（释放窗外）。 */
    press = xmwTestTitlePress((XWidget*)d2);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                       XMouseButton_LeftButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x, press.y);
    XThread_msleep(20);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_MOVE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x + 200, press.y);
    xmwTestDockPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_NoButton, press.x + 200, press.y + 500);
    XQ_EQ_I64(XVector_size_base(
                  (const XContainer*)mw->m_dockFloatGroups), 1);
    container = XVector_At_Base(mw->m_dockFloatGroups, 0, XWidget*);
    XQ_REQUIRE(container != NULL);
    containerRect = XWidget_geometry(container);

    /* 关闭活动成员（d2）：成员离组回主窗（隐藏、非浮动态），末员 d1
     * 自立、容器自毁（复核修复前：容器满隐藏成员仍可见=空白浮窗）。 */
    (void)XWidget_close((XWidget*)d2);

    XQ_EQ_I64(XVector_size_base(
                  (const XContainer*)mw->m_dockFloatGroups), 0);
    XQ_CHECK(XWidget_parentWidget((XWidget*)d2) == (XWidget*)mw);
    XQ_CHECK(XWidget_isHidden((XWidget*)d2)); /* 关闭=hide，登记保留 */
    XQ_CHECK(!XDockWidget_isFloating(d2));
    XQ_CHECK(XWidget_parentWidget((XWidget*)d1) == NULL);
    XQ_CHECK(XDockWidget_isFloating(d1)); /* 末员按容器几何自立 */
    {
        XRect g1 = XWidget_geometry((XWidget*)d1);
        XQ_EQ_I64(g1.x, containerRect.x);
        XQ_EQ_I64(g1.y, containerRect.y);
        XQ_EQ_I64(g1.width, containerRect.width);
        XQ_EQ_I64(g1.height, containerRect.height);
    }
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, d1) == NULL);
    XQ_CHECK(XMainWindow_tabifiedDockWidgets(mw, d2) == NULL);

    XClassDelete((XClass*)d1);
    XClassDelete((XClass*)d2);
    XClassDelete((XClass*)mw);
}
#endif /* XDOCKWIDGET_ON */

#endif /* XGUI_ON && XWIDGET_ON && XMAINWINDOW_ON */
