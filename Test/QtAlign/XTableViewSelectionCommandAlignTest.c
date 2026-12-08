/**
 * @file       XTableViewSelectionCommandAlignTest.c
 * @brief      QTableView 选择命令/锚点分支 × Qt 6.8 对齐契约测试
 *             （M1 收口：selectedRows/selectedColumns 的真生产消费点）。
 * @details    取证链：Qt 6.8.3 qtableview.cpp:3481-3526
 *             （QTableViewPrivate::selectRow）与 :3528-3573（selectColumn）：
 *             selectionBehavior 闸 → `command = q->selectionCommand(index)`
 *             → currentSelectionStartIndex 锚点 → 非单选且含 Toggle 时用
 *             `selectedRows(column)/selectedColumns(row).contains(index)` 判
 *             选中态改写为 Deselect/Select（:3509/:3556）→ 选区取锚到目标
 *             区间 + Rows/Columns（:3517-3524/:3564-3571）；以及
 *             qabstractitemview.cpp:4140-4181（selectionCommand 缺省按
 *             selectionMode 分派）。
 *             本仓落点：XAbstractItemView_selectionCommand 虚槽（缺省分派）+
 *             XTableView_selectRow/selectColumn（含 _2 的 anchor 参数）的
 *             锚点/Toggle 分支。
 *
 *             覆盖：① MultiSelection 下重复 selectRow ⇒ 选中↔取消（Toggle）；
 *             ② SingleSelection 下重复 ⇒ 保持选中（无 Toggle）；
 *             ③ SelectColumns 行为下 selectRow 无操作（行为闸）；
 *             ④ 锚点区间：anchor=true 定锚 + anchor=false 拖选延续
 *                ⇒ 2..5 整段选中（Qt :3502-3504 + :1439 的延续入口）；
 *             ⑤ selectColumn 对称面（重复点列切换 + 列向区间）；
 *             ⑥ selectionCommand 虚槽缺省分派（公开入口逐模式锁）。
 *
 * @note       Qt 公有入口 selectRow/selectColumn 以 anchor=true 进入
 *             （qtableview.cpp:3247-3262），缺省选择命令不含 Current ⇒
 *             **每次公有调用都重设锚**，MultiSelection 下连续两次公有调用
 *             是「并入两行」而非区间（见 multiSelectionTogglesAndAnchors 的
 *             反向锁）；「锚..目标」区间只在 anchor=false 的拖选延续出现。
 *             〔2026-11-26 views-b〕表头接线已补齐：垂直表头
 *             sectionPressed → 公有入口、sectionEntered → selectRow(row,false)
 *             （qtableview.cpp:1432-1439）；水平表头的 pressed/entered →
 *             selectColumn 由 setSortingEnabled(false) 接线
 *             （qtableview.cpp:2751-2756），entered 走 selectColumn(column,false)。
 * @note       C99；视图/模型全显式释放。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XTableView.h"
#include "XAbstractItemView.h"
#include "XAbstractItemModel.h"
#include "XItemSelectionModel.h"
#include "XClass.h"
#include "XHeaderView.h"
#include "XTableWidget.h"
#include "XGuiApplication.h"

/** @brief 复位进程级修饰键状态（本套件多个用例假定无修饰键；修饰键是
 *         全局量，用例结束/开始都清一次避免相互污染）。 */
static void xqSel_clearModifiers(void)
{
#if XGUIAPPLICATION_ON
    XGuiApplication_setKeyboardModifiers(XKeyboardModifier_NoModifier);
#endif
}

/** @brief 该行是否整行选中（用选择模型的 selectedRows 判）。 */
static bool xqSel_rowSelected(const XTableView* tv, int row)
{
    const XItemSelectionModel* sm =
        XAbstractItemView_selectionModel((const XAbstractItemView*)tv);
    int n;
    int* arr;
    int i;
    bool hit = false;
    if (!sm) return false;
    n = XItemSelectionModel_selectedRows(sm, 0, NULL, 0);
    if (n <= 0) return false;
    arr = (int*)XMalloc(sizeof(int) * (size_t)n, XCLASS_DEFAULT_MEMORY_TYPE);
    if (!arr) return false;
    n = XItemSelectionModel_selectedRows(sm, 0, arr, n);
    for (i = 0; i < n; ++i)
        if (arr[i] == row) { hit = true; break; }
    XFree(arr, XCLASS_DEFAULT_MEMORY_TYPE);
    return hit;
}

/** @brief 该列是否整列选中。 */
static bool xqSel_colSelected(const XTableView* tv, int col)
{
    const XItemSelectionModel* sm =
        XAbstractItemView_selectionModel((const XAbstractItemView*)tv);
    int n;
    int* arr;
    int i;
    bool hit = false;
    if (!sm) return false;
    n = XItemSelectionModel_selectedColumns(sm, 0, NULL, 0);
    if (n <= 0) return false;
    arr = (int*)XMalloc(sizeof(int) * (size_t)n, XCLASS_DEFAULT_MEMORY_TYPE);
    if (!arr) return false;
    n = XItemSelectionModel_selectedColumns(sm, 0, arr, n);
    for (i = 0; i < n; ++i)
        if (arr[i] == col) { hit = true; break; }
    XFree(arr, XCLASS_DEFAULT_MEMORY_TYPE);
    return hit;
}

static XTableView* xqSel_make(void)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    if (!tv || !m) { if (tv) XClassDelete((XClass*)tv); return NULL; }
    XAbstractItemModel_setDimension(m, 6, 3);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    /* 模型归视图管理范围内但不接管（Qt 同）——由用例末尾释放。 */
    return tv;
}

/* ==================== ① ② ④ 行选择 ==================== */

