/**
 * @file       XTreeView.c
 * @brief      XTreeView 树视图实现（扁平 model 第一列文本渲染；
 *             分支带按 setTreePosition 树列定位，expandToDepth 按行层级判定；
 *             wordWrap 真换行 + 逐行行高自适应；allColumnsShowFocus 真画
 *             跨全列焦点框）。
 * @details    [B18 2026-11-20] 两项「仅状态」属性真消费：
 *             ① `setWordWrap`：绘制走 `XItemDelegate_drawText` 的 WrapText
 *                分支（XTextLayout 按列宽断行），行高经 `xtv_rowHeightAt`
 *                按内容逐行自适应（逐行缓存 + 生成号失效，模型/列宽/字体/
 *                委托/缩进/树列任一变化即置脏）。[L5342 2026-12-01] 起
 *                条目文本（换行/单行）一律经生效委托
 *                `XItemDelegate_paint_base` 绘制（对标 Qt drawRow 逐格
 *                `itemDelegateForIndex->paint`，qtreeview.cpp:1852；
 *                缺省委托同样消费，视图不再自绘文本），换行分支由缺省
 *                Paint 内部调 `XItemDelegate_drawText` 的 WrapText 路径。
 *                **与 Qt 6.8 的登记差异**：
 *                Qt `QTreeView::wordWrap` 只换行不增高行——qtreeview.cpp:
 *                912-923 文档明写 "the cell will not be expanded to fit all
 *                text"；`QTreeView::indexRowSizeHint`（:3022 起，换行 TODO
 *                注释在 :3057-3060）把
 *                option.rect 宽置 -1，并留注释「若要做换行需逐列设置列宽」；
 *                本机 Qt 6.8.0 offscreen 探针：列宽 80 的长文本行 wrap on/off
 *                的 rowHeight 与 visualRect 高均为 18。本框架按任务书口径
 *                补齐该 TODO（与 XTableView 的 heightHintForIndex 口径同源），
 *                属**超集**；uniformRowHeights=true 时回落统一行高（对标
 *                qtreeview.cpp:3586-3587 的 uniformRowHeights 分支）。
 *             ② `setAllColumnsShowFocus`：paintEvent 在当前行画跨视口宽的
 *                1px 焦点框（XStylePE_FrameFocusRect），对齐 qtreeview.cpp:
 *                1713-1726/1855-1876 drawRow 的 currentRowHasFocus 分支
 *                （current 属于绘制列，或落在 [left,right) 之外——含隐藏
 *                首/末列；隐藏中间列不画）；false 路径画 current **单格**
 *                焦点框（Qt 委托 CE_ItemViewItem 的 SE_ItemViewItemFocusRect）。
 *                探针（3 列×100、视口 298）：false current=(0,1) → x=100..199，
 *                true → x=0..297；true 隐藏 col0/col2 的 current 仍整行、
 *                隐藏中间 col1 的 current 无框。
 * @details    [B23 2026-11-20] autoExpandDelay 真消费（此前仅状态存取）：
 *             DragMove 启表 + 到期按 DraggingState/视口内判定展开——Qt 的
 *             autoExpandDelay 是**拖放**悬停展开（qtreeview.cpp:306-315
 *             属性文档、:1292-1299 dragMoveEvent 启表、:1276-1284 timerEvent
 *             到期展开+停表），不是指针悬停（HoverEnter/Leave/Move 只更新
 *             hoverBranch 供绘制，:1305-1326；offscreen 探针证明悬停不展开）。
 *             实现与登记差异见 setAutoExpandDelay @note 与本文件
 *             「拖放悬停自动展开」段注释。
 * @author     XinYueC 团队
 ******************************************************************************/
#if XGUI_ON

#include <stddef.h>          /* offsetof（结构体尾部布局断言）。 */

#include "XTreeView.h"

#include "XAlgorithm.h"
#include "XStringUtils.h"
#include "XDateTime.h"       /* [B25 2026-11-27] 展开/收起动画按墙钟推进进度。 */
#include "XMemory.h"
#include "XEvent.h"
#include "XWindowEvent.h"    /* [局部刷新 2026-11-22] XPaintEvent_rect（PAINT 区域裁剪）。 */
#include "XCursor.h"         /* [L4825 2026-12-01] 到期实查光标位（tryPos）。 */
#include "XPainter.h"
#include "XVarList.h"
#include "XWidget_Protected.h"
#include "XItemDelegate.h"   /* [B18] wordWrap：XItemDelegate_textHeight /
                                XItemDelegate_drawText / sizeHint_base。 */
#include "XStyleOption.h"    /* [B18] XStyleOptionViewItem / PE_FrameFocusRect。 */
#if XSTYLE_ON
#include "XStyle.h"          /* [B18] XStyle_drawPrimitive_base（焦点框原语）。 */
#endif

#if XWIDGET_ON && XTABLEWIDGET_ON

#define XTREEVIEW_DEFAULT_ROW_H 24
#define XTREEVIEW_HEADER_H 20
#define XTREEVIEW_DEFAULT_INDENTATION 20

/** @brief 按内容测算时最多咨询多少可见列/行（对标 Qt
 *         QHeaderView::resizeContentsPrecision 缺省 1000；与
 *         XTableView.c 的 XTV_RESIZE_CONTENTS_PRECISION 同值）。
 *         用途：wordWrap 逐行测高的委托咨询上限（xtv_measureTreeRowContentHeight），
 *         与 [Qt 对齐 2026-11-22] resizeColumnToContents 的委托 SizeHint
 *         逐行咨询上限（同 XTableView 的 §B5 先例）。 */
#define XTREEVIEW_RESIZE_CONTENTS_PRECISION 1000
/** @brief 换行测高时的上下呼吸位（单侧；对齐 XTableView 的
 *         XTV_CONTENT_VMARGIN，仅在文本真的换成多行时追加 2×本值）。 */
#define XTREEVIEW_WRAP_VMARGIN 2
/** @brief 勾选框/装饰占位（对齐 XTableView 的 XTV_ROLE_* 口径）。 */
#define XTREEVIEW_ROLE_CHECK_BOX 12
#define XTREEVIEW_ROLE_CONTENT_GAP 4

/* [B18 2026-11-20] 结构体布局锁：wordWrap 测高缓存四个字段必须**追加**
 * 在既有字段之后（AGENTS.md 结构体初值铁律：中段插字段会让位置初始化
 * 器/既有偏移整体串位）。C99/MSVC 通用式（MSVC 默认 C 模式不认
 * _Static_assert）：条件不成立时负数组长度报 C2118/C2148。 */
typedef char xtv_assert_autoHeightsTail[
    (offsetof(XTreeView, m_autoHeights) > offsetof(XTreeView, m_rowHeight)) ? 1 : -1];
/* [B23 2026-11-20] 同款布局锁：展开定时器 id 必须仍追加在尾部字段之后。 */
typedef char xtv_assert_autoExpandTail[
    (offsetof(XTreeView, m_autoExpandTimerId) > offsetof(XTreeView, m_autoHeightEpoch)) ? 1 : -1];
/* [B25 2026-11-27] 同款布局锁：展开/收起动画字段必须仍**追加**在尾部
 * （offsetof 严格递增，防止将来把新字段插到中段导致既有初值串位）。 */
typedef char xtv_assert_animTail[
    (offsetof(XTreeView, m_animTimerId) > offsetof(XTreeView, m_autoExpandTimerId)) ? 1 : -1];
/* [第八波 TREE 2026-12-11] 首列跨行状态表必须仍**追加**在动画字段之后
 * （结构体只许尾部追加；中段插字段会让位置初始化器/既有偏移整体串位）。 */
typedef char xtv_assert_spanTail[
    (offsetof(XTreeView, m_firstColumnSpanned) >
     offsetof(XTreeView, m_animTimerId)) ? 1 : -1];
/* [VIEWITEMS 2026-12-14] viewItems 字段必须仍**追加**在首列跨行表之后
 * （同款尾部追加纪律；见 XTreeView.h 尾部 m_viewItems 注）。 */
typedef char xtv_assert_viewItemsTail[
    (offsetof(XTreeView, m_viewItems) >
     offsetof(XTreeView, m_firstColumnSpanned)) ? 1 : -1];
typedef char xtv_assert_childExpTail[
    (offsetof(XTreeView, m_childExpanded) >
     offsetof(XTreeView, m_viewItemCapacity)) ? 1 : -1];

/* [B25 2026-11-27] 展开/收起动画（见 XTreeView_setAnimated @note）。 */
#define XTREEVIEW_ANIM_DURATION_MS 250
/**< 动画缺省时长（毫秒）。对齐 Qt：`QTreeViewPrivate::animatedOperation` 是
 *   QVariantAnimation 且未设时长 ⇒ 缺省 250（qvariantanimation.cpp:152
 *   `QVariantAnimationPrivate::QVariantAnimationPrivate() : duration(250)`）。 */
#define XTREEVIEW_ANIM_FRAME_MS 16
/**< 帧间隔（毫秒）。Qt 由 QAnimationDriver 约 16ms 推进；本库用重复定时器，
 *   且进度按墙钟惰性重算（定时器不触发也不影响正确性）。 */
#define XTREEVIEW_ANIM_STROKE_HALF 3
/**< 指示器竖笔画半长（像素；= paintEvent 的 cy±3，两处同源）。 */

static void VXTreeView_deinit(XTreeView* self);
/* 〔2026-11-21〕reset 虚槽覆写（定义在后段，虚表注册处在前）。 */
static void VXTreeView_reset(XTreeView* self);
/* [第八波 TREE 2026-12-11] dataChanged 虚槽覆写（对标 QTreeView::
 * dataChanged public slot override）：先置脏逐行测高，再回落基类；
 * 定义在后段，虚表注册处在前。 */
static void VXTreeView_dataChanged(XAbstractItemView* self, int topRow,
                                   int topCol, int bottomRow, int bottomCol,
                                   int roles);
static void VXTreeView_paintEvent(XWidget* self, XEvent* event);
static void VXTreeView_scrollContentsBy(XAbstractScrollArea* area, int dx,
                                        int dy)
{
    (void)dx;
    (void)dy;
    if (area) XWidget_update((XWidget*)area);
}

static bool VXTreeView_indexAt(const XAbstractItemView* view, int x, int y,
                               int* outRow, int* outCol);
static bool VXTreeView_visualRect(const XAbstractItemView* view, int row,
                                  int col, XRect* out);
/* [B24 2026-11-20] moveCursor 覆写（QTreeView 口径末/首项停住）。 */
static bool VXTreeView_moveCursor(const XAbstractItemView* view, int action,
                                  int* outRow, int* outCol);
static void VXTreeView_setModel(XAbstractItemView* view,
                                XAbstractItemModel* model);
/* 〔2026-11-27 view-base〕setSelectionModel 虚槽覆写（对标 qtreeview.cpp:
 * 233-243：表头借用指针跟随；定义在后段，虚表注册处在前）。 */
static void VXTreeView_setSelectionModel(XAbstractItemView* view,
                                         XItemSelectionModel* selectionModel);
/** 〔2026-12-03 Qt 6.8 setModel 对齐〕选择模型 destroyed → 清表头借用指针
 *  （Qt 表头以 QPointer 存选择模型，qabstractitemview_p.h:333）。 */
static void xtv_selModelDestroyedSlot(XObject* receiver, XVarList* args);
static void VXTreeView_copy(XTreeView* self, const XTreeView* other);
static void VXTreeView_move(XTreeView* self, XTreeView* other);
/* [B23 2026-11-20] 拖放悬停自动展开（对标 Qt openTimer）：DragMove 启表、
 * 到期按 DraggingState+视口内判定展开。 */
static void xtvw_openTimerStart(XTreeView* self);
static void xtvw_openTimerStop(XTreeView* self);
/* [B25 2026-11-27] 展开/收起动画（对齐 QTreeViewPrivate::AnimatedOperation）。 */
static bool xtvw_rowHasChildren(const XTreeView* tv, int row);
static void xtv_animStopTimer(XTreeView* self);
static void xtv_animCancel(XTreeView* self);
static bool xtv_animAdvance(XTreeView* self);
static void xtv_animStart(XTreeView* self, int row, bool forward);
static void VXTreeView_dragMoveEvent(XWidget* self, XEvent* event);
static void VXTreeView_timerEvent(XObject* self, XTimerEvent* event);
static void VXTreeView_keyPressEvent(XWidget* self, XEvent* event);
static void VXTreeView_mousePressEvent(XWidget* self, XEvent* event);
static void VXTreeView_mouseDoubleClickEvent(XWidget* self, XEvent* event);
static void xtv_headerSortIndicatorChangedSlot(XObject* receiver,
                                               XVarList* args);
/* [B18 2026-11-20] wordWrap 逐行测高（缓存 + 失效）与裸视图判定。 */
static int xtv_rowHeightAt(XTreeView* self, int row);
/* [L4876 2026-12-01] 精度==0 视口窗行界（定义在滚动偏移节之后，前向声明
 * 供 resizeColumnToContents 的采样循环取窗）。 */
static void xtv_resizeViewportRows(const XTreeView* self, int rows,
                                   int* outStart, int* outEnd);
static int xtvw_scrollOffsetY(const XTreeView* tv);
static void xtv_autoHeightsInvalidate(XTreeView* self);
static void xtv_modelHeightSourceSlot(XObject* receiver, XVarList* args);
static bool xtv_isBareTreeView(const XTreeView* self);
/* [Qt 对齐 2026-11-22] doItemsLayout 覆写（对标 QTreeView::doItemsLayout，
 * qtreeview.cpp:2160-2185）：实现落在滚动偏移节（xtvw_updateScrollRange
 * 之后），虚表注册处在前，故先声明。 */
static void VXTreeView_doItemsLayout(XAbstractItemView* view);

/* ==================== 内部辅助 ==================== */

/** @brief 发射 int 信号（载荷单值；参照 XComboBox/xcombo_emitInt）。 */
static void xtv_emitInt(XTreeView* self, size_t signal, int value)
{
    XVarList* arguments = XVarList_Create(XVar(int, value));
    if (!arguments) return;
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, arguments, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(arguments);
    }
}

/** @brief 发射三 int 信号（载荷逻辑号/旧值/新值，对标 columnResized）。 */
static void xtv_emitInt3(XTreeView* self, size_t signal, int a, int b, int c)
{
    XVarList* arguments = XVarList_Create(XVar(int, a), XVar(int, b),
                                          XVar(int, c));
    if (!arguments) return;
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, arguments, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(arguments);
    }
}

/** @brief 发射双 int 信号（载荷旧列数/新列数，对标 columnCountChanged）。 */
static void xtv_emitInt2(XTreeView* self, size_t signal, int a, int b)
{
    XVarList* arguments = XVarList_Create(XVar(int, a), XVar(int, b));
    if (!arguments) return;
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, arguments, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(arguments);
    }
}

/** @brief 查询模型行数（无模型返回 0）。
 *  @details 〔2026-11-28 view-root〕**根真消费**：返回**根下有效行数**
 *           （Qt QTreeViewPrivate::layout 以 `parent = d->root` 起排，
 *           qtreeview.cpp:2170；rowCount(d->root) 定行数）。根无效 = 模型
 *           顶层行数（既有口径零漂移）；根有效 = 根级节点子节点数
 *           （平铺模型根 = 叶 ⇒ 0 ⇒ 视图空，Qt 平面模型同款）。 */
static int xtv_modelRows(const XTreeView* self)
{
    if (!self) return 0;
    return XAbstractItemView_rootRowCount(&self->m_base);
}

/** @brief 查询模型列数（无模型返回 0）。
 *  @details 〔view-root〕根下有效列数（Qt columnCount(d->root)；表头段
 *           消费仍按模型全列——XHeaderView 无根承载，见 setRootIndex 注）。 */
static int xtv_modelCols(const XTreeView* self)
{
    if (!self) return 0;
    return XAbstractItemView_rootColumnCount(&self->m_base);
}

/** @brief 解析树列（对标 Qt 6.8.3 qtreeview.cpp:1350-1356
 *         QTreeViewPrivate::logicalIndexForTree）。
 *
 *         Qt 口径：treePosition < 0 ⇒ header->logicalIndex(0)，即**视觉**
 *         第 0 列的逻辑列号；本库列不可视重排（无 moveSection），视觉序
 *         恒等于逻辑序 ⇒ 负数一律解析为列 0。
 *
 * @param self 目标视图。
 * @return 树列逻辑号；列号越界（Qt 同：该逻辑列不存在时不画分支）或
 *         无模型返回 -1。
 */
static int xtv_treeColumn(const XTreeView* self)
{
    if (!self) return -1;
    if (self->m_treePosition < 0) return 0; /* 视觉第 0 列（列不可重排）。 */
    if (self->m_treePosition >= xtv_modelCols(self)) return -1;
    return self->m_treePosition;
}

/** @brief 可见行的层级深度（对标 Qt QTreeViewItem::level：
 *         qtreeview.cpp:3498 顶层 = 0、子级 = 父级 + 1）。
 *
 *         **模型边界**：本视图的可见行集是模型**根级行**
 *         （XAbstractItemModel_rowCountAt(根)==m_rows；§B2 树节点表只服务
 *         索引类 API，无逐节点数据存储，视图尚未做 Qt viewItems 式的
 *         扁平化）⇒ 每个可见行的层级恒为 0。expandToDepth 仍按
 *         `level <= depth` 逐行判定（见 XTreeView_expandToDepth），层级
 *         探针一旦接入扁平化只需改本函数。
 */
static int xtv_rowLevel(const XTreeView* self, int row)
{
    (void)self; (void)row;
    return 0;
}

/** @brief 行状态表（展开/行隐藏/首列跨行）与模型行数同步（新增行默认
 *         折叠、可见、不跨行）。
 * @param self 目标视图。
 * @param count 目标长度（<0 视为 0）。
 * @note 同步入口：expand 族/行隐藏族/跨列合并族按行访问前、绘制前；
 *       copy/move/deinit 全路径另行接管数组生命周期（参照 XHeaderView
 *       m_hidden 模式）。三张表共用同一行数入口，长度恒同步；任一张
 *       扩容失败时三张整体回退为未分配（同 xtv_syncColumnStates 的失败
 *       收敛口径）。[第八波 TREE] 新增 m_firstColumnSpanned，按同一
 *       入口扩容/回退（结构体尾部追加）。
 */
static void xtv_syncRowStates(XTreeView* self, int count)
{
    int old;
    bool* newExpanded;
    bool* newRowHidden;
    bool* newSpanned;
    if (!self) return;
    if (count < 0) count = 0;
    old = self->m_rowStateCount;
    if (count == old) return;
    if (count <= 0) {
        if (self->m_expanded) {
            XFree_System(self->m_expanded);
            self->m_expanded = NULL;
        }
        if (self->m_rowHidden) {
            XFree_System(self->m_rowHidden);
            self->m_rowHidden = NULL;
        }
        if (self->m_firstColumnSpanned) {
            XFree_System(self->m_firstColumnSpanned);
            self->m_firstColumnSpanned = NULL;
        }
        self->m_rowStateCount = 0;
        self->m_rowHiddenCount = 0;
        return;
    }
    /* 先扩容并即刻回写字段（realloc 失败时原块仍有效，字段不丢唯一
       引用），再按成功与否整体收口——失败路径释放在字段中的块后整体
       回退为未分配，杜绝孤儿块；就地扩容时新旧指针同址，也只释放一次。 */
    newExpanded = (bool*)XRealloc_System(
        self->m_expanded, sizeof(bool) * (size_t)count);
    if (newExpanded) self->m_expanded = newExpanded;
    newRowHidden = (bool*)XRealloc_System(
        self->m_rowHidden, sizeof(bool) * (size_t)count);
    if (newRowHidden) self->m_rowHidden = newRowHidden;
    newSpanned = (bool*)XRealloc_System(
        self->m_firstColumnSpanned, sizeof(bool) * (size_t)count);
    if (newSpanned) self->m_firstColumnSpanned = newSpanned;
    if (newExpanded && newRowHidden && newSpanned) {
        if (count > old) {
            XMemset(self->m_expanded + old, 0,
                    sizeof(bool) * (size_t)(count - old));
            XMemset(self->m_rowHidden + old, 0,
                    sizeof(bool) * (size_t)(count - old));
            XMemset(self->m_firstColumnSpanned + old, 0,
                    sizeof(bool) * (size_t)(count - old));
        }
        self->m_rowStateCount = count;
        self->m_rowHiddenCount = count;
    } else {
        if (self->m_expanded) XFree_System(self->m_expanded);
        if (self->m_rowHidden) XFree_System(self->m_rowHidden);
        if (self->m_firstColumnSpanned) XFree_System(self->m_firstColumnSpanned);
        self->m_expanded = NULL;
        self->m_rowHidden = NULL;
        self->m_firstColumnSpanned = NULL;
        self->m_rowStateCount = 0;
        self->m_rowHiddenCount = 0;
    }
}

/** @brief [VIEWITEMS 波2] 可见行表（行隐藏/首列跨行）与 viewItems 长度
 *         同步（Qt rowHidden/firstColumnSpanned 均按 viewItem 承载）。
 *  @param self 目标视图。 @param count 可见行数（viewItemCount）。
 *  @note 与 xtv_syncRowStates 分表的理由：展开态（m_expanded）保持
 *        **根级行键**（既有 API/存档/复制链零漂移），行隐藏/跨行表改按
 *        **可见行键**（子行渲染后二者必须覆盖全部 viewItems）。 */
static void xtv_syncVisibleTables(XTreeView* self, int count)
{
    int old;
    bool* newRowHidden;
    bool* newSpanned;
    if (!self) return;
    if (count < 0) count = 0;
    old = self->m_rowHiddenCount;
    if (count == old) return;
    if (count <= 0) {
        if (self->m_rowHidden) {
            XFree_System(self->m_rowHidden);
            self->m_rowHidden = NULL;
        }
        if (self->m_firstColumnSpanned) {
            XFree_System(self->m_firstColumnSpanned);
            self->m_firstColumnSpanned = NULL;
        }
        self->m_rowHiddenCount = 0;
        return;
    }
    newRowHidden = (bool*)XRealloc_System(
        self->m_rowHidden, sizeof(bool) * (size_t)count);
    if (newRowHidden) self->m_rowHidden = newRowHidden;
    newSpanned = (bool*)XRealloc_System(
        self->m_firstColumnSpanned, sizeof(bool) * (size_t)count);
    if (newSpanned) self->m_firstColumnSpanned = newSpanned;
    if (newRowHidden && newSpanned) {
        if (count > old) {
            XMemset(self->m_rowHidden + old, 0,
                    sizeof(bool) * (size_t)(count - old));
            XMemset(self->m_firstColumnSpanned + old, 0,
                    sizeof(bool) * (size_t)(count - old));
        }
        self->m_rowHiddenCount = count;
    } else {
        if (self->m_rowHidden) XFree_System(self->m_rowHidden);
        if (self->m_firstColumnSpanned) XFree_System(self->m_firstColumnSpanned);
        self->m_rowHidden = NULL;
        self->m_firstColumnSpanned = NULL;
        self->m_rowHiddenCount = 0;
    }
}

/** @brief 列状态表（隐藏/列宽）与目标列数同步。
 * @param self 目标视图。
 * @param count 目标长度（取模型列数与按列访问需求的最大值）。
 */
static void xtv_syncColumnStates(XTreeView* self, int count)
{
    int old;
    bool* newHidden;
    int* newWidths;
    if (!self) return;
    if (count < 0) count = 0;
    old = self->m_columnStateCount;
    if (count == old) return;
    if (count <= 0) {
        if (self->m_columnHidden) {
            XFree_System(self->m_columnHidden);
            self->m_columnHidden = NULL;
        }
        if (self->m_columnWidths) {
            XFree_System(self->m_columnWidths);
            self->m_columnWidths = NULL;
        }
        self->m_columnStateCount = 0;
        return;
    }
    /* 同 xtv_syncRowStates：先扩容回写、失败整体回退，防孤儿块。 */
    newHidden = (bool*)XRealloc_System(
        self->m_columnHidden, sizeof(bool) * (size_t)count);
    if (newHidden) self->m_columnHidden = newHidden;
    newWidths = (int*)XRealloc_System(
        self->m_columnWidths, sizeof(int) * (size_t)count);
    if (newWidths) self->m_columnWidths = newWidths;
    if (newHidden && newWidths) {
        if (count > old) {
            XMemset(self->m_columnHidden + old, 0,
                    sizeof(bool) * (size_t)(count - old));
            XMemset(self->m_columnWidths + old, 0,
                    sizeof(int) * (size_t)(count - old));
        }
        self->m_columnStateCount = count;
        /* 对标 Qt QTreeView::columnCountChanged 槽（qtreeview.h 受
         * 保护槽，qheaderview sectionCountChanged 驱动；本实现以列
         * 状态表长度变化为触发口径——按列访问超出模型列数的扩表同
         * 样构成列数变化）。 */
        xtv_emitInt2(self,
                     (size_t)XTreeView_columnCountChanged_signal(self, old,
                                                                 count),
                     old, count);
    } else {
        if (self->m_columnHidden) XFree_System(self->m_columnHidden);
        if (self->m_columnWidths) XFree_System(self->m_columnWidths);
        self->m_columnHidden = NULL;
        self->m_columnWidths = NULL;
        self->m_columnStateCount = 0;
    }
}

/** @brief 行展开状态表与模型行数同步入口（行数=模型行数）。
 *  [VIEWITEMS 波2 2026-12-14] ① m_expanded 按根级行同步（键不变）；
 *  ② 重建 viewItems（展开节点铺子行）；③ 行隐藏/跨行表按可见行数
 *  同步（子行渲染后须覆盖全部 viewItems）。 */
static void xtv_refreshViewItems(XTreeView* self);
static void xtv_ensureViewItems(XTreeView* self);
static void xtv_refreshRowStates(XTreeView* self)
{
    xtv_syncRowStates(self, xtv_modelRows(self));
    xtv_refreshViewItems(self);
}

/* ==================== [VIEWITEMS 2026-12-14 大型子系统专项·波1] ====================
 * viewItems 扁平化骨架：只建**根级表**（子行插入在波2 解锁）。
 * 波1 不变量：全部节点按缺省折叠处理 ⇒ viewItems ≡ 根级行（顺序、
 * 行号与既有扁平口径逐项等价）⇒ 既有门禁零扰动。
 * 对齐 Qt QTreeViewPrivate::viewItems（qtreeview.cpp 的全局可见行列表）：
 * 布局/展开/模型变化时重建；本波重建点 = 行状态同步 + 展开/收起入口。 */

/** @brief 清空 viewItems 表（不触发布局；生命周期/重建前公用）。 */
static void xtv_viewItemsClear(XTreeView* self)
{
    if (!self) return;
    if (self->m_viewItems) XFree_System(self->m_viewItems);
    self->m_viewItems = NULL;
    self->m_viewItemCount = 0;
    self->m_viewItemCapacity = 0;
}

/** @brief 子行递归铺树前置声明（xtv_viewItemsClear 段无依赖，仅序）。 */
static void xtv_viewItemsPushChildren(XTreeView* self,
                                      const XModelIndex* parentIdx,
                                      int rootRow, int level, int parentItem,
                                      int childCount);

/* ---- [VIEWITEMS 波2] 子节点展开态（internalId 键）助手 ---- */

/** @brief 读子节点展开态（无记录=折叠）。 */
static bool xtv_childExpandedGet(const XTreeView* self, int internalId)
{
    int i;
    if (!self || internalId < 0) return false;
    for (i = 0; i < self->m_childExpandedCount; ++i) {
        if (self->m_childExpanded[i].internalId == internalId)
            return self->m_childExpanded[i].expanded;
    }
    return false;
}

/** @brief 写子节点展开态（有记录改写、无记录追加；失败按折叠处理）。 */
static void xtv_childExpandedSet(XTreeView* self, int internalId, bool expanded)
{
    int i;
    if (!self || internalId < 0) return;
    for (i = 0; i < self->m_childExpandedCount; ++i) {
        if (self->m_childExpanded[i].internalId == internalId) {
            self->m_childExpanded[i].expanded = expanded;
            return;
        }
    }
    if (self->m_childExpandedCount >= self->m_childExpandedCapacity) {
        int newCap = self->m_childExpandedCapacity
                         ? self->m_childExpandedCapacity * 2 : 16;
        struct XTreeViewChildExpanded* grown =
            (struct XTreeViewChildExpanded*)XRealloc_System(
                self->m_childExpanded,
                (size_t)newCap * sizeof(struct XTreeViewChildExpanded));
        if (!grown) return;
        self->m_childExpanded = grown;
        self->m_childExpandedCapacity = newCap;
    }
    self->m_childExpanded[self->m_childExpandedCount].internalId = internalId;
    self->m_childExpanded[self->m_childExpandedCount].expanded = expanded;
    ++self->m_childExpandedCount;
}

static void xtv_ensureViewItems(XTreeView* self);

/** @brief 可见行数（波2 起 = viewItems 长度；全折叠/平铺模型 = 根级行数
 *         —— 与既有 xtv_modelRows 口径逐项等价）。
 *  @note  消费前惰性保证新鲜（脏标记/未建即重建；旧 xtv_modelRows 无状态
 *         现算，镜像表必须有等价的"消费时新鲜"语义）。 */
static int xtv_visibleRows(XTreeView* self)
{
    xtv_ensureViewItems(self);
    return (self && self->m_viewItems) ? self->m_viewItemCount
                                       : 0;
}

