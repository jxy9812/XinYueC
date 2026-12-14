/**
 * @file       XMdiAreaAlignTest.c
 * @brief      XMdiArea / XMdiSubWindow × Qt 6.8 QMdiArea / QMdiSubWindow
 *             对齐契约测试。
 * @details    对齐依据：/opt/Qt/6.8.3/gcc_64/include/QtWidgets/qmdiarea.h、
 *             qmdisubwindow.h 与 Qt 6.8 源码 src/widgets/widgets/qmdiarea.cpp
 *             （jsdelivr v6.8.0 原文）。关键行为用本机 Qt 6.8.0
 *             （QT_QPA_PLATFORM=offscreen）探针实测 + 源码对照：
 *             - addSubWindow(普通控件) 新建 QMdiSubWindow 并置
 *               WA_DeleteOnClose（qmdiarea.cpp:1962），返回该子窗；
 *               **不 show、不激活、不发 subWindowActivated**
 *               （qmdiarea.cpp:1944-1977；Qt 惯例调用方
 *               `addSubWindow(widget)->show()`，tst_qmdiarea.cpp:322/
 *               1007），激活推迟到区域 showEvent（qmdiarea.cpp:
 *               2399-2401 activateCurrentWindow → currentSubWindow
 *               回退项）；
 *             - addSubWindow(已是 QMdiSubWindow) **直接接管**、不新建外壳、
 *               不动内容件；重复加入只告警并原样返回
 *               （qmdiarea.cpp:1949-1957，探针 count=1 ret==sw）；
 *             - removeSubWindow(**子窗口**) 只 setParent(nullptr) + 移出
 *               列表，**不删除对象**（qmdiarea.cpp:1984-1999，探针
 *               alive=1 parent=(nil) count=0）；
 *             - closeAllSubWindows 逐窗 close()：忽略关闭事件的保持打开
 *               （Qt 文档），内部创建者（WA_DeleteOnClose）随后被删除；
 *               活动窗关闭后发 subWindowActivated(nullptr)
 *               （探针 closeAll 后 sig=1、count=0、alive=0）；
 *             - removeSubWindow(**内容控件**) 只 `child->setWidget(nullptr)`
 *               ——子窗口**保留**在 subWindowList（qmdiarea.cpp:2004-2016
 *               与官方文档；探针 count 仍 3、child->widget()==nullptr、
 *               content->parentWidget()==nullptr、子窗仍可见）；
 *             - subWindowList(WindowOrder)（qmdiarea.cpp:1344-1391；探针）：
 *               CreationOrder=[a,b,c]；StackingOrder 随 raise 变化
 *               （activate(a) 后 [b,c,a]、raise(a) 后 [c,b,a]）；
 *               ActivationHistoryOrder 由旧到新（激活 a 后 [b,c,a]、
 *               再激活 b 后 [c,a,b]）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XMDIAREA_ON

#include "XMdiArea.h"
#include "XWidget.h"
#include "XWidget_Protected.h"
#include "XObject.h"
#include "XClass.h"
#include "XVarList.h"
#include "XContainer.h"
#include "XVector.h"
#include "XCoreApplication.h"
#include "XEventLoop.h"
#include "XStringUtils.h" /* XStrcmp（页签条类名指纹）。 */
#include "XBrush.h"       /* P3-54 背景画刷断言。 */
#include "XImage.h"       /* 绘制锁：XImage_pixel 取后台帧像素。 */
#if XTABBAR_ON
#include "XTabBar.h"
#endif
#if XGUIAPPLICATION_ON
#include "XGuiApplication.h"
#endif
#if XSCREEN_ON
#include "XScreen.h"
#endif

/* ==================== 信号采样 ==================== */

static int g_maActivated;
static XMdiSubWindow* g_maLastActivated;

static void xmaTestReset(void)
{
    g_maActivated = 0;
    g_maLastActivated = NULL;
}

static void xmaTestActivatedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XMdiSubWindow*, window);
    ++g_maActivated;
    g_maLastActivated = (XMdiSubWindow*)window;
}

static void xmaTestConnect(XMdiArea* area)
{
    XObject_connect((XObject*)area, XSignal(XMdiArea_subWindowActivated_signal),
                      (XObject*)area, xmaTestActivatedSlot,
                      XConnectionType_Direct);
}

/* ==================== ① 子窗加入与激活 ==================== */

/* Qt：addSubWindow **不 show、不激活、不发 subWindowActivated**
 * （qmdiarea.cpp:1944-1977 只 appendChild + 归还焦点；tst_qmdiarea
 * 的惯例是调用方 `addSubWindow(widget)->show()`，如 tst:322/1007），
 * 激活推迟到区域 showEvent 的 activateCurrentWindow
 * （qmdiarea.cpp:2399-2401，取 currentSubWindow 的回退项=最近登记）。
 * 旧行为「add 即 show + setActive + 发信号」由此用例杀死。 */
XQ_TEST(XMdiArea, addSubWindowStaysHiddenUntilShow)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XWidget* c1;
    XWidget* c2;
    XMdiSubWindow* sw1;
    XMdiSubWindow* sw2;
    XQ_REQUIRE(area != NULL);
    c1 = XWidget_create(NULL, 0);
    c2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(c1 != NULL && c2 != NULL);

    xmaTestReset();
    xmaTestConnect(area);

    sw1 = XMdiArea_addSubWindow(area, c1);
    XQ_CHECK_PTR(sw1);
    XQ_EQ_I64(XMdiArea_subWindowCount(area), 1);
    /* 不自动激活：activeSubWindow 不变（NULL）、不发信号。 */
    XQ_CHECK(XMdiArea_activeSubWindow(area) == NULL);
    XQ_EQ_I64(g_maActivated, 0);
    /* 子窗保持隐藏（Qt：addSubWindow 不 show；显式隐藏位未置但从未
     * show，故不随「已隐藏」混淆——此处区域未显示，isHidden 假 +
     * m_visible 假）。 */
    XQ_CHECK(!XWidget_isVisible((XWidget*)sw1));
    /* currentSubWindow 的回退项 = 最近登记（indicesToActivatedChildren
     * 首项，qmdiarea.cpp:1773-1778）。 */
    XQ_CHECK(XMdiArea_currentSubWindow(area) == sw1);
    XQ_CHECK(XMdiSubWindow_widget(sw1) == c1);
    /* 归属反查（Qt QMdiSubWindow::mdiArea）。 */
    XQ_CHECK(XMdiSubWindow_mdiArea(sw1) == area);

    sw2 = XMdiArea_addSubWindow(area, c2);
    XQ_CHECK_PTR(sw2);
    XQ_EQ_I64(XMdiArea_subWindowCount(area), 2);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == NULL);
    XQ_EQ_I64(g_maActivated, 0);
    XQ_CHECK(sw1 != sw2);
    /* 回退项跟随最近登记：sw2。 */
    XQ_CHECK(XMdiArea_currentSubWindow(area) == sw2);
    /* subWindowList 借用指针：长度随登记变化。 */
    {
        const XVector* list = XMdiArea_subWindowList(area);
        XQ_CHECK_PTR(list);
        if (list) XQ_EQ_I64((long long)XVector_size_base(
                                (const XContainer*)list), 2);
    }

    /* 区域 show ⇒ 激活推迟到这里（qmdiarea.cpp:2399-2401）：
     * activateCurrentWindow 取回退项 sw2 并发 subWindowActivated(sw2)。 */
    XWidget_show((XWidget*)area);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == sw2);
    XQ_EQ_I64(g_maActivated, 1);
    XQ_CHECK(g_maLastActivated == sw2);
    /* 子窗随父链显示（从未显式隐藏）。 */
    XQ_CHECK(XWidget_isVisible((XWidget*)sw1));
    XQ_CHECK(XWidget_isVisible((XWidget*)sw2));

    /* 显式激活切换：aboutToActivate/activated 由 setActiveSubWindow 驱动。 */
    XMdiArea_setActiveSubWindow(area, sw1);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == sw1);
    XQ_EQ_I64(g_maActivated, 2);
    XQ_CHECK(g_maLastActivated == sw1);

    /* setActiveSubWindow(NULL) → 失活并发 subWindowActivated(NULL)。 */
    XMdiArea_setActiveSubWindow(area, NULL);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == NULL);
    XQ_EQ_I64(g_maActivated, 3);
    XQ_CHECK(g_maLastActivated == NULL);

    XClassDelete((XClass*)area); /* 子窗与内容随之级联释放 */
}

