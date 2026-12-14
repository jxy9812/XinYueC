/**
 * @file       XTreeViewAlignTest.c
 * @brief      XTreeView × Qt 6.8 QTreeView 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtWidgets/qtreeview.h
 *               （indentation/resetIndentation/rootIsDecorated/
 *               uniformRowHeights/itemsExpandable/expandsOnDoubleClick/
 *               sortingEnabled/animated/allColumnsShowFocus/wordWrap/
 *               headerHidden/treePosition/autoExpandDelay、
 *               expand/collapse/setExpanded/isExpanded/expandAll/
 *               collapseAll/expandToDepth/indexAbove/indexBelow、
 *               setColumnHidden/isColumnHidden/columnWidth/setColumnWidth/
 *               columnAt/columnViewportPosition/resizeColumnToContents、
 *               setHeader/header、setRowHidden/isRowHidden、
 *               expanded/collapsed/columnResized/columnCountChanged 信号）；
 *             - 本机 Qt 6.8.0 实测：缺省 indentation=20（resetIndentation
 *               同样回到 20）、headerHidden=false、rootIsDecorated=true、
 *               expandsOnDoubleClick=true、itemsExpandable=true、
 *               animated=false、uniformRowHeights=false、wordWrap=false、
 *               allColumnsShowFocus=false、treePosition=0、
 *               autoExpandDelay=-1、sortingEnabled=false；构造即持有
 *               header()（本库为外部借用，差异见本批 gaps）。
 *
 *             覆盖：缺省矩阵、展开/折叠（信号次数与幂等）、expandAll/
 *             collapseAll 的批量口径、列隐藏/列宽与几何反查、表头挂接
 *             与可见性镜像、行隐藏、indexAbove/indexBelow、父子所有权；
 *             [B18 2026-11-20] wordWrap 真换行 + 行高自适应（含列宽/
 *             dataChanged/layoutChanged 失效点、uniformRowHeights 旁路、
 *             单行省略不回归）与 allColumnsShowFocus 整行/单格焦点框
 *             （持焦 + Qt left/right 绘制区间门禁，含隐藏首/中/末列口径）。
 *             [B23 2026-11-20] autoExpandDelay 拖放悬停自动展开：DragMove
 *             延时展开（真定时器）/缺省 -1 禁用/到期 DraggingState 守卫
 *             （拖放离开即失效）/悬停永不自动展开（反路径锁，Qt 原文
 *             qtreeview.cpp:306-315/:1292-1299/:1276-1284/:1305-1326 +
 *             offscreen 探针——任务书「指针悬停展开」口径被 Qt 原文推翻）。
 * @note       C99；视图/模型/表头全部释放，漏删即运行器判 `[LEAK]`。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XTreeView.h"
#include "XAbstractItemView.h"
#include "XAbstractItemModel.h"
#include "XStandardItemModel.h" /* [GAP-06] 排序本体在标准模型（基类空操作）。 */
#include "XHeaderView.h"
#include "XScrollBar.h"     /* [Qt 对齐 2026-11-22] doItemsLayout 滚动范围断言。 */
#include "XPainter.h"       /* [Qt 对齐 2026-11-22] 表头/内容宽基线复算。 */
#include "XWidget.h"
#include "XImage.h"
#include "XStringUtils.h" /* XSnprintf（格式化纪律：经 StringUtils）。 */
#include "XItemDelegate.h" /* uniformRowHeights：委托 SizeHint 覆写探针。 */
#include "XStyleOption.h"  /* 探针读 option->m_text 作行高依据。 */

#include <string.h>

/* ==================== 信号探针 ==================== */

static int g_tvExpandedHits;  /**< expanded 命中次数。 */
static int g_tvCollapsedHits; /**< collapsed 命中次数。 */
static int g_tvLastRow;       /**< 最近一次 expanded/collapsed 载荷行号。 */
static int g_tvResizedHits;   /**< columnResized 命中次数。 */
static int g_tvResizedCol;    /**< 最近一次 columnResized 列号。 */
static int g_tvResizedNew;    /**< 最近一次 columnResized 新宽。 */
static int g_tvCountHits;     /**< columnCountChanged 命中次数。 */
static int g_tvExtDestroyed;  /**< setHeader 接管替换时旧外部表头 destroyed 命中。 */

/** @brief destroyed 探针槽（setHeader 接管语义：旧外部表头被 delete）。 */
static void xqTv_destroyedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_tvExtDestroyed;
}

/** @brief expanded(row) 槽。 */
static void xqTv_expandedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_tvExpandedHits;
    if (args) {
        XVarList_args_1(args, int, row);
        g_tvLastRow = row;
    }
}

/** @brief collapsed(row) 槽。 */
static void xqTv_collapsedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_tvCollapsedHits;
    if (args) {
        XVarList_args_1(args, int, row);
        g_tvLastRow = row;
    }
}

/** @brief columnResized(column,oldSize,newSize) 槽。 */
static void xqTv_columnResizedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_tvResizedHits;
    if (args) {
        XVarList_args_3(args, int, column, int, oldSize, int, newSize);
        (void)oldSize;
        g_tvResizedCol = column;
        g_tvResizedNew = newSize;
    }
}

/** @brief columnCountChanged(old,new) 槽。 */
static void xqTv_columnCountSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_tvCountHits;
}

/* ==================== 用例 ==================== */

/** @brief 缺省值矩阵（Qt 6.8.0 实测逐项）。 */
XQ_TEST(XTreeView, defaults)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(tv != NULL);

    XQ_EQ_I64(XTreeView_indentation(tv), 20);
    XQ_CHECK(!XTreeView_isHeaderHidden(tv));
    XQ_EQ_I64(XTreeView_rowHeight(tv), 24); /* 本库扩展：统一行高。 */
    XQ_CHECK(XTreeView_expandsOnDoubleClick(tv));
    XQ_CHECK(XTreeView_itemsExpandable(tv));
    XQ_CHECK(XTreeView_rootIsDecorated(tv));
    XQ_CHECK(!XTreeView_isSortingEnabled(tv));
    XQ_CHECK(!XTreeView_uniformRowHeights(tv));
    XQ_CHECK(!XTreeView_isAnimated(tv));
    XQ_CHECK(!XTreeView_wordWrap(tv));
    XQ_CHECK(!XTreeView_allColumnsShowFocus(tv));
    /* P2-37/38（2026-11-13）：isSelectionRectVisible 缺省断言已随 API
       删除——状态仅存无消费且 Qt 属 QListView，缺省位恒 false 无可观察面。 */
    XQ_EQ_I64(XTreeView_treePosition(tv), 0);
    XQ_EQ_I64(XTreeView_autoExpandDelay(tv), -1);
    /* P2-34/35（2026-11-13）迁移：排序状态承载在表头指示器（视图侧
       sortColumn 读数口已删）；「未排序」哨兵 -1 同表头缺省
       （Qt 无 sortColumn，QTreeWidget 缺省 0；见 gaps）。 */
    XQ_EQ_I64(XHeaderView_sortIndicatorSection(XTreeView_header(tv)), -1);
    /* 无跨列合并、无外部表头时可安全查询。 */
    XQ_CHECK(!XTreeView_isFirstColumnSpanned(tv, 0));
    /* gap 138：构造即持有表头（Qt QTreeViewPrivate::initialize 建
       QHeaderView(Qt::Horizontal, q)；实测 header() 非空）。本库返回内建
       缺省表头（对象归视图，随视图析构）。 */
    XQ_CHECK_PTR(XTreeView_header(tv));
    XQ_EQ_I64(((XHeaderView*)XTreeView_header(tv))->m_orientation, 0);

    /* resetIndentation 回到缺省 20（Qt 6.8.0 实测同值）。 */
    XTreeView_setIndentation(tv, 33);
    XQ_EQ_I64(XTreeView_indentation(tv), 33);
    XTreeView_resetIndentation(tv);
    XQ_EQ_I64(XTreeView_indentation(tv), 20);

    /* [P0-31 2026-11-12] 构造缺省对齐 QTreeViewPrivate::initialize
     * （qtreeview.cpp:3125-3133）：SelectRows + SingleSelection +
     * **水平** ScrollPerPixel。此前沿用基类缺省
     * （ExtendedSelection + SelectItems + ScrollPerItem）。 */
    XQ_EQ_I64(XAbstractItemView_selectionBehavior(&tv->m_base),
              XAbstractItemViewSelectionBehavior_SelectRows);
    XQ_EQ_I64(XAbstractItemView_selectionMode(&tv->m_base),
              XAbstractItemViewSelectionMode_SingleSelection);
    XQ_EQ_I64(XAbstractItemView_horizontalScrollMode(&tv->m_base),
              XAbstractItemViewScrollMode_ScrollPerPixel);
    /* Qt 只设水平滚动模式（qtreeview.cpp:3127 仅 setHorizontalScrollMode）；
     * 垂直保持基类/样式缺省 ScrollPerItem。 */
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(&tv->m_base),
              XAbstractItemViewScrollMode_ScrollPerItem);

    XClassDelete((XClass*)tv);
}

/** @brief 展开/折叠：信号次数、幂等与批量口径。 */
XQ_TEST(XTreeView, expandCollapse)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(tv != NULL && m != NULL);

    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XObject_connect((XObject*)tv, XSignal(XTreeView_expanded_signal),
                      (XObject*)tv, xqTv_expandedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)tv, XSignal(XTreeView_collapsed_signal),
                      (XObject*)tv, xqTv_collapsedSlot,
                      XConnectionType_Direct);
    g_tvExpandedHits = 0;
    g_tvCollapsedHits = 0;
    g_tvLastRow = -1;

    /* 缺省折叠（本库行状态表初值 false）。 */
    XQ_CHECK(!XTreeView_isExpanded(tv, 0));

    /* expand → 发 expanded(0)；重复 expand 幂等不重发。 */
    XTreeView_expand(tv, 0);
    XQ_CHECK(XTreeView_isExpanded(tv, 0));
    XQ_EQ_I64(g_tvExpandedHits, 1);
    XQ_EQ_I64(g_tvLastRow, 0);
    XTreeView_expand(tv, 0);
    XQ_EQ_I64(g_tvExpandedHits, 1);

    /* collapse → 发 collapsed(0)；重复幂等。 */
    XTreeView_collapse(tv, 0);
    XQ_CHECK(!XTreeView_isExpanded(tv, 0));
    XQ_EQ_I64(g_tvCollapsedHits, 1);
    XTreeView_collapse(tv, 0);
    XQ_EQ_I64(g_tvCollapsedHits, 1);

    /* setExpanded 双向等价于 expand/collapse。 */
    XTreeView_setExpanded(tv, 1, true);
    XQ_CHECK(XTreeView_isExpanded(tv, 1));
    XQ_EQ_I64(g_tvExpandedHits, 2);
    XTreeView_setExpanded(tv, 1, false);
    XQ_CHECK(!XTreeView_isExpanded(tv, 1));
    XQ_EQ_I64(g_tvCollapsedHits, 2);

    /* expandAll/collapseAll：批量置位，**不逐行发单行信号**（对标 Qt）；
       expandToDepth 按 Qt 6.8.3 qtreeview.cpp:2852-2871 对状态变化的行
       差集发射（口径锁见 XTreeViewDepthAlignTest.expandToDepthSignals）。
       〔2026-11-21 主线程 Qt 对齐〕**collapseAll 侧口径订正**：Qt 的
       collapseAll（qtreeview.cpp:2809-2823）取 oldexpanded **逐项 emit
       collapsed** ⇒ 展开后 3 行全展开 ⇒ collapseAll 逐行发 3 次
       （累计 2 + 3 = 5）；expandAll 侧 Qt 确实**不**逐行发 expanded
       （qtreeview.cpp:2794-2807 只置位）⇒ 两侧不对称是 Qt 本身的语义。 */
    XTreeView_expandAll(tv);
    XQ_CHECK(XTreeView_isExpanded(tv, 0) && XTreeView_isExpanded(tv, 1) &&
             XTreeView_isExpanded(tv, 2));
    XQ_EQ_I64(g_tvExpandedHits, 2);
    XTreeView_collapseAll(tv);
    XQ_CHECK(!XTreeView_isExpanded(tv, 0) && !XTreeView_isExpanded(tv, 2));
    XQ_EQ_I64(g_tvCollapsedHits, 5);
    XQ_EQ_I64(g_tvLastRow, 2);
    XTreeView_expandToDepth(tv, 1);
    XQ_CHECK(XTreeView_isExpanded(tv, 2));

    /* 越界行安全。 */
    XTreeView_expand(tv, 99);
    XQ_CHECK(!XTreeView_isExpanded(tv, 99));

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/** @brief 列状态/几何/表头挂接：列隐藏、列宽、反查与信号。 */
XQ_TEST(XTreeView, columnsAndHeader)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XHeaderView* header;
    XRect r;
    XQ_REQUIRE(tv != NULL && m != NULL);

    XWidget_resize((XWidget*)tv, 300, 120);
    XAbstractItemModel_setDimension(m, 3, 3);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XObject_connect((XObject*)tv, XSignal(XTreeView_columnResized_signal),
                      (XObject*)tv, xqTv_columnResizedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)tv,
                      XSignal(XTreeView_columnCountChanged_signal),
                      (XObject*)tv, xqTv_columnCountSlot,
                      XConnectionType_Direct);
    g_tvResizedHits = 0;
    g_tvCountHits = 0;

    /* 列宽：显式列宽优先；0 = 恢复自动铺满；负值拒绝。 */
    XTreeView_setColumnWidth(tv, 0, 100);
    XQ_EQ_I64(XTreeView_columnWidth(tv, 0), 100);
    XQ_EQ_I64(g_tvResizedHits, 1);
    XQ_EQ_I64(g_tvResizedCol, 0);
    XQ_EQ_I64(g_tvResizedNew, 100);
    XTreeView_setColumnWidth(tv, 0, -5);
    XQ_EQ_I64(XTreeView_columnWidth(tv, 0), 100);
    XQ_EQ_I64(g_tvResizedHits, 1);

    /* 列起点/命中：列 0 宽 100 ⇒ 列 1 起点 100（其余列均摊剩余 200/2=100）。 */
    XQ_EQ_I64(XTreeView_columnViewportPosition(tv, 0), 0);
    XQ_EQ_I64(XTreeView_columnViewportPosition(tv, 1), 100);
    XQ_EQ_I64(XTreeView_columnAt(tv, 50), 0);
    XQ_EQ_I64(XTreeView_columnAt(tv, 150), 1);
    XQ_EQ_I64(XTreeView_columnAt(tv, -1), -1);

    /* 行几何：表头占 20px，行高 24（y = 20 + row*24 - 滚动偏移）。 */
    r = XTreeView_visualRect(tv, 0, 0);
    XQ_CHECK(r.x == 0 && r.y == 20 && r.width == 100 && r.height == 24);
    r = XTreeView_visualRect(tv, 1, 1);
    XQ_CHECK(r.x == 100 && r.y == 44 && r.height == 24);
    /* P2-36（2026-11-13）迁移：rowAt → indexAt 模型索引口径（行号取
       outRow；XTreeView 的 indexAt 不用 x、恒回列 0，与旧 rowAt 的
       y 向除法在有效行/表头区两分支等价）。 */
    {
        int rowAtRow = -1;
        int rowAtCol = -1;
        (void)XAbstractItemView_indexAt_base(&tv->m_base, 0, 30,
                                        &rowAtRow, &rowAtCol);
        XQ_EQ_I64(rowAtRow, 0);
        (void)XAbstractItemView_indexAt_base(&tv->m_base, 0, 60,
                                        &rowAtRow, &rowAtCol);
        XQ_EQ_I64(rowAtRow, 1);
        (void)XAbstractItemView_indexAt_base(&tv->m_base, 0, 5,
                                        &rowAtRow, &rowAtCol);
        XQ_EQ_I64(rowAtRow, -1); /* 表头区不命中行。 */
    }

    /* 列隐藏：隐藏列不参与 x 向累计（宽度按 0 计）。 */
    XTreeView_setColumnHidden(tv, 0, true);
    XQ_CHECK(XTreeView_isColumnHidden(tv, 0));
    XQ_EQ_I64(XTreeView_columnViewportPosition(tv, 1), 0);
    r = XTreeView_visualRect(tv, 0, 0);
    XQ_CHECK(r.width == 0 && r.height == 0);
    XTreeView_hideColumn(tv, 2);
    XQ_CHECK(XTreeView_isColumnHidden(tv, 2));
    XTreeView_showColumn(tv, 2);
    XQ_CHECK(!XTreeView_isColumnHidden(tv, 2));
    XTreeView_showColumn(tv, 0);
    XQ_CHECK(!XTreeView_isColumnHidden(tv, 0));
    /* 〔2026-11-21 主线程 Qt 对齐〕越界列**被拒绝**（Qt：
     * QTreeView::hideColumn/showColumn 对 `column >= header->count()`
     * 直接 return，qtreeview.cpp:524-529；isColumnHidden 越界读回 false，
     * qtreeview.cpp:515-518）⇒ 本库模型 3 列 ⇒ 列 3 及以上是越界。
     * 此前本库越界列会「扩表后落位」被记成隐藏 ⇒ 与 Qt 相反。 */
    XTreeView_setColumnHidden(tv, 3, true);
    XQ_CHECK(!XTreeView_isColumnHidden(tv, 3));
    XTreeView_setColumnHidden(tv, 99, true);
    XQ_CHECK(!XTreeView_isColumnHidden(tv, 99));
    /* 越界拒绝不得影响既有列状态。 */
    XQ_CHECK(!XTreeView_isColumnHidden(tv, 1));

    /* 表头挂接（对标 setHeader/header）：**接管语义**（Qt 同）——新表头
       setParent(this) 随视图析构；headerHidden 镜像可见性（内建缺省表头
       恒隐藏——本库表头带自绘）。 */
    header = XHeaderView_create(NULL, 0, 0); /* 0=水平。 */
    XQ_REQUIRE(header != NULL);
    XTreeView_setHeader(tv, header);
    XQ_CHECK(XTreeView_header(tv) == header);
    XQ_CHECK(XWidget_parentWidget((XWidget*)header) == (XWidget*)tv);
    XQ_CHECK(!XHeaderView_isFirstSectionMovable(header)); /* Qt :283 */
    XTreeView_setHeaderHidden(tv, true);
    XQ_CHECK(XTreeView_isHeaderHidden(tv));
    XQ_CHECK(XWidget_isHidden((XWidget*)header));
    XTreeView_setHeaderHidden(tv, false);
    XQ_CHECK(!XWidget_isHidden((XWidget*)header));
    /* 行几何随表头显隐变化。 */
    r = XTreeView_visualRect(tv, 0, 0);
    XQ_EQ_I64(r.y, 20);
    XTreeView_setHeaderHidden(tv, true);
    r = XTreeView_visualRect(tv, 0, 0);
    XQ_EQ_I64(r.y, 0);
    /* 方向非水平（1=垂直）的表头被拒（Qt 断言水平方向的收敛）。 */
    {
        XHeaderView* vh = XHeaderView_create(NULL, 0, 1);
        XQ_REQUIRE(vh != NULL);
        XTreeView_setHeader(tv, vh);
        XQ_CHECK(XTreeView_header(tv) == header);
        XClassDelete((XClass*)vh);
    }
    /* setHeader(NULL) 是空操作（Qt `if (header == d->header || !header)
       return;`）：原表头保持挂接，视图不悬垂也不回退。表头归视图所有，
       此处**不**再手工释放（随 tv 析构级联删除）。 */
    XTreeView_setHeader(tv, NULL);
    XQ_CHECK(XTreeView_header(tv) == header);

    /* indexAbove/indexBelow：平铺行序 row∓1。 */
    XQ_EQ_I64(XTreeView_indexAbove(tv, 2), 1);
    XQ_EQ_I64(XTreeView_indexAbove(tv, 0), -1);
    XQ_EQ_I64(XTreeView_indexBelow(tv, 0), 1);
    XQ_EQ_I64(XTreeView_indexBelow(tv, 2), -1);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/** @brief 行隐藏、属性往返与父子所有权。 */
