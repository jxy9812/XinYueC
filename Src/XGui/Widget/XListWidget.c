/**
 * @file       XListWidget.c
 * @brief      XListWidget 列表控件实现（内建 model 桥 + 条目便捷族 +
 *             行级部件挂载）。
 * @author     XinYueC 团队
 ******************************************************************************/
#if XGUI_ON

#include "XListWidget.h"
#include "XStringUtils.h"   /* XStrlen：GCC14 隐式声明即诊断（六文件惯用法清理连带） */

#include "XAlgorithm.h"
#include "XMemory.h"
#include "XWidget_Protected.h" /* XWidget_paintOffset：拖放指示线叠加绘制平移 */
#include "XVarList.h"
#include "XEventType.h"
#include "XEvent.h"
#include "XWindowEvent.h" /* [局部刷新 2026-11-22] XPaintEvent_rect（PAINT
                            区域与控件矩形求交；宿主只做转发前的脏区门禁）。 */

#if XWIDGET_ON && XTABLEWIDGET_ON

/* 〔B 宿主消费 2026-12-03〕XLW_DEFAULT_ROW_H 退役：宿主不再自算槽位几何，
 * 行高统一取基类 XListView 的 xlv_effectiveRowHeight（默认 24）。 */

static void VXListWidget_deinit(XListWidget* self);
/* 〔2026-11-25 G 批终审 H0a〕换选择模型的收口（定义见桥接节）。 */
static void VXListWidget_setSelectionModel(XAbstractItemView* view,
                                           XItemSelectionModel* selectionModel);
static void VXListWidget_mousePressEvent(XWidget* self, XEvent* event);
static void VXListWidget_mouseReleaseEvent(XWidget* self, XEvent* event);
static void VXListWidget_mouseDoubleClickEvent(XWidget* self,
                                               XEvent* event);
static void VXListWidget_mouseMoveEvent(XWidget* self, XEvent* event);
static void VXListWidget_leaveEvent(XWidget* self, XEvent* event);
static void VXListWidget_keyPressEvent(XWidget* self, XEvent* event);
static void VXListWidget_paintEvent(XWidget* self, XEvent* event);

/* 〔B 宿主消费 2026-12-03〕原 xlw_slotHeight/xlw_slotWidth 纵向槽位几何
 * 已退役：宿主 visualItemRect 改走 XListView_visualRect（段式布局引擎矩形
 * 表），与 Qt6.8 QListWidget 继承 QListView::visualRect 同口径；槽位高/宽
 * 现由 XListView.c 的 xlv_slotHeight/xlv_slotWidth（基类）统一计算。 */

/** @brief 确保行级部件表容量 >= need（倍增扩容，新增区域清零；
 *         失败保持原容量，后续挂载入口按需重试）。 */
static void xlw_ensureRowWidgets(XListWidget* self, int need)
{
    XWidget** grown;
    int cap;
    if (!self || need <= 0) return;
    if (need <= self->m_rowWidgetCapacity) return;
    cap = self->m_rowWidgetCapacity > 0 ? self->m_rowWidgetCapacity : 4;
    while (cap < need) cap *= 2;
    grown = (XWidget**)XRealloc_System(
        self->m_rowWidgets, sizeof(XWidget*) * (size_t)cap);
    if (!grown) return;
    XMemset(grown + self->m_rowWidgetCapacity, 0,
            sizeof(XWidget*) * (size_t)(cap - self->m_rowWidgetCapacity));
    self->m_rowWidgets = grown;
    self->m_rowWidgetCapacity = cap;
}

/** @brief 行级部件表自 row 起整体前移一位并清尾（行移除同步；
 *         部件为借用，只平移指针不删除部件本体）。 */
static void xlw_rowWidgetsRemoveAt(XListWidget* self, int row, int rows)
{
    int i;
    int last;
    if (!self->m_rowWidgets || row < 0 || row >= self->m_rowWidgetCapacity)
        return;
    last = rows - 1;
    for (i = row; i < last && i + 1 < self->m_rowWidgetCapacity; ++i)
        self->m_rowWidgets[i] = self->m_rowWidgets[i + 1];
    if (last < self->m_rowWidgetCapacity) self->m_rowWidgets[last] = NULL;
}

/** @brief 滚动使指定行可见（EnsureVisible 语义；几何取
 *         XListWidget_visualItemRect，滚动范围由滚动条自身收敛）。 */
static void xlw_scrollRowVisible(XListWidget* self, int row)
{
    XAbstractScrollArea* area =
        (XAbstractScrollArea*)&self->m_base.m_base.m_base;
    XScrollBar* vbar = XAbstractScrollArea_verticalScrollBar(area);
    XScrollBar* hbar = XAbstractScrollArea_horizontalScrollBar(area);
    XWidget* viewport = XAbstractScrollArea_viewport(area);
    XRect r;
    int visibleH;
    int visibleW;
    int value;
    int target;
    if (!vbar && !hbar) return;
    visibleH = viewport ? XWidget_height(viewport) : 0;
    visibleW = viewport ? XWidget_width(viewport) : 0;
    /* 〔B 宿主消费 2026-12-03〕visualItemRect 现为**视口坐标**（同 Qt），
     * 滚动目标按内容坐标算 ⇒ 加回横/纵滚动偏移（缺省 0 时逐位不变）。
     * 〔复核修复 2026-12-03〕横向不再只转坐标不消费：IconMode+LTR+wrap
     * 内容宽可超视口，scrollToItem 滚到横向屏外条目必须同步推 hbar
     * （对标基类 XAbstractItemView_scrollToHint 的横纵对称 EnsureVisible）。 */
    r = XListWidget_visualItemRect(self, row);
    r.y += vbar ? XScrollBar_value(vbar) : 0;
    r.x += hbar ? XScrollBar_value(hbar) : 0;
    if (vbar && visibleH > 0) {
        value = XScrollBar_value(vbar);
        target = value;
        if (r.y < value)
            target = r.y;
        else if (r.y + r.height > value + visibleH)
            target = r.y + r.height - visibleH;
        if (target != value) XScrollBar_setValue(vbar, target);
    }
    if (hbar && visibleW > 0) {
        value = XScrollBar_value(hbar);
        target = value;
        if (r.x < value)
            target = r.x;
        else if (r.x + r.width > value + visibleW)
            target = r.x + r.width - visibleW;
        if (target != value) XScrollBar_setValue(hbar, target);
    }
}

/** @brief 条目文本比较（NULL 视为空串，参与排序且最小；字典序）。 */
static int xlw_compareCells(const XString* a, const XString* b)
{
    if (a == b) return 0;
    if (!a) return -1;
    if (!b) return 1;
    return (int)XString_compare(a, b);
}

/** @brief 行移除后的选择模型联动（选择变化路径；用于收敛
 *         itemSelectionChanged 发射点）：取消被移除行的选中，
 *         其后选中行整体前移一位。
 * @param self 目标控件。
 * @param row 被移除行号。
 * @param rows 移除前行数。
 * @return 选择集合有变化返回 true。
 * @note 升序遍历使移动目标（i-1）始终位于未处理区间之前，源选中
 *       状态不被先行改写；选择模型自身的 selectionChanged 随每次
 *       select 独立发射，本控件级 itemSelectionChanged 依据返回值
 *       收敛为一次。
 */
static bool xlw_selectionShiftAfterRemove(XListWidget* self, int row,
                                          int rows)
{
    XItemSelectionModel* selection = self->m_base.m_base.m_selectionModel;
    bool changed = false;
    int i;
    if (!selection) return false;
    /* 内部改写闸：本函数会多次调用选择模型 API（每次都可能触发
       selectionChanged），而调用方 takeItem 在末尾**自己发一次**
       itemSelectionChanged ⇒ 期间置闸，避免桥把每一次中间改选都转发出去
       （否则取出一个选中行会发 2N 次信号）。 */
    self->m_selGuard = 1;
    if (XItemSelectionModel_isSelected(selection, row, 0)) {
        XItemSelectionModel_select(selection, row, 0,
                                        XItemSelectionModelSelectionFlag_Deselect);
        changed = true;
    }
    for (i = row + 1; i < rows; ++i) {
        if (XItemSelectionModel_isSelected(selection, i, 0)) {
            XItemSelectionModel_select(selection, i, 0,
                                    XItemSelectionModelSelectionFlag_Deselect);
            XItemSelectionModel_select(selection, i - 1, 0,
                                        XItemSelectionModelSelectionFlag_Select);
            changed = true;
        }
    }
    self->m_selGuard = 0;
    return changed;
}

