/**
 * @file       XListView.c
 * @brief      XListView 列表视图实现（model 单列垂直渲染 + QListView
 *             状态族存取与轻量绘制联动）。
 * @details    状态族（flow/gridSize/wrapping/viewMode/resizeMode/
 *             layoutMode/movement/batchSize/uniformItemSizes/
 *             itemAlignment/selectionRectVisible/wordWrap）对标
 *             Qt 6.8 QListView 同名属性：在平铺行模型下
 *             以标量存储 + 触发重绘；其中网格高参与槽位高度、网格宽
 *             收缩条目单元、条目对齐/词换行参与文本绘制、行隐藏平行
 *             数组参与绘制与命中跳过（数组模式参照 XTreeView 行状态表）。
 *             **[P1 2026-11-22 → delegate-gate 2026-11-28] 绘制面委托
 *             分派**：paintEvent 逐可见行解析生效委托（行级 → 列级 →
 *             视图默认 → 内建缺省）并**一律**经 `XItemDelegate_paint_base`
 *             绘制条目内容（对标 Qt 6.8 QListView::paintEvent 的逐项
 *             `itemDelegateForIndex(index)->paint(...)`，qlistview.cpp:
 *             993-1078）；缺省委托（未覆写 Paint）同样被消费——
 *             paintOverridden 消费闸已拆除，本文件既有自绘（勾选框/
 *             装饰/行文本）已随之拆除，条目内容无双画。
 *             **[list-layout 2026-11-28] 段式布局引擎**：布局趟在测高
 *             （B25）之后跑几何排布（详见 xlv_runSegmentLayout 块注释）——
 *             setFlow 的 LeftToRight/TopToBottom、setWrapping 的行带折行、
 *             setViewMode 的静态/动态两套引擎自此真实影响 visualRect/
 *             indexAt/命中/滚动范围/绘制槽位（裸视图；派生宿主沿用纵向
 *             槽位几何）。有界差异登记：① TTB 非折行（缺省）保持既有
 *             像素基线（间距 0 时逐位一致）；② 基类方向键走 delta 网格步
 *             （不经 moveCursor），LTR 流的方向键为基类口径（Tab/
 *             Backtab 与 moveCursor API 已按 Qt 流分派）；③ 拖放落点的
 *             Above/Below 边距判定在基类静态助手（纵向口径），LTR 流的
 *             横向判据（QListModeViewBase::position）未接。
 * @author     XinYueC 团队
 ******************************************************************************/
#if XGUI_ON

#include "XListView.h"
#include "XListWidget.h"   /* [B 宿主消费 2026-12-03] 引擎启用判定要按虚表
                              指针识别 XListWidget 宿主（Qt QListWidget 继承
                               QListView，flow/wrapping/viewMode 引擎照常
                               生效）；XComboPopupView 不在本头、仍按名/基类
                               判据留纵向槽位几何。 */

#include "XAlgorithm.h"
#include "XMemory.h"
#include "XEvent.h"
#include "XWindowEvent.h"    /* [局部刷新 2026-11-22] XPaintEvent_rect
                              * （PAINT 区域裁剪，对齐 XTreeView 范式）。 */
#include "XPainter.h"
#include "XVarList.h"        /* [B25] 模型信号槽的载荷解包。 */
#include "XWidget_Protected.h"
#include "XItemDelegate.h"   /* [B25] 委托 SizeHint 虚槽（条目尺寸测量源）。 */
#include "XStyleOption.h"    /* [B25] XStyleOptionViewItem（测量选项）。 */
#include "XStyle.h"          /* [C3 2026-11-23] PM_SmallIconSize（iconSize 缺省盒）。 */

#if XWIDGET_ON && XTABLEWIDGET_ON

#define XLISTVIEW_DEFAULT_ROW_H 24
#define XLISTVIEW_DEFAULT_BATCH_SIZE 100

/* role 渲染消费常量（对标 QStyledItemDelegate::paint 的条目布局子集，
 * 勾选框/装饰与文本的间距，像素）。 */
#define XLV_ROLE_CHECK_BOX 12
#define XLV_ROLE_CONTENT_GAP 4

static void VXListView_deinit(XListView* self);
/* 〔2026-11-21〕reset 虚槽覆写（定义在后段，虚表注册处在前）。 */
static void VXListView_reset(XListView* self);
/* 〔2026-11-22〕doItemsLayout 虚槽覆写（定义在后段，虚表注册处在前）。 */
static void VXListView_doItemsLayout(XAbstractItemView* view);
static void VXListView_paintEvent(XWidget* self, XEvent* event);
static void VXListView_scrollContentsBy(XAbstractScrollArea* area, int dx,
                                        int dy);
/* [B25] 尺寸缓存失效：模型数据变化（按行置脏）/ 结构变化（全量置脏）。 */
static void VXListView_setModel(XAbstractItemView* view,
                                XAbstractItemModel* model);
static void xlv_dataChangedSlot(XObject* receiver, XVarList* args);
static void xlv_modelStructureSlot(XObject* receiver, XVarList* args);
/* 〔2026-11-26 批式续跑〕timerEvent 覆写（定义在后段，虚表注册处在前）。 */
static void VXListView_timerEvent(XObject* object, XTimerEvent* event);
/* [list-layout 2026-11-28] 行高消费（定义在后段；段式排布引擎先用到）。 */
static int xlv_rowHeightAt(XListView* self, int row);
/* 〔2026-11-26 橡皮筋选择〕鼠标三件 + setSelection 覆写（定义在后段）。 */
static void VXListView_mousePressEvent(XWidget* self, XEvent* event);
static void VXListView_mouseMoveEvent(XWidget* self, XEvent* event);
static void VXListView_mouseReleaseEvent(XWidget* self, XEvent* event);
#if XWINDOWEVENT_ON
/* 〔2026-11-26 InternalMove 重排〕dropEvent 覆写（对标 QListView::dropEvent
 * 的 moveRows 行重排分支，qlistview.cpp:886-951；派生宿主 XListWidget 一律
 * 回落基类 dropMimeData 插入路径）。定义在 moveCursor 覆写之后。 */
static void VXListView_dropEvent(XWidget* self, XEvent* event);
/* [SP-09b 2026-12-06] 图标模式拖放摆位：dragMove 记录位置、drop 落位。
 * [SP-09b 复审 2026-12-06] ①拖动会话态 m_dragPosValid 必须在**全部**会话
 * 边界收口（mousePress 重播种 / dragLeave 作废 / drop 各出口清零），否则
 * 残留起点使下一次放置按错误 delta 落位；②起点播种移到 mousePress
 * （Qt pressedPosition 同点位，qabstractitemview.cpp:1829-1834），
 * 「m_dragPressX/Y <0 = 未播种」哨兵是死分支（基类 init 置 0，
 * XAbstractItemView.c:764-765，全仓无负值写点）；③dragMove 先走基类
 * 再记坐标——不短路指示线/动作解析/边缘自动滚动（XAbstractItemView.c:
 * 6441-6443）。 */
static void VXListView_dragMoveEvent(XWidget* self, XEvent* event);
static void VXListView_dragLeaveEvent(XWidget* self, XEvent* event);
static bool xlv_iconDragActive(const XListView* lv);
static bool xlv_iconDropInternalSource(const XListView* lv,
                                       const XDropEvent* drop);
static bool xlv_iconDropReposition(XListView* lv, XDropEvent* drop);
#endif /* XWINDOWEVENT_ON */
static void VXListView_setSelection(XAbstractItemView* view, int x, int y,
                                    int w, int h, int command);
/* 〔2026-11-26 橡皮筋选择〕绘制门禁判定（定义在后段，paintEvent 处先声明）。 */
static bool xlv_bandAllowed(const XListView* lv);
/* 〔2026-11-28 view-root〕setRootIndex 覆写（QListView::setRootIndex 的
   列夹紧 + 隐藏行清两步，qlistview.cpp:655-662；定义在后段，虚表注册处
   在前 ⇒ 先声明）。 */
static void VXListView_setRootIndex(XAbstractItemView* view, int row, int col);

/** @brief 查询模型行数（无模型返回 0）。
 *  @details 〔2026-11-28 view-root〕**根真消费**：返回**根下有效行数**
 *           （Qt QListView 全部枚举以 d->root 为父——rowCount(d->root)/
 *           index(r,d->column,d->root)，qlistview.cpp:1147/1162 等）。
 *           根无效 = 模型顶层行数（既有口径零漂移）；根有效 = 根级节点的
 *           子节点数（平铺模型根 = 叶 ⇒ 0 ⇒ 视图空，Qt 平面模型同款）。 */
static int xlv_modelRows(const XListView* self)
{
    if (!self) return 0;
    return XAbstractItemView_rootRowCount(&self->m_base);
}

/** @brief 查询有效行高（<=0 回退默认 24）。 */
static int xlv_effectiveRowHeight(const XListView* self)
{
    if (!self || self->m_rowHeight <= 0) return XLISTVIEW_DEFAULT_ROW_H;
    return self->m_rowHeight;
}

/** @brief 查询绘制/命中槽位高度（网格高启用时取与行高的较大值）。 */
static int xlv_slotHeight(const XListView* self)
{
    int rh = xlv_effectiveRowHeight(self);
    if (self && self->m_gridHeight > rh) return self->m_gridHeight;
    return rh;
}

/** @brief 查询条目单元宽度（网格宽启用且小于视口时收缩单元）。 */
static int xlv_slotWidth(const XListView* self, int viewportWidth)
{
    if (self && self->m_gridWidth > 0 && self->m_gridWidth < viewportWidth)
        return self->m_gridWidth;
    return viewportWidth;
}

/**
 * @brief 行隐藏状态表与模型行数同步（扩容新增行默认可见）。
 * @param self 目标视图。
 * @param count 目标长度（<0 视为 0）。
 * @note 同步入口：setRowHidden/isRowHidden 访问前、命中测试与绘制前；
 *       deinit 全路径另行释放数组（参照 XTreeView 行状态数组模式）。
 */
static void xlv_syncRowStates(XListView* self, int count)
{
    int old;
    if (!self) return;
    if (count < 0) count = 0;
    old = self->m_rowStateCount;
    if (count == old) return;
    if (count <= 0) {
        if (self->m_rowHidden) {
            XFree_System(self->m_rowHidden);
            self->m_rowHidden = NULL;
        }
        self->m_rowStateCount = 0;
        return;
    }
    {
        /* 失败时 realloc 原块保持有效：先接临时指针再回写，保旧表防 OOM 泄漏。 */
        bool* grown = (bool*)XRealloc_System(
            self->m_rowHidden, sizeof(bool) * (size_t)count);
        if (!grown) return;
        self->m_rowHidden = grown;
        if (count > old)
            XMemset(self->m_rowHidden + old, 0,
                    sizeof(bool) * (size_t)(count - old));
        self->m_rowStateCount = count;
    }
}

/** @brief 行隐藏状态表与模型行数同步入口（行数=模型行数）。 */
static void xlv_refreshRowStates(XListView* self)
{ xlv_syncRowStates(self, xlv_modelRows(self)); }

/** @brief 查询行是否隐藏（越界、未同步或对象无效默认可见）。 */
static bool xlv_rowIsHidden(const XListView* self, int row)
{
    if (!self || !self->m_rowHidden || row < 0
        || row >= self->m_rowStateCount)
        return false;
    return self->m_rowHidden[row];
}

/* ==================== [B25] 统一条目尺寸 / 批式布局 ====================
 * Qt 6.8.3 原文依据（/home/xinyue/Qt-src/6.8.3/.../qlistview.cpp）：
 * - setUniformItemSizes（:1659-1662）只置位；消费在
 *   QListViewPrivate::itemSize（:1915-1930）：uniformItemSizes 为真时走
 *   **cachedItemSize**（缓存的统一尺寸——原文注释「the last item is
 *   probably the largest, so we use its size」：取**末行**的
 *   delegate->sizeHint），否则逐项 delegate->sizeHint；缓存随布局重建
 *   失效（QListViewPrivate::clear，:1790-1794）。另见 :2493（itemsLayout
 *   用 cachedItemSize）与 :3488（viewportSizeHint 用缓存高 × 行数）。
 * - setBatchSize（:362-370）**拒绝非正值**（qWarning + 保持原值）；批量
 *   是**每次布局趟处理的项数**（QListView::doItemsLayout，:1547-1566：
 *   SinglePass 一趟 doItemsLayout(rowCount) 全量；Batched 每趟
 *   doItemsLayout(batchSize)，未完则 batchLayoutTimer 连跑，:817-825）。
 *
 * 本机 Qt 6.8.0 offscreen 探针（/tmp/lvprobe/probe.cpp、probe2.cpp，
 * 2026-11-21 实测）：
 * - 委托 sizeHint 按行返回 (20, 15+5*row)：uniform=false 时四项高
 *   15/20/25/30；uniform=true 时四项**全为 30**（= 末项尺寸）。
 * - 末项最小的一组（40/35/30/25）：uniform=true 时四项**全为 25**
 *   ⇒ 缓存取**末项**而非最大项（任务书「各可见项最大尺寸」措辞与 Qt
 *   原文不符，按 Qt 取末项，见 openNotes）。
 * - setBatchSize(0)/(-5) → qWarning「Invalid batchSize」且值保持不变。
 * ===================================================================== */

/** @brief 裸 XListView 判定（派生宿主自绘槽位几何不做委托测高）。
 *  @details 同 XTreeView 的 xtv_isBareTreeView 先例（XTreeView.c:677）：
 *           XListWidget 自带槽位几何（xlw_slotHeight）与自绘，基类测高
 *           只服务裸 XListView；两套几何混用会点击错行（同 XTableView
 *           的 xtv_isBareTableView 先例）。虚表指针是类型判定的事实源。
 */
static bool xlv_isBareListView(const XListView* self)
{
    if (!self) return false;
    return XClassGetVtable((XClass*)self) == XListView_class_init();
}

/** @brief 段式布局引擎是否在**本对象**上启用（Qt 6.8 对拍 2026-12-03）。
 *  @details 〔B 宿主消费〕Qt 的 `QListWidget` **继承** `QListView::visualRect/
 *           indexAt`，flow/wrapping/viewMode 经同一布局引擎生效——本机
 *           Qt6.8.0 offscreen 探针（/tmp/xlwprobe/probe.cpp，2026-12-03
 *           实测）：QListWidget 设 setFlow(LeftToRight)+setWrapping(true)+
 *           setViewMode(IconMode) 后 `visualItemRect` 为 x=0/18/36、y=0
 *           （横向排布），`itemAt(99,30)==nullptr`（x 域命中生效）。
 *           故本库**派生宿主 XListWidget 也走引擎矩形表**；裸 XListView
 *           照旧。另一派生宿主 XComboPopupView（组合框弹层）无
 *           QListView 对应物、且逐行几何由 popupItemHeight
 *           独立算（XComboBox.c xcomboPopupView_rowAtY），仍留纵向槽位
 *           几何（首项/分隔条口径不变）——按 vtable 指针分型：
 *           XListWidget 的 class_init vtable 是唯一额外放行项。
 *  @note   虚表指针稳定（class_init 内 static 缓存，XClass.h:100），
 *           不用类名字符串（名称宏可被 XCLASS_VTABLE_NAME_ON=0 编掉）。
 */
static bool xlv_engineEnabled(const XListView* self)
{
    if (!self) return false;
    if (xlv_isBareListView(self)) return true;
    return XClassGetVtable((XClass*)self) == XListWidget_class_init();
}

/* ==================== [批式续跑 2026-11-26] batchLayoutTimer ====================
 * 对标 Qt 6.8.3 QListView::timerEvent 的 batchLayoutTimer 分支
 * （qlistview.cpp:815-826，逐行原文）：
 * ```
 * void QListView::timerEvent(QTimerEvent *e)
 * {
 *     Q_D(QListView);
 *     if (e->timerId() == d->batchLayoutTimer.timerId()) {   // :818
 *         if (d->doItemsLayout(d->batchSize)) {              // :819 done?
 *             d->batchLayoutTimer.stop();                    // :820
 *             updateGeometries();                            // :821
 *             d->viewport->update();                         // :822
 *         }
 *     }
 *     QAbstractItemView::timerEvent(e);                      // :825
 * }
 * ```
 * 注意 `stop()`/`updateGeometries()`/`viewport()->update()` 三行**都在
 * `if (doItemsLayout(batchSize))` 里面**——只有跑完那一趟才停表 + 几何
 * 收口 + 重绘；未完的趟什么都不做（表本身是 0ms 重复定时器，自己会
 * 再到期）。
 * 本库此前以「下一次布局触发（绘制/命中/visualRect）」代替定时器 ⇒
 * **无后续触发时余下批次永不测量**（例：10 行 + Batched + batchSize=2
 * 只测首 2 行）。现补真定时器：布局趟未到行尾即起表，到期自校验 id →
 * 再跑一批（**中间批不写滚动范围**；Qt 的 updateGeometries 在
 * `if (doItemsLayout(batchSize))` 里面，qlistview.cpp:819-823）；跑完即
 * 注销（单发语义——本框架
 * XObject_startTimer 注册的是重复型，故「到期即 kill + 未完重起」），
 * **跑完那一趟才同步滚动范围 + 补一次视口重绘**（:821-822 的
 * `updateGeometries(); d->viewport->update();`——此前跑完只同步滚动范围，
 * 不安排重绘 ⇒ 本趟定型的新行高静置时不上屏；[L4731 2026-12-03] 起中间
 * 批也不再多写范围）。
 * ===================================================================== */

/** @brief 停批式布局续跑定时器（幂等；id 无效零操作）。 */
static void xlv_batchTimerStop(XListView* self)
{
    if (!self || self->m_batchTimerId == XTIMER_INVALID_ID) return;
    XObject_killTimer((XObject*)self, self->m_batchTimerId);
    self->m_batchTimerId = XTIMER_INVALID_ID;
}

/** @brief 按「批式布局是否未完」同步续跑定时器（未完起表 / 已完成停表）。
 *  @details Qt 的判定在 doItemsLayout 里：`Batched 且
 *           `!batchLayoutTimer.isActive()` ⇒ `if (!doItemsLayout(batchSize))
 *           timer.start(0)`（qlistview.cpp:819-822）——表的「未完」=
 *           游标未到行尾；已挂表不重起（Qt isActive 闸）。
 */
static void xlv_batchTimerSync(XListView* self)
{
    int rows;
    if (!self) return;
    rows = xlv_modelRows(self);
    if (!xlv_engineEnabled(self) ||
        self->m_layoutMode != XListViewLayoutMode_Batched ||
        rows <= 0 || self->m_layoutCursor >= rows) {
        xlv_batchTimerStop(self);
        return;
    }
    if (self->m_batchTimerId != XTIMER_INVALID_ID) return; /* 在途：不重起 */
    /* Qt `batchLayoutTimer.start(0, this)`：0 毫秒 = 尽快触发。本框架
     * XObject_startTimer 的 0 是合法值（映射到 1ns，XObject.c:977-978；
     * XObject.h:449-461 文档同），用 PreciseTimer 保持「下一轮立即续跑」；
     * 旧实现写 1ms+Coarse 会让每批至少多等一个粗计时器粒度（可到数百
     * ms），与 Qt 的批式吞吐语义不同（2026-11-26 R 批终审）。 */
    self->m_batchTimerId = XObject_startTimer((XObject*)self, 0,
                                              XTimerType_PreciseTimer);
}

/** @brief 委托签名（视图级/默认/行级/列级委托指针；FNV 口径同
 *         xtv_delegateSignature，XTreeView.c:432-459）。
 *  @note  视图的 setItemDelegate* 无信号，只能靠签名发现变化；超过
 *         64 项只按长度参与（与本框架既有用法一致）。
 */
static uint32_t xlv_delegateSignature(const XListView* self)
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

/** @brief 布局生成号（结构代数 + 字体/视图宽 + 视图高[Adjust] + 行高/
 *         网格高/均匀标志/委托签名）：任一影响条目尺寸的输入变化即令尺寸
 *         缓存作废（对标 Qt QListViewPrivate::clear 在布局重建时清
 *         cachedItemSize，qlistview.cpp:1790-1794）。
 *  @details **视图高仅在 Adjust 模式计入**：对标 Qt QListView::resizeEvent
 *           （qlistview.cpp:831-854）原文
 *           `state()==NoState && d->resizeMode==Adjust && flowDimensionChanged`
 *           ⇒ 延迟重排；XGui 为同步布局（无延迟定时器），改由生成号把它
 *           折算成「下一次布局触发必重跑一趟」。流方向恒为 TopToBottom
 *           （XListView 单列纵向渲染，绘制/命中不分支 m_flow），故流维即
 *           视口高；Fixed 模式不计高 ⇒ 纯高度变化不重排（同 Qt Fixed）。
 *  @note  非 0 恒真（0 留作「永不命中」哨兵）。
 */
static uint32_t xlv_layoutGen(const XListView* self)
{
    const XFont* f;
    uint32_t g;
    if (!self) return 0x9E3779B9u;
    f = &((const XWidget*)self)->m_font;
    g = self->m_layoutEpoch + 1u;
    g = (g ^ (uint32_t)(unsigned)f->m_pixelSize) * 16777619u;
    g = (g ^ (uint32_t)(uintptr_t)f->m_family) * 16777619u;
    g = (g ^ (uint32_t)(int)(f->m_pointSizeF * 100.0)) * 16777619u;
    g = (g ^ (uint32_t)f->m_weight) * 16777619u;
    g = (g ^ (uint32_t)XWidget_width((const XWidget*)self)) * 16777619u;
    /* [state-only 复核] Adjust 才是真消费端：纯高度 resize 也令缓存作废。 */
    if (self->m_resizeMode == XListViewResizeMode_Adjust)
        g = (g ^ (uint32_t)XWidget_height((const XWidget*)self)) * 16777619u;
    g = (g ^ (uint32_t)(unsigned)self->m_rowHeight) * 16777619u;
    g = (g ^ (uint32_t)(unsigned)self->m_gridHeight) * 16777619u;
    /* [list-layout 2026-11-28] 网格宽/流向/折行/视图模式纳入生成号：
     * 任一变化都改变段式排布的步进与折行边界（且测宽缓存按行签 +
     * 生成号命中，模式切换必须令逐行缓存全量作废，否则旧模式的宽度
     * 缓存会污染新模式）。 */
    g = (g ^ (uint32_t)(unsigned)self->m_gridWidth) * 16777619u;
    g = (g ^ (uint32_t)(unsigned)self->m_spacing) * 16777619u;
    g = (g ^ (uint32_t)(unsigned)self->m_modelColumn) * 16777619u;
    g = (g ^ (uint32_t)self->m_uniformItemSizes) * 16777619u;
    g = (g ^ (uint32_t)(unsigned)self->m_flow) * 16777619u;
    g = (g ^ (uint32_t)(unsigned)self->m_wrapping) * 16777619u;
    g = (g ^ (uint32_t)(unsigned)self->m_viewMode) * 16777619u;
    g ^= xlv_delegateSignature(self);
    return g ? g : 0x9E3779B9u;
}

/** @brief 行内容签名（文本指针 + role 指针/值）。
 *  @details 模型改数据后行高缓存失效的**二级防御**（参照
 *           xtv_rowRoleSignature，XTreeView.c:527-553）。文本取
 *           XAbstractItemModel_data_2 的 UTF-8 缓冲指针。
 *  @note   该指针**不保证**随内容改写而变：setData 新建 XString，分配器
 *           可能复用同一地址 ⇒ 指针签名可能不变（复核意见 ②）。故正确性
 *           实际依赖**信号置脏**——dataChanged（按行，xlv_invalidateRows）
 *           与 rowsInserted/rowsRemoved/modelReset（结构，xlv_invalidateAll
 *           → epoch++ → 生成号变 → 缓存全量作废）。本签名只在「模型改了
 *           内容但没发信号」时兜底，不承担正确性。
 */
static uint32_t xlv_rowSig(const XListView* self, int row)
{
    const XAbstractItemView* view;
    XAbstractItemModel* model;
    const char* text;
    uint32_t s = 2166136261u;
    if (!self) return 0x27D4EB2Fu;
    view = &self->m_base;
    model = view->m_model;
    /* 〔SP-03〕可见行经根→子行助手取节点索引后再取文本（不再读平面格）。 */
    text = model ? XAbstractItemView_itemText(view, row, self->m_modelColumn,
                                              XItemDataRole_DisplayRole)
                 : NULL;
    s = (s ^ (uint32_t)(uintptr_t)text) * 16777619u;
    s = (s ^ (uint32_t)(uintptr_t)XAbstractItemView_itemFont(
                   view, row, self->m_modelColumn)) * 16777619u;
    s = (s ^ (uint32_t)(uintptr_t)XAbstractItemView_itemDecoration(
                   view, row, self->m_modelColumn)) * 16777619u;
    s = (s ^ (uint32_t)(unsigned)(
                   XAbstractItemView_itemCheckState(view, row,
                                                   self->m_modelColumn) + 2)) *
        16777619u;
    s = (s ^ (uint32_t)XAbstractItemView_itemTextAlignment(
                   view, row, self->m_modelColumn)) * 16777619u;
    return s ? s : 0x27D4EB2Fu;
}

/** @brief 逐行测高缓存按行扩容（倍增；新增槽位高度 0、生成号 0=无效）。
 *  @note  行高用 int16_t 计数：超过 32767 行不建缓存，测高退化为统一
 *         槽位高（不溢出/不误截断）。
 */
