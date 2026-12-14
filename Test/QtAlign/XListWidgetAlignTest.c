/**
 * @file       XListWidgetAlignTest.c
 * @brief      XListWidget × Qt 6.8 QListWidget 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtWidgets/qlistwidget.h
 *               （addItem/insertItem/addItems/insertItems/item/takeItem/
 *               count/currentItem/currentRow/setCurrentRow/itemAt/
 *               visualItemRect/sortItems/setSortingEnabled/findItems/
 *               itemWidget/setItemWidget/removeItemWidget/
 *               openPersistentEditor/closePersistentEditor/
 *               isPersistentEditorOpen 与 itemXxx 信号族）；
 *             - 本机 Qt 6.8.0 实测：① sortItems(desc) 后
 *               isSortingEnabled() 仍为 false（只排一次，不隐式使能）；
 *               ② setSortingEnabled(true) 不重排既有条目（b,a,c 保持），
 *               此后 addItem 才落位到排序位置；③ setCurrentRow(-1) 同时
 *               清除当前项**与选中集合**；④ setCurrentRow(越界) 被忽略。
 *
 *             覆盖：缺省值、条目增删（含行内插入与取出）、当前行/选中
 *             联动、排序（只排一次 / 使能只影响后续插入）、几何
 *             （itemAt/visualItemRect 同行高口径）、持久编辑器三件套、
 *             行级部件挂载、父子所有权；**[list-layout 2026-11-28]
 *             宿主边界锁**：flow/wrapping/viewMode 的段式布局引擎只服务
 *             裸 XListView（xlv_isBareListView 闸），宿主在 flow=LTR/
 *             wrapping/IconMode 下条目矩形与命中仍为纵向槽位口径
 *             （Qt 的 QListWidget 会跟随引擎——宿主接入引擎前须先迁移
 *             visualItemRect/行级部件摆放，见该用例注）。
 * @note       C99；控件/文本副本全部释放，漏删即运行器判 `[LEAK]`。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XListWidget.h"
#include "XAbstractItemModel.h"
#include "XItemSelectionModel.h"
#include "XString.h"
#include "XWidget.h"

/** @brief currentRowChanged 单 int 载荷探针（对齐 Qt qlistwidget.h:242）。 */
static int g_lwRowChangedHits;
static int g_lwRowChangedRow;

static void xqLw_rowChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_lwRowChangedHits;
    if (!args) return;
    XVarList_args_1(args, int, row);
    g_lwRowChangedRow = row;
}

/** @brief itemEntered 单 int 载荷探针（对齐 Qt qlistwidget.h:237）。 */
static int g_lwEnteredHits;
static int g_lwEnteredRow;

static void xqLw_enteredSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_lwEnteredHits;
    if (!args) return;
    XVarList_args_1(args, int, row);
    g_lwEnteredRow = row;
}

/* ==================== 用例 ==================== */

/** @brief 缺省值与条目增删（addItem/insertItem/takeItem/clear）。 */
XQ_TEST(XListWidget, itemsAndDefaults)
{
    XListWidget* lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            NULL, 0);
    XString* taken;
    XQ_REQUIRE(lw != NULL);

    XQ_EQ_I64(XListWidget_count(lw), 0);
    XQ_EQ_I64(XListWidget_currentItem(lw), -1);
    XQ_EQ_I64(XListWidget_currentRow(lw), -1);
    XQ_CHECK(!XListWidget_isSortingEnabled(lw));
    XQ_CHECK_PTR(XAbstractItemView_model(&lw->m_base.m_base)); /* 内建模型（对标 QListWidget::model；P2-33 迁基类口）。 */

    /* addItem：返回新行号（Qt addItem 在末尾插入）。 */
    XQ_EQ_I64(XListWidget_addItem_2(lw, "甲"), 0);
    XQ_EQ_I64(XListWidget_addItem_2(lw, "乙"), 1);
    XQ_EQ_I64(XListWidget_count(lw), 2);
    XQ_EQ_STR(XListWidget_item_2(lw, 1), "乙");
    XQ_CHECK_PTR(XListWidget_item(lw, 1));
    XQ_CHECK(XListWidget_item(lw, 9) == NULL);
    XQ_EQ_STR(XListWidget_item_2(lw, 9), ""); /* 越界返回空串，同库内口径。 */

    /* insertItem 行内插入：原行及其后整体后移；负行最前、超界追加（Qt 同）。 */
    XQ_EQ_I64(XListWidget_insertItem_2(lw, 1, "插入"), 1);
    XQ_EQ_STR(XListWidget_item_2(lw, 1), "插入");
    XQ_EQ_STR(XListWidget_item_2(lw, 2), "乙");
    XQ_EQ_I64(XListWidget_insertItem_2(lw, -5, "置顶"), 0);
    XQ_EQ_STR(XListWidget_item_2(lw, 0), "置顶");
    XQ_EQ_I64(XListWidget_insertItem_2(lw, 99, "末尾"), 4);
    XQ_EQ_I64(XListWidget_count(lw), 5);

    /* item 独立副本（P2-32 迁移：XString_create_copy(XListWidget_item())，
       替代已删除的 item_new）；row：首个精确命中。 */
    {
        XString* copy = XString_create_copy(XListWidget_item(lw, 0));
        XQ_REQUIRE(copy != NULL);
        XQ_EQ_STR(XString_toUtf8(copy), "置顶");
        XClassDelete((XClass*)copy);
    }
    XQ_EQ_I64(XListWidget_row(lw, "插入"), 2);
    XQ_EQ_I64(XListWidget_row(lw, "无此"), -1);

    /* takeItem：移除行并归还文本副本；其后条目前移。
       行序此时为 置顶/甲/插入/乙/末尾 ⇒ 取出行 1（甲）。 */
    taken = XListWidget_takeItem(lw, 1);
    XQ_REQUIRE(taken != NULL);
    XQ_EQ_STR(XString_toUtf8(taken), "甲");
    XClassDelete((XClass*)taken);
    XQ_EQ_I64(XListWidget_count(lw), 4);
    XQ_EQ_STR(XListWidget_item_2(lw, 1), "插入");
    XQ_CHECK(XListWidget_takeItem(lw, 99) == NULL);

    /* clear：条目与选中一起清空（Qt clear 移除全部条目）。 */
    XListWidget_setCurrentRow(lw, 1);
    XListWidget_clear(lw);
    XQ_EQ_I64(XListWidget_count(lw), 0);
    XQ_EQ_I64(XListWidget_currentRow(lw), -1);

    XClassDelete((XClass*)lw);
}

