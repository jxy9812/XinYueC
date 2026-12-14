/**
 * @file       XDockWidgetAlignTest.c
 * @brief      XDockWidget × Qt 6.8 QDockWidget 对齐契约测试。
 * @details    对齐依据：/opt/Qt/6.8.3/gcc_64/include/QtWidgets/qdockwidget.h
 *             与 Qt 6.8 源码 src/widgets/widgets/qdockwidget.cpp
 *             （jsdelivr v6.8.0 原文）。关键行为用本机 Qt 6.8.0
 *             （QT_QPA_PLATFORM=offscreen）探针实测：
 *             - 默认 features = Closable|Movable|Floatable = 7，
 *               allowedAreas = AllDockWidgetAreas = 0xF（qdockwidget.cpp
 *               QDockWidgetPrivate::init）；
 *             - isAreaAllowed 是**包含**判定（qdockwidget.h:87-88
 *               `(allowedAreas() & area) == area`）：allowedAreas()==0 的
 *               面板 isAreaAllowed(NoDockWidgetArea)==1（探针）；
 *             - setFloating(true) 后 isFloating()==isWindow()==1，
 *               切回 false 复位（探针 floating 两态）；**无父构造**的
 *               面板 isFloating()==1（Qt 定义即 isWindow()，
 *               qdockwidget.h:56；探针 `QDockWidget lone; lone.isFloating()
 *               ==1`），addDockWidget 挂到主窗口后复归 0；
 *             - 非 Closable 面板在**无宿主**时仍可关闭（closeEvent 的
 *               `(!win || !win->isVisible())` 例外，qdockwidget.cpp:
 *               1576-1587，探针 close(noclose) ret=1 visible=0）；
 *             - keepSize：Hide 事件里 layout->keepSize(this) 记录面板跨向
 *               尺寸（qdockwidget.cpp:1634-1636 →
 *               qdockarealayout.cpp:3487-3495），隐藏期间空间让给同区
 *               其余面板（探针 hide d1 后 d2 从 356 长到 600），重新 show
 *               后的第一次布局按记录尺寸恢复（探针 afterShow d1=238
 *               d2=356，与隐藏前一致；保留尺寸优先于隐藏期间写入的
 *               resizeDocks 覆盖值）；
 *             - setTitleBarWidget 替换/摘除：旧标题条 `hide()` 且**父链
 *               不动**（仍 parent 在面板上、退出标题条区布局），新条
 *               `addChildWidget + show` 接管条区（qdockwidget.cpp:
 *               1837-1846 → QDockWidgetLayout::setWidgetForRole:408-425）；
 *               堆条由 dock 接管——删 dock 时随 QObject 父子链级联释放
 *               （本框架按 Class_IsHeap 分流，XObject.c:125-128）；栈条
 *               是 X 扩展，替换/析构时摘父链归还调用方（避免级联对栈
 *               对象 deinit 造成双重析构）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XDOCKWIDGET_ON

#include "XDockWidget.h"
#include "XWidget.h"
#include "XObject.h"
#include "XClass.h"
#include "XVarList.h"
#include "XContainer.h"
#include "XString.h"
#if XMAINWINDOW_ON
#include "XMainWindow.h"
/* [GroupedDragging 拖链锁 2026-12-12] 带全局坐标的合成鼠标注入：
 * XMouseEvent/XEVENT_TYPE_MOUSE_*（XEvent.h）、sendEvent（XCoreApplication）、
 * 拖动跟随 16ms 节流门外等待（XThread）。 */
#include "XEvent.h"
#include "XCoreApplication.h"
#include "XThread.h"
#endif

/* ==================== 信号采样 ==================== */

static int g_dwFeaturesChanged;
static int g_dwLastFeatures;
static int g_dwTopLevelChanged;
static bool g_dwLastTopLevel;

static void xdwTestReset(void)
{
    g_dwFeaturesChanged = 0;
    g_dwLastFeatures = -1;
    g_dwTopLevelChanged = 0;
    g_dwLastTopLevel = false;
}

static void xdwTestFeaturesSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, features);
    ++g_dwFeaturesChanged;
    g_dwLastFeatures = features;
}

static void xdwTestTopLevelSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, bool, topLevel);
    ++g_dwTopLevelChanged;
    g_dwLastTopLevel = topLevel;
}

/** @brief 标题条 destroyed 计数（所有权锁：删 dock ⇒ 堆条随父释放）。 */
static int g_dwTitleBarGone;

static void xdwTestTitleBarGoneSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_dwTitleBarGone;
}

static void xdwTestConnect(XDockWidget* dock)
{
    XObject_connect((XObject*)dock, XSignal(XDockWidget_featuresChanged_signal),
                      (XObject*)dock, xdwTestFeaturesSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)dock, XSignal(XDockWidget_topLevelChanged_signal),
                      (XObject*)dock, xdwTestTopLevelSlot,
                      XConnectionType_Direct);
}