XQ_TEST(XTreeView, rowHiddenPropsAndOwnership)
{
    XWidget* host = XWidget_create(NULL, 0);
    XTreeView* tv;
    XAbstractItemModel* m;
    XQ_REQUIRE(host != NULL);

    tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, host, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(tv != NULL && m != NULL);
    XQ_CHECK(XWidget_parentWidget((XWidget*)tv) == host);
    XQ_CHECK(XWidget_isAncestorOf(host, (XWidget*)tv));

    XWidget_resize((XWidget*)tv, 200, 120);
    XAbstractItemModel_setDimension(m, 3, 1);
    XAbstractItemView_setModel_base(&tv->m_base, m);

    /* 行隐藏（Qt setRowHidden/isRowHidden）；越界与负值安全。 */
    XQ_CHECK(!XTreeView_isRowHidden(tv, 1));
    XTreeView_setRowHidden(tv, 1, true);
    XQ_CHECK(XTreeView_isRowHidden(tv, 1));
    XQ_CHECK(!XTreeView_isRowHidden(tv, 9));
    XQ_CHECK(!XTreeView_isRowHidden(tv, -1));
    XTreeView_setRowHidden(tv, 1, false);
    XQ_CHECK(!XTreeView_isRowHidden(tv, 1));

    /* 状态属性往返。 */
    XTreeView_setExpandsOnDoubleClick(tv, false);
    XQ_CHECK(!XTreeView_expandsOnDoubleClick(tv));
    XTreeView_setItemsExpandable(tv, false);
    XQ_CHECK(!XTreeView_itemsExpandable(tv));
    XTreeView_setRootIsDecorated(tv, false);
    XQ_CHECK(!XTreeView_rootIsDecorated(tv));
    XTreeView_setUniformRowHeights(tv, true);
    XQ_CHECK(XTreeView_uniformRowHeights(tv));
    XTreeView_setAnimated(tv, true);
    XQ_CHECK(XTreeView_isAnimated(tv));
    XTreeView_setWordWrap(tv, true);
    XQ_CHECK(XTreeView_wordWrap(tv));
    XTreeView_setAllColumnsShowFocus(tv, true);
    XQ_CHECK(XTreeView_allColumnsShowFocus(tv));
    /* P2-37/38（2026-11-13）：setSelectionRectVisible/isSelectionRectVisible
       往返断言已随 API 删除（状态仅存无消费，删后无可观察行为）。 */
    XTreeView_setTreePosition(tv, -1);
    XQ_EQ_I64(XTreeView_treePosition(tv), -1);
    XTreeView_setAutoExpandDelay(tv, 300);
    XQ_EQ_I64(XTreeView_autoExpandDelay(tv), 300);
    XTreeView_setRowHeight(tv, 20);
    XQ_EQ_I64(XTreeView_rowHeight(tv), 20);

    /* 视图不拥有模型：模型由调用方释放（Qt 同）。 */
    XClassDelete((XClass*)host);
    XClassDelete((XClass*)m);
}

/** @brief setModel 复位展开/行隐藏（**列隐藏/列宽保留**——Qt 6.8.3 探针）。
 *
 *  对齐 Qt 6.8.3 qtreeview.cpp:1129-1189：QTreeView::setModel 清
 *  viewItems/expandedIndexes/hiddenIndexes（**行级**）并
 *  header->setModel(model)；**表头段尺寸与列隐藏态保留**
 *  （QHeaderView::setModel 不清 sectionItems）。本机 Qt 6.8.3 offscreen
 *  探针实测（2026-11-21）：换模型（含列数 3→5）后 col0 宽 123、
 *  col1 隐藏态原样保留；同模型重复设置首行早退（状态保持）。
 */
XQ_TEST(XTreeView, setModelClearsViewState)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m1 = XAbstractItemModel_create();
    XAbstractItemModel* m2 = XAbstractItemModel_create();
    XQ_REQUIRE(tv != NULL && m1 != NULL && m2 != NULL);

    XWidget_resize((XWidget*)tv, 300, 120);
    XAbstractItemModel_setDimension(m1, 3, 3);
    XAbstractItemModel_setDimension(m2, 2, 2);
    XAbstractItemView_setModel_base(&tv->m_base, m1);

    /* 建立非缺省视图状态。 */
    XTreeView_expand(tv, 1);
    XTreeView_setRowHidden(tv, 2, true);
    XTreeView_setColumnHidden(tv, 1, true);
    XTreeView_setColumnWidth(tv, 0, 77);
    XQ_CHECK(XTreeView_isExpanded(tv, 1));
    XQ_CHECK(XTreeView_isRowHidden(tv, 2));
    XQ_CHECK(XTreeView_isColumnHidden(tv, 1));
    XQ_EQ_I64(XTreeView_columnWidth(tv, 0), 77);

    /* 同模型重复设置：Qt 首行早退 ⇒ 状态保持。 */
    XAbstractItemView_setModel_base(&tv->m_base, m1);
    XQ_CHECK(XTreeView_isExpanded(tv, 1));
    XQ_CHECK(XTreeView_isRowHidden(tv, 2));
    XQ_CHECK(XTreeView_isColumnHidden(tv, 1));
    XQ_EQ_I64(XTreeView_columnWidth(tv, 0), 77);

    /* 换模型：**行级**状态复位（展开/行隐藏）；**列级**状态保留
       （列隐藏/列宽）——Qt 6.8.3 探针真值（基类当前索引/选择复位已有
       独立用例覆盖）。 */
    XAbstractItemView_setModel_base(&tv->m_base, m2);
    XQ_CHECK(XAbstractItemView_model(&tv->m_base) == m2);
    XQ_CHECK(!XTreeView_isExpanded(tv, 1));
    XQ_CHECK(!XTreeView_isRowHidden(tv, 2));
    XQ_CHECK(XTreeView_isColumnHidden(tv, 1));
    XQ_EQ_I64(XTreeView_columnWidth(tv, 0), 77);

    /* 换到列数更少的模型：多出的列（col2）状态丢弃，保留列不动
       （Qt 段重建同口径）。 */
    XQ_CHECK(!XTreeView_isColumnHidden(tv, 2));

    /* reset 虚槽：同 Qt 6.8.3 `QTreeView::reset()`——清展开/行隐藏，
       **表头段状态保留**（qheaderview.cpp:1761-1770 刻意不 clear）。 */
    XTreeView_expand(tv, 0);
    XTreeView_setRowHidden(tv, 0, true);
    XAbstractItemView_reset(&tv->m_base);
    XQ_CHECK(!XTreeView_isExpanded(tv, 0));
    XQ_CHECK(!XTreeView_isRowHidden(tv, 0));
    XQ_CHECK(XTreeView_isColumnHidden(tv, 1));
    XQ_EQ_I64(XTreeView_columnWidth(tv, 0), 77);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m1);
    XClassDelete((XClass*)m2);
}

/* ==================== resizeColumnToContents（P0-72） ==================== */

/** @brief 按内容调整列宽：文本宽度测算、隐藏行不参与、越界早退。
 *
 *  [P0-72 2026-11-12] 此前是空操作桩（`(void)column;` + 一次全量重绘），
 *  列宽不变；现移植 XTableView 同族先例（跳过隐藏行 + XPainter_textWidth
 *  + 两侧内容边距），测算源与绘制源同为模型 data（桥模型口径）。 */
XQ_TEST(XTreeView, resizeColumnToContents)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    int wide;
    int narrow;
    XQ_REQUIRE(tv != NULL && m != NULL);

    /* 视口要够宽：未显式设宽的列按“自动铺满”均摊，宽 0 时列宽恒 0。 */
    XWidget_resize((XWidget*)tv, 400, 200);
    XAbstractItemModel_setDimension(m, 3, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "short");
    XAbstractItemModel_setData_2(m, 1, 0, "a considerably longer cell text");
    XAbstractItemModel_setData_2(m, 2, 0, "mid");
    XAbstractItemView_setModel_base(&tv->m_base, m);

    /* 未显式设宽前 columnWidth 为 0（自动铺满哨兵）。 */
    XQ_EQ_I64(XTreeView_columnWidth(tv, 0), 0);

    XTreeView_resizeColumnToContents(tv, 0);
    wide = XTreeView_columnWidth(tv, 0);
    /* 列 0 内容左缘 = indentation(20)+12、右内边距 4 ⇒ 下限 36；
     * 最长行文本必有正宽，故严格大于 36。 */
    XQ_CHECK(wide > 36);

    /* 隐藏最长行后重算应变窄（隐藏行占高 0，不参与测算）。 */
    XTreeView_setRowHidden(tv, 1, true);
    XTreeView_resizeColumnToContents(tv, 0);
    narrow = XTreeView_columnWidth(tv, 0);
    XQ_CHECK(narrow > 36);
    XQ_CHECK(narrow < wide);

    /* 越界列：早退不改列宽。 */
    XTreeView_resizeColumnToContents(tv, 5);
    XQ_EQ_I64(XTreeView_columnWidth(tv, 0), narrow);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== resizeColumnToContents 表头文本参与取最大（2026-11-22） ==================== */

/**
 * @brief resizeColumnToContents 必须把表头文本宽纳入每列取最大（对齐 Qt
 *        6.8 qtreeview.cpp:2652-2660）。
 * @details Qt 原文：
 *          `d->executePostedLayout();
 *           if (column < 0 || column >= d->header->count()) return;
 *           int contents = sizeHintForColumn(column);
 *           int header = d->header->isHidden() ? 0 : d->header->sectionSizeHint(column);
 *           d->header->resizeSection(column, qMax(contents, header));`
 *          本库表头对象恒隐藏（表头带由视图自绘）⇒ m_headerHidden=false 时
 *          取 XHeaderView_sectionSizeHint（对标 qheaderview.cpp:527-541，
 *          经样式 CT_HeaderSection 测文本 + 钳制 [min,max]）。本例构造
 *          「极短单元格文本 + 极长表头文本」，断言列宽跟随表头 hint 而非
 *          单元格文本宽；同时断言内建表头已按 setModel 的
 *          `d->header->setModel(model)`（qtreeview.cpp:196）同步段数。
 * @note   与 XTableView 的同名用例（XTableView.resizeColumnIncludesHeaderText）
 *         同构；XTreeView 的表头文本来自模型 headerData（QTreeWidget 风格
 *         的 m_headerLabels 不进桥模型，属登记的有界差异）。
 */
XQ_TEST(XTreeView, resizeColumnIncludesHeaderText)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XHeaderView* hh;
    XFont font;
    int cellOnly;
    int headerHint;
    int finalWidth;
    XQ_REQUIRE(tv != NULL && m != NULL);

    XWidget_resize((XWidget*)tv, 480, 240);
    XAbstractItemModel_setDimension(m, 3, 2);
    /* 单元格文本极短 ⇒ content 侧远小于表头文本宽。 */
    XAbstractItemModel_setData_2(m, 0, 0, "A");
    XAbstractItemModel_setData_2(m, 1, 0, "B");
    XAbstractItemModel_setData_2(m, 2, 0, "C");
    XAbstractItemModel_setHeaderData_2(
        m, 0, 0, "This is a very long header label for column zero");
    XAbstractItemModel_setHeaderData_2(m, 1, 0, "H1");

    /* 走派生 setModel：模型下发视图 + 表头（Qt qtreeview.cpp:196）。 */
    XAbstractItemView_setModel_base(&tv->m_base, m);
    hh = XTreeView_header(tv);
    XQ_REQUIRE(hh != NULL);
    /* 表头段数随模型列数（此前外借表头无模型，sectionSizeHint 恒 -1）。 */
    XQ_EQ_I64(XHeaderView_count(hh), 2);
    XQ_EQ_I64(XAbstractItemModel_columnCount(m), 2);

    /* 单元格侧基线（文本宽 + 左右各 4px），用于对照区分力。 */
    font = XWidget_font((const XWidget*)tv);
    cellOnly = XPainter_textWidth(&font, "A") + 2 * 4;
    XClassDeinit((XClass*)&font);
    headerHint = XHeaderView_sectionSizeHint(hh, 0);
    XQ_CHECK_MSG(headerHint > cellOnly,
                 "表头 hint(%d) 应明显大于单元格文本宽+边距(%d)，否则本例失去区分力",
                 headerHint, cellOnly);

    XTreeView_resizeColumnToContents(tv, 0);
    finalWidth = XTreeView_columnWidth(tv, 0);
    /* Qt qMax(contents, header)：表头更大时列宽由它决定。 */
    XQ_CHECK_MSG(finalWidth >= headerHint,
                 "finalWidth(%d) 必须 >= 表头 sectionSizeHint(%d)",
                 finalWidth, headerHint);
    XQ_CHECK_MSG(finalWidth > cellOnly + 20,
                 "finalWidth(%d) 应跟随长表头而非短单元格内容(%d)",
                 finalWidth, cellOnly);

    /* 对照列 1：短表头 + 无单元格文本 ⇒ 列宽远小于列 0（逐列独立取最大）。 */
    XTreeView_resizeColumnToContents(tv, 1);
    XQ_CHECK_MSG(XTreeView_columnWidth(tv, 1) < headerHint,
                 "短表头列宽(%d) 应远小于长表头列(%d) 的 hint(%d)",
                 XTreeView_columnWidth(tv, 1), headerHint, headerHint);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ============ [L4876] resizeContentsPrecision 三档真消费（2026-12-01） ============ */

/**
 * @brief resizeColumnToContents 的采样量读表头可配置精度（写死 1000 的
 *        红面对照）：-1 全量 / >0 尾锚窗截 N / ==0 视口窗
 *        （qtreeview.cpp:2946
 *        `maximumProcessRows = d->header->resizeContentsPrecision()`）。
 * @details 夹具：视口 200×120（表头 20 ⇒ 内容区高 100，行高 24 ⇒ 行
 *          0..4 可见，ve=4）、10 行单列；行 0~4 窄文本 "A"、行 5~9 宽文
 *          本（64×"W"，远超表头 minimumSectionSize 的字度量钳制宽——窄
 *          行三档都会被钳到同一最小段宽，宽行才能拉开差距）⇒ 档位可分辨：
 *            -1：全量（行 0..9 含宽行 5..9）⇒ 列宽大；
 *            缺省 1000（>0 档）：尾锚窗 [0,ve=4]（qtreeview.cpp:2951-2963
 *               锚最后可见行、start=max(0,end-N)）⇒ 只采可视窄行 ⇒ 列宽
 *               小——宽行 5..9 在最后可见行之下，Qt 的上/下交替扩展
 *               （:2980-3013）未做不采样（登记第二步）；旧行为（>0 档自
 *               首行起采样 N 行，N=1000 覆盖全量）采到宽行 ⇒ 与 -1 同宽，
 *               下方 wDefault < wMinus1 即红；
 *            2  ⇒ 尾锚窗 [2,4] 截 2 ⇒ 实测行 2..3（窄）⇒ 列宽小（最小
 *               段宽钳制）；
 *            0  ⇒ 视口窗 [首行..最后可见行]（滚动 0 时即行 0..4，全窄）
 *                 ⇒ 列宽小——宽行在视口之外不被采样（==0 档「自视口底
 *                 向上累退」的窗口语义，qtreeview.cpp:2955-2961）。
 *          改前写死 1000：-1/0/2 三档全部按 1000 截 ⇒ 全量采样 ⇒ 与
 *          缺省列宽逐位相同 = 红。
 */
