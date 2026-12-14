/**
 * @file       XListViewAlignTest.c
 * @brief      XListView × Qt 6.8 QListView 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtWidgets/qlistview.h
 *               （movement/flow/isWrapping/resizeMode/layoutMode/spacing/
 *               gridSize/viewMode/modelColumn/uniformItemSizes/batchSize/
 *               wordWrap/selectionRectVisible/itemAlignment 等属性）；
 *             - 本机 Qt 6.8.0 实测：① 缺省 spacing=0、batchSize=100、
 *               movement=Static、flow=TopToBottom、resizeMode=Fixed、
 *               layoutMode=SinglePass、viewMode=ListMode、gridSize=(-1,-1)、
 *               isWrapping=false、uniformItemSizes=false、
 *               isSelectionRectVisible=false、wordWrap=false、
 *               itemAlignment=0；② setModelColumn 在**空模型**与**列越界**
 *               时均被拒（空模型 columnCount=0 ⇒ 任何列都越界）；
 *               ③ setRowHidden 越界行无效；④ 构造即 SingleSelection。
 *
 *             覆盖：缺省矩阵、setModelColumn 的 Qt 拒绝口径、行隐藏与几何
 *             （visualRect/indexAt 同源）、viewMode 的 modeProperties 门控、
 *             gridSize/spacing、movement 联动 dragEnabled、indexesMoved
 *             信号、父子所有权；**B24（2026-11-20）**：moveCursor 虚槽
 *             覆写——1 列模型末项 Tab/首项 Backtab **停住不回绕**
 *             （qlistview.cpp:1140-1177 + Qt 6.8.0 offscreen 探针）、
 *             隐藏行跳过、空模型、XListWidget 继承同语义、与 XTableView
 *             （基类缺省回绕口径）的虚表分型对照。
 *             **[批式定时器 2026-11-26]**：Batched 布局的续跑定时器
 *             （Qt batchLayoutTimer，qlistview.cpp:817-826）——① 无任何
 *             外部布局触发（只靠 processEvents 驱动真定时器）也能把余下
 *             批次测完、跑完即注销；② **跑完那一趟必须安排重绘**
 *             （Qt `stop(); updateGeometries(); viewport()->update();`）：
 *             清脏区后只派发最后一趟 ⇒ 脏区=整视图（含视口中线左侧点，
 *             排除滚动条窄条），其后合成 PAINT 用绘制计数委托画到最后一趟
 *             才测到行高的行 8/9 且 option.rect==visualRect(9)。
 *             **[list-layout 2026-11-28]**：setFlow/setWrapping/setViewMode
 *             的段式布局引擎（doStaticLayout :2563-2687 / doDynamicLayout
 *             :3127-3260）——① LTR 流沿横向推进 + 水平滚动范围 + x 域
 *             命中 + MoveLeft/Right 行进退 + Tab 几何路径停住；② TTB 折行
 *             填满视口高折进右列（条目宽=段宽）、LTR 折行折进下行、隐藏行
 *             零占位重排；③ 间距 > 0 条目带内缩 + 缝隙/留白命中死区；
 *             ④ setViewMode 复位链补 Spacing/GridSize 两路；⑤ IconMode
 *             动态引擎网格居中 vs ListMode 静态引擎对照。
 * @note       C99；视图/模型全部释放，漏删即运行器判 `[LEAK]`。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XListView.h"
#include "XListWidget.h"  /* B24：继承 moveCursor 覆写的同语义用例。 */
#include "XTableView.h"   /* B24：基类缺省（回绕）口径对照用例。 */
#include "XAbstractItemView.h"
#include "XAbstractItemModel.h"
#include "XItemDelegate.h"   /* B25：探针委托（SizeHint 虚槽覆写）。 */
#include "XStyleOption.h"    /* B25：XStyleOptionViewItem（探针读文本）。 */
#include "XStyle.h"          /* [L4717] wrapHMargin：PM_FocusFrameHMargin 查询。 */
#include "XWidget.h"
#include "XWidget_Protected.h" /* XWidget_keyPressEvent_base（按键投递入口）。 */
#include "XScrollBar.h"        /* hiddenRowsShrinkScrollRange：读滚动条范围。 */
#include "XImage.h"            /* 同用例：grab 触发绘制（内含布局趟）。 */
#include "XPainter.h"          /* [L4717] 前缀推进宽实测（与绘制同字体链）。 */
#include "XEvent.h"            /* 橡皮筋选择：XMouseEvent 合成（按下/移动/松开）。 */
#include "XWindowEvent.h"      /* 批式跑完重绘：XPaintEvent（合成 PAINT 直派）。 */
#include "XItemSelectionModel.h" /* 橡皮筋选择：选区断言（isSelected）。 */
#include "XCoreApplication.h"  /* 批式续跑：processEvents 驱动真定时器。 */
#include "XEventLoop.h"
#include "XDateTime.h"         /* 自旋超时计时（XCalendarWidgetAlignTest 范式）。 */
#include "XStringUtils.h"      /* list-layout：XSnprintf（折行用例行文本）。 */

/* ==================== 信号探针 ==================== */

static int g_lvMovedHits;   /**< indexesMoved 命中次数。 */
static int g_lvMovedCount;  /**< indexesMoved 载荷行号个数。 */

/** @brief indexesMoved(rows,count) 槽。 */
static void xqLv_indexesMovedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_lvMovedHits;
    if (!args) return;
    XVarList_args_2(args, const int*, rows, int, count);
    (void)rows;
    g_lvMovedCount = count;
}

/* ==================== 用例 ==================== */

/** @brief 缺省值矩阵（Qt 6.8.0 实测逐项）。 */
XQ_TEST(XListView, defaults)
{
    XListView* lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    int w = -9;
    int h = -9;
    XQ_REQUIRE(lv != NULL);

    XQ_EQ_I64(XListView_spacing(lv), 0);
    XQ_EQ_I64(XListView_modelColumn(lv), 0);
    XQ_EQ_I64(XListView_rowHeight(lv), 24); /* 本库扩展：统一行高。 */
    XQ_EQ_I64(XListView_flow(lv), XListViewFlow_TopToBottom);
    XQ_EQ_I64(XListView_viewMode(lv), XListViewViewMode_ListMode);
    XQ_EQ_I64(XListView_resizeMode(lv), XListViewResizeMode_Fixed);
    XQ_EQ_I64(XListView_layoutMode(lv), XListViewLayoutMode_SinglePass);
    XQ_EQ_I64(XListView_movement(lv), XListViewMovement_Static);
    XQ_EQ_I64(XListView_batchSize(lv), 100);
    XQ_CHECK(!XListView_isWrapping(lv));
    XQ_CHECK(!XListView_uniformItemSizes(lv));
    XQ_CHECK(!XListView_isSelectionRectVisible(lv));
    XQ_CHECK(!XListView_wordWrap(lv));
    XQ_EQ_I64(XListView_itemAlignment(lv), 0);
    XListView_gridSize(lv, &w, &h);
    XQ_CHECK(w == -1 && h == -1); /* Qt QSize(-1,-1)=未启用。 */

    /* gap 148：值**原样存储**（Qt 6.8.0 实测 setGridSize(0,10)→(0,10)、
       (-5,-7)→(-5,-7)），不做正数归一；非正维在绘制/命中侧按未启用处理。 */
    XListView_setGridSize(lv, 0, 10);
    XListView_gridSize(lv, &w, &h);
    XQ_CHECK(w == 0 && h == 10);
    XListView_setGridSize(lv, -5, -7);
    XListView_gridSize(lv, &w, &h);
    XQ_CHECK(w == -5 && h == -7);
    /* 还原缺省（后续用例依赖“未启用网格”的槽位口径）。 */
    XListView_setGridSize(lv, -1, -1);

    /* 对标 Qt QListView 构造即 setSelectionMode(SingleSelection)
       （qlistview.cpp:149/162；基类缺省 ExtendedSelection）。 */
    XQ_EQ_I64(XAbstractItemView_selectionMode(&lv->m_base),
              XAbstractItemViewSelectionMode_SingleSelection);

    XClassDelete((XClass*)lv);
}

/** @brief setModelColumn 的 Qt 拒绝口径（空模型/列越界均不改值）。 */
XQ_TEST(XListView, modelColumnRejectsInvalid)
{
    XListView* lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m1 = XAbstractItemModel_create();
    XAbstractItemModel* m2 = XAbstractItemModel_create();
    XQ_REQUIRE(lv != NULL && m1 != NULL && m2 != NULL);

    /* ① 空模型：Qt 6.8.0 实测 setModelColumn(1) 后 modelColumn() 仍 0
       （空模型 columnCount=0 ⇒ 任何列都越界）。 */
    XListView_setModelColumn(lv, 1);
    XQ_EQ_I64(XListView_modelColumn(lv), 0);

    /* ② 单列模型：列 1 越界被拒。 */
    XAbstractItemModel_setDimension(m1, 3, 1);
    XAbstractItemView_setModel_base(&lv->m_base, m1);
    XListView_setModelColumn(lv, 1);
    XQ_EQ_I64(XListView_modelColumn(lv), 0);

    /* ③ 三列模型：列 1 合法。 */
    XAbstractItemModel_setDimension(m2, 3, 3);
    XAbstractItemView_setModel_base(&lv->m_base, m2);
    XListView_setModelColumn(lv, 1);
    XQ_EQ_I64(XListView_modelColumn(lv), 1);
    /* 越界列（=列数）仍被拒，保持 1。 */
    XListView_setModelColumn(lv, 3);
    XQ_EQ_I64(XListView_modelColumn(lv), 1);
    /* 负列被拒。 */
    XListView_setModelColumn(lv, -1);
    XQ_EQ_I64(XListView_modelColumn(lv), 1);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m1);
    XClassDelete((XClass*)m2);
}

/** @brief 行隐藏与几何：visualRect/indexAt 同一槽位口径 + indexesMoved 信号。 */
XQ_TEST(XListView, rowHiddenAndGeometry)
{
    XListView* lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XRect r;
    int row = -9;
    int col = -9;
    XQ_REQUIRE(lv != NULL && m != NULL);

    XWidget_resize((XWidget*)lv, 200, 120);
    XAbstractItemModel_setDimension(m, 4, 1);
    XAbstractItemView_setModel_base(&lv->m_base, m);

    /* 行带：槽高 = max(行高, 网格高) + 间距（缺省 24 + 0）。 */
    r = XListView_visualRect(lv, 0);
    XQ_CHECK(r.x == 0 && r.y == 0 && r.height == 24 && r.width == 200);
    r = XListView_visualRect(lv, 2);
    XQ_EQ_I64(r.y, 48);
    /* 基类虚槽（编辑器摆放/scrollTo 共用）只在渲染列（modelColumn）有几何。 */
    XQ_CHECK(XAbstractItemView_visualRect_base(&lv->m_base, 2, 0, &r));
    XQ_EQ_I64(r.y, 48);
    XQ_CHECK(!XAbstractItemView_visualRect_base(&lv->m_base, 2, 1, &r));

    /* 命中：y=30 落在第 2 行（0..24 行 0、24..48 行 1）。 */
    XQ_CHECK(XAbstractItemView_indexAt_base(&lv->m_base, 10, 30, &row, &col));
    XQ_EQ_I64(row, 1);
    XQ_EQ_I64(col, 0);

    /* 隐藏行不占槽位（对标 QListView::setRowHidden）：隐藏行 1 后，
       行 2 的 y 上移到 24。 */
    XListView_setRowHidden(lv, 1, true);
    XQ_CHECK(XListView_isRowHidden(lv, 1));
    r = XListView_visualRect(lv, 1);
    XQ_CHECK(r.width == 0 && r.height == 0); /* 隐藏行无矩形。 */
    r = XListView_visualRect(lv, 2);
    XQ_EQ_I64(r.y, 24);
    /* 越界行隐藏无效（Qt 6.8.0 实测 setRowHidden(5) 后 isRowHidden(5)=false）。 */
    XListView_setRowHidden(lv, 9, true);
    XQ_CHECK(!XListView_isRowHidden(lv, 9));
    XListView_setRowHidden(lv, 1, false);
    XQ_CHECK(!XListView_isRowHidden(lv, 1));

    /* indexesMoved 信号（QListView::indexesMoved 的对标发射口）。 */
    g_lvMovedHits = 0;
    g_lvMovedCount = -1;
    XObject_connect((XObject*)lv, XSignal(XListView_indexesMoved_signal),
                      (XObject*)lv, xqLv_indexesMovedSlot,
                      XConnectionType_Direct);
    {
        int rows[2];
        rows[0] = 0;
        rows[1] = 2;
        XListView_indexesMoved_signal(lv, rows, 2);
    }
    XQ_EQ_I64(g_lvMovedHits, 1);
    XQ_EQ_I64(g_lvMovedCount, 2);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/** @brief viewMode 的 modeProperties 门控与网格/移动属性往返。 */
XQ_TEST(XListView, viewModeAndProperties)
{
    XListView* lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    int w = -9;
    int h = -9;
    XQ_REQUIRE(lv != NULL);

    /* ListMode → IconMode：按 Qt qlistview.cpp:422-471 复位未显式设置的
       属性（IconMode：wrapping=true、flow=LeftToRight、movement=Free、
       selectionRectVisible=true）。 */
    XListView_setViewMode(lv, XListViewViewMode_IconMode);
    XQ_EQ_I64(XListView_viewMode(lv), XListViewViewMode_IconMode);
    XQ_CHECK(XListView_isWrapping(lv));
    XQ_EQ_I64(XListView_flow(lv), XListViewFlow_LeftToRight);
    XQ_EQ_I64(XListView_movement(lv), XListViewMovement_Free);
    XQ_CHECK(XListView_isSelectionRectVisible(lv));
    /* movement != Static 联动 dragEnabled（qlistview.cpp:465-469）。 */
    XQ_CHECK(XAbstractItemView_dragEnabled(&lv->m_base));

    /* 回 ListMode：wrapping=false、flow=TopToBottom、movement=Static。 */
    XListView_setViewMode(lv, XListViewViewMode_ListMode);
    XQ_CHECK(!XListView_isWrapping(lv));
    XQ_EQ_I64(XListView_flow(lv), XListViewFlow_TopToBottom);
    XQ_EQ_I64(XListView_movement(lv), XListViewMovement_Static);

    /* 显式设置过的属性被 modeProperties 记住，切模式不复位。 */
    XListView_setFlow(lv, XListViewFlow_LeftToRight);
    XListView_setViewMode(lv, XListViewViewMode_IconMode);
    XListView_setViewMode(lv, XListViewViewMode_ListMode);
    XQ_EQ_I64(XListView_flow(lv), XListViewFlow_LeftToRight);
    /* clearPropertyFlags 清掉标志 ⇒ 下次切模式重新复位。 */
    XListView_clearPropertyFlags(lv);
    XListView_setViewMode(lv, XListViewViewMode_IconMode);
    XListView_setViewMode(lv, XListViewViewMode_ListMode);
    XQ_EQ_I64(XListView_flow(lv), XListViewFlow_TopToBottom);

    /* 间距：Qt setSpacing 无校验（实测 spacing(-3) 存 -3）。 */
    XListView_setSpacing(lv, 5);
    XQ_EQ_I64(XListView_spacing(lv), 5);
    XListView_setSpacing(lv, -3);
    XQ_EQ_I64(XListView_spacing(lv), -3);
    XListView_setSpacing(lv, 0);

    /* 网格：高参与槽位（取与行高较大者），宽收缩单元。 */
    XListView_setGridSize(lv, 60, 30);
    XListView_gridSize(lv, &w, &h);
    XQ_CHECK(w == 60 && h == 30);

    /* 批量：<=0 拒绝（Qt setBatchSize 拒绝非正值）。 */
    XListView_setBatchSize(lv, 0);
    XQ_EQ_I64(XListView_batchSize(lv), 100);
    XListView_setBatchSize(lv, 7);
    XQ_EQ_I64(XListView_batchSize(lv), 7);

    /* 行高/对齐/换行往返。 */
    XListView_setRowHeight(lv, 18);
    XQ_EQ_I64(XListView_rowHeight(lv), 18);
    XListView_setRowHeight(lv, 0); /* 非正拒绝。 */
    XQ_EQ_I64(XListView_rowHeight(lv), 18);
    XListView_setItemAlignment(lv, 0x80 | 0x02); /* AlignHCenter|AlignRight 之类位组合。 */
    XQ_EQ_I64(XListView_itemAlignment(lv), 0x82);
    XListView_setWordWrap(lv, true);
    XQ_CHECK(XListView_wordWrap(lv));

    XClassDelete((XClass*)lv);
}

/** @brief 父子所有权：列表视图随父控件析构。 */
XQ_TEST(XListView, parentOwnership)
{
    XWidget* host = XWidget_create(NULL, 0);
    XListView* lv;
    XQ_REQUIRE(host != NULL);

    lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, host, 0);
    XQ_REQUIRE(lv != NULL);
    XQ_CHECK(XWidget_parentWidget((XWidget*)lv) == host);
    XQ_CHECK(XWidget_isAncestorOf(host, (XWidget*)lv));
    XQ_CHECK(XAbstractItemView_model(&lv->m_base) == NULL);
    /* 子控件随 host 析构，漏删即判 [LEAK]。 */
    XClassDelete((XClass*)host);
}

/* ==================== B24：Tab/Backtab 边界不回绕（moveCursor 覆写） ====================
 * 真值依据（Qt 6.8.3 原文 + 本机 Qt 6.8.0 offscreen 探针 /tmp/b24_probe.cpp，
 * 2026-11-20 实测）：
 * - QListView::moveCursor（qlistview.cpp:1135-1177）：TopToBottom 流
 *   MoveNext/MoveDown 走 findAvailableRowForward(current.row()+1)、
 *   MovePrevious/MoveUp 走 findAvailableRowBackward(current.row()-1)，
 *   **行越界返回 current 本身**（末项/首项停住）；隐藏行跳过
 *   （isHiddenOrDisabled）；落点列 = d->column。
 * - 探针：[1] QListView 末行+Tab current 停 3、accepted=false；
 *   [1b] moveCursor(MoveNext)@末行直调返回 row=3；[2]/[2b] 首行
 *   Backtab 停 0；[3] 中间行 Tab 前进 accepted=true；[7] LeftToRight
 *   流末行 Tab 同样停住；[10] 空模型 Tab 无当前项、accepted=false。
 * - 消费闸（qabstractitemview.cpp:2449-2450）：moveCursor 返回当前项
 *   自身 ⇒ `newCurrent != oldCurrent` 不成立 ⇒ 事件不消费、当前项不变。 */

/** @brief 向视图投递一次按键（同 XAbstractItemViewAlignTest 的
 *         xqAiv_pressKey 范式：经 XWidget_keyPressEvent_base 虚分派进
 *         keyPressEvent 虚槽）。 */
static void xqLv_pressKey(XAbstractItemView* v, int key,
                          XKeyboardModifiers mods)
{
    XKeyEvent ke;
    if (!v) return;
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, key, mods);
    XWidget_keyPressEvent_base((XWidget*)v, (XEvent*)&ke);
}

/** @brief 断言视图当前索引落在 (row,col)。 */
#define XQ_LV_CURRENT(v, r, c)                                              \
    do {                                                                    \
        int xq_lv_r_ = -9;                                                  \
        int xq_lv_c_ = -9;                                                  \
        XQ_CHECK(XAbstractItemView_currentIndex((v), &xq_lv_r_,             \
                                                &xq_lv_c_));                \
        XQ_EQ_I64(xq_lv_r_, (r));                                           \
        XQ_EQ_I64(xq_lv_c_, (c));                                           \
    } while (0)

/** @brief 建一个 1 列 rows 行模型的 XListView（tabKeyNavigation 开启）。
 *  @note 模型为**借用**（视图不拥有）：用例须在删除视图前经
 *        XAbstractItemView_model 取出并自行删除（同 rowHiddenAndGeometry）。 */
static XListView* xqLv_makeList(int rows, bool tabNav)
{
    XListView* lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    if (!lv || !m) return NULL;
    XAbstractItemModel_setDimension(m, rows, 1);
    XAbstractItemView_setModel_base(&lv->m_base, m);
    if (tabNav) XAbstractItemView_setTabKeyNavigation(&lv->m_base, true);
    /* 模型借用：视图不拥有，随用例释放。 */
    return lv;
}

/**
 * @brief B24 核心语义：1 列模型末项 Tab 停住不回绕、首项 Backtab 停住；
 *        中间项 Tab/Backtab 正常逐行前进/后退。
 * @details 对照基类（QTableView 口径）的既有回绕用例
 *          （XAbstractItemViewAlignTest.tabKeyNavigationMovesCurrent）：
 *          列表族覆写后边界行为分型（Qt 探针 [1][2][3]）。
 */