static bool xlv_autoHeightsEnsure(XListView* self, int need)
{
    int cap;
    int oldCap;
    if (!self) return false;
    if (need < 0) need = 0;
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

/** @brief 生效委托是否**覆写**了 SizeHint 虚槽（对标
 *         XItemDelegate_paintOverridden 的判定法，XItemDelegate.c:806-820：
 *         比对虚表槽与缺省 XItemDelegate 表的同名槽）。
 *  @details 逐项测高（非 uniform）路径只有**自定义委托覆写 SizeHint**
 *           时委托才参与：缺省委托（未覆写）不干预视图既有槽位几何 ⇒
 *           行高零漂移（视图的 setRowHeight 口径保持不变）。
 *           〔uniform 2026-11-30 残差①闭合〕**uniform 模式**缺省委托
 *           同样参与测高：Qt QListViewPrivate::itemSize（qlistview.cpp:
 *           1915-1931）两条分支都走 delegate->sizeHint、无覆写检查 ⇒
 *           缺省 QStyledItemDelegate 的尺寸意见也进 cachedItemSize
 *           （槽位**下限**口径不变——意见 ≤ 槽位高时仍按下限绘制）。
 *           宽轴（xlv_measureRowWidth）**不接**本旁路：缺省 sizeHint 宽
 *           按映射③报**内容宽**（不含边距，XItemDelegate.c 缺省槽
 *           @note ③），直接采用会与逐项路径的文本兜底宽「自然宽 + 8」
 *           差 8px ⇒ 宽轴维持覆写门槛（缺省宽度继续走文本兜底）。
 */
static bool xlv_delegateOverridesSizeHint(const XItemDelegate* delegate)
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

/* [list-layout 2026-11-28] 条目宽度测量族：流向 LeftToRight / 折行 /
 * IconMode 的流维是**宽度**（Qt doStaticLayout 逐行取
 * `hint.width() + spacing` 作步进，qlistview.cpp:2638-2646）⇒ 引擎需要
 * 逐行条目宽。三个来源（宽轴门槛＝覆写检查，**不接**测高的 uniform
 * 旁路——见 xlv_measureRowWidth 注）：
 * ① 委托覆写 SizeHint ⇒ 取 sizeHint 宽（Qt 逐行 delegate->sizeHint）；
 * ② uniformItemSizes ⇒ 末行测量值缓存（Qt cachedItemSize，同测高口径）；
 * ③ 缺省委托 ⇒ **文本自然宽 + 8**（对齐 Qt 缺省委托的「文本宽 + 左右
 *    内边距」形状；8 = 本框架文本绘制的左右 4px 内缩对，与
 *    XItemDelegate_drawText 的 availW 内缩口径同源）。 */

/** @brief 查询布局引擎是否需要逐行条目宽（TTB 非折行不需要：条目占满
 *         行带，宽度不参与几何 ⇒ 零测宽成本，既有像素基线零漂移）。 */
static bool xlv_engineWantWidth(const XListView* self)
{
    if (!self) return false;
    if (self->m_viewMode == XListViewViewMode_IconMode) return true;
    if (self->m_flow == XListViewFlow_LeftToRight) return true;
    return self->m_wrapping != 0;
}

/** @brief 行文本（借用；无模型/越界返回 NULL）。
 *  @details 〔view-root〕越界界 = 根下有效行数。〔2026-12-05 SP-03〕数据
 *           通道经 XAbstractItemView_indexForRow 把可见行解析成根下子
 *           索引，再按 internalId 读节点数据（根下子行号不与顶层重合时
 *           不再读同号平面格）。 */
static const char* xlv_rowText(const XListView* self, int row)
{
    const XString* s;
    if (!self || !self->m_base.m_model || row < 0
        || row >= xlv_modelRows(self))
        return NULL;
    s = XAbstractItemView_itemDataAt(&self->m_base, row, self->m_modelColumn,
                                     XItemDataRole_DisplayRole);
    return s ? XString_toUtf8(s) : "";
}

/** @brief 行量测字体（条目 FontRole 优先，回退视图字体副本；副本由
 *         调用方按需持有并在趟末 XClassDeinit——同 xlv_measureRowHeight
 *         的字体口径）。 */
static const XFont* xlv_rowMeasureFont(const XListView* self, int row,
                                       XFont* viewFont, bool* viewFontReady)
{
    const XFont* f = XAbstractItemView_itemFont(&self->m_base, row,
                                                self->m_modelColumn);
    if (f) return f;
    if (!*viewFontReady) {
        *viewFont = XWidget_font((const XWidget*)self);
        *viewFontReady = true;
    }
    return viewFont;
}

/** @brief 文本兜底条目宽（UTF-8 自然宽 + 左右内缩对 8px + 勾选框/装饰
 *         占位——空文本也占 8px，与绘制路径的省略预算同源）。
 *  @details 占位与缺省 Paint 的装饰占位同源：勾选框
 *           （CheckStateRole）= 框 12 + 右间距 4；装饰（DecorationRole）
 *           = iconSize 盒宽（缺省 PM_SmallIconSize，显式 0 轴不占位）
 *           + 间距。漏算装饰会把「图标 + 文本」条目（如文件对话框列表）
 *           的单元压窄 20px，文本被省略截短。 */
static int xlv_textRowWidth(const XListView* self, int row,
                            XFont* viewFont, bool* viewFontReady)
{
    const char* text = xlv_rowText(self, row);
    const XFont* f = xlv_rowMeasureFont(self, row, viewFont, viewFontReady);
    int w = text ? XPainter_textWidth(f, text) : 0;
    w += 8;
    if (XAbstractItemView_itemCheckState(&self->m_base, row,
                                         self->m_modelColumn) >= 0)
        w += XLV_ROLE_CHECK_BOX + XLV_ROLE_CONTENT_GAP;
    if (XAbstractItemView_itemDecoration(&self->m_base, row,
                                         self->m_modelColumn)) {
        int iw = -1;
        XSize icon = XAbstractItemView_iconSize(&self->m_base);
        iw = icon.width;
        if (iw < 0) {
#if XSTYLE_ON
            XStyle* style = XWidget_style((const XWidget*)self);
            iw = style ? XStyle_pixelMetric_base(style,
                                                XStylePM_SmallIconSize,
                                                NULL) : 16;
#else
            iw = 16;
#endif
        }
        if (iw > 0) w += iw + XLV_ROLE_CONTENT_GAP;
    }
    return w;
}

/** @brief 委托测高（对标 Qt QListViewPrivate::itemSize → delegate->
 *         sizeHint 的高度；0 = 委托无意见 ⇒ 调用方回落统一槽位高）。
 *  @param self 目标视图（非 NULL，模型已挂）。
 *  @param row  行号（调用方保证在模型范围内）。
 *  @param viewFont 视图字体（借用；条目未设 FontRole 时的量测凭据）。
 *  @return 条目高（像素；<=0 表示无测量）。
 */
static int xlv_measureRowHeight(XListView* self, int row,
                                const XFont* viewFont)
{
    XAbstractItemView* view;
    XAbstractItemModel* model;
    XStyleOptionViewItem opt;
    XItemDelegate* d;
    XSize sh;
    const char* text;
    int h;
    if (!self || row < 0) return 0;
    view = &self->m_base;
    model = view->m_model;
    /* 〔view-root〕测高行界 = 根下有效行数。 */
    if (!model || row >= xlv_modelRows(self)) return 0;
    d = XAbstractItemView_resolveDelegate(view, row, self->m_modelColumn);
    /* 缺省委托（未覆写 SizeHint）不参与测算 ⇒ 视图槽位行高零漂移；
     * 〔uniform 2026-11-30 残差①闭合〕uniform 模式例外：Qt itemSize 无
     * 覆写检查，缺省意见也进 cachedItemSize（qlistview.cpp:1915-1931）
     * ⇒ 缺省委托同样参与测高（下限口径不变）。 */
    if (!self->m_uniformItemSizes && !xlv_delegateOverridesSizeHint(d))
        return 0;
    /* 〔SP-03〕可见行 → 根下子索引后取文本（不再读平面格）。 */
    text = XAbstractItemView_itemText(view, row, self->m_modelColumn,
                                      XItemDataRole_DisplayRole);
    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
    opt.m_base.m_rect = (XRect){ 0, 0,
                                 xlv_slotWidth(self, XWidget_width(
                                     (const XWidget*)self)),
                                 xlv_slotHeight(self) };
    opt.m_text = text;
    opt.m_font = XAbstractItemView_itemFont(view, row, self->m_modelColumn);
    if (!opt.m_font) opt.m_font = viewFont;
    opt.m_displayAlignment = (uint32_t)XAbstractItemView_itemTextAlignment(
        view, row, self->m_modelColumn);
    opt.m_textElideMode = (uint8_t)XAbstractItemView_textElideMode(view);
    sh = XItemDelegate_sizeHint_base(d, &opt, view, row,
                                     self->m_modelColumn);
    h = (int)sh.height;
    return h > 0 ? h : 0;
}

/** @brief 委托测宽（只认**覆写了 SizeHint 虚槽**的委托；
 *         <=0 = 委托无意见/意见无效 ⇒ 调用方回落文本兜底宽）。
 *  @details 宽轴**不接**测高的 uniform 旁路（〔uniform 2026-11-30 残差①
 *           闭合〕只落高轴）：缺省 sizeHint 宽按映射③报**内容宽**（不含
 *           样式边距，XItemDelegate.c 缺省槽 @note ③），直接采用会与
 *           逐项路径的文本兜底宽「自然宽 + 8」差 8px ⇒ uniform 与逐项
 *           两模式内不一致；文本兜底宽（③）才是 Qt「文本宽 + 左右内边距」
 *           的同量级形状，uniform 的 cachedItemSize 宽经回落仍取**末行**
 *           兜底值（xlv_layoutUniform），缺省委托的宽度意见不缺席。 */
static int xlv_measureRowWidth(XListView* self, int row,
                               const XFont* viewFont)
{
    XAbstractItemView* view;
    XAbstractItemModel* model;
    XStyleOptionViewItem opt;
    XItemDelegate* d;
    XSize sh;
    const char* text;
    int w;
    if (!self || row < 0) return 0;
    view = &self->m_base;
    model = view->m_model;
    /* 〔view-root〕测宽行界 = 根下有效行数。 */
    if (!model || row >= xlv_modelRows(self)) return 0;
    d = XAbstractItemView_resolveDelegate(view, row, self->m_modelColumn);
    /* 缺省委托（未覆写 SizeHint）不参与测算 ⇒ 文本兜底宽（宽轴不接
     * uniform 旁路，见本函数 @details）。 */
    if (!xlv_delegateOverridesSizeHint(d)) return 0;
    /* 〔SP-03〕可见行 → 根下子索引后取文本（不再读平面格）。 */
    text = XAbstractItemView_itemText(view, row, self->m_modelColumn,
                                      XItemDataRole_DisplayRole);
    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
    opt.m_base.m_rect = (XRect){ 0, 0,
                                 xlv_slotWidth(self, XWidget_width(
                                     (const XWidget*)self)),
                                 xlv_slotHeight(self) };
    opt.m_text = text;
    opt.m_font = XAbstractItemView_itemFont(view, row, self->m_modelColumn);
    if (!opt.m_font) opt.m_font = viewFont;
    opt.m_displayAlignment = (uint32_t)XAbstractItemView_itemTextAlignment(
        view, row, self->m_modelColumn);
    opt.m_textElideMode = (uint8_t)XAbstractItemView_textElideMode(view);
    sh = XItemDelegate_sizeHint_base(d, &opt, view, row,
                                     self->m_modelColumn);
    w = (int)sh.width;
    return w > 0 ? w : 0;
}

/** @brief 置脏逐行测高缓存（区间；0 = 永不命中哨兵）。
 *  @param self 目标视图。
 *  @param r1   起始行（含）。
 *  @param r2   结束行（含）。
 */
static void xlv_invalidateRows(XListView* self, int r1, int r2)
{
    int i;
    int last;
    if (!self) return;
    if (self->m_autoHeights && self->m_autoStamps) {
        last = self->m_autoHeightCount - 1;
        if (r1 < 0) r1 = 0;
        if (r2 > last) r2 = last;
        for (i = r1; i <= r2; ++i) self->m_autoStamps[i] = 0;
    }
    /* 统一尺寸取**末项**测量值 ⇒ 任何行变更都令统一高重算（一次测量）。 */
    self->m_uniformHeight = 0;
    self->m_uniformWidth = 0;
    self->m_uniformStamp = 0;
    self->m_layoutDirty = 1;
    self->m_layoutCursor = 0;
}

/** @brief 置脏全部测高缓存（模型结构变化：行增删/重置/换模型）。 */
static void xlv_invalidateAll(XListView* self)
{
    if (!self) return;
    ++self->m_layoutEpoch;      /* 结构代数 +1 ⇒ 生成号变化 ⇒ 全量作废 */
    self->m_layoutDirty = 1;
    self->m_layoutCursor = 0;
}

/**
 * @brief 可见行数（模型行数 − 隐藏行数）——**内容高与滚动范围按它算**。
 * @details 对标 Qt QListView：隐藏行的 flowPosition **零占高**
 *          （qlistview.cpp:2604-2606 `flowPositions.append(flowPosition)`
 *          之后 flowPosition 不前进，:2646-2651）⇒ contentsSize 收缩。
 *          本库此前内容高一律按 `模型行数 × 槽位高` 算 ⇒ 隐藏一行后
 *          滚动范围不变、**末尾多出一段空白**（矩阵该行记为缺口）。
 * @note    O(行数) 扫描，只在布局趟/setRowHidden 调用，不进入逐帧路径。
 */
static int xlv_visibleRows(const XListView* self)
{
    int rows;
    int i;
    int n = 0;
    if (!self) return 0;
    rows = xlv_modelRows(self);
    for (i = 0; i < rows; ++i)
        if (!xlv_rowIsHidden(self, i)) ++n;
    return n;
}

/** @brief 统一条目尺寸布局趟（uniformItemSizes=true）。
 *  @details 对标 Qt cachedItemSize：**末行**的委托测高作为全体条目的
 *           统一尺寸（原文注释「the last item is probably the largest,
 *           so we use its size」，qlistview.cpp:1922-1926）；测量一次
 *           缓存复用（生成号失配即重测）。[list-layout] 统一**宽**同源：
 *           引擎需要宽度（LTR/折行/IconMode）时一并取末行测量值
 *           （Qt cachedItemSize 是完整 QSize，宽高同源）。
 */
static void xlv_layoutUniform(XListView* self, int rows, int floorH)
{
    uint32_t gen = self->m_layoutGen;
    uint32_t stamp = gen ^ xlv_rowSig(self, rows - 1);
    int h = 0;
    int w = 0;
    if (stamp == 0) stamp = 0x9E3779B9u;
    if (self->m_uniformStamp != stamp) {
        XFont viewFont;
        bool viewFontReady = false;
        viewFont = XWidget_font((const XWidget*)self);
        h = xlv_measureRowHeight(self, rows - 1, &viewFont);
        if (xlv_engineWantWidth(self)) {
            w = xlv_measureRowWidth(self, rows - 1, &viewFont);
            if (w <= 0)
                w = xlv_textRowWidth(self, rows - 1, &viewFont,
                                     &viewFontReady);
        }
        XClassDeinit((XClass*)&viewFont);
        self->m_uniformHeight = h;
        self->m_uniformWidth = w;
        self->m_uniformStamp = stamp;
    } else {
        h = self->m_uniformHeight;
        w = self->m_uniformWidth;
    }
    /* 内容高按**可见行数**算（隐藏行零占高，对标 qlistview.cpp:2604-2651）。 */
    {
        int vis = xlv_visibleRows(self);
        if (h > floorH)
            self->m_contentHeight = vis * (h + self->m_spacing);
        else
            self->m_contentHeight = vis * (floorH + self->m_spacing);
    }
    self->m_layoutCursor = rows;
}

/** @brief 逐项测量布局趟（uniformItemSizes=false）。
 *  @details 逐行按委托 SizeHint 测高并缓存；**批式上限**：SinglePass 一趟
 *           全量（Qt doItemsLayout(rowCount)），Batched 每趟至多
 *           batchSize 行（Qt doItemsLayout(batchSize)），游标续跑。
 *  @note   快路径：首行测高为 0 ⇒ 委托不提供尺寸 ⇒ 全体行用统一槽位高
 *           （零逐行扫描、零缓存分配；缺省委托恒走此路 ⇒ 零回归）。
 */
static void xlv_layoutMeasured(XListView* self, int rows, int floorH)
{
    XFont viewFont;
    uint32_t gen = self->m_layoutGen;
    int limit;
    int processed = 0;
    int row;
    if (self->m_measureState == 0) {
        /* 探针：生效委托是否**覆写** SizeHint（虚表槽比对，零委托调用）
         * ——未覆写 ⇒ 委托不参与测算 ⇒ 快路径（零逐行扫描、零缓存分配）。
         * 〔uniform 2026-11-30 残差①闭合〕本趟只服务**非 uniform** 逐项
         * 测高（xlv_runLayout 分派），覆写门槛原样保留——缺省委托不干预
         * 槽位几何（行高零漂移）；uniform 模式的缺省委托参与在
         * xlv_measureRowHeight（高轴旁路）。 */
        XItemDelegate* d = XAbstractItemView_resolveDelegate(
            &self->m_base, 0, self->m_modelColumn);
        bool measurable = xlv_delegateOverridesSizeHint(d);
        self->m_measureState = measurable ? 1 : 2;
        if (!measurable) {
            self->m_contentHeight =
            xlv_visibleRows(self) * (floorH + self->m_spacing);
            self->m_layoutCursor = rows;
            return;
        }
    }
    if (self->m_measureState == 2) {
        self->m_contentHeight =
            xlv_visibleRows(self) * (floorH + self->m_spacing);
        self->m_layoutCursor = rows;
        return;
    }
    if (!xlv_autoHeightsEnsure(self, rows)) {
        /* 缓存分配失败 ⇒ 全部行回落统一槽位高（绝不破坏几何）。 */
        self->m_contentHeight =
            xlv_visibleRows(self) * (floorH + self->m_spacing);
        self->m_layoutCursor = rows;
        return;
    }
    limit = (self->m_layoutMode == XListViewLayoutMode_Batched)
                ? (int)self->m_batchSize : rows;
    if (limit <= 0) limit = rows;
    if (self->m_layoutCursor < 0) self->m_layoutCursor = 0;
    if (self->m_layoutCursor > rows) self->m_layoutCursor = rows;
    viewFont = XWidget_font((const XWidget*)self);
    for (row = self->m_layoutCursor; row < rows && processed < limit; ++row) {
        int oldH;
        int newH;
        uint32_t stamp = gen ^ xlv_rowSig(self, row);
        if (stamp == 0) stamp = 0x9E3779B9u;   /* 0 = 永不命中哨兵 */
        /* 命中缓存（生成号含行内容签名）：本行无需重测。测高为 0（委托
         * 无意见）也算命中——否则每趟都白测一遍。 */
        if (self->m_autoStamps[row] == stamp)
            continue;
        oldH = (int)self->m_autoHeights[row];
        newH = xlv_measureRowHeight(self, row, &viewFont);
        if (newH > 0x7FFF) newH = 0x7FFF;
        self->m_autoHeights[row] = (int16_t)newH;
        self->m_autoStamps[row] = stamp;
        ++processed;
        /* 内容总高增量更新：行高差（未测行以槽位高为基线）。 */
        {
            int oldEff = (oldH > 0) ? oldH : floorH;
            int newEff = (newH > 0) ? newH : floorH;
            self->m_contentHeight += (newEff - oldEff);
        }
    }
    XClassDeinit((XClass*)&viewFont);
    self->m_layoutCursor = row;
}

/* ==================== [list-layout 2026-11-28] 段式几何排布引擎 ====================
 * 对标 Qt 6.8.3 两套列表布局引擎（/home/xinyue/Qt-src/6.8.3/.../qlistview.cpp）：
 *
 * - **静态布局**（ListMode，QListModeViewBase::doStaticLayout :2563-2687）：
 *   一维 flowPositions（流维逐条目坐标）+ segmentPositions（段维逐段
 *   坐标）+ segmentStartRows 三表；折行判定（:2664-2671）：
 *   ```
 *   if (info.wrap && (flowPosition + deltaFlowPosition >= segEndPosition)) {
 *       segmentExtents.append(flowPosition);
 *       flowPosition = info.spacing + segStartPosition;
 *       segPosition += info.spacing + deltaSegPosition;
 *       segmentPositions.append(segPosition);
 *       segmentStartRows.append(row);
 *       deltaSegPosition = 0;
 *   }
 *   ```
 *   其中 segEndPosition = bounds.width()（LeftToRight）/ bounds.height()
 *   （TopToBottom），bounds = maximumViewportSize（:1802）；网格有效时
 *   info.spacing 取 0（:1855）且步进=网格维度（:2601-2606/:2622-2627），
 *   条目矩形仍取委托 sizeHint（indexToListViewItem :2477-2545）。
 *   TopToBottom 非折行的条目宽 = max(hint 宽, 视口宽 − 2×间距)
 *   （:2523-2526）；折行时条目宽 = 段宽（right − pos.x，:2511-2517）。
 *   内容尺寸收口（:2676-2686）：流维 = 末条目终点（去尾随间距）、段维 =
 *   段位 + 段内最大步进；多段时流维封顶在布局边界。
 * - **动态布局**（IconMode，QIconModeViewBase::doDynamicLayout
 *   :3127-3260）：折行判定是**严格大于**且要求段内已有条目
 *   （:3197-3199 `flowPosition + deltaFlowPosition > segEndPosition
 *   && flowPosition > segStartPosition`），segEnd 取 bounds.right()/
 *   bottom()（少 1）；段位推进**不带间距**（:3201 `segPosition +=
 *   deltaSegPosition`）；网格条目**尺寸收缩进网格**并在步进内**居中**
 *   （:3188-3190 的 qMin、:3217-3222 的 (deltaFlow - item)/2）；内容
 *   尺寸 = 全部条目的包围盒，收口时段维补一个间距（:3247-3254）。
 *   初始摆放（moved 位集为空）与静态布局同序（initDynamicLayout
 *   :3102-3126）。
 *
 * 本引擎把两套语义收敛为一趟 O(行数) 扫描，产出**逐行内容坐标矩形表**
 * （m_itemRects，模型行平行表；隐藏行全零 = 零占位，对齐 Qt 隐藏行
 * flowPosition 不前进）与内容区尺寸（m_contentHeight/m_contentWidth），
 * 供 visualRect/indexAt/绘制/滚动范围同一张表消费。既有 TTB 非折行
 * （legacyTtb）走**原槽位口径**（行带 = xlv_slotWidth、行高 = 测高/下限、
 * x = 间距），间距 0 时与历史像素基线逐位一致（零漂移）。
 * ===================================================================== */

/** @brief 逐行矩形表扩容（精确到 rows；失败保持旧表并令查询回退）。 */
static bool xlv_itemRectsEnsure(XListView* self, int rows)
{
    XRect* grown;
    if (!self) return false;
    if (rows < 0) rows = 0;
    if (rows <= self->m_itemRectCapacity) {
        self->m_itemRectCount = rows;
        return true;
    }
    grown = (XRect*)XRealloc_System(self->m_itemRects,
                                    sizeof(XRect) * (size_t)rows);
    if (!grown) {
        self->m_itemRectCount = 0;   /* OOM ⇒ 查询回退纵向累加几何 */
        return false;
    }
    self->m_itemRects = grown;
    self->m_itemRectCapacity = rows;
    self->m_itemRectCount = rows;
    return true;
}

/* ---- [SP-09 2026-12-04] 图标模式「已摆位」位表（对标 QBitArray moved） ---- */

/** @brief 位表按行数同步（扩容新位=false；收缩清零被截位，同 QBitArray::resize）。 */
static bool xlv_itemMovedEnsure(XListView* self, int rows)
{
    bool* grown;
    int i;
    if (!self) return false;
    if (rows < 0) rows = 0;
    if (rows <= self->m_itemMovedCapacity) {
        /* 收缩：清零 [rows, 旧逻辑长度) 的位（QBitArray::resize 语义）。 */
        for (i = rows; i < self->m_itemMovedCount; ++i)
            self->m_itemMoved[i] = false;
        self->m_itemMovedCount = rows;
        return true;
    }
    grown = (bool*)XRealloc_System(self->m_itemMoved,
                                   sizeof(bool) * (size_t)rows);
    if (!grown) {
        self->m_itemMovedCount = 0;
        return false;
    }
    for (i = self->m_itemMovedCapacity; i < rows; ++i) grown[i] = false;
    self->m_itemMoved = grown;
    self->m_itemMovedCapacity = rows;
    self->m_itemMovedCount = rows;
    return true;
}

/** @brief 查询某行是否已摆位（越界/无表返回 false）。 */
static bool xlv_itemMovedGet(const XListView* self, int row)
{
    return self && self->m_itemMoved && row >= 0 &&
           row < self->m_itemMovedCount && self->m_itemMoved[row];
}

/** @brief 清全部摆位标志（reset / setViewMode / setRootIndex；Qt clear() :3398）。 */
static void xlv_itemMovedClear(XListView* self)
{
    if (!self || !self->m_itemMoved) return;
    XMemset(self->m_itemMoved, 0,
            sizeof(bool) * (size_t)self->m_itemMovedCount);
}

/** @brief 布局趟内的单行条目宽（uniform 缓存 → 委托测量 → 文本兜底）。 */
static int xlv_engineRowWidth(XListView* self, int row,
                              XFont* viewFont, bool* viewFontReady)
{
    int w;
    if (self->m_uniformItemSizes) {
        w = self->m_uniformWidth;   /* xlv_layoutUniform 已按需测量 */
        if (w > 0) return w;
    } else if (self->m_measureState == 1) {
        w = xlv_measureRowWidth(self, row, viewFont);
        if (w > 0) return w;
    }
    return xlv_textRowWidth(self, row, viewFont, viewFontReady);
}

/** @brief 段式几何排布（测高趟之后跑；详见块注释）。
 *  @details 输入：流方向/折行/视图模式/网格/间距 + 测高缓存（未测行回
 *           落槽位下限）。输出：m_itemRects 逐行矩形（内容坐标）+
 *           m_contentHeight/m_contentWidth。折行边界条件与两套引擎逐值
 *           对齐（静态 >=、动态 > 且段内须已有条目）；TopToBottom 折行
 *           的段宽回填对标 indexToListViewItem 的 cellSize.setWidth
 *           （非末段 = 下一段段位 − 本段段位，末段 = 段内最大步进）。
 *  @note   OOM（矩形表扩容失败）⇒ 保留旧表/回退查询，不破坏几何。
 */
static void xlv_runSegmentLayout(XListView* self)
{
    int rows;
    int viewW;
    int viewH;
    bool gridValid;
    int gridW;
    int gridH;
    int sp;
    bool wrap;
    bool ltr;
    bool icon;
    bool legacyTtb;
    int segEnd;
    int flowPos;
    int segPos;
    int deltaSeg;
    int segCount;
    int flowMax;
    int maxRectW;
    int boundW;
    int boundH;
    int contentW;
    int contentH;
    int segFirstRow;
    bool placedAny;
    XFont viewFont;
    bool viewFontReady = false;
    int row;

    if (!self) return;
    rows = xlv_modelRows(self);
    if (!xlv_itemRectsEnsure(self, rows)) return;
    /* [SP-09] 摆位位表随行数同步（QIconModeViewBase::doDynamicLayout
     * 的 `moved.resize(items.size())`，qlistview.cpp:3158-3159）。 */
    (void)xlv_itemMovedEnsure(self, rows);
    if (rows <= 0) {
        self->m_contentHeight = 0;
        self->m_contentWidth = 0;
        return;
    }
    viewW = XWidget_width((const XWidget*)self);
    viewH = XWidget_height((const XWidget*)self);
    gridValid = (self->m_gridWidth > 0 && self->m_gridHeight > 0);
    gridW = self->m_gridWidth;
    gridH = self->m_gridHeight;
    sp = gridValid ? 0 : self->m_spacing;   /* Qt: grid 有效 ⇒ 间距取 0 */
    wrap = self->m_wrapping != 0;
    ltr = (self->m_flow == XListViewFlow_LeftToRight);
    icon = (self->m_viewMode == XListViewViewMode_IconMode);
    legacyTtb = (!icon && !ltr && !wrap);   /* 既有单列纵向基线 */
    /* 折行边界（流维）：静态 = bounds 宽/高；动态 = bounds.right/bottom。 */
    if (ltr) segEnd = icon ? viewW - 1 : viewW;
    else     segEnd = icon ? viewH - 1 : viewH;
    flowPos = sp;           /* initStaticLayout/initDynamicLayout 的段内起点 */
    segPos = sp;
    deltaSeg = 0;
    segCount = 0;
    flowMax = 0;
    maxRectW = 0;
    boundW = 0;
    boundH = 0;
    contentW = 0;
    contentH = 0;
    segFirstRow = 0;
    placedAny = false;
    for (row = 0; row < rows; ++row) {
        XRect rc;
        int itemW = 0;
        int itemH = 0;
        int deltaFlow = 0;
        int deltaSegHint = 0;
        XRect_init(&rc, 0, 0, 0, 0);
        if (xlv_rowIsHidden(self, row)) {
            self->m_itemRects[row] = rc;    /* 隐藏行零占位 */
            continue;
        }
        if (legacyTtb) {
            /* 既有 TTB 纵向基线：条目占满行带（无折行 ⇒ 单段）。
             * 带宽 = 网格宽收缩（既有口径）/ 非网格 = 视口 − 2×间距
             * （Qt :2523-2526 的视口内收缩，间距 0 时 = 视口宽）。 */
            int bw = (self->m_gridWidth > 0)
                         ? xlv_slotWidth(self, viewW)
                         : (viewW - 2 * sp);
            itemH = xlv_rowHeightAt(self, row);
            if (bw < 1) bw = 1;
            rc.x = sp;
            rc.y = flowPos;
            rc.width = bw;
            rc.height = itemH;
            deltaFlow = itemH + sp;
            if (bw > maxRectW) maxRectW = bw;
        } else {
            /* 通用路径（LTR / 折行 / IconMode）：条目尺寸 = 测量宽 +
             * 测高管线高（含槽位下限）；网格有效 ⇒ 步进 = 网格维度
             * （Qt useItemSize=false），IconMode 再把尺寸收缩进网格。 */
            itemH = xlv_rowHeightAt(self, row);
            itemW = xlv_engineRowWidth(self, row, &viewFont, &viewFontReady);
            if (gridValid) {
                if (icon) {
                    /* 动态布局：尺寸收缩进网格（qlistview.cpp:3188-3190）。 */
                    if (itemW < 1 || itemW > gridW) itemW = gridW;
                    if (itemH < 1 || itemH > gridH) itemH = gridH;
                }
                deltaFlow = ltr ? gridW : gridH;
                deltaSegHint = ltr ? gridH : gridW;
            } else {
                deltaFlow = (ltr ? itemW : itemH) + sp;
                deltaSegHint = (ltr ? itemH : itemW) + sp;
            }
        }
        /* 折行判定（放置前）：静态 >= segEnd（qlistview.cpp:2664）；
         * 动态 > segEnd 且段内已有条目（:3197-3199）。 */
        if (wrap && !legacyTtb) {
            bool needWrap = icon
                ? (flowPos + deltaFlow > segEnd && flowPos > sp)
                : (flowPos + deltaFlow >= segEnd);
            if (needWrap) {
                if (!icon && !ltr) {
                    /* TTB 折行：回填本段各行段宽（非末段 = 间距 + 段内
                     * 最大条目宽；Qt indexToListViewItem 的
                     * cellSize.setWidth(right − pos.x)）。 */
                    int segW = sp + deltaSeg;
                    int r;
                    for (r = segFirstRow; r < row; ++r) {
                        if (self->m_itemRects[r].height > 0)
                            self->m_itemRects[r].width = segW;
                    }
                }
                flowPos = sp;               /* 新段流维回到段起点 */
                if (icon) {
                    segPos += deltaSeg;     /* 动态段位推进不带间距 */
                    if (!gridValid) deltaSeg = 0;
                } else {
                    segPos += sp + deltaSeg;
                    deltaSeg = 0;
                }
                ++segCount;
                segFirstRow = row;
            }
        }
        /* 放置（Qt indexToListViewItem/doDynamicLayout 的坐标算式）。
         * [SP-09] 已摆位行（moved 位，qlistview.cpp:3202 `if (!moved.testBit(row))`）
         * 保留自定义 topLeft，仅按其更新尺寸——流槽位照常推进（:3231），
         * 但不再覆盖该行坐标。 */
        if (!legacyTtb) {
            if (xlv_itemMovedGet(self, row) &&
                self->m_itemRects[row].width > 0 &&
                self->m_itemRects[row].height > 0) {
                rc.x = self->m_itemRects[row].x;
                rc.y = self->m_itemRects[row].y;
            } else if (ltr) {
                if (icon && gridValid)
                    rc.x = flowPos + (gridW - itemW) / 2;  /* 步进内居中 */
                else
                    rc.x = flowPos;
                rc.y = segPos;
            } else {
                rc.x = segPos;
                if (icon && gridValid)
                    rc.y = flowPos + (gridH - itemH) / 2;
                else
                    rc.y = flowPos;
            }
            rc.width = itemW;
            rc.height = itemH;
        }
        self->m_itemRects[row] = rc;
        placedAny = true;
        /* 段累计 + 流维推进（Qt :2672-2674/:3227-3231）。 */
        if (deltaSegHint > deltaSeg) deltaSeg = deltaSegHint;
        flowPos += deltaFlow;
        if (flowPos > flowMax) flowMax = flowPos;
        if (rc.x + rc.width > boundW) boundW = rc.x + rc.width;
        if (rc.y + rc.height > boundH) boundH = rc.y + rc.height;
    }
    /* TTB 折行末段段宽回填（段宽 = 段内最大条目宽；Qt 末段 right 取
     * contentsSize.width() = segPos + deltaSeg ⇒ 宽 = deltaSeg）。 */
    if (wrap && !icon && !ltr && placedAny) {
        int r;
        for (r = segFirstRow; r < rows; ++r) {
            if (self->m_itemRects[r].height > 0)
                self->m_itemRects[r].width = deltaSeg;
        }
    }
    if (viewFontReady) XClassDeinit((XClass*)&viewFont);
    /* 内容区尺寸收口。 */
    if (!placedAny) {
        contentW = 0;
        contentH = 0;
    } else if (legacyTtb) {
        /* 单段：流维 = 末条目终点（去尾随间距，Qt :2673 的
         * flowPosition -= spacing）；横维 = 间距 + 最宽行带。 */
        contentH = flowPos - sp;
        contentW = sp + maxRectW;
    } else if (icon) {
        /* 动态：包围盒 + 段维补一个间距（Qt :3247-3254）。 */
        contentW = boundW;
        contentH = boundH;
        if (ltr) contentH += sp;
        else contentW += sp;
    } else if (ltr) {
        /* 静态 LTR：流维（横）= 单段终点 / 多段取各段终点最大
         * （折行保证段不越布局边界）；段维（纵）= 段位 + 段内最大步进。 */
        contentW = (segCount == 0 ? flowPos : flowMax) - sp;
        contentH = segPos + deltaSeg;
    } else {
        contentH = (segCount == 0 ? flowPos : flowMax) - sp;
        contentW = segPos + deltaSeg;
    }
    if (contentH < 0) contentH = 0;
    if (contentW < 0) contentW = 0;
    self->m_contentHeight = contentH;
    self->m_contentWidth = contentW;
}

/** @brief 布局趟入口（测高按 uniformItemSizes 分派 + 段式几何排布）。 */
static void xlv_runLayout(XListView* self)
{
    int rows;
    int floorH;
    if (!self) return;
    rows = xlv_modelRows(self);
    floorH = xlv_slotHeight(self);
    if (rows <= 0) {
        self->m_contentHeight = 0;
        self->m_contentWidth = 0;
        self->m_layoutCursor = 0;
        xlv_itemRectsEnsure(self, 0);   /* 清矩形表（count=0 ⇒ 查询空） */
        return;
    }
    if (self->m_uniformItemSizes)
        xlv_layoutUniform(self, rows, floorH);
    else
        xlv_layoutMeasured(self, rows, floorH);
    /* [list-layout 2026-11-28] 段式几何排布（测高之后跑）：流向/折行/
     * 视图模式真实参与，产出逐行矩形表与内容区尺寸。 */
    xlv_runSegmentLayout(self);
}

/** @brief 确保布局是最新的（代际变化 ⇒ 缓存全量作废；脏标记 ⇒ 跑一趟）。
 *  @note   代际变化含：模型结构变化（m_layoutEpoch）、字体、视图宽、
 *           行高/网格高、均匀标志、委托变更（xlv_layoutGen 签名）。
 */
static void xlv_ensureLayout(XListView* self)
{
    uint32_t gen;
    int rows;
    int floorH;
    if (!self) return;
    /* 〔B 宿主消费 2026-12-03〕Qt QListWidget 继承 QListView 引擎 ⇒
     * XListWidget 现走同一矩形表；只有**不启用引擎**的派生宿主
     * （XComboPopupView）早退、保留纵向槽位几何（零漂移）。 */
    if (!xlv_engineEnabled(self)) return;
    gen = xlv_layoutGen(self);
    /* 探针（委托是否提供尺寸）只在**委托变化**时重做：其余代际变化
     * （字体/宽度/行高/模型结构）不改变委托的测高意见，省一次委托调用。 */
    {
        uint32_t dsig = xlv_delegateSignature(self);
        if (dsig != self->m_measureDelegateSig) {
            self->m_measureDelegateSig = dsig;
            self->m_measureState = 0;
        }
    }
    if (gen != self->m_layoutGen) {
        self->m_layoutGen = gen;
        self->m_layoutCursor = 0;
        self->m_uniformHeight = 0;
        self->m_uniformWidth = 0;
        self->m_uniformStamp = 0;
        if (self->m_autoHeights && self->m_autoStamps) {
            XMemset(self->m_autoHeights, 0, sizeof(int16_t) *
                    (size_t)self->m_autoHeightCapacity);
            XMemset(self->m_autoStamps, 0, sizeof(uint32_t) *
                    (size_t)self->m_autoHeightCapacity);
        }
        rows = xlv_modelRows(self);
        floorH = xlv_slotHeight(self);
        /* 预估内容高（段式排布随后覆盖为真实 contentsSize）。 */
        self->m_contentHeight =
            xlv_visibleRows(self) * (floorH + self->m_spacing);
        /* 代际变化 ⇒ 布局必须重跑一趟（缓存已全量作废）。 */
        self->m_layoutDirty = 1;
    }
    if (!self->m_layoutDirty) {
        /* Batched：布局未完成（游标未到行尾）⇒ 本次触发继续下一批
         * （对标 Qt batchLayoutTimer 连跑，qlistview.cpp:817-825）。 */
        if (self->m_layoutMode != XListViewLayoutMode_Batched) return;
        if (self->m_layoutCursor >= xlv_modelRows(self)) return;
    }
    self->m_layoutDirty = 0;
    xlv_runLayout(self);
    /* 〔2026-11-26 批式续跑〕一趟跑完：Batched 且游标未到行尾 ⇒ 起（或在途
     * 保持）续跑定时器；余下批次由 VXListView_timerEvent 连跑
     * （对齐 qlistview.cpp:819-822 的 `if (!doItemsLayout(batchSize))
     * batchLayoutTimer.start(0)`）。跑完/非 Batched/派生宿主 ⇒ 停表。 */
    xlv_batchTimerSync(self);
}

/** @brief 取一行的有效高（统一尺寸或逐项测量；下限 = 槽位高）。
 *  @details 槽位高（max(行高, 网格高)）是**下限**（同 XTreeView 的
 *           wordWrap 测高口径，XTreeView.c:687-712）：委托测高小于下限时
 *           仍按下限绘制（像素不缩小）。
 *  @note 有界差异（[LISTWRAP 2026-12-10] 登记）：Qt 缺省链的条目高随
 *           wordWrap 经委托 sizeHint 扩到整段换行高
 *           （qcommonstyle.cpp:970-1024 viewItemSize）；本库缺省委托
 *           不覆写 SizeHint（xlv_delegateOverridesSizeHint 门）⇒ 行高
 *           不随 wrap 扩、保持槽位下限。溢出呈现由
 *           `XItemDelegate_drawText` 换行分支按 rect.height 截行 +
 *           末可见行省略号兑现（`QListView::wordWrap` 文档
 *           qlistview.cpp:1671-1684 "print ellipsis for text that
 *           cannot be shown"；「行高不扩」为登记的有界差异）。
 */
static int xlv_rowHeightAt(XListView* self, int row)
{
    int floorH;
    int h = 0;
    if (!self) return XLISTVIEW_DEFAULT_ROW_H;
    floorH = xlv_slotHeight(self);
    if (!xlv_isBareListView(self)) return floorH;
    if (!self->m_base.m_model) return floorH;
    /* 〔view-root〕行高界 = 根下有效行数。 */
    if (row < 0 || row >= xlv_modelRows(self)) return floorH;
    if (self->m_uniformItemSizes) {
        h = self->m_uniformHeight;      /* 缓存的统一尺寸（末项测量值） */
    } else if (self->m_autoHeights && row < self->m_autoHeightCount) {
        h = (int)self->m_autoHeights[row];  /* 逐项测量缓存 */
    }
    return h > floorH ? h : floorH;
}

/* 命中测试覆盖：列表按行渲染（列固定 modelColumn），跳过隐藏行，
   槽位步进与绘制一致（网格高参与）。 */
/* ==================== 滚动偏移（对标 QListView 视口滚动） ==================== */

/** @brief 读取滚动偏移（视口原点在内容坐标中的位置）。 */
static void xlv_scrollOffsets(XListView* self, int* outX, int* outY)
{
    XScrollBar* vsb = XAbstractScrollArea_verticalScrollBar((const XAbstractScrollArea*)&self->m_base);
    XScrollBar* hsb = XAbstractScrollArea_horizontalScrollBar((const XAbstractScrollArea*)&self->m_base);
    if (outX) *outX = hsb ? XScrollBar_value(hsb) : 0;
    if (outY) *outY = vsb ? XScrollBar_value(vsb) : 0;
}

/** @brief 按内容尺寸维护滚动条范围（值变化才写，避免重绘回环）。 */
static void xlv_updateScrollRanges(XListView* self, int contentHeight,
                                   int contentWidth, int viewW, int viewH)
{
    XScrollBar* vsb = XAbstractScrollArea_verticalScrollBar((const XAbstractScrollArea*)&self->m_base);
    XScrollBar* hsb = XAbstractScrollArea_horizontalScrollBar((const XAbstractScrollArea*)&self->m_base);
    int vMax = contentHeight > viewH ? contentHeight - viewH : 0;
    int hMax = contentWidth > viewW ? contentWidth - viewW : 0;
    if (vsb && XScrollBar_maximum(vsb) != vMax)
        XScrollBar_setRange(vsb, 0, vMax);
    if (hsb && XScrollBar_maximum(hsb) != hMax)
        XScrollBar_setRange(hsb, 0, hMax);
}

/**
 * @brief doItemsLayout 虚槽覆写（对标 QListView::doItemsLayout，
 *        qlistview.cpp:1547-1566）。
 * @details Qt 原文：
 *          ```
 *          QAbstractItemView::State oldState = state();
 *          setState(ExpandingState);
 *          if (d->model->columnCount(d->root) > 0) {
 *              d->resetBatchStartRow();
 *              if (layoutMode() == SinglePass) {
 *                  d->doItemsLayout(d->model->rowCount(d->root));
 *              } else if (!d->batchLayoutTimer.isActive()) {
 *                  if (!d->doItemsLayout(d->batchSize))
 *                      d->batchLayoutTimer.start(0, this);
 *              }
 *          } else {
 *              d->clear();
 *          }
 *          QAbstractItemView::doItemsLayout();
 *          setState(oldState);
 *          ```
 *          ——**先把批起点复位到 0**（resetBatchStartRow），再按布局模式
 *          跑一趟：SinglePass 一趟全量，Batched 每趟至多 batchSize 行，
 *          未完由 batchLayoutTimer 续跑（qlistview.cpp:817-825）。
 *
 *          本库落点：基类缺省 doItemsLayout（XAbstractItemView.c:721-731）
 *          只做一次全量 update，条目几何由派生视图自管；[B25] 已把
 *          「趟数/batchSize」消费在 xlv_ensureLayout（Batched 时按
 *          m_layoutCursor 续跑，**以「下一次布局触发」代替 Qt 定时器**，
 *          见该函数 Batched 分支）。故本覆写：
 *          ① XClass_Parent 调基类（整视图 update；直调
 *             XAbstractItemView_doItemsLayout 会经对象虚表重入本覆写）；
 *          ② 列数门（[L4726 2026-12-01] 对齐 qlistview.cpp:1555/:1563-1565）：
 *             列数>0 复位批起点（m_layoutCursor=0）+ 置脏 ⇒ 本趟从 0 起；
 *             列数=0 清布局态（内容高宽→0、游标→0、itemRectsEnsure(0)），
 *             不铺行、不起批式续跑表；
 *          ③ xlv_ensureLayout 跑一趟（模式分派已在其中；仅列数>0 分支）；
 *          ④ xlv_updateScrollRanges 同步滚动范围——对齐 Qt 入口**无条件**
 *             落到 `QAbstractItemView::doItemsLayout()` 的
 *             `updateGeometries()`（qlistview.cpp:1566 →
 *             qabstractitemview.cpp:1258-1264）：本库基类无该阶段（同
 *             XTableView 的几何等价落点）。批式模式下本趟只是**首
 *             batchSize 行**，写的是**部分内容高**对应的范围——这正是 Qt
 *             入口那趟的口径；**中间批次不写**（那时才由 timerEvent 的
 *             完成分支收口，qlistview.cpp:819-823；[L4731 2026-12-03]
 *             起同口径）。
 * @note   仅裸 XListView 自管滚动范围：派生宿主（XListWidget）自带槽位
 *         几何与滚动引擎，两套引擎同时写范围会互相覆盖（同
 *         xtv_isBareTableView 的类表闸口径）；宿主继承本槽时只有基类
 *         update 生效。
 * @param view 视图（借用；必须是 XListView 或其派生）。
 */
static void VXListView_doItemsLayout(XAbstractItemView* view)
{
    XListView* lv = (XListView*)view;
    int viewW;
    int viewH;
    int slotW;
    if (!lv) return;
    /* ① Qt `QAbstractItemView::doItemsLayout()`（本库缺省 = 整视图 update）。 */
    XClass_Parent(XAbstractItemView, EXAbstractItemView_DoItemsLayout,
                  void (*)(XAbstractItemView*))(view);
    /* ② Qt `d->resetBatchStartRow()`：批式游标回到 0，本趟从批起点开始。
     *    置脏是「本趟一定跑」的入口条件（xlv_ensureLayout 的 dirty 闸）。
     *    [L4726 2026-12-01] Qt 列数门（qlistview.cpp:1555 `if (d->model->
     *    columnCount(d->root) > 0)`，自注 "no columns means no contents"）：
     *    **0 列 = 无内容** ⇒ 走 else 的 `d->clear()`（qlistview.cpp:1563-
     *    1565）——清布局态、不铺行；批定时器 start（:1560-1561）在 >0
     *    分支内 ⇒ 0 列连批式续跑表都不起。清态模板照 xlv_runLayout 的
     *    rows<=0 分支（:1118-1126）：内容高宽→0、游标→0、itemRectsEnsure(0)
     *    + update。此前无条件 xlv_ensureLayout ⇒ xlv_runLayout 只判
     *    rows<=0，行数>0、列数=0 照铺空槽位（内容高/滚动范围按行数增长）。 */
    if (XAbstractItemView_rootColumnCount(view) > 0) {
        lv->m_layoutCursor = 0;
        lv->m_layoutDirty = 1;
        /* ③ 一趟布局：SinglePass 全量；Batched 至多 batchSize 行，余下批次由
         *    **批式续跑定时器**连跑（xlv_ensureLayout 收尾调 xlv_batchTimerSync
         *    起表 → VXListView_timerEvent 续跑，对齐 Qt batchLayoutTimer，
         *    qlistview.cpp:817-826；2026-11-26 补齐）。 */
        xlv_ensureLayout(lv);
    } else {
        lv->m_contentHeight = 0;
        lv->m_contentWidth = 0;
        lv->m_layoutCursor = 0;
        xlv_itemRectsEnsure(lv, 0);   /* 清矩形表（count=0 ⇒ 查询空） */
        XWidget_update((XWidget*)lv);
    }
    /* ④ 几何收口：内容尺寸/视口 → 滚动条最大值（修改模型维度后必须同步，
     *    否则范围滞留旧值直到下一次绘制）。 */
    if (!xlv_isBareListView(lv)) return;
    viewW = XWidget_width((XWidget*)lv);
    viewH = XWidget_height((XWidget*)lv);
    /* [list-layout 2026-11-28] 内容宽取布局引擎的 contentsSize 宽维
     * （流向/折行真实参与：LTR 内容宽=条目横向终点和、TTB 折行=列位+
     * 列宽）；未布局时回退槽位宽（既有口径）。 */
    slotW = (lv->m_contentWidth > 0) ? lv->m_contentWidth
                                     : xlv_slotWidth(lv, viewW);
    xlv_updateScrollRanges(lv,
                           lv->m_contentHeight > 0 ? lv->m_contentHeight : 0,
                           slotW, viewW, viewH);
}

/** @brief 批式布局续跑（对标 QListView::timerEvent 的 batchLayoutTimer
 *         分支，qlistview.cpp:817-826）。
 *  @details 与 Qt 原文逐条对应：
 *           ① `if (e->timerId() == d->batchLayoutTimer.timerId())` ⇒ 自校验
 *              m_batchTimerId（不匹配走基类）；
 *           ② `d->batchLayoutTimer.stop()` ⇒ 触发即停（本框架表为重复型，
 *              必须显式 kill，否则每周期空转）；
 *           ③ `d->doItemsLayout(d->batchSize)` ⇒ xlv_ensureLayout 的
 *              Batched 分支续跑一批；**未完**时表自己不在这里重起（Qt
 *              的 batchLayoutTimer 是 0ms 重复定时器，自己会再到期）；
 *              本框架 XObject_startTimer 注册的也是重复型，但为了与
 *              「跑完即注销」共用一条路径，这里按**单发语义**处理：
 *              到期先 kill，xlv_ensureLayout 收尾由 xlv_batchTimerSync
 *              按游标是否到行尾决定重新起表（未完 ⇒ 重起 = 等价）；
 *           ④ `d->updateGeometries()`（**仅跑完分支**）⇒ xlv_updateScrollRanges
 *              同步滚动范围（本库基类无 QListView 级几何阶段，列表的几何
 *              收口就是这个入口，见 VXListView_doItemsLayout 注）。
 *              Qt 原文把 updateGeometries 放在
 *              `if (d->doItemsLayout(d->batchSize)) { ... }` 里面 ⇒ **中间
 *              批次不写滚动范围**，范围保持入口那趟 doItemsLayout 写下的
 *              部分值；本库 [L4731 2026-12-03] 同口径（改前每批都写，属
 *              与 Qt 的真实差异，已收紧）。
 *           ⑤ `d->viewport->update()`（**仅跑完分支**）⇒ XWidget_update
 *              （本库自绘控件，视口像素就在控件自身的后备存储上，对准
 *              Qt 的 viewport()->update()）。Qt 的管控位置是
 *              `if (d->doItemsLayout(d->batchSize)) { stop(); ... update(); }`
 *              ——**只有跑完那一趟**才重绘：本趟测到的新行高/内容高到这一步
 *              才定型，不重绘的话新行高要等下一次外部脏源（滚动/数据变化）
 *              才上屏，静置时界面停在旧几何；
 *           ⑥ `QAbstractItemView::timerEvent(e)` ⇒ 其余定时器（基类自动滚动
 *              等）原样回落。
 *  @param object 目标视图（XListView 或其派生）。
 *  @param event  定时器事件。
 */
static void VXListView_timerEvent(XObject* object, XTimerEvent* event)
{
    XListView* lv = (XListView*)object;
    if (!lv || !event) return;
    if (lv->m_batchTimerId != XTIMER_INVALID_ID &&
        XTimerEvent_timerId(event) == lv->m_batchTimerId) {
        int viewW;
        int viewH;
        int rows;
        bool done;
        XEvent_accept((XEvent*)event);
        xlv_batchTimerStop(lv);    /* ② 单发语义：触发即注销。 */
        xlv_ensureLayout(lv);      /* ③ 续跑一批（未完会在内部重新起表）。 */
        /* 本趟是否跑完：游标到行尾（空模型视同跑完——Qt
         * QListViewPrivate::doItemsLayout 的 `max < 0 ⇒ return true`，
         * qlistview.cpp:1836-1846）。 */
        rows = xlv_modelRows(lv);
        done = (rows <= 0 || lv->m_layoutCursor >= rows);
        if (done && xlv_isBareListView(lv)) {
            /* ④ 几何收口 = Qt `d->updateGeometries()`，**只在跑完那一趟**
             *    调（qlistview.cpp:819-823 的三行都在
             *    `if (d->doItemsLayout(d->batchSize))` 里面）。中间批次
             *    **不写滚动范围**：Qt 的 contentsSize 虽在 doStaticLayout
             *    逐批增长（:2651），但中间批不 updateGeometries ⇒ 范围保持
             *    **入口那趟** doItemsLayout 经基类
             *    `QAbstractItemView::doItemsLayout()` 写下的部分值
             *    （qlistview.cpp:1566 → qabstractitemview.cpp:1258-1264；
             *    本库对应 VXListView_doItemsLayout ④，每次入口都写）。
             *    〔L4731 2026-12-03〕改前本分支每批都同步（注释自认
             *    「属有界差异」），中间批把范围顶到部分内容高——与 Qt 的
             *    "跑完才收口"不符，现按 Qt 收紧。内容宽取布局引擎
             *    contentsSize 宽维，未布局回退槽位宽。 */
            int cw;
            viewW = XWidget_width((XWidget*)lv);
            viewH = XWidget_height((XWidget*)lv);
            cw = (lv->m_contentWidth > 0) ? lv->m_contentWidth
                                          : xlv_slotWidth(lv, viewW);
            xlv_updateScrollRanges(lv,
                                   lv->m_contentHeight > 0
                                       ? lv->m_contentHeight : 0,
                                   cw, viewW, viewH);
            /* ⑤ 跑完 ⇒ 视口重绘（Qt `d->viewport->update()`）：整控件标脏
             *    ⇒ 下一枚 PAINT 按定型的行高/内容高重画余下条目。 */
            XWidget_update((XWidget*)lv);
        }
        return;
    }
    /* ⑥ 其余定时器回落基类。 */
    XClass_Parent(XAbstractItemView, EXObject_TimerEvent,
                  void (*)(XObject*, XTimerEvent*))((XObject*)object, event);
}


/** @brief 命中测试（对标 QListView::indexAt，qlistview.cpp:1104-1113）：
 *         点（含滚动偏移换算的内容坐标 1×1 矩形）与**布局矩形表**求交，
 *         取**最后一个**相交条目（Qt intersectingSet 顺序末位），并要求
 *         点落在条目矩形内（Qt 的 visualRect(index).contains(p) 复核）。
 *  @details 裸 XListView 读段式布局矩形表（流向/折行/网格/间距真实参与，
 *           2D 包含判定 = x 与 y 都在矩形内，间距缝隙是死区）；派生宿主
 *           /矩形表缺席（OOM）⇒ 回退既有纵向槽位累加（x 忽略，历史
 *           口径——XComboPopupView 的越界防护依赖该行为不变）。
 */
static bool xlv_indexAt(XListView* self, int x, int y,
                        int* outRow, int* outCol)
{
    int row;
    int rows;
    int slotY;
    int offX;
    int offY;
    int hit = -1;
    if (outRow) *outRow = -1;
    if (outCol) *outCol = self ? self->m_modelColumn : 0;
    if (!self || y < 0) return false;
    xlv_scrollOffsets(self, &offX, &offY);
    y += offY; /* 视口坐标 → 内容坐标（此前命中不含滚动偏移）。 */
    x += offX;
    xlv_refreshRowStates(self);
    rows = xlv_modelRows(self);
    /* [B25] 逐行高（统一尺寸/逐项测量）——命中窗口与绘制/visualRect
     *       同一口径。[list-layout] 裸视图先跑布局趟（矩形表就位）。 */
    xlv_ensureLayout(self);
    /* 引擎路径：逐行矩形 2D 包含（Qt contains 含右/下边界的 1px 口径）。 */
    if (self->m_itemRects && self->m_itemRectCount >= rows && rows > 0) {
        for (row = 0; row < rows; ++row) {
            const XRect* rc = &self->m_itemRects[row];
            if (rc->width <= 0 || rc->height <= 0) continue;
            if (x < rc->x || x > rc->x + rc->width - 1) continue;
            if (y < rc->y || y > rc->y + rc->height - 1) continue;
            hit = row;      /* 取最后一个相交条目（Qt intersectingSet 末位） */
        }
        if (hit >= 0) {
            if (outRow) *outRow = hit;
            return true;
        }
        return false;
    }
    /* 回退：纵向槽位累加（宿主/OOM；x 忽略的历史口径）。 */
    slotY = 0;
    for (row = 0; row < rows; ++row) {
        int step;
        if (xlv_rowIsHidden(self, row)) continue;
        step = xlv_rowHeightAt(self, row) + self->m_spacing;
        if (step <= 0) continue;
        if (y < slotY + step) {
            if (outRow) *outRow = row;
            return true;
        }
        slotY += step;
    }
    return false;
}

/** @brief 调色板取色助手（对照 XTableWidget.c xtw_color 范式；
 *  根因：自绘配色硬编码不读调色板，非默认调色板下仍白底黑字）。 */
static uint32_t xlv_color(const XListView* self, XPaletteColorRole role)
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

static void VXListView_paintEvent(XWidget* self, XEvent* event)
{
    XListView* lv = (XListView*)self;
    XAbstractItemView* view = &lv->m_base;
    XAbstractItemModel* model = view->m_model;
    XImage* image;
    XPainter painter;
    XRect r;
    XRect dirty;
    int row;
    int rows;
    int y;
    int slotH;
    int slotW;
    int offX;
    int offY;
    int bottom;
    int dirtyY0;
    int dirtyY1;
    int dirtyX0;
    int dirtyX1;
    int fontHeight;
    int visibleIndex;   /**< 可见行序号（隐藏行不占位；交替底色奇偶用）。 */
    bool engine;        /**< [list-layout] 段式布局矩形表就位（裸视图）。 */
    bool monotonic;     /**< 行 y 单调不减（保留带跳过/收口优化）。 */
    bool ltr;           /**< 流向 = LeftToRight（分隔线取竖向伴随）。 */
    XFont viewFont;     /**< 视图字体副本（条目未设 FontRole 时委托选项的
                         *   字体源；按需深拷贝，帧末 XClassDeinit）。 */
    bool viewFontReady = false;
    XPoint offset;
    uint32_t base;
    uint32_t highlight;
    uint32_t alternateBase;
    if (!lv) return;
    image = XWidget_paintImage(self);
    if (!image) return;
    XRect_init(&r, 0, 0, XWidget_width(self), XWidget_height(self));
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
    /* [局部刷新 2026-11-22] 脏区裁剪（对齐 Qt drawWidget 的 systemClip；
     * 与 XTreeView.c 的 VXTreeView_paintEvent / XTableWidget.c 同范式）：
     * PAINT 入口取事件矩形（widget 局部坐标），非 PAINT 入口（repaint/
     * grab；event 为 NULL 或类型不符）按整控件兜底。稳态小脏区
     * （dataChanged → 行级 updateRect）不再整列表重绘。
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
    if (dirty.width <= 0 || dirty.height <= 0) {
        XPainter_end(&painter);
        XPainter_deinit(&painter);
        return;
    }
    /* 收进控件自身矩形：本函数直绘顶层后备存储，行槽网格与控件高
     * 不对齐时（紧凑档盒式布局把余高分摊给各视图，控件高常非「行高+
     * 间距」整数倍），末行按整槽绘制会越出控件下边界压到页面上下一个
     * 小节的标题上。对标 Qt 控件自绘不越自身矩形：ReplaceClip 一次收紧
     * 填充/文本/勾选框/装饰/分隔线全部图元；裁剪盒在调用点映射为设备
     * 坐标，后续滚动平移不挪动它。
     * [局部刷新 2026-11-22] 收紧盒自整控件改为**脏区**（脏区已与控件
     * 矩形求交）⇒ 相交行内落在脏区外的像素同样被裁掉；行级跳过负责
     * 省掉不相交行的绘制，XPAINTER_CLIP_ON=0 时行级跳过仍成立。 */
    XPainter_setClipRect(&painter, &dirty, XPainterClipOperation_ReplaceClip);
    /* 视图族配色消费调色板（对标 Qt item view 的
     * Base/Highlight/AlternateBase；HighlightedText/WindowText 的条目
     * 文本着色自 [delegate-gate 2026-11-28] 起归缺省 Paint 的调色板段，
     * 视图侧不再取）：
     * 默认调色板下 AlternateBase=(247,247,247) 与历史硬编码逐位一致，
     * 零视觉漂移；非默认调色板下随板取色。 */
    base            = xlv_color(lv, XPaletteColorRole_Base);
    highlight       = xlv_color(lv, XPaletteColorRole_Highlight);
    alternateBase   = xlv_color(lv, XPaletteColorRole_AlternateBase);
    XPainter_fillRect(&painter, &dirty, base);
    if (!model) {
        XPainter_end(&painter);
        XPainter_deinit(&painter);
        return;
    }
    xlv_refreshRowStates(lv);
    /* 〔view-root〕绘制枚举 = 根下有效行数（Qt QListView::paintEvent 经
     * d->model->rowCount(d->root) 布局，qlistview.cpp:1555-1558）。 */
    rows = xlv_modelRows(lv);
    slotH = xlv_slotHeight(lv);
    slotW = xlv_slotWidth(lv, r.width);
    /* [B25] 布局趟（统一尺寸/逐项测量的条目高缓存）先行就位。
     * [list-layout 2026-11-28] 裸视图随后跑段式几何排布（矩形表 +
     * contentsSize），滚动范围改用引擎内容尺寸（流向/折行真实参与）。 */
    xlv_ensureLayout(lv);
    engine = (lv->m_itemRects && lv->m_itemRectCount >= rows && rows > 0);
    ltr = (lv->m_flow == XListViewFlow_LeftToRight);
    monotonic = !engine ||
                (lv->m_flow == XListViewFlow_TopToBottom &&
                 !lv->m_wrapping);
    {
        int cw = engine && lv->m_contentWidth > 0
                     ? lv->m_contentWidth : slotW;
        xlv_updateScrollRanges(lv, lv->m_contentHeight > 0
                                   ? lv->m_contentHeight : 0, cw,
                               r.width, r.height);
    }
    xlv_scrollOffsets(lv, &offX, &offY);
    /* 内容坐标绘制：painter 平移 −偏移，行循环覆盖视口∩内容。此前
       绘制不含滚动偏移，滚动条/scrollTo 均无视觉效果。 */
    if (offX != 0 || offY != 0)
        XPainter_translate(&painter, -(float)offX, -(float)offY);
    /* [局部刷新 2026-11-22] 脏区在**内容坐标**下的范围（绘制已平移
     * −偏移，行坐标是内容坐标）：视口 p ∈ [dirty.x, dirty.x+w) ⇔ 内容
     * x ∈ [dirty.x+offX, dirty.x+w+offY)（y 同）。 */
    dirtyY0 = dirty.y + offY;
    dirtyY1 = dirty.y + dirty.height + offY;
    dirtyX0 = dirty.x + offX;
    dirtyX1 = dirty.x + dirty.width + offX;
    fontHeight = XPainter_textHeight(XPainter_font(&painter));
    if (fontHeight < 1) fontHeight = 1;
    y = 0;
    bottom = offY + r.height;
    visibleIndex = 0;
    /* 行顶不越过视口下缘才进循环：行顶恰在底缘的行可见像素为零，
     * 不再整槽空绘（越界像素另有控件矩形裁剪兜底）。
     * [局部刷新 2026-11-22] 行级跳过（按行反算）：行高逐行可变
     * （wrap 委托测量/逐行行高），无法闭式直接定位首行 ⇒ 仍从 0 起
     * 累加 y（隐藏行不占高、跳过时也**必须**累加 y 与 visibleIndex
     * 保持后续行几何与交替底色奇偶），但用行墨迹纵向包络
     * [inkTop, inkBottom) 与脏区判定：
     *   - 包络整体在脏区上方 ⇒ 跳过本行全部绘制（底色/勾选/装饰/
     *     文本/分隔线均不可见）；
     *   - 包络顶已到脏区底 ⇒ 其后行起点只会更低（y 单调不减），直接
     *     收口。
     * 包络与绘制路径同源：行带 [y, y+rowH) + 文本基线
     * y+effectiveRowHeight-6（单行快速路径与对齐路径的基线口径）±
     * (fontHeight+3) + 勾选框（rowH 小于框高时上下各可溢出 box/2），
     * 只会偏宽、不会漏画。
     * [list-layout 2026-11-28] 引擎路径（裸视图 + 矩形表就位）：行
     * 几何直接读 m_itemRects[row]（内容坐标，流向/折行真实参与）；
     * y 单调（TTB 非折行）保留墨迹带跳过 + 收口优化，非单调（LTR /
     * 折行多段）改为矩形 ∩ 脏区（内容坐标）2D 判定、不收口。宿主
     * （XListWidget/XComboPopupView）保持既有累加几何（零漂移）。 */
    for (row = 0; row < rows; ++row) {
        int rowH;
        int h;
        int effH;
        int inkTop;
        int inkBottom;
        int cy;
        int ch;
        XRect cell;
        bool sel;
        bool cur;
        bool draw;
        if (engine) {
            cell = lv->m_itemRects[row];
            rowH = cell.height;
            if (rowH <= 0 || cell.width <= 0) continue;   /* 隐藏行零占位 */
            cy = cell.y;
            ch = cell.height;
        } else {
            rowH = xlv_rowHeightAt(lv, row);
            if (xlv_rowIsHidden(lv, row)) continue;
            XRect_init(&cell, 0, y, slotW, rowH);
            cy = y;
            ch = rowH;
            if (cy >= bottom) break;   /* 旧循环条件 y < bottom 的等价收口 */
        }
        h = rowH + lv->m_spacing;
        effH = xlv_effectiveRowHeight(lv);
        inkTop = cy;
        if (cy + effH - 6 - fontHeight - 3 < inkTop)
            inkTop = cy + effH - 6 - fontHeight - 3;
        if (cy + (ch - XLV_ROLE_CHECK_BOX) / 2 < inkTop)
            inkTop = cy + (ch - XLV_ROLE_CHECK_BOX) / 2;
        inkBottom = cy + ch;
        if (cy + effH - 6 + fontHeight + 3 > inkBottom)
            inkBottom = cy + effH - 6 + fontHeight + 3;
        if (cy + (ch - XLV_ROLE_CHECK_BOX) / 2 + XLV_ROLE_CHECK_BOX >
            inkBottom)
            inkBottom = cy + (ch - XLV_ROLE_CHECK_BOX) / 2 +
                        XLV_ROLE_CHECK_BOX;
        if (monotonic) {
            if (inkBottom <= dirtyY0) {
                /* 跳过的可见行仍占奇偶位（交替底色口径）。 */
                ++visibleIndex;
                if (!engine) y += h;   /* 仍累加几何：后续行不能错位 */
                continue;
            }
            if (inkTop >= dirtyY1) break;
            if (cy >= bottom) break;   /* 行顶越过视口下缘（旧循环条件等价收口） */
            if (cy + ch >= offY) {
                draw = true;
            } else {
                draw = false;
            }
        } else {
            /* 非单调（LTR / 折行多段）：矩形 ∩ 脏区（内容坐标）2D 判定。 */
            if (cell.x + cell.width <= dirtyX0 || cell.x >= dirtyX1 ||
                inkBottom <= dirtyY0 || inkTop >= dirtyY1) {
                ++visibleIndex;
                continue;
            }
            draw = (cell.x + cell.width > offX && cell.x < offX + r.width &&
                    cy + ch > offY && cy < offY + r.height);
        }
        if (draw) {
            sel = view->m_selectionModel &&
                  XItemSelectionModel_isSelected(
                      view->m_selectionModel, row, lv->m_modelColumn);
            cur = (view->m_currentRow == row &&
                   view->m_currentColumn == lv->m_modelColumn);
            if (sel)
                XPainter_fillRect(&painter, &cell, highlight);
            /* 〔2026-11-21 补〕交替底色奇偶按**可见行**计（隐藏行不占位）
             * ——对标 Qt 6.8 QListView::paintEvent（qlistview.cpp:1052-1074）：
             * Qt 用**running toggle**（每画一行翻一次）并对「被隐藏行造成的
             * 间隔」做补偿（gap 循环对每个非隐藏行翻一次）⇒ 等价于
             * **可见行序号 & 1**；此前 X 用模型行号 `row & 1` ⇒ 隐藏行会
             * 把后续条纹整体挪一位（与 Qt 不一致）。 */
            else if (view->m_alternatingRowColors && (visibleIndex & 1))
                XPainter_fillRect(&painter, &cell, alternateBase);
            if (cur && !sel)
                XPainter_fillRect(&painter, &cell, highlight);
            {
                /* 条目内容绘制：**一律走生效委托**（[delegate-gate
                 * 2026-11-28] 打开缺省委托 paint 消费闸）。
                 * 对标 Qt 6.8 QListView::paintEvent 的逐项分派
                 * `itemDelegateForIndex(*it)->paint(&painter, option, *it)`
                 * （qlistview.cpp:1023-1078，分派点 :1078；option 逐字段
                 * 构造见 :1025-1076）：解析**生效委托**（行级 → 列级 →
                 * 视图默认 → 内建缺省，XAbstractItemView_resolveDelegate）
                 * 并**无条件**经 XItemDelegate_paint_base 绘制——缺省委托
                 * （未覆写 Paint）同样被消费（paintOverridden 闸拆除），
                 * 视图不再自绘条目内容、不存在「自绘 + 委托」双画。
                 * 视图的选中/当前行/交替底色（上方 fillRect）与行分隔线
                 * （下方）仍由视图绘制（对标 Qt 的 PE_PanelItemViewRow
                 * 归视图、条目内容归委托）。装饰（role 表 XImage*）由
                 * 缺省 Paint 经 view/row/col 自持取数（XItemDelegate.c
                 * 的装饰回落通道，对标 QItemDelegate 的
                 * d->rect(option, index, DecorationRole)）。 */
                XItemDelegate* rowDelegate = XAbstractItemView_resolveDelegate(
                    view, row, lv->m_modelColumn);
                /* 委托只分派给**与 PAINT 脏区真实相交**的条目（对标 Qt
                 * 待绘集合 intersectingSet(e->rect()…)，
                 * qlistview.cpp:1002-1003）：外层行门
                 * `y + rowH >= offY` 允许「行底恰在滚动偏移处」的零可见
                 * 像素行进入（其行分隔线落在视口顶边，保留既有像素口径），
                 * 委托调用另加严格矩形相交——视口纵向零像素或脏区横向
                 * 不覆盖的行都不触发委托（其内容同样不可见）。 */
                const XRect itemViewportRect = {
                    cell.x - offX, cell.y - offY,
                    cell.width, cell.height };
                bool itemIntersects =
                    itemViewportRect.y + itemViewportRect.height > dirty.y &&
                    itemViewportRect.y < dirty.y + dirty.height &&
                    itemViewportRect.x < dirty.x + dirty.width &&
                    itemViewportRect.x + itemViewportRect.width > dirty.x;
                if (rowDelegate && itemIntersects) {
                    /* 〔SP-03〕可见行 → 根下子索引后取文本。 */
                    const char* itemText = XAbstractItemView_itemText(
                        view, row, lv->m_modelColumn,
                        XItemDataRole_DisplayRole);
                    const XFont* itemFont = XAbstractItemView_itemFont(
                        view, row, lv->m_modelColumn);
                    int itemCheck = XAbstractItemView_itemCheckState(
                        view, row, lv->m_modelColumn);
                    int itemAlign = XAbstractItemView_itemTextAlignment(
                        view, row, lv->m_modelColumn);
                    XStyleOptionViewItem opt;
                    /* 第二参 = 本次绘制针对的元素：条目传
                     * XStyleCE_ItemViewItem（传 0 会落成 XStylePE_Frame）。 */
                    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
                    /* 对标 QListView::initViewItemOption（qlistview.cpp:
                     * 966-990）+ 基类 QAbstractItemView::initViewItemOption
                     * （qabstractitemview.cpp:3901-3931）。基类入口已写
                     * displayAlignment（Left|VCenter）/textElideMode/
                     * decorationSize 等缺省；随后按 QListView 的
                     * viewMode 分支覆写（IconMode：居中 + 装饰置顶 +
                     * 装饰不随选中高亮，qlistview.cpp:974-982），再让
                     * 逐条目 role 覆盖（同 QStyledItemDelegate::
                     * initStyleOption 的「先缺省、后 role」顺序）。 */
#if XSTYLE_ON
                    XAbstractItemView_initViewItemOption_base(view, &opt);
#endif /* XSTYLE_ON */
                    if (lv->m_viewMode == XListViewViewMode_IconMode) {
                        opt.m_showDecorationSelected = false;
                        opt.m_decorationPosition =
                            XStyleOptionViewItemPosition_Top;
                        opt.m_displayAlignment =
                            (uint32_t)XPAINTER_TEXT_ALIGN_CENTER;
                    } else {
                        opt.m_decorationPosition =
                            XStyleOptionViewItemPosition_Left;
                    }
                    /* Qt `option.rect = visualRect(*it)`（qlistview.cpp:
                     * :1025）：选项矩形是**视口坐标**（含滚动偏移）。本
                     * 行循环工作在内容坐标（绘制器此前已平移 −offset），
                     * 故按 visualRect 同一算式换回视口坐标；调用委托前再
                     * 临时把绘制器平移回视口原点，使委托与 Qt 一样在
                     * 视口坐标域落墨（偏移为 0 时逐位等价内容坐标）。
                     * 有界差异：Qt 的 `gridSize 有效 ⇒ option.rect.setSize
                     * (gridSize)`（qlistview.cpp:984-986）不重复施加——
                     * 本库 cell 几何（xlv_slotWidth/xlv_slotHeight）已把
                     * 网格尺寸并入槽位，且 visualRect 与绘制同源。 */
                    opt.m_base.m_rect = (XRect){
                        cell.x - offX, cell.y - offY,
                        cell.width, cell.height };
                    /* Qt qlistview.cpp:1032-1049：state 先置基态，选中/
                     * 焦点随后叠加（基类 initViewItemOption 已清
                     * HasFocus，必须在其后写回）。焦点口径取
                     * `focus && current == *it`；本库列表自身即绘制控件
                     * （无独立 viewport 子控件），故只看视图 hasFocus。
                     * 有界差异：本库无 hover 跟踪 ⇒ 不置 State_MouseOver
                     * （Qt :1050）；无逐条目 ItemIsEnabled ⇒ 恒置
                     * State_Enabled（同 XTableView）。 */
                    opt.m_base.m_state =
                        (sel ? XStyleState_Selected : XStyleState_None) |
                        XStyleState_Enabled | XStyleState_Item;
                    if (cur && XWidget_hasFocus((const XWidget*)lv))
                        opt.m_base.m_state |= XStyleState_HasFocus;
                    opt.m_base.m_palette = XWidget_palette((XWidget*)lv);
                    /* Qt initViewItemOption 的 `option.font = font()`
                     * （qabstractitemview.cpp:3906）：未设 FontRole 时下发
                     * 视图字体（按需深拷贝一次，本帧复用）。 */
                    if (!itemFont) {
                        if (!viewFontReady) {
                            viewFont = XWidget_font((const XWidget*)lv);
                            viewFontReady = true;
                        }
                        itemFont = &viewFont;
                    }
                    opt.m_font = itemFont;
                    opt.m_base.m_text = itemText;
                    opt.m_text = itemText;
                    /* 逐条目 role 覆盖（Qt QStyledItemDelegate::
                     * initStyleOption 的 role 消费子集）：对齐仅在设置了
                     * TextAlignmentRole 时覆盖缺省；省略模式取视图值。
                     * [L4717 2026-12-01] 换行路径竖直顶对齐：无显式 role
                     * 且 ListMode 时剔除基类缺省的 VCENTER 位
                     * （initViewItemOption 写 Left|VCenter）⇒ 委托换行
                     * 分支无竖直位落条目矩形顶对齐（Qt alignedRect 无竖
                     * 直位 y 不调整，qstyle.cpp:2171-2187）。用户显式
                     * TextAlignmentRole 的 VCenter/Bottom 与 IconMode 的
                     * 缺省 CENTER（qlistview.cpp:980 AlignCenter）保留。
                     * wrap=false 不剔：features 不带 WrapText ⇒ 走单行
                     * 路径，缺省竖直居中像素零漂移。 */
                    if (itemAlign != 0)
                        opt.m_displayAlignment = (uint32_t)itemAlign;
                    else if (lv->m_wordWrap &&
                             lv->m_viewMode != XListViewViewMode_IconMode)
                        opt.m_displayAlignment &=
                            ~(uint32_t)XPAINTER_TEXT_ALIGN_VCENTER;
                    opt.m_textElideMode = (uint8_t)
                        XAbstractItemView_textElideMode(view);
                    opt.m_checkState =
                        itemCheck >= 0 ? (uint8_t)itemCheck : 0;
                    opt.m_features = lv->m_wordWrap
                        ? XStyleOptionViewItemFeature_WrapText
                        : XStyleOptionViewItemFeature_None;
                    /* Qt :1065 的 Alternate 特性位：与上方交替底色同一
                     * 可见行奇偶口径。HasDisplay 对应 Qt 委托
                     * initStyleOption 的「DisplayRole 有效即置」（本库有效
                     * 单元格的 DisplayRole 恒存在，空串也算有值）；
                     * HasCheckIndicator 对应「CheckStateRole 已设置」。
                     * 装饰（DecorationRole 的 XImage*）与
                     * XStyleOptionViewItem::m_icon（XIcon*）无桥接承载
                     * ⇒ 不置 HasDecoration、不填 m_icon——[delegate-gate
                     * 2026-11-28] 起缺省 Paint 会经 view/row/col 向
                     * XAbstractItemView_itemDecoration 自持取数（对标
                     * QItemDelegate 的 DecorationRole 直取），自定义委托
                     * 亦可用同一入口取。 */
                    if (view->m_alternatingRowColors && (visibleIndex & 1))
                        opt.m_features |=
                            XStyleOptionViewItemFeature_Alternate;
                    opt.m_features |=
                        XStyleOptionViewItemFeature_HasDisplay;
                    if (itemCheck >= 0)
                        opt.m_features |=
                            XStyleOptionViewItemFeature_HasCheckIndicator;
                    {
                        bool saved = false;
                        if (offX != 0 || offY != 0) {
                            saved = XPainter_save(&painter);
                            if (saved)
                                XPainter_translate(&painter, (float)offX,
                                                   (float)offY);
                        }
                        XItemDelegate_paint_base(rowDelegate, &painter,
                                                 &opt, view, row,
                                                 lv->m_modelColumn);
                        if (saved) XPainter_restore(&painter);
                    }
                }
            }
            if (lv->m_spacing > 0) {
                /* [list-layout 2026-11-28] 间距分隔线随流向取伴随方向：
                 * TopToBottom（纵向流）= 条目底边的横线（既有口径）；
                 * LeftToRight（横向流）= 条目右缘的竖线（横向流的间距
                 * 分隔在两侧之间，画横线会压到下一行带）。 */
                XPainter_setPen(&painter, 0xFFDDDDDDu);
                if (ltr && engine) {
                    XPainter_drawLine(&painter, cell.x + cell.width, offY,
                                      cell.x + cell.width,
                                      offY + r.height);
                } else {
                    XPainter_drawLine(&painter, offX, cy + ch,
                                      offX + r.width, cy + ch);
                }
            }
        }
        ++visibleIndex;   /* 可见行序号 +1（隐藏行在上面已 continue，不计）。 */
        if (!engine) y += h;
    }
    /* 指示线矩形（visualRect 域）已含滚动偏移，而上面的行绘制工作在
     * 「内容坐标 = 视口坐标 − 偏移」⇒ 先把绘制器还原回视口坐标，再交给
     * 基类助手，避免滚动状态下指示线被二次平移。 */
    if (offX != 0 || offY != 0)
        XPainter_translate(&painter, (float)offX, (float)offY);
    /* [B20 2026-11-20] 拖放指示线，与 Qt paintEvent 尾段 paintDropIndicator
     * 同构（qabstractitemview_p.h:164-177）：门禁（showDropIndicator +
     * DraggingState + 非空矩形）与形状（H==0 的 1px 横线 / 1px 矩形框）
     * 统一由基类助手承接。 */
    XAbstractItemView_drawDropIndicator(view, &painter);
    /* 〔2026-11-26 橡皮筋选择〕选择框**最后**绘制（对标 qlistview.cpp:
     * 1087-1101：委托内容 → 拖放指示 → CE_RubberBand）。门禁 = 属性可见 +
     * 非 Single/No 模式 + 有效矩形（Qt :1089 `showElasticBand &&
     * elasticBand.isValid()`；模式门在文档 :1702-1707 明示「SingleSelection
     * 不画」）。矩形先与视口外扩 16px 求交（Qt :1092-1094），越出视口的
     * 部分不落墨。 */
    if (xlv_bandAllowed(lv) && lv->m_elasticBand.width > 0 &&
        lv->m_elasticBand.height > 0) {
        XRect outer;
        XRect band;
        XRect_init(&outer, -16, -16, r.width + 32, r.height + 32);
        band = XRect_intersected(&lv->m_elasticBand, &outer);
        if (band.width > 0 && band.height > 0) {
#if XSTYLE_ON
            XStyle* style = XWidget_style((const XWidget*)lv);
            if (style) {
                XStyleOption opt;
                XStyleOption_init(&opt, XStyleCE_RubberBand);
                opt.m_rect = band;
                opt.m_state = XStyleState_Enabled;
#if XPALETTE_ON
                opt.m_palette = XWidget_palette((XWidget*)lv);
#endif
                XStyle_drawControl_base(style, XStyleCE_RubberBand, &opt,
                                        &painter, (XWidget*)lv);
            } else
#endif /* XSTYLE_ON */
            {
                /* 无样式回退：半透明 highlight 填充 + 1px 边框（同
                 * XCommonStyle.c 的 CE_RubberBand：alpha 60 填充 +
                 * 不透明四边）。 */
                uint32_t hl = xlv_color(lv, XPaletteColorRole_Highlight);
                uint32_t fill = (hl & 0x00FFFFFFu) | (60u << 24);
                XRect edge;
                XPainter_fillRect(&painter, &band, fill);
                XRect_init(&edge, band.x, band.y, band.width, 1);
                XPainter_fillRect(&painter, &edge, hl);
                XRect_init(&edge, band.x, band.y + band.height - 1,
                           band.width, 1);
                XPainter_fillRect(&painter, &edge, hl);
                XRect_init(&edge, band.x, band.y, 1, band.height);
                XPainter_fillRect(&painter, &edge, hl);
                XRect_init(&edge, band.x + band.width - 1, band.y, 1,
                           band.height);
                XPainter_fillRect(&painter, &edge, hl);
            }
        }
    }
    /* 视图字体副本（若委托绘制路径取过）在全部条目绘制完成后释放。 */
    if (viewFontReady) XClassDeinit((XClass*)&viewFont);
    XPainter_end(&painter);
    XPainter_deinit(&painter);
}

/* 命中测试虚槽：列表视图重写基类 indexAt（基类为网格 80x24）。 */
static bool VXListView_indexAt(const XAbstractItemView* view, int x, int y,
                               int* outRow, int* outCol)
{
    return xlv_indexAt((XListView*)view, x, y, outRow, outCol);
}

/* 条目几何虚槽：转发到列表既有 (row) 几何（单列渲染，非渲染列无矩形；
 * 供基类编辑器摆放/scrollTo/尺寸提示虚分派，对标 QListView::visualRect
 * 对 QAbstractItemView::visualRect 的覆写）。 */
static bool VXListView_visualRect(const XAbstractItemView* view, int row,
                                  int col, XRect* out)
{
    XListView* lv = (XListView*)view;
    if (!lv || !out) return false;
    if (col != lv->m_modelColumn) return false;
    *out = XListView_visualRect(lv, row);
    return out->width > 0 && out->height > 0;
}

/* ==================== 橡皮筋选择（对标 QListView 的 elasticBand） ====================
 * Qt 6.8.3 原文依据（/home/xinyue/Qt-src/6.8.3/.../qlistview.cpp）：
 * - `selectionRectVisible` 属性文档（:1697-1719）：默认 false；**只在
 *   可多选的模式**下才显示选择框（SingleSelection 不画）；私有侧
 *   `QListViewPrivate::showElasticBand` 即该属性（qlistview_p.h:354-355）。
 * - 拖动更新（mouseMoveEvent，:749-768）：
 *   ```
 *   QAbstractItemView::mouseMoveEvent(e);
 *   if (state() == DragSelectingState && d->showElasticBand
 *       && d->selectionMode != SingleSelection
 *       && d->selectionMode != NoSelection) {
 *       QRect rect(d->pressedPosition, e->position().toPoint()
 *                                    + QPoint(hOffset, vOffset));
 *       rect = rect.normalized();
 *       ... d->viewport->update(...); d->elasticBand = rect;
 *   }
 *   ```
 * - 松开（mouseReleaseEvent，:770-783）：`showElasticBand &&
 *   elasticBand.isValid()` ⇒ 重绘该区域 + `elasticBand = QRect()`。
 * - 绘制（paintEvent，:1087-1101）：`showElasticBand && elasticBand.isValid()`
 *   ⇒ `QStyleOptionRubberBand` + `CE_RubberBand`，矩形与视口外扩 16px 求交。
 * - 选区施加（QListView::setSelection，:1345-1476）：DragSelectingState 走
 *   `d->selection(rect)`（与矩形**相交**的条目集合），否则两角 indexAt
 *   的**逻辑区间**；命令来自 `extendedSelectionCommand` 的
 *   `state == DragSelectingState ⇒ Clear|SelectCurrent`（qabstractitemview.cpp:
 *   4330-4334；ctrl ⇒ ToggleCurrent :4235-4238，shift ⇒ SelectCurrent :4335-4336），
 *   MultiSelection 左键移动 ⇒ ToggleCurrent（:4224-4226）。
 *
 * 本库落点：矩形/命中/visualRect 同为**视图坐标**（XListView_visualRect
 * 已含滚动偏移）⇒ band 不做内容坐标平移；拖动起点复用基类 mousePress
 * 播种的 `m_dragPressX/Y`（= Qt 的 pressedPosition），拖选态取
 * `m_dragSelecting`（基类注释即「对齐 DragSelectingState」）。
 * ======================================================================= */

/** @brief 橡皮筋是否可显示/可拖选（Qt：selectionRectVisible + 非 Single/No）。
 *  @details 对齐 qlistview.cpp:754-756 的三条件（属性 + 两个模式排除）；
 *           `showElasticBand` 与 `selectionRectVisible` 同义
 *           （qlistview_p.h:354-355）。 */
static bool xlv_bandAllowed(const XListView* lv)
{
    int mode;
    if (!lv || !lv->m_selectionRectVisible) return false;
    mode = lv->m_base.m_selectionMode;
    if (mode == XAbstractItemViewSelectionMode_SingleSelection ||
        mode == XAbstractItemViewSelectionMode_NoSelection)
        return false;
    return true;
}

/** @brief 拖选命令派生（Qt selectionCommand 的 DragSelectingState 口径）。
 *  @details Extended：ctrl ⇒ ToggleCurrent（qabstractitemview.cpp:4235-4238）、
 *           shift ⇒ SelectCurrent（:4335-4336）、否则 ⇒ Clear|SelectCurrent
 *           （:4330-4334 的 "when drag-selecting we need to clear any
 *           previous selection and select the current one"）；
 *           Multi：左键移动 ⇒ ToggleCurrent（:4224-4226）；
 *           Contiguous：`contiguousSelectionCommand` 对
 *           Clear|SelectCurrent 落 default ⇒ SelectCurrent（:4347-4366）。
 */
static int xlv_bandCommand(const XListView* lv, uint32_t modifiers)
{
    bool ctrl = (modifiers & XKeyboardModifier_ControlModifier) != 0;
    bool shift = (modifiers & XKeyboardModifier_ShiftModifier) != 0;
    switch (lv->m_base.m_selectionMode) {
    case XAbstractItemViewSelectionMode_NoSelection:
    case XAbstractItemViewSelectionMode_SingleSelection:
        return XItemSelectionModelSelectionFlag_NoUpdate;
    case XAbstractItemViewSelectionMode_MultiSelection:
        return XItemSelectionModelSelectionFlag_ToggleCurrent;
    case XAbstractItemViewSelectionMode_ContiguousSelection:
        return ctrl ? XItemSelectionModelSelectionFlag_ToggleCurrent
                    : XItemSelectionModelSelectionFlag_SelectCurrent;
    default: /* ExtendedSelection */
        if (ctrl) return XItemSelectionModelSelectionFlag_ToggleCurrent;
        if (shift) return XItemSelectionModelSelectionFlag_SelectCurrent;
        return XItemSelectionModelSelectionFlag_Clear
             | XItemSelectionModelSelectionFlag_SelectCurrent;
    }
}

/** @brief 矩形选区施加覆写（对标 QListView::setSelection，
 *         qlistview.cpp:1345-1476；基类缺省为**空实现**）。
 *  @details Qt 主干：单像素矩形（press 特例）只选命中最上面一项
 *           （:1362-1369）；否则 DragSelectingState 取「与矩形相交的条目
 *           集合」（:1370-1371 的 `d->selection(rect)`），逻辑模式取两角
 *           indexAt 的闭区间（:1373-1447）。本库列表单列 ⇒ 两种路径都
 *           收敛为**行区间**：
 *           ① 单像素：indexAt 命中项单选；
 *           ② 与矩形相交的可见行（端角落空白不丢已覆盖行）；
 *           ③ 无相交行 ⇒ 仍按 command 的 Clear 位清空（Qt 传空 selection
 *              调 select，Clear 同样生效）。
 *           current/命令位原样交给选择模型（同 Qt `select(selection,
 *           command)`）。
 *  @param view 目标视图。 @param x/@param y 矩形左上（视图坐标）。
 *  @param w/@param h 宽高（<=0 视作 1 像素线，同 Qt 端点判定）。
 *  @param command `XItemSelectionModelSelectionFlag` 位组合。
 */
static void VXListView_setSelection(XAbstractItemView* view, int x, int y,
                                    int w, int h, int command)
{
    XListView* lv = (XListView*)view;
    XAbstractItemModel* model;
    XItemSelectionModel* sm;
    int rw;
    int rh;
    int rows;
    int i;
    int first = -1;
    int last = -1;
    if (!lv || command == XItemSelectionModelSelectionFlag_NoUpdate) return;
    model = view->m_model;
    sm = view->m_selectionModel;
    if (!model || !sm) return;
    rw = w > 0 ? w : 1;
    rh = h > 0 ? h : 1;
    /* ① 单像素（Qt press 特例：只选命中的最上面一项，:1362-1369）。 */
    if (rw == 1 && rh == 1) {
        int row = -1;
        int col = -1;
        if (!XAbstractItemView_indexAt_base(view, x, y, &row, &col)) return;
        (void)XItemSelectionModel_selectSelection(sm, row, col, row, col,
                                                  command);
        return;
    }
    /* ② 与矩形相交的可见行 → 闭区间（Qt d->selection(rect)）。
     *    几何走**公开虚入口**（Qt 的 d->selection 用视图 visualRect，
     *    派生宿主覆写后随之跟随）。〔view-root〕行域 = 根下有效行数。 */
    rows = xlv_modelRows(lv);
    for (i = 0; i < rows; ++i) {
        XRect rr;
        if (!XAbstractItemView_visualRect_base(view, i, lv->m_modelColumn,
                                               &rr))
            continue;   /* 隐藏行/非渲染列：零几何，不参与。 */
        if (rr.x + rr.width <= x || rr.x >= x + rw) continue;
        if (rr.y + rr.height <= y || rr.y >= y + rh) continue;
        if (first < 0) first = i;
        last = i;
    }
    if (first < 0) {
        /* ③ 无相交行：Qt 传空 selection 给 select（Clear 仍生效）。 */
        if (command & XItemSelectionModelSelectionFlag_Clear) {
            (void)XItemSelectionModel_selectSelection(
                sm, -1, -1, -1, -1, XItemSelectionModelSelectionFlag_Clear);
        }
        return;
    }
    (void)XItemSelectionModel_selectSelection(sm, first, lv->m_modelColumn,
                                              last, lv->m_modelColumn,
                                              command);
}

/** @brief 左键按下：复位选择框（起点由基类 press 播种 m_dragPressX/Y，
 *         本次覆写只为「新一次按压清掉上一次残框」）。
 *  @details Qt 没有 QListView::mousePressEvent 覆写——pressedPosition 在
 *           QAbstractItemView::mousePressEvent 记录（qabstractitemview.cpp:
 *           1832-1834）；band 的清理在 release（qlistview.cpp:770-783）。
 *           本覆写先走基类（选择/拖出阈值/焦点全部保持原行为），再清框。 */
static void VXListView_mousePressEvent(XWidget* self, XEvent* event)
{
    XListView* lv = (XListView*)self;
    XClass_Parent(XAbstractItemView, EXWidget_MousePressEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
    if (!lv) return;
    if (lv->m_elasticBand.width > 0 || lv->m_elasticBand.height > 0)
        XRect_init(&lv->m_elasticBand, 0, 0, 0, 0);
#if XWINDOWEVENT_ON
    /* [SP-09b 复审①②修正] 左键按下即播种图标摆位会话起点（Qt
     * pressedPosition 在 mousePressEvent 记录，qabstractitemview.cpp:
     * 1829-1834）：起点恒随**本次**按下刷新 ⇒ 连续两次拖放（前一次被
     * InternalMove 重排分支消费 / 中途 DRAG_LEAVE 取消）不继承残留起止点。
     * 原设计在 dragMove 里按 !m_dragPosValid 播种 + 以 m_dragPressX/Y<0
     * 判「未播种」——基类 init 把按下点置 0（XAbstractItemView.c:764-765）
     * 且全仓无负值写点 ⇒ 哨兵恒真，属死分支，且不清残留（fail-open）。 */
    if (event && XEvent_type(event) == XEVENT_TYPE_MOUSE_BUTTON_PRESS &&
        XMouseEvent_button((const XMouseEvent*)event) ==
            XMouseButton_LeftButton &&
        xlv_iconDragActive(lv)) {
        int offX = 0;
        int offY = 0;
        xlv_scrollOffsets(lv, &offX, &offY);
        lv->m_dragStartX = lv->m_base.m_dragPressX + offX;
        lv->m_dragStartY = lv->m_base.m_dragPressY + offY;
        lv->m_dragPosValid = 1;
    }
#endif /* XWINDOWEVENT_ON */
}

/** @brief 拖动更新选择框 + 施加矩形选区（对标 QListView::mouseMoveEvent，
 *         qlistview.cpp:749-768）。
 *  @details 顺序同 Qt：**先**走 `QAbstractItemView::mouseMoveEvent`
 *           （悬停/自动滚动/拖出阈值），再判 `m_dragSelecting`
 *           （= DragSelectingState）与 band 门禁；band =
 *           normalize(按下点, 当前点)（Qt :757-758），变化即整视图重绘
 *           （Qt 只重绘新旧框并集，本库整视图更新为等价可见结果）；
 *           随后按 DragSelectingState 命令施加选区（Qt 里由基类
 *           mouseMoveEvent 的 `setSelection(selectionRect, command)` 完成，
 *           :1921-1933）。拖出进入 DraggingState 后不再更新 band
 *           （Qt 的 state 已不是 DragSelectingState，:754）。 */
static void VXListView_mouseMoveEvent(XWidget* self, XEvent* event)
{
    XListView* lv = (XListView*)self;
    XMouseEvent* me;
    XPoint pos;
    XRect band;
    bool changed;
    if (!lv || !event) return;
    me = (XMouseEvent*)event;
    /* 先走基类：悬停差分/自动滚动/拖出阈值判定全部保持既有行为。 */
    XClass_Parent(XAbstractItemView, EXWidget_MouseMoveEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
    if ((XMouseEvent_buttons(me) & XMouseButton_LeftButton) == 0) {
        /* 按钮已松开（release 丢失兜底）：清残框。 */
        if (lv->m_elasticBand.width > 0 || lv->m_elasticBand.height > 0) {
            XRect_init(&lv->m_elasticBand, 0, 0, 0, 0);
            XWidget_update((XWidget*)lv);
        }
        return;
    }
    if (!lv->m_base.m_dragSelecting) return;    /* 非拖选态（= Qt DragSelectingState 门）。 */
    if (lv->m_base.m_state ==
        (uint8_t)XAbstractItemViewDragState_DraggingState)
        return;                                 /* 拖出后不再画框（Qt :754）。 */
    pos = XMouseEvent_position(me);
    /* Qt :757-758：rect(pressedPosition, pos).normalized()。 */
    {
        int x0 = lv->m_base.m_dragPressX;
        int y0 = lv->m_base.m_dragPressY;
        int x1 = pos.x;
        int y1 = pos.y;
        band.x = x0 < x1 ? x0 : x1;
        band.y = y0 < y1 ? y0 : y1;
        band.width = (x0 < x1 ? x1 - x0 : x0 - x1) + 1;
        band.height = (y0 < y1 ? y1 - y0 : y0 - y1) + 1;
    }
    if (xlv_bandAllowed(lv)) {
        changed = (band.x != lv->m_elasticBand.x ||
                   band.y != lv->m_elasticBand.y ||
                   band.width != lv->m_elasticBand.width ||
                   band.height != lv->m_elasticBand.height);
        lv->m_elasticBand = band;
        if (changed) XWidget_update((XWidget*)lv);
    } else {
        /* 选择框关着 ⇒ **仍可拖选**，但门比画框更严：Qt
         * QListViewPrivate::selectionAllowed 在 ListMode 且
         * showElasticBand=false 时要求指针落在**有效条目**上
         * （qlistview_p.h:334-335）⇒ 空白起拖不选（同 Qt）。 */
        int hitRow = -1;
        int hitCol = -1;
        if (!lv->m_base.m_model ||
            !XAbstractItemView_indexAt_base(&lv->m_base, pos.x, pos.y,
                                            &hitRow, &hitCol))
            return;
    }
    /* 选区施加（DragSelectingState ⇒ Clear|SelectCurrent，见 xlv_bandCommand）。 */
    XAbstractItemView_setSelection_base(
        &lv->m_base, band.x, band.y, band.width, band.height,
        xlv_bandCommand(lv, (uint32_t)XMouseEvent_modifiers(me)));
}

/** @brief 松开：清选择框并重绘（对标 QListView::mouseReleaseEvent，
 *         qlistview.cpp:770-783）。
 *  @details Qt 先走 `QAbstractItemView::mouseReleaseEvent(e)`（clicked/
 *           activated/编辑判定），随后在 `showElasticBand &&
 *           elasticBand.isValid()` 时重绘该区域并把 band 置空——顺序照搬
 *           （信号处理器若读 band，读到的仍是本帧的框）。 */
static void VXListView_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    XListView* lv = (XListView*)self;
    bool hadBand;
    if (!lv || !event) return;
    hadBand = (lv->m_elasticBand.width > 0 ||
               lv->m_elasticBand.height > 0);
    XClass_Parent(XAbstractItemView, EXWidget_MouseReleaseEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
    if (!hadBand) return;
    XRect_init(&lv->m_elasticBand, 0, 0, 0, 0);
    XWidget_update((XWidget*)lv);
}

/* ==================== 光标导航（对标 QListView::moveCursor） ==================== */

/** @brief 从 from 行起向后找第一个可见行（对标 qlistview.cpp:1146-1155
 *         的 findAvailableRowForward——`while (row < rowCount &&
 *         d->isHiddenOrDisabled(row)) ++row; if (row >= rowCount)
 *         return -1;`；隐藏/禁用行跳过，越界返回 -1）。 */
static int xlv_findVisibleRowForward(const XListView* lv, int from, int rows)
{
    int row = from;
    while (row < rows && xlv_rowIsHidden(lv, row)) ++row;
    if (row >= rows) return -1;
    return row;
}

/** @brief 从 from 行起向前找第一个可见行（对标 qlistview.cpp:1140-1144
 *         的 findAvailableRowBackward——`while (row >= 0 &&
 *         d->isHiddenOrDisabled(row)) --row;` 越界返回 -1）。 */
static int xlv_findVisibleRowBackward(const XListView* lv, int from)
{
    int row = from;
    while (row >= 0 && xlv_rowIsHidden(lv, row)) --row;
    return row;
}

/* ==================== [list-layout 2026-11-28] LTR 流的几何导航 ====================
 * Qt QListView::moveCursor（qlistview.cpp:1135-1313）按流分派：
 * - TopToBottom：MoveUp/MovePrevious/MoveDown/MoveNext 全部按行进退
 *   （findAvailableRowBackward/Forward）。
 * - LeftToRight：**MoveLeft/MoveRight 按行进退**（:1152-1163 的两个显式
 *   分支）；MoveUp/MovePrevious/MoveDown/MoveNext 走**几何平移相交**
 *   路径（:1156 之后 rect.translate → intersectingSet →
 *   removeCurrentAndDisabled → closestIndex，:1252-1301 的
 *   MoveNext/MoveDown/MoveUp/MovePrevious case）——LTR 非折行（单段）
 *   布局下条目横向排开、上下无条目 ⇒ 平移找不到相交 ⇒ 返回 current
 *   （Tab 在 LTR 列表中不前进，与 TTB 的「末项停住」不同源）。
 * closestIndex（qlistview.cpp:1879-1916）：候选中心 x（或 y）落在目标
 * 矩形 x（或 y）域内 ⇒ 距离取中心 y（或 x）差；否则曼哈顿距离，取最小。
 * ===================================================================== */

/** @brief LTR 几何导航一步（rect 平移一格条目高 → 相交 → 最近项）。
 *  @param lv      视图（借用；矩形表须已就位）。
 *  @param curRow  当前行。
 *  @param down    true=向下平移（MoveNext/MoveDown）；false=向上。
 *  @param outRow  落点行输出（current=停住）。
 *  @param outCol  落点列输出。
 *  @param initialRect 当前条目矩形（内容坐标；含网格放大）。
 *  @return true=落点已写入；false=平移越界（返回 current，由调用方写）。
 */
static bool xlv_geometricVerticalStep(const XListView* lv, int curRow,
                                      bool down, int* outRow, int* outCol,
                                      XRect initialRect)
{
    const XRect* table;
    int rows;
    int contentsH;
    int col;
    XRect rect;
    int i;
    if (!lv || !outRow || !outCol) return false;
    table = lv->m_itemRects;
    rows = xlv_modelRows(lv);
    if (!table || rows <= 0) return false;
    contentsH = lv->m_contentHeight > 0 ? lv->m_contentHeight : 0;
    col = lv->m_modelColumn;
    rect = initialRect;
    for (;;) {
        int best = -1;
        int bestDist = 0;
        /* 平移一格条目高（qlistview.cpp :1283/:1259 rect.translate(0, ±height)）。
         * 边界判定按 QRect 的含右/下边口径：bottom() = y + h − 1。 */
        if (down) {
            rect.y += rect.height;
            if (rect.y >= contentsH) return false;    /* :1287 top >= contents */
            if (rect.y + rect.height - 1 > contentsH)
                rect.height = contentsH - rect.y + 1; /* :1290 setBottom 收进 */
        } else {
            rect.y -= rect.height;
            if (rect.y + rect.height - 1 <= 0) return false;  /* :1260 bottom <= 0 */
            if (rect.y < 0) {
                rect.height += rect.y;                /* :1264 setTop(0)：高度随顶边上移增长 */
                rect.y = 0;
            }
        }
        if (rect.height <= 0) return false;
        /* 相交集合（intersectingSet 的矩形求交）+ 剔除当前/隐藏行
         * （removeCurrentAndDisabled）。 */
        for (i = 0; i < rows; ++i) {
            const XRect* rc = &table[i];
            int dist;
            int tcx;
            int tcy;
            int icx;
            int icy;
            if (rc->width <= 0 || rc->height <= 0) continue;  /* 隐藏行 */
            if (i == curRow) continue;                        /* 剔除当前 */
            if (rc->x + rc->width <= rect.x ||
                rc->x >= rect.x + rect.width ||
                rc->y + rc->height <= rect.y ||
                rc->y >= rect.y + rect.height)
                continue;
            /* closestIndex（:1879-1916）：中心 x/y 域包含 ⇒ 轴距离，
             * 否则曼哈顿距离。 */
            tcx = initialRect.x + initialRect.width / 2;
            tcy = initialRect.y + initialRect.height / 2;
            icx = rc->x + rc->width / 2;
            icy = rc->y + rc->height / 2;
            if ((tcx >= rc->x && tcx < rc->x + rc->width) ||
                (icx >= initialRect.x && icx < initialRect.x + initialRect.width))
                dist = icy > tcy ? icy - tcy : tcy - icy;
            else if ((tcy >= rc->y && tcy < rc->y + rc->height) ||
                     (icy >= initialRect.y &&
                      icy < initialRect.y + initialRect.height))
                dist = icx > tcx ? icx - tcx : tcx - icx;
            else {
                int dx = icx > tcx ? icx - tcx : tcx - icx;
                int dy = icy > tcy ? icy - tcy : tcy - icy;
                dist = dx + dy;
            }
            if (best == -1 || dist < bestDist) {
                best = i;
                bestDist = dist;
            }
        }
        if (best >= 0) {
            *outRow = best;
            *outCol = col;
            return true;
        }
        /* 无相交 ⇒ 继续平移（Qt 的 while (intersectVector.isEmpty())）。 */
    }
}

/**
 * @brief moveCursor 虚槽覆写：QListView 口径——**末/首项停住不回绕**。
 * @details Qt 6.8 原文（qlistview.cpp:1135-1313）：TopToBottom 流的
 *          MoveNext/MoveDown 走 findAvailableRowForward(current.row()+1)、
 *          MovePrevious/MoveUp 走 findAvailableRowBackward(current.row()-1)，
 *          **行越界返回 current 本身**（末项 Tab 停住、首项 Backtab 停住）；
 *          无有效当前索引取 findAvailableRowForward(0)，无可用行返回无效
 *          索引。LeftToRight 流：MoveLeft/MoveRight 按行进退
 *          （:1152-1163）；MoveUp/MovePrevious/MoveDown/MoveNext 走
 *          **几何平移相交**路径（:1252-1301）——〔list-layout
 *          2026-11-28〕流向成为真实布局语义后按 Qt 分派：LTR 非折行
 *          单段布局上下无条目 ⇒ 平移不相交 ⇒ 返回 current（Tab 在
 *          LTR 列表停住，与 TTB 的「末项停住」不同源）；LTR 折行多段
 *          布局经几何路径在**同一 x 域**的相邻段间移动（closestIndex
 *          曼哈顿口径）。
 *          隐藏行对应 isHiddenOrDisabled（本库 = setRowHidden 标记，
 *          无 per-row 禁用承载）。落点列 = m_modelColumn（原文 d->column）。
 *          消费侧：基类 keyPressEvent 的同值闸（qabstractitemview.cpp
 *          :2449-2450 newCurrent != oldCurrent）把「返回当前项自身」判为
 *          未消费 ⇒ 当前项不变、事件 ignore、焦点经默认链移出（探针
 *          accepted=false）。
 * @param view  视图（借用）。
 * @param action 导航动作（XAbstractItemViewCursorAction）。
 * @param outRow 落点行输出（可空）。
 * @param outCol 落点列输出（可空）。
 * @return 落点可计算返回 true（含「停住返回当前项」）；空模型/无可用行
 *         返回 false（= Qt 无效 QModelIndex）。
 */
static bool VXListView_moveCursor(const XAbstractItemView* view, int action,
                                  int* outRow, int* outCol)
{
    const XListView* lv = (const XListView*)view;
    int rows;
    int col;
    int r;
    int c;
    if (outRow) *outRow = -1;
    if (outCol) *outCol = -1;
    if (!lv) return false;
    rows = xlv_modelRows(lv);
    if (rows <= 0) return false;
    col = lv->m_modelColumn;
    r = view->m_currentRow;
    c = view->m_currentColumn;
    if (r < 0 || c < 0) {
        /* 无当前索引：首个可用行（qlistview.cpp:1157-1163；落点列取
         * d->column 口径的 m_modelColumn）。 */
        int row = xlv_findVisibleRowForward(lv, 0, rows);
        if (row == -1) return false;
        if (outRow) *outRow = row;
        if (outCol) *outCol = col;
        return true;
    }
    if (lv->m_flow == XListViewFlow_LeftToRight) {
        /* LTR 流（qlistview.cpp:1152-1163）：左右键按行进退（等价
         * findAvailableRow 族）；上下/Next/Prev 走几何平移相交。 */
        if (action == XAbstractItemViewCursorAction_MoveRight) {
            int row = xlv_findVisibleRowForward(lv, r + 1, rows);
            if (outRow) *outRow = (row == -1) ? r : row;
            if (outCol) *outCol = (row == -1) ? c : col;
            return true;
        }
        if (action == XAbstractItemViewCursorAction_MoveLeft) {
            int row = xlv_findVisibleRowBackward(lv, r - 1);
            if (outRow) *outRow = (row == -1) ? r : row;
            if (outCol) *outCol = (row == -1) ? c : col;
            return true;
        }
        if (action == XAbstractItemViewCursorAction_MoveNext ||
            action == XAbstractItemViewCursorAction_MoveDown ||
            action == XAbstractItemViewCursorAction_MovePrevious ||
            action == XAbstractItemViewCursorAction_MoveUp) {
            /* 几何路径（:1156 rectForIndex——**内容坐标**矩形表直读 +
             * gridSize 放大 → 平移）。 */
            XRect initial;
            XRect_init(&initial, 0, 0, 0, 0);
            xlv_ensureLayout((XListView*)lv);
            if (lv->m_itemRects && r < lv->m_itemRectCount &&
                lv->m_itemRects[r].width > 0 && lv->m_itemRects[r].height > 0) {
                bool down = (action == XAbstractItemViewCursorAction_MoveNext ||
                             action == XAbstractItemViewCursorAction_MoveDown);
                bool ok;
                initial = lv->m_itemRects[r];
                /* Qt :1179：gridSize 有效 ⇒ rect.setSize(gridSize)。 */
                if (lv->m_gridWidth > 0 && lv->m_gridHeight > 0) {
                    initial.width = lv->m_gridWidth;
                    initial.height = lv->m_gridHeight;
                }
                ok = xlv_geometricVerticalStep(lv, r, down, outRow, outCol,
                                               initial);
                if (ok) return true;
                /* 平移越界 ⇒ 停住返回 current（Qt 返回 current 索引）。 */
                if (outRow) *outRow = r;
                if (outCol) *outCol = c;
                return true;
            }
            /* 当前项无矩形（隐藏行等）：Qt :1180-1182 的 isEmpty ⇒
             * 返回 index(0)（不查可见性，同 Qt 原文）。 */
            if (outRow) *outRow = 0;
            if (outCol) *outCol = col;
            return true;
        }
    } else {
        if (action == XAbstractItemViewCursorAction_MoveNext ||
            action == XAbstractItemViewCursorAction_MoveDown) {
            /* qlistview.cpp:1171-1176：row == -1 返回 current（末项停住）。 */
            int row = xlv_findVisibleRowForward(lv, r + 1, rows);
            if (outRow) *outRow = (row == -1) ? r : row;
            if (outCol) *outCol = (row == -1) ? c : col;
            return true;
        }
        if (action == XAbstractItemViewCursorAction_MovePrevious ||
            action == XAbstractItemViewCursorAction_MoveUp) {
            /* qlistview.cpp:1165-1170：row == -1 返回 current（首项停住）。 */
            int row = xlv_findVisibleRowBackward(lv, r - 1);
            if (outRow) *outRow = (row == -1) ? r : row;
            if (outCol) *outCol = (row == -1) ? c : col;
            return true;
        }
    }
    /* 其余动作（MoveLeft/Right[TTB]/Home/End/PageUp/PageDown）交基类缺省：
     * 静态父类实现直取（XClass_Parent）——经 _base 会经对象虚表重入
     * 本覆写形成自递归（同 VXTreeView_keyPressEvent 范式）。 */
    return XClass_Parent(XAbstractItemView, EXAbstractItemView_MoveCursor,
                         bool (*)(const XAbstractItemView*, int, int*,
                                  int*))(view, action, outRow, outCol);
}

/* ==================== InternalMove 拖放重排（对标 QListView::dropEvent） ====================
 * Qt 6.8.3 原文（qlistview.cpp:886-951，逐行）：
 * ```
 * void QListView::dropEvent(QDropEvent *event)
 * {
 *     const bool moveAction = event->dropAction() == Qt::MoveAction
 *                          || dragDropMode() == QAbstractItemView::InternalMove;
 *     if (event->source() == this && moveAction) {
 *         // check whether a subclass has already accepted the event, ie. moved the data
 *         if (!event->isAccepted() && d->dropOn(event, &row, &col, &topIndex)) {
 *             const QList<QModelIndex> selIndexes = selectedIndexes();
 *             ... persIndexes 升序（The dropped items will remain in the same visual order）
 *             if (!topIndexDropped && !topIndex.isValid()) {
 *                 QPersistentModelIndex dropRow = model()->index(row, col, topIndex);
 *                 int r = row == -1 ? model()->rowCount() : ...;
 *                 bool dataMoved = false;
 *                 for (int i = 0; i < persIndexes.size(); ++i) {
 *                     // only generate a move when not same row or behind itself
 *                     if (r != pIndex.row() && r != pIndex.row() + 1) {
 *                         const bool moved = model()->moveRow(QModelIndex(),
 *                                     pIndex.row(), QModelIndex(), r);
 *                         if (!moved) continue;   // maybe it'll work for other rows
 *                         dataMoved = true;       // success
 *                     } else {
 *                         // move onto itself is blocked, don't delete anything
 *                         dataMoved = true;
 *                     }
 *                     r = pIndex.row() + 1;   // Dropped items are inserted contiguously and in the right order.
 *                 }
 *                 if (dataMoved) event->accept();
 *             }
 *         }
 *         if (event->isAccepted()) d->dropEventMoved = true;
 *     }
 *     if (!d->commonListView->filterDropEvent(event) || !d->dropEventMoved) {
 *         // icon view didn't move the data, and moveRows not implemented, so fall back to default
 *         if (!d->dropEventMoved && moveAction) event->ignore();
 *         QAbstractItemView::dropEvent(event);
 *     }
 * }
 * ```
 * 判定（InternalMove / 非覆盖 / 落点行间 / 选中集 / Move 受支持）与
 * moveRows 调用已**下沉基类** `XAbstractItemView_tryInternalMoveReorder`
 * （XAbstractItemView.c:6106，与 dropOn 私有几何同源）；本文件的覆写只做
 * 三件事：
 *   ① **裸 XListView 才走 moveRows**：派生宿主 XListWidget 把行级挂载部件
 *      放在平行表 m_rowWidgets（XListWidget.h:49）、条目便捷族语义也挂在
 *      自有存储上 ⇒ 模型 moveRows 不会搬行级部件，会留下「模型动了、条目
 *      没动」的分叉 ⇒ 宿主一律回落基类 dropMimeData 路径（同 XTableWidget
 *      的口径，见 XTableView.c:3303-3315）。
 *   ② **选区/当前索引随行迁移**：Qt 靠 QPersistentModelIndex（moveRow 内
 *      beginMoveRows/endMoveRows 会 movePersistentIndexes 并触发
 *      QItemSelectionModel 的 move 信号通道（initModel 四条连接 →
 *      triggerLayout 族，qitemselectionmodel.cpp:578-585）与持久索引自动
 *      跟随（qabstractitemmodel.cpp:2228-2260 / qitemselectionmodel.cpp:
 *      1005-1057）⇒ 选中/当前仍是**同一批条目**且全程静默。〔2026-11-30
 *      §4515 欠账②收口〕本库选择模型已同位接 rows/columns AboutToBeMoved
 *      /Moved 四信号做块映射迁移（X 无持久索引子系统，按信号载荷平移，
 *      通道差异登记矩阵）⇒ 视图侧**不再自跟随**（旧 xlv_selFollowInternal
 *      Move 补偿已退役，双重迁移见 xlv_tryInternalMoveReorder 函数注）。
 *   ③ 失败链回基类 dropEvent（dropMimeData 插入路径）。
 * **落点/指示线几何（"行间"）**：Qt 的 `QListViewPrivate::dropOn/position`
 * （qlistview.cpp:1960-1972）只在 `ListMode && LeftToRight` 才转给
 * `QListModeViewBase` 那份**横向**判据（左半 ⇒ AboveItem，见
 * qlistview.cpp:2137-2161 / :2244-2313）；缺省流 TopToBottom 走
 * `QAbstractItemViewPrivate::dropOn/position` 的**纵向**行间判据
 * （qabstractitemview.cpp:2215-2262 / :2263-2287：`qBound(2, round(h/5.5),
 * 12)` 的上下边距 ⇒ Above/Below；Above 的插入位 = 命中行、Below = 命中行+1）。
 * 本库 XListView 恒为单列纵向渲染（绘制/命中不分支 m_flow，见 moveCursor
 * 覆写的同款注）⇒ 两种 flow 一律走基类 `xaiv_dropOn` /
 * `xaiv_dropIndicatorPosition` 的纵向行间几何，与 Qt **缺省流**逐位一致；
 * 刻意不引入图标模式的横向判据（否则行内左缘会被判成"插到本行之前"）。
 * 另注（Qt 事实）：`QListView::Movement` 枚举**没有** InternalMove
 * （qlistview.h:35 只有 Static/Free/Snap）——内部拖放重排由
 * `QAbstractItemView::DragDropMode::InternalMove` 驱动
 * （qabstractitemview.h:145-151）；movement 的消费面只是「是否允许用户拖动
 * 条目」（setDragEnabled/acceptDrops，见 XListView_setMovement）。
 * 还有一点照 Qt：ListMode 下 `QListView::dropEvent` 的 moveRows 分支
 * **不发** indexesMoved（Qt 只在图标模式 filterDropEvent 里发，
 * qlistview.cpp:2961）——本覆写同样不发。
 * **有界差异**：基类助手对 overwrite 模式**一律**拒（本文件据此直接回落），
 * 而 Qt 在「overwrite + 落在视口空白（dropIndex 无效）」时仍会按
 * `r = row == -1 ? rowCount() : …` 把选中行搬到末尾（qlistview.cpp:916）——
 * 该分支还要求 `isIndexDropEnabled(rootIndex())` 为真（QAbstractItemView
 * 缺省不可落），且本库 root 平铺无条目可查（xaiv_dropOn 的 OnViewport 分支
 * 直接判不可落）⇒ 按助手口径保守不搬（不引入"落空白处 overwrite 搬行"
 * 的新行为）。
 */

#if XWINDOWEVENT_ON

/** @brief 裸列表视图的 InternalMove 重排尝试（基类助手搬行；选区/当前
 *         索引随行迁移由**模型层通道**承担）。
 *  @param lv    列表视图（借用）。
 *  @param event 放置事件（借用）。
 *  @return 已重排并接受事件返回 true；判定不成立（非 InternalMove /
 *          覆盖模式 / 落点不在行间 / 选中集为空 / 模型不支持 Move）或
 *          移动失败返回 false，调用方链回基类 dropEvent。
 *  @note   〔2026-11-30 §4515 欠账②〕widget 级选区补偿跟随**退役**：
 *          XItemSelectionModel 接 rows/columnsAboutToBeMoved/Moved 四信号
 *          做选区/当前索引块映射迁移后（Qt initModel 的四条连接位，
 *          qitemselectionmodel.cpp:578-585），本函数旧有的「迁移后取快照
 *          + xlv_selFollowInternalMove 自映射」变成**双重迁移**（选区被
 *          映射两次、视图级 m_currentRow 与选择模型级当前索引分叉，实测
 *          internalMoveDropReordersRowsAndSelectionFollows 的视图级
 *          currentRow 停旧行号）⇒ 按 Qt 同构口径退役——QListView::
 *          dropEvent 的 moveRows 分支从不自跟随（qlistview.cpp:886-951
 *          无任何选区处理），「选中的还是同一个条目」全由 selection
 *          model 通道承担。回归锁
 *          XListView.internalMoveDropReordersRowsAndSelectionFollows
 *          断言语义不变、通道换模型层。
 */
static bool xlv_tryInternalMoveReorder(XListView* lv, XDropEvent* event)
{
    if (!lv || !event) return false;
    if (!lv->m_base.m_model) return false;
    /* 判定 + 逐行 moveRows 交给基类助手（与 dropOn 私有几何同源）；不成立
     * 即回落基类 dropEvent。选区/当前索引随行迁移由模型层 move 信号通道
     * 完成（见函数注〔2026-11-30 退役 widget 级补偿〕）。 */
    if (!XAbstractItemView_tryInternalMoveReorder(&lv->m_base, event))
        return false;
    /* 助手成功 ⇒ 事件已被接受，恒返回 true（绝不能因后续处理再回落基类
     * 去覆盖判定——Qt 同款，qlistview.cpp:886-951 成功分支直接 return）。 */
    return true;
}

/** @brief 放置（对标 QListView::dropEvent，qlistview.cpp:886-951）。
 *  @details 裸 XListView：先试 `XAbstractItemView_tryInternalMoveReorder`
 *           （InternalMove 行间重排；选区/当前索引随行由模型层 move 信号
 *           通道承担），成功即返回；否则回落
 *           基类 `VXAbstractItemView_dropEvent`（dropMimeData 插入路径，
 *           含"模型拒绝 ⇒ 显式 ignore"的既有门禁）。
 *           派生宿主 XListWidget：**一律**回落基类——行级挂载部件表
 *           m_rowWidgets 与条目便捷族不随模型 moveRows 搬家。
 *  @param self  视图（借用）。
 *  @param event 事件（借用；DROP 时转型为 XDropEvent）。
 */
static void VXListView_dropEvent(XWidget* self, XEvent* event)
{
    XListView* lv = (XListView*)self;
    if (!lv || !event) return;
    if (!xlv_isBareListView(lv)) {
        XClass_Parent(XAbstractItemView, EXWidget_DropEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    if (xlv_tryInternalMoveReorder(lv, (XDropEvent*)event)) {
        /* [SP-09b 复审①修正] 重排分支消费 drop 也是会话终点：不清
         * m_dragPosValid 会把本次起点残留给下一次拖放（fail-open 错位）。 */
        lv->m_dragPosValid = 0;
        return;
    }
    /* [SP-09b] IconMode + Free/Snap 的拖放驱动摆位（内部拖源）。
     * 放在 InternalMove 行重排之后：InternalMove 语义是「重排行序」，
     * 图标模式的拖放摆位是「改矩形坐标」，两者互斥（Qt 的 QListView::
     * dropEvent 先走 moveRows 分支，再走 commonListView->filterDropEvent，
     * qlistview.cpp:944-949，本库按同顺序落）。 */
    if (xlv_iconDropReposition(lv, (XDropEvent*)event)) {
        lv->m_dragPosValid = 0;   /* 摆位链已消费：会话收口（复审①）。 */
        return;
    }
    /* [SP-09b 复审①修正] 回落基类前收口：覆盖摆位链全部 return false
     * 出口（外部源/布局未就绪/无选中/OOM），drop 到达即会话终结。 */
    lv->m_dragPosValid = 0;
    XClass_Parent(XAbstractItemView, EXWidget_DropEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/* ==================== [SP-09b 2026-12-06] 图标模式拖放驱动摆位 ====================
 * Qt 6.8.3 依据（qlistview.cpp）：
 * - QListView::dragMoveEvent（:863-870）：先交 commonListView->
 *   filterDragMoveEvent，返回 false 才回落基类。
 * - QIconModeViewBase::filterDragMoveEvent（:2983-3024）：忽略默认 →
 *   source 判定/canDrop → 更新 draggedItemsPos（= e->position + offset）
 *   → Snap 模式用 intersectingSet 判落点是否可放 → accept。
 * - QIconModeViewBase::filterDropEvent（:2932-2974）：`e->source()!=qq`
 *   早退；`delta = Snap ? snapToGrid(end)-snapToGrid(start) : end-start`
 *   （:2947-2948）；逐选中行 `dest = rect.topLeft()+delta` → moveItem
 *   （:2958-2963）→ stopAutoScroll + draggedItems.clear + emitIndexesMoved
 *   （:2966-2968）→ accept + 内容包围盒收缩/滚动更新（:2970-2973）。
 * - QIconModeViewBase::moveItem（:3338-3356）：只改 topLeft、尺寸不变、
 *   contentsSize 取新旧包围盒、moved 位集置位（BSP 树维护不在本子集，
 *   由线性候选集/矩形表替代）。
 * - QIconModeViewBase::intersectingSet / BSP 树（:3263-3336）：
 *   **[B3 2026-12-12] 落点候选已接（线性等价实现）**——Snap 的
 *   `QRect(snapToGrid(pos+offset), gridSize())` 候选矩形与 Free 的 1×1
 *   indexAt 候选都经 xlv_iconIntersectingRows 的 m_itemRects 行序扫描
 *   构造候选集（addLeaf 的矩形求交 :3329 + visited 去重 :3333 语义）；
 *   **完整 QBspTree 未移植**：多条目同时相交时本库取「行号最大」为
 *   `.last()`，Qt 末位取决于 BSP 空间遍历序 ⇒ 登记有界差异，不宣称
 *   完全对齐（详见 helper 头）。放置冲突仍保留本子集的可验证门：
 *   目标矩形与已摆位且非选中行相交即拒绝放置（保守 fail-closed，避免
 *   叠压跨行）。Qt 本尊在 filterDropEvent 的 acceptDrops 分支允许落在
 *   DropEnabled 行上（:2940-2944）；本库取有界子集，交集即拒。
 * - [B8④ 2026-12-08] filterDropEvent 末段的 contentsSize 收缩分支
 *   （:2966-2973，SP-09b 残余⑤）已接：落位并集增长而任一维未增长 ⇒
 *   矩形表全表扫真实包围盒收口 + 滚动范围同拍（见 xlv_iconDropReposition
 *   落位段）。
 * - [B8B 2026-12-10] dragMove 三分判已收口（旧台账记 :2993-2999 是
 *   **错误行号**：本机源码现场 grep 实读，QListView::dragMoveEvent 在
 *   qlistview.cpp:862-871，接受三分判在 QIconModeViewBase::
 *   filterDragMoveEvent 的 :3013-3018「自身选中 / DropEnabled / 空区」
 *   三枝）——实现与两处有意差异见 VXListView_dragMoveEvent 函数头。
 * - [B3 2026-12-12] 拖放 delta 与位表/选区：delta 取 DROP 位置减按下
 *   位置（Snap 先逐轴 snapToGrid，:2947-2948），逐选中行
 *   `topLeft+delta` 走 setPositionForIndex / moveItem；moved 位（含
 *   delta=0 的原地放置，Qt :3353-3355）与选区均保持（几何搬移不改模型
 *   行序）。
 *
 * 有界口径：矩形冲突 + 放置后落位 + Snap 线性候选集；拖动过程中条目
 * **不**逐帧跟随绘制（filterDragMoveEvent 的可验证子集 = 记录起止点 +
 * 落点可放候选判定，不画拖动残影）。完整 BSP 树与拖动残影为登记缺口。
 */

/** @brief 判定拖动事件是否命中图标模式摆位链路（裸视图 + IconMode + Free/Snap）。 */
static bool xlv_iconDragActive(const XListView* lv)
{
    if (!lv || !xlv_isBareListView(lv)) return false;
    if (lv->m_viewMode != XListViewViewMode_IconMode) return false;
    if (lv->m_movement != XListViewMovement_Free &&
        lv->m_movement != XListViewMovement_Snap)
        return false;
    return true;
}

/** @brief 内部拖源判定（Qt :2933 `e->source()!=qq return false` 的本框架
 *         口径；平台层观测不到发起视图、统一填接收窗口/窗口句柄——
 *         XWindowEvent.h 类注 + XAbstractItemView.c:5798-5806 §B6 差异
 *         登记①：source==视图 的精确判等在本框架不可用）。
 *  @return source 为空（合成/测试路径）、或等于视图自身 / 顶层控件 /
 *          窗口句柄 ⇒ true（内部拖源）；否则 false（保守回落基类）。 */
static bool xlv_iconDropInternalSource(const XListView* lv,
                                       const XDropEvent* drop)
{
    XObject* src;
    if (!lv || !drop) return false;
    src = XDropEvent_source(drop);
    if (!src) return true;
    if (src == (XObject*)lv) return true;
    if (src == (XObject*)XWidget_window((XWidget*)lv)) return true;
    if (src == (XObject*)XWidget_windowHandle((XWidget*)lv)) return true;
    return false;
}

/** @brief 把拖放事件的 viewport 局部坐标换算成内容坐标（+ 滚动偏移）。 */
static XPoint xlv_iconDropContentPos(const XListView* lv, const XDropEvent* drop)
{
    XPoint p = XDropEvent_position(drop);
    int offX = 0;
    int offY = 0;
    if (lv) xlv_scrollOffsets((XListView*)lv, &offX, &offY);
    p.x += offX;
    p.y += offY;
    return p;
}

/** @brief 拖放摆位的位移量（对标 QIconModeViewBase::draggedItemsDelta :3365-3372）。
 *  @details Snap 模式逐轴网格吸附后相减（同 :3370，本库滚动偏移已计入
 *           内容坐标，不再叠 snapdelta）；Free 模式直减（:3372）。 */
static XPoint xlv_iconDraggedDelta(const XListView* lv)
{
    XPoint d;
    int sx = lv->m_dragStartX;
    int sy = lv->m_dragStartY;
    int cx = lv->m_dragCurX;
    int cy = lv->m_dragCurY;
    if (lv->m_movement == XListViewMovement_Snap) {
        XPoint s = XListView_snapToGrid(lv, sx, sy);
        XPoint c = XListView_snapToGrid(lv, cx, cy);
        sx = s.x; sy = s.y; cx = c.x; cy = c.y;
    }
    d.x = cx - sx;
    d.y = cy - sy;
    return d;
}

/** @brief 矩形相交判定（候选集与放置冲突门共用的矩形求交，
 *         Qt 口径见 QRect::intersects；对标 QIconModeViewBase::addLeaf
 *         的 `vi->rect().intersects(area)`，qlistview.cpp:3329）。 */
static bool xlv_iconRectIntersects(XRect a, XRect b)
{
    if (a.width <= 0 || a.height <= 0 || b.width <= 0 || b.height <= 0)
        return false;
    return !(a.x + a.width <= b.x || b.x + b.width <= a.x ||
             a.y + a.height <= b.y || b.y + b.height <= a.y);
}

/** @brief 图标模式落点候选集（对标 QIconModeViewBase::intersectingSet，
 *         qlistview.cpp:3263-3272 + addLeaf :3318-3336）。
 *  @details Qt 本尊用 QBspTree（qbsptree_p.h）递归收集与 area 相交的叶子
 *          条目；本库**未移植 BSP 树**，改以 m_itemRects（内容坐标逐行
 *          矩形表）**线性扫描**构造等价候选集：
 *          - 行序升序扫描，跳过隐藏行/无效矩形（隐藏行零占位，与
 *            addLeaf 的 `vi->isValid()` 门同义）；
 *          - 每条目只出现一次（BSP 的 `vi->visited != visited` 去重语义，
 *            :3329-3334）；
 *          - `outLast` 取扫描末位，供调用方对位 Qt 的
 *            `intersectVector.last()`（:3008）。
 *          **有界差异（不得宣称完全对齐）**：QBspTree 的叶子/子树遍历
 *          顺序与行序无必然关系，多个条目同时与 area 相交时本库末位 =
 *          **行号最大者**，Qt 末位取决于 BSP 空间分割后的遍历序，理论上
 *          可选到不同条目；单条目相交（拖放落点最常见情形）两者一致。
 *          完整 BSP 需树构建/分裂/维护（doDynamicLayout 每次布局重建，
 *          :3248-3256），本子集按任务书允许的「线性等价候选集」实现。
 *  @param lv   视图（必须已进入图标拖放链；内部会确保布局就位）。
 *  @param x/y  候选矩形左上（**内容坐标**）。
 *  @param w/h  候选矩形宽高（Snap 取 gridSize；<=0 视为无候选）。
 *  @param outRows 候选行号输出（可 NULL 只取末位/计数；按 cap 截断写入）。
 *  @param cap  outRows 容量。
 *  @param outLast 末位候选行输出（可 NULL；无候选写 -1）。
 *  @return 相交条目数（>0 即 Qt 的 `intersectVector.size()`）。
 */
static int xlv_iconIntersectingRows(XListView* lv, int x, int y, int w, int h,
                                    int* outRows, int cap, int* outLast)
{
    XRect area;
    int rows;
    int row;
    int count = 0;
    if (outLast) *outLast = -1;
    if (!lv || w <= 0 || h <= 0) return 0;
    xlv_ensureLayout(lv);
    rows = xlv_modelRows(lv);
    if (rows <= 0 || !lv->m_itemRects || lv->m_itemRectCount < rows)
        return 0;
    XRect_init(&area, x, y, w, h);
    for (row = 0; row < rows; ++row) {
        const XRect* rc = &lv->m_itemRects[row];
        if (rc->width <= 0 || rc->height <= 0) continue;
        if (!xlv_iconRectIntersects(area, *rc)) continue;
        if (outRows && count < cap) outRows[count] = row;
        if (outLast) *outLast = row;
        ++count;
    }
    return count;
}

/** @brief 拖动移动（对标 QListView::dragMoveEvent → filterDragMoveEvent）。
 *  @details **基类先行**（复审③修正：基类 dragMove 承载 dropAction 解析、
 *           指示线维护与边缘自动滚动 shouldAutoScroll→startAutoScroll，
 *           XAbstractItemView.c:6441-6443——原实现短路基类属未登记回归），
 *           随后图标摆位链做两件事：记录会话坐标 + 按 Qt 三分判决定
 *           accept/ignore。
 *           起点播种在 mousePress（复审②修正：起点恒随本次按下刷新）；
 *           此处仅对「无按下会话」（合成/程序化拖动）以首个 dragMove 点
 *           播种。**不改任何条目矩形**（任务书锁「拖动经过已摆位项时
 *           矩形不变」）。不接残影绘制。
 *
 *           **[B8B 2026-12-10] dragMove 落点三分判**（收口台账 B8/SP-09
 *           leftover「三分判并作一枝」）。本机 Qt 6.8.3 源码取证
 *           （/home/xinyue/Qt-src/6.8.3/Src/qtbase/src/widgets/itemviews/
 *           qlistview.cpp，行号为现场 grep/sed -n 实读）：
 *           - QListView::dragMoveEvent（:862-871）：先交
 *             `d->commonListView->filterDragMoveEvent(e)`，返回 false 才
 *             回落基链（IconMode ⇒ QAbstractItemView::dragMoveEvent）。
 *           - QIconModeViewBase::filterDragMoveEvent（:2983-3024）：
 *             :2990-2994 `if (e->source() != qq || !dd->canDrop(e)) {
 *             e->setAccepted(wasAccepted); return false; }` ⇒ 外部源/
 *             不可落不接管；:3000 `draggedItemsPos = e->position()` 在
 *             接受判定**之前**无条件更新；:3013-3018 接受三分判原文——
 *             `if (draggedItems.contains(index)) e->accept(); // allow
 *             changing item position` / `else if (dd->model->flags(index)
 *             & Qt::ItemIsDropEnabled) e->accept();` / `else if
 *             (!index.isValid()) e->accept(); // allow dropping in empty
 *             areas`，其余（有效条目、非自身选中、无 DropEnabled）保持
 *             ignore。
 *           - **[B3 2026-12-12] 落点候选集已接**：Free 走
 *             QListView::indexAt（qlistview.cpp:1104-1113：1×1 矩形调
 *             intersectingSet 再 visualRect.contains；本库 xlv_indexAt
 *             :1554-1611 已按矩形表线性扫描并取末位相交行，行为等价）。
 *             Snap 按 :3005-3008 构造
 *             `QRect(snapToGrid(pos + offset), gridSize())` 调
 *             intersectingSet 并取 `.last()`；本库以
 *             xlv_iconIntersectingRows 的**线性等价候选集**实现（完整
 *             QBspTree 未移植：多条目同时相交时本库末位 = 行号最大者，
 *             Qt 末位取决于 BSP 遍历序 ⇒ 登记有界差异，见 helper 头）。
 *           三枝落地（与 Qt 的两处有意差异见登记）：
 *           - ① 内部源 + item 命中 ⇒ accept，指示线维持基类先行置位
 *             （Qt 图标链 :3013-3016 自身选中/DropEnabled 才 accept——
 *             本枝放宽为「命中即收」，因 SP-09b 锁①「拖动经过已摆位行
 *             应接受」的落点行既非选中又无 DropEnabled，收得更紧即回退
 *             B8 已落地口径；差异登记）。
 *           - ② 内部源 + 空区（Free 的 indexAt 不命中 / Snap 网格候选
 *             为空）⇒ 清指示线 + ignore。
 *             基链口径 qabstractitemview.cpp:2110-2115（sed -n 实读）：
 *             `d->dropIndicatorRect = QRect(); … if
 *             (d->isIndexDropEnabled(rootIndex())) acceptProposedAction();
 *             // allow dropping in empty areas`——root 不可落即空区不
 *             accept；本框架 xaiv_isIndexDropEnabled 对 row<0 恒 false
 *             （XAbstractItemView.c），与 Qt 缺省模型
 *             QAbstractItemModel::flags(无效索引) 返回空位集一致
 *             （qabstractitemmodel.cpp:2457-2462 `if (!d->indexValid)
 *             return { };`）。**差异登记**：Qt 图标链 :3017-3018 空区
 *             显式 accept（"allow dropping in empty areas"），本枝按
 *             任务书锁定②从紧不 accept——生产后果：posix 平台以
 *             DRAG_MOVE 接受态回 XdndStatus（
 *             XPlatformNativeWindow_posix.c:4706-4710），空区悬停期间
 *             XDND 源看到「不可落」。
 *           - ③ 外部源 ⇒ 图标链不接管（Qt :2990-2994 restore+return
 *             false 的本框架对应），接受态维持基类判定；唯
 *             InternalMove 下 Qt 基链在 qabstractitemview.cpp:2062-2065
 *             `if (dragDropMode() == InternalMove && (event->source() !=
 *             this || …)) return;`（sed -n 实读）按源早退，而本框架
 *             基链读不到 source（§B6 差异登记①：平台恒填接收窗口），
 *             该闸在本枝落地：外部源 × InternalMove ⇒ 显式 ignore +
 *             清指示线（Qt bare return 在本框架按既有口径显式 ignore，
 *             见 XAbstractItemView.c dragEnterEvent 注）。 */
static void VXListView_dragMoveEvent(XWidget* self, XEvent* event)
{
    XListView* lv = (XListView*)self;
    XDropEvent* drop = (XDropEvent*)event;
    XPoint p;
    int hitRow = -1;
    int hitCol = -1;
    if (!lv || !drop) return;
    /* 基类先行：指示线/动作解析/自动滚动保持既有行为（复审③）。 */
    XClass_Parent(XAbstractItemView, EXWidget_DragMoveEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
    if (!xlv_iconDragActive(lv)) return;
    /* ③ 外部源（B8B）：不记录会话坐标（[复审①修正] 保留）；接受态
     * 维持基类判定（Qt :2990-2994 的 return false ⇒ 基链闸裁决）。
     * InternalMove 是例外：Qt 基链按 source 早退（:2062-2065），本框架
     * 基链无 source ⇒ 闸在此收口——基类可能已按 Above/Below 插入接受
     * （InsertRow 在平铺模型上合法），必须翻回 ignore 才与 Qt 净结果
     * 一致。 */
    if (!xlv_iconDropInternalSource(lv, drop)) {
        if (XAbstractItemView_dragDropMode(&lv->m_base) ==
            (int)XAbstractItemViewDragDropMode_InternalMove) {
            lv->m_base.m_hasDropRect = 0;
            lv->m_base.m_dropIndicatorPosition =
                (uint8_t)XAbstractItemViewDropIndicatorPosition_OnViewport;
            XEvent_ignore(event);
            XWidget_update((XWidget*)self);
        }
        return;
    }
    p = xlv_iconDropContentPos(lv, drop);
    if (!lv->m_dragPosValid) {
        /* 无按下会话（mousePress 未播种，合成/程序化拖动）⇒ 首个
         * dragMove 点为起点。正常链路 mousePress 已播种，本分支不进。 */
        lv->m_dragStartX = p.x;
        lv->m_dragStartY = p.y;
        lv->m_dragPosValid = 1;
    }
    lv->m_dragCurX = p.x;
    lv->m_dragCurY = p.y;
    /* 会话坐标先记、接受判定后做（Qt :3000 draggedItemsPos 在三分判
     * 之前无条件更新，空区悬停仍是活动会话）。
     * [B3 2026-12-12] 落点候选按 movement 分派（Qt :3005-3011）：
     * - Snap：候选矩形 = snapToGrid(内容坐标) + gridSize()，交
     *   intersectingSet、取末位（:3005-3008）。本库线性候选集见
     *   xlv_iconIntersectingRows；网格维 <=0（Qt 在 QRect 无效时无候选）
     *   按 1 像素安全钳位——登记差异，避免把「网格未设」误判成落点全拒。
     * - Free：indexAt（:3010），其内部即 1×1 候选集 + contains。 */
    if (lv->m_movement == XListViewMovement_Snap) {
        XPoint snapped = XListView_snapToGrid(lv, p.x, p.y);
        int gw = lv->m_gridWidth > 0 ? lv->m_gridWidth : 1;
        int gh = lv->m_gridHeight > 0 ? lv->m_gridHeight : 1;
        if (xlv_iconIntersectingRows(lv, snapped.x, snapped.y, gw, gh,
                                     NULL, 0, &hitRow) > 0) {
            hitCol = lv->m_modelColumn;
        } else {
            hitRow = -1;
            hitCol = -1;
        }
    } else if (!XAbstractItemView_indexAt_base(
                   &lv->m_base, XDropEvent_position(drop).x,
                   XDropEvent_position(drop).y, &hitRow, &hitCol)) {
        hitRow = -1;
        hitCol = -1;
    }
    if (hitRow < 0 || hitCol < 0) {
        /* ② 空区（B8B）：无条目命中 ⇒ 清指示线 + 不 accept（基类先行
         * 已按 OnViewport 判过一次，此处把图标摆位链旧有的强制放行
         * 收回；指示线归一 OnViewport 与基类同口径）。 */
        lv->m_base.m_hasDropRect = 0;
        lv->m_base.m_dropIndicatorPosition =
            (uint8_t)XAbstractItemViewDropIndicatorPosition_OnViewport;
        XEvent_ignore(event);
        XWidget_update((XWidget*)self);
        return;
    }
    /* ① 自身源 · item 命中（B8B）：接受并保留基类先行置位的指示线
     * （Qt :3013-3016 自身选中/DropEnabled ⇒ accept；本子集放宽为
     * 「命中即收」，差异见函数头登记）。 */
    XEvent_accept(event);
    XWidget_update((XWidget*)self);
}

/** @brief 放置落位（对标 QIconModeViewBase::filterDropEvent :2932-2974）。
 *  @return true=本链路已消费事件（accept 或冲突拒后仍消费）；false=不接管，
 *          回落基类。 */
static bool xlv_iconDropReposition(XListView* lv, XDropEvent* drop)
{
    XPoint delta;
    int rows;
    int* rowsMoved = NULL;
    int* colsMoved = NULL;
    int nMoved = 0;
    int i;
    int contentsW;   /* 落位前内容尺寸快照（Qt :2937 contents）。 */
    int contentsH;
    bool conflict = false;
    bool anyPlaced = false;
    if (!xlv_iconDragActive(lv) || !drop) return false;
    /* 内部拖源判定（Qt :2933 `e->source()!=qq return false`；本框架口径见
     * xlv_iconDropInternalSource 注）。 */
    if (!xlv_iconDropInternalSource(lv, drop)) return false;
    /* 起点口径对齐 Qt：`delta = end − pressedPosition`（:2947-2948，end 取
     * **DROP 事件自身位置** + offset，:2939）。起点只由 mousePress（正常
     * 链）或首个 dragMove（合成链）播种。[复审②修正] 原「两路都没有 ⇒
     * 从 m_dragPressX/Y 播种，<0 判未播种」是死分支（基类 init 置 0、
     * XAbstractItemView.c:764-765，全仓无负值写点）⇒ 无按下无 dragMove 的
     * 直投 DROP 会带 start=(0,0)+offset 摆到垃圾位。现 fail-closed：无会话
     * 即不接管，回落基类（drop 包装层随后收口会话态）。 */
    if (!lv->m_dragPosValid) return false;
    /* end = DROP 位置（Qt :2939 `e->position() + offset`）。 */
    {
        XPoint p = xlv_iconDropContentPos(lv, drop);
        lv->m_dragCurX = p.x;
        lv->m_dragCurY = p.y;
    }
    /* 布局就位（Qt executePostedLayout）：取选中行的当前矩形。 */
    xlv_ensureLayout(lv);
    rows = xlv_modelRows(lv);
    if (rows <= 0 || !lv->m_itemRects || lv->m_itemRectCount < rows)
        return false;
    delta = xlv_iconDraggedDelta(lv);
    /* 原地放置（delta=0）不提前收口：Qt 对 delta=0 仍走 moveItem + emit
     * indexesMoved（:2958-2968），本库统一交下方通用路径（setPositionForIndex
     * 幂等 + 信号），行为等价。 */
    /* 选中行集合（Qt :2950 selectedIndexes()）。 */
    nMoved = XAbstractItemView_selectedIndexes_base(
        &lv->m_base, NULL, NULL, 0);
    if (nMoved <= 0) return false;
    rowsMoved = (int*)XMalloc_System(sizeof(int) * (size_t)nMoved);
    /* [ASan-修复 2026-12-06] selectedIndexes 的写入门是 `outRows && outCols`
     * （XAbstractItemView.c:4793 与 XItemSelectionModel.c:1019 两层同口径：
     * 任一 NULL = 仅计数、不写）。此前填充调用传 outCols=NULL ⇒ 缓冲不写，
     * 后续按行号读未初始化堆（XMalloc_System 0xBE 毒值 ⇒ 垃圾行号
     * -1094795586）⇒ 落位/冲突门双双失效（落位不发生 + 冲突 fail-open）。
     * 修法：rows/cols 双缓冲成对传入，遵守既有两层契约；不放宽框架门。 */
    colsMoved = (int*)XMalloc_System(sizeof(int) * (size_t)nMoved);
    if (!rowsMoved || !colsMoved) {
        XFree_System(rowsMoved);
        XFree_System(colsMoved);
        return false;
    }
    nMoved = XAbstractItemView_selectedIndexes_base(
        &lv->m_base, rowsMoved, colsMoved, nMoved);
    /* ① 矩形冲突（本子集的可验证门）：每个待移动行的目标矩形与
     *    「已摆位且未被拖动」的其他行目标矩形相交 ⇒ 拒绝落位。 */
    for (i = 0; i < nMoved; ++i) {
        int r = rowsMoved[i];
        XRect target;
        int j;
        bool selected;
        if (r < 0 || r >= rows || lv->m_itemRects[r].width <= 0 ||
            lv->m_itemRects[r].height <= 0)
            continue;
        target = lv->m_itemRects[r];
        target.x += delta.x;
        target.y += delta.y;
        for (j = 0; j < rows; ++j) {
            if (j == r) continue;
            selected = false;
            {
                int k;
                for (k = 0; k < nMoved; ++k)
                    if (rowsMoved[k] == j) { selected = true; break; }
            }
            if (selected) continue;
            if (!xlv_itemMovedGet(lv, j)) continue;  /* 仅拦已摆位行 */
            {
                XRect other = lv->m_itemRects[j];
                if (xlv_iconRectIntersects(target, other)) {
                    conflict = true;
                    break;
                }
            }
        }
        if (conflict) break;
    }
    if (conflict) {
        /* fail-closed：冲突不落位、不改几何；事件消费掉（不回落基类
         * 走 dropMimeData 插入），对标 Qt 图标模式自己处理。会话态由
         * drop 包装层统一收口（复审①）。 */
        XFree_System(rowsMoved);
        XFree_System(colsMoved);
        XEvent_ignore((XEvent*)drop);
        return true;
    }
    /* ② 落位：逐行走公开 API `XListView_setPositionForIndex`（任务书点名的
     *    调用链；其内部 = Qt moveItem :3338-3356：只改 topLeft、尺寸不变、
     *    moved 位置位、内容包围盒扩张 + 滚动范围跟随）。不维护 BSP 树
     *    （线性候选集替代，登记有界差异）。落位前快照内容尺寸（Qt :2937
     *    `const QSize contents = contentsSize;`）。
     *    **选区/当前索引不重排**：Qt filterDropEvent 只 moveItem 几何，
     *    模型行序不变 ⇒ selectedIndexes 捕获的同一批行落位后仍选中
     *    （:2949-2961）。本库同口径：rowsMoved 来自放置前选区，落位仅写
     *    矩阵表/moved 位，不触碰 selectionModel。 */
    contentsW = lv->m_contentWidth;
    contentsH = lv->m_contentHeight;
    for (i = 0; i < nMoved; ++i) {
        int r = rowsMoved[i];
        int destX;
        int destY;
        if (r < 0 || r >= rows || lv->m_itemRects[r].width <= 0 ||
            lv->m_itemRects[r].height <= 0)
            continue;
        destX = lv->m_itemRects[r].x + delta.x;
        destY = lv->m_itemRects[r].y + delta.y;
        XListView_setPositionForIndex(lv, destX, destY, r);
        anyPlaced = true;
    }
    if (anyPlaced) {
        /* emitIndexesMoved（Qt :2968）：载荷为本次实际移动的行号。 */
        XListView_indexesMoved_signal(lv, rowsMoved, nMoved);
        /* [B8④] contentsSize 收缩分支（Qt :2966-2973，台账 SP-09b 残余⑤
         * 「落位后只扩张」收口）：setPositionForIndex 的包围盒只有并集
         * **扩张**（XListView.c:4012-4015，Qt moveItem :3350 同款），条目
         * 搬向原点时旧位置的外延仍滞留在并集里——Qt 的外层判定
         * `contentsSize != contents`（本轮并集有增长）+ 内层判定
         * 「任一维未增长」⇒ updateContentsSize()（:3403-3409 全表扫真实
         * 包围盒，允许收缩）+ viewUpdateGeometries()（:2971）。本库逐条
         * 对位：矩形表全表扫真实包围盒（跳过隐藏行零占位矩形，与布局
         * 引擎 boundW/boundH 同式），滚动范围同拍收口。 */
        if (lv->m_contentWidth != contentsW || lv->m_contentHeight != contentsH) {
            if (lv->m_contentWidth <= contentsW ||
                lv->m_contentHeight <= contentsH) {
                int boundW = 0;
                int boundH = 0;
                for (i = 0; i < rows; ++i) {
                    const XRect* rc = &lv->m_itemRects[i];
                    if (rc->width <= 0 || rc->height <= 0) continue;
                    if (rc->x + rc->width > boundW) boundW = rc->x + rc->width;
                    if (rc->y + rc->height > boundH) boundH = rc->y + rc->height;
                }
                lv->m_contentWidth = boundW;
                lv->m_contentHeight = boundH;
            }
            xlv_updateScrollRanges(lv,
                                   lv->m_contentHeight > 0 ? lv->m_contentHeight : 0,
                                   lv->m_contentWidth > 0 ? lv->m_contentWidth : 0,
                                   XWidget_width((const XWidget*)lv),
                                   XWidget_height((const XWidget*)lv));
        }
        XWidget_update((XWidget*)lv);
    }
    XFree_System(rowsMoved);
    XFree_System(colsMoved);
    XEvent_accept((XEvent*)drop);
    return true;
}

/** @brief 拖动离开（对标 QListView::dragLeaveEvent → filterDragLeaveEvent）。
 *  @details [复审①修正] 框架管线在拖动离开/取消时向**旧靶**发 DRAG_LEAVE
 *           （XWidget.c:3085-3096 定靶沿 acceptDrops 父链），基类
 *           dragLeave（XAbstractItemView.c:6448 起）只停自动滚动/复位状态，
 *           不清本视图的拖动会话字段 ⇒ 残留起点埋雷。此处对标 Qt
 *           filterDragLeaveEvent 的会话复位（qlistview.cpp:2976-2981
 *           draggedItemsPos = (-1,-1)），先清会话态再走基类。 */
static void VXListView_dragLeaveEvent(XWidget* self, XEvent* event)
{
    XListView* lv = (XListView*)self;
    if (lv) lv->m_dragPosValid = 0;   /* 拖动会话作废。 */
    XClass_Parent(XAbstractItemView, EXWidget_DragLeaveEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

#endif /* XWINDOWEVENT_ON */

XVtable* XListView_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XListView)
    XVTABLE_INHERIT_XCLASS(XAbstractItemView);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXListView_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VXListView_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_IndexAt, VXListView_indexAt);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_VisualRect,
                             VXListView_visualRect);
    /* [B25 2026-11-21] setModel 覆写：接模型数据/结构信号，令条目尺寸
     * 缓存（逐行测高 / 统一尺寸）随模型失效（对标 Qt
     * QListViewPrivate::prepareItemsLayout → clear 清 cachedItemSize，
     * qlistview.cpp:1790-1794/1839）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SetModel,
                             VXListView_setModel);
    /* moveCursor 覆写（B24 2026-11-20）：QListView 口径——末/首项 Tab/
     * Backtab 停住不回绕（qlistview.cpp:1140-1177）；基类 keyPressEvent
     * 经 XAbstractItemView_moveCursor_base 虚表分派自动到达本实现
     * （XListWidget 继承本表同语义，对标 QTreeWidget 继承 QTreeView）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_MoveCursor,
                             VXListView_moveCursor);
    /* 〔2026-11-21〕reset 覆写：清行隐藏表（对标 QListView::reset 清 hiddenRows，
       qlistview.cpp:644-651）。此前无覆写点 ⇒ 模型 reset 后行隐藏残留。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_Reset, VXListView_reset);
    /* 〔2026-11-28 view-root〕setRootIndex 覆写（对标 QListView::setRootIndex，
       qlistview.cpp:655-662）：基类根消费（归属校验+存根+重绑定）之后做
       派生两步——渲染列按新根列数夹紧（:658）+ 布局缓存与隐藏行清零
       （:661-662）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SetRootIndex,
                             VXListView_setRootIndex);
    /* 〔2026-11-22〕doItemsLayout 覆写（对标 QListView::doItemsLayout，
     * qlistview.cpp:1547-1566）：复位批起点 + 按 SinglePass/Batched 跑一趟
     * 布局（B25 的 xlv_ensureLayout），并把滚动范围与内容尺寸同拍收口
     * （基类缺省只有一次全量 update，无 updateGeometries 阶段）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_DoItemsLayout,
                             VXListView_doItemsLayout);
    /* 〔2026-11-26 批式续跑〕timerEvent 覆写：batchLayoutTimer 到期 → 再跑
     * 一批布局 + 同步滚动范围（对标 QListView::timerEvent，qlistview.cpp:
     * 817-826）；其余定时器（基类自动滚动等）回落 XAbstractItemView。 */
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXListView_timerEvent);
    /* 〔2026-11-26 橡皮筋选择〕鼠标三件 + setSelection 覆写（对标
     * QListView::mouseMoveEvent/mouseReleaseEvent/setSelection，
     * qlistview.cpp:749-783/:1345-1476；基类 setSelection 为**空实现**，
     * 不覆写则矩形选区施加不到选择模型）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent,
                             VXListView_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent,
                             VXListView_mouseMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent,
                             VXListView_mouseReleaseEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SetSelection,
                             VXListView_setSelection);
#if XWINDOWEVENT_ON
    /* 〔2026-11-26 InternalMove 重排〕InternalMove 同父行重排（对标
     * QListView::dropEvent，qlistview.cpp:886-951）：dragDropMode 为
     * InternalMove 且落点落在**行间**（Above/Below）时逐选中行
     * XAbstractItemModel_moveRows（不 insert+remove），选区/当前索引随行
     * 迁移；判定不成立或移动失败 ⇒ 回落基类 dropEvent 的 dropMimeData
     * 插入路径。派生宿主 XListWidget 一律回落（条目/行级部件在自有存储，
     * 见实现节注释）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_DropEvent, VXListView_dropEvent);
    /* [SP-09b] IconMode 拖放摆位的 dragMove 覆写（对标 QListView::
     * dragMoveEvent → filterDragMoveEvent，qlistview.cpp:863-870/2983）：
     * 基类先行（指示线/动作解析/自动滚动），再记录拖动会话坐标供 drop
     * 落位；非图标模式仅基类。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_DragMoveEvent,
                             VXListView_dragMoveEvent);
    /* [SP-09b 复审①修正] dragLeave 覆写：拖动会话作废（对标 Qt
     * filterDragLeaveEvent 的 draggedItemsPos=(-1,-1)，qlistview.cpp:
     * 2976-2981）；不清则取消拖放留下残留起点（fail-open 错位）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_DragLeaveEvent,
                             VXListView_dragLeaveEvent);
#endif /* XWINDOWEVENT_ON */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractScrollArea_ScrollContentsBy,
                             VXListView_scrollContentsBy);
    return XVTABLE_DEFAULT;
}

/** @brief 滚动内容变化：重绘视口（此前滚动条值变化不触发重绘）。 */
static void VXListView_scrollContentsBy(XAbstractScrollArea* area, int dx,
                                        int dy)
{
    (void)dx;
    (void)dy;
    if (area) XWidget_update((XWidget*)area);
}

void XListView_init(XListView* self, XWidget* parent, XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XAbstractItemView_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XListView);
    self->m_spacing = 0;
    self->m_modelColumn = 0;
    self->m_rowHeight = XLISTVIEW_DEFAULT_ROW_H;
    self->m_flow = XListViewFlow_TopToBottom;
    self->m_gridWidth = -1;
    self->m_gridHeight = -1;
    self->m_wrapping = false;
    self->m_viewMode = XListViewViewMode_ListMode;
    self->m_resizeMode = XListViewResizeMode_Fixed;
    self->m_modeProperties = 0;
    self->m_layoutMode = XListViewLayoutMode_SinglePass;
    self->m_batchSize = XLISTVIEW_DEFAULT_BATCH_SIZE;
    self->m_itemAlignment = 0;
    self->m_selectionRectVisible = false;
    self->m_wordWrap = false;
    self->m_movement = XListViewMovement_Static;
    self->m_uniformItemSizes = false;
    self->m_rowHidden = NULL;
    self->m_rowStateCount = 0;
    /* [B25] 统一尺寸/批式布局缓存字段（显式清零，MSVC /RTC1 安全）。 */
    self->m_autoHeights = NULL;
    self->m_autoStamps = NULL;
    self->m_contentHeight = -1;
    self->m_uniformHeight = 0;
    self->m_layoutCursor = 0;
    self->m_layoutGen = 0;
    self->m_layoutEpoch = 0;
    self->m_uniformStamp = 0;
    self->m_measureDelegateSig = 0;
    self->m_autoHeightCount = 0;
    self->m_autoHeightCapacity = 0;
    self->m_measureState = 0;
    self->m_layoutDirty = 0;
    self->m_batchTimerId = XTIMER_INVALID_ID;  /* [批式续跑] 未挂表。 */
    /* [橡皮筋选择] 选择框矩形（空 = 无框）。 */
    XRect_init(&self->m_elasticBand, 0, 0, 0, 0);
    /* [list-layout 2026-11-28] 段式布局引擎（首次布局趟按需建表）。 */
    self->m_itemRects = NULL;
    self->m_itemRectCount = 0;
    self->m_itemRectCapacity = 0;
    self->m_contentWidth = -1;
    self->m_uniformWidth = 0;
    /* [SP-09] 摆位位表（首次 setPositionForIndex 按需建表）。 */
    self->m_itemMoved = NULL;
    self->m_itemMovedCount = 0;
    self->m_itemMovedCapacity = 0;
    /* [SP-09b] 拖放摆位起/止点（内容坐标；未拖动=无效）。 */
    self->m_dragStartX = 0;
    self->m_dragStartY = 0;
    self->m_dragCurX = 0;
    self->m_dragCurY = 0;
    self->m_dragPosValid = 0;
    /* 对标 Qt QListView 构造即 setSelectionMode(SingleSelection)
     * （qlistview.cpp:149 / 162）：列表视图缺省为单选（基类缺省
     * ExtendedSelection，qabstractitemview.cpp 的 QAbstractItemView
     * 构造不覆写）。 */
    self->m_base.m_selectionMode = XAbstractItemViewSelectionMode_SingleSelection;
}

XListView* XListView_create_ex(XMemoryType memory, XWidget* parent,
                               XWidgetFlags flags)
{
    XListView* self = (XListView*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XListView_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/** @brief reset 虚槽覆写：清行隐藏表（对标 QListView::reset，qlistview.cpp:644-651）。
 *  @details Qt：`QListView::reset() { Q_D(QListView); d->hiddenRows.clear();
 *           QAbstractItemView::reset(); }` ⇒ 先清 hiddenRows 再走基类。
 *           本库的行隐藏是平行 bool 表（容量按需增长）：这里**清零内容但保留
 *           容量**（与基类「平行表容量保留复用」同口径），不 XFree 重分配。
 *  @note  〔2026-11-21 开放 Reset 虚槽后新增〕此前 XListView 没有覆写点，
 *           模型 reset 后行隐藏态全部残留（矩阵 §2 能力面缺口）。 */
static void VXListView_reset(XListView* self)
{
    if (!self) return;
    /* [批式续跑] reset 重排：在途续跑表停掉（本趟从批起点重跑）。 */
    xlv_batchTimerStop(self);
    if (self->m_rowHidden && self->m_rowStateCount > 0)
        XMemset(self->m_rowHidden, 0,
                sizeof(bool) * (size_t)self->m_rowStateCount);
    /* [SP-09] Qt reset → clear() → moved.clear()（qlistview.cpp:644-651/:3398）：
     * 复位后所有行回到流槽位，摆位自定义坐标不再保持。 */
    xlv_itemMovedClear(self);
    /* 隐藏态清空 ⇒ 可见行数变化 ⇒ 内容高/滚动范围重算（同 setRowHidden）。 */
    self->m_layoutDirty = 1;
    self->m_layoutCursor = 0;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_Reset,
                  void(*)(XAbstractItemView*))((XAbstractItemView*)self);
}

/** @brief setRootIndex 虚槽覆写（对标 QListView::setRootIndex，
 *         qlistview.cpp:655-662）。
 *  @details Qt 6.8.3 原文：
 *           ```cpp
 *           void QListView::setRootIndex(const QModelIndex &index)
 *           {
 *               Q_D(QListView);
 *               d->column = qMax(0, qMin(d->column,
 *                                        d->model->columnCount(index) - 1));
 *               QAbstractItemView::setRootIndex(index);
 *               // sometimes we get an update before reset() is called
 *               d->clear();
 *               d->hiddenRows.clear();
 *           }
 *           ```
 *           本库落点（三步）：
 *           ① **先走基类**（归属校验 + 存根 + 当前索引/编辑器收敛 + 全量
 *              doItemsLayout）。Qt 的列夹紧在基类调用**之前**、按**传入**
 *              索引的 columnCount 算（拒收时 Qt 也照夹——夹的是异模型
 *              columnCount，属 Qt 实现依赖）；本库收敛为按**基类已生效**
 *              的根（拒收 = 旧根）夹紧，保证夹紧值永远来自当前模型的
 *              合法根维度，语义等价且不依赖非法索引。
 *           ② 渲染列夹紧（:658 `d->column` 同位）：列出到根界回落 0
 *              （空根根列数 0 ⇒ 夹 0，同 Qt qMax(0,…) 的下限）。
 *           ③ 布局缓存清 + 隐藏行清零（:661-662 `d->clear()` +
 *              `d->hiddenRows.clear()`——本库行级 bool 表 + 布局脏标记，
 *              下一帧布局趟按新根重建）。 */
static void VXListView_setRootIndex(XAbstractItemView* view, int row, int col)
{
    XListView* self = (XListView*)view;
    if (!self) return;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_SetRootIndex,
                  void (*)(XAbstractItemView*, int, int))(view, row, col);
    /* ② 渲染列夹紧（Qt :658 d->column）：根下列数收窄 ⇒ 夹到界内。 */
    {
        int cols = XAbstractItemView_rootColumnCount(view);
        if (self->m_modelColumn >= cols)
            self->m_modelColumn = cols > 0 ? cols - 1 : 0;
        if (self->m_modelColumn < 0) self->m_modelColumn = 0;
    }
    /* ③ 布局缓存 + 隐藏行清（Qt :661-662）：下一布局趟按新根重建。 */
    if (self->m_rowHidden && self->m_rowStateCount > 0)
        XMemset(self->m_rowHidden, 0,
                sizeof(bool) * (size_t)self->m_rowStateCount);
    /* [SP-09] setRootIndex → d->clear()（qlistview.cpp:661）⇒ moved 位清。 */
    xlv_itemMovedClear(self);
    self->m_layoutDirty = 1;
    self->m_layoutCursor = 0;
}

static void VXListView_deinit(XListView* self)
{
    if (!self) return;
    /* [批式续跑] 先停表：续跑定时器不得在控件析构后打到已释放对象。 */
    xlv_batchTimerStop(self);
    if (self->m_rowHidden) {
        XFree_System(self->m_rowHidden);
        self->m_rowHidden = NULL;
    }
    self->m_rowStateCount = 0;
    /* [B25] 逐行测高缓存释放（两表同步释放，避免半释放）。 */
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
    /* [list-layout 2026-11-28] 逐行矩形表释放。 */
    if (self->m_itemRects) {
        XFree_System(self->m_itemRects);
        self->m_itemRects = NULL;
    }
    self->m_itemRectCount = 0;
    self->m_itemRectCapacity = 0;
    /* [SP-09] 摆位位表释放。 */
    if (self->m_itemMoved) {
        XFree_System(self->m_itemMoved);
        self->m_itemMoved = NULL;
    }
    self->m_itemMovedCount = 0;
    self->m_itemMovedCapacity = 0;
    XClass_Deinit_Parent(XAbstractItemView, (XAbstractItemView*)self);
}

/* ==================== [B25] 尺寸缓存失效（模型信号） ==================== */

/** @brief 模型数据变化槽：按变更区间置脏逐行测高缓存（对标 Qt
 *         QListViewPrivate::clear 的缓存作废语义，但**按行**粒度，避免
 *         整表重测；Qt 的 dataChanged 走 prepareItemsLayout → clear）。
 *  @note   载荷为 Qt 五参数形状：左上 (row,col) + 右下 (row,col) + roles。
 */
static void xlv_dataChangedSlot(XObject* receiver, XVarList* args)
{
    XListView* self = (XListView*)receiver;
    int r1;
    int r2;
    if (!self || !args) return;
    XVarList_args_5(args, int, tr1, int, tc1, int, tr2, int, tc2, int, troles);
    (void)tc1;
    (void)tc2;
    (void)troles;
    r1 = tr1;
    r2 = tr2;
    if (r1 < 0) return;
    if (r2 < r1) r2 = r1;
    xlv_invalidateRows(self, r1, r2);
    /* [局部刷新 2026-11-22] 逐项测高模式下条目高由生效委托的 SizeHint
     * 决定（xlv_measureRowHeight，仅裸视图生效）⇒ 文本变更可能改变行高、
     * 使其后所有行整体移位；基类的 dataChanged 窄化重绘按**旧**行高算
     * 条目矩形，后续行会留下旧像素。补一次整视图更新兜底（像素不变，
     * 只是重绘范围变大）。缺省槽位高恒定（委托未覆写 SizeHint 的常见
     * 配置）仍走窄化重绘；派生宿主（XListWidget）自带几何，不在此列。 */
    if (xlv_isBareListView(self) &&
        xlv_delegateOverridesSizeHint(XAbstractItemView_resolveDelegate(
            &self->m_base, r1, self->m_modelColumn)))
        XWidget_update((XWidget*)self);
}

/** @brief 模型结构变化槽（行增删/重置/移动/布局变化）：全量置脏尺寸
 *         缓存（结构代数 +1 ⇒ 布局生成号变化 ⇒ 缓存全量作废）。 */
static void xlv_modelStructureSlot(XObject* receiver, XVarList* args)
{
    XListView* self = (XListView*)receiver;
    (void)args;
    if (!self) return;
    xlv_invalidateAll(self);
}

/** @brief setModel 虚槽覆写：换模型时重接尺寸缓存失效信号。
 *  @note   槽内回落父类缺省必须走 XClass_Parent（_base 契约收口后
 *         XAbstractItemView_setModel_base 按对象虚表分派，直接调基类
 *         会重入本覆写无限递归——qt-align 段错误实锤，同 XTreeView 的
 *         VXTreeView_setModel 范式）。
 */
static void VXListView_setModel(XAbstractItemView* view,
                                XAbstractItemModel* model)
{
    XListView* self = (XListView*)view;
    XAbstractItemModel* previous;
    if (!self) return;
    /* [批式续跑] 换模型 ⇒ 停旧表（旧模型的批式游标已无意义；新模型由
     * 下一次布局趟重新起表）。 */
    xlv_batchTimerStop(self);
    previous = view->m_model;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_SetModel,
                  void (*)(XAbstractItemView*, XAbstractItemModel*))(
                      view, model);
    if (previous == model) return;
    if (previous) {
        XObject* oldM = (XObject*)previous;
        XObject_disconnect(oldM,
            XSignal(XAbstractItemModel_dataChanged_signal),
            (XObject*)self, xlv_dataChangedSlot);
        XObject_disconnect(oldM,
            XSignal(XAbstractItemModel_rowsInserted_signal),
            (XObject*)self, xlv_modelStructureSlot);
        XObject_disconnect(oldM,
            XSignal(XAbstractItemModel_rowsRemoved_signal),
            (XObject*)self, xlv_modelStructureSlot);
        XObject_disconnect(oldM,
            XSignal(XAbstractItemModel_modelReset_signal),
            (XObject*)self, xlv_modelStructureSlot);
        XObject_disconnect(oldM,
            XSignal(XAbstractItemModel_columnsInserted_signal),
            (XObject*)self, xlv_modelStructureSlot);
        XObject_disconnect(oldM,
            XSignal(XAbstractItemModel_columnsRemoved_signal),
            (XObject*)self, xlv_modelStructureSlot);
        XObject_disconnect(oldM,
            XSignal(XAbstractItemModel_layoutChanged_signal),
            (XObject*)self, xlv_modelStructureSlot);
        XObject_disconnect(oldM,
            XSignal(XAbstractItemModel_rowsMoved_signal),
            (XObject*)self, xlv_modelStructureSlot);
        XObject_disconnect(oldM,
            XSignal(XAbstractItemModel_columnsMoved_signal),
            (XObject*)self, xlv_modelStructureSlot);
    }
    if (model) {
        XObject* m = (XObject*)model;
        XObject_connect(m, XSignal(XAbstractItemModel_dataChanged_signal),
                        (XObject*)self, xlv_dataChangedSlot,
                        XConnectionType_Direct);
        XObject_connect(m, XSignal(XAbstractItemModel_rowsInserted_signal),
                        (XObject*)self, xlv_modelStructureSlot,
                        XConnectionType_Direct);
        XObject_connect(m, XSignal(XAbstractItemModel_rowsRemoved_signal),
                        (XObject*)self, xlv_modelStructureSlot,
                        XConnectionType_Direct);
        XObject_connect(m, XSignal(XAbstractItemModel_modelReset_signal),
                        (XObject*)self, xlv_modelStructureSlot,
                        XConnectionType_Direct);
        XObject_connect(m, XSignal(XAbstractItemModel_columnsInserted_signal),
                        (XObject*)self, xlv_modelStructureSlot,
                        XConnectionType_Direct);
        XObject_connect(m, XSignal(XAbstractItemModel_columnsRemoved_signal),
                        (XObject*)self, xlv_modelStructureSlot,
                        XConnectionType_Direct);
        XObject_connect(m, XSignal(XAbstractItemModel_layoutChanged_signal),
                        (XObject*)self, xlv_modelStructureSlot,
                        XConnectionType_Direct);
        XObject_connect(m, XSignal(XAbstractItemModel_rowsMoved_signal),
                        (XObject*)self, xlv_modelStructureSlot,
                        XConnectionType_Direct);
        XObject_connect(m, XSignal(XAbstractItemModel_columnsMoved_signal),
                        (XObject*)self, xlv_modelStructureSlot,
                        XConnectionType_Direct);
    }
    /* 换模型 ⇒ 「行 ↔ 内容」对应关系全变 ⇒ 尺寸缓存全量作废。 */
    xlv_invalidateAll(self);
}

void XListView_setSpacing(XListView* self, int spacing)
{
    /* 对标 Qt QListView::setSpacing（qlistview.cpp:338-344 +
     * qlistview_p.h:352 `inline void setSpacing(int s) { space = s; }`）：
     * 直接赋值、无非负校验；同时置位 Spacing 属性标志。[list-layout]
     * 间距是布局引擎的步进/折行边界输入 ⇒ 安排一次重排
     * （对标 `d->doDelayedItemsLayout()`）。 */
    if (self) {
        self->m_spacing = (int16_t)spacing;
        self->m_modeProperties |= XLISTVIEW_PROP_SPACING;
        self->m_layoutCursor = 0;
        self->m_layoutDirty = 1;
        XWidget_update((XWidget*)self);
    }
}

int XListView_spacing(const XListView* self)
{ return self ? self->m_spacing : 0; }

void XListView_setModelColumn(XListView* self, int column)
{
    /* 对标 Qt QListView::setModelColumn（qlistview.cpp:1626-1639：
     * `if (column < 0 || column >= d->model->columnCount()) return;`）：
     * 越界列直接返回、不改值。Qt 6.8.0 实测：空模型视图上
     * setModelColumn(1) 后 modelColumn() 仍为 0；单列模型上同样被拒。
     * 本库无模型时无列数可校验，按 Qt「空模型（columnCount=0）任何列都
     * 越界」的观测口径一并拒绝。 */
    if (!self || column < 0) return;
    if (!self->m_base.m_model ||
        column >= XAbstractItemModel_columnCount(self->m_base.m_model))
        return;
    if (self->m_modelColumn == column) return;
    self->m_modelColumn = column;
    XWidget_update((XWidget*)self);
}

int XListView_modelColumn(const XListView* self)
{ return self ? self->m_modelColumn : 0; }

void XListView_setRowHeight(XListView* self, int height)
{
    if (self && height > 0) {
        self->m_rowHeight = height;
        XWidget_update((XWidget*)self);
    }
}

int XListView_rowHeight(const XListView* self)
{
    return self ? self->m_rowHeight : XLISTVIEW_DEFAULT_ROW_H;
}

void XListView_setFlow(XListView* self, int flow)
{
    if (!self) return;
    if (flow != XListViewFlow_TopToBottom && flow != XListViewFlow_LeftToRight)
        return;
    /* 对标 Qt：setFlow 置位 Flow 属性标志（qlistview.cpp:231-238）——
     * 置位后 setViewMode 不再复位该项。 */
    self->m_modeProperties |= XLISTVIEW_PROP_FLOW;
    self->m_flow = flow;
    /* 对标 `d->doDelayedItemsLayout()`（qlistview.cpp:229——**同值也
     * 安排**，Qt 无同值早退）：布局生成号含流向，同值时生成号不变、
     * 脏标记保证矩形表重建一趟（零几何变化、重排结果幂等）。 */
    self->m_layoutCursor = 0;
    self->m_layoutDirty = 1;
    XWidget_update((XWidget*)self);
}

int XListView_flow(const XListView* self)
{ return self ? self->m_flow : XListViewFlow_TopToBottom; }

void XListView_setGridSize(XListView* self, int width, int height)
{
    if (!self) return;
    /* 对标 Qt：setGridSize 置位 GridSize 属性标志（qlistview.cpp:393）。 */
    self->m_modeProperties |= XLISTVIEW_PROP_GRIDSIZE;
    /* 值**原样存储**（Qt 6.8.0 实测：setGridSize(0,10)→(0,10)、
       setGridSize(-5,-7)→(-5,-7)，不做正数归一）；<=0 在绘制/几何侧按
       「该维不启用」处理（xlv_slotHeight 用 > 比较、xlv_slotWidth 用 >0
       判定），与 Qt 的 grid 仅在正尺寸生效一致。 */
    self->m_gridWidth = (int16_t)(width > 0x7FFF ? 0x7FFF
                                  : (width < -0x8000 ? -0x8000 : width));
    self->m_gridHeight = (int16_t)(height > 0x7FFF ? 0x7FFF
                                   : (height < -0x8000 ? -0x8000 : height));
    /* 对标 `d->doDelayedItemsLayout()`（qlistview.cpp:395）：网格是布局
     * 引擎的步进/条目尺寸输入 ⇒ 安排一次重排。 */
    self->m_layoutCursor = 0;
    self->m_layoutDirty = 1;
    XWidget_update((XWidget*)self);
}

void XListView_gridSize(const XListView* self, int* width, int* height)
{
    /* 双输出 getter：原样返回存储值（未设置为 -1/-1，同 Qt QSize(-1,-1)）；
     * 任一输出指针可为 NULL（忽略该维）。 */
    int w = self ? self->m_gridWidth : -1;
    int h = self ? self->m_gridHeight : -1;
    if (width) *width = w;
    if (height) *height = h;
}

void XListView_setWrapping(XListView* self, bool enable)
{
    if (!self) return;
    /* 对标 Qt：setWrapping 置位 Wrap 属性标志（qlistview.cpp:260-266）。 */
    self->m_modeProperties |= XLISTVIEW_PROP_WRAP;
    self->m_wrapping = enable ? 1 : 0;
    /* 对标 `d->doDelayedItemsLayout()`（qlistview.cpp:263——同值也安排，
     * 同 Qt）：折行边界（段式排布的 segEnd 判定）随下一次布局趟重算。 */
    self->m_layoutCursor = 0;
    self->m_layoutDirty = 1;
    XWidget_update((XWidget*)self);
}

bool XListView_isWrapping(const XListView* self)
{ return self ? self->m_wrapping : false; }

void XListView_setViewMode(XListView* self, int mode)
{
    if (!self) return;
    if (mode != XListViewViewMode_ListMode
        && mode != XListViewViewMode_IconMode)
        return;
    if (self->m_viewMode == mode) return;
    self->m_viewMode = mode;
    /* 对标 Qt QListView::setViewMode（qlistview.cpp:422-471）：**只复位
     * 用户未显式设置**的属性（modeProperties 位未置位者）；ListMode
     * 复位换行(false)、spacing=0、gridSize=(-1,-1)、回退
     * TopToBottom/movement=Static/resizeMode=Fixed/
     * selectionRectVisible=false；IconMode 复位换行(true)、spacing=0、
     * gridSize=(-1,-1)、切 LeftToRight/movement=Free/resizeMode=Fixed/
     * selectionRectVisible=true。〔list-layout 2026-11-28 补〕Spacing 与
     * GridSize 两路此前缺失——Qt 两种模式都复位它们（qlistview.cpp:
     * 439-441/452-454）。 */
    if (mode == XListViewViewMode_ListMode) {
        if (!(self->m_modeProperties & XLISTVIEW_PROP_WRAP))
            self->m_wrapping = false;
        if (!(self->m_modeProperties & XLISTVIEW_PROP_SPACING))
            self->m_spacing = 0;
        if (!(self->m_modeProperties & XLISTVIEW_PROP_GRIDSIZE)) {
            self->m_gridWidth = -1;
            self->m_gridHeight = -1;
        }
        if (!(self->m_modeProperties & XLISTVIEW_PROP_FLOW))
            self->m_flow = XListViewFlow_TopToBottom;
        if (!(self->m_modeProperties & XLISTVIEW_PROP_MOVEMENT))
            self->m_movement = XListViewMovement_Static;
        if (!(self->m_modeProperties & XLISTVIEW_PROP_RESIZEMODE))
            self->m_resizeMode = XListViewResizeMode_Fixed;
        if (!(self->m_modeProperties & XLISTVIEW_PROP_SELECTIONRECT))
            self->m_selectionRectVisible = false;
    } else {
        if (!(self->m_modeProperties & XLISTVIEW_PROP_WRAP))
            self->m_wrapping = true;
        if (!(self->m_modeProperties & XLISTVIEW_PROP_SPACING))
            self->m_spacing = 0;
        if (!(self->m_modeProperties & XLISTVIEW_PROP_GRIDSIZE)) {
            self->m_gridWidth = -1;
            self->m_gridHeight = -1;
        }
        if (!(self->m_modeProperties & XLISTVIEW_PROP_FLOW))
            self->m_flow = XListViewFlow_LeftToRight;
        if (!(self->m_modeProperties & XLISTVIEW_PROP_MOVEMENT))
            self->m_movement = XListViewMovement_Free;
        if (!(self->m_modeProperties & XLISTVIEW_PROP_RESIZEMODE))
            self->m_resizeMode = XListViewResizeMode_Fixed;
        if (!(self->m_modeProperties & XLISTVIEW_PROP_SELECTIONRECT))
            self->m_selectionRectVisible = true;
    }
    /* [橡皮筋选择 2026-11-26] 模式切换可能关掉框（属性未被显式设置时）：
     * 清残框，避免「已关属性却还留着一个矩形」。 */
    if (!self->m_selectionRectVisible)
        XRect_init(&self->m_elasticBand, 0, 0, 0, 0);
    /* Qt 联动（qlistview.cpp:464-468，原文）：
     *   `bool movable = (d->movement != Static);
     *    setDragEnabled(movable);
     *    setAcceptDrops(movable);`
     * ⇒ 切模式把 movement 的两种消费面一起刷新（此前只置 dragEnabled，
     * acceptDrops 不联动 ⇒ 拖入在定靶阶段落不到视图）。 */
    if (self->m_movement != XListViewMovement_Static) {
        XAbstractItemView_setDragEnabled(&self->m_base, true);
        XWidget_setAcceptDrops((XWidget*)self, true);
    } else {
        XAbstractItemView_setDragEnabled(&self->m_base, false);
        XWidget_setAcceptDrops((XWidget*)self, false);
    }
    /* 对标收尾的 `d->clear(); d->doDelayedItemsLayout();`
     * （qlistview.cpp:466-467）：布局缓存全量作废 + 重排一趟（流层/
     * 折行/间距/网格/引擎分派都可能随模式变化）。
     * [SP-09] Qt setViewMode 先 `delete commonListView`（:427）再新建，
     * 旧 QIconModeViewBase 的 moved 位集随之销毁 ⇒ 切换模式清摆位。 */
    xlv_itemMovedClear(self);
    self->m_layoutCursor = 0;
    self->m_layoutDirty = 1;
    XWidget_update((XWidget*)self);
}

int XListView_viewMode(const XListView* self)
{ return self ? self->m_viewMode : XListViewViewMode_ListMode; }

void XListView_setResizeMode(XListView* self, int mode)
{
    if (!self) return;
    if (mode != XListViewResizeMode_Fixed
        && mode != XListViewResizeMode_Adjust)
        return;
    /* 对标 Qt：setResizeMode 置位 ResizeMode 属性标志
     * （qlistview.cpp:286-292）。 */
    self->m_modeProperties |= XLISTVIEW_PROP_RESIZEMODE;
    if (self->m_resizeMode == mode) return;
    self->m_resizeMode = mode;
    /* [state-only 复核] 真消费端：生成号含视图高（Adjust 时）⇒ 模式切换
     * 必须令尺寸缓存作废并触发重绘，下一次布局触发即按新模式重测。
     * （Qt setResizeMode 只置位、延后到 resizeEvent 才重排；XGui 同步
     *  布局，故在 setter 主动置脏，使「设了立即生效」而非等到下一次 resize。） */
    self->m_layoutCursor = 0;
    self->m_layoutDirty = 1;
    XWidget_update((XWidget*)self);
}

int XListView_resizeMode(const XListView* self)
{ return self ? self->m_resizeMode : XListViewResizeMode_Fixed; }

void XListView_setLayoutMode(XListView* self, int mode)
{
    if (!self) return;
    if (mode != XListViewLayoutMode_SinglePass
        && mode != XListViewLayoutMode_Batched)
        return;
    if (self->m_layoutMode == mode) return;
    self->m_layoutMode = mode;
    /* [B25] Batched 真消费：布局趟按 batchSize 分批处理条目（游标续跑）；
     * SinglePass 一趟全量。切模式 ⇒ 批式游标复位、布局重跑。
     * [批式续跑 2026-11-26] 切模式 ⇒ 停旧表（SinglePass 不再需要；Batched
     * 由下一次布局趟 xlv_batchTimerSync 重新起表）。 */
    xlv_batchTimerStop(self);
    self->m_layoutCursor = 0;
    self->m_layoutDirty = 1;
    XWidget_update((XWidget*)self);
}

int XListView_layoutMode(const XListView* self)
{ return self ? self->m_layoutMode : XListViewLayoutMode_SinglePass; }

void XListView_setMovement(XListView* self, int movement)
{
    bool movable;
    if (!self) return;
    if (movement != XListViewMovement_Static
        && movement != XListViewMovement_Free
        && movement != XListViewMovement_Snap)
        return;
    /* 对标 Qt 6.8 QListView::setMovement（qlistview.cpp:194-206，逐行）：
     * ```
     * d->modeProperties |= uint(QListViewPrivate::Movement);
     * d->movement = movement;
     * bool movable = (movement != Static);
     * setDragEnabled(movable);
     * d->viewport->setAcceptDrops(movable);
     * d->doDelayedItemsLayout();
     * ```
     * ⇒ movement 的**消费面**是「允许用户拖动条目」：开 dragEnabled +
     * acceptDrops 并安排一次重排。此前只置 dragEnabled、acceptDrops 未联动
     * ⇒ 拖放事件在定靶阶段就落不到视图（XWidget.c:3085-3090 沿父链找
     * acceptDrops 目标），movement 等于只存值。
     * **Qt 事实**：Movement 枚举**没有** InternalMove（qlistview.h:35 只有
     * Static/Free/Snap）——内部拖放重排由
     * `QAbstractItemView::DragDropMode::InternalMove`（qabstractitemview.h:
     * 145-151）驱动，行重排落在本文件 VXListView_dropEvent。 */
    self->m_modeProperties |= XLISTVIEW_PROP_MOVEMENT;
    movable = (movement != XListViewMovement_Static);
    if (self->m_movement != movement) {
        self->m_movement = movement;
        self->m_layoutDirty = 1;   /* 对标 doDelayedItemsLayout()。 */
    }
    XAbstractItemView_setDragEnabled(&self->m_base, movable);
    /* 对标 `d->viewport->setAcceptDrops(movable)`：本框架拖放定靶沿父链找
     * acceptDrops 控件（XWidget.c:3085-3090）⇒ 打在视图本体上等价
     * （与 XAbstractItemView_setDragDropMode 同款落点）。 */
    XWidget_setAcceptDrops((XWidget*)self, movable);
    XWidget_update((XWidget*)self);
}

int XListView_movement(const XListView* self)
{ return self ? self->m_movement : XListViewMovement_Static; }

void XListView_setBatchSize(XListView* self, int batchSize)
{
    /* 对标 Qt QListView::setBatchSize（qlistview.cpp:362-370）：非法批量
     * （<=0）拒绝并保持原值（Qt 6.8.0 实测：qWarning「Invalid batchSize
     * (0)」+ 值不变）。[B25] 批量被布局趟消费：布局模式 Batched 时每趟
     * 至多处理 batchSize 个条目。 */
    if (!self || batchSize <= 0) return;
    if (self->m_batchSize == (uint16_t)batchSize) return;
    /* 上限夹到 uint16_t 容量（65535）；Qt 的 batchSize 是 int，本库存储
     * 宽度有限（字段 uint16_t），超出部分无意义。 */
    self->m_batchSize = (uint16_t)((batchSize > 0xFFFF) ? 0xFFFF : batchSize);
    /* 批量上限变化 ⇒ 批式游标从头续跑（剩余批次重新分批）。 */
    self->m_layoutCursor = 0;
    self->m_layoutDirty = 1;
}

int XListView_batchSize(const XListView* self)
{ return self ? self->m_batchSize : 0; }

void XListView_setUniformItemSizes(XListView* self, bool enable)
{
    /* 对标 Qt QListView::setUniformItemSizes（qlistview.cpp:1659-1662）：
     * 只置位、不直接触发重排；[B25] 真消费在布局趟——true 时全体条目
     * 共用缓存的统一尺寸（Qt cachedItemSize：末项测量值），false 时
     * 回到逐项测量。切换 ⇒ 尺寸缓存作废（生成号含均匀标志）。 */
    if (!self) return;
    if (self->m_uniformItemSizes == enable) return;
    self->m_uniformItemSizes = enable;
    self->m_uniformHeight = 0;
    self->m_uniformStamp = 0;
    self->m_layoutCursor = 0;
    self->m_layoutDirty = 1;
    XWidget_update((XWidget*)self);
}

bool XListView_uniformItemSizes(const XListView* self)
{ return self ? self->m_uniformItemSizes : false; }

void XListView_clearPropertyFlags(XListView* self)
{
    /* 对标 Qt QListView::clearPropertyFlags（qlistview.cpp:488-492）：
     * 清空 modeProperties = 0，使后续 setViewMode 的属性复位生效。 */
    if (self) self->m_modeProperties = 0;
}

void XListView_setItemAlignment(XListView* self, int alignment)
{
    if (!self) return;
    if (self->m_itemAlignment == alignment) return;
    self->m_itemAlignment = alignment;
    XWidget_update((XWidget*)self);
}

int XListView_itemAlignment(const XListView* self)
{ return self ? self->m_itemAlignment : 0; }

void XListView_setSelectionRectVisible(XListView* self, bool show)
{
    if (!self) return;
    /* 对标 Qt：setSelectionRectVisible 置位 SelectionRectVisible 属性
     * 标志（qlistview.cpp:1700 附近），使 setViewMode 不再复位该项。 */
    self->m_modeProperties |= XLISTVIEW_PROP_SELECTIONRECT;
    if (self->m_selectionRectVisible == show) return;
    self->m_selectionRectVisible = show;
    /* 〔2026-11-26 真消费〕Qt 私有 setSelectionRectVisible
     * （qlistview_p.h:354-355）：关掉时清框并重绘
     * （`if (!visible) q->viewport()->update()`）。 */
    if (!show) XRect_init(&self->m_elasticBand, 0, 0, 0, 0);
    XWidget_update((XWidget*)self);
}

bool XListView_isSelectionRectVisible(const XListView* self)
{ return self ? self->m_selectionRectVisible : false; }

void XListView_setWordWrap(XListView* self, bool on)
{
    if (!self) return;
    if (self->m_wordWrap == on) return;
    self->m_wordWrap = on;
    XWidget_update((XWidget*)self);
}

bool XListView_wordWrap(const XListView* self)
{ return self ? self->m_wordWrap : false; }

void XListView_setRowHidden(XListView* self, int row, bool hide)
{
    if (!self || row < 0) return;
    xlv_refreshRowStates(self);
    if (row >= self->m_rowStateCount || !self->m_rowHidden) return;
    if (self->m_rowHidden[row] == hide) return;
    self->m_rowHidden[row] = hide;
    /* 〔2026-11-21 补〕隐藏态改变 ⇒ **内容高/滚动范围必须重算**：隐藏行
     * 零占高（对标 qlistview.cpp:2604-2651 的 flowPosition 不前进）⇒
     * 触发一次布局趟刷新 m_contentHeight（此前只 update，隐藏一行后
     * 滚动范围不变、末尾留一段空白）。布局趟按可见行数重算，见
     * xlv_visibleRows。 */
    self->m_layoutDirty = 1;
    self->m_layoutCursor = 0;
    XWidget_update((XWidget*)self);
}

bool XListView_isRowHidden(const XListView* self, int row)
{
    return xlv_rowIsHidden(self, row);
}

/* ==================== 几何查询（对标 QListView::visualRect） ==================== */

XRect XListView_visualRect(const XListView* self, int row)
{
    XRect r;
    int rows;
    int i;
    int slotW;
    int y;
    int offX;
    int offY;
    r.x = 0;
    r.y = 0;
    r.width = 0;
    r.height = 0;
    if (!self || row < 0) return r;
    rows = xlv_modelRows(self);
    if (row >= rows) return r;
    if (xlv_rowIsHidden(self, row)) return r;
    /* 与绘制/命中同一口径。[list-layout 2026-11-28] 裸视图读段式布局
     * 矩形表（流向/折行/网格/间距真实参与；TopToBottom 非折行的间距 0
     * 缺省口径 = x=0、宽=视口宽，与历史像素基线逐位一致）；矩形表缺席
     * （派生宿主 / OOM）⇒ 回退纵向槽位累加（行高 = max(槽位高, 委托
     * 测高)，槽位宽 = 网格宽启用且小于视口宽时取网格宽）。 */
    xlv_ensureLayout((XListView*)self);
    if (self->m_itemRects && self->m_itemRectCount >= rows && rows > 0) {
        const XRect* rc = &self->m_itemRects[row];
        if (rc->width <= 0 || rc->height <= 0) return r;   /* 隐藏行零占位 */
        xlv_scrollOffsets((XListView*)self, &offX, &offY);
        r.x = rc->x - offX;
        r.y = rc->y - offY;
        r.width = rc->width;
        r.height = rc->height;
        return r;
    }
    slotW = xlv_slotWidth(self, XWidget_width((const XWidget*)self));
    /* y 累计目标行之前各可见行槽位步进（隐藏行占高 0 跳过）。 */
    y = 0;
    for (i = 0; i < row; ++i) {
        if (xlv_rowIsHidden(self, i)) continue;
        y += xlv_rowHeightAt((XListView*)self, i) + self->m_spacing;
    }
    xlv_scrollOffsets((XListView*)self, &offX, &offY);
    r.x = 0 - offX;
    r.y = y - offY;
    r.width = slotW;
    r.height = xlv_rowHeightAt((XListView*)self, row);
    return r;
}

/* ==================== [SP-09] 图标模式摆位（对标 QListView） ==================== */

XPoint XListView_snapToGrid(const XListView* self, int x, int y)
{
    XPoint out;
    int gw;
    int gh;
    out.x = 0;
    out.y = 0;
    if (!self) return out;
    gw = self->m_gridWidth;
    gh = self->m_gridHeight;
    /* qlistview.cpp:3360-3361 `pos.x() - (pos.x() % gridSize().width())`
     * 逐轴；网格维度 <=0（未启用）⇒ 原样返回（Qt 此处除零未定义，本库钳位）。 */
    out.x = (gw > 0) ? x - (x % gw) : x;
    out.y = (gh > 0) ? y - (y % gh) : y;
    return out;
}

void XListView_setPositionForIndex(XListView* self, int x, int y, int row)
{
    int rows;
    XRect old;
    if (!self) return;
    /* 生效闸（qlistview.cpp:1332-1336）：Static / 非 IconMode / 无模型 / 越界行。 */
    if (self->m_movement == XListViewMovement_Static) return;
    if (self->m_viewMode != XListViewViewMode_IconMode) return;
    if (!xlv_engineEnabled(self)) return;   /* 派生宿主的槽位几何不参与摆位 */
    rows = xlv_modelRows(self);
    if (row < 0 || row >= rows) return;
    /* executePostedLayout（:1338）：先让矩形表就位，才能取/改该行旧位。 */
    xlv_ensureLayout(self);
    if (!self->m_itemRects || self->m_itemRectCount <= row ||
        self->m_itemRects[row].width <= 0 ||
        self->m_itemRects[row].height <= 0)
        return;
    old = self->m_itemRects[row];
    if (old.x == x && old.y == y) {
        /* [B3 2026-12-12] 原地摆位（拖放 delta=0）仍须置 moved 位：Qt
         * moveItem 无条件 `moved.setBit(index, true)`（qlistview.cpp:
         * 3353-3355），几何不变但该行自此跳过流槽位重排（:3202）。
         * 旧「同坐标直接 return」会吞掉 delta=0 放置的 moved 位 ⇒ 下一次
         * 布局把该行弹回流槽位，与 Qt 不符。 */
        if (xlv_itemMovedEnsure(self, rows)) self->m_itemMoved[row] = true;
        XWidget_update((XWidget*)self);   /* Qt :2874/:2876 新旧位 update */
        return;
    }
    /* moveItem（qlistview.cpp:3341-3355）：只改 topLeft、尺寸不变；
     * contentsSize = 新旧包围盒并集（:3350）。本库矩形表即几何事实源，
     * 直接改该行矩形，moved 位置位，并令内容尺寸按包围盒扩张
     * （下一布局趟的 boundW/boundH 全表扫描自然纳入新矩形）；
     * 滚动范围由 paint/doItemsLayout 的 xlv_updateScrollRanges 同步
     * （:2878-2879 的 viewUpdateGeometries 等价）。 */
    self->m_itemRects[row].x = x;
    self->m_itemRects[row].y = y;
    if (xlv_itemMovedEnsure(self, rows))
        self->m_itemMoved[row] = true;
    /* 内容包围盒立即扩张（避免滚动范围滞留到下一次完整布局趟）。 */
    if (x + old.width > self->m_contentWidth)
        self->m_contentWidth = x + old.width;
    if (y + old.height > self->m_contentHeight)
        self->m_contentHeight = y + old.height;
    {
        int viewW = XWidget_width((const XWidget*)self);
        int viewH = XWidget_height((const XWidget*)self);
        xlv_updateScrollRanges(self,
                               self->m_contentHeight > 0 ? self->m_contentHeight : 0,
                               self->m_contentWidth > 0 ? self->m_contentWidth : 0,
                               viewW, viewH);
    }
    XWidget_update((XWidget*)self);   /* update 旧位 + 新位（:2874/:2876） */
}

/* ==================== 信号（对标 QListView::indexesMoved） ==================== */

void* XListView_indexesMoved_signal(XListView* self, const int* rows,
                                    int count)
{
    XVarList* args;
    if (!rows || count < 0) count = 0;
    args = XVarList_Create(XVar(const int*, rows), XVar(int, count));
    if (!args) return (void*)(size_t)XListView_indexesMoved_signal;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
                           (size_t)XListView_indexesMoved_signal,
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
    return (void*)(size_t)XListView_indexesMoved_signal;
}

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#endif /* XGUI_ON */
