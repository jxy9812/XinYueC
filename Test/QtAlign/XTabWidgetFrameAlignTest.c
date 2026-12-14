/**
 * @file       XTabWidgetFrameAlignTest.c
 * @brief      XTabWidget 容器边框 × Qt 6.8 QTabWidget 对齐契约测试。
 * @details    对齐依据：
 *             - Qt 6.8.3 源码 qtabwidget.cpp:1254-1280：
 *               `QTabWidget::paintEvent` 在 `documentMode()` 为真时先对可见
 *               TopLeft/TopRight 角部件画 PE_FrameTabBarBase（:1258-1275）
 *               再 return（**不画 PE_FrameTabWidget**）；否则
 *               `initStyleOption(&opt); opt.rect = d->panelRect;
 *               p.drawPrimitive(QStyle::PE_FrameTabWidget, opt);`；
 *               panelRect/contentsRect 的 lineWidth 见 qtabwidget.cpp:244-248
 *               与 qcommonstyle.cpp:2800-2830；
 *             - qcommonstyle.cpp:430-434 → qdrawutil.cpp:538-550：
 *               QCommonStyle 的 PE_FrameTabWidget = qDrawWinPanel 凸起面板；
 *               qfusionstyle.cpp:822-849：Fusion 同分支 = tabFrameColor
 *               填充 + outline 双层描边；本库按任务口径取调色板
 *               Mid 描边 + Window 填充；
 *             - qtabbar.cpp:183-186：`QTabBar::initBasicStyleOption` 在
 *               `qobject_cast<const QTabWidget*>(q->parentWidget())` 命中时
 *               `option->features |= QStyleOptionTab::HasFrame`；
 *               Fusion 的 CE_TabBarTabShape 用该位选择页签底色
 *               （qfusionstyle.cpp:1713-1715）。
 * @note       用例经 XQ_TEST 自注册，由 `--test qt-align` 统一执行；
 *             泄漏门零容忍（--leak-tolerance=0）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

/* 边框绘制依赖样式引擎/调色板/窗口事件；对应模块裁剪时不注册本组用例
 * （不制造恒真断言，也不在无边框实现的构建里假报失败）。 */
#if XGUI_ON && XWIDGET_ON && XTABBAR_ON && XTABWIDGET_ON && \
    XSTYLE_ON && XPALETTE_ON && XWINDOWEVENT_ON

#include "XTabWidget.h"
#include "XTabBar.h"
#include "XWidget.h"
#include "XWidget_Protected.h"
#include "XObject.h"
#include "XImage.h"
#include "XPainter.h"
#include "XStyle.h"
#include "XStyleOption.h"
#include "XPalette.h"
#include "XColor.h"
#include "XMemory.h"
#include "XClass.h"
#include "XCoreApplication.h"

/* 测试用固定调色板：容器边框/角件基线的颜色来源可从外部精确判定（不依赖
 * 宿主平台主题）。Window = 0xFF102030、Mid = 0xFF405060、
 * Light = 0xFFA0B0C0（PE_FrameTabBarBase 的 North 线色）。 */
#define XTWF_TEST_WINDOW 0xFF102030u
#define XTWF_TEST_MID    0xFF405060u
#define XTWF_TEST_LIGHT  0xFFA0B0C0u
#define XTWF_TEST_PAGE   0xFF00FF00u /* 不透明页底色（复核探针同色）。 */

/** @brief 给控件灌入固定 Window/Mid/Light 调色板（三组同值，Current
 *         归一化到 Active；绘制端 xcs_color 读 Current）。 */
static void xtwf_setTestPalette(XWidget* widget)
{
    static const XPaletteColorGroup groups[3] = {
        XPaletteColorGroup_Active,
        XPaletteColorGroup_Inactive,
        XPaletteColorGroup_Disabled
    };
    XPalette pal = XWidget_palette(widget);
    XColor window;
    XColor mid;
    XColor light;
    int g;
    XColor_init_rgb(&window, 0x10, 0x20, 0x30, 255);
    XColor_init_rgb(&mid, 0x40, 0x50, 0x60, 255);
    XColor_init_rgb(&light, 0xA0, 0xB0, 0xC0, 255);
    for (g = 0; g < 3; ++g) {
        XPalette_setColor(&pal, groups[g], XPaletteColorRole_Window, window);
        XPalette_setColor(&pal, groups[g], XPaletteColorRole_Mid, mid);
        XPalette_setColor(&pal, groups[g], XPaletteColorRole_Light, light);
    }
    XWidget_setPalette(widget, &pal);
}