/** @brief 当前行/选中联动与几何（itemAt/visualItemRect 同行高口径）。 */
XQ_TEST(XListWidget, currentRowSelectionAndGeometry)
{
    XListWidget* lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            NULL, 0);
    XItemSelectionModel* sm;
    XRect r;
    int hits[4];
    XQ_REQUIRE(lw != NULL);

    XWidget_resize((XWidget*)lw, 160, 120);
    XListWidget_addItems(lw, (const char* const[]){ "r0", "r1", "r2", NULL }, 3);
    XQ_EQ_I64(XListWidget_count(lw), 3);
    sm = XAbstractItemView_selectionModel(&lw->m_base.m_base);
    XQ_REQUIRE(sm != NULL);

    /* setCurrentRow：缺省 SingleSelection ⇒ ClearAndSelect（选中当前行）。 */
    XListWidget_setCurrentRow(lw, 1);
    XQ_EQ_I64(XListWidget_currentRow(lw), 1);
    XQ_EQ_I64(XListWidget_currentItem(lw), 1);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    {
        int sel[4];
        XQ_EQ_I64(XListWidget_selectedItems(lw, sel, 4), 1);
        XQ_EQ_I64(sel[0], 1);
    }

    /* setCurrentRow(-1)：清当前项 **且清选中**（Qt 6.8.0 实测）。 */
    XListWidget_setCurrentRow(lw, -1);
    XQ_EQ_I64(XListWidget_currentRow(lw), -1);
    XQ_EQ_I64(XListWidget_currentItem(lw), -1);
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_EQ_I64(XListWidget_selectedItems(lw, hits, 4), 0);

    /* setCurrentRow(越界)：**无效索引** ⇒ 清当前项与选中（Qt 6.8.0 实测
       setCurrentRow(99) 后 currentRow()==-1、选中清空、currentRowChanged(-1)；
       旧断言「越界忽略」已按 Qt 收敛）。 */
    XListWidget_setCurrentRow(lw, 0);
    XListWidget_setCurrentRow(lw, 99);
    XQ_EQ_I64(XListWidget_currentRow(lw), -1);
    XQ_EQ_I64(XListWidget_currentItem(lw), -1);
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 0));

    /* 几何：行高 24、表头不占行带；越界返回全零矩形。 */
    XQ_EQ_I64(XListWidget_itemAt(lw, 10, 12), 0);
    XQ_EQ_I64(XListWidget_itemAt(lw, 10, 30), 1);
    XQ_EQ_I64(XListWidget_itemAt(lw, 10, -1), -1);
    r = XListWidget_visualItemRect(lw, 1);
    XQ_CHECK(r.y == 24 && r.height == 24 && r.width > 0);
    r = XListWidget_visualItemRect(lw, 99);
    XQ_CHECK(r.x == 0 && r.y == 0 && r.width == 0 && r.height == 0);

    /* 查找：精确/包含（区分大小写）。 */
    XQ_EQ_I64(XListWidget_findItems(lw, "r1", 1, hits, 4), 1);
    XQ_EQ_I64(hits[0], 1);
    XQ_EQ_I64(XListWidget_findItems(lw, "r", 0, hits, 4), 3);

    XClassDelete((XClass*)lw);
}

/** @brief 排序：sortItems 只排一次不改使能；使能只影响后续插入（Qt 实测）。 */
XQ_TEST(XListWidget, sortingSemantics)
{
    XListWidget* lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            NULL, 0);
    XQ_REQUIRE(lw != NULL);

    XListWidget_addItems(lw, (const char* const[]){ "b", "a", "c", NULL }, 3);

    /* sortItems(0)：升序重排，**不**打开 sortingEnabled（Qt 6.8.0 实测
       sortItems 后 isSortingEnabled() 仍 false）。 */
    XListWidget_sortItems(lw, 0);
    XQ_EQ_STR(XListWidget_item_2(lw, 0), "a");
    XQ_EQ_STR(XListWidget_item_2(lw, 2), "c");
    XQ_CHECK(!XListWidget_isSortingEnabled(lw));

    /* sortItems(1)：降序重排，同样不改使能。 */
    XListWidget_sortItems(lw, 1);
    XQ_EQ_STR(XListWidget_item_2(lw, 0), "c");
    XQ_EQ_STR(XListWidget_item_2(lw, 2), "a");
    XQ_CHECK(!XListWidget_isSortingEnabled(lw));

    /* 使能开启不重排既有条目（Qt 实测 b,a,c 上开启后次序不变）。 */
    XListWidget_sortItems(lw, 0);            /* 先排成 a,b,c。 */
    XListWidget_setSortingEnabled(lw, true);
    XQ_CHECK(XListWidget_isSortingEnabled(lw));
    XQ_EQ_STR(XListWidget_item_2(lw, 0), "a");
    XQ_EQ_STR(XListWidget_item_2(lw, 1), "b");
    XQ_EQ_STR(XListWidget_item_2(lw, 2), "c");

    /* 使能下插入才落位（最近排序方向 = 升序 ⇒ "aa" 落在 "a" 之后）。 */
    XListWidget_addItem_2(lw, "aa");
    XQ_EQ_I64(XListWidget_count(lw), 4);
    XQ_EQ_STR(XListWidget_item_2(lw, 0), "a");
    XQ_EQ_STR(XListWidget_item_2(lw, 1), "aa");
    XQ_EQ_STR(XListWidget_item_2(lw, 3), "c");

    /* 关闭后插入追加到末尾（不落位）。 */
    XListWidget_setSortingEnabled(lw, false);
    XQ_CHECK(!XListWidget_isSortingEnabled(lw));
    XListWidget_addItem_2(lw, "0z");
    XQ_EQ_STR(XListWidget_item_2(lw, XListWidget_count(lw) - 1), "0z");

    XClassDelete((XClass*)lw);
}

