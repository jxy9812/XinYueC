/**
 * @file       XHeaderVisualOrderAlignTest.c
 * @brief      XHeaderView/XTableView/XTableWidget 视觉序管线 × Qt 6.8 对齐契约测试。
 * @details    B6「表头视觉序 → 表格侧几何」回归锁。对齐依据（Qt 6.8.3 原文）：
 *             - `QHeaderView::sectionPosition(logical) =
 *               headerSectionPosition(visualIndex(logical))`，段几何按视觉序
 *               累加（qheaderview.cpp:625-633）；
 *             - `QHeaderView::sectionViewportPosition = sectionPosition −
 *               headerOffset`（qheaderview.cpp:645-656）；
 *             - `QHeaderView::visualIndexAt(position)` 入参先加
 *               headerOffset（qheaderview.cpp:551-583）；
 *             - `QTableView::columnViewportPosition(logical) =
 *               horizontalHeader->sectionViewportPosition(logical)`
 *               （qtableview.cpp:2621-2625）、`columnAt(x) =
 *               horizontalHeader->logicalIndexAt(x)`（:2636-2640）；
 *             - `QTableView::paintEvent` 外层视觉序 visualColumnIndex +
 *               `logicalIndex` 换算取格数据（qtableview.cpp:1600-1611）；
 *             - `QHeaderViewPrivate::lastVisibleVisualIndex` 按视觉序逆序
 *               查隐藏（qheaderview.cpp:3468-3477），stretchLastSection
 *               的末段身份取该视觉末段；
 *             - 拖拽换位目标阈值 = `headerSectionPosition(visual) −
 *               headerOffset + headerSectionSize(visual)/2`
 *               （qheaderview.cpp:2593）。
 *
 *             覆盖：① moveSection 后列绘制顺序/表头文本归属/数据跟随视觉序；
 *             ② columnAt 命中逻辑列、列几何含滚动偏移；③ 当前格/选中/
 *             编辑器矩形随视觉序；④ setColumnWidth(逻辑列) 的宽度变化落在
 *             视觉位置并推动后续列；⑤ 恒等映射（换位往返后）逐像素不变；
 *             ⑥ 横向滚动后表头点击命中视觉列；⑦ 滚动 + 拖拽换位目标按
 *             视口阈值；⑧ stretchLastSection 末段跟随视觉末段。
 * @note       C99；控件/条目/样式全部释放，漏删即运行器判 `[LEAK]`。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include <stdio.h>
#include <string.h>

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XTableWidget.h"
#include "XTableView.h"
#include "XHeaderView.h"
#include "XHeaderView_Protected.h" /* 拖拽手势经保护入口注入/查询。 */
#include "XAbstractItemView.h"
#include "XAbstractItemModel.h"
#include "XAbstractScrollArea.h"
#include "XEvent.h"
#include "XEventType.h"
#include "XObject.h"
#include "XObject_Protected.h" /* XObject_event_base：合成鼠标事件直达虚槽。 */
#include "XVarList.h"
#include "XStyle.h"
#include "XStyleOption.h"
#include "XPalette.h"
#include "XImage.h"
#include "XMemory.h"
#include "XScrollBar.h"
#include "XStringUtils.h" /* XSnprintf（格式化纪律：经 StringUtils）。 */

/* ==================== 表头段捕获样式（记录 rect/text/position） ==================== */

XCLASS_DEFINE_BEGING(XhvOrderCaptureStyle)
XCLASS_DEFINE_EXTEND_END(XhvOrderCaptureStyle, XStyle)

typedef struct XhvOrderCaptureStyle
{
    XStyle m_base; /**< 基类；必须第一个。 */
} XhvOrderCaptureStyle;

#define HVO_MAX_COLS 6

static bool g_hvoSeen[HVO_MAX_COLS];   /**< 每逻辑段本帧是否被绘制。 */
static XRect g_hvoRect[HVO_MAX_COLS];  /**< 每逻辑段最近一次绘制矩形。 */
static int g_hvoPos[HVO_MAX_COLS];     /**< 每逻辑段最近一次 position。 */
static char g_hvoText[HVO_MAX_COLS][32]; /**< 每逻辑段最近一次表头文本。 */