/** @brief 给不透明页灌入 Base=XTWF_TEST_PAGE 的调色板并开 autoFill。 */
static void xtwf_makeOpaquePage(XWidget* page)
{
    static const XPaletteColorGroup groups[3] = {
        XPaletteColorGroup_Active,
        XPaletteColorGroup_Inactive,
        XPaletteColorGroup_Disabled
    };
    XPalette pal = XWidget_palette(page);
    XColor green;
    int g;
    XColor_init_rgb(&green, 0x00, 0xFF, 0x00, 255);
    for (g = 0; g < 3; ++g)
        XPalette_setColor(&pal, groups[g], XPaletteColorRole_Base, green);
    XWidget_setPalette(page, &pal);
    XWidget_setBackgroundRole(page, XPaletteColorRole_Base);
    XWidget_setAutoFillBackground(page, true);
}

/** @brief 建一个 400x260 的选项卡容器（宿主顶层 + 两个空页）。
 * @param hostOut 输出宿主顶层控件（调用方释放；容器为它的子控件）。
 * @return 容器指针；失败返回 NULL。 */
static XTabWidget* xtwf_createTabWidget(XWidget** hostOut)
{
    XWidget* host;
    XTabWidget* tw;
    XWidget* p1;
    XWidget* p2;

    if (hostOut) *hostOut = NULL;
    host = XWidget_create(NULL, (XWidgetFlags)(
        XWindowType_Window | XWindowType_FramelessWindowHint));
    if (!host) return NULL;
    XWidget_setGeometry(host, 0, 0, 400, 260);
    tw = XTabWidget_create(host, 0);
    if (!tw) {
        XClassDelete((XClass*)host);
        return NULL;
    }
    XWidget_setGeometry((XWidget*)tw, 0, 0, 400, 260);
    p1 = XWidget_create(NULL, 0);
    p2 = XWidget_create(NULL, 0);
    if (!p1 || !p2) {
        if (p1) XClassDelete((XClass*)p1);
        if (p2) XClassDelete((XClass*)p2);
        XClassDelete((XClass*)tw);
        XClassDelete((XClass*)host);
        return NULL;
    }
    if (XTabWidget_addTab_2(tw, p1, "First") != 0 ||
        XTabWidget_addTab_2(tw, p2, "Second") != 1) {
        xq_fail_at(__FILE__, __LINE__, "XTabWidget_addTab 失败");
        /* 未被接管的页自行回收；已接管的随 host 子树级联。 */
        if (XWidget_parentWidget(p1) == NULL) XClassDelete((XClass*)p1);
        if (XWidget_parentWidget(p2) == NULL) XClassDelete((XClass*)p2);
        XClassDelete((XClass*)host);
        return NULL;
    }
    XWidget_show((XWidget*)tw);
    XWidget_show(host);
    if (hostOut) *hostOut = host;
    return tw;
}

/* ============ ① 普通模式有容器边框 / documentMode 后消失 ============ */