XQ_TEST(XTableViewSelectionCommand, multiSelectionTogglesAndAnchors)
{
    XTableView* tv = xqSel_make();
    XAbstractItemModel* m;
    XQ_REQUIRE(tv != NULL);
    m = tv->m_base.m_model;

    /* ① MultiSelection + 重复点同一行 ⇒ 翻转。 */
    XAbstractItemView_setSelectionMode(&tv->m_base,
                                       XAbstractItemViewSelectionMode_MultiSelection);
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectRows);
    XTableView_selectRow(tv, 0);   /* 首次：选中 */
    XQ_CHECK(xqSel_rowSelected(tv, 0));
    XTableView_selectRow(tv, 0);   /* 再点：取消（Toggle ⇒ Deselect） */
    XQ_CHECK(!xqSel_rowSelected(tv, 0));
    XTableView_selectRow(tv, 0);   /* 再点：又选中 */
    XQ_CHECK(xqSel_rowSelected(tv, 0));

    /* ④ 锚点规则（Qt qtableview.cpp:3502-3504 原文）：程序化公有入口
     *    anchor=true 且命令不含 Current ⇒ **每次重设锚**。因此连续
     *    selectRow(1)、selectRow(4) 在 MultiSelection 下是「并入两行」而非
     *    选中 1..4 区间——本题按 Qt 真语义断言：1 与 4 选中、2/3 不选中
     *    （反向锁；「锚..目标」区间在 anchor=false 的拖选延续，见
     *    anchorFalseExtendsRange）。 */
    {
        XItemSelectionModel* sm = tv->m_base.m_selectionModel;
        XQ_REQUIRE(sm != NULL);
        XItemSelectionModel_clear(sm);
        tv->m_selAnchorValid = false;
        XTableView_selectRow(tv, 1);
        XTableView_selectRow(tv, 4);
        XQ_CHECK(xqSel_rowSelected(tv, 1));
        XQ_CHECK(!xqSel_rowSelected(tv, 2));
        XQ_CHECK(!xqSel_rowSelected(tv, 3));
        XQ_CHECK(xqSel_rowSelected(tv, 4));
        /* 锚点确实跟进到最近一次调用（Qt 重设语义的直接证据）。 */
        XQ_EQ_I64(tv->m_selAnchorRow, 4);
    }

    XClassDelete((XClass*)m);
    XClassDelete((XClass*)tv);
}

/* ==================== ② 单选不翻转 ==================== */

XQ_TEST(XTableViewSelectionCommand, singleSelectionDoesNotToggle)
{
    XTableView* tv = xqSel_make();
    XAbstractItemModel* m;
    XQ_REQUIRE(tv != NULL);
    m = tv->m_base.m_model;
    XAbstractItemView_setSelectionMode(
        &tv->m_base, XAbstractItemViewSelectionMode_SingleSelection);
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectRows);
    XTableView_selectRow(tv, 2);
    XQ_CHECK(xqSel_rowSelected(tv, 2));
    /* 单选下重复点 ⇒ 保持选中（命令为 ClearAndSelect，无 Toggle）。 */
    XTableView_selectRow(tv, 2);
    XQ_CHECK(xqSel_rowSelected(tv, 2));
    XClassDelete((XClass*)m);
    XClassDelete((XClass*)tv);
}

/* ==================== ③ 行为闸 ==================== */

XQ_TEST(XTableViewSelectionCommand, behaviorGateBlocksSelectRow)
{
    XTableView* tv = xqSel_make();
    XAbstractItemModel* m;
    XQ_REQUIRE(tv != NULL);
    m = tv->m_base.m_model;
    XAbstractItemView_setSelectionMode(&tv->m_base,
                                       XAbstractItemViewSelectionMode_MultiSelection);
    /* SelectColumns 行为 ⇒ selectRow 被闸掉（Qt :3485-3488）。 */
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectColumns);
    XTableView_selectRow(tv, 0);
    XQ_CHECK(!xqSel_rowSelected(tv, 0));
    /* 切到 SelectRows ⇒ 恢复生效（行为闸是唯一原因）。 */
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectRows);
    XTableView_selectRow(tv, 0);
    XQ_CHECK(xqSel_rowSelected(tv, 0));
    XClassDelete((XClass*)m);
    XClassDelete((XClass*)tv);
}

/* ==================== ⑤ 列选择对称面 ==================== */

XQ_TEST(XTableViewSelectionCommand, selectColumnToggles)
{
    XTableView* tv = xqSel_make();
    XAbstractItemModel* m;
    XQ_REQUIRE(tv != NULL);
    m = tv->m_base.m_model;
    XAbstractItemView_setSelectionMode(&tv->m_base,
                                       XAbstractItemViewSelectionMode_MultiSelection);
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectColumns);
    /* SelectRows 行为下 selectColumn 应被闸掉。 */
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectRows);
    XTableView_selectColumn(tv, 1);
    XQ_CHECK(!xqSel_colSelected(tv, 1));
    /* 切回 SelectColumns ⇒ Toggle 生效。 */
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectColumns);
    XTableView_selectColumn(tv, 1);
    XQ_CHECK(xqSel_colSelected(tv, 1));
    XTableView_selectColumn(tv, 1);
    XQ_CHECK(!xqSel_colSelected(tv, 1));
    XClassDelete((XClass*)m);
    XClassDelete((XClass*)tv);
}

/* ==================== ④ 锚点区间（anchor=false 拖选延续） ==================== */