/* ==================== ① 构造默认值 ==================== */

XQ_TEST(XDockWidget, constructorDefaults)
{
    XDockWidget* dock = XDockWidget_create("dock", NULL, 0);
    XQ_REQUIRE(dock != NULL);

    /* qdockwidget.cpp QDockWidgetPrivate::init：三个特性位全开。 */
    XQ_EQ_I64(XDockWidget_features(dock),
              (int)XDockWidgetFeature_Closable |
                  (int)XDockWidgetFeature_Movable |
                  (int)XDockWidgetFeature_Floatable);
    /* 缺省允许全部停靠区（Qt 同名常量 AllDockWidgetAreas=0xF）。 */
    XQ_EQ_I64(XDockWidget_allowedAreas(dock), (int)XDockWidgetArea_All);
    /* isFloating 即 isWindow（qdockwidget.h:56）：无父构造 ⇒ 顶层 ⇒ true
     * （探针 `QDockWidget lone; lone.isFloating()==1`）。 */
    XQ_CHECK(XWidget_isWindow((XWidget*)dock));
    XQ_CHECK(XDockWidget_isFloating(dock));
    XQ_CHECK(XDockWidget_widget(dock) == NULL);
    /* toggleViewAction 惰性创建且非空（qdockwidget.cpp toggleViewAction）。 */
    XQ_CHECK_PTR(XDockWidget_toggleViewAction(dock));

    /* NULL 安全（C 侧契约）。 */
    XQ_EQ_I64(XDockWidget_features(NULL), 0);
    XQ_EQ_I64(XDockWidget_allowedAreas(NULL), 0);
    XQ_CHECK(!XDockWidget_isFloating(NULL));
    XQ_CHECK(XDockWidget_widget(NULL) == NULL);
    XQ_CHECK(XDockWidget_toggleViewAction(NULL) == NULL);

    XClassDelete(dock);
}

/* ==================== ② 内容控件所有权（替换摘除、不删除旧件） ======== */

XQ_TEST(XDockWidget, setWidgetOwnership)
{
    XDockWidget* dock = XDockWidget_create("dock", NULL, 0);
    XWidget* c1;
    XWidget* c2;
    XQ_REQUIRE(dock != NULL);
    c1 = XWidget_create(NULL, 0);
    c2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(c1 != NULL && c2 != NULL);

    XDockWidget_setWidget(dock, c1);
    XQ_CHECK(XDockWidget_widget(dock) == c1);
    XQ_CHECK(XWidget_parentWidget(c1) == (XWidget*)dock);
    /* 内容恒在标题条以下（QDockWidgetLayout 同口径）。 */
    XQ_CHECK(XWidget_y(c1) > 0);

    /* 同指针重设幂等（Qt setWidget 的同指针早退）。 */
    XDockWidget_setWidget(dock, c1);
    XQ_CHECK(XDockWidget_widget(dock) == c1);

    /* 替换：旧件**隐藏并让出内容槽、保持挂父**（qdockwidget.cpp:
     * 1385-1389 setWidget → :408-417 setWidgetForRole：`old->hide() +
     * removeWidget(old)` 不写 parent——旧件仍是 dock 的隐藏子件。
     * 旧实现 setParent(NULL) 摘成顶层归调用方与 Qt 相反，2026-12
     * 订正；旧断言 parentWidget(c1)==NULL 锁的是旧（错）行为，一并
     * 订正为下两条）。 */
    XDockWidget_setWidget(dock, c2);
    XQ_CHECK(XDockWidget_widget(dock) == c2);
    XQ_CHECK(XWidget_parentWidget(c1) == (XWidget*)dock);
    XQ_CHECK(XWidget_isHidden(c1));
    XQ_CHECK(XWidget_parentWidget(c2) == (XWidget*)dock);
    XQ_CHECK(!XWidget_isHidden(c2));

    /* 传 NULL 摘除内容（Qt setWidget(nullptr) → setWidgetForRole
     * (Content, nullptr)：旧件同样只隐藏、保持挂父）。 */
    XDockWidget_setWidget(dock, NULL);
    XQ_CHECK(XDockWidget_widget(dock) == NULL);
    XQ_CHECK(XWidget_parentWidget(c2) == (XWidget*)dock);
    XQ_CHECK(XWidget_isHidden(c2));

    /* 旧件保持挂父 ⇒ 随 dock 析构级联回收（Qt 语义：dock 析构连带
     * 删除内容），不得再单独删除（与级联双释放；XStatusBarAlignTest
     * 同款纪律）。 */
    XClassDelete(dock);
}

/* ==================== ②-c setWidget：旧内容随面板析构连带 ============== */

/* qdockwidget.cpp:408-417 setWidgetForRole：旧内容 hide+removeWidget、
 * 不摘父 ⇒ 仍是 dock 子件，随 dock 析构连带删除（Qt 父子析构语义）。
 * 旧实现摘父归还调用方 ⇒ dock 删除后旧件仍活——本锁锁死「随面板亡」
 * （destroyed 记账套路同 XAbstractScrollAreaAlignTest [B8①]）。 */