static void hvo_captureDrawControl(XStyle* self, int ce,
                                   const XStyleOption* option,
                                   XPainter* painter,
                                   const XWidget* widget)
{
    (void)self;
    (void)painter;
    (void)widget;
    if (ce == XStyleCE_HeaderSection && option &&
        option->m_optionType == XStyleOptionType_Header) {
        const XStyleOptionHeader* hdr = (const XStyleOptionHeader*)option;
        int section = hdr->m_section;
        const char* text;
        /* [B25-⑤ 2026-11-21] 只捕获**水平**表头段（显式闸）。
         *
         * 理由同 `XTableWidgetAlignTest.c`：B25 起行号列（垂直表头）也走
         * 表头段原语（`XTableWidget.c:5840-5886`，选项 `m_orientation = 1`，
         * :5878），**段号是行号** ⇒ 一并捕获会用行号覆写本探针按列号索引
         * 的 `g_hvoSeen` / `g_hvoRect` / `g_hvoPos` / `g_hvoText`
         * （行 0~3 与列 0~3 同下标）⇒ 断言被污染。
         *
         * 现状与安全性：当前 `XStyleCE_HeaderSection` 的**唯一**调用点是
         * 水平表头路径（`XTableWidget.c:5563`，选项 `m_orientation` 硬置 0，
         * :5548）⇒ 本闸不丢任何既有捕获；`XCommonStyle.c:3896-3904` 的
         * CE_Header→CE_HeaderSection 再分派会把父选项 `m_orientation`
         * 原样带进子选项（垂直时即 1）⇒ 本闸同时挡住该再分派带来的混入。 */
        if (hdr->m_orientation != 0) return;
        if (section < 0 || section >= HVO_MAX_COLS) return;
        g_hvoSeen[section] = true;
        g_hvoRect[section] = hdr->m_base.m_rect;
        g_hvoPos[section] = (int)hdr->m_position;
        text = hdr->m_text;
        if (!text) text = hdr->m_base.m_text;
        XSnprintf(g_hvoText[section], sizeof(g_hvoText[section]), "%s",
                  text ? text : "");
    }
}

static XVtable* XhvOrderCaptureStyle_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XhvOrderCaptureStyle)
    XVTABLE_INHERIT_XCLASS(XStyle);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_DrawControl, hvo_captureDrawControl);
    return XVTABLE_DEFAULT;
}

/** @brief 堆上建捕获样式（调用方 XClassDelete）。 */
static XhvOrderCaptureStyle* hvo_createCaptureStyle(void)
{
    XhvOrderCaptureStyle* style = (XhvOrderCaptureStyle*)
        XMemory_malloc(sizeof(XhvOrderCaptureStyle),
                       XCLASS_DEFAULT_MEMORY_TYPE);
    if (!style) return NULL;
    XStyle_init(&style->m_base);
    XClassSetVtable(style, XhvOrderCaptureStyle);
    Set_Class_Memory(style, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(style, true);
    return style;
}

static void hvo_resetCapture(void)
{
    XMemset(g_hvoSeen, 0, sizeof(g_hvoSeen));
    XMemset(g_hvoRect, 0, sizeof(g_hvoRect));
    XMemset(g_hvoPos, 0, sizeof(g_hvoPos));
    XMemset(g_hvoText, 0, sizeof(g_hvoText));
}

/** @brief 离屏抓整表一遍（同步 paint ⇒ 表头段 option 被捕获）。 */
static XImage* hvo_grab(XWidget* widget)
{
    if (!widget) return NULL;
    return XWidget_grab(widget);
}

/** @brief 注入一次鼠标事件到控件（控件本地坐标；走真实虚槽派发）。 */
static void hvo_mouse(XWidget* widget, XEventType type, int x, int y)
{
    XMouseEvent me;
    XPoint pos;
    if (!widget) return;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, type, XMouseButton_LeftButton, 0, pos);
    XObject_event_base((XObject*)widget, (XEvent*)&me);
}

/** @brief sectionClicked(int) 槽。 */
static int g_hvoClickedCount;
static int g_hvoClickedSection;

static void hvo_sectionClickedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_hvoClickedCount;
    if (!args) return;
    XVarList_args_1(args, int, section);
    g_hvoClickedSection = section;
}