/* setActiveSubWindow 空表/非成员拒绝（2026-12-10 lane MAINWIN-MDI-MENU）：
 * Qt qmdiarea.cpp:1805-1822 —— `!window` 走失活；非空时先查
 * `d->childWindows.isEmpty()`（qWarning "workspace is empty"），再查
 * `d->childWindows.indexOf(window) == -1`（qWarning "window is not inside
 * workspace"），两者都直接 return（不激活、不发 subWindowActivated）。
 * 旧实现不查成员表 ⇒ 任意指针都会被激活并置顶。 */
XQ_TEST(XMdiArea, setActiveSubWindowRejectsNonMember)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XMdiSubWindow* intruder;
    XMdiSubWindow* sw1;
    XWidget* c1;

    XQ_REQUIRE(area != NULL);
    intruder = XMdiSubWindow_create(NULL, 0);
    XQ_REQUIRE(intruder != NULL);

    xmaTestReset();
    xmaTestConnect(area);

    /* ① 空工作区：任何窗口都不激活，零状态变化/零信号。 */
    XMdiArea_setActiveSubWindow(area, intruder);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == NULL);
    XQ_EQ_I64(g_maActivated, 0);

    /* ② 有成员时传非成员：当前活动窗保持、不发信号、非成员不被登记。 */
    c1 = XWidget_create(NULL, 0);
    XQ_REQUIRE(c1 != NULL);
    sw1 = XMdiArea_addSubWindow(area, c1);
    XQ_REQUIRE(sw1 != NULL);
    XWidget_show((XWidget*)area); /* showEvent 激活回退项 sw1 */
    XQ_CHECK(XMdiArea_activeSubWindow(area) == sw1);
    xmaTestReset();
    XMdiArea_setActiveSubWindow(area, intruder);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == sw1);
    XQ_EQ_I64(g_maActivated, 0);
    /* 非成员保持独立窗（未被置顶/未被区域接管）。 */
    XQ_CHECK(XMdiSubWindow_mdiArea(intruder) == NULL);

    XClassDelete((XClass*)intruder);
    XClassDelete((XClass*)area); /* sw1/c1 随父链级联释放 */
}

/* ==================== ② 接管既有子窗口（Qt qobject_cast 分支） ========= */

XQ_TEST(XMdiArea, addExistingSubWindowIsAdopted)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XMdiSubWindow* sw;
    XWidget* content;
    XMdiSubWindow* ret;
    XQ_REQUIRE(area != NULL);
    sw = XMdiSubWindow_create(NULL, 0);
    content = XWidget_create(NULL, 0);
    XQ_REQUIRE(sw != NULL && content != NULL);
    XMdiSubWindow_setWidget(sw, content);
    XMdiSubWindow_setWindowTitle_2(sw, "adopted");

    /* Qt：传入已是子窗口 ⇒ 直接接管（返回同一对象、不新建外壳）。 */
    ret = XMdiArea_addSubWindow(area, (XWidget*)sw);
    XQ_CHECK(ret == sw);
    XQ_EQ_I64(XMdiArea_subWindowCount(area), 1);
    /* 内容件不受接管流程影响（Qt 不调 setWidget）。 */
    XQ_CHECK(XMdiSubWindow_widget(sw) == content);
    XQ_EQ_STR(XMdiSubWindow_windowTitle_2(sw), "adopted");
    XQ_CHECK(XMdiSubWindow_mdiArea(sw) == area);

    /* 重复加入：原样返回、不产生第二条（qmdiarea.cpp:1951-1954）。 */
    XQ_CHECK(XMdiArea_addSubWindow(area, (XWidget*)sw) == sw);
    XQ_EQ_I64(XMdiArea_subWindowCount(area), 1);

    /* 接管来的子窗**不带** DeleteOnClose：closeAllSubWindows 只隐藏它、
     * 仍留在 subWindowList 里（本机 Qt 6.8 实测：用户自建
     * QMdiSubWindow 加入后 close 返回 1、对象存活、count 不变）。 */
    XMdiArea_closeAllSubWindows(area);
    XQ_EQ_I64(XMdiArea_subWindowCount(area), 1);
    XQ_CHECK(XWidget_isHidden((XWidget*)sw));
    XQ_CHECK(XMdiSubWindow_widget(sw) == content);
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);

    XClassDelete((XClass*)area);
}

/* ==================== ③ removeSubWindow(子窗口)：摘链不删除 ============ */

XQ_TEST(XMdiArea, removeSubWindowDetachesWithoutDeleting)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XMdiSubWindow* sw;
    XWidget* content;
    XQ_REQUIRE(area != NULL);
    content = XWidget_create(NULL, 0);
    XQ_REQUIRE(content != NULL);
    sw = XMdiArea_addSubWindow(area, content);
    XQ_REQUIRE(sw != NULL);
    XQ_EQ_I64(XMdiArea_subWindowCount(area), 1);
    /* addSubWindow 不激活（qmdiarea.cpp:1944-1977）。 */
    XQ_CHECK(XMdiArea_activeSubWindow(area) == NULL);

    /* Qt：removeSubWindow(QMdiSubWindow*) → setParent(nullptr) + 移出列表，
     * **不删除对象**；随后判空/解引用均安全（探针 alive=1 parent=(nil)）。 */
    XMdiArea_removeSubWindow(area, (XWidget*)sw);
    XQ_EQ_I64(XMdiArea_subWindowCount(area), 0);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == NULL);
    XQ_CHECK(XWidget_parentWidget((XWidget*)sw) == NULL);
    XQ_CHECK(XMdiSubWindow_mdiArea(sw) == NULL);
    XQ_CHECK(XMdiSubWindow_widget(sw) == content); /* 内容件随之保留 */

    /* 对象仍归调用方：必须自行释放（Qt 文档「never actually deleted」）。 */
    XClassDelete((XClass*)sw);

    /* 未登记的子窗口：Qt 告警后返回，不动作。 */
    sw = XMdiSubWindow_create(NULL, 0);
    XQ_REQUIRE(sw != NULL);
    XMdiArea_removeSubWindow(area, (XWidget*)sw);
    XQ_EQ_I64(XMdiArea_subWindowCount(area), 0);
    XClassDelete((XClass*)sw);

    XClassDelete((XClass*)area);
}

/* ==================== ④ closeAllSubWindows：走关闭事件 + 活动窗收口 ===== */

XQ_TEST(XMdiArea, closeAllSubWindowsUsesCloseEvent)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XMdiSubWindow* sw1;
    XMdiSubWindow* sw2;
    XQ_REQUIRE(area != NULL);
    sw1 = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    sw2 = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    XQ_REQUIRE(sw1 != NULL && sw2 != NULL);

    xmaTestReset();
    xmaTestConnect(area);

    /* addSubWindow 不激活（qmdiarea.cpp:1944-1977）⇒ 没有活动窗，
     * closeAll 关闭全部也不发 resetActiveWindow 的
     * subWindowActivated(nullptr)（Qt 的 resetActiveWindow 只在 active
     * 被清时发射，qmdiarea.cpp:1055-1078；旧行为 add 即激活时这里会
     * 发 1 条）。 */
    XMdiArea_closeAllSubWindows(area);
    /* 内部创建的子窗带 DeleteOnClose：列表清空（Qt WA_DeleteOnClose 同）；
     * 关闭事件被接受后对象走延迟删除——先冲刷，避免延迟事件悬垂。 */
    XQ_EQ_I64(XMdiArea_subWindowCount(area), 0);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == NULL);
    XQ_EQ_I64(g_maActivated, 0);
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);

    /* 关闭被拒绝（closeEvent ignore）的子窗保持登记：借一个自定义子窗
     * 无法在本用例内派生，故以「空区域重复 closeAll 幂等」验证无副作用
     * 的分支。 */
    XMdiArea_closeAllSubWindows(area);
    XQ_EQ_I64(XMdiArea_subWindowCount(area), 0);
    XQ_EQ_I64(g_maActivated, 0);

    /* 对照：先显式激活再 closeAll ⇒ 活动窗被关闭后发
     * subWindowActivated(nullptr)（resetActiveWindow 收口）。 */
    sw1 = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    XQ_REQUIRE(sw1 != NULL);
    XMdiArea_setActiveSubWindow(area, sw1);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == sw1);
    xmaTestReset();
    XMdiArea_closeAllSubWindows(area);
    XQ_EQ_I64(XMdiArea_subWindowCount(area), 0);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == NULL);
    XQ_EQ_I64(g_maActivated, 1);
    XQ_CHECK(g_maLastActivated == NULL);
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);

    XClassDelete((XClass*)area);
}