static int g_xdwOldContentDestroyed = 0;

static void xdwSlot_oldContentDestroyed(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_xdwOldContentDestroyed;
}

XQ_TEST(XDockWidget, setWidgetOldContentDiesWithDock)
{
    XDockWidget* dock = XDockWidget_create("dock", NULL, 0);
    XWidget* c1;
    XWidget* c2;
    XQ_REQUIRE(dock != NULL);
    c1 = XWidget_create(NULL, 0);
    c2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(c1 != NULL && c2 != NULL);

    XDockWidget_setWidget(dock, c1);
    g_xdwOldContentDestroyed = 0;
    XQ_CHECK(XObject_connect((XObject*)c1,
                             XSignal(XObject_destroyed_signal),
                             (XObject*)dock, xdwSlot_oldContentDestroyed,
                             XConnectionType_Direct) != NULL);

    /* 替换：旧件让槽不删除（归属面已由 setWidgetOwnership 锁）。 */
    XDockWidget_setWidget(dock, c2);
    XQ_CHECK(XWidget_parentWidget(c1) == (XWidget*)dock);
    XQ_EQ_I64(g_xdwOldContentDestroyed, 0);

    /* 面板析构连带旧件：旧实现摘父归还 ⇒ 计数 0 ⇒ 红。 */
    XClassDelete(dock);
    XQ_EQ_I64(g_xdwOldContentDestroyed, 1);
    /* c2（在位内容）同随面板级联回收，不得再单独删除。 */
}

/* ==================== ③ isAreaAllowed 是包含判定（Qt 内联原文） ======= */

XQ_TEST(XDockWidget, isAreaAllowedIsContainment)
{
    XDockWidget* dock = XDockWidget_create("dock", NULL, 0);
    XQ_REQUIRE(dock != NULL);

    XDockWidget_setAllowedAreas(dock,
                                (int)XDockWidgetArea_Left |
                                    (int)XDockWidgetArea_Right);
    XQ_EQ_I64(XDockWidget_allowedAreas(dock),
              (int)XDockWidgetArea_Left | (int)XDockWidgetArea_Right);
    XQ_CHECK(XDockWidget_isAreaAllowed(dock, (int)XDockWidgetArea_Left));
    XQ_CHECK(!XDockWidget_isAreaAllowed(dock, (int)XDockWidgetArea_Top));
    /* 位组合：要求每一位都允许（包含判定）。 */
    XQ_CHECK(XDockWidget_isAreaAllowed(dock,
                                       (int)XDockWidgetArea_Left |
                                           (int)XDockWidgetArea_Right));
    XQ_CHECK(!XDockWidget_isAreaAllowed(dock,
                                        (int)XDockWidgetArea_Left |
                                            (int)XDockWidgetArea_Top));
    /* 0 是任何掩码的子集 ⇒ NoDockWidgetArea 恒允许（本机 Qt 6.8 实测
     * 「d2 allowed=0 isAreaAllowed(NoDockWidgetArea)=1」）。 */
    XQ_CHECK(XDockWidget_isAreaAllowed(dock,
                                       (int)XDockWidgetArea_NoDockWidgetArea));
    XQ_CHECK(!XDockWidget_isAreaAllowed(NULL, (int)XDockWidgetArea_Left));

    XClassDelete(dock);
}

/* ==================== ④ features / topLevel 信号与浮动切换 ============= */

XQ_TEST(XDockWidget, featuresAndFloatingSignals)
{
#if XMAINWINDOW_ON
    /* 浮/停两态必须有宿主：Qt 6.8 探针（offscreen）standalone
     * QDockWidget 恒 isFloating()==isWindow()==1（无父=顶层窗），
     * setFloating(false) 无处可停靠、isWindow 仍为 1；两向
     * topLevelChanged 的对照口径是 addDockWidget 之后的宿主面板。 */
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget* dock;
    XQ_REQUIRE(mw != NULL);
    dock = XDockWidget_create("dock", (XWidget*)mw, 0);
    XQ_REQUIRE(dock != NULL);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)dock);
#else
    XDockWidget* dock = XDockWidget_create("dock", NULL, 0);
    XQ_REQUIRE(dock != NULL);