/** @brief 取可见行 viewItem（越界 NULL；借用，禁释放）。 */
static const XTreeViewViewItem* xtv_viewItemAt(const XTreeView* self, int row)
{
    if (!self || row < 0 || row >= self->m_viewItemCount) return NULL;
    return &self->m_viewItems[row];
}

/** @brief 可见行 (row, column) 的模型索引（viewItems 直取；波2 数据通路）。
 *  @details 列 0 直取 viewItems[i].idx（重建时已按 indexForRow/子行
 *           childIndexAt 落好）；列 ≠0：根级行走 indexForRow（legacy
 *           同路径），子行按「父 idx + 父内 position 换列」走
 *           childIndexAt。平铺模型下与 indexForRow(row,col) 逐项等价
 *           （波1 锁）。 */
static XModelIndex xtv_visibleIndexAt(const XTreeView* self, int row,
                                      int column)
{
    const XTreeViewViewItem* it = xtv_viewItemAt(self, row);
    XAbstractItemModel* model;
    const XTreeViewViewItem* p;
    if (!self || !it) return XModelIndex_invalid();
    if (column == 0) return it->idx;
    model = self->m_base.m_model;
    if (!model) return XModelIndex_invalid();
    if (it->level == 0)
        return XAbstractItemView_indexForRow(&self->m_base, it->rootRow,
                                             column);
    p = xtv_viewItemAt(self, it->parentItem);
    if (!p) return XModelIndex_invalid();
    return XAbstractItemModel_childIndexAt(model, &p->idx, it->position,
                                           column);
}

/** @brief 可见行角色文本（波2）。
 *  @details level==0 ⇒ **原样转发旧 itemText**（visible 行 = 根行；A/B
 *           实证旧通路含视图侧承载语义，自建 dataRoleIndex 通路会读到
 *           野内存 ⇒ 逐字节等价以旧通路为准）；level>0 子行（视图本地
 *           角色表无条目）走 childIndexAt 模型通路。 */
static const char* xtv_visibleItemText(const XTreeView* self, int row,
                                       int column, int role)
{
    const XTreeViewViewItem* it = xtv_viewItemAt(self, row);
    if (!self || !it)
        return XAbstractItemView_itemText((const XAbstractItemView*)self,
                                          row, column, role);
    if (it->level == 0)
        return XAbstractItemView_itemText((const XAbstractItemView*)self,
                                          it->rootRow, column, role);
    {
        XAbstractItemModel* model = self->m_base.m_model;
        const XTreeViewViewItem* p = xtv_viewItemAt(self, it->parentItem);
        XModelIndex idx;
        if (!model || !p) return NULL;
        idx = XAbstractItemModel_childIndexAt(model, &p->idx, it->position,
                                              column);
        if (!XModelIndex_isValid(&idx)) return NULL;
        return XAbstractItemModel_dataRoleIndex(model, &idx, role);
    }
}


/** @brief 追加一个 viewItem（容量倍增扩容；失败静默截断——波1 表仅
 *         作镜像，截断不影响既有扁平行为）。 */
static bool xtv_viewItemsPush(XTreeView* self, const XModelIndex* idx,
                              int rootRow, int level, int parentItem,
                              int position, bool expanded, bool hasChildren)
{
    if (!self) return false;
    if (self->m_viewItemCount >= self->m_viewItemCapacity) {
        int newCap = self->m_viewItemCapacity ? self->m_viewItemCapacity * 2
                                              : 64;
        XTreeViewViewItem* grown = (XTreeViewViewItem*)XRealloc_System(
            self->m_viewItems, (size_t)newCap * sizeof(XTreeViewViewItem));
        if (!grown) return false;
        self->m_viewItems = grown;
        self->m_viewItemCapacity = newCap;
    }
    {
        XTreeViewViewItem* item = &self->m_viewItems[self->m_viewItemCount];
        item->idx = *idx;
        item->rootRow = rootRow;
        item->level = level;
        item->parentItem = parentItem;
        item->position = position;
        item->expanded = expanded;
        item->hasChildren = hasChildren;
    }
    ++self->m_viewItemCount;
    return true;
}

/** @brief 递归铺一个已展开节点的子行（波2）。
 *  @param self 目标视图。 @param parentIdx 父节点索引（列 0）。
 *  @param rootRow 根级祖先的根行号。 @param level 本层级别（父 level+1）。
 *  @param parentItem 父 viewItems 下标。 @param childCount 子节点数。
 *  @note 子索引 = childIndexAt(parentIdx, position, 0)（父内位置口径，
 *        同 indexForRow 的非连续行号订正）；子展开态查
 *        xtv_childExpandedGet(internalId)。 */
static void xtv_viewItemsPushChildren(XTreeView* self,
                                      const XModelIndex* parentIdx,
                                      int rootRow, int level, int parentItem,
                                      int childCount)
{
    XAbstractItemModel* model;
    int pos;
    if (!self || !parentIdx || !XModelIndex_isValid(parentIdx)) return;
    model = self->m_base.m_model;
    if (!model) return;
    for (pos = 0; pos < childCount; ++pos) {
        XModelIndex idx =
            XAbstractItemModel_childIndexAt(model, parentIdx, pos, 0);
        bool hasChildren;
        bool expanded;
        int internalId;
        if (!XModelIndex_isValid(&idx)) continue;
        internalId = XModelIndex_internalId(&idx);
        hasChildren = (XAbstractItemModel_rowCountAt(model, &idx) > 0);
        expanded = hasChildren && xtv_childExpandedGet(self, internalId);
        if (!xtv_viewItemsPush(self, &idx, rootRow, level, parentItem, pos,
                               expanded, hasChildren))
            return;                         /* 扩容失败：停止铺子树。 */
        if (expanded && hasChildren)
            xtv_viewItemsPushChildren(self, &idx, rootRow, level + 1,
                                      self->m_viewItemCount - 1, childCount
                                          ? XAbstractItemModel_rowCountAt(
                                                model, &idx)
                                          : 0);
    }
}

/** @brief 重建 viewItems 表（波2：展开节点递归铺子行）。
 *
 *  [兼容不变量] 全折叠/平铺模型 ⇒ 表内容 = 根级行，与既有扁平口径
 *  逐项等价（波1 锁）；仅当「树节点有子 + 被展开」才插子行——既有
 *  平铺用例零扰动，树形行为由新锁（XTreeViewDepthAlignTest）锁定。
 *
 *  @param self 目标视图。
 *  @note 重建点：行状态同步（模型行数/内容变化）、expand/collapse/
 *        setExpanded/expandAll/collapseAll/expandToDepth（展开态变化）。
 */
static void xtv_rebuildViewItems(XTreeView* self)
{
    XAbstractItemModel* model;
    int roots;
    int r;

    if (!self) return;
    xtv_viewItemsClear(self);
    model = self->m_base.m_model;
    if (!model) return;
    roots = xtv_modelRows(self);
    for (r = 0; r < roots; ++r) {
        XModelIndex idx = XAbstractItemView_indexForRow(&self->m_base, r, 0);
        bool expanded = false;
        bool hasChildren = false;
        if (!XModelIndex_isValid(&idx)) {
            /* 无树模型的平铺合成索引：按既有扁平口径照铺（idx 为合成值）。 */
            idx = XModelIndex_make(r, 0, 0, model);
            expanded = (self->m_expanded && r < self->m_rowStateCount)
                           ? self->m_expanded[r] : false;
            xtv_viewItemsPush(self, &idx, r, 0, -1, -1, expanded, false);
            continue;
        }
        hasChildren = (XAbstractItemModel_rowCountAt(model, &idx) > 0);
        expanded = (self->m_expanded && r < self->m_rowStateCount)
                       ? self->m_expanded[r] : false;
        xtv_viewItemsPush(self, &idx, r, 0, -1, -1, expanded, hasChildren);
        /* [波2 子行渲染开关] 缺省 false = 既有扁平渲染（全折叠视角），
         * 既有树形用例的行几何/指示器断言零扰动；树形用例迁移（depth/
         * animated 等锁改口径）完成后由专项翻缺省——届时本闸即开。 */
        if (self->m_renderChildren && expanded && hasChildren) {
            /* 波2：展开节点铺子树（子展开态按 internalId 记账递归）。 */
            xtv_viewItemsPushChildren(self, &idx, r, 1,
                                      self->m_viewItemCount - 1,
                                      XAbstractItemModel_rowCountAt(model,
                                                                    &idx));
        }
    }
}

/** @brief viewItems 表重建 + 可见行表同步入口（展开态/模型变化）。 */
static void xtv_refreshViewItems(XTreeView* self)
{
    xtv_rebuildViewItems(self);
    xtv_syncVisibleTables(self, self->m_viewItemCount);
    self->m_viewItemsDirty = false;
}

/** @brief 消费前惰性保证 viewItems 新鲜（脏/未建即重建；幂等）。
 *  @param self 目标视图（const 站点经去 const 调用——重建属派生缓存
 *         维护，不改可观察状态）。 */
static void xtv_ensureViewItems(XTreeView* self)
{
    if (!self) return;
    if (!self->m_viewItemsDirty && self->m_viewItems) return;
    xtv_refreshViewItems(self);
}

/** @brief 列状态表与模型列数同步入口（列数=模型列数）。 */
/* [死码清理] xtv_refreshColumnStates 已删除：全仓无调用点（见审计清单）。
 */

/** @brief 计算表头占用的视口顶部偏移（隐藏表头为 0）。
 * @param self 目标视图。
 * @return 表头高度（像素）。
 */
static int xtv_headerOffset(const XTreeView* self)
{ return (self && !self->m_headerHidden) ? XTREEVIEW_HEADER_H : 0; }

/** @brief 计算统一行高（未设置或非法值回落默认行高）。
 * @param self 目标视图。
 * @return 行高（像素）。
 */
static int xtv_effectiveRowHeight(const XTreeView* self)
{
    return (self && self->m_rowHeight > 0) ? self->m_rowHeight
                                           : XTREEVIEW_DEFAULT_ROW_H;
}

/** @brief 计算未显式设宽可见列的自动铺满均摊份额。
 * @param self 目标视图。
 * @param cols 参与计算的列数（通常为模型列数）。
 * @return 均摊份额（像素；无自动列或无剩余空间为 0）。
 * @note 口径：份额=(视口宽度-显式列宽合计)/自动列数，向下取整；
 *       视口宽度取控件宽度（与绘制整宽铺满口径一致）。
 */
static int xtv_autoColumnShare(const XTreeView* self, int cols)
{
    int viewport;
    int fixedSum;
    int autoCount;
    int c;
    if (!self || cols <= 0) return 0;
    viewport = XWidget_width((const XWidget*)self);
    if (viewport <= 0) return 0;
    fixedSum = 0;
    autoCount = 0;
    for (c = 0; c < cols; ++c) {
        int w;
        if (XTreeView_isColumnHidden(self, c)) continue;
        w = (self->m_columnWidths && c < self->m_columnStateCount
             && self->m_columnWidths[c] > 0)
                ? self->m_columnWidths[c] : 0;
        if (w > 0) fixedSum += w;
        else ++autoCount;
    }
    if (autoCount <= 0) return 0;
    viewport -= fixedSum;
    return viewport > 0 ? viewport / autoCount : 0;
}

/** @brief 查询指定列生效列宽：显式列宽（>0）优先，否则取自动均摊份额。
 * @param self 目标视图。
 * @param column 列号。
 * @param autoShare 自动铺满均摊份额（由 xtv_autoColumnShare 计算）。
 * @return 生效列宽（像素）。
 */
static int xtv_columnEffectiveWidth(const XTreeView* self, int column,
                                    int autoShare)
{
    if (self->m_columnWidths && column < self->m_columnStateCount
        && self->m_columnWidths[column] > 0)
        return self->m_columnWidths[column];
    return autoShare > 0 ? autoShare : 0;
}

/* ==================== wordWrap 逐行测高（[B18 2026-11-20]） ====================
 * [Qt 依据与登记差异] Qt `QTreeView::indexRowSizeHint`（qtreeview.cpp:3022
 * 起；换行 TODO 注释 :3057-3060）逐可见列询问委托 sizeHint 取最大高，但把 `option.rect` 宽置
 * **-1**，并留注释「### If we want word wrapping in the items, we need to
 * go through all the columns and set the width of the column」——即 Qt 6.8
 * 本尊不会因 wordWrap 增高行（QTreeView::wordWrap 文档 :912-923 明写
 * "the cell will not be expanded to fit all text"；本机 Qt 6.8.0 探针：
 * 列宽 80 的长文本行 wrap on/off 的 rowHeight/visualRect 高均 18）。
 * 本框架按任务书口径补齐该 TODO：换行行高 = 各可见列按**列宽**经
 * `XItemDelegate_textHeight`（XTextLayout，WrapText 同源）算出的最大内容
 * 高（与 XTableView 的 heightHintForIndex 口径 `option.rect.宽=列宽` 同源，
 * qtableview.cpp:1092-1124），再与单行基线/勾选/装饰/委托 SizeHint 取最大
 * （互不叠加，与 xtv_measureRowContentHeight 的口径逐项一致）。
 * [缓存] 逐行缓存（m_autoHeights/m_autoStamps），生成号 = epoch（列宽/
 * 列隐藏/缩进/树列/wordWrap/数据/模型变化时自增）+ 视图宽 + 树列 + 字体
 * 签名（字号/家族/点大小/字重）+ 委托表签名 + 本行 role 签名；命中即返回，
 * 绘制每帧只测新行。分配失败退化为统一行高（绝不破坏几何）。 */

/** @brief 自动测高缓存的生成号（epoch + 几何/字体/委托签名；非 0）。
 *  @details 字体签名直读 XWidget::m_font 的标量/家族指针（不深拷贝，避免
 *           每次行高查询都复制字体串）。视图宽/缩进/树列进入签名：自动
 *           铺满的列宽依赖这三者，任一变化都会改变换行可用宽。
 *           委托签名覆盖 itemDelegate/默认委托/行级/列级委托表（视图的
 *           setItemDelegate* 无信号，只能靠签名发现变化；超过 64 项只按
 *           长度参与——与本框架既有用法一致，登记为已知边界）。 */
static uint32_t xtv_delegateSignature(const XTreeView* self)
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

static uint32_t xtv_autoHeightGen(const XTreeView* self)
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
    g = (g ^ (uint32_t)XWidget_width((const XWidget*)self)) * 16777619u;
    g = (g ^ (uint32_t)self->m_indentation) * 16777619u;
    g = (g ^ (uint32_t)(int)self->m_treePosition) * 16777619u;
    g ^= xtv_delegateSignature(self);
    return g ? g : 0x9E3779B9u;
}

/** @brief 置脏全部自动测高缓存（O(1)：只推进代数，行条目懒重算）。
 *  @details 调用点：列宽/列隐藏/缩进/树列/wordWrap/行高/模型换挂与数据
 *           变化——任何改变「可用宽」「文本内容」或「下限行高」的输入都
 *           必须经过这里，否则缓存会把旧高度继续当有效值。 */
static void xtv_autoHeightsInvalidate(XTreeView* self)
{
    if (!self) return;
    ++self->m_autoHeightEpoch;
}

/** @brief 自动测高缓存按行扩容（倍增；新增槽位高度 0、生成号 0=无效）。 */
static bool xtv_autoHeightsEnsure(XTreeView* self, int need)
{
    int cap;
    int oldCap;
    if (!self) return false;
    if (need < 0) need = 0;
    /* 行高/校验表用 int16_t 计数：超过 32767 行不建缓存，自动测高退化为
     * 统一行高（不溢出/不误截断）。 */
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

/** @brief 行内 role 签名（勾选/装饰/字体/对齐）。
 *  @details 视图级 role 存储（XAbstractItemView_setItemCheckState/
 *           setItemDecoration/setItemFont/...）没有 dataChanged 信号，只能
 *           靠签名发现变化，否则改 role 后行高缓存会继续返回旧高度。 */
static uint32_t xtv_rowRoleSignature(const XTreeView* self, int row)
{
    const XAbstractItemView* view = &self->m_base;
    XAbstractItemModel* model = view->m_model;
    /* 〔view-root〕role 签名扫根下有效列（Qt 视图只认 root 子索引）。 */
    int cols = model ? xtv_modelCols(self) : 0;
    int c;
    int processed = 0;
    uint32_t s = 2166136261u;
    for (c = 0; c < cols && processed < XTREEVIEW_RESIZE_CONTENTS_PRECISION;
         ++c) {
        if (XTreeView_isColumnHidden(self, c)) continue;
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

/** @brief 生效委托是否**覆写** SizeHint 虚槽（零委托调用的虚表指针比对）。
 *  @details 判定范式照 XListView.c 的 xlv_delegateOverridesSizeHint：缺省
 *           委托的 SizeHint 有"尺寸意见"（字体高），但它**不参与**视图
 *           行高测算——否则所有行高都会被抬到字体高、默认配置像素漂移。
 *           只有自定义委托显式覆写才作为测高源。
 *  @param delegate 待判委托（可空；空返回 false）。
 *  @return 覆写返回 true。
 */
static bool xtv_delegateOverridesSizeHint(const XItemDelegate* delegate)
{
    void* slot;
    void* defSlot;
    if (!delegate) return false;
    if (!XClassGetVtable((XClass*)delegate)) return false;
    slot = XVtableGetFunc(XClassGetVtable((XClass*)delegate),
                          EXItemDelegate_SizeHint, void*);
    defSlot = XVtableGetFunc(XItemDelegate_class_init(),
                             EXItemDelegate_SizeHint, void*);
    if (!slot || !defSlot) return false;
    return slot != defSlot;
}

/** @brief 测算一行的内容高（逐可见列取最大；不含统一行高下限）。
 *
 *        逐可见列对三件事取**最大**（互不叠加）：① 单行文本高（含
 *        勾选框/装饰的最小高）；② 按**该列列宽**经
 *        `XItemDelegate_textHeight`（XTextLayout，WrapText 模式）算出的
 *        多行文本总高 + 2×XTREEVIEW_WRAP_VMARGIN；③ 生效委托 SizeHint
 *        的高度（0=无意见）。隐藏列跳过、列数按 resizeContentsPrecision
 *        截断。文本左内缩与绘制同源：树列为 indentation+12（展开控件列），
 *        其余列为 4；文本可用宽再扣右内缩（[L4717 2026-12-01] 换行路径
 *        = PM_FocusFrameHMargin+1，与 XItemDelegate_drawText 换行分支
 *        同源）与勾选/装饰占位——测宽与绘制不同源会导致长文本多排一行
 *        溢出。
 *
 *        〔2026-11-26 uniformRowHeights 对齐〕**②只在本行按换行测高时计**
 *        （`wrapText=true`）：Qt 的 `indexRowSizeHint` 走委托 SizeHint
 *        （qtreeview.cpp:3022-3085；option.rect.setWidth(-1) 的「不做换行
 *        布局」口径）⇒ wordWrap 关闭时行高 = max(单行/勾选/装饰/委托
 *        SizeHint)，长文本不会把行高抬成多行。
 *
 * @param self 目标视图（非 NULL 且模型已挂）。
 * @param row  行号（调用方保证在模型范围内）。
 * @param wrapText true=计换行文本高（wordWrap 逐行测高）；false=只取
 *                 单行/勾选/装饰/委托 SizeHint 的最大（非 wrap 行高与
 *                 uniformRowHeights 首项测高）。
 * @return 内容高（像素；空文本行返回单行字高）。
 */
static int xtv_measureTreeRowContentHeight(XTreeView* self, int row,
                                          bool wrapText)
{
    XAbstractItemView* view = &self->m_base;
    XAbstractItemModel* model = view->m_model;
    XFont viewFont;
    int cols;
    int c;
    int processed = 0;
    int rowContent;
    int autoShare;
    int treeCol;
    int indent;
    /* 〔view-root〕测高界按根下有效维度。〔VIEWITEMS 波2〕行=可见行。 */
    if (!model || row < 0 || row >= xtv_visibleRows(self)) return 0;
    cols = xtv_modelCols(self);
    viewFont = XWidget_font((const XWidget*)self);
    autoShare = xtv_autoColumnShare(self, cols);
    treeCol = xtv_treeColumn(self);
    indent = (self->m_indentation > 0) ? (int)self->m_indentation : 0;
    rowContent = 0;
    for (c = 0; c < cols && processed < XTREEVIEW_RESIZE_CONTENTS_PRECISION;
         ++c) {
        const XFont* cellFont;
        const char* text;
        int cellW;
        int lineH;
        int single;
        int cellH;
        int checkState;
        const void* deco;
        int decoW;
        int inset;
        int availW;
        XItemDelegate* d;
        XStyleOptionViewItem opt;
        XSize sh;
        if (XTreeView_isColumnHidden(self, c)) continue;
        ++processed;
        /* [第八波 TREE] 首列跨行的条目按**视口全宽**测高/绘制（对标 Qt
         * spanning 行只画首格且该格跨全列，qtreeview.cpp:1476/:3895）：
         * 只有第 0 列且其行标记跨行时才改用控件全宽，其余列/行口径不变。 */
        cellW = (c == 0 && XTreeView_isFirstColumnSpanned(self, row))
                    ? XWidget_width((const XWidget*)self)
                    : xtv_columnEffectiveWidth(self, c, autoShare);
        /* 〔SP-03〕可见行 → 根下子索引后取角色文本。
         * 〔VIEWITEMS 波2〕取数走 viewItems 索引（子行=childIndexAt）。 */
        text = xtv_visibleItemText(self, row, c,
                                   XItemDataRole_DisplayRole);
        cellFont = XAbstractItemView_itemFont(view, row, c);
        checkState = XAbstractItemView_itemCheckState(view, row, c);
        deco = XAbstractItemView_itemDecoration(view, row, c);
        XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
        opt.m_base.m_rect = (XRect){ 0, 0, cellW,
                                     xtv_effectiveRowHeight(self) };
        opt.m_text = text;
        opt.m_font = cellFont ? cellFont : &viewFont;
        opt.m_displayAlignment =
            (uint32_t)XAbstractItemView_itemTextAlignment(view, row, c);
        opt.m_textElideMode =
            (uint8_t)XAbstractItemView_textElideMode(view);
        /* 换行特性位只在本行**按换行测高**时置（非 wrap 委托 SizeHint 与
         * Qt indexRowSizeHint 的 option.rect.width=-1 同口径：不请求换行）。 */
        if (wrapText)
            opt.m_features |= XStyleOptionViewItemFeature_WrapText;
        lineH = XPainter_textAscent(opt.m_font) + XPainter_textDescent(opt.m_font);
        /* 单行贡献：文本一行 + 勾选框/装饰的最小高度。与 XTableView.c 的
         * xtv_measureRowContentHeight 同口径：不能用 XPainter_textHeight
         * （含行距，缺省 23）判「是否换成多行」（布局单行 24）。 */
        single = lineH;
        if (checkState >= 0 && XTREEVIEW_ROLE_CHECK_BOX > single)
            single = XTREEVIEW_ROLE_CHECK_BOX;
        decoW = 0;
        if (deco) {
            int dh = XImage_height((const XImage*)deco);
            decoW = XImage_width((const XImage*)deco);
            if (dh > single) single = dh;
        }
        /* 文本区左内缩与 paintEvent 同源（树列 = indentation+12，其余 4），
         * 换行路径**两侧**各扣 PM_FocusFrameHMargin+1（Qt textMargin 算式，
         * qitemdelegate.cpp:619-620；X 度量缺省 dpiScaled(2)，
         * XCommonStyle.c:4520-4521 ⇒ 每侧 3px）。
         * [L5342 2026-12-01] 条目绘制收敛到 XItemDelegate_paint_base 后，
         * 换行起笔 = option.rect.x + wrapInset、可用宽 = rect.width −
         * 2×wrapInset（XItemDelegate_drawText 换行分支同源同参）⇒ 测宽
         * 改为两侧内缩，与 XTableView.c:588 的 cellW−2×(pm+1) 同款——
         * 绘制可用宽与测宽必须同源，否则长文本多排一行会溢出测好的行高。
         * 单行省略宽公式不受影响（缺省 Paint 单行分支右内缩 4，与改前
         * r.width−textX−4 逐位同源）。 */
        inset = (c == treeCol) ? (indent + 12) : 4;
        {
            XStyle* st = XStyle_defaultStyle();
            int pm = st ? XStyle_pixelMetric_base(
                             st, XStylePM_FocusFrameHMargin, NULL)
                        : 0;
            availW = cellW - inset - 2 * ((pm > 0 ? pm : 2) + 1);
        }
        if (checkState >= 0)
            availW -= XTREEVIEW_ROLE_CHECK_BOX + XTREEVIEW_ROLE_CONTENT_GAP;
        if (deco && decoW > 0 && decoW < cellW)
            availW -= decoW + XTREEVIEW_ROLE_CONTENT_GAP;
        if (availW < 1) availW = 1;
        cellH = single;
        if (wrapText && text && text[0]) {
            int wrapped = XItemDelegate_textHeight(&opt, availW, opt.m_font);
            if (wrapped > lineH) {
                int wrappedH = wrapped + 2 * XTREEVIEW_WRAP_VMARGIN;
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

/** @brief 判定对象是否为**裸 XTreeView**实例（非派生宿主）。
 *  @details 基类自动测高只服务本类自绘：XTreeWidget 自 B19 起已有自己的
 *           逐行测高（XTreeWidget.c 的 xtw_itemHeightAt）与 WrapText 绘制，
 *           两套几何不能混用——基类行号语义是**模型行**，无法映射宿主的
 *           条目树（顶层条目 + 展开子条目）几何；若基类行高对派生实例返回
 *           换行高，visualRect/indexAt 会与宿主绘制两套口径（点击命中错行，
 *           同 XTableView 的 xtv_isBareTableView 先例）。虚表指针是类型判定
 *           的事实源（XClassSetVtable 在 init 时置本类 class_init 的返回值）。 */
static bool xtv_isBareTreeView(const XTreeView* self)
{
    if (!self) return false;
    return XClassGetVtable((XClass*)self) == XTreeView_class_init();
}

/** @brief 把视图模型挂到表头对象（QTreeView::setModel 的
 *         `d->header->setModel(model)` 同步，qtreeview.cpp:196）。
 *  @details 只在**表头模型真变化**时调 XHeaderView_setModel：
 *           XObject_connect_1 不去重（XTableWidget.c:3281 同款结论），
 *           同模型重复 setModel 会叠加 headerDataChanged/modelReset 连接。
 *           段数随模型列数同步（XTableView.c 的 setModel 先例）。
 *           表头为借用对象（内建缺省表头或外部 setHeader 表头），不拥有。
 *  @note 为什么需要：resizeColumnToContents 的表头侧取最大依赖
 *        XHeaderView_sectionSizeHint，无模型时该值恒 -1。 */
static void xtv_bindHeaderModel(XTreeView* self, XHeaderView* header,
                                XAbstractItemModel* model)
{
    if (!self || !header) return;
    if (header->m_model != (void*)model)
        XHeaderView_setModel(header, model);
    XHeaderView_setCount(header, model ? model->m_cols : 0);
}

/** @brief 该行是否存在**覆写 SizeHint** 的生效委托（逐可见列探测）。
 *  @details 非 wrap 行高只有委托 SizeHint 一个非恒定来源（Qt 的
 *           indexRowSizeHint 恒问委托，qtreeview.cpp:3081-3083）；缺省委托
 *           未覆写 ⇒ 无测量意见 ⇒ 行高保持槽位高（零像素漂移，门槛同
 *           XListView 的 xlv_delegateOverridesSizeHint）。
 *          只比对虚表槽、不调委托 ⇒ 每行 O(列数) 指针比较。
 */
static bool xtv_rowHasDelegateSizeHint(XTreeView* self, int row)
{
    XAbstractItemView* view;
    XAbstractItemModel* model;
    int cols;
    int c;
    int processed = 0;
    if (!self) return false;
    view = &self->m_base;
    model = view->m_model;
    /* 〔view-root〕委托 SizeHint 探测按根下有效维度。〔VIEWITEMS 波2〕行=可见行。 */
    if (!model || row < 0 || row >= xtv_visibleRows(self)) return false;
    cols = xtv_modelCols(self);
    for (c = 0; c < cols && processed < XTREEVIEW_RESIZE_CONTENTS_PRECISION;
         ++c) {
        if (XTreeView_isColumnHidden(self, c)) continue;
        ++processed;
        if (xtv_delegateOverridesSizeHint(
                XAbstractItemView_resolveDelegate(view, row, c)))
            return true;
    }
    return false;
}

/** @brief uniformRowHeights 的统一行高（对标 Qt defaultItemHeight）。
 *  @details Qt：`itemHeight(item) { if (uniformRowHeights) return
 *           defaultItemHeight; … }`（qtreeview.cpp:3583-3589）；
 *           defaultItemHeight 取**首项**的 `indexRowSizeHint`
 *           （qtreeview.cpp:3462-3466 的 `model->index(0,0,parent)`；
 *           首项 dataChanged 时重取，:656-661）。本库用行 0 的测高缓存
 *           （m_autoHeights[0] + 生成号），首行 dataChanged 经
 *           xtv_modelHeightSourceSlot 全量置脏（epoch+1）⇒ 再取即重测，
 *           全行随之变化。首项测高走**非换行**口径（Qt indexRowSizeHint
 *           的 option.rect 宽度 -1 = 不请求换行布局）。
 *  @param self 目标视图（非 NULL）。
 *  @return 统一行高（像素；非裸视图/无模型/缓存失败回落槽位高）。
 */
static int xtv_uniformRowHeight(XTreeView* self)
{
    int floorH;
    int measured;
    uint32_t gen;
    floorH = xtv_effectiveRowHeight(self);
    /* 〔view-root〕统一行高判门 = 根下有效行数。〔VIEWITEMS 波2〕=可见行数。 */
    if (!self->m_base.m_model || xtv_visibleRows(self) <= 0)
        return floorH;
    if (!xtv_isBareTreeView(self)) return floorH;
    if (!xtv_autoHeightsEnsure(self, 1)) {
        measured = xtv_measureTreeRowContentHeight(self, 0, false);
        if (measured < floorH) measured = floorH;
        return measured > 0x7FFF ? 0x7FFF : measured;
    }
    /* 生成号与逐行测高分开（固定后缀位），避免两套口径互相命中缓存。 */
    gen = xtv_autoHeightGen(self) ^ xtv_rowRoleSignature(self, 0) ^ 0xA5A5A5A5u;
    if (!gen) gen = 0x9E3779B9u;
    if (self->m_autoStamps[0] == gen && self->m_autoHeights[0] > 0)
        return self->m_autoHeights[0];
    measured = xtv_measureTreeRowContentHeight(self, 0, false);
    if (measured < floorH) measured = floorH;
    if (measured > 0x7FFF) measured = 0x7FFF;
    self->m_autoHeights[0] = (int16_t)measured;
    self->m_autoStamps[0] = gen;
    return measured;
}

/** @brief 取（并按需缓存）一行的有效行高。
 *  @details 统一行高（m_rowHeight/网格）为**下限**（像素不缩小）。
 *          三支口径（2026-11-26 对齐 Qt）：
 *           ① **uniformRowHeights=true** ⇒ 全部行 = 首项测高
 *              （Qt defaultItemHeight / itemHeight，qtreeview.cpp:
 *              3583-3589、3462-3466；见 xtv_uniformRowHeight）；
 *           ② **wordWrap=true** ⇒ 逐行按换行内容高（换行文本/勾选/装饰/
 *              委托 SizeHint 取最大）；
 *           ③ **wordWrap=false** ⇒ 只有生效委托**覆写 SizeHint** 时才测
 *              （Qt indexRowSizeHint 恒问委托，qtreeview.cpp:3081-3083），
 *              且只取单行/勾选/装饰/委托 SizeHint 最大——长文本不会把行高
 *              抬成多行。缺省委托未覆写 ⇒ 槽位高恒定（零像素漂移）。
 *          派生宿主（XTreeWidget）自绘几何 ⇒ 回落槽位高；无模型越界行
 *          同。const 几何查询经本函数写派生缓存（mutable 语义），不改任何
 *          对外状态。
 */
static int xtv_rowHeightAt(XTreeView* self, int row)
{
    int floorH;
    int measured;
    uint32_t gen;
    if (!self || row < 0) return XTREEVIEW_DEFAULT_ROW_H;
    floorH = xtv_effectiveRowHeight(self);
    /* ① Qt uniformRowHeights：全部行用 defaultItemHeight（:3583-3589）。 */
    if (self->m_uniformRowHeights) return xtv_uniformRowHeight(self);
    /* 〔view-root〕行高界 = 根下有效行数。〔VIEWITEMS 波2〕=可见行。 */
    if (!self->m_base.m_model || row >= xtv_visibleRows(self))
        return floorH;
    if (!xtv_isBareTreeView(self)) return floorH;
    /* ③ 非 wrap：委托未覆写 SizeHint ⇒ 无测量意见 ⇒ 槽位高。 */
    if (!self->m_wordWrap && !xtv_rowHasDelegateSizeHint(self, row))
        return floorH;
    if (!xtv_autoHeightsEnsure(self, row + 1)) return floorH;
    gen = xtv_autoHeightGen(self) ^ xtv_rowRoleSignature(self, row);
    if (!gen) gen = 0x9E3779B9u;
    if (self->m_autoStamps[row] == gen && self->m_autoHeights[row] > 0)
        return self->m_autoHeights[row];
    measured = xtv_measureTreeRowContentHeight(self, row, self->m_wordWrap);
    if (measured < floorH) measured = floorH;
    if (measured > 0x7FFF) measured = 0x7FFF;
    self->m_autoHeights[row] = (int16_t)measured;
    self->m_autoStamps[row] = gen;
    return measured;
}

/** @brief 模型数据/结构变化 → 置脏自动测高缓存。
 *  @details 只推进代数、不额外重绘（基类已接同一批信号做刷新）。
 *           连接点在 VXTreeView_setModel（仅模型指针真变化时重接）。 */
static void xtv_modelHeightSourceSlot(XObject* receiver, XVarList* args)
{
    XTreeView* self = (XTreeView*)receiver;
    (void)args;
    if (!self) return;
    xtv_autoHeightsInvalidate(self);
}

XVtable* XTreeView_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XTreeView)
    XVTABLE_INHERIT_XCLASS(XAbstractItemView);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXTreeView_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXTreeView_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXTreeView_move);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VXTreeView_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractScrollArea_ScrollContentsBy,
                             VXTreeView_scrollContentsBy);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_IndexAt, VXTreeView_indexAt);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_VisualRect,
                             VXTreeView_visualRect);
    /* [B24 2026-11-20] moveCursor 覆写（对标 QTreeView::moveCursor
     * qtreeview.cpp:2275-2288 + below/above qtreeview_p.h:223-226）：
     * 末/首项 Tab/Backtab 停住不回绕；XTreeWidget 继承本表同语义
     * （QTreeWidget 不覆写 moveCursor，走 QTreeView 的）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_MoveCursor,
                             VXTreeView_moveCursor);
    /* [Qt 对齐 2026-11-22] doItemsLayout 覆写（对标 QTreeView::doItemsLayout，
     * qtreeview.cpp:2160-2185）：Qt = 清 viewItems → layout(-1) → 基类布局
     * → header->doItemsLayout()。本库条目几何**惰性计算**（paint/indexAt
     * 按模型行 + 展开/隐藏表逐行累加，无 viewItems 扁平缓存）⇒ 同位几何
     * 事实 = 布局收口后按当前行高/隐藏行重算滚动范围
     * （xtvw_updateScrollRange）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_DoItemsLayout,
                             VXTreeView_doItemsLayout);
    /* [交互补全 2026-10-07] 键盘/指示器/双击展开收拢（对标 QTreeView
     * qtreeview.cpp：Key_Plus/Minus/Asterisk、moveCursor 左右收展、
     * mouseDoubleClickEvent expandsOnDoubleClick 与指示器命中展开）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyPressEvent, VXTreeView_keyPressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent,
                             VXTreeView_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseDoubleClickEvent,
                             VXTreeView_mouseDoubleClickEvent);
    /* [B23 2026-11-20] 拖放悬停自动展开（对标 QTreeView::dragMoveEvent /
     * timerEvent 的 openTimer 路径，qtreeview.cpp:1292-1299/:1276-1284）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_DragMoveEvent, VXTreeView_dragMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXTreeView_timerEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SetModel,
                             VXTreeView_setModel);
    /* 〔2026-11-27 view-base〕setSelectionModel 覆写：表头借用指针跟随
       （对标 QTreeView::setSelectionModel 的 d->header->setSelectionModel，
       qtreeview.cpp:233-243）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SetSelectionModel,
                             VXTreeView_setSelectionModel);
    /* 〔2026-11-21〕reset 覆写：清展开/行隐藏/列隐藏/列宽（对标
       QTreeView::reset 清 expanded/hidden/spanning，qtreeview.cpp:2194-2202）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_Reset, VXTreeView_reset);
    /* [第八波 TREE 2026-12-11] dataChanged 覆写槽（对标 QTreeView::
     * dataChanged public virtual slot，qtreeview.cpp:642-686）：
     * 模型 dataChanged 信号经基类 xaiv_dataChangedSlot 按本虚表分派到
     * VXTreeView_dataChanged（置脏逐行测高 + 回落基类），外部直调
     * XTreeView_dataChanged 也走同一条链。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_DataChanged,
                             VXTreeView_dataChanged);
    return XVTABLE_DEFAULT;
}

void XTreeView_init(XTreeView* self, XWidget* parent, XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XAbstractItemView_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XTreeView);
    self->m_indentation = XTREEVIEW_DEFAULT_INDENTATION;
    self->m_headerHidden = false;
    self->m_rowHeight = XTREEVIEW_DEFAULT_ROW_H;
    self->m_expanded = NULL;
    self->m_rowStateCount = 0;
    self->m_rowHidden = NULL;
    self->m_rowHiddenCount = 0;
    self->m_columnHidden = NULL;
    self->m_columnWidths = NULL;
    self->m_columnStateCount = 0;
    self->m_expandsOnDoubleClick = true;
    self->m_itemsExpandable = true;
    self->m_rootIsDecorated = true;
    self->m_sortingEnabled = false;
    self->m_uniformRowHeights = false;
    self->m_sortColumn = -1;
    self->m_sortOrder = 0;
    self->m_selectionRectVisible = false;
    self->m_allColumnsShowFocus = false;
    self->m_treePosition = 0;
    self->m_autoExpandDelay = -1;
    self->m_animated = false;
    self->m_wordWrap = false;
    /* [B18 2026-11-20] wordWrap 逐行测高缓存（尾部追加字段；init 显式清零，
     * XMemset 已整清——显式写一遍防将来 init 改为分字段赋值时漏掉）。 */
    self->m_autoHeights = NULL;
    self->m_autoStamps = NULL;
    self->m_autoHeightCount = 0;
    self->m_autoHeightCapacity = 0;
    self->m_autoHeightEpoch = 0;
    /* [B23 2026-11-20] 拖放悬停自动展开定时器（尾部追加字段；XMemset 已
     * 整清，显式写一遍防将来 init 改分字段赋值时漏掉——XTIMER_INVALID_ID
     * 是 -1，不能依赖零值）。 */
    self->m_autoExpandTimerId = XTIMER_INVALID_ID;
    /* [B25 2026-11-27] 展开/收起动画（尾部追加字段；显式初始化——m_animRow=-1
     * 不是零值；m_animTimerId=XTIMER_INVALID_ID 在 XTypes.h:116 定义为 0，
     * 仍显式写一遍防将来 init 改分字段赋值时漏掉）。 */
    self->m_animStartMs = 0;
    self->m_animRow = -1;
    self->m_animDurationMs = (uint16_t)XTREEVIEW_ANIM_DURATION_MS;
    self->m_animIndicator = 0;
    self->m_animActive = false;
    self->m_animForward = false;
    self->m_animUnused = 0;
    self->m_animTimerId = XTIMER_INVALID_ID;
    /* [第八波 TREE 2026-12-11] 首列跨行表（尾部追加字段；XMemset 已整清，
     * 显式写一遍防将来 init 改分字段赋值时漏掉）。 */
    self->m_firstColumnSpanned = NULL;
    /* [VIEWITEMS 2026-12-14] viewItems 骨架（尾部追加字段；XMemset 已整
     * 清，显式写一遍防将来 init 改分字段赋值时漏掉）。子行渲染开关缺省
     * false：既有扁平渲染全量保持，树形用例迁移后由专项翻缺省。 */
    self->m_viewItems = NULL;
    self->m_viewItemCount = 0;
    self->m_viewItemCapacity = 0;
    self->m_childExpanded = NULL;
    self->m_childExpandedCount = 0;
    self->m_childExpandedCapacity = 0;
    self->m_viewItemsDirty = true;   /* 首次消费时按当前模型重建。 */
    self->m_renderChildren = false;
    /* [P0-31 2026-11-12] 构造缺省对齐 Qt QTreeViewPrivate::initialize
     * （qtreeview.cpp:3125-3133）：SelectRows + SingleSelection +
     * HorizontalScrollMode(ScrollPerPixel)。此前沿用基类缺省
     * （ExtendedSelection + SelectItems + ScrollPerItem），与 Qt 树视图
     * 的缺省选中语义不符。 */
    XAbstractItemView_setSelectionBehavior(&self->m_base,
        XAbstractItemViewSelectionBehavior_SelectRows);
    XAbstractItemView_setSelectionMode(&self->m_base,
        XAbstractItemViewSelectionMode_SingleSelection);
    XAbstractItemView_setHorizontalScrollMode(&self->m_base,
        XAbstractItemViewScrollMode_ScrollPerPixel);
    /* 内建缺省表头（对标 QTreeViewPrivate::initialize 的
       `new QHeaderView(Qt::Horizontal, q)`，qtreeview.cpp:3128-3132）：
       以本视图为父（随视图析构），显式 hidden——本库表头带由视图自绘
       （XTREEVIEW_HEADER_H），该对象承载段状态/可见性镜像，不上屏。 */
    self->m_header = NULL;
    self->m_defaultHeader = NULL;
    {
        XHeaderView* head = XHeaderView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                                  (XWidget*)self, 0, 0);
        if (head) {
            self->m_defaultHeader = head;
            self->m_header = head;
            XWidget_hide((XWidget*)head);
        }
    }
}