/** @brief 持久编辑器三件套、行级部件挂载与父子所有权。 */
XQ_TEST(XListWidget, persistentEditorWidgetsAndOwnership)
{
    XWidget* host = XWidget_create(NULL, 0);
    XListWidget* lw;
    XWidget* cell = NULL;
    XQ_REQUIRE(host != NULL);

    lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, host, 0);
    XQ_REQUIRE(lw != NULL);
    XQ_CHECK(XWidget_parentWidget((XWidget*)lw) == host);
    XListWidget_addItems(lw, (const char* const[]){ "x", "y", NULL }, 2);

    /* 持久编辑器（对标 QListWidget 同名三件套；行模型恒列 0）。 */
    XQ_CHECK(!XListWidget_isPersistentEditorOpen(lw, 0));
    XListWidget_openPersistentEditor(lw, 0);
    XQ_CHECK(XListWidget_isPersistentEditorOpen(lw, 0));
    XQ_CHECK(!XListWidget_isPersistentEditorOpen(lw, 1));
    XListWidget_closePersistentEditor(lw, 0);
    XQ_CHECK(!XListWidget_isPersistentEditorOpen(lw, 0));
    /* 越界行安全（不开、不崩）。 */
    XListWidget_openPersistentEditor(lw, 9);
    XQ_CHECK(!XListWidget_isPersistentEditorOpen(lw, 9));

    /* 行级部件挂载：借用语义（列表不删除部件，调用方释放）。 */
    cell = XWidget_create(host, 0);
    XQ_REQUIRE(cell != NULL);
    XListWidget_setItemWidget(lw, 0, cell);
    XQ_CHECK(XListWidget_itemWidget(lw, 0) == cell);
    XQ_CHECK(XListWidget_itemWidget(lw, 1) == NULL);
    XListWidget_removeItemWidget(lw, 0);
    XQ_CHECK(XListWidget_itemWidget(lw, 0) == NULL);

    /* 子控件随 host 析构（列表 + 挂载部件），漏删即判 [LEAK]。 */
    XClassDelete((XClass*)host);
}

/** @brief currentRowChanged 单 int 载荷与 setCurrentRow(row, command) 重载
 *         （gap 146/147）。 */
XQ_TEST(XListWidget, currentRowChangedPayloadAndFlags)
{
    XListWidget* lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XItemSelectionModel* sm;
    XQ_REQUIRE(lw != NULL);

    XListWidget_addItems(lw, (const char* const[]){ "r0", "r1", "r2", NULL }, 3);
    sm = XAbstractItemView_selectionModel(&lw->m_base.m_base);
    XQ_REQUIRE(sm != NULL);
    g_lwRowChangedHits = 0;
    g_lwRowChangedRow = -9;
    XObject_connect((XObject*)lw,
                      XSignal(XListWidget_currentRowChanged_signal),
                      (XObject*)lw, xqLw_rowChangedSlot,
                      XConnectionType_Direct);

    /* 单载荷：Qt currentRowChanged(int currentRow)（qlistwidget.h:242）。
       旧口径曾带 (current,previous) 两载荷，已按 Qt 收敛。 */
    XListWidget_setCurrentRow(lw, 1);
    XQ_EQ_I64(g_lwRowChangedHits, 1);
    XQ_EQ_I64(g_lwRowChangedRow, 1);
    /* 无效行同样发射，载荷 -1（Qt 实测 setCurrentRow(-1)/越界均发 -1）；
       当前行已经是 -1 时再次设无效行不再发射（Qt setCurrentIndex 对同
       索引早退，只施加选择命令）。 */
    XListWidget_setCurrentRow(lw, -1);
    XQ_EQ_I64(g_lwRowChangedHits, 2);
    XQ_EQ_I64(g_lwRowChangedRow, -1);
    XListWidget_setCurrentRow(lw, 99);
    XQ_EQ_I64(g_lwRowChangedHits, 2);
    XQ_EQ_I64(g_lwRowChangedRow, -1);

    /* setCurrentRow_2：显式选择命令直落选择模型。
       NoUpdate 只移当前项、不动选区；ClearAndSelect 先清再选。 */
    XListWidget_setCurrentRow_2(lw, 0,
                                XItemSelectionModelSelectionFlag_NoUpdate);
    XQ_EQ_I64(XListWidget_currentRow(lw), 0);
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_EQ_I64(g_lwRowChangedHits, 3);
    XQ_EQ_I64(g_lwRowChangedRow, 0);
    XListWidget_setCurrentRow_2(
        lw, 1, XItemSelectionModelSelectionFlag_ClearAndSelect);
    XQ_EQ_I64(XListWidget_currentRow(lw), 1);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    {
        int sel[4];
        XQ_EQ_I64(XListWidget_selectedItems(lw, sel, 4), 1);
        XQ_EQ_I64(sel[0], 1);
    }

    /* setCurrentItem(负值/越界)=无效条目 ⇒ 清当前项（Qt setCurrentItem(nullptr)）。 */
    XListWidget_setCurrentItem(lw, -1);
    XQ_EQ_I64(XListWidget_currentRow(lw), -1);
    XQ_EQ_I64(XListWidget_currentItem(lw), -1);

    XClassDelete((XClass*)lw);
}

/** @brief itemSelectionChanged 计数探针（无载荷）。 */
static int g_lwSelChangedHits;

static void xqLw_selChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_lwSelChangedHits;
}

/** @brief currentItemChanged (new, previous) 成对载荷探针（QListWidget 的
 *         currentItemChanged(int,int) 载荷同 Qt currentChanged(current,
 *         previous) 经 _q_emitCurrentItemChanged 的映射口径）。 */
static int g_lwCurItemHits;
static int g_lwCurItemRow;
static int g_lwCurItemPrev;

static void xqLw_curItemSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_lwCurItemHits;
    if (!args) return;
    XVarList_args_2(args, int, row, int, prev);
    g_lwCurItemRow = row;
    g_lwCurItemPrev = prev;
}

/**
 * @brief      **选取变化必须发** itemSelectionChanged 与 currentRowChanged
 *             （对标 Qt 的两条直连桥）。
 * @details    对标 Qt QListWidget::setSelectionModel（qlistwidget.cpp:
 *             1399-1404）：
 *             `connect(selectionModel, &QItemSelectionModel::selectionChanged,
 *                      this, &QListWidget::itemSelectionChanged);`
 *             `connect(selectionModel, &QItemSelectionModel::currentChanged,
 *                      this, &QListWidget::_q_emitCurrentItemChanged);`
 *             〔2026-11-21 补〕本库此前**一条都没接**，发射点只在
 *             takeItem/clear/setCurrentRow 三处 ⇒ 鼠标点选/键盘改选不发信号
 *             （矩阵这两行记为缺口）。本用例经选择模型公开入口改选择
 *             （与鼠标点选走同一条链）验证桥已生效。
 */
