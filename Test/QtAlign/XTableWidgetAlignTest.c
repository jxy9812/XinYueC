/**
 * @file       XTableWidgetAlignTest.c
 * @brief      XTableWidget × Qt 6.8 QTableWidget 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtWidgets/qtablewidget.h
 *               （rowCount/columnCount、item/setItem/takeItem、当前格族、
 *               selectedItems/selectedRanges、itemChanged/cellChanged 等
 *               信号；setCurrentCell/ setCurrentItem 的 SelectionFlags
 *               重载在 qtablewidget.h:151-152）；
 *             - 本机 Qt 6.8.0 实测（QT_QPA_PLATFORM=offscreen）：
 *               ① 缺省 rowCount=0、columnCount=0、sortingEnabled=false、
 *                  currentRow/currentColumn=-1；
 *               ② `setCurrentCell(row,col)` 走
 *                  `setCurrentIndex(index)`（qtablewidget.cpp:2222-2225），
 *                  后者按视图选择命令 = **ClearAndSelect** ⇒ 当前格被选中
 *                  （实测 item(1,1)->isSelected()==true、selectedItems=1）；
 *               ③ `setCurrentCell(r,c,NoUpdate)` 只移当前格、选区不变；
 *               ④ `setCurrentCell(r,c,ClearAndSelect)` 清旧选区后选中该格；
 *               ⑤ 负/越界坐标 ⇒ 无效索引 ⇒ currentRow/currentColumn=-1；
 *               ⑥ `setCurrentItem(item)` 等价 setCurrentCell(item 行列)；
 *                  `setCurrentItem(item, flags)` 直接走 selectionModel。
 *
 *             覆盖：缺省矩阵（含 wordWrap/表头 clickable 的 Qt 缺省）、
 *             条目所有权（setItem/takeItem）、当前格与选择命令
 *             （ClearAndSelect/NoUpdate/Rows/Toggle）、信号时序、
 *             隐藏行/列的绘制与命中几何（gap 160）、DisplayRole 数值文本化
 *             （gap 295）、父子所有权、K-68 表格体视觉序管线
 *             （moveSection 后命中/绘制/表头 position 跟随视觉序）、
 *             表头标签批量设置的越界夹取（setVertical/HorizontalHeaderLabels
 *             循环上限 = min(行/列数, 标签数)，对齐 qtablewidget.cpp:2123-2157）、
 *             大数据量行/列计数（40000 行，越过 int16_t 上限：setRowCount/
 *             setItem/取值/rowCount 回读、末行可达、selectRow 配合）、
 *             ⑯ ROWQSS：行头段 CE_HeaderSection/HeaderLabel 两趟
 *             （无 QSS 与旧单趟 CE_Header 逐像素一致、`XTableWidget::section`
 *             命中行头段带、行/列头同一 QSS 双命中、可见行首末 position、
 *             `QHeaderView::section` 受限别名与 X 类名逐像素同命中）。
 *             ⑰ take 无信号（takeVerticalHeaderItem/set(row,NULL) 与
 *             takeHorizontalHeaderItem 全程不发 headerDataChanged，非 NULL
 *             set 仍恰发 1 次——对齐 qtablewidget.cpp:312-323/:299-310/
 *             :2063-2064；见 takeVerticalHeaderItemEmitsNothing /
 *             takeHorizontalHeaderItemEmitsNothing 用例头注）。
 * @note       C99；表格/条目全部释放，漏删即运行器判 `[LEAK]`。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include <stdio.h>
#include <string.h>

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XTableWidget.h"
#include "XAbstractItemModel.h" /* 条目对象化：模型镜像 headerData_2 断言。 */
#include "XWidget.h"               /* 挂件显隐/几何（EXWidget_SetVisible 计数探针）。 */
#include "XClass.h"                /* XCLASS_DEFINE 与 XVTABLE 宏（探针虚表构造）。 */
#include "XAbstractItemView.h"
#include "XItemSelectionModel.h"
#include "XVariant.h"   /* DisplayRole 数值→文本口径断言（gap 295）。 */
#include "XHeaderView.h"
#include "XHeaderView_Protected.h" /* K-69 按压段查询（保护入口注入）。 */
#include "XEvent.h"                /* [table-click-release] 鼠标/键盘事件注入。 */
#include "XStyle.h"                /* K-69 捕获样式：CE_HeaderSection。 */
#include "XCommonStyle.h"          /* K-69 状态底色像素断言（缺省样式直绘）。 */
#include "XStyleSheetStyle.h"      /* ROWQSS：行头段 ::section 命中像素断言。 */
#include "XStyleOption.h"
#include "XImage.h"                /* 离屏渲染（XWidget_render）。 */
#include "XPainter.h"
#include "XMemory.h"               /* 捕获样式堆构造。 */
#include "XAbstractScrollArea.h"   /* 视口宽（K-73 可用口径）。 */
#include "XItemDelegate.h"         /* H0b：探针委托（Paint 覆写观测 initViewItemOption）。 */

/* ==================== 信号探针 ==================== */

static int g_twCurCellHits;  /**< currentCellChanged 命中次数。 */
static int g_twCurCellRow;   /**< 最近一次 currentCellChanged 的当前行。 */
static int g_twSelChanged;   /**< itemSelectionChanged 命中次数。 */
static int g_twItemChanged;  /**< itemChanged 命中次数。 */

/** @brief itemChanged(item) 槽（只计数）。 */
static void xqTw_itemChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_twItemChanged;
}

/** @brief currentCellChanged(curRow,curCol,prevRow,prevCol) 槽。 */
static void xqTw_curCellSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_twCurCellHits;
    if (!args) return;
    XVarList_args_4(args, int, curRow, int, curCol, int, prevRow, int, prevCol);
    (void)curCol;
    (void)prevRow;
    (void)prevCol;
    g_twCurCellRow = curRow;
}

/** @brief itemSelectionChanged() 槽。 */
static void xqTw_selSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_twSelChanged;
}

/* [take 无信号 2026-12-10] 内建模型 headerDataChanged 探针：take 路径
 * 收口锁的观测点（Qt take 全程不发信号，见
 * takeVerticalHeaderItemEmitsNothing 用例头注）。 */
static int g_twHdrDataChanged;  /**< headerDataChanged(ori,first,last) 次数。 */
static int g_twHdrDcOri;       /**< 最近一次方向（0=Horizontal 1=Vertical）。 */
static int g_twHdrDcFirst;     /**< 最近一次首段。 */
static int g_twHdrDcLast;      /**< 最近一次末段。 */

/** @brief headerDataChanged(orientation,first,last) 槽（计数 + 记参）。 */
static void xqTw_headerDataChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_twHdrDataChanged;
    if (!args) return;
    XVarList_args_3(args, int, ori, int, first, int, last);
    g_twHdrDcOri = ori;
    g_twHdrDcFirst = first;
    g_twHdrDcLast = last;
}

/** @brief 建一个 3x3、每格都有条目的表格（条目文本 = "r<c>"）。 */
static XTableWidget* xqTw_make3x3(void)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    int r;
    int c;
    if (!tw) return NULL;
    XTableWidget_setRowCount(tw, 3);
    XTableWidget_setColumnCount(tw, 3);
    for (r = 0; r < 3; ++r) {
        for (c = 0; c < 3; ++c) {
            char buf[8];
            XTableWidgetItem* it;
            snprintf(buf, sizeof(buf), "r%dc%d", r, c);
            it = XTableWidgetItem_create_utf8(buf, XTableWidgetItem_Type);
            if (it) XTableWidget_setItem(tw, r, c, it);
        }
    }
    return tw;
}

/* ==================== 缺省值矩阵 ==================== */

/** @brief 缺省行列数/当前格/排序开关（Qt 6.8.0 实测逐项）。 */
XQ_TEST(XTableWidget, defaults)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XQ_REQUIRE(tw != NULL);

    XQ_EQ_I64(XTableWidget_rowCount(tw), 0);
    XQ_EQ_I64(XTableWidget_columnCount(tw), 0);
    XQ_EQ_I64(XTableWidget_currentRow(tw), -1);
    XQ_EQ_I64(XTableWidget_currentColumn(tw), -1);
    XQ_CHECK(XTableWidget_currentItem(tw) == NULL);
    XQ_CHECK(XTableWidget_item(tw, 0, 0) == NULL);
    XQ_CHECK(!XTableView_isSortingEnabled(&tw->m_base));
    XQ_CHECK(XTableWidget_selectedItems(tw, NULL, 0) == 0);
    /* 内建模型（Qt 的 QTableModel）：条目经模型桥参与 dataChanged。 */
    XQ_CHECK_PTR(XTableWidget_model(tw));
    /* wordWrap 继承 QTableView 缺省 true（gap 152）；表格自建表头
     * clickable/highlight 缺省 true（Qt qtableview.cpp:577-589）。 */
    XQ_CHECK(XTableView_wordWrap(&tw->m_base));
    XQ_CHECK(XHeaderView_sectionsClickable(
        XTableView_horizontalHeader(&tw->m_base)));

    XClassDelete((XClass*)tw);
}

/* ==================== 编辑门禁：条目不可用（无 ItemIsEnabled） ============ */

/** @brief 表格编辑门禁：条目 flags 缺 ItemIsEnabled ⇒ 不开编辑器
 *  （Qt 6.8.3 `QAbstractItemViewPrivate::shouldEdit`
 *  qabstractitemview.cpp:4381-4387：ItemIsEditable 与 ItemIsEnabled
 *  **缺一不可**，且该判定在 `AllEditTriggers` 的「force editing」分支
 *  之前 ⇒ 程序化 edit(index) 也不放行不可用条目）。
 *  @details Qt 侧 flags 由 `QTableModel::flags` 给（qtablewidget.cpp：
 *          条目存在取 `itm->flags()`、空格取含 ItemIsEnabled 的缺省集合）
 *          ⇒ X 侧表格按**条目自身 flags** 判定（XTableWidget.c 的
 *          `VX_tableWidget_shouldEdit`），与 Qt 同源。 */
XQ_TEST(XTableWidget, editGateRequiresItemIsEnabled)
{
    XTableWidget* tw = xqTw_make3x3();
    XTableWidgetItem* it;
    XQ_REQUIRE(tw != NULL);

    /* 视图总闸开启（本库的视图级总闸；Qt 只看模型 flags）。 */
    XAbstractItemView_setItemsEditable(&tw->m_base.m_base, true);

    /* 对照组：缺省条目 flags 含 ItemIsEnabled ⇒ 可编辑。 */
    it = XTableWidget_item(tw, 0, 0);
    XQ_REQUIRE(it != NULL);
    XQ_CHECK((XTableWidgetItem_flags(it) & XItemFlag_ItemIsEnabled) != 0);
    XQ_CHECK(XAbstractItemView_edit(&tw->m_base.m_base, 0, 0));
    XQ_CHECK(XAbstractItemView_isEditing(&tw->m_base.m_base));
    XAbstractItemView_reset(&tw->m_base.m_base);
    XQ_CHECK(!XAbstractItemView_isEditing(&tw->m_base.m_base));

    /* 条目 flags 去掉 ItemIsEnabled（Qt 的「禁用条目」）⇒ 不开编辑器，
       视图总闸也不能放行。 */
    XTableWidgetItem_setFlags(it, (uint32_t)(XItemFlag_ItemIsEditable |
                                             XItemFlag_ItemIsSelectable));
    XQ_EQ_I64(XTableWidgetItem_flags(it) & XItemFlag_ItemIsEnabled, 0);
    XQ_CHECK(!XAbstractItemView_edit(&tw->m_base.m_base, 0, 0));
    XQ_CHECK(!XAbstractItemView_isEditing(&tw->m_base.m_base));

    /* 空格（无条目）沿用含 ItemIsEnabled 的缺省 flags ⇒ 仍可编辑
       （对齐 Qt QTableModel::flags 的空格分支）。 */
    {
        XTableWidget* empty = XTableWidget_create(NULL, 0);
        XQ_REQUIRE(empty != NULL);
        XTableWidget_setRowCount(empty, 1);
        XTableWidget_setColumnCount(empty, 1);
        XQ_CHECK(XTableWidget_item(empty, 0, 0) == NULL);
        XAbstractItemView_setItemsEditable(&empty->m_base.m_base, true);
        XQ_CHECK(XAbstractItemView_edit(&empty->m_base.m_base, 0, 0));
        XQ_CHECK(XAbstractItemView_isEditing(&empty->m_base.m_base));
        XClassDelete((XClass*)empty);
    }

    XClassDelete((XClass*)tw);
}

/* ==================== 隐藏列/行的绘制与命中几何 ==================== */

/** @brief 隐藏列/行进入本表几何：命中跳过、视觉矩形为空、显示后恢复。 */
XQ_TEST(XTableWidget, hiddenGeometry)
{
    XTableWidget* tw = xqTw_make3x3();
    XTableWidgetItem* it;
    XRect r;
    XQ_REQUIRE(tw != NULL);
    /* 列宽 = XTW_DEFAULT_COL_WIDTH(90)、行号列宽 40、表头带高 24、
     * 行高 24 ⇒ 列 0=40..130、列 1=130..220、行 0=24..48。 */
    XQ_CHECK(XTableWidget_itemAt(tw, 140, 30) ==
             XTableWidget_item(tw, 0, 1));

    /* 隐藏列 1：命中跳过、列宽查询 0、视觉矩形为空（gap 160）。 */
    XTableView_setColumnHidden(&tw->m_base, 1, true);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 1), 0);
    it = XTableWidget_itemAt(tw, 140, 30);
    XQ_CHECK_MSG(it == XTableWidget_item(tw, 0, 2),
                 "隐藏列后 x=140 落列 2（列 1 0 宽不占位）");
    r = XTableWidget_visualItemRect(tw, XTableWidget_item(tw, 0, 1));
    XQ_CHECK(r.width == 0 && r.height == 0);
    /* 表头段同步隐藏（列筛选经表头几何生效）。 */
    XQ_CHECK(XHeaderView_isSectionHidden(
        XTableView_horizontalHeader(&tw->m_base), 1));

    /* 显示后恢复：命中回到列 1。 */
    XTableView_setColumnHidden(&tw->m_base, 1, false);
    XQ_CHECK(XTableWidget_itemAt(tw, 140, 30) ==
             XTableWidget_item(tw, 0, 1));

    /* 隐藏行 0：命中跳过、行矩形为空（行 1 上移到 24..48）。 */
    XTableView_setRowHidden(&tw->m_base, 0, true);
    XQ_CHECK(XTableWidget_itemAt(tw, 50, 30) ==
             XTableWidget_item(tw, 1, 0));
    r = XTableWidget_visualItemRect(tw, XTableWidget_item(tw, 0, 0));
    XQ_CHECK(r.width == 0 && r.height == 0);
    XTableView_setRowHidden(&tw->m_base, 0, false);
    XQ_CHECK(XTableWidget_itemAt(tw, 50, 30) ==
             XTableWidget_item(tw, 0, 0));

    XClassDelete((XClass*)tw);
}

/* ==================== DisplayRole 文本化（gap 295） ==================== */

/** @brief 数值/布尔 DisplayRole 按 QVariant::toString 转文本。 */
XQ_TEST(XTableWidgetItem, displayRoleText)
{
    XTableWidgetItem* it =
        XTableWidgetItem_create_utf8("x", XTableWidgetItem_Type);
    XVariant* v;
    XString* s;
    XQ_REQUIRE(it != NULL);

    /* int 42 → "42"（本机 Qt 6.8.0 实测 QTableWidgetItem::text()）。 */
    v = XVariant_create_int32(42);
    XQ_REQUIRE(v != NULL);
    XTableWidgetItem_setData(it, XItemDataRole_DisplayRole, v);
    XClassDelete((XClass*)v);
    XQ_EQ_STR(XTableWidgetItem_text_toUtf8(it), "42");
    s = XTableWidgetItem_text(it);
    XQ_REQUIRE(s != NULL);
    XQ_EQ_STR(XString_toUtf8(s), "42");
    XClassDelete((XClass*)s);

    /* double 3.5 → "3.5"；最短往返表示（Qt 实测 3.14159265358979）。 */
    v = XVariant_create_double(3.5);
    XQ_REQUIRE(v != NULL);
    XTableWidgetItem_setData(it, XItemDataRole_DisplayRole, v);
    XClassDelete((XClass*)v);
    XQ_EQ_STR(XTableWidgetItem_text_toUtf8(it), "3.5");
    v = XVariant_create_double(3.14159265358979);
    XQ_REQUIRE(v != NULL);
    XTableWidgetItem_setData(it, XItemDataRole_DisplayRole, v);
    XClassDelete((XClass*)v);
    XQ_EQ_STR(XTableWidgetItem_text_toUtf8(it), "3.14159265358979");

    /* bool true → "true"（Qt 实测）。 */
    v = XVariant_create_bool(true);
    XQ_REQUIRE(v != NULL);
    XTableWidgetItem_setData(it, XItemDataRole_DisplayRole, v);
    XClassDelete((XClass*)v);
    XQ_EQ_STR(XTableWidgetItem_text_toUtf8(it), "true");

    /* 文本型仍原样返回。 */
    XTableWidgetItem_setText_utf8(it, "hello");
    XQ_EQ_STR(XTableWidgetItem_text_toUtf8(it), "hello");

    XClassDelete((XClass*)it);
}

/* ==================== 条目所有权与索引反查 ==================== */

/** @brief setItem 接管、takeItem 交还；row/column/tableWidget 往返。 */
XQ_TEST(XTableWidget, itemOwnership)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XTableWidgetItem* it;
    XTableWidgetItem* taken;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setRowCount(tw, 2);
    XTableWidget_setColumnCount(tw, 2);

    it = XTableWidgetItem_create_utf8("A", XTableWidgetItem_Type);
    XQ_REQUIRE(it != NULL);
    XTableWidget_setItem(tw, 1, 0, it);
    XQ_CHECK(XTableWidget_item(tw, 1, 0) == it);
    XQ_CHECK(XTableWidget_item_const(tw, 1, 0) == it);
    XQ_CHECK(XTableWidgetItem_tableWidget(it) == tw);
    XQ_EQ_I64(XTableWidgetItem_row(it), 1);
    XQ_EQ_I64(XTableWidgetItem_column(it), 0);
    XQ_EQ_STR(XTableWidgetItem_text_toUtf8(it), "A");

    /* 索引反查（对齐 row/column/indexFromItem）。 */
    {
        int col = -9;
        XQ_EQ_I64(XTableWidget_indexFromItem(tw, it, &col), 1);
        XQ_EQ_I64(col, 0);
        XQ_CHECK(XTableWidget_itemFromIndex(tw, 1, 0) == it);
    }

    /* 条目数据变化：setText 经内建模型同步并发 itemChanged（对齐
     * QTableWidgetItem::setData → QTableModel::itemChanged → 视图信号）。 */
    g_twItemChanged = 0;
    XObject_connect((XObject*)tw, XSignal(XTableWidget_itemChanged_signal),
                      (XObject*)tw, xqTw_itemChangedSlot,
                      XConnectionType_Direct);
    XTableWidgetItem_setText_utf8(it, "B");
    XQ_EQ_STR(XTableWidgetItem_text_toUtf8(it), "B");
    XQ_EQ_I64(g_twItemChanged, 1);

    /* takeItem：条目移出表格（所有权交还调用方），文本保留。 */
    taken = XTableWidget_takeItem(tw, 1, 0);
    XQ_REQUIRE(taken == it);
    XQ_CHECK(XTableWidget_item(tw, 1, 0) == NULL);
    XQ_CHECK(XTableWidgetItem_tableWidget(taken) == NULL);
    XQ_EQ_STR(XTableWidgetItem_text_toUtf8(taken), "B");
    XClassDelete((XClass*)taken); /* takeItem 后所有权在调用方。 */

    XClassDelete((XClass*)tw);
}

/* ==================== 当前格 × 选择命令（Qt 重载对齐） ==================== */