XQ_TEST(XTreeView, resizeColumnPrecisionThreeTiers)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XHeaderView* hh;
    int wDefault;
    int wMinus1;
    int wTwo;
    int wZero;
    int r;
    char wide[80];
    XQ_REQUIRE(tv != NULL && m != NULL);
    XWidget_resize((XWidget*)tv, 200, 120);
    XAbstractItemModel_setDimension(m, 10, 1);
    XAbstractItemModel_setHeaderData_2(m, 0, 0, "H"); /* 表头不主导列宽。 */
    for (r = 0; r < 5; ++r)
        XAbstractItemModel_setData_2(m, r, 0, "A"); /* 窄行 0~4。 */
    for (r = 0; r < 64; ++r) wide[r] = 'W';
    wide[64] = 0;
    for (r = 5; r < 10; ++r)
        XAbstractItemModel_setData_2(m, r, 0, wide); /* 宽行 5~9。 */
    XAbstractItemView_setModel_base(&tv->m_base, m);
    hh = XTreeView_header(tv);
    XQ_REQUIRE(hh != NULL);
    XQ_EQ_I64(XHeaderView_resizeContentsPrecision(hh), 1000); /* 缺省。 */

    /* 缺省 1000（>0 档尾锚窗 [0,ve=4]）⇒ 只采可视窄行 ⇒ 列宽小。 */
    XTreeView_resizeColumnToContents(tv, 0);
    wDefault = XTreeView_columnWidth(tv, 0);

    /* -1：不截断 ⇒ 10 行全采（宽行 5..9 参与）⇒ 列宽大。 */
    XHeaderView_setResizeContentsPrecision(hh, -1);
    XQ_EQ_I64(XHeaderView_resizeContentsPrecision(hh), -1);
    XTreeView_resizeColumnToContents(tv, 0);
    wMinus1 = XTreeView_columnWidth(tv, 0);
    /* [L4881 2026-12-10] 缺省 1000 走 >0 档尾锚窗 [0,ve=4]：宽行 5..9 在
     * 最后可见行之下不采样（Qt 交替扩展 ：2980-3013 未做——登记）⇒ 严格
     * 小于全量。旧行为（>0 档自首行起采样、N 足够大即全量）两值同宽 ⇒ 红。 */
    XQ_CHECK_MSG(wDefault < wMinus1,
                 "precision=1000 尾锚窗只采可视行（%d）应小于全量（%d）",
                 wDefault, wMinus1);

    /* >0：截 N ⇒ 尾锚窗 [2,4]（锚最后可见行 4）截 2 ⇒ 实测行 2..3（窄）
     * ⇒ 列宽明显小于全量。 */
    XHeaderView_setResizeContentsPrecision(hh, 2);
    XTreeView_resizeColumnToContents(tv, 0);
    wTwo = XTreeView_columnWidth(tv, 0);
    XQ_CHECK_MSG(wTwo < wMinus1,
                 "precision=2 只采窄行（%d）应小于全量宽（%d）", wTwo, wMinus1);

    /* ==0：视口窗采样（滚动 0 ⇒ 行 0..4 可见，全窄）⇒ 与截 2 同小，
     * 小于全量（宽行 5..9 在视口外不被采样）。 */
    XHeaderView_setResizeContentsPrecision(hh, 0);
    XTreeView_resizeColumnToContents(tv, 0);
    wZero = XTreeView_columnWidth(tv, 0);
    XQ_CHECK_MSG(wZero < wMinus1,
                 "precision=0 视口窗只采可见窄行（%d）应小于全量宽（%d）",
                 wZero, wMinus1);
    XQ_CHECK_MSG(wZero == wTwo,
                 "precision=0 窗内行（0..4 窄）与截 2 尾锚窗实测行（2..3 窄）"
                 "的最大宽一致（%d vs %d）",
                 wZero, wTwo);

    /* 还原缺省：列宽回到基线（差异由精度驱动，不是控件坏了）。 */
    XHeaderView_setResizeContentsPrecision(hh, 1000);
    XTreeView_resizeColumnToContents(tv, 0);
    XQ_EQ_I64(XTreeView_columnWidth(tv, 0), wDefault);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ============ [L4881] >0 档采样窗尾锚定（2026-12-10） ============ */

/**
 * @brief >0 档采样窗锚定最后可见行、向后截 N（对标 qtreeview.cpp:2949-2963），
 *        杀死旧行为「起点恒 0、采前 N 行」。
 * @details Qt 原文（qtreeview.cpp:2946-2964 实文）：
 *          `const int maximumProcessRows = d->header->resizeContentsPrecision();
 *           int offset = 0;
 *           int start = d->firstVisibleItem(&offset);
 *           int end = d->lastVisibleItem(start, offset);
 *           if (start < 0 || end < 0 || end == viewItems.size() - 1) {
 *               end = viewItems.size() - 1;
 *               ...
 *               } else {
 *                   start = qMax(0, end - maximumProcessRows);
 *               }`
 *          主循环（:2969-2978）自 start 向下、:2976 rowsProcessed==N 收口
 *          ⇒ 实测集 [end-N, end-1]。
 *          夹具一：视口 200×120（表头 20 ⇒ 内容高 100、行高 24 ⇒ 行 0..4
 *          可见，ve=4）、10 行单列；行 0..1 窄 / 行 2..3 宽（64×'W'）/
 *          行 4..9 窄（行 4..9 把「错锚最后行 9」与「锚最后可见行 4」分开）：
 *            precision=2 ⇒ 窗 [2,4]、截 2 ⇒ 实测行 2..3（宽）⇒ 与 -1 全量
 *              同宽；旧行为实测行 0..1（窄）⇒ 红；错锚行 9 ⇒ 窗 [7,9]
 *              实测行 7..8（窄）⇒ 红；
 *            precision=1 ⇒ 窗 [3,4]、截 1 ⇒ 实测行 3（宽）⇒ 与 -1 同宽；
 *              旧行为实测行 0（窄）⇒ 红。
 *          夹具二（无可见回落最后行，:2951 start<0||end<0 支）：视口
 *          200×20（表头 20 ⇒ 内容高 0 ⇒ 无可见行）、行 8 宽其余窄：
 *            precision=2 ⇒ endRow=9、start=max(0,9-2)=7 ⇒ 窗 [7,9]、截 2
 *              ⇒ 实测行 7..8（含宽行 8）⇒ 与 -1 全量同宽；旧行为实测行
 *              0..1（窄）⇒ 红。
 *          登记差异：Qt 可视窗未触底时「可视窗为锚 + 上/下交替扩展补足
 *          N 行」（:2980-3013）本库未做——最后可见行之下的行 >0 档不采样。
 */
XQ_TEST(XTreeView, resizeColumnAboveZeroAnchorsTailWindow)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XHeaderView* hh;
    int wAll;
    int wP2;
    int wP1;
    int r;
    char wide[80];
    XQ_REQUIRE(tv != NULL && m != NULL);
    XWidget_resize((XWidget*)tv, 200, 120);
    XAbstractItemModel_setDimension(m, 10, 1);
    XAbstractItemModel_setHeaderData_2(m, 0, 0, "H"); /* 表头不主导列宽。 */
    for (r = 0; r < 2; ++r)
        XAbstractItemModel_setData_2(m, r, 0, "A"); /* 窄行 0..1。 */
    for (r = 0; r < 64; ++r) wide[r] = 'W';
    wide[64] = 0;
    for (r = 2; r < 4; ++r)
        XAbstractItemModel_setData_2(m, r, 0, wide); /* 宽行 2..3。 */
    for (r = 4; r < 10; ++r)
        XAbstractItemModel_setData_2(m, r, 0, "A"); /* 窄行 4..9（含视口外）。 */
    XAbstractItemView_setModel_base(&tv->m_base, m);
    hh = XTreeView_header(tv);
    XQ_REQUIRE(hh != NULL);

    /* -1 全量基线：宽行 2..3 参与 ⇒ 列宽大。 */
    XHeaderView_setResizeContentsPrecision(hh, -1);
    XTreeView_resizeColumnToContents(tv, 0);
    wAll = XTreeView_columnWidth(tv, 0);

    /* precision=2：窗 [2,4]、截 2 ⇒ 实测行 2..3（宽）⇒ 与全量同宽。 */
    XHeaderView_setResizeContentsPrecision(hh, 2);
    XTreeView_resizeColumnToContents(tv, 0);
    wP2 = XTreeView_columnWidth(tv, 0);
    XQ_CHECK_MSG(wP2 == wAll,
                 "precision=2 尾锚窗应采到宽行 2..3（%d 与全量 %d 同宽）",
                 wP2, wAll);

    /* precision=1：窗 [3,4]、截 1 ⇒ 实测行 3（宽）⇒ 与全量同宽。 */
    XHeaderView_setResizeContentsPrecision(hh, 1);
    XTreeView_resizeColumnToContents(tv, 0);
    wP1 = XTreeView_columnWidth(tv, 0);
    XQ_CHECK_MSG(wP1 == wAll,
                 "precision=1 尾锚窗应采到宽行 3（%d 与全量 %d 同宽）",
                 wP1, wAll);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);

    /* 无可见行回落最后行（qtreeview.cpp:2951 start<0||end<0 支）。 */
    tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(tv != NULL && m != NULL);
    /* 表头带 20 ⇒ 内容高 0 ⇒ 无可见行。 */
    XWidget_resize((XWidget*)tv, 200, 20);
    XAbstractItemModel_setDimension(m, 10, 1);
    XAbstractItemModel_setHeaderData_2(m, 0, 0, "H");
    for (r = 0; r < 8; ++r)
        XAbstractItemModel_setData_2(m, r, 0, "A"); /* 窄行 0..7。 */
    XAbstractItemModel_setData_2(m, 8, 0, wide);    /* 宽行 8。 */
    XAbstractItemModel_setData_2(m, 9, 0, "A");     /* 窄行 9。 */
    XAbstractItemView_setModel_base(&tv->m_base, m);
    hh = XTreeView_header(tv);
    XQ_REQUIRE(hh != NULL);

    XHeaderView_setResizeContentsPrecision(hh, -1);
    XTreeView_resizeColumnToContents(tv, 0);
    wAll = XTreeView_columnWidth(tv, 0);

    /* precision=2：endRow=9、start=max(0,9-2)=7 ⇒ 窗 [7,9]、截 2 ⇒ 实测
     * 行 7..8（含宽行 8）⇒ 与全量同宽。旧行为（起点恒 0）实测行 0..1
     * （窄）⇒ 红；回落错成首行窗同红。 */
    XHeaderView_setResizeContentsPrecision(hh, 2);
    XTreeView_resizeColumnToContents(tv, 0);
    wP2 = XTreeView_columnWidth(tv, 0);
    XQ_CHECK_MSG(wP2 == wAll,
                 "无可见行回落最后行：窗 [7,9] 应采到宽行 8（%d 与全量 %d 同宽）",
                 wP2, wAll);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== QTreeView::doItemsLayout 覆写（2026-11-22） ==================== */

/**
 * @brief doItemsLayout 后滚动范围同步（对齐 QTreeView::doItemsLayout +
 *        本库「几何惰性计算」落点）。
 * @details Qt 原文（qtreeview.cpp:2160-2185）：
 *          `void QTreeView::doItemsLayout() { Q_D(QTreeView);
 *           ...清失效 expanded/hidden 索引...
 *           d->viewItems.clear();
 *           QModelIndex parent = d->root;
 *           if (d->model->hasChildren(parent)) d->layout(-1);
 *           QAbstractItemView::doItemsLayout();
 *           d->header->doItemsLayout();
 *           d->updateAccessibility(); }`
 *          本库无 viewItems 扁平缓存（paint/indexAt 按模型行 + 展开/隐藏
 *          表惰性推几何）⇒ 同位几何事实 = 滚动条最大值按当前逐行行高 /
 *          隐藏行重算（XTreeView.c 的 VXTreeView_doItemsLayout →
 *          xtvw_updateScrollRange）。旧实现无覆写 ⇒ 基类只做一次全量
 *          update，模型维度变化后滚动范围滞留旧值。
 * @note   夹具：2 行 1 列、视口 120×50、缺省行高 24、表头带 20 ⇒
 *         内容高 68、vMax=18；维度改 4 行后只经 doItemsLayout 才变 66。
 */
XQ_TEST(XTreeView, doItemsLayoutSyncsScrollRange)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XScrollBar* vsb;
    int rowH;
    int headerH = 20; /* XTREEVIEW_HEADER_H（与 XTableView 用例同口径）。 */
    XQ_REQUIRE(tv != NULL && m != NULL);

    XAbstractItemModel_setDimension(m, 2, 1);
    /* 走派生 setModel（顺带建立表头模型，几何不受影响）。 */
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XWidget_resize((XWidget*)tv, 120, 50);
    vsb = XAbstractScrollArea_verticalScrollBar(
        (XAbstractScrollArea*)tv);
    XQ_REQUIRE(vsb != NULL);
    rowH = XTreeView_rowHeight(tv);
    XQ_CHECK(rowH > 0);

    /* 布局入口建立基线：内容 = 表头带 + 2×行高 ⇒ vMax = 68 − 50。 */
    XAbstractItemView_doItemsLayout(&tv->m_base);
    XQ_EQ_I64(XScrollBar_maximum(vsb), headerH + 2 * rowH - 50);

    /* 只改模型维度（结构信号只置脏，不重算滚动范围）⇒ 范围保持旧值，
     * 证明下方断言确实由 doItemsLayout 覆写驱动。 */
    XAbstractItemModel_setDimension(m, 4, 1);
    XQ_EQ_I64(XScrollBar_maximum(vsb), headerH + 2 * rowH - 50);

    /* doItemsLayout ⇒ 滚动范围按当前行数重算。 */
    XAbstractItemView_doItemsLayout(&tv->m_base);
    XQ_EQ_I64(XScrollBar_maximum(vsb), headerH + 4 * rowH - 50);
    /* 必须真的变化（防「未重算但恰好等于旧值」假绿）。 */
    XQ_CHECK(XScrollBar_maximum(vsb) > headerH + 2 * rowH - 50);

    /* 隐藏行占高 0（与绘制/indexAt 同一可见行集合）：隐藏一行后
     * doItemsLayout 的范围再降一个行高。 */
    XTreeView_setRowHidden(tv, 0, true);
    XAbstractItemView_doItemsLayout(&tv->m_base);
    XQ_EQ_I64(XScrollBar_maximum(vsb), headerH + 3 * rowH - 50);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== 排序族（B13：sortByColumn 真排模型） ==================== */

/** @brief sortByColumn 缺省（未使能）态直接排模型。
 *
 *  对齐 Qt 6.8.3 qtreeview.cpp:2674-2685：先 setSortIndicator（改变指示
 *  段发 sortIndicatorChanged；同段同序早退不发），再在 !sortingEnabled 或
 *  同段同序时 model->sort(column, order)。本库收敛为直接调
 *  XAbstractItemModel_sort（虚槽分派）。[GAP-06 2026-11-24] 模型挂
 *  XStandardItemModel——基类 sort 缺省已改空操作（Qt 口径），视图排序
 *  由模型实现承载；本用例锁「视图路径 + 标准模型」仍有序。覆盖：升序、
 *  降序、**同值重复下发仍排**（旧实现在同值处早退，是本次缺口根因）、
 *  column=-1 自然序不动、column<-1 早退、越界列不排。 */
XQ_TEST(XTreeView, sortByColumnSortsModel)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = (XAbstractItemModel*)XStandardItemModel_create();
    XHeaderView* hh;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "c");
    XAbstractItemModel_setData_2(m, 1, 0, "a");
    XAbstractItemModel_setData_2(m, 2, 0, "b");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    hh = XTreeView_header(tv);
    XQ_REQUIRE(hh != NULL);

    /* 缺省关闭 ⇒ 立即排模型（升序 a,b,c）+ 表头指示器落位。 */
    XQ_CHECK(!XTreeView_isSortingEnabled(tv));
    XTreeView_sortByColumn(tv, 0, 0);
    XQ_EQ_I64(XHeaderView_sortIndicatorSection(hh), 0);
    XQ_EQ_I64(XHeaderView_sortIndicatorOrder(hh), 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "a");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "b");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "c");

    /* 降序：改指示段序 ⇒ 发信号（未接线）+ force-sort ⇒ c,b,a。 */
    XTreeView_sortByColumn(tv, 0, 1);
    XQ_EQ_I64(XHeaderView_sortIndicatorOrder(hh), 1);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "c");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "a");

    /* 同值重复下发（同段同序）：指示器早退不发信号，但 !sortingEnabled
     * 分支仍须排模型。先把模型全部打乱成升序 a,b,c，再同值下发降序应
     * 恢复 c,b,a——旧实现在此处 return，数据保持 a,b,c（本次缺口核心
     * 证据）。 */
    XAbstractItemModel_setData_2(m, 0, 0, "a");
    XAbstractItemModel_setData_2(m, 1, 0, "b");
    XAbstractItemModel_setData_2(m, 2, 0, "c");
    XTreeView_sortByColumn(tv, 0, 1);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "c");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "a");

    /* column=-1：清指示器（发信号 -1），模型 sort(-1) 早退 ⇒ 行数不变、
     * 数据保持当前序（Qt 注释「返回自然序」依赖模型实现；本库 sort 对
     * col<0 早退，故不重排）。 */
    XTreeView_sortByColumn(tv, -1, 0);
    XQ_EQ_I64(XHeaderView_sortIndicatorSection(hh), -1);
    XQ_EQ_I64(XHeaderView_sortIndicatorOrder(hh), 0);

    /* column<-1 早退：指示器不变。 */
    XTreeView_sortByColumn(tv, -2, 0);
    XQ_EQ_I64(XHeaderView_sortIndicatorSection(hh), -1);

    /* 越界列：指示器照落（Qt setSortIndicator 不校验列上界），模型 sort
     * 早退不排 ⇒ 数据保持。 */
    XTreeView_sortByColumn(tv, 9, 0);
    XQ_EQ_I64(XHeaderView_sortIndicatorSection(hh), 9);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "c");

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/** @brief setSortingEnabled 启用即排 + 表头 sortIndicatorChanged 信号链。
 *
 *  对齐 Qt qtreeview.cpp:835-851：enable 先点亮指示器 + 段可点击，按当前
 *  指示段 sortByColumn（此时 sortingEnabled 旧值 false ⇒ 立即排），再接
 *  sortIndicatorChanged，最后置位；之后点表头改指示器经 signal 触发排序。 */