XQ_TEST(XListWidget, selectionSignalsFromSelectionModel)
{
    XListWidget* lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            NULL, 0);
    XAbstractItemView* view;
    XItemSelectionModel* sm;
    XQ_REQUIRE(lw != NULL);
    view = (XAbstractItemView*)&lw->m_base.m_base;
    XListWidget_addItem_2(lw, "a");
    XListWidget_addItem_2(lw, "b");
    XListWidget_addItem_2(lw, "c");
    sm = XAbstractItemView_selectionModel(view);
    XQ_REQUIRE(sm != NULL);

    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_itemSelectionChanged_signal),
                    (XObject*)lw, xqLw_selChangedSlot,
                    XConnectionType_Direct);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_currentRowChanged_signal),
                    (XObject*)lw, xqLw_rowChangedSlot,
                    XConnectionType_Direct);

    g_lwSelChangedHits = 0;
    g_lwRowChangedHits = 0;
    g_lwRowChangedRow = -1;

    /* ① 经选择模型改选行 2（鼠标点选/键盘导航走同一条链）。 */
    XItemSelectionModel_setCurrentIndex(sm, 2, 0,
                                        XItemSelectionModelSelectionFlag_NoUpdate);
    XItemSelectionModel_select(sm, 2, 0, XItemSelectionModelSelectionFlag_ClearAndSelect);
    /* 桥应把选择变化转发出来。 */
    XQ_CHECK(g_lwSelChangedHits >= 1);
    /* 当前行同步 + currentRowChanged 恰 1 次。 */
    XQ_EQ_I64(XListWidget_currentRow(lw), 2);
    XQ_EQ_I64(g_lwRowChangedHits, 1);
    XQ_EQ_I64(g_lwRowChangedRow, 2);

    /* ② 同值再设 ⇒ 不重复发（去重：每次点选都重发会放大脏区）。 */
    XItemSelectionModel_setCurrentIndex(sm, 2, 0,
                                        XItemSelectionModelSelectionFlag_NoUpdate);
    XQ_EQ_I64(g_lwRowChangedHits, 1);

    XClassDelete((XClass*)lw);
}

/**
 * @brief      〔2026-12-10 takeItem 返修〕取出条目时当前项的三个探针
 *             场景（审计 3 场景：A/B/C 全取行 1）。
 * @details    对标 Qt 6.8 takeItem（qlistmodel::take → beginRemoveRows/
 *             endRemoveRows）的当前项迁移：
 *             - **场景 A**（当前行 2 > 取出行 1）：持久索引**静默跟随**
 *               上移一行（qitemselectionmodel_p.h:82 currentIndex 是
 *               QPersistentModelIndex；信号只在当前项落在删除块内时才发，
 *               qitemselectionmodel.cpp:649-664）⇒ 终态 currentRow=1、
 *               当前项族**零发射**。旧实现多发一组当前项族信号（gap ②）。
 *             - **场景 B**（当前行 1 == 取出行 1）：终态=**相邻合法行**
 *               ——视图侧 rowsAboutToBeRemoved 先于选择模型接线
 *               （QAbstractItemView::setModel :733 连视图槽、:759 才建
 *               选择模型），SingleSelection 先向下找 next
 *               （qabstractitemview.cpp:3536-3560 row=end+1）⇒ 删前行 2
 *               删除后上移到行 1；信号载荷用**删前**坐标（信号在
 *               beginRemoveRows 里发出）⇒ currentRowChanged(2)、
 *               currentItemChanged(2,1)、终态 currentRow=1。旧实现终态
 *               -1、载荷 (-1,previous)（gap ①）。
 *             - **场景 C**（当前行 0 < 取出行 1）：当前项在删除块上方，
 *               不动、零发射（同选区亦不变）。
 */
