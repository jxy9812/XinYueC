#if XGUI_ON

#include "XTableView.h"

#include "XAlgorithm.h"
#include "XStringUtils.h"
#include "XMemory.h"
#include "XClass.h"
#include "XPainter.h"
#include "XEvent.h"
#include "XWindowEvent.h"       /* [局部刷新 2026-11-22] XPaintEvent_rect
                                 * （PAINT 区域裁剪，对齐 XTreeView 范式）。 */
#include "XHeaderView.h"
#include "XHeaderView_Protected.h" /* [K-73b 2026-11-14] 视口长变化检测
                                    * 入口（syncViewportLength）。 */
#include "XAbstractButton.h"    /* [table-header 2026-11-28] 角按钮子控件
                                 * 基类（XTableCornerButton : XAbstractButton，
                                 * 对标 Qt QTableCornerButton : QAbstractButton，
                                 * qtableview.cpp:551-572）。 */
#include "XAbstractButton_Protected.h" /* registerClass（派生类登记）。 */
#include "XItemDelegate.h"      /* 绘制面走委托（delegate-gate）：paint_base
                                    * 统一条目内容渲染；sizeHint_base 测算。 */
#include "XStyleOption.h"       /* XStyleOptionViewItem / XStyleOptionViewItem_init。 */
#include "XCommonStyle.h"       /* [Qt 对齐 2026-11-18] 单行省略
                                 * （XCommonStyle_elideText，与委托同原语）。 */
#include "XWidget_Protected.h"

#if XWIDGET_ON && XTABLEWIDGET_ON

#define XTV_DEFAULT_COL_WIDTH 80
#define XTV_DEFAULT_ROW_HEIGHT 24

static void VXTableView_deinit(XTableView* self);
static void VXTableView_paintEvent(XWidget* self, XEvent* event);
static bool VXTableView_indexAt(const XAbstractItemView* view, int x, int y,
                                int* outRow, int* outCol);
static bool VXTableView_visualRect(const XAbstractItemView* view, int row,
                                   int col, XRect* out);
static void VXTableView_copy(XTableView* self, const XTableView* other);
static void VXTableView_move(XTableView* self, XTableView* other);
static void VXTableView_resizeEvent(XWidget* self, XEvent* event);
static bool VXTableView_viewportEvent(XAbstractScrollArea* self,
                                      XEvent* event);
static void VXTableView_setModel(XAbstractItemView* view,
                                 XAbstractItemModel* model);
/* [GAP-07] 根索引可见行数 helper（定义在下方；xtv_syncHiddenTables 等
 * 前置函数需要引用，故在此前向声明）。 */
static int xtv_effectiveRows(const XTableView* self);
static int xtv_effectiveCols(const XTableView* self);
static void VXTableView_setRootIndex(XAbstractItemView* view, int row, int col);
static void VXTableView_setSelectionModel(XAbstractItemView* view,
                                          XItemSelectionModel* selectionModel);
/** 〔2026-12-03 Qt 6.8 setModel 对齐〕选择模型 destroyed → 清双表头借用
 *  指针（Qt 表头以 QPointer 存选择模型，qabstractitemview_p.h:333）。 */
static void xtv_selModelDestroyedSlot(XObject* receiver, XVarList* args);
static void VXTableView_sortByColumn(XTableView* self, int column, int order);
static void xtv_headerSortIndicatorChangedSlot(XObject* receiver,
                                               XVarList* args);
static void xtv_headerSectionPressedSlot(XObject* receiver, XVarList* args);
static void xtv_headerSectionEnteredSlot(XObject* receiver, XVarList* args);
/** 〔2026-11-26 views-b〕垂直表头 sectionPressed/sectionEntered →
 *  selectRow（Qt setVerticalHeader 的 verHeaderConnections，
 *  qtableview.cpp:1432-1439：pressed 走公有 slot（anchor=true）、
 *  entered 走 d->selectRow(row,false) 拖选延续）。 */
static void xtv_vHeaderSectionPressedSlot(XObject* receiver, XVarList* args);
static void xtv_vHeaderSectionEnteredSlot(XObject* receiver, XVarList* args);
static void xtv_updateScrollRanges(XTableView* tv);
static void xtv_pushBareViewportLen(XTableView* self);
static uint32_t xtv_color(const XTableView* self, XPaletteColorRole role);
static void xtv_connectHeaderSignals(XTableView* self, XHeaderView* header,
                                     bool horizontal);
static void xtv_autoHeightsInvalidate(XTableView* self);
static void xtv_modelHeightSourceSlot(XObject* receiver, XVarList* args);
/* [TABLESPAN 2026-12-10] 模型四信号 → 合并区间迁移槽（Qt setModel 的
 * modelConnections，qtableview.cpp:1272-1281）与表头手柄双击 →
 * resize*ToContents（horHeaderConnections/verHeaderConnections 里的
 * sectionHandleDoubleClicked 条目，qtableview.cpp:1392-1393 / :1434-1435）。 */
static void xtv_spanRowsInsertedSlot(XObject* receiver, XVarList* args);
static void xtv_spanColumnsInsertedSlot(XObject* receiver, XVarList* args);
static void xtv_spanRowsRemovedSlot(XObject* receiver, XVarList* args);
static void xtv_spanColumnsRemovedSlot(XObject* receiver, XVarList* args);
static void xtv_hHeaderHandleDoubleClickedSlot(XObject* receiver,
                                               XVarList* args);
static void xtv_vHeaderHandleDoubleClickedSlot(XObject* receiver,
                                               XVarList* args);
static bool xtv_isBareTableView(const XTableView* self);
/** [B7 2026-11-18] 行头区/角按钮入口（实现见几何/绘制节）。 */
static int xtv_vHeaderW(const XTableView* self);
static void xtv_updateVHeaderWidth(XTableView* self);
/* [table-header 2026-11-28] 角按钮子控件族：表头带高虚槽（裸视图缺省
 * 实现 + 分派 helper）与几何同步收口（实现见行头区/角按钮节）。 */
static int VXTableView_cornerHeaderHeight(const XTableView* view);
static int xtv_cornerHeaderHeight(const XTableView* self);
static void xtv_paintRowHeader(XTableView* tv, XPainter* painter, int offY);
/** @brief 两色按 t/100 混合（定义在绘制节；表头按压底用，先行声明）。 */
static uint32_t xtv_merged(uint32_t a, uint32_t b, int t);
static void VXTableView_mousePressEvent(XWidget* self, XEvent* event);
static void VXTableView_mouseReleaseEvent(XWidget* self, XEvent* event);
/* [Qt 对齐 2026-11-22] 两个虚槽覆写（Qt QTableView 派生覆写）：
 * doItemsLayout（qtableview.cpp:1307-1313）与 scrollContentsBy
 * （qtableview.cpp:1448-1478，横向滚动值推给内建水平表头 offset）。 */
static void VXTableView_doItemsLayout(XAbstractItemView* view);
static void VXTableView_scrollContentsBy(XAbstractScrollArea* area,
                                         int dx, int dy);
/* 〔2026-11-25 B1①〕currentChanged 覆写（Qt QTableView 同槽覆写，
 * qtableview.cpp:3578-3592；本库另把内建双表头失效，令 highlightSections
 * 高亮随当前项刷新——Qt 侧表头与视图共享同一选择模型并在自绘时读它）。 */
static void VXTableView_currentChanged(XAbstractItemView* view, int curRow,
                                       int curCol, int prevRow, int prevCol);
/* 〔2026-11-25 B2⑤〕updateGeometries 覆写（Qt QTableView::updateGeometries
 * 按段长重算滚动条范围，qtableview.cpp:2276-2340；本库等价收口 =
 * xtv_updateScrollRanges）。 */
static void VXTableView_updateGeometries(XAbstractItemView* view);
/* 〔2026-11-25 C1/C2〕六个几何族虚槽覆写（对标 QTableView 的
 * horizontalOffset/verticalOffset/isIndexHidden/selectedIndexes/
 * setSelection/visualRegionForSelection）。 */
static int VXTableView_horizontalOffset(const XAbstractItemView* view);
static int VXTableView_verticalOffset(const XAbstractItemView* view);
static bool VXTableView_isIndexHidden(const XAbstractItemView* view, int row,
                                      int column);
static int VXTableView_selectedIndexes(const XAbstractItemView* view,
                                       int* outRows, int* outCols,
                                       int maxCount);
static void VXTableView_setSelection(XAbstractItemView* view, int x, int y,
                                     int w, int h, int command);
static bool VXTableView_visualRegionForSelection(
    const XAbstractItemView* view, XRect* out);
#if XSTYLE_ON
/* 〔2026-11-25 G4〕initViewItemOption 覆写（对标 QTableView::initViewItemOption，
 * qtableview.cpp:1489-1493：基类选项 + `option->showDecorationSelected = true`；
 * 消费端 = XCommonStyle 的 PE_PanelItemViewItem，XCommonStyle.c:1333-1352）。 */
static void VXTableView_initViewItemOption(const XAbstractItemView* view,
                                           XStyleOptionViewItem* option);
#endif /* XSTYLE_ON */
#if XWINDOWEVENT_ON
/* [2026-11-24 V7] dropEvent 覆写（QTableView::dropEvent 的 InternalMove
 * 行重排分支；不可移动回落基类 dropMimeData 插入路径）。 */
static void VXTableView_dropEvent(XWidget* self, XEvent* event);
#endif

/** @brief 表头高度（水平表头区在上方）。 */
#define XTV_HEADER_H 20

/** @brief 行头区水平内边距（单侧；宽度 = 行号文本宽 + 2×本值）。 */
#define XTV_VHEADER_HMARGIN 4
/** @brief 行头区最小宽度（空表/一位行号时的下限）。 */
#define XTV_VHEADER_MIN_W 24

/** @brief 按内容调整的单元格左右边距（与绘制 x+4 起笔一致）。 */
#define XTV_CONTENT_HMARGIN 4
/** @brief 按内容调整的单元格上下边距（单行文本简化预留）。 */
#define XTV_CONTENT_VMARGIN 2

/* [Qt 对齐 2026-11-18] 文本内边距单一事实源：本视图 wordWrap 测高的可用宽
 * 与 XItemDelegate 的绘制/测高必须同值（XITEMDELEGATE_TEXT_HMARGIN）。
 * 负数组长度断言是 C99/MSVC 通用式（MSVC 默认 C 模式不认 _Static_assert，
 * 见 AGENTS.md）。两边不一致时报 C2118/C2148，防"画 4px 量 6px"。 */
typedef char xtv_assert_delegateTextMargin[
    (XTV_CONTENT_HMARGIN == XITEMDELEGATE_TEXT_HMARGIN) ? 1 : -1];

/** @brief 按内容调整时最多咨询多少行/列（对齐 Qt
 *         QHeaderView::resizeContentsPrecision 的缺省 1000；
 *         qtableview.cpp:2505/2519 取该值截断测算循环）。 */
#define XTV_RESIZE_CONTENTS_PRECISION 1000

/* role 渲染消费常量（对标 QStyledItemDelegate::paint 的条目布局子集，
 * 勾选框/装饰与文本的间距，像素）。 */
#define XTV_ROLE_CHECK_BOX 12
#define XTV_ROLE_CONTENT_GAP 4

/* ==================== 内部辅助（隐藏状态表；参照 XTreeView 模式） ==================== */

/** @brief 行/列隐藏布尔平行表按需扩容（仅增长，新增项默认 false）。
 * @param table 目标数组地址。
 * @param count 目标数组当前长度地址。
 * @param need 需要覆盖的下标数（<0 视为 0）。
 * @return 扩容成功（或已覆盖）返回 true；分配失败返回 false 且原表不变。
 * @note 只增长不收缩：模型缩小时保留原状态，模型恢复后隐藏态不丢失
 *       （对标 Qt 分段状态与模型尺寸解耦）；deinit/copy/move 全路径
 *       另行接管数组生命周期。 */
static bool xtv_ensureBoolTable(bool** table, int* count, int need)
{
    bool* grown;
    if (!table || !count) return false;
    if (need < 0) need = 0;
    if (need <= *count) return true;
    grown = (bool*)XRealloc_System(*table, sizeof(bool) * (size_t)need);
    if (!grown) return false;
    XMemset(grown + *count, 0, sizeof(bool) * (size_t)(need - *count));
    *table = grown;
    *count = need;
    return true;
}

/** @brief 行/列隐藏状态表与模型行/列数同步（行/列数变化生效入口）。
 * @param self 目标视图。
 * @note 在绘制与命中反查入口调用，保证状态表覆盖当前模型行/列数；
 *       表按需增长、不随模型缩小回收（状态保留语义见
 *       xtv_ensureBoolTable）。
 * @note [TABLESPAN 2026-12-10] 单一事实源收口：自管旗标可以早于表头段
 *       出生（裸配置先隐藏、后挂模型扩段）⇒ 同步时把存量旗标补推
 *       setSectionHidden，令表头段隐藏态与视图读取入口一致。Qt 中
 *       isRowHidden = verticalHeader->isSectionHidden（qtableview.cpp:
 *       2669-2672），表头即事实源；本库自管表是入口存储，补推后两处
 *       同步收敛（setSectionHidden 幂等：状态相同不发射）。 */
static void xtv_syncHiddenTables(XTableView* self)
{
    XAbstractItemModel* model;
    int rows;
    int cols;
    if (!self) return;
    model = self->m_base.m_model;
    rows = model ? xtv_effectiveRows(self) : 0;
    cols = model ? xtv_effectiveCols(self) : 0;
    (void)xtv_ensureBoolTable(&self->m_rowHidden, &self->m_rowHiddenCount, rows);
    (void)xtv_ensureBoolTable(&self->m_colHidden, &self->m_colHiddenCount, cols);
    if (self->m_verticalHeader) {
        int vhCount = XHeaderView_count(self->m_verticalHeader);
        int r;
        for (r = 0; r < self->m_rowHiddenCount && r < vhCount; ++r) {
            if (self->m_rowHidden[r] !=
                XHeaderView_isSectionHidden(self->m_verticalHeader, r))
                XHeaderView_setSectionHidden(self->m_verticalHeader, r,
                                             self->m_rowHidden[r]);
        }
    }
    if (self->m_horizontalHeader) {
        int hhCount = XHeaderView_count(self->m_horizontalHeader);
        int c;
        for (c = 0; c < self->m_colHiddenCount && c < hhCount; ++c) {
            if (self->m_colHidden[c] !=
                XHeaderView_isSectionHidden(self->m_horizontalHeader, c))
                XHeaderView_setSectionHidden(self->m_horizontalHeader, c,
                                             self->m_colHidden[c]);
        }
    }
}

/* ==================== [GAP-07 2026-11-23] 根索引可见行数收口 ==================== */
/* 对齐 Qt QTableView：设根后视图只显示该根的子树，行/列上限取
 * `model->rowCount(root)` / `model->columnCount(root)`（qtableview.cpp:
 * 1529/1753/2422、qheaderview_p.h:205-209）。本库模型为**平面存储**
 * （子节点 m_row 直接定位平面 m_cells，m_col 恒 0，见 XAbstractItemModel
 * 的 m_nodes 注释）——故设根的真实效果是「可见行数 = 该根子节点数」，
 * 与 XComboBox xcombo_modelRootRowCount 同款口径。取数行号不变（平面模型
 * 固有限制，登记为有界差异；见台账 GAP-07）。 */

/** @brief 按当前根解析可见行数（对标 model->rowCount(root)）。
 * @details 全量根 ⇒ model->m_rows；有效根 ⇒ 该树节点的子节点数
 *          （XAbstractItemModel_rowCountAt）；根节点未登记（坐标指向
 *          叶子）⇒ 0 行；坐标越界（无效根）⇒ 回落全量。 */
static int xtv_effectiveRows(const XTableView* self)
{
    const XAbstractItemModel* model;
    int row;
    int col;
    XModelIndex rootIdx;
    if (!self) return 0;
    model = self->m_base.m_model;
    if (!model) return 0;
    XAbstractItemView_rootIndex((const XAbstractItemView*)self, &row, &col);
    if (row < 0 || col < 0 || (row == 0 && col == 0))
        return model->m_rows;                    /* 全量根。 */
    rootIdx = XAbstractItemModel_indexTree(model, row, col, NULL);
    if (XModelIndex_isValid(&rootIdx))
        return XAbstractItemModel_rowCountAt(model, &rootIdx);  /* 子树行数。 */
    if (XAbstractItemModel_index(model, row, col, NULL, NULL))
        return 0;                                 /* 有效叶子根：无子行。 */
    return model->m_rows;                         /* 越界 = 无效根 = 全量。 */
}

/** @brief 可见列数（对标 model->columnCount(root)）。
 * @details 本库树节点 m_col 恒 0、列是模型全局维度（子节点不另设列），
 *          故无论是否设根都取 model->m_cols（与 QHeaderView 列头 count
 *          在树根下仍是模型列宽一致）。 */
static int xtv_effectiveCols(const XTableView* self)
{
    const XAbstractItemModel* model = self ? self->m_base.m_model : NULL;
    return model ? model->m_cols : 0;
}

/** @brief 读取隐藏状态（越界或未建表按未隐藏处理）。 */
static bool xtv_hiddenRaw(const bool* table, int count, int index)
{
    if (!table || index < 0 || index >= count) return false;
    return table[index];
}

/** @brief 逐行行高表按需扩容（仅增长，新增项默认 -1=未覆写）。
 * @param self 目标视图。
 * @param need 需要覆盖的行号数（即逻辑长度下限）。
 * @return 扩容成功（或容量已覆盖）返回 true；分配失败返回 false 且原表不变。
 * @note  与列宽表（`m_colWidths` / `m_colCapacity`）同款**倍增容量模型**：
 *        容量决定是否 realloc，逻辑长度（`m_rowHeightCount`）只决定
 *        需要清零到哪一行。此前直接用逻辑长度比较并恰好扩到 need，
 *        导致每加一行就 realloc 一次，容量字段形同虚设。
 *        缩容不回收（隐藏/覆写状态与模型尺寸解耦，对齐 Qt 分段行为）。
 * @note  [Qt 对齐 2026-11-18] 未覆写哨兵自 0 改 **-1**（0xFF 字节填充：
 *        int16_t 全 1 位模式即 -1）：0 现在是合法覆写值（真 0 高行，
 *        Qt setRowHeight 只拒负值，qtableview.cpp:2600-2604）。 */
static bool xtv_ensureRowHeights(XTableView* self, int need)
{
    int16_t* grown;
    int cap;
    if (!self) return false;
    if (need < 0) need = 0;
    /* [2026-11-25 H2] 不再钳到 0x7FFF：计数已是 int，行高表按需增长到
     * 实际行数（旧钳制会让 setRowHeight/hdr sectionResized 按未钳制下标
     * 越界写堆）。行高**值**仍用 int16_t 存储（像素高 >32767 无现实场景）。 */
    if (need <= self->m_rowHeightCount) return true;
    if (need > self->m_rowHeightCapacity) {
        /* 倍增（起点 8，与列宽表同风格）。**不得把容量钳在 0x7FFF**：
         * 计数是 int，4 万行等大表合法（ASan 实锅：钳制后 cap=32767 而
         * count=need=40000 ⇒ 门 `logical < count` 通过 ⇒ 越界写堆）。
         * 仅保留 INT_MAX 级别的溢出护栏。 */
        cap = self->m_rowHeightCapacity > 0 ? self->m_rowHeightCapacity : 8;
        while (cap < need) {
            if (cap > 0x3FFFFFFF) { cap = need; break; }
            cap *= 2;
        }
        if (cap < need) cap = need;
        grown = (int16_t*)XRealloc_System(
            self->m_rowHeights, sizeof(int16_t) * (size_t)cap);
        if (!grown) return false;
        /* 新容量区填 -1：未覆写槽必须可判定（0 已是真覆写值）。 */
        XMemset(grown + self->m_rowHeightCapacity, 0xFF,
                sizeof(int16_t) *
                    (size_t)(cap - self->m_rowHeightCapacity));
        self->m_rowHeights = grown;
        self->m_rowHeightCapacity = cap;
    }
    /* fail-closed：容量仍不足则不得抬高计数（否则后续写越界）。 */
    if (need > self->m_rowHeightCapacity) return false;
    self->m_rowHeightCount = need;
    return true;
}

/** @brief 缺省行高（不按 row 分派；绘制/滚动范围快路径）。 */
static int xtv_defaultRowHeight(const XTableView* self)
{
    if (!self) return XTV_DEFAULT_ROW_HEIGHT;
    return self->m_rowHeight > 0 ? self->m_rowHeight : XTV_DEFAULT_ROW_HEIGHT;
}

/** @brief 读取「已存储」行高（逐行覆写优先、否则缺省；**不触发自动测高**）。
 *  @details 供列宽测算这类只想拿当前几何、不应产生测高副作用的路径使用：
 *           若这里改走 XTableView_rowHeight，wordWrap 自动测高会在列宽
 *           测算内部逐行问一次委托 SizeHint，既有「每行一次 sizeHint」
 *           的调用计数契约会被打破（XItemDelegatePaintAlignTest 实证
 *           3→9 次）。
 *           -1 仍是未覆写哨兵；隐藏行按 0（与 rowHeight 同口径）。 */
static int xtv_storedRowHeight(const XTableView* self, int row)
{
    if (!self) return XTV_DEFAULT_ROW_HEIGHT;
    if (row >= 0 && XTableView_isRowHidden(self, row)) return 0;
    if (row >= 0 && row < self->m_rowHeightCount && self->m_rowHeights &&
        self->m_rowHeights[row] >= 0)
        return self->m_rowHeights[row];
    return xtv_defaultRowHeight(self);
}

/* ==================== 内部辅助（合并区间表） ==================== */

/** @brief 合并区间表按需扩容（倍增；原表内容保留）。
 * @param self 目标视图。
 * @param need 需要容纳的区间数。
 * @return 扩容成功（或已覆盖）返回 true；分配失败返回 false 且原表不变。 */
static bool xtv_ensureSpanTable(XTableView* self, int need)
{
    XTableViewSpan* grown;
    int cap;
    if (need <= self->m_spanCapacity) return true;
    cap = self->m_spanCapacity > 0 ? self->m_spanCapacity : 4;
    while (cap < need) cap *= 2;
    grown = (XTableViewSpan*)XRealloc_System(
        self->m_spans, sizeof(XTableViewSpan) * (size_t)cap);
    if (!grown) return false;
    self->m_spans = grown;
    self->m_spanCapacity = cap;
    return true;
}

/** @brief 查找包含 (row,column) 的合并区间（原点或被覆盖格均算）。
 * @return 命中区间只读指针；未合并返回 NULL。 */
static const XTableViewSpan* xtv_spanFind(const XTableView* self, int row,
                                          int column)
{
    int i;
    for (i = 0; i < self->m_spanCount; ++i) {
        const XTableViewSpan* s = &self->m_spans[i];
        if (row >= s->row && row < s->row + s->rowSpan &&
            column >= s->column && column < s->column + s->columnSpan)
            return s;
    }
    return NULL;
}

/* ==================== wordWrap 自动测高（[Qt 对齐 2026-11-18]） ====================
 * [语义] Qt 的行高测算走 QTableView::sizeHintForRow → heightHintForIndex
 * （qtableview.cpp:2420-2441 / 1092-1124）：wrap 时把 option.rect 的宽置为
 * **列宽**（showGrid 时再 −1）后问委托 sizeHint；委托（QStyledItemDelegate
 * → QCommonStylePrivate::viewItemSize，qcommonstyle.cpp:973-1043）用
 * QTextLayout 按该宽换行并返回 ceil 后的高度。本框架缺省委托的
 * SizeHint 仍返回 0×0「无意见」哨兵，故换行高由
 * XItemDelegate_textHeight（同一 XTextLayout 引擎、同一 wrap 模式）测出，
 * 再把自定义委托的 SizeHint 高度取最大——与既有 resizeRowToContents 的
 * 「委托 hint 参与、0 不干预」口径一致。
 * [缓存] 逐行缓存（m_autoHeights/m_autoStamps），生成号 = epoch（几何/
 * 隐藏/模型数据变化时自增）+ 视图字体签名（字号/家族/点大小/字重）。
 * 命中即返回 ⇒ 绘制每帧只测**新行**，不重复测全表（任务书性能条款）。
 * [为什么并入 rowHeight] Qt 的 auto-resize 由 verticalHeader 的
 * ResizeToContents/Stretch 模式驱动（QHeaderViewPrivate::resizeSections）；
 * 本裸视图的垂直表头是隐藏的段尺寸载体（缺省 Interactive），没有那条
 * 驱动链。任务书验收要求 setWordWrap 置位后行高按内容重算、关闭后回落
 * 单行，故把「未覆写行的自动测高」并入行高查询本体；Qt 侧对应的机制是
 * sizeHintForRow/resizeRowsToContents（本类同名入口与自动口径同一函数）。 */

/** @brief 自动测高缓存的生成号（epoch + 视图字体签名 + 委托签名；非 0）。
 *  @details 字体签名直读 XWidget::m_font 的标量/家族指针（不做深拷贝，
 *           避免每次 rowHeight 查询都复制字体字符串）；setFont 换字号/
 *           家族/字重都会改变生成号 ⇒ 缓存自动失效。
 *           委托签名覆盖 itemDelegate/默认委托/行级/列级委托表（视图的
 *           setItemDelegate* 无信号，只能靠签名发现变化；表内容通常为空，
 *           开销 O(1)，超过 64 项只按长度参与——超长行/列级委托表在
 *           本框架既有用法中不存在，登记为已知边界）。 */
static uint32_t xtv_delegateSignature(const XTableView* self)
{
    const XAbstractItemView* view;
    uint32_t s = 2166136261u;
    size_t i;
    size_t n;
    if (!self) return 0x85EBCA6Bu;
    view = &self->m_base;
    s = (s ^ (uint32_t)(uintptr_t)view->m_itemDelegate) * 16777619u;
    s = (s ^ (uint32_t)(uintptr_t)view->m_defaultDelegate) * 16777619u;
    n = XVector_size_base((const XContainer*)&view->m_columnDelegates);
    s = (s ^ (uint32_t)n) * 16777619u;
    for (i = 0; i < n && i < 64; ++i) {
        void* const* slot = (void* const*)XVector_at_base(
            (const XVector*)&view->m_columnDelegates, (int64_t)i);
        s = (s ^ (uint32_t)(uintptr_t)(slot ? *slot : NULL)) * 16777619u;
    }
    n = XVector_size_base((const XContainer*)&view->m_rowDelegates);
    s = (s ^ (uint32_t)n) * 16777619u;
    for (i = 0; i < n && i < 64; ++i) {
        void* const* slot = (void* const*)XVector_at_base(
            (const XVector*)&view->m_rowDelegates, (int64_t)i);
        s = (s ^ (uint32_t)(uintptr_t)(slot ? *slot : NULL)) * 16777619u;
    }
    return s ? s : 0x85EBCA6Bu;
}

static uint32_t xtv_autoHeightGen(const XTableView* self)
{
    const XFont* f;
    uint32_t g;
    if (!self) return 0x9E3779B9u;
    f = &((const XWidget*)self)->m_font;
    g = self->m_autoHeightEpoch + 1u;
    g = (g ^ (uint32_t)(unsigned)f->m_pixelSize) * 16777619u;
    g = (g ^ (uint32_t)(uintptr_t)f->m_family) * 16777619u;
    g = (g ^ (uint32_t)(int)(f->m_pointSizeF * 100.0)) * 16777619u;
    g = (g ^ (uint32_t)f->m_weight) * 16777619u;
    g ^= xtv_delegateSignature(self);
    return g ? g : 0x9E3779B9u;
}

/** @brief 置脏全部自动测高缓存（O(1)：只推进代数，行条目懒重算）。
 *  @details 调用点：列宽/隐藏状态/wordWrap/模型换挂或数据变化 —— 任何
 *           改变「可用宽」或「文本内容」的输入都要经过这里，否则缓存
 *           会把旧高度继续当有效值（任务书「行高随之重算」条款）。 */
static void xtv_autoHeightsInvalidate(XTableView* self)
{
    if (!self) return;
    ++self->m_autoHeightEpoch;
}

/** @brief 自动测高缓存按行扩容（倍增；新增槽位高度 0、生成号 0=无效）。 */
static bool xtv_autoHeightsEnsure(XTableView* self, int need)
{
    int cap;
    int oldCap;
    if (!self) return false;
    if (need < 0) need = 0;
    /* 行高/校验表用 int16_t 计数（与 m_rowHeightCount 同量级）：超过
     * 32767 行不建缓存，自动测高退化为缺省行高（不溢出/不误截断）。 */
    if (need > 0x7FFF) return false;
    if (need <= self->m_autoHeightCapacity) {
        if (need > self->m_autoHeightCount)
            self->m_autoHeightCount = (int16_t)need;
        return true;
    }
    oldCap = self->m_autoHeightCapacity;
    cap = oldCap > 0 ? oldCap : 16;
    while (cap < need) cap *= 2;
    if (cap > 0x7FFF) cap = 0x7FFF;
    {
        int16_t* heights = (int16_t*)XRealloc_System(
            self->m_autoHeights, sizeof(int16_t) * (size_t)cap);
        uint32_t* stamps;
        if (!heights) return false;
        self->m_autoHeights = heights;
        stamps = (uint32_t*)XRealloc_System(
            self->m_autoStamps, sizeof(uint32_t) * (size_t)cap);
        if (!stamps) return false; /* 两表容量必须同步推进，下次整体重试。 */
        self->m_autoStamps = stamps;
    }
    XMemset(self->m_autoHeights + oldCap, 0,
            sizeof(int16_t) * (size_t)(cap - oldCap));
    XMemset(self->m_autoStamps + oldCap, 0,
            sizeof(uint32_t) * (size_t)(cap - oldCap));
    self->m_autoHeightCapacity = (int16_t)cap;
    self->m_autoHeightCount = (int16_t)need;
    return true;
}

/** @brief 合并区间原点的可见列宽合计（非合并格返回该列宽）。
 *  @details 对齐 Qt heightHintForIndex 对 span 的处理
 *           （qtableview.cpp:1110-1115：origin 的 option.rect 宽取
 *           visualSpanRect 宽）——长文本在合并格里按整段宽换行，行高
 *           不会按单列宽虚高。 */
static int xtv_visibleSpanWidth(const XTableView* self, int row, int col,
                                const XTableViewSpan* span, int cols)
{
    int w = 0;
    int i;
    if (!span) return XTableView_columnWidth(self, col);
    (void)row;
    for (i = span->column; i < span->column + span->columnSpan && i < cols;
         ++i) {
        if (i < 0) continue;
        if (xtv_hiddenRaw(self->m_colHidden, self->m_colHiddenCount, i))
            continue;
        w += XTableView_columnWidth(self, i);
    }
    return w;
}

/** @brief 测算一行的内容高（逐格取最大；不含缺省行高下限）。
 *
 *        逐可见列对三件事取**最大**（互不叠加）：① 单行文本高（含
 *        勾选框/装饰的最小高）；② wordWrap 时按列宽经
 *        XItemDelegate_textHeight（XTextLayout）算出的多行文本总高 +
 *        2×XTV_CONTENT_VMARGIN；③ 生效委托 SizeHint 的高度（0=无意见）。
 *        隐藏列跳过、合并被覆盖格跳过、列数按
 *        XTV_RESIZE_CONTENTS_PRECISION 截断（Qt resizeContentsPrecision）。
 *
 * @param self 目标视图（非 NULL 且模型已挂）。
 * @param row  行号（调用方保证在模型范围内）。
 * @return 内容高（像素；单行为字体 ascent+descent，多行文本含上下边距）。
 */
static int xtv_measureRowContentHeight(XTableView* self, int row)
{
    XAbstractItemView* view = &self->m_base;
    XAbstractItemModel* model = view->m_model;
    XFont viewFont;
    int cols;
    int c;
    int processed = 0;
    int rowContent;
    /* 换行测高只服务**裸 XTableView** 自绘：派生宿主（XTableWidget）
     * 的 paintEvent 用自有统一行高且不消费 WrapText，按换行测高会让
     * resizeRowToContents 产出的行高与宿主绘制不一致（登记为跨类映射，
     * 见本文件 xtv_isBareTableView）。 */
    bool wrap = self->m_wordWrap != 0 && xtv_isBareTableView(self);
    if (!model || row < 0 || row >= xtv_effectiveRows(self)) return 0;
    cols = xtv_effectiveCols(self);
    viewFont = XWidget_font((const XWidget*)self);
    rowContent = 0;
    for (c = 0; c < cols && processed < XTV_RESIZE_CONTENTS_PRECISION; ++c) {
        const XTableViewSpan* span;
        const XFont* cellFont;
        const char* text;
        int cellW;
        int lineH;
        int single;
        int cellH;
        int checkState;
        const void* deco;
        int decoW;
        int availW;
        XItemDelegate* d;
        XStyleOptionViewItem opt;
        XSize sh;
        if (XTableView_isColumnHidden(self, c)) continue;
        span = xtv_spanFind(self, row, c);
        if (span && (span->row != row || span->column != c))
            continue; /* 被覆盖格不独立换行：高度归合并原点。 */
        ++processed;
        cellW = xtv_visibleSpanWidth(self, row, c, span, cols);
        /* 〔SP-03〕可见行 → 根下子索引后取角色文本。 */
        text = XAbstractItemView_itemText(view, row, c,
                                          XItemDataRole_DisplayRole);
        cellFont = XAbstractItemView_itemFont(view, row, c);
        checkState = XAbstractItemView_itemCheckState(view, row, c);
        deco = XAbstractItemView_itemDecoration(view, row, c);
        XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
        opt.m_base.m_rect = (XRect){ 0, 0, cellW,
                                     xtv_defaultRowHeight(self) };
        opt.m_base.m_text = text;
        opt.m_font = cellFont ? cellFont : &viewFont;
        opt.m_displayAlignment =
            (uint32_t)XAbstractItemView_itemTextAlignment(view, row, c);
        opt.m_textElideMode =
            (uint8_t)XAbstractItemView_textElideMode(view);
        if (wrap) opt.m_features |= XStyleOptionViewItemFeature_WrapText;
        lineH = XPainter_textAscent(opt.m_font) + XPainter_textDescent(opt.m_font);
        /* 单行贡献：文本一行 + 勾选框/装饰的最小高度。行高口径与
         * XTextLayout 同源（ascent+descent；XTextLayout.h 的 m_height
         * 说明）。不能用 XPainter_textHeight：该值含行距，本机缺省字体
         * 23 而布局行高 24 ⇒ 单行布局总高会被误判成两行。 */
        single = lineH;
        if (checkState >= 0 && XTV_ROLE_CHECK_BOX > single)
            single = XTV_ROLE_CHECK_BOX;
        decoW = 0;
        if (deco) {
            int dh;
            decoW = XImage_width((const XImage*)deco);
            dh = XImage_height((const XImage*)deco);
            if (dh > single) single = dh;
        }
        /* 文本可用宽：与缺省 Paint 的绘制口径同构（XItemDelegate_drawText
         * 的 availW 公式）——[L4717 2026-12-01] 换行路径左右各扣
         * PM_FocusFrameHMargin+1（Qt textMargin 算式，qitemdelegate.cpp:
         * 619-620；X 度量缺省 dpiScaled(2)，XCommonStyle.c:4520-4521，
         * +1 先例 :4609 ⇒ 每侧 3px），与绘制换行分支同源同参；
         * 单行口径 XTV_CONTENT_HMARGIN 不变（常量未改，编译期断言锁
         * == XITEMDELEGATE_TEXT_HMARGIN）。勾选框/装饰占位再扣
         * （XTV_ROLE_*_GAP）。绘制可用宽与测宽必须同源，否则长文本
         * 多排一行会溢出测好的行高（绘制归缺省 Paint 后，本测宽仍是
         * 换行行高的事实源）。 */
        {
            XStyle* st = XStyle_defaultStyle();
            int pm = st ? XStyle_pixelMetric_base(
                             st, XStylePM_FocusFrameHMargin, NULL)
                        : 0;
            availW = cellW - 2 * ((pm > 0 ? pm : 2) + 1);
        }
        if (checkState >= 0) availW -= XTV_ROLE_CHECK_BOX + XTV_ROLE_CONTENT_GAP;
        if (deco && decoW > 0 && decoW < cellW)
            availW -= decoW + XTV_ROLE_CONTENT_GAP;
        if (availW < 1) availW = 1;
        /* 逐格取**最大**（不是相加）：单行贡献、换行文本贡献、委托
         * SizeHint 三者互不叠加——委托/装饰已比单行高时，多出的只有
         * 换行文本相对单行的那部分，且最终仍取两者较大者。
         * 单行文本不额外加 VMARGIN（保持缺省 24px 基线）；只有真的
         * 换行（布局总高 > 单行行高）才补上下呼吸位 2×VMARGIN。 */
        cellH = single;
        if (wrap && text && text[0]) {
            int wrapped = XItemDelegate_textHeight(&opt, availW, opt.m_font);
            if (wrapped > lineH) {
                int wrappedH = wrapped + 2 * XTV_CONTENT_VMARGIN;
                if (wrappedH > cellH) cellH = wrappedH;
            }
        }
        d = XAbstractItemView_resolveDelegate(view, row, c);
        if (d) {
            opt.m_base.m_rect.height = cellH > 0 ? cellH : single;
            sh = XItemDelegate_sizeHint_base(d, &opt, view, row, c);
            if (sh.height > cellH) cellH = sh.height;
        }
        if (cellH > rowContent) rowContent = cellH;
    }
    XClassDeinit((XClass*)&viewFont);
    return rowContent;
}

