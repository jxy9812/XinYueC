/**
 * @file       XTreeWidget.c
 * @brief      XTreeWidget 树控件实现（树条目 + 递归渲染）。
 * @details    [B22 2026-11-20] 键盘激活路径补齐：Enter/Return 在当前项
 *             上发 itemActivated（Qt 6.8 qabstractitemview.cpp:2544-2554
 *             发 activated → qtreewidget.cpp:2589-2590/2327-2331 转
 *             itemActivated）；编辑态不激活、Enter 不开编辑器（F2 才
 *             开），本机 Qt 6.8.0 offscreen 探针取证见
 *             VXTreeWidget_keyPressEvent 的注释。
 *             [B19 2026-11-20] 派生宿主真消费 B18 的两项视图开关：
 *             wordWrap=true 时每一**可见行**（顶层条目及展开子条目）按
 *             列宽经 `XItemDelegate_textHeight`（XTextLayout WrapText，
 *             与裸 XTreeView 的 xtv_measureTreeRowContentHeight 同源）
 *             测高，绘制走 `XItemDelegate_drawText` 的 WrapText 分支；
 *             uniformRowHeights=true 时全部行走首项测高（Qt
 *             defaultItemHeight，qtreeview.cpp:3583-3589/:3462-3466），
 *             wrap=false 回落统一行高（与裸视图同口径）。行 y 累计、
 *             visualItemRect/itemAt/滚动范围与绘制共用同一组行走累加
 *             函数，杜绝两套几何（并覆写基类 virtual visualRect/indexAt，
 *             编辑器/persistent editor/框架交互同源）。隐藏列在测高/
 *             表头/行绘制/列带/焦点门禁五路统一不占位。allColumnsShowFocus
 *             =true 时在持焦且 current 有效时画跨视口宽 1px 焦点框
 *             （XStylePE_FrameFocusRect，对齐 qtreeview.cpp:1693-1726/
 *             1855-1876），false 路径画当前单格框；取色按 Qt
 *             qcommonstyle.cpp:214-232 的 palette.windowText()（非
 *             ButtonText）。
 *             [局部刷新 2026-11-22] paintEvent 消费 PAINT 矩形：取
 *             XPaintEvent_rect ∩ 控件矩形 → XPainter_setClipRect
 *             (ReplaceClip)；行循环按**行墨迹包络**（行带 + 文本字形
 *             ±fontHeight+3 + 勾选框/展开器盒）跳过不相交行，表头带整段
 *             跳过、行内文本/勾选/展开器按元素横向盒收口。焦点框保留
 *             整幅绘制路径（几何恒在行带内且 current/焦点变化整控件标脏）；
 *             wrap 测高（B19）路径与行高累计原样保留。详见
 *             xtw_drawItem / xtw_drawRowBody / VXTreeWidget_paintEvent
 *             的 [局部刷新] 注释。
 *             [F 批委托 2026-11-26] 行体委托接线（对齐 Qt 6.8
 *             QTreeView::drawRow 的 `itemDelegateForIndex(index)->paint()`
 *             逐列分派，qtreeview.cpp:1852；drawRow :1675）：xtw_drawRowBody
 *             每列先
 *             解析生效委托（同 XListView/XTableView 的 resolveDelegate
 *             口径），委托**覆写 Paint 虚槽**时由 `XItemDelegate_paint_base`
 *             绘制该列内容并跳过硬编码自绘；未覆写（含内建缺省委托）回落
 *             既有自绘（零像素漂移）。行底色/分支指示器/行分隔线仍归视图。
 *             详见 xtw_paintCellByDelegate。
 * @author     XinYueC 团队
 ******************************************************************************/
#if XGUI_ON

#include <stddef.h> /* offsetof（结构体尾部布局断言）。 */

#include "XTreeWidget.h"
#include "XCommonStyle.h" /* [对齐 Qt 2026-11-03] 统一省略实现。 */

#include "XAlgorithm.h"
#include "XStringUtils.h"
#include <string.h>
#include "XMemory.h"
#include "XEvent.h"
#include "XWindowEvent.h" /* [局部刷新 2026-11-22] XPaintEvent_rect（PAINT
                             区域裁剪；与 XTreeView.c/XTableWidget.c 同范式）。 */
#include "XPainter.h"
#include "XVarList.h"
#include "XCursor.h"
#include "XWidget_Protected.h"
#include "XItemDelegate.h" /* [B19] wordWrap：XItemDelegate_textHeight /
                              XItemDelegate_drawText（与裸视图同源原语）。 */
#include "XStyleOption.h"  /* [B19] XStyleOptionViewItem / PE_FrameFocusRect。 */
#if XSTYLE_ON
#include "XStyle.h" /* [B19] XStyle_drawPrimitive_base（焦点框原语）。 */
#endif

#if XWIDGET_ON && XTABLEWIDGET_ON

#define XTW_HEADER_H 20
#define XTW_ROW_H 24
#define XTW_INDIC_HIT 10  /**< 顶层展开指示器命中带宽（绘制位于 x∈[2,6]）。 */
/* 滚动条带宽：与 XAbstractScrollArea VX_asa_resizeEvent 的 sbw=16 同源
 * （该常量未导出，本类补布局滚动条几何时按同值对齐）。 */
#define XTW_SBW 16
/* [B19 2026-11-20] wordWrap 测高口径：与裸 XTreeView.c 的
 * XTREEVIEW_WRAP_VMARGIN / XTREEVIEW_ROLE_CHECK_BOX /
 * XTREEVIEW_ROLE_CONTENT_GAP / XTREEVIEW_RESIZE_CONTENTS_PRECISION 逐值
 * 同源（那组宏是 XTreeView.c 文件私有，本文件按同值复刻并在测高函数里
 * 与绘制 insets 同参，保证两宿主同场景行高一致）。 */
#define XTW_WRAP_VMARGIN 2
#define XTW_ROLE_CHECK_BOX 12
#define XTW_ROLE_CONTENT_GAP 4
#define XTW_RESIZE_CONTENTS_PRECISION 1000

/* [B19 2026-11-20] 结构体布局锁：wordWrap 测高缓存四字段必须**追加**
 * 在既有字段之后（AGENTS.md 结构体初值铁律：中段插字段会让位置初始化
 * 器/既有偏移整体串位）。C99/MSVC 通用式（MSVC 默认 C 模式不认
 * _Static_assert）：条件不成立时负数组长度报 C2118/C2148。 */
typedef char xtw_assert_wrapHeightsTail[
    (offsetof(XTreeWidget, m_wrapHeights) >
     offsetof(XTreeWidget, m_columnCount)) ? 1 : -1];

static void VXTreeWidget_deinit(XTreeWidget* self);
static void VXTreeWidget_paintEvent(XWidget* self, XEvent* event);
/* [死码清理] VXTreeWidget_scrollContentsBy 前向声明已删除：虚表挂接点
 * 注释、函数体全仓无调用点（审计清单）。 */
/** @brief 取（并按需缓存）一可见行的有效行高（wordWrap 自适应）。
 * @param flatRow 该行在**可见前序序列表**中的下标（顶层条目及其展开
 *                子条目依次编号；同一行走累加函数体系内一致）。
 */
static int xtw_itemHeightAt(XTreeWidget* self, const XTreeWidgetItem* item,
                            int depth, int flatRow);
/* [B19] 列带/几何：定义在渲染段，命中/虚几何辅助先用后定义。 */
static int xtw_effectiveColumnWidth(const XTreeWidget* self, int column,
                                    int autoShare);
static void xtw_columnSpan(const XTreeWidget* tw, int column, int width,
                           int* outX, int* outW);

/** @brief 读取垂直滚动偏移（视口原点在内容坐标中的 y）。 */
static int xtw_scrollOffsetY(const XTreeWidget* self)
{
    XScrollBar* vbar = XAbstractScrollArea_verticalScrollBar(
        (XAbstractScrollArea*)&self->m_base.m_base);
    return vbar ? XScrollBar_value(vbar) : 0;
}

/** @brief 表头带占用的视口顶部偏移（headerHidden 时 0；对标 QTreeWidget
 *         默认 headerVisible，表头绘制于视口顶部、行带整体下移）。
 * @param self 目标控件。
 * @return 表头带高度（像素）。
 * @note 绘制/命中/滚动三路共用同一偏移口径，行带几何与鼠标命中不脱节。 */
static int xtw_headerOffset(const XTreeWidget* self)
{
    return (self && !XTreeView_isHeaderHidden(&self->m_base)) ? XTW_HEADER_H
                                                              : 0;
}
static void VXTreeWidget_mousePressEvent(XWidget* self, XEvent* event);
static void VXTreeWidget_mouseMoveEvent(XWidget* self, XEvent* event);
static void VXTreeWidget_mouseReleaseEvent(XWidget* self, XEvent* event);
static void VXTreeWidget_mouseDoubleClickEvent(XWidget* self, XEvent* event);
static void VXTreeWidget_keyPressEvent(XWidget* self, XEvent* event);
static void VXTreeWidget_wheelEvent(XWidget* self, XEvent* event);

static void xtwitem_freeSubtree(XTreeWidgetItem* item);

/* ==================== 表头分隔线拖拽调宽手势（第八轮②） ==================== */

/** @brief 分隔线手柄命中热区半径（任务口径 ±3px；对标 Qt
 *         PM_HeaderGripMargin 样式近似，qheaderview.cpp:3316）。 */
#define XTW_HANDLE_HIT 3
/** @brief 拖拽最小列宽钳位（对标 QHeaderView::minimumSectionSize 缺省
 *         20 = XHEADERVIEW_DEFAULT_MINIMUM_SECTION_SIZE 同值）。 */
#define XTW_MIN_COL_W 20

/* 手势态承载：契约头不扩字段边界下按本文件既有文件级 static 三元组
 * 同款范式（xtw_g_curChild* 先例；多实例并存时同一时刻至多一路拖拽，
 * 串行交互场景无歧义）。字段对标 Qt QHeaderViewPrivate 的
 * state=ResizeSection + d->section + d->firstPos + d->originalSize。
 * 定义置于文件前部：VXTreeWidget_deinit 的析构清防在其之前。 */
static XTreeWidget* xtw_g_resizeOwner = NULL;
static int xtw_g_resizeSection = -1; /**< 拖拽列号；-1=无手势。 */
static int xtw_g_resizePressX = -1;  /**< 按下点 x（d->firstPos）。 */
static int xtw_g_resizeOrigW = 0;    /**< 按下时生效列宽（d->originalSize）。 */
static bool xtw_g_resizeCursor = false; /**< SplitH 光标已挂（WA_SetCursor 差分）。 */

/** @brief 发射单 int 载荷信号（行号族；无监听不分配载荷）。 */
static void xtw_emitRow(XTreeWidget* self, size_t signal, int row)
{
    XVarList* arguments;
    if (!self || row < 0 || !((XObject*)self)->m_signalSlot) return;
    arguments = XVarList_Create(XVar(int, row));
    if (!arguments) return;
    XObject_emitSignal((XObject*)self, signal, arguments, NULL, NULL,
                       XEVENT_PRIORITY_NORMAL);
}

/** @brief 发射 行号+条目 双载荷信号（itemPressed/itemClicked 族）。
 *         行号恒为首参：旧 XVarList_args_1(args, int) 槽读到顶层行号
 *         不变（向后兼容）；条目为借用指针，直连槽内即时消费有效。 */
static void xtw_emitRowItem(XTreeWidget* self, size_t signal, int row,
                            const XTreeWidgetItem* item)
{
    XVarList* arguments;
    if (!self || row < 0 || !((XObject*)self)->m_signalSlot) return;
    arguments = XVarList_Create(XVar(int, row),
                                XVar(const XTreeWidgetItem*, item));
    if (!arguments) return;
    XObject_emitSignal((XObject*)self, signal, arguments, NULL, NULL,
                       XEVENT_PRIORITY_NORMAL);
}

/** @brief 全量同步内建桥模型：行=顶层行、列 0..columnCount-1 =
 *         各列文本。条目级变更走增量（setCheckState/setTextAt 直写
         *），结构性变更（增删行/排序/列数变化）后调用本函数兜底。 */
static void xtw_bridgeSync(XTreeWidget* self)
{
    XAbstractItemModel* model;
    int row;
    int col;
    if (!self || !self->m_bridgeModel) return;
    XAbstractItemModel_setDimension(self->m_bridgeModel,
                                    self->m_topCount,
                                    XTreeWidget_columnCount(self));
    for (row = 0; row < self->m_topCount; ++row) {
        XTreeWidgetItem* item = self->m_topItems[row];
        if (!item) continue;
        for (col = 0; col < XTreeWidget_columnCount(self); ++col) {
            const XString* cell = XTreeWidgetItem_textAt(item, col);
            if (cell)
                XAbstractItemModel_setData(
                    self->m_bridgeModel, row, col, cell);
        }
    }
}

/** @brief 追加一行后的**增量**模型桥同步（配 XTreeWidget_addTopLevelItem）。
 *  addTopLevelItem 是纯尾部追加：既有行的下标、文本、列数都不变，只有
 *  末行是新的。旧口径每行都调 xtw_bridgeSync 全量重扫 ⇒ 追加 N 行要跑
 *  1+2+...+N 次「逐行逐列 setData(→dataChanged 信号发射)」= O(N^2)。
 *  真实文件对话框进入大目录（/tmp 实测 4896 条目）时 xff_refresh 逐行
 *  addTopLevelItem 会累积约 4896^2*3 ≈ 7200 万次信号发射，
 *  qt-align 的 XFileDialog 用例因此 15 分钟都跑不完（WorkflowError
 *  timeout）。本函数只把维度扩到当前行数（发 rowsInserted）并写末行各列，
 *  单次 O(列数)，整轮追加 O(N*列数)。
 *  @note 行数只增不减、列数不变是纯追加路径的前提；插入/删除/排序/列数
 *        变化会挪动既有行下标，仍须走全量 xtw_bridgeSync（调用点不变）。 */
static void xtw_bridgeSyncAppendedRow(XTreeWidget* self)
{
    XAbstractItemModel* model;
    XTreeWidgetItem* item;
    int row;
    int col;
    int cols;
    if (!self || !self->m_bridgeModel) return;
    model = self->m_bridgeModel;
    cols = XTreeWidget_columnCount(self);
    XAbstractItemModel_setDimension(model, self->m_topCount, cols);
    row = self->m_topCount - 1;
    if (row < 0) return;
    item = self->m_topItems[row];
    if (!item) return;
    for (col = 0; col < cols; ++col) {
        const XString* cell = XTreeWidgetItem_textAt(item, col);
        if (cell) XAbstractItemModel_setData(model, row, col, cell);
    }
}

/** @brief 发射双 int 载荷信号（currentItemChanged：current, previous）。 */
static void xtw_emitRow2(XTreeWidget* self, size_t signal, int a, int b)
{
    XVarList* arguments;
    if (!self || !((XObject*)self)->m_signalSlot) return;
    arguments = XVarList_Create(XVar(int, a), XVar(int, b));
    if (!arguments) return;
    XObject_emitSignal((XObject*)self, signal, arguments, NULL, NULL,
                       XEVENT_PRIORITY_NORMAL);
}

/** @brief 发射无载荷信号（itemSelectionChanged）。 */
static void xtw_emitNone(XTreeWidget* self, size_t signal)
{
    if (!self || !((XObject*)self)->m_signalSlot) return;
    XObject_emitSignal((XObject*)self, signal, NULL, NULL, NULL,
                       XEVENT_PRIORITY_NORMAL);
}

/** @brief 条目 → 平铺顶层行号（线性查 m_topItems；子条目/未挂树 -1）。 */
static int xtw_topLevelRowOf(const XTreeWidget* self,
                             const XTreeWidgetItem* item)
{
    int i;
    if (!self || !item) return -1;
    for (i = 0; i < self->m_topCount; ++i) {
        if (self->m_topItems[i] == item) return i;
    }
    return -1;
}

XTreeWidgetItem* XTreeWidgetItem_create(const XString* text,
                                        XTreeWidgetItem* parent)
{
    XTreeWidgetItem* item =
        (XTreeWidgetItem*)XMalloc_System(sizeof(XTreeWidgetItem));
    if (!item) return NULL;
    XMemset(item, 0, sizeof(*item));
    item->text = text ? XString_create_copy(text) : XString_create();
    item->parent = parent;
    return item;
}

XTreeWidgetItem* XTreeWidgetItem_create_2(const char* text,
                                          XTreeWidgetItem* parent)
{
    XString* tmp = NULL;
    XTreeWidgetItem* item;
    if (text) {
        tmp = XString_create_utf8(text);
        if (!tmp) return NULL;
    }
    item = XTreeWidgetItem_create(tmp, parent);
    if (tmp) XClassDelete((XClass*)tmp);
    return item;
}

void XTreeWidgetItem_delete(XTreeWidgetItem* item)
{
    if (!item) return;
    xtwitem_freeSubtree(item);
    XFree_System(item);
}

static void xtwitem_freeSubtree(XTreeWidgetItem* item)
{
    int i;
    if (!item) return;
    for (i = 0; i < item->childCount; ++i) {
        if (item->children[i]) {
            xtwitem_freeSubtree(item->children[i]);
            XFree_System(item->children[i]);
            item->children[i] = NULL;
        }
    }
    if (item->children) XFree_System(item->children);
    if (item->text) XClassDelete((XClass*)item->text);
    if (item->extraTexts) {
        int eci;
        for (eci = 0; eci < item->extraTextCapacity; ++eci)
            if (item->extraTexts[eci])
                XClassDelete((XClass*)item->extraTexts[eci]);
        XFree_System(item->extraTexts);
        item->extraTexts = NULL;
    }
    item->extraTextCapacity = 0;
    item->children = NULL;
    item->childCount = 0;
    item->childCapacity = 0;
    item->text = NULL;
}

const XString* XTreeWidgetItem_text(const XTreeWidgetItem* item)
{ return (item && item->text) ? item->text : NULL; }

const char* XTreeWidgetItem_text_2(const XTreeWidgetItem* item)
{
    const XString* s;
    s = XTreeWidgetItem_text(item);
    return s ? XString_toUtf8(s) : "";
}

void XTreeWidgetItem_setText(XTreeWidgetItem* item, const XString* text)
{
    if (!item) return;
    if (!item->text) item->text = XString_create();
    if (!item->text) return;
    if (text)
        XString_assign(item->text, text);
    else
        XString_assign_utf8(item->text, "");
    /* itemChanged(row) 真实发射点：顶层条目文本变化后按 owner 定位
     * 平铺行号发射；子条目（无子行号）与未挂树条目不发射。 */
    if (item->owner) {
        XTreeWidget* owner = item->owner;
        int row = xtw_topLevelRowOf(owner, item);
        if (row >= 0) {
            XTreeWidget_itemChanged_signal(owner, row);
            /* 四期②：列 0 桥模型同格直写（dataChanged）——与 setTextAt
             * 列 1+ 两向对称（此前列 0 只发信号不回写，条目→模型方向
             * 不对称，编辑器经模型读到的仍是旧值）。必须走
             * XString_toUtf8：桥模型重载取 UTF-8 文本（AGENTS.md：
             * XString 是内码缓冲）。同值闸：模型→条目链（桥槽列 0 复用
             * 本函数写条目）重入时模型已同值，跳过 setData ⇒ 不产生
             * 冗余第二拍 dataChanged（模型层无同值早退，闸只能在这里）；
             * 空串归一口径与桥槽 :444 同款。 */
            if (owner->m_bridgeModel) {
                const char* modelCur = XAbstractItemModel_data_2(
                    owner->m_bridgeModel, row, 0);
                const char* next = text ? XString_toUtf8(text) : NULL;
                if (XStrcmp(modelCur ? modelCur : "",
                            next ? next : "") != 0)
                    XAbstractItemModel_setData_2(
                        owner->m_bridgeModel, row, 0, next);
            }
        }
    }
}

void XTreeWidgetItem_setText_2(XTreeWidgetItem* item, const char* text)
{
    XString* tmp = NULL;
    if (text) {
        tmp = XString_create_utf8(text);
        if (!tmp) return;
    }
    XTreeWidgetItem_setText(item, tmp);
    if (tmp) XClassDelete((XClass*)tmp);
}

const XString* XTreeWidgetItem_textAt(const XTreeWidgetItem* item,
                                      int column)
{
    if (!item || column < 0) return NULL;
    if (column == 0) return item->text;
    if (column - 1 >= item->extraTextCapacity) return NULL;
    return item->extraTexts[column - 1];
}

const char* XTreeWidgetItem_textAt_2(const XTreeWidgetItem* item,
                                     int column)
{
    const XString* s = XTreeWidgetItem_textAt(item, column);
    const char* utf8;
    /* Qt text(column) 对未写入/越界列返回空 QString ⇒ UTF-8 访问为空串
       （quality/genuine null QString 的区分留给 XTreeWidgetItem_textAt 的
       NULL 返回）。注意 XString_toUtf8 对**空串**返回 NULL（XString.c
       空串早退），此处归一为 ""——否则表头/item 的「已存在但未写文本」
       会以 NULL 泄露给 strcmp 调用方。 */
    if (!s) return "";
    utf8 = XString_toUtf8(s);
    return utf8 ? utf8 : "";
}

/** @brief 列 1+ 文本槽定位（懒分配；失败返回 NULL）。
 *  @note  容量按需倍增（起点 4），分配失败返回 NULL 不部分写入。 */
static XString** xtwitem_ensureExtraSlot(XTreeWidgetItem* item, int column)
{
    int need = column; /* 列 col -> 下标 col-1，需容量 >= column。 */
    int capacity;
    XString** grown;
    if (item->extraTextCapacity >= need) return item->extraTexts;
    capacity = item->extraTextCapacity ? item->extraTextCapacity : 4;
    while (capacity < need) capacity *= 2;
    grown = (XString**)XRealloc_System(
        item->extraTexts,
        (size_t)capacity * sizeof(XString*));
    if (!grown) return NULL;
    XMemset(grown + item->extraTextCapacity, 0,
            (size_t)(capacity - item->extraTextCapacity) *
                sizeof(XString*));
    item->extraTexts = grown;
    item->extraTextCapacity = capacity;
    return item->extraTexts;
}

void XTreeWidgetItem_setTextAt(XTreeWidgetItem* item, int column,
                               const XString* text)
{
    XString** slots;
    if (!item || column < 0) return;
    if (column == 0) {
        XTreeWidgetItem_setText(item, text);
        return;
    }
    slots = xtwitem_ensureExtraSlot(item, column);
    if (!slots) return;
    if (!slots[column - 1]) {
        slots[column - 1] = XString_create();
        if (!slots[column - 1]) return;
    }
    if (text)
        XString_assign(slots[column - 1], text);
    else
        XString_assign_utf8(slots[column - 1], "");
    /* itemChanged(row)：与列 0 同口径（顶层挂载条目按 owner 定位行
     * 号发射；子条目与未挂树条目不发射）。 */
    if (item->owner) {
        XTreeWidget* owner = item->owner;
        int row = xtw_topLevelRowOf(owner, item);
        if (row >= 0) {
            XTreeWidget_itemChanged_signal(owner, row);
            /* 四期②：桥模型同格直写（dataChanged）。
             * 注意必须走 XString_toUtf8：桥模型的重载取 UTF-8 文本
             * （XAbstractItemModel_setData_2 的 const char* 形参），
             * 直接把 XString* 传进去编译器只给指针不兼容告警，运行期
             * 会把 XString 结构体内存当 C 串读（AGENTS.md：XString 是
             * 内码缓冲，取 UTF-8 一律走 XString_toUtf8）。 */
            if (owner->m_bridgeModel)
                XAbstractItemModel_setData_2(
                    owner->m_bridgeModel, row, column,
                    text ? XString_toUtf8(text) : NULL);
        }
    }
}

void XTreeWidgetItem_setTextAt_2(XTreeWidgetItem* item, int column,
                                 const char* text)
{
    XString* tmp = NULL;
    if (text) {
        tmp = XString_create_utf8(text);
        if (!tmp) return;
    }
    XTreeWidgetItem_setTextAt(item, column, tmp);
    if (tmp) XClassDelete((XClass*)tmp);
}

/** @brief 模型 dataChanged→条目文本回写桥（P0-30 写入面，2026-11-13）。
 *  对标 XTableWidget 的 xtw_modelDataChangedSlot 先例（XTableWidget.c
 *  :1609-1652；Qt 侧 QTableModel/QTreeModel 即唯一存储、构造时连接
 *  dataChanged 转发 itemChanged，qtablewidget.cpp:1631-1632 同形）。
 *  编辑提交链（xaiv_commitCore→缺省 setModelData→
 *  XAbstractItemView_setItemText→桥模型 setData）只落模型，而条目才是
 *  本控件的显示事实源——此前「editItem 提交后条目文本不变、画面看不到
 *  修改」。槽内把变更回写条目并按既有口径发射 itemChanged(row)
 *  （列 0 由 XTreeWidgetItem_setText 内发射，列 1+ 按 setTextAt 同口径
 *  在此发射），随后整树 update 触发重绘。
 *  回环抑制：条目侧 setTextAt 列 1+ 会回写模型再发 dataChanged 重入
 *  本槽，此时条目文本与模型已同值 ⇒ 同值早退收口（NULL/空串归一，
 *  XString_toUtf8 对空串返回 NULL 的口径见 XTreeWidgetItem_textAt_2
 *  头注）。桥写入恒为单格（右下==左上），按先例只读前两参。 */