#endif
    xdwTestReset();
    xdwTestConnect(dock);

    XDockWidget_setFeatures(dock,
                            (int)XDockWidgetFeature_NoDockWidgetFeatures);
    XQ_EQ_I64(XDockWidget_features(dock),
              (int)XDockWidgetFeature_NoDockWidgetFeatures);
    XQ_EQ_I64(g_dwFeaturesChanged, 1);
    XQ_EQ_I64(g_dwLastFeatures,
              (int)XDockWidgetFeature_NoDockWidgetFeatures);

    /* 同值重复设置不发射（Qt setFeatures 的 `if (d->features == features)
     * return;` 早退）。 */
    XDockWidget_setFeatures(dock,
                            (int)XDockWidgetFeature_NoDockWidgetFeatures);
    XQ_EQ_I64(g_dwFeaturesChanged, 1);

    XDockWidget_setFeatures(dock, (int)XDockWidgetFeature_Closable);
    XQ_EQ_I64(g_dwFeaturesChanged, 2);
    XQ_EQ_I64(g_dwLastFeatures, (int)XDockWidgetFeature_Closable);

    /* 浮动切换：topLevelChanged 载荷=新状态，两向都发。 */
    XDockWidget_setFloating(dock, true);
    XQ_CHECK(XDockWidget_isFloating(dock));
    XQ_EQ_I64(g_dwTopLevelChanged, 1);
    XQ_CHECK(g_dwLastTopLevel);

    XDockWidget_setFloating(dock, false);
    XQ_CHECK(!XDockWidget_isFloating(dock));
    XQ_EQ_I64(g_dwTopLevelChanged, 2);
    XQ_CHECK(!g_dwLastTopLevel);

    /* 同值幂等不重复发（Qt setFloating 的 `if (floating == isFloating())
     * return;`）。 */
    XDockWidget_setFloating(dock, false);
    XQ_EQ_I64(g_dwTopLevelChanged, 2);

#if XMAINWINDOW_ON
    XClassDelete((XClass*)mw); /* 面板随宿主级联释放 */
#else
    XClassDelete(dock);
#endif
}

/* ==================== ⑤ 宿主登记：可见性与重停靠 ====================== */

#if XMAINWINDOW_ON
XQ_TEST(XDockWidget, hostRegistrationAndVisibility)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget* dock;
    XWidget* content;
    XQ_REQUIRE(mw != NULL);
    dock = XDockWidget_create("dock", (XWidget*)mw, 0);
    content = XWidget_create(NULL, 0);
    XQ_REQUIRE(dock != NULL && content != NULL);
    XDockWidget_setWidget(dock, content);

    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)dock);
    XQ_EQ_I64(XMainWindow_dockWidgetArea(mw, (XWidget*)dock),
              (int)XDockWidgetArea_Left);
    /* 停靠态内容件恒随面板几何（标题条以下全部区域）。 */
    XQ_CHECK(XWidget_width(content) > 0);

    /* 浮动：脱离宿主父链成顶层（Qt::Tool 浮窗语义）。 */
    XDockWidget_setFloating(dock, true);
    XQ_CHECK(XDockWidget_isFloating(dock));
    XQ_CHECK(XWidget_isWindow((XWidget*)dock));

    /* 回归停靠：重新挂回宿主（Qt setFloating(false) → setParent(win)）。 */
    XDockWidget_setFloating(dock, false);
    XQ_CHECK(!XDockWidget_isFloating(dock));
    XQ_CHECK(XWidget_parentWidget((XWidget*)dock) == (XWidget*)mw);

    XClassDelete((XClass*)mw); /* 面板与内容随主窗级联释放 */
}
#endif /* XMAINWINDOW_ON */

/* ==================== ⑥ keepSize：隐藏 → 复显恢复隐藏前尺寸 =========== */

#if XMAINWINDOW_ON
XQ_TEST(XDockWidget, keepSizeRestoresOnReshow)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget* d1;
    XDockWidget* d2;
    XWidget* c1;
    XWidget* c2;
    int h1;
    int h2;
    int h2Hidden;
    int areaH;
    XQ_REQUIRE(mw != NULL);
    XWidget_resize((XWidget*)mw, 800, 600);
    d1 = XDockWidget_create("d1", (XWidget*)mw, 0);
    d2 = XDockWidget_create("d2", (XWidget*)mw, 0);
    c1 = XWidget_create(NULL, 0);
    c2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(d1 != NULL && d2 != NULL && c1 != NULL && c2 != NULL);
    XDockWidget_setWidget(d1, c1);
    XDockWidget_setWidget(d2, c2);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left, (XWidget*)d2);

    /* 登记后挂在主窗口父链（无 Window 标志）⇒ isFloating(=isWindow) false
     * （Qt 同：addDockWidget 后探针 isFloating=0）。 */
    XQ_CHECK(XWidget_parentWidget((XWidget*)d1) == (XWidget*)mw);
    XQ_CHECK(!XDockWidget_isFloating(d1));
    XQ_CHECK(!XDockWidget_isFloating(d2));

    /* 只给 d1 一个显式行高；d2 走均分/吃余量。 */
    {
        XDockWidget* arr[1];
        int sizes[1];
        arr[0] = d1;
        sizes[0] = 200;
        XMainWindow_resizeDocks(mw, arr, sizes, 1, 2 /* Qt::Vertical */);
    }
    h1 = XWidget_height((XWidget*)d1);
    h2 = XWidget_height((XWidget*)d2);
    /* 停靠区可用高度 = 显式行 + 吃余量行。Qt 探针里裸 QMainWindow 的
     * 客户区高度就是 600（标题栏由窗口系统画在客户区外）；本框架的
     * CSD 标题条画在客户区内（XWindowDecoration_marginsFor，
     * XMainWindow.c:1824-1872 的 xmw_dockAreaRect），故 800x600 窗口的
     * 实际停靠区高 = 600 − 装饰条高（28）。按「d2 吃掉剩余」断言，
     * 不把装饰条高度写成魔法数。 */
    areaH = h1 + h2;
    XQ_EQ_I64(h1, 200);
    XQ_EQ_I64(h2, areaH - h1);
    XQ_CHECK(h2 > h1);

    /* 隐藏 d1：空间让给同区其余面板（Qt 探针 hide 后 d2 长满整个停靠区）。 */
    XWidget_hide((XWidget*)d1);
    h2Hidden = XWidget_height((XWidget*)d2);
    XQ_CHECK_MSG(h2Hidden > h2, "hidden=%d before=%d", h2Hidden, h2);
    XQ_EQ_I64(h2Hidden, areaH);

    /* 复显 d1：keepSize 记录隐藏前的 200 被下一次布局兑现
     * （Qt 探针 afterShow 恢复 238/356；本模型固定 200 + 余量 400）。 */
    XWidget_show((XWidget*)d1);
    XQ_EQ_I64(XWidget_height((XWidget*)d1), h1);
    XQ_EQ_I64(XWidget_height((XWidget*)d2), h2);

    XClassDelete((XClass*)mw); /* 面板/内容随主窗级联释放 */
}
#endif /* XMAINWINDOW_ON */