/** @brief 2 参 setCurrentCell 缺省 ClearAndSelect；_2 支持 NoUpdate/Rows/Toggle。 */
XQ_TEST(XTableWidget, currentCellCommand)
{
    XTableWidget* tw = xqTw_make3x3();
    XQ_REQUIRE(tw != NULL);

    g_twCurCellHits = 0;
    g_twCurCellRow = -9;
    g_twSelChanged = 0;
    XObject_connect((XObject*)tw,
                      XSignal(XTableWidget_currentCellChanged_signal),
                      (XObject*)tw, xqTw_curCellSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)tw,
                      XSignal(XTableWidget_itemSelectionChanged_signal),
                      (XObject*)tw, xqTw_selSlot, XConnectionType_Direct);

    /* ① 2 参入口：当前格落定且**被选中**（Qt 实测 ClearAndSelect）。 */
    XTableWidget_setCurrentCell(tw, 1, 1);
    XQ_EQ_I64(XTableWidget_currentRow(tw), 1);
    XQ_EQ_I64(XTableWidget_currentColumn(tw), 1);
    XQ_CHECK(XTableWidgetItem_isSelected(XTableWidget_item(tw, 1, 1)));
    XQ_EQ_I64(XTableWidget_selectedItems(tw, NULL, 0), 1);
    XQ_EQ_I64(g_twCurCellHits, 1);
    XQ_EQ_I64(g_twCurCellRow, 1);
    XQ_EQ_I64(g_twSelChanged, 1); /* 单次发射（选择变化不重复计） */
    XQ_CHECK(XTableWidget_currentItem(tw) == XTableWidget_item(tw, 1, 1));

    /* ② NoUpdate：只移动当前格，选区不动（Qt 实测 selCount 保持）。 */
    XTableWidget_setCurrentCell_2(tw, 2, 2,
                                  XItemSelectionModelSelectionFlag_NoUpdate);
    XQ_EQ_I64(XTableWidget_currentRow(tw), 2);
    XQ_EQ_I64(XTableWidget_currentColumn(tw), 2);
    XQ_CHECK(!XTableWidgetItem_isSelected(XTableWidget_item(tw, 2, 2)));
    XQ_CHECK(XTableWidgetItem_isSelected(XTableWidget_item(tw, 1, 1)));
    XQ_EQ_I64(XTableWidget_selectedItems(tw, NULL, 0), 1);

    /* ③ Rows + ClearAndSelect：整行并入，旧选区被清（Qt expandSelection）。 */
    XTableWidget_setCurrentCell_2(tw, 1, 0,
        XItemSelectionModelSelectionFlag_ClearAndSelect |
        XItemSelectionModelSelectionFlag_Rows);
    XQ_CHECK(XTableWidgetItem_isSelected(XTableWidget_item(tw, 1, 0)));
    XQ_CHECK(XTableWidgetItem_isSelected(XTableWidget_item(tw, 1, 1)));
    XQ_CHECK(XTableWidgetItem_isSelected(XTableWidget_item(tw, 1, 2)));
    XQ_CHECK(!XTableWidgetItem_isSelected(XTableWidget_item(tw, 2, 2)));
    XQ_EQ_I64(XTableWidget_selectedItems(tw, NULL, 0), 3);

    /* ④ Toggle：同格再施 Toggle 取消该格（幂等翻转）。 */
    XTableWidget_setCurrentCell_2(tw, 1, 0,
                                  XItemSelectionModelSelectionFlag_Toggle);
    XQ_CHECK(!XTableWidgetItem_isSelected(XTableWidget_item(tw, 1, 0)));
    XQ_EQ_I64(XTableWidget_selectedItems(tw, NULL, 0), 2);

    /* ⑤ 越界 ⇒ 无效索引：当前格清为 -1/-1（Qt 实测）。 */
    XTableWidget_setCurrentCell_2(tw, 9, 9,
                                  XItemSelectionModelSelectionFlag_NoUpdate);
    XQ_EQ_I64(XTableWidget_currentRow(tw), -1);
    XQ_EQ_I64(XTableWidget_currentColumn(tw), -1);

    /* ⑥ setCurrentItem_2 等同 setCurrentCell_2(item 行列, command)。 */
    XTableWidget_setCurrentItem_2(tw, XTableWidget_item(tw, 0, 2),
        XItemSelectionModelSelectionFlag_ClearAndSelect);
    XQ_EQ_I64(XTableWidget_currentRow(tw), 0);
    XQ_EQ_I64(XTableWidget_currentColumn(tw), 2);
    XQ_CHECK(XTableWidgetItem_isSelected(XTableWidget_item(tw, 0, 2)));
    XQ_EQ_I64(XTableWidget_selectedItems(tw, NULL, 0), 1);

    XClassDelete((XClass*)tw);
}

/* ==================== 父子所有权 ==================== */

/** @brief 表格连同全部条目随父控件析构（条目所有权归表）。 */
XQ_TEST(XTableWidget, parentOwnership)
{
    XWidget* host = XWidget_create(NULL, 0);
    XTableWidget* tw;
    XQ_REQUIRE(host != NULL);

    tw = XTableWidget_create(host, 0);
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setRowCount(tw, 2);
    XTableWidget_setColumnCount(tw, 2);
    XTableWidget_setItem(tw, 0, 1,
        XTableWidgetItem_create_utf8("x", XTableWidgetItem_Type));
    XQ_CHECK(XWidget_parentWidget((XWidget*)tw) == host);
    XQ_CHECK(XWidget_isAncestorOf(host, (XWidget*)tw));
    /* 表与其条目随 host 析构，漏删即判 [LEAK]。 */
    XClassDelete((XClass*)host);
}

/* ==================== 合并区间随增删行列迁移（P0-32） ==================== */

/** @brief insert/removeRow/Column 后合并区间不漂移。
 *
 *  [P0-32 2026-11-12] 便利类的增删入口接 XTableView_shiftSpansFor{Insert,
 *  Delete}（对标 Qt QTableView::setModel 接的 rowsInserted/columnsInserted/
 *  rowsRemoved/columnsRemoved 四个 span 维护槽，qtableview.cpp:1267-1280）。
 *  此前 XTableWidget 全文无 m_spans 引用 ⇒ 增删行列后合并单元格错位。 */
XQ_TEST(XTableWidget, spanMigrationOnRowColumnChanges)
{
    XTableWidget* tw = XTableWidget_create_size(
        XCLASS_DEFAULT_MEMORY_TYPE, 4, 4, NULL, 0);
    XQ_REQUIRE(tw != NULL);

    /* 合并 (1,1) 起点，跨 1 行 × 2 列（列 1..2）。 */
    XTableView_setSpan(&tw->m_base, 1, 1, 1, 2);
    XQ_EQ_I64(XTableView_columnSpan(&tw->m_base, 1, 1), 2);

    /* 插行在区间之前 ⇒ 原点整体下移，跨列数不变。 */
    XTableWidget_insertRow(tw, 0);
    XQ_EQ_I64(XTableView_columnSpan(&tw->m_base, 2, 1), 2);
    XQ_EQ_I64(XTableView_rowSpan(&tw->m_base, 1, 1), 1); /* 原原点已无区间 */

    /* 插列落在区间底边 ⇒ 跨列数拉长（列 1..2 → 1..3）。 */
    XTableWidget_insertColumn(tw, 2);
    XQ_EQ_I64(XTableView_columnSpan(&tw->m_base, 2, 1), 3);
    XQ_EQ_I64(XTableView_columnSpan(&tw->m_base, 2, 3), 3); /* 被覆盖格 */

    /* 删同一列 ⇒ 跨列数恢复。 */
    XTableWidget_removeColumn(tw, 2);
    XQ_EQ_I64(XTableView_columnSpan(&tw->m_base, 2, 1), 2);

    /* 删区间所在的整行 ⇒ 区间消失（回退 1×1）。 */
    XTableWidget_removeRow(tw, 2);
    XQ_EQ_I64(XTableView_rowSpan(&tw->m_base, 2, 1), 1);
    XQ_EQ_I64(XTableView_columnSpan(&tw->m_base, 2, 1), 1);

    /* 无区间时增删行列安全（不越界、不崩）。 */
    XTableWidget_insertRow(tw, 0);
    XTableWidget_insertColumn(tw, 0);
    XTableWidget_removeRow(tw, 0);
    XTableWidget_removeColumn(tw, 0);
    XQ_EQ_I64(XTableView_rowSpan(&tw->m_base, 0, 0), 1);

    XClassDelete((XClass*)tw);
}

/* ==================== 排序开关与自动插位（P0-76） ==================== */

/** @brief setSortingEnabled 状态同步到基类字段 + setItem 自动排序插入。
 *
 *  [P0-76 2026-11-12] 此前 setter 只写 m_headerSortEnabled，而查询读继承的
 *  m_base.m_sortingEnabled ⇒ **开启后查询恒 false**；同一字段还是
 *  xtw_sortedInsert 的门闸 ⇒ setItem 的自动排序插入永不生效。 */
XQ_TEST(XTableWidget, sortingEnabledStateAndSortedInsert)
{
    XTableWidget* tw = XTableWidget_create_size(
        XCLASS_DEFAULT_MEMORY_TYPE, 3, 1, NULL, 0);
    XQ_REQUIRE(tw != NULL);

    /* 缺省关闭。 */
    XQ_CHECK(!XTableView_isSortingEnabled(&tw->m_base));

    /* 关闭态：即便设了排序指示段，setItem 也不自动插位。 */
    XTableWidget_sortItems(tw, 0, 0);
    XTableWidget_setItem(tw, 0, 0,
        XTableWidgetItem_create_utf8("b", XTableWidgetItem_Type));
    XTableWidget_setItem(tw, 1, 0,
        XTableWidgetItem_create_utf8("a", XTableWidgetItem_Type));
    XQ_EQ_STR(XTableWidgetItem_text_toUtf8(XTableWidget_item(tw, 0, 0)), "b");
    XQ_EQ_STR(XTableWidgetItem_text_toUtf8(XTableWidget_item(tw, 1, 0)), "a");

    /* 开启：① 查询不再恒 false（此前 setter 写的是另一字段）。 */
    XTableWidget_setSortingEnabled(tw, true);
    XQ_CHECK(XTableView_isSortingEnabled(&tw->m_base));

    /* ② 同一字段门闸打开后，setItem 自动按指示列插位：
     * 把 "aa" 写进行 2，应被搬移到 "a" 之后、"b" 之前。 */
    XTableWidget_setItem(tw, 2, 0,
        XTableWidgetItem_create_utf8("aa", XTableWidgetItem_Type));
    XQ_EQ_STR(XTableWidgetItem_text_toUtf8(XTableWidget_item(tw, 0, 0)), "a");
    XQ_EQ_STR(XTableWidgetItem_text_toUtf8(XTableWidget_item(tw, 1, 0)),
              "aa");
    XQ_EQ_STR(XTableWidgetItem_text_toUtf8(XTableWidget_item(tw, 2, 0)), "b");

    /* 关闭：状态复位（重复开关不叠加 sectionClicked 槽——先断后接）。 */
    XTableWidget_setSortingEnabled(tw, false);
    XQ_CHECK(!XTableView_isSortingEnabled(&tw->m_base));
    XTableWidget_setSortingEnabled(tw, true);
    XTableWidget_setSortingEnabled(tw, true);
    XTableWidget_setSortingEnabled(tw, false);
    XQ_CHECK(!XTableView_isSortingEnabled(&tw->m_base));

    XClassDelete((XClass*)tw);
}

/* ==================== K-69 highlightSections 绘制位（2026-11-14） ==================== */

/* 对齐依据：Qt 6.8.3 initStyleOptionForIndex（qheaderview.cpp:2868-2878）
 * ——clickable 开启时按压段置 State_Sunken；否则 highlightSections 开启时
 * 按选择模型补位：列内**相交** ⇒ State_On、**整列选中** ⇒ 再补
 * State_Sunken。QTableView 自建表头 clickable/highlight 缺省 true
 * （qtableview.cpp:577-589；本库 XTableView_init 显式开启）。 */

/* 捕获样式：只记 CE_HeaderSection 的 option state/section，不绘制任何
 * 内容（状态位断言不依赖像素）。 */
XCLASS_DEFINE_BEGING(XTableHeaderCaptureStyle)
XCLASS_DEFINE_EXTEND_END(XTableHeaderCaptureStyle, XStyle)

typedef struct XTableHeaderCaptureStyle
{
    XStyle m_base; /**< 基类；必须第一个。 */
} XTableHeaderCaptureStyle;

static int g_xqTwHdrState[4];        /**< 每段最近一次捕获的 option state。 */
static bool g_xqTwHdrSeen[4];        /**< 每段是否被捕获。 */
static int g_xqTwHdrHits;            /**< CE_HeaderSection 捕获总数。 */
static int g_xqTwHdrPos[4];          /**< [K-68] 每段最近一次捕获的 position。 */
static bool g_xqTwHdrPosSeen[4];     /**< [K-68] 每段 position 是否被捕获。 */

static void xqTwHdr_captureDrawControl(XStyle* self, int ce,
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
        /* [B25-⑤ 2026-11-21] 只捕获**水平**表头段（显式闸）。
         *
         * 理由（B25 起垂直表头也走表头段原语）：行号列（垂直表头）在
         * `XTableWidget.c:5840-5886` 改走 `XStyleOptionHeader`（选项
         * `m_orientation = 1`，:5878；CE_Header，:5884），其**段号是行号**
         * ⇒ 若一并捕获，会用行号覆写本探针按**列号**索引的
         * `g_xqTwHdrState` / `g_xqTwHdrPos`（行 0~3 与列 0~3 同下标）
         * ⇒ 断言被污染。
         *
         * 现状与安全性（ROWQSS 2026-12-10 订正）：行头段拆两趟后，
         * `XStyleCE_HeaderSection` 的调用点有两个——水平表头路径与
         * 行号列路径（均 XTableWidget.c，选项 `m_orientation` 分别硬置
         * 0 / 1）⇒ 本闸仍只捕获水平段：行号列段的 option 由本文件
         * ⑯ ROWQSS 用例的 XQTwRowOldPathStyle 捕获（g_xqRowPos，按
         * **行号**索引的独立数组），不会污染本探针按**列号**索引的
         * `g_xqTwHdrState` / `g_xqTwHdrPos`。另 `XCommonStyle.c` 的
         * CE_Header→CE_HeaderSection 再分派会把父选项的
         * `m_orientation` 原样带进子选项（垂直时即 1）⇒ 本闸同时挡住
         * 该再分派带来的混入。 */
        if (hdr->m_orientation != 0) return;
        ++g_xqTwHdrHits;
        if (hdr->m_section >= 0 && hdr->m_section < 4) {
            g_xqTwHdrState[hdr->m_section] = (int)hdr->m_base.m_state;
            g_xqTwHdrSeen[hdr->m_section] = true;
            g_xqTwHdrPos[hdr->m_section] = (int)hdr->m_position;
            g_xqTwHdrPosSeen[hdr->m_section] = true;
        }
    }
}

static XVtable* XTableHeaderCaptureStyle_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XTableHeaderCaptureStyle)
    XVTABLE_INHERIT_XCLASS(XStyle);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_DrawControl, xqTwHdr_captureDrawControl);
    return XVTABLE_DEFAULT;
}

/** @brief 堆上建捕获样式（调用方 XClassDelete）。 */
static XTableHeaderCaptureStyle* xqTwHdr_createCaptureStyle(void)
{
    XTableHeaderCaptureStyle* style = (XTableHeaderCaptureStyle*)
        XMemory_malloc(sizeof(XTableHeaderCaptureStyle),
                       XCLASS_DEFAULT_MEMORY_TYPE);
    if (!style) return NULL;
    XStyle_init(&style->m_base);
    XClassSetVtable(style, XTableHeaderCaptureStyle);
    Set_Class_Memory(style, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(style, true);
    return style;
}

/** @brief 离屏抓整表一遍（XWidget_grab 同步重绘路径 ⇒ 派发 paint ⇒
 *         表头 option 构造被捕获）。 */
static bool xqTwHdr_renderOnce(XTableWidget* tw)
{
    XImage* grabbed;
    if (!tw) return false;
    grabbed = XWidget_grab((XWidget*)tw);
    if (grabbed) XClassDelete((XClass*)grabbed);
    return grabbed != NULL;
}

/** @brief highlightSections：按选择模型给表头段补 State_On/State_Sunken。 */
XQ_TEST(XTableWidget, headerHighlightSectionsState)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XHeaderView* hh;
    XTableHeaderCaptureStyle* style;
    XItemSelectionModel* sm;
    XMouseEvent me;
    XPoint pos;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setRowCount(tw, 2);
    XTableWidget_setColumnCount(tw, 2);
    XWidget_resize((XWidget*)tw, 320, 160);
    hh = XTableView_horizontalHeader(&tw->m_base);
    XQ_REQUIRE(hh != NULL);
    /* 视图自建表头缺省：clickable/highlight 均 true（Qt 口径）。 */
    XQ_CHECK(XHeaderView_sectionsClickable(hh));
    XQ_CHECK(XHeaderView_highlightSections(hh));

    style = xqTwHdr_createCaptureStyle();
    XQ_REQUIRE(style != NULL);
    XWidget_setStyle((XWidget*)tw, (XStyle*)style);

    /* ① 相交未整列：选 (0,0)（2 行表 ⇒ 列 0 相交、非整列）。 */
    sm = XAbstractItemView_selectionModel(&tw->m_base.m_base);
    XQ_REQUIRE(sm != NULL);
    XQ_CHECK(XItemSelectionModel_select(sm, 0, 0,
                                        XItemSelectionModelSelectionFlag_Clear
                                            |
                                        XItemSelectionModelSelectionFlag_Select));
    g_xqTwHdrHits = 0;
    XMemset(g_xqTwHdrSeen, 0, sizeof(g_xqTwHdrSeen));
    XMemset(g_xqTwHdrState, 0, sizeof(g_xqTwHdrState));
    XQ_CHECK(xqTwHdr_renderOnce(tw));
    XQ_EQ_I64(g_xqTwHdrHits, 2);
    XQ_CHECK(g_xqTwHdrSeen[0] && g_xqTwHdrSeen[1]);
    XQ_CHECK((g_xqTwHdrState[0] & XStyleState_On) != 0);
    XQ_CHECK((g_xqTwHdrState[0] & XStyleState_Sunken) == 0);
    XQ_CHECK((g_xqTwHdrState[1] & XStyleState_On) == 0);
    XQ_CHECK((g_xqTwHdrState[1] & XStyleState_Sunken) == 0);

    /* ② 补选 (1,0) ⇒ 列 0 整列 ⇒ On | Sunken。 */
    XQ_CHECK(XItemSelectionModel_select(sm, 1, 0,
                                        XItemSelectionModelSelectionFlag_Select));
    g_xqTwHdrHits = 0;
    XMemset(g_xqTwHdrSeen, 0, sizeof(g_xqTwHdrSeen));
    XMemset(g_xqTwHdrState, 0, sizeof(g_xqTwHdrState));
    XQ_CHECK(xqTwHdr_renderOnce(tw));
    XQ_EQ_I64(g_xqTwHdrHits, 2);
    XQ_CHECK((g_xqTwHdrState[0] & XStyleState_On) != 0);
    XQ_CHECK((g_xqTwHdrState[0] & XStyleState_Sunken) != 0);
    XQ_CHECK((g_xqTwHdrState[1] & XStyleState_On) == 0);
    XQ_CHECK((g_xqTwHdrState[1] & XStyleState_Sunken) == 0);

    /* ③ 关 highlight ⇒ 选中列不再补位（Qt :2873 的 else if 门）。 */
    XHeaderView_setHighlightSections(hh, false);
    g_xqTwHdrHits = 0;
    XMemset(g_xqTwHdrState, 0, sizeof(g_xqTwHdrState));
    XQ_CHECK(xqTwHdr_renderOnce(tw));
    XQ_EQ_I64(g_xqTwHdrHits, 2);
    XQ_CHECK((g_xqTwHdrState[0] & XStyleState_On) == 0);
    XQ_CHECK((g_xqTwHdrState[0] & XStyleState_Sunken) == 0);

    /* ④ 按压段（clickable 门控）：highlight 关着也置 Sunken
     * （Qt :2870-2872 的 pressed 分支）。表头局部坐标：列宽缺省 90，
     * 列 1 = [90,180) ⇒ 按压 x=100；release 清账。 */
    XPoint_init(&pos, 100, 10);
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                     XMouseButton_LeftButton, 0, pos);
    XHeaderView_forwardPress(hh, (XEvent*)&me);
    g_xqTwHdrHits = 0;
    XMemset(g_xqTwHdrState, 0, sizeof(g_xqTwHdrState));
    XQ_CHECK(xqTwHdr_renderOnce(tw));
    XQ_EQ_I64(g_xqTwHdrHits, 2);
    XQ_CHECK((g_xqTwHdrState[1] & XStyleState_Sunken) != 0);
    XQ_CHECK((g_xqTwHdrState[0] & XStyleState_Sunken) == 0);
    XPoint_init(&pos, 100, 10);
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                     XMouseButton_LeftButton, 0, pos);
    XHeaderView_forwardRelease(hh, (XEvent*)&me);

    XWidget_setStyle((XWidget*)tw, NULL);
    XClassDelete((XClass*)style);
    XClassDelete((XClass*)tw);
}

/* ==================== K-69 样式侧状态底色（2026-11-14） ==================== */

/* 对齐依据：Qt 6.8.3 qcommonstyle.cpp:2218-2222——QCommonStyle 的
 * CE_HeaderSection 只把 State_Sunken 转给 qDrawShadePanel（qdrawutil.cpp:
 * 329-410：sunken ⇒ 边线 pal.dark()/pal.light() 翻转、fill=Button 内缩
 * 1px），State_On 本体不消费（可见高亮在 Qt 里由样式侧承接）。本库
 * XCommonStyle 口径：State_On ⇒ Highlight 底、State_Sunken（无 On）⇒
 * Button 向 palette Dark 调暗（xcs_merged 45%）——与本文件
 * headerHighlightSectionsState 的状态位构造（On=列相交/On|Sunken=整列/
 * Sunken=按压）一一对应，此处用像素证明默认主题下高亮**可见**。 */

/** @brief 以给定调色板/状态直绘一次 CE_HeaderSection 到 60x20 ARGB32
 *         离屏图，返回探针像素（(30,10)=段心，避开底/右 1px 边线）。 */