XQ_TEST(XListView, tabNavStopsAtEnds)
{
    XListView* lv = xqLv_makeList(4, true);
    XAbstractItemModel* m;
    XQ_REQUIRE(lv != NULL);
    m = XAbstractItemView_model(&lv->m_base);
    XQ_REQUIRE(m != NULL);

    /* ---- 中间项：Tab 前进 / Backtab 后退（正常逐行） ---- */
    XAbstractItemView_setCurrentIndex(&lv->m_base, 1, 0);
    xqLv_pressKey(&lv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_LV_CURRENT(&lv->m_base, 2, 0);
    xqLv_pressKey(&lv->m_base, XKey_Backtab, XKeyboardModifier_NoModifier);
    XQ_LV_CURRENT(&lv->m_base, 1, 0);

    /* ---- 末项 Tab：停住不回绕（探针 [1]：current 停 3、accepted=false；
     *      qlistview.cpp:1173-1175 findAvailableRowForward 越界返回
     *      current）——对照基类口径的回绕行为。 ---- */
    XAbstractItemView_setCurrentIndex(&lv->m_base, 3, 0);
    xqLv_pressKey(&lv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_LV_CURRENT(&lv->m_base, 3, 0);
    xqLv_pressKey(&lv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_LV_CURRENT(&lv->m_base, 3, 0);

    /* ---- 首项 Backtab：停住不回绕（探针 [2]；qlistview.cpp:1167-1169
     *      findAvailableRowBackward 越界返回 current） ---- */
    XAbstractItemView_setCurrentIndex(&lv->m_base, 0, 0);
    xqLv_pressKey(&lv->m_base, XKey_Backtab, XKeyboardModifier_NoModifier);
    XQ_LV_CURRENT(&lv->m_base, 0, 0);
    xqLv_pressKey(&lv->m_base, XKey_Backtab, XKeyboardModifier_NoModifier);
    XQ_LV_CURRENT(&lv->m_base, 0, 0);

    /* ---- 末项 Backtab / 首项 Tab：正常后退/前进 ---- */
    XAbstractItemView_setCurrentIndex(&lv->m_base, 3, 0);
    xqLv_pressKey(&lv->m_base, XKey_Backtab, XKeyboardModifier_NoModifier);
    XQ_LV_CURRENT(&lv->m_base, 2, 0);
    XAbstractItemView_setCurrentIndex(&lv->m_base, 0, 0);
    xqLv_pressKey(&lv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_LV_CURRENT(&lv->m_base, 1, 0);

    /* ---- 无当前索引：Tab 取首行（qlistview.cpp:1157-1163） ---- */
    XAbstractItemView_setCurrentIndex(&lv->m_base, -1, -1);
    xqLv_pressKey(&lv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_LV_CURRENT(&lv->m_base, 0, 0);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/** @brief 隐藏行跳过（qlistview.cpp:1140-1155 isHiddenOrDisabled）：落点
 *         越过隐藏行；全后隐藏时末项停住语义不变。 */
XQ_TEST(XListView, tabNavSkipsHiddenRows)
{
    XListView* lv = xqLv_makeList(4, true);
    XAbstractItemModel* m;
    XQ_REQUIRE(lv != NULL);
    m = XAbstractItemView_model(&lv->m_base);
    XQ_REQUIRE(m != NULL);

    XListView_setRowHidden(lv, 2, true);
    /* 行 1 Tab：行 2 隐藏 ⇒ 落行 3（跳隐藏行）。 */
    XAbstractItemView_setCurrentIndex(&lv->m_base, 1, 0);
    xqLv_pressKey(&lv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_LV_CURRENT(&lv->m_base, 3, 0);
    /* 行 3（末可见项）Tab：此后无可见行 ⇒ 停住（不回绕）。 */
    xqLv_pressKey(&lv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_LV_CURRENT(&lv->m_base, 3, 0);
    /* 行 3 Backtab：行 2 隐藏 ⇒ 落行 1。 */
    xqLv_pressKey(&lv->m_base, XKey_Backtab, XKeyboardModifier_NoModifier);
    XQ_LV_CURRENT(&lv->m_base, 1, 0);

    /* 隐藏首可见项之前的行：Backtab 落回首个可见行。 */
    XListView_setRowHidden(lv, 0, true);
    XListView_setRowHidden(lv, 2, false);
    XListView_setRowHidden(lv, 1, true);
    XAbstractItemView_setCurrentIndex(&lv->m_base, 2, 0);
    xqLv_pressKey(&lv->m_base, XKey_Backtab, XKeyboardModifier_NoModifier);
    /* 行 1 隐藏、行 0 隐藏 ⇒ findAvailableRowBackward 越界 ⇒ 停住行 2。 */
    XQ_LV_CURRENT(&lv->m_base, 2, 0);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/** @brief 空模型：Tab/Backtab 无当前项、事件未消费（探针 [10]：
 *         current.valid=false、accepted=false）。currentIndex 契约：
 *         无当前项时返回 false、输出 (-1,-1)（XAbstractItemView.c:610）。 */
XQ_TEST(XListView, tabNavEmptyModel)
{
    XListView* lv = xqLv_makeList(0, true);
    XAbstractItemModel* m;
    XQ_REQUIRE(lv != NULL);
    m = XAbstractItemView_model(&lv->m_base);
    XQ_REQUIRE(m != NULL);

    xqLv_pressKey(&lv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    {
        int r = -9;
        int c = -9;
        XQ_CHECK(!XAbstractItemView_currentIndex(&lv->m_base, &r, &c));
        XQ_EQ_I64(r, -1);
        XQ_EQ_I64(c, -1);
    }
    xqLv_pressKey(&lv->m_base, XKey_Backtab, XKeyboardModifier_NoModifier);
    {
        int r = -9;
        int c = -9;
        XQ_CHECK(!XAbstractItemView_currentIndex(&lv->m_base, &r, &c));
        XQ_EQ_I64(r, -1);
    }

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/**
 * @brief XListWidget 继承 XListView 的 moveCursor 覆写同语义
 *        （QListWidget 不覆写 moveCursor，走 QListView 的——qlistwidget.h
 *        无 moveCursor 声明；虚表继承链：XListWidget 表 → XListView 表）。
 */
XQ_TEST(XListWidget, tabNavStopsAtEndsInherited)
{
    XListWidget* lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(lw != NULL);
    XListWidget_addItem_2(lw, "a");
    XListWidget_addItem_2(lw, "b");
    XListWidget_addItem_2(lw, "c");
    XAbstractItemView_setTabKeyNavigation(&lw->m_base.m_base, true);

    /* 末项 Tab：停住（继承 XListView 覆写，不回绕首项）。 */
    XListWidget_setCurrentRow(lw, 2);
    xqLv_pressKey(&lw->m_base.m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_LV_CURRENT(&lw->m_base.m_base, 2, 0);
    /* 首项 Backtab：停住。 */
    XListWidget_setCurrentRow(lw, 0);
    xqLv_pressKey(&lw->m_base.m_base, XKey_Backtab, XKeyboardModifier_NoModifier);
    XQ_LV_CURRENT(&lw->m_base.m_base, 0, 0);
    /* 中间项 Tab 前进。 */
    XListWidget_setCurrentRow(lw, 1);
    xqLv_pressKey(&lw->m_base.m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_LV_CURRENT(&lw->m_base.m_base, 2, 0);

    XClassDelete((XClass*)lw);
}

/**
 * @brief 虚表分派与口径分型直证：moveCursor_base 在 XListView 上返回
 *        「当前项自身」（覆写生效）、在 XTableView 上返回回绕首格
 *        （基类缺省生效）；Tab/Backtab 键路径经虚分派到达对应口径。
 */
XQ_TEST(XListView, moveCursorVirtualDispatch)
{
    XListView* lv = xqLv_makeList(4, false);
    XTableView* tv = XTableView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* tm = XAbstractItemModel_create();
    XAbstractItemModel* lm;
    int r = -9;
    int c = -9;
    XQ_REQUIRE(lv != NULL && tv != NULL && tm != NULL);
    lm = XAbstractItemView_model(&lv->m_base);
    XQ_REQUIRE(lm != NULL);
    XAbstractItemModel_setDimension(tm, 3, 2);
    XAbstractItemView_setModel_base(&tv->m_base, tm);

    /* XListView：末行 MoveNext 落点=当前行（qlistview.cpp:1173-1175）。 */
    XAbstractItemView_setCurrentIndex(&lv->m_base, 3, 0);
    XQ_CHECK(XAbstractItemView_moveCursor_base(
        &lv->m_base, XAbstractItemViewCursorAction_MoveNext, &r, &c));
    XQ_EQ_I64(r, 3);
    XQ_EQ_I64(c, 0);
    /* 首行 MovePrevious 落点=当前行（qlistview.cpp:1167-1170）。 */
    XAbstractItemView_setCurrentIndex(&lv->m_base, 0, 0);
    XQ_CHECK(XAbstractItemView_moveCursor_base(
        &lv->m_base, XAbstractItemViewCursorAction_MovePrevious, &r, &c));
    XQ_EQ_I64(r, 0);
    XQ_EQ_I64(c, 0);
    /* 中间行 MoveNext 落点=下一行（列取 m_modelColumn）。 */
    XAbstractItemView_setCurrentIndex(&lv->m_base, 1, 0);
    XQ_CHECK(XAbstractItemView_moveCursor_base(
        &lv->m_base, XAbstractItemViewCursorAction_MoveNext, &r, &c));
    XQ_EQ_I64(r, 2);
    XQ_EQ_I64(c, 0);

    /* XTableView（未覆写 ⇒ 基类缺省=QTableView 口径）：末格 (2,1)
       MoveNext 回绕首格 (0,0)（qtableview.cpp:1932-1938；探针 [5]
       accepted=true）；首格 Backtab 回绕末格 (2,1)（探针 [6]）——
       基类口径零回归。 */
    XAbstractItemView_setCurrentIndex(&tv->m_base, 2, 1);
    XQ_CHECK(XAbstractItemView_moveCursor_base(
        &tv->m_base, XAbstractItemViewCursorAction_MoveNext, &r, &c));
    XQ_EQ_I64(r, 0);
    XQ_EQ_I64(c, 0);
    XAbstractItemView_setCurrentIndex(&tv->m_base, 0, 0);
    XQ_CHECK(XAbstractItemView_moveCursor_base(
        &tv->m_base, XAbstractItemViewCursorAction_MovePrevious, &r, &c));
    XQ_EQ_I64(r, 2);
    XQ_EQ_I64(c, 1);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)lm);
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)tm);
}

/* ==================== B25：统一条目尺寸 / 批式布局 ====================
 * 真值依据（Qt 6.8.3 原文 + 本机 Qt 6.8.0 offscreen 探针
 * /tmp/lvprobe/probe.cpp、probe2.cpp，2026-11-21 实测）：
 * - QListViewPrivate::itemSize（qlistview.cpp:1915-1930）：
 *   uniformItemSizes 为真 ⇒ 用 **cachedItemSize**（缓存的统一尺寸——
 *   原文注释「the last item is probably the largest, so we use its size」
 *   ⇒ 取**末项**的 delegate->sizeHint）；为假 ⇒ 逐项 delegate->sizeHint。
 * - 探针 [1]：委托 sizeHint 按行返回 (20, 15+5*row) ⇒ uniform=false 时
 *   四项高 15/20/25/30；uniform=true 时四项**全为 30**（= 末项尺寸）。
 * - 探针 [2]：末项最小的一组（40/35/30/25）⇒ uniform=true 时四项
 *   **全为 25** ⇒ 取**末项**而非最大项（任务书「各可见项最大尺寸」措辞
 *   与 Qt 原文不符，按 Qt 取末项）。
 * - QListView::setBatchSize（qlistview.cpp:362-370）：非正值拒绝并保持
 *   原值（探针 [3]：qWarning「Invalid batchSize (0)」+ 值不变）。
 * - QListView::doItemsLayout（qlistview.cpp:1547-1566）：SinglePass 一趟
 *   doItemsLayout(rowCount) 全量；Batched 每趟 doItemsLayout(batchSize)。
 * ===================================================================== */

/** @brief 测高探针委托（按条目文本长度给出行高：10 + 5×字节数）。 */
XCLASS_DEFINE_BEGING(XQLvSizeDelegate)
XCLASS_DEFINE_EXTEND_END(XQLvSizeDelegate, XItemDelegate)

typedef struct XQLvSizeDelegate
{
    XItemDelegate m_base;   /**< 基类；必须是第一个。 */
    int m_calls;            /**< SizeHint 调用次数（诊断/批次断言用）。 */
} XQLvSizeDelegate;

/** @brief 探针 SizeHint：按条目文本长度返回尺寸（对标 Qt 探针的按行
 *         sizeHint：不同文本 ⇒ 不同条目尺寸）。
 *  @note  高度 = 10 + 5×文本字节数 ⇒ "a"/"bb"/"ccc"/"dddd" ⇒
 *         15/20/25/30。
 */
static XSize xqLv_sizeHint(XItemDelegate* self, XStyleOptionViewItem* option,
                           XAbstractItemView* view, int row, int col)
{
    XQLvSizeDelegate* probe = (XQLvSizeDelegate*)self;
    const char* text = (option && option->m_text) ? option->m_text : NULL;
    size_t len = 0;
    (void)view;
    (void)row;
    (void)col;
    if (probe) ++probe->m_calls;
    while (text && text[len]) ++len;
    return (XSize){ 20, (int)(10 + len * 5) };
}

static XVtable* XQLvSizeDelegate_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQLvSizeDelegate)
    XVTABLE_INHERIT_XCLASS(XItemDelegate);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_SizeHint, xqLv_sizeHint);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化测高探针委托（栈对象；析构用 XClassDeinit）。 */
static void xqLv_sizeDelegateInit(XQLvSizeDelegate* self)
{
    if (!self) return;
    XItemDelegate_init(&self->m_base);
    XClassSetVtable(self, XQLvSizeDelegate);
    self->m_calls = 0;
}

/** @brief 建测量用列表视图：4 行 1 列，文本 "a"/"bb"/"ccc"/"dddd"
 *         （委托测高 ⇒ 15/20/25/30）；行高置 1（槽位高下限不掩盖测高）。
 *  @param probe 探针委托（借用；调用方持有）。
 *  @param outModel 输出模型（**借用**：视图不拥有，调用方负责删除）。
 *  @return 视图（调用方负责删除）；失败 NULL。
 */
static XListView* xqLv_makeMeasured(XQLvSizeDelegate* probe,
                                    XAbstractItemModel** outModel)
{
    XListView* lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    if (!lv || !m) return NULL;
    XAbstractItemModel_setDimension(m, 4, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "a");
    XAbstractItemModel_setData_2(m, 1, 0, "bb");
    XAbstractItemModel_setData_2(m, 2, 0, "ccc");
    XAbstractItemModel_setData_2(m, 3, 0, "dddd");
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XAbstractItemView_setItemDelegate(&lv->m_base, &probe->m_base);
    XListView_setRowHeight(lv, 1);
    XWidget_resize((XWidget*)lv, 200, 400);
    if (outModel) *outModel = m;
    return lv;
}

/** @brief 缺省委托下 uniformItemSizes 的零回归口径：全体条目仍用槽位高
 *        （24），既不塌高也不分行。
 *  @details 缺省委托**确有**尺寸意见（缺省 SizeHint =
 *           VXItemDelegate_defaultSizeHint 在能解析到字体时**返回非 0**：
 *           高 = ascent+descent、宽 = 文本自然宽）。〔uniform 2026-11-30
 *           残差①闭合〕后该意见在 uniform 模式**参与**统一测算（见下一
 *           用例 uniformItemSizesMeasuresDefaultDelegateHint），此处行高
 *           仍为 24 的原因是**槽位下限吸收**（xlv_rowHeightAt 的
 *           max(测量, 槽位高)：意见 ≈ 字体行高 < 24 ⇒ 落回 24）——
 *           缺省行高 24 的常见配置像素零漂移。
 */
XQ_TEST(XListView, uniformItemSizesWithoutDelegateKeepsSlotHeight)
{
    XListView* lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(lv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 1);
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XWidget_resize((XWidget*)lv, 200, 200);

    XListView_setUniformItemSizes(lv, true);
    XQ_CHECK(XListView_uniformItemSizes(lv));

    /* 缺省委托**有**尺寸意见（高 = 字体 ascent+descent，非 0）。 */
    {
        XStyleOptionViewItem opt;
        XItemDelegate* d = XAbstractItemView_resolveDelegate(&lv->m_base, 0, 0);
        XSize sh;
        XQ_REQUIRE(d != NULL);
        XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
        sh = XItemDelegate_sizeHint_base(d, &opt, &lv->m_base, 0, 0);
        XQ_CHECK(sh.height > 0);
    }
    /* 即便如此，列表行高仍是**槽位高**（缺省行高 24）——〔uniform
     * 2026-11-30 残差①闭合后〕缺省意见已参与统一测算（见下一用例），
     * 此处 24 的原因是**槽位下限吸收**（缺省意见高 = 字体行高，本机
     * 12pt 缺省字体实测 = 24 = 槽位高 ⇒ xlv_rowHeightAt 的
     * max(测量, 槽位高) 落回 24），不再是因为门槛把缺省委托排除在
     * 测算外。 */
    XQ_EQ_I64(XListView_visualRect(lv, 0).height, 24);
    XQ_EQ_I64(XListView_visualRect(lv, 2).height, 24);
    XQ_EQ_I64(XListView_visualRect(lv, 2).y, 48);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/** @brief 〔uniform 2026-11-30 残差①闭合锁〕缺省委托下
 *        uniformItemSizes=true ⇒ 缺省 SizeHint 也进统一尺寸。
 *  @details Qt QListViewPrivate::itemSize（qlistview.cpp:1915-1931）
 *           **两条分支都走 delegate->sizeHint**，没有「覆写虚槽」检查
 *           ⇒ 缺省 QStyledItemDelegate 的尺寸意见同样喂 cachedItemSize
 *           （全体条目 = 末项测量值）。本框架旧口径把缺省委托挡在测算外
 *           （xlv_delegateOverridesSizeHint）⇒「缺省委托下 uniform 不改
 *           几何」，即矩阵 L4706 残差①；接线后 uniform 模式缺省委托
 *           参与测高（宽轴维持既有门槛：缺省 sizeHint 宽按映射③报
 *           **内容宽**不含边距，XListView.c 文本兜底宽「自然宽 + 8」
 *           才是 Qt「文本宽 + 左右内边距」的同量级形状 ⇒ 宽轴继续走
 *           文本兜底，避免 uniform 与逐项两模式宽差 8px 的内不一致）。
 *           槽位**下限**口径不变（xlv_rowHeightAt 的 max(测量, 槽位高)）：
 *           缺省行高 24 时缺省意见高（本机 12pt 缺省字体实测 = 24）不超
 *           槽位高 ⇒ max 落回 24，像素零漂移（上一用例）；行高下限调到
 *           1（不掩盖测高，同
 *           xqLv_makeMeasured 口径）后 uniform=true 全体行高 = 末项缺省
 *           意见高。回 uniform=false 缺省委托仍被逐项门槛排除（快路径
 *           原样）⇒ 有界范围 = uniform 模式。 */
XQ_TEST(XListView, uniformItemSizesMeasuresDefaultDelegateHint)
{
    XListView* lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemDelegate* d;
    XStyleOptionViewItem opt;
    XFont viewFont;
    XSize hint;
    XQ_REQUIRE(lv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "a");
    XAbstractItemModel_setData_2(m, 1, 0, "bb");
    XAbstractItemModel_setData_2(m, 2, 0, "ccc");
    XAbstractItemView_setModel_base(&lv->m_base, m);
    /* 下限调到 1：缺省意见高过下限 ⇒ 测算结果可观测（不被槽位高掩盖）。 */
    XListView_setRowHeight(lv, 1);
    XWidget_resize((XWidget*)lv, 200, 400);
    XListView_setUniformItemSizes(lv, true);
    XQ_CHECK(XListView_uniformItemSizes(lv));

    /* 直接量末项的缺省 sizeHint（与 xlv_measureRowHeight 同参：模型文本
     * + 视图字体；行高下限不影响缺省意见本身）。 */
    d = XAbstractItemView_resolveDelegate(&lv->m_base, 2, 0);
    XQ_REQUIRE(d != NULL);
    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
    opt.m_text = XAbstractItemModel_data_2(m, 2, 0);
    viewFont = XWidget_font((const XWidget*)lv);
    opt.m_font = &viewFont;
    hint = XItemDelegate_sizeHint_base(d, &opt, &lv->m_base, 2, 0);
    XClassDeinit((XClass*)&viewFont);
    XQ_CHECK(hint.height > 1);   /* 前置：缺省意见非零且高过下限 1 */

    /* uniform=true：全体行高 = 末项缺省 sizeHint 高（Qt cachedItemSize）。 */
    XQ_EQ_I64(XListView_visualRect(lv, 0).height, hint.height);
    XQ_EQ_I64(XListView_visualRect(lv, 1).height, hint.height);
    XQ_EQ_I64(XListView_visualRect(lv, 2).height, hint.height);
    XQ_EQ_I64(XListView_visualRect(lv, 2).y, hint.height * 2);

    /* 下限口径不变：行高调回 24（意见 < 24 被下限吸收）⇒ 像素零漂移。 */
    XListView_setRowHeight(lv, 24);
    XQ_EQ_I64(XListView_visualRect(lv, 0).height, 24);
    XQ_EQ_I64(XListView_visualRect(lv, 2).y, 48);

    /* 回 uniform=false：缺省委托仍被逐项门槛排除（快路径）⇒ 槽位高 1。 */
    XListView_setRowHeight(lv, 1);
    XListView_setUniformItemSizes(lv, false);
    XQ_CHECK(!XListView_uniformItemSizes(lv));
    XQ_EQ_I64(XListView_visualRect(lv, 0).height, 1);
    XQ_EQ_I64(XListView_visualRect(lv, 2).height, 1);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/** @brief 核心口径：uniformItemSizes=true ⇒ 全体条目尺寸一致（Qt
 *        cachedItemSize：末项测量值）；false ⇒ 逐项测量、逐项不同。
 *  @details 探针 [1]：委托按文本长度给高度（15/20/25/30）⇒ uniform=true
 *           时四项**全为 30**（末项 "dddd" 的测量值）。
 */
XQ_TEST(XListView, uniformItemSizesConsumesDelegateSize)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    int row = -9;
    int col = -9;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeMeasured(&probe, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);

    /* ① uniform=false（缺省）：逐项测量 ⇒ 四行高互不相同。 */
    XQ_CHECK(!XListView_uniformItemSizes(lv));
    XQ_EQ_I64(XListView_visualRect(lv, 0).height, 15);
    XQ_EQ_I64(XListView_visualRect(lv, 1).height, 20);
    XQ_EQ_I64(XListView_visualRect(lv, 2).height, 25);
    XQ_EQ_I64(XListView_visualRect(lv, 3).height, 30);
    /* y 逐行累加（几何与绘制/命中同源）。 */
    XQ_EQ_I64(XListView_visualRect(lv, 1).y, 15);
    XQ_EQ_I64(XListView_visualRect(lv, 3).y, 60);
    /* 命中测试同源：y=16 落在第 1 行（行 0 占 0..15）。 */
    XQ_CHECK(XAbstractItemView_indexAt_base(&lv->m_base, 10, 16,
                                             &row, &col));
    XQ_EQ_I64(row, 1);
    XQ_EQ_I64(col, 0);

    /* ② uniform=true：全体条目共用缓存的统一尺寸（Qt cachedItemSize：
     *    **末项**的测高 30）。 */
    XListView_setUniformItemSizes(lv, true);
    XQ_CHECK(XListView_uniformItemSizes(lv));
    XQ_EQ_I64(XListView_visualRect(lv, 0).height, 30);
    XQ_EQ_I64(XListView_visualRect(lv, 1).height, 30);
    XQ_EQ_I64(XListView_visualRect(lv, 2).height, 30);
    XQ_EQ_I64(XListView_visualRect(lv, 3).height, 30);
    XQ_EQ_I64(XListView_visualRect(lv, 3).y, 90);

    /* ③ 回 false：逐项测量恢复（缓存切换即失效）。 */
    XListView_setUniformItemSizes(lv, false);
    XQ_EQ_I64(XListView_visualRect(lv, 0).height, 15);
    XQ_EQ_I64(XListView_visualRect(lv, 3).height, 30);
    XQ_EQ_I64(XListView_visualRect(lv, 3).y, 60);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief 尺寸缓存失效：模型改数据后统一尺寸随**末项**内容更新
 *        （Qt：cachedItemSize 取末项 ⇒ 非末行变更不影响它）。 */
XQ_TEST(XListView, uniformItemSizesCacheInvalidatesOnModelChange)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeMeasured(&probe, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);

    XListView_setUniformItemSizes(lv, true);
    XQ_EQ_I64(XListView_visualRect(lv, 0).height, 30);  /* 末项 "dddd" */

    /* 非末行改内容：Qt 的缓存尺寸取**末项** ⇒ 统一尺寸不变（仍 30）。 */
    XAbstractItemModel_setData_2(m, 0, 0, "zzzzzz");
    XQ_EQ_I64(XListView_visualRect(lv, 0).height, 30);
    XQ_EQ_I64(XListView_visualRect(lv, 3).height, 30);

    /* 末行改内容：缓存尺寸作废重算 ⇒ 统一尺寸 = 新末项测高（"d" ⇒ 15）。 */
    XAbstractItemModel_setData_2(m, 3, 0, "d");
    XQ_EQ_I64(XListView_visualRect(lv, 0).height, 15);
    XQ_EQ_I64(XListView_visualRect(lv, 3).height, 15);
    XQ_EQ_I64(XListView_visualRect(lv, 3).y, 45);

    /* 回逐项测量：各行按**新内容**逐项测量（行 0 "zzzzzz" ⇒ 40）。 */
    XListView_setUniformItemSizes(lv, false);
    XQ_EQ_I64(XListView_visualRect(lv, 0).height, 40);
    XQ_EQ_I64(XListView_visualRect(lv, 1).height, 20);
    XQ_EQ_I64(XListView_visualRect(lv, 2).height, 25);
    XQ_EQ_I64(XListView_visualRect(lv, 3).height, 15);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief 尺寸缓存随**模型结构**重建：增行/减行（setDimension ⇒
 *        rowsInserted/rowsRemoved）与模型重置（begin/endResetModel ⇒
 *        modelReset）都令缓存**全量**作废（epoch++ ⇒ 生成号变 ⇒ 整表
 *        重测）；而 dataChanged 只**按行**置脏（只重测被改的那行）。
 *  @details 路径：九个模型信号接自 XListView.c:1237-1266（VXListView_
 *           setModel）→ xlv_invalidateAll（epoch++）/ xlv_invalidateRows
 *           （按行）→ xlv_ensureLayout 的生成号比对 ⇒ 全量作废或按行作废。
 *           断言口径用探针委托的 SizeHint 调用次数区分二者。
 */
XQ_TEST(XListView, modelStructureInvalidatesSizeCache)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    int calls0;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeMeasured(&probe, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);

    /* 首趟：逐项测量把四行全测一遍（4 次委托调用）。 */
    XQ_EQ_I64(XListView_visualRect(lv, 3).height, 30);
    XQ_EQ_I64(probe.m_calls, 4);

    /* ① dataChanged ⇒ **按行**置脏：只重测被改的那一行（1 次调用）。 */
    XAbstractItemModel_setData_2(m, 0, 0, "aa");
    calls0 = probe.m_calls;
    XQ_EQ_I64(XListView_visualRect(lv, 0).height, 20);  /* "aa" ⇒ 10+5×2 */
    XQ_EQ_I64(probe.m_calls - calls0, 1);

    /* ② 增行（setDimension ⇒ rowsInserted）⇒ 结构变化 ⇒ **全量**作废：
     *    五行全部重测。 */
    XAbstractItemModel_setDimension(m, 5, 1);
    calls0 = probe.m_calls;
    XQ_EQ_I64(XListView_visualRect(lv, 4).height, 10);  /* 新空行：文本长 0 */
    XQ_EQ_I64(probe.m_calls - calls0, 5);
    /* 既有行的内容仍在（第 0 行 "aa" ⇒ 20）。 */
    XQ_EQ_I64(XListView_visualRect(lv, 0).height, 20);

    /* ③ 减行（⇒ rowsRemoved）⇒ 全量作废：四行全部重测。 */
    XAbstractItemModel_setDimension(m, 4, 1);
    calls0 = probe.m_calls;
    XQ_EQ_I64(XListView_visualRect(lv, 3).height, 30);
    XQ_EQ_I64(probe.m_calls - calls0, 4);

    /* ④ 模型重置（begin/endResetModel ⇒ modelReset）⇒ 全量作废。 */
    XAbstractItemModel_beginResetModel(m);
    XAbstractItemModel_endResetModel(m);
    calls0 = probe.m_calls;
    XQ_EQ_I64(XListView_visualRect(lv, 0).height, 20);
    XQ_EQ_I64(probe.m_calls - calls0, 4);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief 框架行高**下限**语义：条目高 = max(槽位高, 委托测高)（实现见
 *        XListView.c xlv_rowHeightAt 的 `return h > floorH ? h : floorH`）。
 *  @details **与 Qt 的有意差异**（登记在 openNotes）：Qt 的 item 高**就是**
 *           delegate->sizeHint 的高，无下限（探针：uniform=false 时 row0
 *           高 15）；本框架把 setRowHeight 的槽位高当**下限**（同 XTreeView
 *           的 wordWrap 测高口径），故缺省行高 24 时 15/20 被钳到 24。
 *           本用例把该下限锁死，避免后续被误当回归改掉（或反向放宽）。
 */
XQ_TEST(XListView, rowHeightFloorClampsDelegateSize)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeMeasured(&probe, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);

    /* 探测 helper 把行高置 1（免下限掩盖测高）⇒ 这里改回缺省 24。 */
    XListView_setRowHeight(lv, 24);
    XQ_EQ_I64(XListView_rowHeight(lv), 24);
    /* 委托测高 15/20/25/30 ⇒ 低于下限的 15/20 被钳到 24，高于下限的
     * 25/30 原样（Qt 无下限 ⇒ 那里是 15/20/25/30）。 */
    XQ_EQ_I64(XListView_visualRect(lv, 0).height, 24);
    XQ_EQ_I64(XListView_visualRect(lv, 1).height, 24);
    XQ_EQ_I64(XListView_visualRect(lv, 2).height, 25);
    XQ_EQ_I64(XListView_visualRect(lv, 3).height, 30);
    /* 统一尺寸同受下限约束（末项测高 30 > 24 ⇒ 30）。 */
    XListView_setUniformItemSizes(lv, true);
    XQ_EQ_I64(XListView_visualRect(lv, 0).height, 30);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief batchSize 真消费：Batched 布局模式下**每趟至多处理 batchSize
 *        个条目**，余下批次在后续布局趟续跑（Qt doItemsLayout(batchSize)）。
 *  @details 断言口径：① 探针调用次数（每趟新增 ≤ batchSize）；② 未测
 *           行回落槽位高；③ 布局跑完后不再产生新测量。
 */
XQ_TEST(XListView, batchSizeLimitsLayoutBatch)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    int calls0;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeMeasured(&probe, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);

    /* 缺省 SinglePass：一趟全量（4 行 = 4 次委托调用；测高探针只比对
     * 虚表槽、不调委托）。 */
    XQ_EQ_I64(XListView_layoutMode(lv), XListViewLayoutMode_SinglePass);
    XQ_EQ_I64(XListView_visualRect(lv, 3).height, 30);
    XQ_EQ_I64(probe.m_calls, 4);

    /* 切 Batched + batchSize=2；改视图宽 ⇒ 布局代际变化 ⇒ 尺寸缓存
     * 全量作废（四行都要重测）。 */
    XListView_setLayoutMode(lv, XListViewLayoutMode_Batched);
    XListView_setBatchSize(lv, 2);
    XQ_EQ_I64(XListView_layoutMode(lv), XListViewLayoutMode_Batched);
    XQ_EQ_I64(XListView_batchSize(lv), 2);
    XWidget_resize((XWidget*)lv, 210, 400);
    calls0 = probe.m_calls;
    /* 第一趟：至多 batchSize=2 行被测 ⇒ 行 3 仍用槽位高（行高下限 1）。 */
    XQ_EQ_I64(XListView_visualRect(lv, 3).height, 1);
    XQ_EQ_I64(probe.m_calls - calls0, 2);
    /* 第二趟（下一布局触发续跑）：余下两行被测。 */
    XQ_EQ_I64(XListView_visualRect(lv, 3).height, 30);
    XQ_EQ_I64(probe.m_calls - calls0, 4);
    /* 布局跑完 ⇒ 后续触发不再产生新测量。 */
    calls0 = probe.m_calls;
    XQ_EQ_I64(XListView_visualRect(lv, 3).height, 30);
    XQ_EQ_I64(probe.m_calls - calls0, 0);

    /* 非法批量拒绝（Qt：setBatchSize(<=0) 拒绝并保持原值）。 */
    XListView_setBatchSize(lv, 0);
    XQ_EQ_I64(XListView_batchSize(lv), 2);
    XListView_setBatchSize(lv, -5);
    XQ_EQ_I64(XListView_batchSize(lv), 2);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief 批式布局**续跑定时器**：Batched 且游标未到行尾 ⇒ 无任何外部布局
 *        触发也要把余下批次跑完（对标 QListView::timerEvent 的
 *        batchLayoutTimer 分支，qlistview.cpp:817-826）。
 *  @details 锁的 Qt 语义：`if (!d->doItemsLayout(d->batchSize))
 *           d->batchLayoutTimer.start(0, this)`（:819-822）——批式布局是
 *           **自驱动**的，不依赖用户滚动/重绘。改前本库只在下一次布局触发
 *           （paint/visualRect/indexAt）时续跑 ⇒ 10 行 + batchSize=2 一趟
 *           之后只有 2 行被测，静置（不再取几何）时余下 8 行**永不测量**。
 *           本用例：只触发**一次**布局（visualRect(0)）→ 立即断言只测了
 *           2 行（首趟上限）→ processEvents 自旋（真事件调度器驱动定时器）
 *           → 断言 10 行全测到且各行高 = 委托测高（10+5×文本长度）；
 *           跑完后表已注销（再自旋零新测量，防重复型定时器空转）。
 */
XQ_TEST(XListView, batchLayoutTimerCompletesAllRows)
{
    XQLvSizeDelegate probe;
    XListView* lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    int calls0;
    int64_t deadline;
    int i;
    XQ_REQUIRE(lv != NULL && m != NULL);
    xqLv_sizeDelegateInit(&probe);
    /* 10 行 1 列：文本长度 = 行号+1（"a".."jjjjjjjjjj"）⇒ 测高
     * 15/20/…/60（行高下限 1 不掩盖测高）。 */
    XAbstractItemModel_setDimension(m, 10, 1);
    for (i = 0; i < 10; ++i) {
        char text[16];
        int n = i + 1;
        int k;
        for (k = 0; k < n && k < 15; ++k) text[k] = 'a';
        text[n < 15 ? n : 15] = '\0';
        XAbstractItemModel_setData_2(m, i, 0, text);
    }
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XAbstractItemView_setItemDelegate(&lv->m_base, &probe.m_base);
    XListView_setRowHeight(lv, 1);
    XWidget_resize((XWidget*)lv, 200, 600);

    XListView_setLayoutMode(lv, XListViewLayoutMode_Batched);
    XListView_setBatchSize(lv, 2);
    calls0 = probe.m_calls;
    /* 唯一一次布局触发：首趟至多 batchSize=2 行。 */
    (void)XListView_visualRect(lv, 0);
    XQ_EQ_I64(probe.m_calls - calls0, 2);
    /* 不再取任何几何：靠续跑定时器把余下 8 行测完。 */
    deadline = XDateTime_currentMSecsSinceEpoch() + 2000;
    while (probe.m_calls - calls0 < 10 &&
           XDateTime_currentMSecsSinceEpoch() < deadline) {
        (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
    }
    XQ_EQ_I64(probe.m_calls - calls0, 10);
    /* 完全布局 ⇒ 各行高 = 委托测高（行 9 文本 10 字节 ⇒ 60）。 */
    XQ_EQ_I64(XListView_visualRect(lv, 9).height, 60);
    XQ_EQ_I64(XListView_visualRect(lv, 5).height, 40);
    /* 布局已完成 ⇒ 续跑表注销（再自旋不产生新测量）。 */
    calls0 = probe.m_calls;
    deadline = XDateTime_currentMSecsSinceEpoch() + 40;
    while (XDateTime_currentMSecsSinceEpoch() < deadline)
        (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
    XQ_EQ_I64(probe.m_calls - calls0, 0);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/* ============ 批式定时器**跑完**那一趟的重绘（2026-11-26） ============ */

/* 前向声明：条目矩形逐字段比较（定义见本文件后面的绘制面委托分派段）。 */
static bool xqLv_rectEquals(XRect a, XRect b);

/** @brief SizeHint + Paint 双覆写探针。
 *  @details 两个覆写各有分工：
 *           ① **SizeHint**（高度 = 10 + 5×文本字节数，同 xqLv_sizeHint）
 *              让布局**真的分批**——不覆写 SizeHint 的委托走「统一槽位
 *              高」快路径（xlv_layoutMeasured 的 m_measureState==2 分支
 *              一趟就把游标推到行尾），根本不会起续跑定时器；
 *           ② **Paint** 只计数不落墨（同 xqLv_paintProbe）：跑完那趟的
 *              整视图重绘之后，合成 PAINT 必须把这些行真正画出来。
 */
XCLASS_DEFINE_BEGING(XQLvBatchPaintDelegate)
XCLASS_DEFINE_EXTEND_END(XQLvBatchPaintDelegate, XItemDelegate)

typedef struct XQLvBatchPaintDelegate
{
    XItemDelegate m_base;   /**< 基类；必须是第一个。 */
    int m_sizeCalls;        /**< SizeHint 调用次数。 */
    int m_paintCalls;       /**< Paint 调用次数。 */
    int m_rowCount;         /**< m_rows 有效个数。 */
    int m_rows[16];         /**< 已绘行号（按调用序）。 */
    int m_lastRow;          /**< 最近一次绘制的行号。 */
    XRect m_lastRect;       /**< 最近一次绘制的条目矩形（option.rect）。 */
} XQLvBatchPaintDelegate;

/** @brief 探针 SizeHint（口径同 xqLv_sizeHint，计数分开记）。 */
static XSize xqLv_batchSizeHint(XItemDelegate* self,
                                XStyleOptionViewItem* option,
                                XAbstractItemView* view, int row, int col)
{
    XQLvBatchPaintDelegate* probe = (XQLvBatchPaintDelegate*)self;
    const char* text = (option && option->m_text) ? option->m_text : NULL;
    size_t len = 0;
    (void)view;
    (void)row;
    (void)col;
    if (probe) ++probe->m_sizeCalls;
    while (text && text[len]) ++len;
    return (XSize){ 20, (int)(10 + len * 5) };
}

/** @brief 探针 Paint：只计数（不落墨；绘制计数=「画到了哪些行」）。 */
static void xqLv_batchPaintProbe(XItemDelegate* self, XPainter* painter,
                                 XStyleOptionViewItem* option,
                                 XAbstractItemView* view, int row, int col)
{
    XQLvBatchPaintDelegate* probe = (XQLvBatchPaintDelegate*)self;
    (void)painter;
    (void)view;
    (void)col;
    if (!probe) return;
    ++probe->m_paintCalls;
    if (probe->m_rowCount <
        (int)(sizeof(probe->m_rows) / sizeof(probe->m_rows[0])))
        probe->m_rows[probe->m_rowCount++] = row;
    probe->m_lastRow = row;
    if (option) probe->m_lastRect = option->m_base.m_rect;
}

static XVtable* XQLvBatchPaintDelegate_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQLvBatchPaintDelegate)
    XVTABLE_INHERIT_XCLASS(XItemDelegate);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_SizeHint, xqLv_batchSizeHint);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_Paint, xqLv_batchPaintProbe);
    return XVTABLE_DEFAULT;
}

/** @brief 清零绘制计数（保留 SizeHint 计数与基类/虚表）。 */
static void xqLv_batchProbeResetPaint(XQLvBatchPaintDelegate* self)
{
    if (!self) return;
    self->m_paintCalls = 0;
    self->m_rowCount = 0;
    self->m_lastRow = -1;
    XRect_init(&self->m_lastRect, 0, 0, 0, 0);
    XMemset(self->m_rows, 0, sizeof(self->m_rows));
}

/** @brief 初始化双覆写探针委托（栈对象；析构用 XClassDeinit）。 */
static void xqLv_batchProbeInit(XQLvBatchPaintDelegate* self)
{
    if (!self) return;
    XItemDelegate_init(&self->m_base);
    XClassSetVtable(self, XQLvBatchPaintDelegate);
    self->m_sizeCalls = 0;
    xqLv_batchProbeResetPaint(self);
}

/** @brief 合成一次批式布局定时器到期（确定性替身：测试不真等 1ms，
 *         timerId 取视图自报的 m_batchTimerId，与真调度器同一 vtable
 *         入口——生产路径 timerEvent 的 timerId 自校验照常生效）。
 */
static void xqLv_batchFireTimer(XListView* lv, XTimerId id)
{
    XTimerEvent te;
    if (!lv || id == XTIMER_INVALID_ID) return;
    XMemset(&te, 0, sizeof(te));
    XEvent_init(&te.m_base, XEVENT_TYPE_TIMER);
    te.timerId = id;
    XObject_event_base((XObject*)lv, (XEvent*)&te);
}

/** @brief 探针是否记录到某行被绘制。 */
static bool xqLv_batchPainted(const XQLvBatchPaintDelegate* probe, int row)
{
    int i;
    if (!probe) return false;
    for (i = 0; i < probe->m_rowCount; ++i)
        if (probe->m_rows[i] == row) return true;
    return false;
}

/** @brief 把视图整幅画到调用方画布（离屏重定向后直派 PAINT 事件）。
 *  @details 与 XCalendarWidgetAlignTest 的 xq_cal_paintInto 同式：合成
 *           PAINT 事件（区域=整控件），绘制目标换成调用方画布、偏移归零
 *           ⇒ 不依赖后备存储是否已建立，也不受控件可见性影响。
 */
static void xqLv_batchPaintInto(XListView* lv, XImage* image)
{
    XWidget* w = (XWidget*)lv;
    XImage* savedTarget;
    XPoint savedOrigin;
    XRect full;
    XRegion region;
    XPaintEvent pe;
    if (!lv || !image) return;
    XRect_init(&full, 0, 0, XWidget_width(w), XWidget_height(w));
    XRegion_init(&region);
    XRegion_addRect(&region, &full);
    XPaintEvent_init(&pe, XEVENT_TYPE_PAINT, &region);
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

/** @brief 批式布局定时器**跑完那一趟必须安排重绘**（对标
 *        QListView::timerEvent 的完成分支，qlistview.cpp:817-826）。
 *  @details Qt 6.8.3 原文：
 *           ```
 *           if (e->timerId() == d->batchLayoutTimer.timerId()) {
 *               if (d->doItemsLayout(d->batchSize)) {   // layout is done
 *                   d->batchLayoutTimer.stop();
 *                   updateGeometries();
 *                   d->viewport->update();
 *               }
 *           }
 *           ```
 *           ——**只有跑完那一趟**（doItemsLayout 返回 true）才 stop +
 *           updateGeometries + viewport()->update()。改前本库该分支跑完
 *           只 `xlv_updateScrollRanges`（滚动范围），**不安排重绘** ⇒
 *           最后一趟才测到的新行高/内容高没有上屏时机，要等下一次外部
 *           脏源（滚动、数据变化、遮挡恢复）才重画，静置时界面停在旧
 *           几何。修复落点：XListView.c 的 VXListView_timerEvent 完成
 *           分支补 `XWidget_update`（本库自绘控件，视口像素就在控件自身
 *           后备存储上，对应 Qt 的 `d->viewport->update()`）。
 *
 *           可观测点（两条互补，都只认「跑完那一趟」的痕迹）：
 *           ① **脏区**：清空脏区后只派发**最后一趟**定时器事件 ⇒ 脏区
 *              非空、包围盒=整控件、且含视口中线**左侧**点（滚动条带在
 *              右缘，滚动范围变化只会脏右侧窄条 ⇒ 左侧点只能来自整视图
 *              update）；跑完前各趟不清出这种全幅脏区。
 *           ② **绘制计数**：其后一枚合成 PAINT（离屏重定向直派）必须
 *              画到最后一趟才轮到行高的行（8/9），且行 9 的 option.rect
 *              == visualRect(9)（委托观测，Qt `option.rect =
 *              visualRect(*it)`，qlistview.cpp:1025）。
 */
XQ_TEST(XListView, batchLayoutTimerDoneRepaintsViewport)
{
    XQLvBatchPaintDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XWidget* w;
    XImage* canvas;
    XRect full;
    XRect got;
    XRect vr9;
    XTimerId id;
    int rows = 10;
    int batch = 2;
    int guard = 0;
    int i;

    xqLv_batchProbeInit(&probe);
    lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(lv != NULL && m != NULL);
    w = (XWidget*)lv;
    /* 10 行 1 列：文本长度 = 行号+1 ⇒ 委托测高 15/20/…/60；内容高
     * 10+Σ(测高−1) = 375 < 视口 600 ⇒ 批式各趟的滚动范围恒 0（最后一趟
     * 的脏区不可能来自滚动条）。 */
    XAbstractItemModel_setDimension(m, rows, 1);
    for (i = 0; i < rows; ++i) {
        char text[16];
        int n = i + 1;
        int k;
        for (k = 0; k < n; ++k) text[k] = 'a';
        text[n] = '\0';
        XAbstractItemModel_setData_2(m, i, 0, text);
    }
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XAbstractItemView_setItemDelegate(&lv->m_base, &probe.m_base);
    XListView_setRowHeight(lv, 1);      /* 槽位高下限 1：不掩盖测高 */
    /* update() 的生效可见性闸（对标 Qt QWidgetPrivate::update 的
     * isVisible 判据）要求控件真实显示才能观测脏区（同 XCalendarWidget
     * 的 xq_cal_buildShown 口径）。 */
    XWidget_resize(w, 200, 600);
    XWidget_show(w);
    if (!XWidget_isVisible(w)) {
        XQ_CHECK_MSG(false, "视图未能显示（测试宿主平台异常），无法观测脏区");
        XClassDelete((XClass*)lv);
        XClassDelete((XClass*)m);
        XClassDeinit((XClass*)&probe);
        return;
    }

    /* 切 Batched + batchSize=2；再改视图宽 ⇒ 生成号变化 ⇒ 尺寸缓存
     * 全量作废（各行必须真的重新测量，批式才逐趟推进）。 */
    XListView_setLayoutMode(lv, XListViewLayoutMode_Batched);
    XListView_setBatchSize(lv, batch);
    XWidget_resize(w, 220, 600);
    /* 首次布局触发（resize/show 期间可能已在别的入口跑过首趟，故从
     * 当前游标推进）：断言批式真的没跑完。 */
    (void)XListView_visualRect(lv, 0);
    XQ_CHECK_MSG(lv->m_layoutCursor > 0 && lv->m_layoutCursor < rows,
                 "Batched 首次布局后游标应在 (0,%d) 区间（实际 %d）",
                 rows, (int)lv->m_layoutCursor);

    /* 逐趟派发定时器事件；**最后一趟**前清空脏区 ⇒ 之后脏区里的东西
     * 只能是这一趟产生。 */
    while (lv->m_layoutCursor < rows && guard < 64) {
        id = lv->m_batchTimerId;
        if (id == XTIMER_INVALID_ID) {
            XQ_CHECK_MSG(false, "批式布局未完（游标 %d/%d）却没有续跑定时器",
                         (int)lv->m_layoutCursor, rows);
            break;
        }
        if (lv->m_layoutCursor + batch >= rows) {
            /* 下一趟 = 最后一趟（Qt 的「doItemsLayout 返回 true」）。 */
            XRegion_clear(&w->m_dirty);
        }
        xqLv_batchFireTimer(lv, id);
        ++guard;
    }
    XQ_EQ_I64(lv->m_layoutCursor, rows);
    /* ① Qt `d->batchLayoutTimer.stop()`：跑完即注销。 */
    XQ_EQ_I64(lv->m_batchTimerId, XTIMER_INVALID_ID);
    /* 最后一趟才测到的行高到这一步定型（行 8/9：55/60）；全部 10 行都
     * 真的被委托测过（批式逐趟推进，不是一趟快路径）。 */
    XQ_CHECK_MSG(probe.m_sizeCalls >= rows,
                 "SizeHint 调用数 %d（10 行都应在批式各趟里被测到）",
                 probe.m_sizeCalls);
    XQ_CHECK_MSG(lv->m_contentHeight <= XWidget_height(w),
                 "内容高 %d 必须放得进视口高 %d（否则滚动范围变化会干扰"
                 "脏区归因）", (int)lv->m_contentHeight,
                 (int)XWidget_height(w));
    XQ_EQ_I64(XListView_visualRect(lv, 8).height, 55);
    XQ_EQ_I64(XListView_visualRect(lv, 9).height, 60);

    /* ② Qt `d->viewport->update()`：跑完那趟留下**整视图**脏区。 */
    XRect_init(&full, 0, 0, XWidget_width(w), XWidget_height(w));
    XQ_CHECK_MSG(!XRegion_isEmpty(&w->m_dirty),
                 "批式布局跑完那一趟必须安排重绘（Qt timerEvent 完成分支的"
                 " viewport()->update()），脏区为空（count=%d）",
                 (int)w->m_dirty.count);
    XRect_init(&got, 0, 0, 0, 0);
    XRegion_boundingRect(&w->m_dirty, &got);
    XQ_CHECK_MSG(got.x == full.x && got.y == full.y &&
                     got.width == full.width && got.height == full.height,
                 "脏区包围盒应为整视图 (%d,%d %dx%d)，实际 (%d,%d %dx%d)",
                 full.x, full.y, full.width, full.height,
                 got.x, got.y, got.width, got.height);
    XQ_CHECK_MSG(XRegion_contains(&w->m_dirty, 2, full.height / 2),
                 "整视图重绘必须覆盖视口中线左侧点 (2,%d)（滚动条带在右缘，"
                 "不是滚动范围变化造成的脏区）", (int)(full.height / 2));

    /* ③ 合成 PAINT：绘制计数委托必须画到最后一趟才轮到行高的行。 */
    xqLv_batchProbeResetPaint(&probe);
    canvas = XImage_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (canvas &&
        !XImage_reinit_ex(canvas, XWidget_width(w), XWidget_height(w),
                          XImageFormat_ARGB32_Premultiplied)) {
        XClassDelete((XClass*)canvas);
        canvas = NULL;
    }
    XQ_CHECK_PTR(canvas);
    if (canvas) {
        XImage_fillRect(canvas, NULL, 0xFF000000u);
        xqLv_batchPaintInto(lv, canvas);
        XQ_CHECK_MSG(probe.m_paintCalls >= rows,
                     "合成 PAINT 的委托调用数 %d（整幅重绘应覆盖 %d 行）",
                     probe.m_paintCalls, rows);
        XQ_CHECK_MSG(xqLv_batchPainted(&probe, 8) &&
                         xqLv_batchPainted(&probe, 9),
                     "合成 PAINT 必须画到最后一趟才测到行高的行 8/9"
                     "（实绘 %d 行，末行 %d）",
                     probe.m_rowCount, probe.m_lastRow);
        /* 绘制几何与布局同源：末行 option.rect == visualRect(9)
         * （Qt `option.rect = visualRect(*it)`，qlistview.cpp:1025）。 */
        vr9 = XListView_visualRect(lv, 9);
        XQ_CHECK_MSG(probe.m_lastRow == 9 &&
                         xqLv_rectEquals(probe.m_lastRect, vr9),
                     "行 9 的 option.rect 应等于 visualRect(9)"
                     "（实绘末行 %d rect=(%d,%d %dx%d)，期望 (%d,%d %dx%d)）",
                     probe.m_lastRow, probe.m_lastRect.x,
                     probe.m_lastRect.y, probe.m_lastRect.width,
                     probe.m_lastRect.height, vr9.x, vr9.y, vr9.width,
                     vr9.height);
        XClassDelete((XClass*)canvas);
    }

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/* ============ [L4731 2026-12-03] 批式中间批不写滚动范围 ============ */

/**
 * @brief 滚动范围同步只在**整趟布局收口**时发生：批式中间批不写、最后一批
 *        写全量；SinglePass 当趟即全量（矩阵 L4731 残差锁）。
 * @details Qt 6.8.3 三处逐行核对：
 *          ① QListView::doItemsLayout（qlistview.cpp:1547-1567）入口：
 *             SinglePass ⇒ `d->doItemsLayout(rowCount)` 全铺（:1557-1558）；
 *             Batched ⇒ 先跑一批（:1559-1561），随后**无条件**落到
 *             `QAbstractItemView::doItemsLayout()`（:1566）⇒
 *             `updateGeometries(); d->viewport->update();`
 *             （qabstractitemview.cpp:1258-1264）。故**入口那趟**（首
 *             batchSize 行）本身会按当时 contentsSize 写一次范围（部分值）。
 *          ② timerEvent 续跑分支（qlistview.cpp:817-823）：
 *             `if (d->doItemsLayout(d->batchSize)) { stop(); updateGeometries();
 *             viewport->update(); }`——**只有返回「跑完」那一趟**才
 *             updateGeometries；中间批次什么都不做（滚动范围保持入口那趟
 *             写下的部分值）。
 *          ③ QListView::updateGeometries（qlistview.cpp:1573-1600）按
 *             `contentsSize` 重算范围（QCommonListViewBase::
 *             updateVerticalScrollBar，:2071 `setRange(0, contentsSize.height()
 *             - viewport()->height())`），而 contentsSize 在 doStaticLayout 里
 *             **逐批增长**（:2651）——中间批不调 updateGeometries ⇒ 范围不跟。
 *          ⇒ 本库改前 VXListView_timerEvent **每批**都 xlv_updateScrollRanges
 *          （旧注释自认「属有界差异」），中间批次把范围顶到部分内容高；
 *          Qt 不写。本用例锁：入口 = 首 2 行部分高；中间批**保持入口值**；
 *          最后一批 = 全量；SinglePass 入口即全量。
 * @note   夹具：8 行 × 委托测高 50（文本 8 字节 ⇒ 10+5×8），槽位高 1
 *         （下限不掩盖测高），视口高 60。批式 batchSize=2：
 *         入口（2 行）= 2×50+6×1 = 106 ⇒ 范围 106−60 = 46；
 *         中间第 2 批（4 行）= 204 ⇒ 每批同步会是 144（A/B 红点）；
 *         中间第 3 批（6 行）= 302 ⇒ 会成 242；
 *         最后一批（8 行）= 400 ⇒ 全量 400−60 = 340。
 *         （timerEvent 用 xqLv_batchFireTimer 合成派发，确定性、不真等
 *         0ms 定时器；与 batchLayoutTimerDoneRepaintsViewport 同一替身。）
 */
XQ_TEST(XListView, batchScrollRangeWrittenOnCompletedPassOnly)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XScrollBar* vsb;
    XTimerId id;
    int i;
    int guard = 0;
    const int rows = 8;
    const int batch = 2;
    const int rowPx = 50;
    const int viewH = 60;
    xqLv_sizeDelegateInit(&probe);
    lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(lv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, rows, 1);
    for (i = 0; i < rows; ++i)
        XAbstractItemModel_setData_2(m, i, 0, "aaaaaaaa"); /* 8 字节 ⇒ 50 */
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XAbstractItemView_setItemDelegate(&lv->m_base, &probe.m_base);
    XListView_setRowHeight(lv, 1);
    XWidget_resize((XWidget*)lv, 200, viewH);
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)lv);
    XQ_REQUIRE(vsb != NULL);

    /* ① SinglePass：当趟入口即全量 ⇒ 8×50 − 60 = 340。 */
    XQ_EQ_I64(XListView_layoutMode(lv), XListViewLayoutMode_SinglePass);
    XAbstractItemView_doItemsLayout(&lv->m_base);
    XQ_EQ_I64(XScrollBar_maximum(vsb), rows * rowPx - viewH);

    /* 切 Batched + batchSize=2；改视图宽 ⇒ 生成号变化（8 行重测）。 */
    XListView_setLayoutMode(lv, XListViewLayoutMode_Batched);
    XListView_setBatchSize(lv, batch);
    XWidget_resize((XWidget*)lv, 210, viewH);

    /* ② Qt 入口那趟（首 batch 行）经基类 updateGeometries 写范围
     *    （qlistview.cpp:1566 → qabstractitemview.cpp:1262）：
     *    2×50 + 6×1 − 60 = 46（部分值，不是全量 340）。 */
    XAbstractItemView_doItemsLayout(&lv->m_base);
    XQ_EQ_I64(lv->m_layoutCursor, batch);
    XQ_EQ_I64(XScrollBar_maximum(vsb),
              batch * rowPx + (rows - batch) - viewH);

    /* ③ 中间批次（timerEvent 未完分支）：Qt 不调 updateGeometries
     *    （qlistview.cpp:819-821）⇒ 范围保持入口值（不随逐批内容高增长）。 */
    while (lv->m_layoutCursor + batch < rows && guard < 16) {
        int before = XScrollBar_maximum(vsb);
        id = lv->m_batchTimerId;
        XQ_CHECK_MSG(id != XTIMER_INVALID_ID,
                     "批式布局未完却没有续跑定时器（游标 %d/%d）",
                     (int)lv->m_layoutCursor, rows);
        if (id == XTIMER_INVALID_ID) break;
        xqLv_batchFireTimer(lv, id);
        XQ_CHECK_MSG(XScrollBar_maximum(vsb) == before,
                     "中间批次不得写滚动范围（Qt 只在跑完那趟 "
                     "updateGeometries，qlistview.cpp:819-821）：游标 %d/%d "
                     "时最大值 %d（期望保持 %d）",
                     (int)lv->m_layoutCursor, rows,
                     XScrollBar_maximum(vsb), before);
        ++guard;
    }

    /* ④ 最后一批（doItemsLayout 返回 true）：Qt stop + updateGeometries
     *    ⇒ 范围 = 全量 8×50 − 60 = 340。 */
    XQ_EQ_I64(lv->m_layoutCursor, rows - batch);
    id = lv->m_batchTimerId;
    XQ_REQUIRE(id != XTIMER_INVALID_ID);
    xqLv_batchFireTimer(lv, id);
    XQ_EQ_I64(lv->m_layoutCursor, rows);
    XQ_EQ_I64(lv->m_batchTimerId, XTIMER_INVALID_ID);
    XQ_EQ_I64(XScrollBar_maximum(vsb), rows * rowPx - viewH);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/* ==================== 橡皮筋选择框（2026-11-26） ==================== */

/** @brief 向列表视图投递一枚合成鼠标事件（按下/移动/松开通用）。
 *  @param lv 目标视图。
 *  @param type 事件类型（XEVENT_TYPE_MOUSE_BUTTON_PRESS/MOVE/…）。
 *  @param x/@param y 视图局部坐标。
 *  @param button 触发按键（移动事件传 NoButton）。
 *  @param buttons 事件发生时按住的键掩码（移动事件传 LeftButton）。
 */
static void xqLv_sendMouse(XListView* lv, XEventType type, int x, int y,
                           XMouseButton button, XMouseButton buttons)
{
    XMouseEvent me;
    XPoint pos;
    if (!lv) return;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, type, button, XKeyboardModifier_NoModifier, pos);
    XMouseEvent_setButtons(&me, buttons);
    XObject_event_base((XObject*)lv, (XEvent*)&me);
}

/** @brief 建橡皮筋夹具：4 行 1 列（行高 24 ⇒ 内容 96 < 视口 120，末行
 *         之下留有空白带），ExtendedSelection、关闭拖出。
 *  @param outModel 输出模型（借用；调用方删除）。
 *  @return 视图（调用方删除）；失败 NULL。
 */
static XListView* xqLv_makeBandView(XAbstractItemModel** outModel)
{
    XListView* lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    int i;
    if (!lv || !m) return NULL;
    XAbstractItemModel_setDimension(m, 4, 1);
    for (i = 0; i < 4; ++i)
        XAbstractItemModel_setData_2(m, i, 0, "row");
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XAbstractItemView_setSelectionMode(
        &lv->m_base, XAbstractItemViewSelectionMode_ExtendedSelection);
    XAbstractItemView_setDragEnabled(&lv->m_base, false);
    XWidget_resize((XWidget*)lv, 160, 120);
    XWidget_show((XWidget*)lv);
    if (outModel) *outModel = m;
    return lv;
}

/** @brief 取视图选区是否含某行（列表单列 ⇒ 列取 modelColumn）。 */
static bool xqLv_rowSelected(const XListView* lv, int row)
{
    if (!lv || !lv->m_base.m_selectionModel) return false;
    return XItemSelectionModel_isSelected(lv->m_base.m_selectionModel, row,
                                          lv->m_modelColumn);
}

/**
 * @brief 橡皮筋拖选：空白起拖 ⇒ 与矩形相交的多行被选中、松手清框。
 * @details Qt 6.8.3 依据：
 *          - mouseMoveEvent（qlistview.cpp:749-768）：`state() ==
 *            DragSelectingState && showElasticBand && selectionMode 非
 *            Single/No` ⇒ `elasticBand = QRect(pressedPosition, pos+
 *            offset).normalized()`；
 *          - 选区（QListView::setSelection 的 DragSelectingState 分支，
 *            :1370-1371 的 `d->selection(rect)`）＝「与矩形**相交**的条目」；
 *            命令 = `Clear|SelectCurrent`（qabstractitemview.cpp:4330-4334）；
 *          - mouseReleaseEvent（:770-783）：重绘 + `elasticBand = QRect()`。
 *          改前本库：setSelection 为基类空实现、mouseMove 只置
 *          m_dragSelecting+自动滚动 ⇒ 拖动**不改变选区**、也不画框。
 */
XQ_TEST(XListView, selectionRectDragSelectsRows)
{
    XAbstractItemModel* m = NULL;
    XListView* lv = xqLv_makeBandView(&m);
    XQ_REQUIRE(lv != NULL && m != NULL);
    XListView_setSelectionRectVisible(lv, true);
    XQ_CHECK(lv->m_base.m_selectionMode ==
             XAbstractItemViewSelectionMode_ExtendedSelection);

    /* ① 空白起拖（y=110 在 4 行内容 96 之下）→ 拖到 y=30：
     *    矩形 30..110 与行 1/2/3（24..96）相交，行 0（0..24）不相交。 */
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 10, 110,
                   XMouseButton_LeftButton, XMouseButton_LeftButton);
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_MOVE, 10, 30,
                   XMouseButton_NoButton, XMouseButton_LeftButton);
    XQ_CHECK(xqLv_rowSelected(lv, 1));
    XQ_CHECK(xqLv_rowSelected(lv, 2));
    XQ_CHECK(xqLv_rowSelected(lv, 3));
    XQ_CHECK(!xqLv_rowSelected(lv, 0));
    /* ② 框几何 = 归一化矩形（Qt :757-758；含端点 ⇒ 高 110−30+1=81）。 */
    XQ_EQ_I64(lv->m_elasticBand.x, 10);
    XQ_EQ_I64(lv->m_elasticBand.y, 30);
    XQ_EQ_I64(lv->m_elasticBand.width, 1);
    XQ_EQ_I64(lv->m_elasticBand.height, 81);
    /* ③ 松手：框清空（Qt :775-783），选区保留。 */
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 10, 30,
                   XMouseButton_LeftButton, XMouseButton_NoButton);
    XQ_EQ_I64(lv->m_elasticBand.width, 0);
    XQ_EQ_I64(lv->m_elasticBand.height, 0);
    XQ_CHECK(xqLv_rowSelected(lv, 1));
    XQ_CHECK(xqLv_rowSelected(lv, 3));

    /* ④ 项目内起拖（Extended + 无修饰键 ⇒ Clear|SelectCurrent：上一次的
     *    选区整体被替换）：从行 0（y=10）拖到 y=40 ⇒ 只命中行 0/1。 */
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 10, 10,
                   XMouseButton_LeftButton, XMouseButton_LeftButton);
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_MOVE, 10, 40,
                   XMouseButton_NoButton, XMouseButton_LeftButton);
    XQ_CHECK(xqLv_rowSelected(lv, 0));
    XQ_CHECK(xqLv_rowSelected(lv, 1));
    XQ_CHECK(!xqLv_rowSelected(lv, 3));
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 10, 40,
                   XMouseButton_LeftButton, XMouseButton_NoButton);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/**
 * @brief selectionRectVisible 的**绘制**口径：true 有框像素、false 无；
 *        SingleSelection 不画（Qt 属性文档，qlistview.cpp:1702-1707）。
 * @details 判据 = `XWidget_grab` 前后像素差：
 *          ① 同一拖选状态下，rectVisible=true 与 false 在矩形覆盖区
 *            必须有像素差（框由 CE_RubberBand 落墨）；
 *          ② SingleSelection + rectVisible=true 与 rectVisible=false
 *            **整幅一致**（Qt：「will not draw a selection rectangle if the
 *            selection mode is QAbstractItemView::SingleSelection」）。
 *          拖选期间的选区两态相同（同一起止点），故像素差只能来自框。
 */
XQ_TEST(XListView, selectionRectVisiblePaintsBand)
{
    XAbstractItemModel* m = NULL;
    XListView* lv = xqLv_makeBandView(&m);
    XImage* withBand;
    XImage* withoutBand;
    XImage* singleOn;
    XImage* singleOff;
    int x;
    int y;
    int diff;
    XQ_REQUIRE(lv != NULL && m != NULL);

    /* ① ExtendedSelection 下的像素差。两态都从**条目上**起拖（Qt
     *    QListViewPrivate::selectionAllowed 在 ListMode 且框关时要求指针
     *    落在有效条目，qlistview_p.h:334-335）⇒ 两态选区相同（行 0..2），
     *    像素差只能来自框本身。 */
    XListView_setSelectionRectVisible(lv, false);
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 10, 5,
                   XMouseButton_LeftButton, XMouseButton_LeftButton);
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_MOVE, 10, 70,
                   XMouseButton_NoButton, XMouseButton_LeftButton);
    withoutBand = XWidget_grab((XWidget*)lv);
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 10, 70,
                   XMouseButton_LeftButton, XMouseButton_NoButton);

    XListView_setSelectionRectVisible(lv, true);
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 10, 5,
                   XMouseButton_LeftButton, XMouseButton_LeftButton);
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_MOVE, 10, 70,
                   XMouseButton_NoButton, XMouseButton_LeftButton);
    XQ_EQ_I64(lv->m_elasticBand.y, 5);
    XQ_EQ_I64(lv->m_elasticBand.height, 66);
    XQ_CHECK(xqLv_rowSelected(lv, 0));
    XQ_CHECK(xqLv_rowSelected(lv, 2));
    withBand = XWidget_grab((XWidget*)lv);
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 10, 70,
                   XMouseButton_LeftButton, XMouseButton_NoButton);
    XQ_REQUIRE(withBand != NULL && withoutBand != NULL);
    diff = 0;
    for (y = 5; y <= 70; ++y)
        for (x = 0; x < 160; ++x)
            if (XImage_pixel(withBand, x, y) != XImage_pixel(withoutBand,
                                                             x, y))
                ++diff;
    XQ_CHECK(diff > 0);
    XClassDelete((XClass*)withBand);
    XClassDelete((XClass*)withoutBand);

    /* ② SingleSelection：属性开着也不画（整幅像素一致）。 */
    XAbstractItemView_setSelectionMode(
        &lv->m_base, XAbstractItemViewSelectionMode_SingleSelection);
    XListView_setSelectionRectVisible(lv, true);
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 10, 5,
                   XMouseButton_LeftButton, XMouseButton_LeftButton);
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_MOVE, 10, 70,
                   XMouseButton_NoButton, XMouseButton_LeftButton);
    XQ_EQ_I64(lv->m_elasticBand.width, 0);   /* 不建框（模式门）。 */
    singleOn = XWidget_grab((XWidget*)lv);
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 10, 70,
                   XMouseButton_LeftButton, XMouseButton_NoButton);

    XListView_setSelectionRectVisible(lv, false);
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 10, 5,
                   XMouseButton_LeftButton, XMouseButton_LeftButton);
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_MOVE, 10, 70,
                   XMouseButton_NoButton, XMouseButton_LeftButton);
    singleOff = XWidget_grab((XWidget*)lv);
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 10, 70,
                   XMouseButton_LeftButton, XMouseButton_NoButton);
    XQ_REQUIRE(singleOn != NULL && singleOff != NULL);
    diff = 0;
    for (y = 0; y < 120; ++y)
        for (x = 0; x < 160; ++x)
            if (XImage_pixel(singleOn, x, y) != XImage_pixel(singleOff, x, y))
                ++diff;
    XQ_EQ_I64(diff, 0);
    XClassDelete((XClass*)singleOn);
    XClassDelete((XClass*)singleOff);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/* ==================== doItemsLayout 虚槽覆写（2026-11-22） ==================== */