/** @brief 先按行 2（anchor=true 定锚）再拖到行 5（anchor=false 延续）
 *         ⇒ 2..5 整段选中（Qt qtableview.cpp:3502-3504 锚不重设 +
 *         :3517-3524 区间 + Rows）。
 *
 *  [2026-11-25 C2] 本用例锁**延续入口**：缺省选择命令不含 Current，
 *  公有入口（anchor=true）每次重设锚（反向锁见
 *  multiSelectionTogglesAndAnchors）；「锚..目标」区间只出现在
 *  anchor=false（Qt 表头 sectionEntered → selectRow(row,false)，:1439）。
 *  拖回行 3 时 Current 的「待固化选区」被整笔替换（橡皮筋收缩）⇒ 4/5
 *  移出——同时锁住「非 anchor 补 Current」这一位（Qt :3513-3514/:3560-3561）。 */
XQ_TEST(XTableViewSelectionCommand, anchorFalseExtendsRange)
{
    XTableView* tv = xqSel_make();
    XAbstractItemModel* m;
    XQ_REQUIRE(tv != NULL);
    m = tv->m_base.m_model;
    XAbstractItemView_setSelectionMode(&tv->m_base,
                                       XAbstractItemViewSelectionMode_MultiSelection);
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectRows);

    /* 首击：anchor=true ⇒ 锚 = 行 2。 */
    XTableView_selectRow_2(tv, 2, true);
    XQ_CHECK(xqSel_rowSelected(tv, 2));
    XQ_EQ_I64(tv->m_selAnchorRow, 2);
    /* 延续：anchor=false ⇒ 锚保留，选区 = 2..5。 */
    XTableView_selectRow_2(tv, 5, false);
    XQ_CHECK(xqSel_rowSelected(tv, 2));
    XQ_CHECK(xqSel_rowSelected(tv, 3));
    XQ_CHECK(xqSel_rowSelected(tv, 4));
    XQ_CHECK(xqSel_rowSelected(tv, 5));
    XQ_EQ_I64(tv->m_selAnchorRow, 2);   /* 延续不重设锚（Qt :3502-3504） */
    /* 拖回行 3：本次区间替换上一笔待固化选区（橡皮筋收缩）。 */
    XTableView_selectRow_2(tv, 3, false);
    XQ_CHECK(xqSel_rowSelected(tv, 2));
    XQ_CHECK(xqSel_rowSelected(tv, 3));
    XQ_CHECK(!xqSel_rowSelected(tv, 4));
    XQ_CHECK(!xqSel_rowSelected(tv, 5));

    /* 列向对称面：首击列 0 + 延续到列 2 ⇒ 0..2 整段（Columns 展开）。 */
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectColumns);
    XItemSelectionModel_clear(tv->m_base.m_selectionModel);
    XTableView_selectColumn_2(tv, 0, true);
    XTableView_selectColumn_2(tv, 2, false);
    XQ_CHECK(xqSel_colSelected(tv, 0));
    XQ_CHECK(xqSel_colSelected(tv, 1));
    XQ_CHECK(xqSel_colSelected(tv, 2));

    XClassDelete((XClass*)m);
    XClassDelete((XClass*)tv);
}

/* ==================== ④-b 拖选延续复用首击标志 ==================== */

/** @brief 延续调用**不**重新回判命中态（Qt :3508-3510 只在 anchor 分支
 *         重算 ctrlDragSelectionFlag）。首击已选中的行再收到延续调用仍是
 *         Select（若实现每拍回判，会把已选行误判成 Deselect）。 */
XQ_TEST(XTableViewSelectionCommand, ctrlDragFlagReusedOnContinuation)
{
    XTableView* tv = xqSel_make();
    XAbstractItemModel* m;
    XQ_REQUIRE(tv != NULL);
    m = tv->m_base.m_model;
    XAbstractItemView_setSelectionMode(&tv->m_base,
                                       XAbstractItemViewSelectionMode_MultiSelection);
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectRows);

    XTableView_selectRow_2(tv, 4, true);   /* 首击：flag=Select，行 4 选中 */
    XQ_CHECK(xqSel_rowSelected(tv, 4));
    XQ_EQ_I64(tv->m_ctrlDragSelectionFlag,
              XItemSelectionModelSelectionFlag_Select);
    XTableView_selectRow_2(tv, 4, false);  /* 延续：复用 Select ⇒ 仍选中 */
    XQ_CHECK(xqSel_rowSelected(tv, 4));

    XClassDelete((XClass*)m);
    XClassDelete((XClass*)tv);
}

/* ==================== ⑥ selectionCommand 虚槽缺省分派 ==================== */

/** @brief 公开入口 XAbstractItemView_selectionCommand 逐模式锁缺省分派
 *         （Qt qabstractitemview.cpp:4140-4181）+ 虚槽已挂表 + 空/无效
 *         索引回落 NoUpdate。 */