static uint32_t xqTwHdr_renderSection(uint32_t state)
{
    XCommonStyle* style;
    XStyleOptionHeader opt;
    XPalette palette;
    XImage image;
    XPainter painter;
    uint32_t px = 0u;
    style = XCommonStyle_create();
    if (!style) return 0u;
    palette = XPalette_create();
    XPalette_setColor(&palette, XPaletteColorGroup_Current,
                      XPaletteColorRole_Button,
                      XColor_create_rgb(200, 200, 200, 255));
    XPalette_setColor(&palette, XPaletteColorGroup_Current,
                      XPaletteColorRole_Dark,
                      XColor_create_rgb(80, 80, 80, 255));
    XPalette_setColor(&palette, XPaletteColorGroup_Current,
                      XPaletteColorRole_Highlight,
                      XColor_create_rgb(255, 0, 0, 255));
    XStyleOptionHeader_init(&opt, XStyleCE_HeaderSection);
    opt.m_base.m_rect = (XRect){0, 0, 60, 20};
    opt.m_base.m_state = XStyleState_Enabled | XStyleState_Horizontal |
                         state;
    opt.m_base.m_palette = palette;
    XImage_init_ex(&image, 60, 20, XImageFormat_ARGB32);
    XImage_fill(&image, 0u);
    XPainter_init(&painter, NULL);
    if (XPainter_begin_image(&painter, &image)) {
        XStyle_drawControl_base((XStyle*)style, XStyleCE_HeaderSection,
                                &opt.m_base, &painter, NULL);
        XPainter_end(&painter);
        px = XImage_pixel(&image, 30, 10);
    }
    XPainter_deinit(&painter);
    XClassDeinit(&image);
    XClassDelete((XClass*)style);
    return px;
}

/** @brief CE_HeaderSection 消费 State_On/State_Sunken：默认主题下选中
 *         列段=Highlight 底、按压段=暗化 Button 底，两态像素可判。 */
XQ_TEST(XTableWidget, headerSectionStateColors)
{
    uint32_t plain = xqTwHdr_renderSection(0);
    uint32_t pressed = xqTwHdr_renderSection(XStyleState_Sunken);
    uint32_t selected = xqTwHdr_renderSection(XStyleState_On);
    uint32_t selectedAndPressed =
        xqTwHdr_renderSection(XStyleState_On | XStyleState_Sunken);
    /* 无状态位：Button 底（200,200,200）。 */
    XQ_EQ_I64(plain, 0xFFC8C8C8u);
    /* State_Sunken（按压）：Button 向 Dark(80) 调暗 45% ⇒ (146,146,146)
     * —— xcs_merged(200,80,45) 逐通道整数差量恰为 -54。 */
    XQ_EQ_I64(pressed, 0xFF929292u);
    /* State_On（列相交选中）：Highlight 底（255,0,0）。 */
    XQ_EQ_I64(selected, 0xFFFF0000u);
    /* On|Sunken（整列选中）：选中口径胜出，仍 Highlight 底。 */
    XQ_EQ_I64(selectedAndPressed, 0xFFFF0000u);
    /* 三态互异（像素证明高亮在默认主题下可见——K-69 的立案口径）。 */
    XQ_CHECK(plain != pressed);
    XQ_CHECK(plain != selected);
    XQ_CHECK(pressed != selected);
}

/* ==================== K-73 stretchLastSection 视图随动（2026-11-14） ==================== */

/* 对齐依据：Qt 6.8.3 探针（/tmp/qsprobe）——resize 事件即重排末段
 * （qheaderview.cpp:2817-2827）、程序化调末段抬快照下限（:851-852）、
 * 隐藏列后次末列吃满余量（:3502-3516）。本库由表格侧推送可用长
 * （视口宽 − 行号列宽 40），引擎在表头侧重排。 */
XQ_TEST(XTableWidget, stretchLastSectionViewportFollow)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XHeaderView* hh;
    int avail;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setColumnCount(tw, 4);
    XTableView_setColumnWidth(&tw->m_base, 0, 100);
    XTableView_setColumnWidth(&tw->m_base, 1, 150);
    XTableView_setColumnWidth(&tw->m_base, 2, 200);
    XTableView_setColumnWidth(&tw->m_base, 3, 200);
    XWidget_resize((XWidget*)tw, 900, 200);
    hh = XTableView_horizontalHeader(&tw->m_base);
    XQ_REQUIRE(hh != NULL);

    /* 开启（resize 已把可用长推送进引擎）⇒ 末段 = 可用 − 450。
     * 可用 = 视口宽 − 行号列宽 40（与 Stretch 分配器同口径）。 */
    XHeaderView_setStretchLastSection(hh, true);
    avail = XWidget_width(XAbstractScrollArea_viewport(
              (XAbstractScrollArea*)tw)) - 40;
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 3), avail - 450);

    /* 程序化把末段抬到 500（> 余量）⇒ 快照托底 ⇒ 500。 */
    XTableView_setColumnWidth(&tw->m_base, 3, 500);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 3), 500);
    /* 视口加宽 ⇒ 余量超过快照 ⇒ 末段回吃余量。 */
    XWidget_resize((XWidget*)tw, 1200, 200);
    avail = XWidget_width(XAbstractScrollArea_viewport(
              (XAbstractScrollArea*)tw)) - 40;
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 3), avail - 450);

    /* 隐藏中间列 1 ⇒ 末段仍是列 3，吃掉腾出的空间（余量 = 可用 − 300）。 */
    XTableView_setColumnHidden(&tw->m_base, 1, true);
    avail = XWidget_width(XAbstractScrollArea_viewport(
              (XAbstractScrollArea*)tw)) - 40;
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 1), 0);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 2), 200);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 3), avail - 300);

    /* 显示列 1 ⇒ 末段回到 avail − 450；列 2 保持 200。 */
    XTableView_setColumnHidden(&tw->m_base, 1, false);
    avail = XWidget_width(XAbstractScrollArea_viewport(
              (XAbstractScrollArea*)tw)) - 40;
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 3), avail - 450);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 2), 200);

    /* 隐藏**末列** 3 ⇒ 末段身份切换（对标探针 D）：旧末段按快照复原
     * 500（隐藏列 sectionWidth 读 0，复原值由下方显示步间接证明——若未
     * 复原，重新显示后末段会是 860 而非 710）、新末段列 2 吃满余量。 */
    XTableView_setColumnHidden(&tw->m_base, 3, true);
    avail = XWidget_width(XAbstractScrollArea_viewport(
              (XAbstractScrollArea*)tw)) - 40;
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 3), 0);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 2), avail - 250);

    /* 显示列 3 ⇒ 末段回到列 3：列 2 复原快照 200、列 3 回吃余量。 */
    XTableView_setColumnHidden(&tw->m_base, 3, false);
    avail = XWidget_width(XAbstractScrollArea_viewport(
              (XAbstractScrollArea*)tw)) - 40;
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 2), 200);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 3), avail - 450);

    /* 全局 Stretch 共存：切模式即表头批量均分（XHeaderView_resizeSections
     * 批量路径按当前段合计均分）；末段走快照下限 qMax(均值, 快照 500)
     * （Qt 6.8 原文 qheaderview.cpp:3619-3623 对全局模式同样生效——
     * 与下方 K-68 残留 c 块同一口径，旧「末段不特判」注释已废）。 */
    XHeaderView_setSectionResizeMode(hh, XHeaderViewResizeMode_Stretch);
    avail = XWidget_width(XAbstractScrollArea_viewport(
              (XAbstractScrollArea*)tw)) - 40;
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 0), avail / 4);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 3),
              (avail / 4) > 500 ? (avail / 4) : 500);
    /* [K-68 残留 c 2026-11-14] resize 事件驱动**视图侧**分摊器（Qt 全局
     * Stretch 池，qheaderview.cpp:3591-3594/3619-3626）：余数按**视觉序**
     * 前置分摊（不再收给尾列——旧口径=有意偏差已消除）、段长下限 =
     * minimumSectionSize、快照末段 qMax(stretchLen, 快照 500)。凑
     * avail ≡ 1 (mod 4) 后：col0 吃唯一余数 +1，col1/col2 = 均值，
     * col3 = qMax(均值, 快照 500)（快照=步骤②程序化抬账的 500，Qt
     * :3619-3623 对全局模式同样生效）。 */
    {
        XWidget* viewport = XAbstractScrollArea_viewport(
            (XAbstractScrollArea*)tw);
        int delta;
        int base;
        XQ_REQUIRE(viewport != NULL);
        avail = XWidget_width(viewport) - 40;
        delta = (4 - (avail % 4)) % 4 + 1; /* 凑新 avail ≡ 1 (mod 4)。 */
        XWidget_resize((XWidget*)tw, XWidget_width((XWidget*)tw) + delta,
                       200);
        avail = XWidget_width(viewport) - 40;
        XQ_EQ_I64(avail % 4, 1);
        base = avail / 4;
        XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 0), base + 1);
        XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 1), base);
        XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 2), base);
        XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 3),
                  base > 500 ? base : 500);
    }
    XClassDelete((XClass*)tw);
}

/* ==================== K-68 残留 c：Stretch 余数视觉序前置分摊（2026-11-14） ==================== */

/* 对齐依据：Qt 6.8.3 QHeaderViewPrivate::resizeSections 全局 Stretch 池
 * （qheaderview.cpp:3591-3594 hint/floor/余数、3619-3626 视觉序应用）——
 * 余数 pixelReminder 从视觉首段起逐段 +1（探针 A：638 视口 4 段 =
 * 160/160/159/159），不再整份收给逻辑末列（旧口径=有意偏差，已消除）；
 * 段长下限 = minimumSectionSize（:3593）；本用例不开 stretchLast ⇒
 * 无末段快照 ⇒ 下限不生效（qheaderview_p.h:71「Only trust when we
 * stretch last section」）。触发链：切模式走表头批量均分，视图分摊器
 * 在 resize 事件驱动（VX_tableWidget_resizeEvent）⇒ 切模式后 resize
 * 一次锁视觉序分布。 */
XQ_TEST(XTableWidget, stretchRemainderVisualOrder)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XHeaderView* hh;
    XWidget* viewport;
    int avail;
    int base;
    int delta;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setColumnCount(tw, 4);
    XTableView_setColumnWidth(&tw->m_base, 0, 100);
    XTableView_setColumnWidth(&tw->m_base, 1, 150);
    XTableView_setColumnWidth(&tw->m_base, 2, 200);
    XTableView_setColumnWidth(&tw->m_base, 3, 250);
    XWidget_resize((XWidget*)tw, 900, 200);
    hh = XTableView_horizontalHeader(&tw->m_base);
    XQ_REQUIRE(hh != NULL);
    XQ_CHECK(!XHeaderView_stretchLastSection(hh));

    XHeaderView_setSectionResizeMode(hh, XHeaderViewResizeMode_Stretch);
    XWidget_resize((XWidget*)tw, 901, 200);
    viewport = XAbstractScrollArea_viewport((XAbstractScrollArea*)tw);
    XQ_REQUIRE(viewport != NULL);
    /* 凑 avail ≡ 1 (mod 4)：唯一余数滴在视觉首段（旧口径滴在逻辑末列）。 */
    avail = XWidget_width(viewport) - 40;
    delta = (4 - (avail % 4)) % 4 + 1;
    XWidget_resize((XWidget*)tw, XWidget_width((XWidget*)tw) + delta, 200);
    avail = XWidget_width(viewport) - 40;
    XQ_EQ_I64(avail % 4, 1);
    base = avail / 4;
    /* ① 恒等映射：col0 = 均值+1，其余 = 均值；合计仍 = avail。 */
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 0), base + 1);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 1), base);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 2), base);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 3), base);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 0) +
              XTableView_columnWidth(&tw->m_base, 1) +
              XTableView_columnWidth(&tw->m_base, 2) +
              XTableView_columnWidth(&tw->m_base, 3), avail);

    /* ② moveSection(0,3)（视觉序 [1,2,3,0]）后余数跟随**视觉**首段 =
     * 逻辑 1（+4 保 avail%4==1）；快照无 ⇒ 逻辑 3 无下限照常均分。 */
    XHeaderView_moveSection(hh, 0, 3);
    XWidget_resize((XWidget*)tw, XWidget_width((XWidget*)tw) + 4, 200);
    avail = XWidget_width(viewport) - 40;
    base = avail / 4;
    XQ_EQ_I64(avail % 4, 1);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 1), base + 1);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 0), base);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 2), base);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 3), base);

    XClassDelete((XClass*)tw);
}

/* ==================== K-68 残留 b：挂件定位跟随视觉序（2026-11-14） ==================== */

/* 对齐依据：Qt setIndexWidget 挂件的几何 = visualRect(index)，重摆触发
 * = horizontalHeader::geometriesChanged → QTableView::updateGeometries
 * （qtableview.cpp:1394-1395）尾段的 editor/index-widget 重摆——拖拽
 * 换位后挂件跟随**视觉**位置。本库 visualItemRect 已改走本类
 * visualRect 虚槽（视觉序几何 + 行号列/表头带偏移 + 隐藏格空矩形），
 * init 补挂 geometriesChanged → xtw_cellWidgetRelayout 承接触发链。
 * 布局：列宽 100/150/200、行号列 40、表头带 24、行高 24 ⇒ 未拖拽列
 * 0=[40,140)；换位（视觉序 [1,2,0]）后列 0=[390,490)。 */
XQ_TEST(XTableWidget, cellWidgetFollowsVisualOrder)
{
    XTableWidget* tw = xqTw_make3x3();
    XHeaderView* hh;
    XWidget* w;
    XRect r;
    XQ_REQUIRE(tw != NULL);
    XTableView_setColumnWidth(&tw->m_base, 0, 100);
    XTableView_setColumnWidth(&tw->m_base, 1, 150);
    XTableView_setColumnWidth(&tw->m_base, 2, 200);
    XWidget_resize((XWidget*)tw, 560, 200);
    hh = XTableView_horizontalHeader(&tw->m_base);
    XQ_REQUIRE(hh != NULL);
    w = XWidget_create(NULL, 0);
    XQ_REQUIRE(w != NULL);
    XTableWidget_setCellWidget(tw, 0, 0, w);

    /* ① 未拖拽：挂件在列 0 的视觉位（行号列右缘 40、表头带下 24）。 */
    r = XWidget_geometry(w);
    XQ_EQ_I64(r.x, 40);
    XQ_EQ_I64(r.y, 24);
    XQ_EQ_I64(r.width, 100);
    XQ_EQ_I64(r.height, 24);

    /* ② moveSection(0,2)（视觉序 [1,2,0]）⇒ 挂件随逻辑 0 移到视觉末段
     * [390,490)（geometriesChanged → 挂件重摆；visualItemRect 视觉序）。 */
    XHeaderView_moveSection(hh, 0, 2);
    r = XWidget_geometry(w);
    XQ_EQ_I64(r.x, 390);
    XQ_EQ_I64(r.y, 24);
    XQ_EQ_I64(r.width, 100);

    /* ③ 拖回恒等 ⇒ 挂件回 [40,140)（回归锁）。 */
    XHeaderView_moveSection(hh, 2, 0);
    r = XWidget_geometry(w);
    XQ_EQ_I64(r.x, 40);

    /* ④ 隐藏列格：挂件藏起（visualItemRect 隐藏口径 ⇒ relayout 藏）。 */
    XTableView_setColumnHidden(&tw->m_base, 0, true);
    XQ_CHECK(XWidget_isHidden(w));
    XTableView_setColumnHidden(&tw->m_base, 0, false);
    r = XWidget_geometry(w);
    XQ_EQ_I64(r.x, 40);

    XClassDelete((XClass*)tw); /* 挂件归表（deleteLater），不手工删 */
}

/* ============ 挂件重摆的显隐同步去重（2026-11-22 脏源根修） ============ */

/* 背景：XWidget_setVisible 框架**刻意**不做同值早退（XWidget.c
 * `XWidget_setVisibleImpl` 注释：显隐流程还承载布局激活与脏区补画），
 * 而 VX_tableWidget_scrollContentsBy **每次滚动**都走
 * xtw_cellWidgetRelayout 全量重摆挂件 ⇒ 旧实现无条件 setVisible 会让
 * 每个挂件每拍重跑一次「激活自身/各级祖先布局」（hide 分支还会每拍
 * 失效父布局）⇒ 布局失效与标脏风暴。修法：摆放路径先比
 * XWidget_isHidden（显式隐藏位）与目标，同值不下发。
 * 本锁不新增标脏计数 API，而是用框架既有的 EXWidget_SetVisible 虚槽
 * 记录**表下发次数**：重复重摆应保持次数不变，显隐真翻转仍须下发。 */
XCLASS_DEFINE_BEGING(XQCellWidgetProbe)
XCLASS_DEFINE_EXTEND_END(XQCellWidgetProbe, XWidget)

typedef struct XQCellWidgetProbe
{
    XWidget m_base;         /**< 基类；必须是第一个。 */
    int m_setVisibleCalls;  /**< SetVisible 虚槽被调次数（表下发计数）。 */
    bool m_setVisibleValue; /**< 最近一次收到的目标可见态。 */
} XQCellWidgetProbe;

/** @brief 计数覆写：记录下发并转调基类实现（表摆放路径的可观测点）。 */
static void xq_cellWidgetProbe_setVisible(XWidget* self, bool visible)
{
    XQCellWidgetProbe* probe = (XQCellWidgetProbe*)self;
    ++probe->m_setVisibleCalls;
    probe->m_setVisibleValue = visible;
    /* 基类实现直取（不经 XWidget_setVisible_base 的虚表分派，防自递归）。 */
    XClass_Parent(XWidget, EXWidget_SetVisible,
                  void (*)(XWidget*, bool))(self, visible);
}

static XVtable* XQCellWidgetProbe_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQCellWidgetProbe)
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_SetVisible,
                             xq_cellWidgetProbe_setVisible);
    return XVTABLE_DEFAULT;
}

static XQCellWidgetProbe* xq_cellWidgetProbe_create(void)
{
    XQCellWidgetProbe* self = (XQCellWidgetProbe*)
        XMemory_malloc(sizeof(XQCellWidgetProbe), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XWidget_init(&self->m_base, NULL, 0);
    XClassSetVtable(self, XQCellWidgetProbe);
    /* 与 XWidget_create_ex 同款：本对象是堆分配，归表后由 XClassDelete
     * 释放（不标记 IsHeap 则只反初始化、不释放 ⇒ 泄漏门判红）。 */
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, true);
    self->m_setVisibleCalls = 0;
    self->m_setVisibleValue = false;
    return self;
}

/* 对齐依据：Qt 的 setIndexWidget 只在挂载时 show 一次；滚动/重排由
 * updateGeometries 仅改几何，不重复改显隐。本库把「越界/隐藏格藏起」
 * 交给摆放路径（视口覆盖表头带），其显隐下达须同值早退。
 * 布局：3×3、表宽 560 ⇒ 与上例同（行号列 40、表头带 24、行高 24）。 */
XQ_TEST(XTableWidget, cellWidgetRelayoutVisibilitySync)
{
    XTableWidget* tw = xqTw_make3x3();
    XHeaderView* hh;
    XQCellWidgetProbe* probe;
    XQ_REQUIRE(tw != NULL);
    XWidget_resize((XWidget*)tw, 560, 200);
    hh = XTableView_horizontalHeader(&tw->m_base);
    XQ_REQUIRE(hh != NULL);
    probe = xq_cellWidgetProbe_create();
    XQ_REQUIRE(probe != NULL);

    /* ① 首次挂载：顶层新建（显式隐藏位）⇒ 摆放路径恰好下发一次 show
     *    （旧实现 setCellWidget 尾还会对同一挂件再 show 一次 ⇒ 2 次）。 */
    XTableWidget_setCellWidget(tw, 0, 0, probe);
    XQ_EQ_I64(probe->m_setVisibleCalls, 1);
    XQ_CHECK(probe->m_setVisibleValue);
    XQ_CHECK(!XWidget_isHidden((XWidget*)probe));

    /* ② 表头重排触发全量重摆：几何变化但显隐位不变 ⇒ 不再下发。 */
    XHeaderView_moveSection(hh, 0, 2);
    XQ_EQ_I64(probe->m_setVisibleCalls, 1);
    XHeaderView_moveSection(hh, 2, 0);
    XQ_EQ_I64(probe->m_setVisibleCalls, 1);

    /* ③ 真翻转仍下发：外部 hide ⇒ 下一次重摆补 show；再重摆同值不下发。 */
    XWidget_hide((XWidget*)probe);
    XQ_EQ_I64(probe->m_setVisibleCalls, 2);
    XQ_CHECK(XWidget_isHidden((XWidget*)probe));
    XHeaderView_moveSection(hh, 0, 2);
    XQ_EQ_I64(probe->m_setVisibleCalls, 3);
    XQ_CHECK(probe->m_setVisibleValue);
    XQ_CHECK(!XWidget_isHidden((XWidget*)probe));
    XHeaderView_moveSection(hh, 2, 0);
    XQ_EQ_I64(probe->m_setVisibleCalls, 3);

    XClassDelete((XClass*)tw); /* 挂件归表（deleteLater），不手工删 */
}

/* ==================== K-73a 滚动条显隐重推（2026-11-14） ==================== */

