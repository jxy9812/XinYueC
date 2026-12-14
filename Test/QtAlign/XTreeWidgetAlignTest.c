/**
 * @file       XTreeWidgetAlignTest.c
 * @brief      XTreeWidget × Qt 6.8 QTreeWidget 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtWidgets/qtreewidget.h
 *               （columnCount/setColumnCount、topLevelItem/insertTopLevelItem/
 *               addTopLevelItem/takeTopLevelItem/indexOfTopLevelItem、
 *               setHeaderItem/setHeaderLabels/setHeaderLabel、headerItem、
 *               currentColumn/setCurrentItem、itemAt/visualItemRect、
 *               sortItems/sortColumn、editItem、openPersistentEditor/
 *               closePersistentEditor/isPersistentEditorOpen、
 *               itemWidget/setItemWidget/removeItemWidget、
 *               expandItem/collapseItem 与 QTreeWidgetItem 的
 *               columnCount/indexOfChild/setExpanded/isExpanded）；
 *             - 本机 Qt 6.8.3 源码 qtreewidget.cpp:2597-2600（构造期把
 *               model() 的 dataChanged 连到 QTreeWidgetPrivate::
 *               emitItemChanged）、qtreewidget.cpp:2339-2345（该槽发射
 *               itemChanged）与 qtablewidget.cpp:1631-1632（表格同形先例）；
 *             - 本机 Qt 6.8.0 实测：① 缺省 columnCount=1、currentColumn=-1、
 *               sortColumn=0（本库以 -1 表「未排序」，差异见 gaps）；
 *               ② headerItem()/invisibleRootItem() 构造即存在；
 *               ③ **expandItem 对无子条目的叶子条目也置位**
 *               （QTreeWidgetItem::isExpanded()==true）；④ setCurrentItem(item)
 *               后 currentColumn()==0；⑤ clear() 后 currentColumn() 回到 -1。
 *
 *             覆盖：缺省值、条目增删与文本列、当前行/当前列、展开/折叠
 *             （含叶子行置位）、持久编辑器三件套、几何（itemAt 含表头带 /
 *             visualItemRect 内容坐标）、表头文本族、排序、父子所有权、
 *             editItem 开编辑器/复位、模型 dataChanged→条目文本回写桥
 *             （提交链的模型回写环：写入面 + 回环抑制），以及 [B19]
 *             派生宿主消费 wordWrap（单列/多列/子条目行高、与裸视图同场景
 *             行高与像素行数一致、基类虚 visualRect/indexAt 同源、滚动
 *             范围同源）与 allColumnsShowFocus（整行/单格/失焦/隐藏列
 *             像素 + WindowText 取色角色）。
 * @note       C99；控件/条目/文本全部释放（条目随控件析构），漏删即
 *             运行器判 `[LEAK]`。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XTreeWidget.h"
#include "XAbstractItemView.h"
#include "XAbstractItemModel.h"
#include "XItemSelectionModel.h" /* [L4910] 选中行带取证。 */
#include "XPalette.h"            /* [L4910] Highlight 现取（行带填充判据）。 */
#include "XColor.h"              /* [L4910] XColor_rgba。 */
#include "XString.h"
#include "XWidget.h"
#include "XObject.h"
#include "XObject_Protected.h" /* XObject_event_base（键盘/滚轮事件注入）。 */
#include "XImage.h"
#include "XScrollBar.h"
#include "XEvent.h"
#if XWINDOWEVENT_ON
#include "XWindowEvent.h"
#endif

/* ==================== B19 像素/几何取证助手 ==================== */

/** @brief 会被列宽 100px 换行的长中文文本（与 XTreeViewAlignTest 同款）。 */
static const char* const kXtwLongText =
    "这是一段很长的中文文本需要换行显示共三行以上才对";

/** @brief 统计矩形区域内「有墨行带」条数（文本行数取证）。
 *  @details 与 XTreeViewAlignTest 的 xtq_inkBands 同口径：逐扫描行判断
 *           是否存在与背景不同的像素，连续有墨行算一带。 */
static int xtw_inkBands(const XImage* img, int x0, int x1, int y0, int y1,
                        uint32_t bg)
{
    int bands = 0;
    bool inBand = false;
    int x;
    int y;
    if (!img) return 0;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > XImage_width(img)) x1 = XImage_width(img);
    if (y1 > XImage_height(img)) y1 = XImage_height(img);
    for (y = y0; y < y1; ++y) {
        bool ink = false;
        for (x = x0; x < x1; ++x) {
            if (XImage_pixel(img, x, y) != bg) { ink = true; break; }
        }
        if (ink && !inBand) { ++bands; inBand = true; }
        else if (!ink) inBand = false;
    }
    return bands;
}

/** @brief 判定像素是否「深色」（默认调色板焦点框 WindowText=黑；文本也黑但不在行顶线）。 */
static bool xtw_isDark(uint32_t p)
{
    uint32_t r = (p >> 16) & 0xFFu;
    uint32_t g = (p >> 8) & 0xFFu;
    uint32_t b = p & 0xFFu;
    return r < 100u && g < 100u && b < 100u;
}

/** @brief 扫描矩形区域的深色像素（首/末 x 与计数；文本行取证用）。 */
static int xtw_darkRect(const XImage* img, int x0, int x1, int y0, int y1,
                        int* outFirst, int* outLast)
{
    int x;
    int y;
    int count = 0;
    int first = -1;
    int last = -1;
    if (outFirst) *outFirst = -1;
    if (outLast) *outLast = -1;
    if (!img) return 0;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > XImage_width(img)) x1 = XImage_width(img);
    if (y1 > XImage_height(img)) y1 = XImage_height(img);
    for (y = y0; y < y1; ++y) {
        for (x = x0; x < x1; ++x) {
            if (!xtw_isDark(XImage_pixel(img, x, y))) continue;
            if (first < 0) first = x;
            if (x > last) last = x;
            ++count;
        }
    }
    if (outFirst) *outFirst = first;
    if (outLast) *outLast = last;
    return count;
}

/** @brief 统计矩形区域内**精确等于** color 的像素数（[L4910] 分隔线
 *         0xFFDDDDDD / 展开器 0xFF888888 的在场/归零取证）。 */
static int xtw_countColorRect(const XImage* img, uint32_t color,
                              int x0, int x1, int y0, int y1)
{
    int x;
    int y;
    int n = 0;
    if (!img) return 0;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > XImage_width(img)) x1 = XImage_width(img);
    if (y1 > XImage_height(img)) y1 = XImage_height(img);
    for (y = y0; y < y1; ++y) {
        for (x = x0; x < x1; ++x) {
            if (XImage_pixel(img, x, y) == color) ++n;
        }
    }
    return n;
}

/** @brief 取单像素（越界回 -1；[L4910] 行带填充判据用）。 */
static int32_t xtw_pixelAt(const XImage* img, int x, int y)
{
    if (!img || x < 0 || y < 0 || x >= XImage_width(img) ||
        y >= XImage_height(img))
        return -1;
    return (int32_t)XImage_pixel(img, x, y);
}

/** @brief 扫描一行内「偏红」像素数（焦点框角色取证：WindowText=红）。 */
static int xtw_countRed(const XImage* img, int y, int x0, int x1)
{
    int x;
    int n = 0;
    if (!img || y < 0 || y >= XImage_height(img)) return 0;
    if (x0 < 0) x0 = 0;
    if (x1 > XImage_width(img)) x1 = XImage_width(img);
    for (x = x0; x < x1; ++x) {
        uint32_t p = XImage_pixel(img, x, y);
        if (((p >> 16) & 0xFFu) >= 200u && ((p >> 8) & 0xFFu) <= 60u &&
            (p & 0xFFu) <= 60u)
            ++n;
    }
    return n;
}

/** @brief 扫描一行内「偏绿」像素数（ButtonText=绿，不应出现在焦点线）。 */
static int xtw_countGreen(const XImage* img, int y, int x0, int x1)
{
    int x;
    int n = 0;
    if (!img || y < 0 || y >= XImage_height(img)) return 0;
    if (x0 < 0) x0 = 0;
    if (x1 > XImage_width(img)) x1 = XImage_width(img);
    for (x = x0; x < x1; ++x) {
        uint32_t p = XImage_pixel(img, x, y);
        if (((p >> 8) & 0xFFu) >= 200u && ((p >> 16) & 0xFFu) <= 60u &&
            (p & 0xFFu) <= 60u)
            ++n;
    }
    return n;
}

/** @brief 扫描一行内的深色像素跨度（首/末 x 与计数）。 */
static int xtw_darkSpan(const XImage* img, int y, int x0, int x1,
                        int* outFirst, int* outLast)
{
    int x;
    int count = 0;
    int first = -1;
    int last = -1;
    if (outFirst) *outFirst = -1;
    if (outLast) *outLast = -1;
    if (!img || y < 0 || y >= XImage_height(img)) return 0;
    if (x0 < 0) x0 = 0;
    if (x1 > XImage_width(img)) x1 = XImage_width(img);
    for (x = x0; x < x1; ++x) {
        if (xtw_isDark(XImage_pixel(img, x, y))) {
            if (first < 0) first = x;
            last = x;
            ++count;
        }
    }
    if (outFirst) *outFirst = first;
    if (outLast) *outLast = last;
    return count;
}

/* ==================== 信号探针 ==================== */

static int g_twExpandedHits;   /**< itemExpanded 命中次数。 */
static int g_twCollapsedHits;  /**< itemCollapsed 命中次数。 */
static int g_twExpandedRow;    /**< 最近一次 itemExpanded 行号。 */
static int g_twCurrentHits;    /**< currentItemChanged 命中次数。 */
/* P0-30 写入面（模型 dataChanged→条目文本回写桥）探针。 */
static int g_twItemChangedHits;      /**< itemChanged(row) 命中次数。 */
static int g_twItemChangedRow;       /**< 最近一次 itemChanged 行号。 */
static int g_twModelDataChangedHits; /**< 桥模型 dataChanged 命中次数。 */
static int g_twModelDataRow;         /**< 最近一次 dataChanged 左上角行。 */
static int g_twModelDataCol;         /**< 最近一次 dataChanged 左上角列。 */

/** @brief itemExpanded(row) 槽。 */
static void xqTw_itemExpandedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_twExpandedHits;
    if (args) {
        XVarList_args_1(args, int, row);
        g_twExpandedRow = row;
    }
}

/** @brief itemCollapsed(row) 槽。 */
static void xqTw_itemCollapsedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_twCollapsedHits;
    (void)args;
}

/** @brief currentItemChanged(current,previous) 槽。 */
static void xqTw_currentItemSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_twCurrentHits;
}

/** @brief itemChanged(row) 槽：记录次数与行号。 */
static void xqTw_itemChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_twItemChangedHits;
    if (args) {
        XVarList_args_1(args, int, row);
        g_twItemChangedRow = row;
    }
}

/** @brief 桥模型 dataChanged(左上row,col,右下row,col,roles) 槽：
 *         只取前两参（左上），与生产桥 xtw_modelDataChangedSlot 同口径。 */
static void xqTw_modelDataChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_twModelDataChangedHits;
    if (args) {
        XVarList_args_2(args, int, row, int, col);
        g_twModelDataRow = row;
        g_twModelDataCol = col;
    }
}

/* ==================== 用例 ==================== */

/** @brief 缺省值矩阵与表头/根条目（Qt 6.8.0 实测）。 */
XQ_TEST(XTreeWidget, defaults)
{
    XTreeWidget* tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            NULL, 0);
    XQ_REQUIRE(tw != NULL);

    XQ_EQ_I64(XTreeWidget_columnCount(tw), 1);
    XQ_EQ_I64(XTreeWidget_topLevelItemCount(tw), 0);
    XQ_EQ_I64(XTreeWidget_currentItem(tw), -1);
    XQ_EQ_I64(XTreeWidget_currentColumn(tw), -1); /* Qt 实测：无当前条目 -1。 */
    XQ_EQ_I64(XTreeWidget_sortColumn(tw), 0);     /* Qt 缺省 0（qtreewidget.h:266）。 */
    XQ_CHECK_PTR(XTreeWidget_headerItem(tw));
    XQ_CHECK_PTR(XTreeWidget_invisibleRootItem(tw));
    XQ_EQ_STR(XTreeWidget_headerLabel(tw, 0), "");
    /* 表头即条目：列 0 标签取 headerItem()->text(0)（非子条目）。 */
    XQ_EQ_STR(XTreeWidgetItem_textAt_2(XTreeWidget_headerItem(tw), 0), "");
    XQ_EQ_I64(XTreeWidgetItem_columnCount(XTreeWidget_headerItem(tw)), 1);

    /* 不可见根条目与顶层存储同源（对标 invisibleRootItem 的 child(i) ==
       topLevelItem(i)）；对其 addChild 即成为顶层条目。 */
    {
        XTreeWidgetItem* viaRoot = XTreeWidgetItem_create_2("根挂载", NULL);
        XQ_REQUIRE(viaRoot != NULL);
        XQ_CHECK(XTreeWidgetItem_addChild(
            XTreeWidget_invisibleRootItem(tw), viaRoot));
        XQ_EQ_I64(XTreeWidget_topLevelItemCount(tw), 1);
        XQ_CHECK(XTreeWidget_invisibleRootItem(tw)->childCount == 1);
        XQ_CHECK(XTreeWidget_invisibleRootItem(tw)->children[0] == viaRoot);
    }

    XClassDelete((XClass*)tw);
}

