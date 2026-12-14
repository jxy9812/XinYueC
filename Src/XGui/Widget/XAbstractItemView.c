#if XGUI_ON

#include "XAbstractItemView.h"

#include "XAlgorithm.h"
#include "XStringUtils.h"
#include "XDateTime.h"
#include "XMemory.h"
#include "XClass.h"
#include "XVarList.h"
#include "XVector.h"
#include "XEvent.h"
#include "XEventType.h"
#include "XItemDelegate.h"
#include "XCommonStyle.h" /* [省略消费 2026-11-03] XCommonStyle_elideText。 */
#include "XWidget_Protected.h" /* XWidget_keyPressEvent_base（Tab 合成事件派发）。 */
#include "XPainter.h"     /* XAbstractItemView_drawDropIndicator（B20 指示器绘制）。 */
#include "XByteArray.h"   /* §B4：XDropEvent 载荷字节缓冲（拖放 MIME 重建）。 */
#include "XCoreApplication.h"
#include "XVariant.h" /* 输入法查询槽的 XVariant 载荷（P3-15）。 */
#include "XGuiApplication.h" /* 选择命令的修饰键回落（Qt selectionCommand(
                              * index, nullptr) → QGuiApplication::
                              * keyboardModifiers，qabstractitemview.cpp:
                              * 4233-4234）。 */
#if XWINDOWEVENT_ON && XAPPLICATION_ON && XGUIAPPLICATION_ON
#include "XApplication.h" /* §B6：XApplication_startDragDistance（拖出阈值，
                           * 对标 QApplication::startDragDistance）。与
                           * XWidget.c:3485-3494 同款条件包含——裁剪档不引入
                           * 该符号，避免 implicit declaration 与链接期未定义。 */
#endif

#if XWIDGET_ON && XTABLEWIDGET_ON

static void VXAbstractItemView_deinit(XAbstractItemView* self);
/* 〔2026-11-21〕三个新开放虚槽的基类缺省实现（定义在文件后段，
   vtable 注册处在本行之后 ⇒ 必须先声明）。 */
static void VXAbstractItemView_reset(XAbstractItemView* self);
static int VXAbstractItemView_sizeHintForRow(const XAbstractItemView* self,
                                             int row);
static int VXAbstractItemView_sizeHintForColumn(const XAbstractItemView* self,
                                                int column);
static bool VXAbstractItemView_visualRect(const XAbstractItemView* self,
                                          int row, int col, XRect* out);
static bool VXAbstractItemView_shouldEdit(const XAbstractItemView* self,
                                          int row, int col);
static void VXAbstractItemView_focusInEvent(XWidget* self, XEvent* event);
static void VXAbstractItemView_mousePressEvent(XWidget* self, XEvent* event);
static void VXAbstractItemView_mouseReleaseEvent(XWidget* self,
                                                 XEvent* event);
static void VXAbstractItemView_mouseDoubleClickEvent(XWidget* self,
                                                     XEvent* event);
static void VXAbstractItemView_mouseMoveEvent(XWidget* self, XEvent* event);
/* [2026-12-11 VIEW] Enter 视口置 viewportEnteredNeeded（对标 Qt
 * qabstractitemview.cpp:1747）；声明在 vtable 注册之前。 */
static void VXAbstractItemView_enterEvent(XWidget* self, XEvent* event);
static void VXAbstractItemView_timerEvent(XObject* object, XTimerEvent* event);
static void VXAbstractItemView_keyPressEvent(XWidget* self, XEvent* event);
static void VXAbstractItemView_leaveEvent(XWidget* self, XEvent* event);
static bool VXAbstractItemView_focusNextPrevChild(XWidget* self, bool next);
#if XWINDOWEVENT_ON
static void VXAbstractItemView_dragEnterEvent(XWidget* self, XEvent* event);
static void VXAbstractItemView_dragMoveEvent(XWidget* self, XEvent* event);
static void VXAbstractItemView_dragLeaveEvent(XWidget* self, XEvent* event);
static void VXAbstractItemView_dropEvent(XWidget* self, XEvent* event);
/** 〔2026-11-25 G1b 提槽〕startDrag 虚槽基类缺省（原文件内 static
 *  `xaiv_startDrag` 的函数体；定义在文件后段，注册处在 init 前 ⇒ 先声明）。 */
static void VXAbstractItemView_startDrag(XAbstractItemView* view,
                                         int supportedActions);
static bool xaiv_hasDraggableSelection(const XAbstractItemView* view);
static int xaiv_startDragDistance(void);
#endif /* XWINDOWEVENT_ON */
static bool VXAbstractItemView_indexAt(const XAbstractItemView* self,
                                       int x, int y,
                                       int* outRow, int* outCol);
static void VXAbstractItemView_setModel(XAbstractItemView* self,
                                        XAbstractItemModel* model);
/* 〔2026-11-21〕五个新开放虚槽（doItemsLayout / keyboardSearch / scrollTo /
   setRootIndex / setSelectionModel）的基类缺省实现：定义在文件后段，
   vtable 注册处在本行之前 ⇒ 必须先声明。 */
static void VXAbstractItemView_doItemsLayout(XAbstractItemView* self);
static bool VXAbstractItemView_keyboardSearch(XAbstractItemView* self,
                                              const char* text);
static void VXAbstractItemView_scrollTo(XAbstractItemView* self, int row,
                                       int column);
static void VXAbstractItemView_setRootIndex(XAbstractItemView* self, int row,
                                           int col);
static void VXAbstractItemView_setSelectionModel(XAbstractItemView* self,
                                                 XItemSelectionModel* sel);
/* [2026-11-24 M1] 选择命令虚槽缺省注册目标（复用既有 helper）。 */
static int xaiv_selectionCommand(const XAbstractItemView* view, int row,
                                 int col);
/* 〔2026-11-25 A1 提槽〕五个新虚槽（commitData / closeEditor /
   updateEditorGeometries / initViewItemOption / verticalScrollbarValueChanged）
   的基类缺省实现：定义在文件后段（各原公开入口处），vtable 注册处在本行
   之前 ⇒ 必须先声明。 */
static void VXAbstractItemView_commitData(XAbstractItemView* self,
                                          XWidget* editor);
static void VXAbstractItemView_closeEditor(XAbstractItemView* self,
                                           XWidget* editor, int hint);
static void VXAbstractItemView_updateEditorGeometries(XAbstractItemView* self);
#if XSTYLE_ON
static void VXAbstractItemView_initViewItemOption(
    const XAbstractItemView* self, XStyleOptionViewItem* option);
#endif /* XSTYLE_ON */
static void VXAbstractItemView_verticalScrollbarValueChanged(
    XAbstractItemView* self, int value);
/* 〔2026-11-25 B1 提槽〕三个关联钩子虚槽（currentChanged / selectionChanged /
   editorDestroyed）的基类缺省实现 + 三路信号解码槽 + 两条接线助手：
   定义在文件后段（选择/编辑器段），vtable 注册处在本行之前 ⇒ 必须先声明。 */
static void VXAbstractItemView_currentChanged(XAbstractItemView* self,
                                              int curRow, int curCol,
                                              int prevRow, int prevCol);
static void VXAbstractItemView_selectionChanged(XAbstractItemView* self);
static void VXAbstractItemView_editorDestroyed(XAbstractItemView* self,
                                               void* editor);
static void xaiv_selModelCurrentChangedSlot(XObject* receiver, XVarList* args);
static void xaiv_selModelSelectionChangedSlot(XObject* receiver,
                                             XVarList* args);
/** 〔2026-12-03 Qt 6.8 setModel 对齐〕视图自建选择模型的 destroyed →
 *  清视图借用指针；以及模型 destroyed → 自建选择模型 deleteLater
 *  （qabstractitemview.cpp:766-767）。 */
static void xaiv_selModelDestroyedSlot(XObject* receiver, XVarList* args);
static void xaiv_selModelModelDestroyedSlot(XObject* receiver, XVarList* args);
static void xaiv_editorDestroyedSlot(XObject* receiver, XVarList* args);
static void xaiv_wireSelectionModel(XAbstractItemView* self);
static void xaiv_wireEditorDestroyed(XAbstractItemView* self,
                                     XWidget* editor);
/* 〔2026-11-25 B2 提槽〕updateEditorData / updateGeometries 两槽的基类缺省
   （后段定义，vtable 注册处在前 ⇒ 先声明）；区间编辑器数据刷新助手
   （dataChanged 区间路径与 updateEditorData 全量路径共用）。 */
static void VXAbstractItemView_updateEditorData(XAbstractItemView* self);
static void VXAbstractItemView_updateGeometries(XAbstractItemView* self);
static void xaiv_updateEditorDataRange(XAbstractItemView* self, int tlRow,
                                       int tlCol, int brRow, int brCol,
                                       bool includeTransient);
/* 〔2026-11-25 B3 提槽〕两个滚动条动作虚槽的基类缺省 + 信号解码槽
   （后段定义，vtable 注册处在前 ⇒ 先声明）。 */
static void VXAbstractItemView_verticalScrollbarAction(XAbstractItemView* self,
                                                       int action);
static void VXAbstractItemView_horizontalScrollbarAction(
    XAbstractItemView* self, int action);
static void xaiv_vScrollActionSlot(XObject* receiver, XVarList* args);
static void xaiv_hScrollActionSlot(XObject* receiver, XVarList* args);
/* 〔2026-11-25 C1/C2 提槽〕六个几何族虚槽的基类缺省（后段定义，
   vtable 注册处在前 ⇒ 先声明）：horizontalOffset / verticalOffset /
   isIndexHidden / selectedIndexes / setSelection / visualRegionForSelection。 */
static int VXAbstractItemView_horizontalOffset(const XAbstractItemView* self);
static int VXAbstractItemView_verticalOffset(const XAbstractItemView* self);
static bool VXAbstractItemView_isIndexHidden(const XAbstractItemView* self,
                                             int row, int col);
static int VXAbstractItemView_selectedIndexes(const XAbstractItemView* self,
                                              int* outRows, int* outCols,
                                              int maxCount);
static void VXAbstractItemView_setSelection(XAbstractItemView* self, int x,
                                            int y, int w, int h, int command);
static bool VXAbstractItemView_visualRegionForSelection(
    const XAbstractItemView* self, XRect* out);
/* 〔2026-11-25 G1a/G1c 提槽〕四个新虚槽的基类缺省（后段定义，
   vtable 注册处在前 ⇒ 先声明）：itemDelegateForIndex / selectAll /
   horizontalScrollbarValueChanged / edit；外加水平滚动条 valueChanged
   解码槽（接线在 init）。三参编辑的公开分派入口
   `XAbstractItemView_edit_base` 已在头文件声明。 */
static void* VXAbstractItemView_itemDelegateForIndex(
    const XAbstractItemView* self, int row, int col);
static void VXAbstractItemView_selectAll(XAbstractItemView* self);
static void VXAbstractItemView_horizontalScrollbarValueChanged(
    XAbstractItemView* self, int value);
static void xaiv_hScrollValueChangedSlot(XObject* receiver, XVarList* args);
static bool VXAbstractItemView_edit(XAbstractItemView* self, int row,
                                    int column, int trigger, XEvent* event);

static void xaiv_dataChangedSlot(XObject* receiver, XVarList* args);
/* 〔2026-12-08 B8②③ 提槽〕dataChanged / rowsAboutToBeRemoved 两虚槽的
   基类缺省 + 信号解码薄壳（后段定义，vtable 注册处在前 ⇒ 先声明；
   台账 §六「仍缺视图 3 条」的 dataChanged/rowsAboutToBeRemoved 两件）。 */
static void VXAbstractItemView_dataChanged(XAbstractItemView* self, int topRow,
                                           int topCol, int bottomRow,
                                           int bottomCol, int roles);
static void VXAbstractItemView_rowsAboutToBeRemoved(XAbstractItemView* self,
                                                    int first, int last);
static void xaiv_rowsAboutToBeRemovedSlot(XObject* receiver, XVarList* args);
static void xaiv_modelRefreshSlot(XObject* receiver, XVarList* args);
/* 〔2026-12-11 VIEW modelReset〕模型整体复位槽：视图 reset（当前项/
 * 选区/根/编辑器全复位），对标 Qt qabstractitemview.cpp:752-753
 * modelReset → QAbstractItemView::reset（旧「只夹当前行」的
 * xaiv_modelRefreshSlot 已不承接 modelReset）。 */
static void xaiv_modelResetSlot(XObject* receiver, XVarList* args);
/* 〔2026-12-11 VIEW delegate〕委托 sizeHintChanged 消费槽：请求重排
 * （对标 Qt delegateSizeHintChanged → queued doItemsLayout，
 * qabstractitemview.cpp:210-218）。 */
static void xaiv_delegateSizeHintSlot(XObject* receiver, XVarList* args);
/* 委托引用计数摘链（对标 Qt QAbstractItemViewPrivate::delegateRefCount +
 * disconnectDelegate）。 */
static int xaiv_delegateRefCount(const XAbstractItemView* self,
                                 const void* delegate);
static void xaiv_unwireDelegate(XAbstractItemView* self,
                                XItemDelegate* delegate);
/* [2026-11-24 V2] 垂直滚动条 valueChanged 钩子（滚到底取增量数据）。 */
static void xaiv_vScrollValueChangedSlot(XObject* receiver, XVarList* args);
/* [2026-11-24 V5] 持久编辑器控件槽定位（提交/关闭/几何收口共用）。 */
static XWidget* const* xaiv_persistentEditorSlot(const XAbstractItemView* self,
                                                 int row, int col);
static XWidget** xaiv_persistentEditorSlotForWrite(XAbstractItemView* self,
                                                   int row, int col);
static bool xaiv_persistentCellOfEditor(const XAbstractItemView* self,
                                        const XWidget* editor,
                                        int* outRow, int* outCol);
/* [2026-11-26 indexWidget] 静态条目控件标记槽定位（与编辑器表同维度；区分
 * setIndexWidget 的条目控件与 openPersistentEditor 的真编辑器）。 */
static bool* xaiv_persistentStaticSlotForWrite(XAbstractItemView* self,
                                               int row, int col);

/** @brief 仅移动当前索引（不触碰选择集合；对标 Ctrl+方向键的移动）。
 *  @details 实现下沉到公开入口 XAbstractItemView_setCurrentIndex_2
 *  （command=NoUpdate）：视图级 m_currentRow 与选择模型当前索引一起
 *  更新，两者不得分叉（键盘激活读视图级当前行）。 */
static void xaiv_setCurrentPreservingSelection(XAbstractItemView* view,
                                               int row, int col)
{
    XAbstractItemView_setCurrentIndex_2(
        view, row, col, XItemSelectionModelSelectionFlag_NoUpdate);
}

/** @brief 选择行为标志（对标 Qt
 *        QAbstractItemViewPrivate::selectionBehaviorFlags，
 *        qabstractitemview_p.h:128-134）：SelectRows→Rows、
 *        SelectColumns→Columns、SelectItems→NoUpdate）。 */
static int xaiv_behaviorFlags(const XAbstractItemView* view)
{
    if (!view) return XItemSelectionModelSelectionFlag_NoUpdate;
    switch (view->m_selectionBehavior) {
    case XAbstractItemViewSelectionBehavior_SelectRows:
        return XItemSelectionModelSelectionFlag_Rows;
    case XAbstractItemViewSelectionBehavior_SelectColumns:
        return XItemSelectionModelSelectionFlag_Columns;
    default:
        return XItemSelectionModelSelectionFlag_NoUpdate;
    }
}

/** @brief 当前键盘修饰键（对标 QGuiApplication::keyboardModifiers 的回落）。
 *  @details Qt 的 `selectionCommand(index, nullptr)` 在事件为空时取
 *           `QGuiApplication::keyboardModifiers()`（qabstractitemview.cpp:
 *           4233-4234），该全局量由应用对象在鼠标/键盘事件派发时更新
 *           （见 XGuiApplication.c 的 VXGuiApplication_notify）。关闭
 *           XGUIAPPLICATION_ON 的裁剪档没有该对象 ⇒ 恒无修饰键（与
 *           无事件上下文的旧行为一致）。 */
static XKeyboardModifiers xaiv_keyboardModifiers(void)
{
#if XGUIAPPLICATION_ON
    return XGuiApplication_keyboardModifiers();
#else
    return XKeyboardModifier_NoModifier;
#endif
}

/** @brief 选择命令分派（对标 Qt QAbstractItemView::selectionCommand(
 *        index, nullptr)，qabstractitemview.cpp:4140-4181）：
 *        - NoSelection → NoUpdate（绝不修改选择模型）；
 *        - SingleSelection → ClearAndSelect|behaviorFlags；
 *        - MultiSelection → multiSelectionCommand(index, nullptr) 尾段
 *          的 Toggle|behaviorFlags（qabstractitemview.cpp:4227）；
 *        - ExtendedSelection → extendedSelectionCommand(index, nullptr)
 *          尾段（qabstractitemview.cpp:4326-4334）：Shift →
 *          SelectCurrent|flags、Ctrl → Toggle|flags、否则
 *          ClearAndSelect|flags；
 *        - ContiguousSelection → contiguousSelectionCommand(index, nullptr)
 *          （qabstractitemview.cpp:4335-4355）：在
 *          extendedSelectionCommand 的结果上掩掉
 *          Clear/Select/Deselect/Toggle/Current，仅
 *          Clear/ClearAndSelect/SelectCurrent 原样返回，其余（含 Ctrl 的
 *          Toggle）一律转 SelectCurrent|flags ⇒ **Ctrl 在连续选择模式下
 *          是区间扩展、不是翻转**。
 *        索引无效（行/列 <0）时返回 NoUpdate：仅清当前项、不动选择
 *        集合（XListWidget/XTreeWidget 的 clear 路径依赖此口径——其
 *        在本调用之后显式清选择并按返回值发射 itemSelectionChanged）。 */
static int xaiv_selectionCommand(const XAbstractItemView* view, int row,
                                 int col)
{
    int flags;
    if (!view) return XItemSelectionModelSelectionFlag_NoUpdate;
    if (row < 0 || col < 0) return XItemSelectionModelSelectionFlag_NoUpdate;
    flags = xaiv_behaviorFlags(view);
    switch (view->m_selectionMode) {
    case XAbstractItemViewSelectionMode_NoSelection:
        return XItemSelectionModelSelectionFlag_NoUpdate;
    case XAbstractItemViewSelectionMode_MultiSelection:
        return XItemSelectionModelSelectionFlag_Toggle | flags;
    case XAbstractItemViewSelectionMode_ExtendedSelection: {
        XKeyboardModifiers mods = xaiv_keyboardModifiers();
        if (mods & XKeyboardModifier_ShiftModifier)
            return XItemSelectionModelSelectionFlag_SelectCurrent | flags;
        if (mods & XKeyboardModifier_ControlModifier)
            return XItemSelectionModelSelectionFlag_Toggle | flags;
        return XItemSelectionModelSelectionFlag_ClearAndSelect | flags;
    }
    case XAbstractItemViewSelectionMode_ContiguousSelection: {
        XKeyboardModifiers mods = xaiv_keyboardModifiers();
        if (mods & XKeyboardModifier_ShiftModifier)
            return XItemSelectionModelSelectionFlag_SelectCurrent | flags;
        if (mods & XKeyboardModifier_ControlModifier)
            return XItemSelectionModelSelectionFlag_SelectCurrent | flags;
        return XItemSelectionModelSelectionFlag_ClearAndSelect | flags;
    }
    case XAbstractItemViewSelectionMode_SingleSelection:
    default:
        return XItemSelectionModelSelectionFlag_ClearAndSelect | flags;
    }
}

/** @brief 按选择命令施加于一个"单元"（行为标志由本视图的
 *        selectionBehavior 决定，整行/整列展开在选择模型内完成，
 *        对标 Qt 的 select(index, command|Rows|Columns)）。 */
static void xaiv_selectCell(XAbstractItemView* view, int row, int col,
                             int command)
{
    XItemSelectionModel* sm = view ? view->m_selectionModel : NULL;
    if (!sm || row < 0 || col < 0) return;
    XItemSelectionModel_select(sm, row, col, command |
                                          xaiv_behaviorFlags(view));
}

/** @brief 清空选择并选中矩形区域（锚点→当前，行列归一）。 */
static void xaiv_selectRect(XAbstractItemView* view, int r1, int c1,
                            int r2, int c2)
{
    XItemSelectionModel* sm = view ? view->m_selectionModel : NULL;
    XAbstractItemModel* model = view ? view->m_model : NULL;
    int r;
    int c;
    if (!sm || !view) return;
    /* 对标 Qt 橡皮筋选择：覆盖旧选区但**保留当前索引**
     * （clearSelection 语义，qitemselectionmodel.cpp:1369-1376）。 */
    XItemSelectionModel_clearSelection(sm);
    if (r1 > r2) { int t = r1; r1 = r2; r2 = t; }
    if (c1 > c2) { int t = c1; c1 = c2; c2 = t; }
    for (r = r1; r <= r2; ++r) {
        for (c = c1; c <= c2; ++c) {
            /* 〔view-root〕橡皮筋矩形选区按根下有效维度过滤（Qt 选择
             * 集合 d->selection 只收 root 子索引）。 */
            if (model && (r >= XAbstractItemView_rootRowCount(view) ||
                          c >= XAbstractItemView_rootColumnCount(view)))
                continue;
            xaiv_selectCell(view, r, c,
                            XItemSelectionModelSelectionFlag_Select);
        }
    }
}

static void VXAbstractItemView_mousePressEvent(XWidget* self, XEvent* event);
static void VXAbstractItemView_mouseReleaseEvent(XWidget* self,
                                                 XEvent* event);
static void VXAbstractItemView_mouseDoubleClickEvent(XWidget* self,
                                                     XEvent* event);
static void VXAbstractItemView_mouseMoveEvent(XWidget* self, XEvent* event);
static void VXAbstractItemView_keyPressEvent(XWidget* self, XEvent* event);
static bool VXAbstractItemView_indexAt(const XAbstractItemView* self,
                                       int x, int y,
                                       int* outRow, int* outCol);

/* ==================== 选择应用（键盘导航/修饰键点击共用） ==================== */

/* ==================== 悬停差分旁表（entered/viewportEntered 判重） ==================== */

/* 头文件无悬停字段的替代承载：视图 → 上次悬停索引 的旁表
 * （对照 XListWidget m_enteredRow 差分范式，行列成对并含失效态）。
 * 条目仅随首次悬停插入、随视图析构移除（VXAbstractItemView_deinit
 * 为全路径唯一析构入口）与 LeaveEvent 复位，无泄漏与悬垂键；
 * 存储复用库内 XVector（元素为键值结构，非自写链表/裸数组）。 */
typedef struct XAivHoverEntry
{
    const XAbstractItemView* m_view; /**< 键（视图借用指针）。 */
    int m_row;                       /**< 上次悬停行；-1=悬停失效（空白/未知）。 */
    int m_col;                       /**< 上次悬停列；-1=同上。 */
} XAivHoverEntry;

/**
 * @brief 单格 role 叠加条目。
 * @note  Qt 以 model data(index, role) 承载各 role；本库模型通路
 *        （XAbstractItemModel data/setData）无 role 参数仅承载文本，
 *        非文本 role 由视图基类按 (row,col) 叠加存储（基类扩展，
 *        XItemDataRole 语义不变）。文本 role（Display/Edit）不经此表，
 *        直连模型文本通路。条目为 POD（借用指针承载），随 role 表
 *        XVector 的 resize 补零/搬移。
 */
typedef struct XAivRoleEntry
{
    int m_checkState;          /**< CheckStateRole（XItemCheckState；-1=未设置）。 */
    int m_alignment;           /**< TextAlignmentRole（XAlignment 位组合；0=未设置）。 */
    const XFont* m_font;       /**< FontRole（借用指针；NULL=未设置）。 */
    const void* m_decoration;  /**< DecorationRole（借用指针；NULL=未设置）。 */
} XAivRoleEntry;

static XVector xaiv_hoverEntries;

/** @brief 取悬停旁表（文件级静态存储，首次使用时初始化一次）。 */
static XVector* xaiv_hoverTable(void)
{
    if (XClassIsVtableNull(&xaiv_hoverEntries))
        XVector_init(&xaiv_hoverEntries, sizeof(XAivHoverEntry), false);
    return &xaiv_hoverEntries;
}

/** @brief 读视图的上次悬停索引；无记录时保持出参 (-1,-1)。 */
static void xaiv_hoverGet(const XAbstractItemView* view, int* row, int* col)
{
    XVector* table = xaiv_hoverTable();
    size_t i;
    size_t n = XVector_size_base(table);
    for (i = 0; i < n; ++i) {
        const XAivHoverEntry* e =
            (const XAivHoverEntry*)XVector_at_base(table, (int64_t)i);
        if (e->m_view == view) {
            *row = e->m_row;
            *col = e->m_col;
            return;
        }
    }
}

/** @brief 写视图的上次悬停索引（无记录则尾插建条目；插入失败忽略——
 *         下次判定仍按无记录基准，最多退化为重复发射，不误吞信号）。 */
static void xaiv_hoverSet(const XAbstractItemView* view, int row, int col)
{
    XVector* table = xaiv_hoverTable();
    XAivHoverEntry entry;
    size_t i;
    size_t n = XVector_size_base(table);
    for (i = 0; i < n; ++i) {
        XAivHoverEntry* e = (XAivHoverEntry*)XVector_at_base(table,
                                                             (int64_t)i);
        if (e->m_view == view) {
            e->m_row = row;
            e->m_col = col;
            return;
        }
    }
    entry.m_view = view;
    entry.m_row = row;
    entry.m_col = col;
    XVector_push_back_1_base(table, &entry);
}

/** @brief 移除视图的悬停记录（LeaveEvent 复位与析构路径）。 */
static void xaiv_hoverRelease(const XAbstractItemView* view)
{
    XVector* table = xaiv_hoverTable();
    size_t i;
    size_t n = XVector_size_base(table);
    for (i = 0; i < n; ++i) {
        const XAivHoverEntry* e =
            (const XAivHoverEntry*)XVector_at_base(table, (int64_t)i);
        if (e->m_view == view) {
            XVector_removeAt_base(table, (int64_t)i);
            return;
        }
    }
}

static void xaiv_persistentRelease(XAbstractItemView* self);
static void xaiv_persistentCloseAll(XAbstractItemView* self, bool submit);
static void xaiv_delegateRelease(XAbstractItemView* self);
static void xaiv_persistentResetTable(XAbstractItemView* self);
static void xaiv_roleRelease(XAbstractItemView* self);

#if XINPUTMETHOD_ON
/**
 * @brief 输入法查询虚槽（Qt 6.8 QAbstractItemView::inputMethodQuery，
 *        qabstractitemview.cpp:888-910）。
 *
 * @details 逐条对应 Qt 原文：
 *   ① 仅当 `waitForIMCommit && editorForIndex(currentIndex())` 才把查询
 *      **转给编辑器**（:893-898）：本库等价门 = m_waitForIMCommit（X 无 IM
 *      preedit 事件通道，运行期恒 false；注入口
 *      XAbstractItemView_setWaitForIMCommit）+ m_editor 为本当前项编辑器
 *      （m_editRow/m_editCol == 视图当前项）。旧「有编辑器即转发」已作废。
 *      转发的矩形结果按 Qt :899-901 从编辑器局部坐标 **mapTo(view)**。
 *   ② 其余情况只有 `ImCursorRectangle` 有视图级答案 = 当前项 visualRect
 *      （:902-903）；无当前索引或几何不可得不伪造。
 *   ③ 其余查询链回基类缺省（XWidget_inputMethodQuery_base；ImEnabled 读
 *      WA_InputMethodEnabled——构造期已置位，对标 Qt :117）。
 *
 * @note Qt 在 setCurrentIndex/focusIn 还按当前项 ItemIsEditable 收窄
 *       WA_InputMethodEnabled（:3849/:2319）；本库保持构造期置位
 *       （ImEnabled 恒 true），该收窄为有界差异已登记。
 */
static XVariant* VXAbstractItemView_inputMethodQuery(const XWidget* self,
                                                     XInputMethodQuery query)
{
    const XAbstractItemView* view = (const XAbstractItemView*)self;
    if (!view) return NULL;
    /* Qt :893-898：编辑器转发仅在 waitForIMCommit 窗口内，且编辑器必须
       属于**当前索引**（editorForIndex(current)）。 */
    if (view->m_waitForIMCommit && view->m_editor &&
        view->m_editRow == view->m_currentRow &&
        view->m_editCol == view->m_currentColumn) {
        XVariant* result = XWidget_inputMethodQuery_base(view->m_editor, query);
        if (result && XVariant_type(result) == XVariantType_User &&
            XVariant_dataSize(result) >= sizeof(XRectF)) {
            /* Qt :899-901：把编辑器返回的 QRect 左上角 mapTo(this)，
             * 尺寸不变（QRect(currentEditor->mapTo(this, rect.topLeft()),
             * rect.size())）。X 以 XRectF 承载矩形。 */
            XRectF rectF;
            XPoint local;
            XPoint mapped;
            XMemcpy(&rectF, XVariant_data(result), sizeof(rectF));
            XPoint_init(&local, (int)rectF.x, (int)rectF.y);
            mapped = XWidget_mapTo((const XWidget*)view->m_editor, self,
                                   &local);
            rectF.x = (float)mapped.x;
            rectF.y = (float)mapped.y;
            XMemcpy(XVariant_data(result), &rectF, sizeof(rectF));
        }
        return result;
    }
    if (query == XInputMethodQuery_ImCursorRectangle &&
        view->m_currentRow >= 0 && view->m_currentColumn >= 0) {
        XRect rect;
        if (XAbstractItemView_visualRect_base(view, view->m_currentRow,
                                         view->m_currentColumn, &rect) &&
            rect.width > 0 && rect.height > 0) {
            XRectF rectF;
            rectF.x = (float)rect.x;
            rectF.y = (float)rect.y;
            rectF.width = (float)rect.width;
            rectF.height = (float)rect.height;
            return XVariant_create(&rectF, sizeof(rectF), XVariantType_User);
        }
    }
    return XClass_Parent(XWidget, EXWidget_InputMethodQuery,
                         XWidgetInputMethodQuerySlot)(self, query);
}

void XAbstractItemView_setWaitForIMCommit(XAbstractItemView* self, bool on)
{
    if (self) self->m_waitForIMCommit = on ? 1 : 0;
}
#endif /* XINPUTMETHOD_ON */

/* [B24 2026-11-20] moveCursor 虚槽缺省实现（QTableView 口径）定义于本文件
 * 「Tab 项导航」段；class_init 在此引用需前置声明。 */
static bool VXAbstractItemView_moveCursor(const XAbstractItemView* view,
                                         int action, int* outRow, int* outCol);

XVtable* XAbstractItemView_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XAbstractItemView)
    XVTABLE_INHERIT_XCLASS(XAbstractScrollArea);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXAbstractItemView_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_FocusInEvent,
                             VXAbstractItemView_focusInEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent,
                             VXAbstractItemView_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent,
                             VXAbstractItemView_mouseReleaseEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseDoubleClickEvent,
                             VXAbstractItemView_mouseDoubleClickEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent,
                             VXAbstractItemView_mouseMoveEvent);
    /* [自动滚动 2026-11-03] 边缘自动滚动拍（对齐 QAbstractItemView 的
     * autoScrollTimer → doAutoScroll）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent,
                             VXAbstractItemView_timerEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyPressEvent,
                             VXAbstractItemView_keyPressEvent);
    /* 对标 Qt QAbstractItemView::focusNextPrevChild（qabstractitemview.cpp
     * :1659-1669）：Tab/Backtab 项导航优先，被接受即消费（焦点留在视图内）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_FocusNextPrevChild,
                             VXAbstractItemView_focusNextPrevChild);
    /* [2026-12-11 VIEW viewportEntered] Enter 视口置待发位：Qt 的
     * event() 在 QEvent::Enter 置 d->viewportEnteredNeeded=true
     * （qabstractitemview.cpp:1746-1747），下一次 checkMouseMove 首拍
     * 无论命中与否都消费该位（:143-168）。仅覆写既有 XWidget 槽位，
     * 不新增/挪动虚表槽序。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_EnterEvent,
                             VXAbstractItemView_enterEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_LeaveEvent,
                             VXAbstractItemView_leaveEvent);
#if XWINDOWEVENT_ON
    /* §B6 拖放目标侧四槽（对标 Qt dragEnter/Move/Leave/Drop）。投递由
     * XWidget_dispatchDragDropEvent 定位到 registered acceptDrops 目标后
     * 经 XWidget 基类分发到这四个虚槽；本视图重载后据模型 acceptDrops +
     * mimeTypes 决定接受、计算落点指示矩形与落点位置。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_DragEnterEvent,
                             VXAbstractItemView_dragEnterEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_DragMoveEvent,
                             VXAbstractItemView_dragMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_DragLeaveEvent,
                             VXAbstractItemView_dragLeaveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_DropEvent,
                             VXAbstractItemView_dropEvent);
#endif /* XWINDOWEVENT_ON */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_IndexAt,
                             VXAbstractItemView_indexAt);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_VisualRect,
                             VXAbstractItemView_visualRect);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_ShouldEdit,
                             VXAbstractItemView_shouldEdit);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SetModel,
                             VXAbstractItemView_setModel);
    /* moveCursor 虚槽缺省实现（B24 2026-11-20 开放）：基类缺省=QTableView
     * 表格回绕口径；XListView/XListWidget 派生族与 XTreeView/XTreeWidget
     * 派生族各自覆写（对标 Qt moveCursor 纯虚、各视图自定语义，
     * qabstractitemview.h:251-252）。keyPressEvent 的 Tab 分支经
     * XAbstractItemView_moveCursor_base 虚表分派（不直调本缺省）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_MoveCursor,
                             VXAbstractItemView_moveCursor);
    /* 〔2026-11-21 开放〕reset / sizeHintForRow / sizeHintForColumn 三槽：
       对标 Qt 的同名虚函数（qabstractitemview.h:177/178/205）。
       此前三者都是普通函数 ⇒ 派生视图无法覆写 ⇒ ① 模型 reset 后各视图
       自己的状态表（展开/行隐藏/列隐藏）无人清理；② 行/列尺寸口径无法
       按视图定制。缺省实现保持基类口径（reset=基类部分；sizeHintForRow/
       Column 自 2026-11-22 起逐格问生效委托 SizeHint 取最大，对标
       qabstractitemview.cpp:3177-3231，不再取 max visualRect），派生
       覆写后用 XClass_Parent 回落。追加在尾部，既有槽位序不变。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_Reset,
                             VXAbstractItemView_reset);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SizeHintForRow,
                             VXAbstractItemView_sizeHintForRow);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SizeHintForColumn,
                             VXAbstractItemView_sizeHintForColumn);
    /* 〔2026-11-21 开放〕doItemsLayout / keyboardSearch / scrollTo /
       setRootIndex / setSelectionModel 五槽：对标 Qt 的同名虚函数
       （qabstractitemview.h:207/170/173/206/100）。此前五者都是普通
       函数 ⇒ 派生视图无法覆写 ⇒ ① 视图无法按自身几何定制条目布局与
       滚动落点；② 无法按自身条目文本改写键盘搜索；③ 换根索引/换选择
       模型时派生视图无收口点（Qt 里 QTableView/QTreeView 都覆写）。
       缺省实现保持原行为（逐条等价），派生覆写后用 XClass_Parent 回落。
       追加在尾部，既有槽位序不变。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_DoItemsLayout,
                             VXAbstractItemView_doItemsLayout);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_KeyboardSearch,
                             VXAbstractItemView_keyboardSearch);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_ScrollTo,
                             VXAbstractItemView_scrollTo);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SetRootIndex,
                             VXAbstractItemView_setRootIndex);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SetSelectionModel,
                             VXAbstractItemView_setSelectionModel);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SelectionCommand,
                             xaiv_selectionCommand);
    /* 〔2026-11-25 A1 提槽〕commitData / closeEditor / updateEditorGeometries /
       initViewItemOption / verticalScrollbarValueChanged 五槽：对标 Qt 6.8
       QAbstractItemView 的同名虚槽/公开槽（qabstractitemview.h:231/230/224/
       272/228；Qt 实现 qabstractitemview.cpp:3031/2938/2828/3901/2890）。
       此前五者分别是普通函数（前四）与文件内 static 信号槽（第五）⇒ 派生
       视图无法接管提交通路、编辑器关闭/几何重摆、委托选项来源与滚到底
       取数收口。缺省实现保持原行为（逐条等价，函数体原样搬入 VX* 静态
       缺省）；公开入口保留原名（第五个新增公开名）改为经槽分派，未绑
       虚表时回落缺省。追加在尾部，既有槽位序不变。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_CommitData,
                             VXAbstractItemView_commitData);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_CloseEditor,
                             VXAbstractItemView_closeEditor);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_UpdateEditorGeometries,
                             VXAbstractItemView_updateEditorGeometries);
#if XSTYLE_ON
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_InitViewItemOption,
                             VXAbstractItemView_initViewItemOption);
#endif /* XSTYLE_ON */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_VerticalScrollbarValueChanged,
                             VXAbstractItemView_verticalScrollbarValueChanged);
    /* 〔2026-11-25 B1 提槽〕currentChanged / selectionChanged /
       editorDestroyed 三槽：对标 Qt 6.8 QAbstractItemView 的 protected 虚槽
       （qabstractitemview.h:222/221/232；Qt 缺省 qabstractitemview.cpp:
       3808/3791/3054）。此前本类连槽都没有 ⇒ 派生视图无法感知当前项切换、
       选择变化与编辑器析构。缺省实现承载 Qt 缺省的可落点行为；
       接线分别是选择模型 currentChanged/selectionChanged 信号与编辑器
       destroyed 信号（见 xaiv_wireSelectionModel /
       xaiv_wireEditorDestroyed）。追加在尾部，既有槽位序不变。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_CurrentChanged,
                             VXAbstractItemView_currentChanged);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SelectionChanged,
                             VXAbstractItemView_selectionChanged);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_EditorDestroyed,
                             VXAbstractItemView_editorDestroyed);
    /* 〔2026-11-25 B2 提槽〕updateEditorData / updateGeometries 两槽：
       对标 Qt 6.8 QAbstractItemView 的同名虚槽（qabstractitemview.h:223/225；
       Qt 缺省 qabstractitemview.cpp:2818/2879）。此前本库没有这两个阶段
       ⇒ 编辑器数据只有 dataChanged 区间刷新、几何重算散在派生视图。
       追加在尾部，既有槽位序不变。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_UpdateEditorData,
                             VXAbstractItemView_updateEditorData);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_UpdateGeometries,
                             VXAbstractItemView_updateGeometries);
    /* 〔2026-11-25 B3 提槽〕verticalScrollbarAction / horizontalScrollbarAction
       两槽：对标 Qt 6.8 QAbstractItemView 的同名 protected 虚槽
       （qabstractitemview.h:226/227；Qt 缺省 qabstractitemview.cpp:2916/2924
       均为空实现）。此前本类无槽无接线 ⇒ 派生视图无法接管滚动条动作
       （Qt 把 QScrollBar::actionTriggered 接到这两槽，:104-110）。
       追加在尾部，既有槽位序不变。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_VerticalScrollbarAction,
                             VXAbstractItemView_verticalScrollbarAction);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_HorizontalScrollbarAction,
                             VXAbstractItemView_horizontalScrollbarAction);
    /* 〔2026-11-25 C1/C2 提槽〕几何族六槽：水平/垂直偏移（Qt 两纯虚，
       qabstractitemview.h:254/255）、isIndexHidden（:257 纯虚）、
       selectedIndexes（:261 基类有缺省）、setSelection（:259 纯虚）、
       visualRegionForSelection（:260 纯虚）。此前本类只有 indexAt/
       visualRect，偏移与隐藏判定散在具体类 XTableView ⇒ 基类编辑器/滚动
       几何与选中枚举无法经多态取（Qt 的 selectedIndexes 缺省就靠
       isIndexHidden 过滤，qabstractitemview.cpp:2727-2739）。缺省实现取
       安全值（0 / false / 空 / 空实现），QTableView 语义由 XTableView
       覆写提供。追加在尾部，既有槽位序不变。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_HorizontalOffset,
                             VXAbstractItemView_horizontalOffset);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_VerticalOffset,
                             VXAbstractItemView_verticalOffset);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_IsIndexHidden,
                             VXAbstractItemView_isIndexHidden);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SelectedIndexes,
                             VXAbstractItemView_selectedIndexes);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SetSelection,
                             VXAbstractItemView_setSelection);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_VisualRegionForSelection,
                             VXAbstractItemView_visualRegionForSelection);
    /* 〔2026-11-25 G1a①/②/③ + G1c 提槽〕条目委托解析 / 全选 / 水平滚动条
       值变化 / 编辑四槽：对标 Qt 6.8 QAbstractItemView 的
       qabstractitemview.h:198/208/229/263；Qt 缺省实现分别
       qabstractitemview.cpp:1034/1199/2903/2754。此前四者分别是普通函数
       （前三）或仅有两参公开入口（编辑）⇒ 派生视图无法改写委托解析、全选
       语义、水平滚到底取数与编辑触发决策。缺省实现保持原行为（逐条等价，
       函数体原样搬入 VX* 静态缺省）；公开入口保留原名、改为经槽分派
       （未绑虚表时回落缺省）。追加在尾部，既有槽位序不变。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_ItemDelegateForIndex,
                             VXAbstractItemView_itemDelegateForIndex);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SelectAll,
                             VXAbstractItemView_selectAll);
    XVTABLE_OVERLOAD_DEFAULT(
        EXAbstractItemView_HorizontalScrollbarValueChanged,
        VXAbstractItemView_horizontalScrollbarValueChanged);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_Edit,
                             VXAbstractItemView_edit);
#if XWINDOWEVENT_ON
    /* 〔2026-11-25 G1b 提槽〕startDrag 虚槽（qabstractitemview.h:269）：
       此前拖出内联在 mouseMoveEvent + 文件内 static 助手 ⇒ 派生视图无法
       定制拖取数据。缺省实现 = 原 static 助手函数体（逐条等价）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_StartDrag,
                             VXAbstractItemView_startDrag);
#endif /* XWINDOWEVENT_ON */
#if XINPUTMETHOD_ON
    /* 输入法查询虚槽（P3-15）：编辑中转发编辑器、未编辑按 visualRect
       给光标矩形、其余链回基类缺省。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_InputMethodQuery,
                             VXAbstractItemView_inputMethodQuery);
#endif /* XINPUTMETHOD_ON */
    /* 〔2026-12-08 B8②③ 提槽〕dataChanged / rowsAboutToBeRemoved 两槽：
       对标 Qt 6.8 QAbstractItemView 的同名 public slot/virtual
       （qabstractitemview.h:217/220；Qt 缺省 qabstractitemview.cpp:
       3409-3456/3480-3565；模型信号直连本虚槽，:731/:738-739）。此前
       dataChanged 只有 static 信号槽且 roles 被显式丢弃、
       rowsAboutToBeRemoved 未连接。缺省实现 = 原 dataChanged 槽体加
       roles 差异化闸 + Qt 单选当前项迁移语义（函数体见各 VX* 注）。
       追加在尾部，既有槽位序不变。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_DataChanged,
                             VXAbstractItemView_dataChanged);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_RowsAboutToBeRemoved,
                             VXAbstractItemView_rowsAboutToBeRemoved);
    return XVTABLE_DEFAULT;
}

void XAbstractItemView_init(XAbstractItemView* self, XWidget* parent,
                            XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XAbstractScrollArea_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XAbstractItemView);
    self->m_currentRow = -1;
    self->m_currentColumn = -1;
    self->m_selectionMode = (uint8_t)XAbstractItemViewSelectionMode_ExtendedSelection;
    self->m_selectionBehavior =
        XAbstractItemViewSelectionBehavior_SelectItems;
    /* 对标 Qt 6.8 QAbstractItemView::editTriggers 缺省
     * DoubleClicked|EditKeyPressed（文档：除 QTableView 外全部视图的
     * 默认值；QTableView/QTreeView 为 DoubleClicked|AnyKeyPressed）。
     * 此前多出 CurrentChanged 使单击按压即进编辑，非 Qt 默认行为。 */
    self->m_editTriggers = (uint8_t)(XAbstractItemViewEditTrigger_DoubleClicked |
        XAbstractItemViewEditTrigger_EditKeyPressed);
    self->m_alternatingRowColors = false;
    self->m_autoScroll = true;
    self->m_model = NULL;
    self->m_selectionModel = XItemSelectionModel_create();
    /* 〔2026-12-03 Qt 6.8 对齐〕缺省选择模型由本类**自建**，并挂到视图的
     * QObject 子树上（`XObject_setParent`）——对标 Qt 6.8
     * qabstractitemview.cpp:759-762：`setModel` 里
     * `new QItemSelectionModel(d->model, this)`（第二参 this 即 QObject
     * 父）⇒ 模型随视图析构回收，本库等价承载是 VXObject_deinit 释放
     * m_children。`m_selModelOwned` 仅保留「此模型由视图自建」的语义标注，
     * **不再驱动释放**（释放一律走父子关系；换挂时旧模型同样不删，见
     * qabstractitemview.cpp:806-812 文档与 VXAbstractItemView_
     * setSelectionModel）。经 `XAbstractItemView_setSelectionModel` 传入的
     * 外部模型一律借用（该入口把此标志清零），视图绝不释放。 */
    if (self->m_selectionModel)
        XObject_setParent((XObject*)self->m_selectionModel, (XObject*)self);
    self->m_selModelOwned = (self->m_selectionModel != NULL) ? 1 : 0;
    /* [2026-12-11 VIEW 对齐] 信号判据/输入法/视口待发位（尾部追加字段，
     * 逐项显式点名初始化；Qt 缺省见 qabstractitemview_p.h:347/358-360）。 */
    self->m_pressedRow = -1;
    self->m_pressedCol = -1;
    self->m_releaseFromDoubleClick = 0;
    self->m_viewportEnteredNeeded = 0;
    self->m_waitForIMCommit = 0;
    /* Qt QAbstractItemViewPrivate::init 置 WA_InputMethodEnabled
     * （qabstractitemview.cpp:117）⇒ ImEnabled 查询经基类属性读为真。
     * 有界差异：Qt 后续在 setCurrentIndex/focusIn 按当前项 ItemIsEditable
     * 收窄该位（:3849/:2319），本库没有逐项 editable 输入状态机，
     * 保持构造期置位（ImEnabled 恒 true）不随当前项变化。 */
    XWidget_setAttribute((XWidget*)self, XWidgetAttribute_InputMethodEnabled,
                         true);
    /* 〔2026-11-25 B1①② 接线〕选择模型的 currentChanged/selectionChanged
       信号 → 本类两个虚槽（Qt 在 setSelectionModel 里 connect，
       qabstractitemview.cpp:819-823）。Unique 语义：重复 init/换模型不叠加。 */
    xaiv_wireSelectionModel(self);
    self->m_selectionAnchorRow = -1;
    self->m_selectionAnchorCol = -1;
    /* [自动滚动 2026-11-03] 拖选/拖放边缘自动滚动状态。 */
    self->m_dragPosX = -1;
    self->m_dragPosY = -1;
    self->m_autoScrollTimerId = XTIMER_INVALID_ID;
    self->m_dragSelecting = 0;
    self->m_autoScrollCount = 0;
    self->m_rootRow = -1;
    self->m_rootCol = -1;
    self->m_iconW = -1; /* Qt QAbstractItemViewPrivate::iconSize 缺省 QSize()=(-1,-1)； */
    self->m_iconH = -1; /* 负轴=无效哨兵 ⇒ initViewItemOption 回落 PM_SmallIconSize。 */
    self->m_tabKeyNavigation = false;
    self->m_autoScrollMargin = 16;
    self->m_showDropIndicator = true;
    self->m_defaultDropAction = 0; /* 0=IgnoreAction，对标 Qt::IgnoreAction。 */
    self->m_dragDropMode = (uint8_t)XAbstractItemViewDragDropMode_NoDragDrop;
    self->m_dragEnabled = false;
    self->m_dragDropOverwriteMode = false;
    /* [§B6 拖放状态机 2026-11-15] 拖放状态机与指示线初值：NoState / OnItem /
     * 无有效指示线矩形（XMemset 已归零，此处显式点名，规避位置初始化器
     * 串位风险——结构体铁律：新增字段尾部追加并用指定初始化器语义赋值）。 */
    self->m_state = (uint8_t)XAbstractItemViewDragState_NoState;
    self->m_dropIndicatorPosition =
        (uint8_t)XAbstractItemViewDropIndicatorPosition_OnItem;
    self->m_hasDropRect = 0;
    self->m_dropRectX = 0;
    self->m_dropRectY = 0;
    self->m_dropRectW = 0;
    self->m_dropRectH = 0;
    self->m_dragPressX = 0;
    self->m_dragPressY = 0;
    self->m_textElideMode = (uint8_t)XAbstractItemViewTextElideMode_ElideRight;
    self->m_verticalScrollMode =
        XAbstractItemViewScrollMode_ScrollPerItem;
    self->m_horizontalScrollMode =
        XAbstractItemViewScrollMode_ScrollPerItem;
    self->m_itemDelegate = NULL;
    /* 平行表（编辑器标记/编辑器控件/静态标记/role 叠加）与行/列级委托表：
     * 存储一律由库内 XVector 承载（对象拥有，元素 POD，无元素回调）。
     * 〔2026-11-26 indexWidget〕持久编辑器与 setIndexWidget 条目控件**同表**
     * （m_persistentEditors + m_persistentStatics 标记），对标 Qt 6.8
     * editorIndexHash/indexEditorHash 一表装两种 widget（QEditorInfo::isStatic）。 */
    XVector_init(&self->m_persistentFlags, sizeof(bool), false);
    XVector_init(&self->m_persistentEditors, sizeof(void*), false);
    XVector_init(&self->m_persistentStatics, sizeof(bool), false);
    self->m_persistentRows = 0;
    self->m_persistentCols = 0;
    self->m_fetchingMore = 0;
    XVector_init(&self->m_columnDelegates, sizeof(void*), false);
    XVector_init(&self->m_rowDelegates, sizeof(void*), false);
    /* 编辑闭环会话状态（对标 Qt 视图内部 editor/editorIndex 会话）。 */
    self->m_editor = NULL;
    self->m_editRow = -1;
    self->m_editCol = -1;
    self->m_editCommitted = false;
    self->m_editClosing = false;
    self->m_itemsEditable = false;
    self->m_defaultDelegate = NULL;
    XVector_init(&self->m_roleTable, sizeof(XAivRoleEntry), false);
    self->m_roleRows = 0;
    self->m_roleCols = 0;
    /* [2026-11-24 V2] 垂直滚动到底 → canFetchMore/fetchMore 钩子。
     * 基类滚动区（XAbstractScrollArea_init）已把同一 valueChanged 连到
     * scrollContentsBy；本连接是**追加**的第二条，只做增量取数判定，
     * 不改滚动语义。滚动条被 setVerticalScrollBar 换装后本钩子不随挂
     * （换装路径在滚动区域，见 XAbstractScrollArea.c 的 xasa_connectBar；
     * 本条记为有界差异——视图缺省滚动条不被替换）。 */
    {
        XScrollBar* vbar = XAbstractScrollArea_verticalScrollBar(
            (XAbstractScrollArea*)self);
        if (vbar)
            XObject_connect((XObject*)vbar,
                              XSignal(XAbstractSlider_valueChanged_signal),
                              (XObject*)self, xaiv_vScrollValueChangedSlot,
                              XConnectionType_Direct);
        /* 〔2026-11-25 B3 接线〕两轴滚动条 actionTriggered → 对应动作虚槽
         * （Qt qabstractitemview.cpp:104-110 同款接线；Unique 防重复 init
         * 叠加）。翻页键不走这两槽（Qt 侧同样走 moveCursor+scrollTo）。 */
        if (vbar)
            (void)XObject_connect(
                (XObject*)vbar, XSignal(XAbstractSlider_actionTriggered_signal),
                (XObject*)self, xaiv_vScrollActionSlot,
                (XConnectionType)(XConnectionType_Direct |
                                  XConnectionType_Unique));
        {
            XScrollBar* hbar = XAbstractScrollArea_horizontalScrollBar(
                (XAbstractScrollArea*)self);
            /* 〔2026-11-25 G1a③ 接线〕水平滚动条 valueChanged → 水平侧
             * 取数虚槽（与垂直侧对称；Qt 两轴结构信号处理器各自
             * connect，qabstractitemview.cpp:104-110 区段的同款对称）。
             * 同为**追加**连接（滚动区已把同一信号连到 scrollContentsBy），
             * 只做「滚到最右取增量」判定，不改滚动语义。 */
            if (hbar)
                (void)XObject_connect(
                    (XObject*)hbar,
                    XSignal(XAbstractSlider_valueChanged_signal),
                    (XObject*)self, xaiv_hScrollValueChangedSlot,
                    (XConnectionType)(XConnectionType_Direct |
                                      XConnectionType_Unique));
            if (hbar)
                (void)XObject_connect(
                    (XObject*)hbar,
                    XSignal(XAbstractSlider_actionTriggered_signal),
                    (XObject*)self, xaiv_hScrollActionSlot,
                    (XConnectionType)(XConnectionType_Direct |
                                      XConnectionType_Unique));
        }
    }
    /* 对标 Qt QAbstractScrollArea 构造函数 qabstractscrollarea.cpp:273
     * 的 setFocusPolicy(Qt::StrongFocus)：条目视图可经 Tab 与鼠标点击
     * 获得键盘焦点，方向键导航（keyPressEvent）才可达（修复点击选中
     * 后 Down/Up 方向键不动当前项——焦点滞留原处、键事件不达视图）。 */
    XWidget_setFocusPolicy((XWidget*)self, XWidgetFocusPolicy_StrongFocus);
    /* 悬停外观 opt-in 不声明（脏区收窄 2026-10-15）：条目视图族没有任何
     * paintEvent 消费悬停态（entered/viewportEntered 信号由 mouseMove
     * 差分直接发射，与本位无关）——声明 Hover 只会让指针每次进出视图
     * 触发 ENTER/LEAVE 整件标脏（真机大表=视口带整刷，触摸阵发大头
     * 之一）。若未来引入悬停行高亮，改为差分行带 updateRect 而非整件。 */
}

XAbstractItemView* XAbstractItemView_create_ex(XMemoryType memory,
                                               XWidget* parent,
                                               XWidgetFlags flags)
{
    XAbstractItemView* self =
        (XAbstractItemView*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XAbstractItemView_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

static void VXAbstractItemView_deinit(XAbstractItemView* self)
{
    /* [自动滚动 2026-11-03] 析构前必须停表：周期定时器只覆盖 id 不 kill
     * = 定时器泄漏（分发器 startTimer 恒 singleShot=false，到期重挂）。 */
    if (self->m_autoScrollTimerId != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_autoScrollTimerId);
        self->m_autoScrollTimerId = XTIMER_INVALID_ID;
    }
    if (!self) return;
    /* 悬停差分旁表节点随视图析构移除（防悬垂键；旁表头为静态承载）。 */
    xaiv_hoverRelease(self);
    /* 平行表（编辑器标记/编辑器控件/静态标记）随视图析构释放（全路径唯一
     * 析构入口；派生视图经 XClass_Deinit_Parent 分派至此）。 */
    xaiv_persistentRelease(self);
    xaiv_delegateRelease(self);
    xaiv_roleRelease(self);
    /* 内嵌平行表（编辑器标记/控件/静态标记/行级·列级委托/role 叠加）的
     * **存储本体**随视图析构释放：上面的 *Release 只清内容并保留容量
     * （setModel 复用的需要），若不在此补一次容器析构，XVector 的堆块
     * 就随对象一起漏掉（实测每视图 24 字节，第二轮仍增长）。六个成员
     * 是本对象内嵌值，父类析构不会代管。 */
    XClassDeinit(&self->m_persistentFlags);
    XClassDeinit(&self->m_persistentEditors);
    XClassDeinit(&self->m_persistentStatics);
    XClassDeinit(&self->m_columnDelegates);
    XClassDeinit(&self->m_rowDelegates);
    XClassDeinit(&self->m_roleTable);
    /* 编辑器为视图子控件：随控件树统一析构（若已 deleteLater 挂起，
     * 其析构会撤销挂起事件，双路均安全）；此处仅清引用。 */
    self->m_editor = NULL;
    self->m_editRow = -1;
    self->m_editCol = -1;
    /* 默认委托为视图拥有的独立对象（无父对象）：显式析构。 */
    if (self->m_defaultDelegate) {
        XClassDelete(self->m_defaultDelegate);
        self->m_defaultDelegate = NULL;
    }
    /* 〔2026-12-03 Qt 6.8 对齐〕选择模型权属（qabstractitemview.cpp:
     * 759-762 缺省模型以视图为 QObject 父；:806-812 换挂时视图不删旧模型）：
     * 缺省模型是视图的**子对象** ⇒ 由 XObject 子表（VXObject_deinit 删
     * m_children）随视图析构回收，此处**不**显式 XClassDelete（显式删会与
     * 父释放双删）；外部借用的模型不在视图子树上，只摘指针。
     * m_selModelOwned 只作语义标注，不驱动释放。
     * 唯一的显式释放兜底：视图自建但**尚未挂父**的孤儿模型（XTableWidget
     * xtw_selModel 的惰性创建在理论上的入口；正常 init 后不可达）——没有
     * 父释放兜底，此处释放以免泄漏。 */
    if (self->m_selectionModel) {
        XObject* selObj = (XObject*)self->m_selectionModel;
        if (self->m_selModelOwned && XObject_parent(selObj) == NULL)
            XClassDelete(self->m_selectionModel);
        self->m_selectionModel = NULL;
    }
    self->m_selModelOwned = 0;
    XClass_Deinit_Parent(XAbstractScrollArea, (XAbstractScrollArea*)self);
}

void XAbstractItemView_setCurrentIndex(XAbstractItemView* self, int row,
                                       int column)
{
    XItemSelectionModel* selection;
    int command;
    if (!self) return;
    /* 〔2026-12-11 VIEW 对齐〕Qt QAbstractItemView::setCurrentIndex
     * （qabstractitemview.cpp:1098-1104）：
     *   if (d->selectionModel && (!index.isValid() || d->isIndexEnabled(index)))
     * ⇒ 有效但缺 ItemIsEnabled 的索引**整条早退**（不写 current、不施加
     *   选择命令）；无效索引（本库 row<0）仍按 Qt 收下以清当前项。
     * 注意 XAbstractItemView_setCurrentIndex_2 承载的是
     * QItemSelectionModel::setCurrentIndex(index, command) 语义（无此门），
     * 键盘导航/焦点路径经它走，保持原样。 */
    selection = self->m_selectionModel;
    if (selection && row >= 0 && column >= 0 && self->m_model) {
        XModelIndex idx = XAbstractItemView_indexForRow(self, row, column);
        if (XModelIndex_isValid(&idx) &&
            !(XAbstractItemModel_flagsIndex(self->m_model, &idx) &
              XItemFlag_ItemIsEnabled))
            return;
    }
    self->m_currentRow = row;
    self->m_currentColumn = column;
    /* SelectCurrent 语义：同步选择模型当前索引；非 NoSelection 且索引
     * 有效时按模式分派选择命令（对标 Qt
     * QAbstractItemView::setCurrentIndex(index) →
     * selectionCommand(index, nullptr) 的模式分派，
     * qabstractitemview.cpp:1098-1106 + 4140-4181：
     *   - Single/Extended/Contiguous → ClearAndSelect|behaviorFlags
     *     （先清空旧选区再选中当前项——修复列表/视图点击换行后旧行
     *     高亮残留的双选缺陷）；
     *   - MultiSelection → multiSelectionCommand(index, nullptr) 尾段
     *     返回 Toggle|behaviorFlags（qabstractitemview.cpp:4227）：
     *     已选中则取消、未选中则追加，不清空既有选择）。
     * 索引无效（-1）仅清当前项、不动选择集合：XListWidget/XTreeWidget
     * 的 clear 路径在本调用之后显式 XItemSelectionModel_clear 并依赖
     * 其返回值发射 itemSelectionChanged，此处不得抢清。 */
    selection = self->m_selectionModel;
    if (!selection) return;
    /* [2026-11-24 M1] 命令经**公开虚槽**取（Qt 的 selectionCommand 是
     * virtual，派生覆写必须对 setCurrentIndex 生效）。 */
    command = XAbstractItemView_selectionCommand(self, row, column);
    XItemSelectionModel_setCurrentIndex(selection, row, column, command);
}

int XAbstractItemView_currentRow(const XAbstractItemView* self)
{ return self ? self->m_currentRow : -1; }
int XAbstractItemView_currentColumn(const XAbstractItemView* self)
{ return self ? self->m_currentColumn : -1; }

void XAbstractItemView_setCurrentIndex_2(XAbstractItemView* self, int row,
                                         int column, int command)
{
    if (!self) return;
    /* 无效索引（row<0）按 Qt setCurrentIndex(无效索引) 口径清当前项。 */
    if (row < 0) {
        row = -1;
        column = -1;
    } else if (column < 0) {
        column = 0;
    }
    /* 视图级当前行是键盘 Return 的激活行与方向键起点（键盘槽读
     * m_currentRow）——必须先写视图自身，再按命令同步选择模型。 */
    self->m_currentRow = row;
    self->m_currentColumn = column;
    if (self->m_selectionModel)
        XItemSelectionModel_setCurrentIndex(self->m_selectionModel, row,
                                            column, command);
    XWidget_update((XWidget*)self);
}

bool XAbstractItemView_currentIndex(const XAbstractItemView* self,
                                    int* outRow, int* outCol)
{
    if (outRow) *outRow = self ? self->m_currentRow : -1;
    if (outCol) *outCol = self ? self->m_currentColumn : -1;
    return self && self->m_currentRow >= 0 && self->m_currentColumn >= 0;
}

/* ==================== 重置与布局 ==================== */

/** @brief reset 虚槽的**基类缺省**（对标 QAbstractItemView::reset 的基类部分）。
 *  @details 只清当前索引/选择/根索引/活动编辑器——派生视图的状态表
 *           （展开/行隐藏/列隐藏）由各自覆写清理，见下方公开入口说明。 */
static void VXAbstractItemView_reset(XAbstractItemView* self)
{
    if (!self) return;
    /* 对齐 Qt 6.8 reset：当前索引、选择（含选择模型当前索引）、根索引
     * 全部复位；持久编辑器标记与条目控件承载清空（索引随模型重建失效，
     * 同 Qt 关闭全部编辑器），平行表容量保留复用。 */
    /* 活动编辑器随 reset 收敛：放弃分支直接关闭不写模型（模型重建后
     * 原编辑坐标失效，提交无意义；对标 Qt reset/_q_modelReset 对打开
     * 编辑器的收回。setModel 路径此前已有同款收敛，此处补齐 reset
     * 路径）。 */
    if (self->m_editor)
        XAbstractItemView_closeEditor(self, self->m_editor,
                                      XItemDelegateEndEditHint_RevertModelCache);
    self->m_currentRow = -1;
    self->m_currentColumn = -1;
    self->m_rootRow = -1;
    self->m_rootCol = -1;
    if (self->m_selectionModel) {
        /* 〔2026-12-11 VIEW modelReset〕对标 Qt reset 调
         * selectionModel->reset()（qabstractitemview.cpp:1148；
         * QItemSelectionModel::reset = QSignalBlocker + clear()，
         * qitemselectionmodel.cpp:1359-1363 ⇒ 静默）：改调 reset
         * 而非 clear（后者发 selectionChanged/currentChanged）。 */
        XItemSelectionModel_reset(self->m_selectionModel);
    }
    /* 编辑器/条目控件随 reset 收回（模型重建后旧坐标失效，放弃提交；对标
     * Qt reset 对打开编辑器的收回——editorIndexHash 同时装着持久编辑器与
     * setIndexWidget 条目控件），保留表容量/维度供同形模型复用。 */
    xaiv_persistentCloseAll(self, false);
    xaiv_persistentResetTable(self);
    XWidget_update((XWidget*)self);
}

/** @brief reset 的**对外唯一入口**：按虚表槽分派（派生视图覆写自动生效）。
 *  @details 对标 Qt `virtual void QAbstractItemView::reset()`（qabstractitemview.h:205；
 *           派生覆写：QTreeView::reset 清展开/隐藏/跨列三表 qtreeview.cpp:2194-2202、
 *           QListView::reset 清 hiddenRows qlistview.cpp:644-651）。
 *           〔2026-11-21 开放〕此前 reset 是普通函数、不在虚表 ⇒ 派生视图无法清理
 *           自身状态表 ⇒ 模型 reset 后展开/行隐藏态全部残留（矩阵 §2 能力面缺口）。
 *           槽缺省注册为 VXAbstractItemView_reset（基类部分），派生覆写里应先用
 *           `XClass_Parent(XAbstractItemView, EXAbstractItemView_Reset, …)` 调基类
 *           再清自己的表。 */
void XAbstractItemView_reset(XAbstractItemView* self)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return;
    if (!XClassGetVirtualFunc(self, EXAbstractItemView_Reset, bool)) {
        VXAbstractItemView_reset(self);   /* 槽未注册：退回基类缺省。 */
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_Reset,
                         void(*)(XAbstractItemView*))(self);
}

/** @brief doItemsLayout 虚槽的**基类缺省**（对标 QAbstractItemView::
 *         doItemsLayout 的 Qt 缺省，qabstractitemview.cpp:1258-1262：
 *         中断延迟布局 + updateGeometries + 视口全量 update）。
 *  @details 平铺模型简化：条目几何由固定网格推导，无独立布局阶段与几何
 *           计算，这里仅对齐 Qt 的全量重绘效果（一次视图 update）；滚动条
 *           范围仍由派生视图维护。 */
static void VXAbstractItemView_doItemsLayout(XAbstractItemView* self)
{
    if (!self) return;
    /* 平铺模型简化：条目几何由固定网格推导，无独立布局阶段与几何计算，
     * 这里仅对齐 Qt 的全量重绘效果（updateGeometries + viewport update
     * → 一次视图 update）；滚动条范围仍由派生视图维护。
     * 〔2026-11-25 B2⑤〕几何阶段改走**虚槽** updateGeometries（Qt
     * qabstractitemview.cpp:1258-1264 原文即 doItemsLayout → 
     * updateGeometries() → viewport()->update()）；派生视图在自己的
     * updateGeometries 覆写里做滚动范围/表头几何收口。 */
    XAbstractItemView_updateGeometries_base(self);
    XWidget_update((XWidget*)self);
}

/** @brief 条目布局对外入口：按虚表槽分派（对标 `virtual void
 *         doItemsLayout()`，qabstractitemview.h:207；派生可覆写）。
 *  @details 〔2026-11-21 开放〕此前是普通函数、不在虚表 ⇒ 派生视图无法
 *           按自身几何重排条目（Qt 里 QTableView::doItemsLayout 覆写还要
 *           恢复表头 updatesEnabled，qtableview.cpp:1307-1313）。
 *           槽缺省注册为 VXAbstractItemView_doItemsLayout（基类口径），
 *           派生覆写里应先用 `XClass_Parent(XAbstractItemView,
 *           EXAbstractItemView_DoItemsLayout, …)` 调基类再补自己的几何。 */
void XAbstractItemView_doItemsLayout(XAbstractItemView* self)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return;
    if (!XClassGetVirtualFunc(self, EXAbstractItemView_DoItemsLayout, bool)) {
        VXAbstractItemView_doItemsLayout(self); /* 槽未注册：退回基类缺省。 */
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_DoItemsLayout,
                         void (*)(XAbstractItemView*))(self);
}

void XAbstractItemView_update(XAbstractItemView* self, int row, int col)
{
    XWidget* viewport;
    XRect rect;
    if (!self || row < 0 || col < 0) return;
    /* 对标 QAbstractItemView::update(const QModelIndex&)（Qt 6.8
     * qabstractitemview.cpp）：条目可视矩形与视口相交才做局部重绘
     * （避免不可见条目的无效脏区合并，Qt 同款性能门禁）。 */
    if (!XAbstractItemView_visualRect_base(self, row, col, &rect)) return;
    viewport = XAbstractScrollArea_viewport((XAbstractScrollArea*)self);
    if (!viewport) {
        /* 本库视口懒建：无视口时退化为整控件重绘请求（Qt 无此分支）。 */
        XWidget_update((XWidget*)self);
        return;
    }
    {
        XRect vr;
        XRect_init(&vr, 0, 0, XWidget_width(viewport),
                   XWidget_height(viewport));
        if (rect.x + rect.width < 0 || rect.y + rect.height < 0 ||
            rect.x > vr.x + vr.width || rect.y > vr.y + vr.height)
            return;
    }
    XWidget_updateRect(viewport, &rect);
}

void XAbstractItemView_setSelectionMode(XAbstractItemView* self, int mode)
{ if (self) self->m_selectionMode = (uint8_t)mode; }
int XAbstractItemView_selectionMode(const XAbstractItemView* self)
{ return self ? self->m_selectionMode : 0; }

void XAbstractItemView_setSelectionBehavior(XAbstractItemView* self,
                                            int behavior)
{ if (self) self->m_selectionBehavior = (uint8_t)behavior; }
int XAbstractItemView_selectionBehavior(const XAbstractItemView* self)
{ return self ? self->m_selectionBehavior : 0; }

void XAbstractItemView_setEditTriggers(XAbstractItemView* self, int triggers)
{ if (self) self->m_editTriggers = (uint8_t)triggers; }
int XAbstractItemView_editTriggers(const XAbstractItemView* self)
{ return self ? self->m_editTriggers : 0; }

/* ==================== 编辑闭环（对标 QAbstractItemView 编辑器会话） ==================== */

/** @brief 委托 commitData(editor) 信号槽：转发视图提交（对标 Qt 视图
 *         连接委托 commitData 信号的私有槽）。 */
static void xaiv_delegateCommitSlot(XObject* receiver, XVarList* args)
{
    XAbstractItemView* view = (XAbstractItemView*)receiver;
    XWidget* editor;
    if (!view || !args) return;
    XVarList_start(args);
    editor = XVarList_arg(args, XWidget*);
    XAbstractItemView_commitData(view, editor);
}

/** @brief 委托 closeEditor(editor, hint) 信号槽：转发视图关闭（对标 Qt
 *         视图连接委托 closeEditor 信号的私有槽）。 */
static void xaiv_delegateCloseSlot(XObject* receiver, XVarList* args)
{
    XAbstractItemView* view = (XAbstractItemView*)receiver;
    XWidget* editor;
    int hint;
    if (!view || !args) return;
    XVarList_start(args);
    editor = XVarList_arg(args, XWidget*);
    hint = XVarList_arg(args, int);
    XAbstractItemView_closeEditor(view, editor, hint);
}

/** @brief 解析编辑生效委托（行级→列级→默认；全部未设置时懒创建默认
 *         委托，对标 Qt 视图恒持有缺省 QStyledItemDelegate）。 */
static XItemDelegate* xaiv_resolveDelegate(XAbstractItemView* self,
                                           int row, int col)
{
    void* delegate;
    if (!self) return NULL;
    delegate = XAbstractItemView_itemDelegateForIndex(self, row, col);
    if (delegate) return (XItemDelegate*)delegate;
    if (!self->m_defaultDelegate)
        self->m_defaultDelegate = XItemDelegate_create();
    return self->m_defaultDelegate;
}

/** @brief 委托 sizeHintChanged 槽：请求重排（对标 Qt
 *         QAbstractItemViewPrivate::delegateSizeHintChanged，
 *         qabstractitemview.cpp:210-218：校验索引归属后 queued
 *         doItemsLayout）。X 载荷 (row,col)，越界只影响校验提示，
 *         重排本身是安全的全量 update。 */
static void xaiv_delegateSizeHintSlot(XObject* receiver, XVarList* args)
{
    XAbstractItemView* view = (XAbstractItemView*)receiver;
    (void)args;
    if (!view) return;
    XAbstractItemView_doItemsLayout(view);
}

/** @brief 委托被本视图引用的次数（视图级 + 行级表 + 列级表；对标 Qt
 *         QAbstractItemViewPrivate::delegateRefCount，
 *         qabstractitemview_p.h:285-303，只关心 0/1/≥2）。 */
static int xaiv_delegateRefCount(const XAbstractItemView* self,
                                 const void* delegate)
{
    int ref = 0;
    size_t i;
    size_t n;
    if (!self || !delegate) return 0;
    if (self->m_itemDelegate == delegate) ++ref;
    n = XVector_size_base(&self->m_rowDelegates);
    for (i = 0; i < n; ++i) {
        if (*(void**)XVector_at_base(&self->m_rowDelegates, i) == delegate) {
            ++ref;
            if (ref >= 2) return ref;
        }
    }
    n = XVector_size_base(&self->m_columnDelegates);
    for (i = 0; i < n; ++i) {
        if (*(void**)XVector_at_base(&self->m_columnDelegates, i) == delegate) {
            ++ref;
            if (ref >= 2) return ref;
        }
    }
    return ref;
}

/** @brief 摘链委托三信号（对标 Qt disconnectDelegate，
 *         qabstractitemview.cpp:239-246）。 */
static void xaiv_unwireDelegate(XAbstractItemView* self,
                                XItemDelegate* delegate)
{
    XObject* d;
    if (!self || !delegate) return;
    d = (XObject*)delegate;
    if (!d->m_signalSlot) return;
    XObject_disconnect(d, (size_t)XItemDelegate_commitData_signal,
                         (XObject*)self, xaiv_delegateCommitSlot);
    XObject_disconnect(d, (size_t)XItemDelegate_closeEditor_signal,
                         (XObject*)self, xaiv_delegateCloseSlot);
    XObject_disconnect(d, (size_t)XItemDelegate_sizeHintChanged_signal,
                         (XObject*)self, xaiv_delegateSizeHintSlot);
}

/** @brief 挂接委托编辑/尺寸信号到视图槽（对标 Qt connectDelegate，
 *         qabstractitemview.cpp:221-232）。Unique 保证编辑期重复调用
 *         （xaiv_wireDelegate 在 edit/openPersistentEditor 也调）不叠加。 */
static void xaiv_wireDelegate(XAbstractItemView* self,
                              XItemDelegate* delegate)
{
    XObject* d;
    if (!self || !delegate) return;
    d = (XObject*)delegate;
    XObject_connect(d, (size_t)XItemDelegate_commitData_signal,
                      (XObject*)self, xaiv_delegateCommitSlot,
                      (XConnectionType)(XConnectionType_Direct |
                                        XConnectionType_Unique));
    XObject_connect(d, (size_t)XItemDelegate_closeEditor_signal,
                      (XObject*)self, xaiv_delegateCloseSlot,
                      (XConnectionType)(XConnectionType_Direct |
                                        XConnectionType_Unique));
    /* Qt connectDelegate 的 sizeHintChanged 经
     * QMetaObject::invokeMethod(..., Qt::QueuedConnection)
     * （qabstractitemview.cpp:212-219）⇒ 延迟到事件循环，不在
     * sizeHint 内部同步重排（同步会递归测量：本批实锤 probe 4→8）。 */
    XObject_connect(d, (size_t)XItemDelegate_sizeHintChanged_signal,
                      (XObject*)self, xaiv_delegateSizeHintSlot,
                      (XConnectionType)(XConnectionType_Queued |
                                        XConnectionType_Unique));
}

/** @brief 提交核心：委托 setModelData → 模型 setData（commitData/
 *         closeEditor 提交分支共用；会话级幂等，同 Qt 提交一次性）。 */
static void xaiv_commitCore(XAbstractItemView* self)
{
    XItemDelegate* delegate;
    if (!self || !self->m_editor || self->m_editCommitted) return;
    delegate = xaiv_resolveDelegate(self, self->m_editRow, self->m_editCol);
    if (!delegate) return;
    XItemDelegate_setModelData_base(delegate, self->m_editor, self,
                               self->m_editRow, self->m_editCol);
    self->m_editCommitted = true;
}

/** @brief edit 虚槽的**基类缺省**（对标 QAbstractItemView::edit protected
 *         三参虚函数，qabstractitemview.h:263；Qt 缺省实现
 *         qabstractitemview.cpp:2754-2811）。
 *  @details 〔2026-11-25 G1c 提槽〕函数体自原两参公开函数原样搬入（逐条
 *           等价）。`trigger`/`event` 在本缺省里**不参与判定**：
 *           本库的 editTriggers 触发位门在**交互调用点先行**按位与过滤
 *           （mousePress CurrentChanged / mouseRelease SelectedClicked /
 *           mouseDoubleClick DoubleClicked / F2 EditKeyPressed / 可打印键
 *           AnyKeyPressed，见各调用点），程序化两参入口按 Qt 公共槽口径
 *           传 AllEditTriggers ⇒ 本缺省无论收到什么 trigger 都走同一条
 *           打开编辑器路径。**有界差异**：Qt 把触发位门放在
 *           `QAbstractItemViewPrivate::shouldEdit(trigger, index)`
 *           （qabstractitemview.cpp:2788），本库的 ShouldEdit 槽签名不含
 *           trigger（历史契约）⇒ 触发位门留在交互点；派生覆写可用
 *           trigger/event 做自己的定制，回落父类即得本条缺省行为。 */
static bool VXAbstractItemView_edit(XAbstractItemView* self, int row,
                                    int column, int trigger, XEvent* event)
{
    XAbstractItemModel* model;
    XItemDelegate* delegate;
    XWidget* editor;
    XRect rect;
    int buddyRow;
    int buddyCol;
    (void)trigger; /* 触发位门在交互调用点先行（见本函数头注「有界差异」）。 */
    (void)event;   /* 事件本缺省不消费（Qt 的 openEditor 转发事件属后续域）。 */
    if (!self || row < 0 || column < 0) return false;
    model = self->m_model;
    /* 〔view-root〕编辑界按**根下有效维度**（Qt isIndexValid 以根索引校验）。 */
    if (!model || row >= XAbstractItemView_rootRowCount(self) ||
        column >= XAbstractItemView_rootColumnCount(self))
        return false;
    /* [2026-11-24 V4] 伙伴索引（buddy）解析——Qt 的**编辑器打开路径**才是
     * buddy 的真实消费点（不是 dropEvent，见下方注）：
     *   ① `QAbstractItemView::edit` 的可编辑门用 **buddy**：
     *      `if (!d->shouldEdit(trigger, d->model->buddy(safeIndex)))
     *       return false;`（qabstractitemview.cpp:2794）；
     *   ② `QAbstractItemViewPrivate::openEditor` 对 buddy 取几何并以其
     *      建编辑器：`QModelIndex buddy = model->buddy(index);
     *      options.rect = q->visualRect(buddy); … editor(buddy, options);`
     *      （qabstractitemview.cpp:4657-4663）⇒ createEditor/setEditorData/
     *      updateEditorGeometry 的 index 都是 buddy；
     *   ③ 缺省 buddy 是**条目自身**（qabstractitemmodel.cpp:2487-2490
     *      `return index;`）⇒ 未覆写 buddy 的模型行为零变化。
     *   伙伴越界/无效 ⇒ 回落原索引（不让畸形伙伴把编辑整条断掉）。 */
    buddyRow = row;
    buddyCol = column;
    /* 〔view-root〕伙伴界按根下有效维度（编辑本就在根内，buddy 不得越根）。 */
    if (!XAbstractItemModel_buddy(model, row, column, &buddyRow, &buddyCol) ||
        buddyRow < 0 || buddyCol < 0 ||
        buddyRow >= XAbstractItemView_rootRowCount(self) ||
        buddyCol >= XAbstractItemView_rootColumnCount(self)) {
        buddyRow = row;
        buddyCol = column;
    }
    /* [2026-11-24 V5 收口] 持久编辑器短路——**先于** shouldEdit 门
     * （Qt qabstractitemview.cpp:2754-2769：`editorForIndex(index)` 命中
     * 且属持久会话时 `editor->setFocus(); return true;`，不再新建瞬时
     * 编辑器；:4390 的 hasEditor 门是同一根因的交互侧对称面）。
     * 修复前：对已开持久编辑器的格子双击/F2 会叠一个瞬时编辑器在
     * 持久编辑器上（终审 medium 发现，探针实证 lineedits 1→2）。 */
    {
        XWidget* const* pe = xaiv_persistentEditorSlot(self, row, column);
        if (pe && *pe) {
            XWidget_setFocus(*pe);
            XWidget_raise(*pe);
            return true;
        }
    }
    /* 同 Qt edit(index, AllEditTriggers, nullptr)（qabstractitemview.cpp:
     * 1231-1238 公共槽显式以 AllEditTriggers 调三参版；shouldEdit :4390-4391
     * `trigger == AllEditTriggers` 直接 force editing）——**程序化 edit
     * 不受 editTriggers 拦截**（K-51 定案对齐）：是否真开编辑器由
     * ShouldEdit（itemsEditable 总闸 ∪ 模型 flags ItemIsEditable，见
     * VXAbstractItemView_shouldEdit）决定，editTriggers 只管**交互触发**
     * （双击/单击/按键路径先按位与过滤后才调本入口）。2026-11-15 起
     * 移除旧版 `m_editTriggers == NoEditTriggers ⇒ false` 门禁，旧锁
     * xgui_demo_apitest_views.c 同款断言已按「救旧锁附 Qt 原文」改判。
     * 〔V4〕门禁按**伙伴索引**问（Qt :2794 原文）。 */
    {
        bool (*shouldEdit)(const XAbstractItemView*, int, int) =
            (bool (*)(const XAbstractItemView*, int, int))
            XVtableGetFunc(XClassGetVtable((XClass*)self),
                           EXAbstractItemView_ShouldEdit, void*);
        if (!shouldEdit || !shouldEdit(self, buddyRow, buddyCol)) return false;
    }
    /* 同格已在编辑：直接成功（同 Qt 重复 edit(index) 语义）。 */
    if (self->m_editor && self->m_editRow == buddyRow &&
        self->m_editCol == buddyCol)
        return true;
    /* 他格在编辑：先按提交分支收敛（同 Qt 单编辑器会话）。 */
    if (self->m_editor)
        XAbstractItemView_closeEditor(self, self->m_editor,
                                      XItemDelegateEndEditHint_NoHint);
    delegate = xaiv_resolveDelegate(self, buddyRow, buddyCol);
    if (!delegate) return false;
    xaiv_wireDelegate(self, delegate);
    editor = XItemDelegate_createEditor_base(delegate, self, buddyRow,
                                             buddyCol);
    if (!editor) return false;
    /* 〔2026-11-25 B1③ 接线〕编辑器 destroyed 信号 → EditorDestroyed 虚槽
     * （Qt 在创建编辑器处 connect，qabstractitemview.cpp:4488/4627）。 */
    xaiv_wireEditorDestroyed(self, editor);
    /* 先滚动保证目标格可见再取几何（滚动偏移影响 visualRect 坐标）。 */
    XAbstractItemView_scrollTo(self, buddyRow, buddyCol);
    if (!XAbstractItemView_visualRect_base(self, buddyRow, buddyCol, &rect) ||
        rect.width <= 0 || rect.height <= 0) {
        /* 条目不可见（隐藏行/列/空几何）：不开编辑器（同 Qt 不可见
         * 条目无条目矩形可布局）。 */
        XObject_deleteLater((XObject*)editor);
        return false;
    }
    XItemDelegate_setEditorData_base(delegate, editor, self, buddyRow, buddyCol);
    XItemDelegate_updateEditorGeometry_base(delegate, editor, &rect);
    /* 会话状态先于显示/授焦点登记（显示期间的同步焦点事件须能看到
     * 有效会话）。会话坐标 = 伙伴索引（同 Qt editorIndexHash 的 key）。 */
    self->m_editor = editor;
    self->m_editRow = buddyRow;
    self->m_editCol = buddyCol;
    self->m_editCommitted = false;
    self->m_editClosing = false;
    XWidget_show(editor);
    XWidget_raise(editor);
    XWidget_setFocus(editor);
    XWidget_update((XWidget*)self);
    return true;
}

/** @brief 三参编辑虚槽的公开分派入口：把**真实触发位与事件**送进
 *         `EXAbstractItemView_Edit` 虚槽（对标 Qt 受保护三参
 *         `edit(index, trigger, event)`，qabstractitemview.h:263；Qt 交互
 *         处理器直接调它，如 qabstractitemview.cpp:2007/2036/2065/
 *         2542/2566 一带）。
 *  @details 触发位的 `editTriggers` 门仍由调用点先行做（保持既有交互语义
 *           零变化）；本入口只负责「按虚槽分派、派生覆写可见真实 trigger/
 *           event」。`XEvent*` 是借用指针（调用期间有效，覆写不得存留）。
 *           命名照「虚函数入口只留 `_base`」定案（2026-11-14）。 */
bool XAbstractItemView_edit_base(XAbstractItemView* self, int row,
                                 int column, int trigger, XEvent* event)
{
    if (!self) return false;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_Edit, bool)) {
        return VXAbstractItemView_edit(self, row, column, trigger, event);
    }
    return XClassGetVirtualFunc(
        self, EXAbstractItemView_Edit,
        bool (*)(XAbstractItemView*, int, int, int, XEvent*))(
        self, row, column, trigger, event);
}

/** @brief 编辑公开入口（两参）：按虚槽 `EXAbstractItemView_Edit` 分派
 *         （对标 Qt 公共槽 `void edit(const QModelIndex&)`，
 *         qabstractitemview.h:209；Qt 实现以
 *         `edit(index, AllEditTriggers, nullptr)` 转调三参虚函数，
 *         qabstractitemview.cpp:1231-1238，委托调用在 :1236）。
 *  @details 〔2026-11-25 G1c 提槽〕此前只有本两参普通函数、三参虚函数在
 *           虚表里不存在 ⇒ 派生视图无法按 trigger/event 定制编辑决策。
 *           未绑虚表或槽未注册时回落基类缺省 `VXAbstractItemView_edit`
 *           （原实现）。 */
bool XAbstractItemView_edit(XAbstractItemView* self, int row, int column)
{
    return XAbstractItemView_edit_base(
        self, row, column, (int)XAbstractItemViewEditTrigger_AllEditTriggers,
        NULL);
}

bool XAbstractItemView_isEditing(const XAbstractItemView* self)
{ return self && self->m_editor != NULL; }

/** @brief 反查持久编辑器归属格（编辑器→(row,col)）。
 *  @param self   目标视图（可空）。
 *  @param editor 编辑器控件（可空）。
 *  @param outRow 输出行（可空；未命中置 -1）。
 *  @param outCol 输出列（可空；未命中置 -1）。
 *  @return 命中返回 true；否则 false（输出 -1）。
 *  @note 线性扫描（持久编辑器数量 = 打开格数，实际使用是个位数量级；
 *        与 Qt 的 indexEditorHash 哈希表是复杂度差异，语义同一）。
 */
static bool xaiv_persistentCellOfEditor(const XAbstractItemView* self,
                                        const XWidget* editor,
                                        int* outRow, int* outCol)
{
    int rows;
    int cols;
    int r;
    int c;
    if (outRow) *outRow = -1;
    if (outCol) *outCol = -1;
    if (!self || !editor || self->m_persistentCols <= 0) return false;
    rows = self->m_persistentRows;
    cols = self->m_persistentCols;
    for (r = 0; r < rows; ++r) {
        for (c = 0; c < cols; ++c) {
            XWidget* const* slot = xaiv_persistentEditorSlot(self, r, c);
            if (slot && *slot == editor) {
                if (outRow) *outRow = r;
                if (outCol) *outCol = c;
                return true;
            }
        }
    }
    return false;
}

/** @brief commitData 虚槽的**基类缺省**（对标 QAbstractItemView::commitData
 *         的 Qt 缺省，qabstractitemview.h:231；qabstractitemview.cpp:3031）。
 *  @details 〔2026-11-25 A1 提槽〕函数体自原公开入口原样搬入（逐条等价）；
 *           公开入口 `XAbstractItemView_commitData` 改为经
 *           EXAbstractItemView_CommitData 槽分派、未绑虚表时回落本函数。 */
static void VXAbstractItemView_commitData(XAbstractItemView* self,
                                          XWidget* editor)
{
    int row;
    int col;
    if (!self || !editor) return;
    /* 持久编辑器（非当前临时会话）：按归属格提交（Qt 的 commitData 对
     * 任何登记过的编辑器都按 editorIndexHash 的 index 落库）。 */
    if (self->m_editor != editor) {
        if (xaiv_persistentCellOfEditor(self, editor, &row, &col)) {
            XItemDelegate* delegate = xaiv_resolveDelegate(self, row, col);
            if (delegate && self->m_model &&
                XAbstractItemModel_hasIndex(self->m_model, row, col))
                XItemDelegate_setModelData_base(delegate, editor, self, row,
                                                col);
        }
        return;
    }
    xaiv_commitCore(self);
}

/** @brief 提交编辑器数据公开入口：按虚槽分派（对标 qabstractitemview.h:231
 *         的 commitData 公开槽；派生可覆写）。
 *  @details 〔2026-11-25 A1 提槽〕保留原公开名；未绑虚表或槽未注册时回落
 *           基类缺省 `VXAbstractItemView_commitData`（原实现）。 */
void XAbstractItemView_commitData(XAbstractItemView* self, XWidget* editor)
{
    if (!self) return;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_CommitData, bool)) {
        VXAbstractItemView_commitData(self, editor); /* 槽未注册：退回原实现。 */
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_CommitData,
                         void (*)(XAbstractItemView*, XWidget*))(self, editor);
}

/** @brief closeEditor 的模型缓存提示（Qt qabstractitemview.cpp:3014-3020
 *         EndEditHint switch：`case SubmitModelCache: d->model->submit();
 *         break; case RevertModelCache: d->model->revert(); break;`）。
 *  @details 〔2026-12-10 L4636〕Qt 的 EndEditHint 处理在 `if (editor)` 的
 *           isPersistent 判定**之外**（:2990-3023）⇒ 持久编辑器同样落
 *           submit/revert；此前本库只有瞬时分支持行（持久分支提前 return），
 *           closePersistentEditor 关当前索引经本槽时模型 revert 缺席。 */
static void xaiv_notifyModelCacheHint(XAbstractItemView* self, int hint)
{
    if (!self || !self->m_model) return;
    if (hint == XItemDelegateEndEditHint_SubmitModelCache)
        XAbstractItemModel_submit(self->m_model);
    else if (hint == XItemDelegateEndEditHint_RevertModelCache)
        XAbstractItemModel_revert(self->m_model);
}

/** @brief closeEditor 虚槽的**基类缺省**（对标 QAbstractItemView::closeEditor
 *         的 Qt 缺省，qabstractitemview.h:230；qabstractitemview.cpp:2938）。
 *  @details 〔2026-11-25 A1 提槽〕函数体自原公开入口原样搬入（逐条等价）；
 *           公开入口 `XAbstractItemView_closeEditor` 改为经
 *           EXAbstractItemView_CloseEditor 槽分派、未绑虚表时回落本函数。 */
static void VXAbstractItemView_closeEditor(XAbstractItemView* self,
                                           XWidget* editor, int hint)
{
    bool submit;
    if (!self || !editor) return;
    if (self->m_editor != editor) {
        /* 持久编辑器：提交/放弃后**保持打开**（Qt 6.8.3
         * qabstractitemview.cpp:2938-2978 `closeEditor`：`isPersistent`
         * 分支不 removeEditor/releaseEditor，只把焦点交还视图）。
         * 此前无差别销毁 ⇒ 持久编辑器按 Return 提交一次就消失（与
         * 「持久」语义相反）。销毁只走 closePersistentEditor。 */
        int row;
        int col;
        XItemDelegate* delegate;
        if (!xaiv_persistentCellOfEditor(self, editor, &row, &col)) return;
        delegate = xaiv_resolveDelegate(self, row, col);
        if (hint == XItemDelegateEndEditHint_RevertModelCache) {
            /* 放弃：按模型现值重载编辑器文本（丢弃用户未提交输入）。 */
            if (delegate)
                XItemDelegate_setEditorData_base(delegate, editor, self, row,
                                                 col);
        } else if (delegate && self->m_model &&
                   XAbstractItemModel_hasIndex(self->m_model, row, col)) {
            /* 提交：落模型（commitData 已提交过则幂等重写同值）。 */
            XItemDelegate_setModelData_base(delegate, editor, self, row, col);
        }
        /* 焦点交还视图（Qt 同分支：hadFocus ⇒ setFocus）。 */
        XWidget_setFocus((XWidget*)self);
        XWidget_update((XWidget*)self);
        /* 〔2026-12-10 L4636〕模型缓存提示同瞬时分支持行（Qt 的 EndEditHint
         * 在 isPersistent 之外，:2990-3023）——closePersistentEditor 关当前
         * 索引经此落 model->revert()。 */
        xaiv_notifyModelCacheHint(self, hint);
        return;
    }
    if (self->m_editor != editor) return;
    /* 两分支（对齐 Qt）：RevertModelCache=放弃（不写模型）；其余提示
     * 为提交分支（尚未提交时先落库再关闭）。 */
    submit = (hint != XItemDelegateEndEditHint_RevertModelCache);
    /* 关闭门禁：抑制隐藏/延迟析构编辑器引发的失焦回调重入。 */
    self->m_editClosing = true;
    if (submit && !self->m_editCommitted) xaiv_commitCore(self);
    XWidget_hide(editor);
    /* 延迟析构（对标 Qt releaseEditor 的 deleteLater）：编辑器可能仍
     * 处于自身按键回调栈内，立即析构有悬空风险。 */
    XObject_deleteLater((XObject*)editor);
    self->m_editor = NULL;
    self->m_editRow = -1;
    self->m_editCol = -1;
    self->m_editCommitted = false;
    self->m_editClosing = false;
    XWidget_update((XWidget*)self);
    /* 编辑链提示（对标 Qt closeEditor 的 EditNextItem/EditPreviousItem
     * 处理）：移动当前项并按需重开编辑（Tab 逐格编辑链）。 */
    if (submit &&
        (hint == XItemDelegateEndEditHint_EditNextItem ||
         hint == XItemDelegateEndEditHint_EditPreviousItem)) {
        XAbstractItemModel* model = self->m_model;
        int row = self->m_currentRow +
                  (hint == XItemDelegateEndEditHint_EditNextItem ? 1 : -1);
        int col = self->m_currentColumn;
        /* 〔view-root〕编辑链落点在根下有效维度内（Qt 同以根索引界）。 */
        if (model && col >= 0 &&
            col < XAbstractItemView_rootColumnCount(self) &&
            row >= 0 && row < XAbstractItemView_rootRowCount(self)) {
            XAbstractItemView_setCurrentIndex(self, row, col);
            if (self->m_itemsEditable)
                XAbstractItemView_edit(self, row, col);
        }
    }
    /* 模型缓存提示（对标 Qt QAbstractItemView::closeEditor 的
     * SubmitModelCache / RevertModelCache 分支，qabstractitemview.cpp:
     * 3014-3020：`case SubmitModelCache: d->model->submit(); break;
     *       case RevertModelCache: d->model->revert(); break;`）。
     * 〔2026-11-21 接线〕此前这两条分支**完全没有** ⇒ 派生模型覆写
     * submit/revert 也永远不会被调用（矩阵 §2 记为「零生产消费端」）。
     * 注：本库的 closeEditor 已自行处理「提交编辑器数据 vs 放弃」
     * （`submit` 局部量 → xaiv_commitCore），这里只补 Qt 的模型级通知。
     * 〔2026-12-10 L4636〕提示体抽成 xaiv_notifyModelCacheHint，持久分支
     * （上方）同样转发——Qt 的 EndEditHint 处理对持久编辑器同样生效。 */
    xaiv_notifyModelCacheHint(self, hint);
}

/** @brief 关闭编辑器公开入口：按虚槽分派（对标 qabstractitemview.h:230 的
 *         closeEditor 公开槽；派生可覆写）。
 *  @details 〔2026-11-25 A1 提槽〕保留原公开名；未绑虚表或槽未注册时回落
 *           基类缺省 `VXAbstractItemView_closeEditor`（原实现）。 */
void XAbstractItemView_closeEditor(XAbstractItemView* self, XWidget* editor,
                                   int hint)
{
    if (!self) return;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_CloseEditor, bool)) {
        VXAbstractItemView_closeEditor(self, editor, hint); /* 槽未注册：退原实现。 */
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_CloseEditor,
                         void (*)(XAbstractItemView*, XWidget*, int))(
        self, editor, hint);
}

void XAbstractItemView_setItemsEditable(XAbstractItemView* self,
                                        bool editable)
{ if (self) self->m_itemsEditable = editable; }

bool XAbstractItemView_itemsEditable(const XAbstractItemView* self)
{ return self ? self->m_itemsEditable : false; }

/* ==================== 委托（不透明承载） ==================== */

void XAbstractItemView_setItemDelegate(XAbstractItemView* self,
                                       void* delegate)
{
    void* old;
    if (!self || self->m_itemDelegate == delegate) return;
    /* 〔2026-12-11 VIEW delegate〕对标 Qt QAbstractItemView::setItemDelegate
     * （qabstractitemview.cpp:856-874）：旧委托引用计数归 0 ⇒ 摘三信号；
     * 新委托首次被本视图引用 ⇒ 挂三信号（commitData/closeEditor → 视图槽，
     * sizeHintChanged → doItemsLayout）。NULL 作为"清除视图级委托"照常
     * 收下，**不懒建编辑委托**（懒建只在 xaiv_resolveDelegate 的编辑路径）。 */
    old = self->m_itemDelegate;
    if (old && xaiv_delegateRefCount(self, old) == 1)
        xaiv_unwireDelegate(self, (XItemDelegate*)old);
    self->m_itemDelegate = delegate;
    if (delegate && xaiv_delegateRefCount(self, delegate) == 1)
        xaiv_wireDelegate(self, (XItemDelegate*)delegate);
    XWidget_update((XWidget*)self);
    /* Qt :873 是 doDelayedItemsLayout()（延迟到事件循环），**不是**同步
     * 重排；同步会把「设委托」变成一次立即全量测量（本批实测探针
     * 4→8）。X 无独立延迟队列，交给下一次布局访问惰性重算。 */
}

void* XAbstractItemView_itemDelegate(const XAbstractItemView* self)
{ return self ? self->m_itemDelegate : NULL; }

/* ==================== 行/列级委托（不透明承载） ==================== */

/**
 * @brief 按需扩容委托指针表使 index 可直接寻址（只增不减；新增槽位由
 *        XVector resize 补 NULL，保留旧内容）。
 *
 * @param table 委托指针向量。
 * @param index 需可写的下标（需 >=0）。
 * @return 已满足或扩容成功返回 true；参数非法或分配失败返回 false
 *         （失败时不改动旧表内容）。
 */
static bool xaiv_delegateEnsure(XVector* table, int index)
{
    if (index < 0) return false;
    if ((size_t)index < XVector_size_base(table)) return true;
    return XVector_resize_base(table, (size_t)index + 1);
}

void XAbstractItemView_setItemDelegateForColumn(XAbstractItemView* self,
                                                int column, void* delegate)
{
    void** slot;
    if (!self || column < 0) return;
    if (!xaiv_delegateEnsure(&self->m_columnDelegates, column)) return;
    slot = (void**)XVector_at_base(&self->m_columnDelegates, column);
    if (*slot == delegate) return;
    /* 〔2026-12-11 VIEW delegate〕同 setItemDelegate 的引用计数摘挂
     * （对标 Qt setItemDelegateForColumn，qabstractitemview.cpp:987-1005）。 */
    if (*slot && xaiv_delegateRefCount(self, *slot) == 1)
        xaiv_unwireDelegate(self, (XItemDelegate*)*slot);
    *slot = delegate;
    if (delegate && xaiv_delegateRefCount(self, delegate) == 1)
        xaiv_wireDelegate(self, (XItemDelegate*)delegate);
    XWidget_update((XWidget*)self);
    /* 同 setItemDelegate：Qt doDelayedItemsLayout 延迟到事件循环。 */
}

void* XAbstractItemView_itemDelegateForColumn(const XAbstractItemView* self,
                                              int column)
{
    if (!self || column < 0) return NULL;
    if ((size_t)column >= XVector_size_base(&self->m_columnDelegates))
        return NULL;
    return *(void**)XVector_at_base(&self->m_columnDelegates, column);
}

void XAbstractItemView_setItemDelegateForRow(XAbstractItemView* self,
                                             int row, void* delegate)
{
    void** slot;
    if (!self || row < 0) return;
    if (!xaiv_delegateEnsure(&self->m_rowDelegates, row)) return;
    slot = (void**)XVector_at_base(&self->m_rowDelegates, row);
    if (*slot == delegate) return;
    /* 行级优先于列级（同 Qt itemDelegate(index) 解析顺序）；引用计数摘挂
     * 同列级（对标 Qt setItemDelegateForRow，qabstractitemview.cpp:935-953）。 */
    if (*slot && xaiv_delegateRefCount(self, *slot) == 1)
        xaiv_unwireDelegate(self, (XItemDelegate*)*slot);
    *slot = delegate;
    if (delegate && xaiv_delegateRefCount(self, delegate) == 1)
        xaiv_wireDelegate(self, (XItemDelegate*)delegate);
    XWidget_update((XWidget*)self);
    /* 同 setItemDelegate：Qt doDelayedItemsLayout 延迟到事件循环。 */
}

void* XAbstractItemView_itemDelegateForRow(const XAbstractItemView* self,
                                           int row)
{
    if (!self || row < 0) return NULL;
    if ((size_t)row >= XVector_size_base(&self->m_rowDelegates)) return NULL;
    return *(void**)XVector_at_base(&self->m_rowDelegates, row);
}

/** @brief itemDelegateForIndex 虚槽的**基类缺省**（对标 QAbstractItemView::
 *         itemDelegateForIndex virtual const，qabstractitemview.h:198；
 *         Qt 缺省 qabstractitemview.cpp:1034-1038 = 行级 → 列级 → 默认；
 *         私有解析在 qabstractitemview_p.h:437-449）。
 *  @details 〔2026-11-25 G1a① 提槽〕函数体自原普通函数原样搬入（逐条
 *           等价）；解析优先级同 Qt itemDelegate(index)：行级 → 列级 →
 *           默认；行/列号 <0 时行/列级查询内部返回 NULL，自然回落下一层级。 */
static void* VXAbstractItemView_itemDelegateForIndex(
    const XAbstractItemView* self, int row, int col)
{
    void* delegate;
    if (!self) return NULL;
    delegate = XAbstractItemView_itemDelegateForRow(self, row);
    if (delegate) return delegate;
    delegate = XAbstractItemView_itemDelegateForColumn(self, col);
    if (delegate) return delegate;
    return self->m_itemDelegate;
}

/** @brief 综合解析条目委托公开入口：按虚槽
 *         `EXAbstractItemView_ItemDelegateForIndex` 分派（对标 Qt 的
 *         `virtual QAbstractItemDelegate *itemDelegateForIndex(...) const`，
 *         qabstractitemview.h:198；派生可覆写）。
 *  @details 〔2026-11-25 G1a① 提槽〕此前是普通函数、不在虚表 ⇒ 派生视图
 *           无法按自身口径改写委托解析。未绑虚表或槽未注册时回落基类
 *           缺省 `VXAbstractItemView_itemDelegateForIndex`（原实现）。 */
void* XAbstractItemView_itemDelegateForIndex(const XAbstractItemView* self,
                                             int row, int col)
{
    if (!self) return NULL;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_ItemDelegateForIndex,
                              bool)) {
        return VXAbstractItemView_itemDelegateForIndex(self, row, col);
    }
    return XClassGetVirtualFunc(
        self, EXAbstractItemView_ItemDelegateForIndex,
        void* (*)(const XAbstractItemView*, int, int))(self, row, col);
}

XItemDelegate* XAbstractItemView_resolveDelegate(XAbstractItemView* self,
                                                 int row, int col)
{
    /* 编辑器创建路径的委托解析入口：行级 → 列级 → 视图默认委托 →
     * 懒创建内建默认委托。返回 NULL 仅当 self 为 NULL。
     * （绘制面是否也用它由各派生视图 paintEvent 自行决定，本基类不绘制条目。） */
    return xaiv_resolveDelegate(self, row, col);
}

/* ==================== 平行表（持久编辑器标记 / 条目控件指针） ==================== */

/**
 * @brief 按需扩容行主序扁平平行表至 rows x cols（只增不减，保留旧内容）。
 *
 *        目标尺寸不大于当前尺寸时为空操作；否则经 XVector 扩容（新增
 *        区域补零），列数变化改变行距时从尾行向前逐元素搬到新行距位置
 *        （同行槽位整体右移、源槽位必在已写目标槽位之前，原地搬移安全；
 *        0 行为无位移）。搬移经 XMemmove：单元素源/目标可重叠。
 *
 * @param table 平行表向量。
 * @param curRows 当前逻辑行数（出/入参）。
 * @param curCols 当前逻辑列数（出/入参）。
 * @param rows 目标行数（需 >=1）。
 * @param cols 目标列数（需 >=1）。
 * @param elemSize 单元素字节数。
 * @return 已满足或扩容成功返回 true；参数非法或分配失败返回 false
 *         （失败时不改动旧表与逻辑维度）。
 */
static bool xaiv_tableEnsure(XVector* table, int* curRows, int* curCols,
                             int rows, int cols, size_t elemSize)
{
    char* base;
    int newRows;
    int newCols;
    size_t r;
    size_t c;
    size_t oldCols;
    if (rows <= *curRows && cols <= *curCols) return true;
    if (rows <= 0 || cols <= 0) return false;
    newRows = rows > *curRows ? rows : *curRows;
    newCols = cols > *curCols ? cols : *curCols;
    if (!XVector_resize_base(table, (size_t)newRows * (size_t)newCols))
        return false;
    if (*curRows > 0 && *curCols > 0 && newCols != *curCols) {
        base = (char*)XVector_at_base(table, 0);
        oldCols = (size_t)*curCols;
        for (r = (size_t)*curRows; r-- > 0; ) {
            for (c = oldCols; c-- > 0; ) {
                XMemmove(base + (r * (size_t)newCols + c) * elemSize,
                         base + (r * oldCols + c) * elemSize, elemSize);
            }
        }
    }
    *curRows = newRows;
    *curCols = newCols;
    return true;
}

/** @brief 清空编辑器打开标记与静态条目控件标记（内容全部置 false；容量保留复用）。
 *  @note 编辑器/条目控件本体的收回由 xaiv_persistentCloseAll 负责（本函数
 *        只清两张 bool 平行表）。 */
static void xaiv_persistentResetTable(XAbstractItemView* self)
{
    size_t n;
    size_t ns;
    if (!self) return;
    n = XVector_size_base(&self->m_persistentFlags);
    if (n > 0) {
        XMemset(XVector_at_base(&self->m_persistentFlags, 0), 0,
                n * sizeof(bool));
    }
    ns = XVector_size_base(&self->m_persistentStatics);
    if (ns > 0) {
        XMemset(XVector_at_base(&self->m_persistentStatics, 0), 0,
                ns * sizeof(bool));
    }
}

/** @brief 收回**全部**持久编辑器（逐格提交/放弃 + 委托 destroyEditor +
 *        清标记与控件槽），保留表容量。
 *
 *  @details 生命周期收口三处共用：① reset（submit=false：模型重建后旧坐标
 *           失效，提交无意义，对标 Qt reset 的收回）；② setModel / 析构
 *           （submit=false，Qt setModel 关闭全部编辑器）；③ 可扩展的显式
 *           全关路径。逐格 delegate 走 resolveDelegate（行级→列级→视图级→
 *           内建缺省），与打开路径同源。
 *
 *  @param self   目标视图（NULL 空操作）。
 *  @param submit true=提交（委托 setModelData 写模型）；false=放弃（不写）。
 */
static void xaiv_persistentCloseAll(XAbstractItemView* self, bool submit)
{
    size_t n;
    size_t i;
    if (!self) return;
    n = XContainer_size_base((const XContainer*)&self->m_persistentEditors);
    for (i = 0; i < n; ++i) {
        XWidget** slot =
            (XWidget**)XVector_at_base(&self->m_persistentEditors, i);
        XWidget* editor;
        XItemDelegate* delegate;
        bool isStatic = false;
        int row;
        int col;
        if (!slot || !*slot) continue;
        editor = *slot;
        row = self->m_persistentCols > 0
                  ? (int)(i / (size_t)self->m_persistentCols) : -1;
        col = self->m_persistentCols > 0
                  ? (int)(i % (size_t)self->m_persistentCols) : -1;
        *slot = NULL;
        if (row >= 0 && col >= 0 && row < self->m_persistentRows &&
            col < self->m_persistentCols) {
            bool* flag = (bool*)XVector_at_base(
                &self->m_persistentFlags,
                (int64_t)row * self->m_persistentCols + col);
            bool* staticFlag = xaiv_persistentStaticSlotForWrite(self, row, col);
            if (flag) *flag = false;
            isStatic = (staticFlag && *staticFlag) ? true : false;
            if (staticFlag) *staticFlag = false;
        }
        delegate = (row >= 0 && col >= 0)
                       ? xaiv_resolveDelegate(self, row, col) : NULL;
        if (!delegate) {
            /* 无委托可依（模型已卸）：直接延迟销毁，仍属视图拥有的子控件。 */
            XObject_deleteLater((XObject*)editor);
            continue;
        }
        /* 静态条目控件（setIndexWidget）不是条目编辑器 ⇒ **不写模型**
         * （Qt releaseEditor 对 isStatic 条目不 setModelData）。 */
        if (!isStatic && submit && self->m_model && row >= 0 && col >= 0 &&
            XAbstractItemModel_hasIndex(self->m_model, row, col))
            XItemDelegate_setModelData_base(delegate, editor, self, row, col);
        /* 先隐藏再销毁（对标 Qt QAbstractItemViewPrivate::releaseEditor 的
         * `editor->hide(); editor->deleteLater();`）：延迟删除期间控件
         * 不得还挂在视口上可见/可被 findChild 当成"现役编辑器"。 */
        XWidget_hide(editor);
        XItemDelegate_destroyEditor_base(delegate, editor);
    }
}

/** @brief 单格收回编辑器/条目控件（对标 Qt updateEditorGeometries 的
 *         editorsToRelease 分支：`indexEditorHash.remove` +
 *         `editorIndexHash.erase` + `releaseEditor`，qabstractitemview.cpp:
 *         2858-2866）。
 *
 *  @details 顺序与 xaiv_persistentCloseAll 的单格路径逐条一致：清控件槽、
 *           打开标记与静态标记 → 解析委托 → hide → destroyEditor（无委托
 *           可依时 deleteLater）。**不写回模型**（Qt releaseEditor 不做
 *           setModelData）；收回后 `isPersistentEditorOpen` 因控件槽已空而
 *           立即为 false（Qt editorIndexHash 已摘除，:3276-3280）。
 *           setIndexWidget 的条目控件同表 ⇒ 索引失效时与持久编辑器**同一条
 *           收回路径**（Qt editorsToRelease 对两者一视同仁）。
 *
 *  @note 与「索引有效但 visualRect 无效」区分：后者只在视图上隐藏，控件
 *        仍属打开态（Qt editorsToHide，:2864），行/列回到界内即恢复显示。
 *
 *  @param self 目标视图（NULL 空操作）。 @param row/@col 编辑器表坐标。
 */
static void xaiv_persistentReleaseCell(XAbstractItemView* self, int row, int col)
{
    XWidget** editorSlot;
    XWidget* editor;
    XItemDelegate* delegate;
    bool* flag;
    bool* staticFlag;
    if (!self || row < 0 || col < 0) return;
    if (row >= self->m_persistentRows || col >= self->m_persistentCols) return;
    editorSlot = xaiv_persistentEditorSlotForWrite(self, row, col);
    editor = editorSlot ? *editorSlot : NULL;
    if (!editor) return;
    *editorSlot = NULL;
    flag = (bool*)XVector_at_base(&self->m_persistentFlags,
                                  (int64_t)row * self->m_persistentCols + col);
    if (flag) *flag = false;
    staticFlag = xaiv_persistentStaticSlotForWrite(self, row, col);
    if (staticFlag) *staticFlag = false;
    delegate = xaiv_resolveDelegate(self, row, col);
    if (!delegate) {
        /* 无委托可依（模型已卸）：直接延迟销毁，仍属视图拥有的子控件。 */
        XObject_deleteLater((XObject*)editor);
        return;
    }
    /* 先隐藏再销毁（同 releaseEditor：hide + deleteLater）。 */
    XWidget_hide(editor);
    XItemDelegate_destroyEditor_base(delegate, editor);
}

/** @brief 释放编辑器标记/控件/静态标记三表并归零逻辑维度（setModel 行/列
 *         变化入口与析构同步）。
 *  @note 先收回编辑器/条目控件本体（放弃提交：换模型/析构时旧坐标失效），
 *        再清表。 */
static void xaiv_persistentRelease(XAbstractItemView* self)
{
    if (!self) return;
    xaiv_persistentCloseAll(self, false);
    XContainer_clear_base((XContainer*)&self->m_persistentFlags);
    XContainer_clear_base((XContainer*)&self->m_persistentEditors);
    XContainer_clear_base((XContainer*)&self->m_persistentStatics);
    self->m_persistentRows = 0;
    self->m_persistentCols = 0;
}

/** @brief 释放行/列级委托指针表（仅析构同步；行/列级委托
 *         不随 setModel 失效，同 Qt 跨模型保留）。 */
static void xaiv_delegateRelease(XAbstractItemView* self)
{
    XVector_clear_base(&self->m_columnDelegates);
    XVector_clear_base(&self->m_rowDelegates);
}

/* ==================== role 叠加存储（对标 model data(role) 的非文本维度） ==================== */

/** @brief 清空 role 叠加存储并归零逻辑维度（setModel 行/列变化入口与析构同步）。 */
static void xaiv_roleRelease(XAbstractItemView* self)
{
    XVector_clear_base(&self->m_roleTable);
    self->m_roleRows = 0;
    self->m_roleCols = 0;
}

/** @brief 只读定位单格 role 条目（未使用、越界或 self 为空返回 NULL）。 */
static const XAivRoleEntry* xaiv_roleEntry(const XAbstractItemView* self,
                                           int row, int col)
{
    if (!self || row < 0 || col < 0 ||
        row >= self->m_roleRows || col >= self->m_roleCols)
        return NULL;
    return (const XAivRoleEntry*)XVector_at_base(
        &self->m_roleTable, (int64_t)row * self->m_roleCols + col);
}

/** @brief 定位（按需扩容）单格 role 条目；写入口专用。
 *  @note  [drawCheck 2026-11-29] 扩容产生的新槽位**必须显式初始化**：
 *         `XAivRoleEntry` 的 CheckState 语义是「-1=未设置、0=显式未勾」
 *         （`XAbstractItemView_itemCheckState` 的 -1 口径；视图绘制按
 *         `itemCheckState >= 0` 置 `HasCheckIndicator`）。XVector 扩容
 *         只补零 ⇒ 新建槽位的 m_checkState==0 会被读成「显式未勾」⇒
 *         只要调用过 setItemDecoration/setItemTextAlignment/setItemFont
 *         之类（它们都经本入口建表），该格就会冒出**未勾选指示器**并把
 *         装饰/文本整体右移（XTableView.selectedRowDecorationAreaUsesHighlight
 *         实测：取样点落在勾选框底上变 Base；Qt 以 CheckStateRole 的
 *         invalid/null 判无指示器，本库以 -1 承载同一语义）。新扩槽位
 *         一律清零后置 m_checkState=-1（其余字段的 0/NULL 本就是「未设
 *         置」的规范值）。 */
static XAivRoleEntry* xaiv_roleEntryForWrite(XAbstractItemView* self,
                                             int row, int col)
{
    int oldRows;
    int oldCols;
    if (!self || row < 0 || col < 0) return NULL;
    oldRows = self->m_roleRows;
    oldCols = self->m_roleCols;
    if (!xaiv_tableEnsure(&self->m_roleTable, &self->m_roleRows,
                          &self->m_roleCols,
                          row + 1, col + 1, sizeof(XAivRoleEntry)))
        return NULL;
    if (self->m_roleRows != oldRows || self->m_roleCols != oldCols) {
        int r;
        int newCols = self->m_roleCols;
        for (r = 0; r < self->m_roleRows; ++r) {
            /* 既有行的既有列是搬移过来的有效条目，不得重写；新增列
               （列扩容）与新增行（行扩容）才是本次新建的槽位。 */
            int c = (r < oldRows) ? oldCols : 0;
            for (; c < newCols; ++c) {
                XAivRoleEntry* entry = (XAivRoleEntry*)XVector_at_base(
                    &self->m_roleTable, (int64_t)r * newCols + c);
                if (!entry) continue;
                XMemset(entry, 0, sizeof(*entry));
                entry->m_checkState = -1;
            }
        }
    }
    return (XAivRoleEntry*)XVector_at_base(
        &self->m_roleTable, (int64_t)row * self->m_roleCols + col);
}

const char* XAbstractItemView_itemText(const XAbstractItemView* self,
                                       int row, int col, int role)
{
    const XString* s;
    if (!self) return "";
    /* 文本 role 走模型文本通路（基类平铺模型单文本承载，Display/Edit
     * 同通道，同 Qt 默认模型两 role 同值语义）；其余 role 非文本。
       〔2026-12-05 SP-03〕经根→子行助手取索引后按 internalId 读角色，
       根下子行号不与顶层重合时不再取错格。 */
    if (role != XItemDataRole_DisplayRole && role != XItemDataRole_EditRole)
        return "";
    s = XAbstractItemView_itemDataAt(self, row, col, role);
    return s ? XString_toUtf8(s) : "";
}

bool XAbstractItemView_setItemText(XAbstractItemView* self, int row, int col,
                                   int role, const char* text)
{
    XModelIndex idx;
    XString* tmp = NULL;
    bool ok;
    if (!self || !self->m_model) return false;
    if (role != XItemDataRole_DisplayRole && role != XItemDataRole_EditRole)
        return false;
    /* 〔2026-12-05 SP-03〕写回同样经根→子行助手解析索引（Qt
       setData(index, value, role)），根下子行/平铺叶子根 fail-closed。 */
    idx = XAbstractItemView_indexForRow(self, row, col);
    if (!XModelIndex_isValid(&idx)) return false;
    if (text) {
        tmp = XString_create_utf8(text);
        if (!tmp) return false;
    }
    ok = XAbstractItemModel_setDataRoleIndex(self->m_model, &idx, role, tmp);
    if (tmp) XClassDelete((XClass*)tmp);
    return ok;
}

int XAbstractItemView_itemCheckState(const XAbstractItemView* self,
                                     int row, int col)
{
    const XAivRoleEntry* entry = xaiv_roleEntry(self, row, col);
    return entry ? entry->m_checkState : -1;
}

void XAbstractItemView_setItemCheckState(XAbstractItemView* self,
                                         int row, int col, int state)
{
    XAivRoleEntry* entry = xaiv_roleEntryForWrite(self, row, col);
    if (!entry) return;
    if (state < 0 || state > XItemCheckState_Checked) state = -1;
    if (entry->m_checkState == state) return;
    entry->m_checkState = state;
    XWidget_update((XWidget*)self);
}

int XAbstractItemView_itemTextAlignment(const XAbstractItemView* self,
                                        int row, int col)
{
    const XAivRoleEntry* entry = xaiv_roleEntry(self, row, col);
    return entry ? entry->m_alignment : 0;
}

void XAbstractItemView_setItemTextAlignment(XAbstractItemView* self,
                                            int row, int col, int alignment)
{
    XAivRoleEntry* entry = xaiv_roleEntryForWrite(self, row, col);
    if (!entry) return;
    if (entry->m_alignment == alignment) return;
    entry->m_alignment = alignment;
    XWidget_update((XWidget*)self);
}

const XFont* XAbstractItemView_itemFont(const XAbstractItemView* self,
                                        int row, int col)
{
    const XAivRoleEntry* entry = xaiv_roleEntry(self, row, col);
    return entry ? entry->m_font : NULL;
}

void XAbstractItemView_setItemFont(XAbstractItemView* self, int row, int col,
                                   const XFont* font)
{
    XAivRoleEntry* entry = xaiv_roleEntryForWrite(self, row, col);
    if (!entry) return;
    if (entry->m_font == font) return;
    entry->m_font = font; /* 借用承载：生命周期归调用方（对标 role 变体）。 */
    XWidget_update((XWidget*)self);
}

const void* XAbstractItemView_itemDecoration(const XAbstractItemView* self,
                                             int row, int col)
{
    const XAivRoleEntry* entry = xaiv_roleEntry(self, row, col);
    return entry ? entry->m_decoration : NULL;
}

void XAbstractItemView_setItemDecoration(XAbstractItemView* self, int row,
                                         int col, const void* decoration)
{
    XAivRoleEntry* entry = xaiv_roleEntryForWrite(self, row, col);
    if (!entry) return;
    if (entry->m_decoration == decoration) return;
    entry->m_decoration = decoration; /* 借用承载（通常为 XImage*）。 */
    XWidget_update((XWidget*)self);
}

/** @brief 取持久编辑器控件槽（只读定位；越界/未用返回 NULL）。
 *  @details 与 m_persistentFlags 同维度（openPersistentEditor 同步 ensure
 *           两张表）；m_persistentCols==0 时表未建立。 */
static XWidget* const* xaiv_persistentEditorSlot(const XAbstractItemView* self,
                                                 int row, int col)
{
    if (!self || self->m_persistentCols <= 0 || row < 0 || col < 0)
        return NULL;
    if (row >= self->m_persistentRows || col >= self->m_persistentCols)
        return NULL;
    return (XWidget* const*)XVector_at_base(
        &self->m_persistentEditors,
        (int64_t)row * self->m_persistentCols + col);
}

/** @brief 取持久编辑器控件槽（可写定位；不扩容）。
 *  @param self 目标视图（可空）。
 *  @param row  行号。 @param col 列号。
 *  @return 槽地址；越界/未用返回 NULL。
 */
static XWidget** xaiv_persistentEditorSlotForWrite(XAbstractItemView* self,
                                                   int row, int col)
{
    if (!self || self->m_persistentCols <= 0 || row < 0 || col < 0)
        return NULL;
    if (row >= self->m_persistentRows || col >= self->m_persistentCols)
        return NULL;
    return (XWidget**)XVector_at_base(
        &self->m_persistentEditors,
        (int64_t)row * self->m_persistentCols + col);
}

/** @brief 取静态条目控件标记槽（可写定位；不扩容）。 */
static bool* xaiv_persistentStaticSlotForWrite(XAbstractItemView* self,
                                               int row, int col)
{
    if (!self || self->m_persistentCols <= 0 || row < 0 || col < 0)
        return NULL;
    if (row >= self->m_persistentRows || col >= self->m_persistentCols)
        return NULL;
    return (bool*)XVector_at_base(
        &self->m_persistentStatics,
        (int64_t)row * self->m_persistentCols + col);
}

/** @brief 编辑器**成组表**扩容（标记表 + 控件表 + 静态标记表同形）。
 *
 *  @details 三张表共用一个逻辑维度（m_persistentRows/m_persistentCols），
 *           故不能各自直接调 xaiv_tableEnsure（先扩的表会把共享维度推到
 *           目标值，后扩的表命中「已满足」早退而**根本没扩容**）。
 *           本入口按同一 old/new 维度对三张表做「扩容 + 行距变更搬移」：
 *           列数增长时从尾行向前逐元素搬到新行距位置（0 行为无位移），
 *           保证三表的同一 (row,col) 槽位始终对齐（旧实现只搬标记表、
 *           控件表仅按 need 扩容 ⇒ 列数增长后既有编辑器整体错位）。
 *           新增槽位由 XVector_resize_base 补零。
 *
 *  @return 三表均就绪返回 true；参数非法/分配失败返回 false（失败时不
 *          改动逻辑维度；已搬移的表可能已被扩容，属 OOM 路径）。
 */
static bool xaiv_persistentGridResize(XVector* table, size_t elemSize,
                                      int oldRows, int oldCols, int newRows,
                                      int newCols)
{
    char* base;
    size_t r;
    size_t c;
    if (!XVector_resize_base(table, (size_t)newRows * (size_t)newCols))
        return false;
    if (oldRows > 0 && oldCols > 0 && newCols != oldCols) {
        base = (char*)XVector_at_base(table, 0);
        for (r = (size_t)oldRows; r-- > 0; ) {
            for (c = (size_t)oldCols; c-- > 0; ) {
                XMemmove(base + (r * (size_t)newCols + c) * elemSize,
                         base + (r * (size_t)oldCols + c) * elemSize, elemSize);
            }
        }
    }
    return true;
}

/** @brief 持久编辑器**成组表**扩容（标记表 + 控件表 + 静态标记表同形）。
 *  @return 三表均就绪返回 true；参数非法/分配失败返回 false。 */
static bool xaiv_persistentEnsure(XAbstractItemView* self, int rows, int cols)
{
    int oldRows;
    int oldCols;
    int newRows;
    int newCols;
    if (!self) return false;
    if (rows <= self->m_persistentRows && cols <= self->m_persistentCols)
        return true;
    if (rows <= 0 || cols <= 0) return false;
    oldRows = self->m_persistentRows;
    oldCols = self->m_persistentCols;
    newRows = rows > oldRows ? rows : oldRows;
    newCols = cols > oldCols ? cols : oldCols;
    if (!xaiv_persistentGridResize(&self->m_persistentFlags, sizeof(bool),
                                   oldRows, oldCols, newRows, newCols))
        return false;
    if (!xaiv_persistentGridResize(&self->m_persistentEditors, sizeof(void*),
                                   oldRows, oldCols, newRows, newCols))
        return false;
    if (!xaiv_persistentGridResize(&self->m_persistentStatics, sizeof(bool),
                                   oldRows, oldCols, newRows, newCols))
        return false;
    self->m_persistentRows = newRows;
    self->m_persistentCols = newCols;
    return true;
}

void XAbstractItemView_openPersistentEditor(XAbstractItemView* self,
                                            int row, int col)
{
    bool* slot;
    XWidget** editorSlot;
    XItemDelegate* delegate;
    XWidget* editor;
    XRect rect;
    if (!self || row < 0 || col < 0) return;
    if (!xaiv_persistentEnsure(self, row + 1, col + 1)) return;
    slot = (bool*)XVector_at_base(
        &self->m_persistentFlags, (int64_t)row * self->m_persistentCols + col);
    editorSlot = xaiv_persistentEditorSlotForWrite(self, row, col);
    if (!slot || !editorSlot) return;
    if (*editorSlot) return;    /* 已打开（Qt：editorForIndex 命中即复用）——
                                   含 setIndexWidget 的条目控件：Qt 里它在同一
                                   editorIndexHash，openPersistentEditor 命中
                                   后只 show 不新建（:3237-3239），本库不复用
                                   任意条目控件做编辑器，故直接空操作。 */
    /* 编辑器本体：委托 createEditor（缺省=内嵌行编辑器）→ 装载初值 →
     * 摆到条目矩形 → 显示。对齐 Qt 6.8 openPersistentEditor 的
     * `d->editor(index, options); editor->show();`（:3237-3250；Qt 侧
     * createEditor 内部即 updateEditorGeometry + setEditorData）。 */
    delegate = xaiv_resolveDelegate(self, row, col);
    if (!delegate) return;
    /* [2026-11-24 V5 收口] 持久编辑器同样要挂委托 commitData/closeEditor
     * 信号（与瞬时会话同源，xaiv_wireDelegate 幂等）——此前只在 edit()
     * 里挂，持久编辑器改完文本无处提交（用户输入丢失），本批修
     * closePersistentEditor 不写回后必须补齐这条提交链。 */
    xaiv_wireDelegate(self, delegate);
    editor = XItemDelegate_createEditor_base(delegate, self, row, col);
    if (!editor) return;
    /* 〔2026-11-25 B1③ 接线〕持久编辑器同样接 destroyed 通知（Qt 同款
     * qabstractitemview.cpp:4488）。 */
    xaiv_wireEditorDestroyed(self, editor);
    XItemDelegate_setEditorData_base(delegate, editor, self, row, col);
    if (XAbstractItemView_visualRect_base(self, row, col, &rect))
        XItemDelegate_updateEditorGeometry_base(delegate, editor, &rect);
    *editorSlot = editor;
    *slot = true;
    XWidget_show(editor);
    XWidget_update((XWidget*)self);
}

void XAbstractItemView_closePersistentEditor(XAbstractItemView* self,
                                             int row, int col)
{
    bool* slot;
    bool* staticFlag;
    XWidget** editorSlot;
    XWidget* editor;
    XItemDelegate* delegate;
    if (!self || row < 0 || col < 0) return;
    if (row >= self->m_persistentRows || col >= self->m_persistentCols)
        return;
    slot = (bool*)XVector_at_base(
        &self->m_persistentFlags, (int64_t)row * self->m_persistentCols + col);
    editorSlot = xaiv_persistentEditorSlotForWrite(self, row, col);
    staticFlag = xaiv_persistentStaticSlotForWrite(self, row, col);
    if (!slot && !editorSlot) return;
    editor = (editorSlot ? *editorSlot : NULL);
    delegate = xaiv_resolveDelegate(self, row, col);
    if (editor) {
        /* 〔2026-12-10 L4636〕关**当前索引**先走 closeEditor 虚槽（Qt
         * qabstractitemview.cpp:3257-3267 原文：
         * `if (index == selectionModel()->currentIndex())
         *      closeEditor(editor, QAbstractItemDelegate::RevertModelCache);`
         * 随后 `d->persistent.remove + removeEditor + releaseEditor`
         * （:3263-3265）⇒ 顺序照 Qt：先 closeEditor 再 remove/release）。
         * 基类缺省的持久分支交还焦点、RevertModelCache 落
         * model->revert()（:3014-3020，经 xaiv_notifyModelCacheHint）；
         * 此前 X 直接 hide+destroy，绕过 closeEditor 虚槽与模型 revert。
         * 非当前索引不调（Qt 同）；setIndexWidget 的静态条目控件不是
         * 委托编辑器，不灌 setEditorData（Qt updateEditorData 首道
         * isStatic 门同款口径）⇒ 不走本链。closeEditor 对持久分支不销毁
         * 编辑器，销毁仍由下方 hide+destroy 完成。 */
        bool isStatic = (staticFlag && *staticFlag) ? true : false;
        if (!isStatic && row == self->m_currentRow &&
            col == self->m_currentColumn)
            XAbstractItemView_closeEditor(
                self, editor, XItemDelegateEndEditHint_RevertModelCache);
        /* [2026-11-24 V5 收口] 关闭**不写回模型**（Qt 口径：
         * qabstractitemview.cpp:3257-3268 走 closeEditor(RevertModelCache)/
         * releaseEditor，只有 delegate 的 commitData 才落模型）。此前
         * 无条件 setModelData ⇒ 打开期间模型侧 setData 的新值会被编辑器
         * 里的旧文本回滚（终审 high 发现：数据丢失，探针实证
         * model_after_close=A 而 before_close=B）。用户输入由委托
         * editingFinished→commitData→XAbstractItemView_commitData 提交。 */
        /* 先隐藏再销毁（同 xaiv_persistentCloseAll：Qt releaseEditor 的
         * `editor->hide(); editor->deleteLater();` 口径）。 */
        XWidget_hide(editor);
        if (delegate) XItemDelegate_destroyEditor_base(delegate, editor);
        else XObject_deleteLater((XObject*)editor);
        if (editorSlot) *editorSlot = NULL;
    }
    if (slot) *slot = false;
    /* 同格若是 setIndexWidget 的条目控件：Qt closePersistentEditor 走
     * `editorForIndex`（不区分静态/持久）⇒ 一并 release 掉（:3257-3267），
     * 此处同步清静态标记。 */
    if (staticFlag) *staticFlag = false;
    XWidget_update((XWidget*)self);
}

bool XAbstractItemView_isPersistentEditorOpen(const XAbstractItemView* self,
                                              int row, int col)
{
    XWidget* const* editorSlot;
    if (!self || row < 0 || col < 0) return false;
    if (row >= self->m_persistentRows || col >= self->m_persistentCols)
        return false;
    /* Qt：`return d->editorForIndex(index).widget;`（qabstractitemview.cpp:
     * 3276-3280）⇒ 以控件存在为唯一判据（标记位为辅助）。setIndexWidget
     * 的条目控件在同一张编辑器表（Qt 同一 editorIndexHash）⇒ 该格也报
     * 打开态（与 Qt 逐条同口径）。 */
    editorSlot = xaiv_persistentEditorSlot(self, row, col);
    return (editorSlot && *editorSlot) ? true : false;
}

/** @brief updateEditorGeometries 虚槽的**基类缺省**（对标
 *         QAbstractItemView::updateEditorGeometries 的 Qt 缺省，
 *         qabstractitemview.h:224；qabstractitemview.cpp:2828）。
 *  @details 〔2026-11-25 A1 提槽〕函数体自原公开入口原样搬入（逐条等价）；
 *           公开入口 `XAbstractItemView_updateEditorGeometries` 改为经
 *           EXAbstractItemView_UpdateEditorGeometries 槽分派、未绑虚表时
 *           回落本函数。
 *  @note 〔2026-11-26 indexWidget〕**持久编辑器与 setIndexWidget 条目控件
 *        同表处理**（对标 Qt editorIndexHash 一张表装两种 widget、以
 *        QEditorInfo::isStatic 区分，qabstractitemview.cpp:2840-2872）。
 *        两者共用同一循环的三分支：索引不存在 ⇒ 收回、visualRect 无效 ⇒
 *        只 hide、有效 ⇒ show + 摆到 visualRect。
 */
static void VXAbstractItemView_updateEditorGeometries(XAbstractItemView* self)
{
    int rows;
    int cols;
    int r;
    int c;
    if (!self || self->m_persistentCols <= 0 || self->m_persistentRows <= 0)
        return;
    rows = self->m_persistentRows;
    cols = self->m_persistentCols;
    /* Qt 6.8 updateEditorGeometries（qabstractitemview.cpp:2828-2872）：
     * 逐编辑器取 index 的 visualRect——三支：
     *   ① 索引不存在（行/列已删）⇒ **收回**（摘槽 + releaseEditor，
     *      Qt editorsToRelease，:2858-2866）；收回后不复活（Qt 已把条目
     *      从 editorIndexHash 摘除），`isPersistentEditorOpen` 随之为 false；
     *   ② 索引存在但 visualRect 无效（滚出视口/零尺寸）⇒ 只隐藏（Qt
     *      editorsToHide，:2864）；
     *   ③ 有效 ⇒ show + 委托 updateEditorGeometry。
     * **静态条目控件（setIndexWidget）与持久编辑器同表同路**：Qt 对两者都
     * 先 `editor->show()` 再 `itemDelegateForIndex(index)->updateEditorGeometry`
     * （:2849-2852；缺省委托即 `editor->setGeometry(option.rect)`，静态条目
     * 的几何因此恒等于 visualRect）。拆表或拆循环都会让条目控件不随滚动
     * 重摆（旧实现的两表分离就是这一偏差）。 */
    for (r = 0; r < rows; ++r) {
        for (c = 0; c < cols; ++c) {
            XWidget** editorSlot;
            XWidget* editor;
            XItemDelegate* delegate;
            XRect rect;
            editorSlot = xaiv_persistentEditorSlotForWrite(self, r, c);
            editor = editorSlot ? *editorSlot : NULL;
            if (!editor) continue;
            if (!self->m_model ||
                !XAbstractItemModel_hasIndex(self->m_model, r, c)) {
                xaiv_persistentReleaseCell(self, r, c);
                continue;
            }
            if (!XAbstractItemView_visualRect_base(self, r, c, &rect)) {
                XWidget_hide(editor);
                continue;
            }
            delegate = xaiv_resolveDelegate(self, r, c);
            if (delegate)
                XItemDelegate_updateEditorGeometry_base(delegate, editor,
                                                        &rect);
            else
                /* 无委托可依（模型在但委托解析失败）：条目控件仍要摆到
                 * visualRect（Qt 缺省 updateEditorGeometry 的等价动作）。 */
                XWidget_setGeometryRect(editor, &rect);
            XWidget_show(editor);
        }
    }
}

/** @brief 重摆编辑器几何公开入口：按虚槽分派（对标 qabstractitemview.h:224
 *         的 updateEditorGeometries protected virtual；派生可覆写）。
 *  @details 〔2026-11-25 A1 提槽〕保留原公开名；未绑虚表或槽未注册时回落
 *           基类缺省 `VXAbstractItemView_updateEditorGeometries`（原实现）。 */
void XAbstractItemView_updateEditorGeometries(XAbstractItemView* self)
{
    if (!self) return;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_UpdateEditorGeometries,
                              bool)) {
        VXAbstractItemView_updateEditorGeometries(self); /* 槽未注册：退原实现。 */
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_UpdateEditorGeometries,
                         void (*)(XAbstractItemView*))(self);
}

/** @brief 设置单元格条目控件（对标 QAbstractItemView::setIndexWidget，
 *         qabstractitemview.cpp:3309-3334）。
 *
 *  @details 逐条对齐（行号为 Qt 6.8.3 原文）：
 *           ① **有效索引门**：`if (!d->isIndexValid(index)) return;`（:3312）
 *              ⇒ 无模型或 row/col 越界整调用空操作；
 *           ② **同指针空操作**：`if (indexWidget(index) == widget) return;`
 *              （:3314）；
 *           ③ **替换旧件**：`d->removeEditor(oldWidget); …
 *              oldWidget->deleteLater();`（:3316-3321）——Qt 文档明确
 *              "The view takes ownership … if index widget A is replaced with
 *              index widget B, index widget A will be deleted"；
 *           ④ **接管所有权**：`widget->setParent(viewport())`（:3323）、
 *              `d->addEditor(index, widget, true)`（:3325，isStatic ⇒ 落
 *              m_persistentEditors 同表 + m_persistentStatics 置位）；
 *           ⑤ **摆位与显示**：`widget->show(); …
 *              widget->setGeometry(visualRect(index));`（:3327-3330）；
 *           ⑥ **NULL**：等价于清除（Qt 走 ③ 之后不再 addEditor，槽位留空）。
 *
 *  @note 有界偏差：Qt :3331 的 `doDelayedItemsLayout()`（延迟重排刷滚动范围）
 *        在无延迟布局阶段的本库以「已直接摆位 + 请求重绘」代替，不同步调
 *        `doItemsLayout`（避免每次挂件都重算滚动范围）。
 *  @note 收回走与持久编辑器同一条路（updateEditorGeometries 的索引失效分支 /
 *        reset / setModel / closePersistentEditor，Qt 同款一张表）。
 *  @note 〔2026-11-27 view-base〕**活动瞬时编辑器纳入同一语义**：
 *        ① 同指针门（Qt :3314 `indexWidget(index) == widget`）走**本类
 *           indexWidget**（现已含活动编辑器）⇒ 同格正在编辑时传活动编辑器
 *           本身为空操作；
 *        ② 同格换成别的控件时，活动瞬时会话按 Qt :3316-3321 `removeEditor(
 *           oldWidget)` 一视同仁收回：会话状态清零（m_editor/m_editRow/
 *           m_editCol/m_editCommitted/m_editClosing）+ 旧编辑器
 *           `XObject_deleteLater`。**不提交**（Qt removeEditor 不调
 *           commitData，正在键入的内容按 Qt 同款丢弃）；
 *        ③ 新件照常接管所有权、摆到 visualRect、show。
 *        同格「持久编辑器 + 活动编辑器」并存不受支持（`edit()` 对已开持久
 *        编辑器的格子直接短路只给焦点，见 VXAbstractItemView_edit），此分支
 *        仍按两件各自 deleteLater 防御。
 */
void XAbstractItemView_setIndexWidget(XAbstractItemView* self,
                                      int row, int col, void* widget)
{
    XWidget* viewport;
    XWidget** editorSlot;
    bool* staticSlot;
    bool* flagSlot;
    XWidget* old;
    XWidget* active = NULL;
    XRect rect;
    if (!self || row < 0 || col < 0) return;
    /* ① Qt :3312-3313 `isIndexValid` 门（无模型/越界一律不建表项）。 */
    if (!self->m_model ||
        !XAbstractItemModel_hasIndex(self->m_model, row, col))
        return;
    viewport = XAbstractScrollArea_viewport((XAbstractScrollArea*)self);
    if (!viewport) return;
    /* ② Qt :3314-3315：同指针空操作（含 NULL == NULL 的清除空操作）。
     * 判据走 indexWidget（与 Qt 同一入口）⇒ 同格正在编辑时传活动编辑器
     * 本身也识别为空操作。 */
    if (XAbstractItemView_indexWidget(self, row, col) == widget) return;
    if (!xaiv_persistentEnsure(self, row + 1, col + 1)) return;
    editorSlot = xaiv_persistentEditorSlotForWrite(self, row, col);
    staticSlot = xaiv_persistentStaticSlotForWrite(self, row, col);
    flagSlot = (bool*)XVector_at_base(
        &self->m_persistentFlags, (int64_t)row * self->m_persistentCols + col);
    old = editorSlot ? *editorSlot : NULL;
    /* ③ 活动瞬时编辑器命中同格：按 Qt :3316-3321 `removeEditor(oldWidget)` 收回
     * 会话（Qt 的 editorIndexHash 里瞬时/持久同表；此处只清会话状态 + 交给
     * deleteLater，**不提交**）。 */
    if (self->m_editor && self->m_editRow == row && self->m_editCol == col) {
        active = self->m_editor;
        self->m_editor = NULL;
        self->m_editRow = -1;
        self->m_editCol = -1;
        self->m_editCommitted = false;
        self->m_editClosing = false;
    }
    /* ④ Qt :3316-3321：摘表 + 旧件 deleteLater（所有权在视图）。
     * 同格若本是持久编辑器：它的「打开标记」一并清（该编辑器的委托
     * 提交链已由 commitData 负责，替换不写模型）。 */
    if (old) {
        *editorSlot = NULL;
        if (flagSlot) *flagSlot = false;
        if (staticSlot) *staticSlot = false;
        if (old != active) XObject_deleteLater((XObject*)old);
    }
    if (active) XObject_deleteLater((XObject*)active);
    if (!widget) {
        /* ⑤ NULL 清除：槽位已空（Qt 等价 removeEditor 后不 addEditor）。 */
        XWidget_update((XWidget*)self);
        return;
    }
    /* ⑥ 接管所有权（reparent 到视口）+ 记表（静态位）。
     * 接 destroyed 通知：控件被外部提前销毁时摘槽（Qt 同表 QPointer 自动
     * 置空的等价效果，见 VXAbstractItemView_editorDestroyed）。 */
    *editorSlot = (XWidget*)widget;
    if (staticSlot) *staticSlot = true;
    if (flagSlot) *flagSlot = false;  /* 静态条目不是 openPersistentEditor。 */
    xaiv_wireEditorDestroyed(self, (XWidget*)widget);
    XWidget_setParent((XWidget*)widget, viewport, 0);
    /* ⑦ 摆到 visualRect + show（Qt :3327-3330）。 */
    if (XAbstractItemView_visualRect_base(self, row, col, &rect))
        XWidget_setGeometryRect((XWidget*)widget, &rect);
    XWidget_show((XWidget*)widget);
    XWidget_update((XWidget*)self);
}

/** @brief 查询单元格条目控件（对标 QAbstractItemView::indexWidget，
 *         qabstractitemview.cpp:3341-3349）。
 *  @details `if (d->isIndexValid(index)) if (QWidget *editor =
 *           d->editorForIndex(index).widget.data()) return editor;`
 *           ——与持久编辑器**同一张表**（Qt 同一 editorIndexHash），故同格
 *           持久编辑器也会被返回（Qt 文档 "Returns the widget for the item at
 *           the given index"）。无效索引返回 NULL（:3344）。
 *  @note 〔2026-11-27 view-base〕**活动瞬时编辑器优先**（Qt 同口径：瞬时编辑器
 *        也进 editorIndexHash —— `openEditor` 收尾 `addEditor(index, w, false)`，
 *        qabstractitemview.cpp:4491，isPersistent 只作标记位）⇒ Qt 的
 *        `editorForIndex(index)` 在编辑期间返回**正在用的编辑器**，本库瞬时
 *        会话只存 m_editor/m_editRow/m_editCol（不入平行表），故先按会话坐标
 *        比对、未命中再查持久表（持久编辑器 + setIndexWidget 条目控件）。
 */
void* XAbstractItemView_indexWidget(const XAbstractItemView* self,
                                    int row, int col)
{
    XWidget* const* slot;
    if (!self || row < 0 || col < 0) return NULL;
    if (!self->m_model ||
        !XAbstractItemModel_hasIndex(self->m_model, row, col))
        return NULL;
    if (self->m_editor && self->m_editRow == row && self->m_editCol == col)
        return (void*)self->m_editor;
    slot = xaiv_persistentEditorSlot(self, row, col);
    return slot ? (void*)*slot : NULL;
}

/* ==================== 键盘与导航 ==================== */

/* ==================== 键盘搜索（对标 keyboardSearch 行为本体） ==================== */

/* 键盘搜索累积前缀（简化语义，见头文件 @note）：
 * - 每视图实例状态（m_searchPrefix/m_searchPrefixLen/m_searchLastMs，
 *   对标 Qt 视图私有的键盘搜索前缀成员；此前为全库共享静态缓冲，
 *   多视图交替键入时前缀互相污染）；
 * - 容量 XABSTRACTITEMVIEW_SEARCH_CAPACITY 字节（含结尾 NUL），超出
 *   容量的追加字符被丢弃；
 * - 400ms 内连续调用累积前缀（Qt QApplication::keyboardInputInterval()
 *   缺省 400ms，qabstractitemview.cpp:3085），首次/超时/空串重置为本次文本。 */
#define XAIV_SEARCH_INTERVAL_MS 400

/** @brief 清空本视图的键盘搜索累积前缀。 */
static void xaiv_searchReset(XAbstractItemView* self)
{
    self->m_searchPrefix[0] = '\0';
    self->m_searchPrefixLen = 0;
}

/** @brief 追加文本到本视图累积前缀（容量受限，超出部分丢弃）。 */
static void xaiv_searchAppend(XAbstractItemView* self, const char* text,
                              size_t len)
{
    size_t i;
    for (i = 0; i < len; ++i) {
        if (self->m_searchPrefixLen + 1 >=
            XABSTRACTITEMVIEW_SEARCH_CAPACITY)
            break;
        self->m_searchPrefix[self->m_searchPrefixLen] = text[i];
        ++self->m_searchPrefixLen;
    }
    self->m_searchPrefix[self->m_searchPrefixLen] = '\0';
}

/** @brief 从当前行下一行起环形遍历当前列，返回前缀匹配命中的 (row,col)；
 *         命中但**禁用**的行按 Qt 语义跳过并继续。
 *  @details 对标 Qt 6.8 `QAbstractItemView::keyboardSearch`
 *           （qabstractitemview.cpp:3074-3135）的匹配环：
 *           ```cpp
 *           do {
 *               match = d->model->match(current, Qt::DisplayRole,
 *                                       d->keyboardInput);
 *               ...
 *               firstMatch = match.value(0);
 *               if (firstMatch.isValid()) {
 *                   if (d->isIndexEnabled(firstMatch)) {
 *                       setCurrentIndex(firstMatch);
 *                       break;
 *                   }
 *                   int row = firstMatch.row() + 1;
 *                   if (row >= d->model->rowCount(firstMatch.parent()))
 *                       row = 0;
 *                   current = firstMatch.sibling(row, firstMatch.column());
 *                   ...
 *           } while (...);
 *           ```
 *           ⇒ **命中但禁用**时前进到「同行列下一行」用的是
 *           `firstMatch.sibling(row, firstMatch.column())`（:3133）——
 *           本函数在此处消费 `XAbstractItemModel_sibling` 虚槽（派生模型
 *           覆写可改写扫描去向）；`isIndexEnabled` 同
 *           qabstractitemview_p.h:258-260（`flags & ItemIsEnabled`）。
 *           未命中的行由「匹配扫描」自行前进（Qt 的 `model->match()`
 *           内部推进，不经 sibling），与 Qt 结构一致。
 *  @param self 视图（借用；内部用 m_searchPrefix）。
 *  @param col  起始列（当前列；越界回落 0）。
 *  @param startRow 起始行（Qt keyboardSearch 的 start；新搜索/同键重复时
 *                  调用方已做 skipRow=+1 回绕）。
 *  @param outRow 命中行输出（必填）。
 *  @param outCol 命中列输出（必填；派生 sibling 可改写扫描列）。
 *  @return 找到「命中且可用」的索引返回 true；否则 false。
 *  @note 空前缀（m_searchPrefixLen==0）不再早退：XStrstr(cell,"")==cell，
 *        与 Qt 空串 match 命中一切同口径（空串可移动到下一项）。 */
static bool xaiv_searchHitIndex(const XAbstractItemView* self, int col,
                                int startRow, int* outRow, int* outCol)
{
    int rows;
    int start;
    int row;
    int curCol = col;
    int i;
    if (!self->m_model) return false;
    /* 〔view-root〕键盘搜索在**根下**枚举（Qt keyboardSearch 以
     * d->model->index(row,c,d->root) 扫描，qabstractitemview.cpp:3077+）。 */
    rows = XAbstractItemView_rootRowCount(self);
    if (rows <= 0) return false;
    if (curCol < 0 || curCol >= XAbstractItemView_rootColumnCount(self))
        curCol = 0;
    start = startRow;
    if (start < 0 || start >= rows) start = 0;
    row = start;
    for (i = 0; i < rows; ++i) {
        /* 〔SP-03〕可见行 → 根下子索引后取文本/标志（不再读平面格）。 */
        XModelIndex cellIdx = XAbstractItemView_indexForRow(self, row, curCol);
        const char* cell = XAbstractItemView_itemText(
            self, row, curCol, XItemDataRole_DisplayRole);
        if (cell && XModelIndex_isValid(&cellIdx) &&
            XStrstr(cell, self->m_searchPrefix) == cell) {
            int flags = XAbstractItemModel_flagsIndex(self->m_model, &cellIdx);
            if (flags & XItemFlag_ItemIsEnabled) {
                if (outRow) *outRow = row;
                if (outCol) *outCol = curCol;
                return true;
            }
            /* 命中但禁用 ⇒ 同行列下一行（回绕）经 sibling 取（Qt :3133）；
             * sibling 判无效 ⇒ 同 Qt：本环到此为止（不再有可消费的命中）。 */
            {
                int nextRow = row + 1;
                int sRow = -1;
                int sCol = -1;
                if (nextRow >= rows) nextRow = 0;
                if (!XAbstractItemModel_sibling(self->m_model, nextRow, curCol,
                                                row, curCol, &sRow, &sCol))
                    return false;
                row = sRow;
                curCol = sCol;
            }
            continue;
        }
        /* 未命中：匹配扫描前进一行（回绕；不经 sibling，同 Qt match()）。 */
        ++row;
        if (row >= rows) row = 0;
    }
    return false;
}

/** @brief keyboardSearch 虚槽的**基类缺省**（Qt 6.8 原文
 *         qabstractitemview.cpp:3074-3135）。
 *  @details 逐条对应 Qt 判据：
 *    - 400ms（QApplication::keyboardInputInterval 缺省）内连续调用**累积**
 *      前缀；首次/超时/空串复位为本次文本（:3084-3091）。
 *    - 起点 start = 当前索引（有效时），无效则 (0,0)（:3079-3080）；
 *      新搜索或「同键重复」（aaaaa）时 skipRow=起点下一行（:3092-3106）。
 *    - 环形匹配，命中且 ItemIsEnabled 才 setCurrentIndex + scrollTo
 *      （:3114-3124）；**命中禁用**经 sibling 前进（:3133）；
 *      **无命中不回退重搜**（Qt 原文无此分支，旧 X 回退已删除）。
 *    - 空串可移动：空前缀匹配一切 ⇒ 起点处（或 skipRow 后）第一项成为
 *      新当前项（:3084/:3112）；X 的 bool 返回按「非空前缀命中」约定
 *      给 false，但**移动照做**。
 *      〔2026-11-25 G2 消费〕禁用跳过经 xaiv_searchHitIndex 消费
 *      XAbstractItemModel_sibling 虚槽。 */
static bool VXAbstractItemView_keyboardSearch(XAbstractItemView* self,
                                              const char* text)
{
    size_t textLen;
    int64_t nowMs;
    size_t i;
    int col;
    int startRow;
    int hitRow = -1;
    int hitCol = -1;
    bool found;
    bool timeWasValid;
    bool fresh;
    bool skipRow;
    bool sameKey;
    char last;
    if (!self || !self->m_model) return false;
    textLen = text ? XStrlen(text) : 0;
    nowMs = XDateTime_currentMSecsSinceEpoch();
    timeWasValid = self->m_searchLastMs > 0;
    fresh = (textLen == 0) || !timeWasValid ||
            (nowMs - self->m_searchLastMs > XAIV_SEARCH_INTERVAL_MS);
    /* Qt :3084-3091：新搜索（含空串）复位前缀并因当前项有效而跳过起点。 */
    if (fresh) {
        xaiv_searchReset(self);
        skipRow = self->m_currentRow >= 0 && self->m_currentColumn >= 0;
    } else {
        skipRow = false;
    }
    xaiv_searchAppend(self, text ? text : "", textLen);
    self->m_searchLastMs = nowMs;
    /* Qt :3094-3106：同键重复（aaaaa）也跳过起点。 */
    sameKey = false;
    if (self->m_searchPrefixLen > 1) {
        last = self->m_searchPrefix[self->m_searchPrefixLen - 1];
        sameKey = true;
        for (i = 0; i < (size_t)self->m_searchPrefixLen; ++i) {
            if (self->m_searchPrefix[i] != last) {
                sameKey = false;
                break;
            }
        }
    }
    if (sameKey) skipRow = true;
    col = self->m_currentColumn;
    if (col < 0) col = 0; /* 无当前列时在首列搜索（Qt start=index(0,0,root)）。 */
    startRow = self->m_currentRow;
    if (skipRow) {
        ++startRow;
        if (startRow >= XAbstractItemView_rootRowCount(self)) startRow = 0;
    }
    found = xaiv_searchHitIndex(self, col, startRow, &hitRow, &hitCol);
    if (!found) return false;
    /* 命中（含空前缀命中）一律移动当前项并滚动——空串在 Qt 里也能移动。 */
    XAbstractItemView_setCurrentIndex(self, hitRow, hitCol);
    XAbstractItemView_scrollTo(self, hitRow, hitCol);
    /* 空串是 Qt 的"重置拍"（有移动副作用），本库 bool 语义为「非空前缀
     * 命中」，故空串返回 false（形状差异，不违背 Qt 的 void 返回）。 */
    return textLen != 0;
}

/** @brief 键盘搜索对外入口：按虚表槽分派（对标 `virtual void
 *         keyboardSearch(const QString&)`，qabstractitemview.h:170；派生
 *         可覆写）。
 *  @details 〔2026-11-21 开放〕此前是普通函数、不在虚表 ⇒ 派生视图无法
 *           按自身条目文本口径改写搜索（Qt 里 QTreeView::keyboardSearch
 *           覆写用树节点文本）。
 *           槽缺省注册为 VXAbstractItemView_keyboardSearch（基类口径），
 *           派生覆写里应先用 `XClass_Parent(XAbstractItemView,
 *           EXAbstractItemView_KeyboardSearch, …)` 调基类再补自己的匹配。 */
bool XAbstractItemView_keyboardSearch(XAbstractItemView* self,
                                      const char* text)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return false;
    if (!XClassGetVirtualFunc(self, EXAbstractItemView_KeyboardSearch, bool)) {
        return VXAbstractItemView_keyboardSearch(self, text);
    }
    return XClassGetVirtualFunc(self, EXAbstractItemView_KeyboardSearch,
                                bool (*)(XAbstractItemView*,
                                         const char*))(self, text);
}

void XAbstractItemView_setTabKeyNavigation(XAbstractItemView* self,
                                           bool enable)
{ if (self) self->m_tabKeyNavigation = enable; }
bool XAbstractItemView_tabKeyNavigation(const XAbstractItemView* self)
{ return self ? self->m_tabKeyNavigation : false; }

void XAbstractItemView_setAlternatingRowColors(XAbstractItemView* self,
                                               bool enable)
{ if (self) self->m_alternatingRowColors = enable; }
bool XAbstractItemView_alternatingRowColors(const XAbstractItemView* self)
{ return self ? self->m_alternatingRowColors : false; }

void XAbstractItemView_setAutoScroll(XAbstractItemView* self, bool enable)
{ if (self) self->m_autoScroll = enable; }
bool XAbstractItemView_hasAutoScroll(const XAbstractItemView* self)
{ return self ? self->m_autoScroll : true; }

void XAbstractItemView_setAutoScrollMargin(XAbstractItemView* self, int margin)
{ if (self) self->m_autoScrollMargin = (int16_t)margin; }
int XAbstractItemView_autoScrollMargin(const XAbstractItemView* self)
{ return self ? self->m_autoScrollMargin : 16; }

void XAbstractItemView_setTextElideMode(XAbstractItemView* self, int mode)
{ if (self) self->m_textElideMode = (uint8_t)mode; }
int XAbstractItemView_textElideMode(const XAbstractItemView* self)
{ return self ? self->m_textElideMode
              : (int)XAbstractItemViewTextElideMode_ElideRight; }

/* ==================== 文本省略（对齐 elidedText 消费） ==================== */

const char* XAbstractItemView_elidedText(const XAbstractItemView* self,
                                          char* buf, int bufCap,
                                          const char* text, int maxW,
                                          const XFont* font)
{
    if (!text || !text[0] || !buf || bufCap <= 0) return text ? text : "";
    if (maxW <= 0) return text;
    if (!font) return text; /* 无字体无法测量：不省略（安全退化）。 */
#if XSTYLE_ON
    /* [对齐 Qt 2026-11-03] 两套编号已合并：
     * XCommonStyle_elideText 的 mode 参数现已按
     * Qt::TextElideMode 数值（0=Left 1=Right 2=Middle 3=None），
     * 与本枚举一致，无需映射。 */
    return XCommonStyle_elideText(
        buf, bufCap, text,
        self ? (int)self->m_textElideMode
             : (int)XAbstractItemViewTextElideMode_ElideRight,
        maxW, font);
#else
    (void)self;
    return text; /* XSTYLE_ON=0：省略实现随样式层裁剪，退化为不省略。 */
#endif
}

/* ==================== 边缘自动滚动（对齐 QAbstractItemView） ====================
 * 2026-11-13（P2-07~11）：Qt 对应为 QAbstractItemViewPrivate 私有实现，
 * 全仓无外部调用 ⇒ 本组函数收窄为本文件内 static，公开声明已自
 * XAbstractItemView.h 删除。 */

static bool XAbstractItemView_shouldAutoScroll(const XAbstractItemView* self,
                                               int x, int y)
{
    int margin;
    int w;
    int h;
    if (!self || !self->m_autoScroll) return false;
    margin = self->m_autoScrollMargin;
    if (margin <= 0) return false;
    w = XWidget_width((const XWidget*)self);
    h = XWidget_height((const XWidget*)self);
    /* 四边任一命中即 true（对齐 Qt shouldAutoScroll 的 `||` 连接）。 */
    return (y < margin) || (h - y < margin) ||
           (x < margin) || (w - x < margin);
}

static void XAbstractItemView_stopAutoScroll(XAbstractItemView* self)
{
    if (!self) return;
    if (self->m_autoScrollTimerId != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_autoScrollTimerId);
        self->m_autoScrollTimerId = XTIMER_INVALID_ID;
    }
    self->m_autoScrollCount = 0;
}

static void XAbstractItemView_startAutoScroll(XAbstractItemView* self)
{
    int interval;
    if (!self || !self->m_autoScroll) return;
    /* 对齐 Qt QAbstractItemViewPrivate::startAutoScroll：按滚动模式选拍
     * 间隔与视觉颗粒度对应（逐条目 150ms / 逐像素 50ms）。 */
    interval = (self->m_verticalScrollMode ==
                XAbstractItemViewScrollMode_ScrollPerItem) ? 150 : 50;
    /* 先停旧表：周期定时器只覆盖 id 不 kill = 泄漏。 */
    XAbstractItemView_stopAutoScroll(self);
    self->m_autoScrollTimerId =
        XObject_startTimer((XObject*)self, (uint64_t)interval,
                              XTimerType_CoarseTimer);
    self->m_autoScrollCount = 0;
}

/** @brief 取单元格（row,col）的高（像素）；无法测量返回 -1。
 *  @details 对齐 Qt QListViewPrivate::itemSize：逐条目步进量取该行的实际高度。
 *           本库的 visualRect 已含行高/表头/滚动偏移口径，
 *           取第 0 列的高即可（各列行高一致）。 */
static int xaiv_itemExtentV(const XAbstractItemView* self)
{
    XRect rect;
    if (!self) return -1;
    /* 不要求 model 非空：visualRect 虚槽自行判定（安全退化）。 */
    if (!XAbstractItemView_visualRect_base(self, 0, 0, &rect)) return -1;
    return rect.height > 0 ? rect.height : -1;
}

/** @brief 取单元格（row,col）的宽（像素）；无法测量返回 -1。 */
static int xaiv_itemExtentH(const XAbstractItemView* self)
{
    XRect rect;
    if (!self) return -1;
    /* 同 xaiv_itemExtentV：不要求 model 非空。 */
    if (!XAbstractItemView_visualRect_base(self, 0, 0, &rect)) return -1;
    return rect.width > 0 ? rect.width : -1;
}

/** @brief 按当前滚动模式把条目尺寸同步到滚动条的 singleStep。
 *  @details 对齐 Qt：
 *           - ScrollPerItem：`itemviewChangeSingleStep(itemExtent)`，即
 *             singleStep = 条目高/宽（像素），滚轮/箭头逐条目跳
 *             （qabstractslider.cpp:932-937）；
 *           - ScrollPerPixel：`setSingleStep(-1)` 交绔样式取缺省步进
 *             （qabstractitemview.cpp:1305-1310），本库取 1px。
 *           **滚动条范围始终以像素计**（Qt 同），模式只影响步进量。
 *  @note  本函数幂等，可在布局/滚动模式变更时反复调用。 */
void XAbstractItemView_syncScrollSteps(XAbstractItemView* self)
{
    XScrollBar* vbar;
    XScrollBar* hbar;
    int vStep;
    int hStep;
    if (!self) return;
    vbar = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)self);
    hbar = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)self);
    if (vbar) {
        if (self->m_verticalScrollMode ==
            XAbstractItemViewScrollMode_ScrollPerItem) {
            vStep = xaiv_itemExtentV(self);
            if (vStep > 0)
                XAbstractSlider_setSingleStep((XAbstractSlider*)vbar, vStep);
        } else {
            XAbstractSlider_setSingleStep((XAbstractSlider*)vbar, 1);
        }
    }
    if (hbar) {
        if (self->m_horizontalScrollMode ==
            XAbstractItemViewScrollMode_ScrollPerItem) {
            hStep = xaiv_itemExtentH(self);
            if (hStep > 0)
                XAbstractSlider_setSingleStep((XAbstractSlider*)hbar, hStep);
        } else {
            XAbstractSlider_setSingleStep((XAbstractSlider*)hbar, 1);
        }
    }
}

static void XAbstractItemView_doAutoScroll(XAbstractItemView* self)
{
    XScrollBar* vbar;
    XScrollBar* hbar;
    int vStep;
    int hStep;
    int margin;
    int vValue;
    int hValue;
    int limit;
    int x;
    int y;
    int w;
    int h;
    int advance;
    if (!self || !self->m_autoScroll) return;
    vbar = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)self);
    hbar = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)self);
    vStep = vbar ? XAbstractSlider_pageStep((XAbstractSlider*)vbar) : 0;
    hStep = hbar ? XAbstractSlider_pageStep((XAbstractSlider*)hbar) : 0;
    limit = vStep > hStep ? vStep : hStep;
    /* 对齐 Qt：累计拍数每拍 +1，上限 = 两方向 pageStep 的较大者——
     * 越靠近边缘滚得越快（线性加速）。 */
    if ((int)self->m_autoScrollCount < limit &&
        self->m_autoScrollCount < 0x7F)
        ++self->m_autoScrollCount;
    if (self->m_autoScrollCount == 0) self->m_autoScrollCount = 1;

    margin = self->m_autoScrollMargin;
    w = XWidget_width((const XWidget*)self);
    h = XWidget_height((const XWidget*)self);
    x = self->m_dragPosX;
    y = self->m_dragPosY;
    if (x < 0 && y < 0) return; /* 从未记录指针位置：无事可做。 */

    /* 每拍推进量 = 拍数 × singleStep。
     * - ScrollPerItem：singleStep 已同步为条目尺寸，因此按整条目步进；
     * - ScrollPerPixel：singleStep = 1，因此按像素步进。
     * 对齐 Qt doAutoScroll：`setValue(value ± autoScrollCount)`——它本身按
     * 像素推，因此此处乘 singleStep 后的行为在 ScrollPerItem
     * 下等价于「每拍一个条目」，在 ScrollPerPixel 下与 Qt 完全一致。 */
    {
        int vs = vbar ? XAbstractSlider_singleStep((XAbstractSlider*)vbar) : 1;
        int hs = hbar ? XAbstractSlider_singleStep((XAbstractSlider*)hbar) : 1;
        if (vs < 1) vs = 1;
        if (hs < 1) hs = 1;
        advance = (int)self->m_autoScrollCount;
        vValue = vbar ? XAbstractSlider_value((XAbstractSlider*)vbar) : 0;
        hValue = hbar ? XAbstractSlider_value((XAbstractSlider*)hbar) : 0;
        if (vbar) {
            if (y < margin)
                XAbstractSlider_setValue((XAbstractSlider*)vbar,
                                         vValue - advance * vs);
            else if (h - y < margin)
                XAbstractSlider_setValue((XAbstractSlider*)vbar,
                                         vValue + advance * vs);
        }
        if (hbar) {
            if (x < margin)
                XAbstractSlider_setValue((XAbstractSlider*)hbar,
                                         hValue - advance * hs);
            else if (w - x < margin)
                XAbstractSlider_setValue((XAbstractSlider*)hbar,
                                         hValue + advance * hs);
        }
    }
    /* 两方向都没动（已到边界）：停表（对齐 Qt 的 unchanged 分支）。 */
    if (vbar && XAbstractSlider_value((XAbstractSlider*)vbar) == vValue &&
        hbar && XAbstractSlider_value((XAbstractSlider*)hbar) == hValue) {
        XAbstractItemView_stopAutoScroll(self);
    }
}

static void XAbstractItemView_updateAutoScrollPointer(XAbstractItemView* self,
                                                      int x, int y)
{
    if (!self) return;
    self->m_dragPosX = x;
    self->m_dragPosY = y;
    if (XAbstractItemView_shouldAutoScroll(self, x, y)) {
        if (self->m_autoScrollTimerId == XTIMER_INVALID_ID)
            XAbstractItemView_startAutoScroll(self);
    } else {
        XAbstractItemView_stopAutoScroll(self);
    }
}

/** @brief 捕获视口左上条目，供滚动模式换档钉顶复用。
 *  @details 对齐 Qt 6.8.3 setVerticalScrollMode
 *           （qabstractitemview.cpp:1297-1311）:1303
 *           `QModelIndex topLeft = indexAt(QPoint(0, 0));`——必须在模式位
 *           改变**之前**取（Pixel⇄Item 换算会移位内容）。派生视图 indexAt
 *           按视口坐标命中（滚动中即当前最上可见条目）；无模型/空根时回
 *           (-1,-1)，下游 scrollToHint 负坐标守卫同 Qt scrollTo(无效索引)
 *           空操作。 */
static void xaiv_scrollModeCaptureTopLeft(XAbstractItemView* self,
                                          int* outRow, int* outCol)
{
    *outRow = -1;
    *outCol = -1;
    (void)XAbstractItemView_indexAt_base(self, 0, 0, outRow, outCol);
}

/** @brief 把换档前捕获的左上条目钉回顶端。
 *  @details 对齐 Qt 6.8.3 :1310 `scrollTo(topLeft,
 *           QAbstractItemView::PositionAtTop);`，在模式位与步进同步**之后**
 *           调用。无效索引由 scrollToHint 自身空操作。 */
static void xaiv_scrollModeRestoreTopLeft(XAbstractItemView* self,
                                          int row, int col)
{
    XAbstractItemView_scrollToHint(self, row, col,
                                   XAbstractItemViewScrollHint_PositionAtTop);
}

void XAbstractItemView_setVerticalScrollMode(XAbstractItemView* self, int mode)
{
    int topLeftRow;
    int topLeftCol;
    if (!self) return;
    /* Qt :1301-1302 同值早退在捕获/scrollTo 之前 ⇒ 同值换档不滚。 */
    if (self->m_verticalScrollMode == (uint8_t)mode) return;
    /* 〔2026-12-10 L4604〕Qt :1303：换档前捕获视口左上条目。 */
    xaiv_scrollModeCaptureTopLeft(self, &topLeftRow, &topLeftCol);
    self->m_verticalScrollMode = (uint8_t)mode;
    /* 对齐 Qt setVerticalScrollMode（qabstractitemview.cpp:1297-1312）：
     * 切换模式后重新同步 singleStep（逐条目 = 条目尺寸）。 */
    XAbstractItemView_syncScrollSteps(self);
    /* 〔2026-12-10 L4604〕Qt :1310：模式实际变化分支把该条目钉回顶端；
     * 此前本入口只换模式位+步进，滚动位置原地（F1 仅修了 reset 转调链）。 */
    xaiv_scrollModeRestoreTopLeft(self, topLeftRow, topLeftCol);
}
int XAbstractItemView_verticalScrollMode(const XAbstractItemView* self)
{ return self ? self->m_verticalScrollMode
              : (int)XAbstractItemViewScrollMode_ScrollPerItem; }

void XAbstractItemView_setHorizontalScrollMode(XAbstractItemView* self,
                                               int mode)
{
    if (!self) return;
    if (self->m_horizontalScrollMode == (uint8_t)mode) return;
    self->m_horizontalScrollMode = (uint8_t)mode;
    /* 同 setVerticalScrollMode：切换后重新同步 singleStep。 */
    XAbstractItemView_syncScrollSteps(self);
}
int XAbstractItemView_horizontalScrollMode(const XAbstractItemView* self)
{ return self ? self->m_horizontalScrollMode
              : (int)XAbstractItemViewScrollMode_ScrollPerItem; }

void XAbstractItemView_resetVerticalScrollMode(XAbstractItemView* self)
{
    int hint;
    int topLeftRow;
    int topLeftCol;
    if (!self) return;
    /* 〔L4596〕Qt resetVerticalScrollMode（qabstractitemview.cpp:1319-1324，
     * :1321 `style()->styleHint(SH_ItemView_ScrollMode)`；构造缺省同源
     * :119-120）＝ 取样式 hint 后转调 setVerticalScrollMode——同值早退
     * （:1307-1308）、换值重算滚动条步进（ScrollPerItem ⇒
     * itemviewChangeSingleStep :1306；ScrollPerPixel ⇒ setSingleStep(-1)
     * :1310）。此前本库缺省写死 ScrollPerItem 且**早退守卫也比写死值**，
     * 自定样式的 ScrollPerPixel 缺省被吞；现守卫**比 hint 值**（样式回
     * ScrollPerPixel 时当前值 = ScrollPerItem 也要换）。缺省链（本仓
     * XCommonStyle 显式 case 与未实现样式的 default / XStyle.c base 均回
     * 0 == ScrollPerItem）⇒ 未实现该 hint 的样式行为与写死逐位相同。 */
    hint = XStyle_styleHint_base(XWidget_style((const XWidget*)self),
                                 XStyleSH_ItemView_ScrollMode, NULL,
                                 (const XWidget*)self);
    if (self->m_verticalScrollMode == (uint8_t)hint) return;
    /* 〔2026-12-10 L4603/L4604〕Qt :1303 换档前捕获视口左上条目、:1310
     * 换档后钉回顶端；与 setVerticalScrollMode 共用同一助手（reset 经
     * set 转调，两条入口语义逐位同源）。同值早退（上方 return）不滚。 */
    xaiv_scrollModeCaptureTopLeft(self, &topLeftRow, &topLeftCol);
    self->m_verticalScrollMode = (uint8_t)hint;
    XAbstractItemView_syncScrollSteps(self);
    xaiv_scrollModeRestoreTopLeft(self, topLeftRow, topLeftCol);
    XWidget_update((XWidget*)self);
}

void XAbstractItemView_resetHorizontalScrollMode(XAbstractItemView* self)
{
    int hint;
    if (!self) return;
    /* 同竖向（Qt resetHorizontalScrollMode qabstractitemview.cpp:1356-1361，
     * :1358 取**同一** SH_ItemView_ScrollMode；set :1336-1348 步进
     * :1344；守卫比 hint 值，理由见竖向注）。 */
    hint = XStyle_styleHint_base(XWidget_style((const XWidget*)self),
                                 XStyleSH_ItemView_ScrollMode, NULL,
                                 (const XWidget*)self);
    if (self->m_horizontalScrollMode == (uint8_t)hint) return;
    self->m_horizontalScrollMode = (uint8_t)hint;
    XAbstractItemView_syncScrollSteps(self);
    XWidget_update((XWidget*)self);
}

/* ==================== 拖放属性（状态承载） ==================== */

void XAbstractItemView_setDragEnabled(XAbstractItemView* self, bool enable)
{ if (self) self->m_dragEnabled = enable; }
bool XAbstractItemView_dragEnabled(const XAbstractItemView* self)
{ return self ? self->m_dragEnabled : false; }

void XAbstractItemView_setDragDropMode(XAbstractItemView* self, int mode)
{
    if (!self) return;
    /* 对标 Qt 6.8 QAbstractItemView::setDragDropMode
     * （qabstractitemview.cpp:1536-1550）：模式决定"拖出"与"接受拖入"两路
     * 开关——DragOnly/DragDrop/InternalMove 开启拖出；DropOnly/DragDrop/
     * InternalMove 经 acceptDrops 接受拖入。InternalMove 同时门控两路。 */
    if (mode != XAbstractItemViewDragDropMode_NoDragDrop &&
        mode != XAbstractItemViewDragDropMode_DragOnly &&
        mode != XAbstractItemViewDragDropMode_DropOnly &&
        mode != XAbstractItemViewDragDropMode_DragDrop &&
        mode != XAbstractItemViewDragDropMode_InternalMove)
        mode = XAbstractItemViewDragDropMode_NoDragDrop;
    self->m_dragDropMode = (uint8_t)mode;
    /* 模式切换作废在途拖会话（本框架扩展契约，Qt setter 无状态语义——
     * 合成事件序列里 dragLeave 不必然到达，锁在 XViewMimeDragAlignTest
     * dragEnterAcceptsOnFormatMatch：模式复位后 state 必须回 NoState）。 */
    self->m_state = (uint8_t)XAbstractItemViewDragState_NoState;
    self->m_dragEnabled =
        (uint8_t)(mode == XAbstractItemViewDragDropMode_DragOnly ||
                  mode == XAbstractItemViewDragDropMode_DragDrop ||
                  mode == XAbstractItemViewDragDropMode_InternalMove);
    XWidget_setAcceptDrops(
        (XWidget*)self,
        (mode == XAbstractItemViewDragDropMode_DropOnly ||
         mode == XAbstractItemViewDragDropMode_DragDrop ||
         mode == XAbstractItemViewDragDropMode_InternalMove));
}
int XAbstractItemView_dragDropMode(const XAbstractItemView* self)
{
    bool drag;
    bool drop;
    if (!self) return (int)XAbstractItemViewDragDropMode_NoDragDrop;
    /* 〔2026-12-11 VIEW 对齐〕Qt getter 不直接读存储值，而是按当前
     * dragEnabled/acceptDrops 两开关现算三态，只有两路都开且存储值为
     * InternalMove 时保留 InternalMove（qabstractitemview.cpp:1544-1562）：
     *   都不开 -> NoDragDrop；只拖 -> DragOnly；只收 -> DropOnly；
     *   都开 -> InternalMove（若存储值即它）否则 DragDrop。
     * 外部直接 setDragEnabled/setAcceptDrops 后本 getter 必须跟着变。 */
    drag = XAbstractItemView_dragEnabled(self);
    drop = XWidget_acceptDrops((const XWidget*)self);
    if (!drag && !drop)
        return (int)XAbstractItemViewDragDropMode_NoDragDrop;
    if (drag && !drop)
        return (int)XAbstractItemViewDragDropMode_DragOnly;
    if (!drag && drop)
        return (int)XAbstractItemViewDragDropMode_DropOnly;
    return self->m_dragDropMode ==
                   (uint8_t)XAbstractItemViewDragDropMode_InternalMove
               ? (int)XAbstractItemViewDragDropMode_InternalMove
               : (int)XAbstractItemViewDragDropMode_DragDrop;
}

void XAbstractItemView_setDragDropOverwriteMode(XAbstractItemView* self,
                                                bool overwrite)
{ if (self) self->m_dragDropOverwriteMode = overwrite; }
bool XAbstractItemView_dragDropOverwriteMode(const XAbstractItemView* self)
{ return self ? self->m_dragDropOverwriteMode : false; }

void XAbstractItemView_setDefaultDropAction(XAbstractItemView* self,
                                            int action)
{ if (self) self->m_defaultDropAction = (uint16_t)action; }
int XAbstractItemView_defaultDropAction(const XAbstractItemView* self)
{ return self ? self->m_defaultDropAction : 0; }

void XAbstractItemView_setDropIndicatorShown(XAbstractItemView* self,
                                             bool enable)
{ if (self) self->m_showDropIndicator = enable; }
bool XAbstractItemView_showDropIndicator(const XAbstractItemView* self)
{ return self ? self->m_showDropIndicator : true; }

/* ==================== 拖放状态机与指示线（§B6 视图侧） ==================== */

int XAbstractItemView_state(const XAbstractItemView* self)
{ return self ? (int)self->m_state : (int)XAbstractItemViewDragState_NoState; }

int XAbstractItemView_dropIndicatorPosition(const XAbstractItemView* self)
{
    return self ? (int)self->m_dropIndicatorPosition
                : (int)XAbstractItemViewDropIndicatorPosition_OnItem;
}

bool XAbstractItemView_dropIndicatorRect(const XAbstractItemView* self,
                                         int* outX, int* outY,
                                         int* outW, int* outH)
{
    if (outX) *outX = 0;
    if (outY) *outY = 0;
    if (outW) *outW = 0;
    if (outH) *outH = 0;
    if (!self || !self->m_hasDropRect) return false;
    if (outX) *outX = self->m_dropRectX;
    if (outY) *outY = self->m_dropRectY;
    if (outW) *outW = self->m_dropRectW;
    if (outH) *outH = self->m_dropRectH;
    return true;
}

void XAbstractItemView_drawDropIndicator(XAbstractItemView* self,
                                         XPainter* painter)
{
    uint32_t color;
    int x;
    int y;
    int w;
    int h;
    if (!self || !painter) return;
    /* 门禁 1/2：showDropIndicator + DraggingState
     * （qabstractitemview_p.h:166 同一行里的前两个条件）。 */
    if (!self->m_showDropIndicator) return;
    if (self->m_state !=
        (uint8_t)XAbstractItemViewDragState_DraggingState)
        return;
    /* 门禁 3：有效指示矩形（:167 `!dropIndicatorRect.isNull()`）。
     * QRect::isNull() 以 W/H **双零**判空 ⇒ Above/Below 的 H==0、W>0
     * 不是空矩形，必须画线；OnViewport 在 Qt 侧矩形被置 QRect() ⇒ 不画。 */
    if (!self->m_hasDropRect) return;
    x = self->m_dropRectX;
    y = self->m_dropRectY;
    w = self->m_dropRectW;
    h = self->m_dropRectH;
    /* QRect::isNull()：W/H **双零**才是空矩形（单轴退化仍按 Qt 画线/框）。 */
    if (w < 0 || h < 0) return;
    if (w == 0 && h == 0) return;
#if XPALETTE_ON
    {
        XPalette palette = XWidget_palette((XWidget*)self);
        XColor c = XPalette_color(&palette, XPaletteColorGroup_Current,
                                  XPaletteColorRole_WindowText);
        color = XColor_rgba(&c);
    }
#else
    color = 0xFF000000u;
#endif
    /* QCommonStyle 原文（qcommonstyle.cpp:698-704）：
     *   H==0 ⇒ drawLine(rect.topLeft(), rect.topRight())；
     *   否则 ⇒ drawRect(rect)。本机 Qt 6.8.0 探针实测：线为 1px、横向
     * 覆盖 x..x+W-1；框为 1px、四边落在 x/y/x+W/y+H。 */
    XPainter_setPen(painter, color); /* setPen 已复位宽度=1（QPen 缺省）。 */
    XPainter_setPenWidth(painter, 1);
    if (h == 0) {
        int lineY = y;
        /* Below：Qt 的矩形 Y 是 visualRect.bottom()（qabstractitemview.cpp
         * :2095），本库 dropOn 缓存的是 visualRect.y + height（插入位，
         * 见 xaiv_dropOn 的 m_dropRectY 赋值），回退 1px 对齐 Qt bottom()。 */
        if (self->m_dropIndicatorPosition ==
            (uint8_t)XAbstractItemViewDropIndicatorPosition_BelowItem)
            lineY = y - 1;
        XPainter_drawLine(painter, x, lineY, x + w - 1, lineY);
    } else {
        XRect r;
        /* Qt 缺省 QBrush 为 NoBrush ⇒ drawRect 只描边。视图条目绘制后
         * 可能残留实心画刷，显式 NoBrush 保证 OnItem 只画框不填色。 */
#if XPAINTER_BRUSH_ON
        XPainter_setBrush_2(painter, XPainterBrushStyle_NoBrush);
#endif
        XRect_init(&r, x, y, w, h);
        XPainter_drawRect(painter, &r);
    }
}

int XAbstractItemView_supportedDropActions(const XAbstractItemView* self)
{
    /* 对标 Qt **QAbstractItemModel::supportedDropActions**
     * （qabstractitemmodel.h:298；QAbstractItemView 本身没有该成员 ——
     * 视图侧只做转发），见头文件同名入口的 @note。
     * 有模型时取模型侧 supportedDropActions，无模型回退 Copy。
     * 动作族来自 XDropAction（XWindowEvent.h:141-146），随 XWINDOWEVENT_ON
     * 裁剪 —— 该开关关闭时本域的四个拖放槽整段不存在，本访问器一并回退
     * 字面常量 1（= CopyAction），保持裁剪档可编译。 */
#if XWINDOWEVENT_ON
    /* 2026-11-15 B6R 返工：改走模型侧虚槽入口（_base）——派生模型重载
     * supportedDropActions 后本访问器与 dropOn/canDrop 门控同步生效。 */
    if (self && self->m_model)
        return XAbstractItemModel_supportedDropActions_base(self->m_model);
    return (int)XDropAction_CopyAction;
#else
    (void)self;
    return 1; /* XDropAction_CopyAction 的数值（见 XWindowEvent.h:144）。 */
#endif /* XWINDOWEVENT_ON */
}

int XAbstractItemView_supportedDragActions(const XAbstractItemView* self)
{
    /* 对标 qabstractitemview.cpp:4768 `model->supportedDragActions()`
     * （**拖出**用这套，不是 supportedDropActions——两者在模型侧可不同）。
     * 裁剪档处理同上（XWINDOWEVENT_ON=0 时整段拖放不存在）。 */
#if XWINDOWEVENT_ON
    if (self && self->m_model)
        return XAbstractItemModel_supportedDragActions_base(self->m_model);
    return (int)XDropAction_CopyAction;
#else
    (void)self;
    return 1; /* XDropAction_CopyAction 的数值（见 XWindowEvent.h:144）。 */
#endif /* XWINDOWEVENT_ON */
}

/* ==================== 尺寸提示 ==================== */

#if XSTYLE_ON
/**
 * @brief 构造委托尺寸提示用的条目选项（对标 Qt sizeHintForIndex/Row/Column
 *        内的 `QStyleOptionViewItem option; initViewItemOption(&option);`）。
 * @details 逐条对应 qabstractitemview.cpp:3903-3930：
 *          ① `XStyleOptionViewItem_init` 承担 option 构造（type + 零初始化；
 *             其中 rect 保持空矩形——Qt 的 initViewItemOption 末尾也显式
 *             `option->rect = QRect()`，条目矩形不是 sizeHint 的输入）；
 *          ② `XAbstractItemView_initViewItemOption_base` 承担
 *             `initFrom(this)` 的状态收口与 decorationSize / 装饰位置/
 *             对齐 / displayAlignment / textElideMode /
 *             showDecorationSelected 一组字段；
 *          ③ 本函数补 `option->font = font()` 与 `option->widget = this`
 *             （initViewItemOption_base 因字体所有权契约不代填字体，见其
 *             头注②；这里以调用方持有的字体副本兜底，副本生命周期覆盖
 *             其后的全部委托调用）。
 *        与 Qt 的有界差异：① 基类无 `wrapItemText` 状态（换行由
 *        XTableView/XTreeView 在各自测高/绘制路径按 m_wordWrap 处理）⇒
 *        不置 WrapText 特性位；② `option->locale` 无对应承载。
 * @param self    目标视图（借用；可为 NULL，NULL 时只做静态零值初始化）。
 * @param opt     输出选项（必填）。
 * @param font    输出视图字体副本（`XWidget_font` 深拷贝；*hasFont 为真时
 *                调用方用完必须 `XClassDeinit`）。
 * @param hasFont 输出是否持有字体副本（必填）。
 */
static void xaiv_initSizeHintOption(const XAbstractItemView* self,
                                    XStyleOptionViewItem* opt,
                                    XFont* font, bool* hasFont)
{
    if (!opt || !font || !hasFont) return;
    *hasFont = false;
    XStyleOptionViewItem_init(opt, XStyleCE_ItemViewItem);
    XAbstractItemView_initViewItemOption_base(self, opt);
    if (self) {
        *font = XWidget_font((const XWidget*)self);
        *hasFont = true;
        opt->m_font = font;
        opt->m_widget = (const XObject*)self;
    }
}
#endif /* XSTYLE_ON */

/** @brief sizeHintForColumn 虚槽的基类缺省（逐行问生效委托 SizeHint 取
 *         最大宽，对标 QAbstractItemView::sizeHintForColumn，
 *         qabstractitemview.cpp:3208-3228）。
 *  @details Qt 原文循环（:3215-3227）：
 *           `ensurePolished(); QStyleOptionViewItem option;
 *            initViewItemOption(&option); int width = 0;
 *            for (r in 0..rowCount-1) { index=model->index(r,column);
 *              if (editor) width = qMax(width, editor->sizeHint().width());
 *              if (delegate) width = qMax(width,
 *                                         delegate->sizeHint(option,index).width()); }`
 *           ⇒ ① 委托解析与 sizeHint 逐行进行（**不基于 visualRect**）；
 *           ② 有编辑器时取 `editor->sizeHint().width()`（注意与行方向的
 *           `editor->height()` 不同——照抄 Qt 原文的不对称口径）；
 *           ③ 基类**无采样/上限**（resizeContentsPrecision 是 Qt
 *           QTableView::sizeHintForColumn 的覆写口径，不在
 *           QAbstractItemView 基类；本库 XTableView 的
 *           resizeColumnToContents 已有自己的 precision 上限，不动）。
 *           编辑器差异：本库只有当前临时编辑会话（m_editor）持有真控件；
 *           持久编辑器仅承载打开标记、无控件可度量（有界差异）。
 *           XSTYLE_ON=0 裁剪构建保留旧 visualRect 统计口径。 */
static int VXAbstractItemView_sizeHintForColumn(const XAbstractItemView* self,
                                               int column)
{
    if (!self || !self->m_model) return -1;
    /* 〔view-root〕列界与行枚举按根下有效维度（Qt sizeHintForColumn 以
     * rowCount(d->root)/columnCount(d->root) 定界，:3181-3191）。 */
    if (column < 0 || column >= XAbstractItemView_rootColumnCount(self))
        return -1;
    /* Qt :3215 `ensurePolished()`（幂等；无样式裁剪档同样存在）。 */
    XWidget_ensurePolished((XWidget*)self);
#if XSTYLE_ON
    {
        XAbstractItemView* view = (XAbstractItemView*)self;
        XStyleOptionViewItem opt;
        XFont viewFont;
        bool hasFont = false;
        int width = 0;
        int rows = XAbstractItemView_rootRowCount(self);
        int r;
        xaiv_initSizeHintOption(self, &opt, &viewFont, &hasFont);
        for (r = 0; r < rows; ++r) {
            XItemDelegate* delegate;
            XSize sh;
            /* 编辑器分支（Qt :3223-3224）：该格有打开的编辑器则计入
             * `editor->sizeHint().width()`。2026-11-24 V5 收口：Qt 的
             * editorForIndex 含**持久编辑器**（indexEditorHash），此前只查
             * 瞬时 m_editor ⇒ 持久编辑器不参与列宽测算（终审 medium 发现）。 */
            if (self->m_editor && self->m_editRow == r &&
                self->m_editCol == column) {
                XSize eh = XWidget_sizeHint_base(self->m_editor);
                if (eh.width > width) width = eh.width;
            }
            {
                XWidget* const* pe = xaiv_persistentEditorSlot(self, r, column);
                if (pe && *pe) {
                    XSize eh = XWidget_sizeHint_base(*pe);
                    if (eh.width > width) width = eh.width;
                }
            }
            delegate = XAbstractItemView_resolveDelegate(view, r, column);
            if (!delegate) continue; /* Qt：无委托该格不参与取最大。 */
            sh = XItemDelegate_sizeHint_base(delegate, &opt, view, r,
                                             column);
            if (sh.width > width) width = sh.width;
        }
        if (hasFont) XClassDeinit((XClass*)&viewFont);
        return width;
    }
#else
    {
        XRect rect;
        int row;
        int max = 0;
        for (row = 0; row < XAbstractItemView_rootRowCount(self); ++row) {
            if (!XAbstractItemView_visualRect_base(self, row, column, &rect))
                continue;
            if (rect.width > max) max = rect.width;
        }
        return max;
    }
#endif
}

/** @brief sizeHintForRow 虚槽的基类缺省（逐列问生效委托 SizeHint 取最大
 *         高，对标 QAbstractItemView::sizeHintForRow，
 *         qabstractitemview.cpp:3177-3198）。
 *  @details Qt 原文循环（:3184-3197）：
 *           `ensurePolished(); QStyleOptionViewItem option;
 *            initViewItemOption(&option); int height = 0;
 *            for (c in 0..columnCount-1) { index=model->index(row,c);
 *              if (editor) height = qMax(height, editor->height());
 *              if (delegate) height = qMax(height,
 *                                          delegate->sizeHint(option,index).height()); }`
 *           ⇒ 同 sizeHintForColumn 的委托/边界口径；与列方向的差异只在
 *           编辑器分支取**实际高**（`editor->height()`，Qt 原文如此）。
 *           XSTYLE_ON=0 裁剪构建保留旧 visualRect 统计口径。 */
static int VXAbstractItemView_sizeHintForRow(const XAbstractItemView* self,
                                            int row)
{
    if (!self || !self->m_model) return -1;
    /* 〔view-root〕行界与列枚举按根下有效维度（Qt sizeHintForRow 同以
     * rowCount(d->root)/columnCount(d->root) 定界，:3181-3189）。 */
    if (row < 0 || row >= XAbstractItemView_rootRowCount(self)) return -1;
    /* Qt :3184 `ensurePolished()`。 */
    XWidget_ensurePolished((XWidget*)self);
#if XSTYLE_ON
    {
        XAbstractItemView* view = (XAbstractItemView*)self;
        XStyleOptionViewItem opt;
        XFont viewFont;
        bool hasFont = false;
        int height = 0;
        int colCount = XAbstractItemView_rootColumnCount(self);
        int c;
        xaiv_initSizeHintOption(self, &opt, &viewFont, &hasFont);
        for (c = 0; c < colCount; ++c) {
            XItemDelegate* delegate;
            XSize sh;
            /* 编辑器分支（Qt :3192-3193）：该格有打开的编辑器则计入
             * `editor->height()`（实际高，不是 sizeHint 高）。2026-11-24
             * V5 收口：同列分支，持久编辑器也计入（Qt editorForIndex 口径）。 */
            if (self->m_editor && self->m_editRow == row &&
                self->m_editCol == c) {
                int eh = XWidget_height(self->m_editor);
                if (eh > height) height = eh;
            }
            {
                XWidget* const* pe = xaiv_persistentEditorSlot(self, row, c);
                if (pe && *pe) {
                    int eh = XWidget_height(*pe);
                    if (eh > height) height = eh;
                }
            }
            delegate = XAbstractItemView_resolveDelegate(view, row, c);
            if (!delegate) continue; /* Qt：无委托该格不参与取最大。 */
            sh = XItemDelegate_sizeHint_base(delegate, &opt, view, row, c);
            if (sh.height > height) height = sh.height;
        }
        if (hasFont) XClassDeinit((XClass*)&viewFont);
        return height;
    }
#else
    {
        XRect rect;
        int col;
        int max = 0;
        for (col = 0; col < XAbstractItemView_rootColumnCount(self); ++col) {
            if (!XAbstractItemView_visualRect_base(self, row, col, &rect))
                continue;
            if (rect.height > max) max = rect.height;
        }
        return max;
    }
#endif
}

/** @brief 行尺寸提示对外入口：按虚表槽分派（对标 virtual sizeHintForRow，
 *         qabstractitemview.h:177；派生可覆写）。 */
int XAbstractItemView_sizeHintForRow(const XAbstractItemView* self, int row)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return -1;
    if (!XClassGetVirtualFunc(self, EXAbstractItemView_SizeHintForRow, bool))
        return VXAbstractItemView_sizeHintForRow(self, row);
    return XClassGetVirtualFunc(self, EXAbstractItemView_SizeHintForRow,
                                int (*)(const XAbstractItemView*, int))(
        self, row);
}

/** @brief 列尺寸提示对外入口：按虚表槽分派（对标 virtual sizeHintForColumn，
 *         qabstractitemview.h:178）。 */
int XAbstractItemView_sizeHintForColumn(const XAbstractItemView* self,
                                        int column)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return -1;
    if (!XClassGetVirtualFunc(self, EXAbstractItemView_SizeHintForColumn, bool))
        return VXAbstractItemView_sizeHintForColumn(self, column);
    return XClassGetVirtualFunc(self, EXAbstractItemView_SizeHintForColumn,
                                int (*)(const XAbstractItemView*, int))(
        self, column);
}

bool XAbstractItemView_sizeHintForIndex(const XAbstractItemView* self,
                                        int row, int column,
                                        int* outWidth, int* outHeight)
{
    if (outWidth) *outWidth = 0;
    if (outHeight) *outHeight = 0;
    if (!self) return false;
    /* 索引有效性（对标 Qt `QAbstractItemViewPrivate::isIndexValid`，
     * qabstractitemview_p.h:252-254：行列均 >=0 且索引属于本视图模型）。
     * 本库平铺模型再按 m_rows/m_cols 夹紧——Qt 侧越界索引由
     * QAbstractItemModel::index() 判无效后产不出有效 QModelIndex，实际
     * 等价。 */
    /* 〔view-root〕有效性按根下有效维度（Qt isIndexValid = 索引在
     * d->root 下可产）。 */
    if (!self->m_model || row < 0 || column < 0 ||
        row >= XAbstractItemView_rootRowCount(self) ||
        column >= XAbstractItemView_rootColumnCount(self))
        return false;
#if XSTYLE_ON
    {
        XAbstractItemView* view = (XAbstractItemView*)self;
        XItemDelegate* delegate = XAbstractItemView_resolveDelegate(
            view, row, column);
        XStyleOptionViewItem opt;
        XFont viewFont;
        bool hasFont = false;
        XSize sh;
        /* Qt :3150-3158：
         *   `if (!d->isIndexValid(index)) return QSize();
         *    const auto delegate = itemDelegateForIndex(index);
         *    QStyleOptionViewItem option; initViewItemOption(&option);
         *    return delegate ? delegate->sizeHint(option, index) : QSize();`
         * ⇒ 委托解析走行级 → 列级 → 视图委托 → 内建默认委托；本库
         * resolveDelegate 对非空视图恒有委托（缺省懒创建内建默认委托，
         * 同 Qt 视图构造即持有 QStyledItemDelegate），故仅 self 为空时
         * 返回 false。**返回委托 sizeHint，不读 visualRect**。 */
        if (!delegate) return false;
        xaiv_initSizeHintOption(self, &opt, &viewFont, &hasFont);
        sh = XItemDelegate_sizeHint_base(delegate, &opt, view, row, column);
        if (hasFont) XClassDeinit((XClass*)&viewFont);
        if (outWidth) *outWidth = sh.width;
        if (outHeight) *outHeight = sh.height;
        return true;
    }
#else
    {
        XRect rect;
        if (!XAbstractItemView_visualRect_base(self, row, column, &rect))
            return false;
        /* XSTYLE_ON=0 裁剪构建：无 option 构造原语，保留旧 visualRect 口径。 */
        if (outWidth) *outWidth = rect.width;
        if (outHeight) *outHeight = rect.height;
        return true;
    }
#endif
}

/** @brief scrollTo 虚槽的**基类缺省**（对标 QAbstractItemView::scrollTo；
 *         Qt 侧为**纯虚**（qabstractitemview.h:173），本基类给出缺省口径
 *         = 按 EnsureVisible 提示滚动到该条目）。
 *  @details Qt 的 scrollTo(index, hint) 在本库拆成 scrollTo(row,col) 与
 *           scrollToHint(row,col,hint) 两个入口；**本槽对应前者**（缺省
 *           EnsureVisible）。派生视图覆写本槽即可接管滚动落点。 */
static void VXAbstractItemView_scrollTo(XAbstractItemView* self, int row,
                                       int column)
{
    XAbstractItemView_scrollToHint(self, row, column,
                                   XAbstractItemViewScrollHint_EnsureVisible);
}

/** @brief 滚动到条目对外入口：按虚表槽分派（对标 `virtual void
 *         scrollTo(const QModelIndex&, ScrollHint=EnsureVisible) = 0`，
 *         qabstractitemview.h:173；派生可覆写）。
 *  @details 〔2026-11-21 开放〕此前是普通函数、不在虚表 ⇒ 派生视图无法
 *           按自身几何决定滚动落点（Qt 里 QTableView/QListView 各自按
 *           表头/行高算落点）。
 *           槽缺省注册为 VXAbstractItemView_scrollTo（基类口径），派生
 *           覆写里应先用 `XClass_Parent(XAbstractItemView,
 *           EXAbstractItemView_ScrollTo, …)` 调基类再补自己的几何。 */
void XAbstractItemView_scrollTo(XAbstractItemView* self, int row, int column)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return;
    if (!XClassGetVirtualFunc(self, EXAbstractItemView_ScrollTo, bool)) {
        VXAbstractItemView_scrollTo(self, row, column); /* 槽未注册：退回基类。 */
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_ScrollTo,
                         void (*)(XAbstractItemView*, int, int))(self, row,
                                                                column);
}

void XAbstractItemView_scrollToHint(XAbstractItemView* self, int row,
                                    int column, int hint)
{
    XAbstractScrollArea* area;
    XWidget* viewport;
    XRect rect;
    XScrollBar* vbar;
    XScrollBar* hbar;
    int visibleW;
    int visibleH;
    int value;
    int target;
    if (!self || row < 0 || column < 0) return;
    if (!XAbstractItemView_visualRect_base(self, row, column, &rect)) return;
    area = (XAbstractScrollArea*)self;
    viewport = XAbstractScrollArea_viewport(area);
    visibleW = viewport ? XWidget_width(viewport) : 0;
    visibleH = viewport ? XWidget_height(viewport) : 0;
    if (visibleW < 0) visibleW = 0;
    if (visibleH < 0) visibleH = 0;
    vbar = XAbstractScrollArea_verticalScrollBar(area);
    hbar = XAbstractScrollArea_horizontalScrollBar(area);
    /* 垂直方向：EnsureVisible 区分目标在可视区上方（IndexAbove → 顶端
     * 对齐）与下方（IndexBelow → 底端对齐）；其余提示按字面定位。
     * setValue 内部收敛进 [minimum, maximum]，内容尺寸由派生视图维护。 */
    if (vbar) {
        value = XScrollBar_value(vbar);
        target = value;
        switch (hint) {
        case XAbstractItemViewScrollHint_PositionAtTop:
            target = rect.y;
            break;
        case XAbstractItemViewScrollHint_PositionAtBottom:
            target = rect.y + rect.height - visibleH;
            break;
        case XAbstractItemViewScrollHint_PositionAtCenter:
            target = rect.y + rect.height / 2 - visibleH / 2;
            break;
        case XAbstractItemViewScrollHint_EnsureVisible:
        default:
            if (rect.y < value)
                target = rect.y;
            else if (rect.y + rect.height > value + visibleH)
                target = rect.y + rect.height - visibleH;
            break;
        }
        XScrollBar_setValue(vbar, target);
    }
    /* 水平方向：语义同垂直方向（左右对称替换上下）。 */
    if (hbar) {
        value = XScrollBar_value(hbar);
        target = value;
        switch (hint) {
        case XAbstractItemViewScrollHint_PositionAtTop:
            target = rect.x;
            break;
        case XAbstractItemViewScrollHint_PositionAtBottom:
            target = rect.x + rect.width - visibleW;
            break;
        case XAbstractItemViewScrollHint_PositionAtCenter:
            target = rect.x + rect.width / 2 - visibleW / 2;
            break;
        case XAbstractItemViewScrollHint_EnsureVisible:
        default:
            if (rect.x < value)
                target = rect.x;
            else if (rect.x + rect.width > value + visibleW)
                target = rect.x + rect.width - visibleW;
            break;
        }
        XScrollBar_setValue(hbar, target);
    }
}

void XAbstractItemView_scrollToTop(XAbstractItemView* self)
{
    XScrollBar* bar;
    if (!self) return;
    bar = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)self);
    if (bar) XScrollBar_setValue(bar, XScrollBar_minimum(bar));
}

void XAbstractItemView_scrollToBottom(XAbstractItemView* self)
{
    XScrollBar* bar;
    if (!self) return;
    bar = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)self);
    if (bar) XScrollBar_setValue(bar, XScrollBar_maximum(bar));
}

/* ==================== 模型与选择 ==================== */

XAbstractItemModel* XAbstractItemView_model(const XAbstractItemView* self)
{ return self ? self->m_model : NULL; }

static void xaiv_modelRefreshSlot(XObject* receiver, XVarList* args);
/* 〔2026-11-30 §4515 欠账②视图侧收口〕move 信号的视图级 current 跟随槽
 * （定义在本文件后段 setModel 之前；rowsMoved/columnsMoved 各一条并行
 * 连接）。 */
static void xaiv_modelRowsMovedFollowSlot(XObject* receiver, XVarList* args);
static void xaiv_modelColsMovedFollowSlot(XObject* receiver, XVarList* args);

/* ==================== [§4515 欠账②视图侧收口] move 信号 current 跟随 ====================
 * Qt 的视图当前项（QAbstractItemViewPrivate::current）是持久索引，模型
 * moveRows 内 movePersistentIndexes 自动跟随、无任何视图侧代码；本库
 * m_currentRow/m_currentColumn 是平面 int ⇒ 在 rowsMoved/columnsMoved
 * 消费处按信号载荷做单轴块映射。与 XItemSelectionModel.c 的 xism_mapAxis
 * **同式同源**（同一套公式两处落码、各自 .c static，注释互指；交叉锁
 * XItemSelectionModel.selectionFollowsRowMove/ColumnMove 与
 * XListView.internalMoveDropReordersRowsAndSelectionFollows 在同一 move
 * 场景下同时锁定 selection 侧与 current 侧 ⇒ 两套实现漂移即红）。 */

/** @brief 单轴块映射：v∈源块随块搬移、夹段整体平移、块外不动
 *         （公式与 xism_mapAxis 逐字同源：dest>first 时源块落
 *         [dest-count,dest-1]、夹段 (last,dest) 左移 count；dest<first
 *         时源块落 [dest,dest+count-1]、夹段 [dest,first) 右移 count）。 */
static int xaiv_mapMoveAxis(int v, int first, int last, int dest)
{
    int count = last - first + 1;
    if (v >= first && v <= last)
        return dest > first ? dest - count + (v - first)
                            : dest + (v - first);
    if (dest > last && v > last && v < dest) return v - count;
    if (dest < first && v >= dest && v < first) return v + count;
    return v;
}

/** @brief rowsMoved 并行槽：视图级 m_currentRow 块映射随行。
 *  @details moved 载荷按**移动前**下标解释，发射点在模型搬移完成之后，
 *           而 m_currentRow 届时无人动过 ⇒ 存的正是移动前值，映射即正确。
 *           刷新/编辑器几何交给并行连接的 xaiv_modelRefreshSlot（本槽只
 *           迁移当前行，moveRows 不改行数 ⇒ 与 refresh 的边界收敛无顺序
 *           依赖）。 */
static void xaiv_modelRowsMovedFollowSlot(XObject* receiver, XVarList* args)
{
    XAbstractItemView* view = (XAbstractItemView*)receiver;
    int first;
    int last;
    int dest;
    if (!view || !args || !view->m_model) return;
    /* XVarList 是同信号各 Direct 槽**共享的可变游标**：读前必须重置
     * （本信号上选择模型的 moved 槽先行消费 ⇒ 不重置就读到堆尾巴）。 */
    XVarList_start(args);
    first = XVarList_arg(args, int);
    last = XVarList_arg(args, int);
    dest = XVarList_arg(args, int);
    /* 载荷域校验（fail-closed，与 xism_moveMovedSlotImpl 同口径）：非法
     * 载荷不平移当前行。 */
    if (first < 0 || last < first || dest < 0) return;
    if (dest > XAbstractItemModel_rowCount(view->m_model)) return;
    if (view->m_currentRow >= 0)
        view->m_currentRow =
            xaiv_mapMoveAxis(view->m_currentRow, first, last, dest);
}

/** @brief columnsMoved 并行槽：视图级 m_currentColumn 块映射随列。 */
static void xaiv_modelColsMovedFollowSlot(XObject* receiver, XVarList* args)
{
    XAbstractItemView* view = (XAbstractItemView*)receiver;
    int first;
    int last;
    int dest;
    if (!view || !args || !view->m_model) return;
    /* 同上：共享游标读前重置。 */
    XVarList_start(args);
    first = XVarList_arg(args, int);
    last = XVarList_arg(args, int);
    dest = XVarList_arg(args, int);
    if (first < 0 || last < first || dest < 0) return;
    if (dest > XAbstractItemModel_columnCount(view->m_model)) return;
    if (view->m_currentColumn >= 0)
        view->m_currentColumn =
            xaiv_mapMoveAxis(view->m_currentColumn, first, last, dest);
}

/** @brief 模型销毁槽（对标 Qt QAbstractItemViewPrivate::modelDestroyed，
 *         qabstractitemview.cpp:3738-3742）：模型析构时置空绑定并作废
 *         当前/根索引。Qt 私有侧 model 也是裸指针 + destroyed 连接 ⇒
 *         本库同款；不置空则视图析构/换模型时会 deref 已释放模型。 */
static void xaiv_modelDestroyedSlot(XObject* receiver, XVarList* args)
{
    XAbstractItemView* self = (XAbstractItemView*)receiver;
    (void)args;
    if (!self) return;
    self->m_model = NULL;
    self->m_currentRow = -1;
    self->m_currentColumn = -1;
    self->m_rootRow = -1;
    self->m_rootCol = -1;
}

/** @brief setModel 虚槽基类缺省实现（派生未重载时的分派目标；2026-11-14
 *         契约收口：业务真身以 static VX* 直挂
 *         XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SetModel, ...)，
 *         对外只留 XAbstractItemView_setModel_base 分派入口）。 */
static void VXAbstractItemView_setModel(XAbstractItemView* self,
                                        XAbstractItemModel* model)
{
    if (!self) return;
    /* 对标 Qt QAbstractItemView::setModel 首行 `if (model == d->model)
     * return;`：同模型重复设置为空操作（不重连信号、不重置当前索引）。 */
    if (self->m_model == model) return;
    /* 模型替换前收敛打开的编辑器（提交分支落库旧模型后关闭；对标 Qt
     * setModel 关闭全部编辑器）。 */
    if (self->m_editor)
        XAbstractItemView_closeEditor(self, self->m_editor,
                                      XItemDelegateEndEditHint_NoHint);
    /* 对标 Qt：模型替换时断开旧模型信号、连接新模型信号（此前不
     * 连接，外部改模型后视图不刷新）。 */
    if (self->m_model) {
        XObject* m = (XObject*)self->m_model;
        /* destroyed 连接同批断开（换模型后旧模型析构不得清空新绑定）。 */
        XObject_disconnect(m, XSignal(XObject_destroyed_signal),
                             (XObject*)self, xaiv_modelDestroyedSlot);
        XObject_disconnect(m, XSignal(XAbstractItemModel_dataChanged_signal),
                             (XObject*)self, xaiv_modelRefreshSlot);
        /* 〔2026-12-08 B8②③〕dataChanged 槽已提为解码薄壳
         * xaiv_dataChangedSlot（提槽前旧连接槽名顺带在此补一条断链——
         * 旧行按 xaiv_modelRefreshSlot 断 dataChanged 是错位写点、恒空操作，
         * 新模型侧连接已是 xaiv_dataChangedSlot，不补则换模型后旧槽残留）。 */
        XObject_disconnect(m, XSignal(XAbstractItemModel_dataChanged_signal),
                             (XObject*)self, xaiv_dataChangedSlot);
        XObject_disconnect(m, XSignal(XAbstractItemModel_rowsAboutToBeRemoved_signal),
                             (XObject*)self, xaiv_rowsAboutToBeRemovedSlot);
        XObject_disconnect(m, XSignal(XAbstractItemModel_rowsInserted_signal),
                             (XObject*)self, xaiv_modelRefreshSlot);
        XObject_disconnect(m, XSignal(XAbstractItemModel_rowsRemoved_signal),
                             (XObject*)self, xaiv_modelRefreshSlot);
        XObject_disconnect(m, XSignal(XAbstractItemModel_modelReset_signal),
                             (XObject*)self, xaiv_modelResetSlot);
        XObject_disconnect(m, XSignal(XAbstractItemModel_columnsInserted_signal),
                             (XObject*)self, xaiv_modelRefreshSlot);
        XObject_disconnect(m, XSignal(XAbstractItemModel_columnsRemoved_signal),
                             (XObject*)self, xaiv_modelRefreshSlot);
        XObject_disconnect(m, XSignal(XAbstractItemModel_layoutChanged_signal),
                             (XObject*)self, xaiv_modelRefreshSlot);
        XObject_disconnect(m, XSignal(XAbstractItemModel_rowsMoved_signal),
                             (XObject*)self, xaiv_modelRefreshSlot);
        XObject_disconnect(m, XSignal(XAbstractItemModel_columnsMoved_signal),
                             (XObject*)self, xaiv_modelRefreshSlot);
        /* 〔§4515 欠账②视图侧收口〕move 跟随并行槽同批断开（漏断 = 换
         * 模型后旧槽仍被旧模型的 move 调 ⇒ 悬挂/错映射）。 */
        XObject_disconnect(m, XSignal(XAbstractItemModel_rowsMoved_signal),
                             (XObject*)self, xaiv_modelRowsMovedFollowSlot);
        XObject_disconnect(m, XSignal(XAbstractItemModel_columnsMoved_signal),
                             (XObject*)self, xaiv_modelColsMovedFollowSlot);
    }
    self->m_model = model;
    /* 〔2026-12-09 B8③ 返修〕行删除前置信号**先于**选择模型绑定接线：
     * Qt 的 setModel 在 qabstractitemview.cpp:738-739 接视图槽、
     * :759-768 才构造 QItemSelectionModel；本函数下方先建 ns 再统一
     * 接线，若不提前接，选择模型的同名槽（XItemSelectionModel.c 的
     * xism_modelRowsAboutToBeRemovedSlot）会先跑并按 start-1 迁移
     * current ⇒ SingleSelection 的「块后首个可见+启用行优先」口径丢失。
     * 提前接线后视图槽先执行：其 setCurrentIndex(next) 把 current 落到
     * 块外（删前坐标），选择模型槽看到 current 已出块不再二次迁移。 */
    if (model) {
        (void)XObject_connect(
            (XObject*)model,
            XSignal(XAbstractItemModel_rowsAboutToBeRemoved_signal),
            (XObject*)self, xaiv_rowsAboutToBeRemovedSlot,
            XConnectionType_Direct);
    }
    /* 行/列变化入口同步：模型替换使全部 (row,col) 失效，释放编辑器表
     * （持久编辑器 + setIndexWidget 条目控件**同表**）与 role 叠加存储表
     * （控件所有权归视图 ⇒ 随收回一并 deleteLater，同 Qt setModel→reset
     * 关闭全部编辑器）。 */
    xaiv_persistentRelease(self);
    xaiv_roleRelease(self);
    /* 〔2026-12-03 Qt 6.8 setModel 对齐〕模型变更 ⇒ **新建选择模型并换挂**
     * （qabstractitemview.cpp:759-768）：
     *     QItemSelectionModel *selection_model =
     *         new QItemSelectionModel(d->model, this);   // 以视图为 QObject 父
     *     connect(d->model, &QAbstractItemModel::destroyed,
     *             selection_model, &QItemSelectionModel::deleteLater);
     *     setSelectionModel(selection_model);
     * —— Qt 文档 :700-712 明确旧选择模型**不删**（可能被多个视图共享）：
     * 离位后作为视图子对象（自建时）/外部借用对象（外借时）存活到视图
     * 析构。新模型天然空 ⇒ 旧选择/旧当前索引全部失效（下方复位保留）。
     * 换挂走**公开虚槽入口** ⇒ 派生视图（表格/树/列表）的表头/桥同步自动
     * 生效。分配失败回退旧口径（重绑现有模型），视图保持可用。 */
    {
        XItemSelectionModel* ns = XItemSelectionModel_create();
        if (ns) {
            XObject_setParent((XObject*)ns, (XObject*)self);
            XItemSelectionModel_setModel(ns, model);
            /* 模型 destroyed → 自建选择模型 deleteLater（Qt :766-767）。
             * 选择模型自身的 modelDestroyed 槽只置空绑定（Qt
             * qitemselectionmodel.cpp:592 同位），本连接补「删除」半段；
             * 视图侧/表头侧的指针清理由换挂时统一接的
             * selectionModel destroyed → xaiv_selModelDestroyedSlot
             * 与派生覆写负责。 */
            if (model) {
                (void)XObject_connect(
                    (XObject*)model, XSignal(XObject_destroyed_signal),
                    (XObject*)ns, xaiv_selModelModelDestroyedSlot,
                    XConnectionType_Direct);
            }
            XAbstractItemView_setSelectionModel(self, ns);
            /* 新模型是视图自建（QObject 子对象）⇒ 来源标注回 1。
             * m_selModelOwned 只作来源标注、不驱动释放；setSelectionModel
             * 对任意入参一律记借用，这里为自建模型回填。 */
            if (self->m_selectionModel == ns)
                self->m_selModelOwned = 1;
        } else if (self->m_selectionModel) {
            /* 分配失败：保持旧口径（重绑现有选择模型），下方复位照旧。 */
            XItemSelectionModel_setModel(self->m_selectionModel, model);
        }
    }
    /* 换模型后此刻的**旧选择/旧当前索引全部失效**：Qt 6.8.0 实测
     * （QListView/QTreeView，先 setCurrentIndex 再 setModel）——
     * currentIndex().row() 变 -1、selectedIndexes().clear()；同源实测
     * QItemSelectionModel::setModel 自身亦复位当前索引与选择集合
     * （cur=1→-1、sel=1→0）。新选择模型天然空，这里再按 Qt 观测口径显式
     * 复位视图自存的当前项（幂等）。 */
    self->m_currentRow = -1;
    self->m_currentColumn = -1;
    /* 〔view-root〕根索引随模型替换一并失效（Qt setModel 末尾 reset() ⇒
     * setRootIndex(QModelIndex())，qabstractitemview.cpp:1146：旧根属于旧
     * 模型，对新模型已无归属）。 */
    self->m_rootRow = -1;
    self->m_rootCol = -1;
    if (self->m_selectionModel) XItemSelectionModel_clear(self->m_selectionModel);
    if (model) {
        XObject* m = (XObject*)model;
        /* [2026-12-02 ASan UAF 根修] 令牌一律用 XSignal(函数名)（以 NULL
         * 调信号函数只取 ID）；此前写成 `(size_t)X..._signal(model,...)`
         * 属**真实调用** ⇒ 建链时误发射一次，且模型析构后再断链会 deref
         * 已释放 model（ASan heap-use-after-free）。 */
#define XAIV_MODEL_CONNECT(sigFn, slotFn) \
    XObject_connect(m, XSignal(sigFn), (XObject*)self, \
                      slotFn, XConnectionType_Direct)
        /* 模型销毁 ⇒ 置空绑定（Qt qabstractitemview.cpp:728 同位）。 */
        XAIV_MODEL_CONNECT(XObject_destroyed_signal,
                           xaiv_modelDestroyedSlot);
        XAIV_MODEL_CONNECT(XAbstractItemModel_dataChanged_signal,
                           xaiv_dataChangedSlot);
        /* 〔2026-12-08 B8③ / 2026-12-09 返修〕行删除前置信号的连接已上移
         * 到「模型赋值之后、选择模型创建之前」（连接顺序须与 Qt
         * qabstractitemview.cpp:738-739 先于 :759-768 一致）——此处不再
         * 重复连接（重复 Direct 连接会让视图槽跑两遍）。 */
        XAIV_MODEL_CONNECT(XAbstractItemModel_rowsInserted_signal,
                           xaiv_modelRefreshSlot);
        XAIV_MODEL_CONNECT(XAbstractItemModel_rowsRemoved_signal,
                           xaiv_modelRefreshSlot);
        /* 〔2026-12-11 VIEW modelReset〕整体复位（Qt :752-753 → reset），
         * 不再走只夹当前行的 xaiv_modelRefreshSlot。 */
        XAIV_MODEL_CONNECT(XAbstractItemModel_modelReset_signal,
                           xaiv_modelResetSlot);
        XAIV_MODEL_CONNECT(XAbstractItemModel_columnsInserted_signal,
                           xaiv_modelRefreshSlot);
        XAIV_MODEL_CONNECT(XAbstractItemModel_columnsRemoved_signal,
                           xaiv_modelRefreshSlot);
        XAIV_MODEL_CONNECT(XAbstractItemModel_layoutChanged_signal,
                           xaiv_modelRefreshSlot);
        XAIV_MODEL_CONNECT(XAbstractItemModel_rowsMoved_signal,
                           xaiv_modelRefreshSlot);
        XAIV_MODEL_CONNECT(XAbstractItemModel_columnsMoved_signal,
                           xaiv_modelRefreshSlot);
        /* 〔§4515 欠账②视图侧收口〕move 跟随并行槽（视图级 current 的
         * 块映射；Qt 的视图 current 为持久索引自动跟随的 X 等价物）。 */
        XAIV_MODEL_CONNECT(XAbstractItemModel_rowsMoved_signal,
                           xaiv_modelRowsMovedFollowSlot);
        XAIV_MODEL_CONNECT(XAbstractItemModel_columnsMoved_signal,
                           xaiv_modelColsMovedFollowSlot);
#undef XAIV_MODEL_CONNECT
    }
    XWidget_update((XWidget*)self);
}

/** @brief setModel 虚槽对外唯一入口：直接按虚表槽分派（用户 2026-11-14
 *         定案）。_base 只做空/虚表守卫 + 一次 XClassGetVirtualFunc 查槽
 *         分派，不承载业务；不提供无后缀同名公开入口，也不通过另一函数
 *         二级转发。派生视图槽内回落基类口径用 XClass_Parent。 */
void XAbstractItemView_setModel_base(XAbstractItemView* self,
                                     XAbstractItemModel* model)
{
    if (!self || !XClassGetVtable((XClass*)self)) return;
    XClassGetVirtualFunc(self, EXAbstractItemView_SetModel,
                         void (*)(XAbstractItemView*,
                                  XAbstractItemModel*))(self, model);
}

/** @brief 模型信号统一刷新槽：收敛当前索引越界并重绘（对标 Qt 视图
 *         对 dataChanged/rowsInserted/rowsRemoved/modelReset 的自动
 *         响应；此前 setModel 不连接任何信号）。 */
static void xaiv_modelRefreshSlot(XObject* receiver, XVarList* args)
{
    XAbstractItemView* view = (XAbstractItemView*)receiver;
    XAbstractItemModel* model;
    if (!view) return;
    model = view->m_model;
    if (model) {
        /* 〔view-root〕收敛按根下有效维度（根有效时结构变化经根子表
         * 计数反映；根无效 = 既有顶层口径）。 */
        if (view->m_currentRow >= XAbstractItemView_rootRowCount(view))
            view->m_currentRow = XAbstractItemView_rootRowCount(view) - 1;
        if (view->m_currentColumn >= XAbstractItemView_rootColumnCount(view))
            view->m_currentColumn = XAbstractItemView_rootColumnCount(view) - 1;
    }
    /* 编辑格随行/列删除失效：放弃分支关闭（不写已失效坐标，对标 Qt
     * 对删除索引处编辑器的收回）。 */
    if (view->m_editor && model &&
        (view->m_editRow >= XAbstractItemView_rootRowCount(view) ||
         view->m_editCol >= XAbstractItemView_rootColumnCount(view)))
        XAbstractItemView_closeEditor(view, view->m_editor,
                                      XItemDelegateEndEditHint_RevertModelCache);
    /* 结构变化（行增删/重置/布局）⇒ 持久编辑器随新几何重摆/隐藏
     * （对标 Qt 结构信号处理器里的 updateEditorGeometries）。 */
    XAbstractItemView_updateEditorGeometries(view);
    XWidget_update((XWidget*)view);
}

/** @brief 模型 modelReset 信号槽：视图 reset（对标 Qt
 *         qabstractitemview.cpp:752-753 `connect(model, modelReset,
 *         this, &QAbstractItemView::reset)`）。
 *        旧接线把 modelReset 接到 xaiv_modelRefreshSlot，只把当前行夹到
 *        新行数 ⇒ 选区与根索引残留、当前项不真复位；这里改接**虚表 reset
 *        入口**，派生视图（树展开/隐藏行、表隐藏列）的覆写自动生效。 */
static void xaiv_modelResetSlot(XObject* receiver, XVarList* args)
{
    XAbstractItemView* view = (XAbstractItemView*)receiver;
    (void)args;
    if (!view) return;
    XAbstractItemView_reset(view);
}

/** @brief 区间内已开编辑器重载 setEditorData（Qt QAbstractItemViewPrivate::
 *         updateEditorData，qabstractitemview.cpp:4502-4530）。
 *  @details 持久编辑器逐格命中 ⇒ setEditorData（本仓 2026-11-24 V5 起的
 *           既有口径，锁在 dataChanged 数据跟随用例里）；瞬时会话编辑器由
 *           `includeTransient` 决定是否一并刷新：
 *           - **dataChanged 路径传 false**（保持 V5 前行为：外部写模型不去
 *             覆盖用户正在键入的文本；Qt 侧以 isStatic 位区分——持久编辑器
 *             isStatic=true、瞬时不跳过，qabstractitemview.cpp:4516，本仓反向
 *             取其可用半边，见下「有界差异」）。
 *           - **updateEditorData 虚槽缺省传 true**（语义即 Qt 文档「更新已
 *             开编辑器的显示数据」，Qt 该入口覆盖瞬时编辑器，
 *             qabstractitemview.cpp:2818-2822）。
 *           **有界差异**：Qt 的 dataChanged 会刷新**瞬时**编辑器而**不**刷新
 *           持久编辑器（:3417-3429 + :4516）；本仓 V5 定案的 dataChanged
 *           口径是刷新**持久**编辑器（修「外部 setData 后编辑器显示旧值 +
 *           关闭回滚造成数据丢失」），两者不互换。
 *           **全量口径** = 任一参数 < 0（Qt 用无效 QModelIndex 表达全量）。
 *  @param self 目标视图。
 *  @param tlRow 左上行（<0 = 全量）。 @param tlCol 左上列（<0 = 全量）。
 *  @param brRow 右下行（<0 = 全量）。 @param brCol 右下列（<0 = 全量）。
 *  @param includeTransient 是否一并刷新瞬时会话编辑器。
 */
static void xaiv_updateEditorDataRange(XAbstractItemView* self, int tlRow,
                                       int tlCol, int brRow, int brCol,
                                       bool includeTransient)
{
    bool all;
    int r0;
    int c0;
    int r1;
    int c1;
    int r;
    int c;
    if (!self) return;
    all = (tlRow < 0 || tlCol < 0 || brRow < 0 || brCol < 0);
    /* ① 瞬时会话编辑器（仅 updateEditorData 全量路径刷新）。 */
    if (includeTransient && self->m_editor && self->m_editRow >= 0 &&
        self->m_editCol >= 0) {
        bool in = all || (self->m_editRow >= tlRow && self->m_editRow <= brRow &&
                          self->m_editCol >= tlCol && self->m_editCol <= brCol);
        if (in) {
            XItemDelegate* d =
                xaiv_resolveDelegate(self, self->m_editRow, self->m_editCol);
            if (d)
                XItemDelegate_setEditorData_base(d, self->m_editor, self,
                                                 self->m_editRow,
                                                 self->m_editCol);
        }
    }
    /* ② 持久编辑器（区间 clamp 进持久表维度；表未建即空转）。 */
    if (self->m_persistentRows <= 0 || self->m_persistentCols <= 0) return;
    r0 = all ? 0 : tlRow;
    c0 = all ? 0 : tlCol;
    r1 = all ? self->m_persistentRows - 1 : brRow;
    c1 = all ? self->m_persistentCols - 1 : brCol;
    if (r1 >= self->m_persistentRows) r1 = self->m_persistentRows - 1;
    if (c1 >= self->m_persistentCols) c1 = self->m_persistentCols - 1;
    for (r = r0; r <= r1; ++r) {
        XWidget* const* pe;
        XItemDelegate* d;
        if (r < 0 || r >= self->m_persistentRows) continue;
        for (c = c0; c <= c1; ++c) {
            bool* staticFlag;
            if (c < 0 || c >= self->m_persistentCols) continue;
            pe = xaiv_persistentEditorSlot(self, r, c);
            if (!pe || !*pe) continue;
            /* [2026-11-26 indexWidget] Qt 6.8
             * `QAbstractItemViewPrivate::updateEditorData` 首道判定
             * `if (it.value().isStatic || !editor || …) continue;`
             * （qabstractitemview.cpp:4516）⇒ **setIndexWidget 的条目控件
             * 不是条目编辑器，不参与 setEditorData 刷新**（否则同表后
             * dataChanged 会把模型文本灌进用户挂的控件——若那控件恰好是
             * 行编辑系就直接改写其文本）。 */
            staticFlag = xaiv_persistentStaticSlotForWrite(self, r, c);
            if (staticFlag && *staticFlag) continue;
            d = xaiv_resolveDelegate(self, r, c);
            if (d) XItemDelegate_setEditorData_base(d, *pe, self, r, c);
        }
    }
}

/** @brief dataChanged 信号解码薄壳：解五参载荷后转调虚槽分派入口
 *         〔2026-12-08 B8② 提槽，A1 提槽同款「薄壳只解码」〕。 */
static void xaiv_dataChangedSlot(XObject* receiver, XVarList* args)
{
    XAbstractItemView* view = (XAbstractItemView*)receiver;
    if (!view || !args) return;
    /* Qt 五参数形状：左上 (row,col) + 右下 (row,col) + roles 位掩码。
     * XVarList_args_5 内含 XVarList_start（重置共享游标）+ 声明。 */
    XVarList_args_5(args, int, r1, int, c1, int, r2, int, c2, int, roles);
    XAbstractItemView_dataChanged_base(view, r1, c1, r2, c2, roles);
}

/** @brief dataChanged 虚槽的**基类缺省**：变更区间窄化失效 + 区间编辑器
 *         刷新，外加 roles 差异化闸（B8②，台账 §六「roles 载荷分发」收口）。
 *  @details 对标 Qt QAbstractItemView::dataChanged → d->update(变更
 *           索引区间)；此前与结构信号共用整视图刷新槽——模型里写一格
 *           （真机轮询 10ms 逐格写）就把整表拖成视口带整刷，触摸阵发
 *           与稳态 CPU 的大头之一。格滚出视口/越界（visualRect 失败）
 *           即免失效；当前索引越界收敛与编辑器失效是结构变化语义，
 *           留在共享刷新槽（rows/cols/reset/layout）不在此重复。
 *
 *           [B8② roles 差异化闸] Qt 基类对 roles 是 `Q_UNUSED`
 *           （qabstractitemview.cpp:3412）——roles 的 Qt 真实消费方是
 *           QHeaderView::dataChanged 的段尺寸闸（qheaderview.cpp:3089-3119
 *           roles 空才全量、否则只认 Display/Decoration/SizeHint/Font/
 *           ≥UserRole 才动段尺寸）。本库按同思路在基类槽入口做
 *           「可视/不可视」二分：
 *           ① roles == 0（未指明 = 全部角色，同模型发射侧口径）⇒ 全量
 *              既有语义（区间失效 + 编辑器刷新），逐位不变；
 *           ② roles 命中任一**可视角色** ⇒ 同全量既有语义。可视集 =
 *              Display(0)/Decoration(1)/Edit(2)/Font(6)/TextAlignment(7)/
 *              Background(8)/Foreground(9)/CheckState(10)/SizeHint(13)
 *              + UserRole(256) 及以上 + **未知位**（保守：自定义委托
 *              可能画任意角色，不知即重绘）；任务书点名的 Display/
 *              Decoration/CheckState 三角色全在可视集 ⇒ 重绘照旧；
 *           ③ roles 只含**不可视角色**（ToolTip(3)/StatusTip(4)/
 *              WhatsThis(5)）⇒ 整槽跳过：不失效区间、不刷编辑器——
 *              这些角色不进绘制通道（ToolTip 走 viewportEvent 咨询
 *              通道实时取数），重绘是白刷。 */
static void VXAbstractItemView_dataChanged(XAbstractItemView* self, int topRow,
                                           int topCol, int bottomRow,
                                           int bottomCol, int roles)
{
    XRect topLeft;
    XRect bottomRight;
    XRect dirty;
    /* 不可视角色位集 = 1<<ToolTip | 1<<StatusTip | 1<<WhatsThis = 0x38。 */
    const int XAIV_INVISIBLE_ROLES = (1 << 3) | (1 << 4) | (1 << 5);
    if (!self) return;
    if (roles != 0 && (roles & ~XAIV_INVISIBLE_ROLES) == 0)
        return;   /* 纯不可视角色变更：无可见变化可绘（差异化跳过）。 */
    if (topRow < 0 || topCol < 0) return;
    if (bottomRow < topRow) bottomRow = topRow;
    if (bottomCol < topCol) bottomCol = topCol;
    if (!XAbstractItemView_visualRect_base(self, topRow, topCol, &topLeft)) return;
    if (!XAbstractItemView_visualRect_base(self, bottomRow, bottomCol,
                                      &bottomRight)) return;
    /* 变化区间取两角并集（对标 QAbstractItemView::dataChanged 按
       topLeft..bottomRight 区间失效）——单格时两角相同，与旧口径等价。 */
    dirty.x = topLeft.x < bottomRight.x ? topLeft.x : bottomRight.x;
    dirty.y = topLeft.y < bottomRight.y ? topLeft.y : bottomRight.y;
    {
        int right1 = topLeft.x + topLeft.width;
        int right2 = bottomRight.x + bottomRight.width;
        int bottom1 = topLeft.y + topLeft.height;
        int bottom2 = bottomRight.y + bottomRight.height;
        dirty.width = (right1 > right2 ? right1 : right2) - dirty.x;
        dirty.height = (bottom1 > bottom2 ? bottom1 : bottom2) - dirty.y;
    }
    /* [2026-11-24 V5 收口] 刷新变化区间内的持久编辑器文本（Qt
     * QAbstractItemViewPrivate::updateEditorData，qabstractitemview.cpp:
     * 3409-3423：dataChanged 对区间内非 static 编辑器逐个 setEditorData）。
     * 〔2026-11-25 B2④〕循环抽成 xaiv_updateEditorDataRange（区间口径不变），
     * 与 updateEditorData 虚槽的全量路径共用同一实现。 */
    /* [2026-11-25 终审 medium 收口] Qt 的私有 updateEditorData（
     * qabstractitemview.cpp:4502-4530）只跳过 isStatic（=setIndexWidget
     * 的静态条目控件，:3309/:3325），**持久与瞬时编辑器都刷**；旧实现传
     * includeTransient=false ⇒ 漏刷瞬时编辑器（方向相反的偏差；经 Qt 6.8
     * 探针实证：持久/瞬时都变、setIndexWidget 控件不变）。 */
    xaiv_updateEditorDataRange(self, topRow, topCol, bottomRow, bottomCol,
                               true);
    XWidget_updateRect((XWidget*)self, &dirty);
}

/** @brief dataChanged 虚槽对外唯一入口：按虚表槽分派（「虚函数入口只留
 *         `_base`」定案，同 XAbstractItemView_edit_base 契约；未绑虚表或
 *         槽未注册时回落基类缺省）。 */
void XAbstractItemView_dataChanged_base(XAbstractItemView* self, int topRow,
                                        int topCol, int bottomRow,
                                        int bottomCol, int roles)
{
    if (!self) return;
    /* 存在性探针用 bool 形（void 返回的槽不能取值判空，与
     * updateGeometries_base 同款写法），命中后再按真实签名分派。 */
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_DataChanged, bool)) {
        VXAbstractItemView_dataChanged(self, topRow, topCol, bottomRow,
                                       bottomCol, roles);
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_DataChanged,
                         void (*)(XAbstractItemView*, int, int, int, int,
                                  int))(self, topRow, topCol, bottomRow,
                                        bottomCol, roles);
}

/** @brief rowsAboutToBeRemoved 信号解码薄壳：解 (first,last) 闭区间后转调
 *         虚槽分派入口（B8③，A1 提槽同款「薄壳只解码」）。 */
static void xaiv_rowsAboutToBeRemovedSlot(XObject* receiver, XVarList* args)
{
    XAbstractItemView* view = (XAbstractItemView*)receiver;
    if (!view || !args) return;
    /* XVarList_args_2 内含 XVarList_start（重置共享游标）+ 声明，
     * 不可再预声明同名局部（会重定义）。 */
    XVarList_args_2(args, int, first, int, last);
    XAbstractItemView_rowsAboutToBeRemoved_base(view, first, last);
}

/** @brief 「可见 + 启用」行判定（Qt rowsAboutToBeRemoved 的
 *         `!isIndexHidden(next) && d->isIndexEnabled(next)` 对位，
 *         qabstractitemview.cpp:3514/:3531）：isIndexHidden 走虚槽
 *         （派生视图按自身隐藏语义覆写）、启用位查模型 flags。 */
static bool xaiv_rowVisibleEnabled(const XAbstractItemView* self, int row)
{
    int col;
    if (!self || !self->m_model) return false;
    if (XAbstractItemView_isIndexHidden_base(self, row, 0)) return false;
    col = self->m_currentColumn >= 0 ? self->m_currentColumn : 0;
    return (XAbstractItemModel_flags_base(self->m_model, row, col) &
            XItemFlag_ItemIsEnabled) != 0;
}

/** @brief rowsAboutToBeRemoved 虚槽的**基类缺省**（B8③，Qt
 *         qabstractitemview.cpp:3480-3565 对位）：删行**前置**信号里把
 *         当前项迁到合法位置 + 删除块上的会话编辑器收回。
 *  @details 载荷是**删前**闭区间 first..last（此刻模型行数尚未收缩，
 *           xaim_emitRows 在 removeRows 收缩前发，XAbstractItemModel.c:
 *           2721-2723）⇒ 迁移探测用的行号全是删前口径：
 *           ① SingleSelection 闸（Qt :3488-3492）：仅单选模式由**视图**
 *              迁移当前项。迁移目标按 Qt :3506-3536 探测（块后首个可见+
 *              启用行优先、否则块前向前、仍无 ⇒ 无效），然后走
 *              `XAbstractItemView_setCurrentIndex(next)` 的**公开入口**
 *              （Qt :3536 → :1098-1106）：同步选择模型当前索引、按
 *              selectionCommand 施加 ClearAndSelect（清旧选/选中目标）、
 *              发射 currentChanged（锚点重置、表格表头高亮、编辑器提交
 *              等既有链路全部生效）。**不再直写 m_currentRow/Column 镜像**
 *              （2026-12-09 返修：旧写法会让选择模型 current/选区停在
 *              已删行 ⇒ 列表/树双高亮、currentIndex 消费方读到已删行）。
 *              探测行号是删前坐标；平面镜像在选择模型侧的行删除槽静默
 *              平移后同步落到删后坐标（块后 −块长、块前不动）。
 *           ② 非单选：Qt 视图不迁移（selection model 自己迁移，
 *              qitemselectionmodel.cpp:649-664：start-1 优先 → end+1 →
 *              无效）。本库选择模型已同口径接线；视图另存平面镜像 ⇒
 *              这里按同一规则把镜像落到删后坐标（若选择模型槽已先行
 *              迁移——外挂模型连接序在前——则采纳其结果，不二次迁移）。
 *           ③ 删除块含当前项且删后无剩余行 ⇒ 当前项清空 + 清选区
 *              （Qt 扁平模型下由选择模型置无效 + 剔除选区，本库等价）。
 *           ④ 会话编辑器落在删除块内 ⇒ RevertModelCache 收回（Qt
 *              :3540-3564 删除块编辑器随块收回的对位——单格会话编辑器
 *              没有编辑器哈希表，一块判定即完整语义）。
 *           ⑤ 选择锚点随删除平移/失效（Qt 的 currentSelectionStartIndex
 *              是持久索引，模型机制自动跟随）：块后 −块长、块内清 -1。
 *           **登记差异**：Qt 首句 setState(CollapsingState)（:3484）不落
 *           ——本库视图状态机（m_state 2 位）无 Collapsing 值，结构删除
 *           与信号消费同帧同步完成，无重入窗口。 */
static void VXAbstractItemView_rowsAboutToBeRemoved(XAbstractItemView* self,
                                                    int first, int last)
{
    int rowCount;
    int totalToRemove;
    bool currentInBlock;
    if (!self || first < 0 || last < first) return;
    rowCount = XAbstractItemView_rootRowCount(self);
    if (rowCount <= 0 || first >= rowCount) return;
    if (last >= rowCount) last = rowCount - 1;   /* 块尾越界钳到界内。 */
    totalToRemove = last - first + 1;
    currentInBlock =
        (self->m_currentRow >= first && self->m_currentRow <= last);
    if (currentInBlock &&
        (XAbstractItemViewSelectionMode)self->m_selectionMode ==
            XAbstractItemViewSelectionMode_SingleSelection) {
        int col = self->m_currentColumn >= 0 ? self->m_currentColumn : 0;
        if (rowCount <= totalToRemove) {
            /* 删后无剩余行：清选区 + 当前项置无效（Qt 扁平模型由选择
             * 模型删除槽完成同一收口；先清选后置无效 = setCurrentIndex
             * 内 select 先于 currentChanged 的发射序）。 */
            if (self->m_selectionModel)
                XItemSelectionModel_clearSelection(self->m_selectionModel);
            XAbstractItemView_setCurrentIndex(self, -1, -1);
            /* 当前项变无效 ⇒ 锚点一并失效（Qt currentChanged 对无效
             * current 的 `currentSelectionStartIndex = current`，
             * qabstractitemview.cpp:3832-3835）。 */
            self->m_selectionAnchorRow = -1;
            self->m_selectionAnchorCol = -1;
        } else {
            int row = last + 1;
            int found = -1;
            bool foundAfterBlock = false;
            /* 向后找首个可见 + 启用行（Qt :3506-3518；当前列保持）。 */
            while (row < rowCount) {
                if (xaiv_rowVisibleEnabled(self, row)) {
                    found = row;
                    foundAfterBlock = true;
                    break;
                }
                ++row;
            }
            if (found < 0) {
                /* 向前找（Qt :3520-3534）。 */
                row = first - 1;
                while (row >= 0) {
                    if (xaiv_rowVisibleEnabled(self, row)) {
                        found = row;
                        break;
                    }
                    --row;
                }
            }
            if (found >= 0) {
                int postRow =
                    foundAfterBlock ? found - totalToRemove : found;
                /* Qt :3536 setCurrentIndex(next)：完整公开入口（双写选择
                 * 模型当前索引 + ClearAndSelect + currentChanged）。目标
                 * 用**删前**坐标：Qt 的 next 此刻仍是删前索引，选择模型
                 * 的删除槽随后看到 current 已在块外、只做块后静默平移。 */
                XAbstractItemView_setCurrentIndex(self, found, col);
                /* 本库 m_currentRow 是平面 int ⇒ 立即落删后坐标（与选择
                 * 模型删除槽的 −块长 规则同源）。 */
                self->m_currentRow = postRow;
            } else {
                /* Qt :3536 setCurrentIndex(无效)：SingleSelection 的
                 * selectionCommand 对无效索引仍是 ClearAndSelect
                 * （qabstractitemview.cpp:4140-4181）⇒ select 走 Clear
                 * 分支清空选区（qitemselectionmodel.cpp:1311-1314）。 */
                if (self->m_selectionModel)
                    XItemSelectionModel_clearSelection(self->m_selectionModel);
                XAbstractItemView_setCurrentIndex(self, -1, -1);
                self->m_selectionAnchorRow = -1;
                self->m_selectionAnchorCol = -1;
            }
        }
    } else if (currentInBlock) {
        /* 非单选：视图不迁移（Qt :3488 闸），选择模型自己迁移。本库视图
         * 另存平面镜像 ⇒ 同步落位；选择模型槽若已先跑（外挂模型连接序
         * 在前）则直接采纳其删后坐标，避免二次迁移。 */
        int smRow = -1;
        int smCol = -1;
        bool smValid =
            self->m_selectionModel &&
            XItemSelectionModel_currentIndex(self->m_selectionModel, &smRow,
                                             &smCol);
        if (smValid && !(smRow >= first && smRow <= last) &&
            smRow != self->m_currentRow) {
            self->m_currentRow = smRow;
            self->m_currentColumn = smCol;
        } else {
            int newRow = first > 0
                             ? first - 1
                             : (last < rowCount - 1 ? last + 1 : -1);
            int col = self->m_currentColumn >= 0 ? self->m_currentColumn : 0;
            if (newRow >= 0) {
                int postRow = newRow > last ? newRow - totalToRemove : newRow;
                /* 非单选不带选择命令（Qt 选择模型只改 current、不动
                 * 选区）⇒ NoUpdate。 */
                XAbstractItemView_setCurrentIndex_2(
                    self, newRow, col,
                    (int)XItemSelectionModelSelectionFlag_NoUpdate);
                self->m_currentRow = postRow;
                self->m_currentColumn = col;
            } else {
                XAbstractItemView_setCurrentIndex_2(
                    self, -1, -1,
                    (int)XItemSelectionModelSelectionFlag_NoUpdate);
                self->m_selectionAnchorRow = -1;
                self->m_selectionAnchorCol = -1;
            }
        }
    }
    /* ⑤ 选择锚点：Qt 的 currentSelectionStartIndex 是持久索引 ⇒ 块后
     *    平移、块内失效；本库平面字段显式同口径。 */
    if (self->m_selectionAnchorRow >= first &&
        self->m_selectionAnchorRow <= last) {
        self->m_selectionAnchorRow = -1;
        self->m_selectionAnchorCol = -1;
    } else if (self->m_selectionAnchorRow > last) {
        self->m_selectionAnchorRow -= totalToRemove;
    }
    /* 删除块上的会话编辑器随块收回（Qt :3540-3564 对位）：不写已删坐标
     * （提交无意义），Revert 放弃分支关闭。 */
    if (self->m_editor && self->m_editRow >= first && self->m_editRow <= last)
        XAbstractItemView_closeEditor(self, self->m_editor,
                                      XItemDelegateEndEditHint_RevertModelCache);
}

/** @brief rowsAboutToBeRemoved 虚槽对外唯一入口：按虚表槽分派（「虚函数
 *         入口只留 `_base`」定案；未绑虚表或槽未注册时回落基类缺省）。 */
void XAbstractItemView_rowsAboutToBeRemoved_base(XAbstractItemView* self,
                                                 int first, int last)
{
    if (!self) return;
    /* 存在性探针用 bool 形（同 updateGeometries_base），命中后按真实签名分派。 */
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_RowsAboutToBeRemoved,
                              bool)) {
        VXAbstractItemView_rowsAboutToBeRemoved(self, first, last);
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_RowsAboutToBeRemoved,
                         void (*)(XAbstractItemView*, int, int))(self, first,
                                                                 last);
}

/** @brief 垂直滚动条 valueChanged 钩子：滚到底 ⇒ canFetchMore/fetchMore
 *        （对标 Qt QAbstractItemView::verticalScrollbarValueChanged）。
 *
 *  @details Qt 6.8 `QAbstractItemView::verticalScrollbarValueChanged`
 *           （qabstractitemview.cpp:2890-2895）原文：
 *           ```cpp
 *           if (verticalScrollBar()->maximum() == value && !d->delayedPendingLayout
 *               && d->model->canFetchMore(d->root))
 *               d->model->fetchMore(d->root);
 *           ```
 *           即「**恰在滚到底**（value==maximum）且仍有增量时对**根索引**
 *           取一次」。本库把 `rootIndex()` 以 (m_rootRow,m_rootCol) 承载
 *           （缺省 -1 = 根）。派生视图的滚动布局入口各自覆写
 *           scrollContentsBy、不链基类，故本判定挂在滚动条信号本体上
 *           （与滚动区的 scrollContentsBy 连接并存，互不影响）。
 *
 *           取数后 `XAbstractItemView_doItemsLayout` 重算范围/几何
 *           （对标 Qt 由模型 rowsInserted 触发的 delayed layout；本库
 *           三视图的 doItemsLayout 虚槽即范围重算收口——XTableView/
 *           XListView/XTreeView 均覆写）。
 *
 *  @note `m_fetchingMore` 是重入门：fetchMore 内部若同步改动滚动条值
 *        （内容变长后范围重设可能夹带 valueChanged），不得再次嵌套取数。
 *
 *  @note 〔2026-11-25 A1 提槽〕本函数**降级为信号解码薄壳**：只把
 *        valueChanged 的首参 int 解出来并转调公开入口
 *        `XAbstractItemView_verticalScrollbarValueChanged`（该入口按虚槽
 *        EXAbstractItemView_VerticalScrollbarValueChanged 分派）。原函数体
 *        （编辑器重摆 + 滚到底取数 + 收门）搬进基类缺省
 *        `VXAbstractItemView_verticalScrollbarValueChanged`，逐条等价。
 */
static void xaiv_vScrollValueChangedSlot(XObject* receiver, XVarList* args)
{
    XAbstractItemView* view = (XAbstractItemView*)receiver;
    XScrollBar* vbar;
    int value = -1;
    if (!view) return;
    /* 载荷 = valueChanged(int) 的新值（XAbstractSlider.c 的 emitIntSignal）；
     * 老/异常连接无载荷时退回读滚动条当前值（A1 前的旧口径）。 */
    if (args) {
        XVarList_args_1(args, int, v_);
        value = v_;
    }
    if (value < 0) {
        vbar = XAbstractScrollArea_verticalScrollBar(
            (XAbstractScrollArea*)view);
        if (vbar) value = XScrollBar_value(vbar);
    }
    XAbstractItemView_verticalScrollbarValueChanged(view, value);
}

/** @brief verticalScrollbarValueChanged 虚槽的**基类缺省**（对标
 *         QAbstractItemView::verticalScrollbarValueChanged 的 Qt 缺省，
 *         qabstractitemview.h:228；qabstractitemview.cpp:2890）。
 *  @details 〔2026-11-25 A1 提槽〕函数体自原 static 信号槽原样搬入
 *           （逐条等价；唯一差异是滚动条新值改由形参 `value` 传入，
 *           与原 `XScrollBar_value(vbar)` 在读信号载荷时等值）。
 *           `value < 0`（未知）时退回读滚动条当前值，保持旧调用点零变化。 */
static void VXAbstractItemView_verticalScrollbarValueChanged(
    XAbstractItemView* self, int value)
{
    XScrollBar* vbar;
    XAbstractItemModel* model;
    int maximum;
    if (!self) return;
    /* V5：滚动/布局变化 ⇒ 持久编辑器随视口重摆（Qt 的
     * updateEditorGeometries 由滚动路径驱动；本库把滚动入口统一挂在这条
     * 信号上，三派生视图覆写的 scrollContentsBy 不链基类也无碍）。 */
    XAbstractItemView_updateEditorGeometries(self);
    model = self->m_model;
    if (!model || self->m_fetchingMore) return;
    vbar = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)self);
    if (!vbar) return;
    if (value < 0) value = XScrollBar_value(vbar);
    maximum = XScrollBar_maximum(vbar);
    if (value != maximum) return;
    if (!XAbstractItemModel_canFetchMore(model, self->m_rootRow,
                                         self->m_rootCol))
        return;
    self->m_fetchingMore = 1;
    XAbstractItemModel_fetchMore(model, self->m_rootRow, self->m_rootCol);
    /* 布局/滚动范围重算与持久编辑器重摆在**收门内**做（doItemsLayout 的
     * setRange 若夹带 valueChanged，重入门挡住递归再取；对标 Qt 的
     * delayedPendingLayout 门）。 */
    XAbstractItemView_doItemsLayout(self);
    XAbstractItemView_updateEditorGeometries(self);
    self->m_fetchingMore = 0;
}

/** @brief 垂直滚动条值变化公开入口：按虚槽分派（对标 qabstractitemview.h:228
 *         的 verticalScrollbarValueChanged protected virtual；派生可覆写）。
 *  @details 〔2026-11-25 A1 提槽〕此前只有文件内 static 信号槽、派生视图
 *           无法覆写；本入口为唯一公开分派点。未绑虚表或槽未注册时回落
 *           基类缺省 `VXAbstractItemView_verticalScrollbarValueChanged`。 */
void XAbstractItemView_verticalScrollbarValueChanged(XAbstractItemView* self,
                                                     int value)
{
    if (!self) return;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(
            self, EXAbstractItemView_VerticalScrollbarValueChanged, bool)) {
        VXAbstractItemView_verticalScrollbarValueChanged(self, value);
        return;
    }
    XClassGetVirtualFunc(
        self, EXAbstractItemView_VerticalScrollbarValueChanged,
        void (*)(XAbstractItemView*, int))(self, value);
}

/** @brief 水平滚动条 valueChanged 信号解码薄壳（对标 Qt 结构信号处理器的
 *         水平对称面）：只把 valueChanged 的首参 int 解出来并转调公开入口
 *         `XAbstractItemView_horizontalScrollbarValueChanged`（该入口按虚槽
 *         `EXAbstractItemView_HorizontalScrollbarValueChanged` 分派）。
 *  @details 〔2026-11-25 G1a③ 新增〕与垂直侧 `xaiv_vScrollValueChangedSlot`
 *           同款：载荷 = valueChanged(int) 的新值；无载荷/异常连接时退回读
 *           滚动条当前值。 */
static void xaiv_hScrollValueChangedSlot(XObject* receiver, XVarList* args)
{
    XAbstractItemView* view = (XAbstractItemView*)receiver;
    XScrollBar* hbar;
    int value = -1;
    if (!view) return;
    if (args) {
        XVarList_args_1(args, int, v_);
        value = v_;
    }
    if (value < 0) {
        hbar = XAbstractScrollArea_horizontalScrollBar(
            (XAbstractScrollArea*)view);
        if (hbar) value = XScrollBar_value(hbar);
    }
    XAbstractItemView_horizontalScrollbarValueChanged(view, value);
}

/** @brief horizontalScrollbarValueChanged 虚槽的**基类缺省**（对标
 *         QAbstractItemView::horizontalScrollbarValueChanged，
 *         qabstractitemview.h:229；Qt 实现 qabstractitemview.cpp:2903-2910）。
 *  @details 〔2026-11-25 G1a③ 提槽〕此前水平侧**连实现与接线都没有**。
 *           缺省取 Qt :2904-2905 的原文判定：
 *           `if (horizontalScrollBar()->maximum() == value
 *                && d->model->canFetchMore(d->root))
 *                d->model->fetchMore(d->root);`
 *           与垂直侧对称的库内适配（与 V5 同款，见
 *           `VXAbstractItemView_verticalScrollbarValueChanged` 注）：
 *           ① 任何值变化先 `updateEditorGeometries`（水平滚动同样要让持久
 *              编辑器随视口重摆；Qt 把这一步放在结构信号处理器的
 *              scrollContentsBy 路径，本库统一并到滚动收口）；
 *           ② 取数后 `doItemsLayout` 重算布局/滚动范围，再做一次编辑器
 *              几何重摆；重入门复用 `m_fetchingMore`（两轴取的是同一个
 *              模型/根索引的增量，互相不得嵌套取数）。
 *           **有界差异**：Qt :2906-2908 的 `checkMouseMove(viewport 内光标)`
 *           悬停校正本库无对应内部入口（垂直侧缺省同样未落点，两轴一致）。 */
static void VXAbstractItemView_horizontalScrollbarValueChanged(
    XAbstractItemView* self, int value)
{
    XScrollBar* hbar;
    XAbstractItemModel* model;
    int maximum;
    if (!self) return;
    XAbstractItemView_updateEditorGeometries(self);
    model = self->m_model;
    if (!model || self->m_fetchingMore) return;
    hbar = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)self);
    if (!hbar) return;
    if (value < 0) value = XScrollBar_value(hbar);
    maximum = XScrollBar_maximum(hbar);
    if (value != maximum) return;
    if (!XAbstractItemModel_canFetchMore(model, self->m_rootRow,
                                         self->m_rootCol))
        return;
    self->m_fetchingMore = 1;
    XAbstractItemModel_fetchMore(model, self->m_rootRow, self->m_rootCol);
    XAbstractItemView_doItemsLayout(self);
    XAbstractItemView_updateEditorGeometries(self);
    self->m_fetchingMore = 0;
}

/** @brief 水平滚动条值变化公开入口：按虚槽分派（对标 qabstractitemview.h:229
 *         的 horizontalScrollbarValueChanged protected virtual；派生可覆写）。
 *  @details 〔2026-11-25 G1a③ 新增〕此前水平侧无实现、无接线；本入口为
 *           唯一公开分派点。未绑虚表或槽未注册时回落基类缺省
 *           `VXAbstractItemView_horizontalScrollbarValueChanged`。 */
void XAbstractItemView_horizontalScrollbarValueChanged(XAbstractItemView* self,
                                                       int value)
{
    if (!self) return;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(
            self, EXAbstractItemView_HorizontalScrollbarValueChanged, bool)) {
        VXAbstractItemView_horizontalScrollbarValueChanged(self, value);
        return;
    }
    XClassGetVirtualFunc(
        self, EXAbstractItemView_HorizontalScrollbarValueChanged,
        void (*)(XAbstractItemView*, int))(self, value);
}

XItemSelectionModel* XAbstractItemView_selectionModel(
    const XAbstractItemView* self)
{
    return self ? self->m_selectionModel : NULL;
}

/** @brief setSelectionModel 虚槽的**基类缺省**（对标 QAbstractItemView::
 *         setSelectionModel，qabstractitemview.h:100；Qt 缺省 =
 *         校验选择模型与视图模型一致 + 迁移旧选择/旧当前索引 + 换连信号，
 *         qabstractitemview.cpp:790-828）。
 *  @details 〔2026-12-03 Qt 6.8 对齐（覆盖 2026-11-27 view-base 的两条
 *           有界差异）〕逐条对齐 Qt：
 *           ① **非空门**：`Q_ASSERT(selectionModel)`（:793）⇒ NULL 是无效
 *              入参。本库按 :792 `###` 注释写明的意图（"if the given model
 *              is null, we should use the original selection model"）落地：
 *              **保持原选择模型与全部状态不动**（不新建、不发回调）。
 *              旧实现「NULL ⇒ 重新懒创建」不是 Qt 语义，已作废。
 *           ② **模型门**：`selectionModel->model() != d->model` ⇒
 *              qWarning + return（:796-801）⇒ **拒收**，状态零变化。
 *              **未绑定模型（`model()==NULL`）同样拒收**：Qt 的
 *              `new QItemSelectionModel(model)` 恒带模型，nullptr 不等于
 *              d->model；本库 2026-11-27 的「未绑定入参补绑接受」有界差异
 *              已作废（唯一例外是视图自身尚无模型时，二者同为 NULL，坐标
 *              域一致，按同一等式自然放行）。
 *           ③ **所有权**：入参一律**借用**（Qt :782-786 文档"It is up to the
 *              application to delete the old selection model"）；**换挂时
 *              视图不删旧模型**（无论自建/外借，:806-812）——缺省模型是
 *              视图的 QObject 子对象（init 里 setParent，对齐 :759-762
 *              `new QItemSelectionModel(d->model, this)`），随视图析构回收；
 *              外部借用的旧模型由调用方负责。
 *           ④ 换连信号（:813-823）。
 *           〔2026-11-25 G3a〕补 Qt :824-826 的两虚槽回调：换模型后调
 *           `selectionChanged`（本库信号无载荷 ⇒ 无参槽）与
 *           `currentChanged(新当前, 旧当前)`；因本库视图**自存**当前项
 *           （m_currentRow/Col，Qt 一律读 selectionModel->currentIndex()），
 *           回调前先把新模型的当前索引同步回视图字段，表头高亮等下游
 *           （XTableView 的 currentChanged 覆写/表头选择模型指针）随虚槽
 *           链刷新。旧当前按 Qt :806-810 从**旧选择模型**取（换模型前捕获；
 *           旧模型为空时回落视图字段）。 */
static void VXAbstractItemView_setSelectionModel(XAbstractItemView* self,
                                                 XItemSelectionModel* sel)
{
    XItemSelectionModel* old;
    int oldRow;
    int oldCol;
    int newRow = -1;
    int newCol = -1;
    if (!self) return;
    /* ① 非空门（Qt :792-793）。注：Qt debug 的 Q_ASSERT 直接 abort、release
     * 会把选择模型置空（视图随即失能）；本库取 :792 `###` 注释的意图
     * 「保持原选择模型」⇒ 无状态变化的空操作。 */
    if (!sel) return;
    /* ② 模型门（Qt :796-801 `qWarning` + return）：入参模型的坐标域必须与
     * 视图模型**完全相同**，否则装进来必错位 ⇒ 纯 no-op 拒收。
     * 「未绑定模型」入参（X 的 `XItemSelectionModel_create()` 无模型参数）
     * 的 model() 是 NULL：视图有模型时 NULL != m_model ⇒ **同样拒收**
     * （Qt 同一道门也是拒收，因为其选择模型恒带模型、nullptr != d->model）。
     * 同指针入参在正常状态下 model() 已等于视图模型 ⇒ 走幂等路径。 */
    if (XItemSelectionModel_model(sel) != self->m_model)
        return; /* 拒收：状态零变化（含旧模型/选区/当前项/入参绑定）。 */
    old = self->m_selectionModel;
    /* ③ 换模型前捕获旧当前（Qt :803-808 oldCurrentIndex）。 */
    oldRow = self->m_currentRow;
    oldCol = self->m_currentColumn;
    if (old)
        (void)XItemSelectionModel_currentIndex(old, &oldRow, &oldCol);
    /* ④ 旧模型**不删**（Qt :806-812 文档：由应用删除；Qt 源码里旧模型作为
     *    view 的 QObject 子对象存活到视图析构）：无论它是否由视图自建，
     *    这里都只摘指针。视图自建的缺省模型是视图子对象（init setParent）
     *    ⇒ 由 XObject 子表随视图析构释放；外部借用的旧模型归调用方。
     *    权属标记只作语义记录，不驱动释放。 */
    if (old && old != sel) {
        self->m_selModelOwned = 0;
        /* ④b 旧模型**存活期**必须断开本视图的两条信号连接（Qt :813-823
         * 的 disconnect 半段）：旧模型不再随换挂销毁，若不摘连接，调用方
         * 日后改旧模型仍会把本视图的 current/selection 槽拉起来（尤其
         * currentChanged 会改写视图当前项）——Qt 在同一函数里
         * disconnect/connect。外借旧模型的派生桥由各自覆写负责拆。 */
        XObject_disconnect((XObject*)old,
                           XSignal(XItemSelectionModel_currentChanged_signal),
                           (XObject*)self, xaiv_selModelCurrentChangedSlot);
        XObject_disconnect((XObject*)old,
                           XSignal(XItemSelectionModel_selectionChanged_signal),
                           (XObject*)self, xaiv_selModelSelectionChangedSlot);
    }
    self->m_selectionModel = sel;
    /* ⑤ 已绑定同一模型时 XItemSelectionModel_setModel 是空操作（不冲选区）；
     *    视图尚无模型（m_model==NULL）而入参也未绑定时，二者同为 NULL、坐标
     *    域一致，此处保持同一状态。 */
    XItemSelectionModel_setModel(self->m_selectionModel, self->m_model);
    /* 〔2026-11-25 B1①② 接线〕换模型后接新模型的信号（旧连接已在 ④b 摘除；
     * Unique 防重复），同 Qt qabstractitemview.cpp:813-823。 */
    xaiv_wireSelectionModel(self);
    /* 〔2026-12-03 Qt 6.8 对齐〕选择模型 destroyed → 清视图借用指针（Qt 的
     * d->selectionModel 是 QPointer，qabstractitemview_p.h:333 自动置空；
     * 本库裸指针 ⇒ 显式收口）。覆盖 setModel 自建模型（模型 destroyed →
     * deleteLater，qabstractitemview.cpp:766-767）与外部借用模型被调用方
     * 释放两种来源；只在载荷仍是当前模型时清。Unique 防重复。 */
    (void)XObject_connect((XObject*)self->m_selectionModel,
                          XSignal(XObject_destroyed_signal),
                          (XObject*)self, xaiv_selModelDestroyedSlot,
                          (XConnectionType)(XConnectionType_Direct |
                                            XConnectionType_Unique));
    /* ⑥ 新模型的当前项同步回视图（本库视图自存当前项；Qt 的视图不存，
     *    一律读选择模型 ⇒ 本步是本库的等效承载）。 */
    (void)XItemSelectionModel_currentIndex(self->m_selectionModel, &newRow,
                                           &newCol);
    self->m_currentRow = (newRow >= 0 && newCol >= 0) ? newRow : -1;
    self->m_currentColumn = (newRow >= 0 && newCol >= 0) ? newCol : -1;
    /* ⑦ 按 Qt :824-826 回调两虚槽（selectionChanged 先、currentChanged 后）。 */
    XAbstractItemView_selectionChanged_base(self);
    XAbstractItemView_currentChanged_base(self, newRow, newCol, oldRow, oldCol);
}

/* ==================== B1：选择/编辑器关联钩子（2026-11-25） ==================== */

/** @brief currentChanged 虚槽的**基类缺省**（对标 QAbstractItemView::
 *         currentChanged 的 Qt 缺省，qabstractitemview.h:222；
 *         qabstractitemview.cpp:3808-3859）。
 *  @details 可落点部分逐条对齐 Qt：
 *           ① 上一格失效（Qt :3818-3820 `update(previous)`）；
 *           ② 上一格的**瞬时**编辑器：先 commitData 再 closeEditor——
 *              行变化用 SubmitModelCache、同行用 NoHint（Qt :3822-3828，
 *              持久编辑器不在此列：Qt 判 `!d->persistent.contains(editor)`）；
 *           ③ 当前格失效（Qt :3848-3849 `update(newCurrent)`）。
 *           **未落点**：autoScroll+scrollTo / CurrentChanged 触发位开编辑器 /
 *           WA_InputMethodEnabled 维护（Qt :3844-3857）——本库这些动作由
 *           鼠标/键盘入口各自显式执行，缺省里重复会二次滚动/二次开编辑器。 */
static void VXAbstractItemView_currentChanged(XAbstractItemView* self,
                                              int curRow, int curCol,
                                              int prevRow, int prevCol)
{
    XRect rect;
    if (!self) return;
    if (prevRow >= 0 && prevCol >= 0 &&
        XAbstractItemView_visualRect_base(self, prevRow, prevCol, &rect))
        XWidget_updateRect((XWidget*)self, &rect);
    if (self->m_editor && self->m_editRow == prevRow &&
        self->m_editCol == prevCol) {
        XWidget* editor = self->m_editor;
        /* 提交/关闭都走**公开虚槽**（Qt 原文同样调虚函数 commitData/
         * closeEditor，派生覆写对当前项切换生效）。 */
        XAbstractItemView_commitData(self, editor);
        XAbstractItemView_closeEditor(
            self, editor,
            curRow != prevRow
                ? XItemDelegateEndEditHint_SubmitModelCache
                : XItemDelegateEndEditHint_NoHint);
    }
    if (curRow >= 0 && curCol >= 0 &&
        XAbstractItemView_visualRect_base(self, curRow, curCol, &rect))
        XWidget_updateRect((XWidget*)self, &rect);
    /* [2026-11-25 终审 medium 收口] Qt 缺省还会按选择命令重置选择锚点
     * （qabstractitemview.cpp:3832-3835：`command = selectionCommand(
     * newCurrent, nullptr); if ((command & Current) == 0)
     * currentSelectionStartIndex = newCurrent;`）。此前只做失效/关编辑器
     * ⇒ 程序化 setCurrentIndex 后锚点仍是 -1 或旧值，Shift+点击/Shift+
     * 方向键从错误锚点扩选（实测：Qt 扩选 5..10，X 只选 10）。 */
    if (curRow >= 0 && curCol >= 0) {
        int command = XAbstractItemView_selectionCommand(self, curRow, curCol);
        if (!(command & (int)XItemSelectionModelSelectionFlag_Current)) {
            self->m_selectionAnchorRow = curRow;
            self->m_selectionAnchorCol = curCol;
        }
    }
}

/** @brief selectionChanged 虚槽的**基类缺省**（对标 QAbstractItemView::
 *         selectionChanged 的 Qt 缺省，qabstractitemview.h:221；
 *         qabstractitemview.cpp:3791-3800）。
 *  @details Qt 把 selected|deselected 的视觉区域并集并入视口失效；本库
 *           选择模型的 selectionChanged 信号**无载荷**（XItemSelectionModel.h
 *           已登记差异），拿不到 selected/deselected 两个集合 ⇒ 以整视图
 *           update 作**有界等价**（多失效、不漏失效）。注意：视觉区域查询
 *           本身已落地（VisualRegionForSelection 虚槽，XTableView 覆写），
 *           缺的只是信号载荷，不要误记成「查询未实现」。 */
static void VXAbstractItemView_selectionChanged(XAbstractItemView* self)
{
    if (self) XWidget_update((XWidget*)self);
}

/** @brief editorDestroyed 虚槽的**基类缺省**（对标 QAbstractItemView::
 *         editorDestroyed 的 Qt 缺省，qabstractitemview.h:232；
 *         qabstractitemview.cpp:3054-3062）。
 *  @details Qt 原文 `d->removeEditor(w); d->persistent.remove(w);
 *           if (state()==EditingState) setState(NoState);` ⇒ 本库等价：
 *           瞬时会话命中 ⇒ 清会话四字段；持久表命中 ⇒ 摘槽位与打开标记；
 *           随后整视图失效。**editor 只做指针比较，不解引用**（它已在析构）。 */
static void VXAbstractItemView_editorDestroyed(XAbstractItemView* self,
                                               void* editor)
{
    int row = -1;
    int col = -1;
    if (!self || !editor) return;
    if (self->m_editor && (void*)self->m_editor == editor) {
        self->m_editor = NULL;
        self->m_editRow = -1;
        self->m_editCol = -1;
        self->m_editCommitted = false;
        self->m_editClosing = false;
    }
    if (xaiv_persistentCellOfEditor(self, (const XWidget*)editor, &row, &col)) {
        XWidget** slot = xaiv_persistentEditorSlotForWrite(self, row, col);
        bool* flag = NULL;
        bool* staticFlag = NULL;
        if (row >= 0 && col >= 0 && row < self->m_persistentRows &&
            col < self->m_persistentCols) {
            flag = (bool*)XVector_at_base(
                &self->m_persistentFlags,
                (int64_t)row * self->m_persistentCols + col);
            staticFlag = xaiv_persistentStaticSlotForWrite(self, row, col);
        }
        if (slot) *slot = NULL;
        if (flag) *flag = false;
        /* setIndexWidget 的条目控件在被外部销毁时同样摘槽（Qt 同表
         * QPointer 自动置空的效果）。 */
        if (staticFlag) *staticFlag = false;
    }
    XWidget_update((XWidget*)self);
}

/** @brief 选择模型两信号 → 本类两虚槽的解码槽（currentChanged 四 int 载荷）；
 *         无载荷时退回当前坐标（防御，正常路径恒有载荷）。 */
static void xaiv_selModelCurrentChangedSlot(XObject* receiver, XVarList* args)
{
    XAbstractItemView* view = (XAbstractItemView*)receiver;
    if (!view) return;
    if (args) {
        XVarList_args_4(args, int, curR_, int, curC_, int, prevR_, int, prevC_);
        XAbstractItemView_currentChanged_base(view, curR_, curC_, prevR_,
                                              prevC_);
        return;
    }
    XAbstractItemView_currentChanged_base(view, view->m_currentRow,
                                          view->m_currentColumn, -1, -1);
}

/** @brief 选择模型 selectionChanged（无载荷）→ SelectionChanged 虚槽。 */
static void xaiv_selModelSelectionChangedSlot(XObject* receiver,
                                             XVarList* args)
{
    (void)args;
    if (receiver)
        XAbstractItemView_selectionChanged_base((XAbstractItemView*)receiver);
}

/** @brief 编辑器 destroyed 信号 → EditorDestroyed 虚槽（载荷 = 被析构对象）。 */
static void xaiv_editorDestroyedSlot(XObject* receiver, XVarList* args)
{
    XAbstractItemView* view = (XAbstractItemView*)receiver;
    XObject* editor = NULL;
    if (!view) return;
    if (args) {
        XVarList_args_1(args, XObject*, obj_);
        editor = (XObject*)obj_;
    }
    XAbstractItemView_editorDestroyed_base(view, (void*)editor);
}

/** @brief 视图自建选择模型的 destroyed → 清视图借用指针（仅当它仍是当前
 *         模型；换挂后旧模型析构不得清掉新指针）。
 *  @details 〔2026-12-03 Qt 6.8 setModel 对齐〕模型销毁时视图把自建选择
 *           模型 `deleteLater`（qabstractitemview.cpp:766-767），延迟删除
 *           真正执行时抵达本槽；载荷 = 被析构模型自身（XObject.c
 *           destroyed 信号口径）。 */
static void xaiv_selModelDestroyedSlot(XObject* receiver, XVarList* args)
{
    XAbstractItemView* view = (XAbstractItemView*)receiver;
    XObject* obj = NULL;
    if (!view) return;
    if (args) {
        XVarList_args_1(args, XObject*, obj_);
        obj = (XObject*)obj_;
    }
    if (view->m_selectionModel && (XObject*)view->m_selectionModel == obj) {
        view->m_selectionModel = NULL;
        view->m_selModelOwned = 0;
    }
}

/** @brief 模型 destroyed → 视图自建选择模型 deleteLater（Qt 同位
 *         qabstractitemview.cpp:766-767）。
 *  @details 只**投递**延迟删除，不在模型析构信号栈里立即析构接收者；
 *           选择模型自身的 modelDestroyed 槽（XItemSelectionModel.c 的
 *           xism_modelDestroyedSlot，Qt qitemselectionmodel.cpp:592 同位）
 *           已负责把其绑定指针置空，本槽只补「删除」这半段。 */
static void xaiv_selModelModelDestroyedSlot(XObject* receiver, XVarList* args)
{
    (void)args;
    if (receiver) XObject_deleteLater(receiver);
}

/** @brief 接选择模型的 currentChanged/selectionChanged → 本类虚槽。
 *  @details Unique 语义（重复 init/setSelectionModel 不叠加）；与
 *           XListWidget/XTableWidget 自有的选择模型桥并存（各自不同槽）。
 *           Qt 同款接线：qabstractitemview.cpp:819-823。 */
static void xaiv_wireSelectionModel(XAbstractItemView* self)
{
    XItemSelectionModel* sm;
    if (!self) return;
    sm = self->m_selectionModel;
    if (!sm) return;
    (void)XObject_connect(
        (XObject*)sm, XSignal(XItemSelectionModel_currentChanged_signal),
        (XObject*)self, xaiv_selModelCurrentChangedSlot,
        (XConnectionType)(XConnectionType_Direct | XConnectionType_Unique));
    (void)XObject_connect(
        (XObject*)sm, XSignal(XItemSelectionModel_selectionChanged_signal),
        (XObject*)self, xaiv_selModelSelectionChangedSlot,
        (XConnectionType)(XConnectionType_Direct | XConnectionType_Unique));
}

/** @brief 接编辑器 destroyed → EditorDestroyed 虚槽（Qt :4488/:4627 同款）。
 *  @details 载荷是被析构对象自身（XObject_destroyed_signal 的借用指针），
 *           槽内只做指针比较。 */
static void xaiv_wireEditorDestroyed(XAbstractItemView* self,
                                     XWidget* editor)
{
    if (!self || !editor) return;
    (void)XObject_connect((XObject*)editor, XSignal(XObject_destroyed_signal),
                          (XObject*)self, xaiv_editorDestroyedSlot,
                          (XConnectionType)(XConnectionType_Direct |
                                            XConnectionType_Unique));
}

/** @brief 当前项变化公开入口：按虚槽分派（对标 qabstractitemview.h:222 的
 *         currentChanged protected 虚槽；派生可覆写）。
 *  @details 未绑虚表或槽未注册时回落基类缺省（原 Qt 口径）。 */
void XAbstractItemView_currentChanged_base(XAbstractItemView* self, int curRow,
                                           int curCol, int prevRow,
                                           int prevCol)
{
    if (!self) return;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_CurrentChanged, bool)) {
        VXAbstractItemView_currentChanged(self, curRow, curCol, prevRow,
                                          prevCol);
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_CurrentChanged,
                         void (*)(XAbstractItemView*, int, int, int, int))(
        self, curRow, curCol, prevRow, prevCol);
}

/** @brief 选择变化公开入口：按虚槽分派（qabstractitemview.h:221）。 */
void XAbstractItemView_selectionChanged_base(XAbstractItemView* self)
{
    if (!self) return;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_SelectionChanged, bool)) {
        VXAbstractItemView_selectionChanged(self);
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_SelectionChanged,
                         void (*)(XAbstractItemView*))(self);
}

/** @brief 编辑器析构公开入口：按虚槽分派（qabstractitemview.h:232）。 */
void XAbstractItemView_editorDestroyed_base(XAbstractItemView* self,
                                            void* editor)
{
    if (!self) return;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_EditorDestroyed, bool)) {
        VXAbstractItemView_editorDestroyed(self, editor);
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_EditorDestroyed,
                         void (*)(XAbstractItemView*, void*))(self, editor);
}

/* ==================== B2：编辑数据/几何刷新（2026-11-25） ==================== */

/** @brief updateEditorData 虚槽的**基类缺省**（对标 QAbstractItemView::
 *         updateEditorData，qabstractitemview.h:223；
 *         qabstractitemview.cpp:2818-2822）。
 *  @details Qt 原文只一行：`d->updateEditorData(QModelIndex(), QModelIndex())`
 *           = 全量；本库等价于区间助手传全无效坐标（瞬时 + 全部持久）。 */
static void VXAbstractItemView_updateEditorData(XAbstractItemView* self)
{
    if (!self) return;
    xaiv_updateEditorDataRange(self, -1, -1, -1, -1, true);
}

/** @brief updateGeometries 虚槽的**基类缺省**（对标 QAbstractItemView::
 *         updateGeometries，qabstractitemview.h:225；
 *         qabstractitemview.cpp:2879-2884）。
 *  @details Qt 原文三件：`updateEditorGeometries(); d->fetchMoreTimer.start(0,
 *           this); d->updateGeometry();`。本库落点第一件（编辑器几何重摆）；
 *           后两件无对应承载——无 delayed fetchMore 定时器（取增量在
 *           vscroll 收口里同步做），无 sizeAdjustPolicy 分支
 *           （private updateGeometry 只看它，:4445-4452）。 */
static void VXAbstractItemView_updateGeometries(XAbstractItemView* self)
{
    if (!self) return;
    XAbstractItemView_updateEditorGeometries(self);
}

/** @brief 刷新全部已开编辑器数据公开入口：按虚槽分派
 *         （qabstractitemview.h:223；派生可覆写）。 */
void XAbstractItemView_updateEditorData_base(XAbstractItemView* self)
{
    if (!self) return;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_UpdateEditorData, bool)) {
        VXAbstractItemView_updateEditorData(self);
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_UpdateEditorData,
                         void (*)(XAbstractItemView*))(self);
}

/** @brief 几何重算公开入口：按虚槽分派（qabstractitemview.h:225；
 *         派生可覆写）。 */
void XAbstractItemView_updateGeometries_base(XAbstractItemView* self)
{
    if (!self) return;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_UpdateGeometries, bool)) {
        VXAbstractItemView_updateGeometries(self);
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_UpdateGeometries,
                         void (*)(XAbstractItemView*))(self);
}

/* ==================== B3：滚动条动作槽（2026-11-25） ==================== */

/** @brief verticalScrollbarAction 虚槽的**基类缺省**（对标 QAbstractItemView::
 *         verticalScrollbarAction，qabstractitemview.h:226；
 *         qabstractitemview.cpp:2916-2919）。
 *  @details Qt 原文整个函数体只有 `//do nothing` ⇒ 本缺省**空实现**（形参
 *           仍需消费以消告警）。派生视图（Qt 侧 QTableView/QTreeView）按
 *           自身几何接管。 */
static void VXAbstractItemView_verticalScrollbarAction(XAbstractItemView* self,
                                                       int action)
{
    (void)self;
    (void)action;
}

/** @brief horizontalScrollbarAction 虚槽的**基类缺省**（对标
 *         qabstractitemview.h:227；qabstractitemview.cpp:2924-2927，原文
 *         `//do nothing`）。 */
static void VXAbstractItemView_horizontalScrollbarAction(
    XAbstractItemView* self, int action)
{
    (void)self;
    (void)action;
}

/** @brief 垂直滚动条 actionTriggered → VerticalScrollbarAction 虚槽
 *         （载荷 action；Qt qabstractitemview.cpp:104-110 同款接线）。 */
static void xaiv_vScrollActionSlot(XObject* receiver, XVarList* args)
{
    XAbstractItemView* view = (XAbstractItemView*)receiver;
    int action = 0;
    if (!view) return;
    if (args) {
        XVarList_args_1(args, int, a_);
        action = a_;
    }
    XAbstractItemView_verticalScrollbarAction_base(view, action);
}

/** @brief 水平滚动条 actionTriggered → HorizontalScrollbarAction 虚槽。 */
static void xaiv_hScrollActionSlot(XObject* receiver, XVarList* args)
{
    XAbstractItemView* view = (XAbstractItemView*)receiver;
    int action = 0;
    if (!view) return;
    if (args) {
        XVarList_args_1(args, int, a_);
        action = a_;
    }
    XAbstractItemView_horizontalScrollbarAction_base(view, action);
}

/** @brief 垂直滚动条动作公开入口：按虚槽分派（qabstractitemview.h:226）。 */
void XAbstractItemView_verticalScrollbarAction_base(XAbstractItemView* self,
                                                    int action)
{
    if (!self) return;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_VerticalScrollbarAction,
                              bool)) {
        VXAbstractItemView_verticalScrollbarAction(self, action);
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_VerticalScrollbarAction,
                         void (*)(XAbstractItemView*, int))(self, action);
}

/** @brief 水平滚动条动作公开入口：按虚槽分派（qabstractitemview.h:227）。 */
void XAbstractItemView_horizontalScrollbarAction_base(XAbstractItemView* self,
                                                      int action)
{
    if (!self) return;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self,
                              EXAbstractItemView_HorizontalScrollbarAction,
                              bool)) {
        VXAbstractItemView_horizontalScrollbarAction(self, action);
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_HorizontalScrollbarAction,
                         void (*)(XAbstractItemView*, int))(self, action);
}

/* ==================== C1/C2：几何原语与选区查询（2026-11-25） ==================== */

/** @brief horizontalOffset 虚槽缺省（对标 qabstractitemview.h:254 纯虚）。
 *  @details Qt 该函数是**纯虚**、基类无实现；本库缺省返回 0（未滚动）
 *           作为安全值，具体口径由派生视图覆写提供（XTableView 覆写挂
 *           XTableView_horizontalOffset）。 */
static int VXAbstractItemView_horizontalOffset(const XAbstractItemView* self)
{
    (void)self;
    return 0;
}

/** @brief verticalOffset 虚槽缺省（对标 qabstractitemview.h:255 纯虚；
 *         同水平方向：缺省 0）。 */
static int VXAbstractItemView_verticalOffset(const XAbstractItemView* self)
{
    (void)self;
    return 0;
}

/** @brief isIndexHidden 虚槽缺省（对标 qabstractitemview.h:257 纯虚）。
 *  @details 基类无行/列隐藏概念 ⇒ false（安全值）。 */
static bool VXAbstractItemView_isIndexHidden(const XAbstractItemView* self,
                                             int row, int col)
{
    (void)self;
    (void)row;
    (void)col;
    return false;
}

/** @brief selectedIndexes 虚槽缺省（对标 QAbstractItemView::selectedIndexes
 *         的基类缺省，qabstractitemview.h:261 / qabstractitemview.cpp:
 *         2727-2739）。
 *  @details Qt 原文：取 `d->selectionModel->selectedIndexes()` 后
 *           **用 isIndexHidden 过滤**（源码里 removeIf(isHidden)）。本库
 *           以平行行/列数组承载（同 XItemSelectionModel_selectedIndexes
 *           口径），过滤走 IsIndexHidden **虚槽**（XAbstractItemView_
 *           isIndexHidden_base）⇒ 派生视图覆写隐藏判定后本缺省自动跟随。
 *  @note 临时缓冲用库内 XVector（交错 2×N int：前半行号、后半列号）；
 *        选择集为空/分配失败返回 0。 */
static int VXAbstractItemView_selectedIndexes(const XAbstractItemView* self,
                                              int* outRows, int* outCols,
                                              int maxCount)
{
    XItemSelectionModel* sm;
    XVector buf;
    int total;
    int kept = 0;
    int i;
    int* rows;
    int* cols;
    if (!self) return 0;
    sm = self->m_selectionModel;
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
        if (XAbstractItemView_isIndexHidden_base(self, rows[i], cols[i]))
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

/** @brief setSelection 虚槽缺省（对标 qabstractitemview.h:259 纯虚）。
 *  @details 基类无几何概念 ⇒ 空实现（安全值）。 */
static void VXAbstractItemView_setSelection(XAbstractItemView* self, int x,
                                            int y, int w, int h, int command)
{
    (void)self;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)command;
}

/** @brief visualRegionForSelection 虚槽缺省（对标 qabstractitemview.h:260
 *         纯虚）。
 *  @details 基类无条目几何 ⇒ 无可见区域（false，out 不写）。 */
static bool VXAbstractItemView_visualRegionForSelection(
    const XAbstractItemView* self, XRect* out)
{
    (void)self;
    (void)out;
    return false;
}

/** @brief 水平偏移公开入口：按虚槽分派（qabstractitemview.h:254）。 */
int XAbstractItemView_horizontalOffset_base(const XAbstractItemView* self)
{
    if (!self) return 0;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_HorizontalOffset, bool))
        return VXAbstractItemView_horizontalOffset(self);
    return XClassGetVirtualFunc(self, EXAbstractItemView_HorizontalOffset,
                                int (*)(const XAbstractItemView*))(self);
}

/** @brief 垂直偏移公开入口：按虚槽分派（qabstractitemview.h:255）。 */
int XAbstractItemView_verticalOffset_base(const XAbstractItemView* self)
{
    if (!self) return 0;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_VerticalOffset, bool))
        return VXAbstractItemView_verticalOffset(self);
    return XClassGetVirtualFunc(self, EXAbstractItemView_VerticalOffset,
                                int (*)(const XAbstractItemView*))(self);
}

/** @brief 隐藏判定公开入口：按虚槽分派（qabstractitemview.h:257）。 */
bool XAbstractItemView_isIndexHidden_base(const XAbstractItemView* self,
                                          int row, int col)
{
    if (!self) return false;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_IsIndexHidden, bool))
        return VXAbstractItemView_isIndexHidden(self, row, col);
    return XClassGetVirtualFunc(
        self, EXAbstractItemView_IsIndexHidden,
        bool (*)(const XAbstractItemView*, int, int))(self, row, col);
}

/** @brief 可见选中枚举公开入口：按虚槽分派（qabstractitemview.h:261）。 */
int XAbstractItemView_selectedIndexes_base(const XAbstractItemView* self,
                                           int* outRows, int* outCols,
                                           int maxCount)
{
    if (!self) return 0;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_SelectedIndexes, bool))
        return VXAbstractItemView_selectedIndexes(self, outRows, outCols,
                                                  maxCount);
    return XClassGetVirtualFunc(
        self, EXAbstractItemView_SelectedIndexes,
        int (*)(const XAbstractItemView*, int*, int*, int))(self, outRows,
                                                           outCols, maxCount);
}

/** @brief 矩形选区公开入口：按虚槽分派（qabstractitemview.h:259）。 */
void XAbstractItemView_setSelection_base(XAbstractItemView* self, int x, int y,
                                         int w, int h, int command)
{
    if (!self) return;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_SetSelection, bool)) {
        VXAbstractItemView_setSelection(self, x, y, w, h, command);
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_SetSelection,
                         void (*)(XAbstractItemView*, int, int, int, int,
                                  int))(self, x, y, w, h, command);
}

/** @brief 选区可视区域公开入口：按虚槽分派（qabstractitemview.h:260）。 */
bool XAbstractItemView_visualRegionForSelection_base(
    const XAbstractItemView* self, XRect* out)
{
    if (!self) return false;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_VisualRegionForSelection,
                              bool))
        return VXAbstractItemView_visualRegionForSelection(self, out);
    return XClassGetVirtualFunc(
        self, EXAbstractItemView_VisualRegionForSelection,
        bool (*)(const XAbstractItemView*, XRect*))(self, out);
}

/** @brief 选择命令对外入口：按虚表槽分派（对标 `virtual
 *         QItemSelectionModel::SelectionFlags selectionCommand(const
 *         QModelIndex&, const QEvent*) const`，qabstractitemview.h:224）。 */
int XAbstractItemView_selectionCommand(const XAbstractItemView* self, int row,
                                       int col)
{
    if (!self) return (int)XItemSelectionModelSelectionFlag_NoUpdate;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_SelectionCommand,
                              int (*)(const XAbstractItemView*, int, int)))
        return xaiv_selectionCommand(self, row, col);
    return XClassGetVirtualFunc(
        self, EXAbstractItemView_SelectionCommand,
        int (*)(const XAbstractItemView*, int, int))(self, row, col);
}

/** @brief 设置选择模型对外入口：按虚表槽分派（对标 `virtual void
 *         setSelectionModel(QItemSelectionModel*)`，qabstractitemview.h:100；
 *         派生可覆写）。
 *  @details 〔2026-11-21 开放〕此前是普通函数、不在虚表 ⇒ 派生视图无法
 *           在换选择模型时做自己的收口（Qt 里 QTableView::setSelectionModel
 *           覆写额外同步表头选择模式，qtableview.h:34）。
 *           槽缺省注册为 VXAbstractItemView_setSelectionModel（基类口径），
 *           派生覆写里应先用 `XClass_Parent(XAbstractItemView,
 *           EXAbstractItemView_SetSelectionModel, …)` 调基类再补自己的同步。 */
void XAbstractItemView_setSelectionModel(XAbstractItemView* self,
                                         XItemSelectionModel* selectionModel)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return;
    if (!XClassGetVirtualFunc(self, EXAbstractItemView_SetSelectionModel,
                              bool)) {
        VXAbstractItemView_setSelectionModel(self, selectionModel);
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_SetSelectionModel,
                         void (*)(XAbstractItemView*,
                                  XItemSelectionModel*))(self, selectionModel);
}

void XAbstractItemView_clearSelection(XAbstractItemView* self)
{
    if (!self || !self->m_selectionModel) return;
    /* 对标 Qt QAbstractItemView::clearSelection（qabstractitemview.cpp
     * :1243-1248）：仅清选择集合，**当前索引不变**
     * （转发选择模型的 clearSelection，qitemselectionmodel.cpp
     * :1369-1376）。 */
    XItemSelectionModel_clearSelection(self->m_selectionModel);
}

/** @brief selectAll 虚槽的**基类缺省**（对标 QAbstractItemView::selectAll
 *         public slot virtual，qabstractitemview.h:208；Qt 缺省实现
 *         qabstractitemview.cpp:1199-1217）。
 *  @details 〔2026-11-25 G1a② 提槽〕函数体自原普通函数原样搬入（逐条等价）：
 *           - MultiSelection/ExtendedSelection → 一次性
 *             ClearAndSelect|behaviorFlags 原子命令（:1204-1208）；
 *           - NoSelection/SingleSelection → **空操作**（:1214-1215
 *             `case SingleSelection: break;`——单选模式全选不选中任何项）；
 *           - 其余模式（如 ContiguousSelection）走 selectionCommand 口径的
 *             ClearAndSelect|behaviorFlags 全网格。 */
static void VXAbstractItemView_selectAll(XAbstractItemView* self)
{
    XItemSelectionModel* selection;
    int command;
    if (!self) return;
    selection = self->m_selectionModel;
    if (!selection || !self->m_model) return;
    switch (self->m_selectionMode) {
    case XAbstractItemViewSelectionMode_NoSelection:
        return;
    case XAbstractItemViewSelectionMode_SingleSelection:
        /* Qt 单选模式 selectAll 为空操作（不选中当前项）。 */
        return;
    default:
        command = XItemSelectionModelSelectionFlag_ClearAndSelect |
                  xaiv_behaviorFlags(self);
        break;
    }
    /* 〔view-root〕全选范围 = 根下全部子索引（Qt selectAll 在
     * hasChildren(d->root) 时以 index(0,0,d->root) 的子树为域，
     * qabstractitemview.cpp:1211-1212）。 */
    XItemSelectionModel_selectSelection(
        selection, 0, 0,
        XAbstractItemView_rootRowCount(self) - 1,
        XAbstractItemView_rootColumnCount(self) - 1,
        command);
}

/** @brief 全选公开入口：按虚槽 `EXAbstractItemView_SelectAll` 分派
 *         （对标 Qt 的 `virtual void selectAll()` public slot，
 *         qabstractitemview.h:208；派生可覆写）。
 *  @details 〔2026-11-25 G1a② 提槽〕此前是普通函数、不在虚表 ⇒ 派生视图
 *           无法改写全选语义。未绑虚表或槽未注册时回落基类缺省
 *           `VXAbstractItemView_selectAll`（原实现）。 */
void XAbstractItemView_selectAll(XAbstractItemView* self)
{
    if (!self) return;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_SelectAll, bool)) {
        VXAbstractItemView_selectAll(self);
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_SelectAll,
                         void (*)(XAbstractItemView*))(self);
}

/* ==================== 根索引消费（2026-11-28 view-root） ====================
 *  对标 Qt 6.8：视图枚举全部以 d->root 为父（rowCount(d->root)/
 *  index(r,c,d->root)，qabstractitemview.cpp:3077+/3181+、
 *  qlistview.cpp:1147/1162 等）。本库以 (m_rootRow,m_rootCol) 平面承载
 *  根索引；根下有效维度经 XAbstractItemView_rootRowCount / rootColumnCount
 *  解析（唯一事实源），派生视图与基类的枚举/命中/选择/键盘一律经它。 */

/** @brief 根是否有效（坐标型 isValid：row/col 均 >=0；同 QModelIndex::isValid
 *         的行列门，本库平面 API 下 internalId 无承载）。 */
static bool xaiv_rootValid(const XAbstractItemView* self)
{
    return self && self->m_rootRow >= 0 && self->m_rootCol >= 0;
}

/** @brief 把存储的根坐标解析成当前模型的 XModelIndex（对标 d->root 的
 *         值对象）：按**根级**节点解析（(row,col) 平面 API 的深度上限）；
 *         平铺模型无节点表 ⇒ 无效（但有效维度已由 rootRowCount 按
 *         「叶子无子」口径给 0，见下）。 */
static XModelIndex xaiv_rootIndexValue(const XAbstractItemView* self)
{
    XAbstractItemModel* model = self ? self->m_model : NULL;
    if (!model || !xaiv_rootValid(self)) return XModelIndex_invalid();
    return XAbstractItemModel_indexTree(model, self->m_rootRow,
                                        self->m_rootCol, NULL);
}

int XAbstractItemView_rootRowCount(const XAbstractItemView* self)
{
    XAbstractItemModel* model = self ? self->m_model : NULL;
    XModelIndex rootVal;
    if (!model) return 0;
    /* Qt rowCount(d->root)：无效根 = 模型顶层行数。 */
    if (!xaiv_rootValid(self)) return model->m_rows;
    rootVal = xaiv_rootIndexValue(self);
    /* 命中根级节点 ⇒ 该根的子节点数（Qt rowCount(root)）。 */
    if (XModelIndex_isValid(&rootVal))
        return XAbstractItemModel_rowCountAt(model, &rootVal);
    /* 平铺模型（无节点表）：根坐标落在网格内即 Qt 的合法叶索引 ⇒
     * rowCount(叶)=0 ⇒ 视图显示空（Qt 平面模型 setRootIndex 等价语义）。 */
    return 0;
}

int XAbstractItemView_rootColumnCount(const XAbstractItemView* self)
{
    XAbstractItemModel* model = self ? self->m_model : NULL;
    XModelIndex rootVal;
    if (!model) return 0;
    if (!xaiv_rootValid(self)) return model->m_cols;
    rootVal = xaiv_rootIndexValue(self);
    if (XModelIndex_isValid(&rootVal))
        return XAbstractItemModel_columnCountAt(model, &rootVal);
    return 0;
}

XModelIndex XAbstractItemView_indexForRow(const XAbstractItemView* self,
                                          int row, int column)
{
    XAbstractItemModel* model;
    XModelIndex idx;
    XModelIndex rootVal;
    if (!self || row < 0 || column < 0) return XModelIndex_invalid();
    model = self->m_model;
    if (!model) return XModelIndex_invalid();
    if (!xaiv_rootValid(self)) {
        /* 根无效 = 顶层（Qt d->root 无效索引）：可见行界 = 模型顶层维度
           （越界不是可见行，Qt index(row,col,无效根) 同样无效）。 */
        if (row >= model->m_rows || column >= model->m_cols)
            return XModelIndex_invalid();
        /* 登记节点命中用节点索引（顶层节点仍回落平面格），否则构造平面
           合成索引保持既有 (row,col) 数据口径。 */
        idx = XAbstractItemModel_indexTree(model, row, column, NULL);
        if (XModelIndex_isValid(&idx)) return idx;
        return XModelIndex_make(row, column, 0, model);
    }
    /* 根下可见行界 = rowCount(root)（越界行没有对应子索引）。 */
    if (row >= XAbstractItemView_rootRowCount(self))
        return XModelIndex_invalid();
    rootVal = xaiv_rootIndexValue(self);
    if (!XModelIndex_isValid(&rootVal))
        return XModelIndex_invalid(); /* 平铺叶子根：无子行。 */
    /* ① 子行号连续（0..n-1）⇒ indexTree 命中且其**父内位置==row**；② 行号
       不连续（根下从 (1,0)/(5,0) 起）⇒ indexTree 可能命中"行号等于 row"
       但位置不同的子节点，必须回退 childIndexAt 按父内位置取第 row 个。 */
    idx = XAbstractItemModel_indexTree(model, row, column, &rootVal);
    if (XModelIndex_isValid(&idx) &&
        XAbstractItemModel_childPosition(model, &rootVal, &idx) == row)
        return idx;
    return XAbstractItemModel_childIndexAt(model, &rootVal, row, column);
}

const XString* XAbstractItemView_itemDataAt(const XAbstractItemView* self,
                                            int row, int column, int role)
{
    XModelIndex idx;
    if (!self || !self->m_model) return NULL;
    idx = XAbstractItemView_indexForRow(self, row, column);
    if (!XModelIndex_isValid(&idx)) return NULL;
    return XAbstractItemModel_dataRoleIndex(self->m_model, &idx, role);
}

/** @brief setRootIndex 虚槽的**基类缺省**（对标 QAbstractItemView::
 *         setRootIndex，qabstractitemview.h:206；Qt 缺省 = 校验模型归属 +
 *         存根索引 + doDelayedItemsLayout + updateGeometry，
 *         qabstractitemview.cpp:1163-1183）。
 *  @details 〔2026-11-28 view-root〕**根真消费**收口：
 *           ① 归属校验（Qt :1166-1169）：row/col 均非负 = 有效索引诉求 ⇒
 *              必须解析成当前模型的索引——indexTree 命中**根级**节点，或
 *              坐标在模型平铺网格内（无节点表的平铺模型同款）；否则**拒收
 *              返回**（根保持不变；Qt 同款不落任何状态）。无模型时非负
 *              坐标一律拒收（Qt：index.model() != d->model）。
 *           ② 任一坐标为负 = 无效索引（QModelIndex()）⇒ 归一 (-1,-1) 收下
 *              （Qt 无效索引恒收；本库无效根的规范形即 (-1,-1)）。
 *           ③ 存根后**根变化重绑定**：换根 = 内容集合整体换血 ⇒ 当前索引/
 *              活动编辑器按新根有效维度收敛（xaiv_modelRefreshSlot 同款
 *              口径）+ 全量 doItemsLayout（虚槽分派 ⇒ 派生视图滚动范围/
 *              几何重算，等价 Qt doDelayedItemsLayout+updateGeometry）+
 *              视图 update。同值早退（无变化不折腾，同 Qt 换同根仍是
 *              幂等布局的收敛）。 */
static void VXAbstractItemView_setRootIndex(XAbstractItemView* self, int row,
                                           int col)
{
    XAbstractItemModel* model;
    if (!self) return;
    if (row < 0 || col < 0) {
        row = -1; /* 无效索引（Qt QModelIndex()）⇒ 规范形 (-1,-1)。 */
        col = -1;
    } else {
        /* 归属校验：坐标必须是当前模型能产出的索引。 */
        bool owned = false;
        model = self->m_model;
        if (model) {
            XModelIndex rootVal = XAbstractItemModel_indexTree(
                model, row, col, NULL);
            if (XModelIndex_isValid(&rootVal))
                owned = true; /* 根级节点命中（登记节点表模型）。 */
            else if (row < model->m_rows && col < model->m_cols)
                owned = true; /* 平铺网格内（无节点表/未登记坐标同合法）。 */
        }
        if (!owned) return; /* 拒收：非当前模型的索引（Qt 同款直接返回）。 */
    }
    if (self->m_rootRow == row && self->m_rootCol == col) return;
    self->m_rootRow = row;
    self->m_rootCol = col;
    /* 根变化重绑定：当前索引按新根有效行数收敛（出界即夹到末行；空根
     * ⇒ -1，与模型结构刷新 xaiv_modelRefreshSlot 同口径）；出界活动编辑
     * 器随之收回。 */
    model = self->m_model;
    if (model) {
        int rows = XAbstractItemView_rootRowCount(self);
        int cols = XAbstractItemView_rootColumnCount(self);
        if (self->m_currentRow >= rows) self->m_currentRow = rows - 1;
        if (self->m_currentColumn >= cols) self->m_currentColumn = cols - 1;
        if (self->m_editor &&
            (self->m_editRow >= rows || self->m_editCol >= cols))
            XAbstractItemView_closeEditor(self, self->m_editor,
                                          XItemDelegateEndEditHint_RevertModelCache);
    }
    /* 布局/几何/滚动范围重算（Qt doDelayedItemsLayout+updateGeometry 的
     * 即时等价；虚槽分派 ⇒ XListView/XTreeView 覆写带各自滚动收口）。 */
    XAbstractItemView_doItemsLayout(self);
    XWidget_update((XWidget*)self);
}

/** @brief 设置根索引对外入口：按虚表槽分派（对标 `virtual void
 *         setRootIndex(const QModelIndex&)`，qabstractitemview.h:206；
 *         派生可覆写）。
 *  @details 〔2026-11-21 开放〕此前是普通函数、不在虚表 ⇒ 派生视图无法
 *           在换根时做自己的复位（Qt 里 QTableView::setRootIndex 额外把根
 *           索引转发表头，qtableview.cpp:1292-1302）。
 *           槽缺省注册为 VXAbstractItemView_setRootIndex（基类口径），派生
 *           覆写里应先用 `XClass_Parent(XAbstractItemView,
 *           EXAbstractItemView_SetRootIndex, …)` 调基类再补自己的转发。 */
void XAbstractItemView_setRootIndex(XAbstractItemView* self, int row, int col)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return;
    if (!XClassGetVirtualFunc(self, EXAbstractItemView_SetRootIndex, bool)) {
        VXAbstractItemView_setRootIndex(self, row, col); /* 槽未注册：退回基类。 */
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_SetRootIndex,
                         void (*)(XAbstractItemView*, int, int))(self, row,
                                                                col);
}

bool XAbstractItemView_rootIndex(const XAbstractItemView* self,
                                 int* outRow, int* outCol)
{
    /* 对标 Qt 6.8 QAbstractItemView::rootIndex（qabstractitemview.cpp
     * :1187-1190）：返回**存储的根索引**（d->root），缺省为无效索引；
     * reset() 经 setRootIndex(QModelIndex()) 复位为无效
     * （qabstractitemview.cpp:1146）。本库以 (row,col) 平面承载，
     * 无效根索引记为 (-1,-1)。 */
    if (outRow) *outRow = self ? self->m_rootRow : -1;
    if (outCol) *outCol = self ? self->m_rootCol : -1;
    return self != NULL;
}

/** @brief 基类命中实现：默认网格布局（行高 24、列宽 80）。 */
static bool VXAbstractItemView_indexAt(const XAbstractItemView* self,
                                       int x, int y,
                                       int* outRow, int* outCol)
{
    int row;
    int col;
    if (outRow) *outRow = -1;
    if (outCol) *outCol = -1;
    if (!self) return false;
    row = y / 24;
    col = x / 80;
    if (row < 0 || col < 0) return false;
    if (self->m_model) {
        /* 〔view-root〕命中界按根下有效维度（Qt indexAt 只产 root 子索引）。 */
        if (row >= XAbstractItemView_rootRowCount(self)) return false;
        if (col >= XAbstractItemView_rootColumnCount(self)) return false;
    }
    if (outRow) *outRow = row;
    if (outCol) *outCol = col;
    return true;
}

/** @brief 命中测试虚函数对外唯一入口：直接按虚表槽分派（用户 2026-11-14
 *         定案）。_base 只做空/虚表守卫 + 一次 XClassGetVirtualFunc 转发，
 *         不承载业务、不再有同名无后缀公开入口或二级转发桥。 */
bool XAbstractItemView_indexAt_base(const XAbstractItemView* self, int x,
                                    int y, int* outRow, int* outCol)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return false;
    return XClassGetVirtualFunc(self, EXAbstractItemView_IndexAt,
                                bool (*)(const XAbstractItemView*, int, int,
                                         int*, int*))(self, x, y, outRow,
                                                      outCol);
}

/** @brief 基类矩形实现：默认网格布局（行高 24、列宽 80）。 */
static bool VXAbstractItemView_visualRect(const XAbstractItemView* self,
                                          int row, int col, XRect* out)
{
    if (!self || !out || row < 0 || col < 0) return false;
    XRect_init(out, col * 80, row * 24, 80, 24);
    return true;
}

/** @brief 条目可编辑判定（edit() 门禁；对标 Qt model flags(index) 的
 *  **ItemIsEditable 与 ItemIsEnabled 双条件**——Qt 6.8.3 原文
 *  `QAbstractItemViewPrivate::shouldEdit`
 *  （qabstractitemview.cpp:4381-4387）：
 *  `if (((flags & Qt::ItemIsEditable) == 0) ||
 *       ((flags & Qt::ItemIsEnabled) == 0)) return false;`
 *  ⇒ **不可用条目（无 ItemIsEnabled）连程序化 edit(index) 也不开编辑器**
 *  （该判定在 `trigger == AllEditTriggers` 的「force editing」分支**之前**，
 *  qabstractitemview.cpp:4388-4390）。
 *  @details 本库在 Qt 语义（模型 flags）之外**并上**视图级总闸
 *           m_itemsEditable（历史约定：视图缺省不编辑，接入层显式开启）。
 *           即：模型给出 ItemIsEditable 或视图总闸开启，二者其一即可编辑；
 *           但**两支都必须同时满足「条目可用（ItemIsEnabled）」**——
 *           不可用条目一律不可编辑（与 Qt 同口径，且比"仅查可编辑位"更严）。
 *           表格派生（XTableWidget）另有覆写，按 per-item flags 细化。 */
static bool VXAbstractItemView_shouldEdit(const XAbstractItemView* self,
                                          int row, int col)
{
    int flags;
    if (!self) return false;
    flags = XAbstractItemModel_flags_base(self->m_model, row, col);
    /* 不可用条目：一律不可编辑（Qt shouldEdit 首道判定）。 */
    if ((flags & XItemFlag_ItemIsEnabled) == 0) return false;
    if (self->m_itemsEditable) return true;
    return (flags & XItemFlag_ItemIsEditable) != 0;
}

bool XAbstractItemView_visualRect_base(const XAbstractItemView* self,
                                       int row, int col, XRect* out)
{
    bool (*fn)(const XAbstractItemView*, int, int, XRect*);
    if (!self || !out) return false;
    /* 虚分派（对标 visualRect 为 QAbstractItemView 纯虚函数）：派生
       视图覆写条目几何；编辑器摆放/scrollTo/尺寸提示共用该通路。 */
    fn = (bool (*)(const XAbstractItemView*, int, int, XRect*))
        XVtableGetFunc(XClassGetVtable((XClass*)self),
                       EXAbstractItemView_VisualRect, void*);
    if (!fn) return false;
    return fn(self, row, col, out);
}

void XAbstractItemView_setIconSize(XAbstractItemView* self, int w, int h)
{
    XVarList* args;
    /* [2026-11-23 全对齐] Qt `setIconSize(const QSize&)` 接受**任意** QSize
     * （含 (0,0)、含无效负轴；qabstractitemview.cpp:1622-1629），无效值
     * 只在 initViewItemOption 的 `isValid()` 闸回落 PM_SmallIconSize
     * （:3914-3918）。旧实现拒绝 0 轴、缺省 16x16，与 Qt 两处不符；
     * 现缺省 (-1,-1)，任意整数入参均接受，仅按 int16 存储域钳位
     * （图标尺寸 >32767px 无实际意义，已注为有界差异）。 */
    if (!self) return;
    if (w > 32767) w = 32767;
    if (w < -32768) w = -32768;
    if (h > 32767) h = 32767;
    if (h < -32768) h = -32768;
    if (self->m_iconW == w && self->m_iconH == h) return;
    self->m_iconW = (int16_t)w;
    self->m_iconH = (int16_t)h;
    args = XVarList_Create(XVar(int, w), XVar(int, h));
    if (self && ((XObject*)self)->m_signalSlot && args) {
        XObject_emitSignal((XObject*)self,
                           (size_t)XAbstractItemView_iconSizeChanged_signal,
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    } else if (args) {
        XVarList_delete(args);
    }
    XWidget_update((XWidget*)self);
}

XSize XAbstractItemView_iconSize(const XAbstractItemView* self)
{
    /* 组合 getter：与 iconWidth/iconHeight 同一字段（Qt QSize 以双 int 承载）。
     * [按值返回 2026-11-25] 对标 qabstractitemview.h:165；self 为 NULL 时
     * 两轴 0（与原双输出入口逐值一致）。 */
    XSize out;
    XSize_init(&out, self ? self->m_iconW : 0, self ? self->m_iconH : 0);
    return out;
}

#if XSTYLE_ON
/** @brief initViewItemOption 虚槽的**基类缺省**（对标
 *         QAbstractItemView::initViewItemOption 的 Qt 缺省，
 *         qabstractitemview.h:272；qabstractitemview.cpp:3901）。
 *  @details 〔2026-11-25 A1 提槽〕函数体自原公开入口
 *           `XAbstractItemView_initViewItemOption_base` 原样搬入（逐条等价）；
 *           公开入口改为经 EXAbstractItemView_InitViewItemOption 槽分派、
 *           未绑虚表时回落本函数。 */
static void VXAbstractItemView_initViewItemOption(
    const XAbstractItemView* self, XStyleOptionViewItem* option)
{
    XStyle* style;
    int w;
    int h;
    if (!option) return;
    /* 逐条对标 Qt 6.8 QAbstractItemView::initViewItemOption
     * （qabstractitemview.cpp:3903-3930）：option->initFrom(this) 由
     * 派生侧 XStyleOptionViewItem_init + 本入口的状态覆写共同承担。 */
    option->m_base.m_state &=
        ~(uint32_t)(XStyleState_MouseOver | XStyleState_HasFocus);
    if (self) {
        if (!XWidget_hasFocus((const XWidget*)self))
            option->m_base.m_state &= ~(uint32_t)XStyleState_Active;
        style = XWidget_style((const XWidget*)self);
    } else {
        option->m_base.m_state &= ~(uint32_t)XStyleState_Active;
        style = NULL;
    }
    if (!style) style = XStyle_defaultStyle();
    /* decorationSize：Qt 按**整个 QSize** 判有效性（isValid = 两轴均 >=0，
     * qsize.h:127）——任一轴为负即整组回落样式 PM_SmallIconSize 方形，
     * 不是逐轴回落。这里逐字照搬该语义：m_iconW/H 均 >=0 用存储值，
     * 否则两轴都取 PM（负轴 = 该尺寸"无效"，同 QSize(-1,n) 口径）。 */
    w = self ? (int)self->m_iconW : -1;
    h = self ? (int)self->m_iconH : -1;
    if (w < 0 || h < 0) {
        int pm = 16;
        if (style) {
            int metric = XStyle_pixelMetric_base(
                style, XStylePM_SmallIconSize, &option->m_base);
            if (metric > 0) pm = metric;
        }
        w = pm;
        h = pm;
    }
    XSize_init(&option->m_decorationSize, w, h);
    option->m_decorationPosition = XStyleOptionViewItemPosition_Left;
    /* 对齐数值与 Qt 同构：AlignCenter=HCenter|VCenter=0x84，
     * 用 XPainter.h 的文本对齐常量（本文件已包含）不额外依赖 XAlignment.h。 */
    option->m_decorationAlignment =
        (uint32_t)XPAINTER_TEXT_ALIGN_CENTER;
    option->m_displayAlignment = (uint32_t)(
        XPAINTER_TEXT_ALIGN_LEFT | XPAINTER_TEXT_ALIGN_VCENTER);
    option->m_textElideMode = self
        ? self->m_textElideMode
        : (uint8_t)XAbstractItemViewTextElideMode_ElideRight;
    if (style) {
        int showDeco = XStyle_styleHint_base(
            style, XStyleSH_ItemView_ShowDecorationSelected,
            &option->m_base, (const XWidget*)self);
        option->m_showDecorationSelected = showDeco ? true : false;
    }
    /* rect=QRect()/locale/widget=this 等字段：X 侧 rect 由派生视图按格
     * 填入（不能在此清零，否则覆盖调用点已设矩形）；locale 无对应承载，
     * widget 本入口不代填（派生侧现有 option 构造点未设 m_widget，属
     * 既有有界差异，见头文件 @note）。本入口只兑现 decorationSize 与
     * 上述状态/对齐/省略/装饰位置字段。 */
}

/** @brief 条目选项初始化公开入口：按虚槽分派（对标 qabstractitemview.h:272
 *         的 initViewItemOption protected const virtual；派生可覆写）。
 *  @details 〔2026-11-25 A1 提槽〕保留原公开名
 *           `XAbstractItemView_initViewItemOption_base`（2026-11-14 定案
 *           「虚函数入口只留 `_base`」）；未绑虚表或槽未注册时回落基类缺省
 *           `VXAbstractItemView_initViewItemOption`（原实现）。 */
void XAbstractItemView_initViewItemOption_base(
    const XAbstractItemView* self, XStyleOptionViewItem* option)
{
    if (!self) return;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_InitViewItemOption,
                              bool)) {
        VXAbstractItemView_initViewItemOption(self, option); /* 退原实现。 */
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_InitViewItemOption,
                         void (*)(const XAbstractItemView*,
                                  XStyleOptionViewItem*))(self, option);
}
#endif /* XSTYLE_ON */

/* ==================== 信号发射助手 ==================== */

static void xaiv_emitIndex(XAbstractItemView* self, size_t signal,
                           int row, int col)
{
    XVarList* args = XVarList_Create(XVar(int, row), XVar(int, col));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

static void xaiv_emitVoid(XAbstractItemView* self, size_t signal)
{
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, NULL, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    }
}

/* ==================== 焦点指示（聚焦播种 current 行指示） ==================== */

/*
 * 隔夜台账猎获③（页5 四隐形站）：Tab 走查到条目视图（列表/列表视
 * 图/树/表格）时无任何可见焦点指示。对标 Qt 6.8.3
 * QAbstractItemView::focusInEvent（qabstractitemview.cpp:2297-2322）：
 * current 无效且非鼠标原因聚焦时，以 moveCursor(MoveNext) 取首可见
 * 索引播种 current（setCurrentIndex(index, NoUpdate) 不动选择集合），
 * 随后 viewport->update()。本实现播种坐标取 (0,0)（平铺模型的"首
 * 可见索引"等价位；列表/树/表 current 列口径均为 0）。
 *
 * 指示形态说明：Qt 中聚焦视图的 current 行焦点框（PE_FrameFocusRect，
 * qitemdelegate.cpp:703-722 drawFocus 的 State_HasFocus 门禁；
 * qtreeview.cpp:1855-1876 drawRow 整行焦点框）由条目绘制层（委托/
 * 派生视图）绘制。本库条目绘制分散在派生视图 TU（XListView/
 * XTreeWidget/XTableWidget 自绘，本轮禁改），且软件渲染的 PAINT 事件
 * 在顶层窗口被消化（XWidget.c flushBackingStore 直调最派生
 * paintEvent_base），不经控件级事件分派——基类无"派生条目渲染完成后
 * 叠画焦点框"的可达挂点。故四站可见指示收敛为"focusIn 播种 current
 * 的行/格高亮"（各派生绘制均已消费：XListView cur/选中行高亮、
 * XTableWidget current 格高亮、XTreeWidget 选中行高亮），与任务口径
 * 中树站既有"Down 高亮"指示同形态。
 */

/** @brief 聚焦进入时播种 current（对标 focusInEvent 播种分支）。
 *  @details 条件（对标 qabstractitemview.cpp:2305-2312）：模型非空、
 *           current 无效、非鼠标原因（鼠标点击聚焦不播种，点击本身
 *           会建立 current）。
 *           播种语义：已有选择时走 NoUpdate 等价（仅移 current 不触
 *           碰选择集合，对标 setCurrentIndex(index, NoUpdate)）；完全
 *           无选择时走 setCurrentIndex 的 ClearAndSelect 语义——树站
 *           绘制只高亮选中行，无选择播种若不动选择集合将依旧无指
 *           示（本库指示形态收敛的必要偏离，见上）。 */
static void xaiv_seedCurrentOnFocusIn(XAbstractItemView* view,
                                      XFocusReason reason)
{
    XAbstractItemModel* model;
    if (!view || reason == XFocusReason_Mouse) return;
    model = view->m_model;
    /* 〔view-root〕播种判门按根下有效维度（空根 ⇒ 无可播种条目）。 */
    if (!model || XAbstractItemView_rootRowCount(view) <= 0 ||
        XAbstractItemView_rootColumnCount(view) <= 0)
        return;
    if (view->m_currentRow >= 0 && view->m_currentColumn >= 0) return;
    if (view->m_selectionModel &&
        XItemSelectionModel_selectedCount(view->m_selectionModel) > 0) {
        /* 已有选择但 current 无效（罕见）：仅移 current 不动选择。 */
        xaiv_setCurrentPreservingSelection(view, 0, 0);
        return;
    }
    XAbstractItemView_setCurrentIndex(view, 0, 0);
}

/** @brief 聚焦进入：播种 current（非鼠标原因）后走基类链（基类默认
 *         focusIn 槽携带整控件 update，指示行高亮随重绘出现）。 */
static void VXAbstractItemView_focusInEvent(XWidget* self, XEvent* event)
{
    XFocusReason reason = XFocusReason_Other;
#if XWINDOWEVENT_ON
    if (self && event && XEvent_type(event) == XEVENT_TYPE_FOCUS_IN &&
        XFocusEvent_gotFocus((const XFocusEvent*)event))
        reason = XFocusEvent_reason((const XFocusEvent*)event);
#endif /* XWINDOWEVENT_ON */
    if (self && event && XEvent_type(event) == XEVENT_TYPE_FOCUS_IN)
        xaiv_seedCurrentOnFocusIn((XAbstractItemView*)self, reason);
    XClass_Parent(XAbstractScrollArea, EXWidget_FocusInEvent,
                  void (*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/* ==================== 鼠标事件（点击选择 + 信号） ==================== */

static void VXAbstractItemView_mousePressEvent(XWidget* self, XEvent* event)
{
    XAbstractItemView* view = (XAbstractItemView*)self;
    XMouseEvent* me;
    XPoint pos;
    int row;
    int col;
    if (!view || !event) return;
    /* 〔2026-12-11 VIEW pressed 判据〕Qt mousePressEvent 入口先把
     * releaseFromDoubleClick 清掉（qabstractitemview.cpp:1806），本次按压
     * 将重新播种 pressedIndex（:1821）。 */
    view->m_releaseFromDoubleClick = 0;
    view->m_pressedRow = -1;
    view->m_pressedCol = -1;
    me = (XMouseEvent*)event;
    pos = XMouseEvent_position(me);
    if (XMouseEvent_button(me) != XMouseButton_LeftButton) {
        XEvent_ignore(event);
        return;
    }
    /* 点击交付键盘焦点（对标 Qt QApplicationPrivate::
     * giveFocusAccordingToFocusPolicy，qapplication.cpp:3662：视图
     * StrongFocus 策略含 ClickFocus 位，左键按压即聚焦本视图，方向键
     * 导航随之可达；同 XLineEdit 点击聚焦的库内既有范式）。原因值
     * 用 MouseFocusReason（Qt 同款）：focusInEvent 的 current 播种
     * 门以"非鼠标原因"为条件（qabstractitemview.cpp:2312），鼠标
     * 点击聚焦不得播种 current。窗口型
     * 视图（XComboBox 补全/下拉弹层，本库未见 hide 后还焦机制）不
     * 在此抢焦点：弹层焦点归属组合框自身机制（对标 Qt 弹层由
     * QComboBox 私有机制管理焦点，不经通用点击聚焦路径），避免隐藏
     * 后焦点滞留悬空。 */
    if (!self->m_isWindow)
        XWidget_setFocus_2(self, XFocusReason_Mouse);
    /* §B6：记录左键按下起点（控件局部像素），供 mouseMove 比对
     * startDragDistance 决定何时进入 DraggingState 并发起拖出（对齐 Qt
     * mouseMoveEvent 的拖拽阈值判定）。 */
    view->m_dragPressX = pos.x;
    view->m_dragPressY = pos.y;
    if (XAbstractItemView_indexAt_base(view, pos.x, pos.y, &row, &col)) {
        XAbstractItemViewSelectionMode mode = view->m_selectionMode;
        /* 〔2026-12-11 VIEW pressed 判据〕Qt :1821 无条件播种 pressedIndex
         * （含无效索引，无效由 :1857 的 enabled 门拦发 pressed）。 */
        view->m_pressedRow = row;
        view->m_pressedCol = col;
        /* 点击他格先按提交分支关闭编辑器（对标 Qt 点击编辑格以外的
         * 位置收敛打开的编辑器；点击编辑格本体由编辑器子控件承接）。 */
        if (view->m_editor &&
            (row != view->m_editRow || col != view->m_editCol)) {
            XAbstractItemView_closeEditor(view, view->m_editor,
                                          XItemDelegateEndEditHint_NoHint);
        }
        XItemSelectionModel* sm = view->m_selectionModel;
        bool ctrl = (XMouseEvent_modifiers(me) &
                     XKeyboardModifier_ControlModifier) != 0;
        bool shift = (XMouseEvent_modifiers(me) &
                      XKeyboardModifier_ShiftModifier) != 0;
        bool toggle = (mode == XAbstractItemViewSelectionMode_MultiSelection)
                      || (ctrl && mode !=
                              XAbstractItemViewSelectionMode_SingleSelection &&
                          mode != XAbstractItemViewSelectionMode_NoSelection);
        if (mode == XAbstractItemViewSelectionMode_NoSelection) {
            xaiv_setCurrentPreservingSelection(view, row, col);
        } else if (shift && mode != XAbstractItemViewSelectionMode_SingleSelection) {
            int ar = view->m_selectionAnchorRow;
            int ac = view->m_selectionAnchorCol;
            if (ar < 0 || ac < 0) { ar = row; ac = col; }
            xaiv_selectRect(view, ar, ac, row, col);
            view->m_currentRow = row;
            view->m_currentColumn = col;
            if (sm)
                XItemSelectionModel_setCurrentIndex(
                    sm, row, col, XItemSelectionModelSelectionFlag_NoUpdate);
            XWidget_update((XWidget*)view);
        } else if (toggle && sm) {
            /* 对标 Qt extendedSelectionCommand / multiSelectionCommand
             * 的 Toggle 分支（qabstractitemview.cpp:4227 / 4328-4329
             * [2026-11-20 行号重校：旧引 4311-4315 实为 Key_Space 键盘
             * 分支，Ctrl 点按 Toggle 在 extendedSelectionCommand 尾段
             * 4328-4329]）：
             * 逐格翻转选中态（Ctrl 点按）。 */
            xaiv_selectCell(view, row, col,
                            XItemSelectionModelSelectionFlag_Toggle);
            view->m_currentRow = row;
            view->m_currentColumn = col;
            if (sm)
                XItemSelectionModel_setCurrentIndex(
                    sm, row, col, XItemSelectionModelSelectionFlag_NoUpdate);
            XWidget_update((XWidget*)view);
        } else {
            XAbstractItemView_setCurrentIndex(view, row, col);
            view->m_selectionAnchorRow = row;
            view->m_selectionAnchorCol = col;
        }
        /* 〔2026-12-11 VIEW pressed 判据〕Qt :1812 无 selectionModel 早退、
         * :1857 只在 `index.isValid() && isIndexEnabled(index)` 分支发 pressed。
         * 本库 indexAt 命中即有效 ⇒ 只需选择模型存在 + flags 含 ItemIsEnabled
         * （禁用项也不写当前/选区，对标 Qt 整段分支不进）。 */
        if (view->m_selectionModel && view->m_model) {
            XModelIndex idx = XAbstractItemView_indexForRow(view, row, col);
            if (XModelIndex_isValid(&idx) &&
                (XAbstractItemModel_flagsIndex(view->m_model, &idx) &
                 XItemFlag_ItemIsEnabled)) {
                xaiv_emitIndex(view, (size_t)XAbstractItemView_pressed_signal,
                               row, col);
            }
        }
        /* CurrentChanged 触发位（对标 Qt mousePressEvent 尾部的编辑
         * 判定）：按压改变当前项后按触发位进入编辑。 */
        if ((view->m_editTriggers &
             XAbstractItemViewEditTrigger_CurrentChanged) &&
            view->m_itemsEditable)
            (void)XAbstractItemView_edit_base(
                view, row, col,
                XAbstractItemViewEditTrigger_CurrentChanged, event);
    }
    XEvent_accept(event);
}

static void VXAbstractItemView_mouseReleaseEvent(XWidget* self,
                                                 XEvent* event)
{
    XAbstractItemView* view = (XAbstractItemView*)self;
    XMouseEvent* me;
    XPoint pos;
    int row;
    int col;
    if (!view || !event) return;
    /* [自动滚动 2026-11-03] 松开按键即停表（对齐 Qt mouseReleaseEvent
     * 末尾的 stopAutoScroll 语义）。 */
    view->m_dragSelecting = 0;
    XAbstractItemView_stopAutoScroll(view);
    me = (XMouseEvent*)event;
    pos = XMouseEvent_position(me);
    if (XMouseEvent_button(me) != XMouseButton_LeftButton) {
        XEvent_ignore(event);
        return;
    }
    if (XAbstractItemView_indexAt_base(view, pos.x, pos.y, &row, &col)) {
        /* 〔2026-12-11 VIEW clicked 判据〕Qt mouseReleaseEvent :1963：
         * click = (index == pressedIndex && index.isValid() &&
         *          !releaseFromDoubleClick)；左键才发 clicked（:1994-1996）。
         * 旧实现任意 release 都发 clicked，尾随双击的 release 也发 ⇒ 杀掉。 */
        bool releaseFromDoubleClick = view->m_releaseFromDoubleClick != 0;
        view->m_releaseFromDoubleClick = 0;
        if (row == view->m_pressedRow && col == view->m_pressedCol &&
            !releaseFromDoubleClick) {
            xaiv_emitIndex(view, (size_t)XAbstractItemView_clicked_signal,
                           row, col);
            /* 〔2026-12-11 VIEW activated 判据〕Qt :1997-2005：单击 activated
             * 只在 SH_ItemView_ActivateItemOnSingleClick 样式 hint 为真时发
             * （XCommonStyle 缺省 0 ⇒ 不发）；双击模式的 activated 在
             * mouseDoubleClickEvent 里发。Return 激活仍走 keyPressEvent。 */
            if (view->m_selectionModel && view->m_model &&
                XStyle_styleHint_base(
                    XWidget_style((const XWidget*)view),
                    XStyleSH_ItemView_ActivateItemOnSingleClick, NULL,
                    (const XWidget*)view)) {
                XModelIndex idx = XAbstractItemView_indexForRow(view, row, col);
                if (XModelIndex_isValid(&idx) &&
                    (XAbstractItemModel_flagsIndex(view->m_model, &idx) &
                     XItemFlag_ItemIsEnabled))
                    xaiv_emitIndex(view,
                                   (size_t)XAbstractItemView_activated_signal,
                                   row, col);
            }
        }
        /* SelectedClicked 触发位：选中条目上单击释放进入编辑（对标 Qt
         * mouseReleaseEvent 的编辑判定；拖拽识别简化为选中即触发）。 */
        if ((view->m_editTriggers &
             XAbstractItemViewEditTrigger_SelectedClicked) &&
            view->m_itemsEditable && view->m_selectionModel &&
            XItemSelectionModel_isSelected(view->m_selectionModel, row, col))
            (void)XAbstractItemView_edit_base(
                view, row, col,
                XAbstractItemViewEditTrigger_SelectedClicked, event);
    }
    XEvent_accept(event);
}

static void VXAbstractItemView_mouseDoubleClickEvent(XWidget* self,
                                                     XEvent* event)
{
    XAbstractItemView* view = (XAbstractItemView*)self;
    XMouseEvent* me;
    XPoint pos;
    int row;
    int col;
    if (!view || !event) return;
    me = (XMouseEvent*)event;
    pos = XMouseEvent_position(me);
    if (XAbstractItemView_indexAt_base(view, pos.x, pos.y, &row, &col)) {
        /* 〔2026-12-11 VIEW doubleClicked 判据〕Qt mouseDoubleClickEvent
         * :2009-2015：无效 / 缺 ItemIsEnabled / pressedIndex != index
         * ⇒ 合成一次 MouseButtonPress 走 mousePressEvent 后返回（本库直接
         * 复用同一 press 槽，事件位置/按钮/修饰相同）。 */
        bool enabled = false;
        if (view->m_model) {
            XModelIndex idx = XAbstractItemView_indexForRow(view, row, col);
            enabled = XModelIndex_isValid(&idx) &&
                      (XAbstractItemModel_flagsIndex(view->m_model, &idx) &
                       XItemFlag_ItemIsEnabled) != 0;
        }
        if (!enabled || row != view->m_pressedRow ||
            col != view->m_pressedCol) {
            VXAbstractItemView_mousePressEvent(self, event);
            XEvent_accept(event);
            return;
        }
        xaiv_emitIndex(view,
                       (size_t)XAbstractItemView_doubleClicked_signal,
                       row, col);
        /* DoubleClicked 触发位（对标 Qt mouseDoubleClickEvent：发射
         * doubleClicked 后进入编辑判定）。 */
        {
            bool edited = false;
            if ((view->m_editTriggers &
                 XAbstractItemViewEditTrigger_DoubleClicked) &&
                view->m_itemsEditable)
                edited = XAbstractItemView_edit_base(
                    view, row, col,
                    XAbstractItemViewEditTrigger_DoubleClicked, event);
            /* Qt :2023-2024：双击未进入编辑且样式非单击激活 ⇒ 发 activated
             * （XCommonStyle 该 hint 缺省 0 ⇒ 双击发）。 */
            if (!edited &&
                !XStyle_styleHint_base(
                    XWidget_style((const XWidget*)view),
                    XStyleSH_ItemView_ActivateItemOnSingleClick, NULL,
                    (const XWidget*)view))
                xaiv_emitIndex(view,
                               (size_t)XAbstractItemView_activated_signal,
                               row, col);
        }
        /* Qt :2025：双击尾随 release 不重复发 clicked。 */
        view->m_releaseFromDoubleClick = 1;
    }
    XEvent_accept(event);
}

/** @brief 移动：悬停索引差分——进入新条目才发射 entered（边沿一次）；
 *         由条目移入视口空白（悬停失效）才发射 viewportEntered。 */
/** @brief 边缘自动滚动拍（id 守卫：只消费本视图的自动滚动拍；其他业务
 *         定时器——如派生控件的闪烁/惯性拍——原样链回父类槽）。
 *  @details 对齐 Qt QAbstractItemViewPrivate::startAutoScroll 的
 *           autoScrollTimer 连接：到期调 doAutoScroll。 */
static void VXAbstractItemView_timerEvent(XObject* object, XTimerEvent* event)
{
    XAbstractItemView* view = (XAbstractItemView*)object;
    if (!view || !event) return;
    if (view->m_autoScrollTimerId == XTIMER_INVALID_ID ||
        XTimerEvent_timerId(event) != view->m_autoScrollTimerId) {
        XClass_Parent(XObject, EXObject_TimerEvent,
                      void (*)(XObject*, XTimerEvent*))(object, event);
        return;
    }
    XAbstractItemView_doAutoScroll(view);
    XEvent_accept((XEvent*)event);
}

static void VXAbstractItemView_mouseMoveEvent(XWidget* self, XEvent* event)
{
    XAbstractItemView* view = (XAbstractItemView*)self;
    XMouseEvent* me;
    XPoint pos;
    int row = -1;
    int col = -1;
    int prevRow = -1;
    int prevCol = -1;
    if (!view || !event) return;
    me = (XMouseEvent*)event;
    pos = XMouseEvent_position(me);
    /* [自动滚动 2026-11-03] 左键按住拖选期间记录指针并驱动边缘自动滚动
     * （对齐 Qt mouseMoveEvent 的 DragSelectingState 分支：置状态 → 更新
     * 选区矩形 → 末了按 shouldAutoScroll 启停定时器）。 */
    if (XMouseEvent_buttons(me) & XMouseButton_LeftButton) {
        view->m_dragSelecting = 1;
        XAbstractItemView_updateAutoScrollPointer(view, pos.x, pos.y);
    } else if (view->m_dragSelecting) {
        view->m_dragSelecting = 0;
        XAbstractItemView_stopAutoScroll(view);
    }
    /* §B6 拖出触发（对标 qabstractitemview.cpp:1907-1922 mouseMoveEvent 的
     * 拖拽分支 + :4762-4773 maybeStartDrag）：
     *   `pressedIndex.isValid() && dragEnabled && state != DragSelectingState`
     *   `&& buttons != NoButton && !selectedDraggableIndexes().isEmpty()`
     *   ⇒ setState(DraggingState) + maybeStartDrag；
     *   maybeStartDrag 判据为 `manhattanLength > QApplication::startDragDistance()`
     *   （严格大于），拖完 `setState(NoState)` 并 stopAutoScroll。
     * 整段随 XWINDOWEVENT_ON 裁剪：startDrag 走 XPlatformDrag/XDropAction，
     * 该开关关闭时这些类型与函数定义都不存在（同 XWidget.c:3485-3494 的
     * 「裁剪档回退常量」范式）。 */
#if XWINDOWEVENT_ON
    if (view->m_state != XAbstractItemViewDragState_DraggingState &&
        view->m_state != XAbstractItemViewDragState_DragSelectingState &&
        view->m_dragEnabled && view->m_model && view->m_selectionModel &&
        (XMouseEvent_buttons(me) & XMouseButton_LeftButton)) {
        int dx = pos.x - view->m_dragPressX;
        int dy = pos.y - view->m_dragPressY;
        int dist = (dx > 0 ? dx : -dx) + (dy > 0 ? dy : -dy);
        int threshold = xaiv_startDragDistance();
        if (dist > threshold && xaiv_hasDraggableSelection(view)) {
            view->m_state =
                (uint8_t)XAbstractItemViewDragState_DraggingState;
            /* 〔2026-11-25 G1b 提槽〕拖出经**虚槽分派**（对标 Qt
             * maybeStartDrag → startDrag virtual，qabstractitemview.cpp:
             * 4762-4773）；派生视图覆写 StartDrag 即可定制拖取数据。 */
            XAbstractItemView_startDrag(
                view, XAbstractItemView_supportedDragActions(view));
            /* startDrag 返回即拖放结束（qabstractitemview.cpp:4769-4770）。 */
            view->m_state = (uint8_t)XAbstractItemViewDragState_NoState;
            XAbstractItemView_stopAutoScroll(view);
        }
    }
#endif /* XWINDOWEVENT_ON */
    /* 前后索引差分（对照 XListWidget m_enteredRow 范式并升级为行列
     * 成对+失效态）：修正此前命中即发射——每次移动重复发 entered，
     * 且 viewportEntered 在条目上发射（与 Qt 相反：Qt 在悬停离开
     * 条目进入视口空白区的边沿发射）。 */
    (void)XAbstractItemView_indexAt_base(view, pos.x, pos.y, &row, &col);
    xaiv_hoverGet(view, &prevRow, &prevCol);
    /* 〔2026-12-11 VIEW viewportEntered 判据〕Qt checkMouseMove
     * （qabstractitemview.cpp:143-147）：
     *   if (viewportEnteredNeeded || enteredIndex != index) {
     *       viewportEnteredNeeded = false;
     *       index 有效 -> emit entered(index)；无效 -> emit viewportEntered();
     *       enteredIndex = index;
     *   }
     * ⇒ Enter 视口后置位（VXAbstractItemView_enterEvent），首拍**无论
     *   上一次悬停是否有效**都能发；旧实现要求 prevRow>=0 ⇒ Enter 后
     *   首次移到空白被吞。 */
    {
        bool need = view->m_viewportEnteredNeeded != 0 ||
                    row != prevRow || col != prevCol;
        view->m_viewportEnteredNeeded = 0;
        if (row >= 0 && col >= 0) {
            if (need)
                xaiv_emitIndex(view, (size_t)XAbstractItemView_entered_signal,
                               row, col);
            xaiv_hoverSet(view, row, col);
        } else {
            if (need)
                xaiv_emitVoid(view,
                              (size_t)XAbstractItemView_viewportEntered_signal);
            xaiv_hoverSet(view, -1, -1);
        }
    }
    XEvent_accept(event);
}

/** @brief Enter 视口：置 viewportEnteredNeeded（对标 Qt event() 的
 *         QEvent::Enter 分支，qabstractitemview.cpp:1746-1747）。 */
static void VXAbstractItemView_enterEvent(XWidget* self, XEvent* event)
{
    XAbstractItemView* view = (XAbstractItemView*)self;
    (void)event;
    if (view) view->m_viewportEnteredNeeded = 1;
}

/** @brief 离开：复位悬停差分基准（不发射——对标 Qt HoverLeave 仅复位
 *         悬停索引；再次进入时 entered 重新发射）。 */
static void VXAbstractItemView_leaveEvent(XWidget* self, XEvent* event)
{
    if (!self) return;
    if (event && XEvent_type(event) == XEVENT_TYPE_LEAVE)
        xaiv_hoverRelease((XAbstractItemView*)self);
    XClass_Parent(XAbstractScrollArea, EXWidget_LeaveEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/* ==================== 拖放（§B6，对标 Qt 6.8 qabstractitemview.cpp
 *                        dragEnterEvent/dragMoveEvent/dragLeaveEvent/
 *                        dropEvent/startDrag 与私有 helper） ==================== */

/* ---------------------------------------------------------------- §B6 差异登记
 * 本段是"视图侧"拖放。与 Qt 6.8 原文（qabstractitemview.cpp）逐条比对后
 * 曾有 5 处**结构层**差异；2026-11-15 本批收口①②③（XDropEvent 载荷
 * XByteArray 化 + source 字段 + 构造缺省 ignore，均已落码），④ 经复查
 * 维持登记，⑤⑥⑦ 状态见各自条目：
 *
 * ① 【2026-11-15 已收口】`XDropEvent` 已增 `m_source`（XObject*）+
 *    `XDropEvent_source()/setSource()`（XWindowEvent.{h,c}）；平台投递点
 *    `XWindowSystemInterface_handleDropEvent_bytes` 统一填**接收窗口自身**
 *    （单窗现实：平台层观测不到"发起视图"，接收窗口即本进程拖源的最近
 *    似对象；跨进程不可辨差异见 XWindowEvent.h 类注释）。本段
 *    droppingOnItself 的 source 项**仍按"自身源"恒真处理**（Qt
 *    `source == q` 的精确判等需要"发起视图"标识，窗口≠视图，平台口径
 *    恒填接收窗口 ⇒ 判等条件在本框架不可用）；InternalMove 门控与
 *    possibleActions/dropAction 两项照 Qt 保留不变。
 *
 * ② 【2026-11-15 已收口】`XDropEvent` 载荷已从 XString 改为 XByteArray
 *    （二进制透明）：模型 wire `application/x-qabstractitemmodeldatalist`
 *    的大端 int32 序列（含大量 0x00）原样直达模型——旧链
 *    XString_create_with_length_* 在首个 0x00 截断（XChar.c:174-185
 *    streamInputLenU8）导致载荷必空、端到端不可达的历史缺口已消除。
 *    本段 xaiv_mimeDataFromDrop 改按 XByteArray_data/size 直写 XMimeData，
 *    XString latin1 绕行已删除。真端到端回归锁：
 *    XViewMimeDragAlignTest 的 dropAppliesThroughModel（含 0x00 wire
 *    载荷经视图 drop 事件→模型落库 round-trip）。
 *
 * ③ 【2026-11-15 已收口】`dropOn` 首行 `if (event->isAccepted()) return
 *    false;`（:2218）已加回——前提是 XDropEvent_init 已对齐 QDropEvent
 *    构造缺省 ignore（qevent.cpp:3052 构造尾 `ignore()`；此前 XEvent_init
 *    缺省 accepted=true 使守卫会恒拦）。dragMove 的"默认 ignore，通过才
 *    接受"路径与守卫不冲突（守卫拦 accepted==true，默认 ignore 态不命中）。
 *    四个拖放槽在所有拒绝分支显式 XEvent_ignore 的兜底保留不变。
 *
 * ④ 树形落点**维持登记**（2026-11-15 复查）：Qt 的 dropOn 在 Above/Below
 *    时把 index 换成 index.parent()（:2240-2248）并把 parent 传给模型。
 *    模型侧接口已齐（XAbstractItemModel_indexTree/parentIndex/
 *    rowCountAt/appendTreeNode，§B2 落码），但**视图侧缺"显示行→
 *    XModelIndex（含 internalId）"转换入口**：indexAt_base 只给平铺
 *    (row,col)，XTreeView.c 亦未消费树形层级（无 display↔node 桥），
 *    拿不到落点条目的 XModelIndex 就查不了 parentIndex ⇒ parent 恒
 *    NULL（root 平铺，纯平铺模型上与 Qt 等价）。补桥属视图层新接口
 *    （indexAt 返回值对象或 display→internalId 入口），本批未扩接口，
 *    维持登记。
 *
 * ⑤ 【2026-11-15 B6R 返工已解决】`supportedDropActions`/`supportedDragActions`
 *    曾是**普通函数而非虚槽**（Qt 侧即 virtual，qabstractitemmodel.h:294/
 *    :298），派生模型无法重载成 Move/Link ⇒ InternalMove 端到端不可达。
 *    现已提为虚槽（XAbstractItemModel.h 类定义处
 *    EXAbstractItemModel_SupportedDropActions/SupportedDragActions 两槽，
 *    缺省业务挂表、分派入口 XAbstractItemModel_supportedDropActions_base/
 *    supportedDragActions_base，同 Flags 契约；本段 dropOn/canDrop/
 *    resolveDefaultAction 与视图访问器全部改走 _base）。回归锁：
 *    XViewMimeDragAlignTest 的 supportedActionsAreVirtualSlots 与
 *    dropAppliesThroughModel（B 段 InternalMove 的 dragEnter(Move) 真放行）。
 *
 * ⑥ 平台层**从不填** `dropAction`/`possibleActions`：XDropEvent_init 把它们置
 *    IgnoreAction/0（XWindowEvent.c:702-703），全仓唯一生产者
 *    Drive/Posix/Graphics/XPlatformNativeWindow_posix.c:4549-4574 只传
 *    mimeType/data，不调 setDropAction/setPossibleActions（Qt 侧由平台
 *    drag 的 defaultAction 填入）。⇒ 真实拖入时 action=0，本段动作门控
 *    一律判"不可落"（这是**保守正确**的一侧：绝不误接受；但要真正支持拖入，
 *    必须由平台层填动作）。已登记 openNotes。
 *
 * ⑦ `drag->target()` 不可观测：Qt startDrag 的 InternalMove 豁免
 *    `if (dragDropMode() != InternalMove || drag->target() == viewport())`
 *    （qabstractitemview.cpp:3880-3881）读拖放目标；XPlatformDrag 契约
 *    （XPlatformDrag.h）无 target 查询入口 ⇒ 本段 InternalMove 档
 *    clearOrRemove **保守不删**（取 Qt 该条件的保守分支语义：拖丢到视图
 *    外不得删源，防数据丢失）；DragDrop 档 exec==Moved 恒删（对齐 Qt 非
 *    InternalMove 分支）。补 target 观测需要动 XPlatformDrag（Drive/
 *    Platform 层，非本域 owned），已登记 openNotes。
 *    另：Qt 的 dropEventMoved 置位只在子类 dropEvent（qlistview.cpp:941/
 *    qtableview.cpp:3169/qtreewidget.cpp:3349），基类 QAbstractItemView::
 *    dropEvent 不置位 ⇒ 本框架基类视图条件退化为 exec==Moved（与 Qt 基类
 *    行为逐字一致，非缺件）。
 * ---------------------------------------------------------------- */

#if XWINDOWEVENT_ON

/** @brief 指示线位置推导（对标
 *        QAbstractItemViewPrivate::position(pos,rect,index)，
 *        qabstractitemview.cpp:2266-2288）：按落点距矩形上下边距
 *        （qBound(2, qRound(h/5.5), 12)）判定 Above/Below/On；overwrite
 *        模式（本框架以 m_dragDropOverwriteMode 对应 Qt 的 overwrite）下
 *        贴边即 OnItem。末尾按 :2283-2284 做 **OnItem 降级**：条目 flags
 *        不含 ItemIsDropEnabled 时，OnItem 改为"落在上半 ⇒ AboveItem /
 *        落在下半 ⇒ BelowItem"（否则缺省模型上每个落点都会画满格框）。
 *
 * @param view 目标视图（借用）。
 * @param posX 落点 X（控件局部像素）。
 * @param posY 落点 Y（控件局部像素）。
 * @param rect 命中条目矩形（借用；不可空）。
 * @param row  命中条目行（用于 flags 查询）。
 * @param col  命中条目列（用于 flags 查询）。
 * @return XAbstractItemViewDropIndicatorPosition 枚举值。
 */
static bool xaiv_isIndexDropEnabled(const XAbstractItemView* view,
                                    int row, int col);
static bool xaiv_visualRectOf(const XAbstractItemView* view, int row, int col,
                              XRect* out);
static int  xaiv_viewportWidth(const XAbstractItemView* view);
static int xaiv_dropIndicatorPosition(XAbstractItemView* view, int posX,
                                      int posY, const XRect* rect, int row,
                                      int col)
{
    int margin;
    int r;
    if (!view || !rect) return XAbstractItemViewDropIndicatorPosition_OnViewport;
    if (!view->m_dragDropOverwriteMode) {
        /* 插入模式：距上/下边 <margin 即 Above/Below，否则命中为 OnItem。 */
        margin = (rect->height > 0)
                 ? (int)((double)rect->height / 5.5 + 0.5) : 2;
        if (margin < 2) margin = 2;
        if (margin > 12) margin = 12;
        if (posY - rect->y < margin)
            r = XAbstractItemViewDropIndicatorPosition_AboveItem;
        else if (rect->y + rect->height - posY < margin)
            r = XAbstractItemViewDropIndicatorPosition_BelowItem;
        else if (posX >= rect->x && posX <= rect->x + rect->width &&
                 posY >= rect->y && posY <= rect->y + rect->height)
            r = XAbstractItemViewDropIndicatorPosition_OnItem;
        else
            r = XAbstractItemViewDropIndicatorPosition_OnViewport;
    } else {
        /* overwrite 模式：贴边即 OnItem（Qt :2278-2280 touchingRect）。 */
        if (posX >= rect->x - 1 && posX <= rect->x + rect->width + 1 &&
            posY >= rect->y - 1 && posY <= rect->y + rect->height + 1)
            r = XAbstractItemViewDropIndicatorPosition_OnItem;
        else
            r = XAbstractItemViewDropIndicatorPosition_OnViewport;
    }
    /* qabstractitemview.cpp:2283-2284 OnItem 降级（条目不可 drop 时）。 */
    if (r == XAbstractItemViewDropIndicatorPosition_OnItem &&
        row >= 0 && col >= 0 && !xaiv_isIndexDropEnabled(view, row, col))
        r = (posY < rect->y + rect->height / 2)
                ? XAbstractItemViewDropIndicatorPosition_AboveItem
                : XAbstractItemViewDropIndicatorPosition_BelowItem;
    return r;
}

/** @brief 安全取条目矩形（先清零、再查 visualRect 虚槽）。
 *
 *        为什么要包装：`XAbstractItemView_visualRect_base` 在**失败时不写
 *        out**（XListView.c:465-466 对 col != m_modelColumn 直接 return
 *        false），调用点若不判返回值就用 rect 会读到栈垃圾（铁律：局部
 *        结构体交给框架前先清零）。
 *
 * @param view 目标视图（借用）。
 * @param row  条目行。
 * @param col  条目列。
 * @param out  输出矩形（非空；失败时保持全 0）。
 * @return 取到有效矩形返回 true；越界/视图不支持该格返回 false。
 */
static bool xaiv_visualRectOf(const XAbstractItemView* view, int row, int col,
                              XRect* out)
{
    if (!out) return false;
    XRect_init(out, 0, 0, 0, 0);
    if (!view) return false;
    return XAbstractItemView_visualRect_base(view, row, col, out);
}

/** @brief 视口宽度（对标 Qt `viewport()->width()`，qabstractitemview.cpp:2082）。
 *
 *        指示线横线/整行拓宽按**视口**宽算，不是控件本体宽——本体宽包含
 *        纵向滚动条，直接用会多出滚动条宽度。XAbstractScrollArea 有真视口
 *        子控件（XAbstractScrollArea.h:138），取不到时回退本体宽。
 *
 * @param view 目标视图（借用）。
 * @return 视口宽（像素）；self 为空返回 0。
 */
static int xaiv_viewportWidth(const XAbstractItemView* view)
{
    XWidget* vp;
    if (!view) return 0;
    vp = XAbstractScrollArea_viewport((const XAbstractScrollArea*)view);
    if (vp) {
        int w = XWidget_width(vp);
        if (w > 0) return w;
    }
    return XWidget_width((const XWidget*)view);
}

/** @brief 条目是否允许作为 drop 落点（对标
 *        QAbstractItemViewPrivate::isIndexDropEnabled，qabstractitemview_p.h
 *        :262：`model->flags(index) & Qt::ItemIsDropEnabled`）。
 *
 *        消费点两处：① `xaiv_dropIndicatorPosition` 的 OnItem 降级
 *        （qabstractitemview.cpp:2283-2284）；② `xaiv_dropOn` 的
 *        OnViewport 分支按 rootIndex 可落判定（:2110-2113，本框架 root 平铺
 *        ⇒ 以 row/col<0 表示 root，此时查模型"根可落"为无条目可查，按
 *        不可落处理）。
 * @param view 目标视图（借用）。
 * @param row  条目行（<0 表示 root）。
 * @param col  条目列（<0 表示 root）。
 * @return 可落返回 true。
 * @note 本框架无树形祖先链（Qt 沿 parent 逐级查），单条目判定即完整语义。
 */
static bool xaiv_isIndexDropEnabled(const XAbstractItemView* view,
                                    int row, int col)
{
    if (!view || !view->m_model) return false;
    if (row < 0 || col < 0) return false; /* root：无条目可查 ⇒ 不可落。 */
    return (XAbstractItemModel_flags_base(view->m_model, row, col) &
            XItemFlag_ItemIsDropEnabled) != 0;
}

/** @brief 当前拖放是否落在自身选择集合上（对标
 *        QAbstractItemViewPrivate::droppingOnItself，qabstractitemview.cpp:
 *        2135-2153）。Qt 的门控是三段与：
 *          `event->source() == q && (possibleActions & MoveAction) && dropAction == MoveAction`
 *        ⇒ 才逐祖先查落点是否在选中集合内。本框架 XDropEvent **无 source
 *        字段**（跨进程/同进程不可辨），故 source 项视为恒真（等价"自身源"），
 *        其余两项照 Qt 逐字保留——这样外部 Copy 落到已选行不会被误拦，而
 *        InternalMove/Move 自拖自拦仍然生效。
 * @param view 目标视图（借用）。
 * @param drop 拖放事件（借用；读 possibleActions/dropAction）。
 * @param row  落点行（<0 无落点）。
 * @param col  落点列（<0 无落点）。
 * @return 落在自身选择集合上返回 true（调用方据此不落数据/不接受）。
 */
static bool xaiv_droppingOnItself(const XAbstractItemView* view,
                                  const XDropEvent* drop, int row, int col)
{
    XItemSelectionModel* sm;
    int i;
    int n;
    int* rows;
    int* cols;
    int dropAction;
    if (!view || !drop) return false;
    if (row < 0 || col < 0) return false;
    /* InternalMove 下动作恒视为 MoveAction（:2139-2140）。 */
    dropAction = (view->m_dragDropMode ==
                  (uint8_t)XAbstractItemViewDragDropMode_InternalMove)
                     ? (int)XDropAction_MoveAction
                     : XDropEvent_dropAction(drop);
    /* `event->source() == q` 本框架不可辨，按"自身源"处理；
     * 其余两项照 Qt：possibleActions & MoveAction 且 dropAction == MoveAction。 */
    if (!((XDropEvent_possibleActions(drop) & (int)XDropAction_MoveAction)))
        return false;
    if (dropAction != (int)XDropAction_MoveAction)
        return false;
    sm = view->m_selectionModel;
    if (!sm) return false;
    n = XItemSelectionModel_selectedIndexes(sm, NULL, NULL, 0);
    if (n <= 0) return false;
    rows = (int*)XMalloc_System(sizeof(int) * (size_t)n);
    cols = (int*)XMalloc_System(sizeof(int) * (size_t)n);
    if (!rows || !cols) {
        if (rows) XFree_System(rows);
        if (cols) XFree_System(cols);
        return false;
    }
    n = XItemSelectionModel_selectedIndexes(sm, rows, cols, n);
    for (i = 0; i < n; ++i) {
        if (rows[i] == row && cols[i] == col) {
            XFree_System(rows);
            XFree_System(cols);
            return true;
        }
    }
    XFree_System(rows);
    XFree_System(cols);
    return false;
}

/** @brief 计算落点 row/col 与指示线（对标
 *        QAbstractItemViewPrivate::dropOn，qabstractitemview.cpp:2215-2263）。
 *        ① 首行 `if (event->isAccepted()) return false;`（Qt :2218 同款）：
 *        "已接受"=已被上层处理，不再重复落。2026-11-15 起可安全照搬——
 *        XDropEvent_init 已对齐 QDropEvent 构造缺省 ignore（qevent.cpp:
 *        3052 构造尾 `ignore()`），事件进视图时是"未接受"，dragMove 的
 *        "默认 ignore，通过才接受"路径与守卫不冲突（守卫拦 accepted==true）。
 *        ② 动作不在 supportedDropActions 内 ⇒ false（Qt :2230 同款门控）；
 *        ③ 命中条目→按 position 求 Above/Below/OnItem，未命中→OnViewport(root)。
 *        本框架未建树形层级：parent 恒为 NULL（root），Above/Below 只回
 *        row/col（Qt 同时把 index 换成 parent，此处等价于 root 平铺）。
 *        返回 true 表示可落（m_dropIndicatorPosition/m_dropRect 已缓存）。 */
static bool xaiv_dropOn(XAbstractItemView* view, const XDropEvent* drop,
                        int* outRow, int* outCol)
{
    int posX;
    int posY;
    int row = -1;
    int col = -1;
    XRect rect;
    int pos;
    if (!view || !drop) return false;
    /* Qt :2218 `if (event->isAccepted()) return false;`——已接受的 drop
     * 不再重复定位落点（差异③收口）。 */
    if (XEvent_isAccepted((const XEvent*)drop)) return false;
    *outRow = -1;
    *outCol = -1;
    posX = XDropEvent_position(drop).x;
    posY = XDropEvent_position(drop).y;
    if (!XAbstractItemView_indexAt_base(view, posX, posY, &row, &col)) {
        row = -1;
        col = -1;
    }
    /* ① qabstractitemview.cpp:2230 `if (model->supportedDropActions() &
     * event->dropAction())`——动作不受支持即不可落（不写指示线）。
     * 有效动作 = InternalMove 时恒 MoveAction（与 :2139-2140 的
     * droppingOnItself 同款归一）。
     * **IgnoreAction(0) 不得跳过门控**：Qt 里 `supported & 0` 为 0 ⇒ 不可落；
     * 而平台层当前从不填 dropAction（XDropEvent_init 置 IgnoreAction，
     * 全仓唯一生产者 XPlatformNativeWindow_posix.c:4549-4574 不调 setter）
     * ⇒ 若放行 0 就在真实路径上把最严格的落点门禁整段绕过。 */
    {
        int effAction = (view->m_dragDropMode ==
                         (uint8_t)XAbstractItemViewDragDropMode_InternalMove)
                            ? (int)XDropAction_MoveAction
                            : XDropEvent_dropAction(drop);
        if (view->m_model &&
            !(XAbstractItemModel_supportedDropActions_base(view->m_model) &
              effAction))
            return false;
    }
    /* 指示线位置与矩形（仅 OnItem 在命中条目上画框；Above/Below 画横线）。 */
    view->m_hasDropRect = 0;
    if (row >= 0 && col >= 0 && xaiv_visualRectOf(view, row, col, &rect)) {
        pos = xaiv_dropIndicatorPosition(view, posX, posY, &rect, row, col);
        view->m_dropIndicatorPosition = (uint8_t)pos;
        if (pos == XAbstractItemViewDropIndicatorPosition_OnItem) {
            view->m_hasDropRect = 1;
            view->m_dropRectX = rect.x;
            view->m_dropRectY = rect.y;
            view->m_dropRectW = rect.width;
            view->m_dropRectH = rect.height;
        } else if (pos == XAbstractItemViewDropIndicatorPosition_AboveItem ||
                   pos == XAbstractItemViewDropIndicatorPosition_BelowItem) {
            /* Qt :2082 用 viewport()->width()（视口宽，不含滚动条），
             * 不是控件本体宽。 */
            int w = xaiv_viewportWidth(view);
            int ry = (pos == XAbstractItemViewDropIndicatorPosition_AboveItem)
                         ? rect.y
                         : rect.y + rect.height;
            view->m_hasDropRect = 1;
            view->m_dropRectX = 0;
            view->m_dropRectY = ry;
            view->m_dropRectW = w;
            view->m_dropRectH = 0;
            *outRow = (pos == XAbstractItemViewDropIndicatorPosition_AboveItem)
                          ? row
                          : row + 1;
            *outCol = col;
        }
    } else {
        view->m_dropIndicatorPosition =
            (uint8_t)XAbstractItemViewDropIndicatorPosition_OnViewport;
        /* 命中视口空白：落点即 root（本框架树形层级未建，parent 恒 NULL）。
         * qabstractitemview.cpp:2110-2113：OnViewport 也要
         * `isIndexDropEnabled(rootIndex())` 才可落——root 无条目可查
         * （row/col<0）⇒ 不可落（缺省模型 flags 无 DropEnabled，与 Qt 同）。 */
        if (!xaiv_isIndexDropEnabled(view, -1, -1)) return false;
    }
    if (xaiv_droppingOnItself(view, drop, row, col)) return false;
    return true;
}

/** @brief 由框架 XDropEvent 重建 XMimeData（对标 Qt 拖放：QDropEvent 里
 *        携带的 QMimeData 与视图/模型层看到的是同一对象）。
 *
 *        本框架 XDropEvent 以 (mimeType, data=XByteArray) 承载（无多格式
 *        并行），此处据其重建一个 XMimeData 供模型侧 canDropMimeData/
 *        dropMimeData 消费（§B2 契约：模型侧接收 XMimeData）。
 *
 * @param drop 拖放事件（借用）。
 * @return 新建 XMimeData（调用方 XClassDelete）；drop 为空或分配失败返回 NULL。
 * @note   载荷二进制透明（2026-11-15 差异②收口后）：XDropEvent 载荷已是
 *         XByteArray，按字节原样直达（含 0x00 的模型 wire 不截断）；
 *         MIME 类型名仍走 XString_toUtf8。 */
static XMimeData* xaiv_mimeDataFromDrop(const XDropEvent* drop)
{
    XMimeData* md;
    XString* mt;
    XByteArray* dt;
    const char* m;
    const char* d;
    int dl;
    if (!drop) return NULL;
    md = XMimeData_create();
    if (!md) return NULL;
    mt = XDropEvent_mimeType(drop);
    dt = XDropEvent_data(drop);
    m = mt ? XString_toUtf8(mt) : "";
    /* 载荷二进制透明直达：XDropEvent 载荷已是 XByteArray（2026-11-15
     * 差异②收口），按字节原样进 XMimeData——模型 wire 大端首字节 0x00
     * 不再被 XString 通道截断。 */
    d = dt ? (const char*)XByteArray_data(dt) : "";
    dl = dt ? (int)XByteArray_size_base(dt) : 0;
    if (m && m[0])
        XMimeData_setData_bytes(md, m, (const unsigned char*)d, dl);
    if (mt) XClassDelete((XClass*)mt);
    if (dt) XClassDelete((XClass*)dt);
    return md;
}

/** @brief 是否存在可拖选中索引（对标 QAbstractItemViewPrivate::
 *        selectedDraggableIndexes 非空判定：选中且 flags 含 ItemIsDragEnabled）。
 *        本框架基类模型缺省 flags 为 Selectable|Enabled（无 DragEnabled），
 *        因此基类模型上恒 false——与 Qt 基类 QAbstractItemModel::flags 返回
 *        NoItemFlags 的同口径表现（可拖需派生模型加位）。 */
static bool xaiv_hasDraggableSelection(const XAbstractItemView* view)
{
    XItemSelectionModel* sm;
    int n;
    int i;
    int* rows;
    int* cols;
    bool any = false;
    if (!view || !view->m_model || !view->m_selectionModel) return false;
    sm = view->m_selectionModel;
    n = XItemSelectionModel_selectedIndexes(sm, NULL, NULL, 0);
    if (n <= 0) return false;
    rows = (int*)XMalloc_System(sizeof(int) * (size_t)n);
    cols = (int*)XMalloc_System(sizeof(int) * (size_t)n);
    if (!rows || !cols) {
        if (rows) XFree_System(rows);
        if (cols) XFree_System(cols);
        return false;
    }
    n = XItemSelectionModel_selectedIndexes(sm, rows, cols, n);
    for (i = 0; i < n; ++i) {
        if (XAbstractItemModel_flags_base(view->m_model, rows[i], cols[i]) &
            XItemFlag_ItemIsDragEnabled) { any = true; break; }
    }
    XFree_System(rows);
    XFree_System(cols);
    return any;
}

/** @brief 拖出启动距离 px（对标 QApplication::startDragDistance；
 *        XApplication 被裁剪时回退 Qt 缺省 10）。
 *
 * @return 像素距离；恒返回非负值。
 * @note 范式逐字对齐 Src/XGui/Widget/XWidget.c:3485-3494
 *       （xwidget_gestureStartDragDistance）：条件包含 + 常量回退，使
 *       XAPPLICATION_ON=0 / XGUIAPPLICATION_ON=0 的裁剪档可编译且不产生
 *       `U XApplication_startDragDistance` 未定义符号。 */
static int xaiv_startDragDistance(void)
{
#if XAPPLICATION_ON && XGUIAPPLICATION_ON
    int dist = XApplication_startDragDistance(); /* 内部已带 10 回退。 */
    if (dist >= 0) return dist;
#endif /* XAPPLICATION_ON && XGUIAPPLICATION_ON */
    return 10;
}

static bool xaiv_canDrop(XAbstractItemView* view, const XDropEvent* drop)
{
    int action;
    const char* mime;
    XString* mt;
    XStringList* types;
    int i;
    int n;
    int row = -1;
    int col = -1;
    bool hit = false;
    if (!view || !drop || !view->m_model) return false;
    action = XDropEvent_dropAction(drop);
    /* DragEnter：动作被 supportedDropActions 允许且待落格式命中即接受
     * （qabstractitemview_p.h:140-155：严格 dropAction() & supportedDropActions()，
     * 不做动作回落——回落会在"动作不匹配"时错误接受）。 */
    if (XEvent_type((const XEvent*)drop) == XEVENT_TYPE_DRAG_ENTER) {
        int supported = XAbstractItemModel_supportedDropActions_base(view->m_model);
        if (!(action & supported)) return false;
        if (action == 0) return false;
        mt = XDropEvent_mimeType(drop);
        mime = mt ? XString_toUtf8(mt) : "";
        types = XAbstractItemModel_mimeTypes(view->m_model);
        n = types ? (int)XStringList_size_base(types) : 0;
        for (i = 0; i < n; ++i) {
            const XString* t = (const XString*)XStringList_at_base(types, (int64_t)i);
            const char* ts = t ? XString_toUtf8(t) : "";
            if (mime && XStrcmp(mime, ts) == 0) { hit = true; break; }
        }
        if (types) XClassDelete((XClass*)types);
        if (mt) XClassDelete((XClass*)mt);
        return hit;
    }
    /* dragMove/drop：经 dropOn 算落点后查 canDropMimeData（§B2 契约）。 */
    if (!xaiv_dropOn(view, drop, &row, &col)) return false;
    if (view->m_dragDropMode ==
            (uint8_t)XAbstractItemViewDragDropMode_InternalMove)
        action = (int)XDropAction_MoveAction;
    {
        XMimeData* md = xaiv_mimeDataFromDrop(drop);
        if (!md) return false;
        /* §B2 契约：模型侧 canDropMimeData(data,action,row,col,parent)；本框架
         * 未建树形层级，parent 以 NULL 承载（root）。 */
        hit = XAbstractItemModel_canDropMimeData(view->m_model, md, action,
                                                row, col, NULL);
        XClassDelete((XClass*)md);
    }
    return hit;
}

/** @brief 默认拖放动作协商（对标 QAbstractItemView::startDrag 的
 *        defaultDropAction 推导，qabstractitemview.cpp:3876-3883）。
 *
 *        Qt 原文：
 *          `if (dragDropMode() == InternalMove) supportedActions &= ~CopyAction;`
 *          `if (d->defaultDropAction != IgnoreAction && (supportedActions & d->defaultDropAction))`
 *          `    defaultDropAction = d->defaultDropAction;`
 *          `else if (supportedActions & CopyAction && dragDropMode() != InternalMove)`
 *          `    defaultDropAction = CopyAction;`
 *        ⇒ 返回值恒为**单一** DropAction（Ignore/Copy/Move/Link 之一），
 *        绝不返回多动作掩码——`XDropEvent_setDropAction` 只接受单一动作
 *        （Qt `QDropEvent::setDropAction` 文档：「只能取 proposedActions 中
 *        的一个」）。
 *
 * @param view     目标视图（借用）。
 * @param possible 事件可用动作位组合（XDropAction 按位或；用于与
 *                 defaultDropAction 求交，Qt 的 supportedActions 形参）。
 * @return 单一 XDropAction 值；无可协商时返回 IgnoreAction。
 */
static int xaiv_resolveDefaultAction(XAbstractItemView* view, int possible)
{
    int supported;
    if (!view || !view->m_model) return (int)XDropAction_IgnoreAction;
    supported = XAbstractItemModel_supportedDropActions_base(view->m_model);
    /* Qt :3876-3877：InternalMove 先剥掉 CopyAction。 */
    if (view->m_dragDropMode ==
        (uint8_t)XAbstractItemViewDragDropMode_InternalMove)
        supported &= ~(int)XDropAction_CopyAction;
    /* Qt :3878-3879：defaultDropAction 在 (supported ∩ possible) 内即采用。 */
    if (view->m_defaultDropAction != 0 &&
        (supported & (int)view->m_defaultDropAction) &&
        (possible & (int)view->m_defaultDropAction))
        return (int)view->m_defaultDropAction;
    /* Qt :3881：非 InternalMove 且 supported 含 Copy ⇒ Copy。 */
    if ((supported & (int)XDropAction_CopyAction) &&
        view->m_dragDropMode !=
            (uint8_t)XAbstractItemViewDragDropMode_InternalMove)
        return (int)XDropAction_CopyAction;
    /* 其余：在 (supported ∩ possible) 里取第一个单一动作（Move→Link 序）。
     * 绝不返回组合掩码（setDropAction 只接受单一动作）。 */
    if ((supported & possible & (int)XDropAction_MoveAction))
        return (int)XDropAction_MoveAction;
    if ((supported & possible & (int)XDropAction_LinkAction))
        return (int)XDropAction_LinkAction;
    return (int)XDropAction_IgnoreAction;
}

/** @brief 拖动进入（对标 QAbstractItemView::dragEnterEvent，
 *        qabstractitemview.cpp:2036-2052）：InternalMove 且（源非自身或
 *        Move 不被允许）直接返回；canDrop 通过则 accept + setState(
 *        DraggingState)，否则 ignore。 */
static void VXAbstractItemView_dragEnterEvent(XWidget* self, XEvent* event)
{
    XAbstractItemView* view = (XAbstractItemView*)self;
    XDropEvent* drop = (XDropEvent*)event;
    if (!view || !event) return;
    /* 内部移动：Move 不被允许时拒绝（Qt 同口径；源判定本端口无 source，
     * 见本段 §B6 差异登记①）。
     * Qt 此处是 bare `return;`（事件保持 QDropEvent 的缺省"未接受"）；本框架
     * XEvent 缺省 accepted=true，故必须显式 ignore 才等价——否则平台层
     * XWindowSystemInterface.c:707 会把"被门控拒绝"当成功回给 XDND。 */
    if (view->m_dragDropMode ==
            (uint8_t)XAbstractItemViewDragDropMode_InternalMove &&
        !((XDropEvent_possibleActions(drop) & (int)XDropAction_MoveAction))) {
        XEvent_ignore(event);
        return;
    }
    if (xaiv_canDrop(view, drop)) {
        XEvent_accept(event);
        /* qabstractitemview.cpp:2046 setState(DraggingState)。 */
        view->m_state = (uint8_t)XAbstractItemViewDragState_DraggingState;
    } else {
        XEvent_ignore(event);
    }
}

/** @brief 拖动移动（对标 QAbstractItemView::dragMoveEvent，
 *        qabstractitemview.cpp:2058-2127）：默认忽略 → InternalMove 早退 →
 *        canDrop（内部 dropOn 已算指示线位置/矩形，含 droppingOnItself 过滤）
 *        → 通过则接受建议动作 + SelectRows 整行拓宽 → 边缘自动滚动。 */
static void VXAbstractItemView_dragMoveEvent(XWidget* self, XEvent* event)
{
    XAbstractItemView* view = (XAbstractItemView*)self;
    XDropEvent* drop = (XDropEvent*)event;
    XPoint pos;
    int action;
    XRect r;
    if (!view || !event) return;
    pos = XDropEvent_position(drop);
    view->m_dragPosX = pos.x;
    view->m_dragPosY = pos.y;
    if (view->m_dragDropMode ==
            (uint8_t)XAbstractItemViewDragDropMode_InternalMove &&
        !((XDropEvent_possibleActions(drop) & (int)XDropAction_MoveAction))) {
        /* 同 dragEnterEvent：Qt bare return ⇒ 本框架须显式 ignore。 */
        XEvent_ignore(event);
        return;
    }
    XEvent_ignore(event); /* 默认忽略，canDrop 通过才接受。 */
    if (!xaiv_canDrop(view, drop)) {
        /* 不可落：清指示线并重绘（Qt 的 dropIndicatorRect = QRect() 分支）。 */
        view->m_hasDropRect = 0;
        view->m_dropIndicatorPosition =
            (uint8_t)XAbstractItemViewDropIndicatorPosition_OnViewport;
        XWidget_update((XWidget*)view);
        return;
    }
    action = XDropEvent_dropAction(drop);
    if (action == (int)XDropAction_IgnoreAction)
        action = xaiv_resolveDefaultAction(view,
                                          XDropEvent_possibleActions(drop));
    /* qabstractitemview.cpp:2074：`if (index.isValid() && d->showDropIndicator)`
     * ——关掉指示线时既不写 m_dropRect 也不保留位置（把位置归 OnViewport，
     * 语义等价 Qt 的 dropIndicatorRect=QRect() 分支，只是不画）。
     * 此前 m_showDropIndicator 只有 setter/getter 无人读 = 死旋钮。 */
    if (!view->m_showDropIndicator) {
        view->m_hasDropRect = 0;
        view->m_dropIndicatorPosition =
            (uint8_t)XAbstractItemViewDropIndicatorPosition_OnViewport;
        XDropEvent_setDropAction(drop, action);
        XEvent_accept(event);
        XWidget_update((XWidget*)view);
        if (XAbstractItemView_shouldAutoScroll(view, pos.x, pos.y))
            XAbstractItemView_startAutoScroll(view);
        return;
    }
    /* SelectRows 且 Above/Below 时把指示线矩形拓宽到视口整行
     * （qabstractitemview.cpp:2078-2084）。 */
    if (view->m_selectionBehavior ==
            (uint8_t)XAbstractItemViewSelectionBehavior_SelectRows &&
        view->m_dropIndicatorPosition !=
            (uint8_t)XAbstractItemViewDropIndicatorPosition_OnViewport &&
        view->m_dropIndicatorPosition !=
            (uint8_t)XAbstractItemViewDropIndicatorPosition_OnItem) {
        int row = -1, col = -1;
        if (XAbstractItemView_indexAt_base(view, pos.x, pos.y, &row, &col)
            && row >= 0 && xaiv_visualRectOf(view, row, 0, &r)) {
            view->m_dropRectX = r.x;
            view->m_dropRectY =
                (view->m_dropIndicatorPosition ==
                 (uint8_t)XAbstractItemViewDropIndicatorPosition_AboveItem)
                    ? r.y : r.y + r.height;
            /* Qt :2082 `viewport()->width() - 1 - rect.x()`。 */
            view->m_dropRectW = xaiv_viewportWidth(view) - 1 - r.x;
            view->m_dropRectH = 0;
        }
    }
    XDropEvent_setDropAction(drop, action);
    XEvent_accept(event);
    XWidget_update((XWidget*)view);
    /* 边缘自动滚动（对标 Qt 的 shouldAutoScroll→startAutoScroll）。 */
    if (XAbstractItemView_shouldAutoScroll(view, pos.x, pos.y))
        XAbstractItemView_startAutoScroll(view);
}

/** @brief 拖动离开（对标 QAbstractItemView::dragLeaveEvent，
 *        qabstractitemview.cpp:2177）：停自动滚动、复位状态、清指示线、重绘。 */
static void VXAbstractItemView_dragLeaveEvent(XWidget* self, XEvent* event)
{
    XAbstractItemView* view = (XAbstractItemView*)self;
    (void)event;
    if (!view) return;
    XAbstractItemView_stopAutoScroll(view);
    view->m_state = (uint8_t)XAbstractItemViewDragState_NoState;
    view->m_dropIndicatorPosition =
        (uint8_t)XAbstractItemViewDropIndicatorPosition_OnItem;
    view->m_hasDropRect = 0;
    XWidget_update((XWidget*)view);
}

/** @brief 放置（对标 QAbstractItemView::dropEvent，
 *        qabstractitemview.cpp:2177）：定位落点→模型 dropMimeData→接受/忽略。 */
static void VXAbstractItemView_dropEvent(XWidget* self, XEvent* event)
{
    XAbstractItemView* view = (XAbstractItemView*)self;
    XDropEvent* drop = (XDropEvent*)event;
    int action;
    int row = -1;
    int col = -1;
    if (!view || !event || !view->m_model) return;
    if (view->m_dragDropMode ==
            (uint8_t)XAbstractItemViewDragDropMode_InternalMove) {
        if (!((XDropEvent_possibleActions(drop) & (int)XDropAction_MoveAction))) {
            /* 同 dragEnterEvent：Qt bare return ⇒ 本框架须显式 ignore。 */
            XEvent_ignore(event);
            return;
        }
    }
    /* 协商动作（Qt：InternalMove→MoveAction；否则取事件当前动作或默认）。 */
    action = (view->m_dragDropMode ==
               (uint8_t)XAbstractItemViewDragDropMode_InternalMove)
                 ? (int)XDropAction_MoveAction
                 : XDropEvent_dropAction(drop);
    if (action == (int)XDropAction_IgnoreAction)
        action = xaiv_resolveDefaultAction(view,
                                          XDropEvent_possibleActions(drop));
    if (!xaiv_dropOn(view, drop, &row, &col)) {
        /* 不可落：显式 ignore（**不能只靠缺省态**）。DQ：本框架
         * XEvent_init 缺省 m_accepted=true（XEvent.c:78）且平台路径
         * XWindowSystemInterface.c:697-706 靠 `handled && isAccepted()` 判成功，
         * 若不 ignore 则"模型拒绝/格式不符"会被上层当成功回给 XDND。 */
        XEvent_ignore(event);
        XAbstractItemView_stopAutoScroll(view);
        view->m_state = (uint8_t)XAbstractItemViewDragState_NoState;
        view->m_hasDropRect = 0;
        XWidget_update((XWidget*)view);
        return;
    }
    /* §B2 契约：模型侧 dropMimeData(data,action,row,col,parent)。本端口由
     * 框架 XDropEvent 的 (mimeType,data) 重建 XMimeData 后传入（见
     * xaiv_mimeDataFromDrop）；本框架未建树形层级，parent 以 NULL 承载（root）。 */
    {
        XMimeData* md = xaiv_mimeDataFromDrop(drop);
        bool applied = false;
        if (md) {
            applied = XAbstractItemModel_dropMimeData(view->m_model, md,
                                                    action, row, col, NULL);
            XClassDelete((XClass*)md);
        }
        if (applied) {
            XDropEvent_setDropAction(drop, action);
            XEvent_accept(event);
        } else {
            /* 模型拒绝：显式 ignore（同上门禁理由）。 */
            XEvent_ignore(event);
        }
    }
    XAbstractItemView_stopAutoScroll(view);
    view->m_state = (uint8_t)XAbstractItemViewDragState_NoState;
    view->m_hasDropRect = 0;
    XWidget_update((XWidget*)view);
}

bool XAbstractItemView_tryInternalMoveReorder(XAbstractItemView* self,
                                              XDropEvent* event)
{
    XAbstractItemModel* model;
    XItemSelectionModel* sm;
    int row = -1;
    int col = -1;
    int pos;
    int n;
    int i;
    int r;
    int* rows = NULL;
    int* cols = NULL;
    bool dataMoved = false;
    if (!self || !event) return false;
    model = self->m_model;
    sm = self->m_selectionModel;
    if (!model || !sm) return false;
    /* 门禁（对标 QTableView::dropEvent / QListView::dropEvent）：
     *   ① InternalMove（本库无拖源视图标识，以模式作自身源代理——同
     *      §B6 段注①）；② 非覆盖模式（overwrite 时是"落到条目上"，不是
     *      行间重排）；③ possibleActions 含 Move；④ 事件尚未被接受。 */
    if (self->m_dragDropMode !=
            (uint8_t)XAbstractItemViewDragDropMode_InternalMove)
        return false;
    if (self->m_dragDropOverwriteMode) return false;
    if (!(XDropEvent_possibleActions(event) & (int)XDropAction_MoveAction))
        return false;
    if (XEvent_isAccepted((const XEvent*)event)) return false;
    /* 落点：必须落在**条目之间**（Above/Below，parent=root）；OnItem 是
     * 落到条目上（交给 dropMimeData 语义），不在此重排。
     * （Qt 条件 `d->dropOn(...) && !topIndex.isValid() && col != -1`：
     *  dropOn 对 Above/Below 把 topIndex 换成 index.parent()，本库平铺
     *  ⇒ parent 恒无效、outCol 恒有效。） */
    if (!xaiv_dropOn(self, event, &row, &col)) return false;
    pos = (int)self->m_dropIndicatorPosition;
    if ((pos != XAbstractItemViewDropIndicatorPosition_AboveItem &&
         pos != XAbstractItemViewDropIndicatorPosition_BelowItem) ||
        row < 0 || col < 0) {
        return false;
    }
    n = XItemSelectionModel_selectedIndexes(sm, NULL, NULL, 0);
    if (n <= 0) return false;
    rows = (int*)XMalloc_System(sizeof(int) * (size_t)n);
    cols = (int*)XMalloc_System(sizeof(int) * (size_t)n);
    if (!rows || !cols) {
        if (rows) XFree_System(rows);
        if (cols) XFree_System(cols);
        return false;
    }
    n = XItemSelectionModel_selectedIndexes(sm, rows, cols, n);
    /* 按行去重 + 升序（Qt：persIndexes 经 std::sort；同表多列只保留
     * 首列兄弟 ⇒ 每行一条 moveRow）。冒泡即可（选择行数量级很小）。 */
    {
        int unique = 0;
        int a;
        int b;
        for (a = 0; a < n; ++a) {
            bool dup = false;
            for (b = 0; b < unique; ++b)
                if (rows[b] == rows[a]) { dup = true; break; }
            if (!dup) rows[unique++] = rows[a];
        }
        n = unique;
        for (a = 1; a < n; ++a) {
            int key = rows[a];
            b = a - 1;
            while (b >= 0 && rows[b] > key) {
                rows[b + 1] = rows[b];
                --b;
            }
            rows[b + 1] = key;
        }
    }
    /* 逐行 moveRows（对标 Qt 循环：目标位 r 随每次移动推进，保证多行
     * 选择保持原有相对顺序并连续落位）。 */
    r = row;
    for (i = 0; i < n; ++i) {
        int src = rows[i];
        if (src < 0 || src >= model->m_rows) continue;
        if (r != src && r != src + 1) {
            if (!XAbstractItemModel_moveRows(model, src, 1, r))
                continue;
            dataMoved = true;
        } else {
            /* 目标就是自身/自身之后：不移动但视为"数据已到位"（Qt 同款，
             * 防止后续回落 dropMimeData 重复插入）。 */
            dataMoved = true;
        }
        r = src + 1;
    }
    XFree_System(rows);
    XFree_System(cols);
    if (!dataMoved) return false;
    XDropEvent_setDropAction(event, (int)XDropAction_MoveAction);
    XEvent_accept((XEvent*)event);
    XAbstractItemView_stopAutoScroll(self);
    self->m_state = (uint8_t)XAbstractItemViewDragState_NoState;
    self->m_hasDropRect = 0;
    XWidget_update((XWidget*)self);
    return true;
}

/** @brief 拖出结束后的清源（对标 QAbstractItemViewPrivate::clearOrRemove，
 *        qabstractitemview.cpp:4539-4566）：
 *        - 非 overwrite（本框架 m_dragDropOverwriteMode==false，Qt 缺省同值
 *          qabstractitemview.cpp:69）：对「整行覆盖」的选中范围逐段
 *          removeRows——Qt 判据是选中范围 left==0 且 right==columnCount-1
 *          （:4546-4548）；本框架 selectionModel 无范围对象，按**行聚合**
 *          等价判定：该行全部列都在选中集合内才算整行覆盖。连续满行合并成
 *          一段一次 removeRows（对齐 Qt 的 range 粒度），段**从大到小**处理，
 *          避免删行后行号前移错位。
 *        - overwrite（true）：不能删行就重置条目（Qt :4556-4565 逐索引
 *          itemData 清空回写；本框架等价原语为模型的 clearItemData，
 *          全角色清空）。
 *
 * @param view 目标视图（借用）。
 * @note 调用时机由 startDrag 把守（exec 返回 Move 且源未被本视图 drop
 *       处理——Qt 的 dropEventMoved 基类恒 false，置位只发生在
 *       QListWidget/QTableWidget/QTreeWidget 的子类 dropEvent
 *       （qlistview.cpp:941 / qtableview.cpp:3169 / qtreewidget.cpp:3349），
 *       本框架基类视图无置位通道 ⇒ 条件退化为 exec==Moved）。
 */
static void xaiv_clearOrRemove(XAbstractItemView* view)
{
    XItemSelectionModel* sm;
    int n;
    int i;
    int colCount;
    int rowCount;
    int* rows = NULL;
    int* cols = NULL;
    int* selCount = NULL;
    unsigned char* fullRow = NULL;
    if (!view || !view->m_model || !view->m_selectionModel) return;
    sm = view->m_selectionModel;
    colCount = XAbstractItemModel_columnCount(view->m_model);
    rowCount = XAbstractItemModel_rowCount(view->m_model);
    if (colCount <= 0 || rowCount <= 0) return;
    n = XItemSelectionModel_selectedIndexes(sm, NULL, NULL, 0);
    if (n <= 0) return;
    rows = (int*)XMalloc_System(sizeof(int) * (size_t)n);
    cols = (int*)XMalloc_System(sizeof(int) * (size_t)n);
    selCount = (int*)XMalloc_System(sizeof(int) * (size_t)rowCount);
    fullRow = (unsigned char*)XMalloc_System((size_t)rowCount);
    if (!rows || !cols || !selCount || !fullRow) goto out;
    n = XItemSelectionModel_selectedIndexes(sm, rows, cols, n);
    XMemset(selCount, 0, sizeof(int) * (size_t)rowCount);
    XMemset(fullRow, 0, (size_t)rowCount);
    for (i = 0; i < n; ++i) {
        int r = rows[i];
        int c = cols[i];
        if (r < 0 || r >= rowCount || c < 0 || c >= colCount) continue;
        ++selCount[r];
    }
    for (i = 0; i < rowCount; ++i)
        if (selCount[i] >= colCount) fullRow[i] = 1;
    if (!view->m_dragDropOverwriteMode) {
        /* 删除段（连续满行合并）：倒序扫描记段起点/终点，段闭区间
         * [segStart..segEnd] 一次 removeRows；从大到小删，删行后行号
         * 前移不影响尚未处理的更小行号。 */
        int segStart = -1;
        int segEnd = -1;
        for (i = rowCount - 1; i >= -1; --i) {
            bool isFull = (i >= 0) ? (fullRow[i] != 0) : false;
            if (isFull) {
                if (segEnd < 0) segEnd = i; /* 段终点只记一次。 */
                segStart = i;
            } else if (segEnd >= 0) {
                (void)XAbstractItemModel_removeRows(view->m_model,
                                                    segStart,
                                                    segEnd - segStart + 1);
                segStart = -1;
                segEnd = -1;
            }
        }
    } else {
        /* Qt :4556-4565：overwrite 档不能删行 ⇒ 逐选中索引清空条目。
         * 删除/清空前快照已取好（rows/cols 是删除前的选中集合），Qt 同。 */
        for (i = 0; i < n; ++i) {
            if (rows[i] < 0 || rows[i] >= rowCount ||
                cols[i] < 0 || cols[i] >= colCount)
                continue;
            (void)XAbstractItemModel_clearItemData(view->m_model,
                                                   rows[i], cols[i]);
        }
    }
out:
    if (rows) XFree_System(rows);
    if (cols) XFree_System(cols);
    if (selCount) XFree_System(selCount);
    if (fullRow) XFree_System(fullRow);
}

/** @brief 发起拖出（对标 QAbstractItemView::startDrag，
 *        qabstractitemview.cpp:3856-3888）：
 *        ① selectedDraggableIndexes（仅 ItemIsDragEnabled 的选中索引）；
 *        ② model->mimeData(indexes)；
 *        ③ QDrag::exec(supportedActions, defaultDropAction)——本端口经
 *           XPlatformDrag_exec；InternalMove 时 `supportedActions &= ~CopyAction`
 *           （:3880 同款）；exec 返回 Move 且源未被本视图 drop 处理时
 *           clearOrRemove（:3879-3882 同款，见 xaiv_clearOrRemove）；
 *        ④ 结束后清指示线（dropIndicatorRect 空、dropIndicatorPosition=OnItem）。
 * @note   本框架缺件导致未落地的两小项（见本段 §B6 差异登记）：
 *         ① `drag->setPixmap/renderToPixmap` 拖拽缩略图渲染——框架无对应
 *            QDrag 渲染通道（XPlatformDrag 契约只有 mimeType+data+actions）；
 *         ② `drag->setHotSpot(pressedPosition - rect.topLeft())`——随①同缺。
 *         既有替代：无拖拽缩略图（源条目原地可见），与 Qt 无 pixmap 时
 *         的表现一致（QDrag 缺省画空 pixmap）。
 * @note   Qt :3880-3881 `dragDropMode() != InternalMove || drag->target()
 *         == viewport()`：InternalMove 档只有 drop 目标是本视口才删源
 *         （拖丢到视图外不删，防数据丢失）。本框架 XPlatformDrag 契约无
 *         target 查询 ⇒ InternalMove 档**保守不删**（取该条件的保守分支
 *         语义）；DragDrop 档 exec==Moved 恒删（对齐 Qt 非 InternalMove
 *         分支）。差异已登记（§B6 差异登记⑦）。
 * @note   〔2026-11-25 G1b 提槽〕本函数由文件内 static `xaiv_startDrag`
 *         原样改名为**虚槽缺省实现**（函数体逐条等价）；调用点自
 *         mouseMoveEvent 的内联 static 调用改为经公开入口
 *         `XAbstractItemView_startDrag` 按虚槽
 *         `EXAbstractItemView_StartDrag` 分派（派生视图可覆写定制拖取数据，
 *         对标 Qt QListWidget/QTableWidget/QTreeWidget 的 startDrag 覆写）。 */
static void VXAbstractItemView_startDrag(XAbstractItemView* view,
                                         int supportedActions)
{
    XMimeData* data;
#if XPLATFORMINTEGRATION_ON
    XPlatformDrag* drag; /* 类型只在 XPLATFORMINTEGRATION_ON 下存在
                          * （XPlatformDrag.h:26-29）。 */
#endif
    uint32_t actions;
    if (!view || !view->m_model || !view->m_selectionModel) return;
    /* ① 无选中可拖条目则不发起拖出（selectedDraggableIndexes 同义）。 */
    if (!xaiv_hasDraggableSelection(view)) return;
    /* InternalMove 去掉 CopyAction（qabstractitemview.cpp:3879-3880）。 */
    if (view->m_dragDropMode ==
        (uint8_t)XAbstractItemViewDragDropMode_InternalMove)
        supportedActions &= ~(int)XDropAction_CopyAction;
    actions = (uint32_t)supportedActions;
    if (actions == 0) return;
#if XMIMEDATA_ON
    /* ② §B2 契约：模型侧 mimeData 按选中索引编码。取 selectionModel 全部
     * 选中索引作为拖出源（flags 不含 ItemIsDragEnabled 的以 (-1,-1) 剔除，
     * 与 Qt selectedDraggableIndexes 同口径）。 */
    {
        int n, i;
        int* rows;
        int* cols;
        XItemSelectionModel* sm = view->m_selectionModel;
        n = XItemSelectionModel_selectedIndexes(sm, NULL, NULL, 0);
        if (n <= 0) return;
        rows = (int*)XMalloc_System(sizeof(int) * (size_t)n);
        cols = (int*)XMalloc_System(sizeof(int) * (size_t)n);
        if (!rows || !cols) {
            if (rows) XFree_System(rows);
            if (cols) XFree_System(cols);
            return;
        }
        n = XItemSelectionModel_selectedIndexes(sm, rows, cols, n);
        for (i = 0; i < n; ++i) {
            if (!((XAbstractItemModel_flags_base(view->m_model, rows[i], cols[i]) &
                   XItemFlag_ItemIsDragEnabled))) {
                rows[i] = -1; cols[i] = -1;
            }
        }
        data = XAbstractItemModel_mimeData(view->m_model,
                                           (const int*)rows,
                                           (const int*)cols, n);
        XFree_System(rows);
        XFree_System(cols);
        if (!data) return;
    }
    /* ③ 出站拖放引擎（XPlatformDrag 自带 create/exec/delete，不依赖应用层
     * 平台集成指针；嵌入式后端安全返回 Unsupported ≤ m_platformIntegration
     * 缺失时 XPlatformDrag_create 返回 NULL，本段整体空转）。
     * 随 XPLATFORMINTEGRATION_ON 裁剪：该开关关闭时 XPlatformDrag 类型与
     * 三个入口都不存在。 */
#if XPLATFORMINTEGRATION_ON
    drag = XPlatformDrag_create();
    if (drag) {
        XPlatformDragResult result =
            XPlatformDrag_exec(drag, XWidget_nativeWindow((XWidget*)view),
                               data, actions);
        XPlatformDrag_delete(drag);
        /* qabstractitemview.cpp:3879-3882：exec 返回 MoveAction 且
         * !dropEventMoved ⇒ clearOrRemove。dropEventMoved 基类恒 false
         * （置位只在 QListWidget:941/QTableWidget:3169/QTreeWidget:3349
         * 的子类 dropEvent；本框架基类视图无置位通道）⇒ 条件退化为
         * exec==Moved。Qt :3880-3881 的 InternalMove target==viewport
         * 豁免：target 不可观测 ⇒ InternalMove 档保守不删（防拖丢删源
         * 的数据丢失），见本函数 @note 与 §B6 差异登记⑦。 */
        if (result == XPlatformDragResult_Moved &&
            view->m_dragDropMode !=
                (uint8_t)XAbstractItemViewDragDropMode_InternalMove) {
            xaiv_clearOrRemove(view);
        }
    }
#else
    (void)actions; /* 无出站引擎档：actions 无消费者（避免 -Wunused）。 */
#endif /* XPLATFORMINTEGRATION_ON */
    XClassDelete((XClass*)data);
    /* ④ 复位指示线（qabstractitemview.cpp:3889-3891）。 */
    view->m_hasDropRect = 0;
    view->m_dropIndicatorPosition =
        (uint8_t)XAbstractItemViewDropIndicatorPosition_OnItem;
    XWidget_update((XWidget*)view);
#else
    (void)view;
    (void)actions;
#endif /* XMIMEDATA_ON */
}

/** @brief 起始拖出公开入口：按虚槽 `EXAbstractItemView_StartDrag` 分派
 *         （对标 qabstractitemview.h:269 的 startDrag protected virtual；
 *         派生可覆写）。
 *  @details 〔2026-11-25 G1b 提槽〕此前拖出逻辑内联在 mouseMoveEvent 里
 *           经文件内 static `xaiv_startDrag` 执行 ⇒ 派生视图无法定制拖取
 *           数据/动作（Qt 里 QListWidget/QTableWidget/QTreeWidget 都覆写
 *           startDrag 按自身条目生成 QMimeData）。
 *           mouseMoveEvent 的拖出分支改为调本入口；未绑虚表或槽未注册时
 *           回落基类缺省 `VXAbstractItemView_startDrag`（原实现）。 */
void XAbstractItemView_startDrag(XAbstractItemView* self,
                                 int supportedActions)
{
    if (!self) return;
    if (!XClassGetVtable((XClass*)self) ||
        !XClassGetVirtualFunc(self, EXAbstractItemView_StartDrag, bool)) {
        VXAbstractItemView_startDrag(self, supportedActions);
        return;
    }
    XClassGetVirtualFunc(self, EXAbstractItemView_StartDrag,
                         void (*)(XAbstractItemView*, int))(self,
                                                            supportedActions);
}

#endif /* XWINDOWEVENT_ON */



/* ==================== 键盘事件（Enter 激活 + 键盘搜索接入） ==================== */

/* ==================== Tab 项导航（moveCursor 的 MoveNext/MovePrevious） ==================== */

/** @brief 光标导航动作取公开枚举 XAbstractItemViewCursorAction
 *        （XAbstractItemView.h；数值逐一同 Qt CursorAction，
 *        qabstractitemview.h:248-250）。基类 keyPressEvent 只以
 *        MoveNext/MovePrevious 两值调用虚槽（方向键走既有 delta 位移，
 *        不经本枚举）。 */

/**
 * @brief moveCursor 虚槽**基类缺省实现**：Tab/Backtab 落点计算的表格口径。
 * @details Qt 6.8 的 moveCursor 是**纯虚**（qabstractitemview.h:251-252），
 *          各具体视图自定语义：QTableView 取「行主序逐格 + 表末/表首回绕」
 *          （qtableview.cpp:1862-1902 MovePrevious / 1903-1943 MoveNext），
 *          QListView 末项**不回绕**（MoveNext 返回当前索引，
 *          qlistview.cpp:1171-1175）、QTreeView 末项 below() 返回当前项
 *          自身（qtreeview_p.h:225-226）——两者由 XListView/XTreeView
 *          各自覆写本虚槽（B24 2026-11-20 开放）。本基类是**平面网格**
 *          （行×列，模型即 m_rows×m_cols），与 QTableView 的表格语义同构，
 *          故缺省取 **QTableView 口径**：
 *          - MoveNext：行主序下一格；行末回到行首，表末**回绕到首格**；
 *          - MovePrevious：行主序上一格；行首回到行尾，表首**回绕到末格**；
 *          - 无当前索引（或越界）时取首格（qtableview.cpp:1768-1777）；
 *          - 其它动作（MoveLeft/Right/Home/End/PageUp/PageDown）非本
 *            缺省的接入面（框架方向键走 delta 位移），防御性按 MoveNext/
 *            MovePrevious 同款行主序处理。
 *          真值取证：Qt 6.8.0 offscreen 探针（3×2 QTableView，Tab 开启）——
 *          (0,0)→Tab⇒(0,1)→(1,0)→(1,1)→(2,0)→(2,1)→**回绕**(0,0)；
 *          (0,0)+Backtab⇒**回绕**(2,1)。
 * @param view  视图（借用）。
 * @param action 导航动作（XAbstractItemViewCursorAction_MoveNext=前进 /
 *              MovePrevious=后退；取值同 Qt CursorAction）。
 * @param outRow 落点行输出（不可为 NULL）。
 * @param outCol 落点列输出（不可为 NULL）。
 * @return 模型为空或落点不可算时返回 false（调用方按「未消费」处理）。
 */
static bool VXAbstractItemView_moveCursor(const XAbstractItemView* view,
                                         int action, int* outRow, int* outCol)
{
    XAbstractItemModel* model;
    int rows;
    int cols;
    int r;
    int c;
    if (!view || !outRow || !outCol) return false;
    model = view->m_model;
    /* 〔view-root〕Tab 项导航在根下有效维度内回绕（Qt moveCursor 落点
     * model->index(r,c,d->root)，qtableview.cpp:1862-1943）。 */
    rows = model ? XAbstractItemView_rootRowCount(view) : 0;
    cols = model ? XAbstractItemView_rootColumnCount(view) : 0;
    if (rows <= 0 || cols <= 0) return false;
    r = view->m_currentRow;
    c = view->m_currentColumn;
    if (r < 0 || c < 0 || r >= rows || c >= cols) {
        /* 无当前索引：取首格（qtableview.cpp:1768-1777）。 */
        *outRow = 0;
        *outCol = 0;
        return true;
    }
    if (action == XAbstractItemViewCursorAction_MovePrevious) {
        c--;
        if (c < 0) {
            c = cols - 1;
            r--;
            if (r < 0) r = rows - 1; /* 表首回绕末行（qtableview.cpp:1892-1897）。 */
        }
    } else {
        /* MoveNext 缺省分支（其余动作防御性同前进口径）。 */
        c++;
        if (c >= cols) {
            c = 0;
            r++;
            if (r >= rows) r = 0; /* 表末回绕首行（qtableview.cpp:1933-1938）。 */
        }
    }
    *outRow = r;
    *outCol = c;
    return true;
}

/** @brief 光标导航虚函数对外唯一入口：直接按虚表槽分派（用户 2026-11-14
 *         定案同款；keyPressEvent 的 Tab 分支经本入口调用 ⇒ 派生视图
 *         （XListView/XTreeView）的覆写自动生效——虚表分派而非直调）。 */
bool XAbstractItemView_moveCursor_base(const XAbstractItemView* self,
                                       int action, int* outRow, int* outCol)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return false;
    return XClassGetVirtualFunc(self, EXAbstractItemView_MoveCursor,
                                bool (*)(const XAbstractItemView*, int,
                                         int*, int*))(self, action, outRow,
                                                      outCol);
}

/**
 * @brief 焦点遍历：Tab/Backtab 项导航优先（对标 Qt
 *         QAbstractItemView::focusNextPrevChild，qabstractitemview.cpp:1659-1669）。
 * @details Qt 语义：`if (d->tabKeyNavigation && isVisible() && isEnabled() &&
 *          d->viewport->isEnabled()) { QKeyEvent event(QEvent::KeyPress,
 *          next ? Qt::Key_Tab : Qt::Key_Backtab, Qt::NoModifier);
 *          keyPressEvent(&event); if (event.isAccepted()) return true; }`
 *          ——合成**无修饰键**的 Tab/Backtab 事件喂自己的 keyPressEvent，
 *          事件被接受即消费焦点移动（焦点留在视图内），否则回落默认
 *          焦点链（QAbstractScrollArea::focusNextPrevChild）。
 * @note  基类槽经 XClass_Parent(XAbstractScrollArea, EXWidget_FocusNextPrevChild)
 *        直取，不经对象虚表（否则回到本函数自身递归）——同
 *        VXScrollArea_focusNextPrevChild 的范式（XScrollArea.c:344-356）。
 */
static bool VXAbstractItemView_focusNextPrevChild(XWidget* self, bool next)
{
    XAbstractItemView* view = (XAbstractItemView*)self;
    XWidget* viewport;
    if (!view) return false;
    viewport = XAbstractScrollArea_viewport(&view->m_base);
    if (view->m_tabKeyNavigation &&
        XWidget_isVisible(self) && XWidget_isEnabled(self) &&
        viewport && XWidget_isEnabled(viewport)) {
        XKeyEvent keyEvent;
        XKeyEvent_init(&keyEvent, XEVENT_TYPE_KEY_PRESS,
                       next ? (int)XKey_Tab : (int)XKey_Backtab,
                       XKeyboardModifier_NoModifier);
        /* 本框架事件**缺省已接受**（XEvent.c:78，对标 Qt qcoreevent.h:344），
         * 而 Qt 的 QAbstractItemView::keyPressEvent 尾部对未处理的键显式
         * ignore（qabstractitemview.cpp:2571-2574 `else { event->ignore(); }`）
         * ⇒ 合成事件必须**先置为未接受**，否则「视图未消费该键」会被误判
         * 成「已消费」⇒ 焦点被视图吞掉、默认焦点链永不执行（与 Qt 相反：
         * 视图消费不了 ⇒ 回落 QAbstractScrollArea::focusNextPrevChild）。 */
        XEvent_ignore((XEvent*)&keyEvent);
        /* 虚分派到最派生实现（对标 Qt 的虚函数 keyPressEvent 调用）。 */
        XWidget_keyPressEvent_base(self, (XEvent*)&keyEvent);
        if (XEvent_isAccepted((XEvent*)&keyEvent)) return true;
    }
    return XClass_Parent(XAbstractScrollArea, EXWidget_FocusNextPrevChild,
                         bool (*)(XWidget*, bool))(self, next);
}

/** @brief 键盘：Enter/Return 激活当前项（发射 activated 后 ignore，键
 *         沿父链上抛）；Ctrl+A 全选（QKeySequence::SelectAll 标准键
 *         分支，qabstractitemview.cpp:2555-2561）；可打印字符转入键盘
 *         搜索前缀匹配；未消费的键一律 ignore（对标
 *         QAbstractItemView::keyPressEvent 的 Qt 6.8 非 macOS 分支与
 *         函数尾 ignore 收口，qabstractitemview.cpp
 *         :2544-2554/:2573-2574）。 */
static void VXAbstractItemView_keyPressEvent(XWidget* self, XEvent* event)
{
    XAbstractItemView* view = (XAbstractItemView*)self;
    XKeyEvent* ke;
    int key;
    XKeyboardModifiers modifiers;
    if (!view || !event ||
        XEvent_type(event) != XEVENT_TYPE_KEY_PRESS) return;
    ke = (XKeyEvent*)event;
    key = XKeyEvent_key(ke);
    modifiers = XKeyEvent_modifiers(ke);
    if (key == XKey_Return || key == XKey_Enter) {
        /* Qt 6.8 非 macOS 口径（qabstractitemview.cpp:2544-2554）：Return/
         * Enter **不开编辑器**——Qt 原文注释「### we can't open the editor
         * on enter, because some widgets will forward the enter event back
         * to the viewport, starting an endless loop」；EditKeyPressed 触发
         * 位的键盘入口只有 F2（:2540-2542），macOS 分支才在 Return 上
         * edit（:2531-2538）。本机 Qt 6.8.0 offscreen 探针实证：可编辑条目
         * + EditKeyPressed 触发位下按 Enter 只发 activated、state 仍
         * NoState（编辑器未开）、事件未接受；按 F2 才进 EditingState
         * （B22 已按同一真值在 XTreeWidget 落码，XTreeWidget.c:3345）。
         * `state() != EditingState || hasFocus()` 的 X 侧等价判定 =
         * 「无打开编辑器 || 视图持焦」（XAbstractItemView_isEditing，h:503
         * / XWidget_hasFocus，XWidget.h:1826）：编辑器已开且视图无焦
         * （键由编辑器转发回视口的防回环位）时什么都不做——事件保持
         * 缺省接受态（XEvent.c:78，Qt 的 QKeyEvent 缺省同 accepted），
         * 与 Qt 逐事件同形。条件成立：当前项有效则发 activated（:2550-
         * 2551），随后 **ignore**（:2552，不 accept）⇒ 键沿父链上抛
         * （XWidget_dispatchKeyEvent 父链传播，XWidget.c:3422-3437；
         * QDialog 默认按钮等由上层接管，Qt 同款）。编辑态提交链不受影响：
         * 委托编辑器过滤器在 Enter 上自行 commit+close 并 accept
         * （XItemDelegate.c:118-124），事件到不了本分支。 */
        if (!XAbstractItemView_isEditing(view) ||
            XWidget_hasFocus((XWidget*)view)) {
            if (view->m_currentRow >= 0 && view->m_currentColumn >= 0) {
                xaiv_emitIndex(view,
                               (size_t)XAbstractItemView_activated_signal,
                               view->m_currentRow, view->m_currentColumn);
            }
            XEvent_ignore(event);
        }
        return;
    }
    /* F2（EditKeyPressed 触发位，对标 Qt 键盘编辑键）：编辑当前项。 */
    if (key == (int)XKey_F2 && view->m_itemsEditable &&
        (view->m_editTriggers &
         XAbstractItemViewEditTrigger_EditKeyPressed) &&
        view->m_currentRow >= 0 && view->m_currentColumn >= 0) {
        if (XAbstractItemView_edit_base(
                view, view->m_currentRow, view->m_currentColumn,
                XAbstractItemViewEditTrigger_EditKeyPressed, event)) {
            XEvent_accept(event);
            return;
        }
    }
    /* 键盘导航（对标 QAbstractItemView）：方向键/翻页/Home/End 移动
       当前项；Shift 从锚点扩选；Ctrl 仅移动不改选择；无修饰按选择
       模式选中（此前键盘导航完全缺失）。Tab/Backtab 的项导航落同一
       选择应用路径（对标 Qt：Tab 与方向键共用 selectionCommand 分派，
       qabstractitemview.cpp:2453-2474）。 */
    {
        XAbstractItemModel* model = view->m_model;
        /* 〔view-root〕方向键/翻页位移界按根下有效维度。 */
        int rows = model ? XAbstractItemView_rootRowCount(view) : 0;
        int cols = model ? XAbstractItemView_rootColumnCount(view) : 0;
        int deltaRow = 0;
        int deltaCol = 0;
        int tabRow = -1;   /**< Tab/Backtab 落点行（-1=未走 Tab 路径）。 */
        int tabCol = -1;   /**< Tab/Backtab 落点列（-1=未走 Tab 路径）。 */
        int pageRows;
        bool ctrl = (modifiers & XKeyboardModifier_ControlModifier) != 0;
        bool shift = (modifiers & XKeyboardModifier_ShiftModifier) != 0;
        switch (key) {
        case XKey_Left:  deltaCol = -1; break;
        case XKey_Right: deltaCol = 1; break;
        case XKey_Up:    deltaRow = -1; break;
        case XKey_Down:  deltaRow = 1; break;
        case XKey_PageUp:
            pageRows = XWidget_height(self) / 24;
            deltaRow = -(pageRows > 1 ? pageRows : 1);
            break;
        case XKey_PageDown:
            pageRows = XWidget_height(self) / 24;
            deltaRow = (pageRows > 1 ? pageRows : 1);
            break;
        case XKey_Home:
            deltaCol = ctrl ? -cols : -1;
            if (ctrl) deltaRow = -rows;
            break;
        case XKey_End:
            deltaCol = ctrl ? cols : 1;
            if (ctrl) deltaRow = rows;
            break;
        case XKey_Tab:
        case XKey_Backtab:
            /* Tab/Backtab 项导航（对标 Qt qabstractitemview.cpp:2439-2446：
             * `case Qt::Key_Tab: if (d->tabKeyNavigation) newCurrent =
             * moveCursor(MoveNext, event->modifiers()); break;` 与
             * `case Qt::Key_Backtab: … moveCursor(MovePrevious, …)`）。
             * 缺省 tabKeyNavigation=false（qabstractitemview.cpp:64）⇒
             * 视图**不因该键改当前项**，且事件接受态与改前一致（该键
             * 不落方向键分支、不落可打印键分支 ⇒ 事件状态原样返回）⇒
             * XWidget::event 的 Tab 焦点链判定与改前逐事件相同。
             * Shift+Tab 按 Backtab 口径后退：平台把 Shift+Tab 递成
             * Key_Backtab（Qt 口径，qwidget.cpp:8996-8999），本框架
             * 部分后端递成 Key_Tab+Shift ⇒ 按同一口径归一（与本框架
             * 焦点链的 Shift+Tab 判定一致，XWidget.c:6226-6227）。 */
            if (view->m_tabKeyNavigation) {
                bool forward = (key == (int)XKey_Tab) && !shift;
                /* **虚表分派**（B24 2026-11-20）：moveCursor 是 Qt 的纯虚
                 * 函数（qabstractitemview.h:251-252）——经
                 * XAbstractItemView_moveCursor_base 走对象虚表，派生视图
                 * （XListView=QListView 口径末/首项停住、XTreeView=
                 * QTreeView 口径 below/above 停住）的覆写自动生效；基类
                 * 缺省=QTableView 口径（回绕）。 */
                if (XAbstractItemView_moveCursor_base(
                        view,
                        forward ? (int)XAbstractItemViewCursorAction_MoveNext
                                : (int)XAbstractItemViewCursorAction_MovePrevious,
                        &tabRow, &tabCol)) {
                    deltaRow = 0;
                    deltaCol = 0;
                } else {
                    tabRow = -1;
                    tabCol = -1;
                }
            }
            break;
        default:
            break;
        }
        /* Qt 消费闸（qabstractitemview.cpp:2449-2450）：Tab/Backtab 落点
         * `newCurrent != oldCurrent && newCurrent.isValid()` 才更新当前项
         * 并 accept。moveCursor 返回**当前项自身**（XListView 末/首项与
         * XTreeView 末/首项的停住口径——qlistview.cpp:1174-1175 返回
         * current、qtreeview_p.h:225-226 below/above 越界返回 i=自身）时
         * 闸不成立 ⇒ 不改当前项、不 accept（Qt 6.8.0 offscreen 探针：
         * QListView 末行+Tab current 停 3、accepted=false；合成 Tab 事件
         * text 为空 ⇒ default 分支 ignore，qevent.cpp:1349-1357 无 text
         * 参 + qabstractitemview.cpp:2556-2576）⇒ 本框架落到函数尾
         * ignore ⇒ 事件沿父链上抛进 XWidget 焦点链（焦点移出视图、当前
         * 项不变，与 Qt focusNextPrevChild 返回 false 同口径）。
         * 方向键路径不受本闸（delta 路径的边界钳位+accept 是既有口径，
         * 非本批范围）。 */
        if (tabRow >= 0 && tabRow == view->m_currentRow &&
            tabCol == view->m_currentColumn) {
            tabRow = -1;
            tabCol = -1;
        }
        if (deltaRow != 0 || deltaCol != 0 || tabRow >= 0) {
            int r;
            int c;
            if (tabRow >= 0) {
                /* Tab/Backtab 落点由 moveCursor 虚槽给出（基类缺省=表格
                 * 回绕口径；XListView/XTreeView 覆写为停住口径——同值落点
                 * 已在上游消费闸剔除）。 */
                r = tabRow;
                c = tabCol;
            } else {
                r = view->m_currentRow >= 0 ? view->m_currentRow : 0;
                c = view->m_currentColumn >= 0 ? view->m_currentColumn : 0;
                if (rows > 0 && r >= rows) r = rows - 1;
                if (cols > 0 && c >= cols) c = cols - 1;
                r += deltaRow;
                c += deltaCol;
                if (r < 0) r = 0;
                if (c < 0) c = 0;
                if (rows > 0 && r >= rows) r = rows - 1;
                if (cols > 0 && c >= cols) c = cols - 1;
            }
            if (rows <= 0 || cols <= 0) { XEvent_ignore(event); return; }
            if (view->m_selectionMode ==
                XAbstractItemViewSelectionMode_MultiSelection) {
                /* MultiSelection 键盘导航与 Qt **行为等价**（B24 multi-nav
                 * 订正旧注释「偏离 Qt 的整键忽略语义」——那是只读到
                 * multiSelectionCommand 回落 NoUpdate 的半截结论）：
                 * multiSelectionCommand 对非 Space/Select 的 KeyPress 确实
                 * 回落 NoUpdate（qabstractitemview.cpp:4183-4228，NoUpdate
                 * 回落在 :4224），但
                 * keyPressEvent 的放行门是 `command != NoUpdate ||
                 * styleHint(SH_ItemView_MovementWithoutUpdatingSelection)`
                 * （:2453-2455），而 QCommonStyle 对该提示缺省返 **true**
                 * （qcommonstyle.cpp:5317-5318，全 styles 目录无任何覆写）
                 * ⇒ Qt 同样**移动当前项**：setCurrentIndex(newCurrent,
                 * NoUpdate) + setSelection(rect, NoUpdate) +
                 * event->accept()（:2457-2472，accept 在 :2472）——选择
                 * 集合不动、事件被消费。本机 Qt 6.8.0 offscreen 探针（2026-11-20，
                 * QListView/QTableView MultiSelection +
                 * tabKeyNavigation(false)，QTest 真键）：Down ⇒ cur
                 * (2,0)→(3,0)、选区不变、accepted=1（probe2 A2）。
                 * **分支前置的理由**：multiSelectionCommand 不区分修饰键
                 * （Shift/Ctrl 都不进它的分支）⇒ Qt 在 MultiSelection 下
                 * Shift+方向键 = 只移当前项**不扩选**（探针 MS-shift-down：
                 * cur (2,0)→(3,0)、选区 [(1,1)] 不变）、Ctrl+方向键同无
                 * 修饰（探针 P1：cur (1,0)→(2,0)、选区不变、accepted=1）
                 * ⇒ 前提到 ctrl/shift 分派之前，三种修饰组合统一走
                 * 「setCurrentIndex_2(NoUpdate) 移动当前项（视图级当前项
                 * 与选择模型同步、不触碰选择集合）」，替代旧实现
                 * Shift+方向键误入共享扩选分支（xaiv_selectRect）的偏差。
                 * 边界整键忽略：moveCursor 到界回落当前项自身 ⇒ Qt
                 * `newCurrent != oldCurrent` 门失败（:2450），落
                 * ignored-keys 段 event->ignore()（:2477-2508，ignore
                 * 在 :2507）——探针底行
                 * Down accepted=0（probe2 A11/A12）、列左边界 Left
                 * accepted=0（probe3 P4），current/选区均不动。X 同口径：
                 * 夹取后落点==当前项 ⇒ ignore 上抛（不吞事件；Tab 路径的
                 * 同值落点闸见上方 :4066-4070，本闸只管 delta 路径）。 */
                if (r == view->m_currentRow && c == view->m_currentColumn) {
                    XEvent_ignore(event);
                    return;
                }
                xaiv_setCurrentPreservingSelection(view, r, c);
            } else if (ctrl && !shift) {
                xaiv_setCurrentPreservingSelection(view, r, c);
            } else if (shift &&
                       view->m_selectionMode !=
                           XAbstractItemViewSelectionMode_NoSelection) {
                int ar = view->m_selectionAnchorRow;
                int ac = view->m_selectionAnchorCol;
                if (ar < 0 || ac < 0) {
                    ar = view->m_currentRow >= 0 ? view->m_currentRow : 0;
                    ac = view->m_currentColumn >= 0
                             ? view->m_currentColumn
                             : 0;
                }
                xaiv_selectRect(view, ar, ac, r, c);
                view->m_currentRow = r;
                view->m_currentColumn = c;
                if (view->m_selectionModel)
                    XItemSelectionModel_setCurrentIndex(
                        view->m_selectionModel, r, c,
                        XItemSelectionModelSelectionFlag_NoUpdate);
                XWidget_update((XWidget*)view);
            } else if (view->m_selectionMode !=
                       XAbstractItemViewSelectionMode_NoSelection) {
                XAbstractItemView_setCurrentIndex(view, r, c);
                view->m_selectionAnchorRow = r;
                view->m_selectionAnchorCol = c;
                /* ClearAndSelect 分支重绘补齐：setCurrentIndex 只写当前
                 * 项/选择模型不触发 update（Ctrl 分支经
                 * xaiv_setCurrentPreservingSelection、Shift 分支在上方
                 * 各自补绘，唯本分支漏画）——活体实证（:140 私有重链，
                 * gdb 断点证 Down 两次达 XListWidget keyPress 并 accept
                 * 而 XAbstractItemView.c:316-341 全程无 XWidget_update）：
                 * 高亮钉死原行，第六轮"Down 纹丝不动"的本车道根因。
                 * 对标 Qt setCurrentIndex→d->viewport update 的重绘语义。
                 * update 幂等（脏区合并），Shift 分支的双调用无害。 */
                XWidget_update((XWidget*)view);
            } else {
                xaiv_setCurrentPreservingSelection(view, r, c);
            }
            XEvent_accept(event);
            return;
        }
    }
    /* Ctrl+A 全选（对标 QKeySequence::SelectAll 标准键分支，
     * qabstractitemview.cpp:2555-2561 default 分支：`if (event ==
     * QKeySequence::SelectAll && selectionMode() != NoSelection)
     * { selectAll(); break; }`）。
     * 匹配口径（QKeyEvent::matches，qevent.cpp）：searchkey =
     * (modifiers|key) & ~(KeypadModifier|GroupSwitchModifier)，与
     * keyBindings(SelectAll) 逐项**精确**比较——绑定事实源
     * qplatformtheme.cpp:248 `{QKeySequence::SelectAll, 1,
     * Qt::CTRL | Qt::Key_A, KB_All}`，KB_All=0xffff ⇒ **全平台唯一
     * 绑定 Ctrl+A**（文档表 qkeysequence.cpp:251 Windows/X11/macOS
     * 四列均为 Ctrl+A，无 mac Cmd+A 平台差异；键码同值：XKey_A=0x41
     * （XEvent.h:200）= Qt::Key_A 0x41）。
     * 精确比较的推论：附加 Shift/Alt/Meta 任一修饰即**不匹配**
     * （探针 EXT ctrl+shift+a accepted=0 选区不变）；KeypadModifier
     * 被剥 ⇒ 不影响匹配（探针 EXT ctrl+a+keypad accepted=1 全选）。
     * 本框架修饰位无 GroupSwitchModifier（XEvent.h:135-140），只需剥
     * KeypadModifier；平台键码已归一大写（posix 后端「大写归一
     * （问题 #32）」XPlatformNativeWindow_posix.c:4441，Ctrl+a 递
     * XKey_A，Android 同款），与 Qt::Key_A 同口径。
     * NoSelection 门显式保留（Qt :2556）；命中即调既有
     * XAbstractItemView_selectAll（其本体已按 Qt :1199-1217 按模式
     * 分支：Multi/Extended 全选、Single **空操作**、Contiguous 全选）
     * 并消费返回——Qt 的 break 不触碰接受态（QKeyEvent 缺省
     * accepted），本框架事件缺省已接受（XEvent.c:78）⇒ 显式 accept
     * 表意消费不上抛；未命中（其它 Ctrl+字母）继续落函数尾 ignore
     * （Qt :2573-2574）。**已知语义债（后续域）**：Qt 的 selectAll 是
     * 虚槽（qabstractitemview.h:208 `virtual void selectAll();`，
     * public Q_SLOTS 区），QTreeView 有 override（qtreeview.h:112，
     * qtreeview.cpp:2694-2703 = 可见项首尾 ClearAndSelect|Rows）⇒
     * Ctrl+A 在 QTreeView 上是可见项+Rows 语义；本框架 selectAll 未
     * 开放虚槽，XTreeView keyPressEvent default 分支无条件回落基类
     * （XTreeView.c:2292-2303，对标 qtreeview.cpp:2096）⇒ 树视图
     * Ctrl+A 现为基类全网格 item 语义（B24 本分支首次激活该路径，
     * B24 之前走尾部 ignore 上抛无害）——修法与同批 moveCursor 虚槽
     * 开放同范式（EXAbstractItemView_SelectAll 槽 + XTreeView
     * override）；XListWidget/XTableWidget 无此偏差（Qt 对应类无
     * selectAll override，C 侧回落链终点=基类同语义）。
     * （Qt :2573-2574）。探针真值（Qt 6.8.0 offscreen，QTableView
     * 3×2 预选 (1,0)）：SINGLE ctrl+a accepted=1 count=1（选区保持，
     * selectAll 空操作）；EXT/MULTI/CONTIG ctrl+a accepted=1 count=6
     * （全选）；NOSEL ctrl+a accepted=0 count=1（门拦住，上抛）；
     * ctrl+shift+a accepted=0；ctrl+a+keypad accepted=1 count=6；
     * ctrl+b accepted=0。 */
    if (key == (int)XKey_A &&
        (modifiers & ~XKeyboardModifier_KeypadModifier) ==
            XKeyboardModifier_ControlModifier &&
        view->m_selectionMode !=
            XAbstractItemViewSelectionMode_NoSelection) {
        XAbstractItemView_selectAll(view);
        XEvent_accept(event);
        return;
    }
    /* 可打印 ASCII（0x20..0x7e）且无 Ctrl/Alt/Meta 修饰 → 键盘搜索。
     * 带修饰键的组合（快捷键）不参与搜索，交回父类/忽略。 */
    if (key >= XKey_Space && key <= XKey_AsciiTilde &&
        (modifiers & (XKeyboardModifier_ControlModifier |
                      XKeyboardModifier_AltModifier |
                      XKeyboardModifier_MetaModifier)) == 0) {
        char text[2];
        /* AnyKeyPressed 触发位（对标 Qt 键入即编辑；Qt 的
         * QTableView/QTreeView 缺省触发位即含 AnyKeyPressed）：打开
         * 当前项编辑器并转发本次按键给编辑器（键入字符进入编辑器）；
         * 开启失败（不可编辑/无当前项）时回落键盘搜索——同 Qt 在编辑
         * 未开启时不吞键入搜索。 */
        if (view->m_itemsEditable &&
            (view->m_editTriggers &
             XAbstractItemViewEditTrigger_AnyKeyPressed) &&
            view->m_currentRow >= 0 && view->m_currentColumn >= 0 &&
            XAbstractItemView_edit_base(
                view, view->m_currentRow, view->m_currentColumn,
                XAbstractItemViewEditTrigger_AnyKeyPressed, event)) {
            XCoreApplication_sendEvent((XObject*)view->m_editor, event);
            XEvent_accept(event);
            return;
        }
        /* Space 切换当前项选中（B24 multi-nav；对标 Qt keyPressEvent 的
         * Space/Select 分支（qabstractitemview.cpp:2509-2530），被引
         * 代码块 :2511-2518：
         * `if (!edit(currentIndex(), AnyKeyPressed, event)) {
         *   if (d->selectionModel) d->selectionModel->select(
         *       currentIndex(), selectionCommand(currentIndex(), event));
         *   if (event->key() == Qt::Key_Space) { keyboardSearch(...);
         *        event->accept(); } }`——编辑**优先**（上方 AnyKeyPressed
         * 门与 Qt 同序同门禁），编辑未开才施加选择命令再键盘搜索。
         * MultiSelection 下 selectionCommand(KeyPress Space) =
         * multiSelectionCommand 的 Toggle 分支（qabstractitemview.cpp
         * :4190-4193 返回 Toggle|selectionBehaviorFlags）⇒ 逐格翻转。
         * 探针真值（本机 Qt 6.8.0 offscreen，2026-11-20）：QListView
         * MultiSelection（缺省触发位 D|E 不含 AnyKeyPressed）Space ⇒
         * 当前项选中态翻转、**current 不动**、accepted=1（probe2 A5/A6
         * 两连按 on→off）；AnyKeyPressed 触发位+可编辑条目（QTableView
         * 缺省，qtableview.cpp:579）Space ⇒ 开编辑器（state=3）、选择
         * 不动（probe2 B1）＝上方编辑门先行；无当前项 ⇒ select(invalid,
         * Toggle) 无事发生、事件照收（probe3 P6-P8）。Qt 还有 Key_Select
         * 走同一分支，但 X 键表无 Key_Select（Qt 0x01000007 槽位在
         * XEvent.h:269 是 XKey_Delete）⇒ 平台层不可达，不落码。
         * 非 MultiSelection 模式的 Space 选择命令（Single=ClearAndSelect
         * :4171，KeyPress ctrl-release=Deselect :4163-4167；Extended=
         * Select :4312-4315，Select 在 :4315、Ctrl+Space=Toggle :4314；
         * Contiguous 同 Ext）不在本域，维持仅搜索现状；Ctrl+Space
         * （multiSelectionCommand 只
         * 看键码，Qt 会 Toggle）进不了本可打印分支（修饰键排除）——
         * 同域外登记。落码复用鼠标点选同款 xaiv_selectCell(Toggle)
         * （行为标志在选择模型内展开），并按鼠标路径同款补 XWidget_
         * update（选择模型不回推视图重绘）。 */
        if (key == (int)XKey_Space &&
            view->m_selectionMode ==
                XAbstractItemViewSelectionMode_MultiSelection &&
            view->m_currentRow >= 0 && view->m_currentColumn >= 0) {
            xaiv_selectCell(view, view->m_currentRow, view->m_currentColumn,
                            XItemSelectionModelSelectionFlag_Toggle);
            XWidget_update((XWidget*)view);
        }
        /* Qt keyPressEvent 无开关：可打印键一律进 keyboardSearch。 */
        text[0] = (char)key;
        text[1] = '\0';
        XAbstractItemView_keyboardSearch(view, text);
        XEvent_accept(event);
        return;
    }
    /* 函数尾收口（对标 qabstractitemview.cpp:2573-2574 default 分支的
     * `else { event->ignore(); }` 与 :2502-2507 ignored keys 的显式
     * ignore）：走到此处的键全部未被本视图消费——Escape/Shift/Control/
     * Delete/Backspace（Qt 同列 :2502-2506）、F2 开启失败（:2541-2542）、
     * 带 Ctrl/Alt/Meta 的不可打印组合（:2569/:2573-2574）。这些键码均
     * ≥0x01000000（XEvent.h:262-291），不落上方可打印分支。本框架事件
     * 缺省已接受（XEvent.c:78）⇒ 此前函数尾直接收函数，未处理键保持
     * 「已接受」被视图吞掉；ignore 后经 XWidget::event 的父链传播
     * （XWidget.c:6256-6260 + XWidget_dispatchKeyEvent :3422-3437）沿
     * 父链上抛——Tab 由此走 focusNextPrevChild 焦点链（XWidget.c
     * :6220-6237，Qt QWidget::event 同序），与 Qt 逐键同形。已带显式
     * accept/ignore 早退的分支（方向键导航、可打印搜索、Return 分支）
     * 到不了这里，不受本收口影响。 */
    XEvent_ignore(event);
}

/* ==================== 信号 ==================== */

void* XAbstractItemView_pressed_signal(XAbstractItemView* self,
                                       int row, int col)
{
    xaiv_emitIndex(self, (size_t)XAbstractItemView_pressed_signal, row, col);
    return (void*)(size_t)XAbstractItemView_pressed_signal;
}

void* XAbstractItemView_clicked_signal(XAbstractItemView* self,
                                       int row, int col)
{
    xaiv_emitIndex(self, (size_t)XAbstractItemView_clicked_signal, row, col);
    return (void*)(size_t)XAbstractItemView_clicked_signal;
}

void* XAbstractItemView_doubleClicked_signal(XAbstractItemView* self,
                                             int row, int col)
{
    xaiv_emitIndex(self, (size_t)XAbstractItemView_doubleClicked_signal,
                   row, col);
    return (void*)(size_t)XAbstractItemView_doubleClicked_signal;
}

void* XAbstractItemView_activated_signal(XAbstractItemView* self,
                                         int row, int col)
{
    xaiv_emitIndex(self, (size_t)XAbstractItemView_activated_signal,
                   row, col);
    return (void*)(size_t)XAbstractItemView_activated_signal;
}

void* XAbstractItemView_entered_signal(XAbstractItemView* self,
                                       int row, int col)
{
    xaiv_emitIndex(self, (size_t)XAbstractItemView_entered_signal, row, col);
    return (void*)(size_t)XAbstractItemView_entered_signal;
}

void* XAbstractItemView_viewportEntered_signal(XAbstractItemView* self)
{
    xaiv_emitVoid(self, (size_t)XAbstractItemView_viewportEntered_signal);
    return (void*)(size_t)XAbstractItemView_viewportEntered_signal;
}

void* XAbstractItemView_iconSizeChanged_signal(XAbstractItemView* self,
                                               int width, int height)
{
    XVarList* args;
    (void)width; (void)height;
    args = XVarList_Create(XVar(int, width), XVar(int, height));
    if (!args) return (void*)(size_t)XAbstractItemView_iconSizeChanged_signal;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
                           (size_t)XAbstractItemView_iconSizeChanged_signal,
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
    return (void*)(size_t)XAbstractItemView_iconSizeChanged_signal;
}

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#endif /* XGUI_ON */