/* ==================== ⑤ 视图模式 / 区域选项默认值 ====================== */

XQ_TEST(XMdiArea, viewModeAndOptions)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XQ_REQUIRE(area != NULL);

    XQ_EQ_I64(XMdiArea_viewMode(area), XMdiAreaViewMode_SubWindowView);
    XQ_EQ_I64(XMdiArea_activationOrder(area),
              XMdiAreaWindowOrder_CreationOrder);
    XQ_CHECK(!XMdiArea_documentMode(area));
    XQ_CHECK(!XMdiArea_tabsMovable(area));
    XQ_CHECK(!XMdiArea_tabsClosable(area));
    XQ_CHECK(!XMdiArea_testOption(
        area, XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation));

    XMdiArea_setViewMode(area, XMdiAreaViewMode_TabbedView);
    XQ_EQ_I64(XMdiArea_viewMode(area), XMdiAreaViewMode_TabbedView);
    XMdiArea_setDocumentMode(area, true);
    XQ_CHECK(XMdiArea_documentMode(area));
    XMdiArea_setTabsClosable(area, true);
    XQ_CHECK(XMdiArea_tabsClosable(area));
    XMdiArea_setOption(area,
                       XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation,
                       true);
    XQ_CHECK(XMdiArea_testOption(
        area, XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation));
    XMdiArea_setOption(area,
                       XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation,
                       false);
    XQ_CHECK(!XMdiArea_testOption(
        area, XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation));

    XClassDelete((XClass*)area);
}

/* ==================== ⑥ removeSubWindow(内容控件)：子窗保留 ============ */

XQ_TEST(XMdiArea, removeSubWindowOfContentKeepsSubWindow)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XWidget* content;
    XMdiSubWindow* sw;
    XQ_REQUIRE(area != NULL);
    content = XWidget_create(NULL, 0);
    XQ_REQUIRE(content != NULL);
    sw = XMdiArea_addSubWindow(area, content);
    XQ_REQUIRE(sw != NULL);
    XQ_EQ_I64(XMdiArea_subWindowCount(area), 1);

    /* Qt 6.8（qmdiarea.cpp:2004-2016 + 官方文档）：传入内容控件只
     * `child->setWidget(nullptr)` —— 子窗**保留**在 subWindowList、
     * 内容件摘链交还调用方、活动窗不变。本机探针 count 仍 3、
     * child->widget()==nullptr、content->parentWidget()==nullptr、
     * 子窗仍可见。（addSubWindow 不激活 ⇒ 活动窗保持 NULL。） */
    XMdiArea_removeSubWindow(area, content);
    XQ_EQ_I64(XMdiArea_subWindowCount(area), 1);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == NULL);
    XQ_CHECK(XMdiSubWindow_widget(sw) == NULL);
    XQ_CHECK(XWidget_parentWidget(content) == NULL);
    XQ_CHECK(XWidget_parentWidget((XWidget*)sw) != NULL);
    XQ_CHECK(!XWidget_isHidden((XWidget*)sw));
    {
        const XVector* list = XMdiArea_subWindowList(area);
        XQ_CHECK(list && XVector_size_base((const XContainer*)list) == 1);
    }

    /* 未知内容控件：不动作（Qt 告警后返回）。 */
    {
        XWidget* stray = XWidget_create(NULL, 0);
        XQ_REQUIRE(stray != NULL);
        XMdiArea_removeSubWindow(area, stray);
        XQ_EQ_I64(XMdiArea_subWindowCount(area), 1);
        XClassDelete((XClass*)stray);
    }

    XClassDelete((XClass*)content); /* 内容件归调用方 */
    XClassDelete((XClass*)area);    /* 子窗随区域级联释放 */
}

/* ==================== ⑦ subWindowList(WindowOrder) ==================== */

/** @brief 子窗口在列表中的下标；不在列表返回 -1。 */
static int xmaListIndex(const XVector* list, const XMdiSubWindow* sw)
{
    int64_t i;
    int64_t n;
    if (!list || !sw) return -1;
    n = XVector_size_base((const XContainer*)list);
    for (i = 0; i < n; ++i) {
        XMdiSubWindow** slot = (XMdiSubWindow**)XVector_at_base(list, i);
        if (slot && *slot == sw) return (int)i;
    }
    return -1;
}

XQ_TEST(XMdiArea, subWindowListOrders)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XMdiSubWindow* a;
    XMdiSubWindow* b;
    XMdiSubWindow* c;
    XVector* list;
    XQ_REQUIRE(area != NULL);
    a = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    b = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    c = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    XQ_REQUIRE(a != NULL && b != NULL && c != NULL);

    /* CreationOrder（缺省）：登记顺序 a,b,c（探针同）。 */
    list = XMdiArea_subWindowList_2(area, XMdiAreaWindowOrder_CreationOrder);
    XQ_CHECK_PTR(list);
    if (list) {
        XQ_EQ_I64((long long)XVector_size_base((const XContainer*)list), 3);
        XQ_EQ_I64(xmaListIndex(list, a), 0);
        XQ_EQ_I64(xmaListIndex(list, b), 1);
        XQ_EQ_I64(xmaListIndex(list, c), 2);
        XClassDelete((XClass*)list);
    }
    /* 无参 subWindowList 是 CreationOrder 的借用版（同序）。 */
    {
        const XVector* borrow = XMdiArea_subWindowList(area);
        XQ_EQ_I64(xmaListIndex(borrow, a), 0);
        XQ_EQ_I64(xmaListIndex(borrow, c), 2);
    }

    /* StackingOrder：叠加次序（探针 add a,b,c 后 [a,b,c]）。 */
    list = XMdiArea_subWindowList_2(area, XMdiAreaWindowOrder_StackingOrder);
    XQ_CHECK_PTR(list);
    if (list) {
        XQ_EQ_I64((long long)XVector_size_base((const XContainer*)list), 3);
        XQ_EQ_I64(xmaListIndex(list, a), 0);
        XQ_EQ_I64(xmaListIndex(list, b), 1);
        XQ_EQ_I64(xmaListIndex(list, c), 2);
        XClassDelete((XClass*)list);
    }

    /* ActivationHistoryOrder：由旧到新（探针 add a,b,c → [a,b,c]）。 */
    list = XMdiArea_subWindowList_2(area,
                                    XMdiAreaWindowOrder_ActivationHistoryOrder);
    XQ_CHECK_PTR(list);
    if (list) {
        XQ_EQ_I64(xmaListIndex(list, a), 0);
        XQ_EQ_I64(xmaListIndex(list, b), 1);
        XQ_EQ_I64(xmaListIndex(list, c), 2);
        XClassDelete((XClass*)list);
    }

    /* 激活 a：置顶后 StackingOrder = [b,c,a]；激活史 = [b,c,a]
     * （探针 activate-a stacking/activation 均为 b c a）。 */
    XMdiArea_setActiveSubWindow(area, a);
    list = XMdiArea_subWindowList_2(area, XMdiAreaWindowOrder_StackingOrder);
    if (list) {
        XQ_EQ_I64(xmaListIndex(list, b), 0);
        XQ_EQ_I64(xmaListIndex(list, c), 1);
        XQ_EQ_I64(xmaListIndex(list, a), 2);
        XClassDelete((XClass*)list);
    } else {
        XQ_CHECK_PTR(list);
    }
    list = XMdiArea_subWindowList_2(area,
                                    XMdiAreaWindowOrder_ActivationHistoryOrder);
    if (list) {
        XQ_EQ_I64(xmaListIndex(list, b), 0);
        XQ_EQ_I64(xmaListIndex(list, c), 1);
        XQ_EQ_I64(xmaListIndex(list, a), 2);
        XClassDelete((XClass*)list);
    } else {
        XQ_CHECK_PTR(list);
    }

    /* 再激活 b：激活史 = [c,a,b]（探针 activate-b activation 同）。 */
    XMdiArea_setActiveSubWindow(area, b);
    list = XMdiArea_subWindowList_2(area,
                                    XMdiAreaWindowOrder_ActivationHistoryOrder);
    if (list) {
        XQ_EQ_I64(xmaListIndex(list, c), 0);
        XQ_EQ_I64(xmaListIndex(list, a), 1);
        XQ_EQ_I64(xmaListIndex(list, b), 2);
        XClassDelete((XClass*)list);
    } else {
        XQ_CHECK_PTR(list);
    }

    /* raise(a)：StackingOrder = [c,b,a]（探针 raise-a 同）。 */
    XWidget_raise((XWidget*)a);
    list = XMdiArea_subWindowList_2(area, XMdiAreaWindowOrder_StackingOrder);
    if (list) {
        XQ_EQ_I64(xmaListIndex(list, c), 0);
        XQ_EQ_I64(xmaListIndex(list, b), 1);
        XQ_EQ_I64(xmaListIndex(list, a), 2);
        XClassDelete((XClass*)list);
    } else {
        XQ_CHECK_PTR(list);
    }

    XClassDelete((XClass*)area);
}