XQ_TEST(XTableViewSelectionCommand, selectionCommandDefaultDispatch)
{
    XTableView* tv = xqSel_make();
    const XAbstractItemView* v;
    const int rowsFlag = XItemSelectionModelSelectionFlag_Rows;
    XQ_REQUIRE(tv != NULL);
    v = &tv->m_base;
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectRows);

    /* 虚槽确实挂在 vtable 链上（缺注册则本断言红：回落实现仍在，但
     * 派生视图将无法覆写——Qt 的 selectionCommand 是 virtual）。 */
    XQ_CHECK(XClassGetVirtualFunc((XClass*)tv,
                                  EXAbstractItemView_SelectionCommand,
                                  void*) != NULL);

    XAbstractItemView_setSelectionMode(
        &tv->m_base, XAbstractItemViewSelectionMode_NoSelection);
    XQ_EQ_I64(XAbstractItemView_selectionCommand(v, 0, 0),
              XItemSelectionModelSelectionFlag_NoUpdate);
    XAbstractItemView_setSelectionMode(
        &tv->m_base, XAbstractItemViewSelectionMode_SingleSelection);
    XQ_EQ_I64(XAbstractItemView_selectionCommand(v, 0, 0),
              XItemSelectionModelSelectionFlag_ClearAndSelect | rowsFlag);
    XAbstractItemView_setSelectionMode(
        &tv->m_base, XAbstractItemViewSelectionMode_MultiSelection);
    XQ_EQ_I64(XAbstractItemView_selectionCommand(v, 0, 0),
              XItemSelectionModelSelectionFlag_Toggle | rowsFlag);
    XAbstractItemView_setSelectionMode(
        &tv->m_base, XAbstractItemViewSelectionMode_ExtendedSelection);
    XQ_EQ_I64(XAbstractItemView_selectionCommand(v, 0, 0),
              XItemSelectionModelSelectionFlag_ClearAndSelect | rowsFlag);
    XAbstractItemView_setSelectionMode(
        &tv->m_base, XAbstractItemViewSelectionMode_ContiguousSelection);
    XQ_EQ_I64(XAbstractItemView_selectionCommand(v, 0, 0),
              XItemSelectionModelSelectionFlag_ClearAndSelect | rowsFlag);

    /* 空 self / 无效索引（Qt 里 index 无效时调用方各自早退；本库公开
     * 入口统一回落 NoUpdate，见 XAbstractItemView.c 注释）。 */
    XQ_EQ_I64(XAbstractItemView_selectionCommand(NULL, 0, 0),
              XItemSelectionModelSelectionFlag_NoUpdate);
    XQ_EQ_I64(XAbstractItemView_selectionCommand(v, -1, 0),
              XItemSelectionModelSelectionFlag_NoUpdate);

    XClassDelete((XClass*)tv->m_base.m_model);
    XClassDelete((XClass*)tv);
}

/* ==================== ⑨ F6/F7：锚点类型与大行号（2026-11-25 收口） ======== */

/** @brief 行号 > 32767 的锚点不得截断（旧 int16 首击即空选区）。 */
XQ_TEST(XTableViewSelectionCommand, largeRowAnchorNotTruncated)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 40000, 2);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XAbstractItemView_setSelectionMode(
        &tv->m_base, XAbstractItemViewSelectionMode_MultiSelection);
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectRows);
    XTableView_selectRow(tv, 33000);
    XQ_EQ_I64(tv->m_selAnchorRow, 33000);
    XQ_CHECK(xqSel_rowSelected(tv, 33000));
    XClassDelete((XClass*)m);
    XClassDelete((XClass*)tv);
}

/** @brief 锚点是完整 (row,col)：列选择后行向拖选延续仍用正确锚行。 */
XQ_TEST(XTableViewSelectionCommand, anchorIsFullIndexAcrossDirections)
{
    XTableView* tv = xqSel_make();
    XAbstractItemModel* m;
    XQ_REQUIRE(tv != NULL);
    m = tv->m_base.m_model;
    XAbstractItemView_setSelectionMode(
        &tv->m_base, XAbstractItemViewSelectionMode_MultiSelection);
    /* SelectItems 行为下 selectRow/selectColumn 都放行（Qt 行为闸只在
     * SelectColumns/SelectRows 时挡对向入口），这正是跨方向锚的可达面。 */
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectItems);
    /* 列选择建立锚 ⇒ 锚行/列都被写（完整索引）。 */
    XTableView_selectColumn(tv, 1);
    XQ_EQ_I64(tv->m_selAnchorRow, 0);
    XQ_EQ_I64(tv->m_selAnchorCol, 1);
    /* 行向拖选延续（anchor=false）以该锚行为区间起点。 */
    XTableView_selectRow_2(tv, 3, false);
    XQ_CHECK(xqSel_rowSelected(tv, 0));
    XQ_CHECK(xqSel_rowSelected(tv, 3));
    XClassDelete((XClass*)m);
    XClassDelete((XClass*)tv);
}

/* ==================== ⑩ H3：选择集 64 位键（2026-11-25） ==================== */

/** @brief 行号 ≥65536 的整行选择在查询侧不得回绕（旧 (row<<16)|col 编码
 *         会让 selectedRows 返回 row&0xFFFF、selectedItems 直接变空）。 */
XQ_TEST(XTableViewSelectionCommand, selectionBeyond16Bit)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemSelectionModel* sm;
    int rowsOut[4];
    int n;
    int i;
    bool hit = false;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 70000, 1);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XAbstractItemView_setSelectionMode(
        &tv->m_base, XAbstractItemViewSelectionMode_MultiSelection);
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectRows);
    XTableView_selectRow(tv, 69999);
    sm = XAbstractItemView_selectionModel(&tv->m_base);
    XQ_REQUIRE(sm != NULL);
    n = XItemSelectionModel_selectedRows(sm, 0, rowsOut, 4);
    XQ_EQ_I64(n, 1);
    for (i = 0; i < n; ++i)
        if (rowsOut[i] == 69999) hit = true;
    XQ_CHECK(hit);
    XQ_CHECK(XItemSelectionModel_isRowSelected(sm, 69999));
    /* 回绕值（69999 & 0xFFFF = 4463）不得被误判为选中（旧16位键会撞上）。 */
    XQ_CHECK(!XItemSelectionModel_isRowSelected(sm, 69999 & 0xFFFF));
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== ⑪ 修饰键派生（Qt selectionCommand(index, nullptr)） ===== */