/* ==================== ⑦ 自定义标题条替换：旧条留子链且隐藏 ============ */

XQ_TEST(XDockWidget, titleBarReplacementKeepsOldParented)
{
    XDockWidget* dock = XDockWidget_create("dock", NULL, 0);
    XWidget* bar1;
    XWidget* bar2;
    XObject* probe;
    int oldBarWidth;
    int dockWidth;
    XQ_REQUIRE(dock != NULL);
    bar1 = XWidget_create(NULL, 0);
    bar2 = XWidget_create(NULL, 0);
    probe = XObject_create();
    XQ_REQUIRE(bar1 != NULL && bar2 != NULL && probe != NULL);
    XWidget_resize((XWidget*)dock, 240, 180);

    /* 首次挂载：新条接管标题条区（父链=面板、显式可见、铺满条区宽）。 */
    XDockWidget_setTitleBarWidget(dock, bar1);
    XQ_CHECK(XDockWidget_titleBarWidget(dock) == bar1);
    XQ_CHECK(XWidget_parentWidget(bar1) == (XWidget*)dock);
    XQ_CHECK(!XWidget_isHidden(bar1));
    XQ_EQ_I64(XWidget_x(bar1), 0);
    XQ_EQ_I64(XWidget_y(bar1), 0);
    XQ_EQ_I64(XWidget_width(bar1), XWidget_width((XWidget*)dock));
    XQ_CHECK(XWidget_height(bar1) > 0);

    /* 同指针重设幂等，且**不得**把当前生效的条自己隐藏掉（替换逻辑只在
     * 真换件时执行）。 */
    XDockWidget_setTitleBarWidget(dock, bar1);
    XQ_CHECK(XDockWidget_titleBarWidget(dock) == bar1);
    XQ_CHECK(!XWidget_isHidden(bar1));

    /* 替换：Qt 6.8 QDockWidget::setTitleBarWidget（qdockwidget.cpp:
     * 1837-1846）→ QDockWidgetLayout::setWidgetForRole（qdockwidget.cpp:
     * 408-425）先 `old->hide(); removeWidget(old);`——removeWidget 只删
     * 布局项、**不动父链** ⇒ 旧条仍是 QDockWidget 的子控件、只是隐藏；
     * 随后 `addChildWidget(w); w->show();` 让新条接管标题条区。 */
    oldBarWidth = XWidget_width(bar1);
    /* 所有权探针：两条堆条（XWidget_create）在**替换点**都不释放；
     * 删 dock 时各随父链级联销毁恰一次（Qt 的 QObject 父子口径）。 */
    g_dwTitleBarGone = 0;
    XObject_connect((XObject*)bar1, XSignal(XObject_destroyed_signal),
                    probe, xdwTestTitleBarGoneSlot, XConnectionType_Direct);
    XDockWidget_setTitleBarWidget(dock, bar2);
    XQ_EQ_I64(g_dwTitleBarGone, 0);
    XQ_CHECK(XDockWidget_titleBarWidget(dock) == bar2);
    /* 旧条：parent 仍是本面板（不是被摘成无父顶层）且隐藏。 */
    XQ_CHECK(XWidget_parentWidget(bar1) == (XWidget*)dock);
    /* 旧缺陷回归锁：摘父链会把旧条变成 m_isWindow=1 的隐藏无父顶层
     * （自带桥接窗、无人释放）⇒ 必须仍是非窗口子控件（Qt 同）。 */
    XQ_CHECK(!XWidget_isWindow(bar1));
    XQ_CHECK(XWidget_isHidden(bar1));
    /* 新条：父链=面板、显式可见、铺满条区（与旧条同一几何口径）。 */
    XQ_CHECK(XWidget_parentWidget(bar2) == (XWidget*)dock);
    XQ_CHECK(!XWidget_isHidden(bar2));
    XQ_EQ_I64(XWidget_x(bar2), 0);
    XQ_EQ_I64(XWidget_y(bar2), 0);
    XQ_EQ_I64(XWidget_width(bar2), XWidget_width((XWidget*)dock));

    /* 退出条区布局：面板改宽只重摆**当前**条；旧条几何保持不变
     * （Qt removeWidget 后布局不再动它，qdockwidget.cpp:413）。 */
    XWidget_resize((XWidget*)dock, 300, 200);
    dockWidth = XWidget_width((XWidget*)dock);
    XQ_EQ_I64(dockWidth, 300);
    XQ_EQ_I64(XWidget_width(bar2), dockWidth);
    XQ_EQ_I64(XWidget_width(bar1), oldBarWidth);

    /* 摘除（传 NULL 恢复内置标题条）：当前条同样只隐藏、留子链
     * （Qt 对 old 的处理与换件一致）。 */
    XDockWidget_setTitleBarWidget(dock, NULL);
    XQ_CHECK(XDockWidget_titleBarWidget(dock) == NULL);
    XQ_CHECK(XWidget_parentWidget(bar2) == (XWidget*)dock);
    XQ_CHECK(XWidget_isHidden(bar2));
    XQ_CHECK(XWidget_isHidden(bar1));
    XQ_EQ_I64(g_dwTitleBarGone, 0); /* 摘除点同样不释放 */

    /* 两条都是面板子控件 ⇒ 随面板级联释放（Qt 的 QObject 父子所有权口径；
     * 本用例不单独释放，泄漏门 + destroyed 计数双验证级联真的发生）。 */
    XObject_connect((XObject*)bar2, XSignal(XObject_destroyed_signal),
                    probe, xdwTestTitleBarGoneSlot, XConnectionType_Direct);
    XClassDelete(dock);
    XQ_EQ_I64(g_dwTitleBarGone, 2);
    XClassDelete(probe);
}