XQ_TEST(XListWidget, takeItemCurrentRowAdjacentMigration)
{
    XListWidget* lw;
    XAbstractItemView* view;
    XItemSelectionModel* sm;
    XString* taken;

    /* ---- 场景 A：current=2 take(1) ⇒ 静默跟随 currentRow=1、零发射。 */
    lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(lw != NULL);
    view = (XAbstractItemView*)&lw->m_base.m_base;
    XListWidget_addItems(lw, (const char* const[]){ "a", "b", "c", NULL }, 3);
    sm = XAbstractItemView_selectionModel(view);
    XQ_REQUIRE(sm != NULL);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_currentRowChanged_signal),
                    (XObject*)lw, xqLw_rowChangedSlot,
                    XConnectionType_Direct);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_currentItemChanged_signal),
                    (XObject*)lw, xqLw_curItemSlot,
                    XConnectionType_Direct);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_itemSelectionChanged_signal),
                    (XObject*)lw, xqLw_selChangedSlot,
                    XConnectionType_Direct);
    XListWidget_setCurrentRow(lw, 2);
    g_lwRowChangedHits = 0;
    g_lwCurItemHits = 0;
    g_lwSelChangedHits = 0;
    taken = XListWidget_takeItem(lw, 1);
    XQ_REQUIRE(taken != NULL);
    XQ_EQ_STR(XString_toUtf8(taken), "b");
    XClassDelete((XClass*)taken);
    XQ_EQ_I64(XListWidget_count(lw), 2);
    XQ_EQ_STR(XListWidget_item_2(lw, 0), "a");
    XQ_EQ_STR(XListWidget_item_2(lw, 1), "c");
    /* 终态：持久索引静默跟随 previous-1=1。 */
    XQ_EQ_I64(XListWidget_currentRow(lw), 1);
    XQ_EQ_I64(XListWidget_currentItem(lw), 1);
    /* 静默：不发 currentRowChanged / currentItemChanged（杀旧行为：
       旧实现此场景多发一组当前项族信号）。 */
    XQ_EQ_I64(g_lwRowChangedHits, 0);
    XQ_EQ_I64(g_lwCurItemHits, 0);
    /* 选择平移路径照旧恰发一次 itemSelectionChanged。 */
    XQ_EQ_I64(g_lwSelChangedHits, 1);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XClassDelete((XClass*)lw);

    /* ---- 场景 B：current=1 take(1) ⇒ 终态下方相邻行 1、载荷删前坐标 2。 */
    lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(lw != NULL);
    view = (XAbstractItemView*)&lw->m_base.m_base;
    XListWidget_addItems(lw, (const char* const[]){ "a", "b", "c", NULL }, 3);
    sm = XAbstractItemView_selectionModel(view);
    XQ_REQUIRE(sm != NULL);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_currentRowChanged_signal),
                    (XObject*)lw, xqLw_rowChangedSlot,
                    XConnectionType_Direct);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_currentItemChanged_signal),
                    (XObject*)lw, xqLw_curItemSlot,
                    XConnectionType_Direct);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_itemSelectionChanged_signal),
                    (XObject*)lw, xqLw_selChangedSlot,
                    XConnectionType_Direct);
    XListWidget_setCurrentRow(lw, 1);
    g_lwRowChangedHits = 0;
    g_lwRowChangedRow = -9;
    g_lwCurItemHits = 0;
    g_lwCurItemRow = -9;
    g_lwCurItemPrev = -9;
    g_lwSelChangedHits = 0;
    taken = XListWidget_takeItem(lw, 1);
    XQ_REQUIRE(taken != NULL);
    XQ_EQ_STR(XString_toUtf8(taken), "b");
    XClassDelete((XClass*)taken);
    XQ_EQ_I64(XListWidget_count(lw), 2);
    XQ_EQ_STR(XListWidget_item_2(lw, 1), "c");
    /* 终态：删前 row+1=2 的行删除后上移到行 1（杀旧行为：旧终态 -1）。 */
    XQ_EQ_I64(XListWidget_currentRow(lw), 1);
    XQ_EQ_I64(XListWidget_currentItem(lw), 1);
    /* 载荷用删前坐标：currentRowChanged(2)（杀旧行为：旧载荷 -1）。 */
    XQ_EQ_I64(g_lwRowChangedHits, 1);
    XQ_EQ_I64(g_lwRowChangedRow, 2);
    /* currentItemChanged 成对 (删前 2, 前值 1)。 */
    XQ_EQ_I64(g_lwCurItemHits, 1);
    XQ_EQ_I64(g_lwCurItemRow, 2);
    XQ_EQ_I64(g_lwCurItemPrev, 1);
    /* itemSelectionChanged 总数仍 1（平移路径发；重选经内部闸不重复）。 */
    XQ_EQ_I64(g_lwSelChangedHits, 1);
    /* 新当前行同时被选中（setCurrentIndex(ClearAndSelect) 口径；
       杀旧行为：旧实现不重选 ⇒ 行 1 无选中）。 */
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XClassDelete((XClass*)lw);

    /* ---- 场景 C：current=0 take(1) ⇒ 删除块上方，不动、零发射。 */
    lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(lw != NULL);
    view = (XAbstractItemView*)&lw->m_base.m_base;
    XListWidget_addItems(lw, (const char* const[]){ "a", "b", "c", NULL }, 3);
    sm = XAbstractItemView_selectionModel(view);
    XQ_REQUIRE(sm != NULL);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_currentRowChanged_signal),
                    (XObject*)lw, xqLw_rowChangedSlot,
                    XConnectionType_Direct);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_currentItemChanged_signal),
                    (XObject*)lw, xqLw_curItemSlot,
                    XConnectionType_Direct);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_itemSelectionChanged_signal),
                    (XObject*)lw, xqLw_selChangedSlot,
                    XConnectionType_Direct);
    XListWidget_setCurrentRow(lw, 0);
    g_lwRowChangedHits = 0;
    g_lwCurItemHits = 0;
    g_lwSelChangedHits = 0;
    taken = XListWidget_takeItem(lw, 1);
    XQ_REQUIRE(taken != NULL);
    XQ_EQ_STR(XString_toUtf8(taken), "b");
    XClassDelete((XClass*)taken);
    XQ_EQ_I64(XListWidget_count(lw), 2);
    XQ_EQ_STR(XListWidget_item_2(lw, 0), "a");
    XQ_EQ_STR(XListWidget_item_2(lw, 1), "c");
    /* 当前项在删除块上方：行号不动、零发射（Qt 持久索引不受影响）。 */
    XQ_EQ_I64(XListWidget_currentRow(lw), 0);
    XQ_EQ_I64(XListWidget_currentItem(lw), 0);
    XQ_EQ_I64(g_lwRowChangedHits, 0);
    XQ_EQ_I64(g_lwCurItemHits, 0);
    XQ_EQ_I64(g_lwSelChangedHits, 0);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 0));
    XClassDelete((XClass*)lw);
}

/**
 * @brief      〔2026-12-10 takeItem 返修〕相邻行回退与整表删空两分支。
 * @details    取出行是**末行**且当前项在末行：下方无行 ⇒ 回退上方相邻行
 *             （qabstractitemview.cpp:3550-3560 row=start-1 的向上扫描），
 *             载荷同值（上方块两侧坐标相同）；**整表删空**（单行取空）：
 *             视图不动作（qabstractitemview.cpp:3519-3527 rowCount<=
 *             totalToRemove 分支对根父不 setCurrentIndex），由选择模型
 *             收口为无当前项（qitemselectionmodel.cpp:663-666）⇒ 终态
 *             -1、载荷 (-1, previous)。
 */