/** @brief 判定对象是否为**裸 XTableView**实例（非派生宿主）。
 *  @details 自动测高只服务本类自绘（xc 绘制/命中/滚动全部走
 *           XTableView_rowHeight）。当前唯一派生宿主 XTableWidget 的
 *           paintEvent 用自有统一行高（XTableWidget.c 的 xtw_rowHeight，
 *           且其条目内容自绘不消费 WrapText）——若基类 rowHeight 对
 *           派生实例返回换行高，visualRect/indexAt 会与宿主绘制两套
 *           几何口径（点击命中错行）。虚表指针是类型判定的事实源
 *           （XClassSetVtable 在 init 时置本类 class_init 的返回值）。 */
static bool xtv_isBareTableView(const XTableView* self)
{
    if (!self) return false;
    return XClassGetVtable((XClass*)self) == XTableView_class_init();
}

/* ==================== XTableCornerButton（左上角按钮子控件） ====================
 * [table-header 2026-11-28] 对标 Qt 6.8.3 qtableview.cpp:551-573 的**文件
 * 私有类** QTableCornerButton : QAbstractButton——X 侧同构：类定义与实现
 * 同在本文件，公共面只经 XWidget 与 XAbstractButton 基类指针可达
 * （XTableView_cornerButtonWidget）。职责（Qt 原文口径）：
 * - paintEvent：构造 QStyleOptionHeader（initFrom(本按钮) + Enabled/
 *   Active/Sunken 状态位 + position=OnlyOneSection、无文本）交 CE_Header
 *   一趟绘制（qtableview.cpp:556-571）；样式表规则以**本按钮**为匹配
 *   对象（元素名 = 虚表类名 XTableCornerButton；:disabled/:pressed 等
 *   状态伪类可用）——这是「可被 QSS 作用」的事实源；
 * - clicked → 视图 selectAll 的接线在视图构造时完成
 *   （qtableview.cpp:594-598）；
 * - 焦点策略 NoFocus（qtableview.cpp:595）。
 * 按下/释放/clicked 的状态机全部继承 XAbstractButton 基类（m_down 是
 * 按压态唯一事实源——视图结构体里的旧 m_cornerDown 镜像位随之废弃）。 */

/** @brief 左上角按钮子控件（类私有；字段仅本文件访问）。 */
typedef struct XTableCornerButton
{
    XAbstractButton m_base; /**< 基类成员；必须是第一个。 */
    XTableView* m_view;     /**< 所属视图（借用；构造时接线 clicked→selectAll
                             *   用，不转移所有权；Qt 同为私有 backref）。 */
} XTableCornerButton;

XCLASS_DEFINE_BEGING(XTableCornerButton)
XCLASS_DEFINE_EXTEND_END(XTableCornerButton, XAbstractButton)

static void VXTableCornerButton_paintEvent(XWidget* self, XEvent* event);
static void VXTableCornerButton_paintEvent(XWidget* self, XEvent* event);
static void xtv_cornerClickedSlot(XObject* receiver, XVarList* args);

XVtable* XTableCornerButton_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XTableCornerButton)
    XVTABLE_INHERIT_XCLASS(XAbstractButton);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent,
                             VXTableCornerButton_paintEvent);
    /* 登记派生虚表（XAbstractButton_isInstance 的实例识别体系）。 */
    XAbstractButton_registerClass(XVTABLE_DEFAULT);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化角按钮子控件（栈/嵌入用；堆创建走 _create_ex）。 */
static void XTableCornerButton_init(XTableCornerButton* self, XWidget* parent,
                                    XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XAbstractButton_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XTableCornerButton);
    /* Qt QTableViewPrivate::init：focusPolicy = NoFocus（qtableview.cpp:595）。 */
    XWidget_setFocusPolicy((XWidget*)self, XWidgetFocusPolicy_NoFocus);
}

/** @brief 堆上创建角按钮子控件（归 parent 的 XObject 子树所有）。 */
static XTableCornerButton* XTableCornerButton_create_ex(XMemoryType memory,
                                                        XWidget* parent,
                                                        XWidgetFlags flags)
{
    XTableCornerButton* self =
        (XTableCornerButton*)XMemory_malloc(sizeof(XTableCornerButton),
                                            memory);
    if (!self) return NULL;
    XMemset(self, 0, sizeof(XTableCornerButton));
    XTableCornerButton_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/** @brief 角按钮 paintEvent（Qt QTableCornerButton::paintEvent 同款）。
 *  @details 绘制管线与 XHeaderView_paintEvent 同款（paintImage + PAINT
 *           裁剪 + paintOffset 平移）；内容按**控件本地坐标**全幅绘制。
 *           样式引擎开启时走 CE_Header（选项=initFrom(本按钮)，widget
 *           实参=本按钮 ⇒ 样式表规则按按钮匹配，可被 QSS 作用）；无
 *           样式引擎时退化为表头段等价最低限度自绘（Button 底 + 右/底
 *           分隔线，与视图旧自绘同观感）。 */
static void VXTableCornerButton_paintEvent(XWidget* self, XEvent* event)
{
    XTableCornerButton* btn = (XTableCornerButton*)self;
    XImage* image;
    XPoint offset;
    XPainter painter;
    XRect rect;
    XRect clip;
    if (!btn || !event || XEvent_type(event) != XEVENT_TYPE_PAINT) return;
    image = XWidget_paintImage(self);
    if (!image) return;
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, image)) {
        XPainter_deinit(&painter);
        return;
    }
    offset = XWidget_paintOffset(self);
    if (offset.x != 0 || offset.y != 0)
        XPainter_translate(&painter, (float)offset.x, (float)offset.y);
    clip = XPaintEvent_rect((const XPaintEvent*)event);
    XPainter_setClipRect(&painter, &clip, XPainterClipOperation_ReplaceClip);
    /* 内容矩形 = 本按钮全幅（控件本地坐标；Qt 的 rect() 等价）。 */
    XRect_init(&rect, 0, 0, XWidget_width(self), XWidget_height(self));
#if XSTYLE_ON
    {
        XStyle* style = XWidget_style(self);
        if (style) {
            /* Qt qtableview.cpp:556-571：opt.initFrom(this) + Enabled/
             * Active/Sunken；position=OnlyOneSection、无文本。widget 实参
             * 传**本按钮** ⇒ 样式表规则按按钮类名匹配（「可被 QSS 作用」
             * 的消费点）。 */
            XStyleOptionHeader opt;
            XStyleOptionHeader_init(&opt, XStyleCE_Header);
            opt.m_base.m_rect = rect;
            opt.m_base.m_state = XStyleState_None;
            if (XWidget_isEnabled(self))
                opt.m_base.m_state |= XStyleState_Enabled;
            if (XWidget_isActiveWindow(self))
                opt.m_base.m_state |= XStyleState_Active;
            if (XAbstractButton_isDown((XAbstractButton*)btn))
                opt.m_base.m_state |= XStyleState_Sunken;
#if XPALETTE_ON
            opt.m_base.m_palette = XWidget_palette(self);
#endif
            opt.m_position =
                XStyleOptionHeaderSectionPosition_OnlyOneSection;
            XStyle_drawControl_base(style, XStyleCE_Header, &opt.m_base,
                                    &painter, self);
            XPainter_end(&painter);
            XPainter_deinit(&painter);
            return;
        }
    }
#endif /* XSTYLE_ON */
    /* 无样式引擎：表头段的等价最低限度自绘（Button 底 + 右/底分隔线）。 */
    {
        uint32_t buttonColor = 0xFFD0D0D0u; /* 无调色板时的 Button 等价底。 */
#if XPALETTE_ON
        if (XWidget_isEnabled(self))
            buttonColor = 0xFFE0E0E0u;
        else
            buttonColor = 0xFFC8C8C8u;
#endif
        XPainter_fillRect(&painter, &rect, buttonColor);
        XPainter_setPen(&painter, 0xFF808080u);
        XPainter_drawLine(&painter, rect.x + rect.width - 1, rect.y,
                          rect.x + rect.width - 1,
                          rect.y + rect.height - 1);
        XPainter_drawLine(&painter, rect.x, rect.y + rect.height - 1,
                          rect.x + rect.width - 1,
                          rect.y + rect.height - 1);
    }
    XPainter_end(&painter);
    XPainter_deinit(&painter);
}

/* ==================== 行头区/角按钮（[B7 2026-11-18]） ====================
 * 几何事实源只有一个：xtv_vHeaderW。列视口起点（columnViewportPosition/
 * columnAt）、滚动范围、绘制行号列、视觉矩形与编辑器矩形全部经它读取
 * （Qt 同构：列视口 = verticalHeader 宽 + 段位置，qtableview.cpp:2621-2625
 * 的 sectionViewportPosition 已含表头子控件占位）。 */

/** @brief 行头区当前占宽（隐藏返回 0）。
 *  @details 对标 Qt：`verticalHeader()->setVisible(false)` 是**整列不占宽**
 *           （updateGeometries 对隐藏表头把 viewportMargins 左边距设 0，
 *           qtableview.cpp:2279-2293）。 */
static int xtv_vHeaderW(const XTableView* self)
{
    return (self && self->m_vHeaderVisible) ? (int)self->m_vHeaderWidth : 0;
}

/** @brief 自动测算行头宽：最大行号（1 基）文本宽 + 左右内边距，下限 24。 */
static void xtv_updateVHeaderWidth(XTableView* self)
{
    XAbstractItemModel* model;
    XFont font;
    char buf[24];
    int rows;
    int tw;
    if (!self || !self->m_vHeaderAutoW) return;
    model = self->m_base.m_model;
    rows = model ? xtv_effectiveRows(self) : 0;
    if (rows < 1) rows = 1; /* 空表按「1」留出最小行号位。 */
    XSnprintf(buf, sizeof(buf), "%d", rows);
    font = XWidget_font((const XWidget*)self);
    tw = XPainter_textWidth(&font, buf);
    XClassDeinit((XClass*)&font);
    tw += 2 * XTV_VHEADER_HMARGIN;
    if (tw < XTV_VHEADER_MIN_W) tw = XTV_VHEADER_MIN_W;
    if (tw > 0xFFFF) tw = 0xFFFF;
    self->m_vHeaderWidth = (uint16_t)tw;
}

/** @brief 行头区几何变化的统一收口：内容宽差量/滚动范围/可用长/重绘。
 *  @details 宽度或可见性变化后，列视口起点右移/回退，内容宽与横向滚动
 *           范围、Stretch 可用长必须同拍（否则滚动条最大值与命中坐标
 *           两套口径——编辑器矩形经 visualRect 自动跟随，无需另行重摆）。
 *  @param self 目标视图。
 *  @param oldW 变化前的行头占宽（像素；用于内容宽差量，与
 *         XTableView_setColumnWidth 的差量记账同一口径）。 */
static void xtv_vHeaderGeometryChanged(XTableView* self, int oldW)
{
    if (!self) return;
    /* 裸视图自管滚动范围/水平表头可用长；派生宿主（XTableWidget）有自己的
     * 内容尺寸引擎（setContentSize + Stretch 分配器），只请求重绘——
     * 两套引擎同时写滚动范围会互相覆盖。宿主几何入口见
     * XTableWidget_setVerticalHeaderVisible/Width。 */
    if (xtv_isBareTableView(self)) {
        int newW = xtv_vHeaderW(self);
        if (newW != oldW) {
            /* 内容宽差量：AsNeeded 滚动条显隐读 m_contentWidth
             * （与 setColumnWidth 的差量同步同口径）。 */
            XAbstractScrollArea* area =
                (XAbstractScrollArea*)&self->m_base;
            int cw = area->m_contentWidth + (newW - oldW);
            if (cw < 0) cw = 0;
            XAbstractScrollArea_setContentSize(area, cw,
                                               area->m_contentHeight);
        }
        xtv_updateScrollRanges(self);
        XAbstractItemView_syncScrollSteps(&self->m_base);
        xtv_pushBareViewportLen(self);
    }
    /* [table-header 子控件化 2026-11-28] 行头占宽变了 ⇒ 角按钮子控件
     * 几何/显隐同拍（Qt updateGeometries 的 cornerWidget 摆放分支）。
     * 裸视图与派生宿主都走本收口（宿主的可见/宽度 setter 最终调到这里
     * 或自带同拍维护）。 */
    XTableView_syncCornerButton(self);
    XWidget_update((XWidget*)self);
}

XRect XTableView_cornerRect(const XTableView* self)
{
    /* [table-header 子控件化 2026-11-28] 矩形事实源 = 角按钮子控件自身
     * 几何（几何同步在 XTableView_syncCornerButton，Qt updateGeometries
     * 的 cornerWidget 摆放分支同构）。行头不可见 ⇒ 子件 hidden ⇒ 零矩形；
     * 可见时 = {0,0,行头宽,表头带高}（裸视图高 = XTV_HEADER_H，宿主高 =
     * m_headerHeight，经 EXTableView_CornerHeaderHeight 虚槽同源）。
     * [按值返回 2026-11-25] 零矩形约定继续成立。 */
    XRect out;
    /* 谓词用**显式隐藏位**（XWidget_isHidden = Qt isHidden() 语义：
     * 「从未 show 过的顶层」不算隐藏）——角按钮的几何事实源不受宿主
     * 顶层是否上屏影响（离屏 grab 测试与真实上屏同口径）。 */
    if (!self || !self->m_cornerBtn ||
        XWidget_isHidden(self->m_cornerBtn)) {
        XRect_init(&out, 0, 0, 0, 0);
        return out;
    }
    return XWidget_geometry(self->m_cornerBtn);
}

XWidget* XTableView_cornerButtonWidget(const XTableView* self)
{
    return (self && self->m_cornerBtn) ? self->m_cornerBtn : NULL;
}

bool XTableView_cornerActive(const XTableView* self)
{
    /* [table-header 子控件化 2026-11-28] 开关关/视图禁用/行头隐藏三态
     * 都收口到子件自身：显隐谓词 = XWidget_isHidden（显式隐藏位，
     * Qt isHidden() 语义——行头隐藏时 syncCornerButton hide 子件）；
     * 启用谓词 = XWidget_isEnabled（沿父链并入视图启用态；
     * qtableview.cpp:2852-2855 setEnabled）。 */
    return self && self->m_cornerBtn != NULL &&
           !XWidget_isHidden(self->m_cornerBtn) &&
           XWidget_isEnabled(self->m_cornerBtn);
}

void XTableView_syncCornerButton(XTableView* self)
{
    XRect rect;
    int w;
    int headerHeight;
    if (!self) return;
    if (!self->m_cornerBtn) return;
    w = xtv_vHeaderW(self);
    if (w <= 0) {
        /* 行头隐藏 ⇒ 子件 hidden（Qt updateGeometries 同款：两表头都
         * 可见才显示 cornerWidget）。回读谓词 = 显式隐藏位（顶层未
         * show 不算「已显示」，不能拿生效可见性当闸——否则离屏树下
         * 重复写/漏写）。 */
        if (!XWidget_isHidden(self->m_cornerBtn))
            XWidget_setVisible(self->m_cornerBtn, false);
        return;
    }
    /* 表头带高走虚槽（裸视图 = XTV_HEADER_H；宿主 = m_headerHeight）。 */
    headerHeight = xtv_cornerHeaderHeight(self);
    XRect_init(&rect, 0, 0, w, headerHeight);
    {
        XRect cur = XWidget_geometry(self->m_cornerBtn);
        /* 子件自身的 shown 标志只跟随「行头是否占宽」：视图自身的显隐
         * 由 XObject 可见性传播链生效（父隐藏 ⇒ 子件生效隐藏；父再显示
         * 时未显式隐藏的子件自动回显）——不能拿视图的生效可见性当子件
         * 的 shown 标志写回，否则「隐藏视图→显示视图」后子件会被显式
         * hidden 卡死。 */
        bool hidden = XWidget_isHidden(self->m_cornerBtn);
        if (cur.x != rect.x || cur.y != rect.y ||
            cur.width != rect.width || cur.height != rect.height)
            XWidget_setGeometry(self->m_cornerBtn, rect.x, rect.y,
                                rect.width, rect.height);
        if (hidden)
            XWidget_setVisible(self->m_cornerBtn, true);
    }
}

/** @brief 表头带高虚槽分派（EXTableView_CornerHeaderHeight；无虚表时
 *  回落裸视图常量 XTV_HEADER_H）。 */
static int xtv_cornerHeaderHeight(const XTableView* self)
{
    if (!self) return XTV_HEADER_H;
    if (!XClassIsVtableNull((XClass*)self)) {
        int h = XClassGetVirtualFunc(
            (XClass*)self, EXTableView_CornerHeaderHeight,
            int (*)(const XTableView*)) (self);
        if (h > 0) return h;
    }
    return XTV_HEADER_H;
}

/** @brief 绘制行头区（行号列）：Button 底 + 1 基行号 + 行/右分隔线。
 *  @details 与 XTableWidget 既有行号列同一外观口径（button 底、行号
 *           左内边距 4、行底线 + 右分界线）；表头文本优先取模型
 *           headerData(row, Vertical)，缺省回落 1 基行号（对标 Qt
 *           QTableModel::headerData 的 Vertical 缺省值，qtablemodel.cpp）。
 *           横向滚动只影响数据列，行号列钉在左缘：本函数在数据格之后
 *           绘制，覆盖滚入行头带内的数据墨迹（Qt 里垂直表头是独立子控件、
 *           层级在 viewport 之上）。 */
static void xtv_paintRowHeader(XTableView* tv, XPainter* painter, int offY)
{
    XAbstractItemModel* model;
    uint32_t button;
    uint32_t highlight;
    uint32_t highlightedText;
    uint32_t windowText;
    uint32_t dark;
    XHeaderView* vh;
    XItemSelectionModel* vsm;
    bool vClickable;
    bool vHighlight;
    int wh;
    int rows;
    int h;
    int row;
    int y;
    XRect clip;
    bool saved;
    if (!tv || !painter) return;
    wh = xtv_vHeaderW(tv);
    if (wh <= 0) return;
    model = tv->m_base.m_model;
    rows = model ? xtv_effectiveRows(tv) : 0;
    h = XWidget_height((XWidget*)tv);
    if (h <= XTV_HEADER_H) return;
    button = xtv_color(tv, XPaletteColorRole_Button);
    highlight = xtv_color(tv, XPaletteColorRole_Highlight);
    highlightedText = xtv_color(tv, XPaletteColorRole_HighlightedText);
    windowText = xtv_color(tv, XPaletteColorRole_WindowText);
    dark = xtv_color(tv, XPaletteColorRole_Dark);
    /* [B26 2026-11-23] highlightSections 真消费（行号列此前恒按钮底、
     * 不读选择模型）：状态口径与水平表头/ XTableWidget 行号列同源——
     * clickable 门控 ⇒ 按压段 Sunken；否则 highlightSections 开启且
     * 选择模型非空时——行内**相交** ⇒ On（Highlight 底 + 高亮文字）、
     * 整行选中再补 Sunken。垂直方向取 rowIntersectsSelection/
     * isRowSelected（qheaderview_p.h:115-117 / qheaderview.cpp:3439-3442）。 */
    vh = XTableView_verticalHeader(tv);
    vsm = XHeaderView_selectionModel(vh);
    vClickable = vh && XHeaderView_sectionsClickable(vh);
    vHighlight = vClickable && XHeaderView_highlightSections(vh) && vsm &&
                 XItemSelectionModel_selectedCount(vsm) > 0;
    /* 行头带整体占满表头以下（末行之下的空区也是表头族底色——Qt 的
     * 垂直表头是独立整列子控件，QHeaderView 空段同铺 Button 族）。 */
    XRect_init(&clip, 0, XTV_HEADER_H, wh, h - XTV_HEADER_H);
    saved = XPainter_save(painter);
    XPainter_setClipRect(painter, &clip, XPainterClipOperation_IntersectClip);
    XPainter_fillRect(painter, &clip, button);
    y = XTV_HEADER_H - offY;
    for (row = 0; row < rows; ++row) {
        int rh;
        if (xtv_hiddenRaw(tv->m_rowHidden, tv->m_rowHiddenCount, row))
            continue; /* 隐藏行占高 0：不绘制也不累计高度（与数据格同源）。 */
        rh = XTableView_rowHeight(tv, row);
        if (y + rh > XTV_HEADER_H && y < h) {
            const char* text =
                XAbstractItemModel_headerData_2(model, row, 1);
            char buf[24];
            bool vOn = false;
            bool vSunken = false;
            uint32_t vInk = windowText;
            if (!text || !text[0]) {
                XSnprintf(buf, sizeof(buf), "%d", row + 1);
                text = buf;
            }
            if (vClickable) {
                if (XHeaderView_pressedSection(vh) == row) {
                    vSunken = true;
                } else if (vHighlight) {
                    if (XItemSelectionModel_rowIntersectsSelection(vsm, row))
                        vOn = true;
                    if (XItemSelectionModel_isRowSelected(vsm, row))
                        vSunken = true;
                }
            }
            if (vOn || vSunken) {
                XRect vcell;
                XRect_init(&vcell, 0, y, wh, rh);
                XPainter_fillRect(painter, &vcell,
                                  vOn ? highlight
                                      : xtv_merged(button, dark, 45));
                if (vOn) vInk = highlightedText;
            }
            XPainter_drawText(painter, XTV_VHEADER_HMARGIN + 1, y + rh - 8,
                              text, vInk);
            XPainter_setPen(painter, dark);
            XPainter_drawLine(painter, 0, y + rh - 1, wh - 1, y + rh - 1);
        }
        y += rh;
    }
    XPainter_setPen(painter, dark);
    XPainter_drawLine(painter, wh - 1, XTV_HEADER_H, wh - 1, h - 1);
    if (saved) XPainter_restore(painter);
}

/** @brief 行内 role 签名（勾选/装饰/字体/对齐）。
 *  @details 视图级 role 存储（XAbstractItemView_setItemCheckState/
 *           setItemDecoration/setItemFont/...）没有 dataChanged 信号，
 *           只能靠签名发现变化，否则置高后行高缓存会继续返回旧高度。
 *           O(可见列数) 指针/枚举读取，不含文本度量。 */
static uint32_t xtv_rowRoleSignature(const XTableView* self, int row)
{
    const XAbstractItemView* view = &self->m_base;
    XAbstractItemModel* model = view->m_model;
    int cols = model ? xtv_effectiveCols(self) : 0;
    int c;
    int processed = 0;
    uint32_t s = 2166136261u;
    for (c = 0; c < cols && processed < XTV_RESIZE_CONTENTS_PRECISION; ++c) {
        if (XTableView_isColumnHidden(self, c)) continue;
        ++processed;
        s = (s ^ (uint32_t)(uintptr_t)XAbstractItemView_itemFont(
                       view, row, c)) * 16777619u;
        s = (s ^ (uint32_t)(uintptr_t)XAbstractItemView_itemDecoration(
                       view, row, c)) * 16777619u;
        s = (s ^ (uint32_t)(unsigned)(
                       XAbstractItemView_itemCheckState(view, row, c) + 2)) *
            16777619u;
        s = (s ^ (uint32_t)XAbstractItemView_itemTextAlignment(
                       view, row, c)) * 16777619u;
    }
    return s ? s : 0x27D4EB2Fu;
}

/** @brief 取（并按需缓存）未覆写行的自动行高（不低于单行缺省行高）。
 *  @details [TABLEVIEW2 2026-12-10] 唯一调用方是显式 resizeRowToContents
 *           （bypass=true）：Qt sizeHintForRow 与 wordWrap 无关，故即使
 *           wrap 关闭也测单行文本 + 委托 SizeHint。rowHeight 查询路径已
 *           不再测内容，下面几处 bypassSuspend=false 的旁路分支随隐式
 *           路径退役成为死分支（保留以免牵动 kernels/geometry 契约）：
 *           wrap=false / m_autoHeightSuspend / 派生宿主（XTableWidget）曾
 *           分别让隐式查询直接回落缺省行高。分配失败退化为缺省行高
 *           （绝不因缓存失败破坏几何口径）。
 */
static int xtv_autoRowHeightEx(XTableView* self, int row, bool bypassSuspend)
{
    int floorH;
    int measured;
    uint32_t gen;
    if (!self || row < 0) return XTV_DEFAULT_ROW_HEIGHT;
    floorH = xtv_defaultRowHeight(self);
    /* wrap=false 只旁路**隐式**自动测高（rowHeight/visualRect/滚动范围）；
     * 显式 resizeRowToContents（bypassSuspend=true）仍按 Qt sizeHintForRow
     * 口径量「单行文本 + 勾选/装饰 + 委托 SizeHint 的最大值」——Qt 的
     * resizeRowToContents 无条件走 sizeHintForRow（qtableview.cpp:
     * 2408/3315-3320），与 wordWrap 无关。 */
    if (!self->m_wordWrap && !bypassSuspend) return floorH;
    /* 无模型/越界行没有可测内容：直接缺省高，且**不做缓存扩容**——
     * 任意大的 row 查询（例如 rowHeight(1000000)）不得按行号分配缓存。 */
    if (!self->m_base.m_model || row >= xtv_effectiveRows(self))
        return floorH;
    if (self->m_autoHeightSuspend && !bypassSuspend) return floorH;
    if (!bypassSuspend && !xtv_isBareTableView(self)) return floorH;
    if (!xtv_autoHeightsEnsure(self, row + 1)) return floorH;
    /* 生成号 = 全局输入（epoch/字体/委托表）+ **本行 role 签名**
     * （视图 role 存储无信号，改勾选/装饰/字体/对齐也要重测）。 */
    gen = xtv_autoHeightGen(self) ^ xtv_rowRoleSignature(self, row);
    if (!gen) gen = 0x9E3779B9u;
    if (self->m_autoStamps[row] == gen && self->m_autoHeights[row] > 0)
        return self->m_autoHeights[row];
    measured = xtv_measureRowContentHeight(self, row);
    if (measured < floorH) measured = floorH;
    if (measured > 0x7FFF) measured = 0x7FFF;
    self->m_autoHeights[row] = (int16_t)measured;
    self->m_autoStamps[row] = gen;
    return measured;
}

/* [TABLEVIEW2 2026-12-10] 旧的隐式自动测高包装 xtv_autoRowHeight 已移除：
 * rowHeight 查询路径不再测内容（见 XTableView_rowHeight），自动测高只由
 * resizeRowToContents 以 bypass=true 调 xtv_autoRowHeightEx 显式驱动。 */

/** @brief 模型数据/结构变化 → 置脏自动行高缓存。
 *  @details 只推进代数；结构信号本身会整视图重绘（XAbstractItemView.c
 *           的 xaiv_modelRefreshSlot），dataChanged 由基类窄化到变更格。
 *           **例外（[局部刷新 2026-11-22]）**：wrap + 裸视图时补一次整视图
 *           更新（与引入脏区裁剪前的全量重绘同口径，像素不变、只是重绘范围
 *           变大）；wrap 关闭时行高恒定，窄化重绘仍成立，派生宿主有自己的
 *           尺寸引擎不在此列。[TABLEVIEW2 2026-12-10] 该整视图更新在此前
 *           是为「文本变更改变自动行高」兜底；rowHeight 查询路径现不测内容
 *           （恒缺省/覆写），行高不再随文本变化，此分支作为保守重绘保留，
 *           只为不牵动既有脏区契约，不是行高来源。 */
static void xtv_modelHeightSourceSlot(XObject* receiver, XVarList* args)
{
    XTableView* self = (XTableView*)receiver;
    (void)args;
    if (!self) return;
    xtv_autoHeightsInvalidate(self);
    if (self->m_wordWrap && xtv_isBareTableView(self))
        XWidget_update((XWidget*)self);
    /* [B7 2026-11-18] 行数变化 ⇒ 行头自动宽（最大行号文本）跟随。
     * 仅「可见 + 自动宽」时有意义（缺省隐藏/显式宽为零成本早退）。 */
    if (self->m_vHeaderVisible && self->m_vHeaderAutoW) {
        int oldW = (int)self->m_vHeaderWidth;
        xtv_updateVHeaderWidth(self);
        if ((int)self->m_vHeaderWidth != oldW)
            xtv_vHeaderGeometryChanged(self, oldW);
    }
}

/* ==================== [TABLESPAN 2026-12-10] 模型四信号 → span 迁移 ====================
 * 对标 QTableView::setModel 的 modelConnections（qtableview.cpp:1259-1289）：
 * 换模型时断开旧模型、接通新模型的 rowsInserted/columnsInserted/
 * rowsRemoved/columnsRemoved 四条**后置**信号（不是 aboutTo 前置——Qt 依据：
 * :1272-1281 的四个连接全部落在 rowsInserted/…/columnsRemoved；后置发射时
 * 模型结构已生效，槽只按闭区间 [start,end] 对既有区间做平移/收缩）。Qt 的
 * 槽体是 QTableViewPrivate::updateSpanInsertedRows/…/updateSpanRemovedColumns
 * （qtableview.cpp:978-1012），转手 QSpanCollection::updateInsertedRows
 * （:185）/updateRemovedRows（:310）；本库槽内复用同式的
 * XTableView_shiftSpansForInsert/Delete（P0-32 已按 QSpanCollection 公式
 * 实现，XTableWidget 插删行列同款调用）。 */

/** @brief 迁移收口：迁移 + 自动测高作废 + 重绘（XTableWidget 插删行同款）。 */
static void xtv_spanShiftApply(XTableView* self, bool rows, bool insert,
                               int start, int end)
{
    if (!self) return;
    if (insert)
        XTableView_shiftSpansForInsert(self, rows, start, end);
    else
        XTableView_shiftSpansForDelete(self, rows, start, end);
    /* 区间位置变化 ⇒ 合并宽/高口径变化 + 视口重绘。 */
    xtv_autoHeightsInvalidate(self);
    XWidget_update((XWidget*)self);
}

/** @brief rowsInserted(first,last) → 行轴区间平移（后置；闭区间）。 */
static void xtv_spanRowsInsertedSlot(XObject* receiver, XVarList* args)
{
    XTableView* self = (XTableView*)receiver;
    if (!self || !args) return;
    XVarList_args_2(args, int, first_, int, last_);
    xtv_spanShiftApply(self, true, true, first_, last_);
}

/** @brief columnsInserted(first,last) → 列轴区间平移（后置；闭区间）。 */
static void xtv_spanColumnsInsertedSlot(XObject* receiver, XVarList* args)
{
    XTableView* self = (XTableView*)receiver;
    if (!self || !args) return;
    XVarList_args_2(args, int, first_, int, last_);
    xtv_spanShiftApply(self, false, true, first_, last_);
}

/** @brief rowsRemoved(first,last) → 行轴区间收缩/删除（后置；闭区间）。 */
static void xtv_spanRowsRemovedSlot(XObject* receiver, XVarList* args)
{
    XTableView* self = (XTableView*)receiver;
    if (!self || !args) return;
    XVarList_args_2(args, int, first_, int, last_);
    xtv_spanShiftApply(self, true, false, first_, last_);
}

/** @brief columnsRemoved(first,last) → 列轴区间收缩/删除（后置；闭区间）。 */
static void xtv_spanColumnsRemovedSlot(XObject* receiver, XVarList* args)
{
    XTableView* self = (XTableView*)receiver;
    if (!self || !args) return;
    XVarList_args_2(args, int, first_, int, last_);
    xtv_spanShiftApply(self, false, false, first_, last_);
}


/* ==================== 表头信号回接（对标 qtableview.cpp:1385-1395） ====================
 * [为什么要有] Qt 在 setHorizontalHeader/setVerticalHeader 里把表头的
 * sectionResized/sectionMoved/sectionCountChanged/sectionEntered/
 * geometriesChanged 接到视图槽（horHeaderConnections/verHeaderConnections），
 * 视图的列宽缓存、内容尺寸与滚动范围因此跟随表头。此前本库没有这条通路：
 * 直接调 XHeaderView_resizeSection 后视图 m_colWidths/滚动范围不动，
 * 表头与视图各说各话（gap 167）。
 * [口径] 视图数组与内容宽以**表头段尺寸为事实源**（Qt 同款）：
 * sectionResized 回写数组并重算滚动范围；但隐藏段的尺寸不写回可见宽
 * （sectionSize 对隐藏段返回 0，数组保留显示后要恢复的值）。 */

/** @brief 水平表头 sectionResized → 视图列宽数组/滚动范围。 */
static void xtv_hHeaderSectionResizedSlot(XObject* receiver, XVarList* args)
{
    XTableView* self = (XTableView*)receiver;
    int logical;
    int newSize;
    if (!self || !args) return;
    {
        XVarList_args_3(args, int, logical_, int, oldSize_, int, newSize_);
        logical = logical_;
        newSize = newSize_;
        (void)oldSize_;
    }
    if (logical < 0) return;
    if (self->m_colWidths && logical < self->m_colCapacity &&
        !XHeaderView_isSectionHidden(self->m_horizontalHeader, logical))
        self->m_colWidths[logical] = newSize;
    /* [Qt 对齐 2026-11-18] 列宽变化 ⇒ wordWrap 自动行高的可用宽变了，
     * 缓存置脏（下一次行高查询按新列宽重排换行）。 */
    xtv_autoHeightsInvalidate(self);
    XAbstractItemView_syncScrollSteps(&self->m_base);
    xtv_updateScrollRanges(self);
    XWidget_update((XWidget*)self);
}

/** @brief 垂直表头 sectionResized → 视图逐行行高覆写/滚动范围。 */
static void xtv_vHeaderSectionResizedSlot(XObject* receiver, XVarList* args)
{
    XTableView* self = (XTableView*)receiver;
    int logical;
    int newSize;
    if (!self || !args) return;
    {
        XVarList_args_3(args, int, logical_, int, oldSize_, int, newSize_);
        logical = logical_;
        newSize = newSize_;
        (void)oldSize_;
    }
    if (logical < 0) return;
    if (!XHeaderView_isSectionHidden(self->m_verticalHeader, logical) &&
        xtv_ensureRowHeights(self, logical + 1)) {
        /* [2026-11-25 H2] 同 setRowHeight 的硬边界门（段号 >= 容量时
         * 不得写，旧实现靠 int16 钳制失效后在此越界写堆）。 */
        if (self->m_rowHeights && logical < self->m_rowHeightCount) {
            self->m_rowHeights[logical] =
                (int16_t)(newSize > 0x7FFF ? 0x7FFF : newSize);
        }
    }
    XAbstractItemView_syncScrollSteps(&self->m_base);
    xtv_updateScrollRanges(self);
    XWidget_update((XWidget*)self);
}

/** @brief 表头 sectionMoved/sectionCountChanged/geometriesChanged →
 *         内容尺寸与滚动范围（段数或视觉序变化都会改变表头总长）。
 *  @details 〔2026-11-25 G3d〕几何重算改走 **updateGeometries 虚入口**
 *           `XAbstractItemView_updateGeometries_base`（Qt：表头
 *           geometriesChanged 直接落 QTableView::updateGeometries，
 *           qtableview.cpp:1394-1395/:1436-1437；sectionMoved 与
 *           sectionCountChanged 在 Qt 分别落 columnMoved/rowMoved 与
 *           columnCountChanged/rowCountChanged，:1386-1392/:1426-1432，
 *           本库把三条信号合并到本几何槽，故统一经 updateGeometries 收口）。
 *           XTableView 覆写 `VXTableView_updateGeometries` 内已含
 *           `xtv_updateScrollRanges`（裸视图）；派生宿主/二级派生覆写
 *           UpdateGeometries 后本信号即路由到覆写（回归锁同款）。 */
static void xtv_headerGeometrySlot(XObject* receiver, XVarList* args)
{
    XTableView* self = (XTableView*)receiver;
    (void)args;
    if (!self) return;
    XAbstractItemView_updateGeometries_base(&self->m_base);
    XWidget_update((XWidget*)self);
}