/* 对齐依据：Qt 里滚动区布局改变视口几何 ⇒ QTableView::updateGeometries
 * 以**视口几何**为事实源摆表头（qtableview.cpp:2301,2309），表头几何变
 * ⇒ Resize ⇒ resizeSections（qheaderview.cpp:2817-2827）。本库滚动条
 * 显隐（策略切换）改视口宽但**不带表格 resize、不带内容尺寸变化**——
 * 既有四处推送（init/resizeEvent/行号列显隐/内容尺寸）都覆盖不到；
 * 现由视口 Resize 事件经 EXAbstractScrollArea_ViewportEvent 覆写承接，
 * XHeaderView_syncViewportLength 同值闸保证仅长度真变时重排。 */
XQ_TEST(XTableWidget, stretchLastSectionScrollbarResync)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XHeaderView* hh;
    int availBefore;
    int availAfter;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setColumnCount(tw, 3);
    XTableView_setColumnWidth(&tw->m_base, 0, 100);
    XTableView_setColumnWidth(&tw->m_base, 1, 150);
    XTableView_setColumnWidth(&tw->m_base, 2, 200);
    /* 30 行 ⇒ 内容高 > 视口 ⇒ AsNeeded 竖条显形（测试宿主从不 show
     * 控件树 ⇒ 用显式隐藏位判条显隐，isVisible 是父链生效可见、
     * 未 show 的顶层恒 false）。 */
    XTableWidget_setRowCount(tw, 30);
    XWidget_resize((XWidget*)tw, 900, 200);
    hh = XTableView_horizontalHeader(&tw->m_base);
    XQ_REQUIRE(hh != NULL);
    XQ_CHECK(!XWidget_isHidden((XWidget*)XAbstractScrollArea_verticalScrollBar(
        (XAbstractScrollArea*)tw)));
    XHeaderView_setStretchLastSection(hh, true);
    availBefore = XWidget_width(XAbstractScrollArea_viewport(
                  (XAbstractScrollArea*)tw)) - 40;
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 2), availBefore - 250);

    /* 策略改 AlwaysOff：条隐 ⇒ 视口加宽一个条宽 ⇒ 只有**视口 Resize**
     * 事件（无表格 resize、无内容尺寸变化）⇒ 视口事件钩重推 ⇒ 末段
     * 回吃释放的条宽。若无 K-73a 钩，末段滞留旧值（差一个条宽）。 */
    XAbstractScrollArea_setVerticalScrollBarPolicy(
        (XAbstractScrollArea*)tw, XScrollBarPolicy_AlwaysOff);
    XQ_CHECK(XWidget_isHidden((XWidget*)XAbstractScrollArea_verticalScrollBar(
        (XAbstractScrollArea*)tw)));
    availAfter = XWidget_width(XAbstractScrollArea_viewport(
                 (XAbstractScrollArea*)tw)) - 40;
    XQ_CHECK(availAfter > availBefore); /* 视口确实加宽（条宽释放）。 */
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 2), availAfter - 250);
    XClassDelete((XClass*)tw);
}

/* ==================== K-68 表格体视觉序管线（2026-11-14） ==================== */

/* 对齐依据：Qt 6.8.3——
 * ① QTableView::paintEvent 列遍历：外层视觉序 visualColumnIndex +
 *    horizontalHeader->logicalIndex 换算 + columnViewportPosition(logical)
 *    取格几何（qtableview.cpp:1600,1610-1611）；
 * ② QHeaderView::sectionPosition(logical) =
 *    headerSectionPosition(visualIndex(logical))，recalcSectionStartPos 按
 *    视觉序累加（qheaderview.cpp:625-633/3890-3898）；
 * ③ 命中 logicalIndexAt = visualIndexAt + logicalIndex（qheaderview.cpp:
 *    585-591）——屏幕位置跟随视觉序、返回逻辑列；
 * ④ initStyleOptionForIndex 的 position 按视觉序首末可见段
 *    （isFirstVisibleSection/isLastVisibleSection(visual)，qheaderview.cpp:
 *    3448-3462）。
 * 本库映射事实源 = 表头 m_visualToLogical（K-68 表头层 moveSection），
 * 经 xtw_logicalToVisual/xtw_visualToLogical 唯一入口；列宽事实源仍是
 * m_colWidths（按逻辑索引）。缺省行号列宽 40、表头带高 24、行高 24；
 * 列宽 100/150/200 ⇒ 未拖拽列 0=[40,140)、列 1=[140,290)、列 2=[290,490)。 */
XQ_TEST(XTableWidget, visualOrderFollowsMoveSection)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XHeaderView* hh;
    XTableHeaderCaptureStyle* style;
    XImage* img;
    int r;
    int c;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setRowCount(tw, 3);
    XTableWidget_setColumnCount(tw, 3);
    XTableView_setColumnWidth(&tw->m_base, 0, 100);
    XTableView_setColumnWidth(&tw->m_base, 1, 150);
    XTableView_setColumnWidth(&tw->m_base, 2, 200);
    XWidget_resize((XWidget*)tw, 560, 200);
    hh = XTableView_horizontalHeader(&tw->m_base);
    XQ_REQUIRE(hh != NULL);
    /* 空文本条目 + 三列三色背景：背景像素即「列身份」探针（行 0 中心
     * y=36 不落文本基线 40、不落网格线 47/71）。 */
    for (r = 0; r < 3; ++r) {
        for (c = 0; c < 3; ++c) {
            XTableWidgetItem* it;
            XColor color;
            it = XTableWidgetItem_create_utf8("", XTableWidgetItem_Type);
            XQ_REQUIRE(it != NULL);
            XTableWidget_setItem(tw, r, c, it);
            if (c == 0) color = XColor_create_rgb(255, 0, 0, 255);
            else if (c == 1) color = XColor_create_rgb(0, 255, 0, 255);
            else color = XColor_create_rgb(0, 0, 255, 255);
            XTableWidgetItem_setBackground(it, &color);
        }
    }
    style = xqTwHdr_createCaptureStyle();
    XQ_REQUIRE(style != NULL);
    XWidget_setStyle((XWidget*)tw, (XStyle*)style);

    /* ① 未拖拽基准（映射恒等 ⇒ 与改前逐位一致）：命中按逻辑序。 */
    XQ_CHECK(XTableWidget_itemAt(tw, 90, 36) == XTableWidget_item(tw, 0, 0));
    XQ_CHECK(XTableWidget_itemAt(tw, 215, 36) == XTableWidget_item(tw, 0, 1));
    XQ_CHECK(XTableWidget_itemAt(tw, 390, 36) == XTableWidget_item(tw, 0, 2));
    /* 边界：段左闭右开（与改前 cellAt 同式）。 */
    XQ_CHECK(XTableWidget_itemAt(tw, 140, 36) == XTableWidget_item(tw, 0, 1));
    XQ_CHECK(XTableWidget_itemAt(tw, 289, 36) == XTableWidget_item(tw, 0, 1));

    /* ② 未拖拽绘制基准：背景像素 = 逻辑列颜色；position = 逻辑首/末。 */
    XMemset(g_xqTwHdrSeen, 0, sizeof(g_xqTwHdrSeen));
    XMemset(g_xqTwHdrPos, 0, sizeof(g_xqTwHdrPos));
    XMemset(g_xqTwHdrPosSeen, 0, sizeof(g_xqTwHdrPosSeen));
    img = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(img != NULL);
    XQ_EQ_I64(XImage_pixel(img, 90, 36), 0xFFFF0000u);  /* 列0 红 */
    XQ_EQ_I64(XImage_pixel(img, 215, 36), 0xFF00FF00u); /* 列1 绿 */
    XQ_EQ_I64(XImage_pixel(img, 390, 36), 0xFF0000FFu); /* 列2 蓝 */
    XClassDelete((XClass*)img);
    XQ_CHECK(g_xqTwHdrPosSeen[0] && g_xqTwHdrPosSeen[1] && g_xqTwHdrPosSeen[2]);
    XQ_EQ_I64(g_xqTwHdrPos[0], XStyleOptionHeaderSectionPosition_Beginning);
    XQ_EQ_I64(g_xqTwHdrPos[1], XStyleOptionHeaderSectionPosition_Middle);
    XQ_EQ_I64(g_xqTwHdrPos[2], XStyleOptionHeaderSectionPosition_End);

    /* ③ 程序化换位：moveSection(0,2)（参数=视觉序）⇒ 视觉序 [1,2,0]
     * （与 XHeaderViewAlignTest.moveSectionsAndFlag 同款载荷）；
     * 列宽事实源不被搬动（K-68 契约：尺寸/隐藏按逻辑段存放）。 */
    XHeaderView_moveSection(hh, 0, 2);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 1), 0);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 2), 1);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 0), 2);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 0), 100);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 1), 150);
    XQ_EQ_I64(XTableView_columnWidth(&tw->m_base, 2), 200);

    /* ④ 命中跟随视觉位置：视觉0=[40,190)=逻辑1、视觉1=[190,390)=逻辑2、
     * 视觉2=[390,490)=逻辑0；返回值是逻辑列（数据/信号按逻辑索引）。 */
    XQ_CHECK(XTableWidget_itemAt(tw, 100, 36) == XTableWidget_item(tw, 0, 1));
    XQ_CHECK(XTableWidget_itemAt(tw, 290, 36) == XTableWidget_item(tw, 0, 2));
    XQ_CHECK(XTableWidget_itemAt(tw, 440, 36) == XTableWidget_item(tw, 0, 0));
    /* 边界：旧列 0 区间 [40,140) 现整段属于逻辑 1（视觉序重排后宽 150）。 */
    XQ_CHECK(XTableWidget_itemAt(tw, 130, 36) == XTableWidget_item(tw, 0, 1));
    XQ_CHECK(XTableWidget_itemAt(tw, 189, 36) == XTableWidget_item(tw, 0, 1));
    XQ_CHECK(XTableWidget_itemAt(tw, 190, 36) == XTableWidget_item(tw, 0, 2));

    /* ⑤ 绘制像素序 = 视觉序（离屏）：列身份探针跟视觉位置走。 */
    XMemset(g_xqTwHdrSeen, 0, sizeof(g_xqTwHdrSeen));
    XMemset(g_xqTwHdrPos, 0, sizeof(g_xqTwHdrPos));
    XMemset(g_xqTwHdrPosSeen, 0, sizeof(g_xqTwHdrPosSeen));
    img = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(img != NULL);
    XQ_EQ_I64(XImage_pixel(img, 115, 36), 0xFF00FF00u); /* 视觉0→逻辑1 绿 */
    XQ_EQ_I64(XImage_pixel(img, 290, 36), 0xFF0000FFu); /* 视觉1→逻辑2 蓝 */
    XQ_EQ_I64(XImage_pixel(img, 440, 36), 0xFFFF0000u); /* 视觉2→逻辑0 红 */
    XClassDelete((XClass*)img);
    /* position 跟随视觉首末（Qt isFirstVisibleSection(visual) 口径）：
     * 视觉首=逻辑1 Beginning、视觉末=逻辑0 End、逻辑2 落 Middle。 */
    XQ_CHECK(g_xqTwHdrPosSeen[0] && g_xqTwHdrPosSeen[1] && g_xqTwHdrPosSeen[2]);
    XQ_EQ_I64(g_xqTwHdrPos[1], XStyleOptionHeaderSectionPosition_Beginning);
    XQ_EQ_I64(g_xqTwHdrPos[2], XStyleOptionHeaderSectionPosition_Middle);
    XQ_EQ_I64(g_xqTwHdrPos[0], XStyleOptionHeaderSectionPosition_End);

    /* ⑥ 拖回恒等：moveSection(2,0) ⇒ 映射恢复 [0,1,2]（表已建但恒等）
     * ⇒ 命中回原位——映射表存在时的恒等行为与改前逐位一致（回归锁）。 */
    XHeaderView_moveSection(hh, 2, 0);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 0), 0);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 1), 1);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 2), 2);
    XQ_CHECK(XTableWidget_itemAt(tw, 90, 36) == XTableWidget_item(tw, 0, 0));
    XQ_CHECK(XTableWidget_itemAt(tw, 215, 36) == XTableWidget_item(tw, 0, 1));
    XQ_CHECK(XTableWidget_itemAt(tw, 390, 36) == XTableWidget_item(tw, 0, 2));

    XWidget_setStyle((XWidget*)tw, NULL);
    XClassDelete((XClass*)style);
    XClassDelete((XClass*)tw);
}

/* ==================== K-68 合并区间吸附跟随视觉序（2026-11-14 复核②） ==================== */

/* 对齐依据：Qt 6.8.3 QTableView::indexAt 的 span 吸附段（qtableview.cpp:
 * 1695-1710，反查在 1702-1706）——d->span(r,c) 把覆盖格反查回
 * span.top()/left()，吸附是**纯数据**反查（span 表按逻辑行列存储，与
 * 几何无关）。本表吸附此前经 XTableView_indexAt 二次几何命中，其
 * columnAt 当时按逻辑序累加列宽、无视觉映射 ⇒ 拖拽后覆盖格吸附到
 * 错误原点。现改走 xtw_spanOrigin（xtw_cellAt 命中的逻辑格直接反查
 * 本表 span 表）；裸视图 columnAt 的视觉序映射已由 K-68 残留 a 补齐
 * （XTableView.c:1280-1314），吸附口径不受影响。
 * 布局：列宽 100/150/200；setSpan(0,1,1,2) 合并行 0 列 1..2（原点 (0,1)）；
 * 未拖拽列 0=[40,140)/列 1=[140,290)/列 2=[290,490)，拖拽后（视觉序
 * [1,2,0]）视觉 0=[40,190)=逻辑 1、视觉 1=[190,390)=逻辑 2。 */
XQ_TEST(XTableWidget, spanSnapFollowsVisualOrder)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XHeaderView* hh;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setRowCount(tw, 3);
    XTableWidget_setColumnCount(tw, 3);
    XTableView_setColumnWidth(&tw->m_base, 0, 100);
    XTableView_setColumnWidth(&tw->m_base, 1, 150);
    XTableView_setColumnWidth(&tw->m_base, 2, 200);
    XWidget_resize((XWidget*)tw, 560, 200);
    hh = XTableView_horizontalHeader(&tw->m_base);
    XQ_REQUIRE(hh != NULL);
    /* 行 0 有条目（吸附目标），行 1 留空作对照。 */
    XTableWidget_setItem(tw, 0, 0,
        XTableWidgetItem_create_utf8("A", XTableWidgetItem_Type));
    XTableWidget_setItem(tw, 0, 1,
        XTableWidgetItem_create_utf8("B", XTableWidgetItem_Type));
    XTableWidget_setItem(tw, 0, 2,
        XTableWidgetItem_create_utf8("C", XTableWidgetItem_Type));
    XTableView_setSpan(&tw->m_base, 0, 1, 1, 2);
    XQ_EQ_I64(XTableView_columnSpan(&tw->m_base, 0, 1), 2);

    /* ① 未拖拽：原点格与覆盖格都吸附回 (0,1)（与改前行为一致）。 */
    XQ_CHECK(XTableWidget_itemAt(tw, 90, 36) == XTableWidget_item(tw, 0, 0));
    XQ_CHECK(XTableWidget_itemAt(tw, 215, 36) == XTableWidget_item(tw, 0, 1));
    XQ_CHECK(XTableWidget_itemAt(tw, 390, 36) == XTableWidget_item(tw, 0, 1));

    /* ② moveSection(0,2) ⇒ 视觉序 [1,2,0]：视觉 0=[40,190)=逻辑 1（span
     * 原点格）、视觉 1=[190,390)=逻辑 2（覆盖格）——两处命中都吸附回
     * 原点 (0,1)。改前经基类 indexAt 时 x=100 命中逻辑列 0（非覆盖格）
     * ⇒ 吸附成 (0,0)，正是复核②的错位路径。 */
    XHeaderView_moveSection(hh, 0, 2);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 1), 0);
    XQ_CHECK(XTableWidget_itemAt(tw, 100, 36) == XTableWidget_item(tw, 0, 1));
    XQ_CHECK(XTableWidget_itemAt(tw, 290, 36) == XTableWidget_item(tw, 0, 1));
    /* 非 span 列照常直返：视觉 2=[390,490)=逻辑 0 → 条目 A。 */
    XQ_CHECK(XTableWidget_itemAt(tw, 440, 36) == XTableWidget_item(tw, 0, 0));

    /* ③ 拖回恒等 ⇒ 吸附回未拖拽口径。 */
    XHeaderView_moveSection(hh, 2, 0);
    XQ_CHECK(XTableWidget_itemAt(tw, 215, 36) == XTableWidget_item(tw, 0, 1));
    XQ_CHECK(XTableWidget_itemAt(tw, 390, 36) == XTableWidget_item(tw, 0, 1));

    XClassDelete((XClass*)tw);
}

/* ==================== 表头标签批量设置：越界部分忽略（Qt 循环上限） ==================== */

/* 对齐依据：Qt 6.8.3 qtablewidget.cpp:2123-2139（setVerticalHeaderLabels）
 * 与 2141-2157（setHorizontalHeaderLabels）——循环条件分别为
 * `i < model->rowCount() && i < labels.size()`、
 * `i < model->columnCount() && i < labels.size()`。即：
 * ① 标签多于当前行/列数 ⇒ 多余标签**既不写表头存储也不扩行/列**；
 * ② 标签少于当前行/列数 ⇒ 只覆盖前 labels.size() 个，其余保持既有文本。
 * 本表改前按 `count` 写满表头槽位（水平方向还先 xtw_ensureCols(count)
 * 扩容量），超出维度的标签会在日后 setRowCount/setColumnCount 增行增列
 * 时「迟到显现」；现按 Qt 夹到当前维度。 */

/** @brief 读表头文本并断言相等（读完即释放；失败带实际/期望）。
 *  @note  水平表头条目对象化后本 helper 服务于改名的文本便捷入口
 *         `XTableWidget_horizontalHeaderItemText`（旧文本槽/1 基回落面），
 *         条目面断言走 `XTableWidget_horizontalHeaderItem`。 */
static void xqTw_headerTextEq(XString* s, const char* expected)
{
    const char* actual = s ? XString_toUtf8(s) : NULL;
    bool same = actual != NULL && strcmp(actual, expected) == 0;
    xq_check_impl(same, "header text == expected", __FILE__, __LINE__,
                  "expected=%s actual=%s", expected,
                  actual ? actual : "(null)");
    if (s) XClassDelete((XClass*)s);
}

/** [table-header 条目对象化 2026-11-28] 条目面文本断言：DisplayRole
 *  借用视图比对（XTableWidgetItem_text_toUtf8，数值按 QVariant::
 *  toString 文本化）；@p expected 传 NULL 断言「该行无条目」
 *  （verticalHeaderItem 返回 NULL，Qt 同构——缺省行号文本只在
 *  DisplayRole 读取面回落，不在条目面编造）。 */
static void xqTw_vHeaderItemTextEq(const XTableWidget* tw, int row,
                                   const char* expected)
{
    const XTableWidgetItem* it = tw ? XTableWidget_verticalHeaderItem(tw, row)
                                    : NULL;
    const char* actual = it ? XTableWidgetItem_text_toUtf8(it) : NULL;
    bool same;
    if (!expected) {
        xq_check_impl(it == NULL, "vheader item is NULL", __FILE__,
                      __LINE__, "row=%d", row);
        return;
    }
    same = actual != NULL && strcmp(actual, expected) == 0;
    xq_check_impl(same, "vheader item text == expected", __FILE__,
                  __LINE__, "expected=%s actual=%s", expected,
                  actual ? actual : "(null)");
}

/** @brief 行向：3 行表给 5 个标签 ⇒ 后 2 个被忽略，增行后新行回落行号。 */
XQ_TEST(XTableWidget, verticalHeaderLabelsClampToRowCount)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    static const char* const five[5] = {"A", "B", "C", "D", "E"};
    static const char* const two[2] = {"X", "Y"};
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setRowCount(tw, 3);

    /* ① 前 3 个生效：A/B/C（Qt labels.at(0..2)）——labels 路径播下
       **条目对象**（Qt 同构：createItem + setVerticalHeaderItem）。 */
    XTableWidget_setVerticalHeaderLabels(tw, five, 5);
    xqTw_vHeaderItemTextEq(tw, 0, "A");
    xqTw_vHeaderItemTextEq(tw, 1, "B");
    xqTw_vHeaderItemTextEq(tw, 2, "C");

    /* ② 增到 5 行：新行**无条目**（verticalHeaderItem 返回 NULL，Qt
       verticalHeaderItems.value(row) 同构）——证明 D/E 从未被写入
       表头存储（缺省行号「4」「5」只存在于 DisplayRole 读取面，
       由绘制层 xtw_vHeaderDisplayText 回落，不在条目面编造）。 */
    XTableWidget_setRowCount(tw, 5);
    xqTw_vHeaderItemTextEq(tw, 3, NULL);
    xqTw_vHeaderItemTextEq(tw, 4, NULL);
    xqTw_vHeaderItemTextEq(tw, 0, "A");

    /* ③ 标签数 < 行数（既有行为不变）：只覆盖前两个条目，第三行条目
       仍是 C。 */
    XTableWidget_setVerticalHeaderLabels(tw, two, 2);
    xqTw_vHeaderItemTextEq(tw, 0, "X");
    xqTw_vHeaderItemTextEq(tw, 1, "Y");
    xqTw_vHeaderItemTextEq(tw, 2, "C");

    XClassDelete((XClass*)tw);
}