/**
 * @brief doItemsLayout 后滚动范围与内容尺寸同步（对齐 QListView::doItemsLayout
 *        + 本库「几何即时维护」落点）。
 * @details Qt 原文（qlistview.cpp:1547-1566）：
 *          `d->resetBatchStartRow(); if (layoutMode() == SinglePass)
 *               d->doItemsLayout(d->model->rowCount(d->root));
 *           else if (!d->batchLayoutTimer.isActive()) { ... }`
 *          基类 QAbstractItemView::doItemsLayout（qabstractitemview.cpp:
 *          1258-1264）是 `interruptDelayedItemsLayout(); updateGeometries();
 *          viewport->update();`，其中 QListView::updateGeometries
 *          （qlistview.cpp:1573-1600）按 contentsSize 重算滚动条范围。
 *          本库基类缺省只做一次全量 update、无独立 updateGeometries
 *          阶段，几何等价事实 = 滚动条最大值按当前内容高/视口重算
 *          （VXListView_doItemsLayout → xlv_updateScrollRanges）。旧实现
 *          无覆写 ⇒ 模型行数变化后滚动范围滞留旧值，直到下一次绘制
 *          （grab/重绘）顺带更新。
 * @note   夹具：2 行 1 列、视口 120×50、缺省行高 24 ⇒ 内容 48（无范围）；
 *         改 6 行后 144 − 50 = 94；隐藏一行按可见 5 行算 ⇒ 120 − 50 = 70
 *         （隐藏行零占高，Qt flowPosition 不前进口径）。
 */
XQ_TEST(XListView, doItemsLayoutSyncsScrollRanges)
{
    XListView* lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XScrollBar* vsb;
    XScrollBar* hsb;
    XQ_REQUIRE(lv != NULL && m != NULL);

    XAbstractItemModel_setDimension(m, 2, 1);
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XWidget_resize((XWidget*)lv, 120, 50);
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)lv);
    hsb = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)lv);
    XQ_REQUIRE(vsb != NULL && hsb != NULL);

    /* 布局入口建立基线：2 行 × 24 = 48 < 视口 50 ⇒ 垂直范围 0。 */
    XAbstractItemView_doItemsLayout(&lv->m_base);
    XQ_EQ_I64(XScrollBar_maximum(vsb), 0);

    /* 只改模型行数（结构信号只置脏尺寸缓存，不写滚动范围）⇒ 范围保持
     * 旧值，证明下方断言确实由 doItemsLayout 覆写驱动。 */
    XAbstractItemModel_setDimension(m, 6, 1);
    XQ_EQ_I64(XScrollBar_maximum(vsb), 0);

    /* doItemsLayout ⇒ 6 行 × 24 = 144 − 50 = 94。 */
    XAbstractItemView_doItemsLayout(&lv->m_base);
    XQ_EQ_I64(XScrollBar_maximum(vsb), 6 * 24 - 50);

    /* 隐藏行零占高 ⇒ doItemsLayout 按可见 5 行重算：120 − 50 = 70。 */
    XListView_setRowHidden(lv, 2, true);
    XAbstractItemView_doItemsLayout(&lv->m_base);
    XQ_EQ_I64(XScrollBar_maximum(vsb), 5 * 24 - 50);

    /* 列表单列渲染：内容宽 = 视口宽 ⇒ 水平范围恒 0（锁不被误写）。 */
    XQ_EQ_I64(XScrollBar_maximum(hsb), 0);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/* ==================== [L4726 2026-12-01] 0 列模型不铺行 ==================== */

/**
 * @brief doItemsLayout 在 **0 列模型**上必须清布局态，不铺行、不跑批。
 * @details Qt 原文（qlistview.cpp:1555-1566）：
 *          `if (d->model->columnCount(d->root) > 0) { // no columns means
 *           no contents ... } else { d->clear(); }`——批定时器 start
 *          （:1560-1561）在 **>0 分支内** ⇒ 0 列连批式续跑表都不起。
 *          此前 X 无条件 xlv_ensureLayout（VXListView_doItemsLayout），
 *          xlv_runLayout 只判 `rows <= 0` ⇒ 行数>0、列数=0 照铺空槽位
 *          （内容高按行数增长、垂直滚动范围被顶起来）。
 *          可观测点一 = 垂直滚动范围（doItemsLayoutSyncsScrollRanges
 *          同款算式：铺行 ⇒ 行数×槽位高−视口高；清态 ⇒ 0）；
 *          可观测点二 = 委托 SizeHint 调用数（铺行会逐项测量，清态
 *          零调用 ⇒ xlv_ensureLayout 被闸整体跳过的直接证据）。
 */
XQ_TEST(XListView, doItemsLayoutZeroColumnsClearsLayout)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XScrollBar* vsb;
    XScrollBar* hsb;
    xqLv_sizeDelegateInit(&probe);
    lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(lv != NULL && m != NULL);
    XAbstractItemView_setItemDelegate(&lv->m_base, &probe.m_base);

    /* 4 行 × 0 列：行数足够铺出可滚动内容，列数 = 0（Qt d->clear() 分支）。 */
    XAbstractItemModel_setDimension(m, 4, 0);
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XWidget_resize((XWidget*)lv, 200, 50);
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)lv);
    hsb = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)lv);
    XQ_REQUIRE(vsb != NULL && hsb != NULL);

    /* 基线：挂模型/改维度只置脏，不写滚动范围（同
     * doItemsLayoutSyncsScrollRanges 的对照口径），也未测量。 */
    XQ_EQ_I64(XScrollBar_maximum(vsb), 0);
    XQ_EQ_I64(probe.m_calls, 0);

    /* 0 列 doItemsLayout：4 行 × 24 = 96 − 50 = 46 是「照铺」的旧症状；
       Qt 口径清态 ⇒ 范围 0、零委托测高。 */
    XAbstractItemView_doItemsLayout(&lv->m_base);
    XQ_EQ_I64(XScrollBar_maximum(vsb), 0);
    XQ_EQ_I64(XScrollBar_maximum(hsb), 0);
    XQ_EQ_I64(probe.m_calls, 0);

    /* 幂等：再跑一趟不回头铺行（不补测量、不顶范围）。 */
    XAbstractItemView_doItemsLayout(&lv->m_base);
    XQ_EQ_I64(XScrollBar_maximum(vsb), 0);
    XQ_EQ_I64(probe.m_calls, 0);

    XAbstractItemView_setItemDelegate(&lv->m_base, NULL);
    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/**
 * @brief Batched 模式下 doItemsLayout 只推进一批（每趟至多 batchSize 行），
 *        余下批次由既有布局触发点续跑（不重造 Qt batchLayoutTimer）。
 * @details Qt 原文（qlistview.cpp:1547-1566 + 私有
 *          QListViewPrivate::doItemsLayout(int delta)，:1831-1862）：
 *          `d->resetBatchStartRow(); ... else if (!batchLayoutTimer.isActive()) {
 *               if (!d->doItemsLayout(d->batchSize)) // layout is done
 *                   d->batchLayoutTimer.start(0, this);
 *           }`
 *          ——每次 doItemsLayout 从**批起点 0** 开始，每趟至多 batchSize
 *          项；未完由定时器以 0ms 连跑。本库 [B25] 已把「趟数」消费在
 *          xlv_ensureLayout（Batched 分支按 m_layoutCursor 续跑），续跑
 *          触发点是下一次布局触发（paint/visualRect/indexAt）——本覆写
 *          只做「复位批起点 + 跑一趟」，**不建定时器**。
 * @note   可观测计数 = 探针委托 SizeHint 调用次数（每行一次）。夹具 4 行
 *         （"a"/"bb"/"ccc"/"dddd" ⇒ 15/20/25/30，行高下限 1）；Batched +
 *         batchSize=2，改视图宽令生成号变化（四行缓存全作废）。
 */
XQ_TEST(XListView, doItemsLayoutRespectsBatchSize)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    int calls0;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeMeasured(&probe, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);

    /* SinglePass：doItemsLayout 一趟全量（4 行 ⇒ 4 次委托测高）。 */
    XQ_EQ_I64(XListView_layoutMode(lv), XListViewLayoutMode_SinglePass);
    XQ_EQ_I64(probe.m_calls, 0);
    XAbstractItemView_doItemsLayout(&lv->m_base);
    XQ_EQ_I64(probe.m_calls, 4);
    XQ_EQ_I64(XListView_visualRect(lv, 3).height, 30);

    /* 切 Batched + batchSize=2；改视图宽 ⇒ 布局代际变化（缓存全量作废）。 */
    XListView_setLayoutMode(lv, XListViewLayoutMode_Batched);
    XListView_setBatchSize(lv, 2);
    XWidget_resize((XWidget*)lv, 210, 400);
    calls0 = probe.m_calls;

    /* 第一趟 doItemsLayout：复位批起点后至多 batchSize=2 行（不能一趟
     * 全量——全量会给 4 次）。 */
    XAbstractItemView_doItemsLayout(&lv->m_base);
    XQ_EQ_I64(probe.m_calls - calls0, 2);

    /* 第二趟 doItemsLayout：批起点复位后跳过已测行，推进余下两行。 */
    XAbstractItemView_doItemsLayout(&lv->m_base);
    XQ_EQ_I64(probe.m_calls - calls0, 4);
    /* 布局已跑完：末行取委托测高 30（未测时是槽位高 1）。 */
    XQ_EQ_I64(XListView_visualRect(lv, 3).height, 30);

    /* 再跑一趟 doItemsLayout：缓存全部命中 ⇒ 零新测量（幂等，不重复
     * 调委托）。 */
    XAbstractItemView_doItemsLayout(&lv->m_base);
    XQ_EQ_I64(probe.m_calls - calls0, 4);
    XQ_EQ_I64(XListView_visualRect(lv, 3).height, 30);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief 派生宿主（XListWidget）自带槽位几何：uniformItemSizes / 委托
 *        测高**不干预**宿主条目矩形（与 XTreeView 的 xtv_isBareTreeView
 *        分型同理——两套几何混用会点击错行）。
 */
XQ_TEST(XListWidget, uniformItemSizesDoesNotChangeHostGeometry)
{
    XListWidget* lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XRect before[3];
    XRect after[3];
    int i;
    XQ_REQUIRE(lw != NULL);
    XListWidget_addItem_2(lw, "a");
    XListWidget_addItem_2(lw, "bb");
    XListWidget_addItem_2(lw, "ccc");
    XWidget_resize((XWidget*)lw, 200, 200);
    for (i = 0; i < 3; ++i) before[i] = XListWidget_visualItemRect(lw, i);
    XListView_setUniformItemSizes(&lw->m_base, true);
    XQ_CHECK(XListView_uniformItemSizes(&lw->m_base));
    for (i = 0; i < 3; ++i) {
        after[i] = XListWidget_visualItemRect(lw, i);
        XQ_EQ_I64(after[i].x, before[i].x);
        XQ_EQ_I64(after[i].y, before[i].y);
        XQ_EQ_I64(after[i].width, before[i].width);
        XQ_EQ_I64(after[i].height, before[i].height);
    }
    XClassDelete((XClass*)lw);
}