/* ==================== ⑧ activateNext/Previous 按激活顺序选序 =========== */

XQ_TEST(XMdiArea, activationOrderDrivesNextPrevious)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XMdiSubWindow* a;
    XMdiSubWindow* b;
    XMdiSubWindow* c;
    XQ_REQUIRE(area != NULL);
    a = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    b = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    c = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    XQ_REQUIRE(a != NULL && b != NULL && c != NULL);

    /* 无活动窗：Qt 取列表末项为当前再步进
     * （探针 no-active next→a、no-active prev→b）。 */
    XMdiArea_setActiveSubWindow(area, NULL);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == NULL);
    XMdiArea_activateNextSubWindow(area);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == a);
    XMdiArea_setActiveSubWindow(area, NULL);
    XMdiArea_activatePreviousSubWindow(area);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == b);

    /* 有活动窗（creation 顺序）：b 的前一个是 a、后一个是 c。 */
    XMdiArea_setActiveSubWindow(area, b);
    XMdiArea_activatePreviousSubWindow(area);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == a);
    XMdiArea_activateNextSubWindow(area);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == b);

    XClassDelete((XClass*)area);
}

/* ==================== ⑨ AreaOption 位值与 Qt 一致（P0-51） ============== */
/* Qt 6.8 qmdiarea.h:36-38：AreaOption 只有
 * DontMaximizeSubWindowOnActivation = 0x1；X 原先本位 0x2、另有一个
 * 独占 0x1 的 AllowTabbedView（Qt 无此选项——页签是 ViewMode）。 */

XQ_TEST(XMdiArea, areaOptionBitsMatchQt)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XQ_REQUIRE(area != NULL);

    XQ_EQ_I64(XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation, 0x1);
    /* 缺省无该位（Qt 构造 options=nullptr 位集为空）。 */
    XQ_CHECK(!XMdiArea_testOption(
        area, XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation));
    /* 按 Qt 位值 0x1 设置必须生效（旧实现会落到 AllowTabbedView 位）。 */
    XMdiArea_setOption(area,
                       XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation,
                       true);
    XQ_CHECK(XMdiArea_testOption(
        area, XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation));
    XMdiArea_setOption(area,
                       XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation,
                       false);
    XQ_CHECK(!XMdiArea_testOption(
        area, XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation));
    XQ_CHECK(!XMdiArea_testOption(NULL,
                                  XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation));
    XMdiArea_setOption(NULL, 0x1, true);

    XClassDelete((XClass*)area);
}

/* ==================== ⑩ addSubWindow_2 的 flags 形参（P0-52） =========== */
/* Qt qmdiarea.cpp:1944-1975：普通控件路径 `new QMdiSubWindow(viewport(),
 * windowFlags)`；已子窗路径 `setParent(viewport(), windowFlags ?
 * windowFlags : child->windowFlags())` 后做类型位规范化。 */

XQ_TEST(XMdiArea, addSubWindowFlagsOverload)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XWidget* c1;
    XWidget* c2;
    XMdiSubWindow* plain;
    XMdiSubWindow* framed;
    XQ_REQUIRE(area != NULL);
    c1 = XWidget_create(NULL, 0);
    c2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(c1 != NULL && c2 != NULL);

    /* flags=0：与既有入口等价（无 Frameless 位、类型位为 SubWindow）。 */
    plain = XMdiArea_addSubWindow_2(area, c1, 0);
    XQ_REQUIRE(plain != NULL);
    XQ_CHECK((XWidget_windowFlags((XWidget*)plain) &
              (XWidgetFlags)XWindowType_FramelessWindowHint) == 0);
    XQ_EQ_I64((long long)(XWidget_windowFlags((XWidget*)plain) &
                          XWindowType_TypeMask),
              (long long)XWindowType_SubWindow);
    XQ_CHECK(!XWidget_isWindow((XWidget*)plain));

    /* 显式 FramelessWindowHint：透传给新建外壳（Qt 同款）。 */
    framed = XMdiArea_addSubWindow_2(
        area, c2, (XWidgetFlags)XWindowType_FramelessWindowHint);
    XQ_REQUIRE(framed != NULL);
    XQ_CHECK((XWidget_windowFlags((XWidget*)framed) &
              (XWidgetFlags)XWindowType_FramelessWindowHint) != 0);
    XQ_EQ_I64((long long)(XWidget_windowFlags((XWidget*)framed) &
                          XWindowType_TypeMask),
              (long long)XWindowType_SubWindow);
    XQ_EQ_I64(XMdiArea_subWindowCount(area), 2);

    XClassDelete((XClass*)area);
}

/* ==================== ⑪ sizeHint / minimumSizeHint（P3-51/52） ========== */
/* Qt qmdiarea.cpp:1710-1734 sizeHint：主屏 virtualSize×2/(3×(嵌套+1))，
 * 再逐子窗 expandedTo(child->sizeHint())；
 * qmdiarea.cpp:1736-1750 minimumSizeHint：PM 度量 + 基类并集，滚动条
 * 关闭时再并子窗 minimumSizeHint。 */

XQ_TEST(XMdiArea, sizeHintFollowsScreenAndChildren)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XWidget* content;
    XMdiSubWindow* sw;
    XSize hint;
    XSize childHint;
    XSize contentHint;
    int64_t expectW;
    int64_t expectH;
    XQ_REQUIRE(area != NULL);

    /* 空区域：无子窗，提示取主屏公式基值（本测试宿主无主屏 ⇒ (0,0)）。 */
    hint = XWidget_sizeHint_base((const XWidget*)area);
    XQ_CHECK(hint.width >= 0 && hint.height >= 0);

    /* 子窗内容给一个确定的首选尺寸，区域提示必须不窄于子窗提示。 */
    content = XWidget_create(NULL, 0);
    XQ_REQUIRE(content != NULL);
    XSize_init(&contentHint, 300, 200);
    XWidget_setSizeHint(content, &contentHint);
    sw = XMdiArea_addSubWindow(area, content);
    XQ_REQUIRE(sw != NULL);
    childHint = XWidget_sizeHint_base((const XWidget*)sw);
    XQ_CHECK(childHint.width >= 300);
    XQ_CHECK(childHint.height >= 200);
    hint = XWidget_sizeHint_base((const XWidget*)area);
    XQ_CHECK_MSG(hint.width >= childHint.width,
                 "area=%d child=%d", hint.width, childHint.width);
    XQ_CHECK_MSG(hint.height >= childHint.height,
                 "area=%d child=%d", hint.height, childHint.height);

    /* 主屏存在时按 Qt 公式给出基值（本机宿主注册了主屏才断言公式；
     * 无主屏宿主断言 (0,0) 基线）。 */
    {
        XScreen* screen = NULL;
#if XGUIAPPLICATION_ON
        screen = XGuiApplication_primaryScreen();
#endif
        if (screen) {
#if XSCREEN_ON
            XSize virtualSize = XScreen_virtualSize(screen);
            expectW = (int64_t)virtualSize.width * 2 / 3;
            expectH = (int64_t)virtualSize.height * 2 / 3;
            XQ_CHECK_MSG((int64_t)hint.width ==
                             (expectW > childHint.width
                                  ? expectW : childHint.width),
                         "w=%d expect=%lld", hint.width,
                         (long long)(expectW > childHint.width
                                         ? expectW : childHint.width));
            XQ_CHECK_MSG((int64_t)hint.height ==
                             (expectH > childHint.height
                                  ? expectH : childHint.height),
                         "h=%d expect=%lld", hint.height,
                         (long long)(expectH > childHint.height
                                         ? expectH : childHint.height));
#endif
        } else {
            /* 无主屏：基值 (0,0) ⇒ 恰为子窗提示的最大值。 */
            XQ_EQ_I64(hint.width, childHint.width);
            XQ_EQ_I64(hint.height, childHint.height);
        }
    }

    /* 虚表槽已挂：经 XWidget_sizeHint 分派到本类实现（非基类）。 */
    {
        XSize viaBase = XWidget_sizeHint_base((const XWidget*)area);
        XQ_EQ_I64(viaBase.width, hint.width);
        XQ_EQ_I64(viaBase.height, hint.height);
    }

    /* 空指针安全：对外唯一入口是 XWidget 虚分派，NULL 按其口径返回
     * 无效尺寸 (-1,-1)（《api命名风格》*_base 契约收敛后本类不再有
     * 独立公开函数）。 */
    XQ_CHECK(XWidget_sizeHint_base(NULL).width == -1);

    XClassDelete((XClass*)area);
}