/** @brief 逐像素比较两张离屏图；0=相同，1=有差异，-1=尺寸/入参异常。 */
static int hvo_compareImages(const XImage* a, const XImage* b,
                             int* outX, int* outY)
{
    int w;
    int h;
    int x;
    int y;
    if (outX) *outX = -1;
    if (outY) *outY = -1;
    if (!a || !b) return -1;
    w = XImage_width(a);
    h = XImage_height(a);
    if (w != XImage_width(b) || h != XImage_height(b)) return -1;
    for (y = 0; y < h; ++y) {
        for (x = 0; x < w; ++x) {
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) {
                if (outX) *outX = x;
                if (outY) *outY = y;
                return 1;
            }
        }
    }
    return 0;
}

/** @brief 建 3 列表格：列宽 100/150/200、表头 H0/H1/H2、行 0 三色底。 */
static XTableWidget* hvo_makeColoredTable(XhvOrderCaptureStyle** outStyle)
{
    static const char* labels[3] = { "H0", "H1", "H2" };
    XTableWidget* tw;
    XHeaderView* hh;
    int c;
    if (outStyle) *outStyle = NULL;
    tw = XTableWidget_create(NULL, 0);
    if (!tw) return NULL;
    XTableWidget_setRowCount(tw, 1);
    XTableWidget_setColumnCount(tw, 3);
    XTableView_setColumnWidth(&tw->m_base, 0, 100);
    XTableView_setColumnWidth(&tw->m_base, 1, 150);
    XTableView_setColumnWidth(&tw->m_base, 2, 200);
    XWidget_resize((XWidget*)tw, 560, 200);
    hh = XTableView_horizontalHeader(&tw->m_base);
    if (!hh) {
        XClassDelete((XClass*)tw);
        return NULL;
    }
    XTableWidget_setHorizontalHeaderLabels(tw, labels, 3);
    for (c = 0; c < 3; ++c) {
        XTableWidgetItem* item =
            XTableWidgetItem_create_utf8("", XTableWidgetItem_Type);
        XColor color;
        if (!item) continue;
        color = XColor_create_rgb(c == 0 ? 255 : 0, c == 1 ? 255 : 0,
                                  c == 2 ? 255 : 0, 255);
        XTableWidgetItem_setBackground(item, &color);
        XTableWidget_setItem(tw, 0, c, item);
    }
    if (outStyle) {
        XhvOrderCaptureStyle* style = hvo_createCaptureStyle();
        if (style) XWidget_setStyle((XWidget*)tw, (XStyle*)style);
        *outStyle = style;
    }
    return tw;
}

/* ==================== ① 绘制顺序 + 表头文本跟随视觉序 ==================== */