/**
 * @brief      隐藏行**零占高** ⇒ 滚动范围随之收缩（Qt 口径）。
 * @details    对标 Qt QListView：隐藏行的 flowPosition **不前进**
 *             （qlistview.cpp:2604-2606 / :2646-2651）⇒ contentsSize 收缩、
 *             滚动条最大值变小。本库此前只更新重绘、内容高仍按
 *             `模型行数 × 槽位高` 算 ⇒ **隐藏一行后滚动范围不变，
 *             末尾多出一段空白**（矩阵该行记为缺口）。
 * @note       〔2026-11-21 补〕内容高改为按可见行数算（`xlv_visibleRows`），
 *             且 `setRowHidden` / reset 覆写都置布局脏 ⇒ 下一趟布局刷新
 *             滚动范围。本用例用 grab 触发一趟绘制（绘制内含布局趟），
 *             再读垂直滚动条最大值。
 */
XQ_TEST(XListView, hiddenRowsShrinkScrollRange)
{
    XListView* lv = xqLv_makeList(10, true);
    XAbstractItemModel* m;
    XScrollBar* vsb;
    XImage* img;
    int before;
    int after;
    XQ_REQUIRE(lv != NULL);
    m = XAbstractItemView_model(&lv->m_base);
    XQ_REQUIRE(m != NULL);

    XWidget_resize((XWidget*)lv, 120, 100);   /* 视口小于内容 ⇒ 有滚动范围 */
    XWidget_show((XWidget*)lv);
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)lv);
    XQ_REQUIRE(vsb != NULL);

    /* 一趟绘制 → 布局就位 → 滚动范围按 10 行算。 */
    img = XWidget_grab((XWidget*)lv);
    XQ_REQUIRE(img != NULL);
    XClassDelete((XClass*)img);
    before = XScrollBar_maximum(vsb);
    XQ_CHECK(before > 0);

    /* 隐藏一行 ⇒ 可见行 9 ⇒ 滚动范围应减少恰好一个槽位高（24px，无 spacing）。 */
    XListView_setRowHidden(lv, 3, true);
    img = XWidget_grab((XWidget*)lv);
    XQ_REQUIRE(img != NULL);
    XClassDelete((XClass*)img);
    after = XScrollBar_maximum(vsb);
    XQ_EQ_I64(before - after, 24);

    /* 取消隐藏 ⇒ 范围回到原值。 */
    XListView_setRowHidden(lv, 3, false);
    img = XWidget_grab((XWidget*)lv);
    XQ_REQUIRE(img != NULL);
    XClassDelete((XClass*)img);
    XQ_EQ_I64(XScrollBar_maximum(vsb), before);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/* ==================== wordWrap 真换行（Qt 6.8.3 口径） ==================== */

/** @brief 渲染列表视图，量出**文本墨迹的竖直跨度**（像素；无墨迹返回 0）。
 *  @details 用深色像素（RGB 之和 < 300）圈出文本行；行分隔线（0xDDDDDD，
 *           和为 663）与白底不计入 ⇒ 量到的就是文本本身的高度。
 *  @param lv 目标视图。
 *  @param w 渲染宽。
 *  @param h 渲染高。
 *  @return 墨迹竖直跨度（像素）。
 */
static int xqLv_textBandHeight(XListView* lv, int w, int h)
{
    XImage* img;
    int minY = -1;
    int maxY = -1;
    int x;
    int y;
    if (!lv) return 0;
    img = XWidget_grab((XWidget*)lv);
    if (!img) return 0;
    for (y = 0; y < h; ++y) {
        for (x = 0; x < w; ++x) {
            uint32_t px = XImage_pixel(img, x, y);
            unsigned r = (px >> 16) & 0xFFu;
            unsigned g = (px >> 8) & 0xFFu;
            unsigned b = px & 0xFFu;
            if (r + g + b < 300u) {
                if (minY < 0) minY = y;
                maxY = y;
                break;
            }
        }
    }
    XClassDelete((XClass*)img);
    return (minY < 0) ? 0 : (maxY - minY + 1);
}

/** @brief wordWrap：行高装得下 ⇒ 文本换到第二行（多行可见）；装不下 ⇒
 *        按 rect.height 截行 + 末可见行省略号（[LISTWRAP 2026-12-10]
 *        对齐缺省链 calculateElidedText）。
 *
 *  @details Qt 6.8.3 真值：
 *           - `QListView::wordWrap` 文档（qlistview.cpp:1671-1684）：换行
 *             **不扩行高**——"the cell will not be expanded to make room for
 *             the text. It will print ellipsis for text that cannot be
 *             shown"；
 *           - 缺省链委托侧（QCommonStylePrivate::calculateElidedText，
 *             qcommonstyle.cpp:889-962）：按可见高度截行，末可见行
 *             `text += QChar(0x2026)` 后按 textElideMode 省略（:944-947），
 *             其后的行不画（:960-961）。
 *           ⇒ 本库同款（XItemDelegate_drawText 的 WrapText 分支，
 *             [LISTWRAP 2026-12-10] 截行+省略号）：
 *             高行（60px）⇒ 整段换行逐行全画（跨度 > 单行）；低行
 *             （24px 缺省）⇒ 墨带止于第 1 行（第 1 行带省略号、其后
 *             行不画）。
 *           [订正 2026-12-10] 旧注释「装不下 ⇒ 整段退化为单行省略
 *           （xlv_drawWrappedRowText）」描述的绘制路径已不存在（行为
 *           收敛进 XItemDelegate_drawText 后该函数已删）；断言本身保留
 *           ——③ 的「低行墨带 ≤ 单行 +2」在新口径下同样成立，且正好
 *           杀死改造前「第二行腰斩、墨带顶到条目底」的旧行为。
 */
XQ_TEST(XListView, wordWrapWrapsOnlyWhenRowHeightFits)
{
    XListView* lv = XListView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    int hTall;
    int hNarrow;
    int hNoWrap;
    XQ_REQUIRE(lv != NULL && m != NULL);

    XAbstractItemModel_setDimension(m, 1, 1);
    XAbstractItemModel_setData_2(m, 0, 0,
                                 "alpha bravo charlie delta echo foxtrot golf");
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XWidget_resize((XWidget*)lv, 120, 90);
    XWidget_show((XWidget*)lv);

    /* ① 高行 + 换行开 ⇒ 两行可见（墨迹跨度显著大于单行）。 */
    XListView_setRowHeight(lv, 60);
    XListView_setWordWrap(lv, true);
    hTall = xqLv_textBandHeight(lv, 120, 90);
    XQ_CHECK_MSG(hTall > 0, "换行开启后应有文本墨迹");

    /* ② 同样高行、换行关 ⇒ 单行省略（跨度更小）。 */
    XListView_setWordWrap(lv, false);
    hNoWrap = xqLv_textBandHeight(lv, 120, 90);
    XQ_CHECK_MSG(hNoWrap > 0, "关闭换行后应有文本墨迹");
    XQ_CHECK_MSG(hTall > hNoWrap,
                 "高行下换行应比单行省略画出更多竖直跨度（换行真生效）");

    /* ③ 低行（缺省 24px）+ 换行开 ⇒ **不扩行高**，装不下 ⇒ 截行：
       第 1 行带省略号、其后行不画（[LISTWRAP 2026-12-10]）⇒ 墨带与
       关闭换行同款（都止于单行）。 */
    XListView_setRowHeight(lv, 24);
    XListView_setWordWrap(lv, true);
    hNarrow = xqLv_textBandHeight(lv, 120, 90);
    XQ_CHECK_MSG(hNarrow > 0, "低行下应有文本墨迹");
    XQ_CHECK_MSG(hNarrow <= hNoWrap + 2,
                 "行高装不下时退化为单行省略（不扩行高，同 Qt）");

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/* ==================== [L4717 2026-12-01] 换行像素口径（textMargin） ==================== */

/** @brief 换行可用宽的每侧内缩（与实现同源）＝ PM_FocusFrameHMargin + 1。
 *  @details [L4717 2026-12-01] 对标 qitemdelegate.cpp:619-620 的
 *           textMargin 算式；X 框架该度量缺省 dpiScaled(2)
 *           （XCommonStyle.c:4520-4521，+1 先例 :4609）⇒ 每侧 3px、
 *           换行可用宽 = rect − 6（旧口径每侧 4 = rect − 8）。 */
static int xqLv_wrapHMargin(void)
{
    XStyle* style = XStyle_defaultStyle();
    int pm = style ? XStyle_pixelMetric_base(style,
                                            XStylePM_FocusFrameHMargin, NULL)
                   : 0;
    return (pm > 0 ? pm : 2) + 1;
}

/** @brief 首行墨带取证：返回首墨扫描行 y 与该带内最右墨像素 x。
 *  @details 墨判据与 xqLv_textBandHeight 同款（r+g+b<300）；带 = 连续
 *           有墨扫描行，首带 = 换行文本第 1 行（低行高被条目矩形裁剪时
 *           整图只有第 1 行）。取不到墨返回 false。 */
static bool xqLv_firstInkBand(const XImage* img, int w, int h,
                              int* minYOut, int* band0MaxXOut)
{
    int y;
    int bandEnd = -1;
    int maxX = -1;
    int minY = -1;
    if (!img) return false;
    for (y = 0; y < h; ++y) {
        int x;
        bool ink = false;
        for (x = 0; x < w; ++x) {
            uint32_t px = XImage_pixel(img, x, y);
            unsigned r = (px >> 16) & 0xFFu;
            unsigned g = (px >> 8) & 0xFFu;
            unsigned b = px & 0xFFu;
            if (r + g + b < 300u) {
                ink = true;
                if (x > maxX) maxX = x;
            }
        }
        if (ink) {
            if (minY < 0) minY = y;
            bandEnd = y;
        } else if (minY >= 0) {
            break;   /* 首带闭合（本扫描行无墨） */
        }
    }
    if (minY < 0 || maxX < 0) return false;
    (void)bandEnd;
    if (minYOut) *minYOut = minY;
    if (band0MaxXOut) *band0MaxXOut = maxX;
    return true;
}

/* ==================== wordWrap 溢出：截行 + 末可见行省略号 ==================== */

/**
 * @brief wordWrap 溢出（行高装不下整段）：末可见行打省略号、其后行不画。
 *
 *  @details [LISTWRAP 2026-12-10] Qt 6.8.3 真值（QListView::wordWrap
 *           文档，qlistview.cpp:1671-1684）："It will print ellipsis for
 *           text that cannot be shown"。缺省链实现 =
 *           QCommonStylePrivate::calculateElidedText
 *           （qcommonstyle.cpp:889-962）：按可见高度截行，末可见行
 *           `text += QChar(0x2026)` 后按 textElideMode 省略（:944-947），
 *           其后的行不再画（below visible text, can stop，:960-961）。
 *           改造前旧行为：整段逐行落墨，第二行被条目矩形裁剪「腰斩」
 *           （上半截字形墨迹）且无省略号。
 *           取证口径（不 show，grab 走同步重绘恒新帧，同
 *           wordWrapNarrowColumnBreaksAtTextMargin 的纪律）：文本 = 3 组
 *           k 个 'M'（空格分隔），可用宽 = 组宽 wk + 省略号宽 ellW + 3
 *           ⇒ 组 + 省略号整行装得下（省略号不被二次截断、恒画在组宽
 *           之外），而两组加空格装不下 ⇒ 每行恰一组、共 3 行。
 *           [订正 2026-12-10] 「每行恰一组」的守卫不变量 = **两组加
 *           空格装不进可用宽**（spaceW + wk > ellW + 3 ⇔
 *           2wk + spaceW > 可用宽）：换行布局按**词原子**整词摆放
 *           （XTextLayout_scanWord 原子尾判溢出，词内不判）⇒ 空格 +
 *           单字形落进余量无害——旧守卫 spaceW + glyphW > ellW + 3 把
 *           「不拆词」错当「不进字」，在本机实字库（U+2026=16、
 *           'M'=13、空格=4 ⇒ 17 ≤ 19）上恒假、测试被前提误杀。
 *           ① 矮行（lineH+6，装不下 3 行）：整图墨带必须止于第 1 行
 *              （band ≤ lineH+2；旧行为第二行腰斩把墨带顶到条目底
 *              lineH+6，此断言杀之）；且第 1 行右缘墨必须越过 k 个 'M'
 *              的组宽右缘 +1（省略号墨迹；旧行为无省略号、右缘 = 组宽
 *              内，杀之）。
 *           ② 高行（3×lineH+4，整段装得下）：墨带 ≥ 2×lineH+2（多行
 *              可见，杀「整段退化单行」的旧口径）；且第 1 行右缘墨
 *              ≤ 组宽 + 1（装得下不打省略号，杀「恒打省略号」的偷懒
 *              实现；前提 ellW ≥ 4 保证省略号墨迹可越过该上限）。
 */
XQ_TEST(XListView, wordWrapOverflowElidesLastVisibleLine)
{
    XListView* lv = XListView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XFont viewFont;
    char word[128];
    char group[48];
    int inset;
    int lineH;
    int ellW2026;
    int ellW;
    int glyphW;
    int spaceW;
    int k = 0;
    int wk = 0;
    int W;
    int i;
    XQ_REQUIRE(lv != NULL && m != NULL);
    inset = xqLv_wrapHMargin();
    viewFont = XWidget_font((XWidget*)lv);
    lineH = XPainter_textHeight(&viewFont);

    /* 省略号字形宽（镜像 XCommonStyle_elideText 的缺字回退：U+2026 测
       不出宽时回退 "..."）。断言前提：字形宽 ≥ 4（省略号墨迹必须既能
       越过「无省略号」右缘 +1 的下限，也能越过「装得下不打省略号」
       组宽 +1 的上限）。 */
    ellW2026 = XPainter_textWidth(&viewFont, "\xe2\x80\xa6");
    if (ellW2026 > 0)
        ellW = ellW2026;
    else
        ellW = XPainter_textWidth(&viewFont, "...");
    XQ_CHECK_MSG(ellW >= 4,
                 "测试前提：省略号字形宽应可辨（U+2026宽=%d 回退宽=%d）",
                 ellW2026, ellW);
    glyphW = XPainter_textWidth(&viewFont, "M");
    spaceW = XPainter_textWidth(&viewFont, " ");
    (void)glyphW;   /* [订正 2026-12-10] 守卫不再依赖单字形宽（见上）。 */

    /* 取 k：组宽 ≥ 24 且可用宽（wk+ellW+3）加两侧内缩 ≤ 200。 */
    for (i = 4; i <= 40 && k == 0; ++i) {
        int wi;
        XMemset(group, 0, sizeof(group));
        XMemset(group, 'M', (size_t)i);
        wi = XPainter_textWidth(&viewFont, group);
        if (wi >= 24 && wi + ellW + 3 + 2 * inset <= 200) {
            k = i;
            wk = wi;
        }
    }
    XQ_CHECK_MSG(k > 0 && wk >= 24,
                 "测试前提：应能取到组宽（k=%d wk=%d）", k, wk);
    XQ_CHECK_MSG(lineH >= 10,
                 "测试前提：行高 lineH=%d 应大于 6（矮行 lineH+6 必须"
                 "装不下第 2 行）", lineH);
    /* [订正 2026-12-10] 「每行恰一组」的真不变量 = 两组加空格装不进
     * 可用宽（2wk + spaceW > wk + ellW + 3）。词级原子不拆词 ⇒
     * 「空格+单字形」落进余量（17 ≤ 19）不产生跨组并置行。 */
    XQ_CHECK_MSG(spaceW + wk > ellW + 3,
                 "测试前提：两组加空格应装不进可用宽"
                 "（space=%d 组宽=%d ell=%d，保证每行恰一组）",
                 spaceW, wk, ellW);
    if (k == 0 || ellW < 4 || lineH < 10 ||
        spaceW + wk <= ellW + 3) {
        XClassDelete((XClass*)lv);
        XClassDelete((XClass*)m);
        return;
    }

    /* 文本 = 3 组 k 个 'M'，空格分隔；可用宽 = wk + ellW + 3。 */
    XMemset(group, 0, sizeof(group));
    XMemset(group, 'M', (size_t)k);
    XSnprintf(word, sizeof(word), "%s %s %s", group, group, group);
    XAbstractItemModel_setDimension(m, 1, 1);
    XAbstractItemModel_setData_2(m, 0, 0, word);
    XAbstractItemView_setModel_base(&lv->m_base, m);
    W = wk + ellW + 3 + 2 * inset;
    XWidget_resize((XWidget*)lv, W, 90);

    /* ① 矮行（lineH+6）：装不下 3 行 -> 截行 + 第 1 行省略号。 */
    XListView_setRowHeight(lv, lineH + 6);
    XListView_setWordWrap(lv, true);
    {
        XImage* img = XWidget_grab((XWidget*)lv);
        int band;
        int minY = -1;
        int maxX = -1;
        XQ_REQUIRE(img != NULL);
        band = xqLv_textBandHeight(lv, W, 90);
        XQ_CHECK_MSG(band > 0, "溢出换行应出墨");
        XQ_CHECK_MSG(band <= lineH + 2,
                     "行高装不下时墨带应止于第 1 行（band=%d 上限=%d；"
                     "旧行为第二行腰斩把墨带顶到条目底 %d）",
                     band, lineH + 2, lineH + 6);
        if (xqLv_firstInkBand(img, W, 90, &minY, &maxX)) {
            XQ_CHECK_MSG(maxX >= inset + wk + 1,
                         "第 1 行右缘应带省略号墨迹（maxX=%d 组宽右缘=%d）",
                         maxX, inset + wk);
        } else {
            XQ_CHECK_MSG(false, "溢出换行首行应出墨");
        }
        XClassDelete((XClass*)img);
    }

    /* ② 高行（3×lineH+4）：整段装得下 -> 逐行全画、无省略号。 */
    XListView_setRowHeight(lv, 3 * lineH + 4);
    XWidget_update((XWidget*)lv);
    {
        XImage* img = XWidget_grab((XWidget*)lv);
        int band;
        int minY = -1;
        int maxX = -1;
        XQ_REQUIRE(img != NULL);
        band = xqLv_textBandHeight(lv, W, 90);
        XQ_CHECK_MSG(band >= 2 * lineH + 2,
                     "高行装得下时应画出多行墨带（band=%d 下限=%d）",
                     band, 2 * lineH + 2);
        if (xqLv_firstInkBand(img, W, 90, &minY, &maxX)) {
            XQ_CHECK_MSG(maxX <= inset + wk + 1,
                         "装得下时第 1 行不得带省略号（maxX=%d 上限=%d）",
                         maxX, inset + wk + 1);
        } else {
            XQ_CHECK_MSG(false, "高行换行应出墨");
        }
        XClassDelete((XClass*)img);
    }

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/**
 * @brief 窄列换行的**断行位置**随 textMargin 内缩口径位移 + 换行路径
 *        竖直**顶对齐**（缺省剔除 VCENTER）。
 * @details [L4717 2026-12-01] 对标 qitemdelegate.cpp:619-620：
 *          `textMargin = pixelMetric(PM_FocusFrameHMargin) + 1`，
 *          `textRect = rect.adjusted(textMargin, 0, -textMargin, 0)` ⇒
 *          换行可用宽 = rect − 2×(2+1) = rect − 6（每侧 3px）。X 旧口径
 *          每侧 4（XITEMDELEGATE_TEXT_HMARGIN）= rect − 8，差 1px/侧。
 *
 *          ① **断行位置**取证（模式 = WrapAtWordBoundaryOrAnywhere，
 *          无空格长词按字形任意断）：在测试内用**同一字体链**实测 'M'
 *          前缀推进宽 w_i，取槽宽 = w_k + 7 ⇒ 新口径可用宽 w_k+1 ≥ w_k
 *          （第 k 个字形收进第 1 行）、旧口径可用宽 w_k−1 < w_k（第 1 行
 *          少一个字形）⇒ 首行墨右缘必须越过旧口径天花板（差 ≥ 一个
 *          字形 advance−slack，字形级 ~8-16px，抗锯齿余量 2px 可辨）。
 *          摘接线（回 4/侧）即红。
 *
 *          ①-2 **行高必须 ≥ 两行**（[LISTWRAP 2026-12-10 订正]）：同批
 *          换行溢出口径（XItemDelegate_drawText WrapText 分支）落地后，
 *          「行高只装一行」的首行就是**末可见行** → 拼上 U+2026 再按
 *          textElideMode 省略到可用宽（Qt calculateElidedText 同判，
 *          qcommonstyle.cpp:889-962：viewItemTextLayout 的 maxHeight=
 *          textRect.height ⇒ lastVisibleLine=0，:944-947 截行省略）——
 *          首行墨右缘被省略截短到「MM…」，textMargin 断行位置探针被
 *          省略号污染（缺省行高 24 实测 maxX=43 ≤ 旧口径天花板 44）。
 *          故行高取 2×lineH+4（两整行可见 ⇒ 首行不是末可见行、原样
 *          落墨），断言本身不变：maxX 仍必须越过旧口径天花板（4/侧
 *          首行只装 k−1 字形，模拟复算 ink≈41 ≤ 天花板 44，摘接线即红）。
 *
 *          ② **竖直顶对齐**：Qt 换行路径缺省不竖直居中——displayAlignment
 *          的缺省 VCENTER 在基类 initViewItemOption 写入
 *          （qabstractitemview.cpp:3916-3917），换行分支按任务书口径剔除
 *          缺省 VCENTER 位后无竖直位 ⇒ y 不调整落 rect.y 顶对齐
 *          （qstyle.cpp:2171-2187 alignedRect 无竖直位 y 不调整）；用户
 *          显式 TextAlignmentRole 的 VCenter/Bottom 保留。此前缺省
 *          flags 已含 VCENTER ⇒ 高行内文本垂直居中（60px 行 ≈ y+18 起
 *          笔）。矮行（≈行高）下两种口径重合，高行才可辨。
 * @note    取证纪律：视图**不 show**——XWidget_show 会种下后备存储，
 *          后续 XWidget_grab 走「路径 1 深拷贝」拿到陈旧帧（本轮实测：
 *          show 后第二段 grab 拿到第一段的旧帧，判据全失效）；不 show
 *          的顶层每次 grab 走「路径 2 同步重绘」恒新帧（同
 *          XTableViewWrapAlignTest 的取证套路）。
 */
XQ_TEST(XListView, wordWrapNarrowColumnBreaksAtTextMargin)
{
    XListView* lv = XListView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XFont viewFont;
    char word[80];
    char prefix[80];
    int inset;
    int lineH;
    int rowH;
    int i;
    int k = 0;
    int wk = 0;
    int wPrev = 0;
    XQ_REQUIRE(lv != NULL && m != NULL);
    inset = xqLv_wrapHMargin();
    viewFont = XWidget_font((XWidget*)lv);
    lineH = XPainter_textHeight(&viewFont);
    rowH = 2 * lineH + 4;   /* ≥ 两整行可见 ⇒ 首行不是末可见行（见①-2）。 */

    /* ① 窄列断行位置：找 k 使槽宽 = w_k + 7（k≥4，槽宽 ≤ 200）。 */
    for (i = 4; i <= 40 && k == 0; ++i) {
        int wi;
        XMemset(prefix, 0, sizeof(prefix));
        XMemset(prefix, 'M', (size_t)i);
        wi = XPainter_textWidth(&viewFont, prefix);
        if (wi >= 24 && wi + 7 <= 200) {
            k = i;
            wk = wi;
        }
    }
    if (k == 0 || wk <= 0) {
        XQ_CHECK_MSG(false,
                     "测试前提：应能取到前缀推进宽（k=%d wk=%d）", k, wk);
        XClassDelete((XClass*)lv);
        XClassDelete((XClass*)m);
        return;
    }
    {
        char prev[80];
        XMemset(prev, 0, sizeof(prev));
        XMemset(prev, 'M', (size_t)(k - 1));
        wPrev = XPainter_textWidth(&viewFont, prev);
    }
    if (!(wPrev > 0 && wk > wPrev)) {
        XQ_CHECK_MSG(false,
                     "测试前提：前缀宽须随长度增长（wPrev=%d wk=%d)",
                     wPrev, wk);
        XClassDelete((XClass*)lv);
        XClassDelete((XClass*)m);
        return;
    }

    /* 文本 = 3k+2 个 'M'（无空格长词 ⇒ WordBoundaryOrAnywhere 逐字形断）。 */
    XMemset(word, 0, sizeof(word));
    XMemset(word, 'M', (size_t)(3 * k + 2));
    XAbstractItemModel_setDimension(m, 1, 1);
    XAbstractItemModel_setData_2(m, 0, 0, word);
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XWidget_resize((XWidget*)lv, wk + 7, 90);
    XListView_setRowHeight(lv, rowH);
    XListView_setWordWrap(lv, true);
    {
        XImage* img = XWidget_grab((XWidget*)lv);
        int minY = -1;
        int maxX = -1;
        XQ_REQUIRE(img != NULL);
        if (xqLv_firstInkBand(img, wk + 7, rowH, &minY, &maxX)) {
            /* 首行墨右缘越过「旧口径（4/侧）天花板」= 第 k 个字形收进
               第 1 行（新口径 rect−6）。旧口径首行只有 k−1 字形，
               墨右缘 ≤ inset+wPrev+2（抗锯齿余量）⇒ 摘接线即红。 */
            XQ_CHECK_MSG(maxX > inset + wPrev + 2,
                         "断行位置应随 textMargin=3px/侧 收进第 %d 个字形"
                         "（maxX=%d 天花板=%d wk=%d wPrev=%d inset=%d）",
                         k, maxX, inset + wPrev + 2, wk, wPrev, inset);
            /* 防溢出：首行墨不得越过新口径右缘 + 余量。 */
            XQ_CHECK_MSG(maxX <= inset + wk + 3,
                         "首行墨右缘不得越过新可用宽右缘"
                         "（maxX=%d 上限=%d）", maxX, inset + wk + 3);
        } else {
            XQ_CHECK_MSG(false,
                         "窄列换行应出墨（行高 %d 内首行可见）", rowH);
        }
        XClassDelete((XClass*)img);
    }

    /* ② 换行竖直顶对齐：单行短文本 + 60px 高行 ⇒ 墨迹起于行顶（非居中）。
     *    文本必须单行装下（totalH ≈ 24 < 60 才有居中偏移 ≈18 可辨；
     *    多行装不下时居中偏移变负、两种口径都贴顶，判据失效）。 */
    XAbstractItemModel_setData_2(m, 0, 0, "aa");
    XListView_setRowHeight(lv, 60);
    XWidget_update((XWidget*)lv);
    {
        XImage* img = XWidget_grab((XWidget*)lv);
        int minY = -1;
        int maxX = -1;
        XQ_REQUIRE(img != NULL);
        if (xqLv_firstInkBand(img, wk + 7, 60, &minY, &maxX)) {
            /* 顶对齐：首墨行落在行顶内（居中 ≈ y+18~21，顶 ≈ y+2~6）。 */
            XQ_CHECK_MSG(minY < 15,
                         "换行文本缺省应顶对齐（首墨行 y=%d，居中口径 ≈18+）",
                         minY);
        } else {
            XQ_CHECK_MSG(false, "高行换行应出墨");
        }
        XClassDelete((XClass*)img);
    }

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/* ==================== 交替底色的可见行奇偶（2026-11-21） ==================== */

/**
 * @brief 取**第 band 个可见行**的背景像素（行带左侧 x=1，避开文本）。
 * @param lv 目标列表视图。
 * @param band 可见行序号（0 = 第一个可见行）。
 * @param rowH 行高（像素；缺省 24）。
 * @return ARGB32 像素；取不到返回 0。
 */
static uint32_t xqLv_visibleBandPixel(XListView* lv, int band, int rowH)
{
    XImage* img;
    uint32_t px = 0;
    if (!lv) return 0;
    img = XWidget_grab((XWidget*)lv);
    if (!img) return 0;
    {
        int y = band * rowH + rowH / 2;
        if (y >= 0 && y < XImage_height(img) && 1 < XImage_width(img))
            px = XImage_pixel(img, 1, y);
    }
    XClassDelete((XClass*)img);
    return px;
}

/**
 * @brief      交替底色的奇偶按**可见行**计（隐藏行不占位）。
 * @details    对标 Qt 6.8 `QListView::paintEvent`（qlistview.cpp:1052-1074）：
 *             Qt 用**running toggle**（每画一行翻一次）并对「隐藏行造成的间隔」
 *             做补偿（gap 循环对每个非隐藏行翻一次）⇒ 等价于**可见行序号 & 1**
 *             ⇒ **条纹跟着位置走**：隐藏一行后，第 0/1 个可见行的底色与隐藏前
 *             相同。此前 X 用**模型行号** `row & 1` ⇒ 隐藏一行会把后续条纹
 *             整体挪一位（与 Qt 不一致）。本用例按**可见行带**取像素比对。
 */
XQ_TEST(XListView, alternatingRowColorsUseVisibleRowParity)
{
    XListView* lv = xqLv_makeList(4, false);
    XAbstractItemModel* m;
    uint32_t before0;
    uint32_t before1;
    uint32_t after0;
    uint32_t after1;
    XQ_REQUIRE(lv != NULL);
    m = XAbstractItemView_model(&lv->m_base);
    XQ_REQUIRE(m != NULL);
    XAbstractItemModel_setData_2(m, 0, 0, "r0");
    XAbstractItemModel_setData_2(m, 1, 0, "r1");
    XAbstractItemModel_setData_2(m, 2, 0, "r2");
    XAbstractItemModel_setData_2(m, 3, 0, "r3");

    XWidget_resize((XWidget*)lv, 120, 120);
    XWidget_show((XWidget*)lv);
    XAbstractItemView_setAlternatingRowColors(&lv->m_base, true);

    /* 缺省：可见行 [0,1,2,3] ⇒ 奇偶 [0,1,0,1] ⇒ 第 0/1 个可见行底色不同。 */
    before0 = xqLv_visibleBandPixel(lv, 0, 24);
    before1 = xqLv_visibleBandPixel(lv, 1, 24);
    XQ_CHECK(before0 != 0 && before1 != 0);
    XQ_CHECK_MSG(before0 != before1, "相邻可见行的交替底色应不同");

    /* 隐藏第 0 行 ⇒ 可见行 [1,2,3] ⇒ 奇偶仍 [0,1,0] ⇒ **第 0/1 个可见行
     * 的底色不变**（条纹跟位置走）；旧口径（模型行号）下会整体翻转 ⇒
     * 本用例即其反证。 */
    XListView_setRowHidden(lv, 0, true);
    after0 = xqLv_visibleBandPixel(lv, 0, 24);
    after1 = xqLv_visibleBandPixel(lv, 1, 24);
    XQ_CHECK(after0 != 0 && after1 != 0);
    XQ_CHECK_MSG(after0 == before0 && after1 == before1,
                 "隐藏一行后交替底色按可见行奇偶（条纹跟位置走，同 Qt）");

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/* ==================== resizeMode 真消费（state-only 复核 2026-11-21） ==================== */

XCLASS_DEFINE_BEGING(XQLvResizeDelegate)
XCLASS_DEFINE_EXTEND_END(XQLvResizeDelegate, XItemDelegate)

/** @brief 视口高相关测高探针：条目高 = 10 + 视口高/10（行高下限置 1 免掩盖）。
 *  @details 用于观测「纯高度 resize 是否令尺寸缓存作废并重测」——只有
 *           resizeMode=Adjust 时布局生成号纳入视图高，才会触发重测。 */
typedef struct XQLvResizeDelegate
{
    XItemDelegate m_base;   /**< 基类；必须是第一个。 */
    int m_calls;            /**< SizeHint 调用次数。 */
} XQLvResizeDelegate;

static XSize xqLv_resizeSizeHint(XItemDelegate* self, XStyleOptionViewItem* option,
                                 XAbstractItemView* view, int row, int col)
{
    XQLvResizeDelegate* probe = (XQLvResizeDelegate*)self;
    int vh = view ? XWidget_height((XWidget*)view) : 0;
    (void)option;
    (void)row;
    (void)col;
    if (probe) ++probe->m_calls;
    return (XSize){ 20, 10 + vh / 10 };
}

static XVtable* XQLvResizeDelegate_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQLvResizeDelegate)
    XVTABLE_INHERIT_XCLASS(XItemDelegate);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_SizeHint, xqLv_resizeSizeHint);
    return XVTABLE_DEFAULT;
}

static void xqLv_resizeDelegateInit(XQLvResizeDelegate* self)
{
    if (!self) return;
    XItemDelegate_init(&self->m_base);
    XClassSetVtable(self, XQLvResizeDelegate);
    self->m_calls = 0;
}

/** @brief resizeMode=Adjust 时纯高度变化触发条目重测；Fixed 时不重测。
 *  @details 对标 Qt 6.8 QListView::resizeEvent（qlistview.cpp:831-854）
 *           原文条件 `state()==NoState && d->resizeMode==Adjust &&
 *           flowDimensionChanged` ⇒ 沿流维（本库恒 TopToBottom ⇒ 视口高）
 *           resize 才延迟重排。XGui 同步布局无定时器，改由布局生成号把
 *           视图高（仅 Adjust 纳入）折算成「下一次布局触发必重跑」。
 *           本机 Qt 6.8.3 offscreen 探针实测：同尺寸序列下 Fixed 的重测
 *           调用 6 次、Adjust 15 次 ⇒ Adjust 确实多走重排路径。
 *           断言：① Fixed 纯高度变化不重测；② 切 Adjust 立即按新高度重测；
 *           ③ Adjust 下再次纯高度变化继续重测（调用数增长、行高改变）。
 */
XQ_TEST(XListView, resizeModeAdjustRemeasuresOnHeightResize)
{
    XQLvResizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m;
    int hAt100;
    int hAt300;
    int calls0;

    xqLv_resizeDelegateInit(&probe);
    lv = XListView_create(NULL, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(lv != NULL && m != NULL);

    XAbstractItemModel_setDimension(m, 4, 1);
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XAbstractItemView_setItemDelegate(&lv->m_base, &probe.m_base);
    XListView_setRowHeight(lv, 1);   /* 槽位高下限置 1，免掩盖测高。 */

    /* ① Fixed：高 100 建布局，条目高 = 10 + 100/10 = 20。 */
    XListView_setResizeMode(lv, XListViewResizeMode_Fixed);
    XWidget_resize((XWidget*)lv, 200, 100);
    hAt100 = XListView_visualRect(lv, 3).height;
    XQ_CHECK(hAt100 > 1);

    /* ② Fixed：纯高度变化（100→300）不重测，行高、调用数均不变。 */
    calls0 = probe.m_calls;
    XWidget_resize((XWidget*)lv, 200, 300);
    XQ_EQ_I64(XListView_visualRect(lv, 3).height, hAt100);
    XQ_EQ_I64(probe.m_calls - calls0, 0);

    /* ③ 切 Adjust：setter 置脏 + 生成号纳入高度 ⇒ 立即按 300 重测。 */
    XListView_setResizeMode(lv, XListViewResizeMode_Adjust);
    hAt300 = XListView_visualRect(lv, 3).height;
    XQ_CHECK_MSG(hAt300 != hAt100,
                 "切到 Adjust 应按当前视口高重测（真消费端）");

    /* ④ Adjust：再次纯高度变化（300→500）继续重测，调用增长、行高改变。 */
    calls0 = probe.m_calls;
    XWidget_resize((XWidget*)lv, 200, 500);
    XQ_CHECK_MSG(XListView_visualRect(lv, 3).height != hAt300,
                 "Adjust 模式下纯高度变化应令条目尺寸重算");
    XQ_CHECK_MSG(probe.m_calls - calls0 > 0,
                 "Adjust 模式下纯高度变化应触发委托 SizeHint 重测");

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/* ==================== 绘制面委托分派（P1 2026-11-22） ==================== */

/**
 * @brief 绘制探针委托：覆写 Paint 虚槽，记录调用次数/条目矩形/文本。
 * @details 对标 Qt 6.8 QListView::paintEvent 的逐项委托分派
 *          （qlistview.cpp:1023-1078）：视图应把每个**可见/相交**条目
 *          交给 `itemDelegateForIndex(index)->paint(painter, option,
 *          index)`，且 `option.rect = visualRect(*it)`（:1025）。
 */
XCLASS_DEFINE_BEGING(XQLvPaintDelegate)
XCLASS_DEFINE_EXTEND_END(XQLvPaintDelegate, XItemDelegate)

#define XQLV_PAINT_RECT_MAX 16

typedef struct XQLvPaintDelegate
{
    XItemDelegate m_base;   /**< 基类；必须是第一个。 */
    int m_calls;            /**< Paint 调用次数。 */
    int m_rectCount;        /**< 已记录条目矩形个数（上限 XQLV_PAINT_RECT_MAX）。 */
    XRect m_rects[XQLV_PAINT_RECT_MAX]; /**< 逐次调用的 option.rect 快照。 */
    int m_textCalls;        /**< option 携带非空显示文本的次数。 */
    int m_selectedCalls;    /**< option.state 含 Selected 的次数。 */
} XQLvPaintDelegate;

/** @brief 探针 Paint：只记录，不落墨（绘制归属取证用）。 */
static void xqLv_paintProbe(XItemDelegate* self, XPainter* painter,
                            XStyleOptionViewItem* option,
                            XAbstractItemView* view, int row, int col)
{
    XQLvPaintDelegate* probe = (XQLvPaintDelegate*)self;
    (void)painter;
    (void)view;
    (void)row;
    (void)col;
    if (!probe) return;
    ++probe->m_calls;
    if (!option) return;
    if (option->m_text && option->m_text[0] != '\0')
        ++probe->m_textCalls;
    if (option->m_base.m_state & XStyleState_Selected)
        ++probe->m_selectedCalls;
    if (probe->m_rectCount < XQLV_PAINT_RECT_MAX)
        probe->m_rects[probe->m_rectCount++] = option->m_base.m_rect;
}

static XVtable* XQLvPaintDelegate_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQLvPaintDelegate)
    XVTABLE_INHERIT_XCLASS(XItemDelegate);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_Paint, xqLv_paintProbe);
    return XVTABLE_DEFAULT;
}