XQ_TEST(XMdiArea, minimumSizeHintIncludesChildrenWhenScrollBarsOff)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XWidget* content;
    XMdiSubWindow* sw;
    XSize onHint;
    XSize offHint;
    XQ_REQUIRE(area != NULL);

    content = XWidget_create(NULL, 0);
    XQ_REQUIRE(content != NULL);
    /* 内容件最小提示用 setMinimumSizeHint（XWidget_minimumSizeHint 的
     * 存储位；setMinimumSize 只钳几何、不改提示值）。 */
    {
        XSize contentMin;
        XSize_init(&contentMin, 320, 240);
        XWidget_setMinimumSizeHint(content, &contentMin);
    }
    sw = XMdiArea_addSubWindow(area, content);
    XQ_REQUIRE(sw != NULL);

    /* 缺省策略 AsNeeded ⇒ scrollBarsEnabled=true ⇒ 不并子窗提示。 */
    onHint = XWidget_minimumSizeHint_base((const XWidget*)area);
    /* 关闭两条滚动条 ⇒ 逐子窗并入 minimumSizeHint（标题带 + 内容最小）。 */
    XAbstractScrollArea_setVerticalScrollBarPolicy(
        (XAbstractScrollArea*)area, XScrollBarPolicy_AlwaysOff);
    XAbstractScrollArea_setHorizontalScrollBarPolicy(
        (XAbstractScrollArea*)area, XScrollBarPolicy_AlwaysOff);
    offHint = XWidget_minimumSizeHint_base((const XWidget*)area);
    XQ_CHECK_MSG(offHint.width >= 320,
                 "offW=%d onW=%d", offHint.width, onHint.width);
    XQ_CHECK_MSG(offHint.height >= 240,
                 "offH=%d onH=%d", offHint.height, onHint.height);
    XQ_CHECK(offHint.width >= onHint.width);
    XQ_CHECK(offHint.height >= onHint.height);

    /* 虚表槽已挂（经 XWidget_minimumSizeHint 分派）。 */
    {
        XSize viaBase = XWidget_minimumSizeHint_base((const XWidget*)area);
        XQ_EQ_I64(viaBase.width, offHint.width);
        XQ_EQ_I64(viaBase.height, offHint.height);
    }
    /* 空指针安全同上：XWidget_minimumSizeHint_base(NULL) = (-1,-1)。 */
    XQ_CHECK(XWidget_minimumSizeHint_base(NULL).width == -1);

    XClassDelete((XClass*)area);
}

/* ==================== ⑫ Tabbed 视图页签条（P3-53） ===================== */
/* Qt qmdiarea.cpp:1523-1597：TabbedView 建单一条 QTabBar（页签=子窗，
 * currentChanged → 激活、tabCloseRequested → 关闭该子窗、tabMoved →
 * 子窗表平移），仅活动子窗可见；SubWindowView 撤条恢复平铺。 */

#if XTABBAR_ON
static XTabBar* xmaTestFindTabBar(XWidget* parent)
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