/* ==================== ⑧ 标题条所有权：删 dock 释放堆条 ============ */

XQ_TEST(XDockWidget, titleBarFreedWithDock)
{
    XDockWidget* dock = XDockWidget_create("dock", NULL, 0);
    XWidget* bar;
    XObject* probe;
    XQ_REQUIRE(dock != NULL);
    bar = XWidget_create(NULL, 0);
    probe = XObject_create();
    XQ_REQUIRE(bar != NULL && probe != NULL);
    XDockWidget_setTitleBarWidget(dock, bar);
    XQ_CHECK(XDockWidget_titleBarWidget(dock) == bar);
    XQ_CHECK(XWidget_parentWidget(bar) == (XWidget*)dock);
    g_dwTitleBarGone = 0;
    XObject_connect((XObject*)bar, XSignal(XObject_destroyed_signal),
                    probe, xdwTestTitleBarGoneSlot, XConnectionType_Direct);
    /* Qt 6.8：标题条是 dock 的子控件（QDockWidgetLayout::setWidgetForRole
     * 的 addChildWidget，qdockwidget.cpp:408-425），~QDockWidget 随 QObject
     * 父子链删除。锁：删 dock 后**当前**堆条恰好销毁一次——旧缺陷把当前条
     * `setParent(NULL)` 摘成无父隐藏顶层（不释放）⇒ 本计数为 0（且泄漏门
     * 也会红）。 */
    XClassDelete(dock);
    XQ_EQ_I64(g_dwTitleBarGone, 1);
    XClassDelete(probe);
}

/* ==================== ⑨ 栈条（X 扩展）析构归还调用方 ============ */

XQ_TEST(XDockWidget, stackTitleBarReturnedOnDockDelete)
{
    XDockWidget* dock = XDockWidget_create("dock", NULL, 0);
    XWidget stackBar;
    XQ_REQUIRE(dock != NULL);
    XWidget_init(&stackBar, NULL, 0);
    XDockWidget_setTitleBarWidget(dock, &stackBar);
    XQ_CHECK(XWidget_parentWidget(&stackBar) == (XWidget*)dock);
    /* 栈条是 X 扩展（Qt 无栈上 QWidget，也没有「dock 删除栈条」这种
     * 调用形态）：dock 析构必须摘父链归还调用方，否则子链级联会对栈对象
     * 先 deinit 一次 ⇒ 下面显式 deinit 即双重析构。 */
    XClassDelete(dock);
    XQ_CHECK(XWidget_parentWidget(&stackBar) == NULL);
    XClassDeinit(&stackBar);
}