XQ_TEST(XTreeView, sortingEnabledAndSignalChain)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    /* [GAP-06] 标准模型承载排序（基类 sort 缺省 = 空操作）。 */
    XAbstractItemModel* m = (XAbstractItemModel*)XStandardItemModel_create();
    XHeaderView* hh;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "b");
    XAbstractItemModel_setData_2(m, 1, 0, "c");
    XAbstractItemModel_setData_2(m, 2, 0, "a");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    hh = XTreeView_header(tv);
    XQ_REQUIRE(hh != NULL);

    /* 缺省：段不可点击、指示器不显示。 */
    XQ_CHECK(!XHeaderView_sectionsClickable(hh));
    XQ_CHECK(!XHeaderView_isSortIndicatorShown(hh));

    /* 先设表头指示段（启用前不排序），再 enable ⇒ 按该段立即排升序。 */
    XHeaderView_setSortIndicator(hh, 0, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "b"); /* 未排 */
    XTreeView_setSortingEnabled(tv, true);
    XQ_CHECK(XTreeView_isSortingEnabled(tv));
    XQ_CHECK(XHeaderView_sectionsClickable(hh));
    XQ_CHECK(XHeaderView_isSortIndicatorShown(hh));
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "a");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "c");

    /* 已使能态：改指示器经 sortIndicatorChanged 接线排模型（降序 c,b,a）。 */
    XHeaderView_setSortIndicator(hh, 0, 1);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "c");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "a");

    /* 关闭：段不可点击、指示器不显示；此后改指示器不再驱动排序。 */
    XTreeView_setSortingEnabled(tv, false);
    XQ_CHECK(!XTreeView_isSortingEnabled(tv));
    XQ_CHECK(!XHeaderView_sectionsClickable(hh));
    XQ_CHECK(!XHeaderView_isSortIndicatorShown(hh));
    XAbstractItemModel_setData_2(m, 0, 0, "z");
    XHeaderView_setSortIndicator(hh, 0, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "z");

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/** @brief 换表头后按当前开关重建排序接线（Qt qtreeview.cpp:295）。 */
XQ_TEST(XTreeView, headerSortingReconnect)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    /* [GAP-06] 标准模型承载排序（基类 sort 缺省 = 空操作）。 */
    XAbstractItemModel* m = (XAbstractItemModel*)XStandardItemModel_create();
    XHeaderView* ext;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "b");
    XAbstractItemModel_setData_2(m, 1, 0, "c");
    XAbstractItemModel_setData_2(m, 2, 0, "a");
    XAbstractItemView_setModel_base(&tv->m_base, m);

    ext = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(ext != NULL);
    XTreeView_setSortingEnabled(tv, true);
    XTreeView_setHeader(tv, ext);
    XQ_CHECK(XTreeView_header(tv) == ext);
    XQ_CHECK(XTreeView_isSortingEnabled(tv));
    XQ_CHECK(XHeaderView_isSortIndicatorShown(ext));
    XQ_CHECK(XHeaderView_sectionsClickable(ext));
    /* 新表头改指示段 ⇒ 经重建的 sortIndicatorChanged 接线排模型（升序）。 */
    XHeaderView_setSortIndicator(ext, 0, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "a");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "c");

    /* 换表头：旧外部表头父为本视图 ⇒ **被 delete**（Qt qtreeview.cpp:277-
     * 278）；用 destroyed 探针确认，并把排序驱动切到新表头。 */
    {
        XObject* probe = XObject_create();
        XQ_REQUIRE(probe != NULL);
        g_tvExtDestroyed = 0;
        XObject_connect((XObject*)ext, XSignal(XObject_destroyed_signal),
                        probe, xqTv_destroyedSlot, XConnectionType_Direct);
        {
            XHeaderView* ext2 = XHeaderView_create(NULL, 0, 0);
            XQ_REQUIRE(ext2 != NULL);
            XTreeView_setHeader(tv, ext2);
            XQ_CHECK(g_tvExtDestroyed == 1); /* 旧表头已随接管删除 */
            XQ_CHECK(XTreeView_header(tv) == ext2);
            XHeaderView_setSortIndicator(ext2, 0, 1);
            XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "c");
            XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "a");
        }
        XClassDelete((XClass*)probe);
    }

    /* setHeader(NULL) 空操作：表头保持 ext2（归视图所有），不重建缺省头。 */
    XTreeView_setHeader(tv, NULL);
    XQ_CHECK(XTreeView_header(tv) != NULL);

    XClassDelete((XClass*)tv); /* 级联释放 ext2 */
    XClassDelete((XClass*)m);
}

/* ==================== B18：wordWrap / allColumnsShowFocus 真消费 ====================
 * 对齐依据（Qt 6.8.3 源 + 本机 Qt 6.8.0 offscreen 探针）：
 * - `QTreeView::setWordWrap`（qtreeview.cpp:924-937）置 wrapItemText；
 *   `QAbstractItemView::initViewItemOption`（qabstractitemview.cpp:3926-3927）
 *   给 option 置 `WrapText`，委托按列宽用 QTextLayout 断行
 *   （qitemdelegate.cpp:609-651 / qcommonstyle.cpp:973-1043）。
 *   探针：QTreeView 列宽 80 长文本行 wrap on/off 的 rowHeight 与
 *   visualRect 高**均 18 不增高**（qtreeview.cpp:3022 起 indexRowSizeHint，
 *   换行 TODO 注释在 :3057-3060）；本框架按任务书口径补齐行高自适应（与
 *   XTableView 的 heightHintForIndex 该 TODO 同口径），属登记超集。
 * - `QTreeView::setAllColumnsShowFocus`（qtreeview.cpp:896-903）+ drawRow
 *   （:1693-1726/1855-1876）：持焦且 current 落在可见列时整行画
 *   PE_FrameFocusRect；探针：false 时 focus rect 仅覆盖当前格
 *   x=100..199，true 时覆盖整行 x=0..297（视口 298）。本框架 false 路径
 *   保持既有当前行高亮（自绘不经委托，无 Qt 委托 drawFocus 的单格框）。
 */

/** @brief 会被列宽 100px（文本可用宽 64px）换行的长中文文本（24 字）。 */
static const char* const kXtqLongText =
    "这是一段很长的中文文本需要换行显示共三行以上才对";

/** @brief 统计矩形区域内「有墨行带」条数（文本行数取证）。
 *  @details 与 XTableViewWrapAlignTest 的 xqw_inkBands 同口径：逐扫描行
 *           判断是否存在与背景不同的像素，连续有墨行算一带。 */
static int xtq_inkBands(const XImage* img, int x0, int x1, int y0, int y1,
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

/** @brief 判定像素是否「深色」（焦点框 ButtonText=黑；文本也黑但不在行顶线）。 */
static bool xtq_isDark(uint32_t p)
{
    uint32_t r = (p >> 16) & 0xFFu;
    uint32_t g = (p >> 8) & 0xFFu;
    uint32_t b = p & 0xFFu;
    return r < 100u && g < 100u && b < 100u;
}

/** @brief 扫描一行内的深色像素跨度（首/末 x 与计数）。
 *  @param img 离屏图。
 *  @param y 扫描行（控件坐标）。
 *  @param x0/x1 横向区间 [x0,x1)。
 *  @param outFirst/outLast 首/末深色 x（无深色时置 -1）。
 *  @return 深色像素个数。 */
static int xtq_darkSpan(const XImage* img, int y, int x0, int x1,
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
        if (xtq_isDark(XImage_pixel(img, x, y))) {
            if (first < 0) first = x;
            last = x;
            ++count;
        }
    }
    if (outFirst) *outFirst = first;
    if (outLast) *outLast = last;
    return count;
}

/* ==================== 委托 SizeHint 测高探针（uniformRowHeights） ============ */

/* 依据：Qt `QTreeView::indexRowSizeHint` **恒问** itemDelegateForIndex 的
 * sizeHint 取行高（qtreeview.cpp:3081-3083），uniformRowHeights 时首次
 * 布局把**首项**的 indexRowSizeHint 记为 defaultItemHeight
 * （qtreeview.cpp:3462-3466），itemHeight 对全部行返回它（:3583-3589），
 * 首项 dataChanged 时重取（:656-661）。本库对应实现
 * XTreeView.c 的 xtv_rowHeightAt / xtv_uniformRowHeight。 */

XCLASS_DEFINE_BEGING(XQTvSizeDelegate)
XCLASS_DEFINE_EXTEND_END(XQTvSizeDelegate, XItemDelegate)

typedef struct XQTvSizeDelegate
{
    XItemDelegate m_base;   /**< 基类；必须是第一个。 */
    int m_calls;            /**< SizeHint 调用次数（诊断用）。 */
} XQTvSizeDelegate;

/** @brief 探针 SizeHint：高 = 30 + 10×文本字节数（"a"/"bb"/"ccc"
 *         ⇒ 40/50/60；"aaaa" ⇒ 70）。
 */
static XSize xqTv_sizeHint(XItemDelegate* self, XStyleOptionViewItem* option,
                           XAbstractItemView* view, int row, int col)
{
    XQTvSizeDelegate* probe = (XQTvSizeDelegate*)self;
    const char* text = (option && option->m_text) ? option->m_text : NULL;
    size_t len = 0;
    (void)view;
    (void)row;
    (void)col;
    if (probe) ++probe->m_calls;
    while (text && text[len]) ++len;
    return (XSize){ 60, (int)(30 + len * 10) };
}

static XVtable* XQTvSizeDelegate_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQTvSizeDelegate)
    XVTABLE_INHERIT_XCLASS(XItemDelegate);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_SizeHint, xqTv_sizeHint);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化测高探针委托（栈对象；析构用 XClassDeinit）。 */
static void xqTv_sizeDelegateInit(XQTvSizeDelegate* self)
{
    if (!self) return;
    XItemDelegate_init(&self->m_base);
    XClassSetVtable(self, XQTvSizeDelegate);
    self->m_calls = 0;
}

/** @brief 建 1 列/2 行树视图（行 0 长文本），列宽显式给 100。 */
static XTreeView* xtq_makeTree(XAbstractItemModel** outModel)
{
    XTreeView* tv;
    XAbstractItemModel* m;
    if (!outModel) return NULL;
    *outModel = NULL;
    tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    m = XAbstractItemModel_create();
    if (!tv || !m) {
        if (tv) XClassDelete((XClass*)tv);
        if (m) XClassDelete((XClass*)m);
        return NULL;
    }
    XWidget_resize((XWidget*)tv, 320, 240);
    XAbstractItemModel_setDimension(m, 2, 1);
    XAbstractItemModel_setData_2(m, 0, 0, kXtqLongText);
    XAbstractItemModel_setData_2(m, 1, 0, "短文本");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XTreeView_setColumnWidth(tv, 0, 100);
    *outModel = m;
    return tv;
}

/** @brief wordWrap=true：行高按列宽换行内容增高、视觉矩形/几何同源、
 *         像素上真画多行；wrap=false 回落单行 24px（不回归）。
 *
 *  [B18 2026-11-20] Qt 本尊不增高行（见文件头登记差异），本框架按任务书
 *  口径补齐；本用例锁「行高 > 单行基线、行 1 起点随行 0 高度下移、像素
 *  多行、uniformRowHeights 旁路、关回 wrap 恢复 24」五条契约。 */
XQ_TEST(XTreeView, wordWrapGrowsRowAndDrawsWrappedLines)
{
    XAbstractItemModel* model = NULL;
    XTreeView* tv = xtq_makeTree(&model);
    XImage* shot;
    int hSingle;
    int hWrap;
    int bands;
    uint32_t bg;
    XQ_REQUIRE(tv != NULL && model != NULL);

    /* 缺省 wrap=false：统一行高 24，行 1 紧接行 0。 */
    XQ_CHECK(!XTreeView_wordWrap(tv));
    hSingle = XTreeView_visualRect(tv, 0, 0).height;
    XQ_EQ_I64(hSingle, 24);
    XQ_EQ_I64(XTreeView_visualRect(tv, 1, 0).y, 20 + 24);

    XTreeView_setWordWrap(tv, true);
    XQ_CHECK(XTreeView_wordWrap(tv));
    hWrap = XTreeView_visualRect(tv, 0, 0).height;
    XQ_CHECK_MSG(hWrap > hSingle,
                 "wrap=true 时长文本行高应高于单行基线（h=%d/%d）",
                 hWrap, hSingle);
    /* 行 1 起点 = 表头 20 + 行 0 有效高（逐行几何同源）；短文本行仍 24。 */
    XQ_EQ_I64(XTreeView_visualRect(tv, 1, 0).y, 20 + hWrap);
    XQ_EQ_I64(XTreeView_visualRect(tv, 1, 0).height, hSingle);
    /* XTreeView_rowHeight 是统一缺省/下限，不随自适应变化（Qt rowHeight
     * 才逐索引；本库对应查询是 visualRect(row,0).height）。 */
    XQ_EQ_I64(XTreeView_rowHeight(tv), 24);

    /* 像素：换行文本至少画出 2 行（文本区 x∈[32,100)，行带不含分隔线）。 */
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    bg = XImage_pixel(shot, 1, 21);
    bands = xtq_inkBands(shot, 1, 99, 20, 20 + hWrap - 1, bg);
    XQ_CHECK_MSG(bands >= 2,
                 "wrap=true 时长文本应画出 2 行以上（bands=%d, h=%d）",
                 bands, hWrap);
    XClassDelete((XClass*)shot);

    /* uniformRowHeights=true：回落统一行高（对标 qtreeview.cpp:3586-3587
     * 的 `if (uniformRowHeights) return defaultItemHeight;`）。 */
    XTreeView_setUniformRowHeights(tv, true);
    XQ_EQ_I64(XTreeView_visualRect(tv, 0, 0).height, 24);
    XTreeView_setUniformRowHeights(tv, false);
    XQ_EQ_I64(XTreeView_visualRect(tv, 0, 0).height, hWrap);

    /* 关回 wrap：行高恢复单行 24（缓存经代数失效后重算），像素只画一行
     * （单行省略路径不回归；省略原语与 paintEvent 调用点同参）。 */
    XTreeView_setWordWrap(tv, false);
    XQ_EQ_I64(XTreeView_visualRect(tv, 0, 0).height, 24);
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    bg = XImage_pixel(shot, 1, 21);
    bands = xtq_inkBands(shot, 1, 319, 20, 20 + 24 - 1, bg);
    XQ_EQ_I64(bands, 1);
    XClassDelete((XClass*)shot);
#if XSTYLE_ON
    {
        /* 单行可用宽 = 视口宽 320 − 树列文本左缘（indent 20 + 12）− 右内边距 4；
         * 与 paintEvent 的非 wrap 路径同一调用（XAbstractItemView_elidedText）。 */
        XFont font = XWidget_font((XWidget*)tv);
        char buf[256];
        const char* shown = XAbstractItemView_elidedText(
            &tv->m_base, buf, (int)sizeof(buf), kXtqLongText,
            320 - (20 + 12) - 4, &font);
        XQ_CHECK_MSG(strstr(shown, "\xe2\x80\xa6") != NULL ||
                         strstr(shown, "...") != NULL,
                     "wrap=false 长文本应按 ElideRight 追加省略号（shown=%s）",
                     shown ? shown : "(null)");
        XQ_CHECK(shown != NULL && strcmp(shown, kXtqLongText) != 0);
        XClassDeinit((XClass*)&font);
    }
#endif /* XSTYLE_ON */

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/** @brief wordWrap 自动测高的失效点：列宽 / dataChanged / 行隐藏几何。
 *
 *  列宽变化 ⇒ 换行可用宽变化（宽列行高变小、窄回原值）；模型 setData
 *  ⇒ dataChanged 置脏（短文本回落 24、长文本再增高）；隐藏行占高 0 且
 *  不参与行 1 起点的累计（与绘制/indexAt 同一可见行集合）。 */
XQ_TEST(XTreeView, wordWrapHeightInvalidatesOnWidthAndData)
{
    XAbstractItemModel* model = NULL;
    XTreeView* tv = xtq_makeTree(&model);
    int hWrap;
    int hWide;
    XQ_REQUIRE(tv != NULL && model != NULL);

    XTreeView_setWordWrap(tv, true);
    hWrap = XTreeView_visualRect(tv, 0, 0).height;
    XQ_CHECK(hWrap > 24);

    /* 列宽 100→240：可用宽 64→204 ⇒ 行数减少、行高下降（宽列下可能回落到
     * 单行基线下限 24；具体值随字体度量，断言只锁「小于窄列」）。 */
    XTreeView_setColumnWidth(tv, 0, 240);
    hWide = XTreeView_visualRect(tv, 0, 0).height;
    XQ_CHECK_MSG(hWide < hWrap,
                 "加宽列后换行行高应下降（wide=%d wrap=%d）", hWide, hWrap);
    XQ_CHECK(hWide >= 24);
    /* 列宽回 100：行高回到原值（缓存按新列宽重排）。 */
    XTreeView_setColumnWidth(tv, 0, 100);
    XQ_EQ_I64(XTreeView_visualRect(tv, 0, 0).height, hWrap);

    /* 文本改短（dataChanged）：行高回落统一基线 24。 */
    XAbstractItemModel_setData_2(model, 0, 0, "短");
    XQ_EQ_I64(XTreeView_visualRect(tv, 0, 0).height, 24);
    /* 文本改回长：行高恢复。 */
    XAbstractItemModel_setData_2(model, 0, 0, kXtqLongText);
    XQ_EQ_I64(XTreeView_visualRect(tv, 0, 0).height, hWrap);

    /* 隐藏行 0：visualRect 为空、行 1 顶上到表头下沿（隐藏行占高 0，
     * 与 paintEvent/indexAt/滚动范围同一可见行集合）。 */
    XTreeView_setRowHidden(tv, 0, true);
    XQ_EQ_I64(XTreeView_visualRect(tv, 0, 0).height, 0);
    XQ_EQ_I64(XTreeView_visualRect(tv, 1, 0).y, 20);
    XTreeView_setRowHidden(tv, 0, false);
    XQ_EQ_I64(XTreeView_visualRect(tv, 1, 0).y, 20 + hWrap);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/** @brief wrap 逐行测高缓存必须随模型布局重排失效（复核必修④）。
 *
 *  复现路径：标准模型 sort（XStandardItemModel.c，[GAP-06] 原基类口径
 *  随迁）只发 layoutAboutToBeChanged/layoutChanged，**不发 dataChanged**；
 *  行号↔文本在排序后互换。若测高缓存只接 dataChanged/行增删/重置，
 *  排序后第 0 行仍是长文本的旧高（长文本行反被压成 24 裁剪）。本用例
 *  升序排序后断言「短文本所在行=24、长文本所在行=换行高」，并用模型
 *  数据确认行序已换。失效来源：VXTreeView_setModel 把 layoutChanged/
 *  rowsMoved/columnsMoved/columnsInserted/columnsRemoved 一并接到
 *  xtv_modelHeightSourceSlot（与基类 XAbstractItemView.c:2002-2026 的
 *  信号清单同款）。 */
XQ_TEST(XTreeView, wordWrapHeightFollowsLayoutChanged)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    /* [GAP-06] 标准模型承载排序（layoutChanged 由标准模型 sort 发射）。 */
    XAbstractItemModel* m = (XAbstractItemModel*)XStandardItemModel_create();
    char longSorted[256];
    int hLong;
    int hShort;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XWidget_resize((XWidget*)tv, 320, 240);
    XAbstractItemModel_setDimension(m, 2, 1);
    /* 排序键：行 0 = "b"+长文本、行 1 = "a"（短）⇒ 升序后长文本落到行 1。 */
    XSnprintf(longSorted, sizeof(longSorted), "b%s", kXtqLongText);
    XAbstractItemModel_setData_2(m, 0, 0, longSorted);
    XAbstractItemModel_setData_2(m, 1, 0, "a");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XTreeView_setColumnWidth(tv, 0, 100);
    XTreeView_setWordWrap(tv, true);

    hLong = XTreeView_visualRect(tv, 0, 0).height;
    hShort = XTreeView_visualRect(tv, 1, 0).height;
    XQ_CHECK(hLong > 24);
    XQ_EQ_I64(hShort, 24);

    /* 排序（未使能 sortingEnabled ⇒ 立即排模型并发 layoutChanged）。 */
    XTreeView_sortByColumn(tv, 0, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "a");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), longSorted);

    /* 行号↔文本已换 ⇒ 行高必须按新文本重算：短文本行 24、长文本行增高。 */
    XQ_EQ_I64(XTreeView_visualRect(tv, 0, 0).height, 24);
    XQ_CHECK_MSG(XTreeView_visualRect(tv, 1, 0).height > 24,
                 "排序后长文本行未按 layoutChanged 重测（h1=%d）",
                 XTreeView_visualRect(tv, 1, 0).height);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/** @brief uniformRowHeights 真消费：非 wrap 行高取**委托 SizeHint**；
 *         uniform=true 时全部行 = **首项**行高（Qt defaultItemHeight），
 *         首项 dataChanged 后全行随之变化。
 *
 *  Qt 依据：
 *   - `QTreeView::indexRowSizeHint` 恒问 itemDelegateForIndex(...)->sizeHint
 *     （qtreeview.cpp:3081-3083；option.rect.setWidth(-1) 的「不请求换行
 *     布局」口径）；
 *   - `QTreeViewPrivate::itemHeight`：`if (uniformRowHeights) return
 *     defaultItemHeight;`（:3583-3589）；
 *   - `defaultItemHeight` 取首项 `indexRowSizeHint`（:3462-3466），首项
 *     dataChanged 时重取（:656-661）。
 *  改前：`!wordWrap` 与 `uniformRowHeights` 两支都直接回落 m_rowHeight
 *  （24）——自定义委托的 SizeHint 完全不参与行高，uniform 也只是状态位。
 *  探针：SizeHint 高 = 30+10×文本长 ⇒ "a"/"bb"/"ccc" = 40/50/60，"aaaa" = 70。
 */