static void xtw_modelDataChangedSlot(XObject* receiver, XVarList* args)
{
    XTreeWidget* self = (XTreeWidget*)receiver;
    XTreeWidgetItem* item;
    const char* text;
    const char* cur;
    int row = -1;
    int col = -1;

    if (!self || !args) return;
    /* [args_N 遮蔽陷阱] 解包整段放块内，同块取值拷出（同 XTableWidget）。 */
    {
        XVarList_args_2(args, int, vr, int, vc);
        row = vr;
        col = vc;
    }
    if (!self->m_bridgeModel) return;
    if (row < 0 || row >= self->m_topCount) return;
    if (col < 0 || col >= self->m_columnCount) return;
    item = self->m_topItems[row];
    if (!item) return;
    text = XAbstractItemModel_data_2(self->m_bridgeModel, row, col);
    if (col == 0) {
        /* 同值早退：条目 setter 链触发的 dataChanged 重入在此收口。 */
        cur = item->text ? XString_toUtf8(item->text) : NULL;
        if (strcmp(cur ? cur : "", text ? text : "") == 0) return;
        {
            XString* tmp = text ? XString_create_utf8(text) : NULL;
            /* 内含 itemChanged(row) 发射（真实发射点，见该函数头注）。 */
            XTreeWidgetItem_setText(item, tmp);
            if (tmp) XClassDelete((XClass*)tmp);
        }
        XWidget_update((XWidget*)self);
        return;
    }
    {
        /* 列 1+：extraTexts[col-1] 直写（不回写模型——数据本来自模型，
         * 防回环）；itemChanged(row) 与 setTextAt 列 1+ 同口径在此发射。 */
        XString** slots = xtwitem_ensureExtraSlot(item, col);
        if (!slots) return;
        cur = slots[col - 1] ? XString_toUtf8(slots[col - 1]) : NULL;
        if (strcmp(cur ? cur : "", text ? text : "") == 0) return;
        if (!slots[col - 1]) {
            slots[col - 1] = XString_create_utf8(text ? text : "");
            if (!slots[col - 1]) return;
        } else {
            XString_assign_utf8(slots[col - 1], text ? text : "");
        }
        XTreeWidget_itemChanged_signal(self, row);
        XWidget_update((XWidget*)self);
    }
}

int XTreeWidgetItem_checkState(const XTreeWidgetItem* item)
{
    return item ? item->checkState : 0; /* NULL 视为 Unchecked。 */
}

void XTreeWidgetItem_setCheckState(XTreeWidgetItem* item, int state)
{
    int row;
    if (!item) return;
    if (state != XItemCheckState_Unchecked &&
        state != XItemCheckState_PartiallyChecked &&
        state != XItemCheckState_Checked)
        state = XItemCheckState_Unchecked;
    if (item->checkState == state) return;
    item->checkState = state;
    /* itemChanged(row)：与文本 setter 同口径（顶层挂载条目按 owner
     * 定位行号发射；子条目与未挂树条目不发射）。 */
    if (item->owner) {
        row = xtw_topLevelRowOf(item->owner, item);
        if (row >= 0) XTreeWidget_itemChanged_signal(item->owner, row);
    }
}

bool XTreeWidgetItem_addChild(XTreeWidgetItem* item,
                              XTreeWidgetItem* child)
{
    XTreeWidgetItem** grown;
    if (!item || !child) return false;
    if (item->childCount >= item->childCapacity) {
        int cap = item->childCapacity > 0 ? item->childCapacity * 2 : 4;
        grown = (XTreeWidgetItem**)XRealloc_System(
            item->children, sizeof(XTreeWidgetItem*) * (size_t)cap);
        if (!grown) return false;
        item->children = grown;
        item->childCapacity = cap;
    }
    item->children[item->childCount++] = child;
    child->parent = item;
    if (item->owner) {
        XTreeWidget* owner = item->owner;
        if (owner->m_invisibleRoot == item) {
            /* 不可见根挂载：children 扩容后回写控件共享存储，
             * 新顶层条目挂 owner（对标 addTopLevelItem 语义）。 */
            owner->m_topItems = item->children;
            owner->m_topCount = item->childCount;
            owner->m_topCapacity = item->childCapacity;
            child->owner = owner;
            XWidget_update((XWidget*)owner);
        }
    }
    return true;
}

int XTreeWidgetItem_childCount(const XTreeWidgetItem* item)
{ return item ? item->childCount : 0; }

XTreeWidgetItem* XTreeWidgetItem_child(const XTreeWidgetItem* item,
                                       int index)
{
    if (!item || index < 0 || index >= item->childCount) return NULL;
    return item->children[index];
}

int XTreeWidgetItem_indexOfChild(const XTreeWidgetItem* item,
                                 const XTreeWidgetItem* child)
{
    /* 对标 QTreeWidgetItem::indexOfChild（qtreewidget.h:153）：返回子条目
       序号；非子条目或任一方为空返回 -1（Qt 同）。 */
    int i;
    if (!item || !child) return -1;
    for (i = 0; i < item->childCount; ++i) {
        if (item->children[i] == child) return i;
    }
    return -1;
}

int XTreeWidgetItem_columnCount(const XTreeWidgetItem* item)
{
    int cols;
    int c;
    if (!item) return 0;
    /* 对标 QTreeWidgetItem::columnCount（qtreewidget.h:152：values.size()，
       列 0 即主文本，逐列文本从列 1 起）。本库列 1+ 懒分配 ⇒ 取最右非空
       列的列号 + 1；主文本槽被释放（Qt values.resize(0) 的映射）且无
       逐列文本时为 0 列，否则至少 1 列。 */
    cols = item->text ? 1 : 0;
    for (c = item->extraTextCapacity - 1; c >= 0; --c) {
        if (item->extraTexts && item->extraTexts[c]) {
            if (c + 2 > cols) cols = c + 2;
            break;
        }
    }
    return cols;
}

/* ==================== XTreeWidget ==================== */

/** @brief 不可见根条目与顶层存储双向同步（widget → 根方向）。
 * @param self 目标控件。
 * @note 根条目 children 借用 m_topItems；顶层存储指针/数量变化的
 *       入口（扩容/插入/移除/清空）末尾调用，保证根视图恒一致。 */
static void xtw_syncRoot(XTreeWidget* self)
{
    if (!self || !self->m_invisibleRoot) return;
    self->m_invisibleRoot->children = self->m_topItems;
    self->m_invisibleRoot->childCount = self->m_topCount;
    self->m_invisibleRoot->childCapacity = self->m_topCapacity;
}

/** @brief 创建表头条目骨架（columns 个空列文本）。
 * @param columns 列数（列的文本数）。
 * @return 新表头条目；分配失败返回 NULL（已写列随 head 析构）。
 * @note 对齐 Qt：表头即条目，列的标签取 `headerItem()->text(column)`
 *       （不是子条目，qtreewidget.cpp:77-86 + QTreeModel::setColumnCount）。
 *       列 1+ 的文本经 setTextAt 建槽（空串），保证
 *       XTreeWidgetItem_columnCount(head)==columns。
 */
static XTreeWidgetItem* xtw_createHeaderItem(int columns)
{
    XTreeWidgetItem* head = XTreeWidgetItem_create(NULL, NULL);
    int i;
    if (!head) return NULL;
    for (i = 0; i < columns; ++i)
        XTreeWidgetItem_setTextAt_2(head, i, "");
    return head;
}

/** @brief 写入指定列表头文本（setHeaderItem 回填路径；扩容清零规则
 *         与 setHeaderLabels 一致）。 */
static void xtw_setHeaderLabelAt(XTreeWidget* self, int index,
                                 const char* text)
{
    if (!self || index < 0) return;
    if (index >= self->m_headerCapacity) {
        int cap = self->m_headerCapacity > 0 ? self->m_headerCapacity : 4;
        XString** grown;
        while (cap <= index) cap *= 2;
        grown = (XString**)XRealloc_System(
            self->m_headerLabels, sizeof(XString*) * (size_t)cap);
        if (!grown) return;
        XMemset(grown + self->m_headerCapacity, 0,
                sizeof(XString*) * (size_t)(cap - self->m_headerCapacity));
        self->m_headerLabels = grown;
        self->m_headerCapacity = cap;
    }
    if (!self->m_headerLabels[index])
        self->m_headerLabels[index] = XString_create();
    if (self->m_headerLabels[index])
        XString_assign_utf8(self->m_headerLabels[index],
                            text ? text : "");
    if (index + 1 > self->m_headerCount)
        self->m_headerCount = index + 1;
}

/** @brief 原子地裁剪/补齐条目列数（Qt QTreeWidgetItem::values.resize 等价）。
 * @param item 目标条目（可为 NULL：空操作）。
 * @param columns 目标列数（>=0）。
 * @note 缩列释放被裁列的文本并置 NULL（列 1+ 走 extraTexts，列 0 是
 *       text 主槽）；columns==0 时连通主文本一起释放，对应 Qt 的
 *       values.resize(0)（此时 columnCount()==0）。
 */
static void xtw_itemSetColumnCount(XTreeWidgetItem* item, int columns)
{
    int start;
    int i;
    if (!item || columns < 0) return;
    if (columns == 0) {
        if (item->text) {
            XClassDelete((XClass*)item->text);
            item->text = NULL;
        }
    } else if (!item->text) {
        item->text = XString_create();
    }
    /* extraTexts 的下标 j 承载列 j+1：保留列 0..columns-1 ⇒ 保留下标
       j <= columns-2 ⇒ 从下标 max(columns-1,0) 起释放。 */
    start = columns > 0 ? columns - 1 : 0;
    for (i = start; i < item->extraTextCapacity; ++i) {
        if (item->extraTexts && item->extraTexts[i]) {
            XClassDelete((XClass*)item->extraTexts[i]);
            item->extraTexts[i] = NULL;
        }
    }
}

/** @brief 确保顶层条目数组与单元格部件表行容量（两者同倍增策略同步
 *         扩容，保证 [row] 下标对齐；新增区域清零）。
 * @return 条目表与部件行表是否都能容纳 need 行（m_topExpanded 自带
 *         容量防护，不参与判定）；扩容失败时容量可能部分推进，调用方
 *         不得按下标 need-1 写入，下次挂载按需重试。 */
static bool xtw_ensureTop(XTreeWidget* self, int need)
{
    XTreeWidgetItem** grown;
    XWidget*** cgrown;
    bool* egrown;
    int cap = self->m_topCapacity > 0 ? self->m_topCapacity : 4;
    if (need <= self->m_topCapacity)
        return !self->m_cellWidgets || self->m_cellRowCapacity >= need;
    while (cap < need) cap *= 2;
    grown = (XTreeWidgetItem**)XRealloc_System(
        self->m_topItems, sizeof(XTreeWidgetItem*) * (size_t)cap);
    if (grown) {
        self->m_topItems = grown;
        self->m_topCapacity = cap;
    }
    /* 部件表行数组与条目数组同容量扩容（行下标一一对应）；失败时保持
     * NULL，后续挂载入口按需重试（列扩容参照 XTableWidget
     * xtw_ensureCols 模式）。 */
    cgrown = (XWidget***)XRealloc_System(
        self->m_cellWidgets, sizeof(XWidget**) * (size_t)cap);
    if (cgrown) {
        XMemset(cgrown + self->m_cellRowCapacity, 0,
                sizeof(XWidget**) * (size_t)(cap - self->m_cellRowCapacity));
        self->m_cellWidgets = cgrown;
        self->m_cellRowCapacity = cap;
    }
    /* 展开状态表同容量扩容（新增区清零=折叠；挂载入口对新行显式置
     * 展开，与历史"子树恒绘制"默认一致）。 */
    egrown = (bool*)XRealloc_System(
        self->m_topExpanded, sizeof(bool) * (size_t)cap);
    if (egrown) {
        XMemset(egrown + self->m_topExpCapacity, 0,
                sizeof(bool) * (size_t)(cap - self->m_topExpCapacity));
        self->m_topExpanded = egrown;
        self->m_topExpCapacity = cap;
    }
    /* 顶层存储指针可能已更换：同步不可见根借用视图。 */
    xtw_syncRoot(self);
    return self->m_topCapacity >= need &&
           (!self->m_cellWidgets || self->m_cellRowCapacity >= need);
}

/** @brief 确保单元格部件表列容量：对每行已分配的列指针表倍增扩容并
 *         清零新增区（对标 XTableWidget xtw_ensureCols；懒分配的行
 *         跳过，挂载时按当时容量补齐）。 */
static void xtw_ensureCellCols(XTreeWidget* self, int cols)
{
    int cap = self->m_cellColCapacity > 0 ? self->m_cellColCapacity : 4;
    int i;
    bool ok = true;
    if (cols <= self->m_cellColCapacity) return;
    while (cap < cols) cap *= 2;
    for (i = 0; i < self->m_topCount; ++i) {
        XWidget** row = self->m_cellWidgets ? self->m_cellWidgets[i] : NULL;
        XWidget** grown;
        if (!row) continue;
        grown = (XWidget**)XRealloc_System(
            row, sizeof(XWidget*) * (size_t)cap);
        if (!grown) { ok = false; continue; }
        XMemset(grown + self->m_cellColCapacity, 0,
                sizeof(XWidget*) * (size_t)(cap - self->m_cellColCapacity));
        self->m_cellWidgets[i] = grown;
    }
    /* 保守推进：任一行扩容失败则不更新全局列容量（已扩容的行表只会
     * 偏大，安全；下次调用对失败行重试），避免按旧小容量越界写入。 */
    if (!ok) return;
    self->m_cellColCapacity = cap;
}

/** @brief 取指定行已分配的部件列指针表（懒分配；失败返回 NULL）。 */
static XWidget** xtw_cellRowEnsure(XTreeWidget* self, int row)
{
    XWidget** table;
    if (!self->m_cellWidgets || row >= self->m_cellRowCapacity) return NULL;
    table = self->m_cellWidgets[row];
    if (!table) {
        table = (XWidget**)XMalloc_System(
            sizeof(XWidget*) * (size_t)(self->m_cellColCapacity > 0
                                            ? self->m_cellColCapacity
                                            : 1));
        if (!table) return NULL;
        XMemset(table, 0,
                sizeof(XWidget*) * (size_t)(self->m_cellColCapacity > 0
                                                ? self->m_cellColCapacity
                                                : 1));
        self->m_cellWidgets[row] = table;
    }
    return table;
}

/** @brief 滚动使指定平铺行可见（EnsureVisible 语义；几何取
 *         XTreeWidget_visualItemRect，滚动范围由滚动条自身收敛）。 */
static void xtw_scrollRowVisible(XTreeWidget* self, int row)
{
    XAbstractScrollArea* area = (XAbstractScrollArea*)&self->m_base.m_base;
    XScrollBar* vbar = XAbstractScrollArea_verticalScrollBar(area);
    XWidget* viewport = XAbstractScrollArea_viewport(area);
    XRect r;
    int visibleH;
    int value;
    int target;
    if (!vbar) return;
    visibleH = viewport ? XWidget_height(viewport) : 0;
    if (visibleH <= 0) return;
    r = XTreeWidget_visualItemRect(self, row);
    value = XScrollBar_value(vbar);
    target = value;
    /* 行带在表头带之下（screen y = headerOffset + 行带 y − 滚动值）：
     * 可见窗口为 [headerOffset, visibleH]，两边界条件随之收口。 */
    if (r.y + xtw_headerOffset(self) < value)
        target = r.y;
    else if (r.y + r.height > value + visibleH - xtw_headerOffset(self))
        target = r.y + r.height + xtw_headerOffset(self) - visibleH;
    if (target != value) XScrollBar_setValue(vbar, target);
}

/** @brief 查询行高有效值（未配置回退 24；同绘制/命中口径）。
 *  @note [B19 2026-11-20] 这是 wordWrap 自适应前的**统一行高/下限**：
 *        wrap=true 且 uniformRowHeights=false 时，逐可见行有效行高由
 *        xtw_itemHeightAt 给出（不低于本值）；其余情形与改前逐像素一致。 */
static int xtw_effectiveRowHeight(const XTreeWidget* self)
{
    return (self && self->m_base.m_rowHeight > 0) ? self->m_base.m_rowHeight
                                                  : XTW_ROW_H;
}

static int xtw_subtreeRows(const XTreeWidgetItem* item);

/* ==================== wordWrap 逐可见行测高（[B19 2026-11-20]） ==========
 * 与裸 XTreeView 的 xtv_rowHeightAt 同口径：
 *   - floor = 统一行高（m_rowHeight，缺省 24）；
 *   - wordWrap 关闭 / 无条目 ⇒ floor；
 *   - uniformRowHeights=true ⇒ 全部行走**首项**测高（Qt defaultItemHeight，
 *     qtreeview.cpp:3583-3589/:3462-3466；见 xtw_uniformItemHeight）；
 *   - 否则逐可见列按列宽经 `XItemDelegate_textHeight`（XTextLayout
 *     WrapText）测内容高（单行文本高/勾选占位/换行总高取最大，互不
 *     叠加），再与 floor 取最大。
 * 差异仅在条目源：裸视图按模型行取文本，本控件按自持条目树取（列 0 用
 * XTreeWidgetItem_text_2，列 1+ 用 textAt_2），勾选态取条目自身。
 * 缓存按**可见前序序号**（顶层条目及其展开子条目依次编号）下标，生成号
 * 覆盖全部输入（视图宽/列宽/列隐藏/字体/缩进/行高/条目指针/深度/勾选/
 * 文本），因此结构增删、文本改写、列宽/字体变化都会自然失效，无需外部
 * 失效钩子（列宽 setter 在 XTreeView.c，宿主侧拿不到信号）。 */

/** @brief 自动铺满均摊份额（与 xtw_columnSpan/裸视图 xtv_autoColumnShare
 *         同式：显式列宽合计之外的剩余宽按自动列数均分，向下取整）。 */
static int xtw_autoColumnShare(const XTreeWidget* self, int cols)
{
    int fixedSum = 0;
    int autoCount = 0;
    int width;
    int c;
    if (!self || cols <= 0) return 0;
    width = XWidget_width((const XWidget*)self);
    for (c = 0; c < cols; ++c) {
        int w;
        if (XTreeView_isColumnHidden(&self->m_base, c)) continue;
        w = XTreeView_columnWidth(&self->m_base, c);
        if (w > 0) fixedSum += w;
        else ++autoCount;
    }
    return (autoCount > 0 && width > fixedSum)
               ? (width - fixedSum) / autoCount
               : 0;
}

/** @brief 测高缓存按行扩容（倍增；新增槽位高度 0、生成号 0=无效）。
 *  @return 容量足够（含扩容成功）返回 true；分配失败/超上限返回 false。 */
static bool xtw_wrapHeightsEnsure(XTreeWidget* self, int need)
{
    int cap;
    int oldCap;
    if (!self) return false;
    if (need < 0) need = 0;
    /* 与裸视图同口径：行高/生成号表用 int16_t 计数，超过 32767 行不建
     * 缓存，逐次测量（不溢出/不误截断）。 */
    if (need > 0x7FFF) return false;
    if (need <= self->m_wrapHeightCapacity) {
        if (need > self->m_wrapHeightCount)
            self->m_wrapHeightCount = (int16_t)need;
        return true;
    }
    oldCap = self->m_wrapHeightCapacity;
    cap = oldCap > 0 ? oldCap : 16;
    while (cap < need) cap *= 2;
    if (cap > 0x7FFF) cap = 0x7FFF;
    {
        int16_t* heights = (int16_t*)XRealloc_System(
            self->m_wrapHeights, sizeof(int16_t) * (size_t)cap);
        uint32_t* stamps;
        if (!heights) return false;
        self->m_wrapHeights = heights;
        stamps = (uint32_t*)XRealloc_System(
            self->m_wrapStamps, sizeof(uint32_t) * (size_t)cap);
        if (!stamps) return false; /* 两表容量必须同步推进，下次整体重试。 */
        self->m_wrapStamps = stamps;
    }
    XMemset(self->m_wrapHeights + oldCap, 0,
            sizeof(int16_t) * (size_t)(cap - oldCap));
    XMemset(self->m_wrapStamps + oldCap, 0,
            sizeof(uint32_t) * (size_t)(cap - oldCap));
    self->m_wrapHeightCapacity = (int16_t)cap;
    self->m_wrapHeightCount = (int16_t)need;
    return true;
}

/** @brief 混入一个 32 位值（FNV-1a 乘子；与裸视图生成号同族）。 */
static uint32_t xtw_wrapMix(uint32_t h, uint32_t v)
{
    return (h ^ v) * 16777619u;
}

/** @brief 往哈希里混入 UTF-8 串（NULL 按空串并加分隔哨兵）。 */
static uint32_t xtw_wrapHashString(uint32_t h, const char* s)
{
    if (!s) return xtw_wrapMix(h, 0x85EBCA6Bu);
    while (*s)
        h = xtw_wrapMix(h, (unsigned char)*s++);
    return xtw_wrapMix(h, 0x7F4A7C15u); /* 串分隔，防跨串拼接歧义。 */
}

/** @brief 计算一行的测高生成号（全部输入参与，0 为无效哨兵）。
 *  @param font 与测高/绘制**同一份解析后字体**（XWidget_font 结果）：
 *              宿主未显式 setFont 时生效字体来自父链/应用缺省，直接读
 *              原始 m_font 会把「应用默认字体变化」漏出签名。
 *  @details 字体按实际影响断行的属性逐项混入（家族/样式名/点大/像素大/
 *           字重/样式/拉伸/字母与词间距）；逐列文本按字节混入（条目文本
 *           setter 无统一失效点，子条目更没有 owner 可定位所属树）。 */
static uint32_t xtw_wrapStamp(const XTreeWidget* self,
                              const XTreeWidgetItem* item, int depth,
                              const XFont* font)
{
    int cols;
    int c;
    uint32_t s = 2166136261u;
    if (!self || !item || !font) return 0;
    cols = XTreeWidget_columnCount(self);
    s = xtw_wrapMix(s, (uint32_t)font->m_pixelSize);
    s = xtw_wrapMix(s, (uint32_t)(int)(font->m_pointSizeF * 100.0));
    s = xtw_wrapMix(s, (uint32_t)font->m_weight);
    s = xtw_wrapMix(s, (uint32_t)font->m_style);
    s = xtw_wrapMix(s, (uint32_t)font->m_stretch);
    s = xtw_wrapMix(s, (uint32_t)font->m_letterSpacing);
    s = xtw_wrapMix(s, (uint32_t)(int)(font->m_letterSpacingValue * 100.0));
    s = xtw_wrapMix(s, (uint32_t)font->m_wordSpacing);
    s = xtw_wrapMix(s, (uint32_t)(int)(font->m_wordSpacingValue * 100.0));
    s = xtw_wrapMix(s, (uint32_t)font->m_letterSpacingType);
    s = xtw_wrapHashString(
        s, font->m_family ? XString_toUtf8(font->m_family) : NULL);
    s = xtw_wrapHashString(
        s, font->m_styleName ? XString_toUtf8(font->m_styleName) : NULL);
    s = xtw_wrapMix(s, (uint32_t)XWidget_width((const XWidget*)self));
    s = xtw_wrapMix(s, (uint32_t)self->m_base.m_indentation);
    s = xtw_wrapMix(s, (uint32_t)self->m_base.m_rowHeight);
    s = xtw_wrapMix(s, self->m_base.m_wordWrap ? 0x9E3779B9u : 0x85EBCA6Bu);
    s = xtw_wrapMix(s, self->m_base.m_uniformRowHeights ? 0x27D4EB2Fu
                                                        : 0x165667B1u);
    s = xtw_wrapMix(s, (uint32_t)cols);
    for (c = 0; c < cols; ++c) {
        const char* text = (c == 0) ? XTreeWidgetItem_text_2(item)
                                    : XTreeWidgetItem_textAt_2(item, c);
        s = xtw_wrapMix(s, XTreeView_isColumnHidden(&self->m_base, c) ? 1u : 0u);
        s = xtw_wrapMix(s, (uint32_t)XTreeView_columnWidth(&self->m_base, c));
        s = xtw_wrapMix(s, text ? 1u : 0u);
        if (text) {
            while (*text)
                s = xtw_wrapMix(s, (unsigned char)*text++);
        }
        s = xtw_wrapMix(s, 0x7F4A7C15u); /* 列分隔符，防跨列拼接歧义。 */
    }
    s = xtw_wrapMix(s, (uint32_t)(uintptr_t)item);
    s = xtw_wrapMix(s, (uint32_t)depth);
    s = xtw_wrapMix(s, (uint32_t)item->checkState);
    return s ? s : 0x9E3779B9u;
}