XTreeView* XTreeView_create_ex(XMemoryType memory, XWidget* parent,
                               XWidgetFlags flags)
{
    XTreeView* self = (XTreeView*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XTreeView_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/** @brief reset 虚槽覆写：清展开/行隐藏两张状态表。
 *  @details 对标 Qt 6.8 `QTreeView::reset()`（qtreeview.cpp:2194-2202）：
 *           `Q_D(QTreeView); d->expandedIndexes.clear(); d->hiddenIndexes.clear();
 *            d->spanningIndexes.clear(); QAbstractItemView::reset();`
 *           ⇒ **清展开/行隐藏/跨列**，再走基类。**表头段状态不动**：
 *           `QAbstractItemView::reset()` → `d->header->reset()`，
 *           而 `QHeaderView::reset()`（qheaderview.cpp:1761-1770）**刻意
 *           不调 `d->clear()`**（源码注释：apps rely on the header keeping
 *           the sections）⇒ 段尺寸与列隐藏态保留（Qt 6.8.3 探针实测：
 *           reset 后 col0 宽 123、col1 隐藏态原样）。
 *           本库的对应状态表是 m_expanded / m_rowHidden（**行级**）；
 *           m_columnHidden / m_columnWidths 是**列级** ⇒ 一并保留
 *           （〔2026-11-21 订正〕此前连列级一起清零 = 超集行为，与 Qt 相反）。
 *  @note  〔2026-11-21 开放 Reset 虚槽后新增〕此前 XTreeView 无覆写点
 *           ⇒ 模型 reset 后展开/隐藏态全部残留（矩阵 §2 能力面缺口）。
 *           清零**保留容量**（与基类平行表同口径），不重分配。 */
static void VXTreeView_reset(XTreeView* self)
{
    if (!self) return;
    /* [B25 2026-11-27] 展开集清空 ⇒ 在途展开/收起动画的落点行已无意义，
     * 一并收口（Qt reset 清 expandedIndexes，动画对象随之失效）。 */
    xtv_animCancel(self);
    if (self->m_expanded && self->m_rowStateCount > 0)
        XMemset(self->m_expanded, 0,
                sizeof(bool) * (size_t)self->m_rowStateCount);
    if (self->m_rowHidden && self->m_rowStateCount > 0)
        XMemset(self->m_rowHidden, 0,
                sizeof(bool) * (size_t)self->m_rowStateCount);
    /* [第八波 TREE] Qt QTreeView::reset 清 spanningIndexes
       （qtreeview.cpp:2199 d->spanningIndexes.clear()）：跨行态清零。 */
    if (self->m_firstColumnSpanned && self->m_rowStateCount > 0)
        XMemset(self->m_firstColumnSpanned, 0,
                sizeof(bool) * (size_t)self->m_rowStateCount);
    /* [VIEWITEMS 2026-12-14] Qt reset 清 viewItems（layout(i) 重算）：
     * 波1 表是根级行镜像，随随后 refreshRowStates 重建；这里先清防止
     * 陈旧索引残留。 */
    xtv_viewItemsClear(self);
    XClass_Parent(XAbstractItemView, EXAbstractItemView_Reset,
                  void(*)(XAbstractItemView*))((XAbstractItemView*)self);
}

static void VXTreeView_deinit(XTreeView* self)
{
    if (!self) return;
    /* [B23 2026-11-20] 悬停展开定时器：析构先停（本框架定时器是重复型，
     * 不 kill 则 fd 槽与调度节点常驻——XCalendarWidget.c xcal_navStopTimer
     * 同款教训）。幂等：id 无效时零操作。 */
    xtvw_openTimerStop(self);
    /* [B25 2026-11-27] 展开/收起动画帧定时器同规则：析构先停（幂等）。 */
    xtv_animStopTimer(self);
    self->m_animActive = false;
    self->m_animRow = -1;
    self->m_animIndicator = 0;
    if (self->m_expanded) {
        XFree_System(self->m_expanded);
        self->m_expanded = NULL;
    }
    self->m_rowStateCount = 0;
    /* [VIEWITEMS 2026-12-14] 析构释放 viewItems 表与子展开态表（对象拥有）。 */
    xtv_viewItemsClear(self);
    if (self->m_childExpanded) {
        XFree_System(self->m_childExpanded);
        self->m_childExpanded = NULL;
    }
    self->m_childExpandedCount = 0;
    self->m_childExpandedCapacity = 0;
    if (self->m_rowHidden) {
        XFree_System(self->m_rowHidden);
        self->m_rowHidden = NULL;
    }
    self->m_rowHiddenCount = 0;
    /* [第八波 TREE] 首列跨行表随析构释放（对象拥有的平行数组）。 */
    if (self->m_firstColumnSpanned) {
        XFree_System(self->m_firstColumnSpanned);
        self->m_firstColumnSpanned = NULL;
    }
    if (self->m_columnHidden) {
        XFree_System(self->m_columnHidden);
        self->m_columnHidden = NULL;
    }
    if (self->m_columnWidths) {
        XFree_System(self->m_columnWidths);
        self->m_columnWidths = NULL;
    }
    self->m_columnStateCount = 0;
    /* [B18 2026-11-20] wordWrap 逐行测高缓存（对象拥有；派生数据随析构释放）。 */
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
    /* 表头：内建缺省表头为视图拥有的子控件（随视图析构），仅清指针。 */
    self->m_header = NULL;
    self->m_defaultHeader = NULL;
    XClass_Deinit_Parent(XAbstractItemView, (XAbstractItemView*)self);
}

/** @brief 深拷贝：基类拷贝后复制标量与展开/列状态平行数组。 */
static void VXTreeView_copy(XTreeView* self, const XTreeView* other)
{
    int n;
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XTreeView_init(self, NULL, 0);
    XClass_Parent(XAbstractItemView, EXClass_Copy,
                  void(*)(XAbstractItemView*, const XAbstractItemView*))(
                      (XAbstractItemView*)self,
                      (const XAbstractItemView*)other);
    self->m_indentation = other->m_indentation;
    self->m_headerHidden = other->m_headerHidden;
    self->m_rowHeight = other->m_rowHeight;
    /* 行展开状态表深拷贝。 */
    if (self->m_expanded) {
        XFree_System(self->m_expanded);
        self->m_expanded = NULL;
    }
    self->m_rowStateCount = 0;
    n = other->m_rowStateCount;
    if (n > 0 && other->m_expanded) {
        self->m_expanded = (bool*)XMalloc_System(sizeof(bool) * (size_t)n);
        if (self->m_expanded) {
            XMemmove(self->m_expanded, other->m_expanded,
                     sizeof(bool) * (size_t)n);
            self->m_rowStateCount = n;
        }
    }
    /* 行隐藏状态表深拷贝（与展开表同长同入口）。 */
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
    /* [第八波 TREE] 首列跨行表深拷贝（与展开/行隐藏表同长同入口）。 */
    if (self->m_firstColumnSpanned) {
        XFree_System(self->m_firstColumnSpanned);
        self->m_firstColumnSpanned = NULL;
    }
    n = other->m_rowStateCount;
    if (n > 0 && other->m_firstColumnSpanned) {
        self->m_firstColumnSpanned =
            (bool*)XMalloc_System(sizeof(bool) * (size_t)n);
        if (self->m_firstColumnSpanned) {
            XMemmove(self->m_firstColumnSpanned,
                     other->m_firstColumnSpanned, sizeof(bool) * (size_t)n);
        }
    }
    /* [VIEWITEMS 波2 2026-12-14] viewItems/子展开态是**派生数据**：不跨
     * 对象拷贝（拷贝后由 refreshViewItems 按本对象模型重建）；拷贝前先
     * 清目标两表防陈旧引用。 */
    xtv_viewItemsClear(self);
    if (self->m_childExpanded) {
        XFree_System(self->m_childExpanded);
        self->m_childExpanded = NULL;
    }
    self->m_childExpandedCount = 0;
    self->m_childExpandedCapacity = 0;
    /* 列状态表（隐藏/列宽）深拷贝。 */
    if (self->m_columnHidden) {
        XFree_System(self->m_columnHidden);
        self->m_columnHidden = NULL;
    }
    if (self->m_columnWidths) {
        XFree_System(self->m_columnWidths);
        self->m_columnWidths = NULL;
    }
    self->m_columnStateCount = 0;
    n = other->m_columnStateCount;
    if (n > 0 && other->m_columnHidden && other->m_columnWidths) {
        self->m_columnHidden = (bool*)XMalloc_System(sizeof(bool) * (size_t)n);
        self->m_columnWidths = (int*)XMalloc_System(sizeof(int) * (size_t)n);
        if (self->m_columnHidden && self->m_columnWidths) {
            XMemmove(self->m_columnHidden, other->m_columnHidden,
                     sizeof(bool) * (size_t)n);
            XMemmove(self->m_columnWidths, other->m_columnWidths,
                     sizeof(int) * (size_t)n);
            self->m_columnStateCount = n;
        }
    }
    self->m_expandsOnDoubleClick = other->m_expandsOnDoubleClick;
    self->m_itemsExpandable = other->m_itemsExpandable;
    self->m_rootIsDecorated = other->m_rootIsDecorated;
    self->m_sortingEnabled = other->m_sortingEnabled;
    self->m_uniformRowHeights = other->m_uniformRowHeights;
    self->m_sortColumn = other->m_sortColumn;
    self->m_sortOrder = other->m_sortOrder;
    self->m_selectionRectVisible = other->m_selectionRectVisible;
    self->m_allColumnsShowFocus = other->m_allColumnsShowFocus;
    self->m_treePosition = other->m_treePosition;
    self->m_autoExpandDelay = other->m_autoExpandDelay;
    /* [B23 2026-11-20] 展开定时器是**实例状态**（XObject fd 槽登记），不随
     * 拷贝转移：目标若有在途定时器先停，id 归无效；延时常量照抄。 */
    xtvw_openTimerStop(self);
    self->m_autoExpandTimerId = XTIMER_INVALID_ID;
    /* [B25 2026-11-27] 动画窗口是**实例状态**（定时器登记 + 墙钟起点），不随
     * 拷贝转移：目标在途窗口先收口，时长久缺省/源同值，落点归无效。 */
    xtv_animCancel(self);
    self->m_animStartMs = 0;
    self->m_animForward = false;
    self->m_animDurationMs = other->m_animDurationMs;
    self->m_animated = other->m_animated;
    self->m_wordWrap = other->m_wordWrap;
    /* [B18 2026-11-20] 逐行测高缓存是**派生数据**：不跨对象搬（目标几何/
     * 字体/模型可能不同），先释放目标已有缓存，代数取源 +1 保证重算。 */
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
    /* 表头对象：2026-11-23 C3 起 setHeader 为 Qt 接管语义（表头是视图
       子控件）——拷贝件**不能共享**源视图接管的表头（那是源视图的子控件，
       源一析构目标就悬垂），统一改指向目标自己的内建缺省表头；模型/排序
       指示器在下方按同一入口重建。 */
    self->m_header = self->m_defaultHeader;
    /* [Qt 对齐 2026-11-22] 表头模型跟随视图模型（setModel 的
       header->setModel 同步在拷贝语义里同样成立）：否则目标表头无模型 ⇒
       resizeColumnToContents 的 sectionSizeHint 恒 -1（新依赖的补全）。 */
    xtv_bindHeaderModel(self, self->m_header, self->m_base.m_model);
    /* 迁移后排序状态的唯一可观察载体是表头指示器（P2-34/35）：上面把
       m_header 指向了**目标自己的**内建表头（或沿用借用表头），故需把
       刚复制来的排序列/序回写到最终表头——直接 setSortIndicator 而非
       直抄字段，保证借用外部表头与内建表头两条路径一致可观察。 */
    if (self->m_header)
        XHeaderView_setSortIndicator(self->m_header, self->m_sortColumn,
                                     self->m_sortOrder);
}

/** @brief 移动语义：基类移动后转移状态数组，源对象归默认值。 */
static void VXTreeView_move(XTreeView* self, XTreeView* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XTreeView_init(self, NULL, 0);
    XClass_Parent(XAbstractItemView, EXClass_Move,
                  void(*)(XAbstractItemView*, XAbstractItemView*))(
                      (XAbstractItemView*)self, (XAbstractItemView*)other);
    self->m_indentation = other->m_indentation;
    self->m_headerHidden = other->m_headerHidden;
    self->m_rowHeight = other->m_rowHeight;
    self->m_expanded = other->m_expanded;
    self->m_rowStateCount = other->m_rowStateCount;
    other->m_expanded = NULL;
    other->m_rowStateCount = 0;
    self->m_rowHidden = other->m_rowHidden;
    self->m_rowHiddenCount = other->m_rowHiddenCount;
    other->m_rowHidden = NULL;
    other->m_rowHiddenCount = 0;
    /* [第八波 TREE] 首列跨行表随移动转移（源归空）。 */
    if (self->m_firstColumnSpanned) {
        XFree_System(self->m_firstColumnSpanned);
        self->m_firstColumnSpanned = NULL;
    }
    self->m_firstColumnSpanned = other->m_firstColumnSpanned;
    other->m_firstColumnSpanned = NULL;
    /* [VIEWITEMS 波2 2026-12-14] viewItems/子展开态表随移动转移（源归
     * 空防析构双释放）；viewItems 搬后按新对象模型在 refreshViewItems
     * 重建，子展开态（internalId 键）与模型节点一一对应可安全转移。 */
    if (self->m_viewItems) XFree_System(self->m_viewItems);
    self->m_viewItems = other->m_viewItems;
    self->m_viewItemCount = other->m_viewItemCount;
    self->m_viewItemCapacity = other->m_viewItemCapacity;
    other->m_viewItems = NULL;
    other->m_viewItemCount = 0;
    other->m_viewItemCapacity = 0;
    if (self->m_childExpanded) XFree_System(self->m_childExpanded);
    self->m_childExpanded = other->m_childExpanded;
    self->m_childExpandedCount = other->m_childExpandedCount;
    self->m_childExpandedCapacity = other->m_childExpandedCapacity;
    other->m_childExpanded = NULL;
    other->m_childExpandedCount = 0;
    other->m_childExpandedCapacity = 0;
    self->m_columnHidden = other->m_columnHidden;
    self->m_columnWidths = other->m_columnWidths;
    self->m_columnStateCount = other->m_columnStateCount;
    other->m_columnHidden = NULL;
    other->m_columnWidths = NULL;
    other->m_columnStateCount = 0;
    /* [B18 2026-11-20] 逐行测高缓存是派生数据：不随移动转移；目标旧缓存
     * 先释放，源对象在函数尾释放自身缓存并归零（同 XTableView 先例）。 */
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
    /* 内建缺省表头是各自视图的子控件，不随移动转移（同 copy 口径）。
       2026-11-23 C3：setHeader 接管的表头随移动转移挂接——必须把父改到
       目标视图（否则仍是源视图子控件，源析构会连带删掉它）。 */
    if (other->m_header && other->m_header == other->m_defaultHeader) {
        self->m_header = self->m_defaultHeader;
    } else {
        self->m_header = other->m_header;
        if (self->m_header)
            XWidget_setParent((XWidget*)self->m_header, (XWidget*)self, 0);
        other->m_header = other->m_defaultHeader;
    }
    /* [Qt 对齐 2026-11-22] 同 copy：目标表头按搬来的模型重建段（外借表头
       与内建表头两条路径一致，见 setModel 的 header->setModel 同步）。 */
    xtv_bindHeaderModel(self, self->m_header, self->m_base.m_model);
    /* 同 copy：排序状态的唯一可观察载体是表头指示器（P2-34/35），把
       即将搬来的排序列/序先落到目标最终表头上（源表头随之复位）。 */
    if (self->m_header)
        XHeaderView_setSortIndicator(self->m_header, other->m_sortColumn,
                                     other->m_sortOrder);
    if (other->m_header)
        XHeaderView_setSortIndicator(other->m_header, -1, 0);
    self->m_expandsOnDoubleClick = other->m_expandsOnDoubleClick;
    self->m_itemsExpandable = other->m_itemsExpandable;
    self->m_rootIsDecorated = other->m_rootIsDecorated;
    self->m_sortingEnabled = other->m_sortingEnabled;
    self->m_uniformRowHeights = other->m_uniformRowHeights;
    other->m_indentation = XTREEVIEW_DEFAULT_INDENTATION;
    other->m_headerHidden = false;
    other->m_rowHeight = XTREEVIEW_DEFAULT_ROW_H;
    other->m_expandsOnDoubleClick = true;
    other->m_itemsExpandable = true;
    other->m_rootIsDecorated = true;
    other->m_sortingEnabled = false;
    other->m_uniformRowHeights = false;
    other->m_sortColumn = -1;
    other->m_sortOrder = 0;
    other->m_selectionRectVisible = false;
    other->m_allColumnsShowFocus = false;
    other->m_treePosition = 0;
    other->m_autoExpandDelay = -1;
    other->m_animated = false;
    other->m_wordWrap = false;
    /* [B18 2026-11-20] 源对象释放自有测高缓存并归零（派生数据不转移）。 */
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
    /* [B23 2026-11-20] 展开定时器不随移动转移：目标在途定时器停掉；
     * 源对象的定时器登记在源 XObject 的 fd 槽上，随「源归默认值」一并
     * 注销（id 归无效）——留在途重复定时器会向已掏空的源对象持续投递。 */
    xtvw_openTimerStop(self);
    xtvw_openTimerStop(other);
    self->m_autoExpandTimerId = XTIMER_INVALID_ID;
    other->m_autoExpandTimerId = XTIMER_INVALID_ID;
    /* [B25 2026-11-27] 动画窗口不随移动转移：两边都收口（源被掏空后若还留着
     * 重复定时器会持续向空对象投递帧）；时长常量随配置搬运。 */
    xtv_animCancel(self);
    xtv_animCancel(other);
    self->m_animStartMs = 0;
    self->m_animForward = false;
    self->m_animDurationMs = other->m_animDurationMs;
    other->m_animDurationMs = (uint16_t)XTREEVIEW_ANIM_DURATION_MS;
    other->m_animStartMs = 0;
    other->m_animForward = false;
}

void XTreeView_setIndentation(XTreeView* self, int indentation)
{
    if (self && indentation >= 0) {
        self->m_indentation = indentation;
        /* [B18] 树列文本左内缩 = indentation+12 ⇒ 换行可用宽变化。 */
        xtv_autoHeightsInvalidate(self);
        XWidget_update((XWidget*)self);
    }
}

int XTreeView_indentation(const XTreeView* self)
{ return self ? self->m_indentation : 0; }

void XTreeView_resetIndentation(XTreeView* self)
{
    if (self) {
        self->m_indentation = XTREEVIEW_DEFAULT_INDENTATION;
        xtv_autoHeightsInvalidate(self); /* [B18] 同上。 */
        XWidget_update((XWidget*)self);
    }
}

void XTreeView_setHeaderHidden(XTreeView* self, bool hidden)
{
    if (self) {
        self->m_headerHidden = hidden;
        /* 对接表头对象：已挂接**外部**表头时镜像其可见性（对标 Qt
         * headerHidden 即表头 setHidden 的状态承载）。内建缺省表头恒隐藏
         * ——本库表头带由视图自绘，表头对象只是状态承载，上屏会与自绘
         * 表头带叠画。 */
        if (self->m_header && self->m_header != self->m_defaultHeader)
            XWidget_setHidden((XWidget*)self->m_header, hidden);
        XWidget_update((XWidget*)self);
    }
}

bool XTreeView_isHeaderHidden(const XTreeView* self)
{ return self ? self->m_headerHidden : false; }

void XTreeView_setRowHeight(XTreeView* self, int height)
{
    if (self && height > 0) {
        self->m_rowHeight = height;
        /* [B18] 统一行高是自适应行高的下限 ⇒ 缓存整体失效。 */
        xtv_autoHeightsInvalidate(self);
        XWidget_update((XWidget*)self);
    }
}

int XTreeView_rowHeight(const XTreeView* self)
{ return self ? self->m_rowHeight : XTREEVIEW_DEFAULT_ROW_H; }

/* ==================== 模型变化槽（对标 QTreeView::dataChanged 覆写） ==================== */

/** @brief dataChanged 虚槽覆写：Qt QTreeView 同款「先刷行高缓存、再回落基类」。
 *  @details 对标 qtreeview.cpp:642-686：Qt 先按 topViewIndex 失效逐行
 *           heightCache（sizeChanged 时 updateScrollBars + viewport->update），
 *           最后 `QAbstractItemView::dataChanged(...)`。本库的 scrollbar
 *           收口由基类区间 updateRect 承担（有界差异）：先
 *           xtv_autoHeightsInvalidate（与列宽/内容变化同源的 O(1) 置脏），
 *           再 XClass_Parent 回落基类缺省槽——保留 roles 差异门（B8②）、
 *           区间编辑器刷新、区间 updateRect（qabstractitemview.cpp:4368-4400）。
 *           **不可直接调 VXAbstractItemView_dataChanged**（会跳过本类覆写、
 *           丢失逐行测高置脏，旧缺口），也不可调 XAbstractItemView_dataChanged_base
 *           （经虚表重入本槽形成自递归）。
 */
static void VXTreeView_dataChanged(XAbstractItemView* self, int topRow,
                                   int topCol, int bottomRow, int bottomCol,
                                   int roles)
{
    XTreeView* tv = (XTreeView*)self;
    if (!tv) return;
    xtv_autoHeightsInvalidate(tv);
    /* [VIEWITEMS 波2] 数据变化可能改变 hasChildren（rowCountAt 口径）⇒
     * viewItems 置脏，消费侧惰性重建（Qt dataChanged 后 layout 標記同位）。 */
    tv->m_viewItemsDirty = true;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_DataChanged,
                  void (*)(XAbstractItemView*, int, int, int, int, int))(
                      self, topRow, topCol, bottomRow, bottomCol, roles);
}

void XTreeView_dataChanged(XTreeView* self, int topRow, int leftCol,
                           int bottomRow, int rightCol)
{
    if (!self) return;
    /* 薄封装：经 _base 按对象虚表分派到 VXTreeView_dataChanged；
     * roles=0 = 未指明/全部角色（对标模型发射侧缺省）。区间合法性/
     * 越界收敛由基类缺省槽统一处理（对标 Qt 无效区间语义）。 */
    XAbstractItemView_dataChanged_base(&self->m_base, topRow, leftCol,
                                       bottomRow, rightCol, 0);
}

/* ==================== 展开/收起动画（[B25 2026-11-27]） ====================
 * Qt 依据（qtreeview.cpp / qtreeview_p.h）：
 *   - `QTreeView::setAnimated`（:873-878）只置 `animationsEnabled`；本库
 *     `XTreeView_setAnimated` 同义，另在关闭时收口在途窗口（X 扩展）。
 *   - `QTreeViewPrivate::expand`（:3156-3190）：`if (emitSignal &&
 *     animationsEnabled) prepareAnimatedOperation(item, Forward)` →
 *     `layout(item)` **同步** → `emit expanded` → `beginAnimatedOperation()`。
 *   - `QTreeViewPrivate::collapse`（:3224-3268）同款（Backward）。
 *   - `prepareAnimatedOperation`（:3271-3291）：`top = coordinateForItem(item)
 *     + itemHeight(item)`，把 `rect.top() = top` 的区域抓成 before pixmap。
 *   - `beginAnimatedOperation`（:3293-3315）：Forward 时累加子项行高
 *     `h`；**`if (!rect.isEmpty())` 才 start()**（:3309）——即叶子/
 *     子带为空的行 Qt **不播**动画。
 *   - `drawAnimatedOperation`（:3317-3327）在 paintEvent（:1338-1339）里
 *     做前后两张 pixmap 的纵向滑动合成。
 *   - 缺省时长 250ms（qvariantanimation.cpp:152）、InOutQuad
 *     （qtreeview_p.h:84 `setEasingCurve(QEasingCurve::InOutQuad)`）。
 *
 * 本框架的登记差异：没有**绘制中途的区域级离屏快照合成**管线（paintEvent
 * 直接绘到目标图像；XWidget_grab/_2 是独立的整控件/区域重绘入口，不能在
 * paint 内当滚动带快照用），且可见行集是扁平的
 * （xtv_rowLevel 恒 0，未做 Qt 的 viewItems 扁平化）⇒ Qt 的动画带
 * （`sum(itemHeight(child))`）在本视图恒为空矩形，Qt 本尊因而**不会**
 * 对这些行播动画（:3312 空矩形短路）。按任务书「最小语义」口径，本库把
 * 展开/折叠在本视图的**唯一可见差异**——分支带指示器的竖笔画（`+`/`-`
 * 之差）——按同一 250ms/InOutQuad 插值；布局始终同步完成，不阻塞
 * （同 Qt 的 layout 先于 begin）。叶子行（无子条目）不启动动画，与 Qt
 * 的空带短路逐条一致。 */

/** @brief InOutQuad 缓动（输入/输出 0..1000）。
 *  @details 对齐 QEasingCurve::InOutQuad（qtreeview_p.h:84 选用该曲线）：
 *           t<0.5 ⇒ 2t²；否则 1-2(1-t)²（以千分比整数实现，端点精确 0/1000）。 */
static int xtv_easeInOutQuad(int t)
{
    if (t <= 0) return 0;
    if (t >= 1000) return 1000;
    if (t < 500) return (2 * t * t) / 1000;
    {
        int r = 1000 - t;
        return 1000 - (2 * r * r) / 1000;
    }
}

/** @brief 停动画帧定时器（幂等；对标 AnimatedOperation 停表）。 */
static void xtv_animStopTimer(XTreeView* self)
{
    if (!self || self->m_animTimerId == XTIMER_INVALID_ID) return;
    XObject_killTimer((XObject*)self, self->m_animTimerId);
    self->m_animTimerId = XTIMER_INVALID_ID;
}

/** @brief 收口动画窗口（清窗口状态；不改 m_expanded、不发信号）。
 *  @details 调用点：setAnimated(false)、reset()、copy/move 的实例状态
 *           收口、paint/定时器发现已到终态。 */
static void xtv_animCancel(XTreeView* self)
{
    if (!self) return;
    xtv_animStopTimer(self);
    self->m_animActive = false;
    self->m_animRow = -1;
    self->m_animIndicator = 0;
}

/** @brief 按墙钟推进动画到当前时刻（惰性；不依赖定时器触发次数）。
 *  @details 退出条件 = `elapsed >= duration`（Qt 的 QVariantAnimation
 *           currentTime 到 duration 即 finished → endAnimatedOperation）。
 *           终态值直接落在静止笔画上（展开=0 / 收起=1000），保证收口后
 *           与静态绘制逐像素一致。
 *           **时钟口径**：用 `XDateTime_currentMSecsSinceEpoch`（与
 *           XProgressDialog 的 elapsed 同口径）；Qt 用 QElapsedTimer 单调钟
 *           （qabstractanimation.cpp 的 currentTime 基于 elapsed）。系统时钟
 *           回拨时本实现把 elapsed 夹到 0（推进暂停最多一个窗口长度），
 *           不回退。
 *  @return true=仍在窗口内；false=已到终态（**不清 m_animActive**，由
 *          调用方决定收口时机——paint 与定时器共用本函数）。 */
static bool xtv_animAdvance(XTreeView* self)
{
    int64_t elapsed;
    int t;
    int eased;
    if (!self || !self->m_animActive) return false;
    elapsed = XDateTime_currentMSecsSinceEpoch() - self->m_animStartMs;
    if (elapsed < 0) elapsed = 0;
    if (self->m_animDurationMs == 0 ||
        elapsed >= (int64_t)self->m_animDurationMs) {
        self->m_animIndicator = self->m_animForward ? 0u : 1000u;
        return false;
    }
    t = (int)((elapsed * 1000) / (int64_t)self->m_animDurationMs);
    eased = xtv_easeInOutQuad(t);
    /* 展开：竖笔画 1000(全)→0(无)；收起：0→1000（Qt 的 Forward/Backward）。 */
    self->m_animIndicator =
        (uint16_t)(self->m_animForward ? (1000 - eased) : eased);
    return true;
}

/** @brief 该行的分支带指示器此刻是否可见（动画有无可见落点的判定）。
 *  @details 与 paintEvent 的指示器绘制门同源：rootIsDecorated ∧
 *           itemsExpandable ∧ 树列未隐藏 ∧ 行未隐藏 ∧ 模型报有子条目。
 *           不可见 ⇒ 不启动动画（= Qt `if (!rect.isEmpty())` :3312 的等价门：
 *           没有可见的展开/折叠差异就不播）。 */
static bool xtv_animRowVisible(XTreeView* self, int row)
{
    int treeCol;
    if (!self || row < 0) return false;
    if (!self->m_rootIsDecorated || !self->m_itemsExpandable) return false;
    if (XTreeView_isRowHidden(self, row)) return false;
    treeCol = xtv_treeColumn(self);
    if (treeCol < 0 || XTreeView_isColumnHidden(self, treeCol)) return false;
    return xtvw_rowHasChildren(self, row);
}

/** @brief 启动（或重启动）展开/收起动画。
 *  @details 对标 `prepareAnimatedOperation` + `beginAnimatedOperation`
 *           （qtreeview.cpp:3271-3315）。**布局已由调用方同步完成**
 *           （expand 的 `d->layout(item)` :3176；collapse 走 removeViewItems
 *           :3260 同步收口）⇒ 本函数不阻塞、不推迟
 *           状态翻转。重启动语义同 Qt（`animatedOperation.start()` 直接
 *           重启同一动画对象）：先停旧窗口，再从新方向的起始视觉值起算。
 *  @param self 目标视图。 @param row 被展开/收起的行。
 *  @param forward true=展开（Forward）/false=收起（Backward）。
 *  @note 只在 emitSignal 路径（expand/collapse/setExpanded/expandRecursively）
 *        调用；expandAll/collapseAll/expandToDepth **不调用**（Qt 同：
 *        expandAll 走 `d->layout(-1, true)`（:2744-2754），无动画）。 */
static void xtv_animStart(XTreeView* self, int row, bool forward)
{
    if (!self || !self->m_animated) return;      /* ★ 动画标志消费点（Qt :3168/:3244） */
    if (!xtv_animRowVisible(self, row)) return;   /* = Qt 空带短路 :3312 */
    xtv_animStopTimer(self);
    self->m_animActive = true;
    self->m_animForward = forward;
    self->m_animRow = (int16_t)row;
    self->m_animDurationMs = (uint16_t)XTREEVIEW_ANIM_DURATION_MS;
    self->m_animStartMs = XDateTime_currentMSecsSinceEpoch();
    /* 起算值 = 新方向的**起始视觉**：展开从「收起全笔画」起步，收起从
     * 「展开无笔画」起步（对应 Qt 的 before/after 两张快照）。 */
    self->m_animIndicator = forward ? 1000u : 0u;
    self->m_animTimerId = XObject_startTimer(
        (XObject*)self, (uint64_t)XTREEVIEW_ANIM_FRAME_MS,
        XTimerType_CoarseTimer);
    /* 定时器登记失败也不影响正确性：paint 会按墙钟惰性校正进度。 */
    XWidget_update((XWidget*)self);
}

/* ==================== 树展开族（对标 QTreeView） ==================== */

void XTreeView_expand(XTreeView* self, int row)
{
    if (!self || row < 0) return;
    xtv_refreshRowStates(self);
    if (row >= self->m_rowStateCount || !self->m_expanded) return;
    if (!self->m_expanded[row]) {
        self->m_expanded[row] = true;
        xtv_emitInt(self, (size_t)XTreeView_expanded_signal(self, row), row);
        /* [B25 2026-11-27] 动画在 emit 之后启动（Qt :3182-3186 的
         * beginAnimatedOperation 在 emit expanded 之后）；状态翻转保持
         * **同步**（Qt 的 layout(item) 在 emit 之前，:3176）。 */
        xtv_animStart(self, row, true);
        /* 对标 Qt QTreeView::expand：展开后视图重绘（此前仅改状态，程序化
         * expand 不重绘；键盘路径靠调用点补 update 才可见）。 */
        XWidget_update((XWidget*)self);
    }
}

void XTreeView_collapse(XTreeView* self, int row)
{
    if (!self || row < 0) return;
    xtv_refreshRowStates(self);
    if (row >= self->m_rowStateCount || !self->m_expanded) return;
    if (self->m_expanded[row]) {
        self->m_expanded[row] = false;
        xtv_emitInt(self, (size_t)XTreeView_collapsed_signal(self, row), row);
        /* [B25 2026-11-27] 收起动画在 emit 之后启动（Qt :3262-3266）。 */
        xtv_animStart(self, row, false);
        XWidget_update((XWidget*)self); /* 同 expand：状态变化即重绘。 */
    }
}

bool XTreeView_isExpanded(const XTreeView* self, int row)
{
    if (!self || !self->m_expanded || row < 0) return false;
    if (row >= self->m_rowStateCount) return false;
    return self->m_expanded[row];
}

void XTreeView_setExpanded(XTreeView* self, int row, bool expand)
{
    if (!self || row < 0) return;
    xtv_refreshRowStates(self);
    if (row >= self->m_rowStateCount || !self->m_expanded) return;
    if (expand && !self->m_expanded[row]) {
        self->m_expanded[row] = true;
        xtv_emitInt(self, (size_t)XTreeView_expanded_signal(self, row), row);
        xtv_animStart(self, row, true);   /* [B25] emitSignal 路径（Qt :3168）。 */
        /* [VIEWITEMS 2026-12-14] 展开态变化 ⇒ 镜像表刷新。 */
        xtv_refreshViewItems(self);
        XWidget_update((XWidget*)self);
    } else if (!expand && self->m_expanded[row]) {
        self->m_expanded[row] = false;
        xtv_emitInt(self, (size_t)XTreeView_collapsed_signal(self, row), row);
        xtv_animStart(self, row, false);  /* [B25] emitSignal 路径（Qt :3244）。 */
        /* [VIEWITEMS 2026-12-14] 展开态变化 ⇒ 镜像表刷新。 */
        xtv_refreshViewItems(self);
        XWidget_update((XWidget*)self);
    }
}

void XTreeView_expandAll(XTreeView* self)
{
    int i;
    if (!self) return;
    xtv_refreshRowStates(self);
    /* 对标 Qt expandAll：批量置位不逐行发射 expanded。 */
    for (i = 0; i < self->m_rowStateCount; ++i)
        self->m_expanded[i] = true;
    /* [VIEWITEMS 2026-12-14] 展开态变化 ⇒ 镜像表刷新（波2 起本处将
     * 变为子行插入的触发点）。 */
    xtv_refreshViewItems(self);
    XWidget_update((XWidget*)self);
}

void XTreeView_collapseAll(XTreeView* self)
{
    int i;
    if (!self) return;
    xtv_refreshRowStates(self);
    /* 对标 Qt 6.8 QTreeView::collapseAll（qtreeview.cpp:2809-2823）：
     *   `const QList<QModelIndex> oldexpanded = d->expandedIndexes();
     *    d->items.clearExpanded(); ... foreach (const QModelIndex &index,
     *    oldexpanded) emit collapsed(index);`
     *   ⇒ 对**原已展开**的每一项发 collapsed。此前本库批量置位**一个
     *   信号都不发**（注释还写「同 Qt」——与 Qt 相反）。
     *   注：Qt 的 expandAll 侧确实**不**逐行发 expanded
     *   （qtreeview.cpp:2794-2807 只置位）⇒ 两侧口径不对称是 Qt 本身的
     *   语义，不是笔误。 */
    for (i = 0; i < self->m_rowStateCount; ++i) {
        if (!self->m_expanded[i]) continue;
        self->m_expanded[i] = false;
        xtv_emitInt(self, (size_t)XTreeView_collapsed_signal(self, i), i);
    }
    /* [VIEWITEMS 2026-12-14] 展开态变化 ⇒ 镜像表刷新。 */
    xtv_refreshViewItems(self);
    XWidget_update((XWidget*)self);
}

void XTreeView_expandToDepth(XTreeView* self, int depth)
{
    int i;
    if (!self) return;
    xtv_refreshRowStates(self);
    /* 对标 Qt 6.8.3 qtreeview.cpp:2835-2874 QTreeView::expandToDepth：
     *   ① 先清空既有展开集（expandedIndexes.clear()）——比 depth 深的行
     *      由展开转为折叠（探针：nested expandAll→expandToDepth(1) 令
     *      孙级 G* 全部折叠）；
     *   ② 逐行按 `viewItems[i].level <= (uint)depth` 展开。Qt 的
     *      (uint) 强转把负 depth 变成极大无符号值 ⇒ depth<0 等价
     *      expandAll（探针 -1/-2 均全展开）；
     *   ③ **状态真正变化**才发 expanded/collapsed（Qt 按新旧集合差集
     *      发射；expandAll/collapseAll 则是批量置位不发射）。
     * 模型边界：本视图可见行 = 模型根级行，level 恒 0（见 xtv_rowLevel）
     *   ⇒ depth>=0 的可观察结果是展开全部行 —— 与 Qt 6.8.0 offscreen
     *   探针在**扁平模型**上的逐行结果一致（depth 0/1/2/-1/-2 全部 E）。
     *   本函数仍按 level<=depth 逐行判定，不做「忽略 depth 全展开」。 */
    for (i = 0; i < self->m_rowStateCount; ++i) {
        int level = xtv_rowLevel(self, i);
        bool want = (depth < 0) || (level <= depth);
        if (want && !self->m_expanded[i]) {
            self->m_expanded[i] = true;
            xtv_emitInt(self, (size_t)XTreeView_expanded_signal(self, i), i);
        } else if (!want && self->m_expanded[i]) {
            self->m_expanded[i] = false;
            xtv_emitInt(self, (size_t)XTreeView_collapsed_signal(self, i), i);
        }
    }
    XWidget_update((XWidget*)self);
}

void XTreeView_expandRecursively(XTreeView* self, int row)
{
    if (!self) return;
    /* 对标 Qt 6.8.3 qtreeview.cpp:2768-2800 QTreeView::expandRecursively
     * （本库入口缺 Qt 的 depth 形参，按 Qt 缺省 depth=-1 = 展开该索引及
     * 全部后代）：
     *   ① 先 expand(row)（状态变化才发射 expanded）；
     *   ② 再逐个后代 storeExpanded；本视图可见行无后代（xtv_rowLevel 注
     *      的模型边界）⇒ 等效「只展开该行」。
     * Qt 6.8.0 探针：扁平模型 expandRecursively(row) 只置该行 E，其余
     * 行保持 c —— 旧实现收敛为 expandAll 是可观察偏差，已纠正。 */
    XTreeView_expand(self, row);
}

/* ==================== 索引导航族（对标 QTreeView indexAbove/indexBelow） ==================== */

int XTreeView_indexAbove(const XTreeView* self, int row)
{
    if (!self || row < 0) return -1;
    if (row >= xtv_visibleRows(self)) return -1;
    /* 平铺模型：上方即平铺行序的 row-1（首行无上行，返回 -1）。
     * 〔VIEWITEMS 波2〕可见行序 = viewItems 序（子行按展开插入）。 */
    return row - 1;
}

int XTreeView_indexBelow(const XTreeView* self, int row)
{
    if (!self || row < 0) return -1;
    if (row + 1 >= xtv_visibleRows(self)) return -1;
    /* 平铺模型：下方即平铺行序的 row+1（末行无下行，返回 -1）。
     * 〔VIEWITEMS 波2〕可见行序 = viewItems 序。 */
    return row + 1;
}

void XTreeView_setExpandsOnDoubleClick(XTreeView* self, bool enable)
{
    if (self) self->m_expandsOnDoubleClick = enable;
}

bool XTreeView_expandsOnDoubleClick(const XTreeView* self)
{ return self ? self->m_expandsOnDoubleClick : true; }

void XTreeView_setItemsExpandable(XTreeView* self, bool enable)
{
    if (self) {
        self->m_itemsExpandable = enable;
        XWidget_update((XWidget*)self);
    }
}

bool XTreeView_itemsExpandable(const XTreeView* self)
{ return self ? self->m_itemsExpandable : true; }

void XTreeView_setRootIsDecorated(XTreeView* self, bool show)
{
    if (self) {
        self->m_rootIsDecorated = show;
        XWidget_update((XWidget*)self);
    }
}

bool XTreeView_rootIsDecorated(const XTreeView* self)
{ return self ? self->m_rootIsDecorated : true; }

void XTreeView_setSortingEnabled(XTreeView* self, bool enable)
{
    XHeaderView* hh;
    if (!self) return;
    hh = XTreeView_header(self);
    /* Qt（qtreeview.cpp:837-838）：指示器显隐与段可点击随开关。 */
    if (hh) {
        XHeaderView_setSortIndicatorShown(hh, enable);
        XHeaderView_setSectionsClickable(hh, enable);
    }
    /* Qt（:839-840）：换接线前先断开旧的 sortIndicatorChanged 接线；
     * 本库每次都先断再按 enable 接，避免重复连接（Qt 用 UniqueConnection）。 */
    if (hh)
        XObject_disconnect((XObject*)hh,
                           XSignal(XHeaderView_sortIndicatorChanged_signal),
                           (XObject*)self, xtv_headerSortIndicatorChangedSlot);
    if (enable) {
        /* Qt（:841-847 源注释）：sortByColumn 必须在接线与置位之前调用，
         * 否则 setSortIndicator 同值早退时不会排模型。此时 sortingEnabled
         * 仍为旧值 false ⇒ sortByColumn 走 force-sort 分支立即排模型。 */
        XTreeView_sortByColumn(self, hh ? XHeaderView_sortIndicatorSection(hh) : -1,
                               hh ? XHeaderView_sortIndicatorOrder(hh) : 0);
        if (hh)
            XObject_connect((XObject*)hh,
                            XSignal(XHeaderView_sortIndicatorChanged_signal),
                            (XObject*)self, xtv_headerSortIndicatorChangedSlot,
                            XConnectionType_Direct);
    }
    /* Qt（:851）：最后置位。 */
    self->m_sortingEnabled = enable;
}

bool XTreeView_isSortingEnabled(const XTreeView* self)
{ return self ? self->m_sortingEnabled : false; }

void XTreeView_setUniformRowHeights(XTreeView* self, bool uniform)
{
    if (!self || self->m_uniformRowHeights == uniform) return;
    self->m_uniformRowHeights = uniform;
    xtv_autoHeightsInvalidate(self); /* [B18] 开关改变行的有效高。 */
    /* 对标 QTreeView::setUniformRowHeights 的 doDelayedItemsLayout：行高
     * 口径变化即重绘（wrap 自适应被旁路/恢复）。 */
    XWidget_update((XWidget*)self);
}

bool XTreeView_uniformRowHeights(const XTreeView* self)
{ return self ? self->m_uniformRowHeights : false; }

/* ==================== 列状态族（对标 QTreeView/QTreeWidget） ==================== */

void XTreeView_setColumnHidden(XTreeView* self, int column, bool hide)
{
    int need;
    if (!self || column < 0) return;
    /* 对标 Qt QTreeView::hideColumn/showColumn（qtreeview.cpp:524-529）：
     * `if (column < 0 || column >= d->header->count()) return;` ⇒ **越界列
     * 直接拒绝**（不记入列状态表）。此前本库越界列会「扩表后落位」被记成
     * 隐藏 ⇒ 与 Qt 相反，且 isColumnHidden 越界读回 true（Qt 为 false，
     * qtreeview.cpp:515-518）。 */
    if (column >= xtv_modelCols(self)) return;
    need = xtv_modelCols(self);
    if (column + 1 > need) need = column + 1;
    xtv_syncColumnStates(self, need);
    if (column >= self->m_columnStateCount || !self->m_columnHidden) return;
    if (self->m_columnHidden[column] != hide) {
        self->m_columnHidden[column] = hide;
        /* [B18] 可见列集合变化 ⇒ 换行测高的列宽/可用宽口径变了。 */
        xtv_autoHeightsInvalidate(self);
        XWidget_update((XWidget*)self);
    }
}

bool XTreeView_isColumnHidden(const XTreeView* self, int column)
{
    if (!self || !self->m_columnHidden || column < 0) return false;
    /* 越界列读回 false（Qt：qtreeview.cpp:515-518 `if (column < 0 ||
     * column >= d->header->count()) return false;`）。 */
    if (column >= xtv_modelCols((XTreeView*)self)) return false;
    if (column >= self->m_columnStateCount) return false;
    return self->m_columnHidden[column];
}

void XTreeView_setColumnWidth(XTreeView* self, int column, int width)
{
    int need;
    int oldWidth;
    if (!self || column < 0 || width < 0) return;
    need = xtv_modelCols(self);
    if (column + 1 > need) need = column + 1;
    xtv_syncColumnStates(self, need);
    if (column >= self->m_columnStateCount || !self->m_columnWidths) return;
    oldWidth = self->m_columnWidths[column];
    if (oldWidth != width) {
        self->m_columnWidths[column] = width;
        /* [B18] 列宽变化 ⇒ 换行可用宽变化，测高缓存整体失效。 */
        xtv_autoHeightsInvalidate(self);
        /* 对标 Qt QTreeView::columnResized 槽（qtreeview.h 受保护槽，
         * qheaderview sectionResized 驱动；本实现列宽由视图自持，以
         * setColumnWidth 实际变化为发射点）。 */
        xtv_emitInt3(self,
                     (size_t)XTreeView_columnResized_signal(self, column,
                                                            oldWidth, width),
                     column, oldWidth, width);
        XWidget_update((XWidget*)self);
    }
}

int XTreeView_columnWidth(const XTreeView* self, int column)
{
    if (!self || !self->m_columnWidths || column < 0) return 0;
    if (column >= self->m_columnStateCount) return 0;
    return self->m_columnWidths[column];
}

void XTreeView_hideColumn(XTreeView* self, int column)
{ XTreeView_setColumnHidden(self, column, true); }

void XTreeView_showColumn(XTreeView* self, int column)
{ XTreeView_setColumnHidden(self, column, false); }

/** @brief 测量指定列采样窗内可见行文本的最大像素宽（P0-72；移植同族先例
 *         XTableView 的 xtv_measureColumnTextWidth：跳过隐藏行 +
 *         XPainter_textWidth）。
 * @param self 目标视图。
 * @param column 列号。
 * @param startRow 采样首行（含）。
 * @param endRow 采样末行（含）。
 * @param cap 采样行数上限（>0 生效，对标 resizeContentsPrecision 截 N；
 *            <=0 不截）。
 * @return 最大文本宽（空文本行按 0 计）；无模型或列号越界返回 -1。
 * @note 测算源与绘制源同源：基类绘制与桥模型同走
 *       XAbstractItemModel_data_2（XTreeWidget 条目文本亦同步进桥模型）。
 *       [L4876] 采样窗/上限与委托 SizeHint 循环共用同一套三档精度语义
 *       （Qt 的 sizeHintForColumn 是**同一个**带 maximumProcessRows 的
 *       循环：文本宽经委托 sizeHint 取得，本库拆成两条循环 ⇒ 窗口必须
 *       同源，否则精度档只在委托侧生效、文本侧仍旧全量）。 */
static int xtv_measureColumnTextWidth(const XTreeView* self, int column,
                                      int startRow, int endRow, int cap)
{
    XAbstractItemModel* model;
    XFont font;
    int row;
    int processed = 0;
    int maxW = 0;
    if (!self) return -1;
    model = self->m_base.m_model;
    if (!model || column < 0 || column >= xtv_modelCols(self)) return -1;
    if (startRow < 0) startRow = 0;
    font = XWidget_font((const XWidget*)self);
    for (row = startRow; row <= endRow; ++row) {
        const char* text;
        int w;
        if (XTreeView_isRowHidden(self, row))
            continue; /* 隐藏行占高 0：不参与宽度测算（对标 Qt）。 */
        ++processed;
        /* 〔SP-03〕可见行 → 根下子索引后取角色文本。
         * 〔VIEWITEMS 波2〕取数走 viewItems 索引。 */
        text = xtv_visibleItemText(self, row, column,
                                   XItemDataRole_DisplayRole);
        if (!text || !text[0]) continue;
        w = XPainter_textWidth(&font, text);
        if (w > maxW) maxW = w;
        if (cap > 0 && processed >= cap) break; /* [L4876] 截 N。 */
    }
    XClassDeinit((XClass*)&font);
    return maxW;
}

/** @brief resizeColumnToContents 精度==0 档的视口窗行界（[L4876 对齐]）。
 *  @details 对标 QTreeView::sizeHintForColumn 的 ==0 分支
 *           （qtreeview.cpp:2955-2961 实文）：
 *             `start = qMax(0, end - 1);
 *              int remainingHeight = viewport()->height();
 *              while (start > 0 && remainingHeight > 0) {
 *                  remainingHeight -= d->itemHeight(start);
 *                  --start; }`
 *           ——采样起点**自视口底（最后可见项）按 itemHeight 向上累退**，
 *           消费完视口高为止（Qt 的 viewItems 已扁平化、无隐藏行；本库
 *           隐藏行不占带 ⇒ 累退时跳过，与 paint/indexAt 的行带几何同源）。
 *           布局同 paintEvent（表头带 − 滚动偏移起排）。输出含端点的
 *           [startRow,endRow]；无可见行时 startRow > endRow ⇒ 采样空。
 *           [L4881 2026-12-10] >0 档复用本函数取 outEnd（最后可见行，
 *           对标 ：2949-2950 firstVisibleItem/lastVisibleItem 的可视窗
 *           底界；无可见行 outEnd=-1 ⇒ 调用方回落最后行），outStart
 *           忽略（==0 档专用的向上累退结果）。
 */
static void xtv_resizeViewportRows(const XTreeView* self, int rows,
                                   int* outStart, int* outEnd)
{
    int headerH = self->m_headerHidden ? 0 : XTREEVIEW_HEADER_H;
    /* 内容坐标预算：行带视口 y = headerH − scrollOffset + Σ高 ⇒ 最后一行
     * 可见 ⇔ Σ高 < widgetH − headerH **+ scrollOffset**（滚动越多露出
     * 内容越多；滚动 0 时与 widgetH−headerH 同值）。 */
    int viewH = XWidget_height((const XWidget*)self) - headerH +
                xtvw_scrollOffsetY(self);
    int y = 0;
    int end = -1;
    int r;
    int start;
    int remaining;
    *outStart = rows;
    *outEnd = -1;
    if (viewH <= 0) return;
    /* 逐行（隐藏行不占带）找视口内的最后一行。 */
    for (r = 0; r < rows; ++r) {
        int rh;
        if (XTreeView_isRowHidden(self, r)) continue;
        rh = xtv_rowHeightAt((XTreeView*)self, r);
        if (rh <= 0) continue;
        if (y >= viewH) break; /* 行顶越过视口底 ⇒ 本行起后续不可见。 */
        end = r;
        y += rh;
    }
    if (end < 0) return;
    /* 自最后可见行的上一行起向上累退消费视口高（Qt :2956 起步 end-1）。 */
    start = (end > 0) ? end - 1 : 0;
    remaining = viewH;
    while (start > 0 && remaining > 0) {
        int rh;
        if (XTreeView_isRowHidden(self, start)) {
            --start; /* 隐藏行不占带：不消费视口高（同 viewItems 无隐藏行）。 */
            continue;
        }
        rh = xtv_rowHeightAt((XTreeView*)self, start);
        remaining -= (rh > 0 ? rh : 0);
        --start;
    }
    *outStart = start;
    *outEnd = end;
}

void XTreeView_resizeColumnToContents(XTreeView* self, int column)
{
    XHeaderView* hh;
    int content;
    int leftOffset;
    int width;
    int headerW;
    int startRow;
    int endRow;
    if (!self) return;
    /* 行数变化生效入口：先同步行隐藏状态表再跳过隐藏行测算（同
     * VXTreeView_indexAt 的前置口径）。 */
    xtv_refreshRowStates(self);
    /* [L4876] 精度与采样窗先行（文本测算与委托循环共用同一窗，见下）。 */
    hh = XTreeView_header(self);
    {
        XAbstractItemModel* model0 = self->m_base.m_model;
        int rows0 = model0 ? xtv_modelRows(self) : 0;
        int precision0 = hh ? XHeaderView_resizeContentsPrecision(hh)
                            : XTREEVIEW_RESIZE_CONTENTS_PRECISION;
        startRow = 0;
        endRow = rows0 - 1;
        if (precision0 == 0)
            xtv_resizeViewportRows(self, rows0, &startRow, &endRow);
        else if (precision0 > 0) {
            /* [L4881 2026-12-10] >0 档窗口锚定（对标 qtreeview.cpp:2949-2963
             * 实文）：Qt 先取可视窗 `start = d->firstVisibleItem(&offset);
             * end = d->lastVisibleItem(start, offset);`（:2949-2950），可视窗
             * 触底或无可见（:2951 `if (start < 0 || end < 0 ||
             * end == viewItems.size() - 1)`）时
             * `end = viewItems.size() - 1; ... start = qMax(0, end -
             * maximumProcessRows);`（:2952-2963）。本库统一锚**最后可见行**
             * （无可见行回落最后行——即 :2951 两支的并集；可视窗行界几何
             * 复用 xtv_resizeViewportRows 的逐行带扫描）：
             * `endRow = 最后可见行; startRow = qMax(0, endRow - N)`。
             * 主循环（:2969-2978）自 start 向下、:2976
             * `rowsProcessed == maximumProcessRows` 收口 ⇒ 实测集
             * [end-N, end-1]，与 Qt 主循环逐行一致（文本测算与下方委托
             * 循环共用同一 startRow/endRow 窗）。
             * **登记（第二步未做）**：Qt 可视窗未触底时以可视窗为锚，再
             * 上/下**交替扩展**补足 N 行（:2980-3013 while 循环）——本库
             * 未做：最后可见行之下的行在 >0 档不被采样。 */
            int vsRow = 0;
            int veRow = -1;
            xtv_resizeViewportRows(self, rows0, &vsRow, &veRow);
            endRow = (veRow >= 0) ? veRow : rows0 - 1;
            startRow = endRow - precision0;
            if (startRow < 0) startRow = 0;
        }
        content = xtv_measureColumnTextWidth(self, column, startRow, endRow,
                                             precision0);
    }
    if (content < 0) return;
    /* [Qt 对齐 2026-11-22] 委托 SizeHint 参与取最大：Qt 的
     * `sizeHintForColumn`（QTreeView 未覆写 ⇒ 走 QAbstractItemView::
     * sizeHintForColumn，qabstractitemview.cpp:3208-3229）逐行问
     * `delegate->sizeHint(option, index)` 取最大宽。本视图的自绘文本不走
     * 委托，但委托仍是**视图内容尺寸的权威**（XTableView.c 的 §B5 同款
     * 先例：wordWrap 测高同样经 XItemDelegate_sizeHint_base）。缺省委托对
     * 同一模型 DisplayRole 文本 + 同一视图字体测宽（XItemDelegate.c 的
     * xiid_itemDisplayText / xiid_optionFont 兜底）⇒ 与上方文本测算同值，
     * 对既有像素零影响；自定义委托返回更大的宽时按 Qt 口径参与列宽。隐藏
     * 行跳过（与上方文本测算同口径）。
     * [L4876 2026-12-01] 精度三档真消费（qtreeview.cpp:2946 实文
     * `maximumProcessRows = d->header->resizeContentsPrecision()`，缺省
     * 1000 来自 QHeaderView 构造，qheaderview_p.h:78；此前本函数写死
     * 1000 不读表头配置，与同库 XHeaderView 已真消费该配置
     * （xhv_rtcScanCap :1960-1970，其注释自引 qtreeview.cpp:2946-2986
     * 同款）形成两口径，旧注释「Qt 的树视图路径本身不截断」与
     * :2946 实文相反，一并订正）：
     *   -1 ⇒ 不截断（:2953-2954 start=0 全量采样）；
     *   >0 ⇒ 窗锚最后可见行（[L4881 2026-12-10] qtreeview.cpp:2949-2963
     *         实文：可视窗触底/无可见时 end=viewItems.size()-1、
     *         start=qMax(0,end-N)；本库 end=最后可见行（无可见回落最后
     *         行）、start=max(0,end-N)，:2976 rowsProcessed==N 收口 ⇒
     *         实测集 [end-N,end-1] 与 Qt 主循环逐行一致。Qt 可视窗未触
     *         底时的上/下交替扩展（:2980-3013）本库未做——登记第二步，
     *         最后可见行之下的行 >0 档不采样；旧口径「自首行起采样 N 行」
     *         已废）；
     *   ==0 ⇒ 视口窗采样（:2955-2961，xtv_resizeViewportRows：自视口底
     *         向上累退，plan 订正方向「自视口底向上」而非自顶向下）。
     * 同文件 :580/:666/:807 的同名宏属**行高/role 签名**路径（Qt 行高
     * 路径 sizeHintForRow 不消费 resizeContentsPrecision，
     * qabstractitemview.cpp 全文无 maximumProcessRows 命中）⇒ 登记不改，
     * 写死 1000 仅作逐列枚举的防御上限保留。 */
    /* hh 已在函数头取（[L4876] 精度读取前置：文本测算与委托循环共用）。
     * [L4876] 文本测算循环与委托 SizeHint 循环同窗同限：Qt 的
     * sizeHintForColumn 是**同一个**带 maximumProcessRows 的循环
     * （qtreeview.cpp:2969-2978，文本宽经 widthHintForIndex→委托取得），
     * 本库拆成两条循环 ⇒ 上方 xtv_measureColumnTextWidth 已按同一
     * startRow/endRow/precision 采样，此处不再重复传窗。 */
    {
        XAbstractItemModel* model = self->m_base.m_model;
        XAbstractItemView* view = &self->m_base;
        /* 〔view-root〕resizeColumnToContents 按根下有效维度枚举。
         * 〔VIEWITEMS 波2〕枚举可见行（子行文本宽度计入）。 */
        int rows = model ? xtv_visibleRows(self) : 0;
        int cols = model ? xtv_modelCols(self) : 0;
        int autoShare = xtv_autoColumnShare(self, cols);
        int r;
        int processed = 0;
        int precision = hh ? XHeaderView_resizeContentsPrecision(hh)
                           : XTREEVIEW_RESIZE_CONTENTS_PRECISION;
        for (r = startRow; r <= endRow; ++r) {
            XItemDelegate* d;
            if (XTreeView_isRowHidden(self, r)) continue;
            ++processed;
            d = XAbstractItemView_resolveDelegate(view, r, column);
            if (d) {
                XStyleOptionViewItem opt;
                XSize sh;
                /* 第二参 = 「本次绘制针对哪个元素」→ m_type 必须传
                 * XStyleCE_ItemViewItem（传 0 会落成 XStylePE_Frame）。 */
                XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
                opt.m_base.m_rect = (XRect){
                    0, 0, xtv_columnEffectiveWidth(self, column, autoShare),
                    xtv_rowHeightAt(self, r) };
                sh = XItemDelegate_sizeHint_base(d, &opt, view, r, column);
                if (sh.width > content) content = sh.width;
            }
            if (precision > 0 && processed >= precision) break; /* :2976 */
        }
    }
    /* 内容左缘与绘制同源（setTreePosition 消费点③）：**树列** =
     * indentation + 12（展开控件列 + 文本起点，paintEvent 的 textX 同式）；
     * 其余列 = 4（派生列带内文本起点）。
     * 右内边距 4 与绘制 elide 可用宽（r.width - textX - 4）同源。 */
    leftOffset = (column == xtv_treeColumn(self))
                     ? ((self->m_indentation > 0 ? self->m_indentation : 0) +
                        12)
                     : 4;
    width = content + leftOffset + 4;
    /* [Qt 对齐 2026-11-22] 表头侧取最大。Qt QTreeView::resizeColumnToContents
     * （qtreeview.cpp:2652-2660）原文：
     *   `d->executePostedLayout();
     *    if (column < 0 || column >= d->header->count()) return;
     *    int contents = sizeHintForColumn(column);
     *    int header = d->header->isHidden() ? 0 : d->header->sectionSizeHint(column);
     *    d->header->resizeSection(column, qMax(contents, header));`
     * 本库表头对象**恒隐藏**（表头带由视图自绘，见 XTreeView_init），Qt 的
     * `header->isHidden()` 在语义上对应「表头带是否绘制」⇒ 以
     * m_headerHidden 作等价门。XHeaderView_sectionSizeHint（对标
     * qheaderview.cpp:527-541）已把表头文本经样式 CT_HeaderSection 测算
     * （含排序指示器/左右边距）并钳制到 [minimumSectionSize,
     * maximumSectionSize]，本层不重算表头文本。越界/无模型返回 -1，隐藏段
     * 返回 0，均被「取最大」的自然语义忽略。 */
    /* hh 已在上方采样循环前取（[L4876] 精度读取前置）。 */
    /* 段数惰性对齐：XHeaderView 只接 headerDataChanged/modelReset，模型
     * columnsInserted/Removed 不驱动段重建（本库表头不挂视图信号链）⇒
     * 消费点用 xtv_bindHeaderModel 兜一次（模型同值早退，无信号风暴）。
     * Qt 的 header 段数恒等于模型列数，sectionSizeHint 才对得上列号。 */
    xtv_bindHeaderModel(self, hh, self->m_base.m_model);
    headerW = (!self->m_headerHidden && hh)
                  ? XHeaderView_sectionSizeHint(hh, column)
                  : 0;
    if (headerW > width) width = headerW;
    /* [Qt 对齐 2026-11-22] 最小段宽钳制：QHeaderView::resizeSection
     * （qheaderview.cpp:822-830）`if (size > 0) size = qBound(
     * minimumSectionSize(), size, maximumSectionSize());`。表头侧 hint 已
     * 自带同一钳制；内容侧可能更窄（空文本列），这里按表头对象的下限再
     * 兜一次（上限 1048575 不会触及）。表头缺失时保持内容宽不变。 */
    if (width > 0 && hh) {
        int minW = XHeaderView_minimumSectionSize(hh);
        if (width < minW) width = minW;
    }
    XTreeView_setColumnWidth(self, column, width);
    XWidget_update((XWidget*)self);
}

/* ==================== 排序族（对标 QTreeView） ==================== */

/** @brief 排序本体（对标 Qt QTreeViewPrivate::sortIndicatorChanged，
 *         qtreeview.cpp:4079-4082 的 model->sort(column, order)）。
 *         XTreeView 无派生排序覆写槽（Qt 该槽在 private 类，本库收敛为
 *         视图内部函数）⇒ 直接排桥模型；XTreeWidget 的条目文本由
 *         dataChanged 桥同步，模型整行重排后绘制取数同源，行序随之更新。 */
static void xtv_dispatchSortSlot(XTreeView* self, int column, int order)
{
    if (!self) return;
    if (self->m_base.m_model)
        XAbstractItemModel_sort(self->m_base.m_model, column, order);
}

/** @brief 表头 sortIndicatorChanged → 排序本体（Qt 点击表头改指示器后
 *         setSortingEnabled 接的槽；列号取载荷，方向取表头当前值——此时
 *         表头字段已由 XHeaderView_setSortIndicator 先写后发）。
 *         order 从表头读、不取载荷：本库信号载荷是双值但 XVarList 槽统一
 *         收单值，与 XTableView 同族口径（XTableView.c xtv_headerSortIndicatorChangedSlot）。 */
static void xtv_headerSortIndicatorChangedSlot(XObject* receiver,
                                               XVarList* args)
{
    XTreeView* self = (XTreeView*)receiver;
    XHeaderView* hh;
    int column = -1;
    int order = 0;
    if (!self) return;
    if (args) {
        XVarList_args_1(args, int, c_);
        column = c_;
    }
    if (column < -1) return;
    hh = XTreeView_header(self);
    if (hh) order = XHeaderView_sortIndicatorOrder(hh);
    /* 指示器已就位 ⇒ 若本函数由 sortByColumn 的 setSortIndicator 回调，
     * 该处 will 已排过一次；同值重复 sort 无害（稳定排序 + 布局信号），
     * 且 Qt 走的就是这条信号路径。 */
    xtv_dispatchSortSlot(self, column, order);
    self->m_sortColumn = (int16_t)(column > 0x7FFF ? 0x7FFF :
                                   (column < -1 ? -1 : column));
    self->m_sortOrder = (int16_t)(order ? 1 : 0);
}

void XTreeView_sortByColumn(XTreeView* self, int column, int order)
{
    XHeaderView* hh;
    if (!self || column < -1) return;
    hh = XTreeView_header(self);
    /* Qt（qtreeview.cpp:2679-2680）：先落表头指示器（改变指示段会发
     * sortIndicatorChanged ⇒ 由 setSortingEnabled 的接线触发排序；同值
     * 早退不发）。**不可**在此按 m_sortColumn/m_sortOrder 同值早退：
     * Qt 同段同序时仍可能要 force-sort（指示器早退 ⇒ 信号不发）。 */
    if (hh) XHeaderView_setSortIndicator(hh, column, order);
    /* Qt（:2682-2685）：排序未使能，或指示段与入参同段同序（说明
     * setSortIndicator 早退、不会发信号）时立即排模型。 */
    if (!self->m_sortingEnabled ||
        (hh && XHeaderView_sortIndicatorSection(hh) == column &&
         XHeaderView_sortIndicatorOrder(hh) == order))
        xtv_dispatchSortSlot(self, column, order);
    self->m_sortColumn = (int16_t)(column > 0x7FFF ? 0x7FFF : column);
    self->m_sortOrder = (int16_t)(order ? 1 : 0);
    XWidget_update((XWidget*)self);
}

/* 注：排序状态读取 = XHeaderView_sortIndicatorSection/Order(
 *   XTreeView_header(tv))（2026-11-13 P2-34/35 删除视图侧读数口，
 * 与 Qt 一致由表头承载）。 */

/* ==================== 滚动偏移（对标 QTreeView 视口滚动） ==================== */

/** @brief 读取垂直滚动偏移（视口原点在内容坐标中的 y）。 */
static int xtvw_scrollOffsetY(const XTreeView* tv)
{
    XScrollBar* vsb = XAbstractScrollArea_verticalScrollBar(
        (const XAbstractScrollArea*)&tv->m_base);
    return vsb ? XScrollBar_value(vsb) : 0;
}

/** @brief 按内容高度维护垂直滚动条范围（值变化才写）。 */
static void xtvw_updateScrollRange(XTreeView* tv)
{
    XAbstractItemModel* model = tv->m_base.m_model;
    XScrollBar* vsb = XAbstractScrollArea_verticalScrollBar(
        (const XAbstractScrollArea*)&tv->m_base);
    /* 〔view-root〕滚动范围按根下有效行数（Qt 滚动范围即 root 子树高）。
     * 〔VIEWITEMS 波2〕= 可见行数（含展开子行）。 */
    int rows = model ? xtv_visibleRows(tv) : 0;
    int viewH = XWidget_height((XWidget*)tv);
    int contentH = (tv->m_headerHidden ? 0 : XTREEVIEW_HEADER_H);
    int row;
    /* [B18 2026-11-20] 内容高逐行累计（wordWrap 自适应行高；wrap=false 时
     * 与旧式 rows×统一行高逐像素一致）。隐藏行占高 0（与绘制/indexAt 同
     * 一可见行集合；旧实现把隐藏行也计入内容高，滚动范围偏大）。 */
    for (row = 0; row < rows; ++row) {
        if (XTreeView_isRowHidden(tv, row)) continue;
        contentH += xtv_rowHeightAt(tv, row);
    }
    {
        int vMax = contentH > viewH ? contentH - viewH : 0;
        if (vsb && XScrollBar_maximum(vsb) != vMax)
            XScrollBar_setRange(vsb, 0, vMax);
    }
}

/** @brief 条目布局虚槽（对标 QTreeView::doItemsLayout，qtreeview.cpp:2160-2185）。
 *  @details Qt 6.8 原文：
 *           ```cpp
 *           void QTreeView::doItemsLayout()
 *           {
 *               Q_D(QTreeView);
 *               if (d->hasRemovedItems) { ...清 expandedIndexes/hiddenIndexes 失效项... }
 *               d->viewItems.clear(); // prepare for new layout
 *               QModelIndex parent = d->root;
 *               if (d->model->hasChildren(parent)) {
 *                   d->layout(-1);
 *               }
 *               QAbstractItemView::doItemsLayout();
 *               d->header->doItemsLayout();
 *               d->updateAccessibility();
 *           }
 *           ```
 *           本库无 `viewItems` 扁平缓存：条目几何全部**惰性计算**
 *           （paintEvent/indexAt/visualRect 按模型行 + 展开/隐藏表逐行
 *           累加行高），故 Qt 的「清缓存 + 重排 → 基类布局」在此等价于
 *           「基类布局 + 按当前几何重算滚动范围」。Qt 开头对
 *           expandedIndexes/hiddenIndexes 的**失效索引清理**同样不适用：
 *           本库行级状态是 bool 平行表（按模型行数经 xtv_refreshRowStates
 *           同步），不存在可失效的 QPersistentModelIndex。
 *           `d->header->doItemsLayout()` 照调（XHeaderView_doItemsLayout =
 *           initializeSections + 基类布局，qheaderview.cpp:1665-1669），
 *           让表头段数紧跟模型列数；表头对象恒隐藏，不产生可见像素。
 *  @note 仅**裸 XTreeView** 自管滚动范围：派生宿主 XTreeWidget 有自己
 *        的条目树几何（展开子树/逐条目 wrap 行高）与绘制，基类的「模型
 *        行 × 统一行高」口径对不上——两套引擎同时写范围会互相覆盖（同
 *        VXTableView_doItemsLayout 的 xtv_isBareTableView 类表闸口径）。
 *  @note 〔2026-11-28 view-root〕根消费落点：本视图**不覆写**
 *        EXAbstractItemView_SetRootIndex（Qt QTreeView::setRootIndex
 *        qtreeview.cpp:223-228 = `d->header->setRootIndex(index)` + 基类）。
 *        基类缺省已含归属校验 + 存根 + 当前索引收敛 + 全量 doItemsLayout
 *        （本覆写随后重算滚动范围，行数按 xtv_modelRows = 根下有效行数）；
 *        Qt 的表头转发一步**无框架对应物**——XHeaderView 无根承载（该头
 *        不在本波文件面，xtv_bindHeaderModel 段数仍按模型全列，缺省恒
 *        隐藏不产生可见像素），属已记录的有界差异。行级展开探测
 *        （xtvw_rowHasChildren）已改为按根父级解析。
 */
static void VXTreeView_doItemsLayout(XAbstractItemView* view)
{
    XTreeView* self = (XTreeView*)view;
    if (!self) return;
    /* [VIEWITEMS 波2] 布局入口 = viewItems 重建点（Qt doItemsLayout 即
     * layout(root) 重建 viewItems 同位；消费侧 xtv_visibleRows 惰性保证
     * 依赖本处置脏）。 */
    self->m_viewItemsDirty = true;
    xtv_ensureViewItems(self);
    XClass_Parent(XAbstractItemView, EXAbstractItemView_DoItemsLayout,
                  void (*)(XAbstractItemView*))(view);
    /* Qt `d->header->doItemsLayout()`（qheaderview.cpp:1665-1669 =
     * initializeSections + 基类布局）：表头段数随模型列数重建。内建缺省
     * 表头恒隐藏，这里只是段状态/测宽的同步（不产生可见像素）。 */
    if (self->m_header)
        XHeaderView_doItemsLayout(self->m_header);
    if (xtv_isBareTreeView(self))
        xtvw_updateScrollRange(self);
}

/* ==================== 几何查询族（行高/列宽反推，同 indexAt 口径） ====================
 * 注：rowAt 已删（2026-11-13 P2-36）：行命中统一走
 * XAbstractItemView_indexAt_base(&tv->m_base, x, y, &row, &col)（模型索引
 * 口径，含模型行界校验与隐藏行剔除，比旧 rowAt 的无界除法更严）。 */

int XTreeView_columnAt(const XTreeView* self, int x)
{
    int cols;
    int autoShare;
    int cursor;
    int c;
    if (!self || x < 0) return -1;
    cols = xtv_modelCols(self);
    if (cols <= 0) return -1;
    autoShare = xtv_autoColumnShare(self, cols);
    cursor = 0;
    for (c = 0; c < cols; ++c) {
        int w;
        if (XTreeView_isColumnHidden(self, c)) continue;
        w = xtv_columnEffectiveWidth(self, c, autoShare);
        if (x >= cursor && x < cursor + w) return c;
        cursor += w;
    }
    return -1;
}

XRect XTreeView_visualRect(const XTreeView* self, int row, int column)
{
    XRect r;
    int cols;
    int autoShare;
    int x;
    int c;
    r.x = 0;
    r.y = 0;
    r.width = 0;
    r.height = 0;
    if (!self || row < 0 || column < 0) return r;
    cols = xtv_modelCols(self);
    if (column >= cols) return r;
    if (XTreeView_isColumnHidden(self, column)) return r;
    autoShare = xtv_autoColumnShare(self, cols);
    x = 0;
    for (c = 0; c < column; ++c) {
        if (XTreeView_isColumnHidden(self, c)) continue;
        x += xtv_columnEffectiveWidth(self, c, autoShare);
    }
    /* [B18 2026-11-20] 行高逐行取（wordWrap 自适应；wrap=false 时恒为
     * 统一行高，与改前逐像素一致）。隐藏行占高 0 且不参与累计（对标 Qt
     * 隐藏索引 visualRect 为空、与 indexAt/paint 同一可见行集合）。
     * const 查询写派生测高缓存 = mutable 语义（不改对外状态）。 */
    if (XTreeView_isRowHidden(self, row)) return r;
    {
        int y = xtv_headerOffset(self);
        int rr;
        for (rr = 0; rr < row; ++rr) {
            if (XTreeView_isRowHidden(self, rr)) continue;
            y += xtv_rowHeightAt((XTreeView*)self, rr);
        }
        r.y = y - xtvw_scrollOffsetY(self);
    }
    r.x = x;
    r.width = xtv_columnEffectiveWidth(self, column, autoShare);
    r.height = xtv_rowHeightAt((XTreeView*)self, row);
    return r;
}

int XTreeView_columnViewportPosition(const XTreeView* self, int column)
{
    int cols;
    int autoShare;
    int x;
    int c;
    if (!self || column < 0) return -1;
    cols = xtv_modelCols(self);
    if (column >= cols) return -1;
    autoShare = xtv_autoColumnShare(self, cols);
    /* 口径同 visualRect 的 x 向累计：可见列生效列宽求和，隐藏列跳过
     * （宽度按 0 计）；目标列自身隐藏时返回其 0 宽度位置。 */
    x = 0;
    for (c = 0; c < column; ++c) {
        if (XTreeView_isColumnHidden(self, c)) continue;
        x += xtv_columnEffectiveWidth(self, c, autoShare);
    }
    return x;
}

/* ==================== 视图状态族（对标 QTreeView/QAbstractItemView） ====================
 * 注：setSelectionRectVisible/isSelectionRectVisible 已删
 * （2026-11-13 P2-37/38：状态仅存无消费且 Qt 属 QListView 不属
 * QTreeView；m_selectionRectVisible 位保留避免结构体中段平移）。 */

void XTreeView_setAllColumnsShowFocus(XTreeView* self, bool enable)
{
    /* 对标 Qt qtreeview.cpp:896-903：同值早退（不改状态、不请求重绘）。 */
    if (!self || self->m_allColumnsShowFocus == enable) return;
    self->m_allColumnsShowFocus = enable;
    XWidget_update((XWidget*)self);
}

bool XTreeView_allColumnsShowFocus(const XTreeView* self)
{ return self ? self->m_allColumnsShowFocus : false; }

void XTreeView_setTreePosition(XTreeView* self, int column)
{
    if (!self || self->m_treePosition == column) return;
    /* 对标 Qt 6.8.3 qtreeview.cpp:949-956 QTreeView::setTreePosition：
     * 仅记录**逻辑列**并请求重绘（Qt 同样不动 header/模型）。
     * 消费点（本库）：xtv_treeColumn 解析出生效树列后，
     *   ① paintEvent —— 分支带（展开指示器）画在树列单元格左缘起
     *      indentation 处，树列文本起点 = 列 x + indentation + 12；
     *      非树列文本起点 = 列 x + 4（缩进只属于树列，对标
     *      qtreeview.cpp:1797-1826 分支带矩形 = 树列 section 位置 + 缩进，
     *      以及 probe：treePosition=1 时子行第 0 列 rect x=0/w=100，
     *      treePosition=0 时 x=40/w=60）；
     *   ② xtvw_indicatorHit —— 指示器命中限定在树列单元格带内
     *      （对标 qtreeview.cpp:3887-3907 itemDecorationAt 的
     *      logicalIndexAt(pos.x)==树列 前置）；
     *   ③ resizeColumnToContents —— 树列按 indent+12 预留文本左缘。
     * 扁平模型边界：可见行层级恒 0（xtv_rowLevel 注），缩进量不随行变化
     * ⇒ 树列不是第 0 列时可见差异是**整条分支带的列偏移**，不是逐行缩进；
     * 行内文本仍只渲染第 0 列（本视图既有单列渲染口径）。 */
    self->m_treePosition = (int16_t)column;
    xtv_autoHeightsInvalidate(self); /* [B18] 树列文本内缩（indent+12）换列。 */
    XWidget_update((XWidget*)self);
}

int XTreeView_treePosition(const XTreeView* self)
{ return self ? self->m_treePosition : 0; }

void XTreeView_setAnimated(XTreeView* self, bool enable)
{
    if (!self || self->m_animated == enable) return;
    self->m_animated = enable;
    /* [B25 2026-11-27] 关闭即收口在途动画窗口（X 扩展：Qt 的 setter 只存位
     * （qtreeview.cpp:873-878），在途 QVariantAnimation 会自行跑完；本库动画
     * 窗口只在 expand/collapse 时短暂存在，关闭时立刻回静止笔画更安全，
     * 也让「关掉开关」可观察）。开/关本身不触发重绘以外的工作——展开/折叠
     * 时序与布局不受影响（布局恒同步，不阻塞）。 */
    if (!enable && self->m_animActive) {
        xtv_animCancel(self);
        XWidget_update((XWidget*)self);
    }
}

bool XTreeView_isAnimated(const XTreeView* self)
{ return self ? self->m_animated : false; }

void XTreeView_setWordWrap(XTreeView* self, bool on)
{
    if (!self || self->m_wordWrap == on) return;
    self->m_wordWrap = on;
    /* [B18 2026-11-20] 换行开关改变绘制路径与逐行有效行高 ⇒ 测高缓存整体
     * 失效并重绘（Qt setWordWrap 走 doDelayedItemsLayout 的等价收敛）。 */
    xtv_autoHeightsInvalidate(self);
    XWidget_update((XWidget*)self);
}

bool XTreeView_wordWrap(const XTreeView* self)
{ return self ? self->m_wordWrap : false; }

void XTreeView_setAutoExpandDelay(XTreeView* self, int delay)
{ if (self) self->m_autoExpandDelay = delay; }

int XTreeView_autoExpandDelay(const XTreeView* self)
{ return self ? self->m_autoExpandDelay : -1; }

/* ==================== 行隐藏族（对标 QTreeView setRowHidden/isRowHidden） ==================== */

void XTreeView_setRowHidden(XTreeView* self, int row, bool hide)
{
    if (!self || row < 0) return;
    xtv_refreshRowStates(self);
    if (row >= self->m_rowHiddenCount || !self->m_rowHidden) return;
    if (self->m_rowHidden[row] != hide) {
        self->m_rowHidden[row] = hide;
        XWidget_update((XWidget*)self);
    }
}

bool XTreeView_isRowHidden(const XTreeView* self, int row)
{
    if (!self || !self->m_rowHidden || row < 0) return false;
    if (row >= self->m_rowHiddenCount) return false;
    return self->m_rowHidden[row];
}

/* ==================== 跨列合并族（对标 QTreeView firstColumnSpanned） ==================== */

void XTreeView_setFirstColumnSpanned(XTreeView* self, int row, bool span)
{
    if (!self || row < 0) return;
    xtv_refreshRowStates(self);
    if (row >= self->m_rowStateCount || !self->m_firstColumnSpanned) return;
    if (self->m_firstColumnSpanned[row] == span) return; /* 同值早退。 */
    self->m_firstColumnSpanned[row] = span;
    /* 跨行首格按视口全宽换行 ⇒ 逐行测高缓存整体失效（同列宽变化）。 */
    xtv_autoHeightsInvalidate(self);
    XWidget_update((XWidget*)self);
}

bool XTreeView_isFirstColumnSpanned(const XTreeView* self, int row)
{
    if (!self || !self->m_firstColumnSpanned || row < 0) return false;
    if (row >= self->m_rowStateCount) return false;
    return self->m_firstColumnSpanned[row];
}

/* ==================== 表头对象挂接（对标 QTreeView setHeader/header） ==================== */

void XTreeView_setHeader(XTreeView* self, XHeaderView* header)
{
    if (!self) return;
    /* 逐字对齐 Qt 6.8 QTreeView::setHeader（qtreeview.cpp:272-304）：
     *   ① `if (header == d->header || !header) return;` —— NULL 是**空操作**
     *      （原「恢复内建缺省表头」的扩展撤销）；
     *   ② 旧表头若父为本视图 ⇒ delete（Qt `if (d->header &&
     *      d->header->parent() == this) delete d->header;`）；外部旧表头
     *      父不是本视图时只解除挂接，不删除；
     *   ③ 接管新表头：setParent(this) + setFirstSectionMovable(false)；
     *   ④ 新表头尚无模型时挂视图模型 + 视图选择模型；
     *   ⑤ 断/接排序指示器接线并按当前开关重建；重绘。 */
    if (!header || header == self->m_header) return;
    /* 方向校验（对标 Qt 断言语义）：树视图仅挂水平表头（方向 0），不符忽略。 */
    if (header->m_orientation != 0) return;
    if (self->m_header) {
        XObject_disconnect((XObject*)self->m_header,
                           XSignal(XHeaderView_sortIndicatorChanged_signal),
                           (XObject*)self, xtv_headerSortIndicatorChangedSlot);
        /* Qt 只删「父为本视图」的旧表头。内建缺省表头虽同为子控件，但它是
         * 本类保留的回退对象（见 header() 注释），不做删除。 */
        if (self->m_header != self->m_defaultHeader &&
            XWidget_parentWidget((XWidget*)self->m_header) ==
                (XWidget*)self) {
            XClassDelete((XClass*)self->m_header);
        }
    }
    self->m_header = header;
    /* ③ 接管：Qt `d->header->setParent(this)` + `setFirstSectionMovable(false)`。 */
    XWidget_setParent((XWidget*)header, (XWidget*)self, 0);
    XHeaderView_setFirstSectionMovable(header, false);
    /* ④ 模型/选择模型：Qt `if (!d->header->model()) { setModel;
     * setSelectionModel; }`（qtreeview.cpp:283-287）。 */
    if (!XHeaderView_model(header)) {
        xtv_bindHeaderModel(self, header, self->m_base.m_model);
        if (self->m_base.m_selectionModel)
            XHeaderView_setSelectionModel(header,
                                          self->m_base.m_selectionModel);
    }
    /* 对接 headerHidden 机制：挂接时以视图侧隐藏状态镜像表头可见性。 */
    XWidget_setHidden((XWidget*)header, self->m_headerHidden);
    /* 对标 Qt qtreeview.cpp:299：换表头后按当前开关重建指示器/接线。 */
    XTreeView_setSortingEnabled(self, self->m_sortingEnabled);
    XWidget_update((XWidget*)self);
}

XHeaderView* XTreeView_header(const XTreeView* self)
{
    /* 对标 Qt：header() 构造即非空（内建缺省表头）。 */
    return self ? self->m_header : NULL;
}

/* ==================== 模型换挂（对标 QTreeView::setModel 的状态复位） ==================== */

/** @brief setModel 虚槽覆写：清展开/行隐藏/列隐藏/列宽状态后走基类。
 *
 *  对齐 Qt 6.8.0 qtreeview.cpp:179-198：QTreeView::setModel 先
 *  `if (model == d->model) return;`，随后 `d->viewItems.clear();
 *  d->expandedIndexes.clear(); d->hiddenIndexes.clear();`，再
 *  `d->header->setModel(model)` 与 `QAbstractItemView::setModel(model)`。
 *  本库对应：清 m_expanded/m_rowHidden/m_columnHidden/m_columnWidths，
 *  再调基类缺省实现（基类负责断旧信号、换选择模型、复位当前索引）。
 */
static void VXTreeView_setModel(XAbstractItemView* view,
                                XAbstractItemModel* model)
{
    XTreeView* self = (XTreeView*)view;
    XAbstractItemModel* previous;
    if (!self) return;
    previous = view->m_model;
    /* 同模型早退由基类首行负责（保持基类唯一判定点）。 */
    if (view->m_model != model) {
        /* [Qt 6.8.3 探针 2026-11-21 实跑] `QTreeView::setModel` 清
         * viewItems/expandedIndexes/hiddenIndexes（**行级**状态，
         * qtreeview.cpp:1129-1189），而**表头段尺寸与列隐藏态保留**——
         * `d->header->setModel(model)` 不清 sectionItems，探针实测换模型
         * （含列数 3→5）后 col0 宽 123、col1 隐藏态均原样保留。
         * ⇒ 本库只清展开/行隐藏两张表；**列隐藏/列宽不清**
         * （此前一并清零 = 超集行为，与 Qt 相反）。
         * 列状态表按**新模型**列数同步：多出的列丢状态（Qt 段重建同理），
         * 保留列的隐藏/宽度状态留着。 */
        /* [B25 2026-11-27] 换模型 ⇒ 旧模型的展开动画落点行已无意义，收口。 */
        xtv_animCancel(self);
        if (self->m_expanded && self->m_rowStateCount > 0)
            XMemset(self->m_expanded, 0,
                    sizeof(bool) * (size_t)self->m_rowStateCount);
        if (self->m_rowHidden && self->m_rowStateCount > 0)
            XMemset(self->m_rowHidden, 0,
                    sizeof(bool) * (size_t)self->m_rowStateCount);
        xtv_syncColumnStates(self,
                             model ? XAbstractItemModel_columnCount(model)
                                   : 0);
        /* [VIEWITEMS 波2] 换模型 ⇒ viewItems 表作废（Qt setModel 清
         * viewItems 同位，qtreeview.cpp:1129-1189）；置脏由消费侧惰性
         * 重建。 */
        self->m_viewItemsDirty = true;
        xtv_viewItemsClear(self);
        /* [Qt 对齐 2026-11-22] Qt QTreeView::setModel 在基类 setModel **之前**
         * 执行 `d->header->setModel(model)`（qtreeview.cpp:196）。本库此前
         * 只把模型挂到视图（外借表头对象一直无模型）⇒
         * XHeaderView_sectionSizeHint 恒 -1、resizeColumnToContents 无从
         * 取表头文本宽。此处补齐：表头段数随模型列数重建，段尺寸/列隐藏
         * 态按 Qt 语义**保留**（XHeaderView_setModel →
         * xhv_initializeSections 不重建既有段尺寸，与上方探针结论一致）。
         * 内建缺省表头恒隐藏，仅承载段状态与测宽，不上屏。 */
        xtv_bindHeaderModel(self, self->m_header, model);
    }
    /* [递归根修 2026-11-14] 本函数是 EXAbstractItemView_SetModel 槽的派生
     * 覆写；_base 契约收口后 XAbstractItemView_setModel_base 按**对象虚表**
     * 分派，在此调用会重入本覆写无限递归（qt-align 段错误实锤）。槽内
     * 回落父类缺省必须走 XClass_Parent（约束文档 §497 条款 4）。 */
    XClass_Parent(XAbstractItemView, EXAbstractItemView_SetModel,
                  void (*)(XAbstractItemView*, XAbstractItemModel*))(view,
                                                                     model);
    /* [B18 2026-11-20] wordWrap 测高缓存跟随模型内容：换模型/行增删/
     * 模型重置都令「行 ↔ 文本/列宽」对应关系变化。基类已接同一批信号做
     * 重绘；本类只额外推进测高代数（O(1)）。仅模型指针真变化时重接，
     * 避免同模型重复设置叠加连接（基类同模型早退）。 */
    if (previous != model) {
        if (previous) {
            XObject* oldM = (XObject*)previous;
            /* [第八波 TREE] dataChanged 的逐行测高置脏已迁入重写的
             * EXAbstractItemView_DataChanged 覆写槽（基类 xaiv_dataChangedSlot
             * 按虚表分派），本类原直连 xtv_modelHeightSourceSlot 已撤——
             * 保留会做两遍置脏；结构信号仍由本槽接（不进 dataChanged 覆写）。 */
            XObject_disconnect(oldM,
                XSignal(XAbstractItemModel_rowsInserted_signal),
                (XObject*)self, xtv_modelHeightSourceSlot);
            XObject_disconnect(oldM,
                XSignal(XAbstractItemModel_rowsRemoved_signal),
                (XObject*)self, xtv_modelHeightSourceSlot);
            XObject_disconnect(oldM,
                XSignal(XAbstractItemModel_modelReset_signal),
                (XObject*)self, xtv_modelHeightSourceSlot);
            XObject_disconnect(oldM,
                XSignal(XAbstractItemModel_columnsInserted_signal),
                (XObject*)self, xtv_modelHeightSourceSlot);
            XObject_disconnect(oldM,
                XSignal(XAbstractItemModel_columnsRemoved_signal),
                (XObject*)self, xtv_modelHeightSourceSlot);
            XObject_disconnect(oldM,
                XSignal(XAbstractItemModel_layoutChanged_signal),
                (XObject*)self, xtv_modelHeightSourceSlot);
            XObject_disconnect(oldM,
                XSignal(XAbstractItemModel_rowsMoved_signal),
                (XObject*)self, xtv_modelHeightSourceSlot);
            XObject_disconnect(oldM,
                XSignal(XAbstractItemModel_columnsMoved_signal),
                (XObject*)self, xtv_modelHeightSourceSlot);
        }
        if (model) {
            XObject* m = (XObject*)model;
            /* [第八波 TREE] dataChanged 不接本槽（覆写槽经基类信号链分派，
             * 与 XAbstractItemView 的 xaiv_dataChangedSlot 去重）；其余结构
             * 信号仍接 xtv_modelHeightSourceSlot。 */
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
            /* [复核必修④ 2026-11-20] 布局/移动/列增减也必须置脏：排序走
             * XAbstractItemModel_sort（XAbstractItemModel.c:1459-1497）
             * **只发 layoutAboutToBeChanged/layoutChanged、不发 dataChanged**
             * ⇒ 只接同批 4 信号时，排序后「行号↔文本」已换而缓存仍按行号
             * 返回旧高（长文本行高 412 留在已变短的第 0 行、短文本 24 留在
             * 长文本行，实测 STALE=YES）。move 族同理只发 rowsMoved/
             * columnsMoved；列增删改变可见列集合/自动铺满份额。全部按
             * 基类 XAbstractItemView.c:2002-2026 的同款信号清单成对接。 */
            XObject_connect(m,
                XSignal(XAbstractItemModel_columnsInserted_signal),
                (XObject*)self, xtv_modelHeightSourceSlot,
                XConnectionType_Direct);
            XObject_connect(m,
                XSignal(XAbstractItemModel_columnsRemoved_signal),
                (XObject*)self, xtv_modelHeightSourceSlot,
                XConnectionType_Direct);
            XObject_connect(m,
                XSignal(XAbstractItemModel_layoutChanged_signal),
                (XObject*)self, xtv_modelHeightSourceSlot,
                XConnectionType_Direct);
            XObject_connect(m,
                XSignal(XAbstractItemModel_rowsMoved_signal),
                (XObject*)self, xtv_modelHeightSourceSlot,
                XConnectionType_Direct);
            XObject_connect(m,
                XSignal(XAbstractItemModel_columnsMoved_signal),
                (XObject*)self, xtv_modelHeightSourceSlot,
                XConnectionType_Direct);
        }
    }
    xtv_autoHeightsInvalidate(self);
}

/** @brief 选择模型 destroyed → 清表头借用指针（仅当表头仍指向它）。
 *  @details 〔2026-12-03 Qt 6.8 setModel 对齐〕模型 destroyed 会延迟删除
 *           视图自建选择模型（qabstractitemview.cpp:766-767）；Qt 表头以
 *           QPointer 存该指针（qabstractitemview_p.h:333）自动置空，本库
 *           表头是裸借用指针 ⇒ 在此显式清空，防 paintSection 悬垂读取。 */
static void xtv_selModelDestroyedSlot(XObject* receiver, XVarList* args)
{
    XTreeView* self = (XTreeView*)receiver;
    XObject* obj = NULL;
    if (!self || !self->m_header) return;
    if (args) {
        XVarList_args_1(args, XObject*, obj_);
        obj = (XObject*)obj_;
    }
    if ((XObject*)XHeaderView_selectionModel(self->m_header) == obj)
        XHeaderView_setSelectionModel(self->m_header, NULL);
}

/** @brief setSelectionModel 虚槽覆写：选择模型同步下发本视图表头。
 *  @details 对标 Qt 6.8 `QTreeView::setSelectionModel`（qtreeview.cpp:
 *           233-243）：
 *           ```
 *           if (d->selectionModel) disconnect(d->selectionmodelConnection);
 *           d->header->setSelectionModel(selectionModel);
 *           QAbstractItemView::setSelectionModel(selectionModel);
 *           ```
 *           ——树视图与表格一样把选择模型**借用**给表头（paintSection 的
 *           highlightSections 依据，qheaderview.cpp:2860-2878）。〔2026-11-27
 *           view-base〕补此覆写前，XTreeView 只在 `setHeader` 装配时登记一次
 *           ⇒ `setSelectionModel` 之后表头仍持**旧**选择模型指针。
 *           **登记次序**：〔2026-12-03 Qt 6.8 对齐〕基类换挂**不删**旧模型
 *           （旧模型作为视图 QObject 子对象/外部借用对象继续存活，
 *           qabstractitemview.cpp:806-812），但基类收口会按 :824-826 回调
 *           且表头只应指向最终模型 ⇒ 链基类前先清空表头借用指针，收口后
 *           登记 `m_selectionModel`（采纳新入参；拒收/NULL 时是原模型）。
 *           表头不拥有、不释放。
 *           行编辑的 currentRowChanged→model->submit 连接（qtreeview.cpp:
 *           245-250）本库无对应机制（行编辑未建模），不落。
 *  @param view 目标视图（恒为 XTreeView 实例）。
 *  @param selectionModel 新选择模型（借用；须已绑定视图模型；NULL = 无效
 *         入参 ⇒ 保持原模型）。 */
static void VXTreeView_setSelectionModel(XAbstractItemView* view,
                                         XItemSelectionModel* selectionModel)
{
    XTreeView* self = (XTreeView*)view;
    if (self && view->m_selectionModel != selectionModel && self->m_header)
        XHeaderView_setSelectionModel(self->m_header, NULL);
    XClass_Parent(XAbstractItemView, EXAbstractItemView_SetSelectionModel,
                  void (*)(XAbstractItemView*, XItemSelectionModel*))(
        view, selectionModel);
    if (!self) return;
    /* 选择模型先于视图析构时（模型 destroyed → deleteLater，Qt
     * qabstractitemview.cpp:766-767）清表头裸借用指针（Unique 防重复）。 */
    if (view->m_selectionModel) {
        (void)XObject_connect((XObject*)view->m_selectionModel,
                              XSignal(XObject_destroyed_signal),
                              (XObject*)self, xtv_selModelDestroyedSlot,
                              (XConnectionType)(XConnectionType_Direct |
                                                XConnectionType_Unique));
    }
    if (!self->m_header) return;
    /* 收口后 m_selectionModel 恒非空（采纳新入参；拒收/NULL 时保持原模型）
     * ⇒ 表头登记同一借用指针。 */
    XHeaderView_setSelectionModel(self->m_header, view->m_selectionModel);
}

/* ==================== 信号（对标 QTreeView） ==================== */

void* XTreeView_expanded_signal(XTreeView* self, int row)
{
    (void)self; (void)row;
    return (void*)(size_t)XTreeView_expanded_signal;
}

void* XTreeView_collapsed_signal(XTreeView* self, int row)
{
    (void)self; (void)row;
    return (void*)(size_t)XTreeView_collapsed_signal;
}

void* XTreeView_columnResized_signal(XTreeView* self, int column, int oldSize,
                                     int newSize)
{
    (void)self; (void)column; (void)oldSize; (void)newSize;
    /* 真实发射点：XTreeView_setColumnWidth（列宽实际变化时；对标 Qt
     * qheaderview sectionResized → QTreeView::columnResized 受保护槽
     * 链路，本项目收敛为视图自发射）。 */
    return (void*)(size_t)XTreeView_columnResized_signal;
}

void* XTreeView_columnCountChanged_signal(XTreeView* self, int oldCount,
                                          int newCount)
{
    (void)self; (void)oldCount; (void)newCount;
    /* 真实发射点：xtv_syncColumnStates（列状态表长度实际变化时；对标
     * Qt qheaderview sectionCountChanged → QTreeView::columnCountChanged
     * 受保护槽链路）。 */
    return (void*)(size_t)XTreeView_columnCountChanged_signal;
}

static bool VXTreeView_indexAt(const XAbstractItemView* view, int x, int y,
                               int* outRow, int* outCol)
{
    XTreeView* tv = (XTreeView*)view;
    int rows;
    int row;
    int yAcc;
    int bandTop;
    (void)x;
    if (outRow) *outRow = -1;
    if (outCol) *outCol = -1;
    if (!tv) return false;
    /* 行数变化生效入口：先同步行隐藏状态表覆盖当前模型尺寸（同
     * XTableView xtv_syncHiddenTables 的前置口径）。 */
    xtv_refreshRowStates(tv);
    /* 〔VIEWITEMS 波2〕命中反查按可见行（含展开子行）。 */
    rows = xtv_visibleRows(tv);
    /* 模型行数校验（对标 xlv_indexAt）：无模型/空模型返回 invalid。 */
    if (rows <= 0) return false;
    yAcc = y - xtv_headerOffset(tv) + xtvw_scrollOffsetY(tv);
    if (yAcc < 0) return false;
    /* 可见行带累计反查：隐藏行占高 0 不参与累计（对标 Qt 隐藏行不在
     * 视口命中）；行高逐行取（[B18] wordWrap 自适应，wrap=false 时恒为
     * 统一行高）——y 落在模型行带之外（表尾空白点击）返回 invalid，
     * 基类 mousePress/Release 据此不再写当前项、不以越界载荷发射
     * pressed/clicked/activated（此前直接 y/rh 反推行号且无上界，
     * 越界行号直达信号与选择写入）。 */
    bandTop = 0;
    for (row = 0; row < rows; ++row) {
        int rh;
        if (XTreeView_isRowHidden(tv, row)) continue;
        rh = xtv_rowHeightAt(tv, row);
        if (yAcc < bandTop + rh) {
            if (outRow) *outRow = row;
            if (outCol) *outCol = 0;
            return true;
        }
        bandTop += rh;
    }
    return false;
}

/* 条目几何虚槽：转发到树视图既有 (row,col) 几何（含表头区/行高/列宽/
 * 滚动偏移口径；供基类编辑器摆放/scrollTo/尺寸提示虚分派，对标
 * QTreeView::visualRect 对 QAbstractItemView::visualRect 的覆写）。 */
static bool VXTreeView_visualRect(const XAbstractItemView* view, int row,
                                  int col, XRect* out)
{
    XTreeView* tv = (XTreeView*)view;
    if (!tv || !out) return false;
    *out = XTreeView_visualRect(tv, row, col);
    return out->width > 0 && out->height > 0;
}

/* ==================== 光标导航（对标 QTreeView::moveCursor，B24） ==================== */

/**
 * @brief moveCursor 虚槽覆写：QTreeView 口径——**末/首项停住不回绕**。
 * @details Qt 6.8 原文（qtreeview.cpp:2247-2288）：MoveNext/MoveDown 返回
 *          `modelIndex(d->below(vi), current.column())`、MovePrevious/
 *          MoveUp 返回 above(vi)；below/above（qtreeview_p.h:223-226）
 *          `while (isItemHiddenOrDisabled(++item)){} return item >= size()
 *          ? i : item`——**越界返回 i=传入项自身** ⇒ 末项 Tab 停住、首项
 *          Backtab 停住，且 moveCursor 永不返回无效索引（当前项有效时）。
 *          落点**列保留 current.column()**（原文 `current.column()`）。
 *          无有效当前索引取 below(-1)+首个非隐藏列（qtreeview.cpp
 *          :2254-2264），无可见项返回无效索引。
 *          本库树是平面行模型（展开/收拢仅驱动 m_expanded 状态与缩进
 *          显示，不产生隐藏行），below/above 的 isItemHiddenOrDisabled
 *          对应 XTreeView_isRowHidden（setRowHidden 标记）。Qt 6.8.0
 *          offscreen 探针 [8][8b][9]：QTreeView 末项+Tab（展开前后皆）
 *          current 停住、accepted=false；首项+Backtab 同。
 *          消费侧同 XListView：基类 keyPressEvent 同值闸
 *          （qabstractitemview.cpp:2449-2450）判「返回当前项自身」为未
 *          消费 ⇒ 当前项不变、事件 ignore、焦点经默认链移出。
 *          Left/Right（展开收拢）不走本虚槽——框架方向键在
 *          VXTreeView_keyPressEvent 自行处理（Qt 侧同归本类 moveCursor，
 *          本库接入面差异已有头注说明）。
 * @param view  视图（借用）。
 * @param action 导航动作（XAbstractItemViewCursorAction）。
 * @param outRow 落点行输出（可空）。
 * @param outCol 落点列输出（可空）。
 * @return 落点可计算返回 true（含「停住返回当前项」）；空模型/无可见项
 *         返回 false（= Qt 无效 QModelIndex）。
 */
static bool VXTreeView_moveCursor(const XAbstractItemView* view, int action,
                                  int* outRow, int* outCol)
{
    const XTreeView* tv = (const XTreeView*)view;
    int rows;
    int r;
    int c;
    if (outRow) *outRow = -1;
    if (outCol) *outCol = -1;
    if (!tv) return false;
    /* 〔VIEWITEMS 波2〕当前项界按可见行。 */
    rows = xtv_visibleRows(tv);
    if (rows <= 0) return false;
    r = view->m_currentRow;
    c = view->m_currentColumn;
    if (r < 0 || c < 0 || r >= rows) {
        /* 无有效当前索引：below(-1)=首个可见行 + 首个非隐藏列
         * （qtreeview.cpp:2254-2264；无可见项 ⇒ 无效索引=false）。 */
        int row = r;
        int col = 0;
        if (row < 0 || row >= rows) row = 0;
        while (row < rows && XTreeView_isRowHidden((XTreeView*)tv, row))
            ++row;
        if (row >= rows) return false;
        while (col < xtv_modelCols(tv) &&
               XTreeView_isColumnHidden((XTreeView*)tv, col))
            ++col;
        if (col >= xtv_modelCols(tv)) return false;
        if (outRow) *outRow = row;
        if (outCol) *outCol = col;
        return true;
    }
    if (action == XAbstractItemViewCursorAction_MoveNext ||
        action == XAbstractItemViewCursorAction_MoveDown) {
        /* below(vi)（qtreeview_p.h:225-226）：从 r+1 起找首个可见行，
         * 无可见行返回 r 自身（末项停住）；列保留。 */
        int row = r + 1;
        while (row < rows && XTreeView_isRowHidden((XTreeView*)tv, row))
            ++row;
        if (row >= rows) row = r;
        if (outRow) *outRow = row;
        if (outCol) *outCol = c;
        return true;
    }
    if (action == XAbstractItemViewCursorAction_MovePrevious ||
        action == XAbstractItemViewCursorAction_MoveUp) {
        /* above(vi)（qtreeview_p.h:223-224）：从 r-1 起向前找首个可见行，
         * 越过首行返回 r 自身（首项停住）；列保留。 */
        int row = r - 1;
        while (row >= 0 && XTreeView_isRowHidden((XTreeView*)tv, row))
            --row;
        if (row < 0) row = r;
        if (outRow) *outRow = row;
        if (outCol) *outCol = c;
        return true;
    }
    /* 其余动作交基类缺省：静态父类实现直取（XClass_Parent）——经 _base
     * 会经对象虚表重入本覆写形成自递归（同 VXTreeView_keyPressEvent
     * 对基类 keyPressEvent 的回落范式）。 */
    return XClass_Parent(XAbstractItemView, EXAbstractItemView_MoveCursor,
                         bool (*)(const XAbstractItemView*, int, int*,
                                  int*))(view, action, outRow, outCol);
}

/** @brief 调色板取色助手（对照 XTableWidget.c xtw_color 范式；
 *  根因：自绘配色硬编码不读调色板，非默认调色板下仍白底黑字）。 */
static uint32_t xtv_color(const XTreeView* self, XPaletteColorRole role)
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

/* ==================== 交互展开/收拢（[交互补全 2026-10-07]） ====================
   对标 Qt QTreeView：Left 于展开行收拢/Right 于折叠行展开（无折叠可做
   回退列横移，qtreeview.cpp moveCursor）；Plus/Minus 展开收拢当前行、
   Asterisk 递归展开（本视图可见行无后代 ⇒ expandRecursively 只展开当前
   行，见 XTreeView_expandRecursively 注）；指示器命中切换（按下路径）；
   双击按 m_expandsOnDoubleClick 切换（指示器区已由按下处理，避免二次
   翻转）。注意：当前 XAbstractItemModel 为扁平行模型，展开/收拢仅驱动
   m_expanded 状态与 expanded/collapsed 信号（自绘子类可消费），视觉
   嵌套需层级模型能力，属模型侧后续扩展。 */

/** @brief 指示器命中区判定（与 paintEvent 展开控件列同源几何：
 *         树列单元格左缘 + indent + 4，命中取 cx±4）。
 *
 *         树列按 xtv_treeColumn 解析（setTreePosition 消费点②）：命中点
 *         必须先落在**树列单元格带**内——对标 Qt 6.8.3 qtreeview.cpp:
 *         3897-3899 itemDecorationAt 的 `header->logicalIndexAt(pos.x)`
 *         必须等于树列，否则返回 -1（树列隐藏/越界时分支不可命中）。 */
/** @brief 行是否有子条目（展开指示器**绘制与命中**的共用判据）。
 *
 *  @details 对标 Qt 6.8：`QTreeViewPrivate::drawRow` 的
 *           `if (model->hasChildren(index) && (rootIsDecorated ||
 *            itemsExpandable))`（qtreeview.cpp:1480-1495 的
 *           `QStyle::State_Children` 置位）与
 *           `QTreeViewPrivate::itemDecorationRect` 的
 *           `if (… || !hasVisibleChildren(index)) return QRect();`
 *           （qtreeview.cpp:3909-3934）——**没有子条目就既不画三角也不
 *           可命中**。此前本视图对每个可见行都画 +/- 并把整条缩进带当
 *           命中区 ⇒ 平铺模型上每个条目都长出"展开器"，点它还会发
 *           expanded/collapsed（Qt 不会）。
 *
 *           取数分两路（本库模型有平铺/节点树两种承载）：
 *           ① 节点树模型：`indexTree(row,treeCol,根)` 命中节点 ⇒
 *              `hasChildrenAtIndex`（节点子表计数）；
 *           ② 平铺模型：`hasChildrenAt(row,treeCol)`——Qt 基类缺省语义
 *              `rowCount(index) > 0`，平铺模型恒 false（与 Qt 同）。
 *           〔2026-11-28 view-root〕探测父级 = **存储的根**（Qt 探测
 *           d->root 的子索引，qtreeview.cpp:3491-3496 的 `index != d->root`
 *           同源）：根无效 ⇒ NULL 父（根级，既有口径零漂移）；根有效 ⇒
 *           根级解析出的根节点为父——视图行 r 是根的第 r 个子项，探测的
 *           就是「子项 r 有没有自己的子项」。
 *  @param tv  目标树视图（可空）。
 *  @param row 行号。
 *  @return 有子条目返回 true。
 */
static bool xtvw_rowHasChildren(const XTreeView* tv, int row)
{
    XAbstractItemModel* model;
    int treeCol;
    XModelIndex idx;
    XModelIndex rootVal;
    if (!tv || row < 0) return false;
    model = tv->m_base.m_model;
    /* 〔VIEWITEMS 波2〕子行渲染开启时直取 viewItems.hasChildren；
     * 缺省（扁平渲染）保持 legacy 判据逐位不变（A/B 实证：动画用例的
     * 叶行指示器断言依赖 legacy 判据的树列解析，直取会多画 6px 墨迹）。 */
    if (tv->m_renderChildren) {
        const XTreeViewViewItem* it = xtv_viewItemAt(tv, row);
        return it ? it->hasChildren : false;
    }
    treeCol = xtv_treeColumn(tv);
    if (treeCol < 0 || treeCol >= xtv_modelCols(tv)) treeCol = 0;
    /* 〔view-root〕根有效 ⇒ 以根节点为父解析视图行对应的模型索引。 */
    rootVal = XModelIndex_invalid();
    if (tv->m_base.m_rootRow >= 0 && tv->m_base.m_rootCol >= 0)
        rootVal = XAbstractItemModel_indexTree(model, tv->m_base.m_rootRow,
                                               tv->m_base.m_rootCol, NULL);
    idx = XAbstractItemModel_indexTree(model, row, treeCol,
                                       XModelIndex_isValid(&rootVal)
                                           ? &rootVal : NULL);
    if (XModelIndex_isValid(&idx))
        return XAbstractItemModel_hasChildrenAtIndex(model, &idx);
    /* 平铺模型（根解析无效且根级索引未登记）：叶 ⇒ 无子（Qt 同）。 */
    if (XModelIndex_isValid(&rootVal)) return false;
    return XAbstractItemModel_hasChildrenAt(model, row, treeCol);
}

static bool xtvw_indicatorHit(const XTreeView* self, int row, const XPoint* pos)
{
    int indent;
    int treeCol;
    int colX;
    int colW;
    int autoShare;
    int cx;
    if (!self || row < 0 || !pos) return false;
    if (!self->m_rootIsDecorated || !self->m_itemsExpandable) return false;
    if (row >= xtv_visibleRows(self)) return false;
    /* 无子条目 ⇒ 指示器不存在（Qt itemDecorationRect 的
     * hasVisibleChildren 前置，qtreeview.cpp:3916-3917）⇒ 不可命中。 */
    if (!xtvw_rowHasChildren(self, row)) return false;
    treeCol = xtv_treeColumn(self);
    if (treeCol < 0 || XTreeView_isColumnHidden(self, treeCol)) return false;
    colX = XTreeView_columnViewportPosition(self, treeCol);
    autoShare = xtv_autoColumnShare(self, xtv_modelCols(self));
    colW = xtv_columnEffectiveWidth(self, treeCol, autoShare);
    if (colX < 0 || pos->x < colX || pos->x >= colX + colW) return false;
    indent = (self->m_indentation > 0) ? self->m_indentation : 0;
    cx = colX + indent + 4;
    return pos->x >= cx - 4 && pos->x <= cx + 4;
}

/* 〔2026-11-25 G2 消费点②〕Left/Right 的「列回退/前进」分支经
   `XAbstractItemModel_sibling` 虚槽取新索引（对标 Qt QTreeView::moveCursor
   的 MoveLeft/MoveRight 分支：`current.sibling(current.row(), newColumn)`，
   qtreeview.cpp:2309 / :2345；同一分支还先跳过隐藏列，qtreeview.cpp:
   2305-2307 / :2341-2343）。本库树视图把 Left/Right 放在 keyPressEvent
   （Qt 归 moveCursor，落点差异见 VXTreeView_keyPressEvent 头注）⇒ 本助手
   是该分支的共同落点。 */
/** @brief 当前项换列（跳过隐藏列 + 经 sibling 取新索引）。
 *  @details sibling 判无效（派生模型覆写返回 false）⇒ 不移动——同 Qt
 *           `if (next.isValid()) return next;` 的有效性门；**有界差异**：
 *           ① Qt 在列换不动时还有滚动条兜底（qtreeview.cpp:2314-2319 /
 *              :2350-2355），本库列回退路径无滚动条兜底（改前亦无）；
 *           ② Qt 的换列只在 selectionBehavior 为 SelectItems/SelectColumns
 *              时发生（qtreeview.cpp:2304 / :2340），本库不设该门（改前
 *              亦无）——SelectRows 下 Qt 会落到滚动条分支，本库仍换列。
 *  @return 已移动当前项返回 true；未移动返回 false（调用方回落父类）。 */
static bool xtv_moveCurrentColumn(XTreeView* self, int row, int delta)
{
    XAbstractItemModel* model;
    int cols;
    int curCol;
    int newCol;
    int sRow = -1;
    int sCol = -1;
    if (!self || row < 0) return false;
    model = self->m_base.m_model;
    if (!model) return false;
    cols = xtv_modelCols(self);
    curCol = self->m_base.m_currentColumn;
    newCol = curCol + delta;
    /* 跳过隐藏列（Qt qtreeview.cpp:2305-2307 / :2341-2343）。 */
    while (newCol >= 0 && newCol < cols &&
           XTreeView_isColumnHidden(self, newCol))
        newCol += delta;
    if (newCol < 0 || newCol >= cols) return false;
    /* 同行列兄弟经模型虚槽解析（Qt :2309 / :2345 的
       current.sibling(current.row(), newColumn)）。 */
    if (!XAbstractItemModel_sibling(model, row, newCol, row, curCol, &sRow,
                                    &sCol))
        return false;
    XAbstractItemView_setCurrentIndex(&self->m_base, sRow, sCol);
    return true;
}

/** @brief 键盘：树专属语义（Left/Right 展开收拢、Plus/Minus/Asterisk
 *         展开族）+ 其余按键回落 **XAbstractItemView 层**。
 * @details 对标 Qt 6.8：
 *          - QTreeView::keyPressEvent（qtreeview.cpp:2077-2097）处理完
 *            Asterisk/Plus/Minus 后**无条件**回落基类
 *            （qtreeview.cpp:2096 `QAbstractItemView::keyPressEvent(event);`）
 *            ⇒ Tab/Backtab 落基类的 tabKeyNavigation 分支
 *            （qabstractitemview.cpp:2439-2446）、Return/Enter 落激活、
 *            可打印字符落键盘搜索、上下/翻页/Home/End 落基类导航；
 *          - 本类**自有**的 Left/Right（展开行收拢 / 折叠行展开）与
 *            Plus/Minus/Asterisk（展开族）保持原样（Qt 侧同归本类语义，
 *            只是落在 moveCursor 而非 keyPressEvent）⇒ 树专属语义不被
 *            基类接管；〔2026-11-25 G2〕展开/收拢都做不了时的**列回退/
 *            前进**改为经 `XAbstractItemModel_sibling` 虚槽取新索引
 *            （`xtv_moveCurrentColumn`）——对标 Qt QTreeView::moveCursor
 *            的 MoveLeft/MoveRight 分支 `current.sibling(current.row(),
 *            newColumn)`（qtreeview.cpp:2309 / :2345），并同该分支跳过
 *            隐藏列（qtreeview.cpp:2305-2307 / :2341-2343）；派生模型
 *            覆写 sibling 即可改写换列落点。**有界差异**：Qt 在列换不动
 *            时还有滚动条兜底（qtreeview.cpp:2314-2319 / :2350-2355），
 *            本库列回退路径无滚动条兜底（改前亦无），换不动即回落父类；
 *            且 Qt 的换列只在 selectionBehavior 为 SelectItems/SelectColumns
 *            时发生（qtreeview.cpp:2304 / :2340），本库不设该门（改前亦无）；
 *          - **行为增强（非回归）**：Up/Down/Home/End/翻页改前在本类
 *            **无专属路径**（回落 XWidget 忽略 ⇒ 无动作），本批按 Qt
 *            口径（QTreeView::keyPressEvent 无条件回落基类）改由基类
 *            导航（当前项按模型行 ±1 / 首末 / 逐页移动）——Qt 侧同款
 *            （qabstractitemview.cpp:2415-2438 的 MoveDown/MoveUp/
 *            MoveHome/MoveEnd/MovePageUp/MovePageDown 分支）；
 *          - 事件接受态：本框架事件**缺省已接受**（XEvent.c:78，对标 Qt
 *            qcoreevent.h:344）⇒ 回落基类前先置未接受——基类**消费**该键
 *            时自行 accept（Qt 的 `event->accept()` 同款），**未消费**时
 *            保持未接受 ⇒ 事件沿父链上抛（Escape 关对话框、Shift+F1 帮助
 *            等）与改前逐事件相同；Qt 侧同款（qabstractitemview.cpp
 *            :2574 `else { event->ignore(); }` 对未处理的键显式
 *            ignore）。
 * @note  [B22 Tab 可达 2026-11-20] 改前 default 分支回落 **XWidget**
 *        ⇒ Tab/Backtab **到不了**基类的 tabKeyNavigation 分支（B21 新分支
 *        只在 XAbstractItemView 本体与其直接派生生效）⇒ 派生视图内 Tab
 *        无法做项导航；本批把回落目标改为 XAbstractItemView 层。
 */
static void VXTreeView_keyPressEvent(XWidget* self, XEvent* event)
{
    XTreeView* tv = (XTreeView*)self;
    int key;
    int current;
    if (!tv || !event || XEvent_type(event) != XEVENT_TYPE_KEY_PRESS) {
        XClass_Parent(XWidget, EXWidget_KeyPressEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    key = XKeyEvent_key((XKeyEvent*)event);
    current = tv->m_base.m_currentRow;
    switch (key) {
    case XKey_Left:
        if (current >= 0 && current < xtv_visibleRows(tv) &&
            XTreeView_isExpanded(tv, current)) {
            XTreeView_collapse(tv, current); /* 展开行收拢。 */
            XWidget_update(self);
        } else if (xtv_moveCurrentColumn(tv, current, -1)) {
            /* 〔2026-11-25 G2〕列回退经 sibling 虚槽（Qt :2309）。 */
            XWidget_update(self);
        } else {
            XClass_Parent(XWidget, EXWidget_KeyPressEvent,
                          void (*)(XWidget*, XEvent*))(self, event);
        }
        return;
    case XKey_Right:
        if (current >= 0 && current < xtv_visibleRows(tv) &&
            !XTreeView_isExpanded(tv, current)) {
            XTreeView_expand(tv, current); /* 折叠行展开。 */
            XWidget_update(self);
        } else if (xtv_moveCurrentColumn(tv, current, 1)) {
            /* 〔2026-11-25 G2〕列前进经 sibling 虚槽（Qt :2345）。 */
            XWidget_update(self);
        } else {
            XClass_Parent(XWidget, EXWidget_KeyPressEvent,
                          void (*)(XWidget*, XEvent*))(self, event);
        }
        return;
    case XKey_Plus:
        if (current >= 0 && current < xtv_visibleRows(tv))
            XTreeView_expand(tv, current);
        XWidget_update(self);
        return;
    case XKey_Minus:
        if (current >= 0 && current < xtv_visibleRows(tv))
            XTreeView_collapse(tv, current);
        XWidget_update(self);
        return;
    case XKey_Asterisk:
        if (current >= 0 && current < xtv_visibleRows(tv))
            XTreeView_expandRecursively(tv, current);
        XWidget_update(self);
        return;
    default:
        /* 其余按键回落 XAbstractItemView 层（对标 Qt：QTreeView 的
         * keyPressEvent 无条件回落基类，qtreeview.cpp:2096）⇒ Tab/Backtab
         * 落基类 tabKeyNavigation 分支（qabstractitemview.cpp:2439-2446）。
         * 回落前先置未接受：基类消费该键时自行 accept；未消费时保持未
         * 接受 ⇒ 沿父链上抛（与改前逐事件相同，Qt 侧同款 ignore）。 */
        XEvent_ignore(event);
        XClass_Parent(XAbstractItemView, EXWidget_KeyPressEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
}

static void VXTreeView_mousePressEvent(XWidget* self, XEvent* event)
{
    XTreeView* tv = (XTreeView*)self;
    XMouseEvent* me;
    XPoint pos;
    int row;
    int col;
    if (!tv || !event) return;
    me = (XMouseEvent*)event;
    if (XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS ||
        XMouseEvent_button(me) != XMouseButton_LeftButton) {
        /* 基类入口必须是**静态父类实现**（XAbstractItemView 的 vtable
         * 槽）：XWidget_mousePressEvent_base 是虚分派入口，在派生覆写
         * 内部调用它会重新分派回本函数 ⇒ 无限递归（栈溢出）。同
         * VXTreeView_keyPressEvent 的 XClass_Parent 范式。 */
        XClass_Parent(XAbstractItemView, EXWidget_MousePressEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    pos = XMouseEvent_position(me);
    row = -1;
    col = -1;
    if (!XAbstractItemView_indexAt_base(&tv->m_base, pos.x, pos.y,
                                        &row, &col) || row < 0) {
        XClass_Parent(XAbstractItemView, EXWidget_MousePressEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    if (xtvw_indicatorHit(tv, row, &pos)) {
        /* 指示器命中：切换展开并消费（对标 QTreeView 指示器分支）。 */
        XTreeView_setExpanded(tv, row, !XTreeView_isExpanded(tv, row));
        XWidget_update(self);
        XEvent_accept(event);
        return;
    }
    XClass_Parent(XAbstractItemView, EXWidget_MousePressEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

static void VXTreeView_mouseDoubleClickEvent(XWidget* self, XEvent* event)
{
    XTreeView* tv = (XTreeView*)self;
    XMouseEvent* me;
    XPoint pos;
    int row;
    int col;
    if (!tv || !event) return;
    me = (XMouseEvent*)event;
    if (XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK ||
        XMouseEvent_button(me) != XMouseButton_LeftButton) {
        XClass_Parent(XAbstractItemView, EXWidget_MouseDoubleClickEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    pos = XMouseEvent_position(me);
    row = -1;
    col = -1;
    if (tv->m_expandsOnDoubleClick && tv->m_itemsExpandable &&
        XAbstractItemView_indexAt_base(&tv->m_base, pos.x, pos.y,
                                       &row, &col) && row >= 0 &&
        !xtvw_indicatorHit(tv, row, &pos)) {
        XTreeView_setExpanded(tv, row, !XTreeView_isExpanded(tv, row));
        XWidget_update(self);
        XEvent_accept(event);
        return;
    }
    /* 同 mousePress：基类走静态父类实现，不得经虚分派入口递归。 */
    XClass_Parent(XAbstractItemView, EXWidget_MouseDoubleClickEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/* ==================== 拖放悬停自动展开（[B23 2026-11-20]） ====================
 * Qt 依据（实读 6.8.3 原文 + 本机 6.8.0 offscreen 探针，任务书「指针悬停
 * openHoverTimer」口径被原文推翻）：
 *   - 属性文档 qtreeview.cpp:306-315：autoExpandDelay 是「拖放过程中条目
 *     打开前的等待毫秒数」，<0 不激活、缺省 -1——**纯拖放语义**；
 *   - 启表：QTreeView::dragMoveEvent（qtreeview.cpp:1292-1299，且整段在
 *     `#if QT_CONFIG(draganddrop)` 内）：`autoExpandDelay >= 0` 即
 *     `d->openTimer.start(d->autoExpandDelay, this)`——每条 DragMove 都
 *     重启（QBasicTimer::start 自带 restart），**不要求**命中展开指示器、
 *     不要求 hoverBranch；
 *   - 到期：QTreeView::timerEvent（qtreeview.cpp:1276-1284）：
 *     `pos = viewport->mapFromGlobal(QCursor::pos())`；`state()==
 *     DraggingState && viewport->rect().contains(pos)` 才
 *     `expand(indexAt(pos))`；随后 `openTimer.stop()`（单发）。
 *   - HoverEnter/Leave/Move（viewportEvent，qtreeview.cpp:1305-1326）只
 *     更新 hoverBranch 供 drawRow 的 State_MouseOver，**不启展开定时器**。
 *   - 探针（QT_QPA_PLATFORM=offscreen）：delay=200 合成 HoverEnter/HoverMove
 *     到折叠行 → 400ms 不展开；DragMove+setState(DraggingState) → 50ms
 *     未展开、450ms 内展开；delay=-1 → 不展开；DragMove 后 state 置回
 *     NoState → 到期不展开；DraggingState 下合成 HoverMove → 不展开。
 * 本框架无拖放指示器命中间态的差异（Qt 的 expand 对叶子是 no-op；本视图
 * 模型层无子节点概念，行级展开位同键盘 Plus 路径口径）。 */

/** @brief 启动（重启）拖放悬停展开定时器（对标 qtreeview.cpp:1296-1297
 *         `d->openTimer.start(...)`）。
 * @details QBasicTimer 是单发；本框架 XObject_startTimer 注册的是重复型
 *          定时器（XCalendarWidget.c xcal_navStartTimer 同款结论），故每次
 *          DragMove 先 kill 再 start，到期槽里「触发即注销」
 *          （xtvw_openTimerStop）。delay<0 不启动（Qt 同口径）。
 */
static void xtvw_openTimerStart(XTreeView* self)
{
    if (!self || self->m_autoExpandDelay < 0) return;
    xtvw_openTimerStop(self);
    self->m_autoExpandTimerId = XObject_startTimer(
        (XObject*)self, (uint64_t)(int64_t)self->m_autoExpandDelay,
        XTimerType_CoarseTimer);
}

/** @brief 停止拖放悬停展开定时器（幂等；对标 qtreeview.cpp:1283 停表）。
 *  @details id 无效或 startTimer 失败（XTIMER_INVALID_ID）时零操作。 */
static void xtvw_openTimerStop(XTreeView* self)
{
    if (!self || self->m_autoExpandTimerId == XTIMER_INVALID_ID) return;
    XObject_killTimer((XObject*)self, self->m_autoExpandTimerId);
    self->m_autoExpandTimerId = XTIMER_INVALID_ID;
}

/** @brief 拖动移动：autoExpandDelay>=0 时重启悬停展开定时器（对标
 *         QTreeView::dragMoveEvent，qtreeview.cpp:1292-1299），随后**无条件**
 *         回落基类（指示线/动作协商/自动滚动都在基类）。
 *  @details Qt 在启表前不查 canDrop/命中——拖到视口任何位置都重置等待期；
 *           回落基类用静态父类实现（同 VXTreeView_mousePress 的 XClass_
 *           Parent 范式，不得经虚分派入口递归）。 */
static void VXTreeView_dragMoveEvent(XWidget* self, XEvent* event)
{
    XTreeView* tv = (XTreeView*)self;
    if (!tv || !event) return;
    if (XEvent_type(event) == XEVENT_TYPE_DRAG_MOVE)
        xtvw_openTimerStart(tv);
    XClass_Parent(XAbstractItemView, EXWidget_DragMoveEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/** @brief 定时器到期：拖放中且指针在视口内 ⇒ 展开指针下行（对标
 *         QTreeView::timerEvent 的 openTimer 分支，qtreeview.cpp:1276-1284）。
 *  @details 与 Qt 的逐条对应：
 *           - 「stop 再判」：先注销定时器（Qt 单发到期即死；本框架重复型
 *             ⇒ 触发即 kill，防拖放结束后每周期空转）；
 *           - `state()==DraggingState`：本框架状态机同款字段
 *             （XAbstractItemView_state；dragEnter 置位
 *             XAbstractItemView.c:3402、dragLeave 复位 :3495——Qt 的
 *             qabstractitemview.cpp:2044/2177 两处对位）⇒ 拖放离开后
 *             残留的一次到期不展开（Qt 探针 D 案同值）；
 *           - `viewport->rect().contains(pos)`：本视图即视口（无独立
 *             viewport 子件），按视图宽高判定；
 *           - `pos = mapFromGlobal(QCursor::pos())`（Qt :1277）：到期经
 *             XCursor_tryPos 实查进程级光标（查询成功）并 mapFromGlobal
 *             到视图局部；无后端/查询失败回落拖动事件位置缓存
 *             （m_dragPosX/Y，XAbstractItemView dragMoveEvent 写入
 *             :6189-6190）——离屏/无后端宿主与改前逐位一致；
 *           - `expand(indexAt(pos))`：indexAt 复用基类入口（按下路径同款
 *             XAbstractItemView_indexAt_base），展开动作复用
 *             XTreeView_expand（幂等：已展开行无副作用、不发信号）。
 *           其余定时器（基类自动滚动等）原样回落 XAbstractItemView 层。 */
static void VXTreeView_timerEvent(XObject* self, XTimerEvent* event)
{
    XTreeView* tv = (XTreeView*)self;
    if (!tv || !event) return;
    if (tv->m_autoExpandTimerId != XTIMER_INVALID_ID &&
        XTimerEvent_timerId(event) == tv->m_autoExpandTimerId) {
        XEvent_accept((XEvent*)event);
        xtvw_openTimerStop(tv); /* 单发语义：触发即注销（对标 :1283）。 */
        if (XAbstractItemView_state(&tv->m_base) ==
            (int)XAbstractItemViewDragState_DraggingState) {
            int x = tv->m_base.m_dragPosX;
            int y = tv->m_base.m_dragPosY;
            /* [L4825 2026-12-01] Qt :1277 `mapFromGlobal(QCursor::pos())`：
             * 到期**实查进程级光标**再映射到视图局部——指针已移而 DragMove
             * 未再发时展开**新位**条目（读旧事件缓存会展开旧位条目）。
             * XCursor_tryPos 带成功标志：平台查询成功才用光标位；无后端/
             * 查询失败（offscreen/无头宿主）回落拖动事件缓存，与改前
             * 逐位一致（既有 autoExpandDelay 锁不因环境误红）。
             * [同批补] 查询成功但映射结果**在视图外**时同样回落拖动缓存：
             * 合成拖放（测试/无指针宿主）不驱动进程光标，而同进程早前
             * 用例可能拉起真实指针后端（posix X11）⇒ 查回的是与本次拖放
             * 无关的桌面指针位——此时「视图外」与 Qt contains 失败同形，
             * 但拖动事件位仍是拖放的权威（用户在视图上拖放时真实指针
             * 必在视图内 ⇒ 生产路径恒走光标位，语义不回退）。 */
            XPoint gp;
            if (XCursor_tryPos(&gp)) {
                XPoint lp = XWidget_mapFromGlobal(self, &gp);
                if (lp.x >= 0 && lp.x < XWidget_width((const XWidget*)self) &&
                    lp.y >= 0 && lp.y < XWidget_height((const XWidget*)self)) {
                    x = lp.x;
                    y = lp.y;
                }
            }
            /* Qt :1278-1279 的 viewport->rect().contains(pos)。 */
            if (x >= 0 && x < XWidget_width((const XWidget*)self) &&
                y >= 0 && y < XWidget_height((const XWidget*)self)) {
                int row = -1;
                int col = -1;
                if (XAbstractItemView_indexAt_base(&tv->m_base, x, y,
                                                   &row, &col) && row >= 0)
                    XTreeView_expand(tv, row); /* 对标 :1281 expand(index)。 */
            }
        }
        return;
    }
    /* [B25 2026-11-27] 展开/收起动画帧（对标 QVariantAnimation 的
     * updateCurrentValue → `viewport->update(rect())`，qtreeview_p.h:85）：
     * 到期即按墙钟推进；到终态则停表收口（等价 endAnimatedOperation
     * 的 QAbstractAnimation::Stopped → 清快照 + viewport->update）。
     * 定时器登记失败或未被事件循环推进时，paint 也会做同样的惰性推进。 */
    if (tv->m_animTimerId != XTIMER_INVALID_ID &&
        XTimerEvent_timerId(event) == tv->m_animTimerId) {
        XEvent_accept((XEvent*)event);
        if (!xtv_animAdvance(tv)) {
            xtv_animStopTimer(tv);
            tv->m_animActive = false;
            tv->m_animRow = -1;
        }
        XWidget_update((XWidget*)self);
        return;
    }
    XClass_Parent(XAbstractItemView, EXObject_TimerEvent,
                  void (*)(XObject*, XTimerEvent*))((XObject*)self, event);
}

/* ==================== 焦点框几何（[B18 复核必修①/⑥/⑦]） ====================
 * Qt 依据（qtreeview.cpp drawRow）：
 *   - :1689-1690  left/right = QTreeViewPrivate::startAndEndColumns(area)
 *                  （qtreeview.cpp:4043-4056）：视觉列区间 =
 *                  visualIndexAt(area.left())..visualIndexAt(area.right())，
 *                  任一为 -1 时取 0 / count-1；QHeaderView::visualIndexAt
 *                  （qheaderview.cpp:551-577）对隐藏段（size 0）向后跳过。
 *   - :1713-1726  currentRowHasFocus 预扫描：current 落在 [left,right)
 *                  **之外**的列（隐藏列也参与比较）也置真；绘制主循环
 *                  :1776-1781 命中 drawn 列（calcLogicalIndices 只收
 *                  [left,right] 内非隐藏列，qtreeview.cpp:1597-1623）时置真。
 *                  ⇒ 隐藏首列/末列的 current 仍画整行框；隐藏的**中间**列
 *                  不画。本机 Qt 6.8.0 offscreen 探针（3 列×100、视口 298）：
 *                  隐藏 col0/current=(0,0) 与隐藏 col2/current=(0,2) →
 *                  **整行框**（跨度=header 总长；stretchLastSection 缺省时
 *                  等于视口宽）；隐藏 col1/current=(0,1) → 无框。
 *   - :1776-1780  allColumnsShowFocus=false 且 current==modelIndex 时给委托
 *                  option 置 State_HasFocus ⇒ 委托 drawFocus 画**单格**焦点框
 *                  （探针 current=(0,1)：x=100..199）。
 * 本视图列不可重排、无水平滚动 ⇒ 视觉序=逻辑序、headerOffset=0，故上述
 * visualIndexAt 语义按累计生效列宽等价实现（隐藏列宽 0 不推进 x）。
 */

/** @brief 计算当前绘制列区间 [left,right]（视觉号；对齐 startAndEndColumns）。
 * @param self 目标视图。
 * @param outLeft 输出左端视觉列号（无可见列时 0）。
 * @param outRight 输出右端视觉列号（无可见列时 count-1）。
 * @note 右缘超出全部可见段长（visualIndexAt == -1）时按 Qt 兜底
 *       count-1（含末列隐藏的情形），这是「隐藏末列仍画整行框」的来源。 */
static void xtv_columnRange(const XTreeView* self, int* outLeft, int* outRight)
{
    const XAbstractItemModel* model = self ? self->m_base.m_model : NULL;
    /* 〔view-root〕绘制列域按根下有效列数。 */
    int cols = model ? xtv_modelCols(self) : 0;
    int autoShare;
    int total = 0;
    int left = -1;
    int right = -1;
    int viewportW;
    int c;
    int x;
    if (outLeft) *outLeft = 0;
    if (outRight) *outRight = 0;
    if (!self || cols <= 0) return;
    autoShare = xtv_autoColumnShare(self, cols);
    for (c = 0; c < cols; ++c) {
        int w;
        if (XTreeView_isColumnHidden(self, c)) continue;
        w = xtv_columnEffectiveWidth(self, c, autoShare);
        if (w <= 0) continue;
        total += w;
        if (left < 0) left = c;
    }
    if (left < 0) { /* 无可见列：Qt 的 -1 兜底（start=0/end=count-1）。 */
        if (outLeft) *outLeft = 0;
        if (outRight) *outRight = cols - 1;
        return;
    }
    viewportW = XWidget_width((const XWidget*)self);
    if (viewportW - 1 > total) {
        right = cols - 1; /* visualIndexAt(右缘) = -1 ⇒ end = count-1。 */
    } else {
        x = 0;
        for (c = 0; c < cols; ++c) {
            int w;
            if (XTreeView_isColumnHidden(self, c)) continue;
            w = xtv_columnEffectiveWidth(self, c, autoShare);
            if (w <= 0) continue;
            if (viewportW - 1 >= x && viewportW - 1 < x + w) {
                right = c;
                break;
            }
            x += w;
        }
        if (right < 0) right = cols - 1;
    }
    if (right < left) { int t = left; left = right; right = t; }
    if (outLeft) *outLeft = left;
    if (outRight) *outRight = right;
}

/** @brief 指定列是否属于绘制集合（calcLogicalIndices 同义：非隐藏且在
 *         [left,right] 内）。 */
static bool xtv_columnDrawn(const XTreeView* self, int column, int left,
                            int right)
{
    if (!self || column < 0) return false;
    if (XTreeView_isColumnHidden(self, column)) return false;
    return column >= left && column <= right;
}

/** @brief 画 1px 焦点框（PE_FrameFocusRect；与 QPushButton/XLineEdit 同原语）。
 *  @details 样式层 B19 起 `xcs_drawFocusRect` 已自设画笔（WindowText，
 *           背景明度分支黑/白——qcommonstyle.cpp:214-232），此处预置
 *           ButtonText 仅为兼容未同步的旧样式实现（样式层随后覆盖，
 *           无视觉影响）。本函数只服务 XTreeView 自绘；XSTYLE_ON=0 时
 *           随样式层裁剪。 */
static void xtv_drawFocusFrame(XTreeView* tv, XPainter* painter, XRect rect)
{
#if XSTYLE_ON
    XStyle* style;
    if (!tv || !painter || rect.width < 2 || rect.height < 2) return;
    style = XWidget_style((XWidget*)tv);
    if (!style) return;
    {
        XStyleOption foc;
        XStyleOption_init(&foc, XStylePE_FrameFocusRect);
        foc.m_rect = rect;
        foc.m_state = XStyleState_HasFocus | XStyleState_KeyboardFocusChange;
        if (XWidget_isEnabled((XWidget*)tv))
            foc.m_state |= XStyleState_Enabled;
#if XPALETTE_ON
        foc.m_palette = XWidget_palette((XWidget*)tv);
#endif
        XPainter_setPen(painter,
                        xtv_color(tv, XPaletteColorRole_ButtonText));
        XStyle_drawPrimitive_base(style, XStylePE_FrameFocusRect, &foc,
                                  painter, (XWidget*)tv);
    }
#else
    (void)tv; (void)painter; (void)rect;
#endif
}

static void VXTreeView_paintEvent(XWidget* self, XEvent* event)
{
    XTreeView* tv = (XTreeView*)self;
    XAbstractItemView* view = &tv->m_base;
    XAbstractItemModel* model = view->m_model;
    XImage* image;
    XPainter painter;
    XRect r;
    XPoint offset;
    uint32_t base;
    uint32_t highlight;
    /* [L5342] HighlightedText/WindowText 归缺省 Paint 的调色板段自取
     * （option palette 下发），视图侧不再缓存两色。 */
    uint32_t alternateBase;
    int row;
    int rows;
    int y;
    int treeCol;
    int treeX;
    int indent;
    int textX;
    int autoShare;
    int col0W;
    int colLeft;
    int colRight;
    int curCol;
    int cellX;
    int cellW;
    int cellY;
    int cellH;
    bool rowFocusWanted;
    bool cellFocusWanted;
    int focusY;
    int focusH;
    bool focusRow;
    bool col0Hidden;
    bool treeColVisible;
    int fontHeight;
    int inkTop;
    int inkBottom;
    XRect dirty;
    if (!tv) return;
    XRect_init(&r, 0, 0, XWidget_width(self), XWidget_height(self));
    /* [局部刷新 2026-11-22] 脏区裁剪（对齐 Qt drawWidget 的 systemClip；
     * 与 XTableWidget.c:5398-5407 / XHeaderView.c:1496-1497 同范式）：
     * PAINT 入口取事件矩形，非 PAINT 入口（repaint/grab；event 为 NULL
     * 或事件类型不符）按整控件兜底。稳态小脏区（dataChanged →
     * 行/格级 updateRect，XAbstractItemView.c:2355-2400）不再整幅重绘。
     * 矩形先与控件矩形求交：PAINT 区域可能带负原点/越界残框。 */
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
    if (dirty.width <= 0 || dirty.height <= 0) return;
    /* [B25 2026-11-27] 展开/收起动画**惰性推进**：按墙钟 elapsed 重算缓动
     * 进度，不依赖定时器是否被事件循环推进（离屏 grab / 无事件循环宿主
     * 同样得到正确帧）。到终态即收口并停表——等价 Qt
     * `endAnimatedOperation`（qtreeview.cpp:3369-3375）的 Stopped 收口。 */
    if (tv->m_animActive && !xtv_animAdvance(tv)) {
        xtv_animStopTimer(tv);
        tv->m_animActive = false;
        tv->m_animRow = -1;
    }
    image = XWidget_paintImage(self);
    if (!image) return;
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, image)) {
        XPainter_deinit(&painter);
        return;
    }
    /* paintImage 返回的是顶层窗口后备存储，须按控件偏移平移到局部
     * 原点（对标 XListView 已修范式；根因：缺平移时非零嵌入偏移下
     * 全部内容直绘到窗口 (0,0)）。 */
    offset = XWidget_paintOffset(self);
    if (offset.x != 0 || offset.y != 0)
        XPainter_translate(&painter, (float)offset.x, (float)offset.y);
    /* 视图族配色消费调色板（对标 Qt item view 的
     * Base/Highlight/HighlightedText/WindowText/AlternateBase）：
     * 默认调色板下 AlternateBase=(247,247,247) 与历史硬编码逐位一致，
     * 零视觉漂移；非默认调色板下随板取色。 */
    base          = xtv_color(tv, XPaletteColorRole_Base);
    highlight     = xtv_color(tv, XPaletteColorRole_Highlight);
    alternateBase = xtv_color(tv, XPaletteColorRole_AlternateBase);
#if XPAINTER_CLIP_ON
    /* [局部刷新 2026-11-22] 随后所有绘制（底色/表头带/行带/文本/展开
     * 控件/焦点框/拖放指示线）统一限制在脏区内：行级跳过负责省掉不相交
     * 行的绘制，本裁剪负责把**相交行内**落在脏区外的像素裁掉。裁剪在
     * XPAINTER_CLIP_ON=0 的裁剪构建里退化，行级跳过不依赖裁剪仍成立。 */
    XPainter_setClipRect(&painter, &dirty,
                         XPainterClipOperation_ReplaceClip);
#endif /* XPAINTER_CLIP_ON */
    XPainter_fillRect(&painter, &dirty, base);
    if (!model) {
        XPainter_end(&painter);
        XPainter_deinit(&painter);
        return;
    }
    xtv_refreshRowStates(tv);
    xtvw_updateScrollRange(tv);
    col0Hidden = XTreeView_isColumnHidden(tv, 0);
    /* 树列解析（setTreePosition 消费点①，对标 Qt qtreeview.cpp:1350-1356
     * logicalIndexForTree + :1797-1826 drawRow 分支带）：
     *   - 分支/缩进带只画在树列单元格内：左缘 = 列 x + indentation；
     *   - 树列文本左缘 = 列 x + indentation + 12（箭头列之后）；
     *   - 非树列文本左缘 = 列 x + 4（不预留缩进，probe：treePosition=1 时
     *     第 0 列 rect x 由 40 变 0）；
     *   - 树列隐藏/列号越界 ⇒ 不画分支（Qt 的 section 不可见同理）。 */
    treeCol = xtv_treeColumn(tv);
    treeColVisible = (treeCol >= 0) &&
                     !XTreeView_isColumnHidden(tv, treeCol);
    treeX = (treeCol >= 0)
                ? XTreeView_columnViewportPosition(tv, treeCol) : 0;
    indent = (tv->m_indentation > 0) ? tv->m_indentation : 0;
    textX = (treeCol == 0) ? (indent + 12) : 4;
    /* [B18 2026-11-20] wordWrap 的列内换行宽：第 0 列生效宽（显式列宽
     * 优先，否则自动铺满均摊），与测高 xtv_measureTreeRowContentHeight
     * 同源（cellW - textX - XITEMDELEGATE_TEXT_HMARGIN）。 */
    /* 〔view-root〕列铺摊按根下有效列数（Qt 绘制列域 = root 子列）。 */
    autoShare = xtv_autoColumnShare(tv, xtv_modelCols(tv));
    col0W = xtv_columnEffectiveWidth(tv, 0, autoShare);
    /* [B18 复核必修①/⑥/⑦] 焦点框门禁按 Qt drawRow 的 left/right 区间：
     *   - allColumnsShowFocus=true：current 属于绘制列，**或**落在 [left,right]
     *     之外（含隐藏首/末列）⇒ 当前行整行框；
     *   - false：current 属于绘制列 ⇒ 当前格单格框（QCommonStyle
     *     CE_ItemViewItem 的 SE_ItemViewItemFocusRect = 条目显示矩形）。
     * 探针：false current=(0,1) → x=100..199；true 隐藏 col0/col2 的
     * current 仍整行，隐藏中间 col1 的 current 无框。 */
    xtv_columnRange(tv, &colLeft, &colRight);
    curCol = view->m_currentColumn;
    /* 〔view-root〕焦点门禁界按根下有效维度。 */
    rowFocusWanted = (tv->m_allColumnsShowFocus && XWidget_hasFocus(self) &&
                      view->m_currentRow >= 0 &&
                      view->m_currentRow < xtv_visibleRows(tv) &&
                      curCol >= 0 && curCol < xtv_modelCols(tv) &&
                      (xtv_columnDrawn(tv, curCol, colLeft, colRight) ||
                       curCol < colLeft || curCol >= colRight));
    cellFocusWanted = (!tv->m_allColumnsShowFocus && XWidget_hasFocus(self) &&
                       view->m_currentRow >= 0 &&
                       view->m_currentRow < xtv_visibleRows(tv) &&
                       xtv_columnDrawn(tv, curCol, colLeft, colRight));
    cellX = 0;
    cellW = 0;
    if (cellFocusWanted) {
        int cellInset = (curCol == treeCol) ? indent : 0;
        cellX = XTreeView_columnViewportPosition(tv, curCol) + cellInset;
        cellW = xtv_columnEffectiveWidth(tv, curCol, autoShare) - cellInset;
        if (cellX < 0 || cellW <= 0) cellFocusWanted = false;
    }
    cellY = 0;
    cellH = 0;
    /* [局部刷新 2026-11-22] 单行文本的纵向墨迹边界（按绘制路径同源字体
     * 度量）：非换行路径基线 = y + rh - 6（下方 drawText 同式），字形上
     * 下界统一按**整行字高 fontHeight** 外扩（fontHeight = ascent +
     * descent + lineGap ≥ 任何字形向上/向下的可视范围），再各留 3px
     * （覆盖字形盒越过字体名义度量的情形与下划线/删除线装饰线）；换行
     * 路径本身被 [0,y,rightEdge,rh] 内层裁剪限制在行带内，统一按上述
     * 并集取保守外扩，跳过判定只会更宽、不会漏画。表头标题同用此度量
     * 判下界。 */
    fontHeight = XPainter_textHeight(XPainter_font(&painter));
    if (fontHeight < 1) fontHeight = 1;
    if (!tv->m_headerHidden) {
        XRect hr;
        int headerBottom;
        XRect_init(&hr, 0, 0, r.width, XTREEVIEW_HEADER_H);
        /* [局部刷新 2026-11-22] 表头带自身是一个元素：脏区整体在带
         * 之下 ⇒ 整段不画（省掉表头填充 + 列 0 标题的文本整形）；带内
         * 相交时由 painter 裁剪收口（标题无省略宽保证，横向不做元素级
         * 反算）。带下界取 max(带底, 标题基线 + fontHeight + 3)：标题
         * 基线 = XTREEVIEW_HEADER_H - 6，大字号下字形下缘可越过带底
         * 伸入首行，只按带高判会漏画该段。 */
        headerBottom = XTREEVIEW_HEADER_H - 6 + fontHeight + 3;
        if (headerBottom < XTREEVIEW_HEADER_H)
            headerBottom = XTREEVIEW_HEADER_H;
        if (dirty.y < headerBottom) {
            const char* text = col0Hidden
                                   ? NULL
                                   : XAbstractItemModel_headerData_2(model, 0, 0);
            char buf[16];
            XPainter_fillRect(&painter, &hr, 0xFFF0F0F0u);
            if (!text || !text[0]) {
                XSnprintf(buf, sizeof(buf), "1");
                text = buf;
            }
            if (!col0Hidden) {
                XPainter_setPen(&painter, 0xFF444444u);
                XPainter_drawText(&painter, 4, XTREEVIEW_HEADER_H - 6, text,
                                  0xFF444444u);
            }
        }
    }
    /* 〔view-root〕行枚举 = 根下有效行数（Qt QTreeView::paintEvent 经
     * d->viewItems——由 layout(parent=d->root) 扁平化）。 */
    /* 〔VIEWITEMS 波2〕行枚举 = viewItems（含展开子行）。 */
    rows = xtv_visibleRows(tv);
    y = (tv->m_headerHidden ? 0 : XTREEVIEW_HEADER_H) -
        xtvw_scrollOffsetY(tv);
    focusY = 0;
    focusH = 0;
    focusRow = false;
    for (row = 0; row < rows && y < r.height; ++row) {
        XRect cell;
        bool sel;
        bool cur;
        int rh;
        /* 行隐藏生效：隐藏行不绘制（对标 Qt 隐藏行不出现在视口）。 */
        if (XTreeView_isRowHidden(tv, row)) continue;
        /* [B18 2026-11-20] 行高逐行取：wordWrap 时按内容自适应（wrap=false
         * 时恒为统一行高，与改前逐像素一致）。 */
        rh = xtv_rowHeightAt(tv, row);
        if (rh <= 0) continue; /* 防御：0 高行不占带（缓存 0 仅分配失败态）。 */
        /* [局部刷新 2026-11-22] 行墨迹纵向范围（与脏区求交）：行带
         * [y, y+rh) 内的底色/分隔线 + 展开控件竖线 cy±3（cy=y+rh/2）+
         * 非换行文本字形范围 [基线-fontHeight-3, 基线+fontHeight+3]。
         * 整行落在脏区上方 ⇒ 跳过本行全部绘制（仍推进 y 保持后续行
         * 几何）；整行落在脏区下方 ⇒ 其后行只会更低，直接收口。
         * 行带口径的等价闭式（无隐藏行、行高统一、不计上列文本/展开
         * 控件保守外扩时）：
         *   first = (dirty.y + scrollY - headerH) / rh
         *   last  = (dirty.y + dirty.height + scrollY - headerH) / rh
         * 本视图行高逐行可变（wordWrap）且有隐藏行（0 高），故按行累加
         * 判定，避免统一行高假设。 */
        inkTop = y;
        if (y + rh - 6 - fontHeight - 3 < inkTop)
            inkTop = y + rh - 6 - fontHeight - 3;
        if (y + rh / 2 - 3 < inkTop) inkTop = y + rh / 2 - 3;
        inkBottom = y + rh;
        if (y + rh - 6 + fontHeight + 3 > inkBottom)
            inkBottom = y + rh - 6 + fontHeight + 3;
        if (y + rh / 2 + 4 > inkBottom) inkBottom = y + rh / 2 + 4;
        if (inkBottom <= dirty.y) { y += rh; continue; }
        if (inkTop >= dirty.y + dirty.height) break;
        cell.x = 0;
        cell.y = y;
        cell.width = r.width;
        cell.height = rh;
        sel = view->m_selectionModel &&
              XItemSelectionModel_isSelected(
                  view->m_selectionModel, row, 0);
        cur = (view->m_currentRow == row && view->m_currentColumn == 0);
        if (sel)
            XPainter_fillRect(&painter, &cell, highlight);
        else if (view->m_alternatingRowColors && (row & 1))
            XPainter_fillRect(&painter, &cell, alternateBase);
        if (cur && !sel)
            XPainter_fillRect(&painter, &cell, highlight);
        if (tv->m_rootIsDecorated && treeColVisible &&
            xtvw_rowHasChildren(tv, row)) {
            /* 展开控件列：展开画 "-"，折叠画 "+"（对标 rootIsDecorated）；
             * 位置 = 树列单元格左缘 + indentation（与 xtvw_indicatorHit
             * 同源几何）。**仅当该行有子条目才画**（对标 Qt drawRow 的
             * `model->hasChildren(index)` 门，qtreeview.cpp:1480-1495；
             * 判据与命中同源 xtvw_rowHasChildren）。 */
            int cx = treeX + indent + 4;
            int cy = y + rh / 2;
            /* [B25 2026-11-27] 竖笔画（`+` 的那一竖）的占空：静止态 = 展开
             * 无笔画/收起全笔画（3px 半长）；动画窗口内由缓动进度插值
             * （m_animIndicator 1000=全→0=无）。这就是本视图展开/折叠的
             * **唯一可见差异**，见文件前段「展开/收起动画」的登记差异。 */
            int strokeHalf = XTREEVIEW_ANIM_STROKE_HALF;
            bool strokeWanted = !XTreeView_isExpanded(tv, row);
            if (tv->m_animActive && tv->m_animRow == row) {
                strokeHalf = (XTREEVIEW_ANIM_STROKE_HALF *
                                  (int)tv->m_animIndicator + 500) / 1000;
                strokeWanted = strokeHalf > 0;
            }
            /* [局部刷新 2026-11-22] 展开控件墨迹盒 = 横线 x∈[cx-2,cx+2]、
             * 竖线 y∈[cy-3,cy+3]（setPen 已复位 1px 笔宽）；盒外各留 1px
             * 防御余量，与脏区不相交 ⇒ 本行该元素不画（行带底色/文本仍
             * 按各自判定）。 */
            if (dirty.x < cx + 3 && dirty.x + dirty.width > cx - 3 &&
                dirty.y < cy + 4 && dirty.y + dirty.height > cy - 4) {
                XPainter_setPen(&painter, 0xFF888888u);
                XPainter_drawLine(&painter, cx - 2, cy, cx + 2, cy);
                if (strokeWanted)
                    XPainter_drawLine(&painter, cx, cy - strokeHalf,
                                      cx, cy + strokeHalf);
            }
        }
        if (!col0Hidden) {
            /* 〔SP-03〕可见行 → 根下子索引后取角色文本。
             * 〔VIEWITEMS 波2〕取数走 viewItems 索引（子行=childIndexAt）。 */
            const char* text = xtv_visibleItemText(
                self, row, 0, XItemDataRole_DisplayRole);
            /* [局部刷新 2026-11-22] 文本墨迹横向门（换行/单行共用）：
             * 脏区整体在文本左缘左侧（留 4px 字形侧承余量）⇒ 本行文本
             * 不画——省略/整形一并省掉。 */
            if (text && text[0] && dirty.x + dirty.width > textX - 4) {
                /* [L5342 2026-12-01] 条目内容一律经生效委托绘制（对标 Qt
                 * drawRow 逐格 `itemDelegateForIndex(modelIndex)->paint`，
                 * qtreeview.cpp:1852；与 XTableView.c:5110-5111/
                 * XTableWidget.c:6163-6164/XListView.c:1882-1884/
                 * XTreeWidget.c:2940 同形状）：逐格构造 XStyleOptionViewItem
                 * 并**无条件**调 XItemDelegate_paint_base——缺省委托（未
                 * 覆写 Paint）同样被消费，视图不再自绘条目文本，不存在
                 * 「自绘 + 委托」双画。
                 * 选项逐字段来源：选中/当前 → State_Selected（缺省 Paint
                 * 文本反色取 HighlightedText，与改前 ink 选择同源同参）；
                 * 勾选/装饰 features 取模型 role（缺省 Paint 经
                 * view/row/col 自持取数）；展开指示与缩进保持视图侧（Qt
                 * drawRow 的 drawBranches 分工一致，qtreeview.cpp:1841）；
                 * 焦点框保持视图侧行循环收口后统一绘制（option 不置
                 * HasFocus——Qt drawRow 亦在所有列绘制完后画框
                 * :1855-1876；本文件焦点框锁的行顶线取证不受委托框干扰）。
                 * 行带脏区裁剪与 wordWrap 逻辑保留：option 矩形仍按
                 * [textX, rightEdge) 行带内构造——换行 = 第 0 列生效宽
                 * （[B18] 换行不越列右缘），单行 = 视口宽（[省略消费
                 * 2026-11-03] 的省略可用宽 r.width−textX−4 逐位同源）；
                 * 缺省 Paint 自持 save/IntersectClip(opt.rect) 等价承担
                 * 旧内层裁剪的「不越行带」职责（显式压行高时不画到下一
                 * 行，登记于 XTreeView.h setWordWrap @note）。换行绘制
                 * 起笔/可用宽随缺省 Paint 的 textMargin 算式（每侧
                 * PM_FocusFrameHMargin+1=3，L4717 口径）内移——测高
                 * xtv_measureTreeRowContentHeight 已同步两侧内缩（同源
                 * 同参），单行省略宽与选中反色像素不变。 */
                XItemDelegate* cellDelegate =
                    XAbstractItemView_resolveDelegate(view, row, 0);
                XStyleOptionViewItem opt;
                /* [第八波 TREE] 跨行首格用视口全宽（与测高同源）；
                 * 非跨行维持既有「wrap=列宽 / 单行=视口宽」口径。 */
                bool rowSpanned = XTreeView_isFirstColumnSpanned(tv, row);
                int rightEdge =
                    (tv->m_wordWrap && col0W > 0 && !rowSpanned)
                        ? col0W : r.width;
                int itemAlign =
                    XAbstractItemView_itemTextAlignment(view, row, 0);
                int itemCheck = XAbstractItemView_itemCheckState(view, row, 0);
                XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
#if XSTYLE_ON
                /* Qt 顺序：initViewItemOption 先写缺省（displayAlignment/
                 * textElideMode/decorationSize），逐条目 role/视图开关
                 * 随后覆盖（同 XTreeWidget 的 xtw_paintCellByDelegate）。 */
                XAbstractItemView_initViewItemOption_base(view, &opt);
#endif /* XSTYLE_ON */
                opt.m_base.m_rect = (XRect){ textX, y, rightEdge - textX,
                                             rh };
                opt.m_base.m_state =
                    (sel ? XStyleState_Selected : XStyleState_None) |
                    XStyleState_Enabled | XStyleState_Item;
                opt.m_base.m_palette = XWidget_palette((XWidget*)tv);
                opt.m_base.m_text = text;
                opt.m_text = text;
                opt.m_font = XPainter_font(&painter);
                if (itemAlign != 0)
                    opt.m_displayAlignment = (uint32_t)itemAlign;
                opt.m_textElideMode =
                    (uint8_t)XAbstractItemView_textElideMode(view);
                opt.m_checkState = (itemCheck >= 0) ? (uint8_t)itemCheck : 0;
                opt.m_features =
                    tv->m_wordWrap ? XStyleOptionViewItemFeature_WrapText
                                   : XStyleOptionViewItemFeature_None;
                if (view->m_alternatingRowColors && (row & 1))
                    opt.m_features |=
                        XStyleOptionViewItemFeature_Alternate;
                /* 本库有效条目的 DisplayRole 恒存在（空串也算有值），同
                 * XListView/XTreeWidget 的 HasDisplay 口径。 */
                opt.m_features |= XStyleOptionViewItemFeature_HasDisplay;
                if (itemCheck >= 0)
                    opt.m_features |=
                        XStyleOptionViewItemFeature_HasCheckIndicator;
                XItemDelegate_paint_base(cellDelegate, &painter, &opt, view,
                                         row, 0);
            }
        }
        XPainter_setPen(&painter, 0xFFDDDDDDu);
        XPainter_drawLine(&painter, 0, y + rh - 1, r.width, y + rh - 1);
        /* [B18 2026-11-20] 记录当前行的焦点框矩形：整行框（allColumns）与
         * 单格框（false 路径）共用同一行 y/高，循环收口后统一绘制
         * （对标 qtreeview.cpp:1855-1876 drawRow 在所有列绘制完后画框）。 */
        if (row == view->m_currentRow) {
            if (rowFocusWanted) {
                focusRow = true;
                focusY = y;
                focusH = rh;
            }
            if (cellFocusWanted) {
                cellY = y;
                cellH = rh;
            }
        }
        y += rh;
    }
    /* [B18 2026-11-20] 焦点框：x=0..视口宽（Qt drawRow 的
     * `QRect(x - header->offset(), y, header->length() - x, height)`，
     * showDecorationSelected 时 x=0；本视图整行绘制口径取 0）或当前格矩形
     * （false 路径，SE_ItemViewItemFocusRect = 条目显示矩形）。两者都裁剪到
     * 视口内容区（表头下方），部分滚出视口时不侵入表头带。
     * [局部刷新 2026-11-22] 焦点框**保留整幅绘制路径**、只由上方 painter
     * 脏区裁剪收口：其几何严格落在当前行行带内（focusY/focusH = 行带，
     * 单格框同理），且 current/焦点变化走整控件 XWidget_update（见
     * XAbstractItemView_setCurrentIndex_2 / focusIn 基类链）⇒ 行带不
     * 相交时不存在需要补画的框像素，无需再按元素反算。 */
    if (focusRow && focusH > 0 && r.width > 1) {
        XRect fr;
        int contentTop = (tv->m_headerHidden ? 0 : XTREEVIEW_HEADER_H);
        XRect_init(&fr, 0, focusY, r.width, focusH);
        if (fr.y < contentTop) {
            fr.height -= contentTop - fr.y;
            fr.y = contentTop;
        }
        if (fr.y + fr.height > r.height)
            fr.height = r.height - fr.y;
        if (fr.height > 1)
            xtv_drawFocusFrame(tv, &painter, fr);
    } else if (cellFocusWanted && cellH > 0 && cellW > 1) {
        XRect cr;
        int contentTop = (tv->m_headerHidden ? 0 : XTREEVIEW_HEADER_H);
        XRect_init(&cr, cellX, cellY, cellW, cellH);
        if (cr.x < 0) {
            cr.width += cr.x;
            cr.x = 0;
        }
        if (cr.x + cr.width > r.width)
            cr.width = r.width - cr.x;
        if (cr.y < contentTop) {
            cr.height -= contentTop - cr.y;
            cr.y = contentTop;
        }
        if (cr.y + cr.height > r.height)
            cr.height = r.height - cr.y;
        if (cr.width > 1 && cr.height > 1)
            xtv_drawFocusFrame(tv, &painter, cr);
    }
    /* [B20 2026-11-20] 拖放指示线与 Qt paintEvent 尾段 paintDropIndicator
     * 同构（qabstractitemview_p.h:164-177）：门禁与形状统一由基类助手
     * 承接（showDropIndicator + DraggingState + 非空矩形；H==0 画 1px
     * 横线、否则 1px 矩形框），不再在本视图内联复制一份。
     * [局部刷新 2026-11-22] 指示线同样**保留整幅绘制路径**：拖放
     * dragEnter/dragMove/dragLeave 一律整控件 XWidget_update 标脏
     * （XAbstractItemView.c dragMoveEvent 等），PAINT 矩形恒覆盖指示线，
     * 上方 painter 裁剪只做像素收口，不会裁掉应画的位置。 */
    XAbstractItemView_drawDropIndicator(view, &painter);
    XPainter_end(&painter);
    XPainter_deinit(&painter);
}

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#endif /* XGUI_ON */