XQ_TEST(XTreeView, uniformRowHeightsFollowsFirstItem)
{
    XQTvSizeDelegate probe;
    XAbstractItemModel* m = XAbstractItemModel_create();
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(tv != NULL && m != NULL);
    xqTv_sizeDelegateInit(&probe);
    XWidget_resize((XWidget*)tv, 320, 240);
    XAbstractItemModel_setDimension(m, 3, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "a");
    XAbstractItemModel_setData_2(m, 1, 0, "bb");
    XAbstractItemModel_setData_2(m, 2, 0, "ccc");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XTreeView_setColumnWidth(tv, 0, 200);
    XAbstractItemView_setItemDelegate(&tv->m_base, &probe.m_base);

    /* ① 非 wrap + 委托覆写 SizeHint ⇒ 逐行高 = 委托测高（改前 24）。 */
    XQ_CHECK(!XTreeView_wordWrap(tv));
    XQ_EQ_I64(XTreeView_visualRect(tv, 0, 0).height, 40);
    XQ_EQ_I64(XTreeView_visualRect(tv, 1, 0).height, 50);
    XQ_EQ_I64(XTreeView_visualRect(tv, 2, 0).height, 60);
    /* 行起点按前序行高累计（表头 20 起）。 */
    XQ_EQ_I64(XTreeView_visualRect(tv, 1, 0).y, 20 + 40);
    XQ_EQ_I64(XTreeView_visualRect(tv, 2, 0).y, 20 + 40 + 50);

    /* ② uniform=true ⇒ 全部行 = 首项测高 40（改前 24）。 */
    XTreeView_setUniformRowHeights(tv, true);
    XQ_EQ_I64(XTreeView_visualRect(tv, 0, 0).height, 40);
    XQ_EQ_I64(XTreeView_visualRect(tv, 1, 0).height, 40);
    XQ_EQ_I64(XTreeView_visualRect(tv, 2, 0).height, 40);
    XQ_EQ_I64(XTreeView_visualRect(tv, 2, 0).y, 20 + 40 + 40);

    /* ③ 首项数据变化 ⇒ 全行随首项重取（Qt :656-661 的 defaultItemHeight
     *    刷新；"aaaa" ⇒ 70）。 */
    XAbstractItemModel_setData_2(m, 0, 0, "aaaa");
    XQ_EQ_I64(XTreeView_visualRect(tv, 0, 0).height, 70);
    XQ_EQ_I64(XTreeView_visualRect(tv, 1, 0).height, 70);
    XQ_EQ_I64(XTreeView_visualRect(tv, 2, 0).height, 70);
    XQ_EQ_I64(XTreeView_visualRect(tv, 2, 0).y, 20 + 70 + 70);

    /* ④ uniform=false ⇒ 回到逐行测高（70/50/60）。 */
    XTreeView_setUniformRowHeights(tv, false);
    XQ_EQ_I64(XTreeView_visualRect(tv, 0, 0).height, 70);
    XQ_EQ_I64(XTreeView_visualRect(tv, 1, 0).height, 50);
    XQ_EQ_I64(XTreeView_visualRect(tv, 2, 0).height, 60);

    /* ⑤ 缺省委托（未覆写 SizeHint）⇒ 行高仍是槽位高 24（像素零漂移：
     *    委托的缺省 SizeHint 有字体高意见但不参与行高测算）。 */
    XAbstractItemView_setItemDelegate(&tv->m_base, NULL);
    XQ_EQ_I64(XTreeView_visualRect(tv, 0, 0).height, 24);
    XQ_EQ_I64(XTreeView_visualRect(tv, 1, 0).height, 24);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief allColumnsShowFocus：持焦 + 当前行 ⇒ 焦点框覆盖整行视口宽。
 *
 *  Qt 依据 qtreeview.cpp:1713-1726/1855-1876（currentRowHasFocus 时
 *  `PE_FrameFocusRect` 覆盖 `QRect(x-offset, y, header->length()-x, height)`）；
 *  探针 false 仅当前格 x=100..199、true 覆盖 x=0..297。本用例用行顶线的
 *  深色像素跨度取证（ButtonText=黑，焦点框虚线横贯整行）。 */
XQ_TEST(XTreeView, allColumnsShowFocusSpansViewport)
{
    XWidget* host = XWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XTreeView* tv;
    XAbstractItemModel* m;
    XImage* shot;
    int c;
    int y0;
    int first;
    int last;
    int count;
    XQ_REQUIRE(host != NULL);
    tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, host, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(tv != NULL && m != NULL);
    XWidget_resize((XWidget*)tv, 300, 160);
    XAbstractItemModel_setDimension(m, 2, 3);
    for (c = 0; c < 3; ++c) {
        XAbstractItemModel_setData_2(m, 0, c, "cell");
        XAbstractItemModel_setData_2(m, 1, c, "other");
        XTreeView_setColumnWidth(tv, c, 100);
    }
    XAbstractItemView_setModel_base(&tv->m_base, m);
    y0 = XTreeView_visualRect(tv, 0, 0).y;
    XQ_EQ_I64(y0, 20);

    /* 当前格取中间列（列 1）：不触发既有 currentColumn==0 的整行高亮，
     * 行顶线只有焦点框墨迹，取证不受底色干扰。 */
    XAbstractItemView_setCurrentIndex(&tv->m_base, 0, 1);
    XWidget_setFocus_2((XWidget*)tv, XFocusReason_Tab);
    XQ_CHECK(XWidget_hasFocus((XWidget*)tv));

    /* 缺省 false：单格焦点框（Qt 委托 CE_ItemViewItem 的
     * SE_ItemViewItemFocusRect = 条目显示矩形；探针 current=(0,1)、3 列各
     * 100 ⇒ x=100..199）。行顶线在 x<100 不得有框墨迹。 */
    XQ_CHECK(!XTreeView_allColumnsShowFocus(tv));
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    count = xtq_darkSpan(shot, y0, 0, 300, &first, &last);
    XQ_CHECK_MSG(first >= 99 && last <= 200,
                 "false 路径焦点框应只覆盖当前格 x=100..199（first=%d last=%d）",
                 first, last);
    XQ_CHECK_MSG(count >= 20,
                 "false 路径单格焦点框虚线像素过少（count=%d）", count);
    XQ_EQ_I64(xtq_darkSpan(shot, y0, 0, 99, NULL, NULL), 0);
    XClassDelete((XClass*)shot);

    /* true：焦点框 x=0..299（视口宽），虚线覆盖整行。 */
    XTreeView_setAllColumnsShowFocus(tv, true);
    XQ_CHECK(XTreeView_allColumnsShowFocus(tv));
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    count = xtq_darkSpan(shot, y0, 0, 300, &first, &last);
    XQ_CHECK_MSG(first <= 1, "整行焦点框应从 x=0 起（first=%d）", first);
    XQ_CHECK_MSG(last >= 296,
                 "整行焦点框应覆盖到视口右缘（last=%d, count=%d）", last, count);
    XQ_CHECK_MSG(count >= 75, "虚线像素数应约为视口宽一半（count=%d）", count);
    XClassDelete((XClass*)shot);

    /* 当前行切到行 1：焦点框随行下移（行 0 顶线无深色、行 1 顶线整行覆盖）。 */
    XAbstractItemView_setCurrentIndex(&tv->m_base, 1, 1);
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    XQ_EQ_I64(xtq_darkSpan(shot, y0, 0, 300, NULL, NULL), 0);
    count = xtq_darkSpan(shot, y0 + 24, 0, 300, &first, &last);
    XQ_CHECK(first <= 1 && last >= 296 && count >= 75);
    XClassDelete((XClass*)shot);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
    XClassDelete((XClass*)host);
}

/** @brief 焦点框门禁与隐藏列口径（对齐 Qt drawRow 的 left/right 预扫描）。
 *
 *  Qt 依据：qtreeview.cpp:1713-1726——`allColumnsShowFocus && widgetHasFocus
 *  && current.isValid()` 时，current 落在绘制列（:1776-1781 主循环命中）
 *  **或**落在 [left,right) 之外（:1718-1721 / :1723-1725 预扫描，隐藏列
 *  也参与比较）⇒ currentRowHasFocus；隐藏的**中间**列两者都不命中。
 *  本机 Qt 6.8.0 offscreen 探针（3 列×100、视口 298）：隐藏 col0 且
 *  current=(0,0) → 整行框；隐藏 col1 且 current=(0,1) → 无框；隐藏
 *  col2 且 current=(0,2) → 整行框（默认 stretchLastSection 时跨度覆盖
 *  视口；本库列宽铺满口径按视口宽绘制）。用鼠标原因聚焦避免基类 focusIn
 *  播种 current（qabstractitemview.cpp focusInEvent 的非鼠标播种分支）。 */
XQ_TEST(XTreeView, allColumnsShowFocusRequiresFocusAndVisibleCurrent)
{
    XWidget* host = XWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XTreeView* tv;
    XAbstractItemModel* m;
    XImage* shot;
    XQ_REQUIRE(host != NULL);
    tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, host, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(tv != NULL && m != NULL);
    XWidget_resize((XWidget*)tv, 300, 160);
    XAbstractItemModel_setDimension(m, 2, 3);
    XAbstractItemModel_setData_2(m, 0, 0, "a");
    XAbstractItemModel_setData_2(m, 0, 1, "b");
    XAbstractItemModel_setData_2(m, 0, 2, "c");
    XTreeView_setColumnWidth(tv, 0, 100);
    XTreeView_setColumnWidth(tv, 1, 100);
    XTreeView_setColumnWidth(tv, 2, 100);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XTreeView_setAllColumnsShowFocus(tv, true);

    /* 未持焦：即使 current 有效也不画。 */
    XAbstractItemView_setCurrentIndex(&tv->m_base, 0, 0);
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    XQ_CHECK(!XWidget_hasFocus((XWidget*)tv));
    XQ_EQ_I64(xtq_darkSpan(shot, 20, 0, 300, NULL, NULL), 0);
    XClassDelete((XClass*)shot);

    /* 持焦但 current 无效（Mouse 原因聚焦不播种）：不画。 */
    {
        int row = -1;
        int col = -1;
        /* 复位 current：直接置 -1 无公开入口，换一批新模型（setModel 复位
         * 当前索引），保持同一视图焦点语义。 */
        XAbstractItemModel* m2 = XAbstractItemModel_create();
        XQ_REQUIRE(m2 != NULL);
        XAbstractItemModel_setDimension(m2, 2, 3);
        XAbstractItemModel_setData_2(m2, 0, 0, "a");
        XAbstractItemModel_setData_2(m2, 0, 1, "b");
        XAbstractItemModel_setData_2(m2, 0, 2, "c");
        XAbstractItemView_setModel_base(&tv->m_base, m2);
        XClassDelete((XClass*)m);
        m = m2;
        XQ_CHECK(!XAbstractItemView_currentIndex(&tv->m_base, &row, &col));
        XWidget_setFocus_2((XWidget*)tv, XFocusReason_Mouse);
        XQ_CHECK(XWidget_hasFocus((XWidget*)tv));
        shot = XWidget_grab((XWidget*)tv);
        XQ_REQUIRE(shot != NULL);
        XQ_EQ_I64(xtq_darkSpan(shot, 20, 0, 300, NULL, NULL), 0);
        XClassDelete((XClass*)shot);
    }

    /* 持焦 + current (0,0) 可见：整行框 x=0..299。 */
    XAbstractItemView_setCurrentIndex(&tv->m_base, 0, 0);
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    {
        int first = -1;
        int last = -1;
        int count = xtq_darkSpan(shot, 20, 0, 300, &first, &last);
        XQ_CHECK(first <= 1 && last >= 296 && count >= 75);
    }
    XClassDelete((XClass*)shot);

    /* 隐藏**中间**列 col1 且 current=(0,1)：既不在绘制集合、也不在
     * [left,right) 之外 ⇒ 不画（Qt :1716-1725 两处都不命中）。 */
    XTreeView_setColumnHidden(tv, 1, true);
    XAbstractItemView_setCurrentIndex(&tv->m_base, 0, 1);
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    XQ_EQ_I64(xtq_darkSpan(shot, 20, 0, 300, NULL, NULL), 0);
    XClassDelete((XClass*)shot);
    XTreeView_setColumnHidden(tv, 1, false);

    /* 隐藏**首列** col0 且 current=(0,0)：预扫描 c<left 命中 ⇒ 整行框。 */
    XTreeView_setColumnHidden(tv, 0, true);
    XAbstractItemView_setCurrentIndex(&tv->m_base, 0, 0);
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    {
        int first = -1;
        int last = -1;
        int count = xtq_darkSpan(shot, 20, 0, 300, &first, &last);
        XQ_CHECK(first <= 1 && last >= 296 && count >= 75);
    }
    XClassDelete((XClass*)shot);
    XTreeView_setColumnHidden(tv, 0, false);

    /* 隐藏**末列** col2 且 current=(0,2)：右缘 visualIndexAt=-1 ⇒ Qt 兜底
     * end=count-1，预扫描 c>=right 命中 ⇒ 整行框。 */
    XTreeView_setColumnHidden(tv, 2, true);
    XAbstractItemView_setCurrentIndex(&tv->m_base, 0, 2);
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    {
        int first = -1;
        int last = -1;
        int count = xtq_darkSpan(shot, 20, 0, 300, &first, &last);
        XQ_CHECK(first <= 1 && last >= 296 && count >= 75);
    }
    XClassDelete((XClass*)shot);
    XTreeView_setColumnHidden(tv, 2, false);

    /* false 路径：current=(0,1) 可见 ⇒ 单格框 x=100..199（Qt 探针同值）。 */
    XTreeView_setAllColumnsShowFocus(tv, false);
    XAbstractItemView_setCurrentIndex(&tv->m_base, 0, 1);
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    {
        int first = -1;
        int last = -1;
        int count = xtq_darkSpan(shot, 20, 0, 300, &first, &last);
        XQ_CHECK_MSG(first >= 99 && last <= 200,
                     "单格焦点框应覆盖 x=100..199（first=%d last=%d）",
                     first, last);
        XQ_CHECK(count >= 20);
    }
    XClassDelete((XClass*)shot);

    /* false + 隐藏中间列 col1：该格不在绘制集合 ⇒ 无单格框。 */
    XTreeView_setColumnHidden(tv, 1, true);
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    XQ_EQ_I64(xtq_darkSpan(shot, 20, 0, 300, NULL, NULL), 0);
    XClassDelete((XClass*)shot);
    XTreeView_setColumnHidden(tv, 1, false);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
    XClassDelete((XClass*)host);
}

/* ==================== [B23 2026-11-20] autoExpandDelay（拖放悬停自动展开） ==================== */

#if XWINDOWEVENT_ON

#include "XWindowEvent.h"     /* XDropEvent：DRAG_ENTER/MOVE/LEAVE 合成。 */
#include "XHoverEvent.h"      /* HoverEnter/Move 合成（悬停反路径锁）。 */
#include "XCoreApplication.h" /* sendEvent / processEvents（真定时器驱动）。 */
#include "XDateTime.h"        /* currentMSecsSinceEpoch：延时边界计时。 */
#include "XString.h"          /* mime 类型串。 */
#include "XByteArray.h"       /* mime 载荷。 */

/** @brief 自旋等待「自 t0 起 elapsedMs 毫秒」（真事件调度器驱动定时器，
 *         XCalendarWidgetAlignTest.c xq_cal_spinUntil 同款）。 */
static void xqTv_spinUntil(int64_t t0, int64_t elapsedMs)
{
    for (;;) {
        (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
        if (XDateTime_currentMSecsSinceEpoch() - t0 >= elapsedMs) break;
    }
}

/** @brief 构造拖放事件（模型缺省 mimeTypes 命中格式 + CopyAction，
 *         xqViewDrag_makeEventBytes 同口径：pos=gpos=控件局部坐标）。
 *         事件构造后显式 ignore，accept 只能来自视图。 */
static XDropEvent* xqTv_makeDrag(int type, int x, int y)
{
    XPoint pos;
    XPoint gpos;
    XString* m;
    XByteArray* d;
    XDropEvent* ev;
    XPoint_init(&pos, x, y);
    XPoint_init(&gpos, x, y);
    m = XString_create_utf8("application/x-qabstractitemmodeldatalist");
    d = XByteArray_create_with_data("x", 1);
    ev = XDropEvent_create(type, &pos, &gpos, m, d);
    if (m) XClassDelete((XClass*)m);
    if (d) XClassDelete((XClass*)d);
    if (!ev) return NULL;
    XDropEvent_setDropAction(ev, XDropAction_CopyAction);
    XDropEvent_setPossibleActions(ev, XDropAction_CopyAction);
    XEvent_ignore((XEvent*)ev);
    return ev;
}

/** @brief 合成并发送一条拖放事件到视图。 */
static void xqTv_sendDrag(XTreeView* tv, int type, int x, int y)
{
    XDropEvent* ev = xqTv_makeDrag(type, x, y);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)tv, (XEvent*)ev);
    XClassDelete((XClass*)ev);
}

