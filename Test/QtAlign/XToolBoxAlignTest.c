/**
 * @file       XToolBoxAlignTest.c
 * @brief      XToolBox × Qt 6.8 QToolBox 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtWidgets/qtoolbox.h
 *               （addItem/insertItem/removeItem、itemText/itemEnabled、
 *               widget/indexOf/count、currentIndex/currentWidget、
 *               setCurrentIndex/setCurrentWidget 槽、currentChanged(int)；
 *               protected virtual itemInserted/itemRemoved）；
 *             - Qt 6.8.3 源码 qtoolbox.cpp：
 *               insertItem（:308-356 index<0 或 ≥count ⇒ 追加；首页
 *               `if (index == 0) setCurrentIndex(index)`；前插落在当前页
 *               之前 ⇒ 按同一控件新索引重选并重发；末尾 itemInserted）、
 *               setCurrentIndex（:387-403 只拦「无效索引」与「同页」，
 *               不拦禁用条目）、
 *               setItemEnabled（:544-571 禁用当前页时先向下再向上找最近
 *               启用页并切换）、
 *               removeItem（:453-462 → _q_widgetDestroyed :423-449：
 *               控件不删除、`w->setParent(this)`；列表清空发
 *               currentChanged(-1)，移出当前页时 `setCurrentIndex(0)`）、
 *             - 本机 Qt 6.8.0 + offscreen 实测：3 项时移除当前项（index 2）
 *               后 currentIndex 变 0 并发 currentChanged(0)；清空后发
 *               currentChanged(-1)；被移除页 parentWidget() 仍是工具箱。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XFRAME_ON && XTOOLBOX_ON

#include "XToolBox.h"
#include "XToolBox_Protected.h"
#include "XBoxLayout.h" /* itemIconInvalidatesGeometry：父布局失效观测。 */
#include "XWidget.h"
#include "XObject.h"
#include "XObject_Protected.h" /* XObject_event_base（鼠标事件注入）。 */
#include "XVarList.h"
#include "XString.h"
#include "XClass.h"
#include "XEvent.h"   /* XMouseEvent */
#include "XImage.h"   /* [P0-80] 离屏抓图版式断言。 */
#include "XPainter.h" /* [局部刷新 2026-11-22] 文本行高度量（脏区反算预期）。 */
#include "XThread.h"  /* [P0-36] 提示淡出等待。 */
#include "XToolTip.h" /* [P0-36] 条目提示悬停弹出。 */
#if XSCROLLAREA_ON && XABSTRACTSCROLLAREA_ON
#include "XScrollArea.h"
#endif
#include "XCoreApplication.h"

/** @brief currentChanged 计数与最近索引。 */
static int g_xtbChanged;
static int g_xtbLast;

static void xtb_changedSlot(XObject* receiver, XVarList* args)
{
    XVarList_args_1(args, int, index);
    (void)receiver;
    ++g_xtbChanged;
    g_xtbLast = index;
}

static void xtb_hook(XToolBox* box)
{
    XObject_connect((XObject*)box,
                      (size_t)XToolBox_currentChanged_signal(box, 0),
                      (XObject*)box, xtb_changedSlot,
                      XConnectionType_Direct);
}

/** @brief 向控件直发一次鼠标移动（同 XGroupBoxAlignTest 的注入口径）。 */
static void xtb_mouseMove(XWidget* target, int x, int y)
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
static bool xtb_waitToolTipHidden(int maxMs)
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
static bool xtb_toolTipTextEquals(const char* expect)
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

/** @brief 两张抓图中矩形区的差异像素数（用于版式位移断言）。 */
static int xtb_countDiff(const XImage* a, const XImage* b, const XRect* r)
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

/* ==================== [局部刷新 2026-11-22] PAINT 矩形消费取证 ====================
 * 施工域：VX_toolBox_paintEvent 取 XPaintEvent_rect ∩ 控件矩形、setClipRect
 * 后只画与脏区相交的页头行。本组用例把控件的一帧直接画到测试画布（经离屏
 * 重定向；可指定 PAINT 脏区），断言：
 *   ① 脏区内像素 == 同状态整幅绘制的像素（部分重绘不丢/不多任何一像素）；
 *   ② 脏区外像素保持测试底色（部分重绘不越界落墨）；
 *   ③ 换页只标「变化带」：带外像素在切换前后逐像素一致，带内按记录的
 *      脏区做增量重绘 == 切换后的整幅绘制。
 * 像素一致性是 AGENTS.md「像素结果必须与改前逐像素一致」的可执行锁。
 */

/** @brief 局部刷新用例的页头文本（文件级数组，避免复合字面量下标在
 *         MSVC C 模式下的兼容性差异）。 */
static const char* const g_xtbPaintNames[4] = { "一", "二", "三", "四" };

/** @brief 条目页宿主（直接挂在本工具箱下的子件：XScrollArea 或页本身）。
 * @details 页头几何的页高来源是当前页宿主高度（xtb2_layout 写回、
 *          XScrollArea 的 widgetResizable 把页撑到视口高），测试按真实
 *          宿主几何取页高/内容顶，不硬编码（页高由内容区高度收敛）。 */
static XWidget* xtb_testItemHost(XToolBox* box, int index)
{
    XWidget* w = XToolBox_widget(box, index);
    while (w) {
        XWidget* parent = XWidget_parentWidget(w);
        if (!parent || parent == (XWidget*)box) return w;
        w = parent;
    }
    return NULL;
}

/** @brief 把 XToolBox 的一帧画到调用方画布（dirty=NULL 表示整控件）。 */
static void xtb_testPaintInto(XToolBox* box, XImage* image,
                              const XRect* dirty)
{
    XWidget* w = (XWidget*)box;
    XImage* savedTarget;
    XPoint savedOrigin;
    XRect full;
    XRegion region;
    XPaintEvent pe;
    if (!box || !image) return;
    XRect_init(&full, 0, 0, XWidget_width(w), XWidget_height(w));
    XRegion_init(&region);
    XRegion_addRect(&region, dirty ? dirty : &full);
    XPaintEvent_init(&pe, XEVENT_TYPE_PAINT, &region);
    /* 离屏重定向保存/恢复与 XWidget_render/grab 同式（测试专用；生产
     * 路径不经过这里）。重定向使 paintEvent 的 XWidget_paintImage 命中
     * 本画布、XWidget_paintOffset 归零。 */
    savedTarget = w->m_offscreenTarget;
    savedOrigin = w->m_offscreenOrigin;
    w->m_offscreenTarget = image;
    w->m_offscreenOrigin.x = 0;
    w->m_offscreenOrigin.y = 0;
    XWidget_paintEvent_base(w, (XEvent*)&pe);
    w->m_offscreenTarget = savedTarget;
    w->m_offscreenOrigin = savedOrigin;
    XClassDeinit((XClass*)&pe);
    XRegion_deinit(&region);
}