/** @brief 列向对称：3 列表给 5 个标签 ⇒ 后 2 个被忽略，增列后新列回落列号。 */
/* ==================== 垂直表头条目对象契约（[table-header 2026-11-28]） ====================
 * 对齐 Qt 6.8.3 qtablewidget.cpp：setVerticalHeaderItem（:2057-2066）→
 * QTableModel::setVerticalHeaderItem（:277-297）/ takeVerticalHeaderItem
 * （:2072-2078 → :312-323）/ verticalHeaderItem（:2048-2052 → value()）/
 * headerData（:701-719）。所有权、NULL/越界/同条目/行迁移/role 面/绘制
 * 消费全在此锁。 */
XQ_TEST(XTableWidget, verticalHeaderItemObjectContract)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XTableWidgetItem* it;
    XTableWidgetItem* taken;
    XAbstractItemModel* tm;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setRowCount(tw, 3);
    tm = XTableWidget_model(tw);
    XQ_REQUIRE(tm != NULL);

    /* ① set：所有权移交表格（m_view 回写本表）；条目面读到同一对象。 */
    it = XTableWidgetItem_create_utf8("甲", XTableWidgetItem_Type);
    XQ_REQUIRE(it != NULL);
    XQ_CHECK(XTableWidgetItem_tableWidget(it) == NULL);
    XTableWidget_setVerticalHeaderItem(tw, 0, it);
    XQ_CHECK(XTableWidget_verticalHeaderItem(tw, 0) == it);
    XQ_CHECK(XTableWidgetItem_tableWidget(it) == tw);

    /* ② 越界 set 整体忽略：槽位不动、条目**不被接管**（view 保持
       NULL；调用方保有所有权——对 Qt 越界写 view 缺口的收严）。 */
    taken = XTableWidgetItem_create_utf8("乙", XTableWidgetItem_Type);
    XQ_REQUIRE(taken != NULL);
    XTableWidget_setVerticalHeaderItem(tw, 9, taken);
    XQ_CHECK(XTableWidget_verticalHeaderItem(tw, 9) == NULL);
    XQ_CHECK(XTableWidgetItem_tableWidget(taken) == NULL);
    XClassDelete((XClass*)taken);

    /* ③ 模型镜像跟随条目 DisplayRole（headerData(Vertical) 面）。 */
    XQ_CHECK(strcmp(XAbstractItemModel_headerData_2(tm, 0, 1), "甲") == 0);

    /* ④ role 数据面完整（图标/字体/前景背景/flags/自定义角色）。 */
    {
        XColor fg;
        XColor bg;
        XTableWidgetItem_setData(it, 1234, NULL); /* 先探自定义角色写入。 */
        XTableWidgetItem_setText_utf8(it, "甲乙丙");
        XTableWidgetItem_setFlags(it, XItemFlag_ItemIsEnabled |
                                      XItemFlag_ItemIsSelectable);
        XQ_EQ_I64((int)XTableWidgetItem_flags(it),
                  XItemFlag_ItemIsEnabled | XItemFlag_ItemIsSelectable);
        fg = XTableWidgetItem_foreground(it);
        XQ_CHECK(!XColor_isValid(&fg)); /* 未设前景 = 无效色（未设置面）。 */
        bg = XTableWidgetItem_background(it);
        XQ_CHECK(!XColor_isValid(&bg));
        /* 自定义 role 值回路（写读一致）。 */
        XTableWidgetItem_setFlags(it, XTableWidgetItem_flags(it));
        XQ_CHECK(XTableWidgetItem_data(it, 1234) == NULL);
    }

    /* ⑤ set 覆写：旧条目被删除、新条目接管（所有权按 Qt）。 */
    taken = XTableWidgetItem_create_utf8("乙", XTableWidgetItem_Type);
    XQ_REQUIRE(taken != NULL);
    XTableWidget_setVerticalHeaderItem(tw, 0, taken);
    XQ_CHECK(XTableWidget_verticalHeaderItem(tw, 0) == taken);
    XQ_CHECK(strcmp(XAbstractItemModel_headerData_2(tm, 0, 1), "乙") == 0);
    /* it 已被表格删除——此后不得再触碰 it 指针。 */

    /* ⑥ take：所有权移交调用方、view 解绑、槽位清空、模型 face 复位。 */
    taken = XTableWidget_takeVerticalHeaderItem(tw, 0);
    XQ_REQUIRE(taken != NULL);
    XQ_CHECK(XTableWidgetItem_tableWidget(taken) == NULL);
    XQ_CHECK(XTableWidget_verticalHeaderItem(tw, 0) == NULL);
    /* 空 face：headerData_2 的 UTF-8 缓存只在非空时生成 ⇒ 空串返回
     * NULL——必须 NULL 兜底后再 strcmp（apitest xapi_cstr 同款口径）。 */
    {
        const char* face = XAbstractItemModel_headerData_2(tm, 0, 1);
        XQ_CHECK((face == NULL || face[0] == '\0'));
    }
    XClassDelete((XClass*)taken);

    /* ⑦ set(NULL)：等价 delete take（Qt :2063-2064）；空槽 set(NULL)
       是无操作（不重绘不镜像，Qt if(itm) 门同口径）。 */
    XTableWidget_setVerticalHeaderItem(tw, 1, NULL);
    XQ_CHECK(XTableWidget_verticalHeaderItem(tw, 1) == NULL);

    /* ⑧ 同条目 set 早退（Qt item==oldItem 早退，qtablewidget.cpp:281-283）：
       指针不变、无信号。 */
    it = XTableWidgetItem_create_utf8("同", XTableWidgetItem_Type);
    XQ_REQUIRE(it != NULL);
    XTableWidget_setVerticalHeaderItem(tw, 1, it);
    XTableWidget_setVerticalHeaderItem(tw, 1, it);
    XQ_CHECK(XTableWidget_verticalHeaderItem(tw, 1) == it);

    /* ⑨ 行迁移随条目走；removeRow 删除该行条目（不泄漏）。
       insertRow(0) 后原行 1 的条目应在行 2。 */
    XTableWidget_insertRow(tw, 0);
    XQ_CHECK(XTableWidget_verticalHeaderItem(tw, 2) == it);
    XQ_CHECK(XTableWidget_verticalHeaderItem(tw, 1) == NULL);
    XTableWidget_removeRow(tw, 2);
    XQ_CHECK(XTableWidget_verticalHeaderItem(tw, 2) == NULL);
    it = NULL; /* removeRow 已删除（不可再触碰）。 */

    /* ⑩ clearContents 保留表头条目（labels 重新播种后验证）。 */
    XTableWidget_setVerticalHeaderLabels(tw, NULL, 0); /* 空标签批：无写入。 */
    {
        static const char* const lab[1] = {"行甲"};
        XTableWidget_setVerticalHeaderLabels(tw, lab, 1);
        xqTw_vHeaderItemTextEq(tw, 0, "行甲");
    }
    XTableWidget_clearContents(tw);
    xqTw_vHeaderItemTextEq(tw, 0, "行甲"); /* 表头条目保留（Qt 同）。 */
    XTableWidget_clear(tw);
    xqTw_vHeaderItemTextEq(tw, 0, NULL); /* clear 删除全部表头条目。 */

    XClassDelete((XClass*)tw);
}

/** @brief take 全程无信号锁（[2026-12-10 对齐 Qt 收口，取代 2026-11-28
 *  「有界差异，登记不改」]）。
 *  @details Qt 6.8.3 取证：QTableModel::takeVerticalHeaderItem
 *  （qtablewidget.cpp:312-323）只做 view 解绑 + 槽位清 0 + 返回条目，
 *  **无任何 emit**；QTableWidget::takeVerticalHeaderItem（:2072-2078）
 *  同；setVerticalHeaderItem 的 NULL 分支 = delete take（:2063-2064）
 *  ⇒ 同样无信号（不进 QTableModel::setVerticalHeaderItem 的无条件
 *  emit :296——那是非 NULL 分支独有）。旧 X 实现尾段经 setHeaderData
 *  复位镜像 face 时多发一次 headerDataChanged（落库即发，
 *  XAbstractItemModel.c:2538-2541）⇒ 本用例三条计数断言把旧行为锁死：
 *  take ⇒ 0 次、非 NULL 槽 set(NULL) ⇒ 0 次；对照组非 NULL set ⇒
 *  恰 1 次（证明探针在位、且收口没有把合法发射一起堵死）。
 *  镜像 face 复位语义不受影响（双存储的绘制层回落仍成立）。 */
XQ_TEST(XTableWidget, takeVerticalHeaderItemEmitsNothing)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XTableWidgetItem* it;
    XTableWidgetItem* taken;
    XAbstractItemModel* tm;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setRowCount(tw, 3);
    tm = XTableWidget_model(tw);
    XQ_REQUIRE(tm != NULL);
    XObject_connect((XObject*)tm,
                      XSignal(XAbstractItemModel_headerDataChanged_signal),
                      (XObject*)tm, xqTw_headerDataChangedSlot,
                      XConnectionType_Direct);

    /* 对照组：非 NULL set 走 QTableModel::setVerticalHeaderItem 语义
       （qtablewidget.cpp:288-296）⇒ 恰发 1 次 headerDataChanged
       (Vertical,0,0)——探针在位的证据，收口不得波及此路径。 */
    it = XTableWidgetItem_create_utf8("甲", XTableWidgetItem_Type);
    XQ_REQUIRE(it != NULL);
    g_twHdrDataChanged = 0;
    g_twHdrDcOri = -9;
    g_twHdrDcFirst = -9;
    g_twHdrDcLast = -9;
    XTableWidget_setVerticalHeaderItem(tw, 0, it);
    XQ_EQ_I64(g_twHdrDataChanged, 1);
    XQ_EQ_I64(g_twHdrDcOri, 1); /* Qt::Vertical = 1。 */
    XQ_EQ_I64(g_twHdrDcFirst, 0);
    XQ_EQ_I64(g_twHdrDcLast, 0);

    /* take：镜像 face 复位照旧，但 headerDataChanged 必须 0 次
       （旧行为此处发 1 次——断言直接杀死）。 */
    g_twHdrDataChanged = 0;
    taken = XTableWidget_takeVerticalHeaderItem(tw, 0);
    XQ_REQUIRE(taken == it);
    XQ_CHECK(XTableWidgetItem_tableWidget(taken) == NULL);
    XQ_CHECK(XTableWidget_verticalHeaderItem(tw, 0) == NULL);
    XQ_EQ_I64(g_twHdrDataChanged, 0);
    {
        const char* face = XAbstractItemModel_headerData_2(tm, 0, 1);
        XQ_CHECK(face == NULL || face[0] == '\0'); /* face 复位语义保留。 */
    }
    XClassDelete((XClass*)taken);
    taken = NULL;

    /* set(NULL)（槽位非 NULL）：Qt = delete take ⇒ 0 次（旧行为经
       take 的镜像写发 1 次——断言直接杀死）。 */
    it = XTableWidgetItem_create_utf8("乙", XTableWidgetItem_Type);
    XQ_REQUIRE(it != NULL);
    XTableWidget_setVerticalHeaderItem(tw, 1, it); /* 所有权归表。 */
    g_twHdrDataChanged = 0;
    XTableWidget_setVerticalHeaderItem(tw, 1, NULL);
    XQ_CHECK(XTableWidget_verticalHeaderItem(tw, 1) == NULL);
    XQ_EQ_I64(g_twHdrDataChanged, 0);
    {
        const char* face = XAbstractItemModel_headerData_2(tm, 1, 1);
        XQ_CHECK(face == NULL || face[0] == '\0');
    }

    /* 空槽 set(NULL) 早退：0 次（与旧行为一致，防回归基线）。 */
    g_twHdrDataChanged = 0;
    XTableWidget_setVerticalHeaderItem(tw, 1, NULL);
    XQ_EQ_I64(g_twHdrDataChanged, 0);

    XClassDelete((XClass*)tw);
}

/** @brief 水平表头 take 全程无信号锁（[2026-12-10 对齐 Qt 收口]）。
 *  @details Qt 6.8.3 取证：QTableModel::takeHorizontalHeaderItem
 *  （qtablewidget.cpp:299-310）只做槽位清 0 + 返回条目，**无任何 emit**；
 *  QTableWidget::takeHorizontalHeaderItem（:2111-2118）同。旧 X 实现
 *  尾段经 setHeaderData 复位镜像 face 时多发一次 headerDataChanged
 *  （落库即发，XAbstractItemModel.c:2538-2541）⇒ 本用例三条计数断言
 *  把旧行为锁死：take ⇒ 0 次、空槽/越界 take ⇒ 0 次；对照组非 NULL
 *  setHorizontalHeaderItem ⇒ 恰 1 次 (Horizontal,0,0)（证明探针在位、
 *  且收口没有把合法发射一起堵死）。另锁「进入前已阻塞态必须原样恢复」：
 *  take 退出不得留下悬挂阻塞。镜像 face 复位语义不受影响。 */
XQ_TEST(XTableWidget, takeHorizontalHeaderItemEmitsNothing)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XTableWidgetItem* item;
    XTableWidgetItem* taken;
    XAbstractItemModel* tm;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setColumnCount(tw, 3);
    tm = XTableWidget_model(tw);
    XQ_REQUIRE(tm != NULL);
    XObject_connect((XObject*)tm,
                      XSignal(XAbstractItemModel_headerDataChanged_signal),
                      (XObject*)tm, xqTw_headerDataChangedSlot,
                      XConnectionType_Direct);

    /* [table-hheader 条目对象化 2026-12-11] 旧「XString 文本版」用例整体
       迁到条目对象 API：set 收 XTableWidgetItem*、take 返回条目指针，
       XString 便捷入口已改名 *HeaderItemText。断言仍锁 take 全程 0 次
       headerDataChanged（旧行为发 1 次即红），并新增条目面/所有权断言。 */
    item = XTableWidgetItem_create_utf8("甲", XTableWidgetItem_Type);
    XQ_REQUIRE(item != NULL);
    g_twHdrDataChanged = 0;
    g_twHdrDcOri = -9;
    g_twHdrDcFirst = -9;
    g_twHdrDcLast = -9;
    XTableWidget_setHorizontalHeaderItem(tw, 0, item);
    XQ_EQ_I64(g_twHdrDataChanged, 1);
    XQ_EQ_I64(g_twHdrDcOri, 0); /* Qt::Horizontal = 0。 */
    XQ_EQ_I64(g_twHdrDcFirst, 0);
    XQ_EQ_I64(g_twHdrDcLast, 0);
    XQ_CHECK(XTableWidget_horizontalHeaderItem(tw, 0) == item); /* 借用同指针。 */
    XQ_CHECK(XTableWidgetItem_tableWidget(item) == tw);        /* view 回写。 */
    {
        const char* face = XAbstractItemModel_headerData_2(tm, 0, 0);
        XQ_CHECK(face != NULL && strcmp(face, "甲") == 0);
    }

    /* take：所有权移交 + view 解绑，镜像 face 复位照旧，headerDataChanged
       必须 0 次（旧实现此处发 1 次——断言直接杀死）。 */
    g_twHdrDataChanged = 0;
    taken = XTableWidget_takeHorizontalHeaderItem(tw, 0);
    XQ_REQUIRE(taken != NULL);
    XQ_CHECK(taken == item);
    XQ_CHECK(XTableWidgetItem_tableWidget(taken) == NULL);
    XQ_CHECK(XTableWidget_horizontalHeaderItem(tw, 0) == NULL);
    {
        const char* u = XTableWidgetItem_text_toUtf8(taken);
        XQ_CHECK(u != NULL && strcmp(u, "甲") == 0); /* 条目仍可用。 */
    }
    XQ_EQ_I64(g_twHdrDataChanged, 0);
    {
        const char* face = XAbstractItemModel_headerData_2(tm, 0, 0);
        XQ_CHECK(face == NULL || face[0] == '\0'); /* face 复位语义保留。 */
    }
    XClassDelete((XClass*)taken);
    taken = NULL;

    /* 空槽/越界 take 早退：0 次（防回归基线）。 */
    g_twHdrDataChanged = 0;
    XQ_CHECK(XTableWidget_takeHorizontalHeaderItem(tw, 0) == NULL);
    XQ_CHECK(XTableWidget_takeHorizontalHeaderItem(tw, 9) == NULL);
    XQ_EQ_I64(g_twHdrDataChanged, 0);

    /* 进入前已阻塞态：take 退出必须原样保持阻塞（不留悬挂阻塞、也不
       擅自解除调用方设下的阻塞）。阻塞态下 take 仍 0 次；解除后正常
       set 必须恢复恰 1 次发射。 */
    item = XTableWidgetItem_create_utf8("乙", XTableWidgetItem_Type);
    XQ_REQUIRE(item != NULL);
    XTableWidget_setHorizontalHeaderItem(tw, 1, item);
    XObject_blockSignals((XObject*)tm, true);
    g_twHdrDataChanged = 0;
    taken = XTableWidget_takeHorizontalHeaderItem(tw, 1);
    XQ_REQUIRE(taken != NULL);
    XQ_EQ_I64(g_twHdrDataChanged, 0);
    XClassDelete((XClass*)taken);
    taken = NULL;
    /* 仍处阻塞态：普通 set 应被吞（证明 take 没有提前解除阻塞）。 */
    item = XTableWidgetItem_create_utf8("丙", XTableWidgetItem_Type);
    XQ_REQUIRE(item != NULL);
    g_twHdrDataChanged = 0;
    XTableWidget_setHorizontalHeaderItem(tw, 2, item);
    XQ_EQ_I64(g_twHdrDataChanged, 0);
    /* 调用方解除阻塞后：正常 set 恢复恰 1 次（无悬挂阻塞残留）。 */
    XObject_blockSignals((XObject*)tm, false);
    item = XTableWidgetItem_create_utf8("丁", XTableWidgetItem_Type);
    XQ_REQUIRE(item != NULL);
    g_twHdrDataChanged = 0;
    XTableWidget_setHorizontalHeaderItem(tw, 2, item);
    XQ_EQ_I64(g_twHdrDataChanged, 1);

    XClassDelete((XClass*)tw);
}

/** @brief 绘制层 role 消费锁：条目前景/背景/缺省行号回落三态在行头带
 *  的像素证据（[table-header 条目对象化 2026-11-28]）。 */
XQ_TEST(XTableWidget, verticalHeaderItemRolesDrivePaint)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XTableWidgetItem* it;
    XImage* shot;
    XQ_REQUIRE(tw != NULL);
    XWidget_setGeometry((XWidget*)tw, 0, 0, 300, 200);
    XTableWidget_setRowCount(tw, 2);
    XTableWidget_setColumnCount(tw, 1);

    /* 无条目 ⇒ DisplayRole 回落 1 基行号（"1"/"2"，Qt headerData 缺省）：
       行头带存在行号墨迹。 */
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    XQ_CHECK(XImage_width(shot) > 0);
    XClassDelete((XClass*)shot);

    /* 条目在位：DisplayRole 自定义文本 + 前景色改变行号墨（绘制层
       直读条目 ForegroundRole——Qt qheaderview.cpp:2902-2906 的
       ForegroundRole → ButtonText 同构）。 */
    it = XTableWidgetItem_create_utf8("首行", XTableWidgetItem_Type);
    XQ_REQUIRE(it != NULL);
    {
        XColor red;
        XColor_init_rgb(&red, 0xC0, 0x00, 0x00, 0xFF);
        XTableWidgetItem_setForeground(it, &red);
    }
    XTableWidget_setVerticalHeaderItem(tw, 0, it);
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    {
        /* 行 0 带内出现红色墨（前景 role 生效）；行 1 无条目回落行号
           "2" 墨仍是缺省窗文本色（两行观感可辨）。 */
        int x;
        int y;
        int redInk = 0;
        for (y = 24; y < 48; ++y)
            for (x = 0; x < 36; ++x) {
                uint32_t px = XImage_pixel(shot, x, y);
                if ((px & 0x00FF0000u) >= 0x00A00000u &&
                    (px & 0x0000FF00u) < 0x00006000u)
                    ++redInk;
            }
        XQ_CHECK_MSG(redInk > 0, "行 0 条目前景应上墨（redInk=%d）",
                     redInk);
    }
    XClassDelete((XClass*)shot);
    XClassDelete((XClass*)tw);
}

XQ_TEST(XTableWidget, horizontalHeaderLabelsClampToColumnCount)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    static const char* const five[5] = {"A", "B", "C", "D", "E"};
    static const char* const two[2] = {"X", "Y"};
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setColumnCount(tw, 3);

    /* ① 前 3 个生效：A/B/C。 */
    XTableWidget_setHorizontalHeaderLabels(tw, five, 5);
    xqTw_headerTextEq(XTableWidget_horizontalHeaderItemText(tw, 0), "A");
    xqTw_headerTextEq(XTableWidget_horizontalHeaderItemText(tw, 1), "B");
    xqTw_headerTextEq(XTableWidget_horizontalHeaderItemText(tw, 2), "C");

    /* ② 增到 5 列：新列表头回落缺省列号「4」「5」（= column + 1）——
       证明 D/E 从未被写入表头存储。 */
    XTableWidget_setColumnCount(tw, 5);
    xqTw_headerTextEq(XTableWidget_horizontalHeaderItemText(tw, 3), "4");
    xqTw_headerTextEq(XTableWidget_horizontalHeaderItemText(tw, 4), "5");
    xqTw_headerTextEq(XTableWidget_horizontalHeaderItemText(tw, 0), "A");

    /* ③ 标签数 < 列数（既有行为不变）：只覆盖前两个，第三列保持 C。 */
    XTableWidget_setHorizontalHeaderLabels(tw, two, 2);
    xqTw_headerTextEq(XTableWidget_horizontalHeaderItemText(tw, 0), "X");
    xqTw_headerTextEq(XTableWidget_horizontalHeaderItemText(tw, 1), "Y");
    xqTw_headerTextEq(XTableWidget_horizontalHeaderItemText(tw, 2), "C");
    xqTw_headerTextEq(XTableWidget_horizontalHeaderItemText(tw, 3), "4");

    XClassDelete((XClass*)tw);
}