XQ_TEST(XMdiArea, tabbedViewBuildsTabBarAndSyncs)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XMdiSubWindow* sw1;
    XMdiSubWindow* sw2;
    XTabBar* bar;
    XRect before;
    XRect after;
    XQ_REQUIRE(area != NULL);
    XWidget_setGeometry((XWidget*)area, 0, 0, 640, 480);
    sw1 = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    sw2 = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    XQ_REQUIRE(sw1 != NULL && sw2 != NULL);
    /* addSubWindow 不激活（qmdiarea.cpp:1944-1977）；show 区域触发
     * showEvent 的 activateCurrentWindow（qmdiarea.cpp:2399-2401）⇒
     * 最近登记的 sw2 成为活动窗。 */
    XQ_CHECK(XMdiArea_activeSubWindow(area) == NULL);
    XWidget_show((XWidget*)area);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == sw2);
    before = XWidget_geometry((XWidget*)sw2);

    /* 建条前的属性：装配时下发（Qt setViewMode 建条四连发）。
     * [2026-11-22 口径变更] setTabShape 存的是 QTabWidget::TabShape
     * （0=Rounded / 1=Triangular），下发页签条前经
     * XTabBar_shapeFromTabShapePosition(shape, position) 映射；旧断言
     * setTabShape(4) 是直接把 QTabBar::Shape 喂进来的历史口径（新映射
     * 会把它当非法 TabShape 回落 RoundedNorth=0）。此处改用
     * Triangular(1) + 缺省 North ⇒ 期望 QTabBar::Shape=4。 */
    XMdiArea_setTabsClosable(area, true);
    XMdiArea_setTabsMovable(area, true);
    XMdiArea_setDocumentMode(area, true);
    XMdiArea_setTabShape(area, 1);
    XMdiArea_setViewMode(area, XMdiAreaViewMode_TabbedView);
    XQ_EQ_I64(XMdiArea_viewMode(area), XMdiAreaViewMode_TabbedView);

    bar = xmaTestFindTabBar((XWidget*)area);
    XQ_CHECK_PTR(bar);
    if (!bar) {
        XClassDelete((XClass*)area);
        return;
    }
    XQ_EQ_I64(XTabBar_count(bar), 2);
    XQ_CHECK(XTabBar_tabsClosable(bar));
    XQ_CHECK(XTabBar_isMovable(bar));
    XQ_CHECK(XTabBar_documentMode(bar));
    XQ_EQ_I64(XTabBar_shape(bar), 4);
    /* 页签下标 = 子窗 CreationOrder 下标；当前页=活动窗（sw2 → 1）。 */
    XQ_EQ_I64(XTabBar_currentIndex(bar), 1);
    /* 仅活动子窗可见（Qt 页签视图一页一窗）。判据用显式隐藏位：区域
     * 本身未 show 时 isVisible 恒假（父链不可见），isHidden 才是本
     * 机制维护的状态。 */
    XQ_CHECK(!XWidget_isHidden((XWidget*)sw2));
    XQ_CHECK(XWidget_isHidden((XWidget*)sw1));
    XQ_CHECK(!XWidget_isHidden((XWidget*)bar));
    /* 页签条让位：视口上边距 > 0，页签条位于 contentsRect 顶部条带。 */
    {
        XMargins m = XAbstractScrollArea_viewportMargins(
            (const XAbstractScrollArea*)area);
        XQ_CHECK(m.top > 0);
        XQ_CHECK(XWidget_height((XWidget*)bar) == m.top);
    }

    /* 切页签：激活对应子窗（currentChanged 槽）。 */
    XTabBar_setCurrentIndex(bar, 0);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == sw1);
    XQ_CHECK(!XWidget_isHidden((XWidget*)sw1));
    XQ_CHECK(XWidget_isHidden((XWidget*)sw2));

    /* 反方向：setActiveSubWindow 驱动页签下标。 */
    XMdiArea_setActiveSubWindow(area, sw2);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 1);

    /* tabMoved：子窗表同序平移，页签↔子窗映射保持（模拟页签条拖拽
     * 发射的 tabMoved(from,to)，qmdiarea.cpp:766-785）。 */
    {
        const XVector* list = XMdiArea_subWindowList(area);
        XQ_REQUIRE(list && XVector_size_base((const XContainer*)list) == 2);
        XQ_CHECK(XVector_At_Base(list, 0, XMdiSubWindow*) == sw1);
        {
            int fromIdx = 0;
            int toIdx = 1;
            XVarList* args = XVarList_Create(XVar(int, fromIdx),
                                             XVar(int, toIdx));
            XQ_REQUIRE(args != NULL);
            XObject_emitSignal((XObject*)bar,
                               (size_t)XTabBar_tabMoved_signal(bar, 0, 1),
                               args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
        }
        XQ_CHECK(XVector_At_Base(list, 0, XMdiSubWindow*) == sw2);
        XQ_CHECK(XVector_At_Base(list, 1, XMdiSubWindow*) == sw1);
        {
            int fromIdx = 1;
            int toIdx = 0;
            XVarList* args = XVarList_Create(XVar(int, fromIdx),
                                             XVar(int, toIdx));
            XQ_REQUIRE(args != NULL);
            XObject_emitSignal((XObject*)bar,
                               (size_t)XTabBar_tabMoved_signal(bar, 1, 0),
                               args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
        }
    }

    /* 关闭页签：tabCloseRequested(idx) → 关闭该子窗（qmdiarea.cpp:756-764）。
     * 关 0 号（列表已还原为 [sw1, sw2]，即 sw1），余下活动窗 sw2 存活。 */
    {
        int closeIdx = 0;
        XVarList* args = XVarList_Create(XVar(int, closeIdx));
        XQ_REQUIRE(args != NULL);
        XObject_emitSignal((XObject*)bar,
                           (size_t)XTabBar_tabCloseRequested_signal(bar),
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
        XQ_EQ_I64(XMdiArea_subWindowCount(area), 1);
        XQ_EQ_I64(XTabBar_count(bar), 1);
        (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
    }

    /* 切回子窗视图：撤条 + 还边距 + 余窗恢复可见 + 几何回放。 */
    XMdiArea_setViewMode(area, XMdiAreaViewMode_SubWindowView);
    XQ_EQ_I64(XMdiArea_viewMode(area), XMdiAreaViewMode_SubWindowView);
    XQ_CHECK(XWidget_isHidden((XWidget*)bar));
    {
        XMargins m = XAbstractScrollArea_viewportMargins(
            (const XAbstractScrollArea*)area);
        XQ_EQ_I64(m.top, 0);
    }
    XQ_CHECK(!XWidget_isHidden((XWidget*)sw2));
    after = XWidget_geometry((XWidget*)sw2);
    XQ_CHECK_MSG(after.width == before.width && after.height == before.height,
                 "before=%dx%d after=%dx%d", before.width, before.height,
                 after.width, after.height);

    XClassDelete((XClass*)area);
}
#endif /* XTABBAR_ON */

/* ==================== ⑫b Tabbed 视图最大化状态（6380） ================= */
/* Qt 6.8.3 qmdiarea.cpp:1552-1570（setViewMode 的 Tabbed 分支）：进
 * 页签视图时若当前子窗已最大化先 showNormal，置 viewMode 后按
 * DontMaximizeSubWindowOnActivation 决定是否 showMaximized；
 * qmdiarea.cpp:1587-1591（SubWindowView 分支）：切回子窗视图对最大化
 * 的当前子窗 showNormal。页签激活转移由 qmdiarea.cpp:1017-1024 的
 * showActiveWindowMaximized 语义覆盖。 */

#if XTABBAR_ON
XQ_TEST(XMdiArea, tabbedViewMaximizesCurrentSubWindow)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XMdiSubWindow* sw1;
    XMdiSubWindow* sw2;
    XQ_REQUIRE(area != NULL);
    XWidget_setGeometry((XWidget*)area, 0, 0, 640, 480);
    sw1 = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    sw2 = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    XQ_REQUIRE(sw1 != NULL && sw2 != NULL);
    /* show 区域 → showEvent 激活回退项 sw2（qmdiarea.cpp:2399-2401）。 */
    XWidget_show((XWidget*)area);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == sw2);
    XQ_CHECK(!XWidget_isMaximized((XWidget*)sw2));

    /* 进 TabbedView：当前（活动）子窗 showMaximized。 */
    XMdiArea_setViewMode(area, XMdiAreaViewMode_TabbedView);
    XQ_CHECK(XWidget_isMaximized((XWidget*)sw2));
    /* 非活动子窗不跟着升格（只有当前页铺满）。 */
    XQ_CHECK(!XWidget_isMaximized((XWidget*)sw1));

    /* 切回 SubWindowView：因此最大化的当前窗 showNormal。 */
    XMdiArea_setViewMode(area, XMdiAreaViewMode_SubWindowView);
    XQ_CHECK(!XWidget_isMaximized((XWidget*)sw2));
    XQ_CHECK(!XWidget_isMaximized((XWidget*)sw1));
    /* P3-53 几何快照回放仍生效（最大化期间几何未污染退出后的窗口）。 */
    XQ_CHECK(XWidget_width((XWidget*)sw2) < 640);

    XClassDelete((XClass*)area);
}

XQ_TEST(XMdiArea, tabbedViewRespectsDontMaximizeOption)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XMdiSubWindow* sw1;
    XMdiSubWindow* sw2;
    XQ_REQUIRE(area != NULL);
    XWidget_setGeometry((XWidget*)area, 0, 0, 640, 480);
    sw1 = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    sw2 = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    XQ_REQUIRE(sw1 != NULL && sw2 != NULL);
    /* show 区域 → showEvent 激活回退项 sw2（SubWindowView、选项未置，
     * 不触发升格）。 */
    XWidget_show((XWidget*)area);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == sw2);

    /* 选项置位：进 Tabbed 不最大化（qmdiarea.cpp:1563-1565）。 */
    XMdiArea_setOption(
        area, XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation, true);
    XMdiArea_setViewMode(area, XMdiAreaViewMode_TabbedView);
    XQ_EQ_I64(XMdiArea_viewMode(area), XMdiAreaViewMode_TabbedView);
    XQ_CHECK(!XWidget_isMaximized((XWidget*)sw2));
    XQ_CHECK(!XWidget_isMaximized((XWidget*)sw1));

    /* 选项清除后，页签激活转移同样升格新活动窗（Qt
     * showActiveWindowMaximized 语义；本实现补页签视图直接分支）。 */
    XMdiArea_setOption(
        area, XMdiAreaAreaOption_DontMaximizeSubWindowOnActivation, false);
    XMdiArea_setActiveSubWindow(area, sw1);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == sw1);
    XQ_CHECK(XWidget_isMaximized((XWidget*)sw1));
    XQ_CHECK(!XWidget_isMaximized((XWidget*)sw2));

    /* 退出页签视图恢复非最大化。 */
    XMdiArea_setViewMode(area, XMdiAreaViewMode_SubWindowView);
    XQ_CHECK(!XWidget_isMaximized((XWidget*)sw1));

    XClassDelete((XClass*)area);
}

/* Qt 6.8.3 qmdiarea.cpp:1523-1597（setViewMode 全文）：两个分支对子窗
 * 可见性**零操作**（无 show/un-hide）——进 Tabbed 前显式 hide 的子窗
 * 切回 SubWindowView 后仍隐藏，可见位只归调用方（矩阵 7030 行）。
 * 旧实现退出页签视图时无条件 show 全部隐藏子窗，由此用例杀死。 */
#if XTABBAR_ON
XQ_TEST(XMdiArea, viewModeSwitchKeepsExplicitlyHiddenSubWindow)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XMdiSubWindow* sw1;
    XMdiSubWindow* sw2;
    XQ_REQUIRE(area != NULL);
    XWidget_setGeometry((XWidget*)area, 0, 0, 640, 480);
    sw1 = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    sw2 = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    XQ_REQUIRE(sw1 != NULL && sw2 != NULL);
    /* show 区域 → showEvent 激活回退项 sw2（qmdiarea.cpp:2399-2401）；
     * 两子窗随父链显示。 */
    XWidget_show((XWidget*)area);
    XQ_CHECK(XWidget_isVisible((XWidget*)sw1));
    XQ_CHECK(XWidget_isVisible((XWidget*)sw2));

    /* 进 Tabbed 前显式 hide sw1（调用方的可见位，Qt 归调用方）。 */
    XWidget_hide((XWidget*)sw1);
    XMdiArea_setViewMode(area, XMdiAreaViewMode_TabbedView);
    XQ_EQ_I64(XMdiArea_viewMode(area), XMdiAreaViewMode_TabbedView);
    /* 页签机制只显示活动页（sw2）；sw1 显式位保持。 */
    XQ_CHECK(XWidget_isHidden((XWidget*)sw1));
    XQ_CHECK(!XWidget_isHidden((XWidget*)sw2));

    /* 切回 SubWindowView：入场可见的 sw2 恢复平铺；**显式隐藏过的 sw1
     * 保持隐藏**（Qt setViewMode 无 un-hide；旧行为在此 show sw1）。 */
    XMdiArea_setViewMode(area, XMdiAreaViewMode_SubWindowView);
    XQ_CHECK(!XWidget_isHidden((XWidget*)sw2));
    XQ_CHECK(XWidget_isHidden((XWidget*)sw1));
    /* 入场可见者（sw2，页签期被升为最大化）几何按快照回放。 */
    XQ_CHECK(XWidget_width((XWidget*)sw2) < 640);

    /* sw1 的可见位仍归调用方：显式 show 后恢复。 */
    XWidget_show((XWidget*)sw1);
    XQ_CHECK(!XWidget_isHidden((XWidget*)sw1));

    XClassDelete((XClass*)area);
}
#endif /* XTABBAR_ON */