/** @brief 条目族：文本/列/子条目/勾选与当前行/当前列。 */
XQ_TEST(XTreeWidget, itemsAndCurrent)
{
    XTreeWidget* tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            NULL, 0);
    XTreeWidgetItem* top;
    XTreeWidgetItem* child;
    XQ_REQUIRE(tw != NULL);

    XWidget_resize((XWidget*)tw, 160, 120);
    top = XTreeWidgetItem_create_2("Alpha", NULL);
    child = XTreeWidgetItem_create_2("beta", NULL);
    XQ_REQUIRE(top != NULL && child != NULL);
    XQ_CHECK(XTreeWidgetItem_addChild(top, child));
    XQ_CHECK(XTreeWidget_addTopLevelItem(tw, top));
    XQ_EQ_I64(XTreeWidget_topLevelItemCount(tw), 1);
    XQ_CHECK(XTreeWidget_topLevelItem(tw, 0) == top);
    XQ_CHECK(XTreeWidget_topLevelItem(tw, 9) == NULL);
    XQ_CHECK(XTreeWidget_itemFromIndex(tw, 0) == top);
    XQ_EQ_I64(XTreeWidget_indexFromItem(tw, top), 0);
    XQ_EQ_I64(XTreeWidget_indexFromItem(tw, child), -1); /* 子条目不参与平铺行映射。 */

    /* 文本：列 0 主文本 + 列 1+ 逐列文本（QTreeWidgetItem::text(column)）。 */
    XQ_EQ_STR(XTreeWidgetItem_text_2(top), "Alpha");
    XQ_EQ_I64(XTreeWidgetItem_columnCount(top), 1);
    XTreeWidgetItem_setTextAt_2(top, 1, "第二列");
    XQ_EQ_STR(XTreeWidgetItem_textAt_2(top, 1), "第二列");
    XQ_EQ_I64(XTreeWidgetItem_columnCount(top), 2);
    /* 未写入列/负列：**UTF-8 访问返回空串**（Qt text(column) 返回空
       QString）；需要区分「无值」时用 XTreeWidgetItem_textAt 的 NULL
       （等价 Qt null QString）。旧断言锁的 NULL 已按 Qt 收敛（gap 150）。 */
    XQ_EQ_STR(XTreeWidgetItem_textAt_2(top, 9), "");
    XQ_EQ_STR(XTreeWidgetItem_textAt_2(top, -1), "");
    XQ_CHECK(XTreeWidgetItem_textAt(top, 9) == NULL);
    XQ_CHECK(XTreeWidgetItem_textAt(top, -1) == NULL);

    /* 子条目：childCount/child/indexOfChild（QTreeWidgetItem 同名 API）。 */
    XQ_EQ_I64(XTreeWidgetItem_childCount(top), 1);
    XQ_CHECK(XTreeWidgetItem_child(top, 0) == child);
    XQ_EQ_I64(XTreeWidgetItem_indexOfChild(top, child), 0);
    XQ_EQ_I64(XTreeWidgetItem_indexOfChild(top, child), 0);
    {
        XTreeWidgetItem* other = XTreeWidgetItem_create_2("别人", NULL);
        XQ_REQUIRE(other != NULL);
        XQ_EQ_I64(XTreeWidgetItem_indexOfChild(top, other), -1);
        XTreeWidgetItem_delete(other);
    }

    /* 勾选态（列 0 指示器承载）。 */
    XQ_EQ_I64(XTreeWidgetItem_checkState(top), XItemCheckState_Unchecked);
    XTreeWidgetItem_setCheckState(top, XItemCheckState_Checked);
    XQ_EQ_I64(XTreeWidgetItem_checkState(top), XItemCheckState_Checked);
    XTreeWidgetItem_setCheckState(top, 99); /* 越界钳为未选中。 */
    XQ_EQ_I64(XTreeWidgetItem_checkState(top), XItemCheckState_Unchecked);

    /* 当前行/当前列：setCurrentItem 写第 0 列（Qt 实测 currentColumn()==0）。 */
    g_twCurrentHits = 0;
    XObject_connect((XObject*)tw, XSignal(XTreeWidget_currentItemChanged_signal),
                      (XObject*)tw, xqTw_currentItemSlot,
                      XConnectionType_Direct);
    XTreeWidget_setCurrentItem(tw, 0);
    XQ_EQ_I64(XTreeWidget_currentItem(tw), 0);
    XQ_EQ_I64(XTreeWidget_currentColumn(tw), 0);
    XQ_EQ_I64(g_twCurrentHits, 1);

    /* clear：条目与当前项一起复位（Qt 实测 clear 后 currentColumn 回 -1）。 */
    XTreeWidget_clear(tw);
    XQ_EQ_I64(XTreeWidget_topLevelItemCount(tw), 0);
    XQ_EQ_I64(XTreeWidget_currentItem(tw), -1);
    XQ_EQ_I64(XTreeWidget_currentColumn(tw), -1);

    XClassDelete((XClass*)tw);
}

/** @brief 展开/折叠：叶子行同样置位（Qt 6.8.0 实测③）+ 几何口径。 */
XQ_TEST(XTreeWidget, expandCollapseAndGeometry)
{
    XTreeWidget* tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            NULL, 0);
    XTreeWidgetItem* top;
    XTreeWidgetItem* leaf;
    XRect r;
    XQ_REQUIRE(tw != NULL);

    XWidget_resize((XWidget*)tw, 160, 120);
    top = XTreeWidgetItem_create_2("top", NULL);
    leaf = XTreeWidgetItem_create_2("leaf", NULL);
    XQ_REQUIRE(top != NULL && leaf != NULL);
    XQ_CHECK(XTreeWidgetItem_addChild(top, leaf)); /* top 有 1 个子条目。 */
    XQ_CHECK(XTreeWidget_addTopLevelItem(tw, top));

    XObject_connect((XObject*)tw, XSignal(XTreeWidget_itemExpanded_signal),
                      (XObject*)tw, xqTw_itemExpandedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)tw, XSignal(XTreeWidget_itemCollapsed_signal),
                      (XObject*)tw, xqTw_itemCollapsedSlot,
                      XConnectionType_Direct);
    g_twExpandedHits = 0;
    g_twCollapsedHits = 0;
    g_twExpandedRow = -1;

    /* **项目有意偏差（保留）**：本库新插入的顶层行缺省展开，Qt 缺省折叠
       （QTreeWidgetItem::isExpanded() 实测 false）。依据：演示页的行带几何/
       命中用例按「新行默认展开」锁定（Test/XGuiDemo/xgui_demo_apitest_views.c
       "展开便捷族（…；新行默认展开）" 段与 visualItemRect y 值断言 48/96），
       且 XTreeWidget.c 的挂载入口注释同此口径；改成折叠会整体改变这些页面
       的行带布局。已计入 intentional（gap 144）。 */
    XTreeWidget_collapseItem(tw, 0);
    XQ_EQ_I64(g_twCollapsedHits, 1);
    XTreeWidget_expandItem(tw, 0);
    XQ_EQ_I64(g_twExpandedHits, 1);
    XQ_EQ_I64(g_twExpandedRow, 0);
    XTreeWidget_expandItem(tw, 0); /* 幂等：已展开不重发。 */
    XQ_EQ_I64(g_twExpandedHits, 1);

    /* 叶子行（无子条目）同样可置位：Qt 6.8.0 实测 expandItem(叶子) 后
       QTreeWidgetItem::isExpanded()==true。本库以「先折叠再展开」观测状态
       迁移（新行缺省展开）。 */
    {
        XTreeWidgetItem* solo = XTreeWidgetItem_create_2("solo", NULL);
        XQ_REQUIRE(solo != NULL);
        XQ_CHECK(XTreeWidget_addTopLevelItem(tw, solo));
    }
    g_twExpandedHits = 0;
    g_twCollapsedHits = 0;
    XTreeWidget_collapseItem(tw, 1);   /* 叶子行折叠：置位并发射。 */
    XQ_EQ_I64(g_twCollapsedHits, 1);
    XTreeWidget_expandItem(tw, 1);     /* 叶子行展开：置位并发射。 */
    XQ_EQ_I64(g_twExpandedHits, 1);
    XQ_EQ_I64(g_twExpandedRow, 1);
    /* 越界行安全。 */
    XTreeWidget_expandItem(tw, 9);
    XQ_EQ_I64(g_twExpandedHits, 1);

    /* 几何：visualItemRect 为**内容坐标**（行 0 y=0，表头带另计）；itemAt
       按控件局部坐标（先扣 20px 表头带）。top 展开时其子树占 2 行 ⇒ 行 1
       的 y=48。 */
    r = XTreeWidget_visualItemRect(tw, 0);
    XQ_CHECK(r.x == 0 && r.y == 0 && r.height == 24 && r.width == 160);
    r = XTreeWidget_visualItemRect(tw, 1);
    XQ_EQ_I64(r.y, 48);
    XQ_CHECK(XTreeWidget_itemAt(tw, 40, 20 + 12) == 0);
    XQ_CHECK(XTreeWidget_itemAt(tw, 40, 20 + 60) == 1);
    XQ_CHECK(XTreeWidget_itemAt(tw, -1, 20 + 12) == -1);
    XQ_CHECK(XTreeWidget_itemAt(tw, 40, 5) == -1); /* 表头带内不命中行。 */
    /* 折叠 top 后子树不占位：行 1 y=24。 */
    XTreeWidget_collapseItem(tw, 0);
    r = XTreeWidget_visualItemRect(tw, 1);
    XQ_EQ_I64(r.y, 24);

    XClassDelete((XClass*)tw);
}

/** @brief 持久编辑器、表头文本族、排序与父子所有权。 */
XQ_TEST(XTreeWidget, persistentEditorsHeaderSortAndOwnership)
{
    XWidget* host = XWidget_create(NULL, 0);
    XTreeWidget* tw;
    XTreeWidgetItem* header;
    XQ_REQUIRE(host != NULL);

    tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, host, 0);
    XQ_REQUIRE(tw != NULL);
    XQ_CHECK(XWidget_parentWidget((XWidget*)tw) == host);
    XQ_CHECK(XWidget_isAncestorOf(host, (XWidget*)tw));

    XTreeWidget_addTopLevelItems(tw, (const char* const[]){ "b", "a", NULL },
                                 2);
    XQ_EQ_I64(XTreeWidget_topLevelItemCount(tw), 2);

    /* 持久编辑器三件套（对标 QTreeWidget(item, column) 形态）。 */
    XQ_CHECK(!XTreeWidget_isPersistentEditorOpen(tw, 0, 0));
    XTreeWidget_openPersistentEditor(tw, 0, 0);
    XQ_CHECK(XTreeWidget_isPersistentEditorOpen(tw, 0, 0));
    XQ_CHECK(!XTreeWidget_isPersistentEditorOpen(tw, 0, 1));
    XTreeWidget_closePersistentEditor(tw, 0, 0);
    XQ_CHECK(!XTreeWidget_isPersistentEditorOpen(tw, 0, 0));
    XTreeWidget_openPersistentEditor(tw, 9, 0); /* 越界安全。 */
    XQ_CHECK(!XTreeWidget_isPersistentEditorOpen(tw, 9, 0));

    /* 排序：列 0 升/降 + sortColumn 记录排序列。 */
    XTreeWidget_sortItems(tw, 0, 0);
    XQ_EQ_STR(XTreeWidgetItem_text_2(XTreeWidget_topLevelItem(tw, 0)), "a");
    XQ_EQ_I64(XTreeWidget_sortColumn(tw), 0);
    XTreeWidget_sortItems(tw, 0, 1);
    XQ_EQ_STR(XTreeWidgetItem_text_2(XTreeWidget_topLevelItem(tw, 0)), "b");
    XQ_EQ_I64(XTreeWidget_sortColumn(tw), 0);

    /* 表头文本族：批量/单条/读取 + 表头条目（gap 142 已按 Qt 收敛）。
       Qt 语义：headerItem()->text(column) 就是各列标签，列 0 是条目自身
       文本（qtreewidget.h:252）；不是子条目。setHeaderLabels 不足列数时
       增长 columnCount（qtreewidget.cpp:2818-2826）。 */
    XQ_EQ_I64(XTreeWidget_columnCount(tw), 1); /* 默认 1 列。 */
    XTreeWidget_setHeaderLabels(tw, (const char* const[]){ "列一", "列二", NULL },
                                2);
    XQ_EQ_I64(XTreeWidget_columnCount(tw), 2); /* 列数随标签增长。 */
    XQ_EQ_STR(XTreeWidget_headerLabel(tw, 0), "列一");
    XQ_EQ_STR(XTreeWidget_headerLabel(tw, 1), "列二");
    XQ_EQ_STR(XTreeWidget_headerLabel(tw, 9), ""); /* 越界安全。 */
    XTreeWidget_setHeaderLabel(tw, "唯一");
    XQ_EQ_STR(XTreeWidget_headerLabel(tw, 0), "唯一");
    {
        XTreeWidgetItem* hi = XTreeWidget_headerItem(tw);
        XQ_REQUIRE(hi != NULL);
        /* 列文本在条目**自身**（子条目数为 0）。 */
        XQ_EQ_STR(XTreeWidgetItem_textAt_2(hi, 0), "唯一");
        XQ_EQ_STR(XTreeWidgetItem_textAt_2(hi, 1), "列二");
        XQ_EQ_I64(XTreeWidgetItem_childCount(hi), 0);
    }
    /* setHeaderItem：控件接管所有权；条目**自身逐列文本**成为各列表头，
       列数按条目列数同步（Qt setHeaderItem，qtreewidget.cpp:2788-2807）。 */
    header = XTreeWidgetItem_create_2(NULL, NULL);
    XQ_REQUIRE(header != NULL);
    XTreeWidgetItem_setTextAt_2(header, 0, "表头0");
    XTreeWidgetItem_setTextAt_2(header, 1, "表头1");
    XTreeWidget_setHeaderItem(tw, header);
    XQ_CHECK(XTreeWidget_headerItem(tw) == header);
    XQ_EQ_STR(XTreeWidget_headerLabel(tw, 0), "表头0");
    XQ_EQ_STR(XTreeWidget_headerLabel(tw, 1), "表头1");
    XQ_EQ_I64(XTreeWidget_columnCount(tw), 2);

    /* setColumnCount(0) 合法（Qt qtreewidget.cpp:2637 只拒负值）。 */
    XTreeWidget_setColumnCount(tw, 0);
    XQ_EQ_I64(XTreeWidget_columnCount(tw), 0);
    XQ_EQ_STR(XTreeWidget_headerLabel(tw, 0), "");
    XTreeWidget_setColumnCount(tw, 2); /* 还原，后续列相关调用可用。 */
    XQ_EQ_I64(XTreeWidget_columnCount(tw), 2);
    /* 负列数仍被拒。 */
    XTreeWidget_setColumnCount(tw, -1);
    XQ_EQ_I64(XTreeWidget_columnCount(tw), 2);

    /* setCurrentItem_2：显式列与选择命令（gap 147）。 */
    {
        XItemSelectionModel* sm = XAbstractItemView_selectionModel(
            &tw->m_base.m_base);
        XQ_REQUIRE(sm != NULL);
        XTreeWidget_setCurrentItem_2(tw, 1, 1,
                                     XItemSelectionModelSelectionFlag_ClearAndSelect);
        XQ_EQ_I64(XTreeWidget_currentItem(tw), 1);
        XQ_EQ_I64(XTreeWidget_currentColumn(tw), 1);
        XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 1));
        XTreeWidget_setCurrentItem_2(tw, 0, 0,
                                     XItemSelectionModelSelectionFlag_NoUpdate);
        XQ_EQ_I64(XTreeWidget_currentColumn(tw), 0);
        /* NoUpdate 不动选区（行 1 列 1 仍选中）。 */
        XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 1));
        XTreeWidget_setCurrentItem(tw, 0);
    }

    /* 查找/反查。 */
    XQ_EQ_I64(XTreeWidget_indexOfTopLevelItem(tw, "b"), 0);
    XQ_EQ_I64(XTreeWidget_indexOfTopLevelItem(tw, "无此"), -1);
    XQ_EQ_I64(XTreeWidget_itemAbove(tw, 1), 0);
    XQ_EQ_I64(XTreeWidget_itemAbove(tw, 0), -1);
    XQ_EQ_I64(XTreeWidget_itemBelow(tw, 0), 1);
    XQ_EQ_I64(XTreeWidget_itemBelow(tw, 1), -1);

    /* 取出顶层条目：所有权归还调用方（其后条目释放由调用方负责）。 */
    {
        XTreeWidgetItem* taken = XTreeWidget_takeTopLevelItem(tw, 0);
        XQ_REQUIRE(taken != NULL);
        XQ_EQ_I64(XTreeWidget_topLevelItemCount(tw), 1);
        XTreeWidgetItem_delete(taken);
    }

    /* 子控件随 host 析构，漏删即判 [LEAK]。 */
    XClassDelete((XClass*)host);
}