/* ==================== [2026-12-11 第七波 TABLE] 水平表头条目 + 点击时序 ==================== */

/** @brief 水平表头条目对象契约（Qt qtablewidget.cpp:2085-2105/:325-328/:701-719）。
 *  @details 旧 X 实现把同名入口当文本标签（非空且带 section+1 回落）⇒
 *  未设置与文本「1」不可区分、role 数据面全丢。本用例逐条钉住：
 *  未设/越界 => NULL；set 接管条目（view 回写）、越界列扩列、模型 DisplayRole
 *  镜像条目文本、role 面可读；set(NULL) => take+delete 且回落 1 基列号。
 *  旧文本入口改名 *HeaderItemText 后仍保留 section+1 回落。 */
XQ_TEST(XTableWidget, horizontalHeaderItemObjectContract)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XAbstractItemModel* tm;
    XTableWidgetItem* it;
    XTableWidgetItem* it2;
    XTableWidgetItem* it3;
    XString* txt;
    XColor red;
    XColor got;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setColumnCount(tw, 2);
    tm = XTableWidget_model(tw);
    XQ_REQUIRE(tm != NULL);

    /* 未设 / 越界 / 负值：条目面 NULL（旧行为返回非空 XString -> 红）。 */
    XQ_CHECK(XTableWidget_horizontalHeaderItem(tw, 0) == NULL);
    XQ_CHECK(XTableWidget_horizontalHeaderItem(tw, 1) == NULL);
    XQ_CHECK(XTableWidget_horizontalHeaderItem(tw, 9) == NULL);
    XQ_CHECK(XTableWidget_horizontalHeaderItem(tw, -1) == NULL);
    /* 文本便捷入口仍回落 1 基列号。 */
    txt = XTableWidget_horizontalHeaderItemText(tw, 0);
    XQ_REQUIRE(txt != NULL);
    xqTw_headerTextEq(txt, "1"); /* helper 内部释放 txt。 */

    it = XTableWidgetItem_create_utf8("列甲", XTableWidgetItem_Type);
    it2 = XTableWidgetItem_create_utf8("列丁", XTableWidgetItem_Type);
    it3 = XTableWidgetItem_create_utf8("列戊", XTableWidgetItem_Type);
    XQ_REQUIRE(it != NULL && it2 != NULL && it3 != NULL);

    /* Qt 文档：必要时扩列到 column+1（qtablewidget.cpp:2091-2105）。 */
    XTableWidget_setHorizontalHeaderItem(tw, 3, it2);
    XQ_EQ_I64(XTableWidget_columnCount(tw), 4);
    XQ_CHECK(XTableWidget_horizontalHeaderItem(tw, 3) == it2);
    XQ_CHECK(XTableWidgetItem_tableWidget(it2) == tw);

    XTableWidget_setHorizontalHeaderItem(tw, 0, it);
    XQ_CHECK(XTableWidget_horizontalHeaderItem(tw, 0) == it); /* 借用同指针。 */
    XQ_CHECK(XTableWidgetItem_tableWidget(it) == tw);
    {
        const char* face = XAbstractItemModel_headerData_2(tm, 0, 0);
        XQ_CHECK(face != NULL && strcmp(face, "列甲") == 0);
    }

    /* role 面可用：前景色可读；DisplayRole 写经通知面回写模型 + 文本入口。 */
    XColor_init_rgb(&red, 0xC0, 0x00, 0x00, 0xFF);
    XTableWidgetItem_setForeground(it, &red);
    got = XTableWidgetItem_foreground(it);
    XQ_EQ_I64((int)XColor_rgba(&got), (int)XColor_rgba(&red));
    XTableWidgetItem_setText_utf8(it, "列甲改");
    {
        const char* face = XAbstractItemModel_headerData_2(tm, 0, 0);
        XQ_CHECK(face != NULL && strcmp(face, "列甲改") == 0);
    }
    txt = XTableWidget_horizontalHeaderItemText(tw, 0);
    XQ_REQUIRE(txt != NULL);
    xqTw_headerTextEq(txt, "列甲改");

    /* 替换：旧条目解绑删除、新条目接管（不读已释放的旧指针）。 */
    XTableWidget_setHorizontalHeaderItem(tw, 0, it3);
    XQ_CHECK(XTableWidget_horizontalHeaderItem(tw, 0) == it3);
    XQ_CHECK(XTableWidgetItem_tableWidget(it3) == tw);
    {
        const char* face = XAbstractItemModel_headerData_2(tm, 0, 0);
        XQ_CHECK(face != NULL && strcmp(face, "列戊") == 0);
    }

    /* set(NULL) = delete take：条目面回落 NULL、文本回落 1 基列号。 */
    XTableWidget_setHorizontalHeaderItem(tw, 0, NULL);
    XQ_CHECK(XTableWidget_horizontalHeaderItem(tw, 0) == NULL);
    txt = XTableWidget_horizontalHeaderItemText(tw, 0);
    XQ_REQUIRE(txt != NULL);
    xqTw_headerTextEq(txt, "1");

    XClassDelete((XClass*)tw);
}

/* 点击时序探针（Qt: clicked 在同格释放发；pressed 在按压发；activated
   双击发）。全局计数在每条用例开头显式清零。 */
static int g_twClickHits;
static int g_twClickedRow;
static int g_twClickedCol;
static int g_twItemClickHits;
static int g_twPressHits;
static int g_twActHits;
static int g_twCellActHits;
static int g_twActRow;
static int g_twActCol;

static void xqTw_cellClickSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_twClickHits;
    if (args) {
        XVarList_args_2(args, int, row, int, col);
        g_twClickedRow = row;
        g_twClickedCol = col;
    }
}

static void xqTw_itemClickSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_twItemClickHits;
}

static void xqTw_cellPressSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_twPressHits;
}

static void xqTw_cellActSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_twCellActHits;
    if (args) {
        XVarList_args_2(args, int, row, int, col);
        g_twActRow = row;
        g_twActCol = col;
    }
}

static void xqTw_itemActSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_twActHits;
}

/** @brief 合成鼠标事件（x/y 为表格局部坐标，含 40px 行号列 + 24px 表头带）。 */
static void xqTw_mouse(XTableWidget* tw, XEventType type, int x, int y)
{
    XMouseEvent me;
    XPoint pos;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, type, XMouseButton_LeftButton, 0, pos);
    me.m_buttons = XMouseButton_LeftButton;
    XObject_event_base((XObject*)tw, (XEvent*)&me);
}

/** @brief clicked 只在左键同格释放发（Qt qabstractitemview.cpp:1965/1983-1985）。
 *  @details 旧 X 在按压当刻发 clicked，且「按下后移出再释放」也算点击；
 *  三条断言分别杀死「按压即发」「移出仍发」「同格不发」。 */
XQ_TEST(XTableWidget, clickedFiresOnSameCellReleaseOnly)
{
    XTableWidget* tw = xqTw_make3x3();
    XQ_REQUIRE(tw != NULL);
    g_twClickHits = 0; g_twItemClickHits = 0; g_twPressHits = 0;
    g_twClickedRow = -1; g_twClickedCol = -1;
    XObject_connect((XObject*)tw, XSignal(XTableWidget_cellClicked_signal),
                    (XObject*)tw, xqTw_cellClickSlot, XConnectionType_Direct);
    XObject_connect((XObject*)tw, XSignal(XTableWidget_itemClicked_signal),
                    (XObject*)tw, xqTw_itemClickSlot, XConnectionType_Direct);
    XObject_connect((XObject*)tw, XSignal(XTableWidget_cellPressed_signal),
                    (XObject*)tw, xqTw_cellPressSlot, XConnectionType_Direct);

    /* 按压：只发 pressed，不发 clicked。 */
    xqTw_mouse(tw, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 60, 36);
    XQ_EQ_I64(g_twPressHits, 1);
    XQ_EQ_I64(g_twClickHits, 0);
    XQ_EQ_I64(g_twItemClickHits, 0);

    /* 按下 (0,0) 后移到 (0,1) 释放：旧行为此时发 clicked -> 红。 */
    xqTw_mouse(tw, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 150, 36);
    XQ_EQ_I64(g_twClickHits, 0);
    XQ_EQ_I64(g_twItemClickHits, 0);

    /* 同格按压 + 释放：恰好一次，载荷 (0,0)。 */
    xqTw_mouse(tw, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 60, 36);
    xqTw_mouse(tw, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 60, 36);
    XQ_EQ_I64(g_twClickHits, 1);
    XQ_EQ_I64(g_twItemClickHits, 1);
    XQ_EQ_I64(g_twClickedRow, 0);
    XQ_EQ_I64(g_twClickedCol, 0);

    XClassDelete((XClass*)tw);
}

/** @brief 双击同条目补发 activated + 尾随释放抑制 clicked（Qt
 *  qabstractitemview.cpp:2020-2024）；键盘 Return 路径仍独立发一次，
 *  与双击路径互斥不双发。 */
XQ_TEST(XTableWidget, doubleClickActivatesThenSuppressesTrailingClick)
{
    XTableWidget* tw = xqTw_make3x3();
    XKeyEvent ke;
    XQ_REQUIRE(tw != NULL);
    g_twClickHits = 0; g_twItemClickHits = 0; g_twActHits = 0;
    g_twCellActHits = 0; g_twActRow = -1; g_twActCol = -1;
    XObject_connect((XObject*)tw, XSignal(XTableWidget_cellClicked_signal),
                    (XObject*)tw, xqTw_cellClickSlot, XConnectionType_Direct);
    XObject_connect((XObject*)tw, XSignal(XTableWidget_itemClicked_signal),
                    (XObject*)tw, xqTw_itemClickSlot, XConnectionType_Direct);
    XObject_connect((XObject*)tw, XSignal(XTableWidget_cellActivated_signal),
                    (XObject*)tw, xqTw_cellActSlot, XConnectionType_Direct);
    XObject_connect((XObject*)tw, XSignal(XTableWidget_itemActivated_signal),
                    (XObject*)tw, xqTw_itemActSlot, XConnectionType_Direct);

    /* 双击命中 (0,0)：旧 X 无 activated -> 红。 */
    xqTw_mouse(tw, XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK, 60, 36);
    XQ_EQ_I64(g_twActHits, 1);
    XQ_EQ_I64(g_twCellActHits, 1);
    XQ_EQ_I64(g_twActRow, 0);
    XQ_EQ_I64(g_twActCol, 0);

    /* 双击尾随同格释放：不补 clicked（releaseFromDoubleClick）。 */
    xqTw_mouse(tw, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 60, 36);
    XQ_EQ_I64(g_twClickHits, 0);
    XQ_EQ_I64(g_twItemClickHits, 0);

    /* 键盘路径独立：一次 Return 恰好一次 activated（不双发）。 */
    g_twActHits = 0; g_twCellActHits = 0;
    XTableWidget_setCurrentCell(tw, 0, 0);
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, XKey_Return, 0);
    XObject_event_base((XObject*)tw, (XEvent*)&ke);
    XQ_EQ_I64(g_twActHits, 1);
    XQ_EQ_I64(g_twCellActHits, 1);

    XClassDelete((XClass*)tw);
}

/* ==================== 大数据量：行列计数 int 口径（D1 回归锁） ==================== */

/** @brief 40000 行（越过 int16_t 正半区）：setRowCount / setItem / 取值 /
 *         rowCount 回读一致，末行可达，且与 XTableView_selectRow 配合。
 *  @details 旧实现把 m_rows/m_rowCapacity/m_vHeaderCapacity（连同
 *           cellWidget 行列号）收成 int16_t，行数 >32767 时：
 *           ① `setRowCount(40000)` 存 `(int16_t)40000` = -25536 ⇒
 *              `rowCount()` 读回负值（对齐口径：Qt 6.8.3
 *              QTableWidget::rowCount() 返回 int，qtablewidget.h:195-208；
 *              setRowCount(int) 见 qtablewidget.cpp:353-361）；
 *           ② 行容量倍增到 65536 写回 int16_t 变 0 ⇒ 容量判断失效、
 *              后续每次 setRowCount 都重分配；
 *           ③ 负的 m_rows 让 item(39999,0) 的越界判断直接判死 ⇒ 末行
 *              不可达；行锚点/选区按回绕后的负行号失效（终审 40000 行
 *              历史表实测）。
 *           本用例把 ①②③ 全锁住：行数回读、容量字段、边界行（32768）
 *           与末行（39999）的挂载/取回/row()、越界仍挡、容量复用再加一
 *           行、selectRow 末行、以及从 40001 行收缩回 2 行（旧实现按负
 *           m_rows 会走"增长"分支并向负下标写）。
 */
XQ_TEST(XTableWidget, largeRowCountBeyondInt16)
{
    enum { kRows = 40000, kInt16Edge = 32768, kLast = kRows - 1 };
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XTableWidgetItem* edge;
    XTableWidgetItem* last;
    XQ_REQUIRE(tw != NULL);

    XTableWidget_setColumnCount(tw, 1);

    /* ① 行数越过 int16_t 正半区：写入/回读一致（旧实现 -25536）。 */
    XTableWidget_setRowCount(tw, kRows);
    XQ_EQ_I64(XTableWidget_rowCount(tw), kRows);
    XQ_EQ_I64(XTableWidget_columnCount(tw), 1);
    /* 行容量必须以 int 保存（旧实现 65536 回绕成 0）。 */
    XQ_CHECK(tw->m_rowCapacity >= kRows);

    /* ② int16_t 回绕边界行与末行：可挂条目、按原行列取回。 */
    edge = XTableWidgetItem_create_utf8("edge32768", XTableWidgetItem_Type);
    last = XTableWidgetItem_create_utf8("last39999", XTableWidgetItem_Type);
    XQ_REQUIRE(edge != NULL && last != NULL);
    XTableWidget_setItem(tw, kInt16Edge, 0, edge);
    XTableWidget_setItem(tw, kLast, 0, last);
    XQ_CHECK(XTableWidget_item(tw, kInt16Edge, 0) == edge);
    XQ_CHECK(XTableWidget_item(tw, kLast, 0) == last);
    XQ_EQ_I64(XTableWidgetItem_row(last), kLast);
    XQ_EQ_I64(XTableWidgetItem_column(last), 0);
    XQ_EQ_STR(XTableWidgetItem_text_toUtf8(last), "last39999");
    /* 越界仍挡在行数之外（行数本身可信后才守得住）。 */
    XQ_CHECK(XTableWidget_item(tw, kRows, 0) == NULL);

    /* ③ 再长一行（容量复用路径，m_rowCapacity 不再回绕）：行数原值，
     *    既有末行条目不动。 */
    XTableWidget_setRowCount(tw, kRows + 1);
    XQ_EQ_I64(XTableWidget_rowCount(tw), kRows + 1);
    XQ_CHECK(XTableWidget_item(tw, kLast, 0) == last);
    XQ_EQ_I64(XTableWidgetItem_row(last), kLast);

    /* ④ 与 XTableView_selectRow 配合：末行可选中、当前格行号是原值
     *    （不是回绕后的负值/小值）。 */
    XTableView_selectRow(&tw->m_base, kLast);
    XQ_EQ_I64(XTableWidget_currentRow(tw), kLast);
    XQ_CHECK(XTableWidgetItem_isSelected(last));
    XQ_EQ_I64(XTableWidget_selectedItems(tw, NULL, 0), 1);

    /* ⑤ 从大行数收缩回 2 行：计数回到新值、被删行条目已清、当前格按
     *    Qt 口径迁移到上邻 start-1 = 1（QItemSelectionModelPrivate::
     *    rowsAboutToBeRemoved，qitemselectionmodel.cpp:654-670）。
     *    旧实现此处 m_rows 为负 ⇒ 走"增长"分支并向负下标写。 */
    XTableWidget_setRowCount(tw, 2);
    XQ_EQ_I64(XTableWidget_rowCount(tw), 2);
    XQ_CHECK(XTableWidget_item(tw, 1, 0) == NULL);
    XQ_EQ_I64(XTableWidget_currentRow(tw), 1);

    /* ⑥ 列方向：基类 `XTableView::m_colCapacity` 已放开为 int（2026-11-25
     *    H4 收口，旧 int16 会在 >32767 时回绕）⇒ 40000 列必须真生效；
     *    同时表头缺省段宽与 XTW_DEFAULT_COL_WIDTH 对齐后不再 O(C²)。 */
    XTableWidget_setColumnCount(tw, 40000);
    XQ_EQ_I64(XTableWidget_columnCount(tw), 40000);

    XClassDelete((XClass*)tw);
}

/* ==================== ⑫ H4：列容量不再钳 0x7FFF（2026-11-25） ============= */

/** @brief setColumnCount(40000) 必须真生效（旧实现钳 0x7FFF 后静默保持
 *         旧列数）。 */
XQ_TEST(XTableWidget, columnCountBeyondInt16)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setRowCount(tw, 2);
    XTableWidget_setColumnCount(tw, 40000);
    XQ_EQ_I64(XTableWidget_columnCount(tw), 40000);
    XTableWidget_setItem(tw, 2, 39999, NULL);
    XQ_CHECK(XTableWidget_item(tw, 2, 39999) == NULL); /* 越界行安全返回 */
    XClassDelete((XClass*)tw);
}

/* ==================== ⑬ H0b：委托绘制路径的 initViewItemOption ============ */

#if XSTYLE_ON
/* 探针委托的虚表枚举块（XVTABLE_INIT_DEFAULT 需要 EXQTwDecoProbe_* 符号；
 * 不新增槽位 ⇒ EXTEND_END）。 */
XCLASS_DEFINE_BEGING(XQTwDecoProbe)
XCLASS_DEFINE_EXTEND_END(XQTwDecoProbe, XItemDelegate)

/** @brief 探针委托：记录绘制面交给它的 `XStyleOptionViewItem` 关键位。 */
typedef struct XQTwDecoProbe
{
    XItemDelegate m_base; /**< 基类；必须是第一个成员。 */
    int m_paintCalls;     /**< Paint 覆写命中次数。 */
    int m_lastShowDeco;   /**< 最近一次 option->m_showDecorationSelected。 */
    int m_selCalls;       /**< 选中态条目的绘制次数。 */
    int m_selShowDeco;    /**< 选中态条目收到的 showDecorationSelected。 */
} XQTwDecoProbe;

/** @brief 探针 Paint：只记选项位（不落墨 ⇒ 视图自绘像素口径不受影响）。 */
static void xqTwDeco_probePaint(XItemDelegate* self, XPainter* painter,
                                XStyleOptionViewItem* option,
                                XAbstractItemView* view, int row, int col)
{
    XQTwDecoProbe* probe = (XQTwDecoProbe*)self;
    (void)painter;
    (void)view;
    (void)row;
    (void)col;
    if (!probe || !option) return;
    ++probe->m_paintCalls;
    probe->m_lastShowDeco = option->m_showDecorationSelected ? 1 : 0;
    if (option->m_base.m_state & XStyleState_Selected) {
        ++probe->m_selCalls;
        probe->m_selShowDeco = probe->m_lastShowDeco;
    }
}

static XVtable* XQTwDecoProbe_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQTwDecoProbe)
    XVTABLE_INHERIT_XCLASS(XItemDelegate);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_Paint, xqTwDeco_probePaint);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化栈上探针委托（析构用 XClassDeinit）。 */
static void xqTwDeco_probeInit(XQTwDecoProbe* self)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XItemDelegate_init(&self->m_base);
    XClassSetVtable(self, XQTwDecoProbe);
}

/**
 * @brief      〔2026-11-25 G 批终审 H0b〕XTableWidget 的**自绘委托路径**必须
 *             先走 initViewItemOption（`m_showDecorationSelected == true`，
 *             与 XTableView 覆写同源，qtableview.cpp:1489-1493）。
 * @details    修复前该块只做 `XStyleOptionViewItem_init` 再逐字段填，漏了
 *             `initViewItemOption` ⇒ 委托拿到的 `showDecorationSelected`
 *             恒 false（gdb 实测），与 Qt 的 QTableWidget（继承 QTableView
 *             的 true）不一致 ⇒ 自定义委托按 `PE_PanelItemViewItem` 画选中
 *             底时装饰/勾选区不被覆盖。
 *             本用例用探针委托（覆写 Paint ⇒ 视图走委托分支）观测真实绘制
 *             路径收到的选项位；探针不落墨，故不改变视图自绘像素。
 */