XQ_TEST(XHeaderVisualOrder, moveSectionDrivesDataAndHeaderPaint)
{
    XhvOrderCaptureStyle* style = NULL;
    XTableWidget* tw = hvo_makeColoredTable(&style);
    XHeaderView* hh;
    XImage* img;
    XQ_REQUIRE(tw != NULL);
    XQ_REQUIRE(style != NULL);
    hh = XTableView_horizontalHeader(&tw->m_base);
    XQ_REQUIRE(hh != NULL);

    /* ① 恒等基准：视觉 0/1/2 = 逻辑 0/1/2；列段 x=40/140/290。 */
    hvo_resetCapture();
    img = hvo_grab((XWidget*)tw);
    XQ_REQUIRE(img != NULL);
    XQ_CHECK(g_hvoSeen[0] && g_hvoSeen[1] && g_hvoSeen[2]);
    XQ_CHECK(g_hvoRect[0].x == 40 && g_hvoRect[0].width == 100);
    XQ_CHECK(g_hvoRect[1].x == 140 && g_hvoRect[1].width == 150);
    XQ_CHECK(g_hvoRect[2].x == 290 && g_hvoRect[2].width == 200);
    XQ_CHECK(strcmp(g_hvoText[0], "H0") == 0);
    XQ_CHECK(strcmp(g_hvoText[1], "H1") == 0);
    XQ_CHECK(strcmp(g_hvoText[2], "H2") == 0);
    XQ_EQ_I64(XImage_pixel(img, 90, 36), 0xFFFF0000u);   /* 逻辑 0 红 */
    XQ_EQ_I64(XImage_pixel(img, 215, 36), 0xFF00FF00u);  /* 逻辑 1 绿 */
    XQ_EQ_I64(XImage_pixel(img, 390, 36), 0xFF0000FFu);  /* 逻辑 2 蓝 */
    XClassDelete((XClass*)img);
    XQ_CHECK(XTableWidget_itemAt(tw, 90, 36) == XTableWidget_item(tw, 0, 0));
    XQ_CHECK(XTableWidget_itemAt(tw, 215, 36) == XTableWidget_item(tw, 0, 1));
    XQ_CHECK(XTableWidget_itemAt(tw, 390, 36) == XTableWidget_item(tw, 0, 2));

    /* ② moveSection(0,2) ⇒ 视觉序 [1,2,0]：绘制/文本仍按逻辑段取值，
     *    几何位置跟视觉序；数据格（背景色）与表头段同序移动。 */
    XHeaderView_moveSection(hh, 0, 2);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 0), 2);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 1), 0);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 2), 1);
    hvo_resetCapture();
    img = hvo_grab((XWidget*)tw);
    XQ_REQUIRE(img != NULL);
    XQ_CHECK(g_hvoSeen[0] && g_hvoSeen[1] && g_hvoSeen[2]);
    /* 视觉 0 = 逻辑 1（宽 150）：x=40；视觉 1 = 逻辑 2（宽 200）：
     * x=190；视觉 2 = 逻辑 0（宽 100）：x=390。 */
    XQ_CHECK(g_hvoRect[1].x == 40 && g_hvoRect[1].width == 150);
    XQ_CHECK(g_hvoRect[2].x == 190 && g_hvoRect[2].width == 200);
    XQ_CHECK(g_hvoRect[0].x == 390 && g_hvoRect[0].width == 100);
    /* 表头文本跟随**数据段身份**（逻辑列），不随位置改名。 */
    XQ_CHECK(strcmp(g_hvoText[0], "H0") == 0);
    XQ_CHECK(strcmp(g_hvoText[1], "H1") == 0);
    XQ_CHECK(strcmp(g_hvoText[2], "H2") == 0);
    /* 数据格背景（列身份探针）跟视觉位置走。 */
    XQ_EQ_I64(XImage_pixel(img, 100, 36), 0xFF00FF00u);  /* 逻辑 1 绿 */
    XQ_EQ_I64(XImage_pixel(img, 290, 36), 0xFF0000FFu);  /* 逻辑 2 蓝 */
    XQ_EQ_I64(XImage_pixel(img, 440, 36), 0xFFFF0000u);  /* 逻辑 0 红 */
    XClassDelete((XClass*)img);
    XQ_CHECK(XTableWidget_itemAt(tw, 100, 36) == XTableWidget_item(tw, 0, 1));
    XQ_CHECK(XTableWidget_itemAt(tw, 290, 36) == XTableWidget_item(tw, 0, 2));
    XQ_CHECK(XTableWidget_itemAt(tw, 440, 36) == XTableWidget_item(tw, 0, 0));

    XWidget_setStyle((XWidget*)tw, NULL);
    XClassDelete((XClass*)style);
    XClassDelete((XClass*)tw);
}

/* ==================== ② columnAt / 列几何（视觉序 + 滚动偏移） ==================== */