/** @brief 清零探针记录（保留基类与虚表）。 */
static void xqLv_paintDelegateReset(XQLvPaintDelegate* self)
{
    if (!self) return;
    self->m_calls = 0;
    self->m_rectCount = 0;
    self->m_textCalls = 0;
    self->m_selectedCalls = 0;
    XMemset(self->m_rects, 0, sizeof(self->m_rects));
}

/** @brief 初始化绘制探针委托（栈对象；析构用 XClassDeinit）。 */
static void xqLv_paintDelegateInit(XQLvPaintDelegate* self)
{
    if (!self) return;
    XItemDelegate_init(&self->m_base);
    XClassSetVtable(self, XQLvPaintDelegate);
    xqLv_paintDelegateReset(self);
}

/** @brief 两矩形逐字段相等（条目矩形断言用）。 */
static bool xqLv_rectEquals(XRect a, XRect b)
{
    return a.x == b.x && a.y == b.y &&
           a.width == b.width && a.height == b.height;
}

/**
 * @brief 建「宿主 + 列表视图 + 单列模型」的绘制夹具。
 * @details 视图挂在宿主控件下（非顶层）⇒ `XWidget_grab` 走同步重绘路径
 *          （子控件场景），必派发真实 paintEvent，不依赖后备存储是否已
 *          存在——同 XItemDelegatePaintAlignTest 的取证夹具。
 * @param rows 模型行数（cols 恒 1）。
 * @param w    视图宽（像素）。
 * @param h    视图高（像素）。
 * @param outHost  输出宿主（**拥有**视图；调用方负责 XClassDelete）。
 * @param outModel 输出模型（视图借用；调用方负责 XClassDelete）。
 * @return 列表视图（借用宿主）；失败 NULL（失败时已释放已建对象）。
 */
static XListView* xqLv_makeHosted(int rows, int w, int h,
                                  XWidget** outHost,
                                  XAbstractItemModel** outModel)
{
    XWidget* host;
    XListView* lv;
    XAbstractItemModel* m;
    if (outHost) *outHost = NULL;
    if (outModel) *outModel = NULL;
    if (rows < 0 || w <= 0 || h <= 0) return NULL;
    host = XWidget_create(NULL, 0);
    if (!host) return NULL;
    XWidget_resize(host, w, h);
    lv = XListView_create(host, 0);
    m = XAbstractItemModel_create();
    if (!lv || !m) {
        if (m) XClassDelete((XClass*)m);
        XClassDelete((XClass*)host);
        return NULL;
    }
    XAbstractItemModel_setDimension(m, rows, 1);
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XWidget_setGeometry((XWidget*)lv, 0, 0, w, h);
    if (outHost) *outHost = host;
    if (outModel) *outModel = m;
    return lv;
}

/**
 * @brief 覆写 Paint 的委托接管条目内容绘制：可见条目逐项调用，且
 *        option.rect 与 visualRect 逐项一致（≥2 项）。
 * @details 真值：Qt 6.8 `QListView::paintEvent`（qlistview.cpp:993-1078）
 *          ——`toBeRendered` 为视口∩内容的条目集合（:1002-1003），循环内
 *          `option.rect = visualRect(*it)`（:1025），末尾
 *          `itemDelegateForIndex(*it)->paint(&painter, option, *it)`
 *          （:1078）。本库分派点在 XListView.c 的 VXListView_paintEvent：
 *          解析生效委托（行级→列级→视图默认→内建缺省），仅当其覆写
 *          Paint 虚槽时由 `XItemDelegate_paint_base` 接管条目内容。
 */
XQ_TEST(XListView, delegatePaintDispatchesVisibleItems)
{
    XWidget* host = NULL;
    XAbstractItemModel* m = NULL;
    XListView* lv;
    XQLvPaintDelegate probe;
    XImage* shot;
    XRect vr0;
    XRect vr1;

    lv = xqLv_makeHosted(2, 200, 120, &host, &m);
    XQ_REQUIRE(lv != NULL && host != NULL && m != NULL);
    XAbstractItemModel_setData_2(m, 0, 0, "alpha");
    XAbstractItemModel_setData_2(m, 1, 0, "beta");

    xqLv_paintDelegateInit(&probe);
    XAbstractItemView_setItemDelegate(&lv->m_base, &probe.m_base);
    /* 视图绘制面必须解析到这个委托（行级/列级都未设 ⇒ 回落视图默认）。 */
    XQ_CHECK(XAbstractItemView_resolveDelegate(&lv->m_base, 0, 0) ==
             &probe.m_base);
    XQ_CHECK(XItemDelegate_paintOverridden(
        XAbstractItemView_resolveDelegate(&lv->m_base, 0, 0)));

    /* 清空记录后同步重绘一次（子控件 ⇒ grab 走同步重绘路径）。 */
    xqLv_paintDelegateReset(&probe);
    shot = XWidget_grab((const XWidget*)lv);
    XQ_CHECK_PTR(shot);
    if (shot) XClassDelete((XClass*)shot);

    /* 两项都可见 ⇒ 委托被调用、逐项记录非空条目矩形、携带显示文本。 */
    XQ_CHECK_MSG(probe.m_calls >= 2,
                 "委托 Paint 调用数 %d（两项均可见，应 ≥2）", probe.m_calls);
    XQ_CHECK(probe.m_rectCount >= 2);
    XQ_CHECK(probe.m_textCalls >= 2);
    XQ_CHECK(probe.m_rects[0].width > 0 && probe.m_rects[0].height > 0);
    XQ_CHECK(probe.m_rects[1].width > 0 && probe.m_rects[1].height > 0);

    /* option.rect = visualRect（Qt qlistview.cpp:1025）。未滚动 ⇒ 视口
     * 坐标与内容坐标同值；分派点按 visualRect 算式换算后下发。 */
    vr0 = XListView_visualRect(lv, 0);
    vr1 = XListView_visualRect(lv, 1);
    XQ_CHECK_MSG(xqLv_rectEquals(probe.m_rects[0], vr0),
                 "第 0 项 option.rect 应等于 visualRect");
    XQ_CHECK_MSG(xqLv_rectEquals(probe.m_rects[1], vr1),
                 "第 1 项 option.rect 应等于 visualRect");
    /* 两项矩形不同高/同高均可，但 y 必须逐项错开（不是同一矩形复用）。 */
    XQ_CHECK_MSG(probe.m_rects[0].y != probe.m_rects[1].y,
                 "两项条目矩形应各有自己的位置");

    /* 先释放宿主（级联析构视图，视图侧不再触碰借用委托），再析构探针。 */
    XClassDelete((XClass*)host);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/**
 * @brief `setItemDelegate(NULL)` 后委托不再被调、回退既有自绘且不崩。
 * @details 解析入口在无显式委托时懒创建内建缺省委托（对标 Qt 视图恒
 *          持有缺省 QStyledItemDelegate）；缺省委托**未覆写 Paint** ⇒
 *          `XItemDelegate_paintOverridden` 为假 ⇒ 走视图既有自绘
 *          （与 XTableView 的 paintOverridden 闸同口径）。同时以文本墨迹
 *          存在证明回退路径确实落墨（不是空白/崩溃）。
 */
XQ_TEST(XListView, delegateNullFallsBackToSelfPaint)
{
    XWidget* host = NULL;
    XAbstractItemModel* m = NULL;
    XListView* lv;
    XQLvPaintDelegate probe;
    XImage* shot;
    XItemDelegate* dflt;
    int textBand;

    lv = xqLv_makeHosted(2, 200, 120, &host, &m);
    XQ_REQUIRE(lv != NULL && host != NULL && m != NULL);
    XAbstractItemModel_setData_2(m, 0, 0, "alpha");
    XAbstractItemModel_setData_2(m, 1, 0, "beta");

    xqLv_paintDelegateInit(&probe);
    XAbstractItemView_setItemDelegate(&lv->m_base, &probe.m_base);
    xqLv_paintDelegateReset(&probe);
    shot = XWidget_grab((const XWidget*)lv);
    XQ_CHECK_PTR(shot);
    if (shot) XClassDelete((XClass*)shot);
    XQ_CHECK_MSG(probe.m_calls > 0,
                 "设置自定义委托后应先被调用（实际 %d 次）", probe.m_calls);

    /* 清掉委托：解析结果回落到内建缺省委托（非 NULL、未覆写 Paint）。 */
    XAbstractItemView_setItemDelegate(&lv->m_base, NULL);
    dflt = XAbstractItemView_resolveDelegate(&lv->m_base, 0, 0);
    XQ_CHECK_PTR(dflt);
    if (dflt) XQ_CHECK(!XItemDelegate_paintOverridden(dflt));

    /* 再画一次：探针零调用、抓图成功（回退自绘不崩）。 */
    xqLv_paintDelegateReset(&probe);
    shot = XWidget_grab((const XWidget*)lv);
    XQ_CHECK_PTR(shot);
    if (shot) XClassDelete((XClass*)shot);
    XQ_EQ_I64(probe.m_calls, 0);

    /* 回退自绘确实画出文本墨迹（深色像素跨度 > 0）。 */
    textBand = xqLv_textBandHeight(lv, 200, 120);
    XQ_CHECK_MSG(textBand > 0,
                 "委托置 NULL 后应回退视图自绘并画出文本（跨度 %d）",
                 textBand);

    /* 先释放宿主（级联析构视图），再析构探针（借用委托）。 */
    XClassDelete((XClass*)host);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/**
 * @brief 委托只分派给**可见/相交**条目：滚动后视口外项不调用委托。
 * @details 真值：Qt 6.8 `QListView::paintEvent` 的待绘集合来自
 *          `intersectingSet(e->rect().translated(horizontalOffset(),
 *          verticalOffset()), false)`（qlistview.cpp:1002-1003）——只有与
 *          暴露矩形相交的条目进入委托循环。本库沿用既有行循环的视口门
 *          （`y + rowH >= offY`）与 PAINT 脏区包络判定，并在委托分派前做
 *          **严格「条目视口矩形 ∩ PAINT 脏区」相交检查**：2 项 × 24px、
 *          视口 20px 高 ⇒ 一次只有 1 项落在视口内；滚到底后第 0 项
 *          完全移出视口（其视口矩形底 ≤ 脏区顶）⇒ 委托只收到第 1 项。
 */
XQ_TEST(XListView, delegatePaintSkipsOffViewportItems)
{
    XWidget* host = NULL;
    XAbstractItemModel* m = NULL;
    XListView* lv;
    XQLvPaintDelegate probe;
    XImage* shot;
    XScrollBar* vsb;
    XRect vr0;
    XRect vr1;
    int maxScroll;

    lv = xqLv_makeHosted(2, 200, 20, &host, &m);
    XQ_REQUIRE(lv != NULL && host != NULL && m != NULL);
    XAbstractItemModel_setData_2(m, 0, 0, "alpha");
    XAbstractItemModel_setData_2(m, 1, 0, "beta");

    xqLv_paintDelegateInit(&probe);
    XAbstractItemView_setItemDelegate(&lv->m_base, &probe.m_base);

    /* 未滚动：视口 20px 只露出第 0 项（行高 24）⇒ 只分派 1 项。 */
    xqLv_paintDelegateReset(&probe);
    shot = XWidget_grab((const XWidget*)lv);
    XQ_CHECK_PTR(shot);
    if (shot) XClassDelete((XClass*)shot);
    XQ_EQ_I64(probe.m_calls, 1);
    XQ_EQ_I64(probe.m_rectCount, 1);
    vr0 = XListView_visualRect(lv, 0);
    XQ_CHECK_MSG(xqLv_rectEquals(probe.m_rects[0], vr0),
                 "未滚动时委托收到的应是第 0 项 visualRect");

    /* 滚到底：第 0 项完全移出视口 ⇒ 委托只收到第 1 项。滚动范围由
     * 首次绘制内的 xlv_updateScrollRanges 建立（内容 48 − 视口 20）。 */
    vsb = XAbstractScrollArea_verticalScrollBar(
        (const XAbstractScrollArea*)&lv->m_base);
    XQ_REQUIRE(vsb != NULL);
    maxScroll = XScrollBar_maximum(vsb);
    XQ_CHECK_MSG(maxScroll > 0, "两项内容应建立纵向滚动范围");
    XScrollBar_setValue(vsb, maxScroll);

    xqLv_paintDelegateReset(&probe);
    shot = XWidget_grab((const XWidget*)lv);
    XQ_CHECK_PTR(shot);
    if (shot) XClassDelete((XClass*)shot);
    XQ_EQ_I64(probe.m_calls, 1);
    XQ_EQ_I64(probe.m_rectCount, 1);
    vr1 = XListView_visualRect(lv, 1);
    XQ_CHECK_MSG(xqLv_rectEquals(probe.m_rects[0], vr1),
                 "滚动后委托收到的应是第 1 项 visualRect（第 0 项在视口外）");
    XQ_CHECK_MSG(probe.m_rects[0].y < 0,
                 "第 1 项应部分移出视口上缘（y<0，同 Qt visualRect）");

    /* 先释放宿主（级联析构视图），再析构探针（借用委托）。 */
    XClassDelete((XClass*)host);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/* ==================== InternalMove 拖放重排（对标 QListView::dropEvent） ==================== */

/* 拖放事件/状态机随 XWINDOWEVENT_ON 裁剪（同 XViewMimeDragAlignTest 的
 * 整文件门）：裁剪档下 XDropEvent 类型与基类重排助手均不存在。 */
#if XWINDOWEVENT_ON

/**
 * @brief 拖放测试模型：flags 带 Drag/Drop 位 + supportedDropActions 含 Move。
 *
 * @details Qt 依据：`QListView::dropEvent` 的 moveRows 分支先经
 *          `d->dropOn`（qlistview.cpp:898），而 dropOn 的动作门控是
 *          `model->supportedDropActions() & event->dropAction()`
 *          （qabstractitemview.cpp:2230，dropOn 本体 :2215-2262）；
 *          QAbstractItemModel 基类缺省 supportedDropActions 只有 CopyAction
 *          （qabstractitemmodel.cpp:2251-2257）⇒ InternalMove 要真重排，
 *          模型必须提供 Move 位（同 XViewMimeDragAlignTest 的 XQDragModel
 *          口径）。flags 的 DropEnabled 位另用于「行内」落点保持 OnItem
 *          （否则 qabstractitemview.cpp:2283-2284 会把 OnItem 降级成 Above/Below）。
 */
XCLASS_DEFINE_BEGING(XQLvDropModel)
XCLASS_DEFINE_EXTEND_END(XQLvDropModel, XAbstractItemModel)

/** @brief 最小派生模型（只重载 flags/supportedDropActions）。
 *  @details [B8B 2026-12-10] 增 m_dropEnabled 开关：DragDrop 三分判锁要
 *           分别测「无 DropEnabled（OnItem 降级/不可落）」与「有
 *           DropEnabled（OnItem 满格框）」两侧；init 缺省 1 = 既有口径
 *           （既有用例行为逐字不变）。 */
typedef struct XQLvDropModel
{
    XAbstractItemModel m_base;   /**< 基类成员；必须是第一个。 */
    int m_dropEnabled;           /**< 1 = 有效条目 flags 带 ItemIsDropEnabled。 */
} XQLvDropModel;

/** @brief flags 槽：回落父类再补 DragEnabled（m_dropEnabled 时再补
 *         DropEnabled）。 */
static int xqLvDropModel_flags(const XAbstractItemModel* self, int row,
                               int col)
{
    XQLvDropModel* d = (XQLvDropModel*)self;
    int base = XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Flags,
                             int (*)(const XAbstractItemModel*, int, int))
                   (self, row, col);
    if (base == XItemFlag_NoItemFlags) return base;
    if (!d->m_dropEnabled)
        return base | XItemFlag_ItemIsDragEnabled;
    return base | XItemFlag_ItemIsDragEnabled | XItemFlag_ItemIsDropEnabled;
}

/** @brief supportedDropActions 槽：回落父类（Copy）再补 Move 位。 */
static int xqLvDropModel_supportedDropActions(const XAbstractItemModel* self)
{
    int base = XClass_Parent(XAbstractItemModel,
                             EXAbstractItemModel_SupportedDropActions,
                             int (*)(const XAbstractItemModel*))(self);
    return base | XDropAction_MoveAction;
}

/** @brief 析构槽：回落基类。 */
static void xqLvDropModel_deinit(XQLvDropModel* self)
{
    if (!self) return;
    XClass_Parent(XAbstractItemModel, EXClass_Deinit,
                  void (*)(XAbstractItemModel*))(&self->m_base);
}

/** @brief 类初始化（符号名与 XClassSetVtable 展开一致）。 */
static XVtable* XQLvDropModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQLvDropModel)
    XVTABLE_INHERIT_XCLASS(XAbstractItemModel);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xqLvDropModel_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Flags, xqLvDropModel_flags);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_SupportedDropActions,
                             xqLvDropModel_supportedDropActions);
    return XVTABLE_DEFAULT;
}

/** @brief 栈上初始化派生模型（rows×1 列；析构用 XClassDeinit）。
 *  @param dropEnabled 条目 flags 是否带 ItemIsDropEnabled（既有用例传
 *         1 = 既有口径；B8B 三分判锁的 DropEnabled=0 侧传 0）。 */
static void xqLvDropModel_init(XQLvDropModel* self, int rows, int dropEnabled)
{
    if (!self) return;
    XAbstractItemModel_init(&self->m_base);
    XClassSetVtable(self, XQLvDropModel);
    XAbstractItemModel_setDimension(&self->m_base, rows, 1);
    self->m_dropEnabled = dropEnabled;
}

/**
 * @brief 构造拖放事件（标准模型 MIME + 空载荷）。
 *
 * @details 空载荷是刻意的：本用例只锁**视图侧**的重排判定与 moveRows 调用，
 *          不走 dropMimeData 插入路径（真 wire 载荷需求见
 *          XViewMimeDragAlignTest 的 round-trip 用例）。空载荷下
 *          `XAbstractItemModel_dropMimeData` 解码 0 条 ⇒ 返回 false
 *          （XAbstractItemModel.c:1844 `if (n <= 0) return false;`），
 *          因此"回落基类"的对照组必然 ignore、顺序不变。
 *
 * @param type      XEVENT_TYPE_DRAG_ENTER / DRAG_MOVE / DRAG_LEAVE / DROP。
 * @param x,y       控件局部坐标。
 * @param dropAct   当前放置动作（XDropAction 位）。
 * @param possible  可用动作位组合。
 * @return 新事件（调用方 XClassDelete）；失败 NULL。
 * @note 事件构造后缺省**未接受**（XDropEvent_init 对齐 QDropEvent 构造尾
 *       ignore()，qevent.cpp:3052）。
 */
static XDropEvent* xqLv_makeDropEvent(int type, int x, int y, int dropAct,
                                      int possible)
{
    XPoint pos;
    XPoint gpos;
    XString* m;
    XByteArray* d;
    XDropEvent* ev;
    XPoint_init(&pos, x, y);
    XPoint_init(&gpos, x, y);
    m = XString_create_utf8("application/x-qabstractitemmodeldatalist");
    d = XByteArray_create_with_data("", 0);
    if (!m || !d) {
        if (m) XClassDelete((XClass*)m);
        if (d) XClassDelete((XClass*)d);
        return NULL;
    }
    ev = XDropEvent_create(type, &pos, &gpos, m, d);
    XClassDelete((XClass*)m);
    XClassDelete((XClass*)d);
    if (!ev) return NULL;
    XDropEvent_setDropAction(ev, dropAct);
    XDropEvent_setPossibleActions(ev, possible);
    return ev;
}

/**
 * @brief movement 的消费面：`movement != Static` 联动 dragEnabled +
 *        acceptDrops（对标 QListView::setMovement，qlistview.cpp:196-205）。
 *
 * @details Qt 原文：
 * ```
 * d->modeProperties |= uint(QListViewPrivate::Movement);
 * d->movement = movement;
 * bool movable = (movement != Static);
 * setDragEnabled(movable);
 * d->viewport->setAcceptDrops(movable);
 * d->doDelayedItemsLayout();
 * ```
 * 改前本库只置 dragEnabled、acceptDrops 恒 false ⇒ 平台拖放定靶沿父链找
 * acceptDrops 控件（XWidget.c:3085-3090）时落不到视图本体，movement 对
 * 拖入**完全无效**（"只存值"）。
 * @note Qt 的 `QListView::Movement` 枚举没有 InternalMove
 *       （qlistview.h:35 只有 Static/Free/Snap）——内部按行重排由
 *       `QAbstractItemView::DragDropMode::InternalMove` 驱动
 *       （qabstractitemview.h:145-151），见下一个用例。
 */
XQ_TEST(XListView, movementWiresDragEnabledAndAcceptDrops)
{
    XListView* lv = XListView_create(NULL, 0);
    XQ_REQUIRE(lv != NULL);
    /* 缺省 Static ⇒ 两路都关。 */
    XQ_EQ_I64(XListView_movement(lv), XListViewMovement_Static);
    XQ_CHECK(!XAbstractItemView_dragEnabled(&lv->m_base));
    XQ_CHECK(!XWidget_acceptDrops((XWidget*)lv));
    /* Free/Snap ⇒ dragEnabled 与 acceptDrops **同时**开。 */
    XListView_setMovement(lv, XListViewMovement_Free);
    XQ_EQ_I64(XListView_movement(lv), XListViewMovement_Free);
    XQ_CHECK(XAbstractItemView_dragEnabled(&lv->m_base));
    XQ_CHECK_MSG(XWidget_acceptDrops((XWidget*)lv),
                 "movement != Static 必须联动 acceptDrops"
                 "（qlistview.cpp:202 d->viewport->setAcceptDrops(movable)）");
    XListView_setMovement(lv, XListViewMovement_Snap);
    XQ_CHECK(XWidget_acceptDrops((XWidget*)lv));
    /* 回 Static ⇒ 两路一起关（同值也不早退，Qt 无同值分支）。 */
    XListView_setMovement(lv, XListViewMovement_Static);
    XQ_CHECK(!XAbstractItemView_dragEnabled(&lv->m_base));
    XQ_CHECK(!XWidget_acceptDrops((XWidget*)lv));
    XListView_setMovement(lv, XListViewMovement_Static);
    XQ_CHECK(!XWidget_acceptDrops((XWidget*)lv));
    /* 非法值忽略（Qt 枚举无此值；保持既有 setter 合同）。 */
    XListView_setMovement(lv, 9);
    XQ_EQ_I64(XListView_movement(lv), XListViewMovement_Static);
    XClassDelete((XClass*)lv);
}

/**
 * @brief InternalMove + 行间落点 ⇒ 模型 moveRows 生效、选区/当前随行。
 *
 * @details 对齐 Qt 6.8.3 `QListView::dropEvent`（qlistview.cpp:886-951）：
 *          源为自身（本框架以 dragDropMode==InternalMove 作自身源代理）且
 *          非覆盖模式、落点为「行间」（dropOn 给出 Above/Below）、模型
 *          supportedDropActions 含 Move 时，按选中行**升序**逐行
 *          `model()->moveRow()`（`r = pIndex.row() + 1` 保证连续落位与
 *          视觉顺序）；成功后 `event->accept()`，且**不发** indexesMoved
 *          （Qt 只在图标模式 filterDropEvent 发，qlistview.cpp:2961）。
 *          选区跟随是 Qt 的 QPersistentModelIndex 语义
 *          （qabstractitemmodel.cpp:2228-2260）。〔2026-11-30 §4515 欠账②
 *          收口，断言语义不变、**通道换模型层**〕本库选择模型已同位接
 *          rows/columnsAboutToBeMoved/Moved 四信号做块映射迁移（Qt
 *          initModel 四条连接位，qitemselectionmodel.cpp:578-585；X 无
 *          持久索引子系统 ⇒ 信号载荷驱动，通道差异登记矩阵）⇒ 视图侧
 *          旧的 xlv_selFollowInternalMove 自映射补偿已退役（模型层通道
 *          落地后它变成双重迁移），与 Qt 的 QListView::dropEvent 从不自
 *          跟随（qlistview.cpp:886-951 无选区处理）同构。
 *
 *          落点几何同用例锁定「**行间**」：行上缘 ⇒ AboveItem + 1px 横线
 *          落在行顶；行下缘 ⇒ BelowItem + 横线落在行底；而**行内左侧**
 *          垂直居中 ⇒ OnItem（即不是图标模式"左半 = Above"的左右判据，
 *          qlistview.cpp:2137-2161 只用于 ListMode+LeftToRight 的图标流）。
 */
XQ_TEST(XListView, internalMoveDropReordersRowsAndSelectionFollows)
{
    XListView* lv = XListView_create(NULL, 0);
    XQLvDropModel dm;
    XDropEvent* ev;
    XItemSelectionModel* sm;
    XRect r3;
    XQ_REQUIRE(lv != NULL);
    xqLvDropModel_init(&dm, 5, 1);
    XAbstractItemModel_setData_2(&dm.m_base, 0, 0, "r0");
    XAbstractItemModel_setData_2(&dm.m_base, 1, 0, "r1");
    XAbstractItemModel_setData_2(&dm.m_base, 2, 0, "r2");
    XAbstractItemModel_setData_2(&dm.m_base, 3, 0, "r3");
    XAbstractItemModel_setData_2(&dm.m_base, 4, 0, "r4");
    XWidget_setGeometry((XWidget*)lv, 0, 0, 320, 180);
    XAbstractItemView_setModel_base(&lv->m_base, &dm.m_base);
    /* 真实用户流：movement 允许拖动 + dragDropMode=InternalMove。 */
    XListView_setMovement(lv, XListViewMovement_Free);
    XAbstractItemView_setDragDropMode(
        &lv->m_base, XAbstractItemViewDragDropMode_InternalMove);
    XQ_CHECK(XWidget_acceptDrops((XWidget*)lv));
    /* 选中并置当前行 1（setCurrentIndex 缺省 ClearAndSelect）。 */
    XAbstractItemView_setCurrentIndex(&lv->m_base, 1, 0);
    sm = lv->m_base.m_selectionModel;
    XQ_REQUIRE(sm != NULL);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));

    r3 = XListView_visualRect(lv, 3);
    XQ_CHECK_MSG(r3.width > 16 && r3.height > 8,
                 "测试前提：第 3 行应有有效矩形（%d×%d）", r3.width,
                 r3.height);
    XQ_REQUIRE(r3.width > 16 && r3.height > 8);

    /* dragEnter(Move)：InternalMove 门控要求 possibleActions 含 Move
     * （qabstractitemview.cpp:2038-2040：缺 Move 直接 return 不接）。 */
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_ENTER, r3.x + 6,
                            r3.y + r3.height / 2, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(XEvent_isAccepted((XEvent*)ev),
                 "InternalMove 的 dragEnter(Move) 应接受");
    XQ_EQ_I64(XAbstractItemView_state(&lv->m_base),
              XAbstractItemViewDragState_DraggingState);
    XClassDelete((XClass*)ev);

    /* ① 行 3 上缘（距顶 2px < margin）⇒ AboveItem + 1px 横线在行顶。 */
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_MOVE, r3.x + 6, r3.y + 2,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK(XEvent_isAccepted((XEvent*)ev));
    XQ_EQ_I64(XAbstractItemView_dropIndicatorPosition(&lv->m_base),
              XAbstractItemViewDropIndicatorPosition_AboveItem);
    {
        int dx = -1;
        int dy = -1;
        int dw = -1;
        int dh = -1;
        XQ_CHECK_MSG(XAbstractItemView_dropIndicatorRect(
                         &lv->m_base, &dx, &dy, &dw, &dh),
                     "行间落点应持有指示线矩形");
        XQ_EQ_I64(dh, 0);          /* H==0 ⇒ 1px 横线（qcommonstyle.cpp:698-704）。 */
        XQ_EQ_I64(dy, r3.y);       /* Above ⇒ 行顶（row-boundary）。 */
        XQ_CHECK_MSG(dw > 0, "指示线应横跨行宽（dw=%d）", dw);
    }
    XClassDelete((XClass*)ev);

    /* ② 行内左缘但**垂直居中** ⇒ OnItem：锁定判据是**纵向**行间几何，
     *    不是图标模式的"左右半区"（qlistview.cpp:2137-2161 只在
     *    ListMode+LeftToRight 才有那份横向 margin）。 */
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_MOVE, r3.x + 2,
                            r3.y + r3.height / 2, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_EQ_I64(XAbstractItemView_dropIndicatorPosition(&lv->m_base),
              XAbstractItemViewDropIndicatorPosition_OnItem);
    {
        int dx = -1;
        int dy = -1;
        int dw = -1;
        int dh = -1;
        XQ_CHECK(XAbstractItemView_dropIndicatorRect(&lv->m_base, &dx, &dy,
                                                     &dw, &dh));
        XQ_EQ_I64(dx, r3.x);
        XQ_EQ_I64(dy, r3.y);
        XQ_EQ_I64(dw, r3.width);
        XQ_EQ_I64(dh, r3.height);
    }
    XClassDelete((XClass*)ev);

    /* ③ 行 3 下缘 ⇒ BelowItem + 横线在行底。 */
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_MOVE, r3.x + 6,
                            r3.y + r3.height - 2, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_EQ_I64(XAbstractItemView_dropIndicatorPosition(&lv->m_base),
              XAbstractItemViewDropIndicatorPosition_BelowItem);
    {
        int dx = -1;
        int dy = -1;
        int dw = -1;
        int dh = -1;
        XQ_CHECK(XAbstractItemView_dropIndicatorRect(&lv->m_base, &dx, &dy,
                                                     &dw, &dh));
        XQ_EQ_I64(dh, 0);
        XQ_EQ_I64(dy, r3.y + r3.height);
    }
    XClassDelete((XClass*)ev);

    /* ④ 真放置（Below 行 3 ⇒ 插入位 4，移动前下标语义）：选中行 1
     *    搬到新位 3，其余顺移；行数不变（moveRow 不是 insert+remove）。 */
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DROP, r3.x + 6, r3.y + r3.height - 2,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(XEvent_isAccepted((XEvent*)ev),
                 "InternalMove 行间落点必须接受（moveRows 分支）");
    XQ_EQ_I64(XAbstractItemModel_rowCount(&dm.m_base), 5);
    XQ_EQ_STR(XAbstractItemModel_data_2(&dm.m_base, 0, 0), "r0");
    XQ_EQ_STR(XAbstractItemModel_data_2(&dm.m_base, 1, 0), "r2");
    XQ_EQ_STR(XAbstractItemModel_data_2(&dm.m_base, 2, 0), "r3");
    XQ_EQ_STR(XAbstractItemModel_data_2(&dm.m_base, 3, 0), "r1");
    XQ_EQ_STR(XAbstractItemModel_data_2(&dm.m_base, 4, 0), "r4");
    /* 选区随行：选中的还是同一个条目（r1 现居第 3 行）。 */
    XQ_CHECK_MSG(XItemSelectionModel_isSelected(sm, 3, 0),
                 "InternalMove 后选区必须随行（Qt 持久索引语义）");
    XQ_CHECK_MSG(!XItemSelectionModel_isSelected(sm, 1, 0),
                 "旧行号不得残留选中");
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 1);
    /* 当前索引同样随行（视图级 + 选择模型级）。 */
    XQ_EQ_I64(XAbstractItemView_currentRow(&lv->m_base), 3);
    {
        int cr = -1;
        int cc = -1;
        XQ_CHECK(XItemSelectionModel_currentIndex(sm, &cr, &cc));
        XQ_EQ_I64(cr, 3);
    }
    /* 放置时按行间几何重新判点（dropOn 复算）⇒ 位置仍是 Below。 */
    XQ_EQ_I64(XAbstractItemView_dropIndicatorPosition(&lv->m_base),
              XAbstractItemViewDropIndicatorPosition_BelowItem);
    XClassDelete((XClass*)ev);

    /* ⑤ 覆盖模式不重排：Qt 的 moveRows 分支要求非 overwrite
     *    （QListView::dropEvent 依赖 dropOn 给出**行间**落点；overwrite 下
     *    position 恒 OnItem ⇒ 落点不是行间）。⇒ 走基类 dropMimeData 插入
     *    路径，空载荷被模型拒绝 ⇒ 忽略、顺序/行数原样。 */
    XAbstractItemView_setDragDropOverwriteMode(&lv->m_base, true);
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DROP, r3.x + 6, r3.y + r3.height - 2,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(!XEvent_isAccepted((XEvent*)ev),
                 "覆盖模式不得走 moveRows 重排（空载荷插入被拒 ⇒ ignore）");
    XQ_EQ_I64(XAbstractItemModel_rowCount(&dm.m_base), 5);
    XQ_EQ_STR(XAbstractItemModel_data_2(&dm.m_base, 1, 0), "r2");
    XQ_EQ_STR(XAbstractItemModel_data_2(&dm.m_base, 2, 0), "r3");
    XQ_EQ_STR(XAbstractItemModel_data_2(&dm.m_base, 3, 0), "r1");
    XClassDelete((XClass*)ev);
    XAbstractItemView_setDragDropOverwriteMode(&lv->m_base, false);

    XClassDelete((XClass*)lv);
    XClassDeinit((XClass*)&dm);
}