XQ_TEST(XTabWidgetFrame, containerFrameOnlyOutsideDocumentMode)
{
    XWidget* host = NULL;
    XTabWidget* tw = xtwf_createTabWidget(&host);
    XTabBar* bar;
    XImage* normal;
    XImage* doc;
    int w = 400;
    int h = 260;
    int barH;

    XQ_REQUIRE(tw != NULL && host != NULL);
    xtwf_setTestPalette((XWidget*)tw);
    bar = XTabWidget_tabBar(tw);
    XQ_REQUIRE(bar != NULL);
    barH = XTabBar_barHeightHint(bar, w);
    XQ_CHECK(barH > 0 && barH < h);

    XQ_CHECK(!XTabWidget_documentMode(tw));
    normal = XWidget_grab((const XWidget*)tw);
    XQ_REQUIRE(normal != NULL);

    /* 页区四边 = Mid 描边；页区内部 = Window 填充（xcs_drawFrameTabWidget）。 */
    XQ_CHECK_MSG(XImage_pixel(normal, 0, barH + 20) == XTWF_TEST_MID,
                 "普通模式左缘应有 Mid 边框（x=0,y=%d）", barH + 20);
    XQ_CHECK_MSG(XImage_pixel(normal, w - 1, barH + 20) == XTWF_TEST_MID,
                 "普通模式右缘应有 Mid 边框（x=%d,y=%d）", w - 1, barH + 20);
    XQ_CHECK_MSG(XImage_pixel(normal, w / 2, h - 1) == XTWF_TEST_MID,
                 "普通模式底边应有 Mid 边框（x=%d,y=%d）", w / 2, h - 1);
    XQ_CHECK_MSG(XImage_pixel(normal, w / 2, barH) == XTWF_TEST_MID,
                 "普通模式页区顶边应有 Mid 边框（x=%d,y=%d）", w / 2, barH);
    XQ_CHECK_MSG(XImage_pixel(normal, w / 2, barH + 20) == XTWF_TEST_WINDOW,
                 "普通模式页区内部应以 Window 填充（x=%d,y=%d）",
                 w / 2, barH + 20);

    /* [复核 2026-11-18 低优先] 页签接地色必须与容器边框同源：容器单独
     * setPalette 后，页签条（未显式设调色板）应继承容器调色板。选中页签
     * 贴 pane 的 1px 接地条在 HasFrame 下取 Window，故底边中点应等于
     * 容器的 Window 色，而不是应用缺省调色板。 */
    {
        XRect tab0;
        tab0 = XTabBar_tabRect(bar, 0);
        XQ_REQUIRE(!XRect_isNull(&tab0));
        XQ_CHECK_MSG(XImage_pixel(normal, tab0.x + tab0.width / 2,
                                  tab0.y + tab0.height - 1)
                         == XTWF_TEST_WINDOW,
                     "选中页签接地条应取容器调色板 Window（复核低优先项）");
    }

    /* documentMode：Qt 的 paintEvent 先补角件基底线再 return
     * （qtabwidget.cpp:1258-1276）⇒ 容器边框（PE_FrameTabWidget）**不画**。
     * 判据取页区四边的 Mid 描边消失；**不能**用页区内部像素判「是否被容器
     * 底色填充」——`QWidget::grab()` 带 DrawWindowBackground|DrawChildren|
     * IgnoreMask（qwidget.cpp:5246），render 把它映射成 DrawAsRoot
     * （qwidget.cpp:5720-5725），根控件在 paintEvent 前由 paintBackground
     * 以 palette Window 填满整个抓图区域（qwidget.cpp:2281-2306；
     * autoFillBackground=false 亦然）⇒ 内部像素恒为 Window，与「容器是否
     * 填充页区」不可区分。 */
    XTabWidget_setDocumentMode(tw, true);
    XQ_CHECK(XTabWidget_documentMode(tw));
    doc = XWidget_grab((const XWidget*)tw);
    XQ_REQUIRE(doc != NULL);
    XQ_CHECK_MSG(XImage_pixel(doc, 0, barH + 20) != XTWF_TEST_MID,
                 "documentMode 后左缘边框必须消失");
    XQ_CHECK_MSG(XImage_pixel(doc, w - 1, barH + 20) != XTWF_TEST_MID,
                 "documentMode 后右缘边框必须消失");
    XQ_CHECK_MSG(XImage_pixel(doc, w / 2, h - 1) != XTWF_TEST_MID,
                 "documentMode 后底边边框必须消失");
    XQ_CHECK_MSG(XImage_pixel(doc, w / 2, barH + 20) == XTWF_TEST_WINDOW,
                 "documentMode 后页区内部 = grab 的 DrawWindowBackground "
                 "Window 底（边框已整段跳过；Qt qwidget.cpp:2281-2306）");

    XTabWidget_setDocumentMode(tw, false);
    XQ_CHECK(!XTabWidget_documentMode(tw));

    XClassDelete((XClass*)doc);
    XClassDelete((XClass*)normal);
    XClassDelete((XClass*)tw);
    XClassDelete((XClass*)host);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ============ ② documentMode 切换不改变页区几何 ============ */

XQ_TEST(XTabWidgetFrame, documentModeKeepsPageGeometry)
{
    XWidget* host = NULL;
    XTabWidget* tw = xtwf_createTabWidget(&host);
    XWidget* page;
    XWidget* pageHolder;
    XTabBar* bar;
    XRect pageBefore;
    XRect pageAfter;
    XRect barBefore;
    XRect barAfter;

    XQ_REQUIRE(tw != NULL && host != NULL);
    page = XTabWidget_widget(tw, 0);
    XQ_REQUIRE(page != NULL);
    pageHolder = XWidget_parentWidget(page);
    XQ_REQUIRE(pageHolder != NULL);
    bar = XTabWidget_tabBar(tw);
    XQ_REQUIRE(bar != NULL);

    pageBefore = XWidget_geometry(pageHolder);
    barBefore = XWidget_geometry((XWidget*)bar);
    XQ_CHECK(pageBefore.width > 1 && pageBefore.height > 1);

    XTabWidget_setDocumentMode(tw, true);
    pageAfter = XWidget_geometry(pageHolder);
    barAfter = XWidget_geometry((XWidget*)bar);
    XQ_EQ_I64(pageAfter.x, pageBefore.x);
    XQ_EQ_I64(pageAfter.y, pageBefore.y);
    XQ_EQ_I64(pageAfter.width, pageBefore.width);
    XQ_EQ_I64(pageAfter.height, pageBefore.height);
    XQ_EQ_I64(barAfter.x, barBefore.x);
    XQ_EQ_I64(barAfter.y, barBefore.y);
    XQ_EQ_I64(barAfter.width, barBefore.width);
    XQ_EQ_I64(barAfter.height, barBefore.height);

    /* 关回去同样不得挪动页区（边框只是绘制层，不参与布局）。 */
    XTabWidget_setDocumentMode(tw, false);
    pageAfter = XWidget_geometry(pageHolder);
    XQ_EQ_I64(pageAfter.x, pageBefore.x);
    XQ_EQ_I64(pageAfter.y, pageBefore.y);
    XQ_EQ_I64(pageAfter.width, pageBefore.width);
    XQ_EQ_I64(pageAfter.height, pageBefore.height);

    XClassDelete((XClass*)tw);
    XClassDelete((XClass*)host);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ============ ③ 容器边框随 tabPosition 落在页区四边 ============ */

XQ_TEST(XTabWidgetFrame, frameFollowsTabPosition)
{
    XWidget* host = NULL;
    XTabWidget* tw = xtwf_createTabWidget(&host);
    XTabBar* bar;
    int w = 400;
    int h = 260;
    int barH;
    int pos;

    XQ_REQUIRE(tw != NULL && host != NULL);
    xtwf_setTestPalette((XWidget*)tw);
    bar = XTabWidget_tabBar(tw);
    XQ_REQUIRE(bar != NULL);
    barH = XTabBar_barHeightHint(bar, w);
    XQ_REQUIRE(barH > 1 && barH < h);

    for (pos = 0; pos <= 3; ++pos) {
        XImage* img;
        XRect page;
        XTabWidget_setTabPosition(tw, pos);
        XQ_EQ_I64(XTabWidget_tabPosition(tw), pos);
        /* 期望页区与 xtabwidget_geometry 公式同源（North/South 横条占行；
         * West/East 竖条贴缘占全高）。 */
        switch (pos) {
        case 1: /* South：页在条上。 */
            XRect_init(&page, 0, 0, w, h - barH);
            break;
        case 2: /* West：页在条右。 */
            XRect_init(&page, barH, 0, w - barH, h);
            break;
        case 3: /* East：页在条左。 */
            XRect_init(&page, 0, 0, w - barH, h);
            break;
        default: /* North：页在条下。 */
            XRect_init(&page, 0, barH, w, h - barH);
            break;
        }
        img = XWidget_grab((const XWidget*)tw);
        XQ_REQUIRE(img != NULL);
        XQ_CHECK_MSG(XImage_pixel(img, page.x, page.y + page.height / 2)
                         == XTWF_TEST_MID,
                     "tabPosition=%d 页区左边框应为 Mid（%d,%d）", pos,
                     page.x, page.y + page.height / 2);
        XQ_CHECK_MSG(XImage_pixel(img, page.x + page.width - 1,
                                  page.y + page.height / 2)
                         == XTWF_TEST_MID,
                     "tabPosition=%d 页区右边框应为 Mid（%d,%d）", pos,
                     page.x + page.width - 1, page.y + page.height / 2);
        XQ_CHECK_MSG(XImage_pixel(img, page.x + page.width / 2,
                                  page.y + page.height - 1)
                         == XTWF_TEST_MID,
                     "tabPosition=%d 页区底边框应为 Mid（%d,%d）", pos,
                     page.x + page.width / 2, page.y + page.height - 1);
        XQ_CHECK_MSG(XImage_pixel(img, page.x + page.width / 2, page.y)
                         == XTWF_TEST_MID,
                     "tabPosition=%d 页区顶边框应为 Mid（%d,%d）", pos,
                     page.x + page.width / 2, page.y);
        XQ_CHECK_MSG(XImage_pixel(img, page.x + page.width / 2,
                                  page.y + page.height / 2)
                         == XTWF_TEST_WINDOW,
                     "tabPosition=%d 页区内部应为 Window 填充", pos);
        XClassDelete((XClass*)img);
    }

    XClassDelete((XClass*)tw);
    XClassDelete((XClass*)host);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ============ ⑤ 不透明页内容不得覆盖容器边框（复核高优先） ============ */

/** @details 复核场景：页内容（autoFillBackground + Base 底色）铺满页区时，
 *          框架父先子后派发（XWidget.c:13433 父 paintEvent、:13594 画子），
 *          若页容器客户区不内缩，四边 Mid 会被整块绿色覆盖。修法为页容器
 *          客户区按 PM_DefaultFrameWidth 常驻内缩（xcs_drawFrameTabWidget
 *          的线宽同源），页绘制被父内容区裁剪 ⇒ 边框可见。本用例锁死
 *          「边框仍为 Mid、内部为页底色」，防止退回覆盖态。 */
XQ_TEST(XTabWidgetFrame, opaquePageDoesNotCoverFrame)
{
    XWidget* host = NULL;
    XTabWidget* tw = xtwf_createTabWidget(&host);
    XWidget* page;
    XImage* img;
    int w = 400;
    int h = 260;
    int barH;

    XQ_REQUIRE(tw != NULL && host != NULL);
    xtwf_setTestPalette((XWidget*)tw);
    barH = XTabBar_barHeightHint(XTabWidget_tabBar(tw), w);
    XQ_CHECK(barH > 0 && barH < h);
    page = XTabWidget_widget(tw, 0);
    XQ_REQUIRE(page != NULL);
    xtwf_makeOpaquePage(page);

    img = XWidget_grab((const XWidget*)tw);
    XQ_REQUIRE(img != NULL);
    XQ_CHECK_MSG(XImage_pixel(img, 0, barH + 20) == XTWF_TEST_MID,
                 "不透明页不得覆盖左缘边框（x=0,y=%d）", barH + 20);
    XQ_CHECK_MSG(XImage_pixel(img, w - 1, barH + 20) == XTWF_TEST_MID,
                 "不透明页不得覆盖右缘边框（x=%d,y=%d）", w - 1, barH + 20);
    XQ_CHECK_MSG(XImage_pixel(img, w / 2, h - 1) == XTWF_TEST_MID,
                 "不透明页不得覆盖底边框（x=%d,y=%d）", w / 2, h - 1);
    XQ_CHECK_MSG(XImage_pixel(img, w / 2, barH) == XTWF_TEST_MID,
                 "不透明页不得覆盖页区顶边框（x=%d,y=%d）",
                 w / 2, barH);
    XQ_CHECK_MSG(XImage_pixel(img, w / 2, barH + 20) == XTWF_TEST_PAGE,
                 "页内容应铺到内缩后的客户区（x=%d,y=%d）",
                 w / 2, barH + 20);

    XClassDelete((XClass*)img);
    XClassDelete((XClass*)tw);
    XClassDelete((XClass*)host);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ============ ⑥ documentMode 角部件基底线 ============ */

/** @details Qt 的 documentMode 分支先对可见 TopLeft/TopRight 角部件各画
 *          一次 PE_FrameTabBarBase 再 return（qtabwidget.cpp:1258-1276；
 *          基座矩形见 qtabbar_p.h:211-242，绘制见 qcommonstyle.cpp:378-409）。
 *          XTabWidget 支持角部件，本用例用透明空角件验证 North 的 Light
 *          基底线真的落在角件底缘条带（y = corner.bottom - overlap）。 */
XQ_TEST(XTabWidgetFrame, documentModeCornerWidgetBaseLine)
{
    XWidget* host = NULL;
    XTabWidget* tw = xtwf_createTabWidget(&host);
    XWidget* corner;
    XImage* img;
    XStyle* style;
    XRect g;
    int overlap;
    int w = 400;

    XQ_REQUIRE(tw != NULL && host != NULL);
    xtwf_setTestPalette((XWidget*)tw);
    corner = XWidget_create(NULL, 0);
    XQ_REQUIRE(corner != NULL);
    XWidget_setGeometry(corner, 0, 0, 48, 20);
    XTabWidget_setCornerWidget(tw, corner, XTABWIDGET_CORNER_TOPRIGHT);
    XQ_CHECK(XTabWidget_cornerWidget(tw, XTABWIDGET_CORNER_TOPRIGHT)
             == corner);
    XWidget_show(corner);
    XTabWidget_setDocumentMode(tw, true);
    XQ_CHECK(XTabWidget_documentMode(tw));

    style = XWidget_style((XWidget*)tw);
    XQ_REQUIRE(style != NULL);
    overlap = XStyle_pixelMetric_base(style, XStylePM_TabBarBaseOverlap,
                                      NULL);
    XQ_CHECK(overlap > 0);
    g = XWidget_geometry(corner);
    XQ_CHECK(g.x > 0 && g.width > 0 && g.height > overlap);
    XQ_CHECK(g.x + g.width <= w);

    img = XWidget_grab((const XWidget*)tw);
    XQ_REQUIRE(img != NULL);
    XQ_CHECK_MSG(XImage_pixel(img, g.x + g.width / 2,
                              g.y + g.height - overlap) == XTWF_TEST_LIGHT,
                 "documentMode 下可见角部件贴 pane 侧应有 PE_FrameTabBarBase "
                 "亮线（%d,%d）", g.x + g.width / 2,
                 g.y + g.height - overlap);

    XClassDelete((XClass*)img);
    XClassDelete((XClass*)tw); /* 角部件是子控件，随容器级联释放。 */
    XClassDelete((XClass*)host);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ============ ④ XTabBar 的 HasFrame 位随父控件（XTabWidget） ============ */

#if XSTYLE_ON
XCLASS_DEFINE_BEGING(XTwfCaptureStyle)
XCLASS_DEFINE_EXTEND_END(XTwfCaptureStyle, XStyle)

/** @brief 只重载 EXStyle_DrawControl 的探针样式：截获 CE_TabBarTabShape
 *         下发的页面选项（同 XCommandLinkButtonAlignTest 的 Capturer 口径）。 */
typedef struct XTwfCaptureStyle
{
    XStyle m_base;        /**< 基类；必须第一个。 */
    int m_shapeCalls;     /**< CE_TabBarTabShape 分派次数。 */
    uint32_t m_features;  /**< 最近一次截获的 m_features。 */
    int m_optionType;     /**< 最近一次截获的 m_base.m_optionType。 */
} XTwfCaptureStyle;

static void xtwf_captureDrawControl(XStyle* self, int ce,
                                    const XStyleOption* option,
                                    XPainter* painter, const XWidget* widget)
{
    XTwfCaptureStyle* capture = (XTwfCaptureStyle*)self;
    (void)painter;
    (void)widget;
    if (!capture || !option) return;
    if (ce != XStyleCE_TabBarTabShape) return;
    if (option->m_optionType != XStyleOptionType_Tab) return;
    ++capture->m_shapeCalls;
    /* &opt.m_base 与 &opt 同址（首成员），强转回派生选项读 m_features。 */
    capture->m_features = ((const XStyleOptionTab*)option)->m_features;
    capture->m_optionType = option->m_optionType;
}

static XVtable* XTwfCaptureStyle_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XTwfCaptureStyle)
    XVTABLE_INHERIT_XCLASS(XStyle);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_DrawControl,
                             xtwf_captureDrawControl);
    return XVTABLE_DEFAULT;
}

/** @brief 堆上创建探针样式（调用方 XClassDelete）。 */
static XTwfCaptureStyle* xtwf_createCaptureStyle(void)
{
    XTwfCaptureStyle* style = (XTwfCaptureStyle*)
        XMemory_malloc(sizeof(XTwfCaptureStyle), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!style) return NULL;
    XMemset(style, 0, sizeof(*style));
    XStyle_init(&style->m_base);
    XClassSetVtable(style, XTwfCaptureStyle);
    Set_Class_Memory(style, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(style, true);
    return style;
}
XQ_TEST(XTabWidgetFrame, tabFeatureHasFrameFollowsParent)
{
    XWidget* host;
    XTabBar* solo;
    XTabWidget* tw;
    XTwfCaptureStyle* style;
    XImage* img;

    host = XWidget_create(NULL, 0);
    XQ_REQUIRE(host != NULL);
    solo = XTabBar_create(host, 0);
    XQ_REQUIRE(solo != NULL);
    XQ_EQ_I64(XTabBar_addTab_2(solo, "Solo"), 0);
    XWidget_show((XWidget*)solo);
    style = xtwf_createCaptureStyle();
    XQ_REQUIRE(style != NULL);
    XWidget_setStyle((XWidget*)solo, (XStyle*)style);

    /* 独立页签条（父不是 XTabWidget）：HasFrame 必须为 0
     * （Qt 的 qobject_cast<QTabWidget*> 不命中，qtabbar.cpp:183-186）。 */
    img = XWidget_grab((const XWidget*)solo);
    XQ_REQUIRE(img != NULL);
    XQ_CHECK_MSG(style->m_shapeCalls > 0,
                 "页签形状绘制必须真的经样式层分派（否则截获无意义）");
    XQ_EQ_I64(style->m_optionType, XStyleOptionType_Tab);
    XQ_CHECK_MSG((style->m_features &
                  XStyleOptionTabFeature_HasFrame) == 0,
                 "独立 XTabBar 不应置 HasFrame（features=0x%x）",
                 (unsigned)style->m_features);
    XClassDelete((XClass*)img);

    /* 换入 XTabWidget（setTabBar 接管并 reparent）后再画：HasFrame 置位。 */
    tw = XTabWidget_create(NULL, 0);
    XQ_REQUIRE(tw != NULL);
    XWidget_setGeometry((XWidget*)tw, 0, 0, 240, 160);
    XQ_EQ_I64(XTabWidget_setTabBar(tw, solo), 0);
    XQ_CHECK(XWidget_parentWidget((XWidget*)solo) == (XWidget*)tw);
    style->m_shapeCalls = 0;
    style->m_features = 0;
    img = XWidget_grab((const XWidget*)solo);
    XQ_REQUIRE(img != NULL);
    XQ_CHECK_MSG(style->m_shapeCalls > 0,
                 "换入 XTabWidget 后页签形状仍应经样式层分派");
    XQ_CHECK_MSG((style->m_features &
                  XStyleOptionTabFeature_HasFrame) != 0,
                 "XTabWidget 内的页签必须置 HasFrame（qtabbar.cpp:183-186）");
    XClassDelete((XClass*)img);

    /* 样式为借用：先摘掉再回收探针与页面树。 */
    XWidget_setStyle((XWidget*)solo, NULL);
    XClassDelete((XClass*)tw); /* solo 是 tw 的子控件，随容器级联释放。 */
    XClassDelete((XClass*)host);
    XClassDelete((XClass*)style);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}
#endif /* XSTYLE_ON */

#endif /* XGUI_ON && XWIDGET_ON && XTABBAR_ON && XTABWIDGET_ON &&
        * XSTYLE_ON && XPALETTE_ON && XWINDOWEVENT_ON */