/* ==================== editItem 编辑闭环（P0-30） ==================== */

/** @brief editItem 转发编辑闭环（此前为空操作桩）。
 *
 *  [P0-30 2026-11-12] 头注「本控件尚无编辑器/委托机制」已过期：编辑闭环
 *  建于 XAbstractItemView_edit，姊妹便利类都已接上（XListWidget_editItem /
 *  XTableWidget_editItem）。本用例锁：缺省门禁不开 → 打开视图总闸后经
 *  editItem 真开编辑器 → 越界行列不开新会话 → reset 收口。 */
XQ_TEST(XTreeWidget, editItemOpensEditor)
{
    XTreeWidget* tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL,
                                            0);
    XTreeWidgetItem* item;
    XQ_REQUIRE(tw != NULL);

    /* 视口要有宽高：编辑器几何取 visualRect，列宽自动铺满需要正视口宽。 */
    XWidget_resize((XWidget*)tw, 240, 200);
    XTreeWidget_setColumnCount(tw, 1);
    item = XTreeWidgetItem_create_2("alpha", NULL);
    XQ_REQUIRE(item != NULL);
    XQ_CHECK(XTreeWidget_addTopLevelItem(tw, item));
    XQ_EQ_I64(XTreeWidget_topLevelItemCount(tw), 1);

    /* 缺省不可编辑：itemsEditable=false 且桥模型 flags 无 ItemIsEditable
     * （对齐 Qt 只读模型上 edit 不开编辑器）。 */
    XQ_CHECK(!XAbstractItemView_itemsEditable(&tw->m_base.m_base));
    XTreeWidget_editItem(tw, 0, 0);
    XQ_CHECK(!XAbstractItemView_isEditing(&tw->m_base.m_base));

    /* 打开视图总闸 ⇒ editItem 真开编辑器（P0-30 的可见效果）。 */
    XAbstractItemView_setItemsEditable(&tw->m_base.m_base, true);
    XTreeWidget_editItem(tw, 0, 0);
    XQ_CHECK(XAbstractItemView_isEditing(&tw->m_base.m_base));

    /* 越界行/列：早退，不再开新会话（原会话仍在）。 */
    XTreeWidget_editItem(tw, 9, 0);
    XQ_CHECK(XAbstractItemView_isEditing(&tw->m_base.m_base));
    XTreeWidget_editItem(tw, 0, 9);
    XQ_CHECK(XAbstractItemView_isEditing(&tw->m_base.m_base));

    /* 复位收敛活动编辑器（放弃分支，不写模型）。 */
    XAbstractItemView_reset(&tw->m_base.m_base);
    XQ_CHECK(!XAbstractItemView_isEditing(&tw->m_base.m_base));

    XClassDelete((XClass*)tw);
}

/* ==================== 模型 dataChanged→条目文本回写桥（P0-30 写入面） ========== */

/** @brief 模型 setData 回写条目文本 + 条目自身 setText/setTextAt 回写模型
 *         且不回环。
 *
 *  生产实现：XTreeWidget.c:392-457 的 xtw_modelDataChangedSlot（构造期
 *  于 :1040-1044 把桥模型的 dataChanged 直连到该槽）。Qt 6.8.3 依据：
 *  qtreewidget.cpp:2597-2600 构造期把 model() 的 dataChanged 连到
 *  QTreeWidgetPrivate::emitItemChanged，后者（:2339-2345）发射
 *  itemChanged；表格同形先例 qtablewidget.cpp:1631-1632。本桥在此之上
 *  补齐「条目才是本控件显示事实源」的回写面（Qt 的 QTreeModel 与条目
 *  本就同源，无需回写；本库便利类自持条目，故需显式同步）。
 *
 *  锁四条：
 *  ① 模型某格 setData ⇒ 对应 QTreeWidgetItem 文本同步（列 0 走 setText、
 *     列 1+ 走 extraTexts 直写，且发射 itemChanged(row)）；
 *  ② 条目自身 setter（setText 列 0 与 setTextAt_2 列 1+，2026-11-14 起
 *     两向对称）会回写模型再发 dataChanged 重入本槽 ⇒ 条目文本与模型已
 *     同值 ⇒ 同值早退收口，itemChanged 不叠加（防回环）；
 *     另对「模型同值再写」也锁一次同值早退；
 *  ③ 用例创建的树/条目/探针连接随 XClassDelete(tw) 全数回收，满足运行器
 *     零泄漏门（条目随控件析构，桥模型与信号槽在 deinit 内释放）。 */
XQ_TEST(XTreeWidget, modelDataChangedWritesBackToItem)
{
    XTreeWidget* tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL,
                                            0);
    XTreeWidgetItem* item;
    XAbstractItemModel* model;
    XQ_REQUIRE(tw != NULL);

    XTreeWidget_setColumnCount(tw, 2); /* 列 0 + 列 1 两条回写路径都要覆盖。 */
    item = XTreeWidgetItem_create_2("Alpha", NULL);
    XQ_REQUIRE(item != NULL);
    XQ_CHECK(XTreeWidget_addTopLevelItem(tw, item));
    XQ_EQ_I64(XTreeWidget_topLevelItemCount(tw), 1);

    /* 取桥模型：init 处 create + setModel 的同一对象（借用，不释放）。 */
    model = XAbstractItemView_model(&tw->m_base.m_base);
    XQ_REQUIRE(model != NULL);
    XQ_CHECK(model == tw->m_bridgeModel);

    /* 探针挂接：itemChanged 与桥模型 dataChanged 直连（同步派发，计数
       在 setData 返回时即可读）。生产代码没有内部 itemChanged 连接，
       故计数只来自文本 setter / 桥这两处显式发射点。连接由 sender 的
       m_signalSlot 持有，随 XClassDelete(tw) 析构一并回收。 */
    XObject_connect((XObject*)tw, XSignal(XTreeWidget_itemChanged_signal),
                      (XObject*)tw, xqTw_itemChangedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)model,
                      XSignal(XAbstractItemModel_dataChanged_signal),
                      (XObject*)tw, xqTw_modelDataChangedSlot,
                      XConnectionType_Direct);
    g_twItemChangedHits = 0;
    g_twItemChangedRow = -1;
    g_twModelDataChangedHits = 0;
    g_twModelDataRow = -1;
    g_twModelDataCol = -1;

    /* ---- ① 模型列 0 写入：条目文本同步回写 ---- */
    XQ_CHECK(XAbstractItemModel_setData_2(model, 0, 0, "Beta"));
    XQ_EQ_STR(XTreeWidgetItem_text_2(item), "Beta");       /* 条目文本已回写。 */
    XQ_EQ_STR(XAbstractItemModel_data_2(model, 0, 0), "Beta"); /* 模型仍为写入值。 */
    XQ_EQ_I64(g_twModelDataChangedHits, 1);               /* 左上 (0,0)。 */
    XQ_EQ_I64(g_twModelDataRow, 0);
    XQ_EQ_I64(g_twModelDataCol, 0);
    XQ_EQ_I64(g_twItemChangedHits, 1);                    /* 桥发射一次 itemChanged。 */
    XQ_EQ_I64(g_twItemChangedRow, 0);

    /* ---- ① 续：模型列 1 写入走 extraTexts 直写分支 ---- */
    XQ_CHECK(XAbstractItemModel_setData_2(model, 0, 1, "第二列新值"));
    XQ_EQ_STR(XTreeWidgetItem_textAt_2(item, 1), "第二列新值");
    XQ_EQ_STR(XAbstractItemModel_data_2(model, 0, 1), "第二列新值");
    XQ_EQ_I64(g_twModelDataChangedHits, 2);
    XQ_EQ_I64(g_twModelDataRow, 0);
    XQ_EQ_I64(g_twModelDataCol, 1);
    XQ_EQ_I64(g_twItemChangedHits, 2);
    XQ_EQ_I64(g_twItemChangedRow, 0);

    /* ---- ② 条目自身 setText（列 0）：2026-11-14 起与 setTextAt 列 1+
     *      两向对称——先发射 itemChanged（+1），再直写桥模型同格并发出
     *      dataChanged（+1）；dataChanged 重入桥时条目与模型已同值 ⇒
     *      同值早退收口，itemChanged 不叠加（防回环）。 */
    XTreeWidgetItem_setText_2(item, "Gamma");
    XQ_EQ_STR(XTreeWidgetItem_text_2(item), "Gamma");
    XQ_EQ_STR(XAbstractItemModel_data_2(model, 0, 0), "Gamma"); /* 模型已同步。 */
    XQ_EQ_I64(g_twModelDataChangedHits, 3); /* 条目回写模型发一次 dataChanged。 */
    XQ_EQ_I64(g_twModelDataRow, 0);
    XQ_EQ_I64(g_twModelDataCol, 0);
    XQ_EQ_I64(g_twItemChangedHits, 3);      /* 仅 setter 自身一次，无回环。 */

    /* ---- ② 关键：条目列 1+ setTextAt_2 会回写模型（setTextAt:372-375），
     *      dataChanged 重入桥，此时条目文本与模型已同值 ⇒ 同值早退收口
     *      （桥 :446-447），不得再发射 itemChanged、不得改写文本。
     *      （计数自 ② 区顺延：列 0 回写已各 +1。） */
    XTreeWidgetItem_setTextAt_2(item, 1, "来自条目");
    XQ_EQ_STR(XTreeWidgetItem_textAt_2(item, 1), "来自条目");
    XQ_EQ_STR(XAbstractItemModel_data_2(model, 0, 1), "来自条目"); /* 模型同步。 */
    XQ_EQ_I64(g_twModelDataChangedHits, 4); /* 回写模型发出一次 dataChanged。 */
    XQ_EQ_I64(g_twModelDataRow, 0);
    XQ_EQ_I64(g_twModelDataCol, 1);
    XQ_EQ_I64(g_twItemChangedHits, 4);      /* 仅 setTextAt 自身一次 ⇒ 桥未重发。 */

    /* 模型写入的文本与条目当前文本同值（均为 Gamma）：桥 :430-431 逐字
       比较 item->text 与 model data，相等即同值早退 ⇒ 不重发 itemChanged、
       不重复回写。（② 区 setText 列 0 已把条目与模型同时写成 Gamma，
       此处再让模型写入同值，确定性命中早退。） */
    XQ_CHECK(XAbstractItemModel_setData_2(model, 0, 0, "Gamma"));
    XQ_EQ_STR(XTreeWidgetItem_text_2(item), "Gamma");
    XQ_EQ_I64(g_twModelDataChangedHits, 5);
    XQ_EQ_I64(g_twItemChangedHits, 4);      /* 早退，计数不增。 */

    /* 越界行写入模型：XAbstractItemModel.c:475-477 的 setData 经
       xaim_cellSlot（:47-55）取不到槽即返回 false、不发 dataChanged；
       桥自然也不回写/不发射。 */
    XQ_CHECK(!XAbstractItemModel_setData_2(model, 9, 0, "越界"));
    XQ_EQ_I64(g_twModelDataChangedHits, 5); /* 无信号，计数不变。 */
    XQ_EQ_I64(g_twItemChangedHits, 4);      /* 桥未被触发。 */
    XQ_EQ_STR(XTreeWidgetItem_text_2(item), "Gamma"); /* 文本未被越界写入污染。 */

    /* 条目/树全数回收：条目随控件 deinit 释放（:1089-1091），桥模型与
       信号槽一并析构（:1100-1141），满足零泄漏门。 */
    XClassDelete((XClass*)tw);
}

/* ==================== B19：派生宿主消费 wordWrap / allColumnsShowFocus ====
 * 对齐依据（Qt 6.8.3 源 + 本机 Qt 6.8.0 offscreen 探针，与 B18 裸
 * XTreeView 用例同一份）：
 * - `QTreeView::setWordWrap`（qtreeview.cpp:924-937）置 wrapItemText，
 *   `QAbstractItemView::initViewItemOption`（qabstractitemview.cpp:3926-
 *   3927）给委托 option 置 WrapText（qitemdelegate.cpp:609-651 按列宽
 *   QTextLayout 断行）；Qt 本尊只换行不增高行（qtreeview.cpp:912-923
 *   文档 "the cell will not be expanded to fit all text"；indexRowSizeHint
 *   :3022 起换行 TODO :3057-3060）。本框架按任务书口径补齐行高自适应，
 *   属登记超集；uniformRowHeights=true 时全部行走**首项**测高
 *   （Qt defaultItemHeight，:3583-3589/:3462-3466）。
 * - `QTreeView::setAllColumnsShowFocus`（:896-903）+ drawRow
 *   （:1713-1726/1855-1876）：持焦且 current 落在可见列时整行画
 *   PE_FrameFocusRect；false 时 current 格经 State_HasFocus 由委托画
 *   单格框（探针 false 仅当前格 x=100..199、true x=0..297/视口 298）。
 * - 派生宿主与裸视图**同场景行高一致**的取证口径：两者同视口宽/列宽/
 *   文本/字体，且 indentation 置 0（本控件顶层文本左缘 = 12，不叠加
 *   indentation；裸视图树列文本左缘 = indentation+12 ⇒ 0 时同为 12，
 *   换行可用宽逐像素相同）。 */