/** @brief Extended/Contiguous 的修饰键回落（Qt 6.8.3
 *         qabstractitemview.cpp:4233-4234 的 event==nullptr → 全局
 *         keyboardModifiers；:4326-4334 extendedSelectionCommand 尾段；
 *         :4335-4355 contiguousSelectionCommand 把 Toggle 掩成
 *         SelectCurrent）。
 *  @details 同时锁 selectRow 的可见后果：Extended + Ctrl 走 Toggle 分支
 *           （叠加选择）、+ Shift 走 SelectCurrent（锚..目标区间）、无修饰
 *           键仍 ClearAndSelect（每次重设锚）。 */
#if XGUIAPPLICATION_ON
XQ_TEST(XTableViewSelectionCommand, modifierDerivation)
{
    XTableView* tv = xqSel_make();
    XAbstractItemModel* m;
    const XAbstractItemView* v;
    const int rowsFlag = XItemSelectionModelSelectionFlag_Rows;
    XQ_REQUIRE(tv != NULL);
    m = tv->m_base.m_model;
    v = &tv->m_base;
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectRows);

    XGuiApplication_setKeyboardModifiers(XKeyboardModifier_NoModifier);

    /* Extended：无修饰 ⇒ ClearAndSelect；Shift ⇒ SelectCurrent；
     * Ctrl ⇒ Toggle；Shift+Ctrl ⇒ Shift 优先（:4326-4331 判定顺序）。 */
    XAbstractItemView_setSelectionMode(
        &tv->m_base, XAbstractItemViewSelectionMode_ExtendedSelection);
    XQ_EQ_I64(XAbstractItemView_selectionCommand(v, 0, 0),
              XItemSelectionModelSelectionFlag_ClearAndSelect | rowsFlag);
    XGuiApplication_setKeyboardModifiers(XKeyboardModifier_ShiftModifier);
    XQ_EQ_I64(XAbstractItemView_selectionCommand(v, 0, 0),
              XItemSelectionModelSelectionFlag_SelectCurrent | rowsFlag);
    XGuiApplication_setKeyboardModifiers(XKeyboardModifier_ControlModifier);
    XQ_EQ_I64(XAbstractItemView_selectionCommand(v, 0, 0),
              XItemSelectionModelSelectionFlag_Toggle | rowsFlag);
    XGuiApplication_setKeyboardModifiers(
        (XKeyboardModifiers)(XKeyboardModifier_ShiftModifier |
                             XKeyboardModifier_ControlModifier));
    XQ_EQ_I64(XAbstractItemView_selectionCommand(v, 0, 0),
              XItemSelectionModelSelectionFlag_SelectCurrent | rowsFlag);

    /* Contiguous（contiguousSelectionCommand）：Ctrl 不是 Toggle，而是
     * SelectCurrent（:4344-4354 掩码后 default 分支）。 */
    XAbstractItemView_setSelectionMode(
        &tv->m_base, XAbstractItemViewSelectionMode_ContiguousSelection);
    XGuiApplication_setKeyboardModifiers(XKeyboardModifier_ControlModifier);
    XQ_EQ_I64(XAbstractItemView_selectionCommand(v, 0, 0),
              XItemSelectionModelSelectionFlag_SelectCurrent | rowsFlag);
    XGuiApplication_setKeyboardModifiers(XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XAbstractItemView_selectionCommand(v, 0, 0),
              XItemSelectionModelSelectionFlag_ClearAndSelect | rowsFlag);

    /* 可见后果：Extended + Ctrl 逐行叠加；无修饰键则清空重选。 */
    XAbstractItemView_setSelectionMode(
        &tv->m_base, XAbstractItemViewSelectionMode_ExtendedSelection);
    XItemSelectionModel_clear(tv->m_base.m_selectionModel);
    tv->m_selAnchorValid = false;
    XGuiApplication_setKeyboardModifiers(XKeyboardModifier_ControlModifier);
    XTableView_selectRow(tv, 1);
    XTableView_selectRow(tv, 3);
    XQ_CHECK(xqSel_rowSelected(tv, 1));
    XQ_CHECK(xqSel_rowSelected(tv, 3));
    XGuiApplication_setKeyboardModifiers(XKeyboardModifier_NoModifier);
    XTableView_selectRow(tv, 0);
    XQ_CHECK(xqSel_rowSelected(tv, 0));
    XQ_CHECK(!xqSel_rowSelected(tv, 1));
    XQ_CHECK(!xqSel_rowSelected(tv, 3));

    /* Extended + Shift：anchor(1) 保留，选区 = 1..4（SelectCurrent）。 */
    XTableView_selectRow(tv, 1);
    XGuiApplication_setKeyboardModifiers(XKeyboardModifier_ShiftModifier);
    XTableView_selectRow(tv, 4);
    XQ_CHECK(xqSel_rowSelected(tv, 1));
    XQ_CHECK(xqSel_rowSelected(tv, 2));
    XQ_CHECK(xqSel_rowSelected(tv, 3));
    XQ_CHECK(xqSel_rowSelected(tv, 4));
    XQ_CHECK(!xqSel_rowSelected(tv, 0));
    XQ_CHECK(!xqSel_rowSelected(tv, 5));
    XQ_EQ_I64(tv->m_selAnchorRow, 1); /* SelectCurrent 不重设锚 */

    /* 复位全局修饰键（进程级缓存，不影响后续用例）。 */
    XGuiApplication_setKeyboardModifiers(XKeyboardModifier_NoModifier);
    XClassDelete((XClass*)m);
    XClassDelete((XClass*)tv);
}
#endif /* XGUIAPPLICATION_ON */

/* ==================== ⑫ sectionsMoved：视觉序区间（qtableview.cpp:3520-3523） == */