/** @brief 合成并发送一条悬停事件到视图（position=globalPosition=oldPos）。 */
static void xqTv_sendHover(XTreeView* tv, int type, int x, int y)
{
    XPoint pos;
    XPoint gpos;
    XHoverEvent* ev;
    XPoint_init(&pos, x, y);
    XPoint_init(&gpos, x, y);
    ev = XHoverEvent_create(type, &pos, &gpos, &pos, 0);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)tv, (XEvent*)ev);
    XClassDelete((XClass*)ev);
}

/** @brief delay=200：DragMove 落在折叠行上，延时内不展开、延时后展开
 *         （Qt 依据：qtreeview.cpp:1292-1299 dragMoveEvent 启表 +
 *         :1276-1284 timerEvent 到期 expand(indexAt(pos))；本机 Qt 6.8.0
 *         offscreen 探针 B 案：50ms 未展开、450ms 内展开）。展开后
 *         current 不动（Qt expand 不触碰 current）；重复拖放同一已展开行
 *         幂等不重发 expanded（XTreeView_expand 同值早退）。 */
XQ_TEST(XTreeView, autoExpandDelayDragExpandsAfterDelay)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    int64_t t0;
    int row = -2;
    int col = -2;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XWidget_resize((XWidget*)tv, 300, 160);
    XAbstractItemModel_setDimension(m, 2, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "r0");
    XAbstractItemModel_setData_2(m, 1, 0, "r1");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XAbstractItemView_setDragDropMode(&tv->m_base,
        XAbstractItemViewDragDropMode_DragDrop);
    XObject_connect((XObject*)tv, XSignal(XTreeView_expanded_signal),
                      (XObject*)tv, xqTv_expandedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)tv, XSignal(XTreeView_collapsed_signal),
                      (XObject*)tv, xqTv_collapsedSlot,
                      XConnectionType_Direct);
    g_tvExpandedHits = 0;
    g_tvCollapsedHits = 0;
    g_tvLastRow = -1;
    XTreeView_setAutoExpandDelay(tv, 200);
    XAbstractItemView_setCurrentIndex(&tv->m_base, 1, 0);
    /* [L4825 配套] 本用例锁「拖动事件位」语义（无指针后端回落路径）：
     * 显式清掉同进程早前用例可能拉起的真实指针后端（交叉污染 ⇒ 到期
     * 查回无关桌面指针 ⇒ 误红）；末尾无遗留（本用例不装后端）。 */
    XCursor_installPlatformBackend(NULL);

    /* DragEnter 命中格式 ⇒ DraggingState（到期守卫的前置，基类既有口径）。 */
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_ENTER, 10, 30); /* 行 0（表头 20 + 行高内）。 */
    XQ_EQ_I64(XAbstractItemView_state(&tv->m_base),
              XAbstractItemViewDragState_DraggingState);
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_MOVE, 10, 30);

    /* 延时内（200ms 前）：不展开。 */
    t0 = XDateTime_currentMSecsSinceEpoch();
    xqTv_spinUntil(t0, 60);
    XQ_CHECK_MSG(!XTreeView_isExpanded(tv, 0),
                 "延时内不得提前展开（qtreeview.cpp:1297 定时器口径）");
    /* 延时后：指针下行展开。 */
    xqTv_spinUntil(t0, 600);
    XQ_CHECK_MSG(XTreeView_isExpanded(tv, 0),
                 "delay=200 到期应展开 indexAt(拖点)（qtreeview.cpp:1280-1281）");
    XQ_EQ_I64(g_tvExpandedHits, 1);
    XQ_EQ_I64(g_tvLastRow, 0);

    /* current 不变（Qt expand 不触碰 current；探针同口径）。 */
    XQ_CHECK(XAbstractItemView_currentIndex(&tv->m_base, &row, &col));
    XQ_EQ_I64(row, 1);
    XQ_EQ_I64(col, 0);

    /* 幂等：拖放再次落到已展开行 → 到期 expand 无副作用、不重发信号。 */
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_ENTER, 10, 30);
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_MOVE, 10, 30);
    t0 = XDateTime_currentMSecsSinceEpoch();
    xqTv_spinUntil(t0, 600);
    XQ_EQ_I64(g_tvExpandedHits, 1);

    /* 正常收尾：拖放结束（LEAVE）后到期的残留定时器不得再展开——把行折回
       再走一遍 LEAVE + 等待，证明 deinit 前无活定时器（泄漏门禁共同兜底）。 */
    XTreeView_collapse(tv, 0);
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_ENTER, 10, 30);
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_MOVE, 10, 30);
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_LEAVE, 10, 30);
    t0 = XDateTime_currentMSecsSinceEpoch();
    xqTv_spinUntil(t0, 600);
    XQ_CHECK(!XTreeView_isExpanded(tv, 0));

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/** @brief 缺省/负值 delay：DragMove 不启任何展开（Qt 属性文档
 *         qtreeview.cpp:313-315「<0 不激活、缺省 -1」；offscreen 探针 C 案）。 */
XQ_TEST(XTreeView, autoExpandDelayDefaultNegativeDisables)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    int64_t t0;
    XQ_REQUIRE(tv != NULL && m != NULL);
    /* [L4825 配套] 防同进程早前用例遗留指针后端（交叉污染 ⇒ 误红）。 */
    XCursor_installPlatformBackend(NULL);
    XQ_EQ_I64(XTreeView_autoExpandDelay(tv), -1); /* 缺省断言（既有 defaults 用例同值）。 */
    XWidget_resize((XWidget*)tv, 300, 160);
    XAbstractItemModel_setDimension(m, 2, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "r0");
    XAbstractItemModel_setData_2(m, 1, 0, "r1");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XAbstractItemView_setDragDropMode(&tv->m_base,
        XAbstractItemViewDragDropMode_DragDrop);

    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_ENTER, 10, 30);
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_MOVE, 10, 30);
    t0 = XDateTime_currentMSecsSinceEpoch();
    xqTv_spinUntil(t0, 400);
    XQ_CHECK_MSG(!XTreeView_isExpanded(tv, 0),
                 "缺省 -1 不得展开（qtreeview.cpp:313-315）");

    /* 显式 -1 同口径。 */
    XTreeView_setAutoExpandDelay(tv, -1);
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_ENTER, 10, 30);
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_MOVE, 10, 30);
    t0 = XDateTime_currentMSecsSinceEpoch();
    xqTv_spinUntil(t0, 400);
    XQ_CHECK(!XTreeView_isExpanded(tv, 0));

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/** @brief 到期守卫：DragMove 后拖放离开（LEAVE ⇒ NoState，基类
 *         XAbstractItemView.c:3495，Qt 侧 qabstractitemview.cpp:2177 复位），
 *         残留定时器到期不得展开；未经过 dragEnter（无 DraggingState）时
 *         单独的 DragMove 同样不展开（Qt 探针 D 案 + qtreeview.cpp:1278
 *         `state()==DraggingState` 门禁）。 */
XQ_TEST(XTreeView, autoExpandPendingTimerNeedsDraggingState)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    int64_t t0;
    XQ_REQUIRE(tv != NULL && m != NULL);
    /* [L4825 配套] 防同进程早前用例遗留指针后端（交叉污染 ⇒ 误红）。 */
    XCursor_installPlatformBackend(NULL);
    XWidget_resize((XWidget*)tv, 300, 160);
    XAbstractItemModel_setDimension(m, 2, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "r0");
    XAbstractItemModel_setData_2(m, 1, 0, "r1");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XAbstractItemView_setDragDropMode(&tv->m_base,
        XAbstractItemViewDragDropMode_DragDrop);
    XTreeView_setAutoExpandDelay(tv, 200);

    /* enter+move（定时器已挂）→ leave（状态复位）→ 到期不展开。 */
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_ENTER, 10, 30);
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_MOVE, 10, 30);
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_LEAVE, 10, 30);
    XQ_EQ_I64(XAbstractItemView_state(&tv->m_base),
              XAbstractItemViewDragState_NoState);
    t0 = XDateTime_currentMSecsSinceEpoch();
    xqTv_spinUntil(t0, 500);
    XQ_CHECK_MSG(!XTreeView_isExpanded(tv, 0),
                 "拖放已离开视口后到期不得展开（qtreeview.cpp:1278 状态门禁）");

    /* 无 dragEnter 的裸 DragMove（状态恒 NoState）：启了表也不展开。 */
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_MOVE, 10, 30);
    XQ_EQ_I64(XAbstractItemView_state(&tv->m_base),
              XAbstractItemViewDragState_NoState);
    t0 = XDateTime_currentMSecsSinceEpoch();
    xqTv_spinUntil(t0, 500);
    XQ_CHECK(!XTreeView_isExpanded(tv, 0));

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/** @brief 悬停永不自动展开（反路径锁）：delay=200 时对折叠行**展开指示器**
 *         合成 HoverEnter/HoverMove，等过延时仍不展开；拖放进行中
 *         （DraggingState）悬停同一指示器同样不展开——Qt 的
 *         viewportEvent（qtreeview.cpp:1305-1326）只更新 hoverBranch 供
 *         绘制，openTimer 只在 dragMoveEvent 启表（offscreen 探针 A/A2/E 案）。
 *         本用例锁死「不得按任务书旧口径补指针悬停展开」。 */
XQ_TEST(XTreeView, hoverNeverAutoExpands)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    int64_t t0;
    XQ_REQUIRE(tv != NULL && m != NULL);
    /* [L4825 配套] 防同进程早前用例遗留指针后端（交叉污染 ⇒ 拖放到期
     * 段查回无关桌面指针 ⇒ 误红）。 */
    XCursor_installPlatformBackend(NULL);
    XWidget_resize((XWidget*)tv, 300, 160);
    XAbstractItemModel_setDimension(m, 2, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "r0");
    XAbstractItemModel_setData_2(m, 1, 0, "r1");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XAbstractItemView_setDragDropMode(&tv->m_base,
        XAbstractItemViewDragDropMode_DragDrop);
    XTreeView_setAutoExpandDelay(tv, 200);

    /* 纯悬停：指示器几何 = 树列左缘 + indent + 4 = 24（xtvw_indicatorHit
     * 同源公式，XTreeView.c），行 0 中心 y=30。 */
    xqTv_sendHover(tv, XEVENT_TYPE_HOVER_ENTER, 24, 30);
    xqTv_sendHover(tv, XEVENT_TYPE_HOVER_MOVE, 24, 30);
    t0 = XDateTime_currentMSecsSinceEpoch();
    xqTv_spinUntil(t0, 500);
    XQ_CHECK_MSG(!XTreeView_isExpanded(tv, 0),
                 "悬停不展开（qtreeview.cpp:1305-1326 只更新 hoverBranch）");

    /* 拖放中（DraggingState）悬停：拖点落在视口空白（无行）⇒ 拖放定时器
       到期 indexAt 失败不展开；悬停依旧不展开（探针 E 案同构）。 */
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_ENTER, 290, 150);
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_MOVE, 290, 150);
    XQ_EQ_I64(XAbstractItemView_state(&tv->m_base),
              XAbstractItemViewDragState_DraggingState);
    xqTv_sendHover(tv, XEVENT_TYPE_HOVER_MOVE, 24, 30);
    t0 = XDateTime_currentMSecsSinceEpoch();
    xqTv_spinUntil(t0, 500);
    XQ_CHECK_MSG(!XTreeView_isExpanded(tv, 0),
                 "DraggingState 下悬停不展开；拖点在无行区不展开（:1279-1281）");

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* -------- [L4825 2026-12-01] 到期实查光标位（QCursor::pos 对位） -------- */

#include "XCursor.h" /* XCursor_tryPos / installPlatformBackend（注入可控位）。 */

/** @brief 测试光标后端：queryPos 回可控全局坐标（其余钩子空）。 */
static int g_xqTvCursorX = 0;
static int g_xqTvCursorY = 0;
static bool xqTv_cursorQueryPos(int* x, int* y)
{
    if (x) *x = g_xqTvCursorX;
    if (y) *y = g_xqTvCursorY;
    return true;
}
static const XCursorPlatformBackend xqTv_cursorBackend = {
    xqTv_cursorQueryPos, NULL, NULL, NULL };

/** @brief [L4825] 指针已移而 DragMove 未再发 ⇒ 到期按**光标位**展开。
 *  @details Qt qtreeview.cpp:1277 到期 `mapFromGlobal(QCursor::pos())`
 *           实查光标（非读上一次拖动事件缓存）：DragMove 落行 0 启表后
 *           光标已移到行 1，到期应展开行 1——读旧缓存会展开行 0（改前
 *           行为，本用例的红面）。本宿主无平台光标后端 ⇒ 用静态钩子表
 *           注入可控 queryPos（XCursor_installPlatformBackend；结束注销
 *           还原，进程级全局态不外溢）。顶层的离屏测试控件
 *           mapFromGlobal 为恒等（无窗口句柄回 m_windowRect 原点 (0,0)）
 *           ⇒ 注入全局坐标即视图局部坐标。另锁：
 *           ① XCursor_tryPos 经后端返回 true + 坐标；
 *           ② 注销后 tryPos 回 false（无后端回落语义的前置判据）。
 */
XQ_TEST(XTreeView, autoExpandDelayUsesCursorPosAtExpiry)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XPoint p;
    int64_t t0;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XWidget_resize((XWidget*)tv, 300, 160);
    XAbstractItemModel_setDimension(m, 2, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "r0");
    XAbstractItemModel_setData_2(m, 1, 0, "r1");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XAbstractItemView_setDragDropMode(&tv->m_base,
        XAbstractItemViewDragDropMode_DragDrop);
    XTreeView_setAutoExpandDelay(tv, 200);

    /* ② 前置判据：无后端 ⇒ tryPos false（回落事件缓存语义成立的前提，
     *    offscreen/无头宿主的 XCursor_pos 恒回落旧缓存不被误当光标位）。 */
    XCursor_installPlatformBackend(NULL);
    XQ_CHECK_MSG(!XCursor_tryPos(&p),
                 "无后端时 tryPos 必须回 false（成功标志语义）");

    /* ① 注入后端：tryPos true + 坐标原样（XCursor_pos 同步缓存不另锁）。 */
    XCursor_installPlatformBackend(&xqTv_cursorBackend);
    g_xqTvCursorX = 7;
    g_xqTvCursorY = 9;
    XQ_CHECK(XCursor_tryPos(&p));
    XQ_EQ_I64(p.x, 7);
    XQ_EQ_I64(p.y, 9);

    /* 拖放落行 0（(10,30)：表头 20 + 行 0 带 [20,44)）启表；随后光标
     * **移到行 1**（(10,60)：行 1 带 [44,68)），DragMove 不再发——到期
     * 必须按光标位展开行 1，行 0 不得展开。 */
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_ENTER, 10, 30);
    xqTv_sendDrag(tv, XEVENT_TYPE_DRAG_MOVE, 10, 30);
    XQ_EQ_I64(XAbstractItemView_state(&tv->m_base),
              XAbstractItemViewDragState_DraggingState);
    g_xqTvCursorX = 10;
    g_xqTvCursorY = 60;
    t0 = XDateTime_currentMSecsSinceEpoch();
    xqTv_spinUntil(t0, 600);
    XQ_CHECK_MSG(XTreeView_isExpanded(tv, 1),
                 "到期应按光标位（行 1）展开（qtreeview.cpp:1277 实查光标）");
    XQ_CHECK_MSG(!XTreeView_isExpanded(tv, 0),
                 "读旧事件缓存会展开行 0——不得回退（L4825 红面）");

    /* 收尾还原：注销后端（进程级单后端，不外溢给后续用例）。 */
    XCursor_installPlatformBackend(NULL);
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

#endif /* XWINDOWEVENT_ON */

/* ============ G2：sibling 虚槽 × 树视图 Left/Right 换列（2026-11-25） ============ */

/* 〔2026-11-25 G2 回归〕Qt 依据：QTreeView::moveCursor 的 MoveLeft/MoveRight
   分支用 `current.sibling(current.row(), newColumn)` 取新索引
   （qtreeview.cpp:2309 / :2345），并先跳过隐藏列
   （qtreeview.cpp:2305-2307 / :2341-2343）；sibling 无效时该分支不返回索引
   （`if (next.isValid()) return next;`）。本库树的 Left/Right 在
   keyPressEvent（落点差异见 VXTreeView_keyPressEvent 头注），列回退/前进
   经 `xtv_moveCurrentColumn` → `XAbstractItemModel_sibling` 虚槽。
   本用例锁：① 槽已注册；② 派生模型覆写 sibling **改变换列落点**（Right
   请求列 1 被重定向回列 0 ⇒ 当前项不动）；③ 复写撤掉后缺省 sibling 生效
   （Right⇒列 1、Left⇒列 0）；④ 隐藏列跳过经 sibling 落到列 2；
   ⑤ 覆写 sibling 返回 false ⇒ 不换列（有效性门，Qt 同款）。 */