XQ_TEST(XListWidget, takeItemCurrentRowEdgeFallbackAndEmpty)
{
    XListWidget* lw;
    XAbstractItemView* view;
    XItemSelectionModel* sm;
    XString* taken;

    /* ---- 回退上方：[a,b,c] current=2 takeItem(2) ⇒ 终态行 1、载荷 1。 */
    lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(lw != NULL);
    view = (XAbstractItemView*)&lw->m_base.m_base;
    XListWidget_addItems(lw, (const char* const[]){ "a", "b", "c", NULL }, 3);
    sm = XAbstractItemView_selectionModel(view);
    XQ_REQUIRE(sm != NULL);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_currentRowChanged_signal),
                    (XObject*)lw, xqLw_rowChangedSlot,
                    XConnectionType_Direct);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_currentItemChanged_signal),
                    (XObject*)lw, xqLw_curItemSlot,
                    XConnectionType_Direct);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_itemSelectionChanged_signal),
                    (XObject*)lw, xqLw_selChangedSlot,
                    XConnectionType_Direct);
    XListWidget_setCurrentRow(lw, 2);
    g_lwRowChangedHits = 0;
    g_lwRowChangedRow = -9;
    g_lwCurItemHits = 0;
    g_lwCurItemRow = -9;
    g_lwCurItemPrev = -9;
    g_lwSelChangedHits = 0;
    taken = XListWidget_takeItem(lw, 2);
    XQ_REQUIRE(taken != NULL);
    XQ_EQ_STR(XString_toUtf8(taken), "c");
    XClassDelete((XClass*)taken);
    XQ_EQ_I64(XListWidget_count(lw), 2);
    XQ_EQ_STR(XListWidget_item_2(lw, 1), "b");
    /* 无下方行 ⇒ 回退上方相邻行 1（杀旧行为：旧终态 -1）。 */
    XQ_EQ_I64(XListWidget_currentRow(lw), 1);
    XQ_EQ_I64(XListWidget_currentItem(lw), 1);
    /* 上方块两侧坐标相同 ⇒ 载荷 1；成对 (1, 2)。 */
    XQ_EQ_I64(g_lwRowChangedHits, 1);
    XQ_EQ_I64(g_lwRowChangedRow, 1);
    XQ_EQ_I64(g_lwCurItemHits, 1);
    XQ_EQ_I64(g_lwCurItemRow, 1);
    XQ_EQ_I64(g_lwCurItemPrev, 2);
    XQ_EQ_I64(g_lwSelChangedHits, 1);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XClassDelete((XClass*)lw);

    /* ---- 整表删空：[a] current=0 takeItem(0) ⇒ 终态 -1、载荷 (-1,0)。 */
    lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(lw != NULL);
    view = (XAbstractItemView*)&lw->m_base.m_base;
    XListWidget_addItems(lw, (const char* const[]){ "a", NULL }, 1);
    sm = XAbstractItemView_selectionModel(view);
    XQ_REQUIRE(sm != NULL);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_currentRowChanged_signal),
                    (XObject*)lw, xqLw_rowChangedSlot,
                    XConnectionType_Direct);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_currentItemChanged_signal),
                    (XObject*)lw, xqLw_curItemSlot,
                    XConnectionType_Direct);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_itemSelectionChanged_signal),
                    (XObject*)lw, xqLw_selChangedSlot,
                    XConnectionType_Direct);
    XListWidget_setCurrentRow(lw, 0);
    g_lwRowChangedHits = 0;
    g_lwRowChangedRow = -9;
    g_lwCurItemHits = 0;
    g_lwCurItemRow = -9;
    g_lwCurItemPrev = -9;
    g_lwSelChangedHits = 0;
    taken = XListWidget_takeItem(lw, 0);
    XQ_REQUIRE(taken != NULL);
    XQ_EQ_STR(XString_toUtf8(taken), "a");
    XClassDelete((XClass*)taken);
    XQ_EQ_I64(XListWidget_count(lw), 0);
    /* 整表删空 ⇒ 无当前项（仍发一次，成对 -1, previous=0）。 */
    XQ_EQ_I64(XListWidget_currentRow(lw), -1);
    XQ_EQ_I64(XListWidget_currentItem(lw), -1);
    XQ_EQ_I64(g_lwRowChangedHits, 1);
    XQ_EQ_I64(g_lwRowChangedRow, -1);
    XQ_EQ_I64(g_lwCurItemHits, 1);
    XQ_EQ_I64(g_lwCurItemRow, -1);
    XQ_EQ_I64(g_lwCurItemPrev, 0);
    XQ_EQ_I64(g_lwSelChangedHits, 1);
    XClassDelete((XClass*)lw);
}

/**
 * @brief      〔2026-11-25 G 批终审 H0a；2026-12-03 Qt 6.8 对齐修订〕
 *             换选择模型：旧桥在链基类**前**拆除、新模型当场重挂；换后
 *             itemSelectionChanged / currentRowChanged 仍发（与换前对照
 *             各 1 次）。
 * @details    本库基类 `XAbstractItemView_setSelectionModel` 换挂时**不删**
 *             旧模型（Qt qabstractitemview.cpp:806-812；自建缺省模型作为
 *             视图 QObject 子对象存活到视图析构）⇒ 若旧桥不拆，旧模型被
 *             调用方改选时仍会串发本控件信号；若不重挂新桥，换模型后
 *             itemSelectionChanged/currentItemChanged 全部失联。
 *             Qt 语义：QListWidget::setSelectionModel 在同一函数里
 *             disconnect 旧模型 / connect 新模型（qlistwidget.cpp:1399-1404）。
 *             本用例第 ② 步后**不调任何列表 API**，直接经新模型改选 ⇒
 *             桥必须已由覆写重挂（不是惰性补）；同时锁「旧模型仍存活但
 *             已不驱动本控件」。
 */