/**
 * @brief 把表头的几何/双击信号接到视图（重复接线前先断开同名连接）。
 *
 *        对标 Qt QTableView::setHorizontalHeader/setVerticalHeader 的
 *        horHeaderConnections/verHeaderConnections（qtableview.cpp:1385-1395、
 *        1425-1438）：sectionResized/sectionMoved/sectionCountChanged/
 *        geometriesChanged 四条几何信号 + sectionHandleDoubleClicked →
 *        resizeColumnToContents/resizeRowToContents（[TABLESPAN 2026-12-10]
 *        补齐：水平 = :1392-1393、垂直 = :1434-1435，双击手柄按内容自适应）。
 *        sectionEntered→selectRow/Column 属选择接线：水平表头的
 *        pressed/entered→selectColumn 由 setSortingEnabled(false)
 *        动态接线，垂直表头的 pressed/entered→selectRow 是 setVerticalHeader
 *        的固定接线，qt:1432-1439，故此处只给垂直表头补这两条。
 *
 * @param self 目标视图。
 * @param header 表头（可为 NULL：仅清空）。
 * @param horizontal true=水平表头（写列宽），false=垂直（写行高）。
 * @return 无返回值。
 */
static void xtv_connectHeaderSignals(XTableView* self, XHeaderView* header,
                                     bool horizontal)
{
    if (!self) return;
    if (!header) return;
    XObject_connect((XObject*)header,
                      XSignal(XHeaderView_sectionResized_signal),
                      (XObject*)self,
                      horizontal ? xtv_hHeaderSectionResizedSlot
                                 : xtv_vHeaderSectionResizedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)header,
                      XSignal(XHeaderView_sectionMoved_signal),
                      (XObject*)self, xtv_headerGeometrySlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)header,
                      XSignal(XHeaderView_sectionCountChanged_signal),
                      (XObject*)self, xtv_headerGeometrySlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)header,
                      XSignal(XHeaderView_geometriesChanged_signal),
                      (XObject*)self, xtv_headerGeometrySlot,
                      XConnectionType_Direct);
    /* [TABLESPAN 2026-12-10] Qt horHeaderConnections/verHeaderConnections
     * 的 sectionHandleDoubleClicked 条目（qtableview.cpp:1392-1393、
     * :1434-1435）。信号只由 Interactive 段的分隔手柄双击发射
     * （XHeaderView.c:980，对标 Qt 同门槛），槽内越界段号由
     * resize*ToContents 早退兜底。 */
    XObject_connect((XObject*)header,
                      XSignal(XHeaderView_sectionHandleDoubleClicked_signal),
                      (XObject*)self,
                      horizontal ? xtv_hHeaderHandleDoubleClickedSlot
                                 : xtv_vHeaderHandleDoubleClickedSlot,
                      XConnectionType_Direct);
    if (!horizontal) {
        /* Qt setVerticalHeader 的 verHeaderConnections（qtableview.cpp:
         * 1432-1439）：点行头选整行（anchor=true），悬停进入新行时按
         * anchor=false 延续首击锚（拖选整段行）。 */
        XObject_connect((XObject*)header,
                          XSignal(XHeaderView_sectionPressed_signal),
                          (XObject*)self, xtv_vHeaderSectionPressedSlot,
                          XConnectionType_Direct);
        XObject_connect((XObject*)header,
                          XSignal(XHeaderView_sectionEntered_signal),
                          (XObject*)self, xtv_vHeaderSectionEnteredSlot,
                          XConnectionType_Direct);
    }
}

XVtable* XTableView_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XTableView)
    XVTABLE_INHERIT_XCLASS(XAbstractItemView);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXTableView_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXTableView_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXTableView_move);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VXTableView_paintEvent);
    /* [B7 2026-11-18] 角按钮（左上角）与行号列点击：Qt 有独立
     * QTableCornerButton/verticalHeader 子控件承接，本框架表头自绘 ⇒
     * 事件由视图先行判定，未命中再回落 XAbstractItemView 的单元格逻辑。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent,
                             VXTableView_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent,
                             VXTableView_mouseReleaseEvent);
    /* [K-73b 2026-11-14] resize 事件即把视口长推给内建水平表头的
     * stretchLastSection 引擎（实现见本函数体，实现节有对齐依据）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ResizeEvent, VXTableView_resizeEvent);
#if XWINDOWEVENT_ON
    /* [2026-11-24 V7] InternalMove 同父行重排（对标 QTableView::dropEvent，
     * qtableview.cpp:3120-3179）：同表内部移动且非覆盖模式时逐选中行
     * XAbstractItemModel_moveRows（不 insert+remove）；不可移动 ⇒ 回落
     * 基类 dropEvent 的 dropMimeData 插入路径。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_DropEvent, VXTableView_dropEvent);
#endif
    /* [K-73b 2026-11-14] 视口事件覆写：滚动条显隐等改变视口几何时重推
     * （裸视图语义；派生宿主以自己的覆写接管，见实现节注释）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractScrollArea_ViewportEvent,
                             VXTableView_viewportEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_IndexAt, VXTableView_indexAt);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_VisualRect,
                             VXTableView_visualRect);
    /* [Qt 对齐 2026-11-22] doItemsLayout 覆写（qtableview.cpp:1307-1313）：
     * Qt = 基类布局 + 恢复表头 updatesEnabled（隐含同步滚动范围）；本库
     * 表头不上屏、无 updatesEnabled 位，对应几何事实是滚动范围与内容尺寸
     * 同拍 ⇒ 基类布局后执行 xtv_updateScrollRanges（逐行行高/逐列列宽累计，
     * 含表头带与隐藏行列）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_DoItemsLayout,
                             VXTableView_doItemsLayout);
    /* [Qt 对齐 2026-11-22] 滚动内容覆写（qtableview.cpp:1448-1478）：横向
     * 滚动值推给内建水平表头 offset（Qt 同位置 setScrollOffset），否则本
     * 视图表头的 offset() 恒 0、表头命中的段位置与视口几何两套口径。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractScrollArea_ScrollContentsBy,
                             VXTableView_scrollContentsBy);
    /* [P0-32 2026-11-12] setModel 虚槽覆写（先例 XTreeView
     * VXTreeView_setModel）：模型下发双表头并同步段数。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SetModel,
                             VXTableView_setModel);
    /* [GAP-07 2026-11-23] setRootIndex 虚槽覆写（对标 qtableview.cpp:
     * 1292-1302）：按根重设双表头段数 + 刷新滚动/自动行高。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SetRootIndex,
                             VXTableView_setRootIndex);
    /* [B26 2026-11-23] setSelectionModel 虚槽覆写（对标 qtableview.cpp:
     * 1318-1329）：选择模型同步下发双表头——表头 paintSection 的
     * highlightSections 状态位需要读它（qheaderview.cpp:2860-2878）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SetSelectionModel,
                             VXTableView_setSelectionModel);
    /* 〔2026-11-25 B1①〕currentChanged 覆写（对标 QTableView::currentChanged，
     * qtableview.cpp:3578-3592）：链基类 + 内建双表头失效（表头高亮随
     * 当前项刷新；本库表头未接选择模型信号，见实现节注释）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_CurrentChanged,
                             VXTableView_currentChanged);
    /* 〔2026-11-25 B2⑤〕updateGeometries 覆写（对标 QTableView::
     * updateGeometries，qtableview.cpp:2276-2340）：基类链（编辑器几何）
     * + 裸视图滚动范围重算——原散在 doItemsLayout 里的几何收口。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_UpdateGeometries,
                             VXTableView_updateGeometries);
    /* 〔2026-11-25 C1〕两个偏移纯虚（qabstractitemview.h:254/255）挂上既有
       XTableView_horizontalOffset/verticalOffset（.c:2985/2994）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_HorizontalOffset,
                             VXTableView_horizontalOffset);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_VerticalOffset,
                             VXTableView_verticalOffset);
    /* 〔2026-11-25 C2〕隐藏判定/可见选中枚举/矩形选区/选区可视区域四槽
       （qtableview.h:139/127/125/126）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_IsIndexHidden,
                             VXTableView_isIndexHidden);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SelectedIndexes,
                             VXTableView_selectedIndexes);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SetSelection,
                             VXTableView_setSelection);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_VisualRegionForSelection,
                             VXTableView_visualRegionForSelection);
#if XSTYLE_ON
    /* 〔2026-11-25 G4〕initViewItemOption 覆写（对标 QTableView::
     * initViewItemOption，qtableview.cpp:1489-1493）：链基类后置
     * `showDecorationSelected = true` ⇒ 委托样式路径（CE_ItemViewItem →
     * PE_PanelItemViewItem，XCommonStyle.c:1333-1352）的选中高亮铺满整格（含
     * 装饰/勾选框区），与 Qt 表格同观感。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_InitViewItemOption,
                             VXTableView_initViewItemOption);
#endif /* XSTYLE_ON */
    /* [P0-33 2026-11-12] 排序本体虚槽缺省实现：排模型。派生
     * XTableWidget 覆写为条目矩阵排序（sortItems）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXTableView_SortByColumn,
                             VXTableView_sortByColumn);
    /* [table-header 2026-11-28] 表头带高虚槽缺省实现：裸视图常量
     * XTV_HEADER_H。派生宿主 XTableWidget 覆写为自身 m_headerHeight
     * （角按钮子控件高度与其水平表头带同源，Qt cornerWidget 高 =
     * horizontalHeader()->height()，qtableview.cpp:2314-2320）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXTableView_CornerHeaderHeight,
                             VXTableView_cornerHeaderHeight);
    return XVTABLE_DEFAULT;
}

/** @brief 表头带高虚槽缺省实现（裸视图）：常量 XTV_HEADER_H。
 *  @details 派生宿主 XTableWidget 覆写为自身水平表头高 m_headerHeight
 *           （角按钮子控件高度与其表头带同源；Qt cornerWidget 高 =
 *           horizontalHeader()->height()，qtableview.cpp:2314-2320）。 */
static int VXTableView_cornerHeaderHeight(const XTableView* view)
{
    (void)view;
    return XTV_HEADER_H;
}

void XTableView_init(XTableView* self, XWidget* parent, XWidgetFlags flags)
{
    XTableCornerButton* corner;
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XAbstractItemView_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XTableView);
    self->m_rowHeight = XTV_DEFAULT_ROW_HEIGHT;
    self->m_rowHeights = NULL;
    self->m_rowHeightCount = 0;
    self->m_rowHeightCapacity = 0;
    self->m_gridStyle = XTABLEVIEW_GRID_SOLID;
    self->m_gridVisible = 1;
    /* 对标 Qt 6.8 QTableViewPrivate：wrapItemText 初值 true
     * （qtableview_p.h:115），wordWrap() 缺省 **true**（qtableview.cpp:
     * 2811-2834 文档「This property is true by default」；本机 Qt 6.8.0
     * 实测 QTableView/QTableWidget::wordWrap()==true）。gap 152。
     * 说明：xgui_demo_apitest_views.c:2842 反向锁着旧值 false，
     * 已在测试迁移台账登记。 */
    self->m_wordWrap = true;
    /* [B23 2026-11-20] 对标 Qt 6.8 QTableViewPrivate::init：构造置
     * tabKeyNavigation=true（qtableview.cpp:591 `tabKeyNavigation = true;`；
     * 本机 Qt 6.8.0 offscreen 探针实测：QTableView/QTableWidget 缺省 1，
     * QTreeView/QTreeWidget/QListView 缺省 0 = 基类缺省，均不覆写该键）。
     * 基类缺省 false（XAbstractItemView.c:423，对标
     * qabstractitemview.cpp:64）⇒ 本类构造必须显式置真；派生
     * XTableWidget 经 init 链继承同缺省（Qt 同构：QTableWidget 继承
     * QTableView，qtablewidget.cpp 全文无该键）。表格内 Tab/Backtab
     * 由此开始做逐格当前格导航（B22 已把基类↔派生 Tab 通路接通）。 */
    XAbstractItemView_setTabKeyNavigation(&self->m_base, true);
    self->m_cornerButton = true;
    self->m_rowHidden = NULL;
    self->m_rowHiddenCount = 0;
    self->m_colHidden = NULL;
    self->m_colHiddenCount = 0;
    self->m_sortingEnabled = false;
    self->m_sortColumn = -1;
    self->m_sortOrder = 0;
    /* 内建双表头（对标 Qt QTableViewPrivate::init：构造即创建
     * horizontalHeader/verticalHeader 两个 QHeaderView 子控件——段
     * 尺寸事实源在 header，视图列宽/行高读写全部转发。此前 NULL+视图
     * 自管 m_colWidths 与 Qt 架构分叉：setSectionResizeMode(Stretch)/
     * stretchLastSection 等段语义无处生效。header 以本视图为父（子控
     * 件）并显式 hide——XGui 表头绘制仍由派生视图自绘（XTableWidget
     * paintEvent），本对象只承载段尺寸状态（Qt 的 header 段几何职责），
     * 不上屏。 */
    {
        XHeaderView* hh = XHeaderView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                                (XWidget*)self, 0, 0);
        XHeaderView* vh = XHeaderView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                                (XWidget*)self, 0, 1);
        self->m_horizontalHeader = hh;
        self->m_verticalHeader = vh;
        if (hh) {
            /* 对标 Qt 6.8 QTableViewPrivate::init（qtableview.cpp:577-589）：
             * QTableView/QTableWidget **自建**的垂直/水平表头显式
             * setSectionsClickable(true) + setHighlightSections(true)——
             * 与独立 QHeaderView 的缺省 false/false 相区分（本机 Qt 6.8.0
             * 实测：独立表头 clickable=0/highlight=0，表格自建表头均为 1）。 */
            XHeaderView_setSectionsClickable(hh, true);
            XHeaderView_setHighlightSections(hh, true);
            /* [B26 2026-11-23] 选择模型借用下发（基类 init 已懒创建
             * m_selectionModel；Qt 的对应路径是 QTableView::setSelectionModel
             * 里 header->setSelectionModel，qtableview.cpp:1318-1329）。 */
            XHeaderView_setSelectionModel(hh, self->m_base.m_selectionModel);
            xtv_connectHeaderSignals(self, hh, true);
            XWidget_hide((XWidget*)hh);
        }
        if (vh) {
            XHeaderView_setSectionsClickable(vh, true);
            XHeaderView_setHighlightSections(vh, true);
            XHeaderView_setSelectionModel(vh, self->m_base.m_selectionModel);
            xtv_connectHeaderSignals(self, vh, false);
            XWidget_hide((XWidget*)vh);
        }
    }
    /* [table-header 2026-11-28] 左上角按钮子控件（对标 Qt 6.8.3
     * QTableViewPrivate::init 的 `cornerWidget = new QTableCornerButton(q)`
     * + setFocusPolicy(NoFocus) + clicked → selectAll 接线，
     * qtableview.cpp:593-599）。以本视图为父（XObject 子树随析构回收）；
     * 行头区缺省隐藏 ⇒ 几何宽 0，子件 hidden（XTableView_syncCornerButton
     * 维护几何/显隐；与内建双表头同款「先建后隐」）。 */
    corner = XTableCornerButton_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                          (XWidget*)self, 0);
    self->m_cornerBtn = (XWidget*)corner;
    if (corner) {
        corner->m_view = self;
        XObject_connect((XObject*)corner,
                        XSignal(XAbstractButton_clicked_signal),
                        (XObject*)self, xtv_cornerClickedSlot,
                        XConnectionType_Direct);
        XWidget_hide((XWidget*)corner);
    }
    self->m_spans = NULL;
    self->m_spanCount = 0;
    self->m_spanCapacity = 0;
    /* [Qt 对齐 2026-11-18] wordWrap 自动测高缓存（尾部追加字段的显式
     * 清零；MSVC /RTC1 下不依赖 memset 之外的状态）。 */
    self->m_autoHeights = NULL;
    self->m_autoStamps = NULL;
    self->m_autoHeightCount = 0;
    self->m_autoHeightCapacity = 0;
    self->m_autoHeightEpoch = 0;
    self->m_autoHeightSuspend = 0;
    /* [B7 行头区/角按钮 2026-11-18] 尾部追加字段与标志位显式清零：
     * 行头缺省**隐藏**（宽 0 ⇒ 列视口起点/绘制/命中零漂移），宽度走
     * 自动测算口径；角按钮按压位无残留（MSVC /RTC1 下不依赖 memset）。 */
    self->m_vHeaderWidth = 0;
    self->m_vHeaderVisible = 0;
    self->m_vHeaderAutoW = 1;
    self->m_cornerDownUnused = 0;
    /* [2026-11-24 M1] 选择锚点无残留（尾部追加字段显式置零）。 */
    self->m_selAnchorRow = 0;
    self->m_selAnchorCol = 0;
    self->m_selAnchorValid = false;
    /* [2026-11-25 C2] 拖选延续标志初值 = NoUpdate（Qt
     * qabstractitemview.cpp:48 `ctrlDragSelectionFlag(NoUpdate)`）。 */
    self->m_ctrlDragSelectionFlag =
        (int16_t)XItemSelectionModelSelectionFlag_NoUpdate;
}