/* ==================== ⑩ 程序化重排直贴（AnimatedDocks 的 animate=false
 *    路径，[dock-options 2026-11-28]） ==================== */
/*
 * Qt：程序化停靠变更（addDockWidget / setFloating / 显隐）走
 * invalidate → 事件循环 relayout → applyState(layoutState, **false**)
 * （qmainwindowlayout.cpp:2349），几何直贴不播；AnimatedDocks 动画门只
 * 在拖放 plug/hover 管道（:2501/2547/:3167）。锁：宿主 AnimatedDocks
 * 开（缺省）时，程序化重排（addDockWidget / hide→show 的 keepSize 兑现
 * / setFloating 两跳）不产生任何在途落位动画条目，几何当场终态。
 */
#if XMAINWINDOW_ON
XQ_TEST(XDockWidget, programmaticRelayoutNeverAnimates)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XDockWidget* d1;
    XDockWidget* d2;
    XWidget* c1;
    XWidget* c2;
    int h1;
    int h2;
    XQ_REQUIRE(mw != NULL);
    XWidget_resize((XWidget*)mw, 800, 600);
    /* AnimatedDocks 缺省开（Qt 缺省 0x05）——直贴必须与动画门无关。 */
    XQ_CHECK(XMainWindow_isAnimated(mw));
    XQ_CHECK(mw->m_dockAnims == NULL);
    d1 = XDockWidget_create("d1", (XWidget*)mw, 0);
    d2 = XDockWidget_create("d2", (XWidget*)mw, 0);
    c1 = XWidget_create(NULL, 0);
    c2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(d1 && d2 && c1 && c2);
    XDockWidget_setWidget(d1, c1);
    XDockWidget_setWidget(d2, c2);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d1);
    XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                              (XWidget*)d2);
    h1 = XWidget_height((XWidget*)d1);
    h2 = XWidget_height((XWidget*)d2);
    XQ_CHECK(h1 > 0 && h2 > 0);
    /* hide→show（keepSize 记账与兑现，同 ⑥ 用例口径）：程序化重排不
     * 武装动画 ⇒ 几何当场恢复、零在途条目。 */
    XWidget_hide((XWidget*)d1);
    XQ_CHECK(mw->m_dockAnims == NULL);
    XWidget_show((XWidget*)d1);
    XQ_EQ_I64(XWidget_height((XWidget*)d1), h1);
    XQ_EQ_I64(XWidget_height((XWidget*)d2), h2);
    XQ_CHECK(mw->m_dockAnims == NULL);
    /* 浮出/回归（程序化 setFloating 两跳）：同样直贴。 */
    XDockWidget_setFloating(d1, true);
    XDockWidget_setFloating(d1, false);
    XQ_CHECK(mw->m_dockAnims == NULL);

    XClassDelete((XClass*)mw); /* 面板/内容随主窗级联释放 */
}

/* ==================== ⑫ GroupedDragging 拖链门（SP-08b 闭环锁） =======
 * 对标 Qt 6.8 QDockWidgetPrivate::mouseMoveEvent（qdockwidget.cpp:1000
 * `const DragScope scope = isTabbed() ? DragScope::Group
 *  : DragScope::Widget;`）→ QMainWindowLayout::unplug
 * （qmainwindowlayout.cpp:2839-2905：`scope==Group &&
 * dockOptions & GroupedDragging && path.size()>3` 才 unplugGroup，
 * :2784-2802）：GroupedDragging 关闭时同一标题条手势必须回落单面板
 * 浮出；开启时同页签组整组拔出成容器，且容器随行标志在松手收口后
 * 清位。本用例从 XDockWidget 拖动链直接锁开关两向（XMainWindow
 * 侧另有 groupedDragging* 用例锁容器/落位语义）。 */

/** @brief 带全局坐标/修饰键的合成鼠标注入（与 XMainWindowAlignTest 的
 *         xmwTestDockPointer 同款路径）。 */
static void xdwTestPointer(XWidget* w, XEventType type,
                           XMouseButton button, XKeyboardModifier mods,
                           XMouseButton buttons, int globalX, int globalY)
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

/** @brief 面板标题条按下点全局坐标（标题条带内取 (20,10)）。 */
static XPoint xdwTestTitlePress(XWidget* w)
{
    XPoint zero;
    XPoint org;
    XPoint_init(&zero, 0, 0);
    org = XWidget_mapToGlobal(w, &zero);
    XPoint_init(&org, org.x + 20, org.y + 10);
    return org;
}

