/**
 * @file       XTabWidgetAlignTest.c
 * @brief      XTabWidget × Qt 6.8 QTabWidget 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtWidgets/qtabwidget.h
 *               （addTab/insertTab/removeTab、tabText/tabEnabled/
 *               tabVisible、setCurrentIndex/setCurrentWidget、
 *               tabPosition/tabShape/elideMode/documentMode/
 *               usesScrollButtons/tabBarAutoHide、cornerWidget、
 *               clear、tabBar；sizeHint/minimumSizeHint/heightForWidth/
 *               hasHeightForWidth 重载；protected virtual
 *               tabInserted/tabRemoved）；
 *             - Qt 6.8.3 源码 qtabwidget.cpp：
 *               basicSize（:802-811 横放/竖放两套组合公式）、
 *               sizeHint（:837-878 全部**可见页签**的页 sizeHint 取大 +
 *               页签条 sizeHint（usesScrollButtons 时夹 200）+ **可见**
 *               角部件）、
 *               minimumSizeHint（:880-908 页栈最小尺寸 + 页签条最小尺寸 +
 *               **可见**角部件）、setTabVisible（:553-568 隐页显式隐页 /
 *               全隐藏后无可见页 / 复显走 setCurrentIndex 并显页）、
 *               heightForWidth（:910-953 竖放先扣条宽，再逐页
 *               heightForWidth 取大）、hasHeightForWidth（:224-236 自身
 *               策略 || 页栈）、setTabAutoHide/isAutoHidden（:163-167）、
 *               insertTab（index 越界由 QStackedLayout::insertWidget 钳到
 *               末尾）、clear（:1403-1413 循环 removeTab(0)）；
 *             - 本机 Qt 6.8.0 + Fusion + offscreen 实测：两个页（300x200 与
 *               50x20）切当前页后 sizeHint 恒 304x233（按**全部页**取大，
 *               不随当前页变化）；含换行页时 hasHeightForWidth=true。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABBAR_ON && XTABWIDGET_ON

#include "XTabWidget.h"
#include "XTabWidget_Protected.h"
#include "XTabBar.h"
#include "XStyleOption.h" /* XAbstractItemViewTextElideMode（省略枚举规范位） */
#include "XBoxLayout.h"   /* [2026-11-22] setTabText/Icon 的父布局失效观测。 */
#include "XWidget.h"
#include "XWidget_Protected.h"
#include "XObject.h"
#include "XObject_Protected.h" /* XObject_event_base（鼠标事件注入）。 */
#include "XVarList.h"
#include "XString.h"
#include "XClass.h"
#include "XCoreApplication.h"
#include "XEvent.h"   /* XMouseEvent / XEvent */
#include "XThread.h"  /* [P0-35] 提示淡出等待。 */
#include "XToolTip.h" /* [P0-35] 容器转发的逐页提示经页签条弹出。 */
#include "XImage.h"   /* [2026-11-18] 形状/documentMode/竖排文本的离屏像素断言。 */
#include "XPalette.h" /* [2026-11-18] 竖排文本墨水盒：调色板刷白隔离文本。 */

/** @brief 向控件直发一次鼠标移动（同 XGroupBoxAlignTest 的注入口径）。 */
static void xtw_mouseMove(XWidget* target, int x, int y)
{
    XMouseEvent me;
    XPoint pos;
    if (!target) return;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                     XKeyboardModifier_NoModifier, pos);
    XObject_event_base((XObject*)target, (XEvent*)&me);
}