/** @brief 垂直/水平表头发生过段移动后，selectRow/selectColumn 的锚..目标
 *         区间按**视觉序**取段（Qt `visualRect(upper)|visualRect(lower)`
 *         → setSelection 的 verticalMoved/horizontalMoved 映射，
 *         qtableview.cpp:3520-3523/:3567-3570 + :2062-2117）。
 *  @details 3 段表头移成视觉序 [1,2,0]：逻辑 1 与逻辑 0 在视觉上跨
 *           0..2 ⇒ 选中逻辑 {1,2,0}；未走视觉分支时只会选逻辑 0..1。 */
XQ_TEST(XTableViewSelectionCommand, sectionsMovedUsesVisualSpan)
{
    XTableView* tv = xqSel_make();
    XAbstractItemModel* m;
    XHeaderView* vh;
    XHeaderView* hh;
    XQ_REQUIRE(tv != NULL);
    m = tv->m_base.m_model;
    vh = XTableView_verticalHeader(tv);
    hh = XTableView_horizontalHeader(tv);
    XQ_REQUIRE(vh != NULL && hh != NULL);
    XQ_EQ_I64(XHeaderView_count(vh), 6);
    XQ_EQ_I64(XHeaderView_count(hh), 3);
    xqSel_clearModifiers();

    /* ---- 行向：视觉序 [1,2,0,3,4,5] ---- */
    XHeaderView_moveSection(vh, 0, 2);
    XQ_CHECK(XHeaderView_sectionsMoved(vh));
    XQ_EQ_I64(XHeaderView_logicalIndex(vh, 0), 1);
    XQ_EQ_I64(XHeaderView_logicalIndex(vh, 1), 2);
    XQ_EQ_I64(XHeaderView_logicalIndex(vh, 2), 0);
    XAbstractItemView_setSelectionMode(
        &tv->m_base, XAbstractItemViewSelectionMode_ExtendedSelection);
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectRows);
    XItemSelectionModel_clear(tv->m_base.m_selectionModel);
    tv->m_selAnchorValid = false;
    XTableView_selectRow(tv, 1);           /* 首击锚 = 逻辑 1（视觉 0） */
    XTableView_selectRow_2(tv, 0, false);  /* 延续到逻辑 0（视觉 2） */
    XQ_CHECK(xqSel_rowSelected(tv, 1));
    XQ_CHECK(xqSel_rowSelected(tv, 2));
    XQ_CHECK(xqSel_rowSelected(tv, 0));
    XQ_CHECK(!xqSel_rowSelected(tv, 3));
    XQ_EQ_I64(tv->m_selAnchorRow, 1); /* 延续不重设锚 */

    /* ---- 列向：视觉序 [1,2,0] ---- */
    XHeaderView_moveSection(hh, 0, 2);
    XQ_CHECK(XHeaderView_sectionsMoved(hh));
    XQ_EQ_I64(XHeaderView_logicalIndex(hh, 0), 1);
    XQ_EQ_I64(XHeaderView_logicalIndex(hh, 2), 0);
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectColumns);
    XItemSelectionModel_clear(tv->m_base.m_selectionModel);
    tv->m_selAnchorValid = false;
    XTableView_selectColumn(tv, 1);           /* 首击锚 = 逻辑 1 */
    XTableView_selectColumn_2(tv, 0, false);  /* 延续到逻辑 0 */
    XQ_CHECK(xqSel_colSelected(tv, 1));
    XQ_CHECK(xqSel_colSelected(tv, 2));
    XQ_CHECK(xqSel_colSelected(tv, 0));
    XQ_EQ_I64(tv->m_selAnchorCol, 1);

    XClassDelete((XClass*)m);
    XClassDelete((XClass*)tv);
}

/* ==================== ⑬ 表头 pressed/entered → selectRow/Column 接线 ======== */

/** @brief 垂直表头固定接线（Qt setVerticalHeader 的 verHeaderConnections，
 *         qtableview.cpp:1432-1439）：sectionPressed → 公有入口
 *         （anchor=true）、sectionEntered → selectRow(row,false)。
 *         水平表头在 setSortingEnabled(false) 分支接线（:2751-2756），
 *         sectionEntered 走 selectColumn(column,false) —— 旧实现误调公有
 *         入口（anchor=true）导致悬停延续每次重设锚、拖选不成区间。 */
XQ_TEST(XTableViewSelectionCommand, headerPressedEnteredWiring)
{
    XTableView* tv = xqSel_make();
    XAbstractItemModel* m;
    XHeaderView* vh;
    XHeaderView* hh;
    XQ_REQUIRE(tv != NULL);
    m = tv->m_base.m_model;
    vh = XTableView_verticalHeader(tv);
    hh = XTableView_horizontalHeader(tv);
    XQ_REQUIRE(vh != NULL && hh != NULL);
    XAbstractItemView_setSelectionMode(
        &tv->m_base, XAbstractItemViewSelectionMode_ExtendedSelection);
    xqSel_clearModifiers();

    /* ---- 垂直表头：pressed 选行（anchor=true） ---- */
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectRows);
    XItemSelectionModel_clear(tv->m_base.m_selectionModel);
    tv->m_selAnchorValid = false;
    XHeaderView_sectionPressed_signal(vh, 1);
    XQ_CHECK(xqSel_rowSelected(tv, 1));
    XQ_EQ_I64(tv->m_selAnchorRow, 1);
    /* entered 延续（anchor=false）⇒ 1..3 整段，锚不重设。 */
    XHeaderView_sectionEntered_signal(vh, 3);
    XQ_CHECK(xqSel_rowSelected(tv, 1));
    XQ_CHECK(xqSel_rowSelected(tv, 2));
    XQ_CHECK(xqSel_rowSelected(tv, 3));
    XQ_EQ_I64(tv->m_selAnchorRow, 1);

    /* ---- 水平表头：setSortingEnabled(false) 接线 ---- */
    XTableView_setSortingEnabled(tv, false);
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectColumns);
    XItemSelectionModel_clear(tv->m_base.m_selectionModel);
    tv->m_selAnchorValid = false;
    XHeaderView_sectionPressed_signal(hh, 1);
    XQ_CHECK(xqSel_colSelected(tv, 1));
    XQ_EQ_I64(tv->m_selAnchorCol, 1);
    XHeaderView_sectionEntered_signal(hh, 2); /* anchor=false ⇒ 1..2 */
    XQ_CHECK(xqSel_colSelected(tv, 1));
    XQ_CHECK(xqSel_colSelected(tv, 2));
    XQ_CHECK(!xqSel_colSelected(tv, 0));
    XQ_EQ_I64(tv->m_selAnchorCol, 1);

    XClassDelete((XClass*)m);
    XClassDelete((XClass*)tv);
}