/** @brief wordWrap=true：XTreeWidget 长文本行高增长 + 像素多行 +
 *         行 y/itemAt/滚动范围同源 + 与裸 XTreeView 同场景行高一致 +
 *         uniformRowHeights 取首项高 + 关回 wrap 恢复单行。
 *
 *  [B19 2026-11-20] 本用例锁派生宿主消费面（B18 只锁裸视图）；行高
 *  与裸视图对比时把表头 20px 原点上差异显式扣除（XTreeWidget 的
 *  visualItemRect 是内容坐标，XTreeView 的 visualRect 含表头带）。 */
XQ_TEST(XTreeWidget, wordWrapGrowsRowAndMatchesBareTree)
{
    XTreeWidget* tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            NULL, 0);
    XTreeView* tv = NULL;
    XAbstractItemModel* model = NULL;
    XImage* shot;
    XScrollBar* vbar;
    XWidget* viewport;
    int hSingle;
    int hWrap;
    int bands;
    int bareBands;
    uint32_t bg;
    uint32_t bgBare;
    XQ_REQUIRE(tw != NULL);
    XQ_EQ_I64(XTreeWidget_addTopLevelItems(
                  tw, (const char* const[]){ kXtwLongText, "短文本", NULL },
                  2),
              2);
    XWidget_resize((XWidget*)tw, 320, 240);
    /* 顶层文本左缘 = indentation×depth + 12 = 12；置 0 与裸视图
     * （indentation+12）同文本左缘，换行可用宽才逐像素同参。 */
    XTreeView_setIndentation(&tw->m_base, 0);
    XTreeView_setColumnWidth(&tw->m_base, 0, 100);

    /* 缺省 wrap=false：统一行高 24，行 1 紧接行 0。 */
    XQ_CHECK(!XTreeView_wordWrap(&tw->m_base));
    hSingle = XTreeWidget_visualItemRect(tw, 0).height;
    XQ_EQ_I64(hSingle, 24);
    XQ_EQ_I64(XTreeWidget_visualItemRect(tw, 1).y, 24);

    XTreeView_setWordWrap(&tw->m_base, true);
    XQ_CHECK(XTreeView_wordWrap(&tw->m_base));
    hWrap = XTreeWidget_visualItemRect(tw, 0).height;
    XQ_CHECK_MSG(hWrap > hSingle,
                 "wrap=true 时 XTreeWidget 长文本行高应高于单行基线（h=%d/%d）",
                 hWrap, hSingle);
    /* 行 1 起点 = 行 0 有效高（逐行几何同源）；短文本行仍 24。 */
    XQ_EQ_I64(XTreeWidget_visualItemRect(tw, 1).y, hWrap);
    XQ_EQ_I64(XTreeWidget_visualItemRect(tw, 1).height, hSingle);

    /* 像素：换行文本应画出与行高匹配的多行（文本区 x∈[1,99)，
     * 不含行底分隔线）。列宽 100 ⇒ 可用宽 84，长文本实际 4~5 行；
     * 旧实现（单列按整视口 320 画）在此只出 2 行，是本用例的防回归点。 */
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    bg = XImage_pixel(shot, 1, 21);
    bands = xtw_inkBands(shot, 1, 99, 20, 20 + hWrap - 1, bg);
    XQ_CHECK_MSG(bands >= 3,
                 "XTreeWidget wrap=true 长文本应画出 3 行以上（bands=%d, h=%d）",
                 bands, hWrap);
    XClassDelete((XClass*)shot);

    /* itemAt 与逐行几何同源：行 0 末尾仍命中 0，行 1 起点命中 1
     * （控件局部坐标 = 表头 20 + 内容 y）。 */
    XQ_EQ_I64(XTreeWidget_itemAt(tw, 40, 20 + 2), 0);
    XQ_EQ_I64(XTreeWidget_itemAt(tw, 40, 20 + hWrap - 2), 0);
    XQ_EQ_I64(XTreeWidget_itemAt(tw, 40, 20 + hWrap + 2), 1);

    /* [B19 复核②] 基类虚几何同源：编辑器/persistent editor 走的
     * XAbstractItemView::visualRect/indexAt 必须与 XTreeWidget_visualItemRect
     * /itemAt 同一行高（表头 20 + 逐行有效高 − 滚动）。 */
    {
        XRect vr;
        int r = -1;
        int c = -1;
        XQ_CHECK(XAbstractItemView_visualRect_base(&tw->m_base.m_base, 1, 0,
                                                   &vr));
        XQ_EQ_I64(vr.x, 0);
        XQ_EQ_I64(vr.y, 20 + hWrap);
        XQ_EQ_I64(vr.width, 100);
        XQ_EQ_I64(vr.height, hSingle);
        XQ_CHECK(XAbstractItemView_indexAt_base(
            &tw->m_base.m_base, 40, 20 + hWrap + 2, &r, &c));
        XQ_EQ_I64(r, 1);
        XQ_EQ_I64(c, 0);
        r = -1;
        c = -1;
        XQ_CHECK(XAbstractItemView_indexAt_base(
            &tw->m_base.m_base, 40, 20 + hWrap - 2, &r, &c));
        XQ_EQ_I64(r, 0);
        XQ_EQ_I64(c, 0);
    }

    /* 裸 XTreeView 同场景（同视口/列宽/缩进/文本/字体）：行高逐像素
     * 一致，行 1 起点相差的恰是表头 20px 原点差异。 */
    tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    model = XAbstractItemModel_create();
    XQ_REQUIRE(tv != NULL && model != NULL);
    XWidget_resize((XWidget*)tv, 320, 240);
    XAbstractItemModel_setDimension(model, 2, 1);
    XAbstractItemModel_setData_2(model, 0, 0, kXtwLongText);
    XAbstractItemModel_setData_2(model, 1, 0, "短文本");
    XTreeView_setIndentation(tv, 0);
    XAbstractItemView_setModel_base(&tv->m_base, model);
    XTreeView_setColumnWidth(tv, 0, 100);
    XTreeView_setWordWrap(tv, true);
    XQ_EQ_I64(XTreeView_visualRect(tv, 0, 0).height, hWrap);
    XQ_EQ_I64(XTreeView_visualRect(tv, 1, 0).height, hSingle);
    XQ_EQ_I64(XTreeView_visualRect(tv, 1, 0).y - 20,
              XTreeWidget_visualItemRect(tw, 1).y);
    /* 同场景像素行数一致（[B19 复核①] 单列树也按列宽 100 绘制/裁剪，
     * 不再出现「行高按 100 测算、正文按 320 只画 2 行」）。 */
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    bgBare = XImage_pixel(shot, 1, 21);
    bareBands = xtw_inkBands(shot, 1, 99, 20, 20 + hWrap - 1, bgBare);
    XQ_EQ_I64(bands, bareBands);
    XClassDelete((XClass*)shot);

    /* uniformRowHeights=true：全部行走**首项**测高（对标 Qt
     * defaultItemHeight / itemHeight，qtreeview.cpp:3583-3589/:3462-3466；
     * 首项是长文本 ⇒ 统一高 = 首项换行高 hWrap，与裸视图同场景一致）。
     * 改前此处回落 24（旧实现只把 uniform 当状态位）。 */
    XTreeView_setUniformRowHeights(&tw->m_base, true);
    XQ_EQ_I64(XTreeWidget_visualItemRect(tw, 0).height, hWrap);
    XQ_EQ_I64(XTreeWidget_visualItemRect(tw, 1).y, hWrap);
    XTreeView_setUniformRowHeights(&tw->m_base, false);
    XQ_EQ_I64(XTreeWidget_visualItemRect(tw, 0).height, hWrap);

    /* 滚动范围与绘制同源：短视口下内容高 = 表头 20 + 两行有效高，
     * 滚动条最大 = 内容高 − 视口高（XAbstractScrollArea 像素口径）。 */
    XWidget_resize((XWidget*)tw, 320, 80);
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    XClassDelete((XClass*)shot);
    vbar = XAbstractScrollArea_verticalScrollBar(
        (XAbstractScrollArea*)&tw->m_base.m_base);
    viewport = XAbstractScrollArea_viewport(
        (XAbstractScrollArea*)&tw->m_base.m_base);
    XQ_REQUIRE(vbar != NULL && viewport != NULL);
    XQ_EQ_I64(XScrollBar_maximum(vbar),
              20 + hWrap + hSingle - XWidget_height(viewport));

    /* 关回 wrap：行高恢复单行 24（缓存生成号含 wordWrap 位，自动重算）。 */
    XTreeView_setWordWrap(&tw->m_base, false);
    XQ_EQ_I64(XTreeWidget_visualItemRect(tw, 0).height, 24);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
    XClassDelete((XClass*)tw);
}

/** @brief wordWrap：子条目行按自身内容测高，且其高度参与行带 y 累计
 *         （顶层行 band = 本体行 + 子行；下一顶层行的起点随子行高度下移）。
 *
 *  [B19 2026-11-20] 这是「逐可见行（含子条目）」与「两套几何合一」的
 *  关键回归：子条目在裸视图模型里没有行号（本控件自持条目树），命中仍
 *  报顶层行号（既有 apitest 契约），但几何必须按子行真实高度累计。 */
XQ_TEST(XTreeWidget, wordWrapChildRowsUseOwnHeight)
{
    XTreeWidget* tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            NULL, 0);
    XTreeWidgetItem* top;
    XTreeWidgetItem* child;
    XTreeWidgetItem* second;
    XImage* shot;
    int hTop;
    int hChild;
    int bands;
    uint32_t bg;
    XQ_REQUIRE(tw != NULL);
    XWidget_resize((XWidget*)tw, 320, 240);
    XTreeView_setColumnWidth(&tw->m_base, 0, 100);
    top = XTreeWidgetItem_create_2("top", NULL);
    child = XTreeWidgetItem_create_2(kXtwLongText, NULL);
    second = XTreeWidgetItem_create_2("短文本", NULL);
    XQ_REQUIRE(top != NULL && child != NULL && second != NULL);
    XQ_CHECK(XTreeWidgetItem_addChild(top, child));
    XQ_CHECK(XTreeWidget_addTopLevelItem(tw, top));
    XQ_CHECK(XTreeWidget_addTopLevelItem(tw, second));

    XTreeView_setWordWrap(&tw->m_base, true);
    hTop = XTreeWidget_visualItemRect(tw, 0).height;
    XQ_EQ_I64(hTop, 24); /* 顶层本体单行，不因子条目长文本增高。 */
    hChild = XTreeWidget_visualItemRect(tw, 1).y - hTop;
    XQ_CHECK_MSG(hChild > 24,
                 "子条目长文本行应按自身内容增高（hChild=%d）", hChild);
    XQ_EQ_I64(XTreeWidget_visualItemRect(tw, 1).height, 24);

    /* 顶层行号命中覆盖整个 band（本体 + 子行；子行命中仍报顶层行 0）。 */
    XQ_EQ_I64(XTreeWidget_itemAt(tw, 40, 20 + hTop - 2), 0);
    XQ_EQ_I64(XTreeWidget_itemAt(tw, 40, 20 + hTop + 2), 0);
    XQ_EQ_I64(XTreeWidget_itemAt(tw, 40, 20 + hTop + hChild - 2), 0);
    XQ_EQ_I64(XTreeWidget_itemAt(tw, 40, 20 + hTop + hChild + 2), 1);

    /* 像素：子行文本真换行（默认缩进 20 ⇒ 子行文本左缘 32；扫描列 0 带）。 */
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    bg = XImage_pixel(shot, 1, 41);
    bands = xtw_inkBands(shot, 1, 99, 20 + hTop, 20 + hTop + hChild - 1, bg);
    XQ_CHECK_MSG(bands >= 2,
                 "子条目长文本应画出 2 行以上（bands=%d, hChild=%d）",
                 bands, hChild);
    XClassDelete((XClass*)shot);

    XClassDelete((XClass*)tw);
}

/** @brief wordWrap 多列：行高取各可见列换行高的最大者，列 1+ 真换行绘制
 *         （列 0 短文本仍单行、列 1 长文本多行）。
 *
 *  [B19 复核①] 补多列覆盖：宿主测高逐可见列取最大（与裸视图同口径），
 *  绘制也必须逐列走 WrapText——此前只有列 0 有 wrap 用例。 */