XQ_TEST(XDockWidget, groupedDraggingGateFromTitleBarDrag)
{
    /* ---- A. GroupedDragging 关：同手势单面板浮出、不建容器 ---- */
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
        /* 缺省 0x05（AnimatedDocks | AllowTabbedDocks），无 Grouped。 */
        XQ_EQ_I64(XMainWindow_dockOptions(mw) &
                      (int)XMainWindowDockOption_GroupedDragging, 0);
        XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                                  (XWidget*)d1);
        XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                                  (XWidget*)d2);
        XMainWindow_tabifyDockWidget(mw, d1, d2);
        press = xdwTestTitlePress((XWidget*)d2);
        xdwTestPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                       XMouseButton_LeftButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x, press.y);
        XThread_msleep(20);
        xdwTestPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_MOVE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x + 200, press.y);
        /* 门关闭：无组容器、无随行标志，被拖面板自身浮出；余员留主窗。 */
        XQ_EQ_I64(XVector_size_base(
                      (const XContainer*)mw->m_dockFloatGroups), 0);
        XQ_CHECK(d2->m_groupWindow == NULL);
        XQ_CHECK(XDockWidget_isFloating(d2));
        XQ_CHECK(XWidget_parentWidget((XWidget*)d2) == NULL);
        XQ_CHECK(XWidget_parentWidget((XWidget*)d1) == (XWidget*)mw);
        XQ_CHECK(!XDockWidget_isFloating(d1));
        XQ_CHECK(XWidget_isVisible((XWidget*)d1));
        /* 松手到宿主外：保持单浮窗，仍无容器。 */
        rel = press;
        rel.x += 200;
        rel.y += 500;
        XThread_msleep(20);
        xdwTestPointer((XWidget*)d2, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_NoButton, rel.x, rel.y);
        XQ_EQ_I64(XVector_size_base(
                      (const XContainer*)mw->m_dockFloatGroups), 0);
        XClassDelete((XClass*)d1);
        XClassDelete((XClass*)d2);
        XClassDelete((XClass*)mw);
    }

    /* ---- B. GroupedDragging 开：整组拔出成容器，松手清随行标志 ---- */
    {
        XMainWindow* mw = XMainWindow_create(NULL, 0);
        XDockWidget *d3, *d4;
        XWidget* container;
        XPoint press;
        XPoint rel;
        XQ_REQUIRE(mw != NULL);
        XWidget_setGeometry((XWidget*)mw, 0, 0, 600, 450);
        XWidget_show((XWidget*)mw);
        d3 = XDockWidget_create("d3", NULL, 0);
        d4 = XDockWidget_create("d4", NULL, 0);
        XQ_REQUIRE(d3 && d4);
        XMainWindow_setDockOptions(mw,
            (int)XMainWindowDockOption_AnimatedDocks |
            (int)XMainWindowDockOption_AllowTabbedDocks |
            (int)XMainWindowDockOption_GroupedDragging);
        XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                                  (XWidget*)d3);
        XMainWindow_addDockWidget(mw, (int)XDockWidgetArea_Left,
                                  (XWidget*)d4);
        XMainWindow_tabifyDockWidget(mw, d3, d4);
        press = xdwTestTitlePress((XWidget*)d4);
        xdwTestPointer((XWidget*)d4, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                       XMouseButton_LeftButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x, press.y);
        XThread_msleep(20);
        xdwTestPointer((XWidget*)d4, XEVENT_TYPE_MOUSE_MOVE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_LeftButton, press.x + 200, press.y);
        XQ_EQ_I64(XVector_size_base(
                      (const XContainer*)mw->m_dockFloatGroups), 1);
        container = XVector_At_Base(mw->m_dockFloatGroups, 0, XWidget*);
        XQ_REQUIRE(container != NULL);
        XQ_CHECK(d4->m_groupWindow == container);
        XQ_CHECK(XWidget_parentWidget((XWidget*)d3) == container);
        XQ_CHECK(XWidget_parentWidget((XWidget*)d4) == container);
        XQ_CHECK(!XDockWidget_isFloating(d3));
        XQ_CHECK(!XDockWidget_isFloating(d4));
        XQ_CHECK(XWidget_isWindow(container));
        XQ_CHECK(XWidget_isVisible(container));
        /* 松手到宿主外：组保持浮动，随行标志清位（成员不丢）。 */
        rel = press;
        rel.x += 200;
        rel.y += 500;
        XThread_msleep(20);
        xdwTestPointer((XWidget*)d4, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                       XMouseButton_NoButton, XKeyboardModifier_NoModifier,
                       XMouseButton_NoButton, rel.x, rel.y);
        XQ_CHECK(d4->m_groupWindow == NULL);
        XQ_EQ_I64(XVector_size_base(
                      (const XContainer*)mw->m_dockFloatGroups), 1);
        XQ_CHECK(XWidget_parentWidget((XWidget*)d3) == container);
        XQ_CHECK(XWidget_parentWidget((XWidget*)d4) == container);
        XClassDelete((XClass*)d3);
        XClassDelete((XClass*)d4);
        XClassDelete((XClass*)mw);
    }
}
#endif /* XMAINWINDOW_ON */

#endif /* XGUI_ON && XWIDGET_ON && XDOCKWIDGET_ON */