XCLASS_DEFINE_BEGING(XQSiblingTreeModel)
XCLASS_DEFINE_EXTEND_END(XQSiblingTreeModel, XAbstractItemModel)

/** @brief sibling 可控的派生模型（驱树视图换列断言）。 */
typedef struct XQSiblingTreeModel
{
    XAbstractItemModel m_base;
    int m_siblingHits;   /**< sibling 覆写命中次数。 */
    int m_redirect;      /**< 1=把 (m_fromRow,m_fromCol) 重定向到 m_to。 */
    int m_fromRow;       /**< 重定向源行。 */
    int m_fromCol;       /**< 重定向源列。 */
    int m_toRow;         /**< 重定向目标行。 */
    int m_toCol;         /**< 重定向目标列。 */
    int m_failSibling;   /**< 1=覆写返回 false（有效性门断言）。 */
} XQSiblingTreeModel;

static bool xqSiblingTreeModel_sibling(const XAbstractItemModel* self,
                                       int row, int column, int fromRow,
                                       int fromCol, int* outRow, int* outCol)
{
    XQSiblingTreeModel* m = (XQSiblingTreeModel*)self;
    if (!m) return false;
    ++m->m_siblingHits;
    if (m->m_failSibling) {
        if (outRow) *outRow = -1;
        if (outCol) *outCol = -1;
        return false;
    }
    if (m->m_redirect && row == m->m_fromRow && column == m->m_fromCol) {
        if (outRow) *outRow = m->m_toRow;
        if (outCol) *outCol = m->m_toCol;
        return true;
    }
    return XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Sibling,
                         bool (*)(const XAbstractItemModel*, int, int, int,
                                  int, int*, int*))(self, row, column,
                                                     fromRow, fromCol, outRow,
                                                     outCol);
}

static void xqSiblingTreeModel_deinit(XQSiblingTreeModel* self)
{
    if (!self) return;
    XClass_Parent(XAbstractItemModel, EXClass_Deinit,
                  void (*)(XAbstractItemModel*))(&self->m_base);
}

static XVtable* XQSiblingTreeModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQSiblingTreeModel)
    XVTABLE_INHERIT_XCLASS(XAbstractItemModel);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xqSiblingTreeModel_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Sibling,
                             xqSiblingTreeModel_sibling);
    return XVTABLE_DEFAULT;
}

static void xqSiblingTreeModel_init(XQSiblingTreeModel* self, int rows,
                                    int cols)
{
    if (!self) return;
    XAbstractItemModel_init(&self->m_base);
    XClassSetVtable(self, XQSiblingTreeModel);
    self->m_siblingHits = 0;
    self->m_redirect = 0;
    self->m_fromRow = -1;
    self->m_fromCol = -1;
    self->m_toRow = -1;
    self->m_toCol = -1;
    self->m_failSibling = 0;
    XAbstractItemModel_setDimension(&self->m_base, rows, cols);
}

/** @brief 投递一次按键到视图（虚分派到最派生 keyPressEvent）。 */
static void xqTv_pressKeyG2(XTreeView* tv, int key)
{
    XKeyEvent ke;
    if (!tv) return;
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, key,
                   XKeyboardModifier_NoModifier);
    XWidget_keyPressEvent_base((XWidget*)tv, (XEvent*)&ke);
}

/** @brief 当前项读取助手。 */
static void xqTv_currentG2(const XTreeView* tv, int* row, int* col)
{
    int r = -1;
    int c = -1;
    (void)XAbstractItemView_currentIndex(&tv->m_base, &r, &c);
    if (row) *row = r;
    if (col) *col = c;
}

XQ_TEST(XTreeView, siblingDrivesLeftRightColumnMove)
{
    XTreeView* tv = XTreeView_create(NULL, 0);
    XQSiblingTreeModel sm;
    int r = -9;
    int c = -9;
    XQ_REQUIRE(tv != NULL);
    xqSiblingTreeModel_init(&sm, 3, 3);
    XAbstractItemView_setModel_base(&tv->m_base, &sm.m_base);

    /* ① 槽已注册（能力面）。 */
    XQ_CHECK(XClassGetVirtualFunc(&sm, EXAbstractItemModel_Sibling,
                                  bool (*)(const XAbstractItemModel*, int,
                                           int, int, int, int*, int*)) != NULL);

    /* ② 覆写生效：把 Right 请求的 (1,1) 重定向回 (1,0) ⇒ 当前项不动。
       先把该行展开——本库 Right 在**未展开行**上走「展开」既有分支
       （VXTreeView_keyPressEvent），展开后第二次 Right 才进入列换列分支；
       该「先展开」是本库既有语义（Qt 只在 hasVisibleChildren 时展开）。 */
    XAbstractItemView_setCurrentIndex(&tv->m_base, 1, 0);
    XTreeView_expand(tv, 1);
    XQ_CHECK(XTreeView_isExpanded(tv, 1));
    sm.m_redirect = 1;
    sm.m_fromRow = 1;
    sm.m_fromCol = 1;
    sm.m_toRow = 1;
    sm.m_toCol = 0;
    xqTv_pressKeyG2(tv, XKey_Right);
    xqTv_currentG2(tv, &r, &c);
    XQ_EQ_I64(r, 1);
    XQ_EQ_I64(c, 0); /* 缺省 sibling 会给列 1；覆写把它重定向回列 0。 */
    XQ_CHECK_MSG(sm.m_siblingHits >= 1,
                 "Right 换列应经 sibling 虚槽取新索引（Qt :2345）");

    /* ③ 撤掉重定向 ⇒ 缺省 sibling：Right 到列 1；Left 在展开行上先收拢，
       再 Left 回列 0（两个分支各自一次，逐次断言）。 */
    sm.m_redirect = 0;
    xqTv_pressKeyG2(tv, XKey_Right);
    xqTv_currentG2(tv, &r, &c);
    XQ_EQ_I64(r, 1);
    XQ_EQ_I64(c, 1);
    xqTv_pressKeyG2(tv, XKey_Left); /* 展开行 ⇒ 先收拢（列不动）。 */
    XQ_CHECK(!XTreeView_isExpanded(tv, 1));
    xqTv_currentG2(tv, &r, &c);
    XQ_EQ_I64(c, 1);
    xqTv_pressKeyG2(tv, XKey_Left); /* 收拢后 ⇒ 列回退经 sibling。 */
    xqTv_currentG2(tv, &r, &c);
    XQ_EQ_I64(r, 1);
    XQ_EQ_I64(c, 0);

    /* ④ 隐藏列跳过：列 1 隐藏时 Right 落列 2（Qt :2305-2307 / :2341-2343）。 */
    XTreeView_setColumnHidden(tv, 1, true);
    XTreeView_expand(tv, 1); /* 先展开（理由同 ②）。 */
    xqTv_pressKeyG2(tv, XKey_Right);
    xqTv_currentG2(tv, &r, &c);
    XQ_EQ_I64(r, 1);
    XQ_EQ_I64(c, 2);
    xqTv_pressKeyG2(tv, XKey_Left); /* 展开行先收拢。 */
    xqTv_pressKeyG2(tv, XKey_Left); /* 列回退跳过隐藏列 1 ⇒ 列 0。 */
    xqTv_currentG2(tv, &r, &c);
    XQ_EQ_I64(r, 1);
    XQ_EQ_I64(c, 0); /* 左移同样跳过隐藏列。 */
    XTreeView_setColumnHidden(tv, 1, false);

    /* ⑤ 覆写 sibling 返回 false ⇒ 不换列（Qt 的 next.isValid() 门）。 */
    XAbstractItemView_setCurrentIndex(&tv->m_base, 1, 0);
    XTreeView_expand(tv, 1); /* 先展开（理由同 ②）。 */
    sm.m_failSibling = 1;
    xqTv_pressKeyG2(tv, XKey_Right);
    xqTv_currentG2(tv, &r, &c);
    XQ_EQ_I64(r, 1);
    XQ_EQ_I64(c, 0);
    sm.m_failSibling = 0;

    XClassDelete((XClass*)tv);
    XClassDeinit((XClass*)&sm);
}

/* ==================== B25：setAnimated 真消费（展开/折叠动画） ====================
 * Qt 依据（/home/xinyue/Qt-src/6.8.3/Src/qtbase/src/widgets/itemviews/）：
 *   - `QTreeView::setAnimated` / `isAnimated`（qtreeview.cpp:873-879）：
 *     属性缺省 false，setter 只置 `animationsEnabled`。
 *   - `QTreeViewPrivate::expand`（:3156-3190，prepare :3168 / layout :3176 /
 *     emit :3182 / begin :3185）：`emitSignal && animationsEnabled`
 *     ⇒ `prepareAnimatedOperation(item, Forward)` → `layout(item)` 同步 →
 *     emit expanded → `beginAnimatedOperation()`（:3293-3315；**空矩形不 start**，
 *     :3309）。
 *   - `QTreeViewPrivate::collapse`（:3224-3268；prepare :3244 / removeViewItems
 *     :3260 / emit :3262 / begin :3265）镜像（Backward）。
 *   - 动画时长缺省 250ms（corelib/animation/qvariantanimation.cpp:152
 *     `duration(250)`）、缓动 InOutQuad（qtreeview_p.h:84）。
 *   - `expandAll`（:2744-2754）走 `d->layout(-1, true)`，**不**逐项动画
 *     （`collapseAll` :2809-2833、`expandToDepth` :2835-2878 同样不播）。
 *
 * 本视图的登记差异（XTreeView.h setAnimated @note）：无离屏快照合成管线，
 * 且可见行集扁平（缩进层级恒 0）⇒ Qt 的子项带动画带恒为空矩形，Qt 本尊对
 * 这些行也不播动画⇒ 本库把展开/折叠的**唯一可见差异**（分支带指示器竖笔画）
 * 按同一 250ms/InOutQuad 插值。本条用例锁：
 *   ① animated 读回（缺省 false / true 往返）；
 *   ② 展开/折叠路径在 animated=true 下**不崩**且状态**同步**翻转（不阻塞）；
 *   ③ 动画**真被消费**：animated=false 时笔画立即到位；animated=true 时首帧
 *      仍是「上一状态」的笔画，时长后到达终态（= 标志确实改变了绘制时序）；
 *   ④ 叶子行（无子条目，无指示器）不启动动画（Qt 空带短路的等价门）；
 *   ⑤ 关闭开关立刻收口在途动画（X 扩展）；
 *   ⑥ expandAll/collapseAll **不**启动动画（Qt :2744-2754 / :2809-2833）。 */

/** @brief 给 (row,col) 登记「根节点 + 1 个子节点」。
 *  @details 本库模型是「平铺单元格 + 节点树」双承载：可见行仍是模型根行，
 *           但 `hasChildrenAtIndex` 走节点子表 ⇒ 只有登记子节点后 paintEvent
 *           才画 `+`/`-`（判据 xtvw_rowHasChildren，与命中同源）。 */
static void xtq_attachChild(XAbstractItemModel* m, int row, int col)
{
    XModelIndex idx;
    int id;
    if (!m) return;
    id = XAbstractItemModel_appendTreeNode(m, NULL, row, col);
    if (id < 0) return;
    idx = XAbstractItemModel_indexTree(m, row, col, NULL);
    if (!XModelIndex_isValid(&idx)) return;
    (void)XAbstractItemModel_appendTreeNode(m, &idx, 0, 0);
}

/** @brief 指示器竖笔画在 x=cx 上的**墨迹像素数**（排除横笔画所在行 cy）。
 *  @details 静止态：展开 ⇒ 0（只画横线 `-`）、收起 ⇒ 6（`+` 竖笔画
 *           cy±1..3，端点包含与否由光栅化决定，断言用阈值 ≥4）；动画
 *           窗口内为缓动插值（paintEvent 对 m_animIndicator 的消费点）。
 *           用「计数」而非精确端点，避免依赖 drawLine 端点闭开约定。 */
static int xtq_strokeInk(const XImage* shot, int cx, int cy, int rowTop,
                         int rowBottom, uint32_t ink)
{
    int count = 0;
    int y;
    if (!shot) return -1;
    if (rowTop < cy - 4) rowTop = cy - 4;
    if (rowBottom > cy + 4) rowBottom = cy + 4;
    for (y = rowTop; y <= rowBottom; ++y) {
        if (y == cy) continue;                    /* 横笔画行不计。 */
        if (XImage_pixel(shot, cx, y) == ink) ++count;
    }
    return count;
}

XQ_TEST(XTreeView, animatedDrivesExpandCollapseIndicator)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XImage* shot;
    XImage* shot2;
    const uint32_t ink = 0xFF888888u;      /* paintEvent 指示器笔色（同源常量）。 */
    const int cx = 24;                     /* 树列 0 左缘 0 + indentation 20 + 4。 */
    const int cy0 = 20 + 24 / 2;           /* 表头 20 + 行高 24 的中心 = 32。 */
    const int cy1 = 20 + 24 + 24 / 2;      /* 行 1 中心 = 56。 */
    int64_t t0;
    int h;
    int i;
    bool sawLagged;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XWidget_resize((XWidget*)tv, 320, 240);
    XAbstractItemModel_setDimension(m, 2, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "r0");
    XAbstractItemModel_setData_2(m, 1, 0, "r1");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    xtq_attachChild(m, 0, 0);   /* 仅行 0 有子条目 ⇒ 仅行 0 有指示器。 */

    /* ① 缺省 false + 读回（qtreeview.cpp:862-879 属性缺省 false）。 */
    XQ_CHECK_MSG(!XTreeView_isAnimated(tv),
                 "animated 缺省应为 false（qtreeview.cpp:862-871 文档）");

    /* ② animated=false：展开**立刻**生效（不阻塞布局），竖笔画立刻消失；
     *    折叠同样立刻恢复全笔画。 */
    XTreeView_expand(tv, 0);
    XQ_CHECK(XTreeView_isExpanded(tv, 0));
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    XQ_EQ_I64(xtq_strokeInk(shot, cx, cy0, 20, 44, ink), 0);
    XClassDelete((XClass*)shot);
    XTreeView_collapse(tv, 0);
    XQ_CHECK(!XTreeView_isExpanded(tv, 0));
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    XQ_CHECK_MSG(xtq_strokeInk(shot, cx, cy0, 20, 44, ink) >= 4,
                 "animated=false 收起的竖笔画应立刻满格（'+'）");
    XClassDelete((XClass*)shot);

    /* ③ animated=true：读回 + 展开路径不崩 + 状态**同步**翻转（Qt 的
     *    layout(item) 先于 beginAnimatedOperation，:3176/:3182）。
     *    动画窗口的取证用**逐帧采样**而不是固定时刻（抗机器快慢抖动）：
     *    窗口内笔画从「收起全笔画」缓动到「展开无笔画」⇒ 必出现 h>0 的
     *    中间帧；animated=false 时所有帧恒 0（上一段已锁）⇒ 出现中间帧
     *    就证明 m_animated **确实被绘制路径消费**。 */
    XTreeView_setAnimated(tv, true);
    XQ_CHECK_MSG(XTreeView_isAnimated(tv), "setAnimated(true) 应可读回");
    sawLagged = false;
    t0 = XDateTime_currentMSecsSinceEpoch();
    XTreeView_expand(tv, 0);
    XQ_CHECK_MSG(XTreeView_isExpanded(tv, 0),
                 "animated=true 时展开状态仍须同步翻转（不得阻塞/延迟布局）");
    for (i = 0; i < 40; ++i) {
        shot = XWidget_grab((XWidget*)tv);
        XQ_REQUIRE(shot != NULL);
        h = xtq_strokeInk(shot, cx, cy0, 20, 44, ink);
        XClassDelete((XClass*)shot);
        if (h > 0) sawLagged = true;
        if (XDateTime_currentMSecsSinceEpoch() - t0 >= 400) break;
        xqTv_spinUntil(t0, (int64_t)(i + 1) * 10);
        XQ_CHECK_MSG(XTreeView_isExpanded(tv, 0),
                     "动画窗口内展开状态不得回退（布局不参与动画）");
    }
    XQ_CHECK_MSG(sawLagged,
                 "animated=true 的展开必须出现动画中间帧（竖笔画仍可见）；"
                 "恒为终态说明 m_animated 未被消费");
    /* 时长（250ms）之后：终态 = 展开（无竖笔画）。 */
    xqTv_spinUntil(t0, 400);
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    XQ_EQ_I64(xtq_strokeInk(shot, cx, cy0, 20, 44, ink), 0);
    XClassDelete((XClass*)shot);

    /* ④ 收起镜像：状态立刻折叠、窗口内出现「无笔画」的起始帧，时长后回到
     *    全笔画（+）。 */
    sawLagged = false;
    t0 = XDateTime_currentMSecsSinceEpoch();
    XTreeView_collapse(tv, 0);
    XQ_CHECK(XTreeView_isExpanded(tv, 0) == false);
    for (i = 0; i < 40; ++i) {
        shot = XWidget_grab((XWidget*)tv);
        XQ_REQUIRE(shot != NULL);
        h = xtq_strokeInk(shot, cx, cy0, 20, 44, ink);
        XClassDelete((XClass*)shot);
        if (h <= 2) sawLagged = true;  /* 起点=展开态（0 墨迹）；误取终态 ≥4 时不算。 */
        if (XDateTime_currentMSecsSinceEpoch() - t0 >= 400) break;
        xqTv_spinUntil(t0, (int64_t)(i + 1) * 10);
    }
    XQ_CHECK_MSG(sawLagged,
                 "animated=true 的收起必须出现『几乎无笔画』的起始帧；"
                 "首帧即满格说明 m_animated 未被消费");
    xqTv_spinUntil(t0, 400);
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    XQ_CHECK_MSG(xtq_strokeInk(shot, cx, cy0, 20, 44, ink) >= 4,
                 "收起动画结束后竖笔画应回到满格（'+'）");
    XClassDelete((XClass*)shot);

    /* ⑤ 叶子行（行 1 无子节点 ⇒ 无指示器）不启动动画：点击/展开不崩，
     *    该行中心也没有任何笔画像素（Qt 空带短路 :3309 的等价门）。 */
    XTreeView_expand(tv, 1);
    XQ_CHECK(XTreeView_isExpanded(tv, 1));
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    XQ_EQ_I64(xtq_strokeInk(shot, cx, cy1, 44, 68, ink), 0);
    XClassDelete((XClass*)shot);
    XTreeView_collapse(tv, 1);

    /* ⑥ 关闭开关立刻收口在途动画（X 扩展）：动画中段关开关 ⇒ 立即回到
     *    静止口径（展开 ⇒ 无笔画），不必等 250ms。 */
    XTreeView_expand(tv, 0);            /* 行 0 处于折叠 ⇒ 启动收起→展开动画。 */
    t0 = XDateTime_currentMSecsSinceEpoch();
    xqTv_spinUntil(t0, 40);
    XTreeView_setAnimated(tv, false);
    XQ_CHECK(!XTreeView_isAnimated(tv));
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    XQ_EQ_I64(xtq_strokeInk(shot, cx, cy0, 20, 44, ink), 0);
    XClassDelete((XClass*)shot);

    /* ⑦ expandAll/collapseAll 不启动逐行动画（Qt :2744-2754 / :2809-2833）：
     *    collapseAll 后首帧就是静态 `+`（若误启动动画则首帧为展开态 0）。 */
    XTreeView_setAnimated(tv, true);
    XTreeView_collapseAll(tv);
    XQ_CHECK(!XTreeView_isExpanded(tv, 0));
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    XQ_CHECK_MSG(xtq_strokeInk(shot, cx, cy0, 20, 44, ink) >= 4,
                 "collapseAll 不播动画：首帧即静态 '+'（Qt :2809-2833）");
    XClassDelete((XClass*)shot);
    XTreeView_expandAll(tv);
    XQ_CHECK(XTreeView_isExpanded(tv, 0));
    shot2 = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot2 != NULL);
    XQ_EQ_I64(xtq_strokeInk(shot2, cx, cy0, 20, 44, ink), 0);
    XClassDelete((XClass*)shot2);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/** @brief 任务书 ② 的锁（本文件既有实现 + 用例复核）：wordWrap=true 时长文本
 *         行高增加，wordWrap=false 回到单行。
 *  @details 与 `wordWrapGrowsRowAndDrawsWrappedLines`（:1046 起）同源但独立
 *           断言两侧极值，确保「真换行 + 行高自适应」这条消费链一旦断掉就红：
 *           列宽 100 下长文本 wrap 后行高 > 单行 24 且行 1 起点随之下移；
 *           关回 wrap 行高恢复 24、行 1 回到 20+24。 */