XQ_TEST(XHeaderVisualOrder, columnGeometryFollowsVisualOrderAndScroll)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XHeaderView* hh;
    XScrollBar* hbar;
    XRect r;
    XQ_REQUIRE(tv != NULL && model != NULL);
    XAbstractItemModel_setDimension(model, 1, 3);
    XAbstractItemView_setModel_base(&tv->m_base, model);
    XTableView_setColumnWidth(tv, 0, 100);
    XTableView_setColumnWidth(tv, 1, 150);
    XTableView_setColumnWidth(tv, 2, 200);
    XWidget_resize((XWidget*)tv, 300, 150);
    XAbstractScrollArea_setHorizontalScrollBarPolicy(
        (XAbstractScrollArea*)tv, XScrollBarPolicy_AlwaysOn);
    hh = XTableView_horizontalHeader(tv);
    XQ_REQUIRE(hh != NULL);

    /* ① 恒等基准（未滚动）：命中/几何与逻辑序逐位一致。 */
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 0), 0);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 1), 100);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 2), 250);
    XQ_EQ_I64(XTableView_columnAt(tv, 85), 0);
    XQ_EQ_I64(XTableView_columnAt(tv, 215), 1);
    XQ_EQ_I64(XTableView_columnAt(tv, 290), 2);

    /* ② moveSection(0,2) ⇒ 视觉序 [1,2,0]：命中返回**逻辑列**、几何按
     *    视觉段累计（宽随逻辑段）。 */
    XHeaderView_moveSection(hh, 0, 2);
    XQ_EQ_I64(XTableView_columnAt(tv, 85), 1);
    XQ_EQ_I64(XTableView_columnAt(tv, 215), 2);
    XQ_EQ_I64(XTableView_columnAt(tv, 400), 0);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 1), 0);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 2), 150);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 0), 350);
    /* [2026-11-22] visualRect 按 Qt showGrid 口径宽高各 −1（网格线内缩）。 */
    r = XTableView_visualRect(tv, 0, 0);
    XQ_CHECK(r.x == 350 && r.width == 99);
    r = XTableView_visualRect(tv, 0, 2);
    XQ_CHECK(r.x == 150 && r.width == 199);

    /* ③ 横向滚动 50：列几何 = sectionViewportPosition（含 headerOffset，
     *    qheaderview.cpp:645-656；Qt 探针同口径），columnAt 仍反查逻辑列。 */
    hbar = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)tv);
    XQ_REQUIRE(hbar != NULL);
    XQ_CHECK(XScrollBar_maximum(hbar) >= 50);
    XScrollBar_setValue(hbar, 50);
    XQ_EQ_I64(XScrollBar_value(hbar), 50);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 1), -50);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 2), 100);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 0), 300);
    XQ_EQ_I64(XTableView_columnAt(tv, 10), 1);   /* 视口 x=10 → 内容 60 */
    XQ_EQ_I64(XTableView_columnAt(tv, 160), 2);  /* 视口 x=160 → 内容 210 */
    XQ_EQ_I64(XTableView_columnAt(tv, 310), 0);  /* 视口 x=310 → 内容 360 */
    r = XTableView_visualRect(tv, 0, 2);
    XQ_CHECK(r.x == 100 && r.width == 199);
    r = XTableView_visualRect(tv, 0, 0);
    XQ_CHECK(r.x == 300 && r.width == 99);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== ③ 当前格/选中/编辑器矩形随视觉序 ==================== */

XQ_TEST(XHeaderVisualOrder, selectionAndEditorRectFollowVisualOrder)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XHeaderView* hh;
    XImage* img;
    XWidget* editor;
    XRect er;
    XPalette palette;
    XColor highlight;
    uint32_t hl;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setRowCount(tw, 1);
    XTableWidget_setColumnCount(tw, 3);
    XTableView_setColumnWidth(&tw->m_base, 0, 100);
    XTableView_setColumnWidth(&tw->m_base, 1, 150);
    XTableView_setColumnWidth(&tw->m_base, 2, 200);
    XWidget_resize((XWidget*)tw, 560, 200);
    XTableWidget_setItem(tw, 0, 0,
        XTableWidgetItem_create_utf8("A", XTableWidgetItem_Type));
    XTableWidget_setItem(tw, 0, 1,
        XTableWidgetItem_create_utf8("B", XTableWidgetItem_Type));
    XTableWidget_setItem(tw, 0, 2,
        XTableWidgetItem_create_utf8("C", XTableWidgetItem_Type));
    hh = XTableView_horizontalHeader(&tw->m_base);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_moveSection(hh, 0, 2);   /* 视觉序 [1,2,0] */

    palette = XWidget_palette((XWidget*)tw);
    highlight = XPalette_color(&palette, XPaletteColorGroup_Current,
                               XPaletteColorRole_Highlight);
    hl = XColor_rgba(&highlight);

    /* 当前格 (0,0)（逻辑）落在视觉 2 = x∈[390,490)：选中底色跟视觉位置。 */
    XTableWidget_setCurrentCell(tw, 0, 0);
    img = hvo_grab((XWidget*)tw);
    XQ_REQUIRE(img != NULL);
    XQ_EQ_I64(XImage_pixel(img, 440, 36), hl);
    XQ_CHECK(XImage_pixel(img, 100, 36) != hl);   /* 视觉 0（逻辑 1）未选中 */
    XClassDelete((XClass*)img);

    /* 编辑器几何 = 该逻辑格的视觉矩形（visualRect 虚槽同源）。
     * 本库视图编辑总闸缺省关（XAbstractItemView 历史约定），测试显式开启。 */
    XAbstractItemView_setItemsEditable(&tw->m_base.m_base, true);
    XQ_CHECK(XAbstractItemView_edit(&tw->m_base.m_base, 0, 0));
    XQ_CHECK(XAbstractItemView_isEditing(&tw->m_base.m_base));
    editor = tw->m_base.m_base.m_editor;
    XQ_REQUIRE(editor != NULL);
    er = XWidget_geometry(editor);
    XQ_CHECK(er.x == 390 && er.y == 24 && er.width == 100 && er.height == 24);
    XAbstractItemView_reset(&tw->m_base.m_base);
    XQ_CHECK(!XAbstractItemView_isEditing(&tw->m_base.m_base));

    XClassDelete((XClass*)tw);
}