/** @brief 测算一个条目在给定深度下的换行内容高（逐可见列取最大；
 *         不含统一行高下限）。
 *
 *         与绘制同参：列 0 文本左缘 = indentation×depth + 12（勾选时再
 *         +16，即复选框 12 + 内容间隔 4），列 1+ 为列 x + 4；可用宽再扣
 *         右内边距 XITEMDELEGATE_TEXT_HMARGIN。树列固定为列 0（本控件自绘
 *         始终把缩进/指示器画在列 0；树位置列切换不改变宿主绘制，故测高
 *         跟随绘制而非裸视图的 treePosition）。只计可见列，列数按
 *         XTW_RESIZE_CONTENTS_PRECISION 截断（与裸视图一致）。
 *
 * @param self 目标控件（非 NULL 且模型/条目可用）。
 * @param item 条目（非 NULL）。
 * @param depth 条目深度（顶层 0、子条目递增）。
 * @param viewFont 解析后的生效字体（与测高生成号/绘制同源；非 NULL）。
 * @return 内容高（像素；空文本行返回单行字高）。
 */
static int xtw_measureItemContentHeight(const XTreeWidget* self,
                                        const XTreeWidgetItem* item,
                                        int depth, const XFont* viewFont)
{
    int cols;
    int c;
    int processed = 0;
    int rowContent = 0;
    int autoShare;
    int indent;
    if (!self || !item || !viewFont) return 0;
    cols = XTreeWidget_columnCount(self);
    if (cols <= 0) return 0;
    autoShare = xtw_autoColumnShare(self, cols);
    /* 与 xtw_drawItem 的缩进取值同式（0 回退 20）：测宽与绘制必须同源，
     * 否则子条目在 indentation=0 时多排一行溢出。 */
    indent = (self->m_base.m_indentation > 0)
                 ? (int)self->m_base.m_indentation
                 : 20;
    for (c = 0; c < cols && processed < XTW_RESIZE_CONTENTS_PRECISION; ++c) {
        const char* text;
        int cellW;
        int lineH;
        int single;
        int cellH;
        int inset;
        int availW;
        bool checked;
        if (XTreeView_isColumnHidden(&self->m_base, c)) continue;
        ++processed;
        cellW = XTreeView_columnWidth(&self->m_base, c);
        if (cellW <= 0) cellW = autoShare;
        text = (c == 0) ? XTreeWidgetItem_text_2(item)
                        : XTreeWidgetItem_textAt_2(item, c);
        checked = (c == 0) && (item->checkState != XItemCheckState_Unchecked);
        lineH = XPainter_textAscent(viewFont) +
                XPainter_textDescent(viewFont);
        /* 单行贡献：文本一行 + 勾选框的最小高度（与裸视图测高同式）。 */
        single = lineH;
        if (checked && XTW_ROLE_CHECK_BOX > single)
            single = XTW_ROLE_CHECK_BOX;
        inset = (c == 0) ? (indent * depth + 12) : 4;
        if (checked) inset += XTW_ROLE_CHECK_BOX + XTW_ROLE_CONTENT_GAP;
        availW = cellW - inset - XITEMDELEGATE_TEXT_HMARGIN;
        if (availW < 1) availW = 1;
        cellH = single;
        if (text && text[0]) {
            XStyleOptionViewItem opt;
            int wrapped;
            XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
            opt.m_base.m_rect = (XRect){ 0, 0, cellW,
                                         xtw_effectiveRowHeight(self) };
            opt.m_text = text;
            opt.m_font = viewFont;
            opt.m_displayAlignment = 0; /* 宿主自绘无条目对齐角色（左/底）。 */
            opt.m_textElideMode =
                (uint8_t)XAbstractItemView_textElideMode(&self->m_base.m_base);
            opt.m_features |= XStyleOptionViewItemFeature_WrapText;
            wrapped = XItemDelegate_textHeight(&opt, availW, viewFont);
            if (wrapped > lineH) {
                int wrappedH = wrapped + 2 * XTW_WRAP_VMARGIN;
                if (wrappedH > cellH) cellH = wrappedH;
            }
        }
        if (cellH > rowContent) rowContent = cellH;
    }
    return rowContent;
}

/** @brief uniformRowHeights 的统一行高（对标 Qt defaultItemHeight）。
 *  @details Qt：`QTreeViewPrivate::itemHeight(item) { if (uniformRowHeights)
 *           return defaultItemHeight; … }`（qtreeview.cpp:3583-3589）；
 *           defaultItemHeight 取**首项**的 indexRowSizeHint
 *           （qtreeview.cpp:3462-3466）。宿主自绘无委托 SizeHint 通路 ⇒
 *           首项测高 = 首**顶层条目**（depth 0）的内容高；生成号带固定后缀
 *           位，与逐行缓存互不命中；条目文本/字体/列宽/勾选变化都会改
 *           xtw_wrapStamp ⇒ 自动重测（首项 dataChanged 无需额外接线）。
 *           wordWrap 关闭时内容高恒 ≤ 单行高 ⇒ 回落槽位高（等价 Qt 的
 *           非换行委托尺寸通常小于槽位）。
 *  @param self 目标控件（非 NULL）。
 *  @return 统一行高（像素）。
 */
static int xtw_uniformItemHeight(XTreeWidget* self)
{
    const XTreeWidgetItem* item;
    int floorH;
    int measured;
    uint32_t gen;
    XFont font;
    floorH = xtw_effectiveRowHeight(self);
    if (!self->m_base.m_wordWrap || self->m_topCount <= 0 ||
        !self->m_topItems || !self->m_topItems[0])
        return floorH;
    item = self->m_topItems[0];
    font = XWidget_font((const XWidget*)self);
    if (!xtw_wrapHeightsEnsure(self, 1)) {
        measured = xtw_measureItemContentHeight(self, item, 0, &font);
        XClassDeinit((XClass*)&font);
        if (measured < floorH) measured = floorH;
        return measured > 0x7FFF ? 0x7FFF : measured;
    }
    gen = xtw_wrapStamp(self, item, 0, &font) ^ 0xA5A5A5A5u;
    if (gen && self->m_wrapStamps[0] == gen && self->m_wrapHeights[0] > 0) {
        XClassDeinit((XClass*)&font);
        return self->m_wrapHeights[0];
    }
    measured = xtw_measureItemContentHeight(self, item, 0, &font);
    XClassDeinit((XClass*)&font);
    if (measured < floorH) measured = floorH;
    if (measured > 0x7FFF) measured = 0x7FFF;
    self->m_wrapHeights[0] = (int16_t)measured;
    self->m_wrapStamps[0] = gen;
    return measured;
}

/** @brief 取（并按需缓存）一可见行的有效行高（wordWrap 自适应）。
 *  @details 统一行高为下限（换行内容高低于 floor 时不缩小）。
 *           **uniformRowHeights=true** ⇒ 全部行走首项测高（Qt
 *           defaultItemHeight / itemHeight 口径，qtreeview.cpp:3583-3589、
 *           3462-3466；见 xtw_uniformItemHeight）。其余回落 floor 的情形：
 *           wordWrap 关闭 / 无条目 / 缓存分配失败 / 超过 32767 行缓存上限。
 *           const 几何查询经本函数写派生缓存（mutable 语义），不改任何
 *           对外状态（与裸视图 xtv_rowHeightAt 同款）。
 */
static int xtw_itemHeightAt(XTreeWidget* self, const XTreeWidgetItem* item,
                            int depth, int flatRow)
{
    int floorH;
    int measured;
    uint32_t gen;
    XFont font;
    if (!self || !item) return xtw_effectiveRowHeight(self);
    floorH = xtw_effectiveRowHeight(self);
    /* Qt uniformRowHeights 分支：全部行用 defaultItemHeight
     * （qtreeview.cpp:3583-3589；首项 indexRowSizeHint，:3462-3466）。 */
    if (self->m_base.m_uniformRowHeights) return xtw_uniformItemHeight(self);
    if (!self->m_base.m_wordWrap) return floorH;
    if (flatRow < 0) return floorH;
    /* 生效字体只解析一次：测高生成号与 XItemDelegate_textHeight 使用
     * **同一份**解析后字体（父链/应用缺省字体变化必须让缓存失效）。 */
    font = XWidget_font((const XWidget*)self);
    if (!xtw_wrapHeightsEnsure(self, flatRow + 1)) {
        measured = xtw_measureItemContentHeight(self, item, depth, &font);
        XClassDeinit((XClass*)&font);
        if (measured < floorH) measured = floorH;
        if (measured > 0x7FFF) measured = 0x7FFF;
        return measured;
    }
    gen = xtw_wrapStamp(self, item, depth, &font);
    if (self->m_wrapStamps[flatRow] == gen && self->m_wrapHeights[flatRow] > 0) {
        XClassDeinit((XClass*)&font);
        return self->m_wrapHeights[flatRow];
    }
    measured = xtw_measureItemContentHeight(self, item, depth, &font);
    XClassDeinit((XClass*)&font);
    if (measured < floorH) measured = floorH;
    if (measured > 0x7FFF) measured = 0x7FFF;
    self->m_wrapHeights[flatRow] = (int16_t)measured;
    self->m_wrapStamps[flatRow] = gen;
    return measured;
}

/** @brief 统计条目子树的可见行数（含自身；条目树未接展开态，整树
 *         随顶层行展开/折叠整体显隐）。 */
static int xtw_subtreeRows(const XTreeWidgetItem* item)
{
    int i;
    int total = 1;
    if (!item) return 1;
    for (i = 0; i < item->childCount; ++i) {
        if (item->children[i])
            total += xtw_subtreeRows(item->children[i]);
    }
    return total;
}

/** @brief 查询顶层行展开状态（未同步/越界/表缺失回退 true，保持
 *         历史"子树恒绘制"默认）。 */
static bool xtw_isExpanded(const XTreeWidget* self, int row)
{
    if (!self || !self->m_topExpanded || row < 0) return true;
    if (row >= self->m_topExpCapacity) return true;
    return self->m_topExpanded[row];
}

/** @brief 顶层行带的可见行数（折叠时仅本体 1 行；展开时整棵子树；
 *         NULL 条目占 0 行——与绘制/命中的可见行集合一致）。 */
static int xtw_visibleBandRows(const XTreeWidget* self, int topRow)
{
    const XTreeWidgetItem* item;
    if (!self || topRow < 0 || topRow >= self->m_topCount) return 0;
    item = self->m_topItems[topRow];
    if (!item) return 0;
    return xtw_isExpanded(self, topRow) ? xtw_subtreeRows(item) : 1;
}

/** @brief 子树逐可见行高度累计（[B19] wordWrap 自适应行高的唯一累加器）。
 *  @param self    目标控件。
 *  @param item    子树根条目。
 *  @param depth   根条目深度（顶层 0）。
 *  @param flatRow 根条目在可见前序序列表中的下标。
 *  @return 子树总高（像素）。
 *  @note 子条目恒参与绘制（本控件展开态只作用于顶层行带），故后继条目
 *        下标按整棵子树行数推进；与 xtw_drawItem 的前序递归逐项对齐。 */
static int xtw_subtreeHeight(XTreeWidget* self, const XTreeWidgetItem* item,
                             int depth, int flatRow)
{
    int h;
    int i;
    int next = flatRow + 1;
    if (!item) return 0;
    h = xtw_itemHeightAt(self, item, depth, flatRow);
    for (i = 0; i < item->childCount; ++i) {
        const XTreeWidgetItem* child = item->children[i];
        if (!child) continue;
        h += xtw_subtreeHeight(self, child, depth + 1, next);
        next += xtw_subtreeRows(child);
    }
    return h;
}

/** @brief 顶层行带高度（折叠时仅本体；展开时含整棵子树）。 */
static int xtw_bandHeight(XTreeWidget* self, int topRow, int flatBase)
{
    const XTreeWidgetItem* item;
    if (!self || topRow < 0 || topRow >= self->m_topCount) return 0;
    item = self->m_topItems[topRow];
    if (!item) return 0;
    if (!xtw_isExpanded(self, topRow))
        return xtw_itemHeightAt(self, item, 0, flatBase);
    return xtw_subtreeHeight(self, item, 0, flatBase);
}

/** @brief 顶层行 row 之前的可见行数（可见前序序列表的基址）。 */
static int xtw_prefixVisibleRows(const XTreeWidget* self, int row)
{
    int i;
    int n = 0;
    if (!self) return 0;
    for (i = 0; i < row && i < self->m_topCount; ++i)
        n += xtw_visibleBandRows(self, i);
    return n;
}

/** @brief 顶层行 row 的视口 y（之前各可见行逐行有效高累计；与绘制/
 *         命中/滚动范围同一行走累加函数）。 */
static int xtw_topRowY(const XTreeWidget* self, int row)
{
    int i;
    int y = 0;
    int flat = 0;
    if (!self) return 0;
    for (i = 0; i < row && i < self->m_topCount; ++i) {
        y += xtw_bandHeight((XTreeWidget*)self, i, flat);
        flat += xtw_visibleBandRows(self, i);
    }
    return y;
}

/** @brief 视口 y → 平铺顶层行号（返回命中行首 y；未命中 -1）。 */
static int xtw_rowAtY(const XTreeWidget* self, int y, int* outRowY)
{
    int i;
    int top = 0;
    int flat = 0;
    if (outRowY) *outRowY = -1;
    if (!self) return -1;
    /* 视口坐标 → 内容坐标：先扣除表头带（行带在表头之下，与绘制
     * 同一口径），再加滚动偏移；表头带内点击不命中任何行。 */
    y += xtw_scrollOffsetY(self) - xtw_headerOffset(self);
    if (y < 0) return -1;
    for (i = 0; i < self->m_topCount; ++i) {
        int h;
        if (!self->m_topItems[i]) continue;
        h = xtw_bandHeight((XTreeWidget*)self, i, flat);
        if (y >= top && y < top + h) {
            if (outRowY) *outRowY = top;
            return i;
        }
        top += h;
        flat += xtw_visibleBandRows(self, i);
    }
    return -1;
}

/** @brief 视口 x → 列号（按可见列生效宽累计；隐藏/零宽列不占位）。
 *  @return 命中返回 true；x 越界/无可见列返回 false。 */
static bool xtw_columnAtX(const XTreeWidget* self, int x, int* outCol)
{
    int cols;
    int autoShare;
    int c;
    int pos = 0;
    if (outCol) *outCol = -1;
    if (!self || x < 0) return false;
    cols = XTreeWidget_columnCount(self);
    if (cols <= 0) return false;
    autoShare = xtw_autoColumnShare(self, cols);
    for (c = 0; c < cols; ++c) {
        int w;
        if (XTreeView_isColumnHidden(&self->m_base, c)) continue;
        w = xtw_effectiveColumnWidth(self, c, autoShare);
        if (w <= 0) continue;
        if (x >= pos && x < pos + w) {
            if (outCol) *outCol = c;
            return true;
        }
        pos += w;
    }
    return false;
}

/** @brief 从 fromRow 起、视口高 viewportH 内能容纳的顶层行带数（>=1）。
 *  @details 按逐行有效高累计（[B19] wrap 自适应；wrap 关时与
 *           viewportH/统一行高 的旧口径一致），PageUp/PageDown 据此
 *           不再按统一行高多翻。 */
static int xtw_pageRowsAt(const XTreeWidget* self, int fromRow, int viewportH)
{
    int i;
    int count = 0;
    int y = 0;
    int flat;
    if (!self || viewportH <= 0) return 1;
    if (fromRow < 0) fromRow = 0;
    flat = xtw_prefixVisibleRows(self, fromRow);
    for (i = fromRow; i < self->m_topCount; ++i) {
        int h;
        if (!self->m_topItems[i]) continue;
        h = xtw_bandHeight((XTreeWidget*)self, i, flat);
        if (count > 0 && y + h > viewportH) break;
        y += h;
        ++count;
        flat += xtw_visibleBandRows(self, i);
        if (y >= viewportH) break;
    }
    return count > 0 ? count : 1;
}

/** @brief 子树前序前 N 个可见行的高度和（N 经 remaining 消耗）。 */
static int xtw_subtreeHeightN(XTreeWidget* self, const XTreeWidgetItem* item,
                              int depth, int flatRow, int* remaining)
{
    int h;
    int i;
    int next = flatRow + 1;
    if (!item || !remaining || *remaining <= 0) return 0;
    h = xtw_itemHeightAt(self, item, depth, flatRow);
    --*remaining;
    if (*remaining <= 0) return h;
    for (i = 0; i < item->childCount; ++i) {
        const XTreeWidgetItem* child = item->children[i];
        if (!child) continue;
        h += xtw_subtreeHeightN(self, child, depth + 1, next, remaining);
        if (*remaining <= 0) break;
        next += xtw_subtreeRows(child);
    }
    return h;
}

/** @brief 从 fromRow 起连续 rowCount 个**可见行**的高度和（滚轮步幅）。
 *  @details Qt ScrollPerItem 的滚轮步距是「行」；[B19] wrap 后行高不等，
 *           不能再用 3×统一行高（会滚过或少滚）。折叠顶层只计本体行。 */
static int xtw_rowsHeightFrom(const XTreeWidget* self, int fromRow,
                              int rowCount)
{
    int i;
    int total = 0;
    int remaining;
    int flat;
    if (!self || rowCount <= 0) return xtw_effectiveRowHeight(self);
    if (fromRow < 0) fromRow = 0;
    remaining = rowCount;
    flat = xtw_prefixVisibleRows(self, fromRow);
    for (i = fromRow; i < self->m_topCount && remaining > 0; ++i) {
        const XTreeWidgetItem* item = self->m_topItems[i];
        if (!item) continue;
        if (!xtw_isExpanded(self, i)) {
            total += xtw_itemHeightAt((XTreeWidget*)self, item, 0, flat);
            --remaining;
        } else {
            total += xtw_subtreeHeightN((XTreeWidget*)self, item, 0, flat,
                                        &remaining);
        }
        flat += xtw_visibleBandRows(self, i);
    }
    return total > 0 ? total : xtw_effectiveRowHeight(self);
}

/** @brief 条目几何虚槽（[B19]）：XAbstractItemView::visualRect 在
 *         XTreeWidget 上的唯一几何源（编辑器摆放/persistent editor/
 *         框架交互经此）。
 *  @details 坐标口径与裸 XTreeView_visualRect 一致：x=列可见起点，
 *           y=表头偏移 + 可见行有效高累计 − 垂直滚动；高=该顶层行自身
 *           有效高（展开子行属于后续视觉行，不计入本体矩形）。隐藏列/
 *           越界行返回 false（同 Qt isIndexHidden ⇒ 空矩形）。 */
static bool VXTreeWidget_visualRect(const XAbstractItemView* view, int row,
                                    int col, XRect* out)
{
    XTreeWidget* tw = (XTreeWidget*)view;
    XRect rect;
    int colX = 0;
    int colW = 0;
    int h;
    if (!tw || !out || row < 0 || col < 0 || row >= tw->m_topCount)
        return false;
    if (col >= XTreeWidget_columnCount(tw)) return false;
    if (XTreeView_isColumnHidden(&tw->m_base, col)) return false;
    if (!tw->m_topItems[row]) return false;
    xtw_columnSpan(tw, col, XWidget_width((XWidget*)tw), &colX, &colW);
    if (colW <= 0) return false;
    h = xtw_itemHeightAt(tw, tw->m_topItems[row], 0,
                         xtw_prefixVisibleRows(tw, row));
    if (h <= 0) return false;
    XRect_init(&rect, colX,
               xtw_headerOffset(tw) + xtw_topRowY(tw, row) -
                   xtw_scrollOffsetY(tw),
               colW, h);
    *out = rect;
    return true;
}

/** @brief 命中虚槽（[B19]）：x/y 都走 XTreeWidget 自绘几何。
 *  @details y 经 xtw_rowAtY（表头扣除 + 滚动 + 逐行有效高），x 经
 *           xtw_columnAtX（可见列生效宽，隐藏列不占位）。基类
 *           XTreeView::indexAt 按模型固定网格且恒 col=0，与宿主条目树
 *           展开子行的行带几何不同源。 */
static bool VXTreeWidget_indexAt(const XAbstractItemView* view, int x,
                                 int y, int* outRow, int* outCol)
{
    XTreeWidget* tw = (XTreeWidget*)view;
    int row;
    int col = -1;
    if (outRow) *outRow = -1;
    if (outCol) *outCol = -1;
    if (!tw) return false;
    row = xtw_rowAtY(tw, y, NULL);
    if (row < 0) return false;
    if (!xtw_columnAtX(tw, x, &col)) return false;
    if (outRow) *outRow = row;
    if (outCol) *outCol = col;
    return true;
}

/** @brief 在子树中按内容坐标偏移命中条目（前序；[B19] 逐行有效高）。
 *  @param off 调用时为本条目起始处的内容 y 偏移；命中即停止（不消耗）。
 *  @param k   当前前序序号（命中条目处即为该条目的行带内序号）。
 *  @note 与 xtw_subtreeHeight/xtw_drawItem 同一前序与同一下标推进。 */
static XTreeWidgetItem* xtw_hitInSubtree(XTreeWidget* self,
                                         XTreeWidgetItem* item, int depth,
                                         int flatRow, int* off, int* k)
{
    int h;
    int i;
    int next = flatRow + 1;
    if (!item || !off || !k) return NULL;
    h = xtw_itemHeightAt(self, item, depth, flatRow);
    if (*off < h) return item;
    *off -= h;
    ++*k;
    for (i = 0; i < item->childCount; ++i) {
        XTreeWidgetItem* child = item->children[i];
        XTreeWidgetItem* hit;
        if (!child) continue;
        hit = xtw_hitInSubtree(self, child, depth + 1, next, off, k);
        if (hit) return hit;
        next += xtw_subtreeRows(child);
    }
    return NULL;
}

/** @brief 视口 y → 顶层行带内的命中条目本体（itemAt 的子条目级
 *         精化）：行带按**逐行有效高**细分为前序条目，与 xtw_rowAtY/
 *         绘制同一展开态几何；顶层行未展开或越界回退顶层条目本体。
 * @param outK 可选输出：命中条目在顶层行带内的前序序号（顶层本体
 *         0、子条目 ≥1、未命中 -1）；与 xtw_drawItem 的行偏移序号
 *         k 同一口径，子条目命中态（第二轮 #14）据此承载。 */
static XTreeWidgetItem* xtw_hitItemAt(XTreeWidget* self, int topRow, int y,
                                      int* outK)
{
    XTreeWidgetItem* top;
    XTreeWidgetItem* hit;
    int rowY = -1;
    int off;
    int hitK = 0;
    int flatRow;
    if (outK) *outK = -1;
    if (!self || topRow < 0 || topRow >= self->m_topCount) return NULL;
    top = self->m_topItems[topRow];
    if (!top) return NULL;
    if (outK) *outK = 0; /* 顶层本体命中（未展开/无子条目/带外回退）。 */
    if (!xtw_isExpanded(self, topRow) || top->childCount <= 0) return top;
    xtw_rowAtY(self, y, &rowY);
    if (rowY < 0) return top;
    off = y + xtw_scrollOffsetY(self) - xtw_headerOffset(self) - rowY;
    if (off < 0) off = 0;
    flatRow = xtw_prefixVisibleRows(self, topRow);
    hit = xtw_hitInSubtree(self, top, 0, flatRow, &off, &hitK);
    if (hit && outK) *outK = hitK;
    return hit ? hit : top;
}

/* ==================== 子条目粒度当前命中态（第二轮 #14） ==================== */

/** @brief 子条目命中态承载（保守方案）：选择模型粒度保持顶层行
 *         （itemClicked 首参 row / selectedItems 等 apitest 契约不
 *         变），当前命中的子条目以文件级 static 三元组
 *         {owner, 顶层行号, 行带内前序序号} 承载——契约头
 *         （XTreeWidget.h）本批不可扩字段的边界下按任务书保守口径
 *         落地。不存条目指针：行号/序号越界即自动失效，无悬垂风险；
 *         多实例并存时仅最后点击的树呈现子条目命中行（文档化取舍，
 *         demo/autotest 场景均为单树串行交互）。 */
static XTreeWidget* xtw_g_curChildOwner = NULL;
static int xtw_g_curChildRow = -1;
static int xtw_g_curChildK = -1;

/** @brief 写入子条目命中态（row<0 / k<=0 = 清除，顶层行交给选择
 *         模型呈现——对标 Qt 当前索引唯一，点击索引即当前索引）。 */
static void xtw_setCurChild(XTreeWidget* self, int row, int k)
{
    xtw_g_curChildOwner = self;
    xtw_g_curChildRow = row;
    xtw_g_curChildK = k;
}

/** @brief (顶层行, 前序序号) 是否为当前命中的子条目（k>0 排除顶层
 *         本体；行号越界自动失效）。 */
static bool xtw_curChildHit(const XTreeWidget* self, int topRow, int k)
{
    if (!self || xtw_g_curChildOwner != self) return false;
    return xtw_g_curChildRow == topRow && xtw_g_curChildK == k && k > 0 &&
           topRow >= 0 && topRow < self->m_topCount;
}

/** @brief 顶层行带内是否存在子条目命中态（绘制路径抑制该顶层行本体
 *         Highlight，保持一行一选中）。 */
static bool xtw_bandHasChildCur(const XTreeWidget* self, int topRow)
{
    if (!self || xtw_g_curChildOwner != self) return false;
    if (xtw_g_curChildRow != topRow || xtw_g_curChildK <= 0) return false;
    if (topRow < 0 || topRow >= self->m_topCount) return false;
    return xtw_g_curChildK <
           xtw_subtreeRows(self->m_topItems[topRow]);
}