/**
 * @brief 派生宿主 XListWidget **一律回落**基类：模型 moveRows 不搬行级
 *        部件（条目/行级挂载部件在宿主自有存储）。
 *
 * @details 同 XTableWidget 的口径（XTableView.c:3303-3315）：宿主条目数据
 *          与内建模型是两份存储 ⇒ 走 moveRows 会留下「模型动了、条目没动」
 *          的分叉。本用例给宿主挂一个**支持 Move** 的模型（否则
 *          supportedDropActions 门控会先在模型侧拦下，测不到视图分支）：
 *          InternalMove + 行间落点下宿主必须**不**重排（回落 dropMimeData，
 *          空载荷被拒 ⇒ ignore）。
 */
XQ_TEST(XListWidget, internalMoveDropFallsBackForHost)
{
    XListWidget* lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL,
                                            0);
    XQLvDropModel dm;
    XDropEvent* ev;
    XRect r3;
    XQ_REQUIRE(lw != NULL);
    xqLvDropModel_init(&dm, 5, 1);
    XAbstractItemModel_setData_2(&dm.m_base, 0, 0, "r0");
    XAbstractItemModel_setData_2(&dm.m_base, 1, 0, "r1");
    XAbstractItemModel_setData_2(&dm.m_base, 2, 0, "r2");
    XAbstractItemModel_setData_2(&dm.m_base, 3, 0, "r3");
    XAbstractItemModel_setData_2(&dm.m_base, 4, 0, "r4");
    XWidget_setGeometry((XWidget*)lw, 0, 0, 320, 180);
    /* 换上一个支持 Move 的模型（宿主缺省内建模型只支持 Copy）。 */
    XAbstractItemView_setModel_base(&lw->m_base.m_base, &dm.m_base);
    XListView_setMovement(&lw->m_base, XListViewMovement_Free);
    XAbstractItemView_setDragDropMode(&lw->m_base.m_base,
                                      XAbstractItemViewDragDropMode_InternalMove);
    XAbstractItemView_setCurrentIndex(&lw->m_base.m_base, 1, 0);
    r3 = XListView_visualRect(&lw->m_base, 3);
    XQ_CHECK_MSG(r3.width > 16 && r3.height > 8,
                 "测试前提：第 3 行应有有效矩形（%d×%d）", r3.width,
                 r3.height);
    XQ_REQUIRE(r3.width > 16 && r3.height > 8);
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DROP, r3.x + 6, r3.y + r3.height - 2,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lw, (XEvent*)ev);
    XQ_CHECK_MSG(!XEvent_isAccepted((XEvent*)ev),
                 "宿主必须回落基类插入路径（空载荷被拒 ⇒ ignore），"
                 "而不是对模型 moveRows");
    XQ_EQ_I64(XAbstractItemModel_rowCount(&dm.m_base), 5);
    XQ_EQ_STR(XAbstractItemModel_data_2(&dm.m_base, 0, 0), "r0");
    XQ_EQ_STR(XAbstractItemModel_data_2(&dm.m_base, 1, 0), "r1");
    XQ_EQ_STR(XAbstractItemModel_data_2(&dm.m_base, 2, 0), "r2");
    XQ_EQ_STR(XAbstractItemModel_data_2(&dm.m_base, 3, 0), "r3");
    XQ_EQ_STR(XAbstractItemModel_data_2(&dm.m_base, 4, 0), "r4");
    XClassDelete((XClass*)ev);
    XClassDelete((XClass*)lw);
    XClassDeinit((XClass*)&dm);
}

#endif /* XWINDOWEVENT_ON */

/* ============ [list-layout 2026-11-28] flow/wrapping/viewMode 布局引擎 ============
 * Qt 6.8.3 真值依据（/home/xinyue/Qt-src/6.8.3/.../qlistview.cpp）：
 * - doStaticLayout（:2563-2687）：流维逐条目推进、折行判定
 *   `flowPosition + deltaFlowPosition >= segEndPosition`（:2664，
 *   segEnd = bounds.width/height）；网格有效时间距取 0（:1855）、步进 =
 *   网格维度；TopToBottom 折行的条目宽 = 段宽（indexToListViewItem
 *   :2511-2517 的 cellSize.setWidth(right − pos.x)）；内容尺寸收口
 *   （:2676-2686）流维去尾随间距。
 * - doDynamicLayout（IconMode，:3127-3260）：折行判定**严格大于**且段内
 *   须已有条目（:3197-3199）、段位推进不带间距（:3201）、网格条目尺寸
 *   收缩进网格并在步进内**居中**（:3188-3190 的 qMin、:3217-3222 的
 *   (deltaFlow − item)/2）。
 * - moveCursor（:1135-1313）：LeftToRight 流 MoveLeft/MoveRight 按行
 *   进退（:1152-1163）、MoveUp/Down/Next/Previous 走几何平移相交
 *   （:1252-1301）——LTR 单段布局上下无条目 ⇒ Tab 停住（返回 current）。
 * - setViewMode（:422-471）：两种模式都复位 spacing=0 与 gridSize=QSize()
 *   （:439-441/:452-454，未被 modeProperties 显式置位时）。
 * ===================================================================== */

/** @brief 流向 LeftToRight 真布局：条目沿横向推进、水平滚动范围随内容
 *         生长、命中按 x 域判定、左右键按行进退、Tab（几何路径）停住。
 * @details 网格 (80,24) 提供确定性步进；内容宽 = 末条目步进终点
 *          （320）⇒ 水平最大值 = 320 − 200 = 120（Qt contentsSize 收口
 *          :2676-2686）；条目宽 = 文本兜底宽（< 80，只锁界不锁值——
 *          文本宽随字体度量，与 Qt 逐委托测宽同性质）。 */
XQ_TEST(XListView, flowLeftToRightLaysOutHorizontally)
{
    XListView* lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XScrollBar* hsb;
    XScrollBar* vsb;
    XRect r;
    int row = -9;
    int col = -9;
    XQ_REQUIRE(lv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 4, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "a");
    XAbstractItemModel_setData_2(m, 1, 0, "bb");
    XAbstractItemModel_setData_2(m, 2, 0, "ccc");
    XAbstractItemModel_setData_2(m, 3, 0, "dddd");
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XWidget_resize((XWidget*)lv, 200, 120);
    XListView_setGridSize(lv, 80, 24);
    XListView_setFlow(lv, XListViewFlow_LeftToRight);

    /* ① 条目沿横向推进（步进 = 网格宽 80；同段 y 恒段位 0）。 */
    r = XListView_visualRect(lv, 0);
    XQ_EQ_I64(r.x, 0);
    XQ_EQ_I64(r.y, 0);
    XQ_EQ_I64(r.height, 24);
    XQ_CHECK(r.width > 0 && r.width < 80);   /* 条目宽 = 测量/文本兜底 */
    r = XListView_visualRect(lv, 1);
    XQ_EQ_I64(r.x, 80);
    XQ_EQ_I64(r.y, 0);
    r = XListView_visualRect(lv, 3);
    XQ_EQ_I64(r.x, 240);   /* 第 4 条越出视口右缘（200）⇒ 横向滚动 */
    XQ_EQ_I64(r.y, 0);

    /* ② 滚动范围随内容宽生长（水平 120、垂直 0——Qt 流维即横维）。 */
    XAbstractItemView_doItemsLayout(&lv->m_base);
    hsb = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)lv);
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)lv);
    XQ_REQUIRE(hsb != NULL && vsb != NULL);
    XQ_EQ_I64(XScrollBar_maximum(hsb), 320 - 200);
    XQ_EQ_I64(XScrollBar_maximum(vsb), 0);

    /* ③ 命中按 x 域判定（条目矩形包含；y 超出条目带即死区）。 */
    XQ_CHECK(XAbstractItemView_indexAt_base(&lv->m_base, 85, 10,
                                            &row, &col));
    XQ_EQ_I64(row, 1);
    XQ_CHECK(XAbstractItemView_indexAt_base(&lv->m_base, 10, 10,
                                            &row, &col));
    XQ_EQ_I64(row, 0);
    XQ_CHECK(!XAbstractItemView_indexAt_base(&lv->m_base, 10, 50,
                                             &row, &col));

    /* ④ LeftToRight 流的左右导航按行进退（qlistview.cpp:1152-1163）：
     *    moveCursor(MoveRight/MoveLeft) = 行 ±1（findAvailableRow 族）。
     *    moveCursor 是**纯查询**（Qt 同名虚槽返回落点、由调用方施加）
     *    ⇒ 每步先 setCurrentIndex 再问落点。注：方向键由基类 keyPress
     *    的 delta 路径处理（不走 moveCursor，既有口径）；本锁钉的是
     *    moveCursor 虚槽的 Qt 分派。 */
    XAbstractItemView_setCurrentIndex(&lv->m_base, 1, 0);
    {
        int nr = -9;
        int nc = -9;
        XQ_CHECK(XAbstractItemView_moveCursor_base(
            &lv->m_base, XAbstractItemViewCursorAction_MoveRight, &nr, &nc));
        XQ_EQ_I64(nr, 2);          /* 行 1 → 2 */
        XAbstractItemView_setCurrentIndex(&lv->m_base, 2, 0);
        XQ_CHECK(XAbstractItemView_moveCursor_base(
            &lv->m_base, XAbstractItemViewCursorAction_MoveLeft, &nr, &nc));
        XQ_EQ_I64(nr, 1);          /* 行 2 → 1 */
    }

    /* ⑤ LTR 流的 Tab/MoveNext 走几何平移路径：单段布局上下无条目 ⇒
     *    停住返回 current（qlistview.cpp:1252-1301 的 MoveNext case
     *    纵向平移不相交 → 返回 current）——与 TTB 的「末项停住」不同源。
     *    经合成 Tab 键验证虚表分派全链（tabNav 开启；current 显式置回
     *    行 1——步骤 ④ 的 setCurrentIndex(2) 只是查询铺垫）。 */
    XAbstractItemView_setTabKeyNavigation(&lv->m_base, true);
    XAbstractItemView_setCurrentIndex(&lv->m_base, 1, 0);
    xqLv_pressKey(&lv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_LV_CURRENT(&lv->m_base, 1, 0);

    /* ⑥ 滚动偏移下 visualRect/indexAt 同步平移（视口坐标口径）。 */
    XScrollBar_setValue(hsb, 80);
    r = XListView_visualRect(lv, 1);
    XQ_EQ_I64(r.x, 0);     /* 内容 x=80 − 偏移 80 */
    XQ_CHECK(XAbstractItemView_indexAt_base(&lv->m_base, 5, 10,
                                            &row, &col));
    XQ_EQ_I64(row, 1);     /* 视口 x=5 → 内容 85 ∈ [80,160) */

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/** @brief TopToBottom 折行：填满视口高度后折进**右列**（横向生长出水平
 *         滚动条）、条目宽 = 段宽、隐藏行零占位令后续行重排。
 *  @details 折行边界按 Qt 的 **>= 判定**（qlistview.cpp:2664
 *           `flowPosition + deltaFlowPosition >= segEndPosition`）：
 *           条目终点**恰好触到**段边界（96+24 == 120）也折 ⇒ 120 高的
 *           列容 24px 条目 **4 条**（第 5 条的终点恰在 120，被折走）——
 *           这是 Qt 的确切边界特性，本锁逐值钉死（列容量 =
 *           ⌈120/24⌉−1）。布局：列 1 = 行 0..3、列 2 = 行 4..7、
 *           列 3 = 行 8..10。 */
XQ_TEST(XListView, wrappingTopToBottomFillsColumns)
{
    XListView* lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XScrollBar* hsb;
    XScrollBar* vsb;
    XRect r;
    int row = -9;
    int col = -9;
    int i;
    char text[8];
    XQ_REQUIRE(lv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 11, 1);
    for (i = 0; i < 11; ++i) {
        XSnprintf(text, sizeof(text), "r%d", i);
        XAbstractItemModel_setData_2(m, i, 0, text);
    }
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XWidget_resize((XWidget*)lv, 200, 120);
    XListView_setGridSize(lv, 80, 24);
    XListView_setWrapping(lv, true);   /* 流保持缺省 TopToBottom */

    /* ① 列内自上而下；行 4 落点 96、终点恰触列底（96+24 == 120）⇒
     *    被 >= 判定折进第 2 列（qlistview.cpp:2664）。 */
    r = XListView_visualRect(lv, 0);
    XQ_EQ_I64(r.x, 0);
    XQ_EQ_I64(r.y, 0);
    XQ_EQ_I64(r.width, 80);   /* 折行模式条目宽 = 段宽（:2511-2517） */
    XQ_EQ_I64(r.height, 24);
    r = XListView_visualRect(lv, 4);
    XQ_EQ_I64(r.x, 80);       /* 第 2 列 */
    XQ_EQ_I64(r.y, 0);
    r = XListView_visualRect(lv, 5);
    XQ_EQ_I64(r.y, 24);
    r = XListView_visualRect(lv, 10);
    XQ_EQ_I64(r.x, 160);      /* 第 3 列（行 8..10） */
    XQ_EQ_I64(r.y, 48);

    /* ② 内容横向生长 ⇒ 水平滚动范围 240−200=40；纵向 0（列内已装下）。 */
    XAbstractItemView_doItemsLayout(&lv->m_base);
    hsb = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)lv);
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)lv);
    XQ_REQUIRE(hsb != NULL && vsb != NULL);
    XQ_EQ_I64(XScrollBar_maximum(hsb), 240 - 200);
    XQ_EQ_I64(XScrollBar_maximum(vsb), 0);

    /* ③ 命中：第 2 列首行（x∈[80,160) ∩ y∈[0,24)）＝行 4。 */
    XQ_CHECK(XAbstractItemView_indexAt_base(&lv->m_base, 85, 10,
                                            &row, &col));
    XQ_EQ_I64(row, 4);

    /* ④ 隐藏行零占位（flowPosition 不前进，qlistview.cpp:2604-2606）⇒
     *    列填充重算：列 2 = 行 4/6/7/8（y=0..72）、列 3 = 行 9/10。 */
    XListView_setRowHidden(lv, 5, true);
    r = XListView_visualRect(lv, 6);
    XQ_EQ_I64(r.x, 80);
    XQ_EQ_I64(r.y, 24);
    r = XListView_visualRect(lv, 10);
    XQ_EQ_I64(r.x, 160);
    XQ_EQ_I64(r.y, 24);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/** @brief LeftToRight 折行：横向放不下折进**下行**（纵向生长）、几何
 *         路径的上下键在**同一 x 域**的相邻行带间移动。 */
XQ_TEST(XListView, wrappingLeftToRightFillsRows)
{
    XListView* lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XRect r;
    int row = -9;
    int col = -9;
    int i;
    char text[8];
    XQ_REQUIRE(lv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 7, 1);
    for (i = 0; i < 7; ++i) {
        XSnprintf(text, sizeof(text), "r%d", i);
        XAbstractItemModel_setData_2(m, i, 0, text);
    }
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XWidget_resize((XWidget*)lv, 200, 120);
    XListView_setGridSize(lv, 80, 24);
    XListView_setFlow(lv, XListViewFlow_LeftToRight);
    XListView_setWrapping(lv, true);

    /* ① 每行带 2 条（x=160 放 80 宽条目会越 200 ⇒ 折行）；行带 y = 0/
     *    24/48/72。 */
    r = XListView_visualRect(lv, 0);
    XQ_EQ_I64(r.x, 0);
    XQ_EQ_I64(r.y, 0);
    r = XListView_visualRect(lv, 1);
    XQ_EQ_I64(r.x, 80);
    XQ_EQ_I64(r.y, 0);
    r = XListView_visualRect(lv, 2);
    XQ_EQ_I64(r.x, 0);        /* 折进第 2 行带 */
    XQ_EQ_I64(r.y, 24);
    r = XListView_visualRect(lv, 6);
    XQ_EQ_I64(r.x, 0);
    XQ_EQ_I64(r.y, 72);       /* 第 4 行带 */

    /* ② 命中：第 2 行带第 2 条。 */
    XQ_CHECK(XAbstractItemView_indexAt_base(&lv->m_base, 85, 30,
                                            &row, &col));
    XQ_EQ_I64(row, 3);

    /* ③ LTR 折行下几何路径生效：moveCursor(MoveDown) 从行 0 落到**同一
     *    x 域**的行 2（qlistview.cpp:1252-1301 平移相交 + closestIndex）；
     *    moveCursor(MoveUp) 从行 3 回到行 1。 */
    XAbstractItemView_setCurrentIndex(&lv->m_base, 0, 0);
    {
        int nr = -9;
        int nc = -9;
        XQ_CHECK(XAbstractItemView_moveCursor_base(
            &lv->m_base, XAbstractItemViewCursorAction_MoveDown, &nr, &nc));
        XQ_EQ_I64(nr, 2);
        XAbstractItemView_setCurrentIndex(&lv->m_base, 3, 0);
        XQ_CHECK(XAbstractItemView_moveCursor_base(
            &lv->m_base, XAbstractItemViewCursorAction_MoveUp, &nr, &nc));
        XQ_EQ_I64(nr, 1);
    }

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/** @brief 间距 > 0 的 Qt 口径：条目带内缩（x=间距、宽=视口−2×间距）、
 *         间距缝隙与两侧留白是命中**死区**（Qt indexAt 的条目矩形包含
 *         判定，qlistview.cpp:1104-1113）。改前条目恒占满视口宽、
 *         命中窗口含间距。 */
XQ_TEST(XListView, spacingInsetsBandAndGatesHit)
{
    XListView* lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XRect r;
    int row = -9;
    int col = -9;
    XQ_REQUIRE(lv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 1);
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XWidget_resize((XWidget*)lv, 200, 120);
    XListView_setSpacing(lv, 6);

    /* ① 条目带内缩（Qt :2523-2526 的视口 − 2×间距；x = 间距）。流维
     *    同样从间距起（initStaticLayout，qlistview.cpp:2539-2540 的
     *    `y = info.bounds.top() + info.spacing`）⇒ 首行 y = 间距、行
     *    节距 = 行高 + 间距（6 / 36 / 66）。 */
    r = XListView_visualRect(lv, 0);
    XQ_EQ_I64(r.x, 6);
    XQ_EQ_I64(r.y, 6);
    XQ_EQ_I64(r.width, 188);
    XQ_EQ_I64(r.height, 24);
    r = XListView_visualRect(lv, 1);
    XQ_EQ_I64(r.y, 36);       /* 6 + 24 + 间距 6 */

    /* ② 命中 = 条目矩形包含：行 0 占 [6,30)、行 1 占 [36,60) ⇒ 间距
     *    缝隙 [30,36) 与两侧留白是死区。 */
    XQ_CHECK(XAbstractItemView_indexAt_base(&lv->m_base, 10, 26,
                                            &row, &col));
    XQ_EQ_I64(row, 0);
    XQ_CHECK(!XAbstractItemView_indexAt_base(&lv->m_base, 10, 30,
                                             &row, &col));
    XQ_CHECK(XAbstractItemView_indexAt_base(&lv->m_base, 10, 36,
                                            &row, &col));
    XQ_EQ_I64(row, 1);
    XQ_CHECK(!XAbstractItemView_indexAt_base(&lv->m_base, 3, 10,
                                             &row, &col));
    XQ_CHECK(!XAbstractItemView_indexAt_base(&lv->m_base, 195, 10,
                                             &row, &col));

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/** @brief setViewMode 复位链补齐：Spacing 与 GridSize 两路（Qt 两种模式
 *        都复位它们，qlistview.cpp:439-441/:452-454）。观测口径：setSpacing/
 *        setGridSize 会置位 modeProperties（qlistview.cpp:339/:394）⇒
 *        置位后切模式**不复位**（Qt 同语义，不是缺陷）；要观测「未显式
 *        设置即复位」必须先 clearPropertyFlags 清标志（QListView::clearPropertyFlags
 *        的文档语义 qlistview.cpp:488-492）。 */
XQ_TEST(XListView, viewModeResetsSpacingAndGridSize)
{
    XListView* lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    int w = -9;
    int h = -9;
    XQ_REQUIRE(lv != NULL);

    /* ① 标志清空 ⇒ 两种模式都复位 spacing/gridSize。 */
    XListView_setSpacing(lv, 5);
    XListView_setGridSize(lv, 60, 30);
    XListView_clearPropertyFlags(lv);
    XListView_setViewMode(lv, XListViewViewMode_IconMode);
    XQ_EQ_I64(XListView_spacing(lv), 0);
    XListView_gridSize(lv, &w, &h);
    XQ_CHECK(w == -1 && h == -1);
    XQ_CHECK(XListView_isWrapping(lv));
    XQ_EQ_I64(XListView_flow(lv), XListViewFlow_LeftToRight);

    XListView_setSpacing(lv, 7);
    XListView_setGridSize(lv, 50, 20);
    XListView_clearPropertyFlags(lv);
    XListView_setViewMode(lv, XListViewViewMode_ListMode);
    XQ_EQ_I64(XListView_spacing(lv), 0);
    XListView_gridSize(lv, &w, &h);
    XQ_CHECK(w == -1 && h == -1);
    XQ_CHECK(!XListView_isWrapping(lv));
    XQ_EQ_I64(XListView_flow(lv), XListViewFlow_TopToBottom);

    /* ② 显式设置过 ⇒ 标志位记住，切模式不复位（qlistview.cpp:436 的
     *    modeProperties 门控——与 Qt 一致，setSpacing/setGridSize 自身
     *    置位标志）。 */
    XListView_setSpacing(lv, 9);
    XListView_setGridSize(lv, 70, 40);
    XListView_setViewMode(lv, XListViewViewMode_IconMode);
    XQ_EQ_I64(XListView_spacing(lv), 9);
    XListView_gridSize(lv, &w, &h);
    XQ_CHECK(w == 70 && h == 40);

    /* ③ clearPropertyFlags 清标志 ⇒ 下次切模式恢复复位。 */
    XListView_clearPropertyFlags(lv);
    XListView_setViewMode(lv, XListViewViewMode_ListMode);
    XQ_EQ_I64(XListView_spacing(lv), 0);
    XListView_gridSize(lv, &w, &h);
    XQ_CHECK(w == -1 && h == -1);

    XClassDelete((XClass*)lv);
}

/** @brief IconMode 动态布局引擎：网格条目**尺寸收缩进网格并在步进内
 *         居中**（qlistview.cpp:3188-3190 的 qMin、:3217-3222 的居中）；
 *         ListMode 静态引擎同配置下条目按测量尺寸落位（不居中）——
 *         两套引擎随 viewMode 分派。 */
XQ_TEST(XListView, iconModeDynamicLayoutCentersInGrid)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XRect r;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeMeasured(&probe, &m);   /* 委托 hint 宽 20、高 15..30 */
    XQ_REQUIRE(lv != NULL && m != NULL);
    XWidget_resize((XWidget*)lv, 200, 120);
    XListView_setRowHeight(lv, 24);
    XListView_setViewMode(lv, XListViewViewMode_IconMode);
    XQ_EQ_I64(XListView_viewMode(lv), XListViewViewMode_IconMode);
    XListView_setGridSize(lv, 80, 24);

    /* ① 动态：条目宽 min(网格宽 80, hint 20) = 20，在 80 步进内居中
     *    （x = 步进位 + (80−20)/2 = 30）；条目高受槽位下限 24、收缩进
     *    网格高 24 ⇒ 纵向居中偏移 0。 */
    r = XListView_visualRect(lv, 0);
    XQ_EQ_I64(r.x, 30);
    XQ_EQ_I64(r.y, 0);
    XQ_EQ_I64(r.width, 20);
    XQ_EQ_I64(r.height, 24);
    r = XListView_visualRect(lv, 1);
    XQ_EQ_I64(r.x, 110);      /* 80 + 30 */
    /* ② 动态折行（严格 > segEnd=viewW−1=199）：第 3 条 190+80 > 199
     *    ⇒ 折进下一行带（段位推进不带间距 = 网格高 24）。 */
    r = XListView_visualRect(lv, 2);
    XQ_EQ_I64(r.x, 30);
    XQ_EQ_I64(r.y, 24);
    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);

    /* ③ 对照 ListMode 静态引擎：同配置（LTR + 折行 + 网格）条目按测量
     *    尺寸落位（x = 步进位、不居中），折行判定 >= segEnd=200。 */
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeMeasured(&probe, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);
    XWidget_resize((XWidget*)lv, 200, 120);
    XListView_setRowHeight(lv, 24);
    XListView_setFlow(lv, XListViewFlow_LeftToRight);
    XListView_setWrapping(lv, true);
    XListView_setGridSize(lv, 80, 24);
    r = XListView_visualRect(lv, 0);
    XQ_EQ_I64(r.x, 0);        /* 静态：不居中 */
    XQ_EQ_I64(r.width, 20);
    r = XListView_visualRect(lv, 1);
    XQ_EQ_I64(r.x, 80);
    r = XListView_visualRect(lv, 2);
    XQ_EQ_I64(r.x, 0);        /* 160+80 ≥ 200 ⇒ 折行 */
    XQ_EQ_I64(r.y, 24);
    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/* ==================== 〔2026-11-28 view-root〕setRootIndex 根真消费 ====================
 *  对标 Qt 6.8.3：QAbstractItemView::setRootIndex（qabstractitemview.cpp:
 *  1163-1183）＝ ①有效索引必须属当前模型（:1166-1169）②存根 ③
 *  doDelayedItemsLayout+updateGeometry；QListView::setRootIndex
 *  （qlistview.cpp:655-662）＝ 渲染列夹紧 + hiddenRows 清。视图枚举以
 *  d->root 为父（rowCount(d->root)/index(r,d->column,d->root)，
 *  qlistview.cpp:1147/1162）。本库 xlv_modelRows 已按根解析（唯一事实源
 *  XAbstractItemView_rootRowCount），本用例锁四件事：
 *  ① 归属校验拒收（网格外坐标 = 非当前模型索引；根保持不变）；
 *  ② 根级节点收下后**行域真消费**（= rowCount(root)，出根行不可见/不可命中）
 *     + 当前索引随新根收敛；
 *  ③ QListView 派生两步：渲染列夹紧（根列数收窄 ⇒ 夹 0）+ 隐藏行清零；
 *  ④ 平铺模型根 = 叶 ⇒ 0 行（Qt 平面模型 setRootIndex 等价语义）；
 *     reset() 复位全量根后枚举恢复。 */
XQ_TEST(XListView, setRootIndexConsumesChildrenAndClampsColumn)
{
    XListView* lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XModelIndex rootIdx;
    int rr = -9;
    int rc = -9;
    int hr = -9;
    int hc = -9;
    XRect r;
    r.x = 0; r.y = 0; r.width = 0; r.height = 0;
    XQ_REQUIRE(lv != NULL && m != NULL);

    /* 平铺模型 4×2。〔SP-03 2026-12-05〕根→子行数据通道已落地：根下子节点
     * 数据按 internalId 读节点角色表（见下方 setRootIndexChildDataFollowsRoot
     * 用例）；本用例只锁行域/列域/命中/收敛，子节点未写数据 ⇒ 文本为空。 */
    XAbstractItemModel_setDimension(m, 4, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "r0");
    XAbstractItemModel_setData_2(m, 1, 0, "r1");
    XAbstractItemModel_setData_2(m, 2, 0, "r2");
    XAbstractItemModel_setData_2(m, 3, 0, "r3");
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XWidget_resize((XWidget*)lv, 300, 200);

    /* ① 归属校验：网格外 (9,9) = 非当前模型索引 ⇒ 拒收（根保持无效），
       全量 4 行可枚举/可命中。 */
    XAbstractItemView_setRootIndex(&lv->m_base, 9, 9);
    XQ_CHECK(XAbstractItemView_rootIndex(&lv->m_base, &rr, &rc));
    XQ_CHECK(rr == -1 && rc == -1);
    XQ_EQ_I64(XAbstractItemView_rootRowCount(&lv->m_base), 4);
    r = XListView_visualRect(lv, 3);
    XQ_CHECK(r.height > 0);
    XQ_CHECK(XAbstractItemView_indexAt_base(&lv->m_base, 10, 24 * 3 + 1,
                                            &hr, &hc));
    XQ_CHECK(hr == 3 && hc == 0);

    /* ② 建树：根级节点 (0,0) 挂 3 个子节点 ⇒ rowCount(root)=3、
       columnCount(root)=首子列数=1。 */
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, NULL, 0, 0) >= 0);
    rootIdx = XAbstractItemModel_indexTree(m, 0, 0, NULL);
    XQ_REQUIRE(XModelIndex_isValid(&rootIdx));
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &rootIdx, 0, 0) >= 0);
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &rootIdx, 1, 0) >= 0);
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &rootIdx, 2, 0) >= 0);

    /* 当前索引 (3,0)：换根后按新根行域收敛（根下 3 行 ⇒ 夹到 2）。 */
    XAbstractItemView_setCurrentIndex(&lv->m_base, 3, 0);
    /* 渲染列先到 1（模型 2 列合法）⇒ 换根后按根列数（1）夹紧回 0
       （QListView::setRootIndex qlistview.cpp:658 d->column 夹紧）。 */
    XListView_setModelColumn(lv, 1);
    XQ_EQ_I64(XListView_modelColumn(lv), 1);

    XAbstractItemView_setRootIndex(&lv->m_base, 0, 0);
    XQ_CHECK(XAbstractItemView_rootIndex(&lv->m_base, &rr, &rc));
    XQ_CHECK(rr == 0 && rc == 0);
    XQ_EQ_I64(XAbstractItemView_rootRowCount(&lv->m_base), 3);
    XQ_EQ_I64(XAbstractItemView_rootColumnCount(&lv->m_base), 1);
    /* 渲染列夹紧：1 出根列界 ⇒ 0。 */
    XQ_EQ_I64(XListView_modelColumn(lv), 0);
    /* 当前索引收敛：3 出根行界 ⇒ 2。 */
    XQ_EQ_I64(XAbstractItemView_currentRow(&lv->m_base), 2);
    /* 行域真消费：子行 0..2 可见，出根行 3 不可见/不可命中。 */
    r = XListView_visualRect(lv, 2);
    XQ_CHECK(r.height > 0);
    r = XListView_visualRect(lv, 3);
    XQ_CHECK(r.height <= 0);
    hr = -9;
    hc = -9;
    XQ_CHECK(!XAbstractItemView_indexAt_base(&lv->m_base, 10, 24 * 3 + 1,
                                             &hr, &hc));
    XQ_EQ_I64(hr, -1);
    /* ③ QListView 派生第二步：换根清隐藏行（qlistview.cpp:662）。 */
    XListView_setRowHidden(lv, 1, true);
    XQ_CHECK(XListView_isRowHidden(lv, 1));
    XAbstractItemView_setRootIndex(&lv->m_base, 0, 0); /* 同根重入。 */
    XQ_CHECK(!XListView_isRowHidden(lv, 1));

    /* ④ 平铺模型根 = 叶：(1,1) 网格内但无节点表登记 ⇒ rowCount(root)=0
       ⇒ 视图空（Qt 平面模型 setRootIndex 等价语义），列域同空。 */
    XAbstractItemView_setRootIndex(&lv->m_base, 1, 1);
    XQ_CHECK(XAbstractItemView_rootIndex(&lv->m_base, &rr, &rc));
    XQ_CHECK(rr == 1 && rc == 1);
    XQ_EQ_I64(XAbstractItemView_rootRowCount(&lv->m_base), 0);
    XQ_EQ_I64(XAbstractItemView_rootColumnCount(&lv->m_base), 0);
    hr = -9;
    XQ_CHECK(!XAbstractItemView_indexAt_base(&lv->m_base, 10, 10, &hr, &hc));
    r = XListView_visualRect(lv, 0);
    XQ_CHECK(r.height <= 0);

    /* ⑤ reset() 复位根（Qt reset ⇒ setRootIndex(QModelIndex())）⇒
       全量 4×2 枚举恢复。 */
    XAbstractItemView_reset(&lv->m_base);
    XQ_CHECK(XAbstractItemView_rootIndex(&lv->m_base, &rr, &rc));
    XQ_CHECK(rr == -1 && rc == -1);
    XQ_EQ_I64(XAbstractItemView_rootRowCount(&lv->m_base), 4);
    XQ_EQ_I64(XAbstractItemView_rootColumnCount(&lv->m_base), 2);
    XQ_CHECK(XAbstractItemView_indexAt_base(&lv->m_base, 10, 10, &hr, &hc));
    XQ_CHECK(hr == 0 && hc == 0);

    /* 视图借用的模型指针 ⇒ 先销视图再销模型。 */
    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
}