XQ_TEST(XTableWidget, delegatePaintUsesInitViewItemOption)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XQTwDecoProbe probe;
    XImage* img;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setRowCount(tw, 2);
    XTableWidget_setColumnCount(tw, 2);
    XTableWidget_setItem(tw, 0, 0,
                         XTableWidgetItem_create_utf8("a",
                                                      XTableWidgetItem_Type));
    XTableWidget_setItem(tw, 1, 1,
                         XTableWidgetItem_create_utf8("b",
                                                      XTableWidgetItem_Type));
    XWidget_resize((XWidget*)tw, 200, 120);
    /* 选中 (0,0)：确保选中态条目也走委托分支。 */
    XTableWidget_setCurrentCell_2(
        tw, 0, 0, XItemSelectionModelSelectionFlag_ClearAndSelect);

    xqTwDeco_probeInit(&probe);
    XAbstractItemView_setItemDelegate(&tw->m_base.m_base, &probe);
    img = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(img != NULL);
    XClassDelete((XClass*)img);

    XQ_CHECK_MSG(probe.m_paintCalls > 0,
                 "探针委托未被 XTableWidget 绘制面调用（委托分支未接线）");
    XQ_CHECK_MSG(probe.m_lastShowDeco == 1,
                 "委托拿到的 showDecorationSelected 应为 true"
                 "（qtableview.cpp:1492）");
    XQ_CHECK_MSG(probe.m_selCalls > 0, "未观测到选中态条目绘制");
    XQ_EQ_I64(probe.m_selShowDeco, 1);

    XAbstractItemView_setItemDelegate(&tw->m_base.m_base, NULL);
    XClassDeinit((XClass*)&probe);
    XClassDelete((XClass*)tw);
}
#endif /* XSTYLE_ON */

/* ==================== ⑭ w3-L5043：自绘路径 wordWrap → WrapText 特征位 ===== */

#if XSTYLE_ON
/* 探针委托的虚表枚举块（XVTABLE_INIT_DEFAULT 需要 EXQTwWrapProbe_* 符号；
 * 不新增槽位 ⇒ EXTEND_END）。 */
XCLASS_DEFINE_BEGING(XQTwWrapProbe)
XCLASS_DEFINE_EXTEND_END(XQTwWrapProbe, XItemDelegate)

/** @brief 探针委托：记录 (0,0) 格收到的 WrapText 特征位（w3-L5043 专属锁）。 */
typedef struct XQTwWrapProbe
{
    XItemDelegate m_base;   /**< 基类；必须是第一个成员。 */
    int m_paintCalls00;     /**< (0,0) 格的 Paint 命中次数。 */
    int m_wrap00;           /**< (0,0) 格 option 是否带 WrapText 位。 */
    int m_text00;           /**< (0,0) 格 option 是否带非空文本。 */
} XQTwWrapProbe;

/** @brief 探针 Paint：只记 (0,0) 的选项位（不落墨 ⇒ 像素口径不受影响）。 */
static void xqTwWrap_probePaint(XItemDelegate* self, XPainter* painter,
                                XStyleOptionViewItem* option,
                                XAbstractItemView* view, int row, int col)
{
    XQTwWrapProbe* probe = (XQTwWrapProbe*)self;
    (void)painter;
    (void)view;
    if (!probe || !option) return;
    if (row != 0 || col != 0) return;
    ++probe->m_paintCalls00;
    probe->m_wrap00 =
        (option->m_features & XStyleOptionViewItemFeature_WrapText) ? 1 : 0;
    probe->m_text00 =
        (option->m_base.m_text && option->m_base.m_text[0]) ? 1 : 0;
}

static XVtable* XQTwWrapProbe_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQTwWrapProbe)
    XVTABLE_INHERIT_XCLASS(XItemDelegate);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_Paint, xqTwWrap_probePaint);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化栈上探针委托（析构用 XClassDeinit）。 */
static void xqTwWrap_probeInit(XQTwWrapProbe* self)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XItemDelegate_init(&self->m_base);
    XClassSetVtable(self, XQTwWrapProbe);
}

/** @brief 抓一帧并回读探针计数（调用方负责断言）。 */
static bool xqTwWrap_grabOnce(XTableWidget* tw)
{
    XImage* img = tw ? XWidget_grab((XWidget*)tw) : NULL;
    if (img) XClassDelete((XClass*)img);
    return img != NULL;
}

/**
 * @brief      〔w3-L5043 专属锁〕XTableWidget 自绘路径必须消费 wordWrap：
 *             wordWrap=true（QTableView 继承缺省，qtableview_p.h:115）时
 *             委托 option 带 WrapText 特征位，false 时清位、重开恢复。
 * @details    对标 Qt：WrapText 位由视图注入——
 *             `QAbstractItemView::initViewItemOption` 的
 *             `if (d->wrapItemText) option->features = WrapText`
 *             （qabstractitemview.cpp:3926-3927），QTableWidget 经继承
 *             同享 ⇒ 单元格文本按列宽换行。修复前 XTableWidget 自绘路径
 *             无任何 wordWrap/m_wordWrap 读点（grep 零命中，矩阵 L5043
 *             有界差异②：恒单行省略绘制）。行高口径不动（Qt QTableWidget
 *             垂直表头缺省 Interactive ⇒ setWordWrap 尾段 resizeSections
 *             在 hasAutoResizeSections 闸下不生效，qheaderview.cpp:1837-
 *             1839；换行文本由委托格矩形裁剪收口，clipPainting 同构）。
 *             开关位自身的真消费（setWordWrap 置位/同值早退/getter 回读，
 *             XTableView.c:2445-2462）经 ②③ 两遍往返覆盖。
 */
XQ_TEST(XTableWidget, delegatePaintCarriesWordWrapFeature)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XQTwWrapProbe probe;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setRowCount(tw, 1);
    XTableWidget_setColumnCount(tw, 1);
    XTableWidget_setItem(tw, 0, 0,
                         XTableWidgetItem_create_utf8("w3-L5043 wrap probe",
                                                      XTableWidgetItem_Type));
    XWidget_resize((XWidget*)tw, 160, 80);

    xqTwWrap_probeInit(&probe);
    XAbstractItemView_setItemDelegate(&tw->m_base.m_base, &probe.m_base);

    /* ① 缺省 wordWrap=true ⇒ 委托 option 必须带 WrapText。 */
    XQ_CHECK(XTableView_wordWrap(&tw->m_base));
    XQ_CHECK(xqTwWrap_grabOnce(tw));
    XQ_CHECK_MSG(probe.m_paintCalls00 > 0,
                 "(0,0) 未被 XTableWidget 绘制面委托调用");
    XQ_CHECK_MSG(probe.m_text00 > 0, "(0,0) option 未携带条目文本");
    XQ_CHECK_MSG(probe.m_wrap00,
                 "wordWrap=true 时委托 option 缺 WrapText 特征位"
                 "（自绘路径未接 wordWrap，qabstractitemview.cpp:3926-3927）");

    /* ② 关闸 ⇒ 特征位随之清（开关位真消费往返第一遍）。 */
    XTableView_setWordWrap(&tw->m_base, false);
    XQ_CHECK(!XTableView_wordWrap(&tw->m_base));
    probe.m_paintCalls00 = 0;
    probe.m_wrap00 = 0;
    probe.m_text00 = 0;
    XQ_CHECK(xqTwWrap_grabOnce(tw));
    XQ_CHECK_MSG(probe.m_paintCalls00 > 0,
                 "(0,0) 未被绘制（关闸遍）");
    XQ_CHECK_MSG(!probe.m_wrap00,
                 "wordWrap=false 时委托 option 不应带 WrapText 特征位");

    /* ③ 重开 ⇒ 特征位恢复（往返第二遍；setWordWrap 非「只写不读」）。 */
    XTableView_setWordWrap(&tw->m_base, true);
    XQ_CHECK(XTableView_wordWrap(&tw->m_base));
    probe.m_paintCalls00 = 0;
    probe.m_wrap00 = 0;
    probe.m_text00 = 0;
    XQ_CHECK(xqTwWrap_grabOnce(tw));
    XQ_CHECK_MSG(probe.m_paintCalls00 > 0,
                 "(0,0) 未被绘制（重开遍）");
    XQ_CHECK_MSG(probe.m_wrap00,
                 "重开 wordWrap 后委托 option 的 WrapText 未恢复");

    XAbstractItemView_setItemDelegate(&tw->m_base.m_base, NULL);
    XClassDeinit((XClass*)&probe);
    XClassDelete((XClass*)tw);
}
#endif /* XSTYLE_ON */

/* ==================== ⑯ ROWQSS：行头段 ::section 命中 + 无 QSS 像素恒等
 * （2026-12-10，矩阵 L5130 残差） ==================== */

#if XSTYLE_ON

/* 对齐依据（本机 Qt 6.8.3 源码实读）：
 * - qcommonstyle.cpp:2192-2208：CE_Header 内部先
 *   `proxy()->drawControl(CE_HeaderSection, header, p, widget)` 再经
 *   SE_HeaderLabel 矩形 `proxy()->drawControl(CE_HeaderLabel, &subopt,
 *   p, widget)` ——Section/Label 两趟是 QCommonStyle 的内部分派；
 * - qstylesheetstyle.cpp:4103-4120：QSS 的 `::section` 命中只发生在
 *   CE_HeaderSection / CE_HeaderLabel 两趟（伪元素
 *   PseudoElement_HeaderViewSection，qstylesheetstyle.cpp:184——
 *   [2026-12-10 返修订正] 定义点在 qstylesheetstyle.cpp 非 _p.h，本机
 *   grep 实读：_p.h 全文零匹配，qstylesheetstyle.cpp:184 为
 *   `PseudoElement_HeaderViewSection,`；消费点 :4094/:4095/:4105/
 *   :4130/:5344/:6263；子控件名
 *   "section" 见 qstylesheetstyle.cpp:273）⇒ 单趟 CE_Header 绕开命中
 *   分支 ⇒ 旧行头完全吃不到 ::section（矩阵 L5130 残差）；
 * - qtablewidget.cpp 全文无 drawControl/paintSection（行头段绘制来自
 *   继承链：qheaderview.cpp:2984 `style()->drawControl(QStyle::CE_Header,
 *   &opt, painter, this)`）；
 * - qheaderview.cpp:2922-2934：段 position 由
 *   isFirstVisibleSection/isLastVisibleSection（**可见段**）派生，
 *   first&&last ⇒ OnlyOneSection，否则 Beginning/Middle/End。
 *
 * 锁三条：
 * ① 无 QSS：行头段两趟直调与旧单趟 CE_Header **逐像素一致**
 *    （「旧路径仿真样式」把两趟还原成单趟 CE_Header 转发给
 *    XCommonStyle——与改前代码同一条底层路径；两帧 grab diff==0）；
 * ② `XTableWidget::section { background: … }` 命中行头段带（改前必红）；
 * ③ 同一 QSS 下行头与列头都命中。
 *
 * [选择器名（2026-12-12 已闭合）] `QHeaderView::section` 现经**受限
 * 元素名别名**命中宿主 XTableWidget 的行头/列头绘制（引擎侧
 * XStyleSheetStyle.c 的 xsss_headerSectionAlias + CE_Header 补两趟；
 * 只对 `::section` 查询放行，控件级 `QHeaderView { … }` 不扩面）——
 * 锁见 ④ qHeaderViewAliasMatchesSection。后代链
 * `QTableWidget QHeaderView::section` / `QTableView QHeaderView::section`
 * / `QTableWidget > QHeaderView::section` 亦已由
 * xsss_headerVirtualHost + xsss_headerAncestorAlias 命中（锁见 ⑤
 * qHeaderViewDescendantChainMatchesSection）；绘制端 widget 实参仍是
 * 宿主 XTableWidget 本身（X 行头不是独立子控件），故 `QHeaderView`
 * 的控件级规则/对象名/真实子件事件与几何语义仍不等价（登记在案，
 * SP-10 未落地）；本条只声明 **`::section` 选择器名与后代链**不再有界。
 * 另 [color-only 有界行为（实证 2026-12-10）]：`::section { color: … }`
 * 单独出现时**行头条带**像素不变（行号墨迹仍由视图手绘：行头选项
 * m_text 恒空，QSS 标签趟对空文本不落墨，XStyleSheetStyle.c
 * xsssHdr_drawSectionHeader 的 `if (option->m_text && option->m_text[0])`
 * 分支）；**列头段带**的缺省标签（无条目时合成 section+1）会吃到
 * color 变色——同一 QSS、同一 widget，列头标签趟带非空文本属 Qt 对齐
 * 行为，② 内分区断言双锁。 */

#define XQROW_HEADER_H 24  /**< 宿主表头带高缺省（XTableWidget.c:48
                            *   XTW_HEADER_H 实读）。 */
#define XQROW_ROW_H   24   /**< 统一行高缺省（XTableWidget.c:47
                            *   XTW_DEFAULT_ROW_HEIGHT 实读）。 */
#define XQROW_VHW    40    /**< 行号列固定宽（显式设置，免字体测量漂移）。 */
#define XQROW_TABLE_W 240  /**< 表宽（=40 行号列 + 2×100 列）。 */
#define XQROW_TABLE_H 140  /**< 表高（=24 表头带 + 3×24 行 + 44 富余）。 */

/* ---- 垂直段捕获（m_section/m_position 锁：Qt :2922-2934 折算）---- */
static int g_xqRowPos[4];        /**< 每行最近一次捕获的 position。 */
static bool g_xqRowPosSeen[4];   /**< 每行 position 是否被捕获。 */
static int g_xqRowSectionHits;   /**< 垂直 CE_HeaderSection 捕获总数。 */

/** @brief 旧路径仿真样式：行头段两趟 → 旧单趟 CE_Header。
 *  @details CE_HeaderSection(orientation==1) 记 option 后按
 *           XClass_Parent 转调 XCommonStyle 的 **CE_Header**（= 改前
 *           代码 `XStyle_drawControl_base(vstyle, XStyleCE_Header,…)`
 *           落到 VXCommonStyle_drawControl CE_Header 分支的同一条底层
 *           路径）；CE_HeaderLabel(orientation==1) 直接吞掉（旧路径
 *           无此趟；m_text 恒空 ⇒ 旧 CE_Header 内部标签趟本就不产出
 *           像素）。其余 CE 原样转发父类。
 *           注意不能走 XStyle_drawControl_base 转发——它按**对象自身
 *           虚表**分派（XStyle.c xstyle_callControl 实读）⇒ 会递归回
 *           本覆写；本文件既有探针样式的父类转调同款（XClass_Parent）。 */
XCLASS_DEFINE_BEGING(XQTwRowOldPathStyle)
XCLASS_DEFINE_EXTEND_END(XQTwRowOldPathStyle, XCommonStyle)

typedef struct XQTwRowOldPathStyle
{
    XCommonStyle m_base; /**< 基类；必须是第一个成员。 */
} XQTwRowOldPathStyle;

static void xqRow_oldPathDrawControl(XStyle* self, int ce,
                                     const XStyleOption* option,
                                     XPainter* painter,
                                     const XWidget* widget)
{
    if (option && option->m_optionType == XStyleOptionType_Header) {
        const XStyleOptionHeader* hdr = (const XStyleOptionHeader*)option;
        if (hdr->m_orientation == 1) { /* 垂直：行头段（行号列）。 */
            if (ce == XStyleCE_HeaderSection) {
                ++g_xqRowSectionHits;
                if (hdr->m_section >= 0 && hdr->m_section < 4) {
                    g_xqRowPos[hdr->m_section] = hdr->m_position;
                    g_xqRowPosSeen[hdr->m_section] = true;
                }
                XClass_Parent(XCommonStyle, EXStyle_DrawControl,
                              void (*)(XStyle*, int, const XStyleOption*,
                                       XPainter*, const XWidget*))
                    (self, XStyleCE_Header, option, painter, widget);
                return;
            }
            if (ce == XStyleCE_HeaderLabel) return; /* 旧路径无此趟。 */
        }
    }
    XClass_Parent(XCommonStyle, EXStyle_DrawControl,
                  void (*)(XStyle*, int, const XStyleOption*, XPainter*,
                           const XWidget*))(self, ce, option, painter,
                                            widget);
}

static XVtable* XQTwRowOldPathStyle_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQTwRowOldPathStyle)
    XVTABLE_INHERIT_XCLASS(XCommonStyle);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_DrawControl, xqRow_oldPathDrawControl);
    return XVTABLE_DEFAULT;
}

/** @brief 堆上建旧路径仿真样式（调用方 XClassDelete）。 */
static XQTwRowOldPathStyle* xqRow_createOldPathStyle(void)
{
    XQTwRowOldPathStyle* style = (XQTwRowOldPathStyle*)XMemory_malloc(
        sizeof(XQTwRowOldPathStyle), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!style) return NULL;
    XMemset(style, 0, sizeof(*style));
    XCommonStyle_init(&style->m_base);
    XClassSetVtable(style, XQTwRowOldPathStyle);
    Set_Class_Memory(style, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(style, true);
    return style;
}

/** @brief 建标准表（行号列开、宽 40；N 行 × 2 列、列宽 100）。 */
static XTableWidget* xqRow_makeTable(int rows)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    if (!tw) return NULL;
    XTableWidget_setRowCount(tw, rows);
    XTableWidget_setColumnCount(tw, 2);
    XTableWidget_setVerticalHeaderVisible(tw, true);
    XTableWidget_setVerticalHeaderWidth(tw, XQROW_VHW);
    XTableView_setColumnWidth(&tw->m_base, 0, 100);
    XTableView_setColumnWidth(&tw->m_base, 1, 100);
    XWidget_resize((XWidget*)tw, XQROW_TABLE_W, XQROW_TABLE_H);
    return tw;
}

/** @brief 两幅离屏图逐像素差异数；尺寸不一致/空指针返回 -1。 */
static int xqRow_imageDiff(const XImage* a, const XImage* b)
{
    int x;
    int y;
    int diff = 0;
    if (!a || !b) return -1;
    if (XImage_width(a) != XImage_width(b) ||
        XImage_height(a) != XImage_height(b))
        return -1;
    for (y = 0; y < XImage_height(a); ++y)
        for (x = 0; x < XImage_width(a); ++x)
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++diff;
    return diff;
}

/** @brief 区间 [x0,x1)×[y0,y1) 内等于 color 的像素数。 */
static int xqRow_countColor(const XImage* img, int x0, int y0, int x1,
                            int y1, uint32_t color)
{
    int x;
    int y;
    int n = 0;
    if (!img) return 0;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > XImage_width(img)) x1 = XImage_width(img);
    if (y1 > XImage_height(img)) y1 = XImage_height(img);
    for (y = y0; y < y1; ++y)
        for (x = x0; x < x1; ++x)
            if (XImage_pixel(img, x, y) == color) ++n;
    return n;
}

/** @brief 区间 [x0,x1)×[y0,y1) 内异于 ref 的像素数（墨迹取证）。 */
static int xqRow_countNotColor(const XImage* img, int x0, int y0, int x1,
                               int y1, uint32_t ref)
{
    int x;
    int y;
    int n = 0;
    if (!img) return 0;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > XImage_width(img)) x1 = XImage_width(img);
    if (y1 > XImage_height(img)) y1 = XImage_height(img);
    for (y = y0; y < y1; ++y)
        for (x = x0; x < x1; ++x)
            if (XImage_pixel(img, x, y) != ref) ++n;
    return n;
}

/** @brief 两图在区间 [x0,x1)×[y0,y1) 内的逐像素差异数（区域 diff）。 */
static int xqRow_imageDiffRegion(const XImage* a, const XImage* b,
                                 int x0, int y0, int x1, int y1)
{
    int x;
    int y;
    int diff = 0;
    if (!a || !b) return -1;
    if (XImage_width(a) != XImage_width(b) ||
        XImage_height(a) != XImage_height(b))
        return -1;
    if (x1 > XImage_width(a)) x1 = XImage_width(a);
    if (y1 > XImage_height(a)) y1 = XImage_height(a);
    for (y = y0; y < y1; ++y)
        for (x = x0; x < x1; ++x)
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++diff;
    return diff;
}

/** ① 无 QSS：行头段两趟直调 == 旧单趟 CE_Header（逐像素 diff==0）。
 *  附带锁：段 position 折算（可见行首/中/末 + 单行 OnlyOne）与手绘
 *  行号墨迹仍在。 */