/** @brief 新建画布并整体填底色（ARGB32 预乘）。 */
static XImage* xtb_testCanvas(int w, int h, uint32_t fill)
{
    XImage* img;
    if (w <= 0 || h <= 0) return NULL;
    img = XImage_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!img) return NULL;
    if (!XImage_reinit_ex(img, w, h, XImageFormat_ARGB32_Premultiplied)) {
        XClassDelete((XClass*)img);
        return NULL;
    }
    XImage_fillRect(img, NULL, fill);
    return img;
}

/** @brief 两画布同尺寸时，rect 内逐像素差异数（越界部分按裁剪计）。 */
static int xtb_testDiffInRect(const XImage* a, const XImage* b,
                              const XRect* rect)
{
    int x;
    int y;
    int x0;
    int y0;
    int x1;
    int y1;
    int diff = 0;
    if (!a || !b || !rect) return -1;
    if (XImage_width(a) != XImage_width(b) ||
        XImage_height(a) != XImage_height(b))
        return -1;
    x0 = rect->x < 0 ? 0 : rect->x;
    y0 = rect->y < 0 ? 0 : rect->y;
    x1 = rect->x + rect->width;
    y1 = rect->y + rect->height;
    if (x1 > XImage_width(a)) x1 = XImage_width(a);
    if (y1 > XImage_height(a)) y1 = XImage_height(a);
    for (y = y0; y < y1; ++y) {
        for (x = x0; x < x1; ++x) {
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++diff;
        }
    }
    return diff;
}

/** @brief 两画布同尺寸时，rect 外逐像素差异数（改前/改后对照）。 */
static int xtb_testDiffOutside(const XImage* a, const XImage* b,
                               const XRect* rect)
{
    int x;
    int y;
    int diff = 0;
    if (!a || !b || !rect) return -1;
    if (XImage_width(a) != XImage_width(b) ||
        XImage_height(a) != XImage_height(b))
        return -1;
    for (y = 0; y < XImage_height(a); ++y) {
        for (x = 0; x < XImage_width(a); ++x) {
            if (rect->x <= x && x < rect->x + rect->width &&
                rect->y <= y && y < rect->y + rect->height)
                continue;
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++diff;
        }
    }
    return diff;
}

/** @brief rect 外与底色 fill 不同的像素数（脏区外不落墨的判据）。 */
static int xtb_testPixelsOutside(const XImage* img, const XRect* rect,
                                 uint32_t fill)
{
    int x;
    int y;
    int diff = 0;
    if (!img || !rect) return -1;
    for (y = 0; y < XImage_height(img); ++y) {
        for (x = 0; x < XImage_width(img); ++x) {
            if (rect->x <= x && x < rect->x + rect->width &&
                rect->y <= y && y < rect->y + rect->height)
                continue;
            if (XImage_pixel(img, x, y) != fill) ++diff;
        }
    }
    return diff;
}

/* ==================== ① 缺省值 + 页增删与索引钳制 ==================== */

XQ_TEST(XToolBox, defaultsAndItemClamp)
{
    XToolBox* box = XToolBox_create(NULL, 0);
    XWidget* p1;
    XWidget* p2;
    XWidget* p3;
    XWidget* p4;

    XQ_REQUIRE(box != NULL);
    p1 = XWidget_create(NULL, 0);
    p2 = XWidget_create(NULL, 0);
    p3 = XWidget_create(NULL, 0);
    p4 = XWidget_create(NULL, 0);
    XQ_REQUIRE(p1 && p2 && p3 && p4);
    XWidget_resize(p1, 160, 50);
    XWidget_resize(p2, 160, 50);
    XWidget_resize(p3, 160, 50);
    XWidget_resize(p4, 160, 50);
    XWidget_setGeometry((XWidget*)box, 0, 0, 160, 220);
    g_xtbChanged = 0;
    g_xtbLast = -99;
    xtb_hook(box);

    /* 空工具箱（qtoolbox.h:48-52 文档：count=0、currentIndex=-1）。 */
    XQ_EQ_I64(XToolBox_count(box), 0);
    XQ_EQ_I64(XToolBox_currentIndex(box), -1);
    XQ_CHECK(XToolBox_currentWidget(box) == NULL);
    XQ_CHECK(XToolBox_widget(box, 0) == NULL);
    XQ_EQ_I64(XToolBox_indexOf(box, p1), -1);
    XQ_EQ_STR(XToolBox_itemText(box, 0), "");
    XQ_CHECK(!XToolBox_isItemEnabled(box, 0));

    /* 首页加入 ⇒ 索引 0 且成为当前页并发 currentChanged(0)
     * （qtoolbox.cpp:337-339）。 */
    XQ_EQ_I64(XToolBox_addItem(box, p1, "一"), 0);
    XQ_EQ_I64(XToolBox_currentIndex(box), 0);
    XQ_CHECK(XToolBox_currentWidget(box) == p1);
    XQ_EQ_I64(g_xtbChanged, 1);
    XQ_EQ_I64(g_xtbLast, 0);
    /* 追加不改当前页、不补发信号（qtoolbox.cpp:340-352）。 */
    XQ_EQ_I64(XToolBox_addItem(box, p2, "二"), 1);
    XQ_EQ_I64(XToolBox_currentIndex(box), 0);
    XQ_EQ_I64(g_xtbChanged, 1);

    /* 越界索引一律追加：insertItem(99) 与 addItem 系列（index=-1）同口径
     * （qtoolbox.h:77-83 addItem 即 insertItem(-1, ...)）。 */
    XQ_EQ_I64(XToolBox_insertItem(box, 99, p3, "三"), 2);
    XQ_EQ_I64(XToolBox_insertItem(box, -1, p4, "四"), 3);
    XQ_EQ_I64(XToolBox_count(box), 4);
    XQ_CHECK(XToolBox_widget(box, 99) == NULL); /* 越界返回 NULL */
    XQ_EQ_I64(XToolBox_indexOf(box, p4), 3);
    XQ_EQ_STR(XToolBox_itemText(box, 3), "四");

    /* 文本往返 + 条目启用往返（禁用非当前条目不影响当前页）。 */
    XToolBox_setItemText(box, 0, "壹");
    XQ_EQ_STR(XToolBox_itemText(box, 0), "壹");
    XToolBox_setItemEnabled(box, 3, false);
    XQ_CHECK(!XToolBox_isItemEnabled(box, 3));
    XQ_EQ_I64(XToolBox_currentIndex(box), 0);
    XQ_EQ_I64(g_xtbChanged, 1);
    /* setCurrentIndex 不拦禁用条目（qtoolbox.cpp:387-403 只拦无效/同页）。 */
    XToolBox_setCurrentIndex(box, 3);
    XQ_EQ_I64(XToolBox_currentIndex(box), 3);
    XQ_EQ_I64(g_xtbChanged, 2);

    /* 越界 setCurrentIndex 为无操作且不发信号。 */
    g_xtbChanged = 0;
    XToolBox_setCurrentIndex(box, 99);
    XToolBox_setCurrentIndex(box, -1);
    XQ_EQ_I64(XToolBox_currentIndex(box), 3);
    XQ_EQ_I64(g_xtbChanged, 0);

    XClassDelete((XClass*)box); /* 页随容器级联释放。 */
}