/* ==================== ④ setColumnWidth(逻辑列) 落在视觉位置 ==================== */

XQ_TEST(XHeaderVisualOrder, setColumnWidthKeepsLogicalWidthAtVisualSlot)
{
    XhvOrderCaptureStyle* style = NULL;
    XTableWidget* tw = hvo_makeColoredTable(&style);
    XHeaderView* hh;
    XImage* img;
    XRect r;
    XQ_REQUIRE(tw != NULL && style != NULL);
    hh = XTableView_horizontalHeader(&tw->m_base);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_moveSection(hh, 0, 2);   /* 视觉序 [1,2,0]，逻辑0 在视觉 2 */

    /* 逻辑 0 宽 100 → 60：宽度落在视觉 2（x=390），表头段同步。 */
    XTableView_setColumnWidth(&tw->m_base, 0, 60);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 0), 60);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 60);
    r = XTableWidget_visualItemRect(tw, XTableWidget_item(tw, 0, 0));
    XQ_CHECK(r.x == 390 && r.width == 60);
    XQ_CHECK(XTableWidget_itemAt(tw, 430, 36) ==
             XTableWidget_item(tw, 0, 0));
    XQ_CHECK(XTableWidget_itemAt(tw, 455, 36) == NULL); /* 列尾已随宽收窄 */
    hvo_resetCapture();
    img = hvo_grab((XWidget*)tw);
    XQ_REQUIRE(img != NULL);
    XQ_CHECK(g_hvoRect[0].x == 390 && g_hvoRect[0].width == 60);
    XQ_EQ_I64(XImage_pixel(img, 430, 36), 0xFFFF0000u);
    XClassDelete((XClass*)img);

    /* 逻辑 2（视觉 1）200 → 120：自身段收窄，其后的视觉 2 整体前移。 */
    XTableView_setColumnWidth(&tw->m_base, 2, 120);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 2), 120);
    r = XTableWidget_visualItemRect(tw, XTableWidget_item(tw, 0, 2));
    XQ_CHECK(r.x == 190 && r.width == 120);
    r = XTableWidget_visualItemRect(tw, XTableWidget_item(tw, 0, 0));
    XQ_CHECK(r.x == 310 && r.width == 60);
    XQ_CHECK(XTableWidget_itemAt(tw, 200, 36) ==
             XTableWidget_item(tw, 0, 2));
    XQ_CHECK(XTableWidget_itemAt(tw, 320, 36) ==
             XTableWidget_item(tw, 0, 0));
    hvo_resetCapture();
    img = hvo_grab((XWidget*)tw);
    XQ_REQUIRE(img != NULL);
    XQ_CHECK(g_hvoRect[2].x == 190 && g_hvoRect[2].width == 120);
    XQ_CHECK(g_hvoRect[0].x == 310 && g_hvoRect[0].width == 60);
    XQ_EQ_I64(XImage_pixel(img, 200, 36), 0xFF0000FFu); /* 逻辑 2 蓝 */
    XQ_EQ_I64(XImage_pixel(img, 330, 36), 0xFFFF0000u); /* 逻辑 0 红 */
    XClassDelete((XClass*)img);

    XWidget_setStyle((XWidget*)tw, NULL);
    XClassDelete((XClass*)style);
    XClassDelete((XClass*)tw);
}

/* ==================== ⑤ 恒等映射像素回归锁 ==================== */