XQ_TEST(XTreeWidget, wordWrapMultiColumnUsesWidestCell)
{
    XTreeWidget* tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            NULL, 0);
    XTreeWidgetItem* item;
    XTreeView* tv;
    XAbstractItemModel* model;
    XImage* shot;
    int h;
    int bandsCol1;
    int bandsCol0;
    uint32_t bg;
    XQ_REQUIRE(tw != NULL);
    XWidget_resize((XWidget*)tw, 320, 240);
    XTreeWidget_setColumnCount(tw, 2);
    item = XTreeWidgetItem_create_2("短", NULL);
    XQ_REQUIRE(item != NULL);
    XQ_CHECK(XTreeWidget_addTopLevelItem(tw, item));
    XTreeWidgetItem_setTextAt_2(item, 1, kXtwLongText);
    XTreeView_setColumnWidth(&tw->m_base, 0, 140);
    XTreeView_setColumnWidth(&tw->m_base, 1, 100);
    XTreeView_setWordWrap(&tw->m_base, true);

    h = XTreeWidget_visualItemRect(tw, 0).height;
    XQ_CHECK_MSG(h > 24,
                 "多列 wrap：列 1 长文本应撑高整行（h=%d）", h);

    /* 同场景裸视图（仅模型 1 行 2 列；其测高逐可见列取最大）行高一致。 */
    tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    model = XAbstractItemModel_create();
    XQ_REQUIRE(tv != NULL && model != NULL);
    XWidget_resize((XWidget*)tv, 320, 240);
    XAbstractItemModel_setDimension(model, 1, 2);
    XAbstractItemModel_setData_2(model, 0, 0, "短");
    XAbstractItemModel_setData_2(model, 0, 1, kXtwLongText);
    XAbstractItemView_setModel_base(&tv->m_base, model);
    XTreeView_setColumnWidth(tv, 0, 140);
    XTreeView_setColumnWidth(tv, 1, 100);
    XTreeView_setWordWrap(tv, true);
    XQ_EQ_I64(XTreeView_visualRect(tv, 0, 0).height, h);

    /* 像素：列 0 短文本 1 行；列 1 长文本 ≥3 行（x∈[140,240)，文本 x=144）。 */
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    bg = XImage_pixel(shot, 1, 21);
    bandsCol0 = xtw_inkBands(shot, 1, 139, 20, 20 + h - 1, bg);
    bandsCol1 = xtw_inkBands(shot, 141, 239, 20, 20 + h - 1, bg);
    XQ_EQ_I64(bandsCol0, 1);
    XQ_CHECK_MSG(bandsCol1 >= 3,
                 "多列 wrap：列 1 长文本应画出 3 行以上（bands=%d, h=%d）",
                 bandsCol1, h);
    XClassDelete((XClass*)shot);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
    XClassDelete((XClass*)tw);
}

/** @brief 翻页/滚轮步幅消费 wordWrap 自适应行高（[B19 复核残留]）。
 *
 *  10 行树、首行 wrap 后 124px、视口 120px：
 *  - PageDown 一页只应落到行 1（旧口径 120/24=5 行）；
 *  - 滚轮 1 格 = 当前行起 3 个可见行实际高度和（124+24+24=172），
 *    旧口径 3×24=72。 */
XQ_TEST(XTreeWidget, pageAndWheelStepsUseAdaptiveRowHeights)
{
    XTreeWidget* tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            NULL, 0);
    XScrollBar* vbar;
    int i;
    int hWrap;
    XKeyEvent ke;
    XQ_REQUIRE(tw != NULL);
    XWidget_resize((XWidget*)tw, 320, 120);
    XTreeView_setColumnWidth(&tw->m_base, 0, 100);
    XQ_EQ_I64(XTreeWidget_addTopLevelItems(
                  tw, (const char* const[]){ kXtwLongText, "短", "短", "短",
                                             "短", "短", "短", "短", "短",
                                             "短", NULL },
                  10),
              10);
    XTreeView_setWordWrap(&tw->m_base, true);
    hWrap = XTreeWidget_visualItemRect(tw, 0).height;
    XQ_CHECK(hWrap > 24);
    vbar = XAbstractScrollArea_verticalScrollBar(
        (XAbstractScrollArea*)&tw->m_base.m_base);
    XQ_REQUIRE(vbar != NULL);
    /* 先绘一帧：内容高/滚动范围由 paintEvent 上报。 */
    {
        XImage* shot = XWidget_grab((XWidget*)tw);
        XQ_REQUIRE(shot != NULL);
        XClassDelete((XClass*)shot);
    }
    XTreeWidget_setCurrentItem(tw, 0);
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, XKey_PageDown, 0);
    XObject_event_base((XObject*)tw, (XEvent*)&ke);
    XQ_EQ_I64(XTreeWidget_currentItem(tw), 1); /* 自适应一页 1 行。 */
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, XKey_PageUp, 0);
    XObject_event_base((XObject*)tw, (XEvent*)&ke);
    XQ_EQ_I64(XTreeWidget_currentItem(tw), 0);
#if XWINDOWEVENT_ON
    {
        XWheelEvent we;
        XPoint pos = { 5, 5 };
        XPoint gpos = { 5, 5 };
        XPoint delta = { 0, -120 }; /* 向内容尾部滚 1 格。 */
        XWheelEvent_init(&we, XEVENT_TYPE_WHEEL, &pos, &gpos, &delta,
                         XMouseButton_NoButton, 0);
        XObject_event_base((XObject*)tw, (XEvent*)&we);
        XQ_EQ_I64(XScrollBar_value(vbar), hWrap + 2 * 24);
    }
#endif /* XWINDOWEVENT_ON */

    XClassDelete((XClass*)tw);
}

/** @brief allColumnsShowFocus：XTreeWidget 持焦 + 当前行 ⇒ 焦点框覆盖
 *         整行视口宽；false 路径单格框；当前行切换框随行下移；隐藏当前
 *         所在中间列（裸视图 B18 口径）不画框。
 *
 *  Qt 依据 qtreeview.cpp:1713-1726（currentRowHasFocus 门禁：current 属于
 *  绘制列或落在 [left,right] 外）/1855-1876（PE_FrameFocusRect 覆盖
 *  `QRect(x-offset, y, header->length()-x, height)`）。 */
XQ_TEST(XTreeWidget, allColumnsShowFocusSpansViewport)
{
    XWidget* host = XWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XTreeWidget* tw;
    XTreeWidgetItem* r0;
    XTreeWidgetItem* r1;
    XImage* shot;
    int c;
    int y0;
    int first;
    int last;
    int count;
    XQ_REQUIRE(host != NULL);
    tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, host, 0);
    XQ_REQUIRE(tw != NULL);
    XWidget_resize((XWidget*)tw, 300, 160);
    XTreeWidget_setColumnCount(tw, 3);
    XQ_EQ_I64(XTreeWidget_addTopLevelItems(
                  tw, (const char* const[]){ "cell", "other", NULL }, 2),
              2);
    r0 = XTreeWidget_topLevelItem(tw, 0);
    r1 = XTreeWidget_topLevelItem(tw, 1);
    XQ_REQUIRE(r0 != NULL && r1 != NULL);
    for (c = 0; c < 3; ++c) {
        XTreeWidgetItem_setTextAt_2(r0, c, c == 0 ? "cell" : "other");
        XTreeWidgetItem_setTextAt_2(r1, c, "row1");
        XTreeView_setColumnWidth(&tw->m_base, c, 100);
    }
    y0 = XTreeWidget_visualItemRect(tw, 0).y + 20; /* 表头带 20px。 */
    XQ_EQ_I64(y0, 20);

    /* 当前格取中间列（列 1）：本控件选中高亮只看 (row,0)，行顶线只有
     * 焦点框墨迹，取证不受底色干扰。 */
    XAbstractItemView_setCurrentIndex(&tw->m_base.m_base, 0, 1);
    XWidget_setFocus_2((XWidget*)tw, XFocusReason_Tab);
    XQ_CHECK(XWidget_hasFocus((XWidget*)tw));

    /* 缺省 false：单格焦点框（Qt 委托 CE_ItemViewItem 的
     * SE_ItemViewItemFocusRect = 条目显示矩形；3 列×100 ⇒ x=100..199）。 */
    XQ_CHECK(!XTreeView_allColumnsShowFocus(&tw->m_base));
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    count = xtw_darkSpan(shot, y0, 0, 300, &first, &last);
    XQ_CHECK_MSG(first >= 99 && last <= 200,
                 "false 路径焦点框应只覆盖当前格 x=100..199（first=%d last=%d）",
                 first, last);
    XQ_CHECK_MSG(count >= 20,
                 "false 路径单格焦点框虚线像素过少（count=%d）", count);
    XQ_EQ_I64(xtw_darkSpan(shot, y0, 0, 99, NULL, NULL), 0);
    XQ_EQ_I64(xtw_darkSpan(shot, y0, 200, 300, NULL, NULL), 0);
    XClassDelete((XClass*)shot);

    /* true：焦点框 x=0..299（视口宽），虚线覆盖整行。 */
    XTreeView_setAllColumnsShowFocus(&tw->m_base, true);
    XQ_CHECK(XTreeView_allColumnsShowFocus(&tw->m_base));
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    count = xtw_darkSpan(shot, y0, 0, 300, &first, &last);
    XQ_CHECK_MSG(first <= 1, "整行焦点框应从 x=0 起（first=%d）", first);
    XQ_CHECK_MSG(last >= 296,
                 "整行焦点框应覆盖到视口右缘（last=%d, count=%d）",
                 last, count);
    XQ_CHECK_MSG(count >= 75, "虚线像素数应约为视口宽一半（count=%d）",
                 count);
    XClassDelete((XClass*)shot);

    /* 失焦门禁：无焦点时同一 current 不画任何焦点框（Qt 的
     * `widgetHasFocus` 前置条件，qtreeview.cpp:1714）。 */
    XWidget_clearFocus((XWidget*)tw);
    XQ_CHECK(!XWidget_hasFocus((XWidget*)tw));
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    XQ_EQ_I64(xtw_darkSpan(shot, y0, 0, 300, NULL, NULL), 0);
    XClassDelete((XClass*)shot);
    XWidget_setFocus_2((XWidget*)tw, XFocusReason_Tab);

    /* 当前行切到行 1：焦点框随行下移（行 0 顶线无深色、行 1 顶线整行）。 */
    XAbstractItemView_setCurrentIndex(&tw->m_base.m_base, 1, 1);
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    XQ_EQ_I64(xtw_darkSpan(shot, y0, 0, 300, NULL, NULL), 0);
    count = xtw_darkSpan(shot, y0 + 24, 0, 300, &first, &last);
    XQ_CHECK(first <= 1 && last >= 296 && count >= 75);
    XClassDelete((XClass*)shot);

    /* 隐藏 current 所在的中间列：裸视图 B18 口径为「不在绘制列、也不在
     * [left,right] 之外 ⇒ 不画框」（Qt startAndEndColumns 语义）。
     * 同时锁隐藏列**绘制**：旧实现只让焦点门禁跳过隐藏列，列文本/表头
     * 仍照画，形成「门禁隐藏、画面不隐藏」的两套口径。 */
    XTreeWidgetItem_setTextAt_2(r0, 2, ""); /* 让列 1 隐藏后无邻列文字干扰。 */
    XTreeView_setColumnHidden(&tw->m_base, 1, true);
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    XQ_EQ_I64(xtw_darkSpan(shot, y0 + 24, 0, 300, NULL, NULL), 0);
    /* 隐藏列原来的 x 带 [100,199) 在行 0/行 1 的文本区不得有任何文字
     * （文本字形在基线上方 y0+8..y0+22，逐像素矩形取证）。 */
    XQ_EQ_I64(xtw_darkRect(shot, 100, 199, y0 + 8, y0 + 23, NULL, NULL), 0);
    XQ_EQ_I64(xtw_darkRect(shot, 100, 199, y0 + 24 + 8, y0 + 24 + 23,
                           NULL, NULL),
              0);
    XClassDelete((XClass*)shot);
    /* 列 2 有文字时隐藏列 1 ⇒ 列 2 左移到 x=100（隐藏列不占位）。 */
    XTreeWidgetItem_setTextAt_2(r0, 2, "C");
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    {
        int cf = -1;
        int cl = -1;
        XQ_CHECK(xtw_darkRect(shot, 100, 199, y0 + 8, y0 + 23, &cf, &cl) > 0);
        XQ_CHECK_MSG(cf >= 100 && cf <= 112,
                     "隐藏列 1 后列 2 文本应左移到 x≈104（first=%d）", cf);
    }
    XClassDelete((XClass*)shot);
    XTreeView_setColumnHidden(&tw->m_base, 1, false);

#if XPALETTE_ON
    /* [B19 复核①/⑥] 焦点框取色角色：Qt 6.8 qcommonstyle.cpp:214-232 取
     * palette.windowText()（不是 ButtonText）。自定义调色板
     * WindowText=红 / ButtonText=绿，焦点线必须是红、不得有绿。 */
    {
        XPalette orig = XWidget_palette((XWidget*)tw);
        XPalette pal = XWidget_palette((XWidget*)tw);
        XPalette_setColor(&pal, XPaletteColorGroup_Current,
                          XPaletteColorRole_WindowText,
                          XColor_create_rgb(0xFF, 0x00, 0x00, 0xFF));
        XPalette_setColor(&pal, XPaletteColorGroup_Current,
                          XPaletteColorRole_ButtonText,
                          XColor_create_rgb(0x00, 0xFF, 0x00, 0xFF));
        XWidget_setPalette((XWidget*)tw, &pal);
        shot = XWidget_grab((XWidget*)tw);
        XQ_REQUIRE(shot != NULL);
        XQ_CHECK_MSG(xtw_countRed(shot, y0 + 24, 0, 300) >= 75,
                     "焦点框应取 WindowText=红（red=%d）",
                     xtw_countRed(shot, y0 + 24, 0, 300));
        XQ_EQ_I64(xtw_countGreen(shot, y0 + 24, 0, 300), 0);
        XClassDelete((XClass*)shot);
        XWidget_setPalette((XWidget*)tw, &orig);
    }
#endif /* XPALETTE_ON */

    XClassDelete((XClass*)host);
}

/* ==================== B22 键盘激活（Enter/Return → itemActivated） ============ */

static int g_xtwActHits;   /**< itemActivated 命中次数。 */
static int g_xtwActRow;    /**< 最近一次 itemActivated 的行号。 */
static int g_xtwBaseHits;  /**< 基类 activated 命中次数。 */
static int g_xtwBaseRow;   /**< 基类 activated 的行号。 */
static int g_xtwBaseCol;   /**< 基类 activated 的列号。 */

/** @brief itemActivated(row) 槽。 */
static void xqXtw_activatedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_xtwActHits;
    if (!args) return;
    XVarList_args_1(args, int, row);
    g_xtwActRow = row;
}

/** @brief 基类 activated(row,col) 槽（视图级信号；XFileDialog 的树视图
 *         正是靠它做「键盘 Return 进目录/选文件」，XFileDialog.c:4651-4658）。 */
static void xqXtw_baseActivatedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_xtwBaseHits;
    if (!args) return;
    XVarList_args_2(args, int, row, int, col);
    g_xtwBaseRow = row;
    g_xtwBaseCol = col;
}