/** @brief XTableWidget 覆盖了 setSortingEnabled：关闭排序分支必须补
 *         sectionPressed/Entered → selectColumn（Qt QTableWidget::
 *         setSortingEnabled 直接转发 QTableView::setSortingEnabled，
 *         qtablewidget.cpp:2259-2262 + qtableview.cpp:2751-2756）；
 *         sectionsClickable 是独立属性、不随排序开关切换（Qt 构造时置
 *         true 后不再改）。 */
XQ_TEST(XTableViewSelectionCommand, tableWidgetSortingDisabledSelectsColumn)
{
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XHeaderView* hh;
    XAbstractItemView* view;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setRowCount(tw, 2);
    XTableWidget_setColumnCount(tw, 3);
    hh = XTableView_horizontalHeader(&tw->m_base);
    view = &tw->m_base.m_base;
    XQ_REQUIRE(hh != NULL);
    XTableWidget_setSortingEnabled(tw, false);
    xqSel_clearModifiers();
    XQ_CHECK(!XTableView_isSortingEnabled(&tw->m_base));
    /* clickable 不随排序关闭变为 false。 */
    XQ_CHECK(XHeaderView_sectionsClickable(hh));

    XAbstractItemView_setSelectionMode(
        view, XAbstractItemViewSelectionMode_ExtendedSelection);
    XAbstractItemView_setSelectionBehavior(
        view, XAbstractItemViewSelectionBehavior_SelectColumns);
    XItemSelectionModel_clear(XAbstractItemView_selectionModel(view));
    XHeaderView_sectionPressed_signal(hh, 0);
    XQ_CHECK(xqSel_colSelected(&tw->m_base, 0));
    XHeaderView_sectionEntered_signal(hh, 1); /* anchor=false ⇒ 0..1 */
    XQ_CHECK(xqSel_colSelected(&tw->m_base, 0));
    XQ_CHECK(xqSel_colSelected(&tw->m_base, 1));

    XClassDelete((XClass*)tw);
}

XQ_TEST(XTableViewSelectionCommand, fixedAxisUsesFirstVisibleSection)
{
    XTableView* tv = xqSel_make();
    XAbstractItemModel* m;
    XItemSelectionModel* sm;
    int r = -1;
    int c = -1;
    XQ_REQUIRE(tv != NULL);
    m = tv->m_base.m_model;
    XAbstractItemView_setSelectionMode(
        &tv->m_base, XAbstractItemViewSelectionMode_MultiSelection);
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectRows);
    sm = tv->m_base.m_selectionModel;
    XQ_REQUIRE(sm != NULL);

    /* Qt qtableview.cpp:3491：固定轴 = horizontalHeader->logicalIndexAt(0)，
     * **不是**当前列。先让当前格落在 (1,2)，再 selectRow(3) ⇒ 当前索引应为
     * (3, 首可见列 0)。旧实现取 m_currentColumn=2 ⇒ 这里会得 c==2。 */
    XItemSelectionModel_setCurrentIndex(
        sm, 1, 2, XItemSelectionModelSelectionFlag_NoUpdate);
    XItemSelectionModel_clear(sm);
    XTableView_selectRow(tv, 3);
    XQ_CHECK(XItemSelectionModel_currentIndex(sm, &r, &c));
    XQ_EQ_I64(r, 3);
    XQ_EQ_I64(c, 0); /* 首可见列，而非当前列 2 */

    /* 列向对称面（qtableview.cpp:3538）：行固定轴 = verticalHeader
     * ->logicalIndexAt(0)，不是当前行。设当前格 (2,1) 后 selectColumn(2)。 */
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectColumns);
    XItemSelectionModel_setCurrentIndex(
        sm, 2, 1, XItemSelectionModelSelectionFlag_NoUpdate);
    XItemSelectionModel_clear(sm);
    XTableView_selectColumn(tv, 2);
    XQ_CHECK(XItemSelectionModel_currentIndex(sm, &r, &c));
    XQ_EQ_I64(r, 0); /* 首可见行，而非当前行 2 */
    XQ_EQ_I64(c, 2);

    XClassDelete((XClass*)m);
    XClassDelete((XClass*)tv);
}