XQ_TEST(XHeaderVisualOrder, identityMappingPixelsUnchanged)
{
    XhvOrderCaptureStyle* styleA = NULL;
    XhvOrderCaptureStyle* styleB = NULL;
    XTableWidget* a = hvo_makeColoredTable(&styleA);
    XTableWidget* b = hvo_makeColoredTable(&styleB);
    XHeaderView* hh;
    XImage* imgA;
    XImage* imgB;
    int diffX = -1;
    int diffY = -1;
    int diff;
    XQ_REQUIRE(a != NULL && b != NULL);
    XQ_REQUIRE(styleA != NULL && styleB != NULL);
    hh = XTableView_horizontalHeader(&b->m_base);
    XQ_REQUIRE(hh != NULL);

    /* B 走一次「换位往返」：映射表已建但恢复恒等（视觉序 [0,1,2]）。 */
    XHeaderView_moveSection(hh, 0, 2);
    XHeaderView_moveSection(hh, 2, 0);
    XQ_CHECK(XHeaderView_visualIndex(hh, 0) == 0);
    XQ_CHECK(XHeaderView_visualIndex(hh, 1) == 1);
    XQ_CHECK(XHeaderView_visualIndex(hh, 2) == 2);

    imgA = hvo_grab((XWidget*)a);
    imgB = hvo_grab((XWidget*)b);
    XQ_REQUIRE(imgA != NULL && imgB != NULL);
    diff = hvo_compareImages(imgA, imgB, &diffX, &diffY);
    XQ_CHECK_MSG(diff == 0,
                 "恒等映射像素漂移：diff=%d 首差=(%d,%d)", diff, diffX,
                 diffY);
    /* 关键探针再显式锁一遍（与 ① 的恒等基准同值）。 */
    hvo_resetCapture();
    XClassDelete((XClass*)imgA);
    imgA = hvo_grab((XWidget*)a);
    XQ_REQUIRE(imgA != NULL);
    XQ_CHECK(g_hvoRect[0].x == 40 && g_hvoRect[0].width == 100);
    XQ_CHECK(g_hvoRect[1].x == 140 && g_hvoRect[1].width == 150);
    XQ_CHECK(g_hvoRect[2].x == 290 && g_hvoRect[2].width == 200);
    XQ_EQ_I64(XImage_pixel(imgA, 90, 36), 0xFFFF0000u);
    XQ_EQ_I64(XImage_pixel(imgA, 215, 36), 0xFF00FF00u);
    XQ_EQ_I64(XImage_pixel(imgA, 390, 36), 0xFF0000FFu);
    XClassDelete((XClass*)imgA);
    XClassDelete((XClass*)imgB);

    XWidget_setStyle((XWidget*)a, NULL);
    XWidget_setStyle((XWidget*)b, NULL);
    XClassDelete((XClass*)styleA);
    XClassDelete((XClass*)styleB);
    XClassDelete((XClass*)a);
    XClassDelete((XClass*)b);
}

/* ==================== ⑥ 横向滚动后表头点击 / 拖拽换位命中视觉列 ==================== */