/** @brief 统一当前行写入：当前项变化发射 currentItemChanged，选择
 *         集合变化发射 itemSelectionChanged（SelectCurrent 语义）。 */
static void xtw_setCurrentRow(XTreeWidget* self, int row)
{
    XItemSelectionModel* selection;
    int previous;
    bool wasSelected = false;
    bool selectionChanged = false;
    if (!self || row < 0 || row >= self->m_topCount) return;
    selection = self->m_base.m_base.m_selectionModel;
    previous = self->m_base.m_base.m_currentRow;
    /* 当前顶层行变更（键盘/编程导航，区别于子条目点击的 row==previous
     * 路径）：子条目命中态失效——对标 Qt 当前索引唯一，移动后旧子
     * 条目不再呈现选中（qtreeview.cpp drawRow 只高亮 isSelected 的
     * 当前索引行）。 */
    if (row != previous && xtw_g_curChildOwner == self)
        xtw_setCurChild(self, -1, -1);
    if (selection)
        wasSelected = XItemSelectionModel_isSelected(selection, row, 0);
    /* setCurrentIndex 内部已按 SelectCurrent 先行写入选择模型，
     * 故以写入前后 isSelected 差分判定选择集合是否变化。 */
    XAbstractItemView_setCurrentIndex(&self->m_base.m_base, row, 0);
    if (selection && row != previous &&
        self->m_base.m_base.m_selectionMode !=
            XAbstractItemViewSelectionMode_NoSelection)
        selectionChanged = !wasSelected;
    if (row != previous)
        XTreeWidget_currentItemChanged_signal(self, row, previous);
    if (selectionChanged) XTreeWidget_itemSelectionChanged_signal(self);
    XWidget_update((XWidget*)self);
}

/** @brief 置顶层行展开状态并按变化方向发射 itemExpanded/itemCollapsed。
 * @param self  目标控件。
 * @param row   顶层行号。
 * @param expand true=展开，false=折叠。
 * @param requireChildren true=无子条目的行不切换（**交互路径**：Qt 的
 *        分支指示器只对有子条目的行绘制、双击叶子行无展开语义）；
 *        false=叶子行同样置位（**程序化路径**：对标 Qt 6.8.0 实测
 *        QTreeWidget::expandItem 对无子条目条目调用后
 *        QTreeWidgetItem::isExpanded() 为 true）。
 *        expandItem/collapseItem 走 false，指示器/双击切换走 true。
 * @note 无状态表、行号越界、条目不可用或状态不变即无操作。 */
static void xtw_setRowExpanded(XTreeWidget* self, int row, bool expand,
                               bool requireChildren)
{
    XTreeWidgetItem* item;
    if (!self || row < 0 || row >= self->m_topCount) return;
    if (!self->m_topExpanded || row >= self->m_topExpCapacity) return;
    item = self->m_topItems[row];
    if (!item) return;
    if (requireChildren && item->childCount <= 0) return;
    if (xtw_isExpanded(self, row) == expand) return;
    self->m_topExpanded[row] = expand;
    XWidget_update((XWidget*)self);
    if (expand)
        XTreeWidget_itemExpanded_signal(self, row);
    else
        XTreeWidget_itemCollapsed_signal(self, row);
}

/** @brief 切换顶层行展开状态（交互路径：方向取反；无子条目的行不切换）。 */
static void xtw_toggleExpanded(XTreeWidget* self, int row)
{
    if (!self || row < 0 || row >= self->m_topCount) return;
    xtw_setRowExpanded(self, row, !xtw_isExpanded(self, row), true);
}

/** @brief setSelectionModel 虚槽覆写：换挂**带选区**的选择模型时补发
 *         itemSelectionChanged（对标 Qt 6.8 QTreeWidget::setSelectionModel）。
 *  @details Qt 6.8 原文（qtreewidget.cpp:3129-3136）：
 *           ```
 *           void QTreeWidget::setSelectionModel(QItemSelectionModel *selectionModel)
 *           {
 *               Q_D(QTreeWidget);
 *               QTreeView::setSelectionModel(selectionModel);
 *               QItemSelection newSelection = selectionModel->selection();
 *               if (!newSelection.isEmpty())
 *                   d->selectionChanged(newSelection, QItemSelection());
 *           }
 *           ```
 *           `QTreeWidgetPrivate::selectionChanged`（qtreewidget.cpp:2377-2395）
 *           把选区内条目的 `selected` 标志置 true（deselected 置 false）后
 *           `emit q->itemSelectionChanged()`——即**选区非空 ⇒ 恰发一次**。
 *           〔2026-12-10 Qt 6.8 对齐〕此前 XTreeWidget 无覆写（继承
 *           XTreeView 只同步表头借用指针）⇒ 换挂携带既有选区的选择模型时
 *           **整链不发射** itemSelectionChanged。
 *           形状差异两条（均不扣行为面）：
 *           ① Qt 的 `item->d->selected` 逐条目标志在 X 不存在——X 的选择
 *              集合单一承载在选择模型（XTreeWidgetItem 无 selected 字段；
 *              selectedItems 直接读模型）⇒ 无标志可同步，发射即全部可观测面；
 *           ② Qt 基类还会发视图级 selectionChanged/currentChanged
 *              （qabstractitemview.cpp:825-826），X 以虚槽回调承载
 *              （VXAbstractItemView_setSelectionModel 的 ⑦ 步）⇒ 本覆写只补
 *              itemSelectionChanged 这一层。
 *           收口判据：基类**采纳**（同指针幂等重挂亦走通）时收口后
 *           `m_selectionModel == 入参` ⇒ 读入参选区、非空则发一次；基类
 *           **拒收**（NULL / 模型域不符）是「状态零变化」no-op
 *           （VXAbstractItemView_setSelectionModel ①② 门，收口后仍指旧模型）
 *           ⇒ 不发——Qt 对拒收路径无守卫、仍读入参选区发信号，属其实现
 *           形态；X 侧拒收发信号违背「状态零变化」契约，不采。
 *  @param view 目标视图（恒为 XTreeWidget 实例）。
 *  @param selectionModel 新选择模型（借用；须已绑定视图模型；NULL = 无效
 *         入参 ⇒ 保持原模型）。 */
static void VXTreeWidget_setSelectionModel(XAbstractItemView* view,
                                           XItemSelectionModel* selectionModel)
{
    XTreeWidget* self = (XTreeWidget*)view;
    if (!self) return;
    XClass_Parent(XTreeView, EXAbstractItemView_SetSelectionModel,
                  void (*)(XAbstractItemView*, XItemSelectionModel*))(
        view, selectionModel);
    /* 拒收/NULL 入参：收口后 m_selectionModel 仍是旧模型（!= 入参）
     * ⇒ 状态零变化，不补发。 */
    if (!selectionModel || view->m_selectionModel != selectionModel) return;
    if (XItemSelectionModel_hasSelection(selectionModel))
        XTreeWidget_itemSelectionChanged_signal(self);
}

XVtable* XTreeWidget_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XTreeWidget)
    XVTABLE_INHERIT_XCLASS(XTreeView);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXTreeWidget_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VXTreeWidget_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent,
                             VXTreeWidget_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent,
                             VXTreeWidget_mouseMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent,
                             VXTreeWidget_mouseReleaseEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseDoubleClickEvent,
                             VXTreeWidget_mouseDoubleClickEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyPressEvent,
                             VXTreeWidget_keyPressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_WheelEvent, VXTreeWidget_wheelEvent);
    /* [B19] 基类虚几何同源：编辑器/persistent editor/框架交互走本控件
     * 的逐可见行有效高与隐藏列口径（此前继承 XTreeView 的模型固定网格，
     * wrap 开启后与绘制形成第二套几何）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_IndexAt,
                             VXTreeWidget_indexAt);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_VisualRect,
                             VXTreeWidget_visualRect);
    /* 〔2026-12-10 Qt 6.8 对齐〕setSelectionModel 虚槽覆写：换挂带选区的
     * 选择模型补发 itemSelectionChanged（对标 qtreewidget.cpp:3129-3136；
     * 槽位继承自 XAbstractItemView，此处按派生口径覆载，无布局/槽序变化）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SetSelectionModel,
                             VXTreeWidget_setSelectionModel);
    return XVTABLE_DEFAULT;
}

void XTreeWidget_init(XTreeWidget* self, XWidget* parent,
                      XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XTreeView_init(&self->m_base, parent, flags);
    /* 四期②内建模型桥（对标 XTableWidget 范式）：便利类的顶层条目
       文本同步进模型（行=顶层行、列=列号），基类 setModel/indexAt/
       selectionModel 等 API 由此获得一致的数据视图；绘制/命中仍走
       自持展开态几何（xtw_drawItem/xtw_rowAtY），不受模型影响。 */
    self->m_bridgeModel = XAbstractItemModel_create();
    if (self->m_bridgeModel)
        XAbstractItemView_setModel_base(&self->m_base.m_base,
                                        self->m_bridgeModel);
    /* P0-30：model dataChanged→条目文本回写桥（对标 XTableWidget 构造的
       同名连接，qtablewidget.cpp:1631-1632 先例；槽体见
       xtw_modelDataChangedSlot）。编辑提交只落桥模型 ⇒ 条目文本/画面
       看不到修改，由此连接闭合写入面。模型为控件自建自持，随模型析构
       连接一并消亡（deinit 先删模型，无悬垂）。 */
    if (self->m_bridgeModel)
        XObject_connect((XObject*)self->m_bridgeModel,
                          (size_t)XAbstractItemModel_dataChanged_signal,
                          (XObject*)self, xtw_modelDataChangedSlot,
                          XConnectionType_Direct);
    self->m_sortColumn = 0; /* 对齐 Qt sortColumn 缺省 0（qtreewidget.h:266）。 */
    self->m_sortOrder = 0;
    self->m_enteredRow = -2; /* itemEntered 差分基准（同 XListWidget）。 */
    self->m_columnCount = 1; /* 默认单列（同 Qt 新建 QTreeWidget）。 */
    /* 不可见根条目（Qt 语义：顶层条目的逻辑父节点）；children 借用
     * 顶层存储，owner 挂本控件供 addChild 钩子回写。 */
    self->m_invisibleRoot = XTreeWidgetItem_create(NULL, NULL);
    if (self->m_invisibleRoot)
        self->m_invisibleRoot->owner = self;
    /* 表头条目：单列空文本（Qt QTreeModel 构造即建 headerItem；
     * 列文本由 setHeaderLabels/setHeaderItem 写入条目自身列）。 */
    self->m_headerItem = xtw_createHeaderItem(self->m_columnCount);
    XClassSetVtable(self, XTreeWidget);
}