/** @brief 等提示淡出到点（hideText 恒 300ms 延迟隐藏；上限 2s 防呆）。 */
static bool xtw_waitToolTipHidden(int maxMs)
{
    int waited = 0;
    while (XToolTip_isVisible() && waited < maxMs) {
        XThread_msleep(10);
        (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
        waited += 10;
    }
    return !XToolTip_isVisible();
}

/** @brief 取 XToolTip_text() 的副本比对后释放。 */
static bool xtw_toolTipTextEquals(const char* expect)
{
    XString* text = XToolTip_text();
    const char* utf8;
    bool same;
    if (!text) return expect == NULL;
    utf8 = XString_toUtf8(text);
    same = (utf8 == NULL) ? (expect == NULL)
                          : (expect != NULL && strcmp(utf8, expect) == 0);
    XClassDelete((XClass*)text);
    return same;
}

/* ==================== ① 缺省值 + 页增删与索引钳制 ==================== */

XQ_TEST(XTabWidget, defaultsAndTabClamp)
{
    XTabWidget* tw = XTabWidget_create(NULL, 0);
    XWidget* page1;
    XWidget* page2;
    XWidget* page3;
    XWidget* page4;

    XQ_REQUIRE(tw != NULL);
    page1 = XWidget_create(NULL, 0);
    page2 = XWidget_create(NULL, 0);
    page3 = XWidget_create(NULL, 0);
    page4 = XWidget_create(NULL, 0);
    XQ_REQUIRE(page1 && page2 && page3 && page4);
    XWidget_setGeometry((XWidget*)tw, 0, 0, 640, 480);

    /* 缺省值：无页、当前 -1、North、非文档模式、ElideNone、不可关闭/拖动。
     * elideMode 不是文档里的 ElideRight：QTabBarPrivate 从
     * styleHint(SH_TabBar_ElideMode) 初始化（qtabbar.cpp:392/2456），
     * Fusion 的 QCommonStyle 返回 ElideNone(3)——本机 Qt 6.8.0
     * offscreen 探针 `QTabWidget tw; tw.elideMode()` 实测 3。 */
    XQ_EQ_I64(XTabWidget_count(tw), 0);
    XQ_EQ_I64(XTabWidget_currentIndex(tw), -1);
    XQ_CHECK(XTabWidget_currentWidget(tw) == NULL);
    XQ_EQ_I64(XTabWidget_tabPosition(tw), 0);
    XQ_CHECK(!XTabWidget_documentMode(tw));
    XQ_EQ_I64(XTabWidget_elideMode(tw),
              XAbstractItemViewTextElideMode_ElideNone);
    XQ_CHECK(!XTabWidget_tabsClosable(tw));
    XQ_CHECK(!XTabWidget_isMovable(tw));
    XQ_CHECK(!XTabWidget_tabBarAutoHide(tw));
    XQ_CHECK_PTR(XTabWidget_tabBar(tw));

    /* addTab 返回索引；首页成为当前页（QTabBar 首项 setCurrentIndex）。 */
    XQ_EQ_I64(XTabWidget_addTab_2(tw, page1, "页一"), 0);
    XQ_EQ_I64(XTabWidget_currentIndex(tw), 0);
    XQ_CHECK(XTabWidget_currentWidget(tw) == page1);
    XQ_EQ_I64(XTabWidget_addTab_2(tw, page2, "页二"), 1);
    XQ_EQ_I64(XTabWidget_indexOf(tw, page2), 1);
    XQ_CHECK(XTabWidget_widget(tw, 1) == page2);

    /* 越界索引一律追加（Qt 经 QStackedLayout::insertWidget 钳到末尾）。 */
    XQ_EQ_I64(XTabWidget_insertTab_2(tw, 99, page3, "页三"), 2);
    XQ_EQ_I64(XTabWidget_insertTab_2(tw, -1, page4, "页四"), 3);
    XQ_EQ_I64(XTabWidget_count(tw), 4);
    XQ_CHECK(XTabWidget_widget(tw, 99) == NULL);
    XQ_EQ_I64(XTabWidget_indexOf(tw, NULL), -1);

    /* 文本往返（setTabText/tabText 转发页签条）。 */
    XQ_EQ_STR(XTabWidget_tabText_2(tw, 1), "页二");
    XTabWidget_setTabText_2(tw, 1, "改名");
    XQ_EQ_STR(XTabWidget_tabText_2(tw, 1), "改名");

    /* 当前页迁移与越界忽略（Qt QTabBar::setCurrentIndex 对 -1/越界无操作，
     * 本机 Qt 6.8 实测 currentChanged 计数 0）。 */
    XTabWidget_setCurrentIndex(tw, 2);
    XQ_EQ_I64(XTabWidget_currentIndex(tw), 2);
    XTabWidget_setCurrentIndex(tw, 99);
    XTabWidget_setCurrentIndex(tw, -1);
    XQ_EQ_I64(XTabWidget_currentIndex(tw), 2);
    XTabWidget_setCurrentWidget(tw, page1);
    XQ_EQ_I64(XTabWidget_currentIndex(tw), 0);

    /* clear 逐页 removeTab：页控件不销毁，且**仍以本容器为父并隐藏**
     * （Qt：页留在内部页栈上、只 hide ⇒ 随容器析构，
     * qtabwidget.cpp:627-632 + qstackedlayout.cpp:231-252）。调用方若要
     * 在容器存续期间继续使用该页，须自行 reparent 走（Qt 同）。 */
    XTabWidget_clear(tw);
    XQ_EQ_I64(XTabWidget_count(tw), 0);
    XQ_EQ_I64(XTabWidget_currentIndex(tw), -1);
    XQ_CHECK(XWidget_parentWidget(page1) == (XWidget*)tw);
    XQ_CHECK(!XWidget_isVisible(page1));
    XQ_CHECK(XWidget_isHidden(page1));

    /* 调用方接管：显式 reparent 出去后才由调用方释放。 */
    XWidget_setParent(page1, NULL, 0);
    XWidget_setParent(page2, NULL, 0);
    XWidget_setParent(page3, NULL, 0);
    XWidget_setParent(page4, NULL, 0);

    XClassDelete((XClass*)page1);
    XClassDelete((XClass*)page2);
    XClassDelete((XClass*)page3);
    XClassDelete((XClass*)page4);
    XClassDelete((XClass*)tw);
    /* 页容器走 deleteLater；冲刷延迟删除让泄漏门看到真实回收。 */
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ============ ①-b setTabVisible 驱动页显隐（qtabwidget.cpp:553-568） =====
 * 依据：QTabWidget::setTabVisible 原文四步——
 *   `QWidget *widget = d->stack->widget(index);`
 *   `bool currentVisible = d->tabs->isTabVisible(d->tabs->currentIndex());`
 *   `d->tabs->setTabVisible(index, visible);`
 *   `if (!visible) { if (widget) widget->setVisible(false); }`
 *   `else if (!currentVisible) { setCurrentIndex(index);
 *                               if (widget) widget->setVisible(true); }`
 *   `setUpLayout();`
 * 旧实现只转发页签条 ⇒ ① 隐藏最后一个可见页签时页容器仍可见（全隐后
 * 仍有"可见页"）；② 从全隐藏态复显页签时页容器仍隐藏、当前索引不动。
 * 复显走 setCurrentIndex(index) 且**末步显式 setVisible(true)** 是必须的：
 * 页签条当前索引可能仍停在该页签（全隐藏态 QTabBar 不改选），此时
 * setCurrentIndex 同值早退不发 currentChanged（qtabbar.cpp:1405-1406）。 */
XQ_TEST(XTabWidget, setTabVisibleDrivesPageVisibility)
{
    XTabWidget* tw = XTabWidget_create(NULL, 0);
    XWidget* page1;
    XWidget* page2;

    XQ_REQUIRE(tw != NULL);
    page1 = XWidget_create(NULL, 0);
    page2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(page1 && page2);
    XWidget_setGeometry((XWidget*)tw, 0, 0, 320, 240);
    XQ_EQ_I64(XTabWidget_addTab_2(tw, page1, "一"), 0);
    XQ_EQ_I64(XTabWidget_addTab_2(tw, page2, "二"), 1);
    /* 生效可见性（XWidget_isVisible = QWidget::isVisible）要求祖先已显示。 */
    XWidget_show((XWidget*)tw);
    XQ_EQ_I64(XTabWidget_currentIndex(tw), 0);
    XQ_CHECK(XWidget_isVisible(page1));
    XQ_CHECK(!XWidget_isVisible(page2));

    /* 隐藏当前页签（尚有其它可见页签）：页签条改选右邻并发 currentChanged
     * ⇒ 页容器由切页路径联动（旧实现也通过，保留作契约基线）。 */
    XTabWidget_setTabVisible(tw, 0, false);
    XQ_EQ_I64(XTabWidget_currentIndex(tw), 1);
    XQ_CHECK(!XWidget_isVisible(page1));
    XQ_CHECK(XWidget_isVisible(page2));

    /* 隐藏最后一个可见页签 ⇒ 全隐藏：页签条不改选不发信号
     * （XTabBar.c:4008-4018 同 Qt），页容器必须由 setTabVisible 显式隐藏
     * （Qt `if (!visible) if (widget) widget->setVisible(false);`）。
     * 旧实现此处页 2 仍可见 -> 本断言杀旧行为。 */
    XTabWidget_setTabVisible(tw, 1, false);
    XQ_CHECK(!XWidget_isVisible(page2));
    XQ_CHECK(!XWidget_isVisible(page1));
    XQ_EQ_I64(XTabWidget_currentIndex(tw), 1); /* 全隐不改选（QTabBar 口径） */

    /* 从全隐藏态复显**索引仍等于条当前索引**的页签：setCurrentIndex 同值
     * 早退，Qt 末步显式 setVisible(true) 是唯一显页途径（qtabwidget.cpp:
     * 562-566）。旧实现页 2 仍隐藏 -> 本断言杀旧行为。 */
    XTabWidget_setTabVisible(tw, 1, true);
    XQ_EQ_I64(XTabWidget_currentIndex(tw), 1);
    XQ_CHECK(XWidget_isVisible(page2));
    XQ_CHECK(!XWidget_isVisible(page1));

    /* 再全隐后复显**另一页签**：currentVisible=false ⇒ 走 setCurrentIndex
     * 改选（页签条发 currentChanged），当前索引与可见页一并迁移。 */
    XTabWidget_setTabVisible(tw, 1, false);
    XQ_CHECK(!XWidget_isVisible(page2));
    XTabWidget_setTabVisible(tw, 0, true);
    XQ_EQ_I64(XTabWidget_currentIndex(tw), 0);
    XQ_CHECK(XWidget_isVisible(page1));
    XQ_CHECK(!XWidget_isVisible(page2));

    XTabWidget_clear(tw);
    XClassDelete((XClass*)page1);
    XClassDelete((XClass*)page2);
    XClassDelete((XClass*)tw);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ==================== ② sizeHint/minimumSizeHint 按全部页 + 方位 ======= */

/** @brief CT_TabWidget 的 sizeFromContents padding 增量。
 * @details QTabWidget::sizeHint / minimumSizeHint / heightForWidth 末尾都走
 *          `style()->sizeFromContents(CT_TabWidget, …)`（qtabwidget.cpp:871/
 *          :904/:917-918），QCommonStyle 统一 +4×4（qcommonstyle.cpp:
 *          5008-5010；本机探针确认 QCommonStyle/应用样式均为 4×4）。 */
#define XTW_CT_TABWIDGET_PADDING 4

XQ_TEST(XTabWidget, sizeHintAllPagesAndPositions)
{
    XTabWidget* tw = XTabWidget_create(NULL, 0);
    XWidget* page1;
    XWidget* page2;
    XSize page1Hint;
    XSize page1Min;
    XSize barHint;
    XSize hint;
    XSize minHint;

    XQ_REQUIRE(tw != NULL);
    page1 = XWidget_create(NULL, 0);
    page2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(page1 && page2);
    XSize_init(&page1Hint, 300, 200);
    XSize_init(&page1Min, 120, 90);
    XWidget_setSizeHint(page1, &page1Hint);
    XWidget_setMinimumSizeHint(page1, &page1Min);
    {
        XSize page2Hint;
        XSize_init(&page2Hint, 500, 100);
        XWidget_setSizeHint(page2, &page2Hint);
    }
    XQ_EQ_I64(XTabWidget_addTab_2(tw, page1, "一"), 0);
    XQ_EQ_I64(XTabWidget_addTab_2(tw, page2, "二"), 1);

    barHint = XWidget_sizeHint_base((XWidget*)XTabWidget_tabBar(tw));
    XQ_CHECK(barHint.width > 0 && barHint.height > 0);

    /* North（横放）：宽 = max(页宽, 条宽) + CT_TabWidget padding；高 =
     * 页高 + 条高 + padding（basicSize 横放分支 qtabwidget.cpp:805-807
     * → 末尾 sizeFromContents qtabwidget.cpp:871）。页尺寸取**全部可见
     * 页**的最大值 ⇒ 500（不是当前页 300）。 */
    hint = XWidget_sizeHint_base((XWidget*)tw);
    XQ_EQ_I64(hint.width, (500 > barHint.width ? 500 : barHint.width) +
                              XTW_CT_TABWIDGET_PADDING);
    XQ_CHECK(hint.width >= 500 + XTW_CT_TABWIDGET_PADDING);
    XQ_EQ_I64(hint.height,
              200 + barHint.height + XTW_CT_TABWIDGET_PADDING);

    /* 切当前页不影响首选尺寸（本机 Qt 实测两页切页后 hint 不变）。 */
    XTabWidget_setCurrentIndex(tw, 0);
    XQ_EQ_I64(XWidget_sizeHint_base((XWidget*)tw).width, hint.width);
    XTabWidget_setCurrentIndex(tw, 1);
    XQ_EQ_I64(XWidget_sizeHint_base((XWidget*)tw).width, hint.width);

    /* 隐藏的页签不参与首选尺寸（Qt `if (d->tabs->isTabVisible(i))`）。 */
    XTabWidget_setTabVisible(tw, 1, false);
    XQ_CHECK(XWidget_sizeHint_base((XWidget*)tw).width < hint.width);
    XTabWidget_setTabVisible(tw, 1, true);

    /* minimumSizeHint：页栈「智能最小尺寸」取大后，再经 basicSize 与**页签条
     * 最小提示**组合（qtabwidget.cpp:880-908：`t = d->tabs->minimumSizeHint()`；
     * XTabBar 已重载该虚槽，横向条给「可见页签最小宽之和 × 条高」=
     * qtabbar.cpp:1502-1516），末尾同样叠加 CT_TabWidget padding
     * （qtabwidget.cpp:904）。故高 = 页最小高 + 条最小高 + padding，宽取
     * 两者较大再加 padding（gap #189：此前按「条最小提示=0」口径断言）。 */
    minHint = XWidget_minimumSizeHint_base((XWidget*)tw);
    {
        XSize barMin = XWidget_minimumSizeHint_base((XWidget*)XTabWidget_tabBar(tw));
        XQ_CHECK(barMin.width > 0 && barMin.height > 0);
        XQ_EQ_I64(minHint.width,
                  (page1Min.width > barMin.width ? page1Min.width
                                                 : barMin.width) +
                      XTW_CT_TABWIDGET_PADDING);
        XQ_EQ_I64(minHint.height, page1Min.height + barMin.height +
                                      XTW_CT_TABWIDGET_PADDING);
    }

    /* West（竖放）：宽 = 页宽 + max(条宽, 角件宽) + padding；高 = max(页高,
     * 条高) + padding（basicSize 竖放分支 + sizeFromContents）。
     * [P0-01 2026-11-12] setTabPosition(West) 现在
     * 会把页签条形状映射为 RoundedWest(2) —— 页签条**改为竖排**，其
     * sizeHint 两轴转置（宽=页签厚基线、高=自然宽之和，Qt
     * qtabbar.cpp:1599-1602/1506-1509）。故必须重读条提示，不能沿用
     * 切换前（横排）的 barHint。 */
    XTabWidget_setTabPosition(tw, 2);
    XQ_EQ_I64(XTabBar_shape(XTabWidget_tabBar(tw)), 2); /* RoundedWest */
    barHint = XWidget_sizeHint_base((XWidget*)XTabWidget_tabBar(tw));
    XQ_EQ_I64(barHint.width, XTabBar_tabHeight(XTabWidget_tabBar(tw)));
    hint = XWidget_sizeHint_base((XWidget*)tw);
    XQ_EQ_I64(hint.width,
              500 + barHint.width + XTW_CT_TABWIDGET_PADDING);
    XQ_EQ_I64(hint.height, 200 + XTW_CT_TABWIDGET_PADDING);
    XTabWidget_setTabPosition(tw, 0);
    /* 回 North ⇒ 形状回 RoundedNorth，条提示再转置回横排；后续角部件
     * 断言必须用**当前**（横排）条提示。 */
    XQ_EQ_I64(XTabBar_shape(XTabWidget_tabBar(tw)), 0);
    barHint = XWidget_sizeHint_base((XWidget*)XTabWidget_tabBar(tw));

    /* 角部件参与首选尺寸（横放：宽含角件宽，高取角件高与条高较大者；
     * padding 照加）。[2026-12-10] Qt 三处尺寸计算都以
     * `cornerWidget->isVisible()` 为闸（qtabwidget.cpp:845-848/:885-888/
     * :921-924），而 QWidget::isVisible 在祖先未显示时恒 false
     * （qwidget.cpp:8381-8382 仅父链可见时才 show_helper；
     * qwidget.h:876 isVisible = WA_WState_Visible）⇒ 先把容器 show 出来，
     * 角件才按「可见」计入（X 侧 XWidget_isVisible 同口径，
     * 见 XWidget.c:992-1002）。 */
    XWidget_show((XWidget*)tw);
    /* show 会走 polish；条提示按 show 后的实际值取（防样式度量在
     * polish 时落定导致旧值偏差）。 */
    barHint = XWidget_sizeHint_base((XWidget*)XTabWidget_tabBar(tw));
    {
        XWidget* corner = XWidget_create(NULL, 0);
        XSize cornerHint;
        XQ_REQUIRE(corner != NULL);
        XSize_init(&cornerHint, 40, 30);
        XWidget_setSizeHint(corner, &cornerHint);
        XTabWidget_setCornerWidget(tw, corner, XTABWIDGET_CORNER_TOPRIGHT);
        XQ_CHECK(XWidget_isVisible(corner));
        hint = XWidget_sizeHint_base((XWidget*)tw);
        XQ_CHECK(hint.width >= 500 + XTW_CT_TABWIDGET_PADDING);
        XQ_EQ_I64(hint.height,
                  200 + (barHint.height > 30 ? barHint.height : 30) +
                      XTW_CT_TABWIDGET_PADDING);
        XTabWidget_setCornerWidget(tw, NULL, XTABWIDGET_CORNER_TOPRIGHT);
        XClassDelete((XClass*)corner); /* 已解除角件登记，随调用方释放 */
    }

    XTabWidget_clear(tw);
    XClassDelete((XClass*)page1);
    XClassDelete((XClass*)page2);
    XClassDelete((XClass*)tw);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ============ ②-b 隐藏角件不计入 sizeHint/minimumSizeHint ==============
 * 依据：Qt 三处尺寸计算只在角件 `isVisible()` 时取 lc/rc——
 *   sizeHint        `if (d->rightCornerWidget && d->rightCornerWidget->isVisible())`
 *                   （qtabwidget.cpp:845-848）
 *   minimumSizeHint 同闸（qtabwidget.cpp:885-888）
 *   heightForWidth  同闸（qtabwidget.cpp:921-924）
 * 旧实现只要角件槽位非空就计入（xtabwidget_cornerHint 无可见性闸）
 * ⇒ 隐藏角件后 sizeHint/minimumSizeHint 仍带角件尺寸（宽/高被撑大）。
 * 角件尺寸取到必然改变两条 hint 的量级（宽 400 > 页/条宽、高 200 > 条高），
 * 从而断言能直接杀死旧行为。 */
XQ_TEST(XTabWidget, hiddenCornerExcludedFromSizeHints)
{
    XTabWidget* tw = XTabWidget_create(NULL, 0);
    XWidget* page;
    XWidget* corner;
    XSize pageHint;
    XSize pageMin;
    XSize cornerHint;
    XSize cornerMin;
    XSize barHint;
    XSize barMin;
    XSize hint;
    XSize minHint;

    XQ_REQUIRE(tw != NULL);
    page = XWidget_create(NULL, 0);
    corner = XWidget_create(NULL, 0);
    XQ_REQUIRE(page && corner);
    XWidget_setGeometry((XWidget*)tw, 0, 0, 640, 480);
    XSize_init(&pageHint, 100, 80);
    XSize_init(&pageMin, 40, 20);
    XWidget_setSizeHint(page, &pageHint);
    XWidget_setMinimumSizeHint(page, &pageMin);
    XQ_EQ_I64(XTabWidget_addTab_2(tw, page, "页"), 0);
    /* 生效可见性要求祖先已显示：角件 isVisible=false 时 Qt 本就不计入。 */
    XWidget_show((XWidget*)tw);
    barHint = XWidget_sizeHint_base((XWidget*)XTabWidget_tabBar(tw));
    barMin = XWidget_minimumSizeHint_base((XWidget*)XTabWidget_tabBar(tw));
    XSize_init(&cornerHint, 400, 200);
    XSize_init(&cornerMin, 300, 150);
    XWidget_setSizeHint(corner, &cornerHint);
    XWidget_setMinimumSizeHint(corner, &cornerMin);
    XTabWidget_setCornerWidget(tw, corner, XTABWIDGET_CORNER_TOPRIGHT);
    XQ_CHECK(XWidget_isVisible(corner));

    /* 可见角件：横放 basicSize = max(页宽, 条宽+角宽)、页高+max(条高,角高)，
     * 末尾 CT_TabWidget padding（qtabwidget.cpp:824-831/:868-871）。 */
    hint = XWidget_sizeHint_base((XWidget*)tw);
    XQ_EQ_I64(hint.width,
              (100 > barHint.width + 400 ? 100 : barHint.width + 400) +
                  XTW_CT_TABWIDGET_PADDING);
    XQ_EQ_I64(hint.height,
              80 + (barHint.height > 200 ? barHint.height : 200) +
                  XTW_CT_TABWIDGET_PADDING);
    minHint = XWidget_minimumSizeHint_base((XWidget*)tw);
    XQ_EQ_I64(minHint.width,
              (40 > barMin.width + 300 ? 40 : barMin.width + 300) +
                  XTW_CT_TABWIDGET_PADDING);
    XQ_EQ_I64(minHint.height,
              20 + (barMin.height > 150 ? barMin.height : 150) +
                  XTW_CT_TABWIDGET_PADDING);

    /* 隐藏角件：Qt 三处尺寸计算都按 isVisible 过滤 ⇒ 两条 hint 回到
     * 无角件口径。旧实现仍带 400x200 / 300x150 角件 -> 本断言杀旧行为。 */
    XWidget_hide(corner);
    XQ_CHECK(!XWidget_isVisible(corner));
    hint = XWidget_sizeHint_base((XWidget*)tw);
    XQ_EQ_I64(hint.width,
              (100 > barHint.width ? 100 : barHint.width) +
                  XTW_CT_TABWIDGET_PADDING);
    XQ_EQ_I64(hint.height,
              80 + barHint.height + XTW_CT_TABWIDGET_PADDING);
    minHint = XWidget_minimumSizeHint_base((XWidget*)tw);
    XQ_EQ_I64(minHint.width,
              (40 > barMin.width ? 40 : barMin.width) +
                  XTW_CT_TABWIDGET_PADDING);
    XQ_EQ_I64(minHint.height,
              20 + barMin.height + XTW_CT_TABWIDGET_PADDING);

    /* 复显角件：重新计入（Qt 同闸双向生效）。 */
    XWidget_show(corner);
    hint = XWidget_sizeHint_base((XWidget*)tw);
    XQ_EQ_I64(hint.height,
              80 + (barHint.height > 200 ? barHint.height : 200) +
                  XTW_CT_TABWIDGET_PADDING);

    XTabWidget_setCornerWidget(tw, NULL, XTABWIDGET_CORNER_TOPRIGHT);
    XTabWidget_clear(tw);
    XClassDelete((XClass*)corner);
    XClassDelete((XClass*)page);
    XClassDelete((XClass*)tw);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ==================== ③ heightForWidth 由页传播 ==================== */

/** @brief 测试用 hfw 回调：高 = 宽 / 4。 */
static int xtw_hfwHandler(XWidget* widget, int width, void* userData)
{
    (void)widget;
    (void)userData;
    return width / 4;
}

XQ_TEST(XTabWidget, heightForWidthFromPages)
{
    XTabWidget* tw = XTabWidget_create(NULL, 0);
    XWidget* plain;
    XWidget* wrap;
    XSize barHint;
    int expected;

    XQ_REQUIRE(tw != NULL);
    plain = XWidget_create(NULL, 0);
    wrap = XWidget_create(NULL, 0);
    XQ_REQUIRE(plain && wrap);
    XWidget_setHeightForWidthHandler(wrap, xtw_hfwHandler, NULL);
    XQ_CHECK(XWidget_hasHeightForWidth(wrap));

    XQ_EQ_I64(XTabWidget_addTab_2(tw, plain, "普通"), 0);
    /* 无 hfw 页 ⇒ 页签容器自身不报 hfw（Qt hasHeightForWidth = 自身策略
     * || 页栈策略，qtabwidget.cpp:224-236）。 */
    XQ_CHECK(!XWidget_hasHeightForWidth((XWidget*)tw));

    XQ_EQ_I64(XTabWidget_addTab_2(tw, wrap, "换行"), 1);
    XQ_CHECK(XWidget_hasHeightForWidth((XWidget*)tw));

    /* heightForWidth = basicSize 高 + CT_TabWidget padding（横放）：
     * 内容宽 = width − padding.width()（qtabwidget.cpp:939），页高 = 内容宽/4，
     * 返回值 = 页高 + 条高 + padding.height()（qtabwidget.cpp:948）。 */
    barHint = XWidget_sizeHint_base((XWidget*)XTabWidget_tabBar(tw));
    expected = (400 - XTW_CT_TABWIDGET_PADDING) / 4 + barHint.height +
               XTW_CT_TABWIDGET_PADDING;
    XQ_EQ_I64(XWidget_heightForWidth((XWidget*)tw, 400), expected);

    /* 移除唯一 hfw 页 ⇒ 不再报 hfw（回调随页集合重挂）。页**仍以容器为
     * 父并隐藏**（Qt 语义：页留在内部页栈上，只 hide）。 */
    XTabWidget_removeTab(tw, 1);
    XQ_CHECK(!XWidget_hasHeightForWidth((XWidget*)tw));
    XQ_CHECK(XWidget_heightForWidth((XWidget*)tw, 400) == -1);
    XQ_CHECK(XWidget_parentWidget(wrap) == (XWidget*)tw);
    XQ_CHECK(XWidget_isHidden(wrap));

    /* 保护虚槽唯一入口 `_base` 可直接调用（分派到缺省空操作；子类经
     * 虚表重载，2026-11-14 契约收口后不再有无后缀公开入口）。 */
    XTabWidget_tabInserted_base(tw, 0);
    XTabWidget_tabRemoved_base(tw, 0);

    XTabWidget_clear(tw);
    /* 两页均仍以容器为父（Qt 语义）⇒ 先由调用方 reparent 接管再释放。 */
    XWidget_setParent(wrap, NULL, 0);
    XWidget_setParent(plain, NULL, 0);
    XClassDelete((XClass*)wrap);
    XClassDelete((XClass*)plain);
    XClassDelete((XClass*)tw);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ==================== ③-b 退化宽度不钳 0 ====================
 * 依据：QTabWidget::heightForWidth 的 `contentsWidth = width - padding.width()`
 * （qtabwidget.cpp:939）对 width < padding.width() 的退化输入**不钳位**，
 * 负内容宽直接交给页栈 heightForWidth（qstackedlayout.cpp:476-495）。
 * 旧 X 实现把 contentsWidth / stackWidth 钳 0 ⇒ 页回调收到 0，与 Qt 的
 * 负宽结果不同。本用例用线性回调（高 = 宽 + 100）放大该差异：
 * width=1、padding=4 ⇒ Qt 页高 = -3 + 100 = 97；钳 0 则为 100。
 */
static int xtw_hfwLinearHandler(XWidget* widget, int width, void* userData)
{
    (void)widget;
    (void)userData;
    return width + 100;
}

XQ_TEST(XTabWidget, heightForWidthKeepsNegativeContentWidth)
{
    XTabWidget* tw = XTabWidget_create(NULL, 0);
    XWidget* page;
    XSize barHint;
    int expected;

    XQ_REQUIRE(tw != NULL);
    page = XWidget_create(NULL, 0);
    XQ_REQUIRE(page != NULL);
    XWidget_setHeightForWidthHandler(page, xtw_hfwLinearHandler, NULL);
    XQ_EQ_I64(XTabWidget_addTab_2(tw, page, "页"), 0);

    barHint = XWidget_sizeHint_base((XWidget*)XTabWidget_tabBar(tw));
    expected = (1 - XTW_CT_TABWIDGET_PADDING) + 100 + barHint.height +
               XTW_CT_TABWIDGET_PADDING;
    XQ_EQ_I64(XWidget_heightForWidth((XWidget*)tw, 1), expected);

    XTabWidget_clear(tw);
    XWidget_setParent(page, NULL, 0);
    XClassDelete((XClass*)page);
    XClassDelete((XClass*)tw);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ==================== ④ 角部件两槽位（gap #185） ======================== */

XQ_TEST(XTabWidget, cornerTwoSlots)
{
    XTabWidget* tw = XTabWidget_create(NULL, 0);
    XWidget* a;
    XWidget* b;
    XWidget* c;

    XQ_REQUIRE(tw != NULL);
    a = XWidget_create(NULL, 0);
    b = XWidget_create(NULL, 0);
    c = XWidget_create(NULL, 0);
    XQ_REQUIRE(a && b && c);

    /* Qt 只有两个槽位：`corner & Qt::TopRightCorner` 二选一
     * （qtabwidget.cpp:592-625）⇒ TopLeft 与 BottomLeft 返回同一控件。 */
    XTabWidget_setCornerWidget(tw, a, XTABWIDGET_CORNER_TOPLEFT);
    XQ_CHECK(XTabWidget_cornerWidget(tw, XTABWIDGET_CORNER_TOPLEFT) == a);
    XQ_CHECK(XTabWidget_cornerWidget(tw, XTABWIDGET_CORNER_BOTTOMLEFT) == a);
    XQ_CHECK(XTabWidget_cornerWidget(tw, XTABWIDGET_CORNER_TOPRIGHT) == NULL);

    /* BottomRight 落右槽（与 TopRight 同槽）。 */
    XTabWidget_setCornerWidget(tw, b, XTABWIDGET_CORNER_BOTTOMRIGHT);
    XQ_CHECK(XTabWidget_cornerWidget(tw, XTABWIDGET_CORNER_TOPRIGHT) == b);
    XQ_CHECK(XTabWidget_cornerWidget(tw, XTABWIDGET_CORNER_BOTTOMRIGHT) == b);
    XQ_CHECK(XTabWidget_cornerWidget(tw, XTABWIDGET_CORNER_TOPLEFT) == a);

    /* BottomLeft 覆盖左槽：旧左件只隐藏不销毁（Qt 同）。 */
    XTabWidget_setCornerWidget(tw, c, XTABWIDGET_CORNER_BOTTOMLEFT);
    XQ_CHECK(XTabWidget_cornerWidget(tw, XTABWIDGET_CORNER_TOPLEFT) == c);
    XQ_CHECK(!XWidget_isVisible(a));
    XQ_CHECK(XTabWidget_cornerWidget(tw, XTABWIDGET_CORNER_TOPRIGHT) == b);

    XTabWidget_setCornerWidget(tw, NULL, XTABWIDGET_CORNER_TOPLEFT);
    XQ_CHECK(XTabWidget_cornerWidget(tw, XTABWIDGET_CORNER_TOPLEFT) == NULL);
    XTabWidget_setCornerWidget(tw, NULL, XTABWIDGET_CORNER_TOPRIGHT);
    XQ_CHECK(XTabWidget_cornerWidget(tw, XTABWIDGET_CORNER_TOPRIGHT) == NULL);

    XClassDelete((XClass*)a);
    XClassDelete((XClass*)b);
    XClassDelete((XClass*)c);
    XClassDelete((XClass*)tw);
}

/* ==================== ⑤ tabToolTip 与 tabWhatsThis 独立（gap #188） ==== */

XQ_TEST(XTabWidget, toolTipAndWhatsThisIndependent)
{
    XTabWidget* tw = XTabWidget_create(NULL, 0);
    XWidget* page;

    XQ_REQUIRE(tw != NULL);
    page = XWidget_create(NULL, 0);
    XQ_REQUIRE(page != NULL);
    XQ_EQ_I64(XTabWidget_addTab_2(tw, page, "页"), 0);

    /* 对标 QTabWidget::setTabToolTip / setTabWhatsThis（qtabwidget.cpp:
     * 1182-1226）：两套独立存储，互不覆盖。 */
    XTabWidget_setTabToolTip_2(tw, 0, "tip");
    XTabWidget_setTabWhatsThis_2(tw, 0, "what");
    XQ_EQ_STR(XTabWidget_tabToolTip(tw, 0) ? XString_toUtf8(
                  XTabWidget_tabToolTip(tw, 0)) : NULL, "tip");
    XQ_EQ_STR(XTabWidget_tabWhatsThis(tw, 0) ? XString_toUtf8(
                  XTabWidget_tabWhatsThis(tw, 0)) : NULL, "what");

    XTabWidget_setTabWhatsThis_2(tw, 0, "what2");
    XQ_EQ_STR(XTabWidget_tabToolTip(tw, 0) ? XString_toUtf8(
                  XTabWidget_tabToolTip(tw, 0)) : NULL, "tip");
    XQ_EQ_STR(XTabWidget_tabWhatsThis(tw, 0) ? XString_toUtf8(
                  XTabWidget_tabWhatsThis(tw, 0)) : NULL, "what2");

    XTabWidget_setTabToolTip_2(tw, 0, "tip2");
    XQ_EQ_STR(XTabWidget_tabWhatsThis(tw, 0) ? XString_toUtf8(
                  XTabWidget_tabWhatsThis(tw, 0)) : NULL, "what2");

    XTabWidget_clear(tw);
    XClassDelete((XClass*)page);
    XClassDelete((XClass*)tw);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ==================== ⑥ setTabBar 替换页签条（gap #186） ================ */

XQ_TEST(XTabWidget, setTabBarReplacement)
{
    XTabWidget* tw = XTabWidget_create(NULL, 0);
    XTabBar* bar;
    XTabBar* rejected;
    XWidget* page;

    XQ_REQUIRE(tw != NULL);
    bar = XTabBar_create(NULL, 0);
    rejected = XTabBar_create(NULL, 0);
    page = XWidget_create(NULL, 0);
    XQ_REQUIRE(bar && rejected && page);

    /* 缺省是内嵌条；换入外部条（Qt 要求在任何 addTab 之前调用，
     * qtabwidget.cpp:711-739）。 */
    XQ_CHECK(XTabWidget_tabBar(tw) != bar);
    XQ_EQ_I64(XTabWidget_setTabBar(tw, bar), 0);
    XQ_CHECK(XTabWidget_tabBar(tw) == bar);
    XQ_CHECK(XWidget_parentWidget((XWidget*)bar) == (XWidget*)tw);
    XQ_EQ_I64(XTabWidget_setTabBar(tw, NULL), -1); /* Qt Q_ASSERT(tb) */

    /* 新条承接页签管理（addTab 落到新条上）。 */
    XQ_EQ_I64(XTabWidget_addTab_2(tw, page, "A"), 0);
    XQ_EQ_I64(XTabBar_count(bar), 1);
    XQ_EQ_I64(XTabWidget_currentIndex(tw), 0);
    XQ_EQ_STR(XTabWidget_tabText_2(tw, 0), "A");

    /* 已有页签时拒绝替换（Qt 的未定义区：删旧条会连带删页签而页栈不动，
     * 状态自相矛盾）。 */
    XQ_EQ_I64(XTabWidget_setTabBar(tw, rejected), -1);
    XQ_CHECK(XTabWidget_tabBar(tw) == bar);

    XClassDelete((XClass*)rejected);
    XTabWidget_clear(tw);
    XClassDelete((XClass*)page);
    XClassDelete((XClass*)tw); /* 换入的 bar 是子控件，随容器级联释放。 */
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ==================== ⑦ iconSize 的 QSize 面（转发页签条） ============== */

XQ_TEST(XTabWidget, iconSizeQSizeForwarding)
{
    XTabWidget* tw = XTabWidget_create(NULL, 0);
    XTabBar* bar;
    XSize s;
    XSize isz;

    XQ_REQUIRE(tw != NULL);
    /* 缺省 16×16（转发内嵌条；Qt QTabWidget::iconSize 即 QTabBar::iconSize
     * 的样式缺省 PM_TabBarIconSize）。 */
    isz = XTabWidget_iconSize_2(tw);
    XQ_EQ_I64(isz.width, 16);
    XQ_EQ_I64(isz.height, 16);
    XQ_EQ_I64(XTabWidget_iconSize(tw), 16);

    /* 旧单值入口 = 方边（宽=高）。 */
    XTabWidget_setIconSize(tw, 24);
    XQ_EQ_I64(XTabWidget_iconSize(tw), 24);
    isz = XTabWidget_iconSize_2(tw);
    XQ_EQ_I64(isz.width, 24);
    XQ_EQ_I64(isz.height, 24);

    /* 二维入口：宽高分别转发（非方形不再丢高）。 */
    XSize_init(&s, 32, 20);
    XTabWidget_setIconSize_2(tw, s);
    isz = XTabWidget_iconSize_2(tw);
    XQ_EQ_I64(isz.width, 32);
    XQ_EQ_I64(isz.height, 20);
    XQ_EQ_I64(XTabWidget_iconSize(tw), 32); /* int 视图取宽 */

    /* 落到真实页签条（同一份存储，容器不另存一份）。 */
    bar = XTabWidget_tabBar(tw);
    XQ_REQUIRE(bar != NULL);
    XQ_EQ_I64(XTabBar_iconSize_2(bar).width, 32);
    XQ_EQ_I64(XTabBar_iconSize_2(bar).height, 20);
    /* 高 20 ⇒ 页签高 20+8=28（> 基线 24 即撑高，Qt 口径
     * qMax(字体高, 图标高) + vframe）。 */
    XQ_EQ_I64(XTabBar_tabHeight(bar), 28);

    /* 高 40 ⇒ 页签高撑到 48（40 + 8 垂直留白），条高提示同值。 */
    XSize_init(&s, 32, 40);
    XTabWidget_setIconSize_2(tw, s);
    XQ_EQ_I64(XTabBar_tabHeight(bar), 48);
    XQ_EQ_I64(XTabBar_barHeightHint(bar, 640), 48);
    XQ_EQ_I64(XTabWidget_iconSize_2(tw).height, 40);

    /* 单值复位 0 = 两轴缺省 16。 */
    XTabWidget_setIconSize(tw, 0);
    XQ_EQ_I64(XTabWidget_iconSize(tw), 16);
    isz = XTabWidget_iconSize_2(tw);
    XQ_EQ_I64(isz.width, 16);
    XQ_EQ_I64(isz.height, 16);

    /* NULL 防御：与旧单值入口的 NULL 口径一致（0）。 */
    isz = XTabWidget_iconSize_2(NULL);
    XQ_EQ_I64(isz.width, 0);
    XQ_EQ_I64(isz.height, 0);
    XTabWidget_setIconSize_2(NULL, s);

    XClassDelete((XClass*)tw);
}

/* ==================== ⑧ 位置 → 页签条形状映射 + 竖条几何（P0-01） ===== */

/** @brief setTabPosition 把页签位置映射成页签条形状并给出竖条几何。
 * @details 依据 Qt 6.8 QTabWidgetPrivate::updateTabBarPosition
 *          （qtabwidget.cpp:960-982）与 _q_tb_tabBarShapeFrom
 *          （qtabwidget.cpp:1420-1432）：North/South/West/East 分别映射
 *          Rounded{North,South,West,East}（Triangular 档同构，家族位
 *          即 `形状 & ~3`）。West/East 的形状让 XTabBar 竖排
 *          （QTabBarPrivate::verticalTabs，qtabbar_p.h:248-253）——
 *          条几何因此是「厚=barHeightHint × 全高」，不是只 24 高的横条。 */
XQ_TEST(XTabWidget, tabPositionDrivesBarShape)
{
    XTabWidget* tw = XTabWidget_create(NULL, 0);
    XWidget* page;
    XTabBar* bar;

    XQ_REQUIRE(tw != NULL);
    page = XWidget_create(NULL, 0);
    XQ_REQUIRE(page != NULL);
    XWidget_setGeometry((XWidget*)tw, 0, 0, 640, 480);
    XQ_EQ_I64(XTabWidget_addTab_2(tw, page, "页"), 0);
    bar = XTabWidget_tabBar(tw);
    XQ_REQUIRE(bar != NULL);

    /* 四向 → 圆角族四形状。 */
    XQ_EQ_I64(XTabBar_shape(bar), 0); /* 缺省 North ⇒ RoundedNorth */
    XTabWidget_setTabPosition(tw, 1);
    XQ_EQ_I64(XTabBar_shape(bar), 1); /* South ⇒ RoundedSouth */
    XQ_EQ_I64(XWidget_y((XWidget*)bar) + XWidget_height((XWidget*)bar), 480);
    XTabWidget_setTabPosition(tw, 2);
    XQ_EQ_I64(XTabBar_shape(bar), 2); /* West ⇒ RoundedWest（竖排） */
    XQ_EQ_I64(XWidget_x((XWidget*)bar), 0);
    XQ_EQ_I64(XWidget_width((XWidget*)bar), XTabBar_barHeightHint(bar, 480));
    XQ_EQ_I64(XWidget_height((XWidget*)bar), 480); /* 竖条占全高 */
    XTabWidget_setTabPosition(tw, 3);
    XQ_EQ_I64(XTabBar_shape(bar), 3); /* East ⇒ RoundedEast（竖排） */
    XQ_EQ_I64(XWidget_x((XWidget*)bar) + XWidget_width((XWidget*)bar), 640);
    XQ_EQ_I64(XWidget_height((XWidget*)bar), 480);

    /* 三角族：家族位（形状 & ~3）跟随页签条当前形状 ⇒ 三角档下 West
     * 映射 6=TriangularWest（仍竖排）。**方向分量归位置**：入参 5 只取
     * 家族位（Triangular），当前位置 East ⇒ 合成 7=TriangularEast
     * （对标 QTabWidget::setTabShape → updateTabBarPosition，
     * qtabwidget.cpp:1074-1081 / :960-982）。 */
    XTabWidget_setTabShape(tw, 5); /* TriangularSouth 的方向位被位置覆盖 */
    XQ_EQ_I64(XTabBar_shape(bar), 7);
    XTabWidget_setTabPosition(tw, 2);
    XQ_EQ_I64(XTabBar_shape(bar), 6);
    XTabWidget_setTabPosition(tw, 0);
    XQ_EQ_I64(XTabBar_shape(bar), 4); /* TriangularNorth */
    XTabWidget_setTabShape(tw, 0);
    XQ_EQ_I64(XTabBar_shape(bar), 0);

    /* 竖排下页签几何两轴转置：首签宽=截面厚、高=自然宽量级。 */
    XTabWidget_setTabPosition(tw, 2);
    {
        XRect r0;
        r0 = XTabBar_tabRect(bar, 0);
        XQ_REQUIRE(!XRect_isNull(&r0));
        XQ_EQ_I64(r0.x, 0);
        XQ_EQ_I64(r0.width, XTabBar_tabHeight(bar));
        XQ_CHECK(r0.height > 0);
    }
    XTabWidget_setTabPosition(tw, 0);

    XTabWidget_clear(tw);
    XClassDelete((XClass*)page);
    XClassDelete((XClass*)tw);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ========== ⑧-2 tabShape 家族档与 tabPosition 正交（Qt d->shape 语义） == */

/** @brief tabShape()/setTabShape() 只谈 Rounded/Triangular 家族档。
 * @details 依据 Qt 6.8：QTabWidget::tabShape 只返回 d->shape
 *          （qtabwidget.cpp:1068-1072，Rounded=0/Triangular=1），
 *          setTabShape 存 d->shape 后 updateTabBarPosition 按
 *          「家族档 × 位置」合成页签条形状（qtabwidget.cpp:1074-1081、
 *          :960-982、_q_tb_tabBarShapeFrom :1421-1435）。
 *          旧实现两处都拿页签条的 8 值合成码当容器形状 ⇒
 *          setTabPosition(West) 后 tabShape() 返回 2（位置位泄漏进
 *          getter），且 setTabShape(Rounded) 把条形状写回 0（横排）而
 *          容器仍按竖条摆几何 ⇒ 页签在约 24px 竖槽里横排越界。
 *          本用例锁 Qt 语义：家族档独立、方向恒随位置、条几何同步。 */
XQ_TEST(XTabWidget, tabShapeFamilyIndependentOfPosition)
{
    XTabWidget* tw = XTabWidget_create(NULL, 0);
    XWidget* page;
    XTabBar* bar;

    XQ_REQUIRE(tw != NULL);
    page = XWidget_create(NULL, 0);
    XQ_REQUIRE(page != NULL);
    XWidget_setGeometry((XWidget*)tw, 0, 0, 640, 480);
    XQ_EQ_I64(XTabWidget_addTab_2(tw, page, "页"), 0);
    bar = XTabWidget_tabBar(tw);
    XQ_REQUIRE(bar != NULL);

    /* 缺省：Rounded × North。 */
    XQ_EQ_I64(XTabWidget_tabPosition(tw), 0);
    XQ_EQ_I64(XTabWidget_tabShape(tw), 0);
    XQ_EQ_I64(XTabBar_shape(bar), 0);

    /* 位置不是形状：换 West 只改条形状（2=竖排），tabShape() 仍 Rounded。 */
    XTabWidget_setTabPosition(tw, 2);
    XQ_EQ_I64(XTabWidget_tabShape(tw), 0);
    XQ_EQ_I64(XTabBar_shape(bar), 2);

    /* 旧实现此处把 0 原样写进页签条 ⇒ 条形状 0（横排）+ 竖条几何 ⇒
     * 24px 竖槽里横排越界。Qt 语义：家族档 × West ⇒ RoundedWest=2。 */
    XTabWidget_setTabShape(tw, 0);
    XQ_EQ_I64(XTabBar_shape(bar), 2);
    XQ_EQ_I64(XWidget_width((XWidget*)bar), XTabBar_barHeightHint(bar, 480));
    XQ_EQ_I64(XWidget_height((XWidget*)bar), 480);

    /* Triangular ⇒ 6=TriangularWest（仍竖排全高），getter 回 1。 */
    XTabWidget_setTabShape(tw, 1);
    XQ_EQ_I64(XTabWidget_tabShape(tw), 1);
    XQ_EQ_I64(XTabBar_shape(bar), 6);
    XQ_EQ_I64(XWidget_width((XWidget*)bar), XTabBar_barHeightHint(bar, 480));
    XQ_EQ_I64(XWidget_height((XWidget*)bar), 480);

    /* 方位再换：家族档保持 Triangular ⇒ East 7、North 4。 */
    XTabWidget_setTabPosition(tw, 3);
    XQ_EQ_I64(XTabWidget_tabShape(tw), 1);
    XQ_EQ_I64(XTabBar_shape(bar), 7);
    XTabWidget_setTabPosition(tw, 0);
    XQ_EQ_I64(XTabBar_shape(bar), 4);

    /* 8 值入参仍接受，但只取家族位（方向分量一律由位置决定）：
     * 位置=North 时传 5(TriangularSouth) ⇒ 条 4 不是 5；
     * 传 2(RoundedWest) ⇒ 条 0 且 getter 回 Rounded。 */
    XTabWidget_setTabShape(tw, 5);
    XQ_EQ_I64(XTabBar_shape(bar), 4);
    XQ_EQ_I64(XTabWidget_tabShape(tw), 1);
    XTabWidget_setTabShape(tw, 2);
    XQ_EQ_I64(XTabBar_shape(bar), 0);
    XQ_EQ_I64(XTabWidget_tabShape(tw), 0);

    /* 越界忽略（与 XTabBar_setShape 同口径）+ NULL 防御。 */
    XTabWidget_setTabShape(tw, 8);
    XQ_EQ_I64(XTabBar_shape(bar), 0);
    XTabWidget_setTabShape(tw, -1);
    XQ_EQ_I64(XTabBar_shape(bar), 0);
    XTabWidget_setTabShape(NULL, 1);
    XQ_EQ_I64(XTabWidget_tabShape(NULL), 0);

    XTabWidget_clear(tw);
    XClassDelete((XClass*)page);
    XClassDelete((XClass*)tw);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ============ ⑨ 容器转发的逐页提示真弹（P0-35：转发 → 页签条消费） ==== */

/** @brief setTabToolTip 经容器转发到页签条后，悬停该页签**真的弹出**。
 * @details P0-35 的两层：容器转发（XTabWidget_setTabToolTip → 页签条的
 *          平行数组）+ 页签条悬停消费（P3-61 的 MouseMove 命中链）。
 *          此前只有第一层，转发后无人消费 ⇒ 悬停永不出现。 */
XQ_TEST(XTabWidget, tabToolTipForwardedAndShownOnHover)
{
    XTabWidget* tw = XTabWidget_create(NULL, 0);
    XWidget* page;
    XTabBar* bar;
    XRect r0;

    XQ_REQUIRE(tw != NULL);
    page = XWidget_create(NULL, 0);
    XQ_REQUIRE(page != NULL);
    XWidget_resize(page, 300, 200);
    XWidget_setGeometry((XWidget*)tw, 0, 0, 400, 300);
    XQ_EQ_I64(XTabWidget_addTab_2(tw, page, "唯一页"), 0);
    bar = XTabWidget_tabBar(tw);
    XQ_REQUIRE(bar != NULL);
    /* 容器层可回读（转发到页签条同一份存储）。 */
    XTabWidget_setTabToolTip_2(tw, 0, "容器提示");
    XQ_EQ_STR(XTabWidget_tabToolTip(tw, 0)
                  ? XString_toUtf8(XTabWidget_tabToolTip(tw, 0)) : NULL,
              "容器提示");

    XToolTip_hideText();
    XQ_CHECK(xtw_waitToolTipHidden(2000));

    /* 悬停页签条上的该页签 ⇒ 提示真的弹出（消费端在页签条）。 */
    r0 = XTabBar_tabRect(bar, 0);
    XQ_REQUIRE(!XRect_isNull(&r0));
    xtw_mouseMove((XWidget*)bar, r0.x + r0.width / 2,
                  r0.y + r0.height / 2);
    XQ_CHECK_MSG(XToolTip_isVisible(),
                 "容器转发的逐页提示应在悬停时弹出（P0-35）");
    XQ_CHECK(xtw_toolTipTextEquals("容器提示"));

    XToolTip_hideText();
    XQ_CHECK(xtw_waitToolTipHidden(2000));

    XTabWidget_clear(tw);
    XClassDelete((XClass*)page);
    XClassDelete((XClass*)tw);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ============ ⑩ tabShape 轮廓绘制消费（矩阵偏差 1，2026-11-18） ==========
 * 依据：Qt QCommonStyle/QFusionStyle 的 CE_TabBarTabShape 都按
 * `qstyleoption_cast<const QStyleOptionTab*>` 读 shape 分档绘制
 * （qcommonstyle.cpp:1847-1946：Rounded 档不画、Triangular 档画梯形多边形；
 * qfusionstyle.cpp:1661-1759：Rounded 档画半径 2 的圆角矩形、Triangular 档
 * 回落 QCommonStyle）。本库此前 m_shape 只存不画 ⇒ Rounded/Triangular 像素全同。
 * 断言口径：同一页签条在 Rounded(0..3) 与同朝向 Triangular(+4) 两态各抓一次，
 * 全图差异像素数必须 > 0。 */

/** @brief 两图在矩形内的差异像素数（同 XTabBarAlignTest 的 tb_countDiff）。 */
static int xtw_countDiff(const XImage* a, const XImage* b, const XRect* r)
{
    int x;
    int y;
    int n = 0;
    if (!a || !b || !r) return 0;
    for (y = r->y; y < r->y + r->height; ++y) {
        for (x = r->x; x < r->x + r->width; ++x) {
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++n;
        }
    }
    return n;
}

/** @brief 建一个已 show 的无边框页签条（抓图口径同 XTabBarAlignTest⑥：
 *         带装饰的顶层会把标题条画进抓图）。 */
static XTabBar* xtw_shownBar(int w, int h)
{
    XTabBar* bar = XTabBar_create(
        NULL, (XWidgetFlags)(XWindowType_Window |
                             XWindowType_FramelessWindowHint));
    if (!bar) return NULL;
    XWidget_setGeometry((XWidget*)bar, 0, 0, w, h);
    XWidget_show((XWidget*)bar);
    return bar;
}

XQ_TEST(XTabWidget, tabShapeOutlineConsumed)
{
    int o;
    for (o = 0; o < 4; ++o) {
        XTabBar* bar = xtw_shownBar(240, 80);
        XImage* rounded;
        XImage* triangular;
        XRect all;
        XQ_REQUIRE(bar != NULL);
        XTabBar_addTab_2(bar, "First");
        XTabBar_addTab_2(bar, "Second");
        XTabBar_setCurrentIndex(bar, 0);

        /* 圆角族朝向 o（0=N/1=S/2=W/3=E）。 */
        XTabBar_setShape(bar, o);
        XQ_EQ_I64(XTabBar_shape(bar), o);
        rounded = XWidget_grab((const XWidget*)bar);
        XQ_REQUIRE(rounded != NULL);

        /* 同朝向三角族（Qt 编号 +4）。 */
        XTabBar_setShape(bar, o + 4);
        XQ_EQ_I64(XTabBar_shape(bar), o + 4);
        triangular = XWidget_grab((const XWidget*)bar);
        XQ_REQUIRE(triangular != NULL);

        XRect_init(&all, 0, 0, XImage_width(rounded),
                   XImage_height(rounded));
        XQ_CHECK_MSG(xtw_countDiff(rounded, triangular, &all) > 0,
                     "朝向 %d：Rounded(shape=%d) 与 Triangular(shape=%d) "
                     "的页签轮廓必须有像素差（m_shape 须被绘制消费）",
                     o, o, o + 4);

        XClassDelete((XClass*)triangular);
        XClassDelete((XClass*)rounded);
        XClassDelete((XClass*)bar);
        XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    }
}

/* ============ ⑪ documentMode 的视觉消费（矩阵偏差 2，2026-11-18） =======
 * 依据：Qt 的 QTabWidget::setDocumentMode 是四联动
 * （qtabwidget.cpp:1367-1374）——documentMode=enable、expanding=!enable、
 * drawBase=enable、setUpLayout；**样式层本身不消费 documentMode**
 * （本机 Qt 6.8.0 + Fusion offscreen 探针：独立 QTabBar 只改 documentMode
 * 前后 0 像素差；容器层差异全部来自 expanding/drawBase 联动）。 */

XQ_TEST(XTabWidget, documentModeVisualConsumption)
{
    XTabWidget* tw = XTabWidget_create(NULL, 0);
    XWidget* p1;
    XWidget* p2;
    XTabBar* bar;
    XImage* before;
    XImage* after;
    XImage* restored;
    XRect barRect;

    XQ_REQUIRE(tw != NULL);
    p1 = XWidget_create(NULL, 0);
    p2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(p1 && p2);
    XWidget_setGeometry((XWidget*)tw, 0, 0, 400, 260);
    XQ_EQ_I64(XTabWidget_addTab_2(tw, p1, "First"), 0);
    XQ_EQ_I64(XTabWidget_addTab_2(tw, p2, "Second"), 1);
    XWidget_show((XWidget*)tw);
    bar = XTabWidget_tabBar(tw);
    XQ_REQUIRE(bar != NULL);

    /* 缺省：QTabWidget 建条即 setExpanding(!documentMode)=true
     * （qtabwidget.cpp:734），并对自建条 setDrawBase(false)
     * （qtabwidget.cpp:203）——普通模式不画页签条基底横条，靠容器边框
     * 分隔。注意 QTabBar **自身**的缺省 drawBase 是 true
     * （qtabbar_p.h:56），只有容器里这一条被构造期关掉。 */
    XQ_CHECK(!XTabWidget_documentMode(tw));
    XQ_CHECK(XTabBar_expanding(bar));
    XQ_CHECK_MSG(!XTabBar_drawBase(bar),
                 "QTabWidget 内嵌页签条缺省 drawBase=false"
                 "（qtabwidget.cpp:203 tabBar->setDrawBase(false)）");
    /* 抓**页签条**（子控件）而非容器：子控件走 XWidget_grab 路径 2 的
     * 同步子树重绘；顶层容器的路径 1 直读后备存储旧图（未上屏刷新时
     * 读不到新态）。documentMode 的视觉差异正落在页签条上。 */
    before = XWidget_grab((const XWidget*)bar);
    XQ_REQUIRE(before != NULL);

    XTabWidget_setDocumentMode(tw, true);
    /* 四联动逐条落地。 */
    XQ_CHECK(XTabWidget_documentMode(tw));
    XQ_CHECK(XTabBar_documentMode(bar));
    XQ_CHECK_MSG(!XTabBar_expanding(bar),
                 "文档模式须关闭 expanding（Qt: setExpanding(!enabled)）");
    XQ_CHECK_MSG(XTabBar_drawBase(bar),
                 "文档模式须**开启** drawBase（Qt: setDrawBase(enabled)，"
                 "qtabwidget.cpp:1372）");
    after = XWidget_grab((const XWidget*)bar);
    XQ_REQUIRE(after != NULL);
    XRect_init(&barRect, 0, 0, XImage_width(before), XImage_height(before));
    XQ_CHECK_MSG(xtw_countDiff(before, after, &barRect) > 0,
                 "documentMode 开关必须改变页签条绘制（平铺 + 出现基线）");

    /* 关回去：三项属性恢复、绘制逐像素回到原状。 */
    XTabWidget_setDocumentMode(tw, false);
    XQ_CHECK(!XTabWidget_documentMode(tw));
    XQ_CHECK(XTabBar_expanding(bar));
    XQ_CHECK(!XTabBar_drawBase(bar));
    restored = XWidget_grab((const XWidget*)bar);
    XQ_REQUIRE(restored != NULL);
    XQ_CHECK_MSG(xtw_countDiff(before, restored, &barRect) == 0,
                 "documentMode 关回后页签条绘制应与原状逐像素一致");

    XClassDelete((XClass*)restored);
    XClassDelete((XClass*)after);
    XClassDelete((XClass*)before);

    /* 独立页签条：documentMode 单独开关**不应**改变绘制（Qt 实测 0 像素差）
     * ——防止把「无边框」错误塞进样式/页签条自己的绘制分支。 */
    {
        XTabBar* solo = xtw_shownBar(200, 40);
        XImage* s1;
        XImage* s2;
        XRect all;
        XQ_REQUIRE(solo != NULL);
        XTabBar_addTab_2(solo, "aa");
        XTabBar_addTab_2(solo, "bb");
        s1 = XWidget_grab((const XWidget*)solo);
        XQ_REQUIRE(s1 != NULL);
        XTabBar_setDocumentMode(solo, true);
        s2 = XWidget_grab((const XWidget*)solo);
        XQ_REQUIRE(s2 != NULL);
        XRect_init(&all, 0, 0, XImage_width(s1), XImage_height(s1));
        XQ_CHECK_MSG(xtw_countDiff(s1, s2, &all) == 0,
                     "独立页签条 documentMode 不应自带绘制分支"
                     "（Qt 6.8 实测 0 像素差，效果由容器联动下发）");
        XClassDelete((XClass*)s2);
        XClassDelete((XClass*)s1);
        XClassDelete((XClass*)solo);
    }

    XTabWidget_clear(tw);
    XWidget_setParent(p1, NULL, 0);
    XWidget_setParent(p2, NULL, 0);
    XClassDelete((XClass*)p1);
    XClassDelete((XClass*)p2);
    XClassDelete((XClass*)tw);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ============ ⑫ removeTab 保持父关系（矩阵偏差 3，2026-11-18） ==========
 * 依据：QTabWidget::removeTab（qtabwidget.cpp:627-632）→
 * QStackedLayout::takeAt（qstackedlayout.cpp:231-252）：页**只 hide、父不变**
 * （仍挂在内部页栈上）⇒ 不被提前析构、随容器析构。此前本库摘父归调用方。 */

static int xtw_destroyHits = 0;

static void xtw_destroyedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++xtw_destroyHits;
}

XQ_TEST(XTabWidget, removeTabKeepsPageParentedToContainer)
{
    XTabWidget* tw = XTabWidget_create(NULL, 0);
    XWidget* page = XWidget_create(NULL, 0);
    XObject* observer;
    XQ_REQUIRE(tw != NULL && page != NULL);
    observer = XObject_create();
    XQ_REQUIRE(observer != NULL);
    xtw_destroyHits = 0;
    XQ_REQUIRE(XObject_connect((XObject*)page,
                               XSignal(XObject_destroyed_signal), observer,
                               xtw_destroyedSlot,
                               XConnectionType_Direct) != NULL);

    XQ_EQ_I64(XTabWidget_addTab_2(tw, page, "页"), 0);
    /* 在册时页挂在内部页容器上（不是容器本体）。 */
    XQ_CHECK(XWidget_parentWidget(page) != (XWidget*)tw);
    XQ_CHECK(XWidget_parentWidget(page) != NULL);

    XTabWidget_removeTab(tw, 0);
    /* Qt：页只 hide、仍以页栈为父（本库等价物=容器本体）。 */
    XQ_EQ_I64(XTabWidget_count(tw), 0);
    XQ_EQ_I64(XTabWidget_indexOf(tw, page), -1);
    XQ_CHECK_MSG(XWidget_parentWidget(page) == (XWidget*)tw,
                 "removeTab 后页仍须以容器为父（Qt 页栈父关系）");
    XQ_CHECK(XWidget_isHidden(page));
    XQ_CHECK_MSG(xtw_destroyHits == 0,
                 "removeTab 不得销毁页控件（Qt: 页本身不被删）");

    /* 随容器析构（Qt：页是页栈的子控件，页栈随容器释放）。 */
    XClassDelete((XClass*)tw);
    XQ_CHECK_MSG(xtw_destroyHits == 1,
                 "页控件应随选项卡容器析构而释放（Qt 父关系语义）");
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);

    /* clear 路径同口径（第二页）。 */
    {
        XTabWidget* tw2 = XTabWidget_create(NULL, 0);
        XWidget* p2 = XWidget_create(NULL, 0);
        XQ_REQUIRE(tw2 != NULL && p2 != NULL);
        XQ_REQUIRE(XObject_connect((XObject*)p2,
                                   XSignal(XObject_destroyed_signal),
                                   observer, xtw_destroyedSlot,
                                   XConnectionType_Direct) != NULL);
        XQ_EQ_I64(XTabWidget_addTab_2(tw2, p2, "页2"), 0);
        XTabWidget_clear(tw2);
        XQ_CHECK(XWidget_parentWidget(p2) == (XWidget*)tw2);
        XQ_CHECK(XWidget_isHidden(p2));
        XQ_CHECK(xtw_destroyHits == 1);
        XClassDelete((XClass*)tw2);
        XQ_CHECK_MSG(xtw_destroyHits == 2,
                     "clear 后页控件同样随容器析构释放");
        XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    }

    XClassDelete((XClass*)observer);
}

/* ============ ⑬ West/East 页签的文本旋转（矩阵偏差 4，2026-11-18） ======
 * 依据：Qt CE_TabBarTabLabel 对 verticalTabs 施加 ±90° QTransform
 * （qcommonstyle.cpp:2010-2023：West 族 newRot=-90、East 族 +90）。
 * 断言口径：调色板刷白（页底/亮暗边/控件底全白）后抓图，**只有文本墨水**
 * 非白 ⇒ 墨水包围盒的长轴即文本方向：横排宽>高、竖排高>宽。 */

/** @brief 调色板刷白：仅保留 WindowText（黑），隔离文本墨水。 */
static void xtw_whiteOutPalette(XTabBar* bar)
{
    static const XPaletteColorGroup groups[3] = {
        XPaletteColorGroup_Active, XPaletteColorGroup_Inactive,
        XPaletteColorGroup_Disabled
    };
    static const XPaletteColorRole whites[6] = {
        XPaletteColorRole_Window, XPaletteColorRole_Base,
        XPaletteColorRole_Button, XPaletteColorRole_Light,
        XPaletteColorRole_Dark, XPaletteColorRole_Mid
    };
    XPalette pal = XWidget_palette((XWidget*)bar);
    XColor white;
    XColor black;
    int g;
    int i;
    XColor_init_rgb(&white, 255, 255, 255, 255);
    XColor_init_rgb(&black, 0, 0, 0, 255);
    for (g = 0; g < 3; ++g) {
        for (i = 0; i < 6; ++i)
            XPalette_setColor(&pal, groups[g], whites[i], white);
        XPalette_setColor(&pal, groups[g], XPaletteColorRole_WindowText,
                          black);
    }
    XWidget_setPalette((XWidget*)bar, &pal);
}

/** @brief 矩形内非白像素的包围盒（无墨水返回 false）。 */
static bool xtw_inkBox(const XImage* img, const XRect* r, XRect* out)
{
    int x;
    int y;
    int minx = 0x7fffffff;
    int miny = 0x7fffffff;
    int maxx = -1;
    int maxy = -1;
    if (!img || !r || !out) return false;
    for (y = r->y; y < r->y + r->height; ++y) {
        for (x = r->x; x < r->x + r->width; ++x) {
            if ((XImage_pixel(img, x, y) & 0x00FFFFFFu) != 0x00FFFFFFu) {
                if (x < minx) minx = x;
                if (y < miny) miny = y;
                if (x > maxx) maxx = x;
                if (y > maxy) maxy = y;
            }
        }
    }
    if (maxx < 0) return false;
    XRect_init(out, minx, miny, maxx - minx + 1, maxy - miny + 1);
    return true;
}

XQ_TEST(XTabWidget, westEastTabsRotateText)
{
    /* 横排对照（shape=0）+ 竖排两朝向（2=West、3=East）。 */
    static const int shapes[3] = { 0, 2, 3 };
    int k;
    for (k = 0; k < 3; ++k) {
        int shape = shapes[k];
        bool vertical = (shape >= 2);
        XTabBar* bar = vertical ? xtw_shownBar(40, 220)
                                : xtw_shownBar(240, 60);
        XImage* img;
        XRect tab;
        XRect ink;
        bool hasInk;
        XQ_REQUIRE(bar != NULL);
        xtw_whiteOutPalette(bar);
        XTabBar_addTab_2(bar, "WATER");
        XTabBar_setShape(bar, shape);
        XQ_EQ_I64(XTabBar_shape(bar), shape);
        img = XWidget_grab((const XWidget*)bar);
        XQ_REQUIRE(img != NULL);
        tab = XTabBar_tabRect(bar, 0);
        XQ_REQUIRE(!XRect_isNull(&tab));
        hasInk = xtw_inkBox(img, &tab, &ink);
        XQ_CHECK_MSG(hasInk,
                     "shape=%d 的页签内应测得文本墨水（调色板刷白后）",
                     shape);
        if (!hasInk) {
            XClassDelete((XClass*)img);
            XClassDelete((XClass*)bar);
            XCoreApplication_sendPostedEvents(NULL,
                                              XEVENT_TYPE_DEFERRED_DELETE);
            continue;
        }
        if (vertical) {
            XQ_CHECK_MSG(ink.height > ink.width * 2,
                         "shape=%d（竖排）文本应旋转 ±90°：墨水盒 %dx%d "
                         "应高 > 宽（Qt CE_TabBarTabLabel 的 verticalTabs "
                         "旋转，qcommonstyle.cpp:2010-2023）",
                         shape, ink.width, ink.height);
        } else {
            XQ_CHECK_MSG(ink.width > ink.height * 2,
                         "shape=%d（横排）文本应水平：墨水盒 %dx%d 应宽 > 高",
                         shape, ink.width, ink.height);
        }
        XClassDelete((XClass*)img);
        XClassDelete((XClass*)bar);
        XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    }
}

/** @brief 容器层入口：setTabPosition(West) 映射成 RoundedWest 后，
 *         页签文本确实竖排（验收项④的原始措辞是 tabPosition=West/East）。 */
XQ_TEST(XTabWidget, westEastTabPositionDrawsVerticalText)
{
    int pos;
    for (pos = 2; pos <= 3; ++pos) {
        XTabWidget* tw = XTabWidget_create(NULL, 0);
        XWidget* page;
        XTabBar* bar;
        XImage* img;
        XRect tab;
        XRect ink;
        bool hasInk;
        XQ_REQUIRE(tw != NULL);
        page = XWidget_create(NULL, 0);
        XQ_REQUIRE(page != NULL);
        XWidget_setGeometry((XWidget*)tw, 0, 0, 400, 300);
        XQ_EQ_I64(XTabWidget_addTab_2(tw, page, "WATER"), 0);
        XWidget_show((XWidget*)tw);
        bar = XTabWidget_tabBar(tw);
        XQ_REQUIRE(bar != NULL);
        xtw_whiteOutPalette(bar);
        XTabWidget_setTabPosition(tw, pos);
        /* 位置 → 形状映射（Qt updateTabBarPosition，qtabwidget.cpp:960-982）。 */
        XQ_EQ_I64(XTabBar_shape(bar), pos);
        img = XWidget_grab((const XWidget*)bar);
        XQ_REQUIRE(img != NULL);
        tab = XTabBar_tabRect(bar, 0);
        XQ_REQUIRE(!XRect_isNull(&tab));
        hasInk = xtw_inkBox(img, &tab, &ink);
        XQ_CHECK_MSG(hasInk, "tabPosition=%d 的页签内应测得文本墨水", pos);
        if (hasInk) {
            XQ_CHECK_MSG(ink.height > ink.width * 2,
                         "tabPosition=%d（West/East）文本应竖排：墨水盒 %dx%d "
                         "应高 > 宽", pos, ink.width, ink.height);
        }
        XClassDelete((XClass*)img);
        XTabWidget_clear(tw);
        XWidget_setParent(page, NULL, 0);
        XClassDelete((XClass*)page);
        XClassDelete((XClass*)tw);
        XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    }
}

/* ============ ⑭ setTabText/setTabIcon 通知父布局（2026-11-22 Qt 对齐） ======
 * 依据：
 *  - QTabWidget::setTabText（qtabwidget.cpp:461-466）转发后 setUpLayout；
 *    QTabWidget::setTabIcon（:481-486）同样无条件 setUpLayout；
 *    setUpLayout 尾部 `update(); updateGeometry();`（:816-818）。
 *  - QTabBar::setTabText → refresh() → `q->updateGeometry()`（qtabbar.cpp:
 *    1189-1201 → :823-843）。
 * 断言口径同 XToolBoxAlignTest.itemIconInvalidatesGeometry：
 * host+XBoxLayout，容器的 updateGeometry 必须使父布局 m_isDirty 置位。 */
XQ_TEST(XTabWidget, textAndIconInvalidateParentGeometry)
{
    XWidget* host;
    XBoxLayout* layout;
    XTabWidget* tw;
    XWidget* page;

    host = XWidget_create(NULL, 0);
    XQ_REQUIRE(host != NULL);
    layout = XBoxLayout_create(XBoxLayoutDirection_TopToBottom, NULL);
    XQ_REQUIRE(layout != NULL);
    tw = XTabWidget_create(host, 0); /* 须有父：updateGeometry 走父布局失效。 */
    XQ_REQUIRE(tw != NULL);
    page = XWidget_create(NULL, 0);
    XQ_REQUIRE(page != NULL);
    XWidget_setLayout(host, (XLayout*)layout);
    XBoxLayout_addWidget(layout, (XWidget*)tw);
    XWidget_resize(host, 320, 240);
    XQ_EQ_I64(XTabWidget_addTab_2(tw, page, "页"), 0);
    XWidget_show(host);

    layout->m_base.m_isDirty = 0;
    XTabWidget_setTabText_2(tw, 0, "改名");
    XQ_CHECK_MSG(layout->m_base.m_isDirty != 0,
                 "setTabText 必须使父布局失效（QTabWidget::setTabText → "
                 "setUpLayout → updateGeometry，qtabwidget.cpp:461-466/816-818）");

    layout->m_base.m_isDirty = 0;
    XTabWidget_setTabIcon_2(tw, 0, "xq-no-such-icon.png");
    XQ_CHECK_MSG(layout->m_base.m_isDirty != 0,
                 "setTabIcon 必须使父布局失效（QTabWidget::setTabIcon → "
                 "setUpLayout → updateGeometry，qtabwidget.cpp:481-486/816-818）");

    /* 清图标（有→无）同样改变首选尺寸。 */
    layout->m_base.m_isDirty = 0;
    XTabWidget_setTabIcon(tw, 0, NULL);
    XQ_CHECK_MSG(layout->m_base.m_isDirty != 0,
                 "清除页签图标（占位消失）同样须 updateGeometry");

    XClassDelete((XClass*)host); /* tw/page 随 host 析构。 */
    XClassDelete((XClass*)layout); /* 借用布局归调用方。 */
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ============ ⑮ CT_TabWidget padding 进入 sizeHint/minimum/hfw ==========
 * 依据：QTabWidget::sizeHint（qtabwidget.cpp:871）、minimumSizeHint（:904）
 * 末尾 `style()->sizeFromContents(CT_TabWidget, &opt, sz, this)`；
 * heightForWidth 以 `sizeFromContents(CT_TabWidget, &opt, QSize(0,0))`
 * 求 padding、内容宽 = width − padding.width、返回 + padding.height
 * （:917-918/:948）。QCommonStyle 的 CT_TabWidget 恒 +4×4
 * （qcommonstyle.cpp:5008-5010；探针确认 QCommonStyle/应用样式均 4×4）。 */
XQ_TEST(XTabWidget, ctTabWidgetPaddingApplied)
{
    XTabWidget* tw = XTabWidget_create(NULL, 0);
    XWidget* page;
    XSize pageHint;
    XSize pageMin;
    XSize barHint;
    XSize barMin;
    XSize hint;
    XSize minHint;
    int expected;

    XQ_REQUIRE(tw != NULL);
    page = XWidget_create(NULL, 0);
    XQ_REQUIRE(page != NULL);
    XSize_init(&pageHint, 100, 60);
    XSize_init(&pageMin, 40, 20);
    XWidget_setSizeHint(page, &pageHint);
    XWidget_setMinimumSizeHint(page, &pageMin);
    /* hfw 页须在 addTab 前挂好（容器按页集合重挂 hfw 回调）。 */
    XWidget_setHeightForWidthHandler(page, xtw_hfwHandler, NULL);
    XQ_EQ_I64(XTabWidget_addTab_2(tw, page, "页"), 0);

    barHint = XWidget_sizeHint_base((XWidget*)XTabWidget_tabBar(tw));
    hint = XWidget_sizeHint_base((XWidget*)tw);
    XQ_EQ_I64(hint.width,
              (100 > barHint.width ? 100 : barHint.width) +
                  XTW_CT_TABWIDGET_PADDING);
    XQ_EQ_I64(hint.height,
              60 + barHint.height + XTW_CT_TABWIDGET_PADDING);

    barMin = XWidget_minimumSizeHint_base((XWidget*)XTabWidget_tabBar(tw));
    minHint = XWidget_minimumSizeHint_base((XWidget*)tw);
    XQ_EQ_I64(minHint.width,
              (40 > barMin.width ? 40 : barMin.width) +
                  XTW_CT_TABWIDGET_PADDING);
    XQ_EQ_I64(minHint.height,
              20 + barMin.height + XTW_CT_TABWIDGET_PADDING);

    /* heightForWidth(400)：内容宽 396 → 页高 99；返回 99 + 条高 + 4。 */
    expected = (400 - XTW_CT_TABWIDGET_PADDING) / 4 + barHint.height +
               XTW_CT_TABWIDGET_PADDING;
    XQ_EQ_I64(XWidget_heightForWidth((XWidget*)tw, 400), expected);

    XTabWidget_clear(tw);
    XWidget_setParent(page, NULL, 0);
    XClassDelete((XClass*)page);
    XClassDelete((XClass*)tw);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ============ ⑯ documentMode 页容器 margins 归零（qtabwidget.cpp:244-248）
 * 依据：QTabWidgetPrivate::initBasicStyleOption 在 documentMode 把
 * lineWidth 置 0 ⇒ SE_TabWidgetTabContents 不内缩（qcommonstyle.cpp:
 * 2828-2829 只按 lineWidth 内缩）。页容器自身几何不随模式改变
 * （XTabWidgetFrameAlignTest.documentModeKeepsPageGeometry 的验收保留）。 */
XQ_TEST(XTabWidget, documentModeZeroesPageMargins)
{
    XTabWidget* tw = XTabWidget_create(NULL, 0);
    XWidget* page;
    XMargins margins;
    XRect before;
    XRect after;

    XQ_REQUIRE(tw != NULL);
    page = XWidget_create(NULL, 0);
    XQ_REQUIRE(page != NULL);
    XWidget_setGeometry((XWidget*)tw, 0, 0, 300, 200);
    XQ_EQ_I64(XTabWidget_addTab_2(tw, page, "页"), 0);
    XQ_REQUIRE(tw->m_pages[0] != NULL);

    /* 普通模式：按边框厚度内缩（PM_DefaultFrameWidth > 0）。 */
    margins = XWidget_contentsMargins(tw->m_pages[0]);
    XQ_CHECK_MSG(margins.left > 0 && margins.top > 0 &&
                     margins.right > 0 && margins.bottom > 0,
                 "普通模式页容器客户区须按边框厚度内缩（防不透明页盖边框）");
    before = XWidget_geometry(tw->m_pages[0]);

    XTabWidget_setDocumentMode(tw, true);
    margins = XWidget_contentsMargins(tw->m_pages[0]);
    XQ_CHECK_MSG(margins.left == 0 && margins.top == 0 &&
                     margins.right == 0 && margins.bottom == 0,
                 "documentMode 时 lineWidth=0 ⇒ 页容器 margins 必须为 0"
                 "（qtabwidget.cpp:244-248）");
    after = XWidget_geometry(tw->m_pages[0]);
    XQ_EQ_I64(after.x, before.x);
    XQ_EQ_I64(after.y, before.y);
    XQ_EQ_I64(after.width, before.width);
    XQ_EQ_I64(after.height, before.height);

    /* 关回去：内缩恢复。 */
    XTabWidget_setDocumentMode(tw, false);
    margins = XWidget_contentsMargins(tw->m_pages[0]);
    XQ_CHECK(margins.left > 0 && margins.top > 0 &&
             margins.right > 0 && margins.bottom > 0);

    XTabWidget_clear(tw);
    XWidget_setParent(page, NULL, 0);
    XClassDelete((XClass*)page);
    XClassDelete((XClass*)tw);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABBAR_ON && XTABWIDGET_ON */