/** @brief 发射单 int 载荷信号（行号族；无监听不分配载荷）。 */
static void xlw_emitRow(XListWidget* self, size_t signal, int row)
{
    XVarList* args;
    if (!self || !((XObject*)self)->m_signalSlot) return;
    args = XVarList_Create(XVar(int, row));
    if (!args) return;
    XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                       XEVENT_PRIORITY_NORMAL);
}

/** @brief 当前行变化成对发射：currentItemChanged + currentRowChanged +
 *         currentTextChanged（新当前行文本；无当前项为 ""）。 */
static void xlw_emitCurrentChanged(XListWidget* self, int row, int previous)
{
    XListWidget_currentItemChanged_signal(self, row, previous);
    /* currentRowChanged 载荷按 Qt 收敛为单 int（Qt qlistwidget.h:242）。 */
    XListWidget_currentRowChanged_signal(self, row);
    XListWidget_currentTextChanged_signal(
        self, row >= 0 ? XListWidget_item_2(self, row) : "");
}

/** @brief 选择模型 selectionChanged → 本控件 itemSelectionChanged。
 *  @details 对标 Qt QListWidget::setSelectionModel 的直连（qlistwidget.cpp:
 *           1399-1404）。〔2026-11-21 补〕此前未接 ⇒ **鼠标点选/键盘改选
 *           不发该信号**（只在 takeItem/clear/setCurrentRow 三处手工发）。
 *  @note    信号载荷无用（Qt 该信号无参）⇒ 不读 args。 */
static void xlw_selChangedSlot(XObject* receiver, XVarList* args)
{
    XListWidget* self = (XListWidget*)receiver;
    (void)args;
    if (!self) return;
    /* 内部改写闸：手工路径（setCurrentRow/takeItem/clear）自己会发，
       此处跳过，避免同一次改选发两遍（同 m_dataGuard 语义）。 */
    if (self->m_selGuard) return;
    XListWidget_itemSelectionChanged_signal(self);
}

/** @brief 选择模型 currentChanged → 同步当前行 + 成对发射三个信号。
 *  @details 对标 Qt QListWidgetPrivate::_q_emitCurrentItemChanged
 *           （qlistwidget.cpp:1165 一带）：当前项变化时发
 *           currentItemChanged / currentRowChanged / currentTextChanged。
 *           本库这三发已在 `xlw_emitCurrentChanged` 里成组实现，本槽
 *           只负责**把选择模型的当前索引同步到基类的 m_currentRow**
 *           并在**真的变化**时才发（否则每次点选都重复发）。
 *  @note    载荷为 (row, col, prevRow, prevCol) 四整型（见
 *           XItemSelectionModel_currentChanged_signal）。 */
static void xlw_selCurrentChangedSlot(XObject* receiver, XVarList* args)
{
    XListWidget* self = (XListWidget*)receiver;
    int row = -1;
    int prev = -1;
    if (!self || !args) return;
    /* 内部改写闸：手工路径已发过（且已自行同步 m_currentRow）⇒ 跳过。 */
    if (self->m_selGuard) return;
    {
        XVarList_args_4(args, int, curRow, int, curCol, int, prevRow,
                        int, prevCol);
        (void)curCol;
        (void)prevCol;
        row = curRow;
        prev = prevRow;
    }
    if (row == self->m_base.m_base.m_currentRow) return;  /* 未变不重发。 */
    self->m_base.m_base.m_currentRow = row;
    xlw_emitCurrentChanged(self, row, prev);
}

/** @brief 内建模型 dataChanged(row,col) → itemChanged(row) 桥接槽
 *         （init 时连接；仅列 0 且非内部批量改写期转发）。 */
static void xlw_modelDataChangedSlot(XObject* receiver, XVarList* args)
{
    XListWidget* self = (XListWidget*)receiver;
    if (!self || !args) return;
    /* 载荷读取用 XVarList_args_2 定式（XVarList_arg 裸读两次在
     * GCC14 下曾错读第二参——统一走 args_2 宏读法定式）。 */
    XVarList_args_2(args, int, row, int, col);
    /* 内部批量改写（插入平移/取出前移/排序写回）不逐行发
     * itemChanged；外部经模型 setData 的真实数据变化按列 0 定位。 */
    if (self->m_dataGuard) return;
    if (col == 0 && row >= 0 && row < XListWidget_count(self))
        XListWidget_itemChanged_signal(self, row);
}

/** @brief 绘制链（对标 Qt QListWidget 继承 QListView::paintEvent）：
 *        先按父类 XListView 自绘列表内容（_base 契约：派生槽回落父类
 *        必须 XClass_Parent）。拖放指示线已由父类 paintEvent 尾段的
 *        XAbstractItemView_drawDropIndicator 统一绘制（B20 2026-11-20，
 *        与 Qt paintDropIndicator 同构：1px 线/框）；本视图不再二次叠加
 *        ——旧实现在此按 2px 口径重画一次，会覆盖基类的 1px 结果并偏离
 *        Qt（qcommonstyle.cpp:698-704）。
 *  @note [局部刷新 2026-11-22] 本宿主**不做行循环**：行带/文本/勾选/
 *        装饰/交替色/分隔线全部由基类 `VXListView_paintEvent`
 *        （XListView.c:904-1056）绘制，行级 PAINT 消费（按行矩形跳过
 *        不相交行）**归属 XListView.c 的基类绘制**（同批施工域 K），
 *        宿主侧只保留「PAINT 矩形 ∩ 控件矩形、空脏区不进入绘制链」的
 *        门禁，避免零像素的转发/整幅绘制入口。**不要**在本文件复刻
 *        基类行绘制：两套绘制必然漂移（AGENTS.md「框架有的绝不手搓」）。
 */
static void VXListWidget_paintEvent(XWidget* self, XEvent* event)
{
    XListWidget* lw = (XListWidget*)self;
    if (!lw) return;
#if XWINDOWEVENT_ON
    if (event && XEvent_type(event) == XEVENT_TYPE_PAINT) {
        /* [局部刷新 2026-11-22] 脏区 ∩ 控件矩形（PAINT 区域可能带负
         * 原点/越界残框，与 XTreeView/XTableWidget/XTreeWidget 同式）；
         * 交为空 ⇒ 本次无像素要落，直接返回（省掉一次父类转发）。
         * 非 PAINT 入口（repaint/grab；event 为 NULL 或类型不符）照旧
         * 转发：抓图/离屏渲染按整控件出图，不得被门禁吞掉。 */
        XRect dirty = XPaintEvent_rect((const XPaintEvent*)event);
        int w = XWidget_width(self);
        int h = XWidget_height(self);
        if (dirty.x < 0) { dirty.width += dirty.x; dirty.x = 0; }
        if (dirty.y < 0) { dirty.height += dirty.y; dirty.y = 0; }
        if (dirty.x + dirty.width > w) dirty.width = w - dirty.x;
        if (dirty.y + dirty.height > h) dirty.height = h - dirty.y;
        if (dirty.width <= 0 || dirty.height <= 0) return;
    }
#endif /* XWINDOWEVENT_ON */
    XClass_Parent(XListView, EXWidget_PaintEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

XVtable* XListWidget_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XListWidget)
    XVTABLE_INHERIT_XCLASS(XListView);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXListWidget_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent,
                             VXListWidget_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent,
                             VXListWidget_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent,
                             VXListWidget_mouseReleaseEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseDoubleClickEvent,
                             VXListWidget_mouseDoubleClickEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent,
                             VXListWidget_mouseMoveEvent);
    /* 离开视口复位 itemEntered 差分基准（对标 Qt viewportEvent Leave 分支
     * `enteredIndex = QModelIndex()`，qabstractitemview.cpp:1749-1759）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_LeaveEvent, VXListWidget_leaveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyPressEvent,
                             VXListWidget_keyPressEvent);
    /* 〔2026-11-25 G 批终审 H0a；2026-11-27 view-base；2026-12-03 Qt 6.8
     * 对齐〕换选择模型必须**先拆旧桥、再链基类、后挂新桥**：基类
     * `VXAbstractItemView_setSelectionModel` 换挂时**不删**旧模型（Qt
     * qabstractitemview.cpp:806-812；自建缺省模型是视图的 QObject 子对象，
     * 随视图析构回收）⇒ 旧模型换挂后仍存活，若不拆桥，调用方改旧模型仍会
     * 驱动本控件的 itemSelectionChanged/currentItemChanged（串台）；且基类
     * 收口后必须在新模型上重挂，否则两条桥失联（Qt 在 setSelectionModel
     * 里 disconnect/connect，qlistwidget.cpp:1399-1404）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SetSelectionModel,
                             VXListWidget_setSelectionModel);
    return XVTABLE_DEFAULT;
}

/* ==================== 选择模型桥（〔2026-11-25 H0a〕） ==================== */