XTreeWidget* XTreeWidget_create_ex(XMemoryType memory, XWidget* parent,
                                   XWidgetFlags flags)
{
    XTreeWidget* self =
        (XTreeWidget*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XTreeWidget_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

static void VXTreeWidget_deinit(XTreeWidget* self)
{
    int i;
    if (!self) return;
    /* 子条目命中态析构清防（承载见 xtw_setCurChild）：static 三元组
     * 持本控件指针，析构后若同地址新树复用会继承陈旧命中行——析构
     * 即清，杜绝跨实例残留。 */
    if (xtw_g_curChildOwner == self) xtw_setCurChild(NULL, -1, -1);
    /* 拖拽调宽手势态同款析构清防（静态持本控件指针；拖拽中销毁树
     * 的悬垂路径）。 */
    if (xtw_g_resizeOwner == self) {
        xtw_g_resizeOwner = NULL;
        xtw_g_resizeSection = -1;
        xtw_g_resizePressX = -1;
        xtw_g_resizeOrigW = 0;
        xtw_g_resizeCursor = false;
    }
    for (i = 0; i < self->m_topCount; ++i) {
        if (self->m_topItems && self->m_topItems[i])
            XTreeWidgetItem_delete(self->m_topItems[i]);
        /* 部件为借用：只释放承载表，不删除部件本体。 */
        if (self->m_cellWidgets && self->m_cellWidgets[i])
            XFree_System(self->m_cellWidgets[i]);
    }
    if (self->m_topItems) XFree_System(self->m_topItems);
    self->m_topItems = NULL;
    self->m_topCount = 0;
    self->m_topCapacity = 0;
    if (self->m_invisibleRoot) {
        /* children 借用顶层存储：先解除借用（顶层条目已由上方
         * m_topItems 路径统一析构），再删除哨兵本体。 */
        self->m_invisibleRoot->children = NULL;
        self->m_invisibleRoot->childCount = 0;
        self->m_invisibleRoot->childCapacity = 0;
        self->m_invisibleRoot->owner = NULL;
        XTreeWidgetItem_delete(self->m_invisibleRoot);
        self->m_invisibleRoot = NULL;
    }
    if (self->m_headerItem) {
        XTreeWidgetItem_delete(self->m_headerItem);
        self->m_headerItem = NULL;
    }
    if (self->m_topExpanded) XFree_System(self->m_topExpanded);
    self->m_topExpanded = NULL;
    self->m_topExpCapacity = 0;
    if (self->m_cellWidgets) XFree_System(self->m_cellWidgets);
    self->m_cellWidgets = NULL;
    self->m_cellRowCapacity = 0;
    self->m_cellColCapacity = 0;
    /* 表头文本表：逐条释放 XString 后释放指针表。 */
    if (self->m_headerLabels) {
        for (i = 0; i < self->m_headerCapacity; ++i) {
            if (self->m_headerLabels[i])
                XClassDelete((XClass*)(self->m_headerLabels[i]));
        }
        XFree_System(self->m_headerLabels);
    }
    self->m_headerLabels = NULL;
    self->m_headerCount = 0;
    self->m_headerCapacity = 0;
    /* [B19 2026-11-20] wordWrap 逐可见行测高缓存（对象拥有）。 */
    if (self->m_wrapHeights) XFree_System(self->m_wrapHeights);
    self->m_wrapHeights = NULL;
    if (self->m_wrapStamps) XFree_System(self->m_wrapStamps);
    self->m_wrapStamps = NULL;
    self->m_wrapHeightCount = 0;
    self->m_wrapHeightCapacity = 0;
    /* 桥模型为控件自建自持（init 处 create 并 setModel）：基类视图按
       Qt 语义对 setModel 传入的模型只借用、不拥有，故自建桥必须在
       此显式析构（口径同 XListWidget deinit 的 m_model 自删）。否则
       每树泄漏模型本体 + 单元格/表头数组 + setData 文本 + setModel
       信号连接（ASan 实测：已 delete_base 的树仍留成组间接残留，
       xtw_bridgeSync→XAbstractItemModel_setDimension 链）。 */
    if (self->m_bridgeModel) {
        XClassDelete((XClass*)(self->m_bridgeModel));
        self->m_bridgeModel = NULL;
    }
    XClass_Deinit_Parent(XTreeView, (XTreeView*)self);
}

bool XTreeWidget_addTopLevelItem(XTreeWidget* self, XTreeWidgetItem* item)
{
    if (!self || !item) return false;
    /* 扩容失败不得按 m_topCount 写入（越界写且条目脱离登记）：直接
     * 报失败，条目所有权留在调用方。 */
    if (!xtw_ensureTop(self, self->m_topCount + 1)) return false;
    if (self->m_cellWidgets) self->m_cellWidgets[self->m_topCount] = NULL;
    if (self->m_topExpanded && self->m_topCount < self->m_topExpCapacity)
        self->m_topExpanded[self->m_topCount] = true; /* 新行默认展开。 */
    self->m_topItems[self->m_topCount++] = item;
    item->parent = NULL;
    item->owner = self; /* itemChanged(row) 发射定位借用。 */
    xtw_syncRoot(self); /* 顶层存储数量变化：同步不可见根。 */
    /* 纯尾部追加：只同步新增末行，避免每行全量重扫退化为 O(N^2)
     * （见 xtw_bridgeSyncAppendedRow 头注；插入/删除/排序仍走全量）。 */
    xtw_bridgeSyncAppendedRow(self);
    XWidget_update((XWidget*)self);
    return true;
}

bool XTreeWidget_insertTopLevelItem(XTreeWidget* self, int index,
                                    XTreeWidgetItem* item)
{
    int i;
    if (!self || !item || index < 0 || index > self->m_topCount)
        return false;
    /* 扩容失败不得平移/写入 m_topItems[index==m_topCount]（越界写）：
     * 直接报失败，条目所有权留在调用方。 */
    if (!xtw_ensureTop(self, self->m_topCount + 1)) return false;
    for (i = self->m_topCount; i > index; --i) {
        self->m_topItems[i] = self->m_topItems[i - 1];
        /* 部件表行随条目同步后移（NULL 行表同样平移）。 */
        if (self->m_cellWidgets)
            self->m_cellWidgets[i] = self->m_cellWidgets[i - 1];
        /* 展开状态随条目同步后移（平行数组下标对齐）。 */
        if (self->m_topExpanded && self->m_topExpCapacity > i)
            self->m_topExpanded[i] = self->m_topExpanded[i - 1];
    }
    self->m_topItems[index] = item;
    if (self->m_cellWidgets) self->m_cellWidgets[index] = NULL;
    if (self->m_topExpanded && self->m_topExpCapacity > index)
        self->m_topExpanded[index] = true; /* 新行默认展开。 */
    item->parent = NULL;
    item->owner = self;
    self->m_topCount++;
    xtw_syncRoot(self); /* 顶层存储数量变化：同步不可见根。 */
    xtw_bridgeSync(self); /* 四期②：模型桥行/列同步。 */
    XWidget_update((XWidget*)self);
    return true;
}

XTreeWidgetItem* XTreeWidget_topLevelItem(const XTreeWidget* self, int index)
{
    if (!self || index < 0 || index >= self->m_topCount) return NULL;
    return self->m_topItems[index];
}

int XTreeWidget_topLevelItemCount(const XTreeWidget* self)
{ return self ? self->m_topCount : 0; }

XTreeWidgetItem* XTreeWidget_invisibleRootItem(const XTreeWidget* self)
{ return self ? self->m_invisibleRoot : NULL; }

XTreeWidgetItem* XTreeWidget_itemFromIndex(const XTreeWidget* self, int row)
{
    /* 索引=indexFromItem 约定的顶层行号：反查即 topLevelItem。 */
    return XTreeWidget_topLevelItem(self, row);
}

XTreeWidgetItem* XTreeWidget_takeTopLevelItem(XTreeWidget* self, int index)
{
    XTreeWidgetItem* item;
    XWidget** takenRow;
    int i;
    if (!self || index < 0 || index >= self->m_topCount) return NULL;
    item = self->m_topItems[index];
    /* 平移前留住被取行的部件列指针表：平移会覆盖该槽、尾槽置 NULL，
     * 不留住便再也够不着它（其余行 clear/deinit 只扫 m_topCount 内，
     * 必成泄漏）。只放行表本身——部件为借用、归调用方（本库借用
     * 口径；Qt qtreewidget 原文的部件所有权不在此列）。 */
    takenRow = self->m_cellWidgets ? self->m_cellWidgets[index] : NULL;
    for (i = index; i < self->m_topCount - 1; ++i) {
        self->m_topItems[i] = self->m_topItems[i + 1];
        /* 部件表行随条目同步前移；腾出的尾行清空（部件为借用，
         * 归还调用方，不删除）。 */
        if (self->m_cellWidgets)
            self->m_cellWidgets[i] = self->m_cellWidgets[i + 1];
        /* 展开状态随条目同步前移（平行数组下标对齐）。 */
        if (self->m_topExpanded && self->m_topExpCapacity > i + 1)
            self->m_topExpanded[i] = self->m_topExpanded[i + 1];
    }
    if (self->m_cellWidgets)
        self->m_cellWidgets[self->m_topCount - 1] = NULL;
    if (takenRow) XFree_System(takenRow);
    self->m_topCount--;
    item->parent = NULL;
    item->owner = NULL; /* 所有权归还调用方，退出 itemChanged 发射定位。 */
    xtw_syncRoot(self); /* 顶层存储数量变化：同步不可见根。 */
    xtw_bridgeSync(self); /* 四期②：模型桥行同步。 */
    XWidget_update((XWidget*)self);
    return item;
}

void XTreeWidget_clear(XTreeWidget* self)
{
    int i;
    int previous;
    bool selectionChanged = false;
    if (!self) return;
    for (i = 0; i < self->m_topCount; ++i) {
        if (self->m_topItems[i]) XTreeWidgetItem_delete(self->m_topItems[i]);
        /* 部件为借用：只释放行承载表（行数组容量保留复用）。 */
        if (self->m_cellWidgets && self->m_cellWidgets[i]) {
            XFree_System(self->m_cellWidgets[i]);
            self->m_cellWidgets[i] = NULL;
        }
    }
    self->m_topCount = 0;
    xtw_syncRoot(self); /* 顶层存储数量变化：同步不可见根。 */
    /* 条目全清：子条目命中态一并失效（行号/序号承载无悬垂，但重填
     * 后同位行会误继承陈旧高亮——clear 即清，同 deinit 防护口径）。 */
    if (xtw_g_curChildOwner == self) xtw_setCurChild(self, -1, -1);
    /* 当前项失效 + 选择清空的真实发射点（同 XListWidget clear 口径）。 */
    previous = XAbstractItemView_currentRow(&self->m_base.m_base);
    XAbstractItemView_setCurrentIndex(&self->m_base.m_base, -1, -1);
    if (self->m_base.m_base.m_selectionModel)
        selectionChanged = XItemSelectionModel_clear(
            self->m_base.m_base.m_selectionModel);
    if (previous != -1)
        XTreeWidget_currentItemChanged_signal(self, -1, previous);
    if (selectionChanged) XTreeWidget_itemSelectionChanged_signal(self);
    /* 模型桥清空放信号链之后：setDimension 发射 rowsRemoved 会先重
       置基类选择/当前状态，抢在信号发射前导致 current/selection 信
       号丢失（实测 clear 信号断言失败）。 */
    xtw_bridgeSync(self);
    XWidget_update((XWidget*)self);
}

/* ==================== 便捷族第一波（平铺行模型） ==================== */

int XTreeWidget_currentItem(const XTreeWidget* self)
{
    int row;
    if (!self) return -1;
    row = XAbstractItemView_currentRow(&self->m_base.m_base);
    if (row < 0 || row >= self->m_topCount) return -1;
    return row;
}

void XTreeWidget_setCurrentItem(XTreeWidget* self, int row)
{
    if (!self || row < 0 || row >= self->m_topCount) return;
    /* 统一当前行路径：currentItemChanged/itemSelectionChanged 发射。 */
    xtw_setCurrentRow(self, row);
    xtw_scrollRowVisible(self, row);
}

void XTreeWidget_setCurrentItem_2(XTreeWidget* self, int row, int column,
                                  int command)
{
    XItemSelectionModel* selection;
    int previous;
    int previousColumn;
    bool wasSelected = false;
    bool selectionChanged = false;
    if (!self) return;
    /* 无效条目（Qt setCurrentItem(nullptr)）：行号越界/负值 ⇒ 清当前项。 */
    if (row < 0 || row >= self->m_topCount) {
        row = -1;
        column = -1;
    } else if (column < 0) {
        column = 0;
    }
    selection = self->m_base.m_base.m_selectionModel;
    previous = self->m_base.m_base.m_currentRow;
    previousColumn = self->m_base.m_base.m_currentColumn;
    if (selection && row >= 0)
        wasSelected =
            XItemSelectionModel_isSelected(selection, row, column);
    self->m_base.m_base.m_currentRow = row;
    self->m_base.m_base.m_currentColumn = column;
    if (selection) {
        /* 显式命令直落选择模型（对标 QTreeWidget::setCurrentItem(item,
         * column, command) → selectionModel()->setCurrentIndex(index,
         * command)，qtreewidget.cpp）。 */
        XItemSelectionModel_setCurrentIndex(selection, row, column, command);
        if (row >= 0)
            selectionChanged =
                !wasSelected &&
                XItemSelectionModel_isSelected(selection, row, column);
    }
    if (row != previous || column != previousColumn)
        XTreeWidget_currentItemChanged_signal(self, row, previous);
    if (selectionChanged) XTreeWidget_itemSelectionChanged_signal(self);
    if (row >= 0) xtw_scrollRowVisible(self, row);
    XWidget_update((XWidget*)self);
}

XWidget* XTreeWidget_itemWidget(const XTreeWidget* self, int row, int column)
{
    if (!self || row < 0 || row >= self->m_topCount || column < 0 ||
        column >= self->m_cellColCapacity || !self->m_cellWidgets)
        return NULL;
    return self->m_cellWidgets[row] ? self->m_cellWidgets[row][column]
                                    : NULL;
}

void XTreeWidget_setItemWidget(XTreeWidget* self, int row, int column,
                               XWidget* widget)
{
    XWidget** table;
    if (!self || row < 0 || row >= self->m_topCount || column < 0) return;
    if (column >= self->m_cellColCapacity)
        xtw_ensureCellCols(self, column + 1);
    table = xtw_cellRowEnsure(self, row);
    if (!table || column >= self->m_cellColCapacity) return;
    table[column] = widget; /* 借用：树不取得所有权，不负责删除。 */
    XWidget_update((XWidget*)self);
}

void XTreeWidget_removeItemWidget(XTreeWidget* self, int row, int column)
{
    if (!self || row < 0 || row >= self->m_topCount || column < 0 ||
        column >= self->m_cellColCapacity || !self->m_cellWidgets ||
        !self->m_cellWidgets[row])
        return;
    self->m_cellWidgets[row][column] = NULL; /* 置 NULL；不删除部件。 */
    XWidget_update((XWidget*)self);
}

/* ==================== 持久编辑器（对标 QTreeWidget 同名三件套） ====================
 * QTreeWidget::openPersistentEditor/closePersistentEditor/
 * isPersistentEditorOpen 以 (item, column) 为键（qtreewidget.h:270-273）；
 * 行模型下条目即顶层行号 ⇒ 直接转发基类 XAbstractItemView 的
 * (row,column) 形态（基类承载「持久编辑器打开标记」平行表）。 */

void XTreeWidget_openPersistentEditor(XTreeWidget* self, int row, int column)
{
    if (!self || row < 0 || row >= self->m_topCount || column < 0) return;
    XAbstractItemView_openPersistentEditor(&self->m_base.m_base, row,
                                           column);
}

void XTreeWidget_closePersistentEditor(XTreeWidget* self, int row, int column)
{
    if (!self || row < 0 || row >= self->m_topCount || column < 0) return;
    XAbstractItemView_closePersistentEditor(&self->m_base.m_base, row,
                                            column);
}

bool XTreeWidget_isPersistentEditorOpen(const XTreeWidget* self, int row,
                                        int column)
{
    if (!self || row < 0 || row >= self->m_topCount || column < 0)
        return false;
    return XAbstractItemView_isPersistentEditorOpen(&self->m_base.m_base,
                                                    row, column);
}

int XTreeWidget_addTopLevelItems(XTreeWidget* self,
                                 const char* const* texts, int count)
{
    int added = 0;
    int i;
    if (!self || !texts || count <= 0) return 0;
    for (i = 0; i < count; ++i) {
        XTreeWidgetItem* item = XTreeWidgetItem_create_2(texts[i], NULL);
        if (!item) break;
        if (!XTreeWidget_addTopLevelItem(self, item)) {
            XTreeWidgetItem_delete(item);
            break;
        }
        ++added;
    }
    return added;
}

int XTreeWidget_insertTopLevelItems(XTreeWidget* self, int index,
                                    const char* const* texts, int count)
{
    int added = 0;
    int i;
    if (!self || !texts || count <= 0) return 0;
    if (index < 0 || index > self->m_topCount) return 0;
    for (i = 0; i < count; ++i) {
        XTreeWidgetItem* item = XTreeWidgetItem_create_2(texts[i], NULL);
        if (!item) break;
        if (!XTreeWidget_insertTopLevelItem(self, index + added, item)) {
            XTreeWidgetItem_delete(item);
            break;
        }
        ++added;
    }
    return added;
}

XRect XTreeWidget_visualItemRect(const XTreeWidget* self, int row)
{
    XRect r;
    int flatRow;
    XRect_init(&r, 0, 0, 0, 0);
    if (!self || row < 0 || row >= self->m_topCount) return r;
    /* 顶层行深度 0：x=0、宽=控件宽；缩进（indentation）为子行几何
     * 预留。y 按之前各可见行逐行有效高累计（与自绘/命中/滚动同一行走
     * 累加函数，表头不占行带）；高 = 本行有效行高（[B19] wordWrap
     * 自适应；uniformRowHeights/wrap=false 时即统一行高）。 */
    r.x = 0;
    r.y = xtw_topRowY(self, row);
    r.width = XWidget_width((XWidget*)self);
    flatRow = xtw_prefixVisibleRows(self, row);
    r.height = xtw_itemHeightAt((XTreeWidget*)self, self->m_topItems[row],
                                0, flatRow);
    return r;
}

int XTreeWidget_sortColumn(const XTreeWidget* self)
{
    /* Qt 缺省 0（qtreewidget.h:266；实测新建控件 sortColumn()==0）。
       self 为 NULL 时同取缺省 0（Qt 无 NULL 对象语义，本库收敛口径）。 */
    return self ? self->m_sortColumn : 0;
}

int XTreeWidget_currentColumn(const XTreeWidget* self)
{
    /* 对标 QTreeWidget::currentColumn（qtreewidget.h:257）：当前条目的列号；
       无当前条目返回 -1（Qt 6.8.0 实测：空树 currentColumn() == -1，
       setCurrentItem(item) 后为 0）。本库当前索引由基类承载。 */
    int row = -1;
    int col = -1;
    if (!self) return -1;
    if (!XAbstractItemView_currentIndex(&self->m_base.m_base, &row, &col))
        return -1;
    return col;
}

/* ==================== 数据便捷族第二波（平铺行模型） ==================== */

int XTreeWidget_columnCount(const XTreeWidget* self)
{
    /* 列数状态承载（setColumnCount 写入；默认 1）。0 是合法列数
       （Qt 6.8.0 实测 setColumnCount(0) ⇒ columnCount()==0）。 */
    return self ? self->m_columnCount : 0;
}

void XTreeWidget_editItem(XTreeWidget* self, int row, int column)
{
    /* [P0-30 2026-11-12] 头注「本控件尚无编辑器/委托机制」已过期：编辑
     * 闭环建于 XAbstractItemView_edit（XAbstractItemView.c:689-），姊妹便利
     * 类都已接上（XListWidget.c:750-758、XTableWidget.c:3486-3492）。
     * 转发同一入口：是否真开由 itemsEditable/editTriggers 与模型 flags
     * 门禁决定（对齐 Qt editItem → edit(index)）。编辑器几何走本控件
     * [B19] 自查的 VXTreeWidget_visualRect（与绘制同一逐可见行有效高/
     * 隐藏列口径；class_init 注册，见本文件 :1591-1595）。
     * itemChanged(row) 的发射口径不变：由条目文本 setter 承担
     * （XTreeWidgetItem_setText/setTextAt，见本文件 :233-248）。 */
    if (!self || row < 0 || row >= self->m_topCount) return;
    if (column < 0 || column >= XTreeWidget_columnCount(self)) return;
    (void)XAbstractItemView_edit(&self->m_base.m_base, row, column);
}

int XTreeWidget_indexFromItem(const XTreeWidget* self,
                              const XTreeWidgetItem* item)
{
    /* 平铺行模型：行号即索引（恒等简化）。 */
    return xtw_topLevelRowOf(self, item);
}

void XTreeWidget_scrollToItem(XTreeWidget* self, int row)
{
    if (!self || row < 0 || row >= self->m_topCount) return;
    /* 与 setCurrentItem 同一滚动机制（EnsureVisible 语义）。 */
    xtw_scrollRowVisible(self, row);
}

int XTreeWidget_selectedItems(const XTreeWidget* self, int* outRows,
                              int maxCount)
{
    const XItemSelectionModel* selection;
    int i;
    int found = 0;
    if (!self || !outRows || maxCount <= 0) return 0;
    selection = self->m_base.m_base.m_selectionModel;
    for (i = 0; i < self->m_topCount && found < maxCount; ++i) {
        if (XItemSelectionModel_isSelected(selection, i, 0))
            outRows[found++] = i;
    }
    return found;
}

/* ==================== 便捷族二（查找/排序/命中/表头） ==================== */

/** @brief findItems flags bit1（值 2）= 递归子树（对应 Qt MatchRecursive）。
 *  @details bit0（值 1）= 精确相等，0=包含子串；缺省（未置 bit1）只搜顶层，
 *  与 Qt 6.8 QTreeWidget::findItems 缺省一致（qabstractitemmodel.cpp:2520
 *  `bool recurse = flags.testAnyFlag(Qt::MatchRecursive)`）。 */
#define XTW_FIND_FLAG_RECURSIVE 0x2

/** @brief findItems 前序遍历上下文（命中累计 + 输出窗口）。 */
typedef struct XTwFindContext
{
    const char* text;         /**< 匹配文本（借用）。 */
    int flags;                /**< bit0=精确/0=包含；bit1=递归子树。 */
    int* outRows;             /**< 输出数组（借用；可为 NULL 只统计）。 */
    int maxCount;             /**< 输出容量（<=0 只统计）。 */
    int hits;                 /**< 命中总数（不受输出容量截断）。 */
    int written;              /**< 已写出行数。 */
    int index;                /**< 当前前序序号（访问即自增）。 */
} XTwFindContext;

/** @brief 条目文本匹配（本条目 + 仅当 flags bit1 置位时递归子条目）。
 *  @details [第八波 TREE] Qt findItems 缺省只搜起始父节点的子行（顶层），
 *  MatchRecursive 才递归；改前 X 恒递归整树（超集），现按 bit1 分流。 */
static void xtw_findMatches(const XTreeWidgetItem* item, XTwFindContext* ctx)
{
    int i;
    const XString* cell;
    bool hit;
    if (!item) return;
    cell = XTreeWidgetItem_text(item);
    if (cell) {
        /* flags 位 1：精确相等；否则包含子串（均区分大小写，
         * 同 XListWidget_findItems 口径）。 */
        if (ctx->flags & 1)
            hit = XString_equals_utf8(cell, ctx->text, XChar_CaseSensitive);
        else
            hit = XString_contains_utf8(cell, ctx->text, XChar_CaseSensitive);
        if (hit) {
            /* 输出超上限截断，但命中总数继续累计（返回值可 >
             * maxCount，调用方据此判断截断）。 */
            if (ctx->outRows && ctx->written < ctx->maxCount)
                ctx->outRows[ctx->written++] = ctx->index;
            ++ctx->hits;
        }
    }
    ++ctx->index;
    /* [第八波 TREE] 仅递归位（bit1）置位时下钻子条目；缺省只遍历顶层。 */
    if (ctx->flags & XTW_FIND_FLAG_RECURSIVE) {
        for (i = 0; i < item->childCount; ++i)
            xtw_findMatches(item->children[i], ctx);
    }
}

int XTreeWidget_findItems(const XTreeWidget* self, const char* text,
                          int flags, int* outRows, int maxCount)
{
    XTwFindContext ctx;
    int i;
    if (!self || !text) return 0;
    ctx.text = text;
    ctx.flags = flags;
    ctx.outRows = outRows;
    ctx.maxCount = maxCount > 0 ? maxCount : 0;
    ctx.hits = 0;
    ctx.written = 0;
    ctx.index = 0;
    for (i = 0; i < self->m_topCount; ++i)
        xtw_findMatches(self->m_topItems[i], &ctx);
    return ctx.hits;
}

/**
 * @brief 排序后**选区与当前行随条目重排**（对标 Qt 持久索引迁移）。
 * @details Qt：QTreeModel::sort → `rootItem->sortChildren(column, order,
 *          true)`（qtreewidget.cpp:559）内部走 `changePersistentIndexList`
 *          ⇒ 选中项跟随条目（行号变、内容不变）；当前索引同样迁移。
 *          Qt 选择模型在 `_q_layoutChanged` 竖排提示分支**静默**重排
 *          （qitemselectionmodel.cpp:1005-1057）⇒ 排序不发选择信号。
 * @param perm  置换表：`perm[新行] = 旧行`（与表格/列表控件同约定）。
 * @param rows  顶层行数。
 */
static void xtw_selFollowRowPermutation(XTreeWidget* self, const int* perm,
                                        int rows)
{
    XItemSelectionModel* sm;
    int* inv = NULL;      /* inv[旧行] = 新行 */
    int* selRows = NULL;
    int* selCols = NULL;
    int n;
    int i;
    int curRow = -1;
    int curCol = -1;
    if (!self || !perm || rows <= 0) return;
    sm = self->m_base.m_base.m_selectionModel;
    if (!sm) return;
    inv = (int*)XMalloc_System(sizeof(int) * (size_t)rows);
    if (!inv) return;
    for (i = 0; i < rows; ++i) inv[i] = -1;
    for (i = 0; i < rows; ++i)
        if (perm[i] >= 0 && perm[i] < rows) inv[perm[i]] = i;
    n = XItemSelectionModel_selectedCount(sm);
    if (n > 0) {
        selRows = (int*)XMalloc_System(sizeof(int) * (size_t)n);
        selCols = (int*)XMalloc_System(sizeof(int) * (size_t)n);
    }
    if (n > 0 && (!selRows || !selCols)) {
        if (selRows) XFree_System(selRows);
        if (selCols) XFree_System(selCols);
        XFree_System(inv);
        return;
    }
    if (n > 0)
        n = XItemSelectionModel_selectedIndexes(sm, selRows, selCols, n);
    /* 静默迁移：排序不发选择信号（Qt 口径）⇒ 模型级静默窗口。
     * 本控件当前**没有**选择模型桥（发射点全在程序化路径），故只需
     * 模型级静默；将来若补桥，模型静默同样覆盖（桥靠模型信号驱动）。 */
    XItemSelectionModel_setQuiet(sm, true);
    for (i = 0; i < n; ++i) {
        int r = selRows[i];
        if (r < 0 || r >= rows) {
            selRows[i] = -1;   /* 越界格整格作废。 */
            selCols[i] = -1;
            continue;
        }
        selRows[i] = inv[r];
    }
    (void)XItemSelectionModel_rebuildSelection(sm, selRows, selCols, n);
    if (XItemSelectionModel_currentIndex(sm, &curRow, &curCol) &&
        curRow >= 0 && curRow < rows && inv[curRow] >= 0) {
        int newRow = inv[curRow];
        XItemSelectionModel_setCurrentIndex(
            sm, newRow, curCol, XItemSelectionModelSelectionFlag_NoUpdate);
        self->m_base.m_base.m_currentRow = newRow;
    }
    XItemSelectionModel_setQuiet(sm, false);
    if (selRows) XFree_System(selRows);
    if (selCols) XFree_System(selCols);
    XFree_System(inv);
}

/**
 * @brief 递归排序一棵子树（对标 Qt `QTreeWidgetItem::sortChildren(column,
 *        order, recursive=true)`）。
 * @details Qt 的 QTreeModel::sort 走 `rootItem->sortChildren(column, order,
 *          true)`（qtreewidget.cpp:559）⇒ **子条目也按同列排序**（递归）。
 *          本库此前只排顶层行 ⇒ 子树内部次序不动（与 Qt 不符）。
 * @param item   子树根（其 children 数组被就地重排）。
 * @param column 排序列。
 * @param order  0=升序，1=降序。
 * @note  稳定冒泡、相等不换位（与顶层排序同口径）；比较键取该列文本
 *        （未写入列视为 ""，与 Qt 的空 QString 同义）。
 */
static void xtw_sortSubtree(XTreeWidgetItem* item, int column, int order)
{
    int i;
    int j;
    if (!item) return;
    for (i = 0; i < item->childCount; ++i) {
        for (j = 0; j < item->childCount - 1 - i; ++j) {
            const char* a = XTreeWidgetItem_textAt_2(item->children[j], column);
            const char* b = XTreeWidgetItem_textAt_2(item->children[j + 1],
                                                     column);
            if (!a) a = "";
            if (!b) b = "";
            if ((order == 0 ? (XStrcmp(a, b) > 0) : (XStrcmp(a, b) < 0))) {
                XTreeWidgetItem* tmp = item->children[j];
                item->children[j] = item->children[j + 1];
                item->children[j + 1] = tmp;
            }
        }
    }
    for (i = 0; i < item->childCount; ++i)
        xtw_sortSubtree(item->children[i], column, order);
}

void XTreeWidget_sortItems(XTreeWidget* self, int column, int order)
{
    int i;
    int j;
    int* orig = NULL;     /* orig[i] = 排序后第 i 行的**旧行号**（置换表）。 */
    if (!self) return;
    if (column < 0 || column >= XTreeWidget_columnCount(self)) return;
    if (order != 0 && order != 1) return;
    if (self->m_topCount > 0) {
        orig = (int*)XMalloc_System(sizeof(int) * (size_t)self->m_topCount);
        if (!orig) return;
        for (i = 0; i < self->m_topCount; ++i) orig[i] = i;
    }
    /* 参照 XTableWidget_sortItems 冒泡：排序键 = 条目 UTF-8 文本
     * （空文本视为 ""）；稳定比较、相等不换位。 */
    for (i = 0; i < self->m_topCount; ++i) {
        for (j = 0; j < self->m_topCount - 1 - i; ++j) {
            const char* a = XTreeWidgetItem_textAt_2(self->m_topItems[j],
                                                     column);
            const char* b = XTreeWidgetItem_textAt_2(self->m_topItems[j + 1],
                                                     column);
            /* textAt_2 现按头文件契约对未写入/越界列返回 ""（空串最小），
               仍保留 NULL 防御：函数可为 NULL 对象返回 ""，但防御不增加
               成本且避免未来实现分支把 NULL 带进 XStrcmp。 */
            if (!a) a = "";
            if (!b) b = "";
            bool swap = (order == 0) ? (XStrcmp(a, b) > 0)
                                     : (XStrcmp(a, b) < 0);
            if (swap) {
                /* 整行数据随动：条目指针（连同其子树）、部件行表、
                 * 展开状态三组平行数组同步换位，行下标对齐不破坏。 */
                XTreeWidgetItem* item = self->m_topItems[j];
                self->m_topItems[j] = self->m_topItems[j + 1];
                self->m_topItems[j + 1] = item;
                if (self->m_cellWidgets) {
                    XWidget** cells = self->m_cellWidgets[j];
                    self->m_cellWidgets[j] = self->m_cellWidgets[j + 1];
                    self->m_cellWidgets[j + 1] = cells;
                }
                if (self->m_topExpanded && self->m_topExpCapacity > j + 1) {
                    bool expanded = self->m_topExpanded[j];
                    self->m_topExpanded[j] = self->m_topExpanded[j + 1];
                    self->m_topExpanded[j + 1] = expanded;
                }
                if (orig) {          /* 置换表随动：新行 → 旧行。 */
                    int tmpOrig = orig[j];
                    orig[j] = orig[j + 1];
                    orig[j + 1] = tmpOrig;
                }
                xtw_bridgeSync(self); /* 四期②：排序后模型桥行序同步。 */
            }
        }
    }
    /* 选区与当前行随条目重排（Qt：changePersistentIndexList，见
       xtw_selFollowRowPermutation）；排序本身静默（Qt 口径）。 */
    if (orig) {
        xtw_selFollowRowPermutation(self, orig, self->m_topCount);
        XFree_System(orig);
    }
    /* 子条目同样按该列递归排序（Qt：sortChildren(..., recursive=true)）。
     * 顶层条目逐棵处理——**不碰不可见根**（它的 children 借用 m_topItems，
     * 排序会打乱顶层行序）。 */
    for (i = 0; i < self->m_topCount; ++i)
        xtw_sortSubtree(self->m_topItems[i], column, order);
    /* 排序结果承载（sortColumn 读取）。 */
    self->m_sortColumn = column;
    self->m_sortOrder = order;
    XWidget_update((XWidget*)self);
}

int XTreeWidget_itemAt(const XTreeWidget* self, int x, int y)
{
    if (!self || x < 0 || x >= XWidget_width((XWidget*)self) || y < 0)
        return -1;
    /* 与自绘/鼠标命中同一几何：xtw_rowAtY 按各行展开态子树行带累计
     * 反查（折叠行子树不占位）；y 超出行带总高返回 -1。基类
     * XTreeView 的 indexAt 按内部 m_model 固定网格反推，与本控件
     * 条目树几何不一致，故不走基类虚槽分派（见 @note）。 */
    return xtw_rowAtY(self, y, NULL);
}

void XTreeWidget_setHeaderLabels(XTreeWidget* self,
                                 const char* const* labels, int count)
{
    int i;
    if (!self || !labels || count <= 0) return;
    if (count > self->m_headerCapacity) {
        int cap = self->m_headerCapacity > 0 ? self->m_headerCapacity : 4;
        XString** grown;
        while (cap < count) cap *= 2;
        grown = (XString**)XRealloc_System(
            self->m_headerLabels, sizeof(XString*) * (size_t)cap);
        if (!grown) return;
        /* 新增区域必须清零：下方循环以 m_headerLabels[i] 是否为 NULL
         * 判定首次创建；realloc 的未初始化内存是野指针，直接复用会
         * 崩溃（同 XTableWidget 垂直表头扩容模式）。 */
        XMemset(grown + self->m_headerCapacity, 0,
                sizeof(XString*) * (size_t)(cap - self->m_headerCapacity));
        self->m_headerLabels = grown;
        self->m_headerCapacity = cap;
    }
    for (i = 0; i < count; ++i) {
        if (!self->m_headerLabels[i])
            self->m_headerLabels[i] = XString_create();
        if (self->m_headerLabels[i])
            XString_assign_utf8(self->m_headerLabels[i],
                                labels[i] ? labels[i] : "");
    }
    if (count > self->m_headerCount) self->m_headerCount = count;
    /* 列数不足时按 Qt 口径增长（qtreewidget.cpp:2821-2822
     * `if (columnCount() < labels.size()) setColumnCount(labels.size());`）。 */
    if (count > self->m_columnCount) XTreeWidget_setColumnCount(self, count);
    /* 表头条目**自身**列文本（Qt headerItem()->setText(i,label)）——
     * 不是子条目（旧口径 child(i)↔列 i 已按 Qt 收敛）。 */
    if (self->m_headerItem) {
        for (i = 0; i < count; ++i)
            XTreeWidgetItem_setTextAt_2(self->m_headerItem, i,
                                        labels[i] ? labels[i] : "");
    }
    XWidget_update((XWidget*)self);
}

void XTreeWidget_setHeaderLabel(XTreeWidget* self, const char* label)
{
    const char* labels[1];
    labels[0] = label; /* NULL 允许：批量族元素 NULL=空文本。 */
    /* 便捷转发：走 setHeaderLabels 同一承载（首次创建、重复覆写）。 */
    XTreeWidget_setHeaderLabels(self, labels, 1);
}

XTreeWidgetItem* XTreeWidget_headerItem(const XTreeWidget* self)
{ return self ? self->m_headerItem : NULL; }

const char* XTreeWidget_headerLabel(const XTreeWidget* self, int column)
{
    /* 事实源 = 表头条目自身列文本（Qt headerItem()->text(column)）。 */
    if (!self || column < 0) return "";
    if (self->m_headerItem)
        return XTreeWidgetItem_textAt_2(self->m_headerItem, column);
    /* 表头条目创建失败时的兜底：绘制缓存。 */
    if (column >= self->m_headerCount || !self->m_headerLabels ||
        !self->m_headerLabels[column])
        return "";
    {
        const char* utf8 = XString_toUtf8(self->m_headerLabels[column]);
        return utf8 ? utf8 : "";   /* 空串归一，理由见 textAt_2。 */
    }
}

void XTreeWidget_setHeaderItem(XTreeWidget* self, XTreeWidgetItem* item)
{
    int i;
    int newCount;
    if (!self || !item) return;
    if (self->m_headerItem == item) return;
    /* 对标 Qt 6.8 QTreeWidget::setHeaderItem（qtreewidget.cpp:2788-2807）：
     * 条目自身的逐列文本就是各列表头；列数按 item->columnCount() 同步。 */
    newCount = XTreeWidgetItem_columnCount(item);
    if (self->m_headerItem) XTreeWidgetItem_delete(self->m_headerItem);
    self->m_headerItem = item; /* 移交所有权：随控件析构。 */
    /* 列数按条目列数同步。**不**经 XTreeWidget_setColumnCount：Qt 的
     * setHeaderItem 走 beginInsertColumns/endInsertColumns，不会像
     * QTreeModel::setColumnCount 那样给新列写 "N" 占位文本（会覆盖
     * 调用方刚给的列文本）。 */
    if (newCount != self->m_columnCount) {
        if (newCount > self->m_cellColCapacity)
            xtw_ensureCellCols(self, newCount);
        self->m_columnCount = newCount;
        xtw_bridgeSync(self);
    }
    /* 回填绘制缓存（绘制路径读 m_headerLabels）。 */
    for (i = 0; i < newCount; ++i)
        xtw_setHeaderLabelAt(self, i, XTreeWidgetItem_textAt_2(item, i));
    if (newCount > self->m_headerCount) self->m_headerCount = newCount;
    XWidget_update((XWidget*)self);
}

/* ==================== 展开/折叠与结构便捷族（对标 QTreeWidget） ==================== */

void XTreeWidget_expandItem(XTreeWidget* self, int row)
{
    /* 展开状态承载（m_topExpanded）由折叠变展开：发射 itemExpanded，
     * 折叠行的子树恢复绘制（对接说明见 @note）。
     * 叶子行同样置位（对标 Qt 6.8.0 实测：QTreeWidget::expandItem 对无
     * 子条目条目调用后 QTreeWidgetItem::isExpanded() 为 true）。 */
    xtw_setRowExpanded(self, row, true, false);
}

void XTreeWidget_collapseItem(XTreeWidget* self, int row)
{
    /* 展开状态承载（m_topExpanded）由展开变折叠：发射 itemCollapsed，
     * 折叠后子树停止绘制（对接说明见 @note）。 */
    xtw_setRowExpanded(self, row, false, false);
}

/* 注：顶层行列文本写入 = XTreeWidgetItem_setTextAt_2(
 *   XTreeWidget_topLevelItem(self,row), column, text)
 * （2026-11-13 P2-39 删除行级便捷转发，附带消掉孤立 _2 后缀）。 */

int XTreeWidget_indexOfTopLevelItem(const XTreeWidget* self,
                                    const char* text)
{
    int i;
    if (!self || !text) return -1;
    for (i = 0; i < self->m_topCount; ++i) {
        const XString* cell = XTreeWidgetItem_text(self->m_topItems[i]);
        /* 精确相等（区分大小写，同 findItems 精确模式口径），仅顶层
         * 条目参与匹配（对标 indexOfTopLevelItem 只查顶层）。 */
        if (cell && XString_equals_utf8(cell, text, XChar_CaseSensitive))
            return i;
    }
    return -1;
}

int XTreeWidget_itemAbove(const XTreeWidget* self, int row)
{
    /* 平铺顶层行模型：可视次序即行号次序，above = row - 1。 */
    if (!self || row <= 0 || row >= self->m_topCount) return -1;
    return row - 1;
}

int XTreeWidget_itemBelow(const XTreeWidget* self, int row)
{
    /* 平铺顶层行模型：可视次序即行号次序，below = row + 1。 */
    if (!self || row < 0 || row >= self->m_topCount - 1) return -1;
    return row + 1;
}

void XTreeWidget_setColumnCount(XTreeWidget* self, int count)
{
    int old;
    if (!self || count < 0) return; /* Qt：`if (columns < 0) return;`。 */
    old = self->m_columnCount;
    if (count == old) return;
    /* 列容量对接：扩大列数时同步扩容单元格部件各行列容量，
     * 新列的 setItemWidget 挂载即时可用。 */
    if (count > self->m_cellColCapacity)
        xtw_ensureCellCols(self, count);
    self->m_columnCount = count;
    /* 表头条目列数随列数同步（Qt QTreeModel::setColumnCount：
     * values.resize(columns)，新增列头文本取列号 "N"，qtreewidget.cpp:156-168）。 */
    if (self->m_headerItem) {
        if (count < old) {
            xtw_itemSetColumnCount(self->m_headerItem, count);
        } else {
            int i;
            char buf[24];
            for (i = old; i < count; ++i) {
                XSnprintf(buf, sizeof(buf), "%d", i + 1);
                XTreeWidgetItem_setTextAt_2(self->m_headerItem, i, buf);
            }
        }
    }
    xtw_bridgeSync(self); /* 四期②：列数变化同步模型列数与内容。 */
    XWidget_update((XWidget*)self);
}

/* ==================== 信号（调用即发射并返回连接句柄） ==================== */

void* XTreeWidget_itemClicked_signal(XTreeWidget* self, int row)
{
    /* 载荷 (row, item)：真实发射点在 VXTreeWidget_mousePressEvent
     * （携带命中条目本体）；本句柄手动发射路径条目未知，以 NULL 占
     * 位保持双参载荷恒定。 */
    xtw_emitRowItem(self, (size_t)XTreeWidget_itemClicked_signal, row,
                    NULL);
    return (void*)(size_t)XTreeWidget_itemClicked_signal;
}

void* XTreeWidget_itemDoubleClicked_signal(XTreeWidget* self, int row)
{
    xtw_emitRow(self, (size_t)XTreeWidget_itemDoubleClicked_signal, row);
    return (void*)(size_t)XTreeWidget_itemDoubleClicked_signal;
}

void* XTreeWidget_itemPressed_signal(XTreeWidget* self, int row)
{
    /* 载荷 (row, item)：与 itemClicked 同为双参（见本函数真实发射
     * 点 VXTreeWidget_mousePressEvent；手动路径条目 NULL 占位）。 */
    xtw_emitRowItem(self, (size_t)XTreeWidget_itemPressed_signal, row,
                    NULL);
    return (void*)(size_t)XTreeWidget_itemPressed_signal;
}

void* XTreeWidget_itemActivated_signal(XTreeWidget* self, int row)
{
    xtw_emitRow(self, (size_t)XTreeWidget_itemActivated_signal, row);
    return (void*)(size_t)XTreeWidget_itemActivated_signal;
}

void* XTreeWidget_itemEntered_signal(XTreeWidget* self, int row)
{
    /* 真实发射点：VXTreeWidget_mouseMoveEvent 进入新顶层行（§8.0g16
     * 数据模型四期③；连接方亦可直接调用本句柄手动发射）。 */
    xtw_emitRow(self, (size_t)XTreeWidget_itemEntered_signal, row);
    return (void*)(size_t)XTreeWidget_itemEntered_signal;
}

void* XTreeWidget_itemChanged_signal(XTreeWidget* self, int row)
{
    xtw_emitRow(self, (size_t)XTreeWidget_itemChanged_signal, row);
    return (void*)(size_t)XTreeWidget_itemChanged_signal;
}

void* XTreeWidget_itemExpanded_signal(XTreeWidget* self, int row)
{
    xtw_emitRow(self, (size_t)XTreeWidget_itemExpanded_signal, row);
    return (void*)(size_t)XTreeWidget_itemExpanded_signal;
}

void* XTreeWidget_itemCollapsed_signal(XTreeWidget* self, int row)
{
    xtw_emitRow(self, (size_t)XTreeWidget_itemCollapsed_signal, row);
    return (void*)(size_t)XTreeWidget_itemCollapsed_signal;
}

void* XTreeWidget_currentItemChanged_signal(XTreeWidget* self, int current,
                                            int previous)
{
    xtw_emitRow2(self, (size_t)XTreeWidget_currentItemChanged_signal,
                 current, previous);
    return (void*)(size_t)XTreeWidget_currentItemChanged_signal;
}

void* XTreeWidget_itemSelectionChanged_signal(XTreeWidget* self)
{
    xtw_emitNone(self, (size_t)XTreeWidget_itemSelectionChanged_signal);
    return (void*)(size_t)XTreeWidget_itemSelectionChanged_signal;
}

/* ==================== 渲染 ==================== */

/** @brief 调色板取色助手（对照 XTableWidget.c xtw_color 范式；
 *  根因：自绘配色硬编码不读调色板，非默认调色板下仍白底黑字）。 */
static uint32_t xtw_color(const XTreeWidget* self, XPaletteColorRole role)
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

/** @brief 列 x/宽（行内容消费与表头同规则：显式列宽
 *         XTreeView_setColumnWidth>0 优先，其余**可见**列均摊剩余宽度；
 *         隐藏列不占 x、不产生宽度——与 xtw_columnRange/测高/裸视图
 *         的隐藏列口径一致）。 */
static void xtw_columnSpan(const XTreeWidget* tw, int column, int width,
                           int* outX, int* outW)
{
    int cols;
    int c;
    int autoShare;
    int x = 0;
    if (outX) *outX = 0;
    if (outW) *outW = 0;
    if (!tw || column < 0 || width <= 0) return;
    cols = XTreeWidget_columnCount(tw);
    if (column >= cols) return;
    autoShare = xtw_autoColumnShare(tw, cols);
    for (c = 0; c < cols; ++c) {
        int w;
        if (XTreeView_isColumnHidden(&tw->m_base, c)) continue;
        w = xtw_effectiveColumnWidth(tw, c, autoShare);
        if (c == column) {
            if (outX) *outX = x;
            if (outW) *outW = w;
            return;
        }
        x += w;
    }
    if (outX) *outX = x;
    if (outW) *outW = 0;
}

/** @brief 列的生效宽（显式列宽 >0 优先；否则自动铺满均摊份额）。 */
static int xtw_effectiveColumnWidth(const XTreeWidget* self, int column,
                                    int autoShare)
{
    int w;
    if (!self || column < 0) return 0;
    w = XTreeView_columnWidth(&self->m_base, column);
    if (w > 0) return w;
    return autoShare > 0 ? autoShare : 0;
}

/** @brief 当前绘制列区间 [left,right]（[B19] 复刻裸视图 xtv_columnRange /
 *         Qt QTreeViewPrivate::startAndEndColumns，qtreeview.cpp:4043-4056：
 *         左缘 visualIndexAt 兜底 0、右缘兜底 count-1；隐藏列宽 0 不推进
 *         x；无可见列时 [0, cols-1]）。 */
static void xtw_columnRange(const XTreeWidget* self, int* outLeft,
                            int* outRight)
{
    int cols;
    int autoShare;
    int total = 0;
    int left = -1;
    int right = -1;
    int viewportW;
    int c;
    int x;
    if (outLeft) *outLeft = 0;
    if (outRight) *outRight = 0;
    if (!self) return;
    cols = XTreeWidget_columnCount(self);
    if (cols <= 0) return;
    autoShare = xtw_autoColumnShare(self, cols);
    for (c = 0; c < cols; ++c) {
        int w;
        if (XTreeView_isColumnHidden(&self->m_base, c)) continue;
        w = xtw_effectiveColumnWidth(self, c, autoShare);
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
            if (XTreeView_isColumnHidden(&self->m_base, c)) continue;
            w = xtw_effectiveColumnWidth(self, c, autoShare);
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

/** @brief 指定列是否属于绘制集合（非隐藏且在 [left,right] 内）。 */
static bool xtw_columnDrawn(const XTreeWidget* self, int column, int left,
                            int right)
{
    if (!self || column < 0) return false;
    if (XTreeView_isColumnHidden(&self->m_base, column)) return false;
    return column >= left && column <= right;
}

/** @brief 画 1px 焦点框（PE_FrameFocusRect；[B19] 与裸视图
 *         xtv_drawFocusFrame 同原语）。取色按 Qt 6.8
 *         QCommonStyle::drawPrimitive(PE_FrameFocusRect)
 *         （qcommonstyle.cpp:214-232）：选项 backgroundColor 未设时取
 *         `palette.windowText()`，**不是 ButtonText**；XCommonStyle 也在
 *         绘制内部显式设 WindowText 画笔。本函数先设同色画笔只作非
 *         XCommonStyle 实现的兜底，最终像素由样式层同口径决定。
 *         本函数只服务 XTreeWidget 自绘；XSTYLE_ON=0 时随样式层裁剪。 */
static void xtw_drawFocusFrame(XTreeWidget* self, XPainter* painter,
                               XRect rect)
{
#if XSTYLE_ON
    XStyle* style;
    if (!self || !painter || rect.width < 2 || rect.height < 2) return;
    style = XWidget_style((XWidget*)self);
    if (!style) return;
    {
        XStyleOption foc;
        XStyleOption_init(&foc, XStylePE_FrameFocusRect);
        foc.m_rect = rect;
        foc.m_state = XStyleState_HasFocus | XStyleState_KeyboardFocusChange;
        if (XWidget_isEnabled((XWidget*)self))
            foc.m_state |= XStyleState_Enabled;
#if XPALETTE_ON
        foc.m_palette = XWidget_palette((XWidget*)self);
#endif
        XPainter_setPen(painter,
                        xtw_color(self, XPaletteColorRole_WindowText));
        XStyle_drawPrimitive_base(style, XStylePE_FrameFocusRect, &foc,
                                  painter, (XWidget*)self);
    }
#else
    (void)self; (void)painter; (void)rect;
#endif
}

/** @brief 委托绘制树单元格内容（[F 批 2026-11-26] 行体委托接线；
 *         [delegate-gate 2026-11-28] 打开缺省委托 paint 消费闸）。
 *  @details 对标 Qt 6.8 `QTreeView::drawRow` 的逐列分派
 *           `itemDelegateForIndex(modelIndex)->paint(painter, opt,
 *           modelIndex)`（qtreeview.cpp:1852；drawRow :1675：每列条目内容
 *           由委托绘制，视图只负责行/分支/焦点底色）。解析口径与
 *           XListView.c / XTableView.c 同款：`XAbstractItemView_resolveDelegate`
 *           取生效委托（行级 → 列级 → 视图默认 → 懒创建内建默认），
 *           **一律**经 XItemDelegate_paint_base 绘制本格——缺省委托
 *           （未覆写 Paint）同样被消费（paintOverridden 消费闸拆除），
 *           视图不再自绘条目内容、不存在「自绘 + 委托」双画。
 *  @note 树控件的条目是便利层（`XTreeWidgetItem`），内建桥模型只承载
 *        顶层行/列 ⇒ `row` 实参：顶层条目取**顶层行号**；子条目取 **-1**
 *        （桥模型没有子行 ⇒ 跳过行级委托，列级/默认委托照常；-1 也是
 *        `XAbstractItemView_itemDelegateForRow` 的「未设置」口径）。子
 *        条目自身文本经 option.m_text 下发，委托不应回查模型取子行文本。
 *        选项构造同 XTableView.c：rect/state/
 *        palette/font/text/省略/对齐/勾选/换行特征；未设 FontRole 时下发
 *        视图字体（Qt initViewItemOption 的 option.font = font()）。
 *        视图的选中底色、分支指示器与行分隔线仍由视图绘制（委托只在
 *        列带内画内容，同 XListView 的「委托管内容、视图管底色/分隔」
 *        口径）。
 *  @param self 目标树控件（委托解析宿主）。
 *  @param item 本行条目（取显示文本/列 0 勾选态）。
 *  @param painter 绘制器（调用方已平移到内容坐标；本格矩形同为内容坐标）。
 *  @param row 委托解析行号（顶层条目 = 顶层行号；子条目 = -1，见上注）。
 *  @param column 列号。
 *  @param cellX/cellY/cellW/cellH 本格矩形（内容坐标）。
 *  @param selected 本行/本条目是否处于选中态（State_Selected）。
 *  @return true = 委托已绘制本格内容（生效委托恒非 NULL ⇒ 恒 true；
 *          false 仅入参/几何无效）。
 */
static bool xtw_paintCellByDelegate(XTreeWidget* self,
                                    const XTreeWidgetItem* item,
                                    XPainter* painter, int row, int column,
                                    int cellX, int cellY, int cellW, int cellH,
                                    bool selected)
{
    XAbstractItemView* view;
    XItemDelegate* delegate;
    XStyleOptionViewItem opt;
    const XFont* font;
    XFont viewFont;
    bool fontCopy = false;
    const char* text;
    int checkState = -1;
    int align;
    if (!self || !item || !painter) return false;
    if (cellW <= 0 || cellH <= 0) return false;
    view = &self->m_base.m_base;
    delegate = XAbstractItemView_resolveDelegate(view, row, column);
    if (!delegate) return false;
    text = (column == 0) ? XTreeWidgetItem_text_2(item)
                         : XTreeWidgetItem_textAt_2(item, column);
    /* 本宿主只有列 0 承载勾选指示（XTreeWidgetItem 单勾选态，对标列 0
     * CheckStateRole；列 1+ 无勾选 role）。Unchecked 在本宿主语义是
     * 「无指示器」而非 Qt 的「有 role 但未勾」⇒ 不置 HasCheckIndicator。 */
    if (column == 0 && item->checkState != XItemCheckState_Unchecked)
        checkState = item->checkState;
    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
#if XSTYLE_ON
    /* Qt 顺序：initViewItemOption 先写缺省（displayAlignment/
     * textElideMode/decorationSize），逐条目 role/视图开关随后覆盖
     * （QStyledItemDelegate::initStyleOption 的「先基类缺省、后 role」）。 */
    XAbstractItemView_initViewItemOption_base(view, &opt);
#endif /* XSTYLE_ON */
    opt.m_base.m_rect = (XRect){ cellX, cellY, cellW, cellH };
    opt.m_base.m_state =
        (selected ? XStyleState_Selected : XStyleState_None) |
        XStyleState_Enabled | XStyleState_Item;
    opt.m_base.m_palette = XWidget_palette((XWidget*)self);
    font = XAbstractItemView_itemFont(view, row, column);
    if (!font) {
        viewFont = XWidget_font((const XWidget*)self);
        font = &viewFont;
        fontCopy = true;
    }
    opt.m_font = font;
    opt.m_base.m_text = text;
    opt.m_text = text;
    align = XAbstractItemView_itemTextAlignment(view, row, column);
    if (align != 0) opt.m_displayAlignment = (uint32_t)align;
    opt.m_textElideMode = (uint8_t)XAbstractItemView_textElideMode(view);
    opt.m_checkState = (checkState >= 0) ? (uint8_t)checkState : 0;
    opt.m_features = self->m_base.m_wordWrap
                         ? XStyleOptionViewItemFeature_WrapText
                         : XStyleOptionViewItemFeature_None;
    /* 本宿主有效单元格的显示文本恒存在（空串也算有值），同 XListView
     * 的 HasDisplay 口径。 */
    opt.m_features |= XStyleOptionViewItemFeature_HasDisplay;
    if (checkState >= 0)
        opt.m_features |= XStyleOptionViewItemFeature_HasCheckIndicator;
    XItemDelegate_paint_base(delegate, painter, &opt, view, row, column);
    if (fontCopy) XClassDeinit((XClass*)&viewFont);
    return true;
}

/** @brief 绘制单行自身内容（底色/勾选/文本/展开器/分隔线）。
 *  @details 从 xtw_drawItem 拆出（[局部刷新 2026-11-22]）：行级脏区判定
 *           留在 xtw_drawItem（行墨迹包络与脏区求交、行序收口），本函数
 *           只负责「该行确定要重画」时的像素落墨。
 *  @param dirty 视口坐标脏区（非 NULL；调用方保证行带与它纵向相交）。
 *               文本/勾选/展开器各自再按**自己的横向墨迹盒**与 dirty
 *               求交——元素盒外不产生像素（列带原有的 IntersectClip 仍
 *               保留，两层裁剪同向收口）。行底色/分隔线横铺视口，只由
 *               外层全局裁剪收口。
 *  @note 横向跳过判据全部取元素**可见**范围（列带裁剪后的范围）向左右
 *        各放 4px 字形侧承余量；[delegate-gate 2026-11-28] 起条目内容
 *        （文本/勾选）由生效委托在选项矩形内自绘自裁（缺省 Paint 的
 *        文本区右缘内缩 XITEMDELEGATE_TEXT_HMARGIN），列带即真实墨迹
 *        边界，按列反算是安全的。
 *  @note [L4910 2026-12-01] columnCount==0 ⇒ 行带底色/±指示器/分隔线
 *        三处落墨同门跳过（zeroCol）：Qt drawTree 的 `header->count()==0`
 *        整树早退（qtreeview.cpp:1526-1529）对条目格之外同样生效，0 列
 *        整树无墨迹（条目内容由既有 col0W>0 / columnCount>1 门跳过）。
 */
static void xtw_drawRowBody(XTreeWidget* self, XTreeWidgetItem* item,
                            XPainter* painter, int depth, int y0, int rh,
                            int topRow, int k, const XRect* dirty)
{
    XTreeView* tv = &self->m_base;
    int indent = (tv->m_indentation > 0 ? tv->m_indentation : 20);
    int viewW = XWidget_width((XWidget*)self);
    int dirtyRight = dirty ? dirty->x + dirty->width : 0;
    int delegateRow; /* 委托解析行号（顶层条目=行号；子条目 -1，见下）。 */
    XRect cell;
    uint32_t base;
    uint32_t highlight;
    bool selected;
    /* [L4910 2026-12-01] 0 列整树无墨迹门（三处落墨同门，见下各门）：
     * Qt `QTreeView::drawTree`（qtreeview.cpp:1526-1529）在
     * `d->header->count() == 0` 时整树早退只 paintAlternatingRowColors——
     * 0 列没有可绘条目格，行带底色/±指示器/分隔线一并不出（该层在本宿主
     * 自绘路径无对应层 ⇒ 三处落墨就地加门；条目内容此前已由
     * col0W>0 / columnCount>1 门跳过，[Qt 对齐 2026-11-22]）。 */
    bool zeroCol = (XTreeWidget_columnCount(self) == 0);
    base = xtw_color(self, XPaletteColorRole_Base);
    highlight = xtw_color(self, XPaletteColorRole_Highlight);
    /* 选中行整行 Highlight 填充（[delegate-gate 2026-11-28] 条目文本的
     * HighlightedText 反色归缺省 Paint 的调色板段，视图侧不再取；
     * 对标 QTreeView::drawRow qtreeview.cpp:1781 的 isSelected(modelIndex)
     * → State_Selected，经 PE_PanelItemViewRow 以 Highlight 刷填充
     * 整行背景，qcommonstyle.cpp:706）。
     * 粒度口径（第二轮 #14）：选择模型仍为顶层行（itemClicked 首参
     * row / selectedItems 等 apitest 契约不变）；子条目命中行按 Qt
     * 「点击索引即当前索引、isSelected 对子条目索引同样成立」的语义
     * 呈现 Highlight（qt QTreeView 点子节点只亮该子行、父行不亮），
     * 此时其顶层行本体不再重复刷 Highlight（一行一选中）。承载见
     * xtw_setCurChild（文件级 static，不占契约头字段）。 */
    selected =
        self->m_base.m_base.m_selectionMode !=
            XAbstractItemViewSelectionMode_NoSelection &&
        ((item->parent == NULL)
             ? (!xtw_bandHasChildCur(self, topRow) &&
                XItemSelectionModel_isSelected(
                    self->m_base.m_base.m_selectionModel, topRow, 0))
             : xtw_curChildHit(self, topRow, k));
    /* [F 批 2026-11-26] 委托解析行号：顶层条目 = 模型行号；子条目在内建
     * 桥模型（只承载顶层行/列）里没有行 ⇒ -1（跳过行级委托，列级/默认
     * 委托照常；-1 也是 XAbstractItemView_itemDelegateForRow 的「未设置」
     * 口径）。子条目文本仍经 option.m_text 下发。 */
    delegateRow = (item->parent == NULL) ? topRow : -1;
    cell.x = 0;
    cell.y = y0;
    cell.width = XWidget_width((XWidget*)self);
    cell.height = rh;
    if (!zeroCol) { /* [L4910] 三处落墨第一处：0 列行带不填充。 */
        if (item->parent == NULL) {
            XPainter_fillRect(painter, &cell, base);
            if (selected) XPainter_fillRect(painter, &cell, highlight);
        } else if (selected) {
            /* 子条目命中行：与顶层行同口径整行 Highlight（原实现子条目
             * 从不填充，点子行高亮滞留顶层行——复扫 #14 partial 根因）。 */
            XPainter_fillRect(painter, &cell, highlight);
        }
    }
    /* [B19] 列 0 的可见带：与表头/列 1+/测高同一 xtw_columnSpan 规则
     * （隐藏列不占位；单列树同样按显式列宽裁剪）。
     * [Qt 对齐 2026-11-22] columnCount==0 时 col0W 恒 0 ⇒ 下方
     * `col0W > 0` 门直接跳过条目内容（文本/勾选框）：Qt
     * `QTreeView::drawTree`（qtreeview.cpp:1523）在 `header->count()==0`
     * 时提前返回，0 列没有可绘的条目格——删除历史「0 列按整视口宽画」
     * 回退后与 Qt 同语义。
     * [L4910 2026-12-01] 行底色/分隔线/树分支**同受** 0 列门（上方
     * zeroCol）：Qt 的 drawTree 早退在条目格之外同样不出行带/分支/分隔
     * 墨迹——旧注「不在条目格内、不受影响」已按 L4910 订正。 */
    if (!XTreeView_isColumnHidden(tv, 0)) {
        int col0X = 0;
        int col0W = 0;
        int cols = XTreeWidget_columnCount(self);
        if (cols > 0)
            xtw_columnSpan(self, 0, viewW, &col0X, &col0W);
        /* 列 0 恒起于 x=0（画布左缘）；col0X 参与横向墨迹盒判定。 */
        if (col0W > 0) {
            /* [delegate-gate 2026-11-28] 列 0 内容（勾选/文本）**一律由
             * 生效委托绘制**（缺省槽亦消费，paintOverridden 闸拆除）——
             * 本宿主既有自绘（xtw_drawCheckIndicator /
             * xtw_drawColumn0Text / xtw_drawWrappedCell）已随之拆除，
             * 条目内容无双画。展开器与行分隔线仍由视图绘制。
             * 条目矩形左缘取本宿主列 0 的**分支带右缘**（缩进 × 深度
             * + 12）：Qt drawRow 的条目矩形从树分支带右缘起
             * （`opt.rect.setRect(i + position, y, width - i, height)`，
             * qtreeview.cpp:1835）——勾选框/文本由委托在该矩形内按样式
             * 布局落墨（缺省 Paint 的 SE_ItemViewItemCheckIndicator 子
             * 元素矩形 + 文本区），与未委托行的旧笔位同量级。 */
            int col0Inset = indent * depth + 12;
            if (col0Inset < 0) col0Inset = 0;
            if (col0Inset > col0W) col0Inset = col0W;
            if (!dirty || (dirty->x < col0X + col0W + 4 &&
                           dirtyRight > col0X - 4)) {
                (void)xtw_paintCellByDelegate(self, item, painter, delegateRow,
                                              0, col0X + col0Inset, y0,
                                              col0W - col0Inset, rh, selected);
            }
        }
    }
    /* 列 1+ 内容消费（四期④ → [delegate-gate 2026-11-28]）：各列条目
     * 内容**一律由生效委托绘制**（缺省槽亦消费，含空文本单元格：Qt 对
     * 每个条目索引都调委托 paint，qtreeview.cpp:1852）——本宿主列 1+
     * 既有自绘已随闸拆除，无双画。 */
    if (XTreeWidget_columnCount(self) > 1) {
        int col;
        for (col = 1; col < XTreeWidget_columnCount(self); ++col) {
            int colX = 0;
            int colW = 0;
            if (XTreeView_isColumnHidden(tv, col)) continue;
            xtw_columnSpan(self, col, viewW, &colX, &colW);
            if (colW <= 8) continue;
            /* [局部刷新 2026-11-22] 列 1+ 文本墨迹横向范围 = 列带
             * [colX, colX+colW)（委托在选项矩形内自裁），左右各留 4px
             * 侧承余量；不相交 ⇒ 整格省掉。 */
            if (dirty && (dirty->x >= colX + colW + 4 ||
                          dirtyRight <= colX - 4))
                continue;
            (void)xtw_paintCellByDelegate(self, item, painter, delegateRow,
                                          col, colX, y0, colW, rh, selected);
        }
    }
    /* 子节点指示（顶层行按展开态绘制 +/-：折叠补竖线；[B19] 列 0 隐藏
     * 时与裸视图一致不画分支带；[L4910] 0 列整树同门不画）。 */
    if (!zeroCol &&
        item->childCount > 0 &&
        !XTreeView_isColumnHidden(tv, 0)) {
        int bx = indent * depth + 4;
        int by = y0 + rh / 2;
        bool expanded = (item->parent != NULL)
                            ? true
                            : xtw_isExpanded(self, topRow);
        /* [局部刷新 2026-11-22] 展开器墨迹盒：横线 x∈[bx-2,bx+2]、竖线
         * y∈[by-3,by+3]（1px 笔宽）；盒外各留 1~2px 防御余量。纵向已由
         * 行包络判过，此处只判横向。 */
        if (!dirty || (dirty->x < bx + 4 && dirtyRight > bx - 4)) {
            XPainter_setPen(painter, 0xFF888888u);
            XPainter_drawLine(painter, bx - 2, by, bx + 2, by);
            if (!expanded)
                XPainter_drawLine(painter, bx, by - 3, bx, by + 3);
        }
    }
    /* 行分隔线（[L4910] 三处落墨第三处：0 列不画——Qt drawTree 0 列
     * 早退后分隔线同样不出）。 */
    if (!zeroCol) {
        XPainter_setPen(painter, 0xFFDDDDDDu);
        XPainter_drawLine(painter, 0, y0 + rh - 1,
                          XWidget_width((XWidget*)self), y0 + rh - 1);
    }
}

/** @brief 绘制单个条目行（前序递归；k = 本条目在顶层行带内的前序
 *         序号：顶层本体 0、首个子条目 1…与 xtw_hitItemAt 输出同一
 *         口径，即行带内行偏移；flatBase = 本顶层行带首行在**可见前序
 *         序列表**中的下标，供 wordWrap 测高缓存定位）。
 *  @note [B19] 行高逐条目取（xtw_itemHeightAt）：wrap 开启时按内容
 *        自适应，wrap 关/uniformRowHeights=true 时恒为统一行高（与改前
 *        逐像素一致）；y 指针按本行有效高推进，与 visualItemRect/
 *        itemAt/滚动范围同一累加口径。
 *  @note [局部刷新 2026-11-22] PAINT 矩形消费（与 XTreeView.c/
 *        XTableWidget.c 同范式）：本函数只让与脏区相交的行落墨，行级
 *        判据是**行墨迹纵向包络**（行带 + 文本字形 ±(fontHeight+3) +
 *        勾选框/展开器盒），dirtyTop/dirtyBottom 为**内容坐标**（视口
 *        脏区 y + 滚动偏移 − 表头带），dirty 为视口坐标（横向比较）。
 *        - 与脏区相交的行：走 xtw_drawRowBody 原绘制路径（列带裁剪不变），
 *          行内文本/勾选/展开器再按各自横向盒收口；
 *        - 不相交的行（脏区上方或下方）：只按行高推进 y，不调绘制体；
 *          **不提前 return**——y 始终精确累计，后续兄弟行/父子树的判定
 *          不依赖被跳过行的行高（wrap 逐行可变行高下这是硬约束）。
 *        与改前**整幅绘制**逐像素一致：跳过判据全部取保守外扩包络
 *        （只会多画、不会漏画），相交行像素路径未改。
 */
static void xtw_drawItem(XTreeWidget* self, XTreeWidgetItem* item,
                         XPainter* painter, int depth, int* y, int maxY,
                         int topRow, int k, int flatBase,
                         const XRect* dirty, int dirtyTop, int dirtyBottom,
                         int fontHeight)
{
    int rh;
    int y0 = *y;
    int inkTop;
    int inkBottom;
    if (y0 >= maxY) return;
    /* 视口下方条目不再测高（wrap 逐行测量只在可见带内发生；行 y 累计
     * 的语义不受影响——一旦本行起点越过下限，后续行只会更靠下）。 */
    rh = xtw_itemHeightAt(self, item, depth, flatBase + k);
    /* [局部刷新 2026-11-22] 行墨迹纵向包络（与 XTreeView.c 行跳过同
     * 口径）：行带 [y0, y0+rh) ∪ 非换行文本字形 [基线−(fontHeight+3),
     * 基线+(fontHeight+3)]（基线 = y0+rh−6，下方单行/列 1+ 绘制同式；
     * 换行路径被行矩形裁剪故恒在行带内，保守外扩只会更宽）∪ 勾选框
     * 12px 盒 ∪ 展开器 by±3（+1px 笔宽余量）。 */
    inkTop = y0;
    inkBottom = y0 + rh;
    if (y0 + rh - 6 - fontHeight - 3 < inkTop)
        inkTop = y0 + rh - 6 - fontHeight - 3;
    if (y0 + rh - 6 + fontHeight + 3 > inkBottom)
        inkBottom = y0 + rh - 6 + fontHeight + 3;
    if (item->checkState != XItemCheckState_Unchecked) {
        int boxY = y0 + (rh - 12) / 2;
        if (boxY < inkTop) inkTop = boxY;
        if (boxY + 12 > inkBottom) inkBottom = boxY + 12;
    }
    if (item->childCount > 0 &&
        !XTreeView_isColumnHidden(&self->m_base, 0)) {
        int by = y0 + rh / 2;
        if (by - 4 < inkTop) inkTop = by - 4;
        if (by + 4 > inkBottom) inkBottom = by + 4;
    }
    /* 本行自身要落墨的条件：墨迹包络与 [dirtyTop, dirtyBottom) 相交。
     * 完全在脏区上方/下方的行都只推进 y（几何照常），不落墨；随后仍按
     * 原前序递归把子行交给同一判据——**不提前 return**：本控件行高逐行
     * 可变（wrap B19）且顶层行带含子树，提前返回会让调用方拿不到被跳过
     * 部分的真实高度，后续兄弟行按错误行顶判定/落墨。 */
    if (inkTop < dirtyBottom && inkBottom > dirtyTop)
        xtw_drawRowBody(self, item, painter, depth, y0, rh, topRow, k,
                        dirty);
    *y += rh;
    /* 顶层行折叠：整棵子树停止绘制（itemCollapsed 路径的可视面）。 */
    if (item->parent == NULL && !xtw_isExpanded(self, topRow)) return;
    {
        int i;
        int childK = k + 1; /* 首个子条目前序序号 = 本条目 + 1。 */
        for (i = 0; i < item->childCount; ++i) {
            if (item->children[i]) {
                /* 后继兄弟序号 = 当前子条目序号 + 其子树行数
                 * （前序遍历中每条目恰占行带内一行；flatBase 跨递归
                 * 共享，子条目测高下标 = flatBase + childK）。 */
                xtw_drawItem(self, item->children[i], painter, depth + 1,
                             y, maxY, topRow, childK, flatBase, dirty,
                             dirtyTop, dirtyBottom, fontHeight);
                childK += xtw_subtreeRows(item->children[i]);
            }
        }
    }
}

/** @brief 绘制视口顶部表头带（此前 setHeaderLabels/setHeaderItem 只
 *         存储不渲染；对标 QTreeWidget 默认 headerVisible，表头由
 *         QHeaderView 渲染于视口顶部）。列标签读 setHeaderLabels/
 *         setHeaderItem 回填的 m_headerLabels，缺省回退列号；列宽
 *         显式值（XTreeView_setColumnWidth，>0）优先、其余列均摊
 *         剩余宽度（对标 XTreeView 自动铺满口径的公开 API 近似）。 */
static void xtw_drawHeader(const XTreeWidget* tw, XPainter* painter,
                           int width)
{
    int cols;
    int fixedSum;
    int autoCount;
    int autoShare;
    int c;
    int x;
    XRect band;
    if (!tw || !painter) return;
    cols = XTreeWidget_columnCount(tw);
    if (cols <= 0 || width <= 0) return;
    fixedSum = 0;
    autoCount = 0;
    for (c = 0; c < cols; ++c) {
        int w;
        if (XTreeView_isColumnHidden(&tw->m_base, c)) continue;
        w = XTreeView_columnWidth(&tw->m_base, c);
        if (w > 0) fixedSum += w;
        else ++autoCount;
    }
    autoShare = (autoCount > 0 && width > fixedSum)
                    ? (width - fixedSum) / autoCount
                    : 0;
    XRect_init(&band, 0, 0, width, XTW_HEADER_H);
    XPainter_fillRect(painter, &band, 0xFFF0F0F0u);
    x = 0;
    for (c = 0; c < cols && x < width; ++c) {
        int w;
        const char* text;
        /* 声明在列循环层：buf 指针经 text 活到 drawText 之后
         * （块内声明出块即死，ASan stack-use-after-scope）。 */
        char buf[16];
        if (XTreeView_isColumnHidden(&tw->m_base, c)) continue;
        w = XTreeView_columnWidth(&tw->m_base, c);
        if (w <= 0) w = autoShare;
        if (w <= 0) continue; /* 零宽列（显式 0 且无均摊空间）跳过。 */
        text = NULL;
        if (c < tw->m_headerCount && tw->m_headerLabels &&
            tw->m_headerLabels[c])
            text = XString_toUtf8(tw->m_headerLabels[c]);
        if (!text || !text[0]) {
            XSnprintf(buf, sizeof(buf), "%d", c + 1);
            text = buf;
        }
        XPainter_setPen(painter, 0xFF444444u);
        {
            /* 表头标签右省略（第八轮②配套；对标 QHeaderView 样式层对
             * 段标签 elidedText——qstyleditemdelegate 同源路径）：拖窄
             * 后标签不得压过分隔线串到邻段（与列 0 行文本同款省略
             * 承载，预算 = 段宽 − 左右各 4px 边距）。 */
            const XFont* hfont = XPainter_font(painter);
            char label[512];
            const char* shown =
                XCommonStyle_elideText(label, (int)sizeof(label), text,
                                       1 /* ElideRight */, w - 8, hfont);
            XPainter_drawText(painter, x + 4, XTW_HEADER_H - 6, shown,
                              0xFF444444u);
        }
        XPainter_setPen(painter, 0xFFCCCCCCu);
        XPainter_drawLine(painter, x + w - 1, 1, x + w - 1,
                          XTW_HEADER_H - 1);
        x += w;
    }
}

static void VXTreeWidget_paintEvent(XWidget* self, XEvent* event)
{
    XTreeWidget* tw = (XTreeWidget*)self;
    XImage* image;
    XPainter painter;
    XRect r;
    XRect dirty;
    XPoint offset;
    uint32_t base;
    int y;
    int i;
    int h;
    int offY;
    int fontHeight;
    int dirtyTop;
    int dirtyBottom;
    int headerBottom;
    int focusMode = 0; /* 0=无框 1=整行框 2=单格框（[B19]）。 */
    int focusY = 0;
    int focusH = 0;
    int focusCellX = 0;
    int focusCellW = 0;
    if (!tw) return;
    h = XWidget_height(self);
    XRect_init(&r, 0, 0, XWidget_width(self), h);
    /* [局部刷新 2026-11-22] 脏区裁剪（对齐 Qt drawWidget 的 systemClip；
     * 与 XTreeView.c:2711-2727 / XTableWidget.c:5398-5407 同范式）：
     * PAINT 入口取事件矩形，非 PAINT 入口（repaint/grab；事件为 NULL 或
     * 类型不符）按整控件兜底。矩形先与控件矩形求交：PAINT 区域可能带
     * 负原点/越界残框。稳态小脏区（dataChanged → 行级 updateRect）不再
     * 整幅重绘。 */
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
    image = XWidget_paintImage(self);
    if (!image) return;
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, image)) {
        XPainter_deinit(&painter);
        return;
    }
    /* paintImage 返回的是顶层窗口后备存储，须按控件偏移平移到局部
     * 原点（对标 XTableWidget；缺平移时内容直绘到窗口 (0,0)）。 */
    offset = XWidget_paintOffset(self);
    if (offset.x != 0 || offset.y != 0)
        XPainter_translate(&painter, (float)offset.x, (float)offset.y);
    /* [局部刷新 2026-11-22] 随后所有绘制（底色/表头带/行带/文本/展开
     * 控件/焦点框）统一限制在脏区内：行级跳过负责省掉不相交行的落墨，
     * 本裁剪负责把**相交行内**落在脏区外的像素裁掉。裁剪在 XPAINTER_
     * CLIP_ON=0 的裁剪构建里退化，届时行级跳过仍成立（只少一层像素
     * 收口；框架 surfaceClip 在同一构建下同样退化）。 */
#if XPAINTER_CLIP_ON
    XPainter_setClipRect(&painter, &dirty,
                         XPainterClipOperation_ReplaceClip);
#endif /* XPAINTER_CLIP_ON */
    /* 当前绘制字体行高：行墨迹包络的文本项与表头标题下缘外扩共用同一
     * 度量（与 XTreeView.c 的 fontHeight 同口径：ascent+descent+行距 ≥
     * 任何字形的名义上下界）。 */
    fontHeight = XPainter_textHeight(XPainter_font(&painter));
    if (fontHeight < 1) fontHeight = 1;
    /* 视图族配色消费调色板：视图底色走 Base（对标 Qt item view，
     * 默认调色板下与历史硬编码白一致，零视觉漂移）。 */
    base = xtw_color(tw, XPaletteColorRole_Base);
    XPainter_fillRect(&painter, &dirty, base);
    {
        /* 滚动范围维护 + 偏移平移（此前滚动条值变化不触发重绘）。
         * 表头带计入内容高度（对标 QHeaderView 占位视口顶部，
         * headerHidden 时为 0）。[B19] 内容高按**逐可见行有效高**
         * 累计（wordWrap 自适应；wrap 关时与 rows×统一行高逐像素一致），
         * 与绘制/itemAt/visualItemRect 同一 xtw_bandHeight 行走累加。 */
        int headerOffset = xtw_headerOffset(tw);
        int contentH = 0;
        int flat = 0;
        int i2;
        for (i2 = 0; i2 < tw->m_topCount; ++i2) {
            contentH += xtw_bandHeight(tw, i2, flat);
            flat += xtw_visibleBandRows(tw, i2);
        }
        /* 对标 Qt QAbstractScrollArea 滚动条按需呈现：内容尺寸经
         * setContentSize 上报后由 xasa_updateScrollBars 统一驱动
         * AsNeeded 可见性与范围，并经 xasa_layout 无条件重排滚动条
         * 几何（视口宽口径）。绘制段不得再补滚动条几何：本函数曾在
         * setContentSize 后按控件全宽口径（m_contentWidth > r.width）
         * 重设竖条矩形，与 xasa_layout 的视口宽口径（m_contentWidth >
         * 视口宽）在竖条显形时判定相反，竖条高度每帧在 h 与 h-16 间
         * 乒乓——每次 setGeometry 变更把新旧并集记入顶层脏账本，且
         * 记账发生在扣减之后、当帧无法消费，flush 尾部「残留重投
         * PAINT」自续成 ~124FPS 的空刷循环（画面终态恒定、单核占满，
         * 2026-10-06 条目视图页实测取证）。 */
        XAbstractScrollArea_setContentSize(
            (XAbstractScrollArea*)&tw->m_base.m_base, r.width,
            headerOffset + contentH);
        /* 表头带绘制于视口顶部（不随内容滚动；headerHidden 时不占位）。
         * [局部刷新 2026-11-22] 表头带自身是一个元素：脏区整体在带下缘
         * 之下 ⇒ 整段不画（省掉带底填充 + 各列标签的省略/整形 + 列分隔
         * 线）；带内相交时由 painter 脏区裁剪收口（标签省略宽按列宽，
         * 横向不做元素级反算）。带下界取 max(带底, 标题基线 + fontHeight
         * + 3)：标题基线 = XTW_HEADER_H - 6，大字号下字形下缘可越过带底
         * 伸入首行，只按带高判会漏画该段（与 XTreeView 表头同口径）。 */
        headerBottom = XTW_HEADER_H - 6 + fontHeight + 3;
        if (headerBottom < XTW_HEADER_H) headerBottom = XTW_HEADER_H;
        if (headerOffset > 0 && dirty.y < headerBottom)
            xtw_drawHeader(tw, &painter, r.width);
        offY = xtw_scrollOffsetY(tw);
        /* [局部刷新 2026-11-22] 视口脏区 → 内容坐标（行带平移 = −offY +
         * headerOffset，见下方两次 translate；逆变换即 +offY −
         * headerOffset）。行循环与递归按此区间做行级跳过。 */
        dirtyTop = dirty.y + offY - headerOffset;
        dirtyBottom = dirty.y + dirty.height + offY - headerOffset;
        /* [B19] 焦点框几何/门禁（与裸视图 XTreeView.c 的 rowFocusWanted/
         * cellFocusWanted 同判据，qtreeview.cpp:1713-1726/1855-1876）：
         *   - allColumnsShowFocus=true：current 属于绘制列，或落在
         *     [left,right] 之外（含隐藏首/末列）⇒ 当前行整行框；
         *   - false：current 属于绘制列 ⇒ 当前单格框（列 0 扣缩进）。
         * 当前行恒为顶层行（本控件的选择/当前索引粒度），行高取该行
         * 自身有效高，y 取可见前序累加（与绘制同源）。 */
        {
            int curRow = tw->m_base.m_base.m_currentRow;
            int curCol = tw->m_base.m_base.m_currentColumn;
            int cols = XTreeWidget_columnCount(tw);
            if (XWidget_hasFocus(self) && curRow >= 0 &&
                curRow < tw->m_topCount && curCol >= 0 && curCol < cols &&
                tw->m_topItems[curRow] != NULL) {
                int left = 0;
                int right = 0;
                bool drawn;
                bool rowFocusWanted;
                bool cellFocusWanted;
                xtw_columnRange(tw, &left, &right);
                drawn = xtw_columnDrawn(tw, curCol, left, right);
                rowFocusWanted =
                    tw->m_base.m_allColumnsShowFocus &&
                    (drawn || curCol < left || curCol >= right);
                cellFocusWanted =
                    !tw->m_base.m_allColumnsShowFocus && drawn;
                focusY = xtw_topRowY(tw, curRow);
                focusH = xtw_itemHeightAt(
                    tw, tw->m_topItems[curRow], 0,
                    xtw_prefixVisibleRows(tw, curRow));
                if (focusH > 0) {
                    if (rowFocusWanted && r.width > 1) {
                        focusMode = 1;
                    } else if (cellFocusWanted) {
                        int colX = 0;
                        int colW = 0;
                        int cellInset =
                            (curCol == 0)
                                ? (int)tw->m_base.m_indentation
                                : 0;
                        xtw_columnSpan(tw, curCol, r.width, &colX, &colW);
                        focusCellX = colX + cellInset;
                        focusCellW = colW - cellInset;
                        if (focusCellX < 0) {
                            focusCellW += focusCellX;
                            focusCellX = 0;
                        }
                        if (focusCellX + focusCellW > r.width)
                            focusCellW = r.width - focusCellX;
                        if (focusCellW > 1)
                            focusMode = 2;
                    }
                }
            }
        }
        /* 内容区钉顶裁剪（对标 QTreeView 表头常驻 + viewport 内容裁
         * 剪：qtreeview.cpp:2911-2913 updateGeometries 将表头作为子
         * 部件 setGeometry 钉在视口顶缘、setViewportMargins(0,height,
         * 0,0) 预留顶带，内容只在 viewport 带内滚动。本控件单画布自
         * 绘，等价实现 = 行带绘制前对「表头之下」区域取交集裁剪——
         * 否则上滚的行带（内容坐标 < offY 的行）直接画进表头带，视
         * 觉即"表头随内容上滚被裁"（复扫新问题②；此前仅靠表头先行
         * 绘制的 z 序，行带后绘反而覆写表头）。
         * 裁剪在平移前置（屏幕坐标 [headerOffset, h)），下缘与行绘制
         * 下限 h+offY-headerOffset 的映射一致。 */
        XPainter_save(&painter);
        {
            XRect clip;
            XRect_init(&clip, 0, headerOffset, r.width,
                       h - headerOffset);
            XPainter_setClipRect(&painter, &clip,
                                 XPainterClipOperation_IntersectClip);
        }
        if (offY != 0)
            XPainter_translate(&painter, 0.0f, -(float)offY);
        if (headerOffset != 0)
            XPainter_translate(&painter, 0.0f, (float)headerOffset);
        {
            int flatBase = 0;
            y = 0;
            for (i = 0; i < tw->m_topCount; ++i) {
                if (tw->m_topItems[i]) {
                    /* 行绘制下限同步下移（跳过视口上方内容；行带下移表头
                     * 高度，内容坐标下限相应收窄）。顶层调用前序序号 k=0
                     * （子条目由递归按子树行数推进）；flatBase = 本带首行
                     * 在可见前序序列表中的下标（wordWrap 测高缓存定位）。
                     * [局部刷新 2026-11-22] 追加视口脏区（dirty）与内容
                     * 坐标上下缘（dirtyTop/dirtyBottom）及字体行高，行级
                     * 跳过在 xtw_drawItem 内按行墨迹包络完成——本控件行高
                     * 逐行可变（wordWrap B19）+ 顶层行带含子树，不能用
                     * 「(dirty.y+offY)/统一行高」的闭式反算。 */
                    xtw_drawItem(tw, tw->m_topItems[i], &painter, 0, &y,
                                 h + offY - headerOffset, i, 0, flatBase,
                                 &dirty, dirtyTop, dirtyBottom, fontHeight);
                }
                flatBase += xtw_visibleBandRows(tw, i);
            }
        }
        /* [B19] 焦点框在行绘制之后落墨（与裸视图一致：drawRow 在所有
         * 列绘制完再画 PE_FrameFocusRect）；坐标仍是内容坐标，受上方
         * 「表头之下」裁剪约束，随滚动偏移移动而不会侵入表头带。
         * [局部刷新 2026-11-22] 焦点框**保留整幅绘制路径**、只由 painter
         * 脏区裁剪收口，不做元素级反算：它的几何严格落在当前行行带内
         * （focusY/focusH 取 xtw_topRowY/xtw_itemHeightAt，与行绘制同一
         * 累加口径），而 current/focus 变化走整控件 XWidget_update（见
         * XAbstractItemView_setCurrentIndex_2 / focusIn 基类链）⇒ 脏区
         * 恒覆盖整行，不存在「框穿过脏区边界」需要分段补画的情形。 */
        if (focusMode == 1) {
            XRect fr;
            XRect_init(&fr, 0, focusY, r.width, focusH);
            xtw_drawFocusFrame(tw, &painter, fr);
        } else if (focusMode == 2) {
            XRect cr;
            XRect_init(&cr, focusCellX, focusY, focusCellW, focusH);
            xtw_drawFocusFrame(tw, &painter, cr);
        }
        XPainter_restore(&painter);
        y = 0; /* 复位供后续逻辑（如有） */
    }
    XPainter_end(&painter);
    XPainter_deinit(&painter);
}

/** @brief 键盘导航（对标 QTreeWidget::moveCursor）：根因——条目存
 *  自有链表（m_topItems/m_topCount）而基类导航以 m_model 为界
 *  （rows=cols=0 一律 ignore），方向键/翻页/Home/End 整体失效；本类
 *  按平铺顶层行先行消费：Up/Down/翻页按行步进，Home/End 落首末行；
 *  Left 于展开行收拢（对标 QTreeView 折叠分支），Right 于折叠行展开，
 *  均无折叠可做时回退列横移（多列承载下对标 XAbstractItemView）；
 *  其余按键回落基类（F2 编辑触发、可打印字符键盘搜索；基类
 *  导航分支因 m_model 为空自然 ignore，不产生越界移动）。
 * @note [B22 键盘激活 2026-11-20] Return/Enter 由本类**就地**消费，
 *  理由是**基类的 Return 分支口径不对**：基类先 edit(EditKeyPressed)
 *  拦截、成功即 return（XAbstractItemView.c:3908-3927），那是 Qt 的
 *  **macOS** 分支（qabstractitemview.cpp:2532-2538）；Qt 6.8 非 macOS
 *  口径是 Enter/Return **只发 activated、不开编辑器**
 *  （qabstractitemview.cpp:2544-2554，本机 Qt 6.8.0 探针同证）。
 *  XTreeView 的键盘回落本批已改为 XClass_Parent(XAbstractItemView,…)
 *  （XTreeView.c:2149-2158）⇒ 基类 Return 分支现可到达——正因如此
 *  本控件更要就地消费，不让它按 macOS 口径跑。 */
static void VXTreeWidget_keyPressEvent(XWidget* self, XEvent* event)
{
    XTreeWidget* tw = (XTreeWidget*)self;
    XWidget* viewport;
    int key;
    int current;
    int target = -1;
    int pageRows;
    bool handled = false;
    if (!tw || !event || XEvent_type(event) != XEVENT_TYPE_KEY_PRESS) return;
    key = XKeyEvent_key((XKeyEvent*)event);
    current = tw->m_base.m_base.m_currentRow;
    /* 翻页步幅按视口高度/逐行有效高（对标 Qt 翻页以视口计页；[B19]
     * wrap 自适应行高下不再按统一行高等分，否则一页会多翻）。 */
    viewport = XAbstractScrollArea_viewport(
        (XAbstractScrollArea*)&tw->m_base.m_base);
    pageRows = xtw_pageRowsAt(tw, current >= 0 ? current : 0,
                              XWidget_height(viewport ? viewport : self));
    if (pageRows < 1) pageRows = 1;
    switch (key) {
    case XKey_Left: {
        XTreeWidgetItem* item =
            (current >= 0 && current < tw->m_topCount)
                ? tw->m_topItems[current]
                : NULL;
        if (item && item->childCount > 0 && xtw_isExpanded(tw, current)) {
            /* 展开的当前行收拢（发射 itemCollapsed，同指示器点击）。 */
            xtw_setRowExpanded(tw, current, false, true);
            target = current; /* 当前行不变，仅确保可见。 */
            handled = true;
        } else if (item && tw->m_base.m_base.m_currentColumn > 0) {
            /* 无折叠可做回退列左移（当前行仅列变化，行号不变）。 */
            XAbstractItemView_setCurrentIndex(
                &tw->m_base.m_base, current,
                tw->m_base.m_base.m_currentColumn - 1);
            XWidget_update(self);
            target = current;
            handled = true;
        }
        break;
    }
    case XKey_Right: {
        XTreeWidgetItem* item =
            (current >= 0 && current < tw->m_topCount)
                ? tw->m_topItems[current]
                : NULL;
        if (item && item->childCount > 0 && !xtw_isExpanded(tw, current)) {
            xtw_setRowExpanded(tw, current, true, true);
            target = current;
            handled = true;
        } else if (item && tw->m_base.m_base.m_currentColumn + 1 <
                               XTreeWidget_columnCount(tw)) {
            XAbstractItemView_setCurrentIndex(
                &tw->m_base.m_base, current,
                tw->m_base.m_base.m_currentColumn + 1);
            XWidget_update(self);
            target = current;
            handled = true;
        }
        break;
    }
    case XKey_Up:
        handled = true;
        target = (current >= 0) ? current - 1 : 0;
        break;
    case XKey_Down:
        handled = true;
        target = (current >= 0) ? current + 1 : 0;
        break;
    case XKey_PageUp:
        handled = true;
        target = (current >= 0) ? current - pageRows : 0;
        break;
    case XKey_PageDown:
        handled = true;
        target = (current >= 0) ? current + pageRows : 0;
        break;
    case XKey_Home:
        handled = true;
        target = 0;
        break;
    case XKey_End:
        handled = true;
        target = tw->m_topCount - 1;
        break;
    case XKey_Return:
    case XKey_Enter:
        /* [B22 键盘激活 2026-11-20] Qt 6.8 qabstractitemview.cpp:2544-2554
         *   （非 macOS 分支）：
         *     case Qt::Key_Enter:
         *     case Qt::Key_Return:
         *       if (state() != EditingState || hasFocus()) {
         *           if (currentIndex().isValid())
         *               emit activated(currentIndex());
         *           event->ignore();
         *       }
         *   QTreeWidget 把视图的 activated 转成 itemActivated（qtreewidget.cpp:
         *   2589-2590 的 connect → qtreewidget.cpp:2327-2331
         *   `emit q->itemActivated(item(index), index.column())`）⇒ 键盘
         *   Enter/Return **必发** itemActivated，载荷=当前项 + 当前列。
         *   编辑态（编辑器已开）且视图无焦点 ⇒ 不激活（键归编辑器）。
         *
         *   **Enter 不开编辑器**：编辑触发位走 F2（qabstractitemview.cpp:
         *   2540-2542 `if (!edit(currentIndex(), EditKeyPressed, event))
         *   event->ignore();`）；本机 Qt 6.8.0 offscreen 探针实测——可编辑
         *   条目 + EditKeyPressed 触发位下按 Enter 仍只发 itemActivated、
         *   编辑器未开（view state=NoState），按 F2 才开编辑器
         *   （state=EditingState）且不发 itemActivated。
         *
         *   载荷口径：本控件 itemActivated 只带行号（Qt 为 item+column），
         *   行号取当前顶层行（XTreeWidget_currentItem，越界即 -1 ⇒ 不
         *   激活，对标 Qt 的 currentIndex().isValid() 门禁）；列号仍由
         *   基类当前列承载（XAbstractItemView_currentColumn）。 */
        if (!XAbstractItemView_isEditing(&tw->m_base.m_base) ||
            XWidget_hasFocus(self)) {
            int row = XTreeWidget_currentItem(tw);
            if (row >= 0) {
                /* 先发视图级 activated（Qt：qabstractitemview.cpp:2551
                 * `emit activated(currentIndex())`），再发控件级
                 * itemActivated（Qt：qtreewidget.cpp:2589-2590 的 connect
                 * ⇒ qtreewidget.cpp:2330）——次序与 Qt 同构。
                 * 视图级 activated 是本库既有接线点：XFileDialog 的树视图
                 * 靠它做「激活=进目录/选文件」（XFileDialog.c:4651-4658）。
                 * 该接线在**鼠标**路径上一直是活的（基类 mouseReleaseEvent
                 * 发 clicked+activated，XAbstractItemView.c:2572-2575，经
                 * 本控件 mouseReleaseEvent → XTreeView → 基类到达）；只有
                 * **键盘**路径此前到不了基类（Return 从未经基类
                 * keyPressEvent）——本分支把键盘路径也接通（同 XListWidget
                 * 的「基类 activated + 控件 itemActivated」双发口径，
                 * XListWidget.c:994-1005）。 */
                XAbstractItemView_activated_signal(
                    &tw->m_base.m_base, row, tw->m_base.m_base.m_currentColumn);
                XTreeWidget_itemActivated_signal(tw, row);
            }
        }
        /* 收尾：**消费**该键（XEvent_accept）。Qt 的 QAbstractItemView
         * 是 ignore（qabstractitemview.cpp:2552，让父容器还能处理
         * Enter），但 Qt 自己的文件对话框树显式 accept 以免键再到对话
         * 框默认按钮（qfiledialog.cpp:4148 `e->accept();`）——同一取舍。
         * 本库取消费口径：与基类同键处理一致（XAbstractItemView.c:3926
         * accept），且 XFileDialog 明确依赖「事件被消费、不再沿父链到
         * 默认按钮路径」（XFileDialog.c:4651-4654）。 */
        XEvent_accept(event);
        return;
    default:
        break;
    }
    if (handled) {
        if (tw->m_topCount > 0) {
            /* 收敛到合法顶层行带（同基类"增量后钳位"口径；Up/上翻页
             * 越过首行的负目标钳回首行）。 */
            if (target > tw->m_topCount - 1) target = tw->m_topCount - 1;
            if (target < 0) target = 0;
            /* 统一当前行路径：currentItemChanged/itemSelectionChanged
             * 发射 + SelectCurrent 选择联动；EnsureVisible 滚动跟随。 */
            xtw_setCurrentRow(tw, target);
            xtw_scrollRowVisible(tw, target);
        }
        XEvent_accept(event);
        return;
    }
    /* [B22 Tab 可达 2026-11-20] Tab/Backtab 项导航：对标 Qt 6.8——
     * QTreeWidget **不覆写** keyPressEvent（qtreewidget.cpp 全文无
     * keyPressEvent）⇒ 走 QTreeView::keyPressEvent → 其末尾**无条件**
     * 回落 QAbstractItemView::keyPressEvent（qtreeview.cpp:2096）⇒
     * Tab/Backtab 落基类的 tabKeyNavigation 分支
     * （qabstractitemview.cpp:2439-2446：MoveNext/MovePrevious 行主序
     * 逐格）。
     * 改前本键经 default → 回落 XTreeView → 再回落 XWidget ⇒ **到不了**
     * 基类分支；本分支显式接基类层（与 XTreeView 的 default 分支同款：
     * 回落前先置未接受——基类消费该键时自行 accept，未消费时保持未接受
     * ⇒ 沿父链上抛，与改前逐事件相同）。 */
    if (key == XKey_Tab || key == XKey_Backtab) {
        XEvent_ignore(event);
        XClass_Parent(XAbstractItemView, EXWidget_KeyPressEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    /* 静态取父类槽位回落（同 XDialog 对 XWidget 的 XClass_Parent
     * 口径：经对象虚表再分派会回到本重载形成自递归）。 */
    XClass_Parent(XTreeView, EXWidget_KeyPressEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/* ==================== 表头分隔线拖拽调宽手势（第八轮②） ==================== */

/** @brief 表头带内分隔线命中反查（对标 QHeaderViewPrivate::
 *         sectionHandleAt，qheaderview.cpp:3307）：列尾分隔线与
 *         xtw_drawHeader 画线同一几何（x+w-1），±3px 热区内返回该列
 *         号（拖拽改该列宽），未命中 -1。 */
static int xtw_headerHandleAt(const XTreeWidget* self, int x)
{
    int viewW;
    int cols;
    int c;
    if (!self || x < 0) return -1;
    viewW = XWidget_width((XWidget*)self);
    cols = XTreeWidget_columnCount(self);
    if (cols <= 0 || viewW <= 0) return -1;
    for (c = 0; c < cols; ++c) {
        int colX = 0;
        int colW = 0;
        int sep;
        xtw_columnSpan(self, c, viewW, &colX, &colW);
        if (colW <= 0) continue; /* 零宽列无线可拖（与绘制同口径）。 */
        sep = colX + colW - 1;
        if (x >= sep - XTW_HANDLE_HIT && x <= sep + XTW_HANDLE_HIT)
            return c;
    }
    return -1;
}

/** @brief 挂 SplitH 光标（对标 qheaderview.cpp:2640 水平头
 *         SplitHCursor；XLabel/XTextEdit 悬停光标同款挂法）。
 *  @note [P0-11 2026-11-12 核对] 平台映射已交换为 Qt 口径
 *        （posix XC_sb_h_double_arrow / win32 IDC_SIZEWE = 左右双箭头），
 *        本处挂 SplitH 与列宽拖动方向一致。 */
static void xtw_resizeCursorSet(XTreeWidget* self)
{
    XCursor cursor;
    XCursor_init(&cursor);
    XCursor_setShape(&cursor, XCursor_SplitH);
    XWidget_setCursor((XWidget*)self, &cursor);
    xtw_g_resizeCursor = true;
}

/** @brief 摘本手势挂的光标（对标 qheaderview.cpp:2644 unsetCursor）。 */
static void xtw_resizeCursorClear(void)
{
    if (!xtw_g_resizeCursor) return;
    XWidget_unsetCursor((XWidget*)xtw_g_resizeOwner);
    xtw_g_resizeCursor = false;
}

/** @brief 结束拖拽手势（清静态态 + 释放鼠标抓取；XScrollBar 拖拽
 *         同款收尾）。 */
static void xtw_resizeGestureEnd(XTreeWidget* self)
{
    xtw_resizeCursorClear();
    xtw_g_resizeOwner = NULL;
    xtw_g_resizeSection = -1;
    xtw_g_resizePressX = -1;
    xtw_g_resizeOrigW = 0;
    XWidget_releaseMouse((XWidget*)self);
}

static void VXTreeWidget_mousePressEvent(XWidget* self, XEvent* event)
{
    XTreeWidget* tw = (XTreeWidget*)self;
    XMouseEvent* me;
    XPoint pos;
    int row;
    if (!tw || !event) return;
    me = (XMouseEvent*)event;
    if (XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS) return;
    pos = XMouseEvent_position(me);
    if (XMouseEvent_button(me) != XMouseButton_LeftButton) {
        XEvent_ignore(event);
        return;
    }
    /* 左键按压交付键盘焦点（对标 Qt QApplicationPrivate::
     * giveFocusAccordingToFocusPolicy 点击聚焦：视图族 StrongFocus
     * 策略下方向键导航可达；同 XAbstractItemView 按下路径一致，
     * 窗口型视图不抢焦点——弹层焦点归组合框自身机制）。 */
    if (!self->m_isWindow) XWidget_setFocus(self);
    /* 表头带内：分隔线 ±3px 热区进入拖拽调宽手势（记列/按下点/原宽
     * 并抓取鼠标，对标 qheaderview.cpp:2523-2528 的 ResizeSection 进
     * 手势分支）；段内点击不走行命中/排序语义（与分隔线命中互斥，
     * qheaderview.cpp:2511 先查手柄再发 sectionPressed 同序）。 */
    if (pos.y < xtw_headerOffset(tw)) {
        int handle = xtw_headerHandleAt(tw, pos.x);
        if (handle >= 0) {
            int colX = 0;
            int colW = 0;
            xtw_columnSpan(tw, handle, XWidget_width(self), &colX, &colW);
            xtw_g_resizeOwner = tw;
            xtw_g_resizeSection = handle;
            xtw_g_resizePressX = pos.x;
            xtw_g_resizeOrigW = colW;
            XWidget_grabMouse(self);
            xtw_resizeCursorSet(tw);
        }
        XEvent_accept(event);
        return;
    }
    /* 命中：按展开态几何反查平铺顶层行（子树行随顶层行显隐）。 */
    row = xtw_rowAtY(tw, pos.y, NULL);
    if (row >= 0) {
        XTreeWidgetItem* item = tw->m_topItems[row];
        if (item && item->childCount > 0 && pos.x < XTW_INDIC_HIT) {
            /* 展开指示器：切换展开并发射 itemExpanded/itemCollapsed。 */
            xtw_toggleExpanded(tw, row);
        } else if (item->checkState != XItemCheckState_Unchecked &&
                   pos.x >= XTW_INDIC_HIT &&
                   pos.x < XTW_INDIC_HIT + 16) {
            /* 勾选指示器命中（缩进 12px 起 12x12 框，余量到 28px）：
               三态循环 Unchecked→Checked→Unchecked（部分选中态仅在
               编程置位时出现，点击不产生）。 */
            XTreeWidgetItem_setCheckState(
                item, item->checkState == XItemCheckState_Checked
                          ? XItemCheckState_Unchecked
                          : XItemCheckState_Checked);
            xtw_setCurrentRow(tw, row);
        } else {
            /* itemPressed/itemClicked 真实发射点（先按压后点击，
             * 同 XTableWidget 约定；选中经 xtw_setCurrentRow 联动）。
             * 载荷携带真实命中条目（对标 Qt QTreeWidget::itemClicked
             * 传真实 item；XTableWidget itemClicked 同为 item 指针
             * 载荷）——此前仅发顶层行号，点子条目（网卡）状态行报
             * 父级（设备）。
             * 子条目命中态（第二轮 #14）：命中子条目 → 记 (顶层行,
             * 行带内前序序号)，xtw_drawItem 子条目分支对该行呈现
             * Highlight（点击子行→该子行亮，Qt 点击索引即当前索
             * 引语义）；命中顶层本体 → 显式清除，顶层行呈现交还
             * 选择模型（保持第一轮已绿的顶级行高亮）。首参 row 恒
             * 为顶层行号：apitest 树点击 row==0 注入断言不受影响。 */
            XTreeWidgetItem* hit;
            int hitK = -1;
            hit = xtw_hitItemAt(tw, row, pos.y, &hitK);
            xtw_setCurrentRow(tw, row);
            if (hit && hit != tw->m_topItems[row] && hitK > 0)
                xtw_setCurChild(tw, row, hitK);
            else
                xtw_setCurChild(tw, row, -1);
            xtw_emitRowItem(tw,
                            (size_t)XTreeWidget_itemPressed_signal,
                            row, hit);
            xtw_emitRowItem(tw,
                            (size_t)XTreeWidget_itemClicked_signal,
                            row, hit);
        }
    }
    XEvent_accept(event);
}

/** @brief 移动：拖拽手势中按 delta=pos-firstPos 实时改列宽（对标
 *         qheaderview.cpp:2566-2577 ResizeSection 分支——qBound 钳位
 *         后 resizeSection；本库列宽走 XTreeView_setColumnWidth，其内
 *         部 XWidget_update 驱动表头/行带即时重列重绘）；无手势时表
 *         头带内作分隔线光标提示（命中→SplitH、离开→unset，
 *         qheaderview.cpp:2636-2644 NoState 分支同款）；行带内维持既
 *         有 itemEntered 进入新行发射。 */
static void VXTreeWidget_mouseMoveEvent(XWidget* self, XEvent* event)
{
    XTreeWidget* tw = (XTreeWidget*)self;
    XMouseEvent* me;
    XPoint pos;
    int row;
    if (!tw) return;
    pos.x = 0;
    pos.y = 0;
    if (event && XEvent_type(event) == XEVENT_TYPE_MOUSE_MOVE) {
        me = (XMouseEvent*)event;
        pos = XMouseEvent_position(me);
        /* 拖拽中：实时调宽并吞事件（不做悬停发射）。 */
        if (xtw_g_resizeOwner == tw && xtw_g_resizeSection >= 0) {
            int newW = xtw_g_resizeOrigW + (pos.x - xtw_g_resizePressX);
            if (newW < XTW_MIN_COL_W) newW = XTW_MIN_COL_W; /* 最小列宽钳位。 */
            XTreeView_setColumnWidth(&tw->m_base, xtw_g_resizeSection, newW);
            XEvent_accept(event);
            return;
        }
        /* 表头带内：分隔线光标提示（与 qheaderview NoState 分支一致，
         * 经 WA_SetCursor 差分避免重复挂/摘）。 */
        if (pos.y < xtw_headerOffset(tw)) {
            if (xtw_headerHandleAt(tw, pos.x) >= 0) {
                if (!XWidget_testAttribute(self,
                                           XWidgetAttribute_SetCursor))
                    xtw_resizeCursorSet(tw);
            } else if (xtw_g_resizeCursor) {
                xtw_resizeCursorClear();
            }
            return; /* 表头带内不做行悬停发射。 */
        }
        if (xtw_g_resizeCursor) xtw_resizeCursorClear();
    }
    /* 基类移动路径：发射 XAbstractItemView entered 抽象信号。 */
    XClass_Parent(XTreeView, EXWidget_MouseMoveEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
    if (!event || XEvent_type(event) != XEVENT_TYPE_MOUSE_MOVE) return;
    row = xtw_rowAtY(tw, pos.y, NULL);
    if (row < 0 || row >= tw->m_topCount) return;
    /* itemEntered 真实发射点：进入新行才发射（同 XListWidget
     * itemEntered 口径；-2=尚未进入任何行，行 0 首次进入须发射）。 */
    if (row != tw->m_enteredRow) {
        tw->m_enteredRow = row;
        XTreeWidget_itemEntered_signal(tw, row);
    }
}

/** @brief 释放：拖拽手势落定（清态 + 释放抓取 + 光标恢复；对标
 *         qheaderview.cpp:2726-2731 state 复位且不发 sectionClicked
 *         ——分隔线拖拽与段点击排序语义互斥）；其余释放回落基类链
 *         （XAbstractItemView 选择释放语义保持零回退）。 */
static void VXTreeWidget_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    XTreeWidget* tw = (XTreeWidget*)self;
    if (!tw) return;
    if (xtw_g_resizeOwner == tw && xtw_g_resizeSection >= 0) {
        xtw_resizeGestureEnd(tw);
        XWidget_update(self);
        XEvent_accept(event);
        return;
    }
    /* 静态取父类槽位回落（同本文件 keyPressEvent 的 XClass_Parent
     * 口径：经对象虚表再分派会回到本重载形成自递归）。 */
    XClass_Parent(XTreeView, EXWidget_MouseReleaseEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

static void VXTreeWidget_mouseDoubleClickEvent(XWidget* self, XEvent* event)
{
    XTreeWidget* tw = (XTreeWidget*)self;
    XMouseEvent* me;
    XPoint pos;
    int row;
    if (!tw || !event) return;
    me = (XMouseEvent*)event;
    if (XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK) return;
    pos = XMouseEvent_position(me);
    if (XMouseEvent_button(me) != XMouseButton_LeftButton) {
        XEvent_ignore(event);
        return;
    }
    row = xtw_rowAtY(tw, pos.y, NULL);
    if (row >= 0) {
        XTreeWidgetItem* item = tw->m_topItems[row];
        /* 子项数据先取：itemDoubleClicked 的槽（如文件对话框换目录）
         * 可能清空/重建整棵树，旧条目指针随即失效——发射后不得再解
         * 引用 item，否则释放后读 childCount 直接崩溃（真机"返回上级
         * 即崩"根因）。 */
        int itemChildCount = item ? (int)item->childCount : -1;
        bool expandZone = (itemChildCount > 0) && (pos.x < XTW_INDIC_HIT);
        (void)itemChildCount;
        /* itemDoubleClicked 真实发射点。 */
        XTreeWidget_itemDoubleClicked_signal(tw, row);
        /* 对标 expandsOnDoubleClick：双击指示器之外区域切换展开
         * （指示器区域已由按下事件切换，避免二次翻转）。 */
        if (tw->m_base.m_expandsOnDoubleClick && !expandZone &&
            row < (int)tw->m_topCount)
            xtw_toggleExpanded(tw, row);
        /* itemActivated 真实发射点（对标平台双击激活语义）。 */
        XTreeWidget_itemActivated_signal(tw, row);
    }
    XEvent_accept(event);
}

/** @brief 滚轮 → 滚动条步进（复扫新问题①根修）。
 *  @note  对标 QAbstractScrollArea::wheelEvent（qabstractscrollarea.cpp:
 *         1170 主导轴选条：|x|>|y| 走水平条、否则垂直条）与
 *         QScrollBar::wheelEvent（qscrollbar.cpp:475 经
 *         scrollByDelta 消费 angleDelta：offset=delta/120，
 *         setValue(value-steps)，正角度=滚向内容开头）。步距取行粒
 *         度：Qt 条目视图滚动条为 ScrollPerItem 行单位、singleStep=1
 *         行（qtreeview.cpp:3846 setSingleStep(1)、qabstractitemview.cpp:
 *         1306），库内 XScrollBar 为像素单位、singleStep 缺省 1px
 *         （XAbstractSlider.c:397）——基类 VX_asa_wheelEvent 的
 *         stepBy(steps*3) 在像素条上每格仅滚 3px（不足 1/8 行），
 *         肉眼即"滚轮无响应、滚动条只能拖"。本类覆写按 120 角度=3
 *         倍单步的库口径（XAbstractScrollArea.c:23-25）×行高直接
 *         setValue（内部钳位到 [minimum,maximum]，XAbstractSlider.c:
 *         599-602；valueChanged → scrollContentsBy → 重绘）。
 *         水平条按 Qt 横向 delta 取反口径（qabstractslider.cpp
 *         scrollByDelta: orientation==Horizontal 时 delta=-delta）。 */
static void VXTreeWidget_wheelEvent(XWidget* self, XEvent* event)
{
    XTreeWidget* tw = (XTreeWidget*)self;
    XAbstractScrollArea* area;
    XScrollBar* bar;
    XPoint delta;
    int steps;
    int value;
    if (!tw || !event || XEvent_type(event) != XEVENT_TYPE_WHEEL) return;
#if XWINDOWEVENT_ON
    delta = XWheelEvent_angleDelta((XWheelEvent*)event);
#else
    delta.x = 0;
    delta.y = 0;
#endif
    {
        /* 主导轴分派（同基类口径：dy 优先，dy==0 回落 dx）。 */
        int ay = delta.y >= 0 ? delta.y : -delta.y;
        int ax = delta.x >= 0 ? delta.x : -delta.x;
        area = (XAbstractScrollArea*)&tw->m_base.m_base;
        if (ax > ay) {
            steps = -(delta.x / 120); /* 横向取反（Qt scrollByDelta）。 */
            bar = XAbstractScrollArea_horizontalScrollBar(area);
        } else {
            steps = delta.y / 120;
            bar = XAbstractScrollArea_verticalScrollBar(area);
        }
    }
    if (steps == 0) {
        XEvent_accept(event); /* 不足一格：消费不滚动（同基类口径）。 */
        return;
    }
    if (!bar) {
        XEvent_accept(event);
        return;
    }
    {
        /* [B19] 步距 = 当前行起 3 个**可见行**的实际高度和（wrap 后行高
         * 不等；旧口径 3×统一行高会滚过/少滚）。无当前行时从首行起算。 */
        int startRow = tw->m_base.m_base.m_currentRow;
        int stepH = xtw_rowsHeightFrom(tw, startRow >= 0 ? startRow : 0, 3);
        value = XScrollBar_value(bar) - steps * stepH;
    }
    XScrollBar_setValue(bar, value);
    XEvent_accept(event);
}

static void VXTreeWidget_scrollContentsBy(XAbstractScrollArea* area, int dx,
                                          int dy)
{
    (void)dx;
    (void)dy;
    if (area) XWidget_update((XWidget*)area);
}

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#endif /* XGUI_ON */