/* [list-layout 2026-11-28 性能量测存档] XFileDialog List 场景（裸视图 +
 * wrapping + 12683 行大目录）的引擎耗时实测（临时探针用例量得，探针已
 * 撤）：首趟布局+查询 42ms（contents h=216 / w=448554）、resize 全量
 * 重排 40ms、100 次 indexAt 3~5ms ⇒ 引擎各阶段均 O(行数)，大目录场景
 * 无量级问题。文件对话框首显在 /tmp 万级条目下的长时间停顿与本引擎
 * 无关——gdb 栈定位在树视图装载的既有 O(行²) 路径（xff_addTreeRow →
 * XAbstractItemModel_setData → xaiv_dataChangedSlot → VXTreeWidget_
 * visualRect → xtw_topRowY → xtw_bandHeight 逐行子树高回放，行号随
 * /tmp 条目数平方级增长），触发器是 XColorDialogAlignTest 的
 * xcd_tempSettingsPath 每次运行往 /tmp 泄漏 ~40 个 xcd_align_*.conf
 * （2026-11-21 起累积 4800 个）+ 会话垃圾 ⇒ /tmp 万级条目。 */


/* ==================== [SP-09 2026-12-04] Free/Snap 图标摆位 ====================
 * Qt 6.8.3 依据：
 * - QListView::setPositionForIndex（qlistview.cpp:1329-1340）：movement==Static
 *   或索引无效/列不符 ⇒ 直接返回；先 executePostedLayout() 再转给
 *   commonListView->setPositionForIndex（**只有 QIconModeViewBase 实现，
 *   qlistview_p.h:109 基类空实现、:240 IconMode 覆写** ⇒ ListMode 是空操作）。
 * - QIconModeViewBase::setPositionForIndex（qlistview.cpp:2869-2880）：
 *   update 旧位 → moveItem(row, position) → update 新位，contentsSize 变了就
 *   viewUpdateGeometries()（滚动范围跟随）。
 * - QIconModeViewBase::moveItem（qlistview.cpp:3338-3356）：rect.topLeft =
 *   dest、尺寸不变，moved 位集置位，contentsSize 取新旧包围盒。
 * - doDynamicLayout（qlistview.cpp:3202-3220）：`if (!moved.testBit(row))`
 *   才按流/网格摆位 ⇒ moved 行在后续重排中保持自定义位置；流位置照常推进。
 * - QIconModeViewBase::snapToGrid（qlistview.cpp:3358-3363）：
 *   `x - x % grid.width(), y - y % grid.height()`。
 * - moved 位清除：QListView::reset（qlistview.cpp:644-651）→ clear()
 *   （QIconModeViewBase::clear :3394-3399 `moved.clear()`）；setViewMode
 *   （:427-428 delete 旧 commonListView）同理；setRootIndex（:655-662）。
 * 本库锁定：① 闸（Static/ListMode/越界/NULL 不动）；② Free 摆位后
 * visualRect + indexAt 跟随、旧位不再命中；③ snapToGrid 网格对齐；
 * ④ 内容尺寸/滚动范围随摆位增长；⑤ moved 位跨重排保持、reset 清除。
 */

/** @brief 闸：Static 或 ListMode 下 setPositionForIndex 不生效（Qt :1332 + 空实现）。 */
XQ_TEST(XListView, setPositionForIndexGatedByModeAndMovement)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XRect r;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeMeasured(&probe, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);
    XWidget_resize((XWidget*)lv, 200, 120);
    XListView_setGridSize(lv, 80, 24);

    /* 缺省 Static + ListMode：调用不崩，几何不动。 */
    r = XListView_visualRect(lv, 0);
    XListView_setPositionForIndex(lv, 99, 77, 0);
    {
        XRect r2 = XListView_visualRect(lv, 0);
        XQ_CHECK(r2.x == r.x && r2.y == r.y);
    }
    /* IconMode 但 Static：Qt :1332 `movement == Static` 早退。 */
    XListView_setViewMode(lv, XListViewViewMode_IconMode);
    XListView_setMovement(lv, XListViewMovement_Static);
    XListView_setGridSize(lv, 80, 24);
    r = XListView_visualRect(lv, 0);
    XListView_setPositionForIndex(lv, 99, 77, 0);
    {
        XRect r2 = XListView_visualRect(lv, 0);
        XQ_CHECK(r2.x == r.x && r2.y == r.y);
    }
    /* Free + IconMode：生效（下一个用例详锁）。 */
    XListView_setMovement(lv, XListViewMovement_Free);
    XListView_setPositionForIndex(lv, 99, 77, 0);
    r = XListView_visualRect(lv, 0);
    XQ_EQ_I64(r.x, 99);
    XQ_EQ_I64(r.y, 77);
    /* 越界行 / NULL 视图：无操作。 */
    XListView_setPositionForIndex(lv, 11, 22, 99);
    r = XListView_visualRect(lv, 0);
    XQ_EQ_I64(r.x, 99);
    XListView_setPositionForIndex(NULL, 11, 22, 0);
    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief Free 摆位：visualRect/indexAt 跟随新位，旧位不再命中该行。 */
XQ_TEST(XListView, setPositionForIndexMovesVisualRectAndIndexAt)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XRect r;
    int row = -9;
    int col = -9;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeMeasured(&probe, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);
    XWidget_resize((XWidget*)lv, 200, 120);
    XListView_setViewMode(lv, XListViewViewMode_IconMode);
    XListView_setMovement(lv, XListViewMovement_Free);
    XListView_setGridSize(lv, 80, 24);

    /* 摆位前 row1 在步进内居中：x = 80+30 = 110、y=0，尺寸 20x24。 */
    r = XListView_visualRect(lv, 1);
    XQ_EQ_I64(r.x, 110);
    XQ_EQ_I64(r.y, 0);
    XQ_EQ_I64(r.width, 20);
    XQ_EQ_I64(r.height, 24);

    /* Free：任意坐标摆位（Qt moveItem :3346 `item->move(dest)`）。 */
    XListView_setPositionForIndex(lv, 150, 50, 1);
    r = XListView_visualRect(lv, 1);
    XQ_EQ_I64(r.x, 150);
    XQ_EQ_I64(r.y, 50);
    XQ_EQ_I64(r.width, 20);      /* 尺寸不变（moveItem 只改 topLeft）。 */
    XQ_EQ_I64(r.height, 24);

    /* 命中跟随：新位中心命中 row1（虚槽入口 = 视图命中测试）。 */
    XQ_CHECK(XAbstractItemView_indexAt_base(&lv->m_base, 155, 55, &row, &col));
    XQ_EQ_I64(row, 1);
    /* 旧位不再命中 row1（可能落在别的行或空处）。 */
    {
        int oldRow = -9;
        if (XAbstractItemView_indexAt_base(&lv->m_base, 115, 5, &oldRow, &col))
            XQ_CHECK(oldRow != 1);
        else
            XQ_CHECK(true);
    }
    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief snapToGrid：逐轴向下吸附到 gridSize 整数倍（qlistview.cpp:3358-3363）。 */
XQ_TEST(XListView, snapToGridAlignsAxes)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XPoint p;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeMeasured(&probe, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);
    XListView_setGridSize(lv, 80, 24);

    p = XListView_snapToGrid(lv, 95, 35);
    XQ_EQ_I64(p.x, 80);
    XQ_EQ_I64(p.y, 24);
    p = XListView_snapToGrid(lv, 160, 48);
    XQ_EQ_I64(p.x, 160);
    XQ_EQ_I64(p.y, 48);
    /* 负坐标按 C/Qt 的余数口径（向 0 取整而非 floor）。 */
    p = XListView_snapToGrid(lv, -5, -7);
    XQ_EQ_I64(p.x, 0);
    XQ_EQ_I64(p.y, 0);
    /* 网格未启用（<=0）⇒ 原值返回（Qt 除零未定义，本库安全钳位）。 */
    XListView_setGridSize(lv, -1, -1);
    p = XListView_snapToGrid(lv, 95, 35);
    XQ_EQ_I64(p.x, 95);
    XQ_EQ_I64(p.y, 35);
    /* NULL 视图：零值（安全返回）。 */
    p = XListView_snapToGrid(NULL, 95, 35);
    XQ_EQ_I64(p.x, 0);
    XQ_EQ_I64(p.y, 0);
    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief 摆位扩展内容区 ⇒ 滚动范围增长（qlistview.cpp:2878-2879 的
 *         viewUpdateGeometries）；moved 位跨重排保持、reset 清除（:3398）。 */
XQ_TEST(XListView, setPositionForIndexGrowsRangeAndResetClears)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XScrollBar* hsb;
    XScrollBar* vsb;
    XRect r;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeMeasured(&probe, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);
    XWidget_resize((XWidget*)lv, 200, 120);
    XListView_setViewMode(lv, XListViewViewMode_IconMode);
    XListView_setMovement(lv, XListViewMovement_Free);
    XListView_setGridSize(lv, 80, 24);

    hsb = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)lv);
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)lv);
    XQ_REQUIRE(hsb != NULL && vsb != NULL);
    XAbstractItemView_doItemsLayout(&lv->m_base);
    XQ_EQ_I64(XScrollBar_maximum(hsb), 0);
    XQ_EQ_I64(XScrollBar_maximum(vsb), 0);

    /* 摆到视口外 ⇒ 两维范围都增长（moveItem 的 contentsSize 包围盒）。 */
    XListView_setPositionForIndex(lv, 500, 300, 1);
    XQ_CHECK_MSG(XScrollBar_maximum(hsb) > 0,
                 "横向摆位越界必须扩展水平滚动范围（qlistview.cpp:2878）");
    XQ_CHECK_MSG(XScrollBar_maximum(vsb) > 0,
                 "纵向摆位越界必须扩展垂直滚动范围（qlistview.cpp:2878）");

    /* moved 位跨重排保持（doDynamicLayout :3202 的 !moved.testBit）。 */
    XListView_setSpacing(lv, 3);
    r = XListView_visualRect(lv, 1);
    XQ_EQ_I64(r.x, 500);
    XQ_EQ_I64(r.y, 300);

    /* reset ⇒ clear() ⇒ moved 位清零，回到流槽位（x=110、y=0）。 */
    XAbstractItemView_reset(&lv->m_base);
    r = XListView_visualRect(lv, 1);
    XQ_EQ_I64(r.x, 110);
    XQ_EQ_I64(r.y, 0);
    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

#if XWINDOWEVENT_ON

/* ==================== [SP-09b 2026-12-06] 拖放驱动摆位 ====================
 * Qt 6.8.3 依据（qlistview.cpp）：
 * - QListView::dragMoveEvent（:863-870）先交 commonListView->
 *   filterDragMoveEvent；QIconModeViewBase::filterDragMoveEvent（:2983-3024）
 *   记录 draggedItemsPos（= e->position() + offset）并 **不改条目矩形**
 *   （只做视口重绘）⇒ 拖动经过已摆位项时矩形不变。
 * - QListView::dropEvent（:874-951）末段交 filterDropEvent；
 *   QIconModeViewBase::filterDropEvent（:2932-2974）：`end = e->position()
 *   + offset`（:2939），`delta = Snap ? snapToGrid(end)-snapToGrid(start)
 *   : end-start`（:2947-2948，start=pressedPosition）；逐选中行
 *   `dest = rect.topLeft()+delta` → moveItem（:2958-2963，:3338-3356 只改
 *   topLeft、尺寸不变）→ emitIndexesMoved（:2968）→ accept（:2969）。
 * - 本库有界子集：拖动链只记录起/止内容坐标（dragMove 不改几何）；
 *   放置经矩形冲突门（目标矩形与已摆位非选中行相交即拒，fail-closed）
 *   后走 `XListView_setPositionForIndex` 落位；intersectingSet/BSP 树
 *   （qlistview.cpp:3263-3336）不做（登记 leftover）。
 * 本组锁定：① 拖动经过已摆位项矩形不变；② 放置落位 + indexesMoved；
 * ③ 冲突拒落；④ Snap 逐轴吸附；⑤ Static/非图标模式闸外回落基类。
 */

/** @brief 拖放摆位夹具：4 行测量视图 + IconMode + grid 80x24、200x120。
 *  @return 视图（调用方删除）；outModel 借用（调用方删除）。 */
static XListView* xqLv_makeIconDrag(XQLvSizeDelegate* probe, int movement,
                                    XAbstractItemModel** outModel)
{
    XListView* lv = xqLv_makeMeasured(probe, outModel);
    if (!lv) return NULL;
    XListView_setViewMode(lv, XListViewViewMode_IconMode);
    XListView_setMovement(lv, movement);
    XListView_setGridSize(lv, 80, 24);
    XWidget_resize((XWidget*)lv, 200, 120);
    return lv;
}

/** @brief 锁①+②：拖动经过已摆位项矩形不变；放置按 delta 落位 + 信号。 */
XQ_TEST(XListView, iconDragOverPlacedItemKeepsRectsAndDropLands)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XRect before[4];
    XRect r;
    XDropEvent* ev;
    int i;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeIconDrag(&probe, XListViewMovement_Free, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);

    /* 行 1 预先摆位到 (150,50) = 「已摆位项」（moved 位）。 */
    XListView_setPositionForIndex(lv, 150, 50, 1);
    r = XListView_visualRect(lv, 1);
    XQ_EQ_I64(r.x, 150);
    XQ_EQ_I64(r.y, 50);
    /* 选中行 2（被拖动行）。 */
    XAbstractItemView_setCurrentIndex(&lv->m_base, 2, 0);
    for (i = 0; i < 4; ++i) before[i] = XListView_visualRect(lv, i);
    XQ_CHECK(before[2].width > 0);

    /* 真实按下播种（mousePress 链 = Qt pressedPosition，qabstractitemview.cpp:
     * 1829-1834；同时驱动摆位会话起点播种——复审②修正后起点在按下时刷新）。 */
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   before[2].x + 4, before[2].y + 4,
                   XMouseButton_LeftButton, XMouseButton_LeftButton);
    XQ_EQ_I64(lv->m_base.m_dragPressX, before[2].x + 4);
    XQ_EQ_I64(lv->m_base.m_dragPressY, before[2].y + 4);

    /* ① 拖动经过已摆位行 1 的矩形：只记位置，任何行矩形都不变。 */
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_MOVE, before[1].x + 5,
                            before[1].y + 5, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(XEvent_isAccepted((XEvent*)ev),
                 "图标模式 dragMove 应接受（qlistview.cpp:863-870 filter 链）");
    XClassDelete((XClass*)ev);
    for (i = 0; i < 4; ++i) {
        XRect now = XListView_visualRect(lv, i);
        XQ_CHECK_MSG(now.x == before[i].x && now.y == before[i].y &&
                         now.width == before[i].width &&
                         now.height == before[i].height,
                     "拖动经过已摆位项时行 %d 矩形必须不变", i);
    }

    /* ② 放置落位：delta = drop − press = (0,70)，行 2 搬到 before[2]+(0,70)。 */
    g_lvMovedHits = 0;
    g_lvMovedCount = -1;
    XObject_connect((XObject*)lv, XSignal(XListView_indexesMoved_signal),
                    (XObject*)lv, xqLv_indexesMovedSlot,
                    XConnectionType_Direct);
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DROP, lv->m_base.m_dragPressX,
                            lv->m_base.m_dragPressY + 70,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(XEvent_isAccepted((XEvent*)ev),
                 "图标模式放置应接受（qlistview.cpp:2969 e->accept()）");
    XClassDelete((XClass*)ev);
    r = XListView_visualRect(lv, 2);
    XQ_CHECK_MSG(r.x == before[2].x && r.y == before[2].y + 70,
                 "放置后行 2 应落在原位 + delta（%d,%d != %d,%d）", r.x, r.y,
                 before[2].x, before[2].y + 70);
    XQ_EQ_I64(r.width, before[2].width);   /* moveItem 只改 topLeft。 */
    XQ_EQ_I64(r.height, before[2].height);
    r = XListView_visualRect(lv, 1);
    XQ_CHECK_MSG(r.x == 150 && r.y == 50,
                 "放置只搬选中行，已摆位行矩形不变");
    XQ_EQ_I64(g_lvMovedHits, 1);
    XQ_EQ_I64(g_lvMovedCount, 1);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief 锁③：放置目标矩形与已摆位非选中行相交 ⇒ 冲突拒落（不改几何、
 *         事件 ignore、不发 indexesMoved）。 */
XQ_TEST(XListView, iconDropConflictRejectsReposition)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XRect before[4];
    XRect r;
    XDropEvent* ev;
    int i;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeIconDrag(&probe, XListViewMovement_Free, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);

    XListView_setPositionForIndex(lv, 150, 50, 1);
    XAbstractItemView_setCurrentIndex(&lv->m_base, 0, 0);
    for (i = 0; i < 4; ++i) before[i] = XListView_visualRect(lv, i);
    /* 真实按下播种（mousePress 链，见用例①注释）。 */
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   before[0].x + 4, before[0].y + 4,
                   XMouseButton_LeftButton, XMouseButton_LeftButton);
    XQ_EQ_I64(lv->m_base.m_dragPressX, before[0].x + 4);

    g_lvMovedHits = 0;
    XObject_connect((XObject*)lv, XSignal(XListView_indexesMoved_signal),
                    (XObject*)lv, xqLv_indexesMovedSlot,
                    XConnectionType_Direct);
    /* 落点 = 已摆位行 1 中心：行 0 目标矩形 (150,50) 与行 1 完全重叠。 */
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DROP, 160, 62, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(!XEvent_isAccepted((XEvent*)ev),
                 "矩形冲突放置必须拒（fail-closed ignore）");
    XClassDelete((XClass*)ev);
    for (i = 0; i < 4; ++i) {
        XRect now = XListView_visualRect(lv, i);
        XQ_CHECK_MSG(now.x == before[i].x && now.y == before[i].y,
                     "冲突拒落后行 %d 矩形必须不变", i);
    }
    XQ_EQ_I64(g_lvMovedHits, 0);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief 锁④：Snap 模式 delta 逐轴网格吸附（qlistview.cpp:2947-2948
 *         snapToGrid(end) − snapToGrid(start)）。 */
XQ_TEST(XListView, iconSnapDropDeltaSnapsToGrid)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XRect r;
    XDropEvent* ev;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeIconDrag(&probe, XListViewMovement_Snap, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);

    XListView_setPositionForIndex(lv, 150, 50, 1);
    XAbstractItemView_setCurrentIndex(&lv->m_base, 0, 0);
    r = XListView_visualRect(lv, 0);
    XQ_CHECK(r.width > 0);
    /* 真实按下播种：(34,4) ⇒ snap (0,0)（mousePress 链）。 */
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS, r.x + 4, r.y + 4,
                   XMouseButton_LeftButton, XMouseButton_LeftButton);
    XQ_EQ_I64(lv->m_base.m_dragPressX, r.x + 4);
    /* 落点 (165,70) ⇒ snap (160,48)；delta = (160,48) − (0,0)。 */
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DROP, 165, 70, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK(XEvent_isAccepted((XEvent*)ev));
    XClassDelete((XClass*)ev);
    r = XListView_visualRect(lv, 0);
    XQ_CHECK_MSG(r.x == 190 && r.y == 48,
                 "Snap 放置 delta 必须逐轴网格吸附（%d,%d != 190,48）",
                 r.x, r.y);
    XQ_EQ_I64(r.width, 20);
    XQ_EQ_I64(r.height, 24);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief 锁⑤：IconMode 但 movement=Static ⇒ 摆位闸外，dragMove/drop
 *         回落基类（缺省模型不可落 ⇒ ignore），矩形零变化（同源闸见
 *         setPositionForIndexGatedByModeAndMovement）。 */
XQ_TEST(XListView, iconDragGateExcludedOnStaticMovement)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XRect r0;
    XRect r1;
    XDropEvent* ev;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeIconDrag(&probe, XListViewMovement_Static, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);
    /* setViewMode(IconMode) 的 Free 缺省联动被后续显式 setMovement(Static)
     * 的 MOVEMENT 属性位压住 ⇒ IconMode + Static 的闸外组合。 */
    XQ_EQ_I64(XListView_viewMode(lv), XListViewViewMode_IconMode);
    XQ_EQ_I64(XListView_movement(lv), XListViewMovement_Static);
    r0 = XListView_visualRect(lv, 0);
    XQ_CHECK(r0.width > 0);
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS, r0.x + 4, r0.y + 4,
                   XMouseButton_LeftButton, XMouseButton_LeftButton);

    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_MOVE, 155, 55,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(!XEvent_isAccepted((XEvent*)ev),
                 "Static dragMove 必须回落基类门（缺省不可落 ignore）");
    XClassDelete((XClass*)ev);
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DROP, 160, 60, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XClassDelete((XClass*)ev);
    r1 = XListView_visualRect(lv, 1);
    XQ_CHECK_MSG(r1.x == 110 && r1.y == 0,
                 "闸外路径矩形零变化（行 1 仍在网格槽位 %d,%d）", r1.x, r1.y);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief 锁⑥（复审②修正）：无按下会话（无 mousePress / 无 dragMove）
 *         的直投 DROP 必须 fail-closed——摆位链不接管、回落基类（缺省
 *         模型不可落 ⇒ ignore）、矩形零变化、不发 indexesMoved。
 *         原「从 m_dragPressX/Y 播种 + <0 哨兵」是死分支（基类 init 置 0），
 *         直投 DROP 会带 start=(0,0)+offset 摆到垃圾位（fail-open）。 */
XQ_TEST(XListView, iconDropWithoutSessionFailsClosed)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XRect r0;
    XDropEvent* ev;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeIconDrag(&probe, XListViewMovement_Free, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);
    XAbstractItemView_setCurrentIndex(&lv->m_base, 0, 0);
    r0 = XListView_visualRect(lv, 0);
    XQ_CHECK(r0.width > 0);
    /* 刻意不按下、不 dragMove：m_dragPosValid == 0（无会话）。 */
    g_lvMovedHits = 0;
    XObject_connect((XObject*)lv, XSignal(XListView_indexesMoved_signal),
                    (XObject*)lv, xqLv_indexesMovedSlot,
                    XConnectionType_Direct);
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DROP, 160, 60, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(!XEvent_isAccepted((XEvent*)ev),
                 "无拖动会话的直投 DROP 必须 fail-closed 回落基类");
    XClassDelete((XClass*)ev);
    r0 = XListView_visualRect(lv, 0);
    XQ_CHECK_MSG(r0.x == 30 && r0.y == 0,
                 "无会话放置不得搬行（矩形须保持在槽位 %d,%d）", r0.x, r0.y);
    XQ_EQ_I64(g_lvMovedHits, 0);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief 锁⑦（复审①修正）：DRAG_LEAVE 作废拖动会话——按下+dragMove
 *         激活会话后离开视图，随后的 DROP 必须 fail-closed（会话已清，
         不能拿残留起/止点摆位）。对标 Qt filterDragLeaveEvent 的
 *         draggedItemsPos=(-1,-1) 复位（qlistview.cpp:2976-2981）。 */
XQ_TEST(XListView, iconDragLeaveClearsSessionState)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XRect r0;
    XDropEvent* ev;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeIconDrag(&probe, XListViewMovement_Free, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);
    XAbstractItemView_setCurrentIndex(&lv->m_base, 0, 0);
    r0 = XListView_visualRect(lv, 0);
    XQ_CHECK(r0.width > 0);
    /* 会话激活：按下 + dragMove。 */
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS, r0.x + 4, r0.y + 4,
                   XMouseButton_LeftButton, XMouseButton_LeftButton);
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_MOVE, 100, 50,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XClassDelete((XClass*)ev);
    /* 拖动取消：DRAG_LEAVE ⇒ 会话态必须清零（复审①修正点）。 */
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_LEAVE, 199, 119,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XClassDelete((XClass*)ev);
    /* 取消后的迟到大 DROP：fail-closed，不摆位。 */
    g_lvMovedHits = 0;
    XObject_connect((XObject*)lv, XSignal(XListView_indexesMoved_signal),
                    (XObject*)lv, xqLv_indexesMovedSlot,
                    XConnectionType_Direct);
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DROP, 200, 100,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(!XEvent_isAccepted((XEvent*)ev),
                 "DRAG_LEAVE 作废会话后的 DROP 必须 fail-closed");
    XClassDelete((XClass*)ev);
    r0 = XListView_visualRect(lv, 0);
    XQ_CHECK_MSG(r0.x == 30 && r0.y == 0,
                 "取消会话后的迟到放置不得搬行（%d,%d != 30,0）", r0.x, r0.y);
    XQ_EQ_I64(g_lvMovedHits, 0);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief 锁⑧（复审①修正）：连续两次拖放会话互不串起点——会话 1 以
 *         DRAG_LEAVE 取消（非摆位收尾，复审报告的可复现残留路径）后，
 *         会话 2 的按下必须重播种起点，第二次 delta 只按第二次按下点算，
 *         不得继承第一次的起/止点造成叠加错位。 */
XQ_TEST(XListView, iconDragSecondSessionReseedsStart)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XRect r;
    XDropEvent* ev;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeIconDrag(&probe, XListViewMovement_Free, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);
    XAbstractItemView_setCurrentIndex(&lv->m_base, 0, 0);
    /* 会话 1：按下 (34,4) → dragMove → DRAG_LEAVE 取消（不走 drop 收口，
     * 模拟「拖动中途离开视图/取消拖放」——复审报告的残留路径）。 */
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 34, 4,
                   XMouseButton_LeftButton, XMouseButton_LeftButton);
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_MOVE, 60, 40,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XClassDelete((XClass*)ev);
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_LEAVE, 199, 119,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XClassDelete((XClass*)ev);
    /* 会话 2：按下 (40,80) → 放置 (40,90)，delta (0,10) ⇒ 行 0 落 (30,10)。
     * 若起点未重播种（沿用会话 1 起点 (34,4)），delta 会是 (6,86) ⇒ 行 0
     * 被搬到 (36,86) 叠加错位。 */
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 40, 80,
                   XMouseButton_LeftButton, XMouseButton_LeftButton);
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DROP, 40, 90, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK(XEvent_isAccepted((XEvent*)ev));
    XClassDelete((XClass*)ev);
    r = XListView_visualRect(lv, 0);
    XQ_CHECK_MSG(r.x == 30 && r.y == 10,
                 "第二次拖放必须按新按下点算 delta（%d,%d != 30,10）",
                 r.x, r.y);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief [B8④] contentsSize 收缩分支：落位只向原点搬 ⇒ 并集外维不增长
 *         而真实包围盒收缩，内容尺寸按全表扫描收口（Qt qlistview.cpp:
 *         2966-2973 `if (contentsSize != contents) { if (…<=…) updateContentsSize(); }
 *         viewUpdateGeometries(); }`，updateContentsSize = :3403-3409）。
 *  @details 场景：行 2 预摆到 (500,0)（并集 W 涨到 ~580 且含**旧位外延**），
 *           再把行 2 拖向 (10,100)——本轮并集只有 H 增长、W 因旧位外延
 *           滞留 ⇒ 内层「W 未增长」命中 ⇒ 全表扫真实包围盒收口。
 *           **判据窗口**：收口断言必须在 DROP 返回后、任何会触发
 *           ensureLayout 的查询（visualRect/indexAt）之前读
 *           m_contentWidth/H——下一布局趟会按全表扫描自然收敛出同一
 *           值（Qt 同款「下一趟自然收敛」），窗口外读数判不出分支在不在。
 *           期望值由 DROP 前捕获的各行矩形 + 落位点推出（滚动偏移 0 ⇒
 *           视口坐标 = 内容坐标），不触发任何布局查询。 */
XQ_TEST(XListView, iconDropShrinksContentsSize)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XRect r;
    XRect before2;
    XRect others[4];
    XDropEvent* ev;
    int wBefore;
    int hBefore;
    int expW;
    int expH;
    int i;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeIconDrag(&probe, XListViewMovement_Free, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);

    /* 行 2 预摆到 (500,0)：并集 W 涨到 500+宽（含旧位外延）。 */
    XListView_setPositionForIndex(lv, 500, 0, 2);
    before2 = XListView_visualRect(lv, 2);
    XQ_CHECK(before2.x == 500 && before2.y == 0 && before2.width > 0);
    wBefore = lv->m_contentWidth;
    hBefore = lv->m_contentHeight;
    XQ_CHECK_MSG(wBefore >= 500 + before2.width,
                 "预摆后内容宽应含行 2 外延（wBefore=%d）", wBefore);

    /* 选中行 2 + 按下 (504,4)（行 2 矩形内；indexAt 无视口裁剪）。 */
    XAbstractItemView_setCurrentIndex(&lv->m_base, 2, 0);
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 504, 4,
                   XMouseButton_LeftButton, XMouseButton_LeftButton);

    /* DROP 前捕获其余行矩形（此刻布局干净；按下会跑 ensureLayout，但
     * 矩形与内容尺寸不因按下变化）⇒ 推出收口期望值。 */
    for (i = 0; i < 4; ++i) others[i] = XListView_visualRect(lv, i);
    expW = 10 + before2.width;
    expH = 100 + before2.height;
    for (i = 0; i < 4; ++i) {
        if (i == 2) continue;
        if (others[i].width <= 0 || others[i].height <= 0) continue;
        if (others[i].x + others[i].width > expW)
            expW = others[i].x + others[i].width;
        if (others[i].y + others[i].height > expH)
            expH = others[i].y + others[i].height;
    }

    /* 放置 (14,104)：delta = (-490,+100) ⇒ 行 2 落 (10,100)。 */
    g_lvMovedHits = 0;
    XObject_connect((XObject*)lv, XSignal(XListView_indexesMoved_signal),
                    (XObject*)lv, xqLv_indexesMovedSlot,
                    XConnectionType_Direct);
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DROP, 14, 104, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(XEvent_isAccepted((XEvent*)ev), "放置应接受");
    XClassDelete((XClass*)ev);
    XQ_EQ_I64(g_lvMovedHits, 1);

    /* 收口断言（DROP 返回后立即读，未经任何布局查询）：本轮并集仅 H
     * 增长、W 因旧位外延滞留 wBefore ⇒ 收缩分支命中，W 必须回落到真实
     * 包络（expW < wBefore），H = 落位后的真实包络（expH）。 */
    XQ_CHECK_MSG(wBefore > expW, "前置：旧位外延应大于真实包络（%d vs %d）",
                 wBefore, expW);
    XQ_EQ_I64(lv->m_contentWidth, expW);
    XQ_EQ_I64(lv->m_contentHeight, expH);

    /* 终态（此后布局查询自然收敛同值）：行 2 矩形在 (10,100) 尺寸不变。 */
    r = XListView_visualRect(lv, 2);
    XQ_CHECK_MSG(r.x == 10 && r.y == 100 && r.width == before2.width &&
                     r.height == before2.height,
                 "行 2 应落 (10,100) 且尺寸不变（%d,%d,%d,%d）", r.x, r.y,
                 r.width, r.height);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/* ==================== [B8B 2026-12-10] dragMove 落点三分判 ====================
 * Qt 6.8.3 依据（本机源码现场 grep/sed -n 实读；任务书旧记 :2993-2999
 * 是错误行号，已按实读订正）：
 * - QListView::dragMoveEvent（qlistview.cpp:862-871）：先交
 *   commonListView->filterDragMoveEvent，false 才回落基链。
 * - QIconModeViewBase::filterDragMoveEvent（qlistview.cpp:2983-3024）：
 *   :2990-2994 外部源（`e->source() != qq`）⇒ 恢复接受态 + return false
 *   （= 基链闸裁决）；:3000 会话坐标先记；:3013-3018 接受三分判——
 *   自身选中项 / DropEnabled 条目 / 空区（`!index.isValid()`）三枝 accept，
 *   其余保持 ignore。
 * - 基链 OnViewport（qabstractitemview.cpp:2110-2115）：`dropIndicatorRect
 *   = QRect()` 且 `isIndexDropEnabled(rootIndex())` 才 accept——root 不可
 *   落即空区不 accept、指示线清空；Qt 缺省模型 flags(无效索引) = 空位集
 *   （qabstractitemmodel.cpp:2457-2462）⇒ 缺省下空区确实不可落。
 * 本组锁定：① 内部源 item 命中 ⇒ accept + 指示线非空；② 内部源空区 ⇒
 * 不 accept + 指示线清空；③ 外部源（×InternalMove）⇒ ignore 且不残留
 * 指示线（对照段：同点内部源 accept，证源闸是唯一变量）；④ 外部源 +
 * DropEnabled=1 ⇒ 基链闸 accept（图标链不接管）。
 * **差异登记（详注见 VXListView_dragMoveEvent 函数头）**：① 枝放宽
 * （Qt 要求自身选中或 DropEnabled，X 收「命中即收」以保 SP-09b 锁①）；
 * ② 枝从紧（Qt 图标链 :3017-3018 空区显式 accept，X 按任务书锁定②不
 * accept）。
 */