XQ_TEST(XListWidget, setSelectionModelRearmsBridge)
{
    XListWidget* lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            NULL, 0);
    XAbstractItemView* view;
    XItemSelectionModel* oldSm;
    XItemSelectionModel* fresh;
    XQ_REQUIRE(lw != NULL);
    view = (XAbstractItemView*)&lw->m_base.m_base;
    XListWidget_addItem_2(lw, "a");
    XListWidget_addItem_2(lw, "b");
    XListWidget_addItem_2(lw, "c");
    oldSm = XAbstractItemView_selectionModel(view);
    XQ_REQUIRE(oldSm != NULL);
    XQ_CHECK_MSG(lw->m_selArmed == oldSm,
                 "init 后桥簿记应指向视图选择模型");
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_itemSelectionChanged_signal),
                    (XObject*)lw, xqLw_selChangedSlot,
                    XConnectionType_Direct);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_currentRowChanged_signal),
                    (XObject*)lw, xqLw_rowChangedSlot,
                    XConnectionType_Direct);

    /* ① 换前对照：经选择模型选中行 0 ⇒ itemSelectionChanged 恰 1 次。 */
    g_lwSelChangedHits = 0;
    g_lwRowChangedHits = 0;
    XQ_REQUIRE(XItemSelectionModel_select(
        oldSm, 0, 0, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XQ_EQ_I64(g_lwSelChangedHits, 1);

    /* ② 换模型：〔2026-12-03 Qt 6.8 对齐〕基类换挂**不删旧模型**（旧的
     *    自建缺省模型作为视图子对象继续存活，视图析构时才随父释放）；
     *    入参须已绑定视图模型（未绑定模型被基类模型门拒收）。
     *    fresh 是外部入参 = **借用**，视图析构不删，见第 ⑤ 步。 */
    fresh = XItemSelectionModel_create();
    XQ_REQUIRE(fresh != NULL);
    XItemSelectionModel_setModel(fresh, view->m_model);
    XAbstractItemView_setSelectionModel(view, fresh);
    XQ_CHECK(XAbstractItemView_selectionModel(view) == fresh);
    XQ_CHECK_MSG(lw->m_selArmed == fresh,
                 "换模型后桥簿记必须指向新模型（旧桥已拆、新桥已挂）");
    XQ_CHECK_MSG(XItemSelectionModel_model(oldSm) == view->m_model,
                 "旧的自建选择模型换挂后仍存活（仅拆桥，不析构）");
    /* 旧模型上的改选不得再驱动本控件（旧桥已拆，Qt :813-823）。 */
    g_lwSelChangedHits = 0;
    XQ_REQUIRE(XItemSelectionModel_select(
        oldSm, 2, 0, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XQ_EQ_I64(g_lwSelChangedHits, 0);

    /* ③ 不调任何列表 API，直接经新模型改选 ⇒ 桥仍通（对照换前 1 次）。 */
    g_lwSelChangedHits = 0;
    XQ_REQUIRE(XItemSelectionModel_select(
        fresh, 1, 0, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XQ_EQ_I64(g_lwSelChangedHits, 1);

    /* ④ 当前项桥同样重挂：新模型 setCurrentIndex ⇒ currentRowChanged 1 次。 */
    g_lwRowChangedHits = 0;
    g_lwRowChangedRow = -1;
    XItemSelectionModel_setCurrentIndex(
        fresh, 2, 0, XItemSelectionModelSelectionFlag_NoUpdate);
    XQ_EQ_I64(XListWidget_currentRow(lw), 2);
    XQ_EQ_I64(g_lwRowChangedHits, 1);
    XQ_EQ_I64(g_lwRowChangedRow, 2);

    /* ⑤ 直接析构：旧的自建选择模型是视图子对象 ⇒ 随父释放；fresh 是
     *    外部借用 ⇒ 视图不删。两者都不许在拆桥路径上 UAF（ASan 兜底，
     *    〔2026-12-03 Qt 6.8 对齐〕换挂不再析构旧模型，旧桥已在第 ② 步
     *    由覆写拆掉）。 */
    XClassDelete((XClass*)lw);
    /* 〔2026-11-27 view-base 所有权；2026-12-03 复核〕fresh 经
     * setSelectionModel 传入 = **借用**（Qt qabstractitemview.cpp:782-786：
     * 由应用删除）⇒ 视图析构不删，用例自删；否则每跑一遍漏一个
     * XItemSelectionModel（该用例实测堆增 +2688 字节，含本控件为它登记的
     * 信号连接）。 */
    XClassDelete((XClass*)fresh);
}

/**
 * @brief      排序后**选区与当前行随条目重排**（Qt 持久索引迁移口径）。
 * @details    Qt：QListModel::sort 末尾 `changePersistentIndexList`
 *             （qlistwidget.cpp:322）⇒ 选中的**还是同一个条目**（只是行号
 *             变了）；当前索引同样迁移。Qt 的选择模型在 `_q_layoutChanged`
 *             里**静默**重排（qitemselectionmodel.cpp:1005-1057 竖排提示
 *             分支 mergeRowLengths）⇒ **排序不发选择信号**。
 *             〔2026-11-21 修〕本库此前排序后**选区留在旧行号** ⇒ 选中的
 *             变成了另一个条目（数据与选中错位，现场表现为"排序后高亮跑
 *             到别的行上"）。
 */
XQ_TEST(XListWidget, sortRemapsSelectionAndCurrentRow)
{
    XListWidget* lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            NULL, 0);
    XAbstractItemView* view;
    XItemSelectionModel* sm;
    XQ_REQUIRE(lw != NULL);
    view = (XAbstractItemView*)&lw->m_base.m_base;
    XListWidget_addItems(lw, (const char* const[]){ "b", "c", "a", NULL }, 3);
    sm = XAbstractItemView_selectionModel(view);
    XQ_REQUIRE(sm != NULL);

    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_itemSelectionChanged_signal),
                    (XObject*)lw, xqLw_selChangedSlot,
                    XConnectionType_Direct);
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_currentRowChanged_signal),
                    (XObject*)lw, xqLw_rowChangedSlot,
                    XConnectionType_Direct);

    /* 选中并设当前项为 "c"（原行号 1）。 */
    XItemSelectionModel_setCurrentIndex(sm, 1, 0,
                                        XItemSelectionModelSelectionFlag_NoUpdate);
    XItemSelectionModel_select(sm, 1, 0,
                               XItemSelectionModelSelectionFlag_ClearAndSelect);
    XQ_EQ_I64(XListWidget_currentRow(lw), 1);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));

    g_lwSelChangedHits = 0;
    g_lwRowChangedHits = 0;
    g_lwRowChangedRow = -1;

    /* 升序排序：b,c,a → a,b,c ⇒ "c" 从行 1 移到行 2。 */
    XListWidget_sortItems(lw, 0);
    XQ_EQ_STR(XListWidget_item_2(lw, 0), "a");
    XQ_EQ_STR(XListWidget_item_2(lw, 2), "c");
    /* 选中的仍是 "c" 那一行（行号 2），不是旧行号 1。 */
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 0));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_EQ_I64(XListWidget_currentRow(lw), 2);
    /* 选择模型侧的当前索引同样迁移（Qt 由同一 changePersistentIndexList
       一并迁移）。 */
    {
        int cr = -1;
        int cc = -1;
        XQ_CHECK(XItemSelectionModel_currentIndex(sm, &cr, &cc));
        XQ_EQ_I64(cr, 2);
    }
    /* 排序**静默**（Qt 口径：_q_layoutChanged 不发选择信号）。 */
    XQ_EQ_I64(g_lwSelChangedHits, 0);
    XQ_EQ_I64(g_lwRowChangedHits, 0);

    XClassDelete((XClass*)lw);
}

/**
 * @brief      〔B 宿主消费 2026-12-03；语义翻正〕XListWidget 像 Qt
 *             QListWidget 一样**消费** setFlow/setWrapping/setViewMode：
 *             宿主几何跟段式布局引擎矩形表走，不再保持纵向槽位。
 * @details    〔历史〕本用例原名 hostKeepsVerticalSlotGeometryUnderFlow，
 *             锁的是「宿主早退、flow 不改变条目矩形」的旧边界（映射行）。
 *             **Qt 6.8.0 实机探针订正**（/tmp/xlwprobe/probe.cpp，
 *             2026-12-03）：QListWidget 继承 QListView 引擎——设
 *             setFlow(LeftToRight)+setWrapping(true)+setViewMode(IconMode)
 *             后 `visualItemRect` 为 x=0/18/36、y=0（横向排布），
 *             `itemAt(99,30)==nullptr`（命中按 x 域判定）。qlistwidget.cpp
 *             :1595-1599 visualItemRect 原文转发 visualRect(index)、
 *             :1574-1580 itemAt 原文转发 indexAt(p)——宿主零覆写。
 *             **本库落地**：XListView 的 xlv_engineEnabled 放行 XListWidget
 *             （虚表指针分型；XComboPopupView 仍留纵向槽位），
 *             XListWidget_visualItemRect/indexAt/编辑器几何全走同一矩形表。
 *             故本锁翻正：默认 TTB 逐位不变（零漂移），flow/wrapping/
 *             IconMode 后横向排布 + x 域命中。用例名保留以维持矩阵/台账
 *             引用可解析（语义以本注为准）。
 */