/** @brief 向树直发一次按键事件（与真实事件同一虚槽）。 */
static void xqXtw_key(XTreeWidget* tw, int key)
{
    XKeyEvent ke;
    if (!tw) return;
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, key, 0);
    XObject_event_base((XObject*)tw, (XEvent*)&ke);
}

/** @brief 向树直发一次鼠标事件（坐标=视口坐标）。 */
static void xqXtw_mouse(XTreeWidget* tw, XEventType type, int x, int y)
{
    XMouseEvent me;
    XPoint pos;
    if (!tw) return;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, type, XMouseButton_LeftButton, 0, pos);
    XObject_event_base((XObject*)tw, (XEvent*)&me);
}

/** @brief 键盘激活：当前项上按 Enter/Return 发 itemActivated（载荷=当前行）。
 *
 *  Qt 6.8 依据：qabstractitemview.cpp:2544-2554（非 macOS 分支）
 *  `if (state() != EditingState || hasFocus()) { if (currentIndex().isValid())
 *   emit activated(currentIndex()); event->ignore(); }`；QTreeWidget 把视图的
 *  activated 转成 itemActivated（qtreewidget.cpp:2589-2590 的 connect →
 *  qtreewidget.cpp:2327-2331 `emit q->itemActivated(item(index), index.column())`）。
 *  本机 Qt 6.8.0 offscreen 探针实测：Return/Enter 各发一次 itemActivated
 *  （载荷=当前项 + 当前列），连按两次发两次；无当前项不发。 */
XQ_TEST(XTreeWidget, keyboardActivationOnEnter)
{
    XWidget* host = XWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XTreeWidget* tw;
    XQ_REQUIRE(host != NULL);
    tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, host, 0);
    XQ_REQUIRE(tw != NULL);
    XWidget_resize((XWidget*)tw, 240, 200);
    XTreeWidget_setColumnCount(tw, 2);
    XQ_EQ_I64(XTreeWidget_addTopLevelItems(
                  tw, (const char* const[]){ "r0", "r1", "r2", NULL }, 3),
              3);

    g_xtwActHits = 0;
    g_xtwActRow = -1;
    g_xtwBaseHits = 0;
    g_xtwBaseRow = -1;
    g_xtwBaseCol = -1;
    XObject_connect((XObject*)tw,
                      XSignal(XTreeWidget_itemActivated_signal),
                      (XObject*)tw, xqXtw_activatedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)tw,
                      XSignal(XAbstractItemView_activated_signal),
                      (XObject*)tw, xqXtw_baseActivatedSlot,
                      XConnectionType_Direct);

    /* ① 无当前项 ⇒ 不激活（Qt 的 currentIndex().isValid() 门禁，
     *    qabstractitemview.cpp:2550）。 */
    XQ_EQ_I64(XTreeWidget_currentItem(tw), -1);
    xqXtw_key(tw, XKey_Return);
    XQ_EQ_I64(g_xtwActHits, 0);
    XQ_EQ_I64(g_xtwBaseHits, 0);

    /* ② 当前项=行 1 ⇒ Return 发一次 itemActivated(row=1)；视图级
     *    activated(row,col) 同次发出（Qt：activated 先、itemActivated 后）。 */
    XTreeWidget_setCurrentItem(tw, 1);
    XQ_EQ_I64(XTreeWidget_currentItem(tw), 1);
    xqXtw_key(tw, XKey_Return);
    XQ_EQ_I64(g_xtwActHits, 1);
    XQ_EQ_I64(g_xtwActRow, 1);
    XQ_EQ_I64(g_xtwBaseHits, 1);
    XQ_EQ_I64(g_xtwBaseRow, 1);
    XQ_EQ_I64(g_xtwBaseCol, 0);

    /* ③ 小键盘 Enter 同口径（Qt 同一分支）；连按两次发两次。 */
    xqXtw_key(tw, XKey_Enter);
    XQ_EQ_I64(g_xtwActHits, 2);
    XQ_EQ_I64(g_xtwActRow, 1);
    xqXtw_key(tw, XKey_Return);
    XQ_EQ_I64(g_xtwActHits, 3);
    XQ_EQ_I64(g_xtwActRow, 1);

    /* ④ 当前项切到行 2 ⇒ 载荷随当前行走。 */
    XTreeWidget_setCurrentItem(tw, 2);
    xqXtw_key(tw, XKey_Return);
    XQ_EQ_I64(g_xtwActHits, 4);
    XQ_EQ_I64(g_xtwActRow, 2);

    XClassDelete((XClass*)host);
}

/** @brief 编辑态不激活（Qt：state()!=EditingState || hasFocus()，
 *         qabstractitemview.cpp:2549）；且 **Enter 不开编辑器**（编辑触发位
 *         走 F2，qabstractitemview.cpp:2540-2542）。
 *
 *  本机 Qt 6.8.0 offscreen 探针实测：可编辑条目 + EditKeyPressed 触发位下
 *  按 Enter 仍只发 itemActivated、编辑器未开（view state=NoState）；按 F2
 *  才开编辑器（state=EditingState）且不发 itemActivated。 */
XQ_TEST(XTreeWidget, keyboardActivationSkippedWhileEditing)
{
    XWidget* host = XWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XTreeWidget* tw;
    XQ_REQUIRE(host != NULL);
    tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, host, 0);
    XQ_REQUIRE(tw != NULL);
    XWidget_resize((XWidget*)tw, 240, 200);
    XTreeWidget_setColumnCount(tw, 1);
    XQ_EQ_I64(XTreeWidget_addTopLevelItems(
                  tw, (const char* const[]){ "e0", NULL }, 1),
              1);

    g_xtwActHits = 0;
    g_xtwActRow = -1;
    g_xtwBaseHits = 0;
    XObject_connect((XObject*)tw,
                      XSignal(XTreeWidget_itemActivated_signal),
                      (XObject*)tw, xqXtw_activatedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)tw,
                      XSignal(XAbstractItemView_activated_signal),
                      (XObject*)tw, xqXtw_baseActivatedSlot,
                      XConnectionType_Direct);

    /* 非编辑态：Return 激活当前行。 */
    XTreeWidget_setCurrentItem(tw, 0);
    xqXtw_key(tw, XKey_Return);
    XQ_EQ_I64(g_xtwActHits, 1);
    XQ_EQ_I64(g_xtwActRow, 0);

    /* 编辑器已开（编辑态）+ 视图无焦点 ⇒ 不激活（键归编辑器）。 */
    XAbstractItemView_setItemsEditable(&tw->m_base.m_base, true);
    XTreeWidget_editItem(tw, 0, 0);
    XQ_CHECK(XAbstractItemView_isEditing(&tw->m_base.m_base));
    XQ_CHECK(!XWidget_hasFocus((XWidget*)tw)); /* 焦点在编辑器上。 */
    xqXtw_key(tw, XKey_Return);
    XQ_EQ_I64(g_xtwActHits, 1);
    XQ_EQ_I64(g_xtwBaseHits, 1);

    /* 编辑器收口（reset 对标 Qt reset：当前索引/选择一并复位，
     * XAbstractItemView.c:606-624）⇒ 无当前项 ⇒ 仍不激活。 */
    XAbstractItemView_reset(&tw->m_base.m_base);
    XQ_CHECK(!XAbstractItemView_isEditing(&tw->m_base.m_base));
    XQ_EQ_I64(XTreeWidget_currentItem(tw), -1);
    xqXtw_key(tw, XKey_Return);
    XQ_EQ_I64(g_xtwActHits, 1);

    /* 重新置当前项 ⇒ 恢复激活。 */
    XTreeWidget_setCurrentItem(tw, 0);
    xqXtw_key(tw, XKey_Return);
    XQ_EQ_I64(g_xtwActHits, 2);
    XQ_EQ_I64(g_xtwActRow, 0);

    XClassDelete((XClass*)host);
}

/** @brief 键盘激活与双击激活互不干扰（Qt：键盘 Enter 与双击是两种激活，
 *         各自发一次 itemActivated，qtreewidget.cpp:2327-2331 / 2322-2325）。
 *
 *  双击路径见 XTreeWidget.c 的 VXTreeWidget_mouseDoubleClickEvent
 *  （itemDoubleClicked 后补发 itemActivated）。 */
XQ_TEST(XTreeWidget, keyboardAndDoubleClickActivationAreIndependent)
{
    XWidget* host = XWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XTreeWidget* tw;
    XQ_REQUIRE(host != NULL);
    tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, host, 0);
    XQ_REQUIRE(tw != NULL);
    XWidget_resize((XWidget*)tw, 240, 200);
    XTreeWidget_setColumnCount(tw, 1);
    XQ_EQ_I64(XTreeWidget_addTopLevelItems(
                  tw, (const char* const[]){ "d0", "d1", NULL }, 2),
              2);

    g_xtwActHits = 0;
    g_xtwActRow = -1;
    XObject_connect((XObject*)tw,
                      XSignal(XTreeWidget_itemActivated_signal),
                      (XObject*)tw, xqXtw_activatedSlot,
                      XConnectionType_Direct);

    /* ① 双击行 0（表头带 20px + 行高 24px ⇒ y=30 命中行 0）⇒ itemActivated
     *    一次（载荷=双击行）。 */
    xqXtw_mouse(tw, XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK, 10, 30);
    XQ_EQ_I64(g_xtwActHits, 1);
    XQ_EQ_I64(g_xtwActRow, 0);

    /* ② 键盘激活是**另一次**激活（不与双击叠加、不互相吞掉）。 */
    XTreeWidget_setCurrentItem(tw, 1);
    xqXtw_key(tw, XKey_Return);
    XQ_EQ_I64(g_xtwActHits, 2);
    XQ_EQ_I64(g_xtwActRow, 1);

    /* ③ 双击路径不受键盘路径影响（仍按双击行发）。 */
    xqXtw_mouse(tw, XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK, 10, 30);
    XQ_EQ_I64(g_xtwActHits, 3);
    XQ_EQ_I64(g_xtwActRow, 0);

    XClassDelete((XClass*)host);
}

/**
 * @brief      排序后**选区与当前项随条目重排**（Qt 持久索引迁移口径）。
 * @details    Qt：QTreeModel::sort → `rootItem->sortChildren(column, order,
 *             true)`（qtreewidget.cpp:559）内部走 `changePersistentIndexList`
 *             ⇒ 选中的**还是同一个条目**（行号变、内容不变）；当前索引
 *             同样迁移；且 Qt 的选择模型在 `_q_layoutChanged` 竖排提示
 *             分支**静默**重排（qitemselectionmodel.cpp:1005-1057）⇒
 *             排序不发选择信号。
 *             〔2026-11-21 修〕本库此前排序后**选区留在旧行号** ⇒ 选中的
 *             变成另一个条目（数据与选中错位）。
 */
XQ_TEST(XTreeWidget, sortRemapsSelectionAndCurrentRow)
{
    XWidget* host = XWidget_create(NULL, 0);
    XTreeWidget* tw;
    XItemSelectionModel* sm;
    XQ_REQUIRE(host != NULL);
    tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, host, 0);
    XQ_REQUIRE(tw != NULL);
    XTreeWidget_addTopLevelItems(tw, (const char* const[]){ "b", "c", "a", NULL },
                                 3);
    sm = XAbstractItemView_selectionModel(&tw->m_base.m_base);
    XQ_REQUIRE(sm != NULL);

    /* 选中并设当前项为 "c"（原行号 1）。 */
    XTreeWidget_setCurrentItem_2(tw, 1, 0,
                                 XItemSelectionModelSelectionFlag_ClearAndSelect);
    XQ_EQ_I64(XTreeWidget_currentItem(tw), 1);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));

    /* 升序排序：b,c,a → a,b,c ⇒ "c" 从行 1 移到行 2。 */
    XTreeWidget_sortItems(tw, 0, 0);
    XQ_EQ_STR(XTreeWidgetItem_text_2(XTreeWidget_topLevelItem(tw, 0)), "a");
    XQ_EQ_STR(XTreeWidgetItem_text_2(XTreeWidget_topLevelItem(tw, 2)), "c");
    /* 选中的仍是 "c" 那一行（行号 2），不是旧行号 1。 */
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 0));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_EQ_I64(XTreeWidget_currentItem(tw), 2);

    XClassDelete((XClass*)host);
}

/**
 * @brief      排序**递归覆盖子树**（对标 Qt `sortChildren(column, order,
 *             recursive=true)`）。
 * @details    Qt：QTreeModel::sort → `rootItem->sortChildren(column, order,
 *             true)`（qtreewidget.cpp:559）⇒ 子条目按同列排序、且递归
 *             （孙条目也排）。〔2026-11-21 修〕本库此前只排顶层行 ⇒
 *             子树内部次序不动（与 Qt 不符）。
 * @note       排序键取**给定列**的文本（列 1+ 走 extraTexts 槽）⇒
 *             「按列排序」不是写死列 0。
 */
XQ_TEST(XTreeWidget, sortRecursesIntoChildrenAndUsesGivenColumn)
{
    XWidget* host = XWidget_create(NULL, 0);
    XTreeWidget* tw;
    XTreeWidgetItem* root;
    XTreeWidgetItem* kid;
    XTreeWidgetItem* grand;
    XQ_REQUIRE(host != NULL);
    tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, host, 0);
    XQ_REQUIRE(tw != NULL);

    /* 两列：顶层 "b"/"a"，各带子条目；子条目按列 1 的文本排。 */
    XTreeWidget_setColumnCount(tw, 2);
    root = XTreeWidgetItem_create_2("root", NULL);
    XQ_REQUIRE(root != NULL);
    XQ_CHECK(XTreeWidget_addTopLevelItem(tw, root));
    XTreeWidgetItem_setTextAt_2(root, 1, "2");
    kid = XTreeWidgetItem_create_2("kid", NULL);
    XQ_REQUIRE(kid != NULL);
    XTreeWidgetItem_setTextAt_2(kid, 1, "9");
    grand = XTreeWidgetItem_create_2("grand", NULL);
    XQ_REQUIRE(grand != NULL);
    XTreeWidgetItem_setTextAt_2(grand, 1, "7");
    XQ_CHECK(XTreeWidgetItem_addChild(kid, grand));
    XQ_CHECK(XTreeWidgetItem_addChild(root, kid));
    XQ_CHECK(XTreeWidgetItem_addChild(root,
               XTreeWidgetItem_create_2("kid2", NULL)));

    /* 按列 1 降序排子树（顶层只有一行，子树内部应重排）。 */
    XTreeWidget_sortItems(tw, 1, 1);
    /* 子条目：列 1 文本 "9"（kid）在前、"7"… 另一子条目无列 1 文本（""）
       ⇒ 降序时空串最小 ⇒ 排最后。 */
    XQ_EQ_I64(XTreeWidgetItem_childCount(root), 2);
    XQ_EQ_STR(XTreeWidgetItem_text_2(XTreeWidgetItem_child(root, 0)), "kid");
    XQ_EQ_STR(XTreeWidgetItem_text_2(XTreeWidgetItem_child(root, 1)), "kid2");
    /* 递归：kid 的子条目（孙条目）也排（本例仅一条，顺序不变但路径通）。 */
    XQ_EQ_I64(XTreeWidgetItem_childCount(XTreeWidgetItem_child(root, 0)), 1);
    XQ_EQ_STR(XTreeWidgetItem_text_2(
                  XTreeWidgetItem_child(XTreeWidgetItem_child(root, 0), 0)),
              "grand");

    XClassDelete((XClass*)host);
}