/** @brief 挂接选择模型的两条桥（幂等）。
 *  @details 对标 Qt `QListWidget::setSelectionModel`（qlistwidget.cpp:
 *           1399-1404）：`selectionChanged → itemSelectionChanged`、
 *           `currentChanged → _q_emitCurrentItemChanged`。连接用 Unique
 *           位去重（XSignalSlot.c:259-267），重复调用不叠加。
 *  @param self 目标控件；可为 NULL（无操作）。 */
static void xlw_selArm(XListWidget* self)
{
    XItemSelectionModel* sm;
    if (!self) return;
    sm = self->m_base.m_base.m_selectionModel;
    if (!sm) return;
    if (!self->m_selChangedConn) {
        self->m_selChangedConn = XObject_connect(
            (XObject*)sm,
            XSignal(XItemSelectionModel_selectionChanged_signal),
            (XObject*)self, xlw_selChangedSlot,
            (XConnectionType)(XConnectionType_Direct |
                              XConnectionType_Unique));
    }
    if (!self->m_curChangedConn) {
        self->m_curChangedConn = XObject_connect(
            (XObject*)sm,
            XSignal(XItemSelectionModel_currentChanged_signal),
            (XObject*)self, xlw_selCurrentChangedSlot,
            (XConnectionType)(XConnectionType_Direct |
                              XConnectionType_Unique));
    }
    self->m_selArmed = sm;
}

/** @brief 断接选择模型的两条桥（析构/换模型前置）。
 *  @details **必须在 `m_selArmed` 指向的模型释放之前**调用：析构链里派生
 *           deinit 先于基类 deinit，缺省选择模型是视图的 QObject 子对象，
 *           在基类 deinit 之后才由 XObject 子表释放（见 XAbstractItemView.c
 *           的 VXAbstractItemView_deinit/init）；换模型时由覆写在链基类
 *           **之前**调（〔2026-12-03 Qt 6.8 对齐〕换挂时旧模型不再被删、
 *           而是作为视图子对象继续存活 ⇒ 拆桥同样必须在链基类前完成，
 *           否则旧桥会随旧模型一起活到视图析构，期间串发本控件信号）。
 *           `XObject_disconnect` 首行解引用 `object->m_signalSlot`
 *           （XObject.c:1144）⇒ 对已释放模型调用即 UAF。
 *           指针一致性闸：簿记模型已不是视图当前模型 ⇒ 只清簿记，绝不
 *           解引用可能是悬垂指针的旧模型。
 *  @param self 目标控件；可为 NULL（无操作）。 */
static void xlw_selDisarm(XListWidget* self)
{
    XItemSelectionModel* sm;
    if (!self) return;
    sm = self->m_selArmed;
    if (sm && sm != self->m_base.m_base.m_selectionModel) {
        self->m_selChangedConn = NULL;
        self->m_curChangedConn = NULL;
        self->m_selArmed = NULL;
        return;
    }
    if (sm && self->m_selChangedConn)
        XObject_disconnect((XObject*)sm,
                           XSignal(XItemSelectionModel_selectionChanged_signal),
                           (XObject*)self, xlw_selChangedSlot);
    if (sm && self->m_curChangedConn)
        XObject_disconnect((XObject*)sm,
                           XSignal(XItemSelectionModel_currentChanged_signal),
                           (XObject*)self, xlw_selCurrentChangedSlot);
    self->m_selChangedConn = NULL;
    self->m_curChangedConn = NULL;
    self->m_selArmed = NULL;
}

/** @brief setSelectionModel 覆写：**先拆旧桥**、收口后重挂新桥。
 *  @details 对标 Qt `QListWidget::setSelectionModel`（qlistwidget.cpp:
 *           1399-1404）：换模型后立刻在**新**模型上重连两条桥，而不是
 *           等下一次列表操作惰性补。〔2026-12-03 Qt 6.8 对齐〕基类换挂时
 *           **不删**旧模型（Qt qabstractitemview.cpp:806-812；自建缺省模型
 *           作为视图 QObject 子对象存活到视图析构）⇒ 拆桥必须在链基类之前
 *           完成，否则旧桥随旧模型活到视图析构、期间串发本控件信号。
 *           基类**拒收**（入参模型 != 视图模型，含未绑定模型）或 NULL 入参
 *           时 `m_selectionModel` 保持原模型 ⇒ 末尾 `xlw_selArm` 挂回同一
 *           实例（Unique 幂等）。
 *  @param view 目标视图（恒为 XListWidget 实例）。
 *  @param selectionModel 新选择模型（借用；须已绑定视图模型；NULL = 无效
 *         入参 ⇒ 保持原模型）。 */
static void VXListWidget_setSelectionModel(XAbstractItemView* view,
                                           XItemSelectionModel* selectionModel)
{
    XListWidget* self = (XListWidget*)view;
    if (!self) return;
    if (view->m_selectionModel != selectionModel)
        xlw_selDisarm(self);
    XClass_Parent(XListView, EXAbstractItemView_SetSelectionModel,
                  void (*)(XAbstractItemView*, XItemSelectionModel*))(
        view, selectionModel);
    /* 收口后 m_selectionModel 恒非空（采纳新入参，拒收/NULL 时保持原模型）
     * ⇒ 重挂。 */
    xlw_selArm(self);
}

void XListWidget_init(XListWidget* self, XWidget* parent,
                      XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XListView_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XListWidget);
    self->m_model = XAbstractItemModel_create();
    if (self->m_model) {
        XAbstractItemModel_setDimension(self->m_model, 0, 1);
        XAbstractItemView_setModel_base(&self->m_base.m_base, self->m_model);
        /* itemChanged(row) 数据路径对接：内建模型 dataChanged 桥接
         * （新建模型 m_signalSlot 为空，此处取信号地址不会误发射）。 */
        XObject_connect(
            (XObject*)self->m_model,
            XSignal(XAbstractItemModel_dataChanged_signal),
            (XObject*)self, xlw_modelDataChangedSlot,
            XConnectionType_Direct);
    }
    /* itemEntered 差分基准：-2=尚未进入任何行（行 0 首次进入须发射）。 */
    self->m_enteredRow = -2;
    /* 〔2026-11-21 补；2026-11-25 H0a 收口为 xlw_selArm〕接上选择模型的两条
     * 桥（对标 Qt QListWidget::setSelectionModel，qlistwidget.cpp:1399-1404：
     * `connect(selectionModel, &QItemSelectionModel::selectionChanged,
     *          this, &QListWidget::itemSelectionChanged);
     *  connect(selectionModel, &QItemSelectionModel::currentChanged,
     *          this, &QListWidget::_q_emitCurrentItemChanged);`）。
     * 此前**一条都没接**，发射点只在 takeItem/clear/setCurrentRow 三处
     * ⇒ **鼠标点选、键盘改选都不发** itemSelectionChanged/currentRowChanged
     * （矩阵这两行记为缺口）。连接用 Unique 语义，重复 init 不会叠加。 */
    xlw_selArm(self);
}