XQ_TEST(XListWidget, hostKeepsVerticalSlotGeometryUnderFlow)
{
    XListWidget* lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            NULL, 0);
    XRect before[3];
    XRect after[3];
    int i;
    int row = -9;
    int col = -9;
    XQ_REQUIRE(lw != NULL);
    XListWidget_addItems(lw, (const char* const[]){ "r0", "r1", "r2", NULL },
                         3);
    XWidget_resize((XWidget*)lw, 160, 120);
    /* ① 默认 ListMode/TopToBottom 逐位等同旧纵向槽位（零漂移）。 */
    for (i = 0; i < 3; ++i) {
        before[i] = XListWidget_visualItemRect(lw, i);
        XQ_EQ_I64(before[i].x, 0);
        XQ_EQ_I64(before[i].y, 24 * i);
        XQ_EQ_I64(before[i].width, 160);
        XQ_EQ_I64(before[i].height, 24);
    }

    /* 把引擎相关属性全打开（与 Qt6.8 探针相同的三连设置）。 */
    XListView_setFlow(&lw->m_base, XListViewFlow_LeftToRight);
    XListView_setWrapping(&lw->m_base, true);
    XListView_setViewMode(&lw->m_base, XListViewViewMode_IconMode);

    /* ② 宿主几何随引擎翻正：横向排布（y 归零、x 依次递增、宽=测量宽），
     *    与 Qt 探针 x=0/18/36、y=0 同形状（本库文本测宽 23px 故步进 23）。 */
    for (i = 0; i < 3; ++i) {
        after[i] = XListWidget_visualItemRect(lw, i);
        XQ_EQ_I64(after[i].y, 0);
        XQ_EQ_I64(after[i].height, 24);
        XQ_CHECK(after[i].width > 0 && after[i].width < 160);
        XQ_EQ_I64(after[i].x, (i == 0) ? 0 : after[i - 1].x + after[i - 1].width);
    }
    /* 基类 visualRect（命中/编辑器摆放走它）与宿主矩形同一口径。 */
    {
        XRect r = XListView_visualRect(&lw->m_base, 1);
        XQ_EQ_I64(r.x, after[1].x);
        XQ_EQ_I64(r.y, 0);
        XQ_EQ_I64(r.width, after[1].width);
        XQ_EQ_I64(r.height, 24);
    }
    /* ③ 命中按引擎矩形 2D 包含（Qt 探针 itemAt(99,30)==nullptr 同款）：
     *    越界 x 现在被拦（不再是历史「x 忽略」），落条目内的点击命中。 */
    XQ_CHECK(!XAbstractItemView_indexAt_base(&lw->m_base.m_base, 999, 10,
                                             &row, &col));
    XQ_CHECK(XAbstractItemView_indexAt_base(&lw->m_base.m_base,
                                            after[1].x + 2, 10,
                                            &row, &col));
    XQ_EQ_I64(row, 1);

    XClassDelete((XClass*)lw);
}

/** @brief itemEntered：鼠标离开视口再进入同一行须重新发射。
 *  @details Qt 6.8.3 原文依据：
 *           - qabstractitemview.cpp:142-170 `checkMouseMove`：
 *             `if (viewportEnteredNeeded || enteredIndex != index)` 才
 *             `emit q->entered(index)` 并写回 `enteredIndex = index`；
 *           - qabstractitemview.cpp:1749-1759 `viewportEvent` 的
 *             `QEvent::Leave` 分支 `d->enteredIndex = QModelIndex();`
 *             （清成无效索引，**不发射**，故再进入同一行差分必成立）；
 *           - qlistwidget.cpp:1094-1095 把 `QListWidget::entered` 直连到
 *             `QListWidgetPrivate::emitItemEntered`，转成 itemEntered(item)。
 *           差距：XListWidget 的 m_enteredRow 原只在移动路径差分判重，
 *           Leave 不复位 ⇒ 离开视口再回到同一行被吞掉（旧行为命中数停在
 *           1）。本锁以「回到同一行命中数=2 → 行号仍为 1」杀掉旧行为。
 */
XQ_TEST(XListWidget, itemEnteredReemittedAfterLeave)
{
    XListWidget* lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XRect r;
    XPoint pos;
    XMouseEvent me;
    XEvent leave;
    XQ_REQUIRE(lw != NULL);

    XListWidget_addItems(lw, (const char* const[]){ "a", "b", "c", NULL }, 3);
    XWidget_resize((XWidget*)lw, 200, 120);
    XWidget_show((XWidget*)lw);

    g_lwEnteredHits = 0;
    g_lwEnteredRow = -9;
    XObject_connect((XObject*)lw,
                    XSignal(XListWidget_itemEntered_signal),
                    (XObject*)lw, xqLw_enteredSlot,
                    XConnectionType_Direct);

    r = XListWidget_visualItemRect(lw, 1);
    XQ_REQUIRE(r.width > 0 && r.height > 0);
    XPoint_init(&pos, r.x + r.width / 2, r.y + r.height / 2);
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                     XKeyboardModifier_NoModifier, pos);

    /* ① 首次进入行 1：发射一次。 */
    XObject_event_base((XObject*)lw, (XEvent*)&me);
    XQ_EQ_I64(g_lwEnteredHits, 1);
    XQ_EQ_I64(g_lwEnteredRow, 1);

    /* ② 同一行内继续移动：差分判重吞掉，不重复发。 */
    XObject_event_base((XObject*)lw, (XEvent*)&me);
    XQ_EQ_I64(g_lwEnteredHits, 1);

    /* ③ 视口 Leave：不发射（Qt 清 enteredIndex 也不发 entered）。 */
    XEvent_init(&leave, XEVENT_TYPE_LEAVE);
    XObject_event_base((XObject*)lw, (XEvent*)&leave);
    XQ_EQ_I64(g_lwEnteredHits, 1);

    /* ④ 离开后回到同一行：Qt 语义重新发射。旧行为（m_enteredRow 未复位）
     *    仍停在 1，此断言即杀旧行为。 */
    XObject_event_base((XObject*)lw, (XEvent*)&me);
    XQ_EQ_I64(g_lwEnteredHits, 2);
    XQ_EQ_I64(g_lwEnteredRow, 1);

    XClassDelete((XClass*)lw);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