XQ_TEST(XTreeView, wordWrapGrowsLongTextRowAndRestoresSingleLine)
{
    XAbstractItemModel* model = NULL;
    XTreeView* tv = xtq_makeTree(&model);
    int hSingle;
    int hWrap;
    XQ_REQUIRE(tv != NULL && model != NULL);

    hSingle = XTreeView_visualRect(tv, 0, 0).height;
    XQ_EQ_I64(hSingle, 24);
    XQ_EQ_I64(XTreeView_visualRect(tv, 1, 0).y, 20 + 24);

    XTreeView_setWordWrap(tv, true);
    XQ_CHECK(XTreeView_wordWrap(tv));
    hWrap = XTreeView_visualRect(tv, 0, 0).height;
    XQ_CHECK_MSG(hWrap > hSingle,
                 "wordWrap=true 时长文本行高应增加（wrap=%d 单行=%d）",
                 hWrap, hSingle);
    XQ_EQ_I64(XTreeView_visualRect(tv, 1, 0).y, 20 + hWrap);

    XTreeView_setWordWrap(tv, false);
    XQ_CHECK(!XTreeView_wordWrap(tv));
    XQ_EQ_I64(XTreeView_visualRect(tv, 0, 0).height, hSingle);
    XQ_EQ_I64(XTreeView_visualRect(tv, 1, 0).y, 20 + 24);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/**
 * @brief      〔2026-12-03 Qt 6.8 对齐〕setSelectionModel：缺省模型以视图为
 *             QObject 父、换挂不删旧模型、未绑定入参拒收，且表头借用指针
 *             始终跟随**最终确定**的选择模型。
 * @details    对齐依据 `QTreeView::setSelectionModel`（qtreeview.cpp:233-243）
 *             + `QAbstractItemView::setSelectionModel`（qabstractitemview.cpp:
 *             759-762 缺省模型 `new QItemSelectionModel(d->model, this)`；
 *             :796-801 模型门拒收；:806-812 旧模型归应用/其 parent ⇒ 视图
 *             不删）。表头只借用指针（paintSection highlightSections 依据，
 *             qheaderview.cpp:2860-2878），故每次换挂/拒收后都必须指向
 *             视图当前模型，绝不指向被拒入参或已失效旧值。
 */
XQ_TEST(XTreeView, setSelectionModelOwnershipAndHeaderSync)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XHeaderView* hh;
    XItemSelectionModel* def;
    XItemSelectionModel* bound;
    XItemSelectionModel* fresh;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    hh = XTreeView_header(tv);
    XQ_REQUIRE(hh != NULL);
    def = XAbstractItemView_selectionModel(&tv->m_base);
    XQ_REQUIRE(def != NULL);

    /* ① init：缺省模型是视图子对象（qabstractitemview.cpp:759-762），表头
     *    借用同一指针。 */
    XQ_CHECK_MSG(XObject_parent((XObject*)def) == (XObject*)tv,
                 "缺省选择模型以视图为 QObject 父");
    XQ_CHECK_MSG(XHeaderView_selectionModel(hh) == def,
                 "init 后表头借用缺省选择模型");

    /* ② 换挂已绑定视图模型的入参 ⇒ 采纳；旧的自建模型**不删**（:806-812，
     *    作为视图子对象继续存活）；表头跟随最终模型。 */
    bound = XItemSelectionModel_create();
    XQ_REQUIRE(bound != NULL);
    XItemSelectionModel_setModel(bound, m);
    XAbstractItemView_setSelectionModel(&tv->m_base, bound);
    XQ_CHECK(XAbstractItemView_selectionModel(&tv->m_base) == bound);
    XQ_CHECK_MSG(XHeaderView_selectionModel(hh) == bound,
                 "换挂后表头借用新选择模型（qtreeview.cpp:238）");
    XQ_CHECK_MSG(XItemSelectionModel_model(def) == m,
                 "旧的自建选择模型换挂后仍存活（视图不删旧模型）");

    /* ③ 未绑定模型的入参 ⇒ 拒收（:796-801）；视图/表头都保持原模型，
     *    入参不被绑定（纯 no-op）。 */
    fresh = XItemSelectionModel_create();
    XQ_REQUIRE(fresh != NULL);
    XAbstractItemView_setSelectionModel(&tv->m_base, fresh);
    XQ_CHECK_MSG(XAbstractItemView_selectionModel(&tv->m_base) == bound,
                 "未绑定模型的入参被拒收（视图保持原模型）");
    XQ_CHECK_MSG(XHeaderView_selectionModel(hh) == bound,
                 "拒收后表头不得指向被拒模型");
    XQ_CHECK_MSG(XItemSelectionModel_model(fresh) == NULL,
                 "拒收不绑定入参模型（纯 no-op）");
    XClassDelete((XClass*)fresh);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)bound);   /* 外部借用（Qt :782-786）。 */
    XClassDelete((XClass*)m);
}

/* ==================== 〔SP-03 2026-12-05〕根下子节点数据通道 ====================
 * Qt 依据：QTreeView 的 visible 子项取数以 `model->index(row, column,
 * d->root)` 为父（qtreeview.cpp:223-228 的根转发 + 基类枚举）；子节点 row
 * 是父内行号。本用例用「根下子行从 (5,0) 起」的子树锁
 * resizeColumnToContents 的文本测量：顶层是 20 个 'W'（宽），根下子节点
 * 只有 "a"（窄）⇒ 按根取数时列宽必须显著小于顶层宽文本；平面回退会量到
 * 顶层长文本而变宽。
 */
XQ_TEST(XTreeView, setRootIndexChildDataFollowsRoot)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XModelIndex rootIdx;
    XModelIndex c5;
    XModelIndex c6;
    XString* s;
    XFont font;
    int wide;
    int narrow;
    int colW;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XWidget_resize((XWidget*)tv, 480, 240);
    XAbstractItemModel_setDimension(m, 4, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "WWWWWWWWWWWWWWWWWWWW");
    XAbstractItemModel_setData_2(m, 1, 0, "WWWWWWWWWWWWWWWWWWWW");
    XAbstractItemModel_setData_2(m, 2, 0, "WWWWWWWWWWWWWWWWWWWW");
    XAbstractItemModel_setData_2(m, 3, 0, "WWWWWWWWWWWWWWWWWWWW");
    XAbstractItemView_setModel_base(&tv->m_base, m);

    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, NULL, 2, 0) >= 0);
    rootIdx = XAbstractItemModel_indexTree(m, 2, 0, NULL);
    XQ_REQUIRE(XModelIndex_isValid(&rootIdx));
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &rootIdx, 5, 0) >= 0);
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &rootIdx, 6, 0) >= 0);
    c5 = XAbstractItemModel_indexTree(m, 5, 0, &rootIdx);
    c6 = XAbstractItemModel_indexTree(m, 6, 0, &rootIdx);
    XQ_REQUIRE(XModelIndex_isValid(&c5) && XModelIndex_isValid(&c6));
    s = XString_create_utf8("a");
    XQ_REQUIRE(s != NULL);
    XQ_CHECK(XAbstractItemModel_setDataRoleIndex(
        m, &c5, XItemDataRole_DisplayRole, s));
    XClassDelete((XClass*)s);
    s = XString_create_utf8("b");
    XQ_REQUIRE(s != NULL);
    XQ_CHECK(XAbstractItemModel_setDataRoleIndex(
        m, &c6, XItemDataRole_DisplayRole, s));
    XClassDelete((XClass*)s);

    font = XWidget_font((const XWidget*)tv);
    wide = XPainter_textWidth(&font, "WWWWWWWWWWWWWWWWWWWW");
    narrow = XPainter_textWidth(&font, "a");
    XClassDeinit((XClass*)&font);
    XQ_REQUIRE(wide > narrow + 40); /* 两文本有区分力。 */

    XAbstractItemView_setRootIndex(&tv->m_base, 2, 0);
    XQ_EQ_I64(XAbstractItemView_rootRowCount(&tv->m_base), 2);
    XQ_EQ_STR(XAbstractItemView_itemText(
                  &tv->m_base, 0, 0, XItemDataRole_DisplayRole), "a");
    XQ_EQ_STR(XAbstractItemView_itemText(
                  &tv->m_base, 1, 0, XItemDataRole_DisplayRole), "b");
    XTreeView_resizeColumnToContents(tv, 0);
    colW = XTreeView_columnWidth(tv, 0);
    XQ_CHECK_MSG(colW < wide,
                 "根下窄文本列宽(%d) 应小于顶层宽文本宽(%d)（平面回退会变宽）",
                 colW, wide);
    XQ_CHECK_MSG(colW >= narrow, "列宽(%d) 至少容纳子节点文本宽(%d)",
                 colW, narrow);

    /* 复位全量根：回到顶层宽文本（测量恢复）。 */
    XAbstractItemView_reset(&tv->m_base);
    XQ_EQ_STR(XAbstractItemView_itemText(
                  &tv->m_base, 0, 0, XItemDataRole_DisplayRole),
              "WWWWWWWWWWWWWWWWWWWW");
    XTreeView_resizeColumnToContents(tv, 0);
    XQ_CHECK_MSG(XTreeView_columnWidth(tv, 0) >= wide,
                 "复位后列宽(%d) 应跟随顶层宽文本(%d)",
                 XTreeView_columnWidth(tv, 0), wide);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== 第八波 TREE：firstColumnSpanned / dataChanged ====================
 * 取证：Qt 6.8 qtreeview.cpp:599-606（isFirstColumnSpanned）、
 *       :617-637（setFirstColumnSpanned 落 spanningIndexes + viewport->update）、
 *       :2194-2202（reset 清 spanningIndexes）、
 *       :642-686（QTreeView::dataChanged 覆写：刷行高缓存 + 回落基类）、
 *       qabstractitemview.cpp:4368-4400（基类 roles 门/编辑器/区间刷新）。
 */

/** @brief 首列跨行：真存储 + 查询 + 绘制消费 + 同值早退 + reset 清空。 */
XQ_TEST(XTreeView, firstColumnSpannedStoresConsumesAndResets)
{
    XAbstractItemModel* model = NULL;
    XTreeView* tv = xtq_makeTree(&model);
    int hPlain;
    int hSpan;
    uint32_t epoch;
    XQ_REQUIRE(tv != NULL && model != NULL);

    /* 缺省逐行 false（Qt 空 spanningIndexes ⇒ false），越界/负值同。 */
    XQ_CHECK(!XTreeView_isFirstColumnSpanned(tv, 0));
    XQ_CHECK(!XTreeView_isFirstColumnSpanned(tv, 1));
    XQ_CHECK(!XTreeView_isFirstColumnSpanned(tv, 99));
    XQ_CHECK(!XTreeView_isFirstColumnSpanned(tv, -1));

    /* wrap + 窄列：长文本换行增高。 */
    XTreeView_setWordWrap(tv, true);
    hPlain = XTreeView_visualRect(tv, 0, 0).height;
    XQ_CHECK(hPlain > 24);

    /* 跨行首格按视口全宽换行 ⇒ 行数减少、行高下降（旧行为恒 false、
     * 不存储 ⇒ 此断言必不成立）。 */
    XTreeView_setFirstColumnSpanned(tv, 0, true);
    XQ_CHECK(XTreeView_isFirstColumnSpanned(tv, 0));
    XQ_CHECK(!XTreeView_isFirstColumnSpanned(tv, 1));
    hSpan = XTreeView_visualRect(tv, 0, 0).height;
    XQ_CHECK_MSG(hSpan < hPlain,
                 "跨行首格应按全宽测高（span=%d plain=%d）", hSpan, hPlain);

    /* 同值早退：再置 true 不推进测高代数；真变化推进。 */
    epoch = tv->m_autoHeightEpoch;
    XTreeView_setFirstColumnSpanned(tv, 0, true);
    XQ_EQ_I64(tv->m_autoHeightEpoch, epoch);
    XTreeView_setFirstColumnSpanned(tv, 0, false);
    XQ_CHECK(tv->m_autoHeightEpoch > epoch);
    XQ_CHECK(!XTreeView_isFirstColumnSpanned(tv, 0));
    XQ_EQ_I64(XTreeView_visualRect(tv, 0, 0).height, hPlain);

    /* reset 清跨行态（Qt qtreeview.cpp:2199 spanningIndexes.clear()）。 */
    XTreeView_setFirstColumnSpanned(tv, 1, true);
    XQ_CHECK(XTreeView_isFirstColumnSpanned(tv, 1));
    XAbstractItemView_reset(&tv->m_base);
    XQ_CHECK(!XTreeView_isFirstColumnSpanned(tv, 0));
    XQ_CHECK(!XTreeView_isFirstColumnSpanned(tv, 1));

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/** @brief 首列跨行表的 copy/move 全生命周期（深拷贝独立、move 转移并掏空源）。 */
XQ_TEST(XTreeView, firstColumnSpannedFollowsCopyMove)
{
    XTreeView* src =
        XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XTreeView* dst =
        XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XTreeView* moved =
        XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* ms = XAbstractItemModel_create();
    XAbstractItemModel* md = XAbstractItemModel_create();
    XQ_REQUIRE(src != NULL && dst != NULL && moved != NULL &&
               ms != NULL && md != NULL);
    XAbstractItemModel_setDimension(ms, 2, 1);
    XAbstractItemModel_setDimension(md, 2, 1);
    XAbstractItemView_setModel_base(&src->m_base, ms);
    XAbstractItemView_setModel_base(&dst->m_base, md);
    XTreeView_setFirstColumnSpanned(src, 0, true);
    XQ_CHECK(XTreeView_isFirstColumnSpanned(src, 0));

    /* 深拷贝：标记随副本走，且改源不影响副本（各自独立分配）。 */
    XClassCopy((XClass*)dst, (const XClass*)src);
    XQ_CHECK(XTreeView_isFirstColumnSpanned(dst, 0));
    XQ_CHECK(!XTreeView_isFirstColumnSpanned(dst, 1));
    XTreeView_setFirstColumnSpanned(src, 0, false);
    XQ_CHECK(XTreeView_isFirstColumnSpanned(dst, 0));

    /* move：标记随对象走，源归默认（旧行为无数组 ⇒ 两者恒 false）。 */
    XTreeView_setFirstColumnSpanned(src, 0, true);
    XClassMove((XClass*)moved, (XClass*)src);
    XQ_CHECK(XTreeView_isFirstColumnSpanned(moved, 0));
    XQ_CHECK(!XTreeView_isFirstColumnSpanned(src, 0));

    XClassDelete((XClass*)moved);
    XClassDelete((XClass*)dst);
    XClassDelete((XClass*)src);
    XClassDelete((XClass*)md);
    XClassDelete((XClass*)ms);
}

/** @brief dataChanged 覆写槽：已注册 + 经基类虚表分派命中本类覆写。 */
XQ_TEST(XTreeView, dataChangedVirtualSlotOverride)
{
    XAbstractItemModel* model = NULL;
    XTreeView* tv = xtq_makeTree(&model);
    uint32_t epoch;
    XQ_REQUIRE(tv != NULL && model != NULL);

    /* 旧行为：XTreeView 未挂 EXAbstractItemView_DataChanged ⇒ 槽位为空。 */
    XQ_CHECK(XClassGetVirtualFunc(tv, EXAbstractItemView_DataChanged, bool)
             != NULL);

    /* 经基类 _base 分派必须命中覆写槽 ⇒ 逐行测高代数推进；旧行为走
     * VXAbstractItemView_dataChanged（不碰树测高缓存）⇒ 代数不变。 */
    epoch = tv->m_autoHeightEpoch;
    XAbstractItemView_dataChanged_base(&tv->m_base, 0, 0, 0, 0, 0);
    XQ_CHECK(tv->m_autoHeightEpoch > epoch);

    /* 公开薄封装同样经虚表分派（不再自行整刷绕过 roles 门）。 */
    epoch = tv->m_autoHeightEpoch;
    XTreeView_dataChanged(tv, 0, 0, 0, 0);
    XQ_CHECK(tv->m_autoHeightEpoch > epoch);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