/* 派生模型复用本文件既有的 XQLvDropModel（:2800 起，flags 的
 * ItemIsDropEnabled 已在本批加 m_dropEnabled 开关、init 第三参缺省侧
 * 传 1 = 既有口径；supportedDropActions 含 Move）。下面四个用例各自
 * 补条目文本（a/bb/ccc/dddd，与 xqLv_makeMeasured 同款 ⇒ 复用测量探针
 * 时条目几何与既有图标夹具逐像素一致）。 */

/** @brief 锁①：内部源 dragMove 落在条目上 ⇒ accept + 指示线非空。
 *  @details Qt 三分判第①枝（qlistview.cpp:3013-3016 自身选中/
 *           DropEnabled ⇒ accept）；指示线由基类先行置位（X 架构：
 *           基类 dragMove 在前、图标链在后，见 VXListView_dragMoveEvent
 *           复审③注），DropEnabled=1 ⇒ OnItem 满格框不降级
 *           （qabstractitemview.cpp:2109-2111）。source 不设（§B6 口径：
 *           空 = 内部拖源）。 */
XQ_TEST(XListView, dragMoveInternalOnItemAcceptsKeepsIndicator)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* mMeasured = NULL;
    XQLvDropModel dm;
    XRect r0;
    XDropEvent* ev;
    int dx = -1;
    int dy = -1;
    int dw = -1;
    int dh = -1;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeIconDrag(&probe, XListViewMovement_Free, &mMeasured);
    XQ_REQUIRE(lv != NULL && mMeasured != NULL);
    xqLvDropModel_init(&dm, 4, 1);
    XAbstractItemModel_setData_2(&dm.m_base, 0, 0, "a");
    XAbstractItemModel_setData_2(&dm.m_base, 1, 0, "bb");
    XAbstractItemModel_setData_2(&dm.m_base, 2, 0, "ccc");
    XAbstractItemModel_setData_2(&dm.m_base, 3, 0, "dddd");
    XAbstractItemView_setModel_base(&lv->m_base, (XAbstractItemModel*)&dm);
    r0 = XListView_visualRect(lv, 0);
    XQ_CHECK(r0.width > 0 && r0.height > 0);

    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_MOVE, r0.x + r0.width / 2,
                            r0.y + r0.height / 2, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(XEvent_isAccepted((XEvent*)ev),
                 "内部源 item 命中应接受（qlistview.cpp:3013-3016）");
    XQ_CHECK_MSG(XAbstractItemView_dropIndicatorRect(&lv->m_base, &dx, &dy,
                                                     &dw, &dh),
                 "item 命中应持有非空指示线");
    XQ_EQ_I64(XAbstractItemView_dropIndicatorPosition(&lv->m_base),
              XAbstractItemViewDropIndicatorPosition_OnItem);
    /* OnItem 满格框 = 条目本体矩形（qabstractitemview.cpp:2106-2108
     * `d->dropIndicatorRect = rect`）。 */
    XQ_EQ_I64(dx, r0.x);
    XQ_EQ_I64(dy, r0.y);
    XQ_EQ_I64(dw, r0.width);
    XQ_EQ_I64(dh, r0.height);
    XClassDelete((XClass*)ev);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)mMeasured);
    XClassDeinit((XClass*)&dm);
    XClassDeinit((XClass*)&probe);
}

/** @brief 锁②：内部源 dragMove 落在空区 ⇒ 不 accept + 指示线清空。
 *  @details Qt 基链 OnViewport 口径（qabstractitemview.cpp:2110-2115）：
 *           dropIndicatorRect=QRect() 且 root 不可落即不 accept；本框架
 *           xaiv_isIndexDropEnabled 对 row<0 恒 false。**差异登记**：
 *           Qt 图标链 :3017-3018 空区显式 accept（"allow dropping in
 *           empty areas"），本库按任务书锁定②从紧不 accept。会话坐标
 *           仍记录（Qt :3000 draggedItemsPos 在接受判定之前无条件更新）
 *           ⇒ 空区悬停不打断拖动会话。 */
XQ_TEST(XListView, dragMoveInternalOnEmptyRejectsAndClearsIndicator)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* mMeasured = NULL;
    XQLvDropModel dm;
    XDropEvent* ev;
    int dx = -1;
    int dy = -1;
    int dw = -1;
    int dh = -1;
    int hr = -1;
    int hc = -1;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeIconDrag(&probe, XListViewMovement_Free, &mMeasured);
    XQ_REQUIRE(lv != NULL && mMeasured != NULL);
    xqLvDropModel_init(&dm, 4, 1);
    XAbstractItemModel_setData_2(&dm.m_base, 0, 0, "a");
    XAbstractItemModel_setData_2(&dm.m_base, 1, 0, "bb");
    XAbstractItemModel_setData_2(&dm.m_base, 2, 0, "ccc");
    XAbstractItemModel_setData_2(&dm.m_base, 3, 0, "dddd");
    XAbstractItemView_setModel_base(&lv->m_base, (XAbstractItemModel*)&dm);
    /* (150,100)：远离条目带（条目都在 x<60）、也远离边缘自动滚动带。 */
    XQ_REQUIRE(!XAbstractItemView_indexAt_base(&lv->m_base, 150, 100,
                                               &hr, &hc));

    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_MOVE, 150, 100,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(!XEvent_isAccepted((XEvent*)ev),
                 "内部源空区不得接受（qabstractitemview.cpp:2110-2115）");
    XQ_CHECK_MSG(!XAbstractItemView_dropIndicatorRect(&lv->m_base, &dx, &dy,
                                                      &dw, &dh),
                 "空区必须清空指示线矩形");
    XQ_EQ_I64(XAbstractItemView_dropIndicatorPosition(&lv->m_base),
              XAbstractItemViewDropIndicatorPosition_OnViewport);
    /* 会话仍激活且坐标已记（Qt :3000）：后续 DROP 能按 delta 摆位。 */
    XQ_EQ_I64(lv->m_dragPosValid, 1);
    XQ_EQ_I64(lv->m_dragCurX, 150);
    XQ_EQ_I64(lv->m_dragCurY, 100);
    XClassDelete((XClass*)ev);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)mMeasured);
    XClassDeinit((XClass*)&dm);
    XClassDeinit((XClass*)&probe);
}

/** @brief 锁③：外部源 × InternalMove ⇒ ignore 且不残留指示线；对照段
 *         同点换内部源 ⇒ accept（证「源」是唯一变量）。
 *  @details Qt 链路：图标链 :2990-2994 外部源 return false ⇒ 基链
 *           qabstractitemview.cpp:2062-2065 InternalMove 按
 *           `event->source() != this` 早退（bare return，净结果=未接受）。
 *           本框架基链读不到 source（§B6 差异登记①：平台恒填接收窗口）
 *           ⇒ 该闸在 XListView 图标链收口（源判定 helper 同 §B6 口径：
 *           source 空/自身/顶层控件/窗口句柄均视为内部）。DropEnabled=0
 *           按锁定③口径布置（同点 DropEnabled=0 时基链 Above/Below 插入
 *           原本会 accept，恰好证外部源闸把它翻回 ignore）。 */
XQ_TEST(XListView, dragMoveExternalSourceInternalMoveIgnored)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* mMeasured = NULL;
    XQLvDropModel dm;
    XRect r0;
    XDropEvent* ev;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeIconDrag(&probe, XListViewMovement_Free, &mMeasured);
    XQ_REQUIRE(lv != NULL && mMeasured != NULL);
    xqLvDropModel_init(&dm, 4, 0);
    XAbstractItemModel_setData_2(&dm.m_base, 0, 0, "a");
    XAbstractItemModel_setData_2(&dm.m_base, 1, 0, "bb");
    XAbstractItemModel_setData_2(&dm.m_base, 2, 0, "ccc");
    XAbstractItemModel_setData_2(&dm.m_base, 3, 0, "dddd");
    XAbstractItemView_setModel_base(&lv->m_base, (XAbstractItemModel*)&dm);
    XAbstractItemView_setDragDropMode(
        &lv->m_base, XAbstractItemViewDragDropMode_InternalMove);
    r0 = XListView_visualRect(lv, 0);
    XQ_CHECK(r0.width > 0 && r0.height > 0);

    /* 外部源：挂在测量模型对象上（非视图/窗口/句柄 ⇒ 外部）。 */
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_MOVE, r0.x + r0.width / 2,
                            r0.y + r0.height / 2, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    XDropEvent_setSource(ev, (XObject*)mMeasured);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(!XEvent_isAccepted((XEvent*)ev),
                 "外部源 × InternalMove 必须 ignore（Qt :2062-2065）");
    {
        int dx = -1;
        int dy = -1;
        int dw = -1;
        int dh = -1;
        XQ_CHECK_MSG(!XAbstractItemView_dropIndicatorRect(&lv->m_base, &dx,
                                                          &dy, &dw, &dh),
                     "外部源闸必须清掉基链可能置位的指示线");
    }
    XClassDelete((XClass*)ev);

    /* 对照段：同落点、同事件形状，只把 source 摘掉（空=内部）⇒ 图标链
     * ①枝接管 accept。两段互证「源闸是唯一变量」。 */
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_MOVE, r0.x + r0.width / 2,
                            r0.y + r0.height / 2, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(XEvent_isAccepted((XEvent*)ev),
                 "同点内部源应接受（对照：外部源闸是唯一变量）");
    XClassDelete((XClass*)ev);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)mMeasured);
    XClassDeinit((XClass*)&dm);
    XClassDeinit((XClass*)&probe);
}

/** @brief 锁④：外部源 + DropEnabled=1（DragDrop 档）⇒ 基链 DropEnabled
 *         闸 accept（OnItem 满格框），图标链不接管。
 *  @details Qt 链路：图标链 :2990-2994 外部源 return false ⇒ 基链
 *           OnItem 且 isIndexDropEnabled(index) ⇒ accept + 满格框
 *           （qabstractitemview.cpp:2106-2108）。图标链对外部源接受态
 *           零覆盖（与改前一致——外部源从不享受摆位链强制放行）。 */
XQ_TEST(XListView, dragMoveExternalSourceDropEnabledAcceptedOnItem)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* mMeasured = NULL;
    XQLvDropModel dm;
    XRect r0;
    XDropEvent* ev;
    int dx = -1;
    int dy = -1;
    int dw = -1;
    int dh = -1;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeIconDrag(&probe, XListViewMovement_Free, &mMeasured);
    XQ_REQUIRE(lv != NULL && mMeasured != NULL);
    xqLvDropModel_init(&dm, 4, 1);
    XAbstractItemModel_setData_2(&dm.m_base, 0, 0, "a");
    XAbstractItemModel_setData_2(&dm.m_base, 1, 0, "bb");
    XAbstractItemModel_setData_2(&dm.m_base, 2, 0, "ccc");
    XAbstractItemModel_setData_2(&dm.m_base, 3, 0, "dddd");
    XAbstractItemView_setModel_base(&lv->m_base, (XAbstractItemModel*)&dm);
    /* DragDrop（非 InternalMove）⇒ 不进 ③ 的源×模式闸，外部源交基链闸。 */
    XAbstractItemView_setDragDropMode(
        &lv->m_base, XAbstractItemViewDragDropMode_DragDrop);
    r0 = XListView_visualRect(lv, 0);
    XQ_CHECK(r0.width > 0 && r0.height > 0);

    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_MOVE, r0.x + r0.width / 2,
                            r0.y + r0.height / 2, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    XDropEvent_setSource(ev, (XObject*)mMeasured);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(XEvent_isAccepted((XEvent*)ev),
                 "外部源 + DropEnabled=1 应被基链闸接受（:2106-2108）");
    XQ_EQ_I64(XAbstractItemView_dropIndicatorPosition(&lv->m_base),
              XAbstractItemViewDropIndicatorPosition_OnItem);
    XQ_CHECK_MSG(XAbstractItemView_dropIndicatorRect(&lv->m_base, &dx, &dy,
                                                     &dw, &dh),
                 "OnItem 应持有满格指示线");
    XQ_EQ_I64(dx, r0.x);
    XQ_EQ_I64(dy, r0.y);
    XQ_EQ_I64(dw, r0.width);
    XQ_EQ_I64(dh, r0.height);
    XClassDelete((XClass*)ev);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)mMeasured);
    XClassDeinit((XClass*)&dm);
    XClassDeinit((XClass*)&probe);
}

/* ==================== [B3 2026-12-12] Free/Snap 拖放摆位闭合锁 ====================
 * Qt 6.8.3 依据（本机源码 /home/xinyue/Qt-src/6.8.3/Src/qtbase/src/
 * widgets/itemviews/qlistview.cpp）：
 * - QListView::dragMoveEvent :862-871 → QIconModeViewBase::
 *   filterDragMoveEvent :2983-3024：:3000 先记 draggedItemsPos；
 *   Snap 用 `QRect(snapToGrid(pos+offset), gridSize())` 调
 *   intersectingSet 取末位（:3005-3008）；Free 用 indexAt（:3010）。
 * - QListView::dropEvent :886-951 → filterDropEvent :2932-2974：
 *   end = position + offset（:2939）；delta = Snap ?
 *   snapToGrid(end) - snapToGrid(start) : end - start（:2947-2948）；
 *   逐选中行 dest = topLeft + delta → moveItem（:2950-2958）；
 *   emitIndexesMoved + accept（:2961-2969）。
 * - moveItem :3338-3356：只改 topLeft、尺寸不变、contentsSize 并集、
 *   `moved.setBit(index, true)`（:3353-3355，delta=0 也无条件置位）。
 * 本组新增锁：① Free delta 取 DROP−按下点（不是最后 dragMove 点）且
 * 选区保持；② Snap 落点走网格候选集（指针点 indexAt 不中也可能命中）
 * 且 DROP 逐轴对齐网格；③ Static 不摆位、moved 位恒 false；④ 外部拖源
 * 不写会话坐标、不落位、不发 indexesMoved；⑤ delta=0 仍置 moved 位并
 * 在后续布局变化中保持自定义 topLeft。
 */

/** @brief 锁①：Free 拖动 delta = DROP − 按下点（不是最后 dragMove 点），
 *         选中行落位后仍选中、moved 位置位。 */
XQ_TEST(XListView, iconDragFreeDropUsesPointerDeltaAndKeepsSelection)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XRect r0;
    XRect r1;
    XRect r;
    XDropEvent* ev;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeIconDrag(&probe, XListViewMovement_Free, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);
    r0 = XListView_visualRect(lv, 0);
    r1 = XListView_visualRect(lv, 1);
    XQ_CHECK(r0.width > 0 && r1.width > 0);

    /* 选中行 0；真实按下播种 (34,4)（Qt pressedPosition 同点位）。 */
    XAbstractItemView_setCurrentIndex(&lv->m_base, 0, 0);
    XQ_CHECK(xqLv_rowSelected(lv, 0));
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 34, 4,
                   XMouseButton_LeftButton, XMouseButton_LeftButton);

    /* dragMove 到 (40,30)（行 2 上）：会话坐标跟随，但落位不得用该点。 */
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_MOVE, 40, 30,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK(XEvent_isAccepted((XEvent*)ev));
    XClassDelete((XClass*)ev);
    XQ_EQ_I64(lv->m_dragCurX, 40);
    XQ_EQ_I64(lv->m_dragCurY, 30);

    /* DROP 到 (40,90)：delta = (40,90) − (34,4) = (6,86)；若误用最后
     * dragMove 点 (40,30) ⇒ delta=(6,26)，落位 (36,26)（本锁即红）。 */
    g_lvMovedHits = 0;
    g_lvMovedCount = -1;
    XObject_connect((XObject*)lv, XSignal(XListView_indexesMoved_signal),
                    (XObject*)lv, xqLv_indexesMovedSlot,
                    XConnectionType_Direct);
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DROP, 40, 90, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(XEvent_isAccepted((XEvent*)ev), "Free 内部放置应接受");
    XClassDelete((XClass*)ev);
    r = XListView_visualRect(lv, 0);
    XQ_CHECK_MSG(r.x == r0.x + 6 && r.y == r0.y + 86,
                 "Free delta 必须用 DROP−按下点（%d,%d != %d,%d）", r.x, r.y,
                 r0.x + 6, r0.y + 86);
    XQ_EQ_I64(r.width, r0.width);
    XQ_EQ_I64(r.height, r0.height);
    /* 非选中行不搬（Qt :2950 selectedIndexes 限定搬运集合）。 */
    r = XListView_visualRect(lv, 1);
    XQ_CHECK(r.x == r1.x && r.y == r1.y);
    /* moved 位：落位行被标记（:3353-3355），后续布局不再回流槽位。 */
    XQ_CHECK_MSG(lv->m_itemMoved != NULL && lv->m_itemMoved[0],
                 "Free 放置必须置 moved 位（qlistview.cpp:3353-3355）");
    /* 选区保持（几何搬移不改模型行序）。 */
    XQ_CHECK_MSG(xqLv_rowSelected(lv, 0),
                 "放置只搬几何，原选中行必须仍选中");
    XQ_EQ_I64(g_lvMovedHits, 1);
    XQ_EQ_I64(g_lvMovedCount, 1);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief 锁②：Snap 落点候选 = snapToGrid(指针) + gridSize 的相交集；
 *         指针点 indexAt 不命中时，网格候选命中即接受（Qt :3005-3008）；
 *         DROP 后目标坐标逐轴对齐网格（:2947-2948）。 */
XQ_TEST(XListView, iconSnapDragHitUsesGridCandidateAndDropAligns)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XRect before[4];
    XRect r;
    XDropEvent* ev;
    int hr = -1;
    int hc = -1;
    int i;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeIconDrag(&probe, XListViewMovement_Snap, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);

    /* 行 1 预摆到 (0,100)：指针 (75,100) 不在任何条目内，但
     * snap(75,100)=(0,96) 的 80×24 网格矩形与行 1 相交 ⇒ 候选命中。 */
    XListView_setPositionForIndex(lv, 0, 100, 1);
    r = XListView_visualRect(lv, 1);
    XQ_CHECK(r.x == 0 && r.y == 100 && r.width > 0 && r.height > 0);
    for (i = 0; i < 4; ++i) before[i] = XListView_visualRect(lv, i);
    XQ_CHECK(!XAbstractItemView_indexAt_base(&lv->m_base, 75, 100, &hr, &hc));

    XAbstractItemView_setCurrentIndex(&lv->m_base, 0, 0);
    XQ_CHECK(xqLv_rowSelected(lv, 0));
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 34, 4,
                   XMouseButton_LeftButton, XMouseButton_LeftButton);

    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_MOVE, 75, 100,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(XEvent_isAccepted((XEvent*)ev),
                 "Snap 网格候选命中应接受（indexAt 不中不等于无候选）");
    XClassDelete((XClass*)ev);
    XQ_EQ_I64(lv->m_dragCurX, 75);
    XQ_EQ_I64(lv->m_dragCurY, 100);
    /* 拖动中不改任何矩形。 */
    for (i = 0; i < 4; ++i) {
        r = XListView_visualRect(lv, i);
        XQ_CHECK_MSG(r.x == before[i].x && r.y == before[i].y,
                     "dragMove 不得改行 %d 矩形", i);
    }

    /* DROP 到 (165,70)：snap(165,70)=(160,48)、按下 snap(34,4)=(0,0)
     * ⇒ delta=(160,48)；行 0 从 (30,0) 落 (190,48)，两轴均为网格倍数。 */
    g_lvMovedHits = 0;
    g_lvMovedCount = -1;
    XObject_connect((XObject*)lv, XSignal(XListView_indexesMoved_signal),
                    (XObject*)lv, xqLv_indexesMovedSlot,
                    XConnectionType_Direct);
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DROP, 165, 70, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(XEvent_isAccepted((XEvent*)ev), "Snap 放置应接受");
    XClassDelete((XClass*)ev);
    r = XListView_visualRect(lv, 0);
    XQ_CHECK_MSG(r.x == before[0].x + 160 && r.y == before[0].y + 48,
                 "Snap delta 必须逐轴吸附（%d,%d != %d,%d）", r.x, r.y,
                 before[0].x + 160, before[0].y + 48);
    XQ_CHECK_MSG((r.x - before[0].x) % 80 == 0 &&
                     (r.y - before[0].y) % 24 == 0,
                 "Snap 位移必须逐轴对齐 gridSize（%d,%d）", r.x - before[0].x,
                 r.y - before[0].y);
    XQ_CHECK_MSG(lv->m_itemMoved != NULL && lv->m_itemMoved[0],
                 "Snap 放置必须置 moved 位");
    XQ_CHECK_MSG(xqLv_rowSelected(lv, 0),
                 "Snap 放置后原选中行必须仍选中");
    XQ_EQ_I64(g_lvMovedHits, 1);
    XQ_EQ_I64(g_lvMovedCount, 1);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief 锁③：IconMode + Static ⇒ 拖放摆位闸外：不播种会话、不落位、
 *         moved 位恒 false、不发 indexesMoved。 */
XQ_TEST(XListView, iconStaticDragDropKeepsRectsAndMovedBitsClear)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XRect before[4];
    XRect r;
    XDropEvent* ev;
    int i;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeIconDrag(&probe, XListViewMovement_Static, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);
    XQ_EQ_I64(XListView_viewMode(lv), XListViewViewMode_IconMode);
    XQ_EQ_I64(XListView_movement(lv), XListViewMovement_Static);
    for (i = 0; i < 4; ++i) before[i] = XListView_visualRect(lv, i);
    XQ_CHECK(before[0].width > 0);
    XAbstractItemView_setCurrentIndex(&lv->m_base, 0, 0);
    XQ_CHECK(xqLv_rowSelected(lv, 0));

    /* 按下不会播种图标摆位会话（xlv_iconDragActive 闸 = movement）。 */
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS, before[0].x + 4,
                   before[0].y + 4, XMouseButton_LeftButton,
                   XMouseButton_LeftButton);
    XQ_EQ_I64(lv->m_dragPosValid, 0);
    g_lvMovedHits = 0;
    XObject_connect((XObject*)lv, XSignal(XListView_indexesMoved_signal),
                    (XObject*)lv, xqLv_indexesMovedSlot,
                    XConnectionType_Direct);

    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_MOVE, 40, 30,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(!XEvent_isAccepted((XEvent*)ev),
                 "Static dragMove 必须回落基类门（缺省不可落）");
    XClassDelete((XClass*)ev);
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DROP, 40, 90, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(!XEvent_isAccepted((XEvent*)ev),
                 "Static 放置不得被图标摆位链接管");
    XClassDelete((XClass*)ev);
    XQ_EQ_I64(lv->m_dragPosValid, 0);
    for (i = 0; i < 4; ++i) {
        r = XListView_visualRect(lv, i);
        XQ_CHECK_MSG(r.x == before[i].x && r.y == before[i].y,
                     "Static 闸外行 %d 矩形必须不变", i);
    }
    XQ_CHECK_MSG(lv->m_itemMoved == NULL || !lv->m_itemMoved[0],
                 "Static 放置不得置 moved 位");
    XQ_EQ_I64(g_lvMovedHits, 0);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief 锁④：外部拖源不误记会话坐标、不触发落位；同点内部源为对照。 */
XQ_TEST(XListView, iconDragExternalSourceDoesNotRecordSession)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XRect r0;
    XRect r;
    XDropEvent* ev;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeIconDrag(&probe, XListViewMovement_Free, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);
    r0 = XListView_visualRect(lv, 0);
    XQ_CHECK(r0.width > 0);
    /* 初始无会话。 */
    XQ_EQ_I64(lv->m_dragPosValid, 0);
    XQ_EQ_I64(lv->m_dragStartX, 0);
    XQ_EQ_I64(lv->m_dragStartY, 0);
    XQ_EQ_I64(lv->m_dragCurX, 0);
    XQ_EQ_I64(lv->m_dragCurY, 0);

    /* 外部源 dragMove：图标链 :2990-2994 不接管 ⇒ 会话字段零写入。 */
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_MOVE, r0.x + 4, r0.y + 4,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    XDropEvent_setSource(ev, (XObject*)m);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XClassDelete((XClass*)ev);
    XQ_EQ_I64(lv->m_dragPosValid, 0);
    XQ_EQ_I64(lv->m_dragStartX, 0);
    XQ_EQ_I64(lv->m_dragStartY, 0);
    XQ_EQ_I64(lv->m_dragCurX, 0);
    XQ_EQ_I64(lv->m_dragCurY, 0);

    /* 外部源 DROP：摆位链早退（Qt :2933 source != qq），几何不动。 */
    g_lvMovedHits = 0;
    XObject_connect((XObject*)lv, XSignal(XListView_indexesMoved_signal),
                    (XObject*)lv, xqLv_indexesMovedSlot,
                    XConnectionType_Direct);
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DROP, 160, 60, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    XDropEvent_setSource(ev, (XObject*)m);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XClassDelete((XClass*)ev);
    r = XListView_visualRect(lv, 0);
    XQ_CHECK_MSG(r.x == r0.x && r.y == r0.y,
                 "外部拖源 DROP 不得搬行（%d,%d != %d,%d）", r.x, r.y, r0.x,
                 r0.y);
    XQ_CHECK_MSG(lv->m_itemMoved == NULL || !lv->m_itemMoved[0],
                 "外部拖源 DROP 不得置 moved 位");
    XQ_EQ_I64(g_lvMovedHits, 0);

    /* 对照：同点、同事件形状只摘掉 source ⇒ 内部源记录会话并接受。 */
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_MOVE, r0.x + 4, r0.y + 4,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(XEvent_isAccepted((XEvent*)ev),
                 "同点内部源应接受（对照：外部源闸是唯一变量）");
    XClassDelete((XClass*)ev);
    XQ_EQ_I64(lv->m_dragPosValid, 1);
    XQ_EQ_I64(lv->m_dragCurX, r0.x + 4);
    XQ_EQ_I64(lv->m_dragCurY, r0.y + 4);
    /* 会话收口（避免残留给后续用例的同对象生命周期）。 */
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DRAG_LEAVE, 199, 119,
                            XDropAction_MoveAction, XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XClassDelete((XClass*)ev);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

/** @brief 锁⑤：delta=0 放置仍置 moved 位（Qt moveItem :3353-3355 无条件
 *         setBit）；随后 flow 改变（布局重排）该行保持自定义 topLeft。 */
XQ_TEST(XListView, iconDropZeroDeltaStillMarksMovedAndSurvivesLayout)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m = NULL;
    XRect r0;
    XRect r;
    XDropEvent* ev;
    xqLv_sizeDelegateInit(&probe);
    lv = xqLv_makeIconDrag(&probe, XListViewMovement_Free, &m);
    XQ_REQUIRE(lv != NULL && m != NULL);
    r0 = XListView_visualRect(lv, 0);
    XQ_CHECK(r0.width > 0);
    XAbstractItemView_setCurrentIndex(&lv->m_base, 0, 0);
    XQ_CHECK(xqLv_rowSelected(lv, 0));
    xqLv_sendMouse(lv, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 34, 4,
                   XMouseButton_LeftButton, XMouseButton_LeftButton);

    g_lvMovedHits = 0;
    g_lvMovedCount = -1;
    XObject_connect((XObject*)lv, XSignal(XListView_indexesMoved_signal),
                    (XObject*)lv, xqLv_indexesMovedSlot,
                    XConnectionType_Direct);
    /* DROP 与按下同点 ⇒ delta=0；Qt 仍走 moveItem + moved.setBit。 */
    ev = xqLv_makeDropEvent(XEVENT_TYPE_DROP, 34, 4, XDropAction_MoveAction,
                            XDropAction_MoveAction);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)lv, (XEvent*)ev);
    XQ_CHECK_MSG(XEvent_isAccepted((XEvent*)ev), "delta=0 放置应接受");
    XClassDelete((XClass*)ev);
    r = XListView_visualRect(lv, 0);
    XQ_CHECK_MSG(r.x == r0.x && r.y == r0.y,
                 "delta=0 放置几何不变（%d,%d != %d,%d）", r.x, r.y, r0.x,
                 r0.y);
    XQ_CHECK_MSG(lv->m_itemMoved != NULL && lv->m_itemMoved[0],
                 "delta=0 放置仍必须置 moved 位（qlistview.cpp:3353-3355）");
    XQ_EQ_I64(g_lvMovedHits, 1);
    XQ_EQ_I64(g_lvMovedCount, 1);

    /* 布局变化：flow 切 TTB。moved 行保持 (30,0)；未置位则会被重排到
     * TTB 流槽位（x=0）。 */
    XListView_setFlow(lv, XListViewFlow_TopToBottom);
    r = XListView_visualRect(lv, 0);
    XQ_CHECK_MSG(r.x == r0.x && r.y == r0.y,
                 "moved 行在 flow 重排后必须保持自定义 topLeft（%d,%d）",
                 r.x, r.y);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

#endif /* XWINDOWEVENT_ON */

/* ==================== 〔SP-03 2026-12-05〕根下子节点数据通道 ====================
 * Qt 依据：QListView 的条目文本/测高以 `model->index(row, d->column,
 * d->root)` 取（qlistview.cpp:1147/1162）；子节点 row 是父内行号。本用例用
 * 「根下子行从 (5,0) 起」的子树 + 按文本长度给尺寸的探针委托：行 1 的
 * 子节点文本 "bbbb" ⇒ 行高 30；若回退到平面读，顶层行 1 是 "bb" ⇒ 20。
 */
XQ_TEST(XListView, setRootIndexChildDataFollowsRoot)
{
    XQLvSizeDelegate probe;
    XListView* lv;
    XAbstractItemModel* m;
    XModelIndex rootIdx;
    XModelIndex c5;
    XModelIndex c6;
    XString* s;
    XRect r;
    xqLv_sizeDelegateInit(&probe);
    lv = XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(lv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 4, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "a");
    XAbstractItemModel_setData_2(m, 1, 0, "bb");
    XAbstractItemModel_setData_2(m, 2, 0, "ccc");
    XAbstractItemModel_setData_2(m, 3, 0, "dddd");
    XAbstractItemView_setModel_base(&lv->m_base, m);
    XAbstractItemView_setItemDelegate(&lv->m_base, &probe.m_base);
    XListView_setRowHeight(lv, 1);
    XWidget_resize((XWidget*)lv, 200, 400);

    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, NULL, 0, 0) >= 0);
    rootIdx = XAbstractItemModel_indexTree(m, 0, 0, NULL);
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
    s = XString_create_utf8("bbbb");
    XQ_REQUIRE(s != NULL);
    XQ_CHECK(XAbstractItemModel_setDataRoleIndex(
        m, &c6, XItemDataRole_DisplayRole, s));
    XClassDelete((XClass*)s);

    XAbstractItemView_setRootIndex(&lv->m_base, 0, 0);
    XQ_EQ_I64(XAbstractItemView_rootRowCount(&lv->m_base), 2);
    XQ_EQ_STR(XAbstractItemView_itemText(
                  &lv->m_base, 1, 0, XItemDataRole_DisplayRole), "bbbb");
    /* 子节点文本长度驱动测高（探针：10 + 5×字节数）。 */
    r = XListView_visualRect(lv, 0);
    XQ_EQ_I64(r.height, 15);
    r = XListView_visualRect(lv, 1);
    XQ_EQ_I64(r.height, 30); /* 平面回退会读 "bb" ⇒ 20。 */

    /* 复位全量根：顶层文本/测高恢复。 */
    XAbstractItemView_reset(&lv->m_base);
    r = XListView_visualRect(lv, 1);
    XQ_EQ_I64(r.height, 20);

    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&probe);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