XTableView* XTableView_create_ex(XMemoryType memory, XWidget* parent,
                                 XWidgetFlags flags)
{
    XTableView* self = (XTableView*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XTableView_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

static void VXTableView_deinit(XTableView* self)
{
    if (!self) return;
    if (self->m_colWidths) {
        XFree_System(self->m_colWidths);
        self->m_colWidths = NULL;
    }
    if (self->m_rowHeights) {
        XFree_System(self->m_rowHeights);
        self->m_rowHeights = NULL;
    }
    self->m_rowHeightCount = 0;
    self->m_rowHeightCapacity = 0;
    if (self->m_rowHidden) {
        XFree_System(self->m_rowHidden);
        self->m_rowHidden = NULL;
    }
    self->m_rowHiddenCount = 0;
    if (self->m_colHidden) {
        XFree_System(self->m_colHidden);
        self->m_colHidden = NULL;
    }
    self->m_colHiddenCount = 0;
    if (self->m_spans) {
        XFree_System(self->m_spans);
        self->m_spans = NULL;
    }
    self->m_spanCount = 0;
    self->m_spanCapacity = 0;
    /* [Qt 对齐 2026-11-18] 自动行高缓存（派生数据，随对象释放）。 */
    if (self->m_autoHeights) {
        XFree_System(self->m_autoHeights);
        self->m_autoHeights = NULL;
    }
    if (self->m_autoStamps) {
        XFree_System(self->m_autoStamps);
        self->m_autoStamps = NULL;
    }
    self->m_autoHeightCount = 0;
    self->m_autoHeightCapacity = 0;
    self->m_autoHeightEpoch = 0;
    /* 表头对象为借用指针：不析构，仅清空挂接（生命周期归调用方）。 */
    self->m_horizontalHeader = NULL;
    self->m_verticalHeader = NULL;
    /* [table-header 2026-11-28] 角按钮子控件归 XObject 父子树（析构由
     * XObject teardown 统一 XClassDelete children）——本类只摘借用指针，
     * 防悬垂；不得在此 XClassDelete 子件（双重释放）。 */
    self->m_cornerBtn = NULL;
    XClass_Deinit_Parent(XAbstractItemView, (XAbstractItemView*)self);
}

/** @brief 深拷贝：基类拷贝后复制标量与行/列隐藏平行状态表。 */
static void VXTableView_copy(XTableView* self, const XTableView* other)
{
    int n;
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XTableView_init(self, NULL, 0);
    XClass_Parent(XAbstractItemView, EXClass_Copy,
                  void(*)(XAbstractItemView*, const XAbstractItemView*))(
                      (XAbstractItemView*)self,
                      (const XAbstractItemView*)other);
    self->m_rowHeight = other->m_rowHeight;
    self->m_gridStyle = other->m_gridStyle;
    self->m_gridVisible = other->m_gridVisible;
    self->m_wordWrap = other->m_wordWrap;
    self->m_cornerButton = other->m_cornerButton;
    /* [L5055 留档 2026-12-01] 拷贝只落存储位、不向角按钮子件同步
     * XWidget_setEnabled：Qt QTableView 不可拷贝（Q_OBJECT + 私有
     * 拷贝），无对应语义可违。新视图的子件构造即建且启用 ⇒ getter
     * （读子件生效态）在此场景报启用——与子件实际状态一致，不因
     * getter 改口径引入新分裂；如需逐位克隆由调用方显式
     * setCornerButtonEnabled。 */
    /* [B7 2026-11-18] 行头区配置随拷贝复制；按压态是瞬态，不跨对象搬。 */
    self->m_vHeaderWidth = other->m_vHeaderWidth;
    self->m_vHeaderVisible = other->m_vHeaderVisible;
    self->m_vHeaderAutoW = other->m_vHeaderAutoW;
    self->m_cornerDownUnused = 0;
    /* [2026-11-24 M1] 选择锚点是交互瞬态，不跨对象搬（同按压态口径）。 */
    self->m_selAnchorRow = 0;
    self->m_selAnchorCol = 0;
    self->m_selAnchorValid = false;
    /* [2026-11-25 C2] 拖选延续标志同属交互瞬态，不跨对象搬。 */
    self->m_ctrlDragSelectionFlag =
        (int16_t)XItemSelectionModelSelectionFlag_NoUpdate;
    /* 列宽容量表深拷贝。 */
    if (self->m_colWidths) {
        XFree_System(self->m_colWidths);
        self->m_colWidths = NULL;
    }
    self->m_colCapacity = 0;
    n = other->m_colCapacity;
    if (n > 0 && other->m_colWidths) {
        self->m_colWidths = (int*)XMalloc_System(sizeof(int) * (size_t)n);
        if (self->m_colWidths) {
            XMemmove(self->m_colWidths, other->m_colWidths,
                     sizeof(int) * (size_t)n);
            self->m_colCapacity = n;
        }
    }
    /* 逐行行高覆写表深拷贝（[根修 2026-11-03] 此前 copy 漏掉该表，
     * 拷贝后全部逐行覆写丢失、只剩缺省行高）。 */
    if (self->m_rowHeights) {
        XFree_System(self->m_rowHeights);
        self->m_rowHeights = NULL;
    }
    self->m_rowHeightCount = 0;
    self->m_rowHeightCapacity = 0;
    n = other->m_rowHeightCount;
    if (n > 0 && other->m_rowHeights) {
        self->m_rowHeights = (int16_t*)XMalloc_System(
            sizeof(int16_t) * (size_t)n);
        if (self->m_rowHeights) {
            XMemmove(self->m_rowHeights, other->m_rowHeights,
                     sizeof(int16_t) * (size_t)n);
            self->m_rowHeightCount = (int16_t)n;
            self->m_rowHeightCapacity = (int16_t)n;
        }
    }
    /* 行隐藏状态表深拷贝。 */
    if (self->m_rowHidden) {
        XFree_System(self->m_rowHidden);
        self->m_rowHidden = NULL;
    }
    self->m_rowHiddenCount = 0;
    n = other->m_rowHiddenCount;
    if (n > 0 && other->m_rowHidden) {
        self->m_rowHidden = (bool*)XMalloc_System(sizeof(bool) * (size_t)n);
        if (self->m_rowHidden) {
            XMemmove(self->m_rowHidden, other->m_rowHidden,
                     sizeof(bool) * (size_t)n);
            self->m_rowHiddenCount = n;
        }
    }
    /* 列隐藏状态表深拷贝。 */
    if (self->m_colHidden) {
        XFree_System(self->m_colHidden);
        self->m_colHidden = NULL;
    }
    self->m_colHiddenCount = 0;
    n = other->m_colHiddenCount;
    if (n > 0 && other->m_colHidden) {
        self->m_colHidden = (bool*)XMalloc_System(sizeof(bool) * (size_t)n);
        if (self->m_colHidden) {
            XMemmove(self->m_colHidden, other->m_colHidden,
                     sizeof(bool) * (size_t)n);
            self->m_colHiddenCount = n;
        }
    }
    /* 合并区间表深拷贝。 */
    if (self->m_spans) {
        XFree_System(self->m_spans);
        self->m_spans = NULL;
    }
    self->m_spanCount = 0;
    self->m_spanCapacity = 0;
    n = other->m_spanCount;
    if (n > 0 && other->m_spans) {
        self->m_spans = (XTableViewSpan*)XMalloc_System(
            sizeof(XTableViewSpan) * (size_t)n);
        if (self->m_spans) {
            XMemmove(self->m_spans, other->m_spans,
                     sizeof(XTableViewSpan) * (size_t)n);
            self->m_spanCount = n;
            self->m_spanCapacity = n;
        }
    }
    self->m_sortingEnabled = other->m_sortingEnabled;
    self->m_sortColumn = other->m_sortColumn;
    self->m_sortOrder = other->m_sortOrder;
    /* [Qt 对齐 2026-11-18] 自动行高缓存是派生数据：拷贝后按新对象的
     * 模型/几何/字体懒重算（跨对象不搬生成号，避免误命中旧高度）。 */
    if (self->m_autoHeights) {
        XFree_System(self->m_autoHeights);
        self->m_autoHeights = NULL;
    }
    if (self->m_autoStamps) {
        XFree_System(self->m_autoStamps);
        self->m_autoStamps = NULL;
    }
    self->m_autoHeightCount = 0;
    self->m_autoHeightCapacity = 0;
    self->m_autoHeightEpoch = other->m_autoHeightEpoch + 1;
    self->m_autoHeightSuspend = 0;
    /* 表头对象借用指针：拷贝共享同一对象（所有权仍在调用方）。 */
    self->m_horizontalHeader = other->m_horizontalHeader;
    self->m_verticalHeader = other->m_verticalHeader;
    /* [table-header 2026-11-28] 角按钮子控件是本对象构造自建的（不跨
     * 对象搬）——按拷贝后的行头区几何同步自身子件的矩形/显隐。 */
    XTableView_syncCornerButton(self);
}

/** @brief 移动语义：基类移动后转移列宽/隐藏状态数组，源对象归默认值。 */
static void VXTableView_move(XTableView* self, XTableView* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XTableView_init(self, NULL, 0);
    XClass_Parent(XAbstractItemView, EXClass_Move,
                  void(*)(XAbstractItemView*, XAbstractItemView*))(
                      (XAbstractItemView*)self, (XAbstractItemView*)other);
    self->m_rowHeight = other->m_rowHeight;
    self->m_gridStyle = other->m_gridStyle;
    self->m_gridVisible = other->m_gridVisible;
    self->m_wordWrap = other->m_wordWrap;
    self->m_cornerButton = other->m_cornerButton;
    /* [L5055 留档 2026-12-01] 赋值/移动同拷贝口径：只落存储位，不向角
     * 按钮子件同步（Qt 无对应可拷贝语义可违；getter 读子件生效态 ⇒
     * 与子件实际状态一致，见 copy 侧同注）。 */
    /* [B7 2026-11-18] 行头区配置随移动转移（源对象在函数尾归缺省值）；
     * 按压态是瞬态，不跨对象搬。 */
    self->m_vHeaderWidth = other->m_vHeaderWidth;
    self->m_vHeaderVisible = other->m_vHeaderVisible;
    self->m_vHeaderAutoW = other->m_vHeaderAutoW;
    self->m_cornerDownUnused = 0;
    /* [根修 2026-11-03] 先释放目标已有平行表，再接管源资源：
     * 此前 move 直接覆盖指针，目标原有数组整块泄漏。 */
    if (self->m_colWidths) XFree_System(self->m_colWidths);
    if (self->m_rowHeights) XFree_System(self->m_rowHeights);
    if (self->m_rowHidden) XFree_System(self->m_rowHidden);
    if (self->m_colHidden) XFree_System(self->m_colHidden);
    if (self->m_spans) XFree_System(self->m_spans);
    /* [Qt 对齐 2026-11-18] 目标对象的自动行高缓存先释放（派生数据不搬）。 */
    if (self->m_autoHeights) XFree_System(self->m_autoHeights);
    if (self->m_autoStamps) XFree_System(self->m_autoStamps);
    self->m_autoHeights = NULL;
    self->m_autoStamps = NULL;
    self->m_autoHeightCount = 0;
    self->m_autoHeightCapacity = 0;
    self->m_autoHeightEpoch = other->m_autoHeightEpoch + 1;
    self->m_autoHeightSuspend = 0;
    self->m_colWidths = other->m_colWidths;
    self->m_colCapacity = other->m_colCapacity;
    other->m_colWidths = NULL;
    other->m_colCapacity = 0;
    /* 逐行行高覆写表随移动转移（[根修 2026-11-03] 此前 move 完全漏掉）。 */
    self->m_rowHeights = other->m_rowHeights;
    self->m_rowHeightCount = other->m_rowHeightCount;
    self->m_rowHeightCapacity = other->m_rowHeightCapacity;
    other->m_rowHeights = NULL;
    other->m_rowHeightCount = 0;
    other->m_rowHeightCapacity = 0;
    self->m_rowHidden = other->m_rowHidden;
    self->m_rowHiddenCount = other->m_rowHiddenCount;
    other->m_rowHidden = NULL;
    other->m_rowHiddenCount = 0;
    self->m_colHidden = other->m_colHidden;
    self->m_colHiddenCount = other->m_colHiddenCount;
    other->m_colHidden = NULL;
    other->m_colHiddenCount = 0;
    self->m_spans = other->m_spans;
    self->m_spanCount = other->m_spanCount;
    self->m_spanCapacity = other->m_spanCapacity;
    other->m_spans = NULL;
    other->m_spanCount = 0;
    other->m_spanCapacity = 0;
    self->m_sortingEnabled = other->m_sortingEnabled;
    self->m_sortColumn = other->m_sortColumn;
    self->m_sortOrder = other->m_sortOrder;
    /* 表头对象借用指针：随移动转移挂接，源对象解除挂接。 */
    self->m_horizontalHeader = other->m_horizontalHeader;
    self->m_verticalHeader = other->m_verticalHeader;
    other->m_horizontalHeader = NULL;
    other->m_verticalHeader = NULL;
    /* [B26 2026-11-23] 表头的选择模型是**借用**指针：随挂接转移后必须重指
     * 到本对象的选择模型（否则仍指向源视图的选择模型，源析构后悬垂）。
     * 取基类移动后的 m_selectionModel（上一步 XClass_Parent 已完成）。 */
    if (self->m_horizontalHeader)
        XHeaderView_setSelectionModel(self->m_horizontalHeader,
                                      self->m_base.m_selectionModel);
    if (self->m_verticalHeader)
        XHeaderView_setSelectionModel(self->m_verticalHeader,
                                      self->m_base.m_selectionModel);
    /* 源对象释放自有自动行高缓存并归零（派生数据不随移动转移）。 */
    if (other->m_autoHeights) {
        XFree_System(other->m_autoHeights);
        other->m_autoHeights = NULL;
    }
    if (other->m_autoStamps) {
        XFree_System(other->m_autoStamps);
        other->m_autoStamps = NULL;
    }
    other->m_autoHeightCount = 0;
    other->m_autoHeightCapacity = 0;
    other->m_autoHeightEpoch = 0;
    other->m_autoHeightSuspend = 0;
    other->m_rowHeight = XTV_DEFAULT_ROW_HEIGHT;
    other->m_gridStyle = XTABLEVIEW_GRID_SOLID;
    other->m_gridVisible = 1;
    other->m_wordWrap = false;
    other->m_cornerButton = true;
    /* [B7 2026-11-18] 源对象行头区归缺省（隐藏 + 自动宽；裸视图零漂移口径）。 */
    other->m_vHeaderWidth = 0;
    other->m_vHeaderVisible = 0;
    other->m_vHeaderAutoW = 1;
    other->m_cornerDownUnused = 0;
    other->m_sortingEnabled = false;
    other->m_sortColumn = -1;
    other->m_sortOrder = 0;
    /* [table-header 2026-11-28] 目标对象角按钮子控件自建不搬；按移动后的
     * 行头区几何同步自身子件（源对象子件随源对象走）。 */
    XTableView_syncCornerButton(self);
}

/* ==================== 模型换挂（对标 QTableView::setModel 的双表头下发） ==================== */

/** @brief setModel 虚槽覆写：模型下发双表头并按模型尺寸同步段数。
 *
 *  对齐 Qt 6.8 qtableview.cpp:1259-1287：QTableView::setModel 在基类
 *  setModel 之前 `d->verticalHeader->setModel(model)` 与
 *  `d->horizontalHeader->setModel(model)`（段数/表头文本由模型驱动）；
 *  同模型早退由基类首行负责。XHeaderView_setModel 只接 headerDataChanged
 *  信号，段数同步（Qt 的 initializeSections）由 XHeaderView_setCount
 *  显式补齐——此后 columnWidth 的表头段读取入口生效（段缺省尺寸
 *  defaultSectionSize，与 Qt「模型驱动的段数 + 表头缺省段尺寸」同构，
 *  原视图数组回退口径仅覆盖无模型场景）。
 */
static void VXTableView_setModel(XAbstractItemView* view,
                                 XAbstractItemModel* model)
{
    XTableView* self = (XTableView*)view;
    XAbstractItemModel* previous;
    if (!self) return;
    previous = view->m_model;
    if (view->m_model != model) {
        if (self->m_verticalHeader) {
            XHeaderView_setModel(self->m_verticalHeader, model);
            /* [GAP-07] 换模型时视口根尚未解析（此时 view->m_model 仍是旧值），
             * 表头段数直接取**新模型**的全量维度；setRootIndex 覆写会在其后
             * 按新根重设段数（qtableview.cpp:1299-1301 同款时序）。 */
            XHeaderView_setCount(self->m_verticalHeader,
                                 model ? model->m_rows : 0);
        }
        if (self->m_horizontalHeader) {
            XHeaderView_setModel(self->m_horizontalHeader, model);
            XHeaderView_setCount(self->m_horizontalHeader,
                                 model ? model->m_cols : 0);
        }
    }
    /* [递归根修 2026-11-14] 本函数是 EXAbstractItemView_SetModel 槽的派生
     * 覆写；_base 契约收口后 XAbstractItemView_setModel_base 按**对象虚表**
     * 分派，在此调用会重入本覆写无限递归（XTreeView 同病已实锤）。槽内
     * 回落父类缺省必须走 XClass_Parent（约束文档 §497 条款 4）。 */
    XClass_Parent(XAbstractItemView, EXAbstractItemView_SetModel,
                  void (*)(XAbstractItemView*, XAbstractItemModel*))(view,
                                                                     model);
    /* [B7 2026-11-18] 行数变 ⇒ 行头自动宽（最大行号文本）重算；宽度真变
     * 时列视口/滚动范围同拍（行头隐藏时无操作）。必须在父类 setModel
     * **之后**：宽度测算读 self->m_base.m_model 的行数。 */
    if (previous != model && self->m_vHeaderVisible && self->m_vHeaderAutoW) {
        int oldW = (int)self->m_vHeaderWidth;
        xtv_updateVHeaderWidth(self);
        if ((int)self->m_vHeaderWidth != oldW)
            xtv_vHeaderGeometryChanged(self, oldW);
    }
    /* [Qt 对齐 2026-11-18] wordWrap 自动测高缓存跟随模型内容：
     * 换模型/行增删/模型重置都令行↔内容对应关系变化，旧缓存必须量。
     * 基类已接同一批信号做刷新；本类只额外推进测高代数（O(1)，不重复
     * 重绘）。仅当模型指针真的变化时重接，避免 setModel 同模型重复设置
     * 叠加连接（基类同模型早退；本类以 previous 判定）。 */
    if (previous != model) {
        if (previous) {
            XObject* oldM = (XObject*)previous;
            XObject_disconnect(oldM,
                XSignal(XAbstractItemModel_dataChanged_signal),
                (XObject*)self, xtv_modelHeightSourceSlot);
            XObject_disconnect(oldM,
                XSignal(XAbstractItemModel_rowsInserted_signal),
                (XObject*)self, xtv_modelHeightSourceSlot);
            XObject_disconnect(oldM,
                XSignal(XAbstractItemModel_rowsRemoved_signal),
                (XObject*)self, xtv_modelHeightSourceSlot);
            XObject_disconnect(oldM,
                XSignal(XAbstractItemModel_modelReset_signal),
                (XObject*)self, xtv_modelHeightSourceSlot);
            /* [TABLESPAN 2026-12-10] Qt setModel 先断旧模型的 span 维护
             * 四连接（qtableview.cpp:1264-1267：`for (const
             * QMetaObject::Connection &connection : d->modelConnections)
             * disconnect(connection);`）——残留接线会让旧模型的增删继续
             * 平移本视图的 span 表（换模型后旧模型已与本视图无关）。 */
            XObject_disconnect(oldM,
                XSignal(XAbstractItemModel_rowsInserted_signal),
                (XObject*)self, xtv_spanRowsInsertedSlot);
            XObject_disconnect(oldM,
                XSignal(XAbstractItemModel_columnsInserted_signal),
                (XObject*)self, xtv_spanColumnsInsertedSlot);
            XObject_disconnect(oldM,
                XSignal(XAbstractItemModel_rowsRemoved_signal),
                (XObject*)self, xtv_spanRowsRemovedSlot);
            XObject_disconnect(oldM,
                XSignal(XAbstractItemModel_columnsRemoved_signal),
                (XObject*)self, xtv_spanColumnsRemovedSlot);
        }
        if (model) {
            XObject* m = (XObject*)model;
            XObject_connect(m,
                XSignal(XAbstractItemModel_dataChanged_signal),
                (XObject*)self, xtv_modelHeightSourceSlot,
                XConnectionType_Direct);
            XObject_connect(m,
                XSignal(XAbstractItemModel_rowsInserted_signal),
                (XObject*)self, xtv_modelHeightSourceSlot,
                XConnectionType_Direct);
            XObject_connect(m,
                XSignal(XAbstractItemModel_rowsRemoved_signal),
                (XObject*)self, xtv_modelHeightSourceSlot,
                XConnectionType_Direct);
            XObject_connect(m,
                XSignal(XAbstractItemModel_modelReset_signal),
                (XObject*)self, xtv_modelHeightSourceSlot,
                XConnectionType_Direct);
            /* [TABLESPAN 2026-12-10] Qt setModel 给**新**模型接 span 维护
             * 四连接（qtableview.cpp:1272-1281）：后置信号
             * rowsInserted/columnsInserted/rowsRemoved/columnsRemoved，
             * 槽体 QTableViewPrivate::updateSpanInsertedRows/…/
             * updateSpanRemovedColumns（:978-1012）→ QSpanCollection::
             * updateInsertedRows/…（:185/:231/:310/:435）。
             * **只挂裸视图**：派生宿主（XTableWidget）在自己的插删行列
             * 入口已经直接调 XTableView_shiftSpansForInsert/Delete
             * （P0-32，XTableWidget.c:2630/:2659/:2691/:2736），且宿主的
             * 内建模型挂在 base 视图上（XTableWidget.c:2230）⇒ 宿主上再接
             * 本组信号会把同一次插删平移两次（setDimension 也发射后置
             * 信号）。Qt 只有模型信号一条路；本库宿主/裸视图双机制并存
             * 的现状下，信号路只服务裸视图（与 xtv_updateScrollRanges、
             * xtv_autoRowHeightEx 的裸视图闸同款）。 */
            if (xtv_isBareTableView(self)) {
                XObject_connect(m,
                    XSignal(XAbstractItemModel_rowsInserted_signal),
                    (XObject*)self, xtv_spanRowsInsertedSlot,
                    XConnectionType_Direct);
                XObject_connect(m,
                    XSignal(XAbstractItemModel_columnsInserted_signal),
                    (XObject*)self, xtv_spanColumnsInsertedSlot,
                    XConnectionType_Direct);
                XObject_connect(m,
                    XSignal(XAbstractItemModel_rowsRemoved_signal),
                    (XObject*)self, xtv_spanRowsRemovedSlot,
                    XConnectionType_Direct);
                XObject_connect(m,
                    XSignal(XAbstractItemModel_columnsRemoved_signal),
                    (XObject*)self, xtv_spanColumnsRemovedSlot,
                    XConnectionType_Direct);
            }
        }
    }
    xtv_autoHeightsInvalidate(self);
}

/** @brief [GAP-07] setRootIndex 虚槽覆写（对标 QTableView::setRootIndex,
 *         qtableview.cpp:1292-1302）。
 *  @details Qt 顺序：① 同根早退（仅 viewport update）；② verticalHeader
 *           ->setRootIndex；③ horizontalHeader->setRootIndex；④ 基类。
 *           本库表头是 XWidget 派生、不继承 XAbstractItemView，无自身
 *           root 字段，段数在视图侧下发（XHeaderView_setCount）——等价于
 *           Qt 表头 `rowCount(root)/columnCount(root)` 重建段的效果。
 *
 *           模型归属校验：Qt `index.model() != d->model` 时告警返回
 *           （qabstractitemview.cpp:1166-1169）；本库以 (row,col) 承载根，
 *           越界坐标按「无效根」回落全量（与 XComboBox 同口径，不告警）。
 *
 *           设根后可见行数变化 ⇒ 同步三件套：双表头段数 + 滚动范围 +
 *           自动行高缓存作废 + 视口重绘；无根时逐项回落全量，保证既有
 *           表格/HSF 零漂移。 */
static void VXTableView_setRootIndex(XAbstractItemView* view, int row, int col)
{
    XTableView* self = (XTableView*)view;
    int oldRow;
    int oldCol;
    int rows;
    int cols;
    if (!self) return;
    XAbstractItemView_rootIndex(view, &oldRow, &oldCol);
    if (oldRow == row && oldCol == col) {
        /* Qt 同根早退：只 viewport update（本库整体 update 即可）。 */
        XWidget_update((XWidget*)self);
        return;
    }
    /* ④ 先走基类存根（含 reset 的 (-1,-1) 复位口径）， homolog Qt 末尾调基类；
     *   本库表头段数依赖已存的根，故先存后算（顺序与 Qt 表头先行的差异
     *   仅在表头自身 root 字段，本库无该字段，等价）。 */
    XClass_Parent(XAbstractItemView, EXAbstractItemView_SetRootIndex,
                  void (*)(XAbstractItemView*, int, int))(view, row, col);
    /* ②③ 双表头段数按新根重设（对齐 QHeaderView::modelSectionCount）。 */
    rows = xtv_effectiveRows(self);
    cols = xtv_effectiveCols(self);
    if (self->m_verticalHeader)
        XHeaderView_setCount(self->m_verticalHeader, rows);
    if (self->m_horizontalHeader)
        XHeaderView_setCount(self->m_horizontalHeader, cols);
    /* 行头自动宽随可见行数变化（最大行号文本宽）。 */
    if (self->m_vHeaderVisible && self->m_vHeaderAutoW) {
        int oldW = (int)self->m_vHeaderWidth;
        xtv_updateVHeaderWidth(self);
        if ((int)self->m_vHeaderWidth != oldW)
            xtv_vHeaderGeometryChanged(self, oldW);
    }
    /* 隐藏表覆盖新可见行数 + 滚动范围 + 自动行高缓存作废 + 重绘。 */
    xtv_syncHiddenTables(self);
    xtv_updateScrollRanges(self);
    xtv_autoHeightsInvalidate(self);
    XWidget_update((XWidget*)self);
}

/** @brief 选择模型 destroyed → 清双表头借用指针（仅当表头仍指向它）。
 *  @details 〔2026-12-03 Qt 6.8 setModel 对齐〕`setModel` 对模型 destroyed
 *           连接了 `选择模型->deleteLater`（qabstractitemview.cpp:766-767）
 *           ⇒ 选择模型可能先于视图析构；Qt 表头以 QPointer 存该指针
 *           （qabstractitemview_p.h:333）自动置空，本库表头是裸借用指针 ⇒
 *           在此显式清空，防 paintSection 悬垂读取。
 *           载荷 = 被析构模型自身；只在仍是表头当前指针时清（换挂后旧模型
 *           析构不得清新指针）。 */
static void xtv_selModelDestroyedSlot(XObject* receiver, XVarList* args)
{
    XTableView* self = (XTableView*)receiver;
    XObject* obj = NULL;
    if (!self) return;
    if (args) {
        XVarList_args_1(args, XObject*, obj_);
        obj = (XObject*)obj_;
    }
    if (self->m_horizontalHeader &&
        (XObject*)XHeaderView_selectionModel(self->m_horizontalHeader) == obj)
        XHeaderView_setSelectionModel(self->m_horizontalHeader, NULL);
    if (self->m_verticalHeader &&
        (XObject*)XHeaderView_selectionModel(self->m_verticalHeader) == obj)
        XHeaderView_setSelectionModel(self->m_verticalHeader, NULL);
}

/** @brief setSelectionModel 虚槽覆写：选择模型同步下发双表头。
 *  @details 对标 Qt 6.8 `QTableView::setSelectionModel`（qtableview.cpp:
 *           1318-1329）：
 *           ```
 *           d->verticalHeader->setSelectionModel(selectionModel);
 *           d->horizontalHeader->setSelectionModel(selectionModel);
 *           QAbstractItemView::setSelectionModel(selectionModel);
 *           ```
 *           本框架表头为 XWidget 派生（不继承视图），选择模型以**借用**
 *           指针登记（XHeaderView_setSelectionModel）——paintSection 的
 *           highlightSections 状态位据此读取（qheaderview.cpp:2860-2878）。
 *           **登记次序取「先清、链基类、后登记」**：〔2026-12-03 Qt 6.8
 *           对齐〕基类换挂时**不删**旧模型（旧模型作为视图 QObject 子对象/
 *           外部借用对象继续存活，qabstractitemview.cpp:806-812），但基类
 *           收口会按 Qt :824-826 回调 currentChanged/selectionChanged，且
 *           派生桥/表头都只应指向**最终确定**的选择模型 ⇒ 链基类前先把双
 *           表头指针清空（表头只存指针、不解引用，「无选择模型」即 Qt 独立
 *           表头的缺省口径），收口后再登记 `view->m_selectionModel`（采纳
 *           新入参；拒收/NULL 时是原模型）。
 *           Qt 原文是链基类**之前**登记入参，本库改为收口后登记，最终状态
 *           与 Qt 一致。
 *  @param view 目标视图（恒为 XTableView/XTableWidget 实例）。
 *  @param selectionModel 新选择模型（借用；须已绑定视图模型；NULL = 无效
 *         入参 ⇒ 基类保持原模型）。
 *  @note 〔2026-11-25 G3a〕基类收口现在按 Qt :824-826 回调
 *        currentChanged/selectionChanged ⇒ 本覆写回到最后须让双表头
 *        **重绘一次**：基类回调发生在双表头登记新指针**之前**（回调时
 *        表头仍持旧指针，见 VXTableView_currentChanged 的失效只对旧数据
 *        有效），登记完成后按 highlightSections 失效双表头，令预置选区的
 *        外部选择模型在换挂当拍即呈高亮（qheaderview.cpp:2872-2878）。 */
static void VXTableView_setSelectionModel(XAbstractItemView* view,
                                          XItemSelectionModel* selectionModel)
{
    XTableView* self = (XTableView*)view;
    if (self && view->m_selectionModel != selectionModel) {
        /* 链基类前清表头借用指针：基类收口按 Qt :824-826 回调会先于本函数
         * 末尾的重新登记发生，表头在回调期间应处于「无选择模型」而不是
         * 旧模型的悬空/过期口径（旧模型本身仍存活——换挂不再删除它）。 */
        if (self->m_horizontalHeader)
            XHeaderView_setSelectionModel(self->m_horizontalHeader, NULL);
        if (self->m_verticalHeader)
            XHeaderView_setSelectionModel(self->m_verticalHeader, NULL);
    }
    XClass_Parent(XAbstractItemView, EXAbstractItemView_SetSelectionModel,
                  void (*)(XAbstractItemView*,
                           XItemSelectionModel*))(view, selectionModel);
    if (!self) return;
    /* 基类收口后 m_selectionModel 恒非空（采纳新入参；拒收/NULL 时保持原
     * 模型）⇒ 双表头登记同一借用指针。表头不拥有、不释放。 */
    if (self->m_horizontalHeader) {
        XHeaderView_setSelectionModel(self->m_horizontalHeader,
                                      view->m_selectionModel);
        if (XHeaderView_highlightSections(self->m_horizontalHeader))
            XWidget_update((XWidget*)self->m_horizontalHeader);
    }
    if (self->m_verticalHeader) {
        XHeaderView_setSelectionModel(self->m_verticalHeader,
                                      view->m_selectionModel);
        if (XHeaderView_highlightSections(self->m_verticalHeader))
            XWidget_update((XWidget*)self->m_verticalHeader);
    }
    /* 选择模型先于视图析构时（模型 destroyed → deleteLater，Qt
     * qabstractitemview.cpp:766-767）清双表头裸借用指针（Unique 防重复）。 */
    if (view->m_selectionModel) {
        (void)XObject_connect((XObject*)view->m_selectionModel,
                              XSignal(XObject_destroyed_signal),
                              (XObject*)self, xtv_selModelDestroyedSlot,
                              (XConnectionType)(XConnectionType_Direct |
                                                XConnectionType_Unique));
    }
}

/** @brief 把视口当前宽推给内建水平表头的 stretchLastSection 引擎
 *         （K-73b 2026-11-14；裸 XTableView 无 XTableWidget 宿主 ⇒
 *         没人替它推，引擎因视口长未推送（<0）永不跑）。
 *  @details 对标 Qt 6.8：QTableView::updateGeometries 以**视口几何**为
 *           事实源摆水平表头（`d->horizontalHeader->setGeometry(vg.left(),
 *           horizontalTop, vg.width(), height)`，vg=视口几何，
 *           qtableview.cpp:2301,2309）；本表头是隐藏子件（表头带由
 *           派生视图自绘），以推送承载同一事实。
 *           走 XHeaderView_syncViewportLength 的同值闸：长度没变不重排。
 *           @note 派生宿主（XTableWidget）的可用长要再扣行号列宽，由
 *           宿主自己的推送点（xtw_pushStretchViewport / 宿主视口事件
 *           覆写）维护——本函数只在**裸视图**（类表恰为本类）生效，
 *           宿主实例直接跳过，避免把宿主可用长抬高一个行号带。 */
static void xtv_pushBareViewportLen(XTableView* self)
{
    XHeaderView* hh;
    int avail;
    if (!self) return;
    hh = self->m_horizontalHeader;
    if (!hh) return;
    if (XClassGetVtable((XClass*)self) != XTableView_class_init())
        return; /* 派生宿主：可用长语义归宿主（见 @note）。 */
    /* [B7 2026-11-18] 列布局可用长 = 视口宽 − 行头区宽（Qt 的
     * viewportMargins 左边距就是垂直表头宽，qtableview.cpp:2279-2293）；
     * 行头隐藏时宽 0，与改前逐位一致。 */
    avail = XWidget_width(XAbstractScrollArea_viewport(
                (XAbstractScrollArea*)&self->m_base)) - xtv_vHeaderW(self);
    if (avail < 0) avail = 0;
    XHeaderView_syncViewportLength(hh, avail);
}

static void VXTableView_resizeEvent(XWidget* self, XEvent* event)
{
    XTableView* tv = (XTableView*)self;
    if (!tv) return;
    /* 先落父链几何（XAbstractItemView 无覆写 ⇒ 回落 XAbstractScrollArea
     * 的 layout+updateScrollBars，视口矩形/滚动条显隐先收敛），再以
     * **收敛后的视口宽**推引擎（对标 Qt resizeEvent ⇒ updateGeometries
     * ⇒ 表头几何=视口宽，qabstractitemview.cpp:2588-2592）。 */
    XClass_Parent(XAbstractItemView, EXWidget_ResizeEvent,
                  XWidgetEventSlot)(self, event);
    xtv_pushBareViewportLen(tv);
}

/** @brief 视口事件覆写（K-73b 2026-11-14，与 XTableWidget 的 K-73a 钩
 *         同一承接口径）：滚动条显隐等**不带视图 resize** 的视口几何
 *         变化（策略切换/视口边距）改变视口宽时重推。
 *  @details Qt 里表头几何事实源就是视口几何（QTableView::updateGeometries
 *           qtableview.cpp:2301,2309）；视口事件经本区 init 装的过滤器
 *           进 EXAbstractScrollArea_ViewportEvent 虚槽。派生宿主（如有
 *           覆写）以自己的可用长语义接管本槽，本缺省只在裸视图生效
 *           （xtv_pushBareViewportLen 的类表闸）。其余视口事件不消费
 *           （false 照旧沿父链派发）。 */
static bool VXTableView_viewportEvent(XAbstractScrollArea* self,
                                      XEvent* event)
{
    if (!self) return false;
    if (event && XEvent_type(event) == XEVENT_TYPE_RESIZE)
        xtv_pushBareViewportLen((XTableView*)self);
    return false;
}

void XTableView_setColumnWidth(XTableView* self, int column, int width)
{
    int old = 0;
    int applied = width;
    if (!self || column < 0 || width < 0) return;
    if (column >= self->m_colCapacity) {
        int cap = self->m_colCapacity > 0 ? self->m_colCapacity : 4;
        int* w;
        while (cap <= column) cap *= 2;
        w = (int*)XRealloc_System(self->m_colWidths,
                                  sizeof(int) * (size_t)cap);
        if (!w) return;
        self->m_colWidths = w;
        self->m_colCapacity = cap;
    } else {
        old = self->m_colWidths[column]; /* 扩容新槽未初始化，基准取 0。 */
    }
    /* 对齐 Qt 6.8 QTableView::setColumnWidth（qtableview.cpp:2647-2651）：
     * 直接转发 horizontalHeader()->resizeSection()，**段尺寸是事实源**。
     * resizeSection 会把 >0 的尺寸钳制到
     * [minimumSectionSize, maximumSectionSize]（Qt 6.8.0 实测：
     * setColumnWidth(0,10) ⇒ columnWidth(0)==40），故必须**回读**钳制后
     * 的段尺寸再写视图数组——否则数组与表头几何分叉（绘制/命中用数组、
     * 滚动与列宽查询用表头）。 */
    if (self->m_horizontalHeader) {
        XHeaderView* hh = self->m_horizontalHeader;
        if (column >= XHeaderView_count(hh))
            XHeaderView_setCount(hh, column + 1);
        XHeaderView_resizeSection(hh, column, width);
        if (!XHeaderView_isSectionHidden(hh, column)) {
            int s = XHeaderView_sectionSize(hh, column);
            if (s >= 0) applied = s;
        }
    }
    /* [根修 2026-10-15] 列宽变更差量同步滚动内容宽：此前只写视图列宽
     * 数组，m_contentWidth 滞留旧值——外层「表随视口」按新视口均分列
     * 宽后，旧内容宽与新视口错位，AsNeeded 误亮双条（Modbus 主站页
     * 实测 tblContent=1071 > 视口 776）。按单列差量递推，与派生层
     * （XTableWidget 表头带+Σ列宽）的内容宽口径天然一致、互不覆盖。 */
    self->m_colWidths[column] = applied;
    if (old != applied) {
        XAbstractScrollArea* area = (XAbstractScrollArea*)&self->m_base;
        /* [Qt 对齐 2026-11-18] 无表头路径也要让 wordWrap 自动行高失效
         * （有表头时 sectionResized 槽已置脏；此处覆盖裸数组分支，
         * 置脏 O(1) 幂等）。 */
        xtv_autoHeightsInvalidate(self);
        XAbstractScrollArea_setContentSize(
            area, area->m_contentWidth + (applied - old),
            area->m_contentHeight);
        /* [对齐 Qt 2026-11-03] 列宽变化 ⇒ 水平 ScrollPerItem 的 singleStep 更新。 */
        XAbstractItemView_syncScrollSteps(&self->m_base);
        /* [K-73b 2026-11-14] 此处**不**推视口长：内容宽变化只会翻转
         * 水平条（decideBars 的 showV 只看内容高，qabstractscrollarea.c
         * xasa_decideBars），视口**宽**不变 ⇒ 推送是同值闸 no-op；而
         * 派生宿主（XTableWidget）的可用长还要扣行号列宽，在此推裸
         * 视口宽会把宿主的正确值抬高一个行号带（末段误差一个条宽）。
         * 列宽变化本身的引擎触发由表头侧 resizeSection 尾钩承载。 */
    }
}

int XTableView_columnWidth(const XTableView* self, int column)
{
    /* 对齐 Qt columnWidth → horizontalHeader()->sectionSize()：header
     * 在则段尺寸为准（段数未覆盖时 Qt 回落 defaultSectionSize；本框架
     * header 段表由列数变更同步驱动，未同步阶段回落视图数组）。 */
    if (self && self->m_horizontalHeader &&
        column >= 0 &&
        column < XHeaderView_count(self->m_horizontalHeader))
        return XHeaderView_sectionSize(self->m_horizontalHeader, column);
    if (!self || column < 0 || column >= self->m_colCapacity ||
        !self->m_colWidths)
        return XTV_DEFAULT_COL_WIDTH;
    return self->m_colWidths[column];
}

void XTableView_setRowHeight(XTableView* self, int row, int height)
{
    int applied = height;
    if (!self || row < 0) return;
    /* 对齐 Qt 6.8 QTableView::setRowHeight（qtableview.cpp:2600-2604）：
     * verticalHeader->resizeSection(row, height)。resizeSection 只拒绝
     * <0 与 >1048575，>0 会钳制到 [minimumSectionSize, maximumSectionSize]
     * （Qt 6.8.0 实测 setRowHeight(0,10) ⇒ rowHeight(0)==21），故回读
     * 段尺寸再写覆写表，避免数组与表头几何分叉。height==0 是合法的
     * 真 0 高行（resizeSection 对 0 原样存储，见 XHeaderView.c gap 155）；
     * 仅负值忽略——[Qt 对齐 2026-11-18] 此前 0 被"未覆写"哨兵吞掉
     * （rowHeight 恒回落缺省），哨兵已改 -1，0 高行全路径生效。 */
    if (height < 0) return;
    if (self->m_verticalHeader) {
        XHeaderView* vh = self->m_verticalHeader;
        if (row >= XHeaderView_count(vh)) XHeaderView_setCount(vh, row + 1);
        XHeaderView_resizeSection(vh, row, height);
        if (!XHeaderView_isSectionHidden(vh, row)) {
            int s = XHeaderView_sectionSize(vh, row);
            if (s >= 0) applied = s;
        }
    }
    if (!xtv_ensureRowHeights(self, row + 1)) return;
    /* [2026-11-25 H2] 写入前显式边界门：计数是 int 后 count>row 恒成立，
     * 但保留此门作为「容量表与下标同源」的硬约束（旧钳制期正是这里越界）。 */
    if (!self->m_rowHeights || row >= self->m_rowHeightCount) return;
    self->m_rowHeights[row] =
        (int16_t)(applied > 0x7FFF ? 0x7FFF : applied);
    /* [对齐 Qt 2026-11-03] 行高变化 ⇒ ScrollPerItem 的 singleStep 随之更新。 */
    XAbstractItemView_syncScrollSteps(&self->m_base);
    XWidget_update((XWidget*)self);
}

int XTableView_rowHeight(const XTableView* self, int row)
{
    /* 对齐 Qt 6.8 QTableView::rowHeight（qtableview.cpp:2611-2615）：
     * verticalHeader->sectionSize(row)。**隐藏段返回 0**（Qt 6.8.0 实测
     * setRowHidden(1,true) 后 rowHeight(1)==0；本机 QTableWidget 同值），
     * 覆写表只在段可见时参与（gap 168）。
     * [TABLESPAN 2026-12-10] row<0 返 0：QHeaderView::sectionSize 对越界
     * 段恒返 0（qheaderview.cpp:604-606 `if (logicalIndex < 0 ||
     * logicalIndex >= count()) return 0;`），rowHeight 直传 ⇒ 负行号同
     * 值。旧行为负行号回落缺省高（24）。 */
    if (!self) return XTV_DEFAULT_ROW_HEIGHT;
    if (row < 0) return 0;
    if (XTableView_isRowHidden(self, row)) return 0;
    /* 覆写表 -1 值＝"未覆写"哨兵（数组扩容填 0xFF，见
     * xtv_ensureRowHeights），>= 0 即真覆写（含 0 高行——Qt 只拒负值，
     * qtableview.cpp:2600-2604）。 */
    if (row >= 0 && row < self->m_rowHeightCount && self->m_rowHeights &&
        self->m_rowHeights[row] >= 0)
        return self->m_rowHeights[row];
    /* [TABLEVIEW2 2026-12-10] 未覆写行恒回落缺省段高：Qt 6.8
     * QTableView::rowHeight = `d->verticalHeader->sectionSize(row)`
     * （qtableview.cpp:2611-2615）——段尺寸缺省值就是缺省行高，查询路径
     * **不**按内容测高，换行文本被裁剪/省略而行高不变。此前本入口在
     * wordWrap 时走 xtv_autoRowHeight 做隐式内容测高（任务书旧口径），
     * 与 Qt 不符；本批把隐式自动测高移出查询路径——只有显式
     * resizeRowToContents（bypass=true 的 xtv_autoRowHeightEx）才量内容
     * 并写逐行覆写，setWordWrap 仍置脏缓存供后续显式测高重算。const 查询
     * 不再写任何派生缓存。 */
    return xtv_defaultRowHeight(self);
}

/* ==================== 按内容调整（文本测量简化实现） ==================== */

/** @brief 测量指定列全部可见行单元格文本的最大像素宽。
 * @param self 目标视图。
 * @param column 列号。
 * @return 最大文本宽（空文本行按 0 计）；无模型或列号越界返回 -1。
 * @note 字体取视图当前字体（XWidget_font 深拷贝），用毕即释放；
 *       隐藏行不参与测算（对标 Qt 跳过隐藏行）。 */
static int xtv_measureColumnTextWidth(const XTableView* self, int column)
{
    XAbstractItemModel* model;
    XFont font;
    int rows;
    int row;
    int maxW = 0;
    if (!self) return -1;
    model = self->m_base.m_model;
    rows = model ? xtv_effectiveRows(self) : 0;
    if (!model || column < 0 || column >= xtv_effectiveCols(self)) return -1;
    font = XWidget_font((const XWidget*)self);
    for (row = 0; row < rows; ++row) {
        const char* text;
        int w;
        if (xtv_hiddenRaw(self->m_rowHidden, self->m_rowHiddenCount, row))
            continue; /* 隐藏行占高 0：不参与宽度测算。 */
        /* 〔SP-03〕可见行 → 根下子索引后取角色文本。 */
        text = XAbstractItemView_itemText(&self->m_base, row, column,
                                          XItemDataRole_DisplayRole);
        if (!text || !text[0]) continue;
        w = XPainter_textWidth(&font, text);
        if (w > maxW) maxW = w;
    }
    /* XClassDeinit 即 XClass_deinit_base 的别名，显式收窄基类指针。 */
    XClassDeinit((XClass*)&font);
    return maxW;
}

void XTableView_resizeColumnToContents(XTableView* self, int column)
{
    int content;
    if (!self) return;
    /* 行数变化生效入口：先同步隐藏状态表再跳过隐藏行测算。 */
    xtv_syncHiddenTables(self);
    content = xtv_measureColumnTextWidth(self, column);
    if (content < 0) return;
    /* [Qt 对齐 2026-11-18] 测算期间暂停 wordWrap 自动测高的副作用：
     * setColumnWidth→表头 sectionResized→更新滚动范围 若顺带逐行测高，
     * 会额外问一轮委托 SizeHint（既有调用计数契约 3→7 次实测），大表
     * 还会把一次列宽测算拖成整表测高。仅影响滚动范围用的行高取值，
     * 不改任何持久状态；下一次 paint 的 updateScrollRanges 会按新列宽
     * 重新测出真实内容高。 */
    self->m_autoHeightSuspend = 1;
    /* sizeHint 参与列宽测算（§B5）：逐行问委托 sizeHint，自定义委托返回的
     * 非零宽度取最大参与列宽（缺省委托返回 0 → 不干预，像素零漂移）。
     * 隐藏行跳过（对齐 Qt qtableview.cpp:2517-2524 `isSectionHidden` 跳过），
     * 与同函数上方 xtv_measureColumnTextWidth 的隐藏行口径一致。
     * 精度截断（resizeContentsPrecision）：Qt 用该值限制最多问多少行
     * （:2519 maximumProcessRows，缺省 1000）；本库无该属性，取同一缺省
     * 1000 作上限，避免大表 resize 由 O(文本测算) 退化成 O(行数 × 虚分派)。 */
    {
        XAbstractItemModel* model = self->m_base.m_model;
        XAbstractItemView* view = &self->m_base;
        int rows = model ? xtv_effectiveRows(self) : 0;
        int r;
        int processed = 0;
        for (r = 0; r < rows && processed < XTV_RESIZE_CONTENTS_PRECISION; ++r) {
            XItemDelegate* d;
            if (XTableView_isRowHidden(self, r)) continue;
            ++processed;
            d = XAbstractItemView_resolveDelegate(view, r, column);
            if (d) {
                XStyleOptionViewItem opt;
                XSize sh;
                /* 第二参 = 「本次绘制针对哪个元素」→ m_type：条目传
                 * XStyleCE_ItemViewItem（传 0 会落成 XStylePE_Frame）。 */
                XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
                opt.m_base.m_rect = (XRect){ 0, 0,
                    XTableView_columnWidth(self, column),
                    xtv_storedRowHeight(self, r) };
                sh = XItemDelegate_sizeHint_base(d, &opt, view, r, column);
                if (sh.width > content) content = sh.width;
            }
        }
    }
    /* [Qt 对齐 2026-11-22 / K-61 收口] Qt 的 resizeColumnToContents 是
     * `qMax(sizeHintForColumn(column), horizontalHeader->sectionSizeHint(column))`
     * 再 resizeSection（qtableview.cpp:3344-3350）。上面算出的 content 是
     * 单元格侧（文本宽 + 委托 SizeHint）贡献，这里补上**表头文本宽**一侧：
     * 直接复用 XHeaderView_sectionSizeHint（对标 QHeaderView::sectionSizeHint，
     * qheaderview.cpp:527-541），它已把表头文本（模型 headerData，含排序
     * 指示器、左右边距与 [min,max] 钳制）走样式 CT_HeaderSection 统一测算，
     * 不在本层手搓文本测量。两侧口径在此取最大。
     * 越界/无模型时 sectionSizeHint 返回 -1（同 Qt），不参与取最大；隐藏段
     * 返回 0 同样被 qMax 的自然语义忽略。 */
    {
        int width = content + 2 * XTV_CONTENT_HMARGIN;
        int headerW = self->m_horizontalHeader
            ? XHeaderView_sectionSizeHint(self->m_horizontalHeader, column)
            : -1;
        if (headerW > width) width = headerW;
        XTableView_setColumnWidth(self, column, width);
    }
    self->m_autoHeightSuspend = 0;
    /* 列宽变化已由 setColumnWidth/表头槽置脏；这里再推进一次保证
     * 「无表头 + 暂停期间未走 sectionResized」的路径也会重测。 */
    xtv_autoHeightsInvalidate(self);
    XWidget_update((XWidget*)self);
}

void XTableView_resizeColumnsToContents(XTableView* self)
{
    XAbstractItemModel* model;
    int cols;
    int col;
    if (!self) return;
    model = self->m_base.m_model;
    cols = model ? xtv_effectiveCols(self) : 0;
    for (col = 0; col < cols; ++col)
        XTableView_resizeColumnToContents(self, col);
}

void XTableView_resizeRowToContents(XTableView* self, int row)
{
    XAbstractItemModel* model;
    int height;
    int headerHint;
    if (!self) return;
    model = self->m_base.m_model;
    if (!model || row < 0 || row >= xtv_effectiveRows(self)) return;
    /* [Qt 对齐 2026-11-18] 与内容测高**同一入口**（bypass=true，wrap
     * 无关）：wrap 时按列宽换行后的内容高（XTextLayout），非 wrap 单行；
     * 委托 SizeHint/勾选框/装饰在 xtv_measureRowContentHeight 内一并取
     * 最大（Qt sizeHintForRow 的 max 口径，qtableview.cpp:2419-2441）。
     * 结果已含 2×VMARGIN，且不低于单行缺省行高（本视图的行高基线）。 */
    height = xtv_autoRowHeightEx(self, row, true);
    /* [TABLEVIEW2 2026-12-10] 对齐 Qt 6.8 QTableView::resizeRowToContents
     * （qtableview.cpp:3316-3320）：
     *   `resizeSection(row, qMax(sizeHintForRow(row),
     *                            verticalHeader->sectionSizeHint(row)))`。
     * ① 下限取**垂直表头**的 sectionSizeHint（对标 XHeaderView_sectionSizeHint
     *    / QHeaderView::sectionSizeHint，qheaderview.cpp:527-541）：隐藏段 0、
     *    越界/无模型 -1（qMax 自然忽略）、其余钳到 [min,max]；此前下限只取
     *    defaultRowHeight(24)，漏掉表头一侧（短文本行 Qt 仍会被表头 hint
     *    顶到 ≥minimumSectionSize）。② **恒写覆写**：Qt resizeSection 无
     *    条件调用，短内容不再早退保留「未覆写」态（旧行为早退使这类行
     *    rowHeight 仍走缺省）；无模型/越界由入口早退兜底，与 Qt 的
     *    sectionSizeHint(-1) 不改写语义一致。两处一并翻回 Qt 口径。 */
    headerHint = self->m_verticalHeader
        ? XHeaderView_sectionSizeHint(self->m_verticalHeader, row) : -1;
    if (headerHint > height) height = headerHint;
    XTableView_setRowHeight(self, row, height);
    XWidget_update((XWidget*)self);
}

void XTableView_resizeRowsToContents(XTableView* self)
{
    XAbstractItemModel* model;
    int rows;
    int row;
    if (!self) return;
    model = self->m_base.m_model;
    rows = model ? xtv_effectiveRows(self) : 0;
    /* [Qt 对齐 2026-11-18] 逐行 resize 期间暂停滚动范围的自动测高：
     * 每次 setRowHeight 都会更新滚动范围，若不暂停就是 O(行²) 的整表
     * 重复测高。显式测高（resizeRowToContents 的 xtv_autoRowHeightEx,
     * bypass=true）不受此位影响，所以逐行结果仍是换行内容高。 */
    self->m_autoHeightSuspend = 1;
    for (row = 0; row < rows; ++row)
        XTableView_resizeRowToContents(self, row);
    self->m_autoHeightSuspend = 0;
    xtv_updateScrollRanges(self);
}

void XTableView_setShowGrid(XTableView* self, bool show)
{
    int style;
    if (!self) return;
    /* 联动规则：showGrid == (gridStyle != NoGrid)。开启时若当前无风格
     * 则回落实线；关闭时风格统一置 NoGrid，镜像位随之同步。 */
    style = show ? (self->m_gridStyle != XTABLEVIEW_GRID_NO
                        ? self->m_gridStyle
                        : XTABLEVIEW_GRID_SOLID)
                 : XTABLEVIEW_GRID_NO;
    if (self->m_gridStyle == style && self->m_gridVisible == (show ? 1 : 0))
        return;
    self->m_gridStyle = style;
    self->m_gridVisible = show ? 1 : 0;
    XWidget_update((XWidget*)self);
}

bool XTableView_showGrid(const XTableView* self)
{ return self ? (self->m_gridVisible != 0) : true; }

void XTableView_setGridStyle(XTableView* self, int style)
{
    if (!self) return;
    /* [Qt 对齐 2026-11-18] 接受 Qt::PenStyle 全部 7 值（0..6，数值逐一
     * 对齐 XPainterPenStyle）；越界值忽略（枚举外无语义）。 */
    if (style < XTABLEVIEW_GRID_NO || style > XTABLEVIEW_GRID_CUSTOMDASH)
        return;
    if (self->m_gridStyle == style) return;
    self->m_gridStyle = style;
    self->m_gridVisible = (style != XTABLEVIEW_GRID_NO) ? 1 : 0;
    XWidget_update((XWidget*)self);
}

int XTableView_gridStyle(const XTableView* self)
{ return self ? self->m_gridStyle : XTABLEVIEW_GRID_SOLID; }

void XTableView_setWordWrap(XTableView* self, bool wrap)
{
    if (!self || self->m_wordWrap == wrap) return;
    self->m_wordWrap = wrap;
    /* [Qt 对齐 2026-11-18] 置位即令逐行自动测高缓存失效：
     * ① 开 ⇒ 未覆写行按列宽换行重测；② 关 ⇒ 自动测高整条路径旁路，
     * 行高回落单行缺省高（像素恢复，任务书验收 ②）。滚动范围/命中/
     * 绘制都读 XTableView_rowHeight，故同步一次内容高（Qt setWordWrap
     * 尾段请求 verticalHeader/horizontalHeader resizeSections，
     * qtableview.cpp:2829-2831 的同位动作）。 */
    xtv_autoHeightsInvalidate(self);
    XAbstractItemView_syncScrollSteps(&self->m_base);
    xtv_updateScrollRanges(self);
    XWidget_update((XWidget*)self);
}

bool XTableView_wordWrap(const XTableView* self)
{ return self ? self->m_wordWrap : false; }

void XTableView_setCornerButtonEnabled(XTableView* self, bool enable)
{
    /* [table-header 子控件化 2026-11-28] 开关真值 = 角按钮子控件的
     * enabled 位（Qt setCornerButtonEnabled = cornerWidget->setEnabled，
     * qtableview.cpp:2851-2855）：禁用只停响应/去 State_Enabled 位，
     * 不隐藏（子件照常绘制）。 */
    if (!self || self->m_cornerButton == enable) return;
    self->m_cornerButton = enable;
    if (self->m_cornerBtn)
        XWidget_setEnabled(self->m_cornerBtn, enable);
    XWidget_update((XWidget*)self);
}

bool XTableView_isCornerButtonEnabled(const XTableView* self)
{
    /* [L5055 2026-12-01] 对齐 Qt qtableview.cpp:2858-2861：getter =
     * `cornerWidget->isEnabled()`，读子件生效态而非存储位。子件 isEnabled
     * 沿父链并入视图启用态——视图 setEnabled(false) 经
     * XWidget_propagateEnabled（XWidget.c:1962-2010）下行把
     * XWidgetAttribute_Disabled 写进子件 ⇒ 视图禁用时本入口返回 false
     * （与 Qt 同口径；旧实现回读 m_cornerButton 存储位，视图整树禁用时
     * 仍报 true）。子件缺失（理论防御位）回落存储位。 */
    if (!self) return true;
    if (!self->m_cornerBtn) return self->m_cornerButton;
    return XWidget_isEnabled(self->m_cornerBtn);
}

/* ==================== 行头区（[B7 2026-11-18] 对标 verticalHeader 可见性/宽度） ==================== */

void XTableView_setVerticalHeaderVisible(XTableView* self, bool visible)
{
    uint32_t v;
    int oldW;
    if (!self) return;
    v = visible ? 1u : 0u;
    if (self->m_vHeaderVisible == v) return;
    oldW = xtv_vHeaderW(self);
    self->m_vHeaderVisible = v;
    if (v && self->m_vHeaderAutoW) xtv_updateVHeaderWidth(self);
    xtv_vHeaderGeometryChanged(self, oldW);
}

bool XTableView_isVerticalHeaderVisible(const XTableView* self)
{ return self ? self->m_vHeaderVisible != 0 : false; }

void XTableView_setVerticalHeaderWidth(XTableView* self, int width)
{
    int oldW;
    if (!self) return;
    oldW = xtv_vHeaderW(self);
    if (width <= 0) {
        self->m_vHeaderAutoW = 1;
        xtv_updateVHeaderWidth(self);
    } else {
        self->m_vHeaderAutoW = 0;
        self->m_vHeaderWidth = (uint16_t)(width > 0xFFFF ? 0xFFFF : width);
    }
    /* 隐藏时只记配置：不占宽 ⇒ 几何无需变化。 */
    if (self->m_vHeaderVisible)
        xtv_vHeaderGeometryChanged(self, oldW);
}

int XTableView_verticalHeaderWidth(const XTableView* self)
{ return xtv_vHeaderW(self); }

/* ==================== 排序（对标 QTableView sortingEnabled/sortByColumn） ==================== */

/** @brief 排序本体虚槽分派（缺省排模型；XTableWidget 覆写为条目矩阵
 *         排序——两份存储必须一起排，见 XTableView.h 槽位注）。 */
static void xtv_dispatchSortSlot(XTableView* self, int column, int order)
{
    void (*fn)(XTableView*, int, int);
    if (!self) return;
    fn = (void (*)(XTableView*, int, int))
        XVtableGetFunc(XClassGetVtable((XClass*)self),
                       EXTableView_SortByColumn, void*);
    if (fn)
        fn(self, column, order);
    else
        VXTableView_sortByColumn(self, column, order);
}

/** @brief 表头 sortIndicatorChanged → 排序虚槽（对标 Qt
 *         QTableViewPrivate::sortIndicatorChanged，qtableview.cpp:1018-1021
 *         的 model->sort(column, order)——排序本体走 EXTableView_SortByColumn
 *         虚槽，XTableWidget 覆写为条目矩阵排序）。
 *  @note 发射点 XHeaderView_setSortIndicator 只带 section 一个载荷
 *        （XHeaderView.c:1107-1108 的 xhv_emitInt），order 从表头当前值读
 *        ——此时表头字段已更新（同函数先写 m_sortIndicatorOrder 再发射）。 */
static void xtv_headerSortIndicatorChangedSlot(XObject* receiver,
                                               XVarList* args)
{
    XTableView* self = (XTableView*)receiver;
    int column = -1;
    int order = 0;
    if (!self) return;
    if (args) {
        XVarList_args_1(args, int, c_);
        column = c_;
    }
    if (column < -1) return;
    if (self->m_horizontalHeader)
        order = XHeaderView_sortIndicatorOrder(self->m_horizontalHeader);
    /* 指示器已就位 ⇒ 虚槽内 model->sort/sortItems 的指示器写入为同值
     * 早退，不会回环（XHeaderView_setSortIndicator 同值早退）。 */
    xtv_dispatchSortSlot(self, column, order);
    self->m_sortColumn = (int16_t)(column > 0x7FFF ? 0x7FFF : column);
    self->m_sortOrder = (int16_t)(order ? 1 : 0);
}

/** @brief 表头 sectionPressed → 选该列（Qt setSortingEnabled(false) 分支
 *         的 sectionPressed → selectColumn，qtableview.cpp:2752-2753）。 */
static void xtv_headerSectionPressedSlot(XObject* receiver, XVarList* args)
{
    XTableView* self = (XTableView*)receiver;
    int column = -1;
    if (!self || !args) return;
    XVarList_args_1(args, int, c_);
    column = c_;
    XTableView_selectColumn(self, column);
}

/** @brief 表头 sectionEntered → 选该列（Qt 同分支的 sectionEntered →
 *         d->selectColumn(column,false)，qtableview.cpp:2754-2755）。
 *  @details 〔2026-11-26 views-b〕此前误调公有入口
 *           `XTableView_selectColumn`（anchor=true ⇒ 每次悬停都重设锚，
 *           拖选不成区间）；Qt 走私有 `selectColumn(column,false)` 保留
 *           首击锚并用 ctrlDragSelectionFlag 延续。 */
static void xtv_headerSectionEnteredSlot(XObject* receiver, XVarList* args)
{
    XTableView* self = (XTableView*)receiver;
    int column = -1;
    if (!self || !args) return;
    XVarList_args_1(args, int, c_);
    column = c_;
    XTableView_selectColumn_2(self, column, false);
}

/** @brief 角按钮 clicked → selectAll（Qt 6.8.3 qtableview.cpp:596-598
 *  的 `cornerWidget clicked → QTableView::selectAll` 接线槽；连接在
 *  XTableView_init 构造角按钮子控件时建立）。 */
static void xtv_cornerClickedSlot(XObject* receiver, XVarList* args)
{
    (void)args;
    if (!receiver) return;
    XAbstractItemView_selectAll((XAbstractItemView*)receiver);
}

/** @brief 垂直表头 sectionPressed → 选该行（Qt setVerticalHeader 的
 *         sectionPressed→QTableView::selectRow 公有槽，qtableview.cpp:
 *         1432-1435：公有入口 ⇒ anchor=true，每次按压重设锚）。 */
static void xtv_vHeaderSectionPressedSlot(XObject* receiver, XVarList* args)
{
    XTableView* self = (XTableView*)receiver;
    int row = -1;
    if (!self || !args) return;
    XVarList_args_1(args, int, r_);
    row = r_;
    XTableView_selectRow(self, row);
}

/** @brief 垂直表头 sectionEntered → 选该行（Qt setVerticalHeader 的
 *         `sectionEntered → d->selectRow(row,false)` 拖选延续，
 *         qtableview.cpp:1438-1439）。 */
static void xtv_vHeaderSectionEnteredSlot(XObject* receiver, XVarList* args)
{
    XTableView* self = (XTableView*)receiver;
    int row = -1;
    if (!self || !args) return;
    XVarList_args_1(args, int, r_);
    row = r_;
    XTableView_selectRow_2(self, row, false);
}

/** @brief [TABLESPAN 2026-12-10] 水平表头 sectionHandleDoubleClicked →
 *         resizeColumnToContents（Qt setHorizontalHeader 的
 *         horHeaderConnections 第 4 条，qtableview.cpp:1392-1393：
 *         `connect(d->horizontalHeader, &QHeaderView::
 *         sectionHandleDoubleClicked, this, &QTableView::
 *         resizeColumnToContents)`——双击列宽手柄即按内容自适应该列）。 */
static void xtv_hHeaderHandleDoubleClickedSlot(XObject* receiver,
                                               XVarList* args)
{
    XTableView* self = (XTableView*)receiver;
    int column = -1;
    if (!self || !args) return;
    XVarList_args_1(args, int, s_);
    column = s_;
    XTableView_resizeColumnToContents(self, column);
}

/** @brief [TABLESPAN 2026-12-10] 垂直表头 sectionHandleDoubleClicked →
 *         resizeRowToContents（Qt setVerticalHeader 的
 *         verHeaderConnections 第 5 条，qtableview.cpp:1434-1435：
 *         `connect(d->verticalHeader, &QHeaderView::
 *         sectionHandleDoubleClicked, this, &QTableView::
 *         resizeRowToContents)`）。越界段号由 resize*ToContents 自身的
 *         越界早退兜底（resizeRowToContents 的 row >= effectiveRows、
 *         resizeColumnToContents 的测算 -1 分支）。 */
static void xtv_vHeaderHandleDoubleClickedSlot(XObject* receiver,
                                               XVarList* args)
{
    XTableView* self = (XTableView*)receiver;
    int row = -1;
    if (!self || !args) return;
    XVarList_args_1(args, int, r_);
    row = r_;
    XTableView_resizeRowToContents(self, row);
}

/** @brief 断开 setSortingEnabled 维护的三条动态表头接线（对标 Qt 断
 *         d->dynHorHeaderConnections；断开口径与 XObject_connect_1 一致）。 */
static void xtv_disconnectSortingConnections(XTableView* self)
{
    XHeaderView* hh;
    if (!self) return;
    hh = self->m_horizontalHeader;
    if (!hh) return;
    XObject_disconnect((XObject*)hh,
                         XSignal(XHeaderView_sortIndicatorChanged_signal),
                         (XObject*)self, xtv_headerSortIndicatorChangedSlot);
    XObject_disconnect((XObject*)hh,
                         XSignal(XHeaderView_sectionPressed_signal),
                         (XObject*)self, xtv_headerSectionPressedSlot);
    XObject_disconnect((XObject*)hh,
                         XSignal(XHeaderView_sectionEntered_signal),
                         (XObject*)self, xtv_headerSectionEnteredSlot);
}

void XTableView_setSortingEnabled(XTableView* self, bool enable)
{
    XHeaderView* hh;
    if (!self) return;
    hh = self->m_horizontalHeader;
    /* Qt 第一步：指示器显隐随开关（qtableview.cpp:2741）。 */
    if (hh) XHeaderView_setSortIndicatorShown(hh, enable);
    /* Qt 第二步：换接线前先断开全部动态连接。 */
    xtv_disconnectSortingConnections(self);
    if (enable) {
        /* Qt 第三步：**先**按当前指示段立即排序再接线/置位（Qt 源注释：
         * "sortByColumn has to be called before we connect or set the
         * sortingEnabled flag because otherwise it will not call sort on
         * the model"，qtableview.cpp:2742-2744），随后接
         * sortIndicatorChanged → 排序虚槽。 */
        XTableView_sortByColumn(
            self,
            hh ? XHeaderView_sortIndicatorSection(hh) : -1,
            hh ? XHeaderView_sortIndicatorOrder(hh) : 0);
        if (hh) {
            XObject_connect((XObject*)hh,
                              XSignal(XHeaderView_sortIndicatorChanged_signal),
                              (XObject*)self,
                              xtv_headerSortIndicatorChangedSlot,
                              XConnectionType_Direct);
        }
    } else if (hh) {
        /* Qt 关闭分支：点段选列（sectionPressed/Entered → selectColumn，
         * qtableview.cpp:2751-2756）。 */
        XObject_connect((XObject*)hh,
                          XSignal(XHeaderView_sectionPressed_signal),
                          (XObject*)self, xtv_headerSectionPressedSlot,
                          XConnectionType_Direct);
        XObject_connect((XObject*)hh,
                          XSignal(XHeaderView_sectionEntered_signal),
                          (XObject*)self, xtv_headerSectionEnteredSlot,
                          XConnectionType_Direct);
    }
    /* Qt 最后一步：置位（先于置位时 sortByColumn 才会真正排模型）。 */
    self->m_sortingEnabled = enable;
}

bool XTableView_isSortingEnabled(const XTableView* self)
{ return self ? self->m_sortingEnabled : false; }

/** @brief 排序本体虚槽缺省实现：排模型（对标 Qt sortByColumn 尾段的
 *         model->sort(column, order)；column < 0 由模型 sort 早退）。 */
static void VXTableView_sortByColumn(XTableView* self, int column, int order)
{
    if (!self) return;
    if (self->m_base.m_model)
        XAbstractItemModel_sort(self->m_base.m_model, column, order);
}

void XTableView_sortByColumn(XTableView* self, int column, int order)
{
    XHeaderView* hh;
    if (!self || column < -1) return;
    hh = self->m_horizontalHeader;
    /* 对标 Qt（qtableview.cpp:3379）：先落表头指示器（改变指示段会发
     * sortIndicatorChanged ⇒ 由接线触发排序；同值早退不发）。 */
    if (hh) XHeaderView_setSortIndicator(hh, column, order);
    /* 对标 Qt（:3382-3384）：排序未使能，或指示段与入参同段同序（说明
     * setSortIndicator 早退、不会触发信号）时立即排序。 */
    if (!self->m_sortingEnabled ||
        (hh && XHeaderView_sortIndicatorSection(hh) == column &&
         XHeaderView_sortIndicatorOrder(hh) == order)) {
        xtv_dispatchSortSlot(self, column, order);
    }
    self->m_sortColumn = (int16_t)(column > 0x7FFF ? 0x7FFF : column);
    self->m_sortOrder = (int16_t)(order ? 1 : 0);
}

/* ==================== 行/列选择（对标 QTableView::selectRow/selectColumn） ==================== */

/** @brief 两个可视矩形的并集包络（对标 QRect::operator|，qrect.h:558-566）。
 *  @details QRect 的空矩形判据是 `width() <= 0 || height() <= 0`，空矩形
 *           与任何矩形相并返回对方；本库 XRect 以宽高 <=0 表空。段移动后
 *           QTableViewPrivate::selectRow/selectColumn 用
 *           `visualRect(upper) | visualRect(lower)` 造出覆盖两端的视口矩形，
 *           再交 setSelection 按视觉序映射回逻辑段
 *           （qtableview.cpp:3520-3523 / :3567-3570）。 */
static XRect xtv_rectUnion(const XRect* a, const XRect* b)
{
    XRect out;
    int x1;
    int y1;
    int x2;
    int y2;
    out.x = 0;
    out.y = 0;
    out.width = 0;
    out.height = 0;
    if (!a || a->width <= 0 || a->height <= 0) {
        if (b) out = *b;
        return out;
    }
    if (!b || b->width <= 0 || b->height <= 0) return *a;
    x1 = a->x < b->x ? a->x : b->x;
    y1 = a->y < b->y ? a->y : b->y;
    x2 = (a->x + a->width) > (b->x + b->width) ? (a->x + a->width)
                                               : (b->x + b->width);
    y2 = (a->y + a->height) > (b->y + b->height) ? (a->y + a->height)
                                                 : (b->y + b->height);
    out.x = x1;
    out.y = y1;
    out.width = x2 - x1;
    out.height = y2 - y1;
    return out;
}

/** @brief 某行是否「整行选中」（用选择模型的 selectedRows 判）。
 *  @details 对齐 Qt qtableview.cpp:3509 的
 *           `verticalHeader->selectionModel()->selectedRows(column)
 *            .contains(index)`：QItemSelectionModel::selectedRows 只列举
 *           「所有列都选中」的行（本仓 XItemSelectionModel_selectedRows
 *           同口径：逐行数满列才计入），故列号只作 Qt 签名承载体。
 */
static bool xtv_rowFullySelected(const XItemSelectionModel* sm, int row,
                                 int column)
{
    int n;
    int* rows;
    int i;
    bool selected = false;
    if (!sm || row < 0) return false;
    n = XItemSelectionModel_selectedRows(sm, column, NULL, 0);
    if (n <= 0) return false;
    rows = (int*)XMalloc(sizeof(int) * (size_t)n, XCLASS_DEFAULT_MEMORY_TYPE);
    if (!rows) return false;
    n = XItemSelectionModel_selectedRows(sm, column, rows, n);
    for (i = 0; i < n; ++i) {
        if (rows[i] == row) { selected = true; break; }
    }
    XFree(rows, XCLASS_DEFAULT_MEMORY_TYPE);
    return selected;
}

/** @brief 某列是否「整列选中」（selectedColumns 版；Qt :3556 同口径）。 */
static bool xtv_colFullySelected(const XItemSelectionModel* sm, int column,
                                 int row)
{
    int n;
    int* cols;
    int i;
    bool selected = false;
    if (!sm || column < 0) return false;
    n = XItemSelectionModel_selectedColumns(sm, row, NULL, 0);
    if (n <= 0) return false;
    cols = (int*)XMalloc(sizeof(int) * (size_t)n, XCLASS_DEFAULT_MEMORY_TYPE);
    if (!cols) return false;
    n = XItemSelectionModel_selectedColumns(sm, row, cols, n);
    for (i = 0; i < n; ++i) {
        if (cols[i] == column) { selected = true; break; }
    }
    XFree(cols, XCLASS_DEFAULT_MEMORY_TYPE);
    return selected;
}

void XTableView_selectRow(XTableView* self, int row)
{
    /* Qt 公有入口以 anchor=true 进入（qtableview.cpp:3247-3250
     * `d->selectRow(row, true)`）。 */
    XTableView_selectRow_2(self, row, true);
}

void XTableView_selectRow_2(XTableView* self, int row, bool anchor)
{
    XItemSelectionModel* sm;
    XAbstractItemModel* model;
    int command;
    int behavior;
    int mode;
    int column;
    int cols;
    int upper;
    int lower;
    int anchorRow;
    if (!self || row < 0) return;
    model = self->m_base.m_model;
    if (!model || row >= model->m_rows) return;
    behavior = (int)XAbstractItemView_selectionBehavior(&self->m_base);
    mode = (int)XAbstractItemView_selectionMode(&self->m_base);
    /* ① 行为闸（Qt qtableview.cpp:3485-3488）：SelectColumns 行为下
     * selectRow 无操作；SingleSelection + SelectItems 同样无操作。 */
    if (behavior == (int)XAbstractItemViewSelectionBehavior_SelectColumns ||
        (mode == (int)XAbstractItemViewSelectionMode_SingleSelection &&
         behavior == (int)XAbstractItemViewSelectionBehavior_SelectItems))
        return;
    /* 当前行随行定格（Qt :3490-3492 index(row, column)）。 */
    self->m_base.m_currentRow = row;
    sm = self->m_base.m_selectionModel;
    if (!sm) return;
    cols = model->m_cols;
    if (cols <= 0) return;
    /* 固定轴取**最左可见列**（Qt qtableview.cpp:3491
     * `horizontalHeader->logicalIndexAt(isRightToLeft() ? viewport->width() : 0)`）
     * ——不是当前列：当前列可能被滚出视口或用户点过非首列，Qt 仍以
     * 可见首列构造 index。RTL 时从左边缘换成右边缘（镜像取首可见列）。 */
    {
        XHeaderView* hh = XTableView_horizontalHeader(self);
        int at = 0;
        if (hh &&
            XWidget_layoutDirection((XWidget*)self) ==
                XWidgetLayoutDirection_RightToLeft) {
            XWidget* vp = XAbstractScrollArea_viewport(
                (XAbstractScrollArea*)self);
            at = vp ? XWidget_width(vp) : XWidget_width((XWidget*)self);
            if (at > 0) --at; /* logicalIndexAt 取半开区间内的像素 */
        }
        column = hh ? XHeaderView_logicalIndexAt(hh, at) : 0;
        if (column < 0) column = 0; /* 无可见段：Qt 得 -1，本仓收敛到 0 */
    }
    if (column >= cols) column = cols - 1;
    /* ② 选择命令（虚槽；Qt :3493 `q->selectionCommand(index)`）。
     * ——派生视图覆写 EXAbstractItemView_SelectionCommand 即改本分支。 */
    command = XAbstractItemView_selectionCommand(&self->m_base, row, column);
    /* 定当前项**不带命令**（Qt :3498
     * `selectionModel->setCurrentIndex(index, NoUpdate)`）——视图侧
     * setCurrentIndex 会施加一次选择命令，与下面的命令叠加会误清选区。
     * Qt 在这之前保存、之后恢复 currentSelectionStartIndex（:3495-3500，
     * 因为 currentChanged 可能改写锚）；本仓锚只在 selectRow/selectColumn
     * 内写 ⇒ 无需恢复。 */
    XItemSelectionModel_setCurrentIndex(
        sm, row, column, XItemSelectionModelSelectionFlag_NoUpdate);
    /* ③ 锚点（Qt :3502-3504）：`(anchor && !(command & Current)) ||
     * SingleSelection` 时重设锚。anchor=true（公有入口/首击）且命令不带
     * Current ⇒ 每次重设（故连续两次公有调用不产生区间）；anchor=false
     * （拖选延续，Qt 表头 sectionEntered → selectRow(row,false)，:1439）
     * 且非单选 ⇒ 锚保留 ⇒ 产生「锚..目标」区间。 */
    if ((anchor &&
         !(command & (int)XItemSelectionModelSelectionFlag_Current)) ||
        mode == (int)XAbstractItemViewSelectionMode_SingleSelection) {
        self->m_selAnchorRow = row; /* [F6] 完整 int，无 16 位截断。 */
        /* [F7] 锚点是**完整索引**（Qt currentSelectionStartIndex）：行选择
         * 同时记列（当前列），跨方向 anchor=false 延续时列锚才可用。 */
        self->m_selAnchorCol = column;
        self->m_selAnchorValid = true;
    }
    /* ④ Toggle 分支（Qt :3506-3513）：非单选且命令含 Toggle 时，首击
     * （anchor=true）用 selectedRows(column) 判该行是否已整行选中并记下
     * ctrlDragSelectionFlag（Deselect/Select）；拖选延续（anchor=false）
     * 复用该标志——Qt 原文只在 anchor 分支重算，拖动中不回判（否则拖回
     * 已选行会被误判成 Deselect）。清 Toggle 位、并入标志，非 anchor 补
     * Current（Current 让选择模型把本次区间当作「同一笔待固化选区」）。
     * ——selectedRows 的 Qt 同款生产消费点（qtableview.cpp:3509）。 */
    if (mode != (int)XAbstractItemViewSelectionMode_SingleSelection &&
        (command & (int)XItemSelectionModelSelectionFlag_Toggle)) {
        if (anchor) {
            self->m_ctrlDragSelectionFlag = (
                xtv_rowFullySelected(sm, row, column)
                    ? (int)XItemSelectionModelSelectionFlag_Deselect
                    : (int)XItemSelectionModelSelectionFlag_Select);
        }
        command &= ~(int)XItemSelectionModelSelectionFlag_Toggle;
        command |= (int)self->m_ctrlDragSelectionFlag;
        if (!anchor)
            command |= (int)XItemSelectionModelSelectionFlag_Current;
    }
    /* ⑤ 选区 = 锚与目标之间（Qt :3517-3524 upper/lower + Rows）。锚未建立
     * 时退化为目标自身（Qt 里无效锚 ⇒ 空选区；本仓避免负坐标区间，取
     * 等价的安全退化——真实路径 anchor=false 必跟在 anchor=true 之后）。
     * 〔2026-11-26 views-b〕垂直表头发生段移动后，逻辑行区间不再对应
     * 视觉连续区间：Qt 走 `setSelection(visualRect(upper) |
     * visualRect(lower), command | Rows)`，由 QTableView::setSelection
     * 的 verticalMoved 分支按视觉序映射回逻辑行
     * （qtableview.cpp:3520-3523 + :2087-2115）。 */
    anchorRow = self->m_selAnchorValid ? (int)self->m_selAnchorRow : row;
    upper = anchorRow < row ? anchorRow : row;
    lower = anchorRow < row ? row : anchorRow;
    if (self->m_verticalHeader &&
        XHeaderView_sectionsMoved(self->m_verticalHeader) && upper != lower) {
        XRect upperRect = XTableView_visualRect(self, upper, column);
        XRect lowerRect = XTableView_visualRect(self, lower, column);
        XRect box = xtv_rectUnion(&upperRect, &lowerRect);
        XAbstractItemView_setSelection_base(
            &self->m_base, box.x, box.y, box.width, box.height,
            command | (int)XItemSelectionModelSelectionFlag_Rows);
    } else {
        XItemSelectionModel_selectSelection(
            sm, upper, 0, lower, cols - 1,
            command | (int)XItemSelectionModelSelectionFlag_Rows);
    }
    /* [B26 2026-11-23] 选区变了就重绘（表头带与单元格高亮跟随）。 */
    XWidget_update((XWidget*)self);
}

void XTableView_selectColumn(XTableView* self, int column)
{
    /* Qt 公有入口以 anchor=true 进入（qtableview.cpp:3259-3262
     * `d->selectColumn(column, true)`）。 */
    XTableView_selectColumn_2(self, column, true);
}

void XTableView_selectColumn_2(XTableView* self, int column, bool anchor)
{
    XItemSelectionModel* sm;
    XAbstractItemModel* model;
    int command;
    int behavior;
    int mode;
    int row;
    int rows;
    int left;
    int right;
    int anchorCol;
    if (!self || column < 0) return;
    model = self->m_base.m_model;
    if (!model || column >= model->m_cols) return;
    behavior = (int)XAbstractItemView_selectionBehavior(&self->m_base);
    mode = (int)XAbstractItemView_selectionMode(&self->m_base);
    /* ① 行为闸（Qt qtableview.cpp:3532-3535 对称面）。 */
    if (behavior == (int)XAbstractItemViewSelectionBehavior_SelectRows ||
        (mode == (int)XAbstractItemViewSelectionMode_SingleSelection &&
         behavior == (int)XAbstractItemViewSelectionBehavior_SelectItems))
        return;
    self->m_base.m_currentColumn = column;
    sm = self->m_base.m_selectionModel;
    if (!sm) return;
    rows = model->m_rows;
    if (rows <= 0) return;
    /* 固定轴取**最上可见行**（Qt qtableview.cpp:3538
     * `verticalHeader->logicalIndexAt(0)`）——不是当前行（当前行可能已滚出
     * 视口）。垂直表头不随 RTL 镜像（Qt 同）。 */
    {
        XHeaderView* vh = XTableView_verticalHeader(self);
        row = vh ? XHeaderView_logicalIndexAt(vh, 0) : 0;
        if (row < 0) row = 0; /* 无可见段：Qt 得 -1，本仓收敛到 0 */
    }
    if (row >= rows) row = rows - 1;
    /* ② 选择命令（虚槽；Qt :3540）。 */
    command = XAbstractItemView_selectionCommand(&self->m_base, row, column);
    /* 定当前项不带命令（Qt :3545 NoUpdate；锚保存/恢复见 selectRow 注）。 */
    XItemSelectionModel_setCurrentIndex(
        sm, row, column, XItemSelectionModelSelectionFlag_NoUpdate);
    /* ③ 锚点（Qt :3549-3551：与 selectRow 对称，列向锚）。 */
    if ((anchor &&
         !(command & (int)XItemSelectionModelSelectionFlag_Current)) ||
        mode == (int)XAbstractItemViewSelectionMode_SingleSelection) {
        self->m_selAnchorCol = column; /* [F6] 完整 int。 */
        /* [F7] 同 selectRow：列选择同时记行（当前行）。 */
        self->m_selAnchorRow = row;
        self->m_selAnchorValid = true;
    }
    /* ④ Toggle 分支（Qt :3553-3562）：selectedColumns(row) 判整列命中。 */
    if (mode != (int)XAbstractItemViewSelectionMode_SingleSelection &&
        (command & (int)XItemSelectionModelSelectionFlag_Toggle)) {
        if (anchor) {
            self->m_ctrlDragSelectionFlag = (
                xtv_colFullySelected(sm, column, row)
                    ? (int)XItemSelectionModelSelectionFlag_Deselect
                    : (int)XItemSelectionModelSelectionFlag_Select);
        }
        command &= ~(int)XItemSelectionModelSelectionFlag_Toggle;
        command |= (int)self->m_ctrlDragSelectionFlag;
        if (!anchor)
            command |= (int)XItemSelectionModelSelectionFlag_Current;
    }
    /* ⑤ 选区 = 锚与目标之间（Qt :3564-3571 + Columns）。〔2026-11-26
     * views-b〕水平表头段移动后逻辑列区间不对应视觉连续区间：Qt 走
     * `setSelection(visualRect(left) | visualRect(right), command |
     * Columns)`，由 setSelection 的 horizontalMoved 分支按视觉序映射回
     * 逻辑列（qtableview.cpp:3567-3570 + :2087-2115）。 */
    anchorCol = self->m_selAnchorValid ? (int)self->m_selAnchorCol : column;
    left = anchorCol < column ? anchorCol : column;
    right = anchorCol < column ? column : anchorCol;
    if (self->m_horizontalHeader &&
        XHeaderView_sectionsMoved(self->m_horizontalHeader) && left != right) {
        XRect leftRect = XTableView_visualRect(self, row, left);
        XRect rightRect = XTableView_visualRect(self, row, right);
        XRect box = xtv_rectUnion(&leftRect, &rightRect);
        XAbstractItemView_setSelection_base(
            &self->m_base, box.x, box.y, box.width, box.height,
            command | (int)XItemSelectionModelSelectionFlag_Columns);
    } else {
        XItemSelectionModel_selectSelection(
            sm, 0, left, rows - 1, right,
            command | (int)XItemSelectionModelSelectionFlag_Columns);
    }
    /* [B26 2026-11-23] 同 selectRow：选区变化 ⇒ 重绘（表头高亮跟随）。 */
    XWidget_update((XWidget*)self);
}

/* ==================== 滚动偏移（对标 QTableView 视口滚动） ==================== */

/** @brief 读取滚动偏移（视口原点在内容坐标中的位置）。 */
static void xtv_scrollOffsets(const XTableView* tv, int* outX, int* outY)
{
    XScrollBar* vsb = XAbstractScrollArea_verticalScrollBar(
        (const XAbstractScrollArea*)&tv->m_base);
    XScrollBar* hsb = XAbstractScrollArea_horizontalScrollBar(
        (const XAbstractScrollArea*)&tv->m_base);
    if (outX) *outX = hsb ? XScrollBar_value(hsb) : 0;
    if (outY) *outY = vsb ? XScrollBar_value(vsb) : 0;
}

/** @brief 按内容尺寸维护滚动条范围（值变化才写，避免重绘回环）。 */
static void xtv_updateScrollRanges(XTableView* tv)
{
    XAbstractItemModel* model = tv->m_base.m_model;
    XScrollBar* vsb;
    XScrollBar* hsb;
    int rows = model ? xtv_effectiveRows(tv) : 0;
    int cols = model ? xtv_effectiveCols(tv) : 0;
    int i;
    int contentH = XTV_HEADER_H;
    int contentW = xtv_vHeaderW(tv); /* [B7] 行头区是内容宽的一部分
                                      * （Qt 里表头子控件占视口边距，滚动
                                      * 最大值等价于「行头宽+Σ列宽−视口宽」）。 */
    int vMax;
    int hMax;
    int viewW = XWidget_width((XWidget*)tv);
    int viewH = XWidget_height((XWidget*)tv);
    vsb = XAbstractScrollArea_verticalScrollBar(
        (const XAbstractScrollArea*)&tv->m_base);
    hsb = XAbstractScrollArea_horizontalScrollBar(
        (const XAbstractScrollArea*)&tv->m_base);
    /* [Qt 对齐 2026-11-18] 逐行取高（与 rowAt/rowViewportPosition/绘制
     * 同源——此前按全局 m_rowHeight 累计，逐行覆写/0 高行的内容高度
     * 与几何两套口径）。resize*ToContents 进行中只读「已存储行高」，
     * 避免列宽/行高调整内部顺带触发整表 wordWrap 自动测高（见
     * m_autoHeightSuspend 注释）。 */
    for (i = 0; i < rows; ++i) {
        if (xtv_hiddenRaw(tv->m_rowHidden, tv->m_rowHiddenCount, i))
            continue;
        contentH += tv->m_autoHeightSuspend
                        ? xtv_storedRowHeight(tv, i)
                        : XTableView_rowHeight(tv, i);
    }
    for (i = 0; i < cols; ++i) {
        if (xtv_hiddenRaw(tv->m_colHidden, tv->m_colHiddenCount, i))
            continue;
        contentW += XTableView_columnWidth(tv, i);
    }
    vMax = contentH > viewH ? contentH - viewH : 0;
    hMax = contentW > viewW ? contentW - viewW : 0;
    if (vsb && XScrollBar_maximum(vsb) != vMax)
        XScrollBar_setRange(vsb, 0, vMax);
    if (hsb && XScrollBar_maximum(hsb) != hMax)
        XScrollBar_setRange(hsb, 0, hMax);
}

/* ==================== 位置反查（行高/列宽/隐藏感知） ==================== */

/** [K-68 残留 a 2026-11-14] 逻辑列 → 视觉序：裸视图（几何/命中/绘制）
 *  唯一映射入口。@details 对标 Qt QTableView：列几何/命中/绘制全部经
 *  表头 visualIndex ↔ logicalIndex 换算——columnViewportPosition =
 *  horizontalHeader->sectionViewportPosition(logical)（qtableview.cpp:
 *  2621-2625）、columnAt = logicalIndexAt（:2636-2640，即 visualIndexAt
 *  + logicalIndex，qheaderview.cpp:585-591）、paintEvent 外层视觉序
 *  visualColumnIndex 后 logicalIndex 换算（:1600-1611）。映射事实源 =
 *  内建水平表头 m_visualToLogical（K-68 表头层 moveSection 真改映射；
 *  尺寸/隐藏仍按逻辑段存放），经 XHeaderView_visualIndex/logicalIndex
 *  公开接口取；表头缺席/段数失步（visualIndex 返回 -1）回落恒等映射
 *  （与派生 XTableWidget 的 xtw_logicalToVisual/xtw_visualToLogical
 *  同口径）。未拖拽时映射未建 ⇒ 表头接口本身恒等返回，与旧逻辑序
 *  逐位一致。 */
static int xtv_logicalToVisual(const XTableView* self, int col)
{
    int v;
    if (!self || col < 0) return -1;
    if (!self->m_horizontalHeader) return col;
    v = XHeaderView_visualIndex(self->m_horizontalHeader, col);
    return v >= 0 ? v : col;
}

/** @brief 视觉序 → 逻辑列（xtv_logicalToVisual 的反查；回落口径同上）。 */
static int xtv_visualToLogical(const XTableView* self, int visual)
{
    int col;
    if (!self || visual < 0) return -1;
    if (!self->m_horizontalHeader) return visual;
    col = XHeaderView_logicalIndex(self->m_horizontalHeader, visual);
    return col >= 0 ? col : visual;
}

/** @brief 逻辑行 → 视觉序（垂直表头映射；表头缺席/失步回落恒等）。
 *  @details 与列向 xtv_logicalToVisual 同口径：QTableView::setSelection
 *           的 verticalMoved 分支用 `visualRow()` 做逻辑→视觉换算
 *           （qtableview.cpp:2087-2115，QTableViewPrivate::visualRow 走
 *           verticalHeader->visualIndex）。 */
static int xtv_rowLogicalToVisual(const XTableView* self, int row)
{
    int v;
    if (!self || row < 0) return -1;
    if (!self->m_verticalHeader) return row;
    v = XHeaderView_visualIndex(self->m_verticalHeader, row);
    return v >= 0 ? v : row;
}

/** @brief 视觉序 → 逻辑行（xtv_rowLogicalToVisual 的反查；回落同上）。 */
static int xtv_rowVisualToLogical(const XTableView* self, int visual)
{
    int row;
    if (!self || visual < 0) return -1;
    if (!self->m_verticalHeader) return visual;
    row = XHeaderView_logicalIndex(self->m_verticalHeader, visual);
    return row >= 0 ? row : visual;
}

int XTableView_rowAt(const XTableView* self, int y)
{
    XAbstractItemModel* model;
    int rows;
    int row;
    int yAcc;
    int rh;
    if (!self) return -1;
    model = self->m_base.m_model;
    rows = model ? xtv_effectiveRows(self) : 0;
    if (y < 0 || rows <= 0) return -1;
    {
        int offX;
        int offY;
        xtv_scrollOffsets(self, &offX, &offY);
        y += offY; /* 视口坐标 → 内容坐标（此前命中不含滚动偏移）。 */
    }
    /* 与 indexAt 同一坐标系：扣除上方表头区高度。 */
    yAcc = y - XTV_HEADER_H;
    if (yAcc < 0) return -1;
    /* [缺陷根修 2026-11-05] 逐行取高（setRowHeight 覆写优先，回落默认
     * ——此前恒用全局 m_rowHeight/默认，与 columnAt 的逐列口径不一致：
     * 自定义行高下 rowAt 与 rowViewportPosition 互逆性破坏，apitest
     * 「隐藏行占高 0」段实锚 44≠50）。 */
    /* 隐藏行占高 0：累计可见高度后按各行实际高判定。 */
    for (row = 0; row < rows; ++row) {
        if (xtv_hiddenRaw(self->m_rowHidden, self->m_rowHiddenCount, row))
            continue;
        rh = XTableView_rowHeight(self, row);
        if (yAcc < rh) return row;
        yAcc -= rh;
    }
    return -1;
}

int XTableView_columnAt(const XTableView* self, int x)
{
    XAbstractItemModel* model;
    int cols;
    int v;
    int xAcc;
    if (!self) return -1;
    model = self->m_base.m_model;
    cols = model ? xtv_effectiveCols(self) : 0;
    if (x < 0 || cols <= 0) return -1;
    /* [B7 2026-11-18] 行头区不是数据列：命落行头带返回 -1（Qt 里该带
     * 属 verticalHeader 子控件，列命中链不经过它）。行头隐藏时宽 0，
     * 与改前逐位一致。 */
    if (x < xtv_vHeaderW(self)) return -1;
    {
        int offX;
        int offY;
        xtv_scrollOffsets(self, &offX, &offY);
        x += offX; /* 视口坐标 → 内容坐标。 */
    }
    /* [K-68 残留 a 2026-11-14] 命中与绘制同源：按**视觉序**遍历列段、
     * 命中返回**逻辑列**（对标 Qt QTableView::columnAt =
     * horizontalHeader->logicalIndexAt，qtableview.cpp:2636-2640 =
     * visualIndexAt + logicalIndex，qheaderview.cpp:585-591——拖拽换位
     * 后屏幕位置跟随视觉序，数据/信号仍按逻辑索引）。隐藏列占宽 0：
     * 直接跳过不参与累计。 */
    xAcc = xtv_vHeaderW(self); /* [B7] 内容坐标里列区自行头右缘起。 */
    for (v = 0; v < cols; ++v) {
        int col = xtv_visualToLogical(self, v);
        int w;
        if (col < 0 || col >= cols) continue;
        if (xtv_hiddenRaw(self->m_colHidden, self->m_colHiddenCount, col))
            continue;
        w = XTableView_columnWidth(self, col);
        if (x < xAcc + w) return col;
        xAcc += w;
    }
    return -1;
}

/* ==================== 行/列视口位置（表头区/隐藏感知） ==================== */

int XTableView_rowViewportPosition(const XTableView* self, int row)
{
    XAbstractItemModel* model;
    int rows;
    int i;
    int yAcc;
    int offX;
    int offY;
    if (!self || row < 0) return -1;
    model = self->m_base.m_model;
    rows = model ? xtv_effectiveRows(self) : 0;
    if (row >= rows) return -1;
    /* 与 rowAt 互逆：顶部内嵌表头区高度计入起点；隐藏行占高 0 跳过。
     * [缺陷根修 2026-11-05] 逐行取高（custom 覆写优先）——此前累计恒用
     * 全局行高，与 rowHeight(row) 查询/rowAt 判定不同源。
     * [B6 视觉序 2026-11-18] 对标 Qt `rowViewportPosition =
     * verticalHeader->sectionViewportPosition`（qtableview.cpp:2615-2619），
     * 再减垂直滚动偏移（sectionViewportPosition 的 sectionPosition −
     * headerOffset，qheaderview.cpp:645-656）——与 columnAt/rowAt 的
     * 「视口坐标入参」互为逆运算。视觉矩形不再二次减偏移（见 visualRect）。 */
    yAcc = XTV_HEADER_H;
    for (i = 0; i < row; ++i) {
        if (xtv_hiddenRaw(self->m_rowHidden, self->m_rowHiddenCount, i))
            continue;
        yAcc += XTableView_rowHeight(self, i);
    }
    xtv_scrollOffsets(self, &offX, &offY);
    (void)offX;
    return yAcc - offY;
}

int XTableView_columnViewportPosition(const XTableView* self, int column)
{
    XAbstractItemModel* model;
    int cols;
    int v;
    int xAcc;
    int selfVisual;
    int offX;
    int offY;
    if (!self || column < 0) return -1;
    model = self->m_base.m_model;
    cols = model ? xtv_effectiveCols(self) : 0;
    if (column >= cols) return -1;
    /* [K-68 残留 a 2026-11-14] 几何按**视觉序**定位：参数是**逻辑列**，
     * 返回其**视觉序位置**的 x 起点 = Σ（视觉序在本列之前的可见逻辑
     * 列宽）——对标 Qt QTableView::columnViewportPosition(logical) =
     * horizontalHeader->sectionViewportPosition(logical)
     * （qtableview.cpp:2621-2625；段几何按视觉序累加，qheaderview.cpp:
     * 625-633/3890-3898）。与 columnAt 互逆：无左侧垂直表头区，起点为
     * 0；隐藏列占宽 0 跳过。未拖拽时映射恒等 ⇒ 与旧逻辑序累加逐位
     * 一致。
     * [B6 视觉序 2026-11-18] 再减横向滚动偏移，补齐 Qt
     * sectionViewportPosition 的 headerOffset（qheaderview.cpp:645-656）；
     * 旧实现返回内容坐标（未减偏移），与 columnAt 的视口坐标入参
     * 不同域 ⇒ 横向滚动后 columnAt(columnViewportPosition(c)) 失配。
     * [B7 2026-11-18] 起点补行头区宽（隐藏为 0）：Qt 的列视口位置以
     * 垂直表头右缘为原点（updateGeometries 的 viewportMargins 左边距 =
     * 表头宽，qtableview.cpp:2279-2293）。 */
    xAcc = xtv_vHeaderW(self);
    selfVisual = xtv_logicalToVisual(self, column);
    for (v = 0; v < cols && v < selfVisual; ++v) {
        int col = xtv_visualToLogical(self, v);
        if (col < 0 || col >= cols) continue;
        if (xtv_hiddenRaw(self->m_colHidden, self->m_colHiddenCount, col))
            continue;
        xAcc += XTableView_columnWidth(self, col);
    }
    xtv_scrollOffsets(self, &offX, &offY);
    (void)offY;
    return xAcc - offX;
}

/* ==================== 视觉矩形（表头区/隐藏/行列宽高感知） ==================== */

XRect XTableView_visualRect(const XTableView* self, int row, int column)
{
    XRect r;
    XAbstractItemModel* model;
    int rows;
    int cols;
    r.x = 0;
    r.y = 0;
    r.width = 0;
    r.height = 0;
    if (!self || row < 0 || column < 0) return r;
    model = self->m_base.m_model;
    rows = model ? xtv_effectiveRows(self) : 0;
    cols = model ? xtv_effectiveCols(self) : 0;
    if (row >= rows || column >= cols) return r;
    /* 隐藏单元格不可见：行/列任一隐藏返回空矩形（对标 Qt）。 */
    if (xtv_hiddenRaw(self->m_rowHidden, self->m_rowHiddenCount, row))
        return r;
    if (xtv_hiddenRaw(self->m_colHidden, self->m_colHiddenCount, column))
        return r;
    /* 与 rowAt/columnAt 同一坐标系：位置查询已含滚动偏移（
     * [B6 视觉序 2026-11-18] rowViewportPosition/columnViewportPosition
     * 对齐 Qt sectionViewportPosition 的 offset 减法）、宽高取统一行高
     * 与列宽（行/列已判界，位置查询必为有效值）。 */
    r.x = XTableView_columnViewportPosition(self, column);
    r.y = XTableView_rowViewportPosition(self, row);
    r.width = XTableView_columnWidth(self, column);
    r.height = XTableView_rowHeight(self, row);
    /* [Qt 对齐 2026-11-22] QTableView::visualRect 的网格内缩
     * （qtableview.cpp:2872-2895 尾段）：
     *     const int i = showGrid() ? 1 : 0;
     *     return QRect(colp, rowp, colw - i, rowh - i);
     * 网格线独占 1px ⇒ showGrid 时可视区宽高各少 1。Qt 原式对 0 宽/高
     * 单元给出 -1（QRect 空矩形语义）；本库 XRect 以 0 表达空尺寸 ⇒
     * 下限钳到 0（不返回负宽高）。 */
    if (XTableView_showGrid(self)) {
        if (r.width > 0) --r.width;
        if (r.height > 0) --r.height;
    }
    return r;
}

/* ==================== 行/列隐藏 ==================== */

void XTableView_setRowHidden(XTableView* self, int row, bool hide)
{
    int vhCount;
    if (!self || row < 0) return;
    /* [TABLESPAN 2026-12-10] 对齐 QTableView::setRowHidden 的边界钳制
     * （qtableview.cpp:2680-2686）：`if (row < 0 || row >= d->verticalHeader
     * ->count()) return;`——表头段数（模型行数的镜像）以外的行号一律拒绝，
     * 不再收进自管表后静默等待模型扩行生效（旧行为：row 越段仍写表并
     * isRowHidden 立即真，与表头段隐藏态两条读取入口打架）。
     * 段数为 0（裸配置/未挂模型）时保留本库扩展：先收进自管状态表，
     * 待维度同步把存量旗标补推 setSectionHidden（xtv_syncHiddenTables）。 */
    vhCount = self->m_verticalHeader
                  ? XHeaderView_count(self->m_verticalHeader)
                  : 0;
    if (vhCount > 0 && row >= vhCount) return;
    /* 状态表按需扩容到 row+1（与列宽容量表同风格，可先于模型配置）。 */
    if (!xtv_ensureBoolTable(&self->m_rowHidden, &self->m_rowHiddenCount,
                             row + 1))
        return;
    if (self->m_rowHidden[row] == hide) return;
    self->m_rowHidden[row] = hide;
    /* 对齐 QTableView::setRowHidden（qtableview.cpp:2680-2686）：隐藏事实
     * 落 verticalHeader->setSectionHidden——表头段尺寸/位置随之按隐藏段
     * 计 0（Qt 的 rowHeight/isRowHidden 均读表头）。视图自管状态表与表头
     * 段状态同步写入，两条读取入口不打架。 */
    if (self->m_verticalHeader &&
        row < XHeaderView_count(self->m_verticalHeader))
        XHeaderView_setSectionHidden(self->m_verticalHeader, row, hide);
    /* 隐藏改变可见内容尺寸 ⇒ 滚动范围跟随（表头在段数内时经
     * geometriesChanged 已触发，这里兜底段数未覆盖的场景）。 */
    xtv_updateScrollRanges(self);
    XWidget_update((XWidget*)self);
}

bool XTableView_isRowHidden(const XTableView* self, int row)
{
    return self ? xtv_hiddenRaw(self->m_rowHidden, self->m_rowHiddenCount, row)
                : false;
}

void XTableView_setColumnHidden(XTableView* self, int column, bool hide)
{
    int hhCount;
    if (!self || column < 0) return;
    /* [TABLESPAN 2026-12-10] 对齐 QTableView::setColumnHidden 的边界钳制
     * （qtableview.cpp:2705-2711）：`if (column < 0 || column >= d->
     * horizontalHeader->count()) return;`——与行侧（:2680-2686，已修）
     * 同构：表头段数（模型列数的镜像）以外的列号一律拒绝，不再收进
     * 自管表后静默等待模型扩列生效（旧行为：列越段仍写表并
     * isColumnHidden 立即真，与表头段隐藏态两条读取入口打架）。
     * 段数为 0（裸配置/未挂模型）时保留本库扩展：先收进自管状态表，
     * 待维度同步把存量旗标补推 setSectionHidden（xtv_syncHiddenTables
     * 已同步列侧）。 */
    hhCount = self->m_horizontalHeader
                  ? XHeaderView_count(self->m_horizontalHeader)
                  : 0;
    if (hhCount > 0 && column >= hhCount) return;
    if (!xtv_ensureBoolTable(&self->m_colHidden, &self->m_colHiddenCount,
                             column + 1))
        return;
    if (self->m_colHidden[column] == hide) return;
    self->m_colHidden[column] = hide;
    /* [Qt 对齐 2026-11-18] 可见列集合变化 ⇒ wordWrap 自动测高的列宽/合并
     * 宽口径变了（隐藏列不计入），缓存置脏。 */
    xtv_autoHeightsInvalidate(self);
    /* 对齐 QTableView::setColumnHidden（qtableview.cpp:2705-2711）：转发到
     * horizontalHeader->setSectionHidden（列宽/位置按隐藏列计 0）。 */
    if (self->m_horizontalHeader &&
        column < XHeaderView_count(self->m_horizontalHeader))
        XHeaderView_setSectionHidden(self->m_horizontalHeader, column, hide);
    xtv_updateScrollRanges(self);
    XWidget_update((XWidget*)self);
}

bool XTableView_isColumnHidden(const XTableView* self, int column)
{
    return self ? xtv_hiddenRaw(self->m_colHidden, self->m_colHiddenCount,
                                column)
                : false;
}

void XTableView_hideRow(XTableView* self, int row)
{ XTableView_setRowHidden(self, row, true); }

void XTableView_showRow(XTableView* self, int row)
{ XTableView_setRowHidden(self, row, false); }

void XTableView_hideColumn(XTableView* self, int column)
{ XTableView_setColumnHidden(self, column, true); }

void XTableView_showColumn(XTableView* self, int column)
{ XTableView_setColumnHidden(self, column, false); }

/* ==================== 跨行/列合并（对标 QTableView::setSpan 族） ==================== */

void XTableView_setSpan(XTableView* self, int row, int column,
                        int rowSpan, int columnSpan)
{
    int i;
    if (!self || row < 0 || column < 0) return;
    /* [TABLESPAN 2026-12-10] 0 跨度拒绝：公开入口只拦负值（Qt
     * qtableview.cpp:3429-3432 `rowSpan < 0 || columnSpan < 0`），0 落到
     * 私有闸 QTableViewPrivate::setSpan 的 `rowSpan <= 0 || columnSpan
     * <= 0`（qtableview.cpp:706-711）⇒ 净语义 = 0/负全拒。旧行为放行
     * 0 跨度入库（跨度 0 的区间不覆盖任何格，纯垃圾条目）。 */
    if (rowSpan <= 0 || columnSpan <= 0) return;
    for (i = 0; i < self->m_spanCount; ++i) {
        XTableViewSpan* s = &self->m_spans[i];
        if (s->row == row && s->column == column) {
            if (rowSpan == 1 && columnSpan == 1) {
                /* 对标 Qt：均 1 即取消合并（后序区间前移补位）。 */
                if (i < self->m_spanCount - 1)
                    XMemmove(&self->m_spans[i], &self->m_spans[i + 1],
                             sizeof(XTableViewSpan) *
                                 (size_t)(self->m_spanCount - 1 - i));
                --self->m_spanCount;
            } else {
                s->rowSpan = rowSpan;
                s->columnSpan = columnSpan;
            }
            /* [Qt 对齐 2026-11-18] 合并宽可变 ⇒ wordWrap 测高的可用宽变化。 */
            xtv_autoHeightsInvalidate(self);
            XWidget_update((XWidget*)self);
            return;
        }
        /* [TABLESPAN 2026-12-10] 任意区域相交即拒：Qt 以
         * spans.spanAt(原点) 覆盖命中判重叠（qtableview.cpp:713-718——
         * 命中的既有区间若非同原点即告警 "span cannot overlap" 并拒）；
         * 本库按矩形相交判定（覆盖命中是其子集，另拦住 Qt 覆盖查不到的
         * 交叉情形，fail-closed）。旧行为只查同原点替换、交叉重叠静默
         * 共存（绘制/命中按区间表序先到先得）。 */
        if (row < s->row + s->rowSpan && s->row < row + rowSpan &&
            column < s->column + s->columnSpan &&
            s->column < column + columnSpan)
            return;
    }
    if (rowSpan == 1 && columnSpan == 1) return; /* 取消未存在的合并：无操作。 */
    if (!xtv_ensureSpanTable(self, self->m_spanCount + 1)) return;
    self->m_spans[self->m_spanCount].row = row;
    self->m_spans[self->m_spanCount].column = column;
    self->m_spans[self->m_spanCount].rowSpan = rowSpan;
    self->m_spans[self->m_spanCount].columnSpan = columnSpan;
    ++self->m_spanCount;
    xtv_autoHeightsInvalidate(self);
    XWidget_update((XWidget*)self);
}

int XTableView_rowSpan(const XTableView* self, int row, int column)
{
    const XTableViewSpan* s;
    if (!self || row < 0 || column < 0) return 1;
    s = xtv_spanFind(self, row, column);
    return s ? s->rowSpan : 1;
}

int XTableView_columnSpan(const XTableView* self, int row, int column)
{
    const XTableViewSpan* s;
    if (!self || row < 0 || column < 0) return 1;
    s = xtv_spanFind(self, row, column);
    return s ? s->columnSpan : 1;
}

/* ==================== 滚动与偏移（对标 QTableView::scrollTo/horizontalOffset/verticalOffset） ==================== */

void XTableView_scrollTo(XTableView* self, int row, int column, int hint)
{
    /* 对齐 Qt QTableView::scrollTo(index, hint) → 基类分派。
     * **EnsureVisible 走基类虚槽**（`EXAbstractItemView_ScrollTo`，2026-11-21 开放）：
     * Qt 的 `QTableView::scrollTo` 是 `QAbstractItemView::scrollTo`（virtual，
     * qabstractitemview.h:173）的 override ⇒ 派生视图覆写该槽时，本入口
     * 同样应走派生实现（原先直转 `scrollToHint` ⇒ 绕过虚槽，派生覆写不生效）。
     * 其余 hint 走 `scrollToHint`（Qt 无同名对应物，仍是普通函数）。 */
    if (hint == XAbstractItemViewScrollHint_EnsureVisible) {
        XAbstractItemView_scrollTo((XAbstractItemView*)self, row, column);
        return;
    }
    XAbstractItemView_scrollToHint((XAbstractItemView*)self, row, column, hint);
}

int XTableView_horizontalOffset(const XTableView* self)
{
    XScrollBar* bar;
    if (!self) return 0;
    bar = XAbstractScrollArea_horizontalScrollBar(
        (XAbstractScrollArea*)self);
    return bar ? XAbstractSlider_value((XAbstractSlider*)bar) : 0;
}

int XTableView_verticalOffset(const XTableView* self)
{
    XScrollBar* bar;
    if (!self) return 0;
    bar = XAbstractScrollArea_verticalScrollBar(
        (XAbstractScrollArea*)self);
    return bar ? XAbstractSlider_value((XAbstractSlider*)bar) : 0;
}

/** @brief 滚动内容虚槽（对标 QTableView::scrollContentsBy，
 *         qtableview.cpp:1448-1478）。
 *  @details Qt 在横向/纵向滚动值变化时先经
 *           `d->horizontalHeader->d_func()->setScrollOffset(...)` /
 *           垂直表头同款把**滚动条值写进表头 offset**，再走
 *           QAbstractScrollArea::scrollContentsBy 重绘视口。本视图的表头
 *           带由视图自绘、段几何取视图自己的列宽/行高，但内建水平表头
 *           对象（K-64 起 offset 参与 sectionViewportPosition /
 *           visualIndexAt / sectionHandleAt）此前**全文件无人推 offset**
 *           ⇒ XTableView 内 `XHeaderView_offset()` 恒 0，表头命中链与视口
 *           几何两套口径（XTableWidget 由宿主 xtw_syncHeaderOffset 代推，
 *           裸视图没有宿主）。
 *  @note 推送后仍链基类缺省（viewport()->update()），保持改前滚动的重绘
 *        行为逐位不变。 */
static void VXTableView_scrollContentsBy(XAbstractScrollArea* area,
                                         int dx, int dy)
{
    XTableView* tv = (XTableView*)area;
    if (!tv) return;
    if (tv->m_horizontalHeader)
        XHeaderView_setOffset(tv->m_horizontalHeader,
                              XTableView_horizontalOffset(tv));
    XClass_Parent(XAbstractScrollArea, EXAbstractScrollArea_ScrollContentsBy,
                  void (*)(XAbstractScrollArea*, int, int))(area, dx, dy);
}

#if XWINDOWEVENT_ON
/** @brief 放置（对标 QTableView::dropEvent 的 InternalMove 行重排分支，
 *         qtableview.cpp:3120-3179）。
 *
 *  Qt 原文结构：
 *  ```cpp
 *  if (event->source() == this && (dropAction == Move || mode == InternalMove)) {
 *      if (!event->isAccepted() && d->dropOn(event, &row, &col, &topIndex)
 *          && !topIndex.isValid() && col != -1) {
 *          ...逐选中行 model()->moveRow(...)（保持相对顺序、连续落位）...
 *          if (dataMoved) { d->dropEventMoved = true; event->accept(); }
 *      }
 *  }
 *  if (!event->isAccepted())  // moveRows not implemented, fall back to default
 *      QAbstractItemView::dropEvent(event);
 *  ```
 *  本库把「判定 + moveRows 调用」下沉到基类
 *  `XAbstractItemView_tryInternalMoveReorder`（与 dropOn 私有几何同源）；
 *  本覆写只负责「成功即返回、失败链回基类 dropMimeData 插入路径」。
 *
 *  @note 模型 move 族在本库**尚非虚槽**（XAbstractItemModel_moveRows 是
 *        普通函数，基类内存模型已实现移动）；派生模型想自定义移动需等
 *        模型域把 moveRows/moveColumns 提为虚槽（本组只做视图侧判定与
 *        调用，见任务口径）。
 */
static void VXTableView_dropEvent(XWidget* self, XEvent* event)
{
    XTableView* tv = (XTableView*)self;
    if (!tv) return;
    /* 仅**裸表视图**走 moveRows 重排：派生宿主 XTableWidget 的条目数据在
     * 自己的条目矩阵（与内建模型是两份存储，见 XTableWidget.c 的条目/
     * 模型同步注），对模型 moveRows 不会搬条目 ⇒ 会留下"模型动了、界面
     * 没动"的分叉。Qt 的 QTableWidget 能走该分支是因为它的 QTableModel
     * 自己实现了 moveRows（qtablewidget.cpp:117-196）；本库对应能力属
     * 宿主/模型域，本组不越界实现 ⇒ 宿主一律回落基类 dropMimeData 路径。 */
    if (!xtv_isBareTableView(tv)) {
        XClass_Parent(XAbstractItemView, EXWidget_DropEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    if (XAbstractItemView_tryInternalMoveReorder(&tv->m_base,
                                                 (XDropEvent*)event))
        return;
    XClass_Parent(XAbstractItemView, EXWidget_DropEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}
#endif /* XWINDOWEVENT_ON */

void XTableView_clearSpans(XTableView* self)
{
    if (!self || self->m_spanCount == 0) return;
    self->m_spanCount = 0;
    xtv_autoHeightsInvalidate(self);
    XWidget_update((XWidget*)self);
}

/* ==================== 合并区间随行列增删迁移（P0-32） ==================== */

/** @brief 摘除第 i 个合并区间（后序区间前移补位）。 */
static void xtv_spanRemoveAt(XTableView* self, int i)
{
    if (i < 0 || i >= self->m_spanCount) return;
    if (i < self->m_spanCount - 1)
        XMemmove(&self->m_spans[i], &self->m_spans[i + 1],
                 sizeof(XTableViewSpan) *
                     (size_t)(self->m_spanCount - 1 - i));
    --self->m_spanCount;
}

void XTableView_shiftSpansForInsert(XTableView* self, bool rows, int start,
                                    int end)
{
    int delta;
    int i;
    if (!self || start < 0 || end < start) return;
    delta = end - start + 1;
    for (i = 0; i < self->m_spanCount; ++i) {
        XTableViewSpan* s = &self->m_spans[i];
        int top = rows ? s->row : s->column;
        int bottom = top + (rows ? s->rowSpan : s->columnSpan) - 1;
        int newTop;
        int newBottom;
        if (bottom < start)
            continue; /* 区间整体在插入位之前：不动。 */
        newTop = (top >= start) ? top + delta : top;
        newBottom = bottom + delta; /* 底边恒推进（Qt 同式）。 */
        if (rows) {
            s->row = newTop;
            s->rowSpan = (int16_t)(newBottom - newTop + 1 > 0x7FFF
                                       ? 0x7FFF
                                       : newBottom - newTop + 1);
        } else {
            s->column = newTop;
            s->columnSpan = (int16_t)(newBottom - newTop + 1 > 0x7FFF
                                          ? 0x7FFF
                                          : newBottom - newTop + 1);
        }
    }
}

void XTableView_shiftSpansForDelete(XTableView* self, bool rows, int start,
                                    int end)
{
    int delta;
    int i;
    if (!self || start < 0 || end < start) return;
    delta = end - start + 1;
    for (i = 0; i < self->m_spanCount;) {
        XTableViewSpan* s = &self->m_spans[i];
        int top = rows ? s->row : s->column;
        int bottom = top + (rows ? s->rowSpan : s->columnSpan) - 1;
        int otherTop = rows ? s->column : s->row;
        int otherBottom = otherTop + (rows ? s->columnSpan : s->rowSpan) - 1;
        bool drop = false;
        if (bottom >= start) { /* 整体在删除位之前：不动。 */
            if (top < start) {
                if (bottom <= end)
                    bottom = start - 1; /* 终点落在删除区间内：截尾。 */
                else
                    bottom -= delta; /* 横跨删除区间：跳过删除段。 */
            } else if (bottom > end) {
                /* 起点在删除位之后、终点在删除区间之外：整体上移/左移。 */
                if (top <= end)
                    top = start; /* 起点落在删除区间内：贴到 start。 */
                else
                    top -= delta;
                bottom -= delta;
            } else {
                drop = true; /* 整个落在删除区间内：删除。 */
            }
            /* 对标 Qt：区间缩到 1×1 一并删除（qtableview.cpp:336-337）。 */
            if (!drop && top == bottom && otherTop == otherBottom)
                drop = true;
            if (!drop) {
                if (rows) {
                    s->row = top;
                    s->rowSpan = (int16_t)(bottom - top + 1);
                } else {
                    s->column = top;
                    s->columnSpan = (int16_t)(bottom - top + 1);
                }
            }
        }
        if (drop)
            xtv_spanRemoveAt(self, i); /* 摘除后 i 停在原位（后序前移）。 */
        else
            ++i;
    }
}

/* ==================== 表头对象挂接（借用承载） ==================== */

void XTableView_setHorizontalHeader(XTableView* self, XHeaderView* header)
{
    if (!self) return;
    /* 方向校验（对标 Qt 断言语义）：水平表头须为 0=水平方向，不符忽略。 */
    if (header && header->m_orientation != 0) return;
    if (self->m_horizontalHeader == header) return;
    /* 对标 Qt 6.8 QTableView::setHorizontalHeader（qtableview.cpp:1366-1399）：
     * ① 断开旧表头接线；② 旧表头**以本视图为父**时删除（视图拥有的内建
     * 表头随替换回收）；③ 新表头 setParent(this) 并 setFirstSectionMovable
     * (true)；④ 重接四条几何信号。NULL 清除是本库扩展（Qt 的头指针不可
     * 为 NULL，无对应分支）：只解挂、不析构，调用方仍可自行释放。
     * [P0-73 2026-11-12] 同时断开 setSortingEnabled 在旧表头上维护的排序
     * 接线——外部表头被解挂后仍存活，残留接线会让它继续驱动本视图排序；
     * 尾段再按 Qt 6.8 `setSortingEnabled(d->sortingEnabled)`
     * （qtableview.cpp:1398）给**新**表头重建接线（含按新表头当前指示段
     * 立即排一次模型，与 Qt 替换表头的隐式排序同口径）。 */
    xtv_disconnectSortingConnections(self);
    if (self->m_horizontalHeader) {
        XHeaderView* old = self->m_horizontalHeader;
        XObject_disconnect((XObject*)old,
                             XSignal(XHeaderView_sectionResized_signal),
                             (XObject*)self,
                             xtv_hHeaderSectionResizedSlot);
        XObject_disconnect((XObject*)old,
                             XSignal(XHeaderView_sectionMoved_signal),
                             (XObject*)self, xtv_headerGeometrySlot);
        XObject_disconnect((XObject*)old,
                             XSignal(XHeaderView_sectionCountChanged_signal),
                             (XObject*)self, xtv_headerGeometrySlot);
        XObject_disconnect((XObject*)old,
                             XSignal(XHeaderView_geometriesChanged_signal),
                             (XObject*)self, xtv_headerGeometrySlot);
        /* [TABLESPAN 2026-12-10] 手柄双击接线随解挂断开（Qt horHeaderConnections
         * 整体 disconnect，qtableview.cpp:1369-1371），否则外部表头被换下后
         * 双击仍驱动本视图列宽。 */
        XObject_disconnect((XObject*)old,
                             XSignal(XHeaderView_sectionHandleDoubleClicked_signal),
                             (XObject*)self,
                             xtv_hHeaderHandleDoubleClickedSlot);
        if (header && XWidget_parentWidget((XWidget*)old) == (XWidget*)self) {
            XClassDelete((XClass*)old);
            self->m_horizontalHeader = NULL;
        }
    }
    self->m_horizontalHeader = header;
    if (header) {
        XWidget_setParent((XWidget*)header, (XWidget*)self, 0);
        XHeaderView_setFirstSectionMovable(header, true);
        xtv_connectHeaderSignals(self, header, true);
    }
    /* Qt 6.8 尾段：update the sorting enabled states on the new header
     * （qtableview.cpp:1397-1398）。本函数开头只断旧表头的动态接线，
     * 这里必须按当前开关重建：开启 ⇒ 亮指示器 + 立即按新表头指示段排
     * 模型 + 接 sortIndicatorChanged；关闭 ⇒ 接 sectionPressed/Entered。
     * 传 NULL 清除表头时同样要跑一遍（此时 hh 为空，仅置位与断开）。 */
    XTableView_setSortingEnabled(self, self->m_sortingEnabled);
    XWidget_update((XWidget*)self);
}

XHeaderView* XTableView_horizontalHeader(const XTableView* self)
{ return self ? self->m_horizontalHeader : NULL; }

void XTableView_setVerticalHeader(XTableView* self, XHeaderView* header)
{
    if (!self) return;
    /* 方向校验（对标 Qt 断言语义）：垂直表头须为 1=垂直方向，不符忽略。 */
    if (header && header->m_orientation != 1) return;
    if (self->m_verticalHeader == header) return;
    /* 同 setHorizontalHeader 的 Qt 所有权口径（qtableview.cpp:1405-1438）。 */
    if (self->m_verticalHeader) {
        XHeaderView* old = self->m_verticalHeader;
        XObject_disconnect((XObject*)old,
                             XSignal(XHeaderView_sectionResized_signal),
                             (XObject*)self,
                             xtv_vHeaderSectionResizedSlot);
        XObject_disconnect((XObject*)old,
                             XSignal(XHeaderView_sectionMoved_signal),
                             (XObject*)self, xtv_headerGeometrySlot);
        XObject_disconnect((XObject*)old,
                             XSignal(XHeaderView_sectionCountChanged_signal),
                             (XObject*)self, xtv_headerGeometrySlot);
        XObject_disconnect((XObject*)old,
                             XSignal(XHeaderView_geometriesChanged_signal),
                             (XObject*)self, xtv_headerGeometrySlot);
        /* 〔2026-11-26 views-b〕垂直表头固定接线的 pressed/entered →
         * selectRow 也要随解挂断开（Qt verHeaderConnections 整体
         * disconnect，qtableview.cpp:1416-1418），否则外部表头被换下后
         * 仍能驱动本视图选行。 */
        XObject_disconnect((XObject*)old,
                             XSignal(XHeaderView_sectionPressed_signal),
                             (XObject*)self, xtv_vHeaderSectionPressedSlot);
        XObject_disconnect((XObject*)old,
                             XSignal(XHeaderView_sectionEntered_signal),
                             (XObject*)self, xtv_vHeaderSectionEnteredSlot);
        /* [TABLESPAN 2026-12-10] 手柄双击 → resizeRowToContents 同批断开
         * （verHeaderConnections 整体 disconnect，qtableview.cpp:1416-1418）。 */
        XObject_disconnect((XObject*)old,
                             XSignal(XHeaderView_sectionHandleDoubleClicked_signal),
                             (XObject*)self,
                             xtv_vHeaderHandleDoubleClickedSlot);
        if (header && XWidget_parentWidget((XWidget*)old) == (XWidget*)self) {
            XClassDelete((XClass*)old);
            self->m_verticalHeader = NULL;
        }
    }
    self->m_verticalHeader = header;
    if (header) {
        XWidget_setParent((XWidget*)header, (XWidget*)self, 0);
        XHeaderView_setFirstSectionMovable(header, true);
        xtv_connectHeaderSignals(self, header, false);
    }
    XWidget_update((XWidget*)self);
}

XHeaderView* XTableView_verticalHeader(const XTableView* self)
{ return self ? self->m_verticalHeader : NULL; }

/* ==================== 命中测试（行高/列宽/隐藏/合并感知） ==================== */

bool XTableView_indexAt(const XTableView* self, int x, int y,
                        int* outRow, int* outCol)
{
    XAbstractItemModel* model;
    int row;
    int col;
    if (outRow) *outRow = -1;
    if (outCol) *outCol = -1;
    if (!self) return false;
    model = self->m_base.m_model;
    if (!model || xtv_effectiveRows(self) <= 0 || xtv_effectiveCols(self) <= 0) return false;
    /* [B7 2026-11-18] 行头区/角按钮区不是数据格：命落行头带返回 false
     * （否则会被末列吸附逻辑吞成末列命中——开启行头后点行号会选中最后
     * 一列）。行头隐藏时宽 0，行为不变。
     * [Qt 对齐 2026-11-22] 越界吸附分支已删（见下方 rowAt/columnAt 判定）。 */
    if (x < xtv_vHeaderW(self)) return false;
    row = XTableView_rowAt(self, y);
    col = XTableView_columnAt(self, x);
    /* [Qt 对齐 2026-11-22] 对齐 QTableView::indexAt（qtableview.cpp:
     * 1695-1707）：`if (r >= 0 && c >= 0) { ... } return QModelIndex();`
     * ——rowAt/columnAt **任一为 -1** 即无效索引。此前横向越界被下方的
     * 钳制分支吸附到首/末列（`col = (x < 0) ? 0 : cols - 1`），负 x 与
     * 超右缘坐标都会返回一个实际不存在的条目（Qt 返回无效索引）。 */
    if (row < 0 || col < 0) return false;
    /* 对齐 Qt QTableView::indexAt：合并区间被覆盖格反查回原点。 */
    {
        const XTableViewSpan* span = xtv_spanFind(self, row, col);
        if (span) {
            row = span->row;
            col = span->column;
        }
    }
    if (outRow) *outRow = row;
    if (outCol) *outCol = col;
    return true;
}

static bool VXTableView_indexAt(const XAbstractItemView* view, int x, int y,
                                int* outRow, int* outCol)
{
    XTableView* tv = (XTableView*)view;
    if (outRow) *outRow = -1;
    if (outCol) *outCol = -1;
    if (!tv) return false;
    /* 行/列数变化生效入口：先同步隐藏状态表覆盖当前模型尺寸。 */
    xtv_syncHiddenTables(tv);
    return XTableView_indexAt(tv, x, y, outRow, outCol);
}

/** @brief 条目布局虚槽（对标 QTableView::doItemsLayout，
 *         qtableview.cpp:1307-1313）。
 *  @details Qt 原文 = `QAbstractItemView::doItemsLayout(); if
 *           (!d->verticalHeader->updatesEnabled())
 *           d->verticalHeader->setUpdatesEnabled(true);`——基类
 *           doItemsLayout（qabstractitemview.cpp:1258-1264）先
 *           `updateGeometries()` 再视口 update；QTableView::updateGeometries
 *           （qtableview.cpp:2276-2340）正是按段长重算滚动条范围的位置。
 *           本库基类缺省只做一次全量 update、没有 updateGeometries 阶段
 *           （表头是隐藏子件、无 updatesEnabled 概念），与 Qt 同位等价
 *           的几何事实就是**滚动范围（滚动条最大值）按当前逐行行高/
 *           逐列列宽重算**（xtv_updateScrollRanges 即本类的
 *           updateGeometries 收口）。
 *  @note 派生覆写里先 `XClass_Parent(XAbstractItemView,
 *        EXAbstractItemView_DoItemsLayout, …)` 调基类再补自身几何
 *        （与 XAbstractItemView.c 的虚槽契约一致）。 */
static void VXTableView_doItemsLayout(XAbstractItemView* view)
{
    XTableView* tv = (XTableView*)view;
    if (!tv) return;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_DoItemsLayout,
                  void (*)(XAbstractItemView*))(view);
    /* 〔2026-11-25 B2⑤〕几何收口已按 Qt 结构移进 updateGeometries 覆写
     * （Qt：QAbstractItemView::doItemsLayout → updateGeometries()；
     * QTableView::updateGeometries 里重算滚动范围，qtableview.cpp:
     * 2276-2340）。基类 doItemsLayout 现在经虚槽调本类的
     * VXTableView_updateGeometries ⇒ 本覆写只保留基类链。
     * 注：宿主（XTableWidget）内容尺寸由自身引擎维护，故范围重算仍只在
     * 裸视图生效（xtv_isBareTableView 闸在 updateGeometries 覆写里）。 */
}

/** @brief 当前项变化覆写（对标 QTableView::currentChanged，
 *         qtableview.cpp:3578-3592）。
 *  @details Qt 的 QTableView 覆写 = 无障碍 Focus 事件 + 链基类；**表头
 *           选中态**不在该覆写里做——Qt 由「表头与视图共享同一个
 *           QItemSelectionModel」（qtableview.cpp:1327-1328
 *           `verticalHeader->setSelectionModel(selectionModel)` /
 *           `horizontalHeader->setSelectionModel(selectionModel)`）＋
 *           QHeaderView 自绘时读它（qheaderview.cpp:2872-2878
 *           initStyleOptionForIndex 的 highlightSelected 分支）达成。
 *           本库表头同样共享选择模型（见本文件 setSelectionModel 覆写），
 *           但 XHeaderView_setSelectionModel 只存指针、**不接**选择模型
 *           信号（XHeaderView.c:2702-2703）⇒ 高亮不会自己重画；故在此把
 *           内建双表头失效，补齐 Qt 的可见效果（表头无 updatesEnabled 位，
 *           失效即重绘）。未开 highlightSections 时零成本早退。
 *  @note  派生覆写先 `XClass_Parent(XAbstractItemView,
 *         EXAbstractItemView_CurrentChanged, void (*)(XAbstractItemView*,
 *         int, int, int, int))` 回落基类（编辑器提交/关闭 + 视口失效）。 */
static void VXTableView_currentChanged(XAbstractItemView* view, int curRow,
                                       int curCol, int prevRow, int prevCol)
{
    XTableView* tv = (XTableView*)view;
    if (!tv) return;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_CurrentChanged,
                  void (*)(XAbstractItemView*, int, int, int, int))(
        view, curRow, curCol, prevRow, prevCol);
    if (tv->m_horizontalHeader &&
        XHeaderView_highlightSections(tv->m_horizontalHeader))
        XWidget_update((XWidget*)tv->m_horizontalHeader);
    if (tv->m_verticalHeader &&
        XHeaderView_highlightSections(tv->m_verticalHeader))
        XWidget_update((XWidget*)tv->m_verticalHeader);
}

/** @brief 几何重算覆写（对标 QTableView::updateGeometries，
 *         qtableview.cpp:2276-2340）。
 *  @details Qt：QAbstractItemView::doItemsLayout（qabstractitemview.cpp:
 *           1258-1264）→ updateGeometries() 虚分派 → QTableView 覆写按
 *           段长/行高重算滚动条范围与视口几何。本库等价收口 =
 *           `xtv_updateScrollRanges`（逐行行高/逐列列宽累计，含表头带与
 *           隐藏行列）。**此前该调用散在 VXTableView_doItemsLayout 里**
 *           （2026-11-22 的几何等价落点），〔2026-11-25 B2⑤〕按 Qt 结构
 *           移入本覆写：任何走 `XAbstractItemView_updateGeometries_base`
 *           的路径（含 doItemsLayout 缺省、外部显式调用、派生宿主）都能
 *           到达范围重算。
 *  @note  仅裸视图自管范围——派生宿主（XTableWidget）有自己的内容尺寸
 *         引擎（xtw_updateContentSize + setContentSize），两套引擎同时写
 *         范围会互相覆盖（同 xtv_vHeaderGeometryChanged 的类表闸口径）。 */
static void VXTableView_updateGeometries(XAbstractItemView* view)
{
    XTableView* tv = (XTableView*)view;
    if (!tv) return;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_UpdateGeometries,
                  void (*)(XAbstractItemView*))(view);
    if (xtv_isBareTableView(tv)) xtv_updateScrollRanges(tv);
}

/* ==================== C1/C2：几何族覆写（2026-11-25） ==================== */

/** @brief 水平偏移覆写（对标 QTableView::horizontalOffset，
 *         qtableview.h:121 / qtableview.cpp:1720-1724）。
 *  @details Qt = `d->horizontalHeader->offset()`；本库既有
 *           `XTableView_horizontalOffset`（.c:2985）返回水平滚动条 value
 *           ——本视图的 scrollContentsBy（.c:3003 起，对标 qtableview.cpp:
 *           1448-1478）把该值同步推给内建水平表头的 offset ⇒ 两者恒等，
 *           直接复用既有实现（单一事实源）。 */
static int VXTableView_horizontalOffset(const XAbstractItemView* view)
{
    return XTableView_horizontalOffset((const XTableView*)view);
}

/** @brief 垂直偏移覆写（对标 QTableView::verticalOffset，qtableview.h:122 /
 *         qtableview.cpp:1734-1738）。同理复用既有
 *         `XTableView_verticalOffset`（.c:2994，垂直滚动条 value =
 *         垂直表头 offset）。 */
static int VXTableView_verticalOffset(const XAbstractItemView* view)
{
    return XTableView_verticalOffset((const XTableView*)view);
}

/** @brief 索引隐藏判定覆写（对标 QTableView::isIndexHidden，
 *         qtableview.h:139 / qtableview.cpp:3407-3419）。
 *  @details Qt 原文三段：行隐藏 ∨ 列隐藏 ⇒ true；否则若有合并区间，则
 *           「(row,column) 落在某区间内但**不是该区间原点**」也算隐藏
 *           （span 覆盖格不单独参与选中/绘制）；其余 false。
 *           本库合并区间表 m_spans 由 xtv_spanFind（本文件静态，.c:301）
 *           查「包含该格的区间」，原点判定即 `span->row/column == row/column`。
 *  @note 越界行/列：`XTableView_isRowHidden` 对越界返回 false；span 查找
 *        也返回 NULL ⇒ 越界格判为「不隐藏」（Qt 侧该函数要求索引有效，
 *        越界行为未定义；本库取安全值）。 */
static bool VXTableView_isIndexHidden(const XAbstractItemView* view, int row,
                                      int column)
{
    const XTableView* tv = (const XTableView*)view;
    const XTableViewSpan* span;
    if (!tv) return false;
    if (XTableView_isRowHidden(tv, row) || XTableView_isColumnHidden(tv, column))
        return true;
    span = xtv_spanFind(tv, row, column);
    return span && !(span->row == row && span->column == column);
}

/** @brief 可见选中索引枚举覆写（对标 QTableView::selectedIndexes，
 *         qtableview.h:127 / qtableview.cpp:2226-2239）。
 *  @details Qt 原文：取 `selectionModel->selectedIndexes()`，逐项保留
 *           `!isIndexHidden(index) && index.parent() == d->root` 者。
 *           〔2026-11-25 G3b〕隐藏判定改走**公开虚入口**
 *           `XAbstractItemView_isIndexHidden_base`（本类 IsIndexHidden 覆写
 *           只是缺省实现来源；二级派生覆写后本枚举随之跟随，Qt 的
 *           selectedIndexes 同样调虚函数）。
 *           〔2026-11-25 G 批终审 H0c **撤回假过滤**〕G3b 曾在此加
 *           `parent() == root` 过滤（helper `xtv_selectedIndexInViewRoot`
 *           用 `XAbstractItemModel_parent(...) < 0` 判「父为根」）。该判据
 *           **恒真**，过滤是空的，已删除，理由（逐条实读）：
 *           ① `XAbstractItemModel_parent` 只在**根级节点**（parentId==-1）
 *              里按 (row,col) 查（实现 `xaim_findNode(self, -1, row, col)`，
 *              XAbstractItemModel.c:989-1001；头注 XAbstractItemModel.h:
 *              701-712）⇒ 任何非根级坐标都查不到 ⇒ 返回 -1 ⇒ 「父为根」
 *              永真，非根级项一个也滤不掉。
 *           ② 即使换成 `XAbstractItemModel_parentIndex`（按 internalId 取
 *              真父，.c:936-969）也无从落地：**选择模型只存
 *              `(row<<32)|col` 坐标键**（XItemSelectionModel.h:150）⇒
 *              选区里没有任何父级身份；而树节点的 (row,col) 是**相对父**
 *              的坐标，同一 (row,col) 可同时是根级行与某父下的子节点
 *              （坐标不能唯一反查节点）⇒ 无法为选中坐标解出「真父」。
 *           ③ 语义上表视图只显示**一层**（视图根的子项），Qt 的
 *              `index.parent()==d->root` 对表格本就恒真；本库视图根又以
 *              坐标 (m_rootRow/m_rootCol) 承载、显示行即该根的子项
 *              （rowCountAt(root)，XTableView.c 的 setRootIndex 覆写）
 *              ⇒ 该过滤无对象可滤。
 *           ⇒ **本库口径：selectedIndexes 不做树形父级过滤**（返回全部
 *           选中坐标，仅按 IsIndexHidden 过滤）。回归锁
 *           `XTableView.selectedIndexesIgnoresTreeParent` 锁住该口径并
 *           附上述证据断言（子节点真父非无效 / `parent()` 对根级坐标恒
 *           -1）。
 *  @note 与基类缺省（XAbstractItemView.c 的 VXAbstractItemView_
 *        selectedIndexes，经 IsIndexHidden 虚槽过滤）**结果等价**；
 *        此覆写对应 Qt 的「QTableView 显式覆写」形态，同时锁住
 *        「派生覆写 + 回落」两条路径。缓冲用库内 XVector（2×N int）。 */
static int VXTableView_selectedIndexes(const XAbstractItemView* view,
                                       int* outRows, int* outCols,
                                       int maxCount)
{
    const XTableView* tv = (const XTableView*)view;
    XItemSelectionModel* sm;
    XVector buf;
    int total;
    int kept = 0;
    int i;
    int* rows;
    int* cols;
    if (!tv) return 0;
    sm = tv->m_base.m_selectionModel;
    if (!sm) return 0;
    total = XItemSelectionModel_selectedIndexes(sm, NULL, NULL, 0);
    if (total <= 0) return 0;
    XVector_init(&buf, sizeof(int), false);
    if (!XVector_resize_base(&buf, (size_t)total * 2u)) {
        XClassDeinit(&buf);
        return 0;
    }
    rows = (int*)XVector_at_base(&buf, 0);
    cols = (int*)XVector_at_base(&buf, total);
    (void)XItemSelectionModel_selectedIndexes(sm, rows, cols, total);
    for (i = 0; i < total; ++i) {
        /* 〔H0c〕无树形父级过滤：选择模型只存坐标键，见本函数头注。 */
        if (XAbstractItemView_isIndexHidden_base(view, rows[i], cols[i]))
            continue;
        if (outRows && outCols && kept < maxCount) {
            outRows[kept] = rows[i];
            outCols[kept] = cols[i];
        }
        ++kept;
    }
    XClassDeinit(&buf);
    return kept;
}

/** @brief 矩形选区覆写（对标 QTableView::setSelection，qtableview.h:125 /
 *         qtableview.cpp:2002-2115）。
 *  @details Qt 原文主干（未移动段/无合并区间分支）逐条：
 *           ① `tl = indexAt(rect.topLeft())`、`br = indexAt(rect.bottomRight())`
 *              （QRect 的 bottomRight 含端点 ⇒ 本库取 x+w-1 / y+h-1，
 *               w/h<=0 退化为单点）；
 *           ② `!selectionModel || !tl.isValid() || !br.isValid() ||
 *              !isIndexEnabled(tl) || !isIndexEnabled(br)` ⇒ **直接返回**
 *              （qtableview.cpp:2004-2009；可用位取模型 flags 的
 *               XItemFlag_ItemIsEnabled，本库 flags 缺省含该位）；
 *           ③ 四边归一成闭区间，`selectionModel->select(selection, command)`
 *              （qtableview.cpp:2105-2115 的收口）。
 *           ④ sectionsMoved 的视觉序 ↔ 逻辑序映射（qtableview.cpp:
 *              2062-2117）：垂直/水平任一方向发生过段移动时，矩形角点给
 *              出的是**视觉位置**对应的逻辑索引，须按视觉序跨度逐行/逐列
 *              映射回逻辑段再施加命令（两方向都移动时逐视觉格展开）。多
 *              范围命令按 Qt `select(QItemSelection, command)` 的原子语义
 *              施加：Clear 只清一次、非最后一笔剥掉 Current 让前序范围
 *              固化进 ranges ⇒ 最终格集与 Qt 相同。
 *           **未落点（有界差异）**：合并区间（hasSpans）把矩形**扩张到
 *           整个 span** 的分支——本库橡皮筋选中链尚未接入本槽，先用
 *           「逻辑序闭区间」语义（无移动时与 Qt 逐格等价）。
 *  @note command 由调用方按 `XAbstractItemView_selectionCommand` 派生后
 *        传入（Qt 同：鼠标链把 selectionCommand 的结果作为 flags 传入）。
 *        传 NoUpdate 即「不动选区」（Qt 语义，不做自动派生）。
 *        〔2026-11-25 G3b〕①②两步的 `indexAt` 改走**公开虚入口**
 *        `XAbstractItemView_indexAt_base`（Qt 调的是视图虚函数
 *        indexAt，qtableview.cpp:2005-2010）⇒ 派生视图覆写 IndexAt 后
 *        本槽使用覆写的结果。 */
static void VXTableView_setSelection(XAbstractItemView* view, int x, int y,
                                     int w, int h, int command)
{
    XTableView* tv = (XTableView*)view;
    XAbstractItemModel* model;
    XItemSelectionModel* sm;
    int tlRow = -1;
    int tlCol = -1;
    int brRow = -1;
    int brCol = -1;
    int x1;
    int y1;
    int top;
    int left;
    int bottom;
    int right;
    if (!tv) return;
    model = tv->m_base.m_model;
    sm = tv->m_base.m_selectionModel;
    if (!model || !sm) return; /* Qt：无选择模型直接返回。 */
    /* 〔2026-11-25 G3b〕两角命中改走**公开虚入口**
     * `XAbstractItemView_indexAt_base`（Qt QTableView::setSelection 的
     * `indexAt(rect.topLeft()/bottomRight())` 调的是视图虚函数
     * indexAt，qtableview.cpp:2005-2010）⇒ 派生视图覆写 IndexAt 后
     * setSelection 使用覆写。 */
    if (!XAbstractItemView_indexAt_base(view, x, y, &tlRow, &tlCol))
        return; /* Qt：tl 无效 ⇒ 返回（indexAt 已含行头区/越界判定）。 */
    x1 = x + (w > 0 ? w - 1 : 0);
    y1 = y + (h > 0 ? h - 1 : 0);
    if (!XAbstractItemView_indexAt_base(view, x1, y1, &brRow, &brCol))
        return;
    if ((XAbstractItemModel_flags_base(model, tlRow, tlCol) &
         XItemFlag_ItemIsEnabled) == 0)
        return;
    if ((XAbstractItemModel_flags_base(model, brRow, brCol) &
         XItemFlag_ItemIsEnabled) == 0)
        return;
    top = tlRow < brRow ? tlRow : brRow;
    bottom = tlRow < brRow ? brRow : tlRow;
    left = tlCol < brCol ? tlCol : brCol;
    right = tlCol < brCol ? brCol : tlCol;
    /* 〔2026-11-26 views-b〕视觉序 → 逻辑序映射（对标 QTableView::
     * setSelection 的 verticalMoved/horizontalMoved 分支，
     * qtableview.cpp:2062-2115）：
     *   - 两个方向都移动 ⇒ top/bottom/left/right 全部换成**视觉序**，
     *     再逐视觉格映射回逻辑行列各选一格（Qt :2093-2101）；
     *   - 仅列移动 ⇒ left/right 换视觉序，逐视觉列选「该列整列区间」
     *     （Qt :2102-2109）；
     *   - 仅行移动 ⇒ top/bottom 换视觉序，逐视觉行选「该行整行区间」
     *     （Qt :2110-2117）。
     * 多范围命令按 Qt `select(QItemSelection, command)` 的原子语义施加：
     * Clear 先单独清一次；非最后一笔剥掉 Current（让前序范围固化进
     * ranges），可见选区 = ranges ∪ currentSelection 与 Qt 的最终格集
     * 相同。 */
    {
        bool verticalMoved = tv->m_verticalHeader &&
            XHeaderView_sectionsMoved(tv->m_verticalHeader);
        bool horizontalMoved = tv->m_horizontalHeader &&
            XHeaderView_sectionsMoved(tv->m_horizontalHeader);
        int runCommand = command;
        if ((verticalMoved || horizontalMoved) &&
            (runCommand & (int)XItemSelectionModelSelectionFlag_Clear)) {
            (void)XItemSelectionModel_selectSelection(
                sm, -1, -1, -1, -1, XItemSelectionModelSelectionFlag_Clear);
            runCommand &= ~(int)XItemSelectionModelSelectionFlag_Clear;
        }
        if (verticalMoved && horizontalMoved) {
            int vTop = xtv_rowLogicalToVisual(tv, top);
            int vBottom = xtv_rowLogicalToVisual(tv, bottom);
            int vLeft = xtv_logicalToVisual(tv, left);
            int vRight = xtv_logicalToVisual(tv, right);
            int total;
            int k = 0;
            int vr;
            int vc;
            if (vTop > vBottom) { int t = vTop; vTop = vBottom; vBottom = t; }
            if (vLeft > vRight) { int t = vLeft; vLeft = vRight; vRight = t; }
            total = (vBottom - vTop + 1) * (vRight - vLeft + 1);
            for (vr = vTop; vr <= vBottom; ++vr) {
                int r = xtv_rowVisualToLogical(tv, vr);
                for (vc = vLeft; vc <= vRight; ++vc, ++k) {
                    int c = xtv_visualToLogical(tv, vc);
                    int run = (k == total - 1)
                                  ? runCommand
                                  : (runCommand &
                                     ~(int)XItemSelectionModelSelectionFlag_Current);
                    if (r < 0 || c < 0) continue;
                    (void)XItemSelectionModel_selectSelection(sm, r, c, r, c,
                                                              run);
                }
            }
            return;
        }
        if (horizontalMoved) {
            int vLeft = xtv_logicalToVisual(tv, left);
            int vRight = xtv_logicalToVisual(tv, right);
            int vc;
            if (vLeft > vRight) { int t = vLeft; vLeft = vRight; vRight = t; }
            for (vc = vLeft; vc <= vRight; ++vc) {
                int c = xtv_visualToLogical(tv, vc);
                int run = (vc == vRight)
                              ? runCommand
                              : (runCommand &
                                 ~(int)XItemSelectionModelSelectionFlag_Current);
                if (c < 0) continue;
                (void)XItemSelectionModel_selectSelection(sm, top, c, bottom,
                                                          c, run);
            }
            return;
        }
        if (verticalMoved) {
            int vTop = xtv_rowLogicalToVisual(tv, top);
            int vBottom = xtv_rowLogicalToVisual(tv, bottom);
            int vr;
            if (vTop > vBottom) { int t = vTop; vTop = vBottom; vBottom = t; }
            for (vr = vTop; vr <= vBottom; ++vr) {
                int r = xtv_rowVisualToLogical(tv, vr);
                int run = (vr == vBottom)
                              ? runCommand
                              : (runCommand &
                                 ~(int)XItemSelectionModelSelectionFlag_Current);
                if (r < 0) continue;
                (void)XItemSelectionModel_selectSelection(sm, r, left, r,
                                                          right, run);
            }
            return;
        }
        command = runCommand;
    }
    (void)XItemSelectionModel_selectSelection(sm, top, left, bottom, right,
                                              command);
}

/** @brief 合并区间在视口坐标下的可视矩形（对标 QTableViewPrivate::
 *         visualSpanRect，qtableview.cpp:863-881）。
 *  @details 〔2026-11-25 G3c〕原点位置取列/行视口位置，宽/高按跨列列宽、
 *           跨行行高累计；隐藏行/列按 0 计（Qt `QHeaderView::sectionSize`
 *           对隐藏段返回 0，qheaderview.cpp:600-605）。**不**在此扣网格线
 *           （Qt 的 visualSpanRect 扣 1px，本库包络统一在末尾按 gridAdjust
 *           扣右/下，扣减点保持单一）。
 *  @param tv  目标视图（借用）。
 *  @param span 合并区间（借用；原点坐标须 >=0）。
 *  @param out 输出矩形（可视坐标；宽高为**含**网格线的全幅）。
 *  @return 跨越列/行至少合计 >0 的可见尺寸返回 true；否则 false。 */
static bool xtv_spanViewportRect(const XTableView* tv,
                                 const XTableViewSpan* span, XRect* out)
{
    int rows;
    int cols;
    int k;
    int x;
    int y;
    int w = 0;
    int h = 0;
    if (!tv || !span || !out) return false;
    if (span->row < 0 || span->column < 0) return false;
    rows = tv->m_base.m_model ? tv->m_base.m_model->m_rows : 0;
    cols = tv->m_base.m_model ? tv->m_base.m_model->m_cols : 0;
    x = XTableView_columnViewportPosition(tv, span->column);
    y = XTableView_rowViewportPosition(tv, span->row);
    for (k = span->column;
         k < span->column + span->columnSpan && k < cols; ++k) {
        if (k < 0 || XTableView_isColumnHidden(tv, k)) continue;
        w += XTableView_columnWidth(tv, k);
    }
    for (k = span->row; k < span->row + span->rowSpan && k < rows; ++k) {
        if (k < 0 || XTableView_isRowHidden(tv, k)) continue;
        h += XTableView_rowHeight(tv, k);
    }
    if (w <= 0 || h <= 0) return false;
    out->x = x;
    out->y = y;
    out->width = w;
    out->height = h;
    return true;
}

/** @brief 选区可视区域覆写（对标 QTableView::visualRegionForSelection，
 *         qtableview.h:126 / qtableview.cpp:2132-2220）。
 *  @details Qt 在「未移动段」分支（qtableview.cpp:2186-2220）里逐选区范围
 *           取 `rowViewportPosition/columnViewportPosition + rowHeight/
 *           columnWidth` 的矩形（右/下各减 gridAdjust = showGrid?1:0），
 *           只并入与视口相交者，返回矩形**集合**（QRegion）。
 *           本库按任务口径出**包络矩形**：逐范围、逐行/逐列累计可见
 *           （非隐藏且与视口相交）的行带/列带，取其 x/y 并集，最后裁到
 *           视口；右/下同样减 gridAdjust（showGrid 时 1）。
 *           〔2026-11-25 G3c〕合并区间（qtableview.cpp:2206-2214）：
 *           选区范围**包含某 span 原点**时，把该 span 的整个可视矩形
 *           （`xtv_spanViewportRect`，对标 `visualSpanRect` :863-881）
 *           并入包络；span 被覆盖格被选中不扩张（同 Qt 的
 *           `range.contains(s->top(), s->left())` 原点门）。span 矩形同样
 *           要求与视口相交（Qt :2211-2212），故离屏 span 不会凭空撑出包络。
 *           **有界差异**：① 入参不出 QItemSelection——选择集合取自视图
 *           自身 `selectionModel()`（本库 selectionChanged 槽无
 *           selected/deselected 形参，见头注）；② 返回包络而非矩形列表
 *           （内部隐藏行/列形成的空隙仍落在包络里）。
 *  @note 选择范围经 `XItemSelectionModel_selection` 直读范围表
 *        （§selrange，对标 QItemSelectionModel::selection()）。 */
static bool VXTableView_visualRegionForSelection(
    const XAbstractItemView* view, XRect* out)
{
    const XTableView* tv = (const XTableView*)view;
    XItemSelectionModel* sm;
    XItemSelection sel;
    XWidget* viewport;
    XAbstractItemModel* model;
    int rows;
    int cols;
    int vw;
    int vh;
    int n;
    int i;
    int gridAdjust;
    bool any = false;
    int minX = 0;
    int minY = 0;
    int maxX = 0;
    int maxY = 0;
    if (!tv || !out) return false;
    sm = tv->m_base.m_selectionModel;
    model = tv->m_base.m_model;
    if (!sm || !model) return false;
    viewport = XAbstractScrollArea_viewport((XAbstractScrollArea*)tv);
    vw = viewport ? XWidget_width(viewport) : XWidget_width((const XWidget*)tv);
    vh = viewport ? XWidget_height(viewport) : XWidget_height((const XWidget*)tv);
    if (vw <= 0 || vh <= 0) return false;
    rows = model->m_rows;
    cols = model->m_cols;
    gridAdjust = XTableView_showGrid(tv) ? 1 : 0;
    if (!XItemSelection_init(&sel)) return false;
    n = XItemSelectionModel_selection(sm, &sel);
    for (i = 0; i < n; ++i) {
        XItemSelectionRange rng = XItemSelection_at(&sel, i);
        int top;
        int bottom;
        int left;
        int right;
        int y0 = 0;
        int y1 = -1;
        int x0 = 0;
        int x1 = -1;
        int k;
        if (!XItemSelectionRange_isValid(&rng)) continue;
        top = XItemSelectionRange_top(&rng);
        bottom = XItemSelectionRange_bottom(&rng);
        left = XItemSelectionRange_left(&rng);
        right = XItemSelectionRange_right(&rng);
        /* 行带：跳过隐藏行与视口外的行（Qt 只并相交矩形）。 */
        for (k = top; k <= bottom; ++k) {
            int ky;
            int kh;
            if (k < 0 || k >= rows) continue;
            if (XTableView_isRowHidden(tv, k)) continue;
            ky = XTableView_rowViewportPosition(tv, k);
            kh = XTableView_rowHeight(tv, k);
            if (kh <= 0 || ky + kh <= 0 || ky >= vh) continue;
            if (y1 < y0) {
                y0 = ky;
                y1 = ky + kh;
            } else {
                if (ky < y0) y0 = ky;
                if (ky + kh > y1) y1 = ky + kh;
            }
        }
        /* 列带：跳过隐藏列与视口外的列。 */
        for (k = left; k <= right; ++k) {
            int kx;
            int kw;
            if (k < 0 || k >= cols) continue;
            if (XTableView_isColumnHidden(tv, k)) continue;
            kx = XTableView_columnViewportPosition(tv, k);
            kw = XTableView_columnWidth(tv, k);
            if (kw <= 0 || kx + kw <= 0 || kx >= vw) continue;
            if (x1 < x0) {
                x0 = kx;
                x1 = kx + kw;
            } else {
                if (kx < x0) x0 = kx;
                if (kx + kw > x1) x1 = kx + kw;
            }
        }
        /* 〔2026-11-25 G3c〕合并区间：选区**包含 span 原点** ⇒ 并入整个
           visualSpanRect（Qt qtableview.cpp:2206-2214 的
           `range.contains(s->top(), s->left())` + `visualSpanRect`），
           与视口相交才并入（Qt :2211-2212）。原点门保证「选中被覆盖格」不
           扩张（同 Qt）。 */
        {
            int si;
            for (si = 0; si < tv->m_spanCount; ++si) {
                const XTableViewSpan* sp = &tv->m_spans[si];
                XRect sr;
                if (sp->row < top || sp->row > bottom ||
                    sp->column < left || sp->column > right)
                    continue; /* 原点不在本选区范围。 */
                if (!xtv_spanViewportRect(tv, sp, &sr)) continue;
                if (sr.x + sr.width <= 0 || sr.y + sr.height <= 0 ||
                    sr.x >= vw || sr.y >= vh)
                    continue; /* 与视口不相交（Qt :2211-2212 同门）。 */
                if (y1 < y0) {
                    y0 = sr.y;
                    y1 = sr.y + sr.height;
                } else {
                    if (sr.y < y0) y0 = sr.y;
                    if (sr.y + sr.height > y1) y1 = sr.y + sr.height;
                }
                if (x1 < x0) {
                    x0 = sr.x;
                    x1 = sr.x + sr.width;
                } else {
                    if (sr.x < x0) x0 = sr.x;
                    if (sr.x + sr.width > x1) x1 = sr.x + sr.width;
                }
            }
        }
        if (y1 < y0 || x1 < x0) continue; /* 该范围无可见格。 */
        if (!any) {
            minX = x0;
            minY = y0;
            maxX = x1;
            maxY = y1;
            any = true;
        } else {
            if (x0 < minX) minX = x0;
            if (y0 < minY) minY = y0;
            if (x1 > maxX) maxX = x1;
            if (y1 > maxY) maxY = y1;
        }
    }
    XItemSelection_deinit(&sel);
    if (!any) return false;
    /* 裁到视口（Qt 只返回与视口相交/包含的部分）。 */
    if (minX < 0) minX = 0;
    if (minY < 0) minY = 0;
    if (maxX > vw) maxX = vw;
    if (maxY > vh) maxY = vh;
    /* 网格线独占 1px（Qt `rright - 1 - gridAdjust` 口径）。 */
    maxX -= gridAdjust;
    maxY -= gridAdjust;
    if (maxX <= minX || maxY <= minY) return false;
    out->x = minX;
    out->y = minY;
    out->width = maxX - minX;
    out->height = maxY - minY;
    return true;
}

#if XSTYLE_ON
/* ==================== G4：initViewItemOption（装饰随选中高亮） ==================== */

/**
 * @brief 条目选项初始化覆写（对标 QTableView::initViewItemOption，
 *        qtableview.h:112 / qtableview.cpp:1489-1493）。
 * @details Qt 6.8 原文（qtableview.cpp:1489-1493）：
 *          ```cpp
 *          void QTableView::initViewItemOption(QStyleOptionViewItem *option) const
 *          {
 *              QAbstractItemView::initViewItemOption(option);
 *              option->showDecorationSelected = true;
 *          }
 *          ```
 *          即**只多一句** `showDecorationSelected = true`。Qt 缺省
 *          `QAbstractItemView::initViewItemOption` 不写该字段（保持
 *          QStyleOptionViewItem 构造缺省 false，qstyleoption.cpp:2993），
 *          只有样式表/Windows 样式经 `SH_ItemView_ShowDecorationSelected`
 *          影响它；而表格必须**恒为真**——`PE_PanelItemViewItem` 在该位
 *          为真且选中时铺满 `option->rect`，否则只铺
 *          `SE_ItemViewItemText` 子矩形（qcommonstyle.cpp:723-733）⇒
 *          表格行选中时勾选框/图标所在的左侧区不高亮（Qt 表格无此观感）。
 *
 *          X 侧同构：基类缺省
 *          `VXAbstractItemView_initViewItemOption` 按样式 hint
 *          `XStyleSH_ItemView_ShowDecorationSelected` 取值
 *          （XAbstractItemView.c:4595-4599），而 `XCommonStyle` 该 hint
 *          返回 0（XCommonStyle.c:4656-4658）⇒ 覆写前表格的
 *          `option->m_showDecorationSelected` 恒 false。本覆写按 Qt 原文
 *          先链基类（经 `XClass_Parent` 回落
 *          `XAbstractItemView_initViewItemOption_base`，与其它派生覆写同款），
 *          再置真。
 * @note  消费端有两层，均已在位：
 *          ① `XCommonStyle` 的 `PE_PanelItemViewItem`
 *             （`xcs_drawPanelItemViewItem`，XCommonStyle.c:1333-1352）——
 *             选中 + showDecorationSelected ⇒ 填满 `m_rect`（含装饰/勾选框
 *             区），否则只填 `SE_ItemViewItemText` 子矩形
 *             （XCommonStyle.c:4925-4930：文本矩形自 `x + 13 + 16 + 4` 起）；
 *             该原语经 `CE_ItemViewItem`（XCommonStyle.c:4154-4155）到达——即
 *             Qt `QStyledItemDelegate::paint → style->drawControl(CE_ItemViewItem)`
 *             的同构路径，自定义委托按此绘制时装饰区随选中高亮。
 *          ② 本视图缺省自绘的选中底色（`VXTableView_paintEvent` 的
 *             `if (sel) XPainter_fillRect(&painter, &cell, highlight)`）
 *             本就铺满整格（含装饰区），等价于「恒 showDecorationSelected」
 *             ⇒ 缺省绘制像素不因本覆写变化，只有**委托样式路径**的
 *             选项值被纠正（与 Qt 同款）。
 * @param view   视图（const；Qt 该槽也是 const 成员）。
 * @param option 已由 `XStyleOptionViewItem_init` 初始化的选项。
 */
static void VXTableView_initViewItemOption(const XAbstractItemView* view,
                                           XStyleOptionViewItem* option)
{
    if (!option) return;
    /* 链基类：状态位清位（MouseOver/HasFocus/非焦点 Active）/decorationSize
     * 回落/对齐与省略缺省/样式提示读 showDecorationSelected——逐条与 Qt
     * QAbstractItemView::initViewItemOption 同源（XAbstractItemView.c:4547 起）。 */
    XClass_Parent(XAbstractItemView, EXAbstractItemView_InitViewItemOption,
                  void (*)(const XAbstractItemView*, XStyleOptionViewItem*))(
        view, option);
    /* Qt 只多这一句（qtableview.cpp:1492）。 */
    option->m_showDecorationSelected = true;
}
#endif /* XSTYLE_ON */

/* ==================== 绘制（model 数据通路） ==================== */

/* 条目几何虚槽：转发到表格既有 (row,col) 几何（含列宽/表头区/隐藏/滚动
 * 偏移口径；供基类编辑器摆放/scrollTo/尺寸提示虚分派，对标
 * QTableView::visualRect 对 QAbstractItemView::visualRect 的覆写）。 */
static bool VXTableView_visualRect(const XAbstractItemView* view, int row,
                                   int col, XRect* out)
{
    XTableView* tv = (XTableView*)view;
    if (!tv || !out) return false;
    *out = XTableView_visualRect(tv, row, col);
    return out->width > 0 && out->height > 0;
}


/** @brief 调色板取色助手（对照 XTableWidget.c xtw_color 范式；
 *  根因：自绘配色硬编码不读调色板，非默认调色板下仍白底黑字）。 */
static uint32_t xtv_color(const XTableView* self, XPaletteColorRole role)
{
#if XPALETTE_ON
    XPalette palette = XWidget_palette((XWidget*)self);
    XColor c = XPalette_color(&palette, XPaletteColorGroup_Current, role);
    return XColor_rgba(&c);
#else
    (void)self; (void)role;
    return 0xFF000000u;
#endif
}

/** @brief 两色按 t/100 线性混合（对标 Qt mergedColors；
 *         表头按压段「Button 向 Dark 调暗」与 XCommonStyle 的
 *         xcs_drawHeaderSection 同参数 t=45，两处表头外观一致）。 */
static uint32_t xtv_merged(uint32_t a, uint32_t b, int t)
{
    uint32_t ar = (a >> 16) & 0xFFu, ag = (a >> 8) & 0xFFu, ab = a & 0xFFu;
    uint32_t br = (b >> 16) & 0xFFu, bg = (b >> 8) & 0xFFu, bb = b & 0xFFu;
    uint32_t r = (ar * (uint32_t)(100 - t) + br * (uint32_t)t) / 100u;
    uint32_t g = (ag * (uint32_t)(100 - t) + bg * (uint32_t)t) / 100u;
    uint32_t bl = (ab * (uint32_t)(100 - t) + bb * (uint32_t)t) / 100u;
    return 0xFF000000u | (r << 16) | (g << 8) | bl;
}

/* ==================== 鼠标：角按钮 / 行头区（[B7 2026-11-18]） ==================== */

/** @brief 点是否在行头带内（x < 行头宽；含表角与行号列）。 */
static bool xtv_inVHeaderStrip(const XTableView* self, int x)
{
    return x >= 0 && x < xtv_vHeaderW(self);
}

/** @brief 左键按下：角矩形内吞事件（其余行为不变）；行号列按行选中
 *         （Qt verticalHeader 的 sectionPressed → selectRow，
 *         qtableview.cpp:1432-1439）。
 *  @details [table-header 子控件化 2026-11-28] 按压态/点击全选全部移交
 *           角按钮**子控件**（XAbstractButton 状态机 + clicked→selectAll
 *           接线；事件经 childAt 靶选落子件——XWindowSystemInterface 的
 *           靶选与 Qt 的 childAt 分发同构）。视图侧只保留「角矩形吞事件」
 *           守卫：覆盖角按钮禁用（开关关/视图禁用 ⇒ 靶选上溯回视图）与
 *           测试直投视图两个到达路径，行为与 Qt 子件覆盖该角的口径一致
 *           （吞掉、不选中、不透传表体）。 */
static void VXTableView_mousePressEvent(XWidget* self, XEvent* event)
{
    XTableView* tv = (XTableView*)self;
    XMouseEvent* me;
    XPoint pos;
    XRect corner;
    if (tv && event &&
        XEvent_type(event) == XEVENT_TYPE_MOUSE_BUTTON_PRESS) {
        me = (XMouseEvent*)event;
        pos = XMouseEvent_position(me);
        corner = XTableView_cornerRect(tv);
        if (!XRect_isNull(&corner) &&
            pos.x >= corner.x && pos.x < corner.x + corner.width &&
            pos.y >= corner.y && pos.y < corner.y + corner.height) {
            /* 角矩形是子控件领地：无论开关状态一律吞掉（Qt 里角子件
             * 覆盖该角，事件不会落到视图/表头上）。 */
            XEvent_accept(event);
            return;
        }
        if (XMouseEvent_button(me) == XMouseButton_LeftButton &&
            xtv_inVHeaderStrip(tv, pos.x) && pos.y >= XTV_HEADER_H) {
            int row = XTableView_rowAt(tv, pos.y);
            if (row >= 0) XTableView_selectRow(tv, row);
            XEvent_accept(event);
            return;
        }
    }
    XClass_Parent(XAbstractItemView, EXWidget_MousePressEvent,
                  XWidgetEventSlot)(self, event);
}

/** @brief 左键释放：角矩形内吞事件（按压态/全选已移交子控件）；
 *         其余交基类。 */
static void VXTableView_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    XTableView* tv = (XTableView*)self;
    XMouseEvent* me;
    XPoint pos;
    XRect corner;
    if (tv && event &&
        XEvent_type(event) == XEVENT_TYPE_MOUSE_BUTTON_RELEASE) {
        me = (XMouseEvent*)event;
        pos = XMouseEvent_position(me);
        corner = XTableView_cornerRect(tv);
        if (!XRect_isNull(&corner) &&
            pos.x >= corner.x && pos.x < corner.x + corner.width &&
            pos.y >= corner.y && pos.y < corner.y + corner.height) {
            XEvent_accept(event);
            return;
        }
    }
    XClass_Parent(XAbstractItemView, EXWidget_MouseReleaseEvent,
                  XWidgetEventSlot)(self, event);
}

static void VXTableView_paintEvent(XWidget* self, XEvent* event)
{
    XTableView* tv = (XTableView*)self;
    XAbstractItemView* view = &tv->m_base;
    XAbstractItemModel* model = view->m_model;
    XPainter painter;
    XImage* image;
    XRect r;
    XRect dirty;
    XPoint offset;
    uint32_t base;
    uint32_t highlight;
    uint32_t highlightedText;
    uint32_t alternateBase;
    int row;
    int col;
    int v;
    int cols;
    int rows;
    int x;
    int y;
    int offX;
    int offY;
    int fontHeight;
    int vHeaderW;
    int firstVis;
    int firstVisX;
    XFont viewFont;
    bool viewFontReady = false;
    bool wrap = tv && tv->m_wordWrap;
    if (!tv) return;
    image = XWidget_paintImage(self);
    if (!image) return;
    XRect_init(&r, 0, 0, XWidget_width(self), XWidget_height(self));
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, image)) {
        XPainter_deinit(&painter);
        return;
    }
    /* paintImage 返回的是顶层窗口后备存储，须按控件偏移平移到局部
     * 原点（对标 XListView 已修范式与派生类 XTableWidget.c 同款；
     * 根因：缺平移时非零嵌入偏移下全部内容直绘到窗口 (0,0)）。 */
    offset = XWidget_paintOffset(self);
    if (offset.x != 0 || offset.y != 0)
        XPainter_translate(&painter, (float)offset.x, (float)offset.y);
    /* [局部刷新 2026-11-22] 脏区裁剪（对齐 Qt drawWidget 的 systemClip；
     * 与 XTreeView.c 的 VXTreeView_paintEvent / XTableWidget.c 同范式）：
     * PAINT 入口取事件矩形（widget 局部坐标），非 PAINT 入口（repaint/
     * grab；event 为 NULL 或类型不符）按整控件兜底。稳态小脏区
     * （dataChanged → 行/格级 updateRect）不再整表重绘。
     * 矩形先与控件矩形求交：PAINT 区域可能带负原点/越界残框。
     * 本视图此前全程无裁剪，行/列越出控件矩形的部分会直绘到顶层后备
     * 存储的相邻区域；裁剪到控件矩形同时也收口了这一越界绘制（控件
     * 矩形内的像素不变）。 */
    if (event && XEvent_type(event) == XEVENT_TYPE_PAINT)
        dirty = XPaintEvent_rect((const XPaintEvent*)event);
    else
        dirty = r;
    if (dirty.x < 0) { dirty.width += dirty.x; dirty.x = 0; }
    if (dirty.y < 0) { dirty.height += dirty.y; dirty.y = 0; }
    if (dirty.x + dirty.width > r.width)
        dirty.width = r.width - dirty.x;
    if (dirty.y + dirty.height > r.height)
        dirty.height = r.height - dirty.y;
    if (dirty.width <= 0 || dirty.height <= 0) {
        XPainter_end(&painter);
        XPainter_deinit(&painter);
        return;
    }
    /* 视图族配色消费调色板（对标 Qt item view 的
     * Base/Highlight/HighlightedText/AlternateBase；WindowText 的条目
     * 文本着色自 [delegate-gate 2026-11-28] 起归缺省 Paint 的调色板段，
     * 视图侧不再取）：
     * 默认调色板下 AlternateBase=(247,247,247) 与历史硬编码逐位一致，
     * 零视觉漂移；非默认调色板下随板取色。 */
    base            = xtv_color(tv, XPaletteColorRole_Base);
    highlight       = xtv_color(tv, XPaletteColorRole_Highlight);
    highlightedText = xtv_color(tv, XPaletteColorRole_HighlightedText);
    alternateBase   = xtv_color(tv, XPaletteColorRole_AlternateBase);