XListWidget* XListWidget_create_ex(XMemoryType memory, XWidget* parent,
                                   XWidgetFlags flags)
{
    XListWidget* self =
        (XListWidget*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XListWidget_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

static void VXListWidget_deinit(XListWidget* self)
{
    if (!self) return;
    /* 〔2026-11-25 H0a〕选择模型桥必须在基类 deinit 释放选择模型之前注销
     * （XAbstractItemView.c:841-843）：此处模型仍存活，disconnect 才安全。 */
    xlw_selDisarm(self);
    /* 行级部件为借用：deinit 全路径只释放承载表，不删除部件本体。 */
    if (self->m_rowWidgets) {
        XFree_System(self->m_rowWidgets);
        self->m_rowWidgets = NULL;
    }
    self->m_rowWidgetCapacity = 0;
    if (self->m_model) {
        XClassDelete(self->m_model);
        self->m_model = NULL;
    }
    XClass_Deinit_Parent(XListView, (XListView*)self);
}

int XListWidget_addItem(XListWidget* self, const XString* text)
{
    if (!self || !self->m_model || !text) return -1;
    return XListWidget_insertItem(self, self->m_model->m_rows, text);
}

int XListWidget_addItem_2(XListWidget* self, const char* text)
{
    XString* tmp = NULL;
    int row;
    if (!text) return -1;
    tmp = XString_create_utf8(text);
    if (!tmp) return -1;
    row = XListWidget_addItem(self, tmp);
    XClassDelete((XClass*)tmp);
    return row;
}

int XListWidget_addItems(XListWidget* self, const char* const* texts,
                         int count)
{
    int added = 0;
    int i;
    if (!self || !texts || count <= 0) return 0;
    for (i = 0; i < count; ++i) {
        /* 元素 NULL 视为空文本行（与 XTreeWidget 批量族一致）。 */
        if (XListWidget_addItem_2(self, texts[i] ? texts[i] : "") < 0)
            break;
        ++added;
    }
    return added;
}

int XListWidget_insertItem(XListWidget* self, int row, const XString* text)
{
    int rows;
    int i;
    if (!self || !self->m_model || !text) return -1;
    rows = XAbstractItemModel_rowCount(self->m_model);
    if (row < 0) row = 0;
    if (row > rows) row = rows;
    /* 真实行内插入：先扩一行，原 row 及其后条目整体后移（自尾向头
     * 平移，读 i-1 写 i 不互相覆盖），再写入新行文本。批量改写置
     * 数据保护（内部平移不逐行发 itemChanged）。 */
    self->m_dataGuard = true;
    XAbstractItemModel_setDimension(self->m_model, rows + 1, 1);
    for (i = rows; i > row; --i) {
        const XString* carry =
            XAbstractItemModel_data(self->m_model, i - 1, 0);
        XAbstractItemModel_setData(self->m_model, i, 0, carry);
    }
    if (!XAbstractItemModel_setData(self->m_model, row, 0, text)) {
        XAbstractItemModel_setDimension(self->m_model, rows, 1);
        self->m_dataGuard = false;
        return -1;
    }
    self->m_dataGuard = false;
    /* 部件表同步：row 位起整体后移腾位（借用指针平移）。 */
    xlw_ensureRowWidgets(self, rows + 1);
    if (self->m_rowWidgets && row < self->m_rowWidgetCapacity) {
        int top = rows < self->m_rowWidgetCapacity
                      ? rows : self->m_rowWidgetCapacity - 1;
        for (i = top; i > row; --i)
            self->m_rowWidgets[i] = self->m_rowWidgets[i - 1];
        self->m_rowWidgets[row] = NULL;
    }
    /* 排序使能开启：插入条目按当前排序序自动排序（对标 sortingEnabled
     * 语义；返回值为插入时行号，自动排序后实际行号可能变化）。 */
    if (self->m_sortingEnabled)
        XListWidget_sortItems(self, self->m_sortOrder);
    else
        XWidget_update((XWidget*)self);
    return row;
}

int XListWidget_insertItem_2(XListWidget* self, int row, const char* text)
{
    XString* tmp = NULL;
    int out;
    if (!text) return -1;
    tmp = XString_create_utf8(text);
    if (!tmp) return -1;
    out = XListWidget_insertItem(self, row, tmp);
    XClassDelete((XClass*)tmp);
    return out;
}

int XListWidget_insertItems(XListWidget* self, int index,
                            const char* const* texts, int count)
{
    int added = 0;
    int i;
    int rows;
    if (!self || !texts || count <= 0) return 0;
    /* 收敛口径同 insertItem：负数最前、超出当前行数追加。 */
    rows = XListWidget_count(self);
    if (index < 0) index = 0;
    if (index > rows) index = rows;
    for (i = 0; i < count; ++i) {
        /* 元素 NULL 视为空文本行（与 addItems 批量族一致）。 */
        if (XListWidget_insertItem_2(self, index + added,
                                     texts[i] ? texts[i] : "") < 0)
            break;
        ++added;
    }
    return added;
}

int XListWidget_count(const XListWidget* self)
{
    return (self && self->m_model)
               ? XAbstractItemModel_rowCount(self->m_model) : 0;
}

const XString* XListWidget_item(const XListWidget* self, int row)
{
    return (self && self->m_model)
               ? XAbstractItemModel_data(self->m_model, row, 0) : NULL;
}

const char* XListWidget_item_2(const XListWidget* self, int row)
{
    return (self && self->m_model)
               ? XAbstractItemModel_data_2(self->m_model, row, 0) : "";
}

/* 注：独立持有副本形态 = XString_create_copy(XListWidget_item(...))
 * （2026-11-13 P2-32 删除 item_new 纯包装）。 */

XString* XListWidget_takeItem(XListWidget* self, int row)
{
    int rows;
    int i;
    int previous;
    int target;
    int emitRow;
    bool selChanged;
    const XString* cell;
    XString* out;
    if (!self || !self->m_model) return NULL;
    rows = XAbstractItemModel_rowCount(self->m_model);
    if (row < 0 || row >= rows) return NULL;
    cell = XAbstractItemModel_data(self->m_model, row, 0);
    /* 文本所有权转移：返回模型文本的堆副本，由调用方释放。 */
    out = cell ? XString_create_copy(cell) : XString_create();
    if (!out) return NULL;
    /* 其后条目整体前移（读 i+1 写 i；批量改写置数据保护：内部平移不
     * 逐行发 itemChanged）。 */
    self->m_dataGuard = true;
    for (i = row; i < rows - 1; ++i) {
        const XString* carry =
            XAbstractItemModel_data(self->m_model, i + 1, 0);
        XAbstractItemModel_setData(self->m_model, i, 0, carry);
    }
    self->m_dataGuard = false;
    /* 〔2026-12-09 B8③ 返修〕选择/当前联动必须**先于**维度收缩：本函数
     * 用「拷贝前移 + setDimension(rows-1)」模拟行删除，收缩尾行会发
     * rowsAboutToBeRemoved(rows-1, rows-1)。框架现已按 Qt
     * （qitemselectionmodel.cpp:646-707 / qabstractitemview.cpp:3536）在
     * 该信号里自动迁移 current/裁剪选区 ⇒ 若先收缩再手工平移，会把自动
     * 迁移的结果**再平移一次**（实测：3 条 [a,b,c]、current=2、
     * takeItem(1) ⇒ current 变 -1 而非 1）。故手工联动提前到收缩前：
     * 平移后的行号仍在旧维度内且不落在尾行删除块，收缩侧自动处理变为
     * 幂等空操作（当前项终态的 Qt 口径见下方〔2026-12-10〕注）。 */
    selChanged = xlw_selectionShiftAfterRemove(self, row, rows);
    if (selChanged) XListWidget_itemSelectionChanged_signal(self);
    previous = self->m_base.m_base.m_currentRow;
    if (previous == row) {
        /* 〔2026-12-10 takeItem 返修〕取的正是当前行：Qt 终态是**相邻
         * 合法行**而不是无当前项。视图侧 rowsAboutToBeRemoved 先于选择
         * 模型接线（QAbstractItemView::setModel :733 连视图槽、:759 才
         * 建选择模型 ⇒ 视图口径为最终态）：SingleSelection 下先**向下**
         * 找相邻行（qabstractitemview.cpp:3536-3560 row=end+1 优先、
         * 无下方回退 row=start-1）；选择模型只在视图不动作（整表删空）
         * 时收口为无当前项（qitemselectionmodel.cpp:657-666）。
         * 坐标口径与框架迁移一致（XItemSelectionModel.c 的
         * rowsAboutToBeRemoved 槽）：存储用**删后**坐标、信号载荷用
         * **删前**坐标（Qt 信号在 beginRemoveRows 里发出、持久索引到
         * endRemoveRows 之后才上移）。 */
        if (row + 1 < rows) {
            target = row;      /* 删前 row+1 的行删除后上移到 row。 */
            emitRow = row + 1;
        } else if (row > 0) {
            target = row - 1;  /* 无下方行 ⇒ 回退上方相邻行。 */
            emitRow = row - 1;
        } else {
            target = -1;       /* 整表删空 ⇒ 无当前项。 */
            emitRow = -1;
        }
        /* 重选目标行：平移路径已发过 itemSelectionChanged 时置内部改写
         * 闸（本函数该信号总数仍 1，同 setCurrentRow/clear 的闸口径）；
         * 平移未发（取出行本就未选中）时由桥转发这次重选——Qt 的
         * setCurrentIndex(next, ClearAndSelect) 同样发一次选择变化。 */
        if (target >= 0 && selChanged) self->m_selGuard = 1;
        XAbstractItemView_setCurrentIndex(&self->m_base.m_base, target,
                                          target < 0 ? -1 : 0);
        self->m_selGuard = 0;
        xlw_emitCurrentChanged(self, emitRow, previous);
    } else if (previous > row) {
        /* 取当前行**上方**：Qt 的持久索引静默跟随（currentIndex 上移
         * 一行，**不发射**——currentChanged 族只在当前项落在删除块内时
         * 才发，qitemselectionmodel.cpp:649-664）。此前平移后多发一组
         * 当前项族信号（〔2026-12-10〕gap ②）。 */
        XAbstractItemView_setCurrentIndex(&self->m_base.m_base,
                                          previous - 1, 0);
    }
    XAbstractItemModel_setDimension(self->m_model, rows - 1, 1);
    /* 部件表同步：借用指针前移并清尾（不删除部件本体）。 */
    xlw_rowWidgetsRemoveAt(self, row, rows);
    XWidget_update((XWidget*)self);
    return out;
}

void XListWidget_clear(XListWidget* self)
{
    XItemSelectionModel* selection;
    int previous;
    bool selectionChanged = false;
    if (!self || !self->m_model) return;
    selection = self->m_base.m_base.m_selectionModel;
    previous = self->m_base.m_base.m_currentRow;
    /* 〔2026-12-09 B8③ 返修〕同 takeItem：先手工清选择/当前，再缩维度。
     * 收缩触发的 rowsAboutToBeRemoved 会被框架按 Qt 自动收口；若先缩，
     * 选择模型会先迁移/清空一次，本函数随后又发一次当前项族信号 ⇒
     * currentItemChanged 重复。先清后缩时自动收口变为幂等空操作。 */
    if (selection) {
        self->m_selGuard = 1;   /* 内部改写：桥不重复转发（本函数自己发）。 */
        selectionChanged = XItemSelectionModel_clear(selection);
        self->m_selGuard = 0;
    }
    /* 当前行随条目清空失效（与 XTreeWidget_clear 同一复位模式）。 */
    if (previous >= 0)
        XAbstractItemView_setCurrentIndex(&self->m_base.m_base, -1, -1);
    XAbstractItemModel_setDimension(self->m_model, 0, 1);
    /* 行级部件为借用：只释放承载表（部件本体由调用方管理）。 */
    if (self->m_rowWidgets) {
        XFree_System(self->m_rowWidgets);
        self->m_rowWidgets = NULL;
    }
    self->m_rowWidgetCapacity = 0;
    /* 真实发射点：清空使当前项失效（成对发射当前项族信号）、选择
     * 集合清空。 */
    if (previous >= 0) xlw_emitCurrentChanged(self, -1, previous);
    if (selectionChanged) XListWidget_itemSelectionChanged_signal(self);
    XWidget_update((XWidget*)self);
}

int XListWidget_currentRow(const XListWidget* self)
{
    return self ? self->m_base.m_base.m_currentRow : -1;
}

void XListWidget_setCurrentRow(XListWidget* self, int row)
{
    int command;
    if (!self) return;
    /* 对标 Qt QListWidget::setCurrentRow（qlistwidget.cpp:1546-1556）：
     * SingleSelection → ClearAndSelect；NoSelection → NoUpdate；
     * 其余 → SelectCurrent（保留既有选区，仅追加当前行）。 */
    switch (self->m_base.m_base.m_selectionMode) {
    case XAbstractItemViewSelectionMode_SingleSelection:
        command = XItemSelectionModelSelectionFlag_ClearAndSelect;
        break;
    case XAbstractItemViewSelectionMode_NoSelection:
        command = XItemSelectionModelSelectionFlag_NoUpdate;
        break;
    default:
        command = XItemSelectionModelSelectionFlag_SelectCurrent;
        break;
    }
    XListWidget_setCurrentRow_2(self, row, command);
}

void XListWidget_setCurrentRow_2(XListWidget* self, int row, int command)
{
    XItemSelectionModel* selection;
    int previous;
    int target;
    bool selectionChanged = false;
    int before;
    if (!self) return;
    /* 对标 Qt `d->selectionModel->setCurrentIndex(d->listModel()->index(row),
     * command)`：index(row) 对 row<0 或 row>=count 是**无效索引** ⇒ 清当前项
     * （Qt 6.8.0 实测：3 行列表 setCurrentRow(99) 后 currentRow()==-1、
     * 选中清空、currentRowChanged(-1)）。 */
    target = (row >= 0 && row < XListWidget_count(self)) ? row : -1;
    selection = self->m_base.m_base.m_selectionModel;
    previous = self->m_base.m_base.m_currentRow;
    self->m_base.m_base.m_currentRow = target;
    self->m_base.m_base.m_currentColumn = target >= 0 ? 0 : -1;
    /* 选择集合变化判定：进入前快照对照（命令路径含"当前格已选中"的
       幂等情形，不可用返回值判定集合变化）。 */
    if (selection) {
        before = XItemSelectionModel_selectedCount(selection);
        self->m_selGuard = 1;   /* 内部改写：桥不重复转发（本函数自己发）。 */
        XItemSelectionModel_setCurrentIndex(
            selection, target, target >= 0 ? 0 : -1, command);
        self->m_selGuard = 0;
        selectionChanged =
            XItemSelectionModel_selectedCount(selection) != before;
    }
    /* 真实发射点：当前行变化成对发射 currentRowChanged/currentTextChanged
     * （及 currentItemChanged）；选择集合变化发射 itemSelectionChanged。 */
    if (target != previous) xlw_emitCurrentChanged(self, target, previous);
    if (selectionChanged) XListWidget_itemSelectionChanged_signal(self);
    XWidget_update((XWidget*)self);
}

void XListWidget_scrollToItem(XListWidget* self, int row)
{
    if (!self || row < 0 || row >= XListWidget_count(self)) return;
    /* 与 setCurrentItem 同一滚动机制（EnsureVisible 语义）。 */
    xlw_scrollRowVisible(self, row);
}

int XListWidget_selectedItems(const XListWidget* self, int* outRows,
                              int maxCount)
{
    const XItemSelectionModel* selection;
    int rows;
    int i;
    int found = 0;
    if (!self || !outRows || maxCount <= 0) return 0;
    selection = self->m_base.m_base.m_selectionModel;
    rows = XListWidget_count(self);
    for (i = 0; i < rows && found < maxCount; ++i) {
        if (XItemSelectionModel_isSelected(selection, i, 0))
            outRows[found++] = i;
    }
    return found;
}

#if XMIMEDATA_ON
/** @brief 从 MIME 载荷取回条目候选（对标 QListWidget::items(QMimeData*)，
 *         qlistwidget.h:219）。**恒返回空**（= Qt 6.8 真语义）。
 *  @details Qt 6.8 的实现（qlistwidget.cpp:1871-1877）是
 *           `qobject_cast<const QListWidgetMimeData*>(data)` 取内部私有
 *           子类里直接存的条目指针列表；而 `QListWidgetMimeData`
 *           （qlistwidget.cpp:14-20）在 qtbase 6.8.3 全树**从不被实例化**
 *           （grep 仅命中该声明与那一处 qobject_cast）⇒ qobject_cast 恒失败
 *           ⇒ Qt 的 `items(任何载荷)` **恒返回空列表**。
 *           本入口按该真语义对齐：**无条件返回 0**，不解码任何载荷。
 *  @param self  目标列表（借用）；可为 NULL（返回 0）。
 *  @param data  MIME 载荷（借用）；不参与判定；可为 NULL。
 *  @param out   条目候选输出数组（借用；调用方分配）；可为 NULL（只计数）。
 *  @param maxCount 输出数组容量（<=0 不写 out）。
 *  @return 恒 0。
 *  @warning 本入口**先把 out[0..maxCount-1] 全部清零**（m_row/m_column=0、
 *           m_text=NULL）再返回 ⇒ 调用方**无需**自行清零数组即可按统一契约
 *           逐槽释放；调用方不得在调用前往该数组放置需保留的 XString*
 *           （会被覆盖 ⇒ 泄漏）。
 */
int XListWidget_items(const XListWidget* self, const XMimeData* data,
                       XMimeItemEntry* out, int maxCount)
{
    (void)self;   /* 与 Qt 同：items() 是「从载荷取条目」的纯提取，接收方
                   * 视图不参与（Qt 的实现也只做 qobject_cast）。 */
    (void)data;   /* Qt 6.8：非内部私有子类 ⇒ qobject_cast 必败 ⇒ 恒空。 */
    if (out && maxCount > 0) {
        int i;
        for (i = 0; i < maxCount; ++i) {
            out[i].m_row = 0;
            out[i].m_column = 0;
            out[i].m_text = NULL;
        }
    }
    return 0;
}
#endif /* XMIMEDATA_ON */

int XListWidget_currentItem(const XListWidget* self)
{
    int row = -1;
    int col = -1;
    if (!self) return -1;
    if (!XAbstractItemView_currentIndex(&self->m_base.m_base, &row, &col))
        return -1;
    if (row < 0 || row >= XListWidget_count(self)) return -1;
    return row;
}

void XListWidget_setCurrentItem(XListWidget* self, int row)
{
    if (!self) return;
    if (row < 0 || row >= XListWidget_count(self)) {
        /* 对标 Qt setCurrentItem(nullptr)：row(item)==-1 ⇒ 清当前项。 */
        XListWidget_setCurrentRow(self, -1);
        return;
    }
    XListWidget_setCurrentRow(self, row);
    XListWidget_scrollToItem(self, row);
}

int XListWidget_findItems(const XListWidget* self, const char* text,
                          int flags, int* outRows, int maxCount)
{
    int rows;
    int i;
    int found = 0;
    if (!self || !self->m_model || !text || !outRows || maxCount <= 0)
        return 0;
    rows = XAbstractItemModel_rowCount(self->m_model);
    for (i = 0; i < rows && found < maxCount; ++i) {
        const XString* cell = XAbstractItemModel_data(self->m_model, i, 0);
        bool hit = false;
        if (!cell) continue;
        /* flags 位 1：精确相等；否则包含子串（均区分大小写）。 */
        if (flags & 1)
            hit = XString_equals_utf8(cell, text, XChar_CaseSensitive);
        else
            hit = XString_contains_utf8(cell, text, XChar_CaseSensitive);
        if (hit) outRows[found++] = i;
    }
    return found;
}

/**
 * @brief 排序后**选区与当前行随条目重排**（对标 Qt 的持久索引迁移）。
 * @details Qt：QListModel::sort 末尾 `changePersistentIndexList(fromIndexes,
 *          toIndexes)`（qlistwidget.cpp:322）⇒ 选择模型里的持久索引跟着
 *          条目走 ⇒ 选中的**还是同一个条目**（只是行号变了）；当前索引同样
 *          随条目迁移。Qt 的选择模型在 `_q_layoutChanged` 里**静默**重排
 *          ranges/currentSelection（qitemselectionmodel.cpp:1005-1057，
 *          竖排提示分支 mergeRowLengths）⇒ **排序不发选择信号**。
 * @param perm  置换表：`perm[新行] = 旧行`（与表格控件
 *              `xtw_selFollowRowPermutation` 同约定）。
 * @param rows  行数。
 * @note    整个迁移在 `m_selGuard` 内 ⇒ 桥不转发 ⇒ 静默（Qt 口径）。
 */
static void xlw_selFollowRowPermutation(XListWidget* self, const int* perm,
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
    /* 静默迁移：Qt 排序不发选择信号 ⇒ 模型级静默窗口 + 桥的闸双管。 */
    XItemSelectionModel_setQuiet(sm, true);
    self->m_selGuard = 1;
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
    /* 当前索引同步搬移（否则当前项高亮留在旧行号上）。 */
    if (XItemSelectionModel_currentIndex(sm, &curRow, &curCol) &&
        curRow >= 0 && curRow < rows && inv[curRow] >= 0) {
        int newRow = inv[curRow];
        XItemSelectionModel_setCurrentIndex(
            sm, newRow, curCol, XItemSelectionModelSelectionFlag_NoUpdate);
        self->m_base.m_base.m_currentRow = newRow;
    }
    self->m_selGuard = 0;
    XItemSelectionModel_setQuiet(sm, false);
    if (selRows) XFree_System(selRows);
    if (selCols) XFree_System(selCols);
    XFree_System(inv);
}

void XListWidget_sortItems(XListWidget* self, int order)
{
    int rows;
    int i;
    int j;
    const XString** texts;
    XWidget** widgets;
    int* orig = NULL;     /* orig[i] = 排序后第 i 行的**旧行号**（置换表）。 */
    if (!self || !self->m_model) return;
    if (order != 0 && order != 1) return;
    /* 对标 Qt 6.8 QListWidget::sortItems（qlistwidget.cpp：转发
     * QListModel::sort(0, order)）：**只排一次**，不改 sortingEnabled。
     * Qt 6.8.0 实测：sortItems(DescendingOrder) 后 isSortingEnabled() 仍为
     * false（顺带记录排序序，供后续插入按序落位——Qt 模型侧同样记住最近
     * 一次排序方向）。此前此处隐式置 sortingEnabled=true，与 Qt 不符。 */
    self->m_sortOrder = order;
    rows = XAbstractItemModel_rowCount(self->m_model);
    if (rows <= 1) return;
    /* 承载快照：模型文本与挂载部件均为借用指针，排序只重排指针。 */
    texts = (const XString**)XMalloc_System(
        sizeof(XString*) * (size_t)rows);
    widgets = (XWidget**)XMalloc_System(sizeof(XWidget*) * (size_t)rows);
    orig = (int*)XMalloc_System(sizeof(int) * (size_t)rows);
    if (!texts || !widgets || !orig) {
        if (texts) XFree_System(texts);
        if (widgets) XFree_System(widgets);
        if (orig) XFree_System(orig);
        return;
    }
    for (i = 0; i < rows; ++i) {
        texts[i] = XAbstractItemModel_data(self->m_model, i, 0);
        widgets[i] = (self->m_rowWidgets && i < self->m_rowWidgetCapacity)
                         ? self->m_rowWidgets[i] : NULL;
        orig[i] = i;         /* 置换表初值：恒等。 */
    }
    /* 稳定插入排序：升序右移较大者、降序右移较小者，相等不动。 */
    for (i = 1; i < rows; ++i) {
        const XString* keyText = texts[i];
        XWidget* keyWidget = widgets[i];
        int keyOrig = orig[i];
        j = i - 1;
        while (j >= 0) {
            int cmp = xlw_compareCells(texts[j], keyText);
            if (order == 0 ? cmp <= 0 : cmp >= 0) break;
            texts[j + 1] = texts[j];
            widgets[j + 1] = widgets[j];
            orig[j + 1] = orig[j];
            --j;
        }
        texts[j + 1] = keyText;
        widgets[j + 1] = keyWidget;
        orig[j + 1] = keyOrig;
    }
    /* 写回：先深拷贝排序后的文本快照(避免逐行 setData 替换模型内部
     * XString 后借用指针失效),再逐行 setData + 部件表指针重排；
     * 批量改写置数据保护(内部重排不逐行发 itemChanged)。 */
    {
        char** snapshot = (char**)XMalloc_System(sizeof(char*) * (size_t)rows);
        if (!snapshot) {
            XFree_System(texts);
            XFree_System(widgets);
            XFree_System(orig);
            return;
        }
        for (i = 0; i < rows; ++i) {
            size_t len = texts[i] ? XStrlen(XString_toUtf8(texts[i])) : 0;
            snapshot[i] = (char*)XMalloc_System(len + 1);
            if (snapshot[i]) {
                if (texts[i]) XMemcpy(snapshot[i], XString_toUtf8(texts[i]), len + 1);
                else snapshot[i][0] = '\0';
            }
        }
        self->m_dataGuard = true;
        for (i = 0; i < rows; ++i) {
            XAbstractItemModel_setData_2(self->m_model, i, 0, snapshot[i]);
            if (self->m_rowWidgets && i < self->m_rowWidgetCapacity)
                self->m_rowWidgets[i] = widgets[i];
        }
        for (i = 0; i < rows; ++i) XFree_System(snapshot[i]);
        XFree_System(snapshot);
    }
    /* 选区与当前行随条目重排（Qt：changePersistentIndexList，qlistwidget.cpp:322；
     * 静默迁移，见 xlw_selFollowRowPermutation）。 */
    xlw_selFollowRowPermutation(self, orig, rows);
    XFree_System(texts);
    XFree_System(widgets);
    XFree_System(orig);
    XWidget_update((XWidget*)self);
}

bool XListWidget_isSortingEnabled(const XListWidget* self)
{ return self ? self->m_sortingEnabled : false; }

void XListWidget_setSortingEnabled(XListWidget* self, bool enable)
{
    if (!self) return;
    if (self->m_sortingEnabled == enable) return;
    self->m_sortingEnabled = enable;
    /* 对标 Qt 6.8 QListWidget::setSortingEnabled（转发
     * QListModel::setSortingEnabled）：只改「后续插入是否按序落位」的
     * 开关，**不重排既有条目**。Qt 6.8.0 实测：b,a,c 上
     * setSortingEnabled(true) 后次序仍为 b,a,c；之后 addItem 才落位到
     * 排序位置（sortingEnabled=false 时追加到末尾）。此前开启即重排，
     * 与 Qt 不符。 */
}

int XListWidget_itemAt(const XListWidget* self, int x, int y)
{
    int row = -1;
    int col = -1;
    if (!self) return -1;
    /* 经基类虚槽分派到 XListView 命中实现（行高/间距/网格/行隐藏
     * 与绘制一致）。 */
    if (!XAbstractItemView_indexAt_base(&self->m_base.m_base, x, y,
                                        &row, &col))
        return -1;
    return row;
}

XRect XListWidget_visualItemRect(const XListWidget* self, int row)
{
    /* 〔B 宿主消费 2026-12-03，对齐 Qt6.8〕QListWidget::visualItemRect
     * 原文就是 `return visualRect(index)`（qlistwidget.cpp:1595-1599）——
     * 走基类 QListView 引擎，flow/wrapping/viewMode 真实参与。本库改走
     * 同一入口 `XListView_visualRect`（内部读段式布局矩形表 m_itemRects，
     * 并按需跑一趟布局），杜绝宿主另算一套纵向几何（两套必然漂移）。
     * 本机 Qt6.8.0 探针（/tmp/xlwprobe/probe.cpp）：IconMode+LTR+wrap
     * 下三条目 x=0/18/36、y=0，命中按 x 域判定；ListMode 缺省 TTB 下
     * x=0/宽=视口−2×间距/h=条目高，与旧纵向累加逐位一致（零漂移）。
     * 返回**视口坐标**（含滚动偏移，同 Qt）；scrollToItem 内部按内容
     * 坐标消费的情形在 xlw_scrollRowVisible 里自行加回偏移。 */
    if (!self || row < 0 || row >= XListWidget_count(self)) {
        XRect r;
        XRect_init(&r, 0, 0, 0, 0);
        return r;
    }
    return XListView_visualRect(&self->m_base, row);
}

/* ==================== 索引反查/编辑（对标 QListWidget） ==================== */

int XListWidget_indexFromItem(const XListWidget* self, int row)
{
    /* 单列行模型：行号即索引（恒等映射，无独立 QModelIndex）。 */
    if (!self || row < 0 || row >= XListWidget_count(self)) return -1;
    return row;
}

const XString* XListWidget_itemFromIndex(const XListWidget* self, int row)
{
    /* 与 item(row) 同一承载（恒等映射的对称 API）。 */
    return XListWidget_item(self, row);
}

int XListWidget_row(const XListWidget* self, const char* text)
{
    int rows;
    int i;
    if (!self || !self->m_model || !text) return -1;
    rows = XAbstractItemModel_rowCount(self->m_model);
    for (i = 0; i < rows; ++i) {
        const XString* cell = XAbstractItemModel_data(self->m_model, i, 0);
        /* 精确相等（区分大小写），返回首个命中行。 */
        if (cell && XString_equals_utf8(cell, text, XChar_CaseSensitive))
            return i;
    }
    return -1;
}

void XListWidget_editItem(XListWidget* self, int row)
{
    /* 对标 Qt editItem(item) → edit(index)：行号有效时转发基类编辑
     * 触发判定（单列恒列 0；编辑器体系已建于 XAbstractItemView_edit，
     * 是否真开由 itemsEditable/editTriggers 门禁决定——此前为空操作
     * 桩，与已接通的 XTableWidget_editItem 行为分裂）。 */
    if (!self || row < 0 || row >= XListWidget_count(self)) return;
    (void)XAbstractItemView_edit(&self->m_base.m_base, row, 0);
}

void XListWidget_setItemWidget(XListWidget* self, int row, XWidget* widget)
{
    if (!self || row < 0 || row >= XListWidget_count(self)) return;
    if (!widget) {
        XListWidget_removeItemWidget(self, row);
        return;
    }
    xlw_ensureRowWidgets(self, XListWidget_count(self));
    if (!self->m_rowWidgets || row >= self->m_rowWidgetCapacity) return;
    self->m_rowWidgets[row] = widget; /* 借用：列表不取得所有权。 */
    XWidget_update((XWidget*)self);
}

XWidget* XListWidget_itemWidget(const XListWidget* self, int row)
{
    if (!self || row < 0 || row >= XListWidget_count(self)) return NULL;
    if (!self->m_rowWidgets || row >= self->m_rowWidgetCapacity) return NULL;
    return self->m_rowWidgets[row];
}

void XListWidget_removeItemWidget(XListWidget* self, int row)
{
    if (!self || row < 0 || row >= XListWidget_count(self)) return;
    if (!self->m_rowWidgets || row >= self->m_rowWidgetCapacity) return;
    if (!self->m_rowWidgets[row]) return;
    self->m_rowWidgets[row] = NULL; /* 置 NULL；不删除部件。 */
    XWidget_update((XWidget*)self);
}

/* ==================== 持久编辑器（对标 QListWidget 三件套） ====================
 * QListWidget::openPersistentEditor/closePersistentEditor/
 * isPersistentEditorOpen 以条目为键（qlistwidget.h:207-210）；行模型下条目
 * 即行号，单列视图恒列 0 ⇒ 转发基类 XAbstractItemView 的 (row,0) 形态
 * （基类承载「持久编辑器打开标记」平行表，见 XAbstractItemView.h）。 */

void XListWidget_openPersistentEditor(XListWidget* self, int row)
{
    if (!self || row < 0 || row >= XListWidget_count(self)) return;
    XAbstractItemView_openPersistentEditor(&self->m_base.m_base, row, 0);
}

void XListWidget_closePersistentEditor(XListWidget* self, int row)
{
    if (!self || row < 0 || row >= XListWidget_count(self)) return;
    XAbstractItemView_closePersistentEditor(&self->m_base.m_base, row, 0);
}

bool XListWidget_isPersistentEditorOpen(const XListWidget* self, int row)
{
    if (!self || row < 0 || row >= XListWidget_count(self)) return false;
    return XAbstractItemView_isPersistentEditorOpen(&self->m_base.m_base,
                                                    row, 0);
}

/* 注：内建模型取用 = XAbstractItemView_model(&lw->m_base.m_base)
 * （2026-11-13 P2-33 删除与基类重复的 XListWidget_model；init 已把
 * m_model 挂进基类 setModel，同一对象）。 */

/* ==================== 事件（叠加行号信号发射，基类行为保留） ==================== */

/** @brief 按下：基类命中选中后按行号发射 itemPressed；当前行随点击
 *         变化时补发 currentRowChanged/currentTextChanged。 */
static void VXListWidget_mousePressEvent(XWidget* self, XEvent* event)
{
    XListWidget* lw = (XListWidget*)self;
    XMouseEvent* me;
    XPoint pos;
    int previous;
    int row;
    int col;
    if (!lw) return;
    previous = lw->m_base.m_base.m_currentRow;
    /* 基类按下路径（XListView 虚槽承载 XAbstractItemView 实现）：
     * 命中行写入当前索引/选择模型并发射抽象 pressed(row,col)。 */
    XClass_Parent(XListView, EXWidget_MousePressEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
    if (!event || XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS)
        return;
    me = (XMouseEvent*)event;
    if (XMouseEvent_button(me) != XMouseButton_LeftButton) return;
    pos = XMouseEvent_position(me);
    if (!XAbstractItemView_indexAt_base(&lw->m_base.m_base, pos.x, pos.y,
                                        &row, &col))
        return;
    if (row < 0 || row >= XListWidget_count(lw)) return;
    /* 当前行随点击变化：补发射 currentRowChanged/currentTextChanged。 */
    if (row != previous) xlw_emitCurrentChanged(lw, row, previous);
    /* itemPressed 真实发射点（press 路径；itemClicked 已迁至 release
     * 路径——对标 Qt clicked 须等释放、pressed 在按压的时序，与基类
     * 抽象 pressed/clicked 语义一致）。 */
    XListWidget_itemPressed_signal(lw, row);
}

/** @brief 释放：基类 release 路径（发射抽象 clicked/activated）后按
 *         释放点行号发射 itemClicked（对标 Qt clicked 在 RELEASE
 *         发射；此前与 itemPressed 同在按压时发射，时序矛盾）。 */
static void VXListWidget_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    XListWidget* lw = (XListWidget*)self;
    XMouseEvent* me;
    XPoint pos;
    int row;
    int col;
    if (!lw) return;
    /* 基类释放路径：发射 XAbstractItemView clicked/activated 抽象
     * 信号（XListView 未覆载 release，直接落基类实现）。 */
    XClass_Parent(XListView, EXWidget_MouseReleaseEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
    if (!event || XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_RELEASE)
        return;
    me = (XMouseEvent*)event;
    if (XMouseEvent_button(me) != XMouseButton_LeftButton) return;
    pos = XMouseEvent_position(me);
    if (!XAbstractItemView_indexAt_base(&lw->m_base.m_base, pos.x, pos.y,
                                        &row, &col))
        return;
    if (row < 0 || row >= XListWidget_count(lw)) return;
    /* itemClicked 真实发射点（release 语义，与基类抽象 clicked 同次
     * 同位）。 */
    XListWidget_itemClicked_signal(lw, row);
}

/** @brief 双击：基类抽象 doubleClicked 后按行号发射
 *         itemDoubleClicked/itemActivated（双击激活语义）。 */
static void VXListWidget_mouseDoubleClickEvent(XWidget* self, XEvent* event)
{
    XListWidget* lw = (XListWidget*)self;
    XMouseEvent* me;
    XPoint pos;
    int row;
    int col;
    if (!lw) return;
    /* 基类双击路径：发射 XAbstractItemView doubleClicked 抽象信号。 */
    XClass_Parent(XListView, EXWidget_MouseDoubleClickEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
    if (!event || XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK)
        return;
    me = (XMouseEvent*)event;
    if (XMouseEvent_button(me) != XMouseButton_LeftButton) return;
    pos = XMouseEvent_position(me);
    if (!XAbstractItemView_indexAt_base(&lw->m_base.m_base, pos.x, pos.y,
                                        &row, &col))
        return;
    if (row < 0 || row >= XListWidget_count(lw)) return;
    /* itemDoubleClicked/itemActivated 真实发射点（对标 Qt 平台双击
     * 激活语义，同 XTreeWidget 约定）。 */
    XListWidget_itemDoubleClicked_signal(lw, row);
    XListWidget_itemActivated_signal(lw, row);
}

/** @brief 移动：进入新行发射 itemEntered（m_enteredRow 差分判重）。 */
static void VXListWidget_mouseMoveEvent(XWidget* self, XEvent* event)
{
    XListWidget* lw = (XListWidget*)self;
    XMouseEvent* me;
    XPoint pos;
    int row;
    int col;
    if (!lw) return;
    /* 基类移动路径：发射 XAbstractItemView entered 抽象信号。 */
    XClass_Parent(XListView, EXWidget_MouseMoveEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
    if (!event || XEvent_type(event) != XEVENT_TYPE_MOUSE_MOVE) return;
    me = (XMouseEvent*)event;
    pos = XMouseEvent_position(me);
    if (!XAbstractItemView_indexAt_base(&lw->m_base.m_base, pos.x, pos.y,
                                        &row, &col))
        return;
    if (row < 0 || row >= XListWidget_count(lw)) return;
    /* itemEntered 真实发射点：进入新行才发射（同 XTableWidget
     * cellEntered 口径；事件投递依赖窗口层移动事件派发）。 */
    if (row != lw->m_enteredRow) {
        lw->m_enteredRow = row;
        XListWidget_itemEntered_signal(lw, row);
    }
}

/** @brief 离开视口：复位 itemEntered 差分基准（不发信号）。
 *  @details 对标 Qt 6.8 QAbstractItemView::viewportEvent 的 Leave 分支
 *           （qabstractitemview.cpp:1749-1759：
 *           `d->enteredIndex = QModelIndex();`）——鼠标离开视口即把上次
 *           进入索引清成无效值，故再进入**同一行**时 checkMouseMove 的
 *           `enteredIndex != index` 成立、重新发射 entered（经 QListWidget
 *           私有 emitItemEntered 转成 itemEntered）。本库把该基准落在
 *           `m_enteredRow`，此处复位为 -2（无有效行等于该哨兵 ⇒ 下一次
 *           进入任意行都重新发射），否则再次进入同一行会被移动路径的
 *           差分判重吞掉。基类 Leave 链照旧转发（复位 XAbstractItemView
 *           悬停旁表 + XAbstractScrollArea），不重复造事件分发。 */
static void VXListWidget_leaveEvent(XWidget* self, XEvent* event)
{
    XListWidget* lw = (XListWidget*)self;
    if (!lw) return;
    if (event && XEvent_type(event) == XEVENT_TYPE_LEAVE)
        lw->m_enteredRow = -2;
    XClass_Parent(XListView, EXWidget_LeaveEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/** @brief 键盘：基类 Enter 激活/键盘搜索后对 Enter/Return 补发
 *         itemActivated（键盘激活真实发射点）。 */
static void VXListWidget_keyPressEvent(XWidget* self, XEvent* event)
{
    XListWidget* lw = (XListWidget*)self;
    int key;
    int row;
    if (!lw) return;
    /* 基类键盘路径：Enter/Return 发射抽象 activated、可打印字符转入
     * 键盘搜索。 */
    XClass_Parent(XListView, EXWidget_KeyPressEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
    if (!event || XEvent_type(event) != XEVENT_TYPE_KEY_PRESS) return;
    key = XKeyEvent_key((XKeyEvent*)event);
    if (key != XKey_Return && key != XKey_Enter) return;
    row = lw->m_base.m_base.m_currentRow;
    if (row < 0 || row >= XListWidget_count(lw)) return;
    /* itemActivated 键盘激活真实发射点（对标 QAbstractItemView
     * Enter/Return 激活语义）。 */
    XListWidget_itemActivated_signal(lw, row);
}

/* ==================== 信号（对标 QListWidget） ==================== */

void* XListWidget_currentItemChanged_signal(XListWidget* self, int current,
                                            int previous)
{
    /* 载荷 (current, previous)：有监听时经事件队列发射（载荷所有权
     * 随事件转移）；无监听直接返回信号地址作连接句柄。 */
    if (self && ((XObject*)self)->m_signalSlot) {
        XVarList* args =
            XVarList_Create(XVar(int, current), XVar(int, previous));
        if (args) {
            XObject_emitSignal((XObject*)self,
                               (size_t)XListWidget_currentItemChanged_signal,
                               args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
        }
    }
    return (void*)(size_t)XListWidget_currentItemChanged_signal;
}

void* XListWidget_itemSelectionChanged_signal(XListWidget* self)
{
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
                           (size_t)XListWidget_itemSelectionChanged_signal,
                           NULL, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    }
    return (void*)(size_t)XListWidget_itemSelectionChanged_signal;
}

void* XListWidget_currentRowChanged_signal(XListWidget* self, int current)
{
    /* 载荷单 int（对齐 Qt `currentRowChanged(int currentRow)`，
     * qlistwidget.h:242）；有监听时经事件队列发射，无监听直接返回
     * 信号地址作连接句柄。 */
    if (self && ((XObject*)self)->m_signalSlot) {
        XVarList* args = XVarList_Create(XVar(int, current));
        if (args) {
            XObject_emitSignal((XObject*)self,
                               (size_t)XListWidget_currentRowChanged_signal,
                               args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
        }
    }
    return (void*)(size_t)XListWidget_currentRowChanged_signal;
}

void* XListWidget_currentTextChanged_signal(XListWidget* self,
                                            const char* text)
{
    /* 载荷 text（UTF-8 借用指针，随事件投递；空文本收敛为 ""）。 */
    if (self && ((XObject*)self)->m_signalSlot) {
        XVarList* args;
        if (!text) text = "";
        args = XVarList_Create(XVar(const char*, text));
        if (args) {
            XObject_emitSignal(
                (XObject*)self,
                (size_t)XListWidget_currentTextChanged_signal, args, NULL,
                NULL, XEVENT_PRIORITY_NORMAL);
        }
    }
    return (void*)(size_t)XListWidget_currentTextChanged_signal;
}

void* XListWidget_itemActivated_signal(XListWidget* self, int row)
{
    xlw_emitRow(self, (size_t)XListWidget_itemActivated_signal, row);
    return (void*)(size_t)XListWidget_itemActivated_signal;
}

void* XListWidget_itemChanged_signal(XListWidget* self, int row)
{
    xlw_emitRow(self, (size_t)XListWidget_itemChanged_signal, row);
    return (void*)(size_t)XListWidget_itemChanged_signal;
}

void* XListWidget_itemClicked_signal(XListWidget* self, int row)
{
    xlw_emitRow(self, (size_t)XListWidget_itemClicked_signal, row);
    return (void*)(size_t)XListWidget_itemClicked_signal;
}

void* XListWidget_itemDoubleClicked_signal(XListWidget* self, int row)
{
    xlw_emitRow(self, (size_t)XListWidget_itemDoubleClicked_signal, row);
    return (void*)(size_t)XListWidget_itemDoubleClicked_signal;
}

void* XListWidget_itemEntered_signal(XListWidget* self, int row)
{
    xlw_emitRow(self, (size_t)XListWidget_itemEntered_signal, row);
    return (void*)(size_t)XListWidget_itemEntered_signal;
}

void* XListWidget_itemPressed_signal(XListWidget* self, int row)
{
    xlw_emitRow(self, (size_t)XListWidget_itemPressed_signal, row);
    return (void*)(size_t)XListWidget_itemPressed_signal;
}

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#endif /* XGUI_ON */