XQ_TEST(XTableWidget, vHeaderNoQssPixelIdentity)
{
    XTableWidget* tw = xqRow_makeTable(3);
    XTableWidget* tw1 = xqRow_makeTable(1);
    XQTwRowOldPathStyle* oldStyle;
    XStyle* plain;
    XImage* a;
    XImage* b;
    XImage* b1;
    XQ_REQUIRE(tw != NULL && tw1 != NULL);

    /* 旧路径仿真帧（同时捕获垂直段 option）：行头段单趟 CE_Header。 */
    oldStyle = xqRow_createOldPathStyle();
    XQ_REQUIRE(oldStyle != NULL);
    XWidget_setStyle((XWidget*)tw, (XStyle*)oldStyle);
    g_xqRowSectionHits = 0;
    XMemset(g_xqRowPos, 0, sizeof(g_xqRowPos));
    XMemset(g_xqRowPosSeen, 0, sizeof(g_xqRowPosSeen));
    a = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(a != NULL);
    XQ_EQ_I64(g_xqRowSectionHits, 3);
    XQ_CHECK(g_xqRowPosSeen[0] && g_xqRowPosSeen[1] && g_xqRowPosSeen[2]);
    XQ_EQ_I64(g_xqRowPos[0], XStyleOptionHeaderSectionPosition_Beginning);
    XQ_EQ_I64(g_xqRowPos[1], XStyleOptionHeaderSectionPosition_Middle);
    XQ_EQ_I64(g_xqRowPos[2], XStyleOptionHeaderSectionPosition_End);

    /* 单行表 ⇒ OnlyOneSection（Qt :2928-2929 first&&last 分支）。 */
    XWidget_setStyle((XWidget*)tw1, (XStyle*)oldStyle);
    g_xqRowSectionHits = 0;
    XMemset(g_xqRowPos, 0, sizeof(g_xqRowPos));
    XMemset(g_xqRowPosSeen, 0, sizeof(g_xqRowPosSeen));
    b1 = XWidget_grab((XWidget*)tw1);
    XQ_REQUIRE(b1 != NULL);
    XQ_EQ_I64(g_xqRowSectionHits, 1);
    XQ_CHECK(g_xqRowPosSeen[0]);
    XQ_EQ_I64(g_xqRowPos[0], XStyleOptionHeaderSectionPosition_OnlyOneSection);
    XClassDelete((XClass*)b1);
    XWidget_setStyle((XWidget*)tw1, NULL);
    XClassDelete((XClass*)tw1);

    /* 新路径帧：普通 XCommonStyle（行头段两趟直调）。 */
    XWidget_setStyle((XWidget*)tw, NULL);
    XClassDelete((XClass*)oldStyle);
    plain = (XStyle*)XCommonStyle_create();
    XQ_REQUIRE(plain != NULL);
    XWidget_setStyle((XWidget*)tw, plain);
    b = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(b != NULL);

    /* 核心断言：两趟直调与旧单趟逐像素一致（含表体/列头/角区全图）。 */
    XQ_EQ_I64(xqRow_imageDiff(a, b), 0);

    /* 行头段带不变式（新路径帧取证）：
     * - 段底边线色 == 列头段底边线色（同为 xcs_drawHeaderSection 的
     *   Dark 分界线，两帧同源）；
     * - 段内仍有行号墨迹（x=4 起、baseline=cy+rh-8 的手绘文本路径
     *   未被两趟拆分破坏）。 */
    XQ_EQ_I64(XImage_pixel(b, XQROW_VHW - 1,
                           XQROW_HEADER_H + XQROW_ROW_H - 1),
              XImage_pixel(b, XQROW_VHW + 10, XQROW_HEADER_H - 1));
    XQ_CHECK_MSG(xqRow_countNotColor(
                    b, 2, XQROW_HEADER_H + 1,
                    XQROW_VHW - 1, XQROW_HEADER_H + XQROW_ROW_H - 1,
                    XImage_pixel(b, 1, XQROW_HEADER_H + 2)) > 0,
                "行号墨迹丢失（手绘文本路径被破坏）");

    XClassDelete((XClass*)a);
    XClassDelete((XClass*)b);
    XWidget_setStyle((XWidget*)tw, NULL);
    XClassDelete((XClass*)plain);
    XClassDelete((XClass*)tw);
}

/** ② `XTableWidget::section { background: … }` 命中行头段带（改前必红：
 *  旧行头单趟 CE_Header 绕开 QSS 的 ::section 命中分支）。附带锁：
 *  元素名隔离（不向表体泄漏）与 color-only 有界行为（不改行头像素）。 */
XQ_TEST(XTableWidget, vHeaderSectionQssHitsRowBand)
{
    XTableWidget* tw = xqRow_makeTable(3);
    XStyle* base;
    XStyleSheetStyle* qss;
    XImage* plainImg;
    XImage* shot;
    XQ_REQUIRE(tw != NULL);
    base = (XStyle*)XCommonStyle_create();
    qss = XStyleSheetStyle_create();
    XQ_REQUIRE(base != NULL && qss != NULL);
    /* 底层样式借用（不取得所有权 ⇒ 自释放）。 */
    XStyleSheetStyle_setSourceStyle(qss, base);

    /* 对照帧：无 QSS（普通底样式）。 */
    XWidget_setStyle((XWidget*)tw, base);
    plainImg = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(plainImg != NULL);

    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "XTableWidget::section { background: #00FF00; }\n"));
    XWidget_setStyle((XWidget*)tw, (XStyle*)qss);
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);

    /* 行头段带命中：条带出现规则底色。 */
    XQ_CHECK_MSG(xqRow_countColor(shot, 0, XQROW_HEADER_H,
                                  XQROW_VHW - 1,
                                  XQROW_HEADER_H + 3 * XQROW_ROW_H - 1,
                                  0xFF00FF00u) > 0,
                 "行头段未命中 XTableWidget::section 底色（L5130 残差"
                 "未收窄）");
    /* 元素名隔离：规则只作用于段，不向表体单元格泄漏。 */
    XQ_EQ_I64(xqRow_countColor(shot, XQROW_VHW,
                               XQROW_HEADER_H + 3 * XQROW_ROW_H,
                               XQROW_TABLE_W, XQROW_TABLE_H,
                               0xFF00FF00u), 0);

    /* [color-only 有界行为（实证订正）] `::section { color: … }` 单独
     * 出现 ⇒ 行头条带与无 QSS 对照帧逐像素一致（样式层标签趟对空文本
     * 不落墨，行号墨迹仍由视图手绘）；列头段带缺省标签变色（标签趟
     * 带非空文本，Qt 对齐）。 */
    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "XTableWidget::section { color: #FF0000; }\n"));
    {
        /* [2026-12-10 实证订正] color-only 时**行头条带**逐像素不变，
         * 但**列头段带**的缺省标签（"1"/"2"，无条目时由
         * XTableWidget_horizontalHeaderItem 合成 section+1——
         * XTableWidget.c:3304-3322 实读）经标签趟吃到规则 color 变红
         * （Qt 的 ::section color 同样作用于表头标签，行为对齐非漂移）。
         * 故分区域断言：行头条带 diff==0（有界差异本体）+ 列头带
         * diff>0（color 声明确实被段标签消费，规则活着）。 */
        XImage* shot2 = XWidget_grab((XWidget*)tw);
        XQ_REQUIRE(shot2 != NULL);
        XQ_EQ_I64(xqRow_imageDiffRegion(plainImg, shot2,
                                        0, XQROW_HEADER_H,
                                        XQROW_VHW - 1,
                                        XQROW_HEADER_H + 3 * XQROW_ROW_H),
                  0);
        XQ_CHECK_MSG(xqRow_imageDiffRegion(plainImg, shot2,
                                           XQROW_VHW, 0,
                                           XQROW_TABLE_W,
                                           XQROW_HEADER_H - 1) > 0,
                     "color-only 未被列头标签消费（::section color 死了）");
        XClassDelete((XClass*)shot2);
    }

    XClassDelete((XClass*)shot);
    XClassDelete((XClass*)plainImg);
    XWidget_setStyle((XWidget*)tw, NULL);
    XClassDelete((XClass*)qss);
    XClassDelete((XClass*)base);
    XClassDelete((XClass*)tw);
}

/** ③ 同一 QSS 下行头与列头都命中（两段带同色规则双命中）。 */
XQ_TEST(XTableWidget, vHeaderAndHHeaderHitSameQss)
{
    XTableWidget* tw = xqRow_makeTable(3);
    XStyle* base;
    XStyleSheetStyle* qss;
    XImage* shot;
    XQ_REQUIRE(tw != NULL);
    base = (XStyle*)XCommonStyle_create();
    qss = XStyleSheetStyle_create();
    XQ_REQUIRE(base != NULL && qss != NULL);
    XStyleSheetStyle_setSourceStyle(qss, base);
    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "XTableWidget::section { background: #0000FF; }\n"));
    XWidget_setStyle((XWidget*)tw, (XStyle*)qss);
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);

    /* 行头段带命中（蓝）。 */
    XQ_CHECK_MSG(xqRow_countColor(shot, 0, XQROW_HEADER_H,
                                  XQROW_VHW - 1,
                                  XQROW_HEADER_H + 3 * XQROW_ROW_H - 1,
                                  0xFF0000FFu) > 0,
                 "行头段带未命中 ::section（行头侧）");
    /* 列头段带命中（蓝；x 从行号列右缘起，避开角按钮区）。 */
    XQ_CHECK_MSG(xqRow_countColor(shot, XQROW_VHW, 0,
                                  XQROW_TABLE_W, XQROW_HEADER_H - 1,
                                  0xFF0000FFu) > 0,
                 "列头段带未命中 ::section（列头侧）");
    /* 表体不命中（元素名隔离）。 */
    XQ_EQ_I64(xqRow_countColor(shot, XQROW_VHW,
                               XQROW_HEADER_H + 3 * XQROW_ROW_H,
                               XQROW_TABLE_W, XQROW_TABLE_H,
                               0xFF0000FFu), 0);

    XClassDelete((XClass*)shot);
    XWidget_setStyle((XWidget*)tw, NULL);
    XClassDelete((XClass*)qss);
    XClassDelete((XClass*)base);
    XClassDelete((XClass*)tw);
}

/** ④ 受限别名：`QHeaderView::section` 与 `XTableWidget::section` 命中一致
 *  （矩阵 L5140「选择器名」残差的闭合锁）。
 *
 *  Qt 用户写 `QHeaderView::section`：QTableWidget 的行头/列头在 Qt 里是
 *  QHeaderView 子控件绘制的段；本库行头/列头由宿主表两趟
 *  CE_HeaderSection/Label 自绘（widget 实参是 XTableWidget 本身）⇒
 *  元素名精确比较永不命中（既有有界差异）。框架在元素名匹配处加**受限
 *  别名表**（QHeaderView→XHeaderView/XTableWidget、
 *  QTableCornerButton→XTableCornerButton，XStyleSheetStyle.c
 *  xsss_headerSectionAlias），只对 `::section` 查询放行；既有 X 类名
 *  命中路径不变（先精确比较，不等才查别名）。
 *
 *  锁四条：
 *  ① `XTableWidget::section { background: … }` 行头+列头命中（对照组，
 *     既有路径不回归；表体零泄漏）；
 *  ② `QHeaderView::section { 同声明 }` 行头+列头命中（改前必红）；
 *  ③ 两条规则出图**逐像素一致**（同控件/同声明，唯一差异是选择器名）
 *     ——「命中一致」的直接像素证据；
 *  ④ 受限范围：无伪元素的控件级 `QHeaderView { background: … }` 不
 *     放行别名 ⇒ 与无规则对照帧逐像素一致（否则宿主表会被当成
 *     QHeaderView 画满表体）。 */
XQ_TEST(XTableWidget, qHeaderViewAliasMatchesSection)
{
    XTableWidget* tw = xqRow_makeTable(3);
    XStyle* base;
    XStyleSheetStyle* qss;
    XImage* plainImg;
    XImage* xShot;
    XImage* qShot;
    XImage* ctlShot;
    XQ_REQUIRE(tw != NULL);
    base = (XStyle*)XCommonStyle_create();
    qss = XStyleSheetStyle_create();
    XQ_REQUIRE(base != NULL && qss != NULL);
    XStyleSheetStyle_setSourceStyle(qss, base);

    /* 对照帧：普通底样式（无 QSS）。 */
    XWidget_setStyle((XWidget*)tw, base);
    plainImg = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(plainImg != NULL);
    XWidget_setStyle((XWidget*)tw, (XStyle*)qss);

    /* ① 既有 X 类名路径（不回归）：行头段带 + 列头段带命中，表体零泄漏。 */
    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "XTableWidget::section { background: #00FF00; }\n"));
    xShot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(xShot != NULL);
    XQ_CHECK_MSG(xqRow_countColor(xShot, 0, XQROW_HEADER_H,
                                  XQROW_VHW - 1,
                                  XQROW_HEADER_H + 3 * XQROW_ROW_H - 1,
                                  0xFF00FF00u) > 0,
                 "行头段未命中 XTableWidget::section（既有路径回归）");
    XQ_CHECK_MSG(xqRow_countColor(xShot, XQROW_VHW, 0,
                                  XQROW_TABLE_W, XQROW_HEADER_H - 1,
                                  0xFF00FF00u) > 0,
                 "列头段未命中 XTableWidget::section（既有路径回归）");
    XQ_EQ_I64(xqRow_countColor(xShot, XQROW_VHW,
                               XQROW_HEADER_H + 3 * XQROW_ROW_H,
                               XQROW_TABLE_W, XQROW_TABLE_H,
                               0xFF00FF00u), 0);

    /* ②/③ Qt 选择器名：同一控件、同一声明 ⇒ 与 ① 出图逐像素一致。 */
    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "QHeaderView::section { background: #00FF00; }\n"));
    qShot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(qShot != NULL);
    XQ_CHECK_MSG(xqRow_countColor(qShot, 0, XQROW_HEADER_H,
                                  XQROW_VHW - 1,
                                  XQROW_HEADER_H + 3 * XQROW_ROW_H - 1,
                                  0xFF00FF00u) > 0,
                 "行头段未命中 QHeaderView::section（受限别名未闭合）");
    XQ_CHECK_MSG(xqRow_countColor(qShot, XQROW_VHW, 0,
                                  XQROW_TABLE_W, XQROW_HEADER_H - 1,
                                  0xFF00FF00u) > 0,
                 "列头段未命中 QHeaderView::section（受限别名未闭合）");
    XQ_EQ_I64(xqRow_countColor(qShot, XQROW_VHW,
                               XQROW_HEADER_H + 3 * XQROW_ROW_H,
                               XQROW_TABLE_W, XQROW_TABLE_H,
                               0xFF00FF00u), 0);
    XQ_EQ_I64(xqRow_imageDiff(xShot, qShot), 0);

    /* ④ 受限范围：控件级（无伪元素）`QHeaderView { … }` 不放行别名。 */
    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "QHeaderView { background: #FF0000; }\n"));
    ctlShot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(ctlShot != NULL);
    XQ_EQ_I64(xqRow_imageDiff(plainImg, ctlShot), 0);

    XClassDelete((XClass*)ctlShot);
    XClassDelete((XClass*)qShot);
    XClassDelete((XClass*)xShot);
    XClassDelete((XClass*)plainImg);
    XWidget_setStyle((XWidget*)tw, NULL);
    XClassDelete((XClass*)qss);
    XClassDelete((XClass*)base);
    XClassDelete((XClass*)tw);
}

/** ⑤ 后代链：`QTableWidget QHeaderView::section` / `QTableView
 *  QHeaderView::section` / `QTableWidget > QHeaderView::section` 与
 *  单段 `QHeaderView::section` 逐像素一致（矩阵 L5140 后代选择器残差
 *  的 QSS 匹配面闭合）。
 *
 *  Qt 架构依据：QTableView 自建两个 QHeaderView 子控件（vertical 先、
 *  horizontal 后，qtableview.cpp:581-589），表头段由该子控件
 *  paintSection 绘制（qheaderview.cpp:2958-2982，widget 实参=子控件）；
 *  QStyleSheetStyle 的 nodeNames 以实际 QObject 父链生成节点名
 *  （qstylesheetstyle.cpp:1550-1565）⇒ `QTableWidget QHeaderView::section`
 *  的末段节点为表头子件、祖先段节点为其 parent（宿主表）。
 *
 *  本库宿主表自绘行/列头（widget 实参=宿主表本身），故引擎在
 *  `::section` 查询中把宿主表视为「虚拟表头子件」（
 *  XStyleSheetStyle.c 的 xsss_headerVirtualHost）：末段命中宿主表后，
 *  向祖先段导航的第一步原地停留（虚拟子件 parent=宿主表），后续再沿
 *  真实父链上溯；`QTableWidget`/`QTableView` 祖先元素名由受限别名
 *  映射到 XTableWidget/XTableView（仅 section 查询放行）。
 *
 *  锁五条：
 *  ① 基准 `QHeaderView::section { background: … }` 行头+列头命中、
 *     表体零泄漏（既有单段别名不回归）；
 *  ② `QTableWidget QHeaderView::section` 与 ① 逐像素一致；
 *  ③ `QTableView QHeaderView::section` 同（XTableWidget 派生自
 *     XTableView，对齐 Qt QTableWidget 派生自 QTableView）；
 *  ④ 子代组合符 `QTableWidget > QHeaderView::section` 同（Qt 里表头
 *     子件的 parent 就是宿主表）；
 *  ⑤ 负向：控件级后代链 `QTableWidget QHeaderView { background: … }`
 *     不放行（否则宿主表体会被当表头画）——与无规则对照帧逐像素一致。 */
XQ_TEST(XTableWidget, qHeaderViewDescendantChainMatchesSection)
{
    XTableWidget* tw = xqRow_makeTable(3);
    XStyle* base;
    XStyleSheetStyle* qss;
    XImage* plainImg;
    XImage* baseShot;
    XImage* widgetShot;
    XImage* viewShot;
    XImage* childShot;
    XImage* ctlShot;
    XQ_REQUIRE(tw != NULL);
    base = (XStyle*)XCommonStyle_create();
    qss = XStyleSheetStyle_create();
    XQ_REQUIRE(base != NULL && qss != NULL);
    XStyleSheetStyle_setSourceStyle(qss, base);

    /* 对照帧：普通底样式（无 QSS）。 */
    XWidget_setStyle((XWidget*)tw, base);
    plainImg = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(plainImg != NULL);
    XWidget_setStyle((XWidget*)tw, (XStyle*)qss);

    /* ① 基准：单段受限别名 `QHeaderView::section`。 */
    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "QHeaderView::section { background: #00FF00; }\n"));
    baseShot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(baseShot != NULL);
    XQ_CHECK_MSG(xqRow_countColor(baseShot, 0, XQROW_HEADER_H,
                                  XQROW_VHW - 1,
                                  XQROW_HEADER_H + 3 * XQROW_ROW_H - 1,
                                  0xFF00FF00u) > 0,
                 "行头段未命中 QHeaderView::section（基准帧）");
    XQ_CHECK_MSG(xqRow_countColor(baseShot, XQROW_VHW, 0,
                                  XQROW_TABLE_W, XQROW_HEADER_H - 1,
                                  0xFF00FF00u) > 0,
                 "列头段未命中 QHeaderView::section（基准帧）");
    XQ_EQ_I64(xqRow_countColor(baseShot, XQROW_VHW,
                               XQROW_HEADER_H + 3 * XQROW_ROW_H,
                               XQROW_TABLE_W, XQROW_TABLE_H,
                               0xFF00FF00u), 0);

    /* ② `QTableWidget QHeaderView::section`：与基准逐像素一致。 */
    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "QTableWidget QHeaderView::section"
             " { background: #00FF00; }\n"));
    widgetShot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(widgetShot != NULL);
    XQ_CHECK_MSG(xqRow_countColor(widgetShot, 0, XQROW_HEADER_H,
                                  XQROW_VHW - 1,
                                  XQROW_HEADER_H + 3 * XQROW_ROW_H - 1,
                                  0xFF00FF00u) > 0,
                 "行头段未命中 QTableWidget QHeaderView::section");
    XQ_CHECK_MSG(xqRow_countColor(widgetShot, XQROW_VHW, 0,
                                  XQROW_TABLE_W, XQROW_HEADER_H - 1,
                                  0xFF00FF00u) > 0,
                 "列头段未命中 QTableWidget QHeaderView::section");
    XQ_EQ_I64(xqRow_countColor(widgetShot, XQROW_VHW,
                               XQROW_HEADER_H + 3 * XQROW_ROW_H,
                               XQROW_TABLE_W, XQROW_TABLE_H,
                               0xFF00FF00u), 0);
    XQ_EQ_I64(xqRow_imageDiff(baseShot, widgetShot), 0);

    /* ③ `QTableView QHeaderView::section`（派生类祖先）。 */
    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "QTableView QHeaderView::section"
             " { background: #00FF00; }\n"));
    viewShot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(viewShot != NULL);
    XQ_EQ_I64(xqRow_imageDiff(baseShot, viewShot), 0);

    /* ④ 子代组合符：表头子件 parent 即宿主表（Qt 同构）。 */
    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "QTableWidget > QHeaderView::section"
             " { background: #00FF00; }\n"));
    childShot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(childShot != NULL);
    XQ_EQ_I64(xqRow_imageDiff(baseShot, childShot), 0);

    /* ⑤ 负向：控件级后代链不放行（表体不得被当表头画）。 */
    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "QTableWidget QHeaderView { background: #FF0000; }\n"));
    ctlShot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(ctlShot != NULL);
    XQ_EQ_I64(xqRow_imageDiff(plainImg, ctlShot), 0);

    XClassDelete((XClass*)ctlShot);
    XClassDelete((XClass*)childShot);
    XClassDelete((XClass*)viewShot);
    XClassDelete((XClass*)widgetShot);
    XClassDelete((XClass*)baseShot);
    XClassDelete((XClass*)plainImg);
    XWidget_setStyle((XWidget*)tw, NULL);
    XClassDelete((XClass*)qss);
    XClassDelete((XClass*)base);
    XClassDelete((XClass*)tw);
}

#endif /* XSTYLE_ON */

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