/* ==================== setSelectionModel 换挂补发 itemSelectionChanged == */

static int g_xtwSelHits; /**< itemSelectionChanged 命中次数。 */

/** @brief itemSelectionChanged() 槽（无载荷）。 */
static void xqXtw_selChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_xtwSelHits;
}

/**
 * @brief      换挂**带选区**的选择模型时 itemSelectionChanged 恰发一次。
 * @details    Qt 6.8 原文（qtreewidget.cpp:3129-3136）：
 *             ```
 *             QTreeView::setSelectionModel(selectionModel);
 *             QItemSelection newSelection = selectionModel->selection();
 *             if (!newSelection.isEmpty())
 *                 d->selectionChanged(newSelection, QItemSelection());
 *             ```
 *             Private::selectionChanged（qtreewidget.cpp:2377-2395）同步条目
 *             选中标志后 `emit q->itemSelectionChanged()`。〔2026-12-10 修〕
 *             XTreeWidget 此前无覆写（继承 XTreeView 只同步表头）⇒ 旧行为
 *             换挂带选区模型**计数恒 0**（本用例核心断言 g_xtwSelHits==1
 *             即杀旧行为）。Qt 的条目 `selected` 逐条目标志在 X 不存在
 *             （选区单一承载于选择模型）⇒ 无标志可同步；基类的视图级
 *             selectionChanged/currentChanged（qabstractitemview.cpp:825-826）
 *             由 X 虚槽承载（形状差异），均不在本锁范围。
 * @note       同指针幂等重挂：Qt 尾段无条件重走（选区非空再发一次）⇒
 *             锁 hits==2；拒收路径（入参未绑定模型）：基类「状态零变化」
 *             no-op ⇒ 锁不发（不发假信号）。
 */