/* ==================== ② 禁用当前页自动迁移 + removeItem 语义 ============ */

XQ_TEST(XToolBox, disableCurrentAndRemove)
{
    XToolBox* box = XToolBox_create(NULL, 0);
    XWidget* p1;
    XWidget* p2;
    XWidget* p3;

    XQ_REQUIRE(box != NULL);
    p1 = XWidget_create(NULL, 0);
    p2 = XWidget_create(NULL, 0);
    p3 = XWidget_create(NULL, 0);
    XQ_REQUIRE(p1 && p2 && p3);
    XWidget_resize(p1, 160, 50);
    XWidget_resize(p2, 160, 50);
    XWidget_resize(p3, 160, 50);
    XWidget_setGeometry((XWidget*)box, 0, 0, 160, 220);
    g_xtbChanged = 0;
    g_xtbLast = -99;
    xtb_hook(box);
    XQ_EQ_I64(XToolBox_addItem(box, p1, "一"), 0);
    XQ_EQ_I64(XToolBox_addItem(box, p2, "二"), 1);
    XQ_EQ_I64(XToolBox_addItem(box, p3, "三"), 2);

    /* 禁用当前页（index 2 之后无页可下移，回到 1）——qtoolbox.cpp:544-571
     * 的「先向下后向上找最近启用页」。 */
    XToolBox_setCurrentIndex(box, 2);
    g_xtbChanged = 0;
    XToolBox_setItemEnabled(box, 2, false);
    XQ_EQ_I64(XToolBox_currentIndex(box), 1);
    XQ_CHECK(XToolBox_currentWidget(box) == p2);
    XQ_EQ_I64(g_xtbChanged, 1);
    XQ_EQ_I64(g_xtbLast, 1);

    /* removeItem 非当前页：只出表，不迁移当前页、不发 currentChanged。 */
    g_xtbChanged = 0;
    XToolBox_removeItem(box, 0);
    XQ_EQ_I64(XToolBox_count(box), 2);
    XQ_EQ_I64(XToolBox_currentIndex(box), 0);
    XQ_CHECK(XToolBox_currentWidget(box) == p2);
    XQ_EQ_I64(g_xtbChanged, 0);
    /* 被移除的页不销毁、父对象仍是工具箱（Qt `w->setParent(this)`），
     * 且已隐藏（不再参与工具箱绘制）。 */
    XQ_CHECK(XWidget_parentWidget(p1) == (XWidget*)box);
    XQ_CHECK(!XWidget_isVisible(p1));
    /* 移除当前页：新当前页固定落 0 并发 currentChanged(0)
     * （qtoolbox.cpp:441-442 `q->setCurrentIndex(0)`）。 */
    g_xtbChanged = 0;
    XToolBox_removeItem(box, 0);
    XQ_EQ_I64(XToolBox_count(box), 1);
    XQ_EQ_I64(XToolBox_currentIndex(box), 0);
    XQ_CHECK(XToolBox_currentWidget(box) == p3);
    XQ_EQ_I64(g_xtbChanged, 1);
    XQ_EQ_I64(g_xtbLast, 0);
    XQ_CHECK(XWidget_parentWidget(p2) == (XWidget*)box);

    /* 清空：发 currentChanged(-1)（qtoolbox.cpp:435-436）。 */
    g_xtbChanged = 0;
    XToolBox_removeItem(box, 0);
    XQ_EQ_I64(XToolBox_count(box), 0);
    XQ_EQ_I64(XToolBox_currentIndex(box), -1);
    XQ_EQ_I64(g_xtbChanged, 1);
    XQ_EQ_I64(g_xtbLast, -1);
    XQ_CHECK(XToolBox_currentWidget(box) == NULL);

    /* 保护虚槽唯一入口 `_base` 可直接调用（分派到缺省空操作；子类经
     * 虚表重载，2026-11-14 契约收口后不再有无后缀公开入口）。 */
    XToolBox_itemInserted_base(box, 1);
    XToolBox_itemRemoved_base(box, 1);

    XClassDelete((XClass*)box); /* 已移除的 p1/p2/p3 仍是子控件，随容器释放。 */
    /* removeItem 的页容器走 deleteLater；冲刷延迟删除让泄漏门看到真实回收。 */
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ==================== ③ 每页装在滚动区里（gap #183） ==================== */

XQ_TEST(XToolBox, pageHostedInScrollArea)
{
    XToolBox* box = XToolBox_create(NULL, 0);
    XWidget* page;
    XWidget* host;
    XWidget* viewport;

    XQ_REQUIRE(box != NULL);
    page = XWidget_create(NULL, 0);
    XQ_REQUIRE(page != NULL);
    XWidget_resize(page, 160, 50);
    XWidget_setGeometry((XWidget*)box, 0, 0, 160, 220);
    XQ_EQ_I64(XToolBox_addItem(box, page, "页"), 0);

    /* 对标 qtoolbox.cpp:322-336：每页装在 QScrollArea 里 ⇒ 页的
     * parentWidget() 是滚动区的 viewport，不是工具箱本体；滚动区再挂
     * 工具箱（Qt 本机 6.8 实测 parentClass=QWidget、grandparent=QScrollArea）。 */
#if XSCROLLAREA_ON && XABSTRACTSCROLLAREA_ON
    viewport = XWidget_parentWidget(page);
    XQ_CHECK_MSG(viewport != (XWidget*)box,
                 "页不应直接挂到工具箱（Qt 装在滚动区里）");
    XQ_REQUIRE(viewport != NULL);
    host = XWidget_parentWidget(viewport);
    XQ_REQUIRE(host != NULL);
    XQ_CHECK(XWidget_parentWidget(host) == (XWidget*)box);
    XQ_CHECK(XScrollArea_widget((XScrollArea*)host) == page);
    XQ_CHECK(XAbstractScrollArea_viewport(
                  (const XAbstractScrollArea*)host) == viewport);
    /* 当前页容器对当前条目处于「未显式隐藏」态（工具箱是顶层控件，构造后
     * 尚未 show ⇒ isVisible 恒 false；判据取显式隐藏位，同库内其它用例）。 */
    XQ_CHECK(!XWidget_isHidden(host));
    /* 页随容器伸缩（widgetResizable=true，对标 Qt sv->setWidgetResizable(true)）。 */
    XQ_CHECK(XScrollArea_widgetResizable((XScrollArea*)host));
#else
    XQ_CHECK(XWidget_parentWidget(page) == (XWidget*)box);
    (void)host;
    (void)viewport;
#endif

    /* removeItem：先把页从滚动区摘回、再回收容器——页仍是工具箱子控件
     * （Qt `w->setParent(this)`）且隐藏。 */
    XToolBox_removeItem(box, 0);
    XQ_CHECK(XWidget_parentWidget(page) == (XWidget*)box);
    XQ_CHECK(!XWidget_isVisible(page));
    XQ_CHECK(XToolBox_widget(box, 0) == NULL);

    XClassDelete((XClass*)box);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ==================== ④ 条目提示悬停弹出（P0-36） ==================== */

/** @brief 悬停页头弹条目提示、换条目/进内容区/离开收起。
 * @details 命中映射必须与 layout/paint 同源（xtb2_headerIndexAt）：
 *          激活页之前的页头每 22px 一个、激活页之下是内容区（不命中）、
 *          其后页头继续顺排——提示不得挂到错误条目。 */
XQ_TEST(XToolBox, itemToolTipHoverPopup)
{
    XToolBox* box = XToolBox_create(NULL, 0);
    XWidget* p1;
    XWidget* p2;
    XEvent leave;

    XQ_REQUIRE(box != NULL);
    p1 = XWidget_create(NULL, 0);
    p2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(p1 && p2);
    XWidget_resize(p1, 160, 50);
    XWidget_resize(p2, 160, 50);
    XWidget_setGeometry((XWidget*)box, 0, 0, 160, 220);
    XWidget_show((XWidget*)box);
    XQ_EQ_I64(XToolBox_addItem(box, p1, "一"), 0);
    XQ_EQ_I64(XToolBox_addItem(box, p2, "二"), 1);
    XToolBox_setItemToolTip_2(box, 0, "第一条提示");
    XQ_EQ_STR(XToolBox_itemToolTip(box, 0)
                  ? XString_toUtf8(XToolBox_itemToolTip(box, 0)) : NULL,
              "第一条提示");
    XToolTip_hideText();
    XQ_CHECK(xtb_waitToolTipHidden(2000));

    /* 悬停激活页页头（y=5 落在第 0 条页头行）⇒ 弹出且文本正确。 */
    xtb_mouseMove((XWidget*)box, 40, 5);
    XQ_CHECK_MSG(XToolTip_isVisible(), "悬停页头应弹出条目提示（P0-36）");
    XQ_CHECK(xtb_toolTipTextEquals("第一条提示"));

    /* 进入激活页内容区（页头正下方，非页头）⇒ 收起。 */
    xtb_mouseMove((XWidget*)box, 40, 40);
    XQ_CHECK(xtb_waitToolTipHidden(2000));

    /* 再悬停第 0 条 ⇒ 重新弹出（悬停索引已复位为无，命中变化即重弹）。 */
    xtb_mouseMove((XWidget*)box, 40, 5);
    XQ_CHECK_MSG(XToolTip_isVisible(), "离开内容区回到页头应重新弹出提示");
    XQ_CHECK(xtb_toolTipTextEquals("第一条提示"));

    /* 离开工具箱（LEAVE）⇒ 收起并清空文本。 */
    XEvent_init(&leave, XEVENT_TYPE_LEAVE);
    XObject_event_base((XObject*)box, &leave);
    XQ_CHECK(xtb_waitToolTipHidden(2000));
    XQ_CHECK(XToolTip_text() == NULL);

    XClassDelete((XClass*)box);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ==================== ⑤ 页头图标版式（P0-80） ==================== */

/** @brief setItemIcon 的图标位进入绘制版式：带图标时文本右移
 *         「图标宽(16) + 间距(4)」，无图标保持原版式。
 * @details 断言用页头带左段的抓图差异（同 XDialAlignTest 的
 *          XWidget_grab 离屏口径）。图标文件不必真实存在：版式位移由
 *          **路径非空**决定（解码失败只少画图标本身，文本仍右移），
 *          故本断言与测试机是否带该资源文件无关。
 *
 *          【顶层窗口装饰遮蔽 2026-11-12】本控件必须挂到宿主之下（同
 *          XScrollBarAlignTest.pressedButtonDirection 的子控件口径）：
 *          顶层窗口在 XGUI_CSD 自绘标题栏下，XWidget_grab 的完整
 *          paintTree 会把 28px 的 XTitleBar 装饰条带（xcs_drawTitleBar
 *          的 Button 底 + x=6 文本）画到窗口顶部，正好盖住断言采样的
 *          页头条（y 0..21）⇒ 带/不带图标两态抓图被同一装饰覆盖、
 *          diff 恒 0。挂为子控件后 XWindowDecoration_activeFor=0，
 *          装饰不参与绘制，图标位移才进图。此处只改装配方式，不改
 *          断言口径（不删覆盖）。 */
XQ_TEST(XToolBox, itemIconShiftsHeaderText)
{
    XWidget* host = XWidget_create(NULL, 0);
    XToolBox* box = XToolBox_create(host, 0);
    XWidget* page;
    XImage* plain;
    XImage* withIcon;
    XRect band;

    XQ_REQUIRE(host != NULL);
    XQ_REQUIRE(box != NULL);
    page = XWidget_create(NULL, 0);
    XQ_REQUIRE(page != NULL);
    XWidget_resize(host, 160, 220);
    XWidget_resize(page, 160, 50);
    XWidget_setGeometry((XWidget*)box, 0, 0, 160, 220);
    XWidget_show(host);
    XQ_EQ_I64(XToolBox_addItem(box, page, "页"), 0);

    plain = XWidget_grab((const XWidget*)box);
    XQ_REQUIRE(plain != NULL);

    XToolBox_setItemIcon_2(box, 0, "xq-no-such-icon.png");
    XQ_CHECK(XToolBox_itemIcon(box, 0) != NULL);
    withIcon = XWidget_grab((const XWidget*)box);
    XQ_REQUIRE(withIcon != NULL);

    /* 页头带左段（x 0..26、y 0..21）：文本起笔从 x=6 移到 x=26 ⇒ 必有差异。 */
    XRect_init(&band, 0, 0, 26, 22);
    XQ_CHECK_MSG(xtb_countDiff(plain, withIcon, &band) > 0,
                 "带图标时页头文本应右移（图标宽 + 间距）");

    /* 清除图标 ⇒ 版式回到原样（同 plain）。 */
    XToolBox_setItemIcon(box, 0, NULL);
    XQ_CHECK(XToolBox_itemIcon(box, 0) == NULL);
    {
        XImage* restored = XWidget_grab((const XWidget*)box);
        XQ_REQUIRE(restored != NULL);
        XQ_EQ_I64(xtb_countDiff(plain, restored, &band), 0);
        XClassDelete((XClass*)restored);
    }

    XClassDelete((XClass*)withIcon);
    XClassDelete((XClass*)plain);
    XClassDelete((XClass*)box);
    XClassDelete((XClass*)host);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/* ==================== 展示型 setter 同值早退（2026-11-22） ============ */

/**
 * @brief setItemText 同值早退。
 * @details Qt 调用链 setItemText → Page::setText → QAbstractButton::setText
 *          （qabstractbutton.cpp:482-486 `if (d->text == text) return;`）：
 *          文本相同不重排、不标脏。X 旧实现每次 assign 后无条件
 *          updateGeometry + update。这里同时锁 NULL/空串等价。
 */
XQ_TEST(XToolBox, itemTextSameValueNoDirty)
{
    XToolBox* box = XToolBox_create(NULL, 0);
    XWidget* page;

    XQ_REQUIRE(box != NULL);
    page = XWidget_create(NULL, 0);
    XQ_REQUIRE(page != NULL);
    XWidget_resize(page, 160, 50);
    XWidget_setGeometry((XWidget*)box, 0, 0, 160, 220);
    XWidget_show((XWidget*)box);
    XQ_EQ_I64(XToolBox_addItem(box, page, "一"), 0);

    /* 同值：不标脏。 */
    XRegion_clear(&box->m_base.m_base.m_dirty);
    XToolBox_setItemText(box, 0, "一");
    XQ_CHECK_MSG(XRegion_isEmpty(&box->m_base.m_base.m_dirty),
                 "同值 setItemText 不得标脏（QAbstractButton::setText 早退）");
    XQ_EQ_STR(XToolBox_itemText(box, 0), "一");

    /* 变值：照旧 updateGeometry + update（标脏）。 */
    XToolBox_setItemText(box, 0, "贰");
    XQ_EQ_STR(XToolBox_itemText(box, 0), "贰");
    XQ_CHECK_MSG(!XRegion_isEmpty(&box->m_base.m_base.m_dirty),
                 "条目文本变化必须标脏");

    /* NULL 归一为空串：清空后传 NULL 视为同值。 */
    XToolBox_setItemText(box, 0, "");
    XQ_EQ_STR(XToolBox_itemText(box, 0), "");
    XRegion_clear(&box->m_base.m_base.m_dirty);
    XToolBox_setItemText(box, 0, NULL);
    XQ_CHECK_MSG(XRegion_isEmpty(&box->m_base.m_base.m_dirty),
                 "空文本重复设置（NULL）不得标脏");

    XClassDelete((XClass*)box); /* page 已 reparent 进 box，随容器释放。 */
}

/**
 * @brief setItemEnabled 同值早退，但保留 Qt「禁用当前页 ⇒ 就近迁移」的
 *        同值副作用次序。
 * @details Qt：页头按钮 setEnabled 走 QWidget::setEnabled →
 *          setEnabled_helper（qwidget.cpp:3394-3395 同值早退，不 update）；
 *          但 QToolBox::setItemEnabled（qtoolbox.cpp:544-571）在按钮
 *          setEnabled **之后仍会**执行禁用当前页的迁移分支。X 旧实现同值
 *          也整箱标脏。断言：同值不标脏；同值 false 命中当前页且存在
 *          启用邻页时仍迁移（与 Qt 副作用一致）。
 */
XQ_TEST(XToolBox, itemEnabledSameValueNoDirty)
{
    XToolBox* box = XToolBox_create(NULL, 0);
    XWidget* p1;
    XWidget* p2;

    XQ_REQUIRE(box != NULL);
    p1 = XWidget_create(NULL, 0);
    p2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(p1 && p2);
    XWidget_resize(p1, 160, 50);
    XWidget_resize(p2, 160, 50);
    XWidget_setGeometry((XWidget*)box, 0, 0, 160, 220);
    XWidget_show((XWidget*)box);
    XQ_EQ_I64(XToolBox_addItem(box, p1, "一"), 0);
    XQ_EQ_I64(XToolBox_addItem(box, p2, "二"), 1);

    /* 同值 true（初值即 true）：不标脏。 */
    XRegion_clear(&box->m_base.m_base.m_dirty);
    XToolBox_setItemEnabled(box, 1, true);
    XQ_CHECK_MSG(XRegion_isEmpty(&box->m_base.m_base.m_dirty),
                 "同值 setItemEnabled(true) 不得标脏（setEnabled_helper 早退）");
    XQ_CHECK(XToolBox_isItemEnabled(box, 1));

    /* 变值 false（非当前页）：标脏、不迁移。 */
    XToolBox_setItemEnabled(box, 1, false);
    XQ_CHECK_MSG(!XRegion_isEmpty(&box->m_base.m_base.m_dirty),
                 "条目启用位变化必须标脏");
    XQ_CHECK(!XToolBox_isItemEnabled(box, 1));
    XQ_EQ_I64(XToolBox_currentIndex(box), 0);

    /* 同值 false（非当前页）：不标脏、不迁移。 */
    XRegion_clear(&box->m_base.m_base.m_dirty);
    XToolBox_setItemEnabled(box, 1, false);
    XQ_CHECK_MSG(XRegion_isEmpty(&box->m_base.m_base.m_dirty),
                 "同值 setItemEnabled(false) 不得标脏");
    XQ_EQ_I64(XToolBox_currentIndex(box), 0);

    /* 程序化切到禁用页（Qt 允许），再以同值 false 重放：迁移分支仍要
       执行（Qt 在按钮 setEnabled 之后无条件走该分支）。 */
    XToolBox_setCurrentIndex(box, 1);
    XQ_EQ_I64(XToolBox_currentIndex(box), 1);
    XRegion_clear(&box->m_base.m_base.m_dirty);
    XToolBox_setItemEnabled(box, 1, false);
    XQ_EQ_I64(XToolBox_currentIndex(box), 0);
    XQ_CHECK_MSG(!XRegion_isEmpty(&box->m_base.m_base.m_dirty),
                 "同值 false 触发的当前页迁移是真实变化，必须标脏");

    XClassDelete((XClass*)box); /* p1/p2 随容器释放。 */
}

/* 设图标必须 updateGeometry（对标 Qt QAbstractButton::setIcon
 * qabstractbutton.cpp:515-522：`d->sizeHint = QSize(); update();
 * updateGeometry();`）——图标占位影响页标题行尺寸提示；旧实现只
 * update ⇒ 换图标后表头尺寸不重算（2026-11-22 同值早退审计带出）。 */
XQ_TEST(XToolBox, itemIconInvalidatesGeometry)
{
    XWidget* host;
    XBoxLayout* layout;
    XToolBox* box;
    XWidget* page;

    host = XWidget_create(NULL, 0);
    XQ_REQUIRE(host != NULL);
    layout = XBoxLayout_create(XBoxLayoutDirection_TopToBottom, NULL);
    XQ_REQUIRE(layout != NULL);
    box = XToolBox_create(host, 0); /* 须有父：updateGeometry 走父布局失效。 */
    XQ_REQUIRE(box != NULL);
    page = XWidget_create(NULL, 0);
    XQ_REQUIRE(page != NULL);
    XWidget_setLayout((XWidget*)host, (XLayout*)layout);
    XBoxLayout_addWidget(layout, (XWidget*)box);
    XWidget_resize(host, 160, 220);
    XWidget_resize(page, 160, 50);
    XQ_EQ_I64(XToolBox_addItem(box, page, "页"), 0);
    XWidget_show(host);

    layout->m_base.m_isDirty = 0;
    XToolBox_setItemIcon_2(box, 0, "xq-no-such-icon.png");
    XQ_CHECK_MSG(layout->m_base.m_isDirty != 0,
                 "设置条目图标必须 updateGeometry 使父布局失效（Qt setIcon 同款）");
    XQ_CHECK(XToolBox_itemIcon(box, 0) != NULL);

    /* 清除图标同样必须使布局失效（图标占位消失）。 */
    XToolBox_setItemIcon(box, 0, NULL);
    layout->m_base.m_isDirty = 0;
    XToolBox_setItemIcon_2(box, 0, "xq-no-such-icon.png");
    XQ_CHECK_MSG(layout->m_base.m_isDirty != 0,
                 "再次设置图标仍须 updateGeometry");
    XToolBox_setItemIcon(box, 0, NULL);
    XQ_CHECK(XToolBox_itemIcon(box, 0) == NULL);

    XClassDelete((XClass*)host); /* box/page 随 host 析构。 */
    XClassDelete((XClass*)layout); /* 借用布局归调用方。 */
}

/* ==================== 局部刷新：PAINT 矩形消费 + 换页标脏收窄 ==================== */

/**
 * @brief 部分 PAINT 矩形 == 整幅绘制（脏区内逐像素、脏区外不落墨）。
 * @details 3 页以上、当前页 index=1（页高 50）时页头几何：
 *          页头 0 y=0、页头 1 y=22（选中）、内容区 y=44..94、页头 2
 *          y=94、页头 3 y=116..138。覆盖四类脏区：
 *          ① 单条页头行；② 跨「页头底 + 内容区顶」的子块（内容区没有
 *          本控件落墨）；③ 纯内容区；④ 文本变更后只重画该页头行。
 *          断言口径与 XTreeWidgetAlignTest.partialPaintConsumesPaintRect
 *          同式（AGENTS.md 铁律第 6 条）。
 */
XQ_TEST(XToolBox, partialPaintConsumesPaintRect)
{
    const uint32_t kSentinel = 0xFF12ABCDu;
    XToolBox* box;
    XWidget* pages[4];
    XImage* full;
    XImage* full2;
    XImage* part;
    XImage* part2;
    XRect dirty;
    XRect wide;
    XWidget* host;
    int pageH;
    int contentTop;
    int h2;
    int w = 160;
    int h = 138; /* 4 页 × 页头 22 + 页高 50：页高由内容区高度收敛为 50
                  * （XScrollArea widgetResizable 会把页撑到视口高，
                  * 取 min(页现高, h - n*22) 即 50）。 */
    int i;

    box = XToolBox_create(NULL, 0);
    XQ_REQUIRE(box != NULL);
    XWidget_setGeometry((XWidget*)box, 0, 0, w, h);
    for (i = 0; i < 4; ++i) {
        pages[i] = XWidget_create(NULL, 0);
        XQ_REQUIRE(pages[i] != NULL);
        XWidget_resize(pages[i], 160, 50);
        XQ_EQ_I64(XToolBox_addItem(
                      box, pages[i],
                      g_xtbPaintNames[i]),
                  i);
    }
    /* 当前页 1：页头 0 y0、页头 1 y22（选中）、内容区 y44 起、
     * 页头 2 紧跟内容底、页头 3 再 +22（页高由宿主几何反算，见下）。 */
    XToolBox_setCurrentIndex(box, 1);
    XQ_EQ_I64(XToolBox_currentIndex(box), 1);
    /* 页头行几何按真实页宿主反算（实现 xtb2_headerRectAt 的口径）：
     * i≤当前 ⇒ y=i*22；i>当前 ⇒ y=i*22+pageH。当前页 1 的内容顶=
     * (1+1)*22=44，页头 2 = 2*22+pageH = 内容顶+pageH。 */
    host = xtb_testItemHost(box, 1);
    XQ_REQUIRE(host != NULL);
    pageH = XWidget_height(host);
    contentTop = XWidget_y(host);
    XQ_CHECK(pageH > 0);
    XQ_EQ_I64(contentTop, 2 * 22);
    h2 = contentTop + pageH;
    XQ_CHECK(h2 + 22 <= h);

    /* ① 基线：整幅绘制。 */
    full = xtb_testCanvas(w, h, kSentinel);
    XQ_REQUIRE(full != NULL);
    xtb_testPaintInto(box, full, NULL);

    /* ② 单条页头行（页头 2）：脏区内同像素、脏区外不落墨。 */
    XRect_init(&dirty, 0, h2, w, 22);
    part = xtb_testCanvas(w, h, kSentinel);
    XQ_REQUIRE(part != NULL);
    xtb_testPaintInto(box, part, &dirty);
    XQ_EQ_I64(xtb_testDiffInRect(full, part, &dirty), 0);
    XQ_EQ_I64(xtb_testPixelsOutside(part, &dirty, kSentinel), 0);

    /* ③ 跨「选中页头底 + 内容区顶」的子块：页头文本下缘与内容区
     *    （无本控件落墨）一起重画，仍与整幅逐像素一致。 */
    XRect_init(&dirty, 30, 30, 60, 30);
    XClassDelete((XClass*)part);
    part = xtb_testCanvas(w, h, kSentinel);
    XQ_REQUIRE(part != NULL);
    xtb_testPaintInto(box, part, &dirty);
    XQ_EQ_I64(xtb_testDiffInRect(full, part, &dirty), 0);
    XQ_EQ_I64(xtb_testPixelsOutside(part, &dirty, kSentinel), 0);

    /* ④ 纯内容区脏区：本控件不画内容（页控件由布局摆放、作为子控件
     *    自行绘制）⇒ 脏区内保持底色、与整幅一致。 */
    XRect_init(&dirty, 0, contentTop, w, pageH);
    XClassDelete((XClass*)part);
    part = xtb_testCanvas(w, h, kSentinel);
    XQ_REQUIRE(part != NULL);
    xtb_testPaintInto(box, part, &dirty);
    XQ_EQ_I64(xtb_testDiffInRect(full, part, &dirty), 0);
    XQ_EQ_I64(xtb_testPixelsOutside(part, &dirty, kSentinel), 0);

    /* ⑤ 页头 0 整行。 */
    XRect_init(&dirty, 0, 0, w, 22);
    XClassDelete((XClass*)part);
    part = xtb_testCanvas(w, h, kSentinel);
    XQ_REQUIRE(part != NULL);
    xtb_testPaintInto(box, part, &dirty);
    XQ_EQ_I64(xtb_testDiffInRect(full, part, &dirty), 0);
    XQ_EQ_I64(xtb_testPixelsOutside(part, &dirty, kSentinel), 0);

    /* ⑥ 改页头 2 文本后只重画该行：与改后整幅绘制同像素；未脏行
     *    （页头 2 行之外的宽包络）在改前/改后整幅绘制中不变。 */
    XToolBox_setItemText(box, 2, "贰");
    full2 = xtb_testCanvas(w, h, kSentinel);
    XQ_REQUIRE(full2 != NULL);
    xtb_testPaintInto(box, full2, NULL);
    XRect_init(&dirty, 0, h2, w, 22);
    part2 = xtb_testCanvas(w, h, kSentinel);
    XQ_REQUIRE(part2 != NULL);
    xtb_testPaintInto(box, part2, &dirty);
    XQ_EQ_I64(xtb_testDiffInRect(full2, part2, &dirty), 0);
    XQ_EQ_I64(xtb_testPixelsOutside(part2, &dirty, kSentinel), 0);
    /* 页头 2 行的宽包络：上/下各让一行（字形上下溢不会越过相邻页头）。 */
    XRect_init(&wide, 0, h2 - 22, w, 66);
    XQ_EQ_I64(xtb_testDiffOutside(full, full2, &wide), 0);

    XClassDelete((XClass*)part2);
    XClassDelete((XClass*)part);
    XClassDelete((XClass*)full2);
    XClassDelete((XClass*)full);
    XClassDelete((XClass*)box);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/**
 * @brief 换页只标「变化带」：带外像素切换前后逐像素一致；带内按记录
 *        的脏区做增量重绘 == 切换后的整幅绘制。
 * @details 当前页 2 → 3（4 页、页高 50、控件高 138）：早于 min(旧,新)
 *          的第 0 行页头位置/高亮都不变 ⇒ 脏区不得覆盖它；变化带
 *          = [min*22, count*22+页高] ≈ [44,138]（含新旧页头、两页内容区
 *          与其后页头随页高平移的位移区）。旧实现在此调用
 *          `XWidget_update(self)`（整板），本锁直接观测
 *          XToolBox→XFrame→XWidget 两层基类的 m_dirty。
 */
XQ_TEST(XToolBox, currentIndexRepaintCoversChangedBand)
{
    const uint32_t kSentinel = 0xFF5A5A5Au;
    XToolBox* box;
    XWidget* pages[4];
    XImage* before;
    XImage* after;
    XImage* inc;
    XRect dirty;
    XRect band;
    XFont font;
    int pad;
    int expTop;
    int expBottom;
    int w = 160;
    int h = 138; /* 4 页 × 22 + 页高 50（页高由内容区收敛，见上条用例）。 */
    int i;

    box = XToolBox_create(NULL, 0);
    XQ_REQUIRE(box != NULL);
    XWidget_setGeometry((XWidget*)box, 0, 0, w, h);
    for (i = 0; i < 4; ++i) {
        pages[i] = XWidget_create(NULL, 0);
        XQ_REQUIRE(pages[i] != NULL);
        XWidget_resize(pages[i], 160, 50);
        XQ_EQ_I64(XToolBox_addItem(
                      box, pages[i],
                      g_xtbPaintNames[i]),
                  i);
    }
    /* 先走 2→3→2 让两页的页容器都拿到真实几何：避免「新页容器仍是
     * 默认 (0,0,100,30)」在 show 时把无关区域带进脏区（那是框架几何
     * 失效，不是本用例要锁的换页口径）。 */
    XToolBox_setCurrentIndex(box, 2);
    XToolBox_setCurrentIndex(box, 3);
    XToolBox_setCurrentIndex(box, 2);
    XQ_EQ_I64(XToolBox_currentIndex(box), 2);
    XWidget_show((XWidget*)box); /* 脏区入队需要可见控件。 */

    /* 切换前整幅。 */
    before = xtb_testCanvas(w, h, kSentinel);
    XQ_REQUIRE(before != NULL);
    xtb_testPaintInto(box, before, NULL);

    XRegion_clear(&box->m_base.m_base.m_dirty);
    XToolBox_setCurrentIndex(box, 3);
    XQ_EQ_I64(XToolBox_currentIndex(box), 3);
    XQ_CHECK_MSG(!XRegion_isEmpty(&box->m_base.m_base.m_dirty),
                 "换页必须标脏（局部刷新不能变成不刷新）");
    XRegion_boundingRect(&box->m_base.m_base.m_dirty, &dirty);
    /* 变化带的精确口径（与实现同源：页头行 22、页高 50、墨迹外扩 =
     * 控件字体行高）：
     *   top    = min(旧,新)*22 − pad                 （= 44 − pad）
     *   bottom = count*22 + max(旧页高, 新页高) + pad
     *            （末页头底/页底恒为 count*22+pageH；4*22+50 = 138）
     * 底部再被控件矩形裁剪（h=138）。旧整板口径会让 bounding 变成
     * (0,0,160,138)；这里锁「标脏 ⊆ 变化带」且带顶 > 0（第 0 行未变）。
     * 不锁 bounding 精确等于带：可透明/不透明子件会让 addDirtyRegion 的
     * 遮挡裁剪把带内子件区扣掉，那是合法收窄（子件自己重画）。 */
    font = XWidget_font((const XWidget*)box);
    pad = XPainter_textHeight(&font);
    XClassDeinit((XClass*)&font);
    if (pad <= 0) pad = 22;
    expTop = 2 * 22 - pad;
    if (expTop < 0) expTop = 0;
    expBottom = 4 * 22 + 50 + pad;
    if (expBottom > h) expBottom = h;
    XQ_CHECK_MSG(dirty.y >= expTop, "标脏不得越过变化带顶（上溢墨迹外扩内）");
    XQ_CHECK_MSG(dirty.y + dirty.height <= expBottom,
                 "标脏不得越过变化带底（末页头底 + 墨迹外扩）");
    if (expTop > 0) {
        /* 正常字号（墨迹外扩小于 min 行上缘）时锁死「第 0 行页头未变 ⇒
         * 脏区不从 0 起、也不是整板」；超大字号下外扩可达 0，属合法
         * 保守外扩。 */
        XQ_CHECK_MSG(dirty.y > 0,
                     "换页只标变化带：早于 min(旧,新) 页头的行不得进入脏区");
        XQ_CHECK_MSG(dirty.height < h, "换页不得整板标脏");
    }

    /* 切换后整幅；增量重绘按真实刷新口径模拟：先把变化带回填窗口底色
     * （顶层 flush 的预填底，qwidget.cpp:2290-2303 同义），再按该带画
     * 本控件。 */
    after = xtb_testCanvas(w, h, kSentinel);
    XQ_REQUIRE(after != NULL);
    xtb_testPaintInto(box, after, NULL);
    XRect_init(&band, 0, expTop, w, expBottom - expTop);
    inc = XImage_copy_rect(before, NULL);
    XQ_REQUIRE(inc != NULL);
    XImage_fillRect(inc, &band, kSentinel);
    xtb_testPaintInto(box, inc, &band);
    XQ_EQ_I64(xtb_testDiffInRect(after, inc, &band), 0);
    /* 脏区封账：变化带之外，切换前后整幅逐像素一致。 */
    XQ_EQ_I64(xtb_testDiffOutside(before, after, &band), 0);

    XClassDelete((XClass*)inc);
    XClassDelete((XClass*)after);
    XClassDelete((XClass*)before);
    XClassDelete((XClass*)box);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/**
 * @brief setItemText 的标脏收窄到该页头行（旧实现整板 update）。
 * @details 当前页 0（页高 50）时页头 2 在 y=94；只改它的文本不得把
 *          控件上/下部（含页头 0/1）整体拖进脏区。
 */
XQ_TEST(XToolBox, itemTextDirtyConfinedToHeader)
{
    XToolBox* box;
    XWidget* pages[3];
    XRect dirty;
    int h = 116; /* 3 页 × 22 + 页高 50。 */
    int i;

    box = XToolBox_create(NULL, 0);
    XQ_REQUIRE(box != NULL);
    XWidget_setGeometry((XWidget*)box, 0, 0, 160, h);
    for (i = 0; i < 3; ++i) {
        pages[i] = XWidget_create(NULL, 0);
        XQ_REQUIRE(pages[i] != NULL);
        XWidget_resize(pages[i], 160, 50);
        XQ_EQ_I64(XToolBox_addItem(
                      box, pages[i],
                      g_xtbPaintNames[i]),
                  i);
    }
    XQ_EQ_I64(XToolBox_currentIndex(box), 0);
    XWidget_show((XWidget*)box);

    XRegion_clear(&box->m_base.m_base.m_dirty);
    XToolBox_setItemText(box, 2, "叁");
    XQ_EQ_STR(XToolBox_itemText(box, 2), "叁");
    XQ_CHECK_MSG(!XRegion_isEmpty(&box->m_base.m_base.m_dirty),
                 "条目文本变化必须标脏");
    XRegion_boundingRect(&box->m_base.m_base.m_dirty, &dirty);
    /* 页头 2 行下缘 = 控制高（116），标脏会在控件矩形处裁掉外扩；
     * 旧整板口径 y=0 覆盖全高，这里只要求「未从 0 起」且不是整板。 */
    XQ_CHECK_MSG(dirty.y > 0, "setItemText 只标该页头行，不得整板");
    XQ_CHECK_MSG(dirty.y + dirty.height <= h && dirty.height < h,
                 "setItemText 标脏不得盖满控件高");

    XClassDelete((XClass*)box);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

#endif /* XGUI_ON && XWIDGET_ON && XFRAME_ON && XTOOLBOX_ON */