/**
 * @brief      〔2026-11-27 view-base A 派生面〕XTableView 换选择模型：
 *             外部入参**借用**（视图析构不删）、双表头借用指针跟随最终模型、
 *             模型不符拒收后表头不得指向被拒的模型。
 * @details    对齐依据：`QTableView::setSelectionModel`（qtableview.cpp:
 *             1318-1329，双表头 setSelectionModel + 链基类）与基类
 *             `QAbstractItemView::setSelectionModel`（qabstractitemview.cpp:
 *             790-828：Q_ASSERT 非空、模型不符 qWarning+return、不改所有权）。
 *             本库表头只**借用**指针（XHeaderView_setSelectionModel），故
 *             「谁在何时删」与「表头指向谁」必须同拍：视图自建的旧模型在
 *             换挂时被释放，表头若仍持旧指针就是悬垂（highlightSections
 *             绘制即 UAF）。本用例换挂后立刻断言表头指针，并在视图析构后
 *             继续使用外部模型证明它没被视图删掉；选择命令全程落在借用
 *             模型上（selectRow 真选整行）。
 */
XQ_TEST(XTableViewSelectionCommand, setSelectionModelBorrowsAndSyncsHeaders)
{
    XTableView* tv = xqSel_make();
    XAbstractItemModel* m;
    XAbstractItemModel* other;
    XItemSelectionModel* def;
    XItemSelectionModel* ext;
    XItemSelectionModel* foreign;
    XHeaderView* hh;
    XHeaderView* vh;
    int r = -1;
    int c = -1;
    XQ_REQUIRE(tv != NULL);
    m = tv->m_base.m_model;
    XQ_REQUIRE(m != NULL);
    other = XAbstractItemModel_create();
    XQ_REQUIRE(other != NULL);
    XAbstractItemModel_setDimension(other, 3, 2);
    hh = XTableView_horizontalHeader(tv);
    vh = XTableView_verticalHeader(tv);
    XQ_REQUIRE(hh != NULL && vh != NULL);
    def = XAbstractItemView_selectionModel(&tv->m_base);
    XQ_REQUIRE(def != NULL);
    XQ_CHECK(XHeaderView_selectionModel(hh) == def);
    XQ_CHECK(XHeaderView_selectionModel(vh) == def);

    /* ① 外部（已绑视图模型）选择模型：采纳 + 双表头跟随 + **借用**。 */
    ext = XItemSelectionModel_create();
    XQ_REQUIRE(ext != NULL);
    XItemSelectionModel_setModel(ext, m);
    XItemSelectionModel_setCurrentIndex(
        ext, 2, 1, XItemSelectionModelSelectionFlag_NoUpdate);
    XAbstractItemView_setSelectionModel(&tv->m_base, ext);
    XQ_CHECK(XAbstractItemView_selectionModel(&tv->m_base) == ext);
    XQ_CHECK_MSG(!tv->m_base.m_selModelOwned, "外部入参只借用（视图不删）");
    XQ_CHECK_MSG(XHeaderView_selectionModel(hh) == ext,
                 "换挂后水平表头持新选择模型（qtableview.cpp:1327）");
    XQ_CHECK_MSG(XHeaderView_selectionModel(vh) == ext,
                 "换挂后垂直表头持新选择模型（qtableview.cpp:1326）");
    /* 当前项随新模型同步（Qt :824-826 的 currentChanged 回调承载）。 */
    XQ_CHECK(XAbstractItemView_currentIndex(&tv->m_base, &r, &c));
    XQ_EQ_I64(r, 2);
    XQ_EQ_I64(c, 1);

    /* ② 选择命令落在借用模型上：selectRow 真选整行（选择模型/视图/表头
     *    三者的指针链在换挂后仍一致，不是换了模型就断链）。 */
    XAbstractItemView_setSelectionBehavior(
        &tv->m_base, XAbstractItemViewSelectionBehavior_SelectRows);
    XItemSelectionModel_clear(ext);
    XTableView_selectRow(tv, 1);
    XQ_CHECK_MSG(xqSel_rowSelected(tv, 1),
                 "借用模型上 selectRow 生效（选择命令链未断）");
    XQ_CHECK(XItemSelectionModel_isSelected(ext, 1, 0));

    /* ③ 模型不符拒收（Qt :796-801）：视图与双表头都保持原模型，绝不指向
     *    被拒的入参（表头若跟着换就会画出另一张模型的选中态）。 */
    foreign = XItemSelectionModel_create();
    XQ_REQUIRE(foreign != NULL);
    XItemSelectionModel_setModel(foreign, other);
    XQ_REQUIRE(XItemSelectionModel_select(
        foreign, 0, 0, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XAbstractItemView_setSelectionModel(&tv->m_base, foreign);
    XQ_CHECK_MSG(XAbstractItemView_selectionModel(&tv->m_base) == ext,
                 "模型不符 ⇒ 拒收（视图保持原选择模型）");
    XQ_CHECK_MSG(XHeaderView_selectionModel(hh) == ext,
                 "拒收后水平表头仍持原选择模型（不得跟着错位）");
    XQ_CHECK_MSG(XHeaderView_selectionModel(vh) == ext,
                 "拒收后垂直表头仍持原选择模型");
    XQ_EQ_I64(XItemSelectionModel_selectedCount(foreign), 1); /* 入参未被冲。 */

    /* ④ 视图析构**不删**借用模型（Qt :782-786）：析构后仍可正常读写。
     *    注：双表头是视图子控件，随视图析构（此后不得再解引用 hh/vh）。 */
    XClassDelete((XClass*)tv);
    tv = NULL;
    XQ_CHECK_MSG(XItemSelectionModel_model(ext) == m,
                 "视图析构不解绑借用模型");
    XQ_CHECK(XItemSelectionModel_select(
        ext, 0, 2, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XQ_CHECK_MSG(XItemSelectionModel_isSelected(ext, 0, 2),
                 "视图析构后借用模型仍可用（未被视图删除）");

    XClassDelete((XClass*)ext);     /* 借用模型由调用方释放。 */
    XClassDelete((XClass*)foreign);
    XClassDelete((XClass*)other);
    XClassDelete((XClass*)m);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