XQ_TEST(XTreeWidget, setSelectionModelCarryingSelectionEmitsOnce)
{
    XWidget* host = XWidget_create(NULL, 0);
    XTreeWidget* tw;
    XItemSelectionModel* sm0;
    XItemSelectionModel* sm2;
    XItemSelectionModel* sm3;
    XItemSelectionModel* orphan;
    int rows[4];
    XQ_REQUIRE(host != NULL);
    tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, host, 0);
    XQ_REQUIRE(tw != NULL);
    XQ_EQ_I64(XTreeWidget_addTopLevelItems(
                  tw,
                  (const char* const[]){ "a", "b", "c", NULL },
                  3),
              3);
    sm0 = XAbstractItemView_selectionModel(&tw->m_base.m_base);
    XQ_REQUIRE(sm0 != NULL);

    /* 新选择模型绑定**同一**桥模型（基类模型门：坐标域不符即拒收）。 */
    sm2 = XItemSelectionModel_create();
    XQ_REQUIRE(sm2 != NULL);
    XItemSelectionModel_setModel(sm2, tw->m_bridgeModel);
    XQ_CHECK(XItemSelectionModel_select(
        sm2, 1, 0, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XQ_CHECK(XItemSelectionModel_hasSelection(sm2));

    XObject_connect((XObject*)tw,
                    XSignal(XTreeWidget_itemSelectionChanged_signal),
                    (XObject*)tw, xqXtw_selChangedSlot,
                    XConnectionType_Direct);
    g_xtwSelHits = 0;

    /* 核心：带选区换挂 ⇒ 恰发一次（旧行为 0 次）。 */
    XAbstractItemView_setSelectionModel(&tw->m_base.m_base, sm2);
    XQ_CHECK(XAbstractItemView_selectionModel(&tw->m_base.m_base) == sm2);
    XQ_EQ_I64(g_xtwSelHits, 1);
    XQ_CHECK(XItemSelectionModel_isSelected(sm2, 1, 0));
    /* selectedItems 读换挂后的模型 ⇒ 行 1（"b"）在选中集合。 */
    rows[0] = rows[1] = rows[2] = rows[3] = -1;
    XQ_EQ_I64(XTreeWidget_selectedItems(tw, rows, 4), 1);
    XQ_EQ_I64(rows[0], 1);

    /* 空选区换挂：`!newSelection.isEmpty()` 门 ⇒ 不发。 */
    sm3 = XItemSelectionModel_create();
    XQ_REQUIRE(sm3 != NULL);
    XItemSelectionModel_setModel(sm3, tw->m_bridgeModel);
    XAbstractItemView_setSelectionModel(&tw->m_base.m_base, sm3);
    XQ_EQ_I64(g_xtwSelHits, 1);
    XQ_CHECK(XAbstractItemView_selectionModel(&tw->m_base.m_base) == sm3);

    /* 同指针重挂（此后选区非空）：Qt 尾段无条件重走 ⇒ 再发一次。 */
    XQ_CHECK(XItemSelectionModel_select(
        sm3, 2, 0, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XAbstractItemView_setSelectionModel(&tw->m_base.m_base, sm3);
    XQ_EQ_I64(g_xtwSelHits, 2);

    /* 拒收路径（未绑定模型入参）：基类状态零变化 ⇒ 不发假信号。 */
    orphan = XItemSelectionModel_create();
    XQ_REQUIRE(orphan != NULL);
    XAbstractItemView_setSelectionModel(&tw->m_base.m_base, orphan);
    XQ_EQ_I64(g_xtwSelHits, 2);
    XQ_CHECK(XAbstractItemView_selectionModel(&tw->m_base.m_base) == sm3);

    /* 外借模型归调用方释放（先于宿主，析构链只摘指针不删除）。 */
    XClassDelete((XClass*)orphan);
    XClassDelete((XClass*)sm3);
    XClassDelete((XClass*)sm2);
    XClassDelete((XClass*)host);
}

/* ==================== setColumnCount(0) 不绘条目文本（2026-11-22） ==================== */

/**
 * @brief columnCount==0 时条目不绘文本（对齐 Qt QTreeView::drawTree 的
 *        `header->count() == 0` 提前返回）。
 * @details Qt 原文（qtreeview.cpp:1523-1527）：
 *          `if (viewItems.size() == 0 || d->header->count() == 0
 *               || !d->itemDelegate) {
 *               d->paintAlternatingRowColors(painter, &option, 0,
 *                                            region.boundingRect().bottom()+1);
 *               return;
 *           }`
 *          ——0 列没有可绘的条目格，条目文本/勾选框一律不出。本库历史
 *          实现走「整视口宽」回退：xtw_drawColumn0Text 的
 *          `columnCount==0` 整宽分支 + xtw_drawRowBody 的 `col0W=viewW`
 *          回退，与 Qt 相反（本批删除）。
 *          [L4910 2026-12-01] 行带底色/±指示器/分隔线**同受 0 列门**
 *          （xtw_drawRowBody 的 zeroCol 三处落墨跳过；Qt drawTree 早退
 *          对条目格之外同样生效——旧注「行底色/分隔线不属于条目格仍照
 *          常绘制」已按 L4910 订正）。像素取证三线：分隔线色
 *          0xFFDDDDDD、展开器笔色 0xFF888888、选中行带 Highlight
 *          （调色板现取），0 列时全部归零、1 列时全部在场。
 * @note   像素判据：行 0 行带 [20, 44) 内的深色像素（默认调色板条目
 *         文本 WindowText=黑）；分隔线 0xFFDDDDDD、底色白，均非深色。
 *         控件局部坐标：表头带 20 + 行高 24。
 */
XQ_TEST(XTreeWidget, zeroColumnCountDrawsNoItemText)
{
    XTreeWidget* tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            NULL, 0);
    XTreeWidgetItem* top;
    XTreeWidgetItem* kid;
    XPalette palette;
    uint32_t highlight;
    XImage* shot;
    int inkOne;
    int inkZero;
    XQ_REQUIRE(tw != NULL);
    XWidget_resize((XWidget*)tw, 200, 120);
    XTreeView_setColumnWidth(&tw->m_base, 0, 120);
    XQ_EQ_I64(XTreeWidget_addTopLevelItems(
                  tw, (const char* const[]){ "MMMMMMMM", NULL }, 1), 1);
    XQ_EQ_I64(XTreeWidget_columnCount(tw), 1); /* 缺省 1 列。 */
    /* [L4910] ±指示器与选中行带的前置：顶层条目挂 1 个子条目（折叠态
     * ⇒ "+" 全笔画在）。选中在文本基线取证**之后**再施加（选中文本走
     * HighlightedText 反色，深色计数判据会失区分力）。 */
    top = XTreeWidget_topLevelItem(tw, 0);
    kid = XTreeWidgetItem_create_2("kid", NULL);
    XQ_REQUIRE(top != NULL && kid != NULL);
    XQ_CHECK(XTreeWidgetItem_addChild(top, kid));
    palette = XWidget_palette((XWidget*)tw);
    {
        XColor hc = XPalette_color(&palette, XPaletteColorGroup_Current,
                                   XPaletteColorRole_Highlight);
        highlight = XColor_rgba(&hc);
    }

    /* 1 列基线：行 0 行带内必有文本墨迹（否则本例判据无区分力）。 */
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    inkOne = xtw_darkRect(shot, 1, 180, 20, 20 + 24 - 1, NULL, NULL);
    XClassDelete((XClass*)shot);
    XQ_CHECK_MSG(inkOne > 0, "1 列时行带应有条目文本墨迹（count=%d）", inkOne);

    /* 0 列：条目文本不得再出现（Qt drawTree 0 列提前返回）。 */
    XTreeWidget_setColumnCount(tw, 0);
    XQ_EQ_I64(XTreeWidget_columnCount(tw), 0);
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    inkZero = xtw_darkRect(shot, 1, 180, 20, 20 + 24 - 1, NULL, NULL);
    XClassDelete((XClass*)shot);
    XQ_CHECK_MSG(inkZero == 0,
                 "0 列时行带不得有文本墨迹（Qt header->count()==0 提前返回；count=%d）",
                 inkZero);

    /* 还原 1 列：文本恢复（证明差异由列数驱动，不是控件坏了）。 */
    XTreeWidget_setColumnCount(tw, 1);
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    inkOne = xtw_darkRect(shot, 1, 180, 20, 20 + 24 - 1, NULL, NULL);
    XClassDelete((XClass*)shot);
    XQ_CHECK_MSG(inkOne > 0, "还原 1 列后文本应恢复（count=%d）", inkOne);

    /* [L4910] 三处落墨像素取证：行带填充 / ±指示器 / 分隔线，0 列全无、
     * 1 列全在（行 0 带 [20,44)：底填充 (150,30) 取 Highlight；展开器
     * 横笔画 y=32 取 0xFF888888；分隔线 y=43 取 0xFFDDDDDD；统计区间
     * [1,199)×[20,44)）。选中行带判据先施加选中再对比。 */
    {
        XItemSelectionModel* sm = XAbstractItemView_selectionModel(
            &tw->m_base.m_base);
        XQ_REQUIRE(sm != NULL);
        XQ_CHECK(XItemSelectionModel_select(
            sm, 0, 0, XItemSelectionModelSelectionFlag_ClearAndSelect));
    }
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    XQ_CHECK_MSG(xtw_countColorRect(shot, 0xFF888888u, 1, 199, 20, 44) > 0,
                 "1 列时行 0 应有 ±指示器墨迹（有子条目、折叠态）");
    XQ_CHECK_MSG(xtw_countColorRect(shot, 0xFFDDDDDDu, 1, 199, 20, 44) > 0,
                 "1 列时行 0 底应有分隔线（y=43）");
    XQ_CHECK_MSG(xtw_pixelAt(shot, 150, 30) == (int32_t)highlight,
                 "1 列选中行带应为 Highlight 填充（取色 0x%x）",
                 (unsigned)highlight);
    XClassDelete((XClass*)shot);

    XTreeWidget_setColumnCount(tw, 0);
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    XQ_CHECK_MSG(xtw_countColorRect(shot, 0xFF888888u, 1, 199, 20, 44) == 0,
                 "0 列时 ±指示器不得落墨（L4910：drawTree 0 列早退同门）");
    XQ_CHECK_MSG(xtw_countColorRect(shot, 0xFFDDDDDDu, 1, 199, 20, 44) == 0,
                 "0 列时分隔线不得落墨（L4910：三处落墨同门）");
    XQ_CHECK_MSG(xtw_pixelAt(shot, 150, 30) != (int32_t)highlight,
                 "0 列时选中行带不得有 Highlight 填充（L4910）");
    XClassDelete((XClass*)shot);

    /* 还原 1 列 + 清选中：三处落墨与文本恢复（差异由列数驱动）。 */
    {
        XItemSelectionModel* sm = XAbstractItemView_selectionModel(
            &tw->m_base.m_base);
        XQ_REQUIRE(sm != NULL);
        XQ_CHECK(XItemSelectionModel_select(
            sm, 0, 0, XItemSelectionModelSelectionFlag_Clear));
    }
    XTreeWidget_setColumnCount(tw, 1);
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    XQ_CHECK_MSG(xtw_countColorRect(shot, 0xFFDDDDDDu, 1, 199, 20, 44) > 0,
                 "还原 1 列后分隔线应恢复");
    XQ_CHECK_MSG(xtw_countColorRect(shot, 0xFF888888u, 1, 199, 20, 44) > 0,
                 "还原 1 列后 ±指示器应恢复");
    inkOne = xtw_darkRect(shot, 1, 180, 20, 20 + 24 - 1, NULL, NULL);
    XQ_CHECK_MSG(inkOne > 0, "还原 1 列后文本应恢复（count=%d）", inkOne);
    XClassDelete((XClass*)shot);

    XClassDelete((XClass*)tw);
}

#if XWINDOWEVENT_ON
/* ==================== [局部刷新 2026-11-22] PAINT 矩形消费取证 ====================
 * 施工域：VXTreeWidget_paintEvent 取 XPaintEvent_rect ∩ 控件矩形、setClipRect
 * 后按行墨迹包络跳过不相交行。本组用例把控件的一帧直接画到测试画布
 * （经离屏重定向；可指定 PAINT 脏区），断言：
 *   ① 脏区内像素 == 同状态整幅绘制的像素（部分重绘不丢/不多任何一像素）；
 *   ② 脏区外像素保持测试底色（部分重绘不越界落墨）；
 *   ③ 改一行文本后只脏该行的部分重绘 == 改后整幅绘制（行级跳过没有把
 *      需要重画的相交行省掉）。
 * 像素一致性是 AGENTS.md「像素结果必须与改前逐像素一致」的可执行锁。
 */

/** @brief 把控件的一帧画到调用方画布（dirty=NULL 表示整控件）。 */
static void xtw_testPaintInto(XTreeWidget* tw, XImage* image,
                              const XRect* dirty)
{
    XWidget* w = (XWidget*)tw;
    XImage* savedTarget;
    XPoint savedOrigin;
    XRect full;
    XRegion region;
    XPaintEvent pe;
    if (!tw || !image) return;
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
static XImage* xtw_testCanvas(int w, int h, uint32_t fill)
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
static int xtw_testDiffInRect(const XImage* a, const XImage* b,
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
static int xtw_testDiffOutside(const XImage* a, const XImage* b,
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
static int xtw_testPixelsOutside(const XImage* img, const XRect* rect,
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

/** @brief 搭一棵含展开子树/勾选/多列/当前行的树（画布 260×110，可滚动）。 */
static XTreeWidget* xtw_testBuildTree(void)
{
    XTreeWidget* tw;
    XTreeWidgetItem* row0;
    XTreeWidgetItem* child;
    XTreeWidgetItem* row1;
    XTreeWidgetItem* row2;
    tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    if (!tw) return NULL;
    XWidget_resize((XWidget*)tw, 260, 110);
    XTreeWidget_setColumnCount(tw, 2);
    XTreeWidget_setHeaderLabels(tw,
        (const char* const[]){ "名称", "值", NULL }, 2);
    XTreeView_setColumnWidth(&tw->m_base, 0, 150);
    XTreeView_setColumnWidth(&tw->m_base, 1, 100);
    if (XTreeWidget_addTopLevelItems(
            tw, (const char* const[]){ "alpha", "beta", "gamma", NULL },
            3) != 3) {
        XClassDelete((XClass*)tw);
        return NULL;
    }
    row0 = XTreeWidget_topLevelItem(tw, 0);
    row1 = XTreeWidget_topLevelItem(tw, 1);
    row2 = XTreeWidget_topLevelItem(tw, 2);
    if (!row0 || !row1 || !row2) {
        XClassDelete((XClass*)tw);
        return NULL;
    }
    XTreeWidgetItem_setTextAt_2(row0, 1, "10");
    XTreeWidgetItem_setTextAt_2(row1, 1, "20");
    XTreeWidgetItem_setTextAt_2(row2, 1, "30");
    XTreeWidgetItem_setCheckState(row0, XItemCheckState_Checked);
    child = XTreeWidgetItem_create_2("child", NULL);
    if (!child || !XTreeWidgetItem_addChild(row0, child)) {
        if (child) XTreeWidgetItem_delete(child);
        XClassDelete((XClass*)tw);
        return NULL;
    }
    XTreeWidget_expandItem(tw, 0);
    XTreeWidget_setCurrentItem(tw, 1);
    return tw;
}

/** @brief 部分 PAINT 矩形 == 整幅绘制（脏区内逐像素、脏区外不落墨）。 */
XQ_TEST(XTreeWidget, partialPaintConsumesPaintRect)
{
    const uint32_t kSentinel = 0xFF123456u;
    XTreeWidget* tw;
    XTreeWidgetItem* row2;
    XImage* full;
    XImage* part;
    XImage* full2;
    XImage* part2;
    XRect dirty;
    XRect sub;
    XScrollBar* vbar;
    int w = 260;
    int h = 110;
    XQ_REQUIRE((tw = xtw_testBuildTree()) != NULL);
    /* 先绘一帧：内容高/滚动范围由 paintEvent 上报（此前 vbar 范围还是
     * 0..0，直接 setValue 会被钳到 0）。 */
    {
        XImage* warm = xtw_testCanvas(w, h, kSentinel);
        XQ_REQUIRE(warm != NULL);
        xtw_testPaintInto(tw, warm, NULL);
        XClassDelete((XClass*)warm);
    }
    /* 造滚动偏移：内容 20 + 4 行 × 24 = 116 > 110 ⇒ vbar 可滚。 */
    vbar = XAbstractScrollArea_verticalScrollBar(
        (XAbstractScrollArea*)&tw->m_base.m_base);
    XQ_REQUIRE(vbar != NULL);
    XScrollBar_setValue(vbar, 4);
    XQ_CHECK(XScrollBar_value(vbar) > 0);

    /* ① 基线：整幅绘制。 */
    full = xtw_testCanvas(w, h, kSentinel);
    XQ_REQUIRE(full != NULL);
    xtw_testPaintInto(tw, full, NULL);

    /* ② 行 2（beta 的下一可见行 gamma）的视口矩形作脏区。
     *    visualItemRect 返回内容坐标（不含表头带/不扣滚动）⇒ 这里补
     *    表头带 20px、扣滚动偏移，得到与 PAINT 事件一致的视口坐标。 */
    dirty = XTreeWidget_visualItemRect(tw, 2);
    dirty.y += 20 - XScrollBar_value(vbar);
    XQ_CHECK(dirty.height > 0);
    part = xtw_testCanvas(w, h, kSentinel);
    XQ_REQUIRE(part != NULL);
    xtw_testPaintInto(tw, part, &dirty);
    XQ_EQ_I64(xtw_testDiffInRect(full, part, &dirty), 0);
    XQ_EQ_I64(xtw_testPixelsOutside(part, &dirty, kSentinel), 0);

    /* ③ 只脏该行的一小块（纵向跨界：上/下行墨迹包络相邻）——与整幅
     *    绘制同像素，块外不落墨。 */
    sub.x = dirty.x + 30;
    sub.y = dirty.y + 6;
    sub.width = 50;
    sub.height = 9;
    XClassDelete((XClass*)part);
    part = xtw_testCanvas(w, h, kSentinel);
    XQ_REQUIRE(part != NULL);
    xtw_testPaintInto(tw, part, &sub);
    XQ_EQ_I64(xtw_testDiffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xtw_testPixelsOutside(part, &sub, kSentinel), 0);

    /* ④ 表头带整条脏区：与整幅绘制同像素，带外不落墨。 */
    sub.x = 0;
    sub.y = 0;
    sub.width = w;
    sub.height = 20;
    XClassDelete((XClass*)part);
    part = xtw_testCanvas(w, h, kSentinel);
    XQ_REQUIRE(part != NULL);
    xtw_testPaintInto(tw, part, &sub);
    XQ_EQ_I64(xtw_testDiffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xtw_testPixelsOutside(part, &sub, kSentinel), 0);

    /* ⑤ 改脏行文本后只重画该行 ⇒ 与改后整幅绘制同像素（证明行级跳过
     *    仍把相交行完整重画；未被脏到的行不参与）。 */
    row2 = XTreeWidget_topLevelItem(tw, 2);
    XQ_REQUIRE(row2 != NULL);
    XTreeWidgetItem_setText_2(row2, "gamma-updated");
    full2 = xtw_testCanvas(w, h, kSentinel);
    XQ_REQUIRE(full2 != NULL);
    xtw_testPaintInto(tw, full2, NULL);
    part2 = xtw_testCanvas(w, h, kSentinel);
    XQ_REQUIRE(part2 != NULL);
    xtw_testPaintInto(tw, part2, &dirty);
    XQ_EQ_I64(xtw_testDiffInRect(full2, part2, &dirty), 0);
    XQ_EQ_I64(xtw_testPixelsOutside(part2, &dirty, kSentinel), 0);
    /* 未脏的行仍与基线一致（改前/改后整幅绘制在 dirty 外应逐像素相同，
     * 只允许 dirty 内变化）。 */
    XQ_EQ_I64(xtw_testDiffOutside(full, full2, &dirty), 0);

    XClassDelete((XClass*)part2);
    XClassDelete((XClass*)full2);
    XClassDelete((XClass*)part);
    XClassDelete((XClass*)full);
    XClassDelete((XClass*)tw);
}

/** @brief wordWrap 自适应行高下的部分重绘：按 xtw_itemHeightAt 的真实
 *         行高累计定位，部分 PAINT 与整幅绘制同像素（B19 测高不被局部
 *         刷新绕过）。 */
XQ_TEST(XTreeWidget, partialPaintHonorsWordWrapRowHeights)
{
    const uint32_t kSentinel = 0xFF654321u;
    XTreeWidget* tw;
    XImage* full;
    XImage* part;
    XRect dirty;
    int w = 180;
    int h = 220;
    tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(tw != NULL);
    XWidget_resize((XWidget*)tw, w, h);
    XTreeView_setColumnWidth(&tw->m_base, 0, 80);
    XQ_EQ_I64(XTreeWidget_addTopLevelItems(
                  tw,
                  (const char* const[]){
                      "这是一段很长的中文文本需要换行显示共三行以上才对",
                      "短行", "第三行", NULL },
                  3),
              3);
    XTreeView_setWordWrap(&tw->m_base, true);
    XQ_REQUIRE(XTreeWidget_visualItemRect(tw, 0).height > 24);
    full = xtw_testCanvas(w, h, kSentinel);
    XQ_REQUIRE(full != NULL);
    xtw_testPaintInto(tw, full, NULL);
    /* 只脏首行（wrap 后高 > 24）的下半段：证明行跳过用的是逐行有效高。 */
    dirty = XTreeWidget_visualItemRect(tw, 0);
    dirty.y += 20 + 8;
    dirty.height = 16;
    part = xtw_testCanvas(w, h, kSentinel);
    XQ_REQUIRE(part != NULL);
    xtw_testPaintInto(tw, part, &dirty);
    XQ_EQ_I64(xtw_testDiffInRect(full, part, &dirty), 0);
    XQ_EQ_I64(xtw_testPixelsOutside(part, &dirty, kSentinel), 0);
    XClassDelete((XClass*)part);
    XClassDelete((XClass*)full);
    XClassDelete((XClass*)tw);
}
#endif /* XWINDOWEVENT_ON */

/* ==================== 第八波 TREE：findItems 缺省非递归 ====================
 * 取证：Qt 6.8 qtreewidget.cpp:3082-3093（findItems 把 flags 原样交给
 *       QAbstractItemModel::match）、qabstractitemmodel.cpp:2513-2534
 *       （`bool recurse = flags.testAnyFlag(Qt::MatchRecursive)`）——
 *       未置 MatchRecursive 时只遍历起始父（顶层）的子行。
 */
XQ_TEST(XTreeWidget, findItemsDefaultsToTopLevelOnly)
{
    XTreeWidget* tw =
        XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XTreeWidgetItem* top0;
    XTreeWidgetItem* top1;
    XTreeWidgetItem* kid0;
    XTreeWidgetItem* kid1;
    int rows[8];
    XQ_REQUIRE(tw != NULL);
    top0 = XTreeWidgetItem_create_2("alpha", NULL);
    top1 = XTreeWidgetItem_create_2("beta", NULL);
    kid0 = XTreeWidgetItem_create_2("alpha-kid", NULL);
    kid1 = XTreeWidgetItem_create_2("beta-kid", NULL);
    XQ_REQUIRE(top0 != NULL && top1 != NULL && kid0 != NULL && kid1 != NULL);
    XQ_CHECK(XTreeWidgetItem_addChild(top0, kid0));
    XQ_CHECK(XTreeWidgetItem_addChild(top1, kid1));
    XQ_CHECK(XTreeWidget_addTopLevelItem(tw, top0));
    XQ_CHECK(XTreeWidget_addTopLevelItem(tw, top1));

    /* 缺省 flags=0（包含子串、非递归）：只顶层两条命中；旧行为恒递归整树
     * ⇒ kid0/kid1 也含 'a' ⇒ 返 4，下面两条断言必杀旧行为。 */
    XQ_EQ_I64(XTreeWidget_findItems(tw, "a", 0, rows, 8), 2);
    XQ_EQ_I64(rows[0], 0);
    XQ_EQ_I64(rows[1], 1);
    /* 只在子条目出现的文本：缺省查不到。 */
    XQ_EQ_I64(XTreeWidget_findItems(tw, "kid", 0, rows, 8), 0);

    /* bit1=2（MatchRecursive）：递归子条目；行号为全树前序序号
     * （top0=0, kid0=1, top1=2, kid1=3）。 */
    XQ_EQ_I64(XTreeWidget_findItems(tw, "kid", 2, rows, 8), 2);
    XQ_EQ_I64(rows[0], 1);
    XQ_EQ_I64(rows[1], 3);
    XQ_EQ_I64(XTreeWidget_findItems(tw, "a", 2, rows, 8), 4);

    /* bit0=1 精确 + bit1=2 递归：精确模式不误命中子串子条目。 */
    XQ_EQ_I64(XTreeWidget_findItems(tw, "alpha", 1, rows, 8), 1);
    XQ_EQ_I64(rows[0], 0);
    XQ_EQ_I64(XTreeWidget_findItems(tw, "alpha", 3, rows, 8), 1);
    /* 大小写口径不变（区分大小写）。 */
    XQ_EQ_I64(XTreeWidget_findItems(tw, "ALPHA", 0, rows, 8), 0);

    XClassDelete((XClass*)tw);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