#if XPAINTER_CLIP_ON
    /* [局部刷新 2026-11-22] 底色/表头段/数据格/网格线/角按钮/行号列统一
     * 限制在脏区内：行级跳过负责省掉不相交行的绘制，本裁剪负责把
     * **相交行内**落在脏区外的像素裁掉。XPAINTER_CLIP_ON=0 的裁剪构建里
     * 行/列级跳过不依赖裁剪仍成立。 */
    XPainter_setClipRect(&painter, &dirty,
                         XPainterClipOperation_ReplaceClip);
#endif /* XPAINTER_CLIP_ON */
    XPainter_fillRect(&painter, &dirty, base);
    if (!model) {
        /* 无模型：画空表头提示。行头区可见时先铺行头带与角按钮
         * （Qt 的 verticalHeader 子控件与模型无关，0 段时仍占带）；
         * 缺省隐藏 ⇒ 与改前逐像素一致。 */
        int wh0 = xtv_vHeaderW(tv);
        if (wh0 > 0) {
            XRect vr;
            XRect_init(&vr, 0, XTV_HEADER_H, wh0,
                       r.height - XTV_HEADER_H);
            if (vr.height > 0)
                XPainter_fillRect(&painter, &vr,
                                  xtv_color(tv, XPaletteColorRole_Button));
            /* [table-header 子控件化 2026-11-28] 角按钮不再是视图自绘：
             * 子控件自己的 paintEvent 走 paintTree（先父后子）覆盖本带，
             * 视图绘制在此不再画角。 */
        }
        XPainter_setPen(&painter, 0xFF888888u);
        XPainter_drawText(&painter, 4, 16, "（无模型）", 0xFF888888u);
        XPainter_end(&painter);
        XPainter_deinit(&painter);
        return;
    }
    rows = xtv_effectiveRows(tv);
    cols = xtv_effectiveCols(tv);
    /* [Qt 对齐 2026-11-18] wordWrap 时的文本字体：取一次视图字体供本帧
     * 全部未设 FontRole 的格子共用（XItemDelegate_drawText 的布局字体与
     * 行高测算同源；逐格 XWidget_font 会深拷贝字体串，代价过高）。 */
    if (wrap) {
        viewFont = XWidget_font((const XWidget*)tv);
        viewFontReady = true;
    }
    /* 行/列数变化生效入口：先同步隐藏状态表覆盖当前模型尺寸。 */
    xtv_syncHiddenTables(tv);
    xtv_updateScrollRanges(tv);
    xtv_scrollOffsets(tv, &offX, &offY);
    vHeaderW = xtv_vHeaderW(tv);
    /* [局部刷新 2026-11-22] 表头基线字体度量（表头带脏区跳过判定的
     * 下界来源；与下方标题 drawText 同一 painter 字体）。wordWrap 行
     * 文本走视图字体（viewFont）而非 painter 缺省字体 ⇒ 取两者较大值，
     * 行墨迹包络不会因两套字体度量差而偏窄。逐格 FontRole 的更大字体
     * 与 XTreeView 同口径未逐格度量（登记为已知边界：行高/文本区由
     * 视图几何约束，超大 RoleFont 文本越出行的像素本就依赖控件裁剪）。 */
    fontHeight = XPainter_textHeight(XPainter_font(&painter));
    if (viewFontReady) {
        int wrapFontH = XPainter_textHeight(&viewFont);
        if (wrapFontH > fontHeight) fontHeight = wrapFontH;
    }
    if (fontHeight < 1) fontHeight = 1;
    /* 表头区（水平随内容滚动）。
     * [局部刷新 2026-11-22] 表头带自身是一个元素：脏区整体在带下（含
     * 标题字形可能的向下溢出）⇒ 整段不画（省掉底色填充 + 逐列标题
     * 整形）。标题文本无省略宽保证、可横向越过本列（连续 drawText），
     * 故**不做列级横向反算**——带内相交时整段重画，由 painter 裁剪
     * 收口（与 XTreeView 表头带同一保守策略）。 */
    {
        XRect hr = { 0, 0, r.width, XTV_HEADER_H };
        int headerBottom = XTV_HEADER_H - 6 + fontHeight + 3;
        if (headerBottom < XTV_HEADER_H) headerBottom = XTV_HEADER_H;
        if (dirty.y < headerBottom) {
        /* [B26 2026-11-23] highlightSections 真消费（此前裸视图表头带
         * 恒画 0xFFF0F0F0 底、不读选择模型 ⇒ 与 XTableWidget 自绘水平带
         * 及 XHeaderView paintSection 两套口径）。状态口径逐字对 Qt
         * QHeaderView::initStyleOptionForIndex（qheaderview.cpp:2860-2878）：
         * clickable 门控；按压段 ⇒ Sunken；否则 highlightSections 开启
         * 且选择模型非空时——列内**相交** ⇒ On（Highlight 底）、整列
         * 选中再补 Sunken（按压底）。空选区短路（O(1)），避免逐列线性
         * 扫选区。 */
        XHeaderView* hh = XTableView_horizontalHeader(tv);
        XItemSelectionModel* hsm = XHeaderView_selectionModel(hh);
        bool hClickable = hh && XHeaderView_sectionsClickable(hh);
        bool hHighlight = hClickable && XHeaderView_highlightSections(hh) &&
                          hsm &&
                          XItemSelectionModel_selectedCount(hsm) > 0;
        XPainter_fillRect(&painter, &hr, 0xFFF0F0F0u);
        /* [B7 2026-11-18] 列段带自行头右缘起（行头隐藏时 == 改前 -offX）。 */
        x = vHeaderW - offX;
        /* [K-68 残留 a 2026-11-14] 段带按**视觉序**遍历（对标 Qt
         * QTableView::paintEvent 外层视觉序 visualColumnIndex 后
         * logicalIndex 换算取段语义，qtableview.cpp:1600-1611）；段文本
         * （headerData）与列宽仍按换算后的逻辑列取。未拖拽时映射恒等，
         * 与旧逻辑序遍历逐位一致。 */
        for (v = 0; v < cols && x < r.width; ++v) {
            int w;
            const char* text;
            bool hOn;
            bool hSunken;
            uint32_t hInk;
            /* 声明在列循环层：buf 指针经 text 活到 drawText 之后
             * （块内声明出块即死，ASan stack-use-after-scope）。 */
            char buf[16];
            col = xtv_visualToLogical(tv, v);
            if (col < 0 || col >= cols) continue;
            if (xtv_hiddenRaw(tv->m_colHidden, tv->m_colHiddenCount, col))
                continue; /* 隐藏列占宽 0：跳过表头段。 */
            w = XTableView_columnWidth(tv, col);
            text = XAbstractItemModel_headerData_2(model, col, 0);
            if (!text || !text[0]) {
                XSnprintf(buf, sizeof(buf), "%d", col + 1);
                text = buf;
            }
            /* 选中/按压态（口径见块首注释）：On ⇒ Highlight 底 + 高亮
             * 文字；仅 Sunken（按压/整列选中）⇒ Button 向 Dark 调暗底。 */
            hOn = false;
            hSunken = false;
            if (hClickable) {
                if (XHeaderView_pressedSection(hh) == col) {
                    hSunken = true;
                } else if (hHighlight) {
                    if (XItemSelectionModel_columnIntersectsSelection(hsm,
                                                                     col))
                        hOn = true;
                    if (XItemSelectionModel_isColumnSelected(hsm, col))
                        hSunken = true;
                }
            }
            if (hOn || hSunken) {
                XRect hcell;
                XRect_init(&hcell, x, 1, w, XTV_HEADER_H - 1);
                XPainter_fillRect(&painter, &hcell,
                                  hOn ? highlight
                                      : xtv_merged(0xFFF0F0F0u,
                                                   xtv_color(tv,
                                                       XPaletteColorRole_Dark),
                                                   45));
            }
            hInk = hOn ? highlightedText : 0xFF444444u;
            XPainter_setPen(&painter, hInk);
            XPainter_drawText(&painter, x + 4, XTV_HEADER_H - 6, text,
                              hInk);
            XPainter_setPen(&painter, 0xFFCCCCCCu);
            XPainter_drawLine(&painter, x + w - 1, 1, x + w - 1,
                              XTV_HEADER_H - 1);
            x += w;
        }
        }
    }
    /* 数据区网格（合并区间：原点格按合并宽高绘制，被覆盖格跳过）。
     * [局部刷新 2026-11-22] 行级反算：
     *   - 统一行高快路径（无 wordWrap 自动测高、无逐行行高覆写、无
     *     隐藏行、无合并区间）⇒ 闭式首行：
     *       first = (dirty.y - pad + offY - HEADER_H) / rowH
     *     负值经 C 截断后夹到 0，与 floor 后再夹 0 的结果一致；pad =
     *     fontHeight + 3 覆盖上一行文本/勾选装饰向下溢出的墨迹，避免
     *     跳过「墨迹底部伸进脏区」的行。
     *   - 其余情况（行高逐行可变/隐藏行/合并区间）从 0 起按行累加 y，
     *     用行墨迹纵向包络 [inkTop, inkBottom) 跳过：包络整体在脏区
     *     上方 ⇒ 跳过本行绘制（仍 y += rh 保持后续行几何）；包络顶已
     *     到脏区底 ⇒ 其后行只会更低，直接收口。
     */
    y = XTV_HEADER_H - offY;
    row = 0;
    if (!tv->m_wordWrap && tv->m_rowHeightCount <= 0 &&
        tv->m_rowHiddenCount <= 0 && tv->m_spanCount <= 0) {
        int rowH = xtv_defaultRowHeight(tv);
        int pad = fontHeight + 3;
        int first;
        /* 勾选框在矮行里可上下各溢出 box/2，pad 至少要盖住它。 */
        if (pad < XTV_ROLE_CHECK_BOX + 3) pad = XTV_ROLE_CHECK_BOX + 3;
        first = (dirty.y - pad + offY - XTV_HEADER_H) / rowH;
        if (first < 0) first = 0;
        if (first > rows) first = rows;
        row = first;
        y = XTV_HEADER_H + first * rowH - offY;
    }
    /* [局部刷新 2026-11-22] 列级反算（无合并区间时只做一次）：列宽与
     * 视觉序不随行变化 ⇒ 预扫一遍求出第一个「右缘越过脏区左缘」的
     * 可见列（firstVis）及其视口 x（firstVisX），各行从该列起画；否则
     * 横向滚动后每行都要把左侧屏外列空走一遍。隐藏列占宽 0 照旧跳过；
     * 预扫终止于 dirty.x（脏区左缘）而非 dirty 右缘——右缘由逐格
     * `x >= dirty.x+dirty.width` 的 break 收口（只需一次比较）。
     * 合并区间存在时不预扫：原点格可自屏外跨列覆盖脏区，退回视觉列 0
     * 起逐格累加/跳过（保留合并宽命中）。 */
    firstVis = 0;
    firstVisX = vHeaderW - offX;
    if (tv->m_spanCount <= 0) {
        int px = firstVisX;
        for (v = 0; v < cols; ++v) {
            int w2;
            col = xtv_visualToLogical(tv, v);
            if (col < 0 || col >= cols) continue;
            if (xtv_hiddenRaw(tv->m_colHidden, tv->m_colHiddenCount, col))
                continue;
            w2 = XTableView_columnWidth(tv, col);
            if (w2 > 0 && px + w2 > dirty.x) break;
            px += w2;
        }
        firstVis = v;
        firstVisX = px;
    }
    for (; row < rows && y < r.height; ++row) {
        int rh;
        int rowBottom;
        int inkTop;
        int inkBottom;
        if (xtv_hiddenRaw(tv->m_rowHidden, tv->m_rowHiddenCount, row))
            continue; /* 隐藏行占高 0：不绘制也不累计高度。 */
        /* [Qt 对齐 2026-11-18] 逐行取高（与 rowAt/rowViewportPosition/
         * visualRect 同一入口 XTableView_rowHeight——此前绘制恒用全局
         * m_rowHeight ⇒ 逐行覆写与 0 高行画不出来，绘制与命中/几何
         * 两套口径；Qt 绘制按 d->verticalHeader 段几何同源）。 */
        rh = XTableView_rowHeight(tv, row);
        rowBottom = y + rh;
        /* [局部刷新 2026-11-22] 合并区间原点格的墨迹可向下跨行：行带
         * 整体在脏区上方时，若本行有合并原点且合并高触及脏区，则本行
         * 仍须绘制（原点格在**本行**绘制一次、覆盖后续被合并行）。
         * 仅在「本可跳过」时扫描区间表，正常相交行零额外开销。 */
        if (tv->m_spanCount > 0 && rowBottom <= dirty.y) {
            int si;
            for (si = 0; si < tv->m_spanCount; ++si) {
                const XTableViewSpan* sp = &tv->m_spans[si];
                int i2;
                int spanH = 0;
                if (sp->row != row) continue;
                if (sp->column < 0 || sp->column >= cols) continue;
                if (xtv_hiddenRaw(tv->m_colHidden, tv->m_colHiddenCount,
                                  sp->column)) continue;
                for (i2 = row; i2 < row + sp->rowSpan; ++i2)
                    if (!xtv_hiddenRaw(tv->m_rowHidden,
                                       tv->m_rowHiddenCount, i2))
                        spanH += XTableView_rowHeight(tv, i2);
                if (y + spanH > dirty.y) { rowBottom = y + spanH; break; }
            }
        }
        /* [局部刷新 2026-11-22] 行墨迹纵向包络（按绘制路径同源度量）：
         * 行带 [y, y+rowBottom) + 文本基线 y+rowBottom-6（合并原点格的
         * 基线以合并高计）+ 勾选框（cellH 小于框高时上下各可溢出
         * box/2）；上下再各留 3px 字形/装饰线余量。非换行/换行/委托
         * 绘制都被行矩形或网格收在行带内，包络只会偏宽不会漏画。 */
        inkTop = y;
        if (y + rowBottom - 6 - fontHeight - 3 < inkTop)
            inkTop = y + rowBottom - 6 - fontHeight - 3;
        if (y + (rh - XTV_ROLE_CHECK_BOX) / 2 < inkTop)
            inkTop = y + (rh - XTV_ROLE_CHECK_BOX) / 2;
        inkBottom = rowBottom;
        if (y + rowBottom - 6 + fontHeight + 3 > inkBottom)
            inkBottom = y + rowBottom - 6 + fontHeight + 3;
        if (y + (rh - XTV_ROLE_CHECK_BOX) / 2 + XTV_ROLE_CHECK_BOX >
            inkBottom)
            inkBottom = y + (rh - XTV_ROLE_CHECK_BOX) / 2 +
                        XTV_ROLE_CHECK_BOX;
        if (inkBottom <= dirty.y) {
            y += rh; /* 行整体在脏区上方：仍推进 y 保持后续行几何。 */
            continue;
        }
        if (inkTop >= dirty.y + dirty.height) break;
        /* [B7 2026-11-18] 数据列自行头右缘起（行头隐藏时 == 改前 -offX）。
         * [局部刷新 2026-11-22] 从循环前预扫出的首个相交列起画
         * （firstVis/firstVisX），不再每行从视觉列 0 空走屏外列。 */
        v = firstVis;
        x = firstVisX;
        /* [K-68 残留 a 2026-11-14] 数据格按**视觉序**遍历（对标 Qt
         * QTableView::paintEvent 外层 visualColumnIndex 后 logicalIndex
         * 换算取格几何，qtableview.cpp:1600-1611；几何由
         * columnViewportPosition(logical) 视觉序承载——与命中
         * columnAt 同一映射入口）。换算后的 col 是逻辑列，数据/选中/
         * role/合并区间全按逻辑索引取。 */
        for (; v < cols && x < r.width; ++v) {
            int w;
            int cellH = rh;
            bool sel;
            col = xtv_visualToLogical(tv, v);
            if (col < 0 || col >= cols) continue;
            if (xtv_hiddenRaw(tv->m_colHidden, tv->m_colHiddenCount, col))
                continue; /* 隐藏列占宽 0：跳过单元格。 */
            w = XTableView_columnWidth(tv, col);
            {
                const XTableViewSpan* span = xtv_spanFind(tv, row, col);
                if (span && (span->row != row || span->column != col)) {
                    x += w;
                    continue; /* 被覆盖格不绘制：由原点格合并覆盖。 */
                }
                if (span) {
                    /* 原点格：合并宽高=区间内可见列宽/行高之和（逐行取高，
                     * 与上方 rh 同口径——[Qt 对齐 2026-11-18]）。 */
                    int i2;
                    w = 0;
                    cellH = 0;
                    for (i2 = col; i2 < col + span->columnSpan; ++i2)
                        if (!xtv_hiddenRaw(tv->m_colHidden,
                                           tv->m_colHiddenCount, i2))
                            w += XTableView_columnWidth(tv, i2);
                    for (i2 = row; i2 < row + span->rowSpan; ++i2)
                        if (!xtv_hiddenRaw(tv->m_rowHidden,
                                           tv->m_rowHiddenCount, i2))
                            cellH += XTableView_rowHeight(tv, i2);
                }
            }
            if (w <= 0 || cellH <= 0) {
                x += XTableView_columnWidth(tv, col);
                continue; /* 区间整体不可见：占位推进后跳过。 */
            }
            /* [局部刷新 2026-11-22] 列级跳过：格矩形与脏区横向不相交
             * ⇒ 本格全部图元（底色/文本/勾选/装饰/网格线——竖线在
             * x+w-1、横线止于 x+w-1，均在 [x, x+w) 内）都落在脏区外。
             * 列 x 随视觉序单调右移 ⇒ 越过脏区右缘后本行余列直接
             * 收口（break 只退出内层列循环，行循环继续）。合并原点格
             * 的 w 已是合并宽，跨列覆盖的脏区仍能命中。 */
            if (x >= dirty.x + dirty.width) break;
            if (x + w <= dirty.x) {
                x += w;
                continue;
            }
            sel = view->m_selectionModel &&
                  XItemSelectionModel_isSelected(
                      view->m_selectionModel, row, col);
            {
                XRect cell = { x, y, w, cellH };
                if (sel)
                    XPainter_fillRect(&painter, &cell, highlight);
                else if (view->m_alternatingRowColors && (row & 1))
                    XPainter_fillRect(&painter, &cell, alternateBase);
            }
            {
                /* 绘制面走委托（[delegate-gate 2026-11-28] 打开缺省委托
                 * paint 消费闸）：每格解析生效委托（缺省懒创建内建缺省
                 * 委托）并**一律**经 XItemDelegate_paint_base 绘制该格条目
                 * 内容——对标 Qt QTableViewPrivate::drawCell 的统一调用
                 * `q->itemDelegateForIndex(index)->paint(painter, opt,
                 * index)`（qtableview.cpp:1023-1055）：视图不再自绘条目
                 * 内容（paintOverridden 闸拆除），不存在「自绘 + 委托」
                 * 双画。视图的**选中/交替行底色**（上方）与**网格线**
                 * （下方）仍由视图绘制（对标 Qt 的
                 * PE_PanelItemViewRow 与表格线归视图）；勾选框/装饰/文本
                 * /焦点框由生效委托绘制——缺省委托经
                 * XItemDelegate_paint_base 用缺省槽（背景/勾选/装饰/
                 * 文本/焦点），自定义委托覆写 Paint 时替代缺省槽。 */
                XItemDelegate* cellDelegate =
                    XAbstractItemView_resolveDelegate(view, row, col);
                if (cellDelegate) {
                    XStyleOptionViewItem opt;
                    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
                    /* [Qt 对齐 2026-11-22] initViewItemOption 接线（对标
                     * QAbstractItemView::initViewItemOption，qabstractitem-
                     * view.cpp:3903-3930）：本视图的绘制用 option 此前只
                     * 填了 rect/state/font/text/省略/对齐，iconSize 的规范
                     * 落点 m_decorationSize 恒为 0 ⇒ setIconSize 对委托绘制
                     * 是死端口。此处按 **Qt 的调用顺序**在 init 之后、逐条目
                     * 字段之前调用：base 写入的 displayAlignment（缺省
                     * Left|VCenter）/textElideMode 随后被本视图的逐条目
                     * TextAlignmentRole / 视图省略模式覆盖——与 Qt
                     * QStyledItemDelegate::initStyleOption 的「先基类缺省、
                     * 后角色覆写」同序；若改到字段填完后调用会覆盖逐条目
                     * 对齐，像素/行为都会变。〔2026-11-25 G4〕
                     * showDecorationSelected 已由本类覆写置真（
                     * VXTableView_initViewItemOption），委托按
                     * CE_ItemViewItem/PE_PanelItemViewItem 绘制时选中高亮
                     * 铺满整格（含装饰区）；本视图的选中底色本就铺满整格
                     * （上方 fillRect），缺省 Paint 的选中段同色幂等。
                     * decorationPosition/decorationAlignment 在本绘制路径
                     * 仍无消费方。 */
#if XSTYLE_ON
                    XAbstractItemView_initViewItemOption_base(view, &opt);
#endif /* XSTYLE_ON */
                    opt.m_base.m_rect = (XRect){ x, y, w, cellH };
                    opt.m_base.m_state =
                        (sel ? XStyleState_Selected : XStyleState_None) |
                        XStyleState_Enabled | XStyleState_Item;
                    /* [2026-11-28 drawFocus 接线] State_HasFocus（对标
                     * QTableViewPrivate::drawCell，qtableview.cpp:1047-1052：
                     * `if (index == q->currentIndex()) { focus =
                     * (q->hasFocus() || viewport->hasFocus()) && current
                     * 有效; if (focus) opt.state |= State_HasFocus; }`）——
                     * 仅**当前格**且视图持焦点时置位（行/列相等即当前索引
                     * 有效，循环变量 row/col 恒 >=0）；委托缺省 Paint 据此
                     * 画 PE_FrameFocusRect（qitemdelegate.cpp:703-722
                     * drawFocus 的门禁）。[delegate-gate 2026-11-28] 缺省
                     * 委托路径同样经过本构造点 ⇒ 当前格焦点框在裸视图
                     * 可见（Qt 同款视觉，此前只服务覆写链）。 */
                    if (row == view->m_currentRow &&
                        col == view->m_currentColumn &&
                        XWidget_hasFocus((const XWidget*)tv))
                        opt.m_base.m_state |= XStyleState_HasFocus;
                    opt.m_base.m_palette = XWidget_palette((XWidget*)tv);
                    /* m_font 是 XStyleOptionViewItem 自己的字段（对标 Qt
                     * QStyleOptionViewItem::font），不在基类 m_base 上。
                     * [Qt 对齐 2026-11-18] 未设 FontRole 时下发视图字体
                     * （Qt initViewItemOption 的 option->font = font()），
                     * 自定义委托的换行/测高才有与视图一致的字体；同时按
                     * wordWrap 置 WrapText 特征位（qabstractitemview.cpp:
                     * 3926-3927 的 wrapItemText 分支）。 */
                    {
                        const XFont* cellFont =
                            XAbstractItemView_itemFont(view, row, col);
                        opt.m_font = cellFont ? cellFont
                                              : (viewFontReady ? &viewFont
                                                               : NULL);
                    }
                    opt.m_base.m_text = XAbstractItemView_itemText(
                        view, row, col, XItemDataRole_DisplayRole);
                    opt.m_textElideMode =
                        XAbstractItemView_textElideMode(view);
                    opt.m_features = wrap
                        ? XStyleOptionViewItemFeature_WrapText
                        : XStyleOptionViewItemFeature_None;
                    /* [2026-11-28 drawCheck 接线] CheckStateRole 转发（对标
                     * QStyledItemDelegate::initStyleOption 的
                     * HasCheckIndicator 特征位 + checkState，qstyleditem-
                     * delegate.cpp:280-282 `value = dataForRole(CheckStateRole);
                     * if (isValid) features |= HasCheckIndicator`）：视图 role
                     * 叠加存储**显式设置**
                     * 才带特征位（itemCheckState 的 -1=未设置，不画、不占
                     * 特征位）；委托缺省 Paint 据此经样式画
                     * PE_IndicatorItemViewItemCheck（qitemdelegate.cpp:730-767
                     * drawCheck）。[delegate-gate 2026-11-28] 缺省委托路径
                     * 同样经过本构造点 ⇒ 勾选框统一由生效委托绘制（视图
                     * 自绘已拆除，无双画）。 */
                    {
                        int cellCheck =
                            XAbstractItemView_itemCheckState(view, row, col);
                        if (cellCheck >= 0) {
                            opt.m_features |=
                                XStyleOptionViewItemFeature_HasCheckIndicator;
                            opt.m_checkState = (uint8_t)cellCheck;
                        }
                    }
                    /* 对齐（Qt 口径 [delegate-gate 2026-11-28]）：role 只在
                     * **显式设置**时覆盖缺省——initViewItemOption 已写
                     * Left|VCenter（qabstractitemview.cpp:3906-3927 的
                     * displayAlignment 缺省），无 role 时保留它（QStyledItem
                     * Delegate::initStyleOption 的「先缺省、后 role」同序）。
                     * 此前无 role 时用 0 覆盖，文本会落回 drawTextRect 的
                     * 「未置位=左/底」兜底；现在与 XListView 的条件覆盖
                     * 同款。 */
                    {
                        int cellAlign =
                            XAbstractItemView_itemTextAlignment(view, row,
                                                                col);
                        if (cellAlign != 0)
                            opt.m_displayAlignment = (uint32_t)cellAlign;
                        else if (wrap)
                            /* [L4717 2026-12-01] 同 XListView：换行路径
                             * 剔基类缺省 VCENTER 位 ⇒ 委托换行分支落条目
                             * 矩形顶对齐（显式 TextAlignmentRole 的
                             * VCenter/Bottom 保留；wrap=false 走单行路径
                             * 缺省竖直居中，像素零漂移）。 */
                            opt.m_displayAlignment &=
                                ~(uint32_t)XPAINTER_TEXT_ALIGN_VCENTER;
                    }
                    XItemDelegate_paint_base(cellDelegate, &painter, &opt,
                                            view, row, col);
                }
            }
            if (tv->m_gridVisible) {
                XPainter_setPen(&painter, 0xFFDDDDDDu);
#if XPAINTER_PENSTYLE_ON
                /* setPen(颜色) 会重置为实线，风格须在其后设置。
                 * [Qt 对齐 2026-11-18] gridStyle 数值与 XPainterPenStyle
                 * 逐一相同（NoPen=0..CustomDash=6）⇒ 直接映射，Solid/
                 * Dash/Dot/DashDot/DashDotDot/CustomDash 六型全生效。 */
                if (tv->m_gridStyle >= XTABLEVIEW_GRID_SOLID &&
                    tv->m_gridStyle <= XTABLEVIEW_GRID_CUSTOMDASH)
                    XPainter_setPenStyle(
                        &painter, (XPainterPenStyle)tv->m_gridStyle);
#endif /* XPAINTER_PENSTYLE_ON */
                XPainter_drawLine(&painter, x + w - 1, y, x + w - 1,
                                  y + cellH - 1);
                XPainter_drawLine(&painter, x, y + cellH - 1, x + w - 1,
                                  y + cellH - 1);
            }
            x += w;
        }
        y += rh;
    }
    /* [B7 2026-11-18] 左上角按钮先画（只占 y<表头高，与行头带不重叠，
     * 且不受行头带的裁剪状态影响）；行头区再覆盖数据格（横向滚动让
     * 数据格画进行头带时，行号列盖在其上——Qt 里垂直表头是独立子控件、
     * 层级高于 viewport）。两者都在行头隐藏时无操作 ⇒ 缺省零漂移。
     * [局部刷新 2026-11-22] 两者都是**跨行整列/固定角**的合成元素，
     * 按自身矩形与脏区相交条件整段保留或整段跳过（与 XTreeView 焦点框/
     * 表头带同一保守策略）：
     *   - 角按钮矩形 = (0,0,行头宽,表头高)：脏区与它不相交 ⇒ 无像素；
     *   - 行头列 = x∈[0,行头宽)：脏区整体在其右侧 ⇒ 行号/带底色/右
     *     分界线均不可见；相交时整列重画（逐行文本由 painter 裁剪收口，
     *     不做行级反算是为了避免行号文本下溢/表头 headerData 的额外
     *     几何口径；该列通常只占十几像素，重画成本可忽略）。
     * 另加一道 z 序保险：数据格绘制在本函数后段（行头/角按钮之后）以
     * 「后绘制覆盖」模拟 Qt 里垂直表头/角按钮更高的子控件层级。委托
     * 绘制会把画布裁剪替换为自身格矩形（XItemDelegate 的 clipPainting
     * 缺省 true，ReplaceClip 不吃本函数的脏区裁剪），因此当数据格可能
     * 伸进行头列（横向滚动 offX>0）或角按钮区（offX>0 且 offY>0）时，
     * 对应的行头列/角按钮**整幅重画**：临时把裁剪 Replace 成该元素矩形
     * （否则本函数的脏区裁剪会把这次补救绘制整段裁掉），画完 restore
     * 回脏区裁剪。重画内容是当前状态 ⇒ 与全量帧结果一致，只是绕过脏区
     * 范围；无对应滚动时数据格起点不小于行头宽（纵向滚动也不越过表头
     * 带），跳过条件安全。 */
    /* [table-header 子控件化 2026-11-28] 角按钮已是真实子控件：paintTree
     * 先父后子，子件画在本函数之后 ⇒ 天然覆盖数据格，旧的「角按钮自绘
     * + 越界补救重画」z 序舞蹈整体删除（Qt 同构：cornerWidget 是独立
     * 子件、层级高于 viewport 内容）。 */
    if (offX > 0 && vHeaderW > 0) {
        XRect band;
        XRect_init(&band, 0, XTV_HEADER_H, vHeaderW,
                   r.height - XTV_HEADER_H);
        if (band.height > 0) {
            bool saved = XPainter_save(&painter);
            if (saved)
                XPainter_setClipRect(&painter, &band,
                                     XPainterClipOperation_ReplaceClip);
            xtv_paintRowHeader(tv, &painter, offY);
            if (saved) XPainter_restore(&painter);
        }
    } else if (dirty.x < vHeaderW) {
        xtv_paintRowHeader(tv, &painter, offY);
    }
    /* [B20 2026-11-20] 拖放指示线与 Qt paintEvent 尾段 paintDropIndicator
     * 同构（qabstractitemview_p.h:164-177）：门禁（showDropIndicator +
     * DraggingState + 非空矩形）与形状（H==0 的 1px 横线 / 矩形 1px 框）
     * 统一由基类助手承接，三视图不再各写一份。 */
    XAbstractItemView_drawDropIndicator(view, &painter);
    if (viewFontReady) XClassDeinit((XClass*)&viewFont);
    XPainter_end(&painter);
    XPainter_deinit(&painter);
}

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#endif /* XGUI_ON */