XQ_TEST(XHeaderVisualOrder, scrolledHeaderClickAndDragHitVisualColumn)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XHeaderView* hh;
    XScrollBar* hbar;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setRowCount(tw, 1);
    XTableWidget_setColumnCount(tw, 3);
    XTableView_setColumnWidth(&tw->m_base, 0, 100);
    XTableView_setColumnWidth(&tw->m_base, 1, 150);
    XTableView_setColumnWidth(&tw->m_base, 2, 200);
    XWidget_resize((XWidget*)tw, 400, 120);
    XAbstractScrollArea_setHorizontalScrollBarPolicy(
        (XAbstractScrollArea*)tw, XScrollBarPolicy_AlwaysOn);
    hh = XTableView_horizontalHeader(&tw->m_base);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_moveSection(hh, 0, 2); /* 视觉序 [1,2,0]，宽 150/200/100 */

    hbar = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)tw);
    XQ_REQUIRE(hbar != NULL);
    XQ_CHECK(XScrollBar_maximum(hbar) >= 50);
    XScrollBar_setValue(hbar, 50);
    XQ_EQ_I64(XScrollBar_value(hbar), 50);
    /* 命中链事实源：表头 offset 必须等于横向滚动值（Qt headerOffset）。 */
    XQ_EQ_I64(XHeaderView_offset(hh), 50);

    XHeaderView_setSectionsClickable(hh, true);
    g_hvoClickedCount = 0;
    g_hvoClickedSection = -9;
    XObject_connect((XObject*)hh, XSignal(XHeaderView_sectionClicked_signal),
                    (XObject*)hh, hvo_sectionClickedSlot,
                    XConnectionType_Direct);

    /* ① 点击 x=160：表头本地 120 + offset 50 = 170 ⇒ 视觉 1 = 逻辑 2；
     *    若 offset 未同步（旧行为）本地 120 会命中视觉 0 = 逻辑 1。 */
    hvo_mouse((XWidget*)tw, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 160, 10);
    hvo_mouse((XWidget*)tw, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 160, 10);
    XQ_EQ_I64(g_hvoClickedCount, 1);
    XQ_EQ_I64(g_hvoClickedSection, 2);

    /* ② 点击 x=360：表头本地 320 + 50 = 370 ⇒ 视觉 2 = 逻辑 0；
     *    旧行为本地 320 会命中视觉 1 = 逻辑 2。 */
    g_hvoClickedCount = 0;
    hvo_mouse((XWidget*)tw, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 360, 10);
    hvo_mouse((XWidget*)tw, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 360, 10);
    XQ_EQ_I64(g_hvoClickedCount, 1);
    XQ_EQ_I64(g_hvoClickedSection, 0);

    /* ③ 滚动 + 拖拽换位：从视觉 0（逻辑 1）拖到阈值另一侧。
     *    Qt 阈值 = sectionPosition(visual) − headerOffset + size/2
     *    （qheaderview.cpp:2593）⇒ 视觉 1 段（内容 150、宽 200、offset 50）
     *    的阈值 = 150-50+100 = 200；拖动点本地 220 > 200 ⇒ target=逻辑 2、
     *    提交 moveSection(0,1) ⇒ 视觉序 [2,1,0]。旧实现阈值用未减 offset
     *    的 sectionPosition（250）⇒ 220 < 250 ⇒ target 退回逻辑 1（不换位）。 */
    XHeaderView_setSectionsMovable(hh, true);
    hvo_mouse((XWidget*)tw, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 45, 10);
    hvo_mouse((XWidget*)tw, XEVENT_TYPE_MOUSE_MOVE, 260, 10);
    hvo_mouse((XWidget*)tw, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 260, 10);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 2), 0);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 1), 1);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 0), 2);

    XClassDelete((XClass*)tw);
}

/* ==================== ⑦ stretchLastSection 末段跟随视觉末段 ==================== */

XQ_TEST(XHeaderVisualOrder, stretchLastSectionFollowsVisualLastSection)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XHeaderView* hh;
    XWidget* viewport;
    int avail;
    int stretched;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setRowCount(tw, 1);
    XTableWidget_setColumnCount(tw, 4);
    XTableView_setColumnWidth(&tw->m_base, 0, 100);
    XTableView_setColumnWidth(&tw->m_base, 1, 100);
    XTableView_setColumnWidth(&tw->m_base, 2, 100);
    XTableView_setColumnWidth(&tw->m_base, 3, 100);
    XWidget_resize((XWidget*)tw, 900, 200);
    hh = XTableView_horizontalHeader(&tw->m_base);
    XQ_REQUIRE(hh != NULL);
    viewport = XAbstractScrollArea_viewport((XAbstractScrollArea*)tw);
    XQ_REQUIRE(viewport != NULL);
    avail = XWidget_width(viewport) - 40; /* 视口宽 − 行号列宽 */
    XQ_CHECK(avail > 400);

    /* 开启：视觉末段 = 逻辑 3 吃掉余量（其余 3×100 固定）。 */
    XHeaderView_setStretchLastSection(hh, true);
    stretched = avail - 300;
    XQ_CHECK(stretched > 100);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 3), stretched);

    /* moveSection(3,0) ⇒ 视觉序 [3,0,1,2]：新视觉末段是逻辑 2。
     * 旧实现按「最大逻辑号」当视觉末段（返回 3 再经 logicalIndex(3)
     * 反查出逻辑 0），会把余量错误地给逻辑 0 / 保持逻辑 3 拉伸。 */
    XHeaderView_moveSection(hh, 3, 0);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 2), 3);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 3), 0);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 3), 100); /* 旧末段复原 */
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 0), 100);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 1), 100);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 2), stretched);

    XClassDelete((XClass*)tw);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