/* ==================== ⑫c 页签形状映射 + West/East 竖排（6388/6390） ==== */
/* Qt 6.8.3 qtabwidget.cpp:1421-1435 `_q_tb_tabBarShapeFrom`：
 * TabShape(0=Rounded/1=Triangular) × TabPosition(0=N/1=S/2=W/3=E)
 * → QTabBar::Shape 0..7（Triangular 4..7），非法方位回落 0；
 * qmdiarea.cpp:1540/1657-1667 在 setViewMode/setTabShape/setTabPosition
 * 后都经该映射下发页签条并重算 updateTabBarGeometry
 * （qmdiarea.cpp:1614-1658：West/East 为竖排条带，条厚 =
 * tabBarSizeHint.width()）。 */

XQ_TEST(XMdiArea, tabShapeMapsThroughTabPosition)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XTabBar* bar;
    XQ_REQUIRE(area != NULL);
    XWidget_setGeometry((XWidget*)area, 0, 0, 640, 480);
    XQ_REQUIRE(XMdiArea_addSubWindow(area, XWidget_create(NULL, 0)) != NULL);
    XMdiArea_setViewMode(area, XMdiAreaViewMode_TabbedView);
    bar = xmaTestFindTabBar((XWidget*)area);
    XQ_CHECK_PTR(bar);
    if (!bar) {
        XClassDelete((XClass*)area);
        return;
    }

    /* 缺省 Rounded + North ⇒ RoundedNorth=0。 */
    XQ_EQ_I64(XTabBar_shape(bar), 0);
    /* Triangular 不能直接当 QTabBar::Shape 下发（1 会变成 RoundedSouth）：
     * 映射后 North=4、South=5、West=6、East=7。 */
    XMdiArea_setTabShape(area, 1);
    XQ_EQ_I64(XTabBar_shape(bar), 4);
    XMdiArea_setTabPosition(area, 1);
    XQ_EQ_I64(XTabBar_shape(bar), 5);
    XMdiArea_setTabPosition(area, 2);
    XQ_EQ_I64(XTabBar_shape(bar), 6);
    XMdiArea_setTabPosition(area, 3);
    XQ_EQ_I64(XTabBar_shape(bar), 7);
    /* Rounded + East ⇒ RoundedEast=3。 */
    XMdiArea_setTabShape(area, 0);
    XQ_EQ_I64(XTabBar_shape(bar), 3);
    /* 非法方位回落 RoundedNorth=0（即使 TabShape=Triangular，Qt 同）。 */
    XMdiArea_setTabShape(area, 1);
    XMdiArea_setTabPosition(area, 9);
    XQ_EQ_I64(XTabBar_shape(bar), 0);
    XQ_EQ_I64(XTabBar_shapeFromTabShapePosition(1, 9), 0);

    XClassDelete((XClass*)area);
}

XQ_TEST(XMdiArea, tabPositionWestEastLaysVerticalBar)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XMdiSubWindow* sw;
    XTabBar* bar;
    XRect contents;
    XQ_REQUIRE(area != NULL);
    XWidget_setGeometry((XWidget*)area, 0, 0, 640, 480);
    sw = XMdiArea_addSubWindow(area, XWidget_create(NULL, 0));
    XQ_REQUIRE(sw != NULL);
    /* show 区域 → showEvent 激活回退项 sw（qmdiarea.cpp:2399-2401）；
     * 页签视图的「当前页铺满视口」断言需要活动窗。 */
    XWidget_show((XWidget*)area);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == sw);
    XMdiArea_setViewMode(area, XMdiAreaViewMode_TabbedView);
    bar = xmaTestFindTabBar((XWidget*)area);
    XQ_CHECK_PTR(bar);
    if (!bar) {
        XClassDelete((XClass*)area);
        return;
    }
    contents = XWidget_contentsRect((XWidget*)area);

    /* West：竖排形状 RoundedWest=2，条带贴左、视口左边距让位。 */
    XMdiArea_setTabPosition(area, 2);
    {
        XMargins m = XAbstractScrollArea_viewportMargins(
            (const XAbstractScrollArea*)area);
        XRect g = XWidget_geometry((XWidget*)bar);
        XQ_EQ_I64(XTabBar_shape(bar), 2);
        XQ_CHECK_MSG(m.left > 0, "west left=%d", m.left);
        XQ_EQ_I64(m.top, 0);
        XQ_EQ_I64(g.x, contents.x);
        XQ_EQ_I64(g.width, m.left);
        XQ_EQ_I64(g.height, contents.height);
        /* 活动子窗铺满让位后的视口（宽度随之收窄）。 */
        {
            XWidget* viewport = XAbstractScrollArea_viewport(
                (XAbstractScrollArea*)area);
            XQ_CHECK_PTR(viewport);
            if (viewport)
                XQ_EQ_I64(XWidget_width((XWidget*)sw),
                          XWidget_width(viewport));
        }
    }

    /* East：竖排形状 RoundedEast=3，条带贴右、视口右边距让位。 */
    XMdiArea_setTabPosition(area, 3);
    {
        XMargins m = XAbstractScrollArea_viewportMargins(
            (const XAbstractScrollArea*)area);
        XRect g = XWidget_geometry((XWidget*)bar);
        XQ_EQ_I64(XTabBar_shape(bar), 3);
        XQ_CHECK_MSG(m.right > 0, "east right=%d", m.right);
        XQ_EQ_I64(m.left, 0);
        XQ_EQ_I64(g.x + g.width, contents.x + contents.width);
        XQ_EQ_I64(g.width, m.right);
        XQ_EQ_I64(g.height, contents.height);
    }

    /* Triangular 竖排：West=6 / East=7（同一映射，setTabShape 生效）。 */
    XMdiArea_setTabShape(area, 1);
    XQ_CHECK(XTabBar_shape(bar) == 7);
    XMdiArea_setTabPosition(area, 2);
    XQ_CHECK(XTabBar_shape(bar) == 6);
    XMdiArea_setTabPosition(area, 3);
    XQ_CHECK(XTabBar_shape(bar) == 7);

    XClassDelete((XClass*)area);
}
#endif /* XTABBAR_ON */

/* ==================== ⑬ 背景色/画刷（P3-54） =========================== */
/* Qt setBackground(const QBrush&) + paintEvent `fillRect(exposedRect,
 * d->background)`（qmdiarea.cpp:2669-2675）。X：便捷 ARGB 视图 +
 * XBrush 值句柄；构造缺省 = 调色板 Dark（qmdiarea.cpp:1679 构造器
 * `setBackground(palette().brush(QPalette::Dark))`）；显式 NoBrush =
 * 绘制不落色（Qt fillRect(NoBrush QBrush) 无操作，无 Base 回落）。 */

XQ_TEST(XMdiArea, backgroundBrushAndColor)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    const XBrush* brush;
    XBrush solid;
    XColor color;
    uint32_t defColor;
    XQ_REQUIRE(area != NULL);

    /* 缺省背景 = 调色板 Dark（构造期快照，对标 qmdiarea.cpp:1679）：
     * 便捷色与画刷同值（Solid），且不是 NoBrush。 */
#if XPALETTE_ON
    {
        XPalette palette = XWidget_palette((const XWidget*)area);
        XColor dark = XPalette_color(&palette, XPaletteColorGroup_Current,
                                     XPaletteColorRole_Dark);
        defColor = XColor_rgba(&dark);
    }
#else
    defColor = 0xFF646464u;
#endif
    XQ_EQ_I64(XMdiArea_background(area), defColor);
    brush = XMdiArea_background_2(area);
    XQ_CHECK_PTR(brush);
    XQ_EQ_I64(XBrush_style(brush), XBrushStyle_SolidPattern);
    color = XBrush_color(brush);
    XQ_EQ_I64(XColor_rgba(&color), defColor);

    /* 便捷色：非 0 即纯色刷（单一事实源）。 */
    XMdiArea_setBackground(area, 0xFF102030u);
    XQ_EQ_I64(XMdiArea_background(area), 0xFF102030u);
    brush = XMdiArea_background_2(area);
    XQ_REQUIRE(brush != NULL);
    XQ_EQ_I64(XBrush_style(brush), XBrushStyle_SolidPattern);
    color = XBrush_color(brush);
    XQ_EQ_I64(XColor_rgba(&color), 0xFF102030u);

    /* 0 = 清除（NoBrush）。 */
    XMdiArea_setBackground(area, 0);
    XQ_EQ_I64(XMdiArea_background(area), 0);
    XQ_EQ_I64(XBrush_style(XMdiArea_background_2(area)), XBrushStyle_NoBrush);

    /* 画刷入口：纯色刷同步便捷色；NULL/NoBrush 清除。 */
    color = XColor_create_rgb(0x11, 0x22, 0x33, 0xFF);
    solid = XBrush_create_color(color, XBrushStyle_SolidPattern);
    XMdiArea_setBackground_2(area, &solid);
    XQ_EQ_I64(XMdiArea_background(area), 0xFF112233u);
    XQ_EQ_I64(XBrush_style(XMdiArea_background_2(area)),
              XBrushStyle_SolidPattern);
    XMdiArea_setBackground_2(area, NULL);
    XQ_EQ_I64(XMdiArea_background(area), 0);
    XQ_EQ_I64(XBrush_style(XMdiArea_background_2(area)), XBrushStyle_NoBrush);
    XQ_CHECK(XMdiArea_background_2(NULL) == NULL);
    XQ_EQ_I64(XMdiArea_background(NULL), 0);
    XMdiArea_setBackground(NULL, 0);
    XMdiArea_setBackground_2(NULL, NULL);

    /* 绘制锁（矩阵 7024 行）——XWidget_grab 的重定向根先按 Qt
     * paintBackground 口径以 palette Window 铺底，随后 paintEvent 落墨；
     * 像素按 RGB 位比较（比对色全为不透明，预乘不改变 RGB）：
     * ① 缺省（Dark 刷）⇒ 像素 = Dark(9F9F9F)，不是调色板 Base(FFFFFF)
     *    （旧行为「缺省填 Base」被此锁杀死）；
     * ② 显式 NoBrush ⇒ 不落墨，像素保持铺底的 Window(EFEFEF)，不是
     *    Base（旧行为「NoBrush 回落 Base」被此锁杀死；qmdiarea.cpp:
     *    2674 只灌 d->background，无回落）；
     * ③ 换色落新色。 */
    /* 上面便捷色/画刷入口段已把背景清成 NoBrush；①要验的是「构造缺省
     * （调色板 Dark 刷）落墨」，先照构造器（XMdiArea_init，对标
     * qmdiarea.cpp:1679）重新装上 Dark 纯色刷——setBackground_2 对纯色
     * 刷同步便捷色与画刷（XMdiArea.c 单一事实源），状态与构造完成态
     * 逐位一致。 */
#if XPALETTE_ON
    {
        XPalette defPalette = XWidget_palette((const XWidget*)area);
        color = XPalette_color(&defPalette, XPaletteColorGroup_Current,
                               XPaletteColorRole_Dark);
    }
#else
    color = XColor_create_rgb(0x64, 0x64, 0x64, 0xFF);
#endif /* XPALETTE_ON */
    solid = XBrush_create_color(color, XBrushStyle_SolidPattern);
    XMdiArea_setBackground_2(area, &solid);
    XQ_EQ_I64(XMdiArea_background(area), defColor);
    XWidget_resize((XWidget*)area, 64, 48);
    {
        XImage* shot;
        uint32_t base;
        uint32_t window;
        XPalette palette = XWidget_palette((const XWidget*)area);
        XColor c;
        c = XPalette_color(&palette, XPaletteColorGroup_Current,
                           XPaletteColorRole_Base);
        base = XColor_rgba(&c);
        c = XPalette_color(&palette, XPaletteColorGroup_Current,
                           XPaletteColorRole_Window);
        window = XColor_rgba(&c);

        /* ① 缺省 = Dark 落墨（不是 Base）。 */
        shot = XWidget_grab((const XWidget*)area);
        XQ_REQUIRE(shot != NULL);
        XQ_EQ_I64((long long)(XImage_pixel(shot, 32, 24) & 0x00FFFFFFu),
                  (long long)(defColor & 0x00FFFFFFu));
        XQ_CHECK((XImage_pixel(shot, 32, 24) & 0x00FFFFFFu) !=
                 (base & 0x00FFFFFFu));
        XClassDelete((XClass*)shot);

        /* ② NoBrush 不落墨：像素保持铺底 Window，不是 Base。 */
        XMdiArea_setBackground(area, 0);
        shot = XWidget_grab((const XWidget*)area);
        XQ_REQUIRE(shot != NULL);
        XQ_EQ_I64((long long)(XImage_pixel(shot, 32, 24) & 0x00FFFFFFu),
                  (long long)(window & 0x00FFFFFFu));
        XQ_CHECK((XImage_pixel(shot, 32, 24) & 0x00FFFFFFu) !=
                 (base & 0x00FFFFFFu));
        XClassDelete((XClass*)shot);

        /* ③ 换色落新色。 */
        XMdiArea_setBackground(area, 0xFF405060u);
        shot = XWidget_grab((const XWidget*)area);
        XQ_REQUIRE(shot != NULL);
        XQ_EQ_I64((long long)(XImage_pixel(shot, 32, 24) & 0x00FFFFFFu),
                  (long long)0x405060u);
        XClassDelete((XClass*)shot);
    }

    XClassDelete((XClass*)area);
}

/**
 * @brief currentSubWindow 在无活动窗时回退到最近激活子窗。
 * @details 对标 qmdiarea.cpp:1761-1779：`active` 为空时，若区域自身
 *          处于激活态且未最小化 ⇒ NULL；否则返回激活历史首项。旧实现
 *          与 activeSubWindow 完全同义（直接返 m_active），漏回退分支。
 */
XQ_TEST(XMdiArea, currentSubWindowFallsBackToHistory)
{
    XMdiArea* area = XMdiArea_create(NULL, 0);
    XWidget* c1 = NULL;
    XWidget* c2 = NULL;
    XMdiSubWindow* sw1 = NULL;
    XMdiSubWindow* sw2 = NULL;
    XQ_REQUIRE(area != NULL);

    /* 空区域：无活动窗 ⇒ NULL（Qt childWindows 为空分支）。 */
    XQ_CHECK(XMdiArea_currentSubWindow(area) == NULL);

    c1 = XWidget_create(NULL, 0);
    c2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(c1 != NULL && c2 != NULL);
    sw1 = XMdiArea_addSubWindow(area, c1);
    sw2 = XMdiArea_addSubWindow(area, c2);
    XQ_REQUIRE(sw1 != NULL && sw2 != NULL);

    /* addSubWindow 不激活（qmdiarea.cpp:1944-1977）：active 仍空，
     * current 走回退分支 → 最近登记的 sw2（indicesToActivatedChildren
     * 首项，qmdiarea.cpp:1773-1778）。 */
    XQ_CHECK(XMdiArea_activeSubWindow(area) == NULL);
    XQ_CHECK(XMdiArea_currentSubWindow(area) == sw2);

    /* 有活动窗：current == active。 */
    XMdiArea_setActiveSubWindow(area, sw2);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == sw2);
    XQ_CHECK(XMdiArea_currentSubWindow(area) == sw2);

    /* 取消活动：未 show 的区域 isActiveWindow=false ⇒ 按 Qt 回退到
     * 最近激活子窗（历史首项 = sw2）。 */
    XMdiArea_setActiveSubWindow(area, NULL);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == NULL);
    XQ_CHECK(XMdiArea_currentSubWindow(area) == sw2);

    /* 重新激活 sw1 再失活 ⇒ 回退目标随激活历史更新为 sw1。 */
    XMdiArea_setActiveSubWindow(area, sw1);
    XMdiArea_setActiveSubWindow(area, NULL);
    XQ_CHECK(XMdiArea_activeSubWindow(area) == NULL);
    XQ_CHECK(XMdiArea_currentSubWindow(area) == sw1);

    XClassDelete((XClass*)area);
}

#endif /* XGUI_ON && XWIDGET_ON && XMDIAREA_ON */
