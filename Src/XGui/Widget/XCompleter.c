/**
 * @file       XCompleter.c
 * @brief      补全对象实现（对标 Qt 6.8 QCompleter 核心公共 API）。
 * @details    与同名头文件的公共 API 一一对应；前缀匹配从模型
 *             completionColumn 列逐行读取文本并按 filterMode 过滤，
 *             命中列表存储于 m_matches，信号按 Qt 发射点发射：
 *             highlighted 系列在命中首项变化时发射（rebuild）、
 *             activated 系列在弹层候选被采纳（点击）时成对发射
 *             （对标 QCompleterPrivate::_q_complete，qcompleter.cpp:
 *             869-876）。
 * @author     XinYueC 团队
 */

#if XGUI_ON

#include "XCompleter.h"
#include "XListWidget.h"
#include "XLineEdit.h"
#include "XMemory.h"
#include "XVarList.h"
#include "XVector.h"
#include "XStringUtils.h"
#include "XGuiConfig.h"
#include "XWidget_Protected.h"
#include "XPrintf.h"        /* setFilterMode 非法值的告警（对标 qWarning）。 */

#if XWIDGET_ON && XTABLEWIDGET_ON

/* ==================== 内部工具 ==================== */

/** @brief 弹层守护巡检周期（毫秒）。对标 Qt QCompleter 以编辑框事件
 *         过滤器同步收层（qcompleter.cpp:1297-1313 FocusOut/Hide）；
 *         XGui 补全器无事件过滤承载，以轻量轮询等价达成：仅弹层可见
 *         期间运行（约 8 次/秒，CoarseTimer ±5%），收层即停。 */
#define XC_POPUP_GUARD_INTERVAL_MS 120u

static void xc_completerStopGuard(XCompleter* self);
static void VX_completer_timerEvent(XObject* object, XTimerEvent* event);
static void xc_defaultPopupDestroy(XCompleter* self);
static XListWidget* xc_defaultPopupEnsure(XCompleter* self, XWidget* top);
static const XString* xc_cellText(const XCompleter* self, int row);
static void xc_widgetDestroyedSlot(XObject* receiver, XVarList* args);
static void xc_popupDestroyedSlot(XObject* receiver, XVarList* args);

/** @brief 发射带 XString* 参数的信号（无连接时释放参数，防泄漏）。 */
static void xcompleter_emitTextSignal(XCompleter* self, size_t signal,
                                      const XString* text)
{
    XVarList* args = XVarList_Create(XVar(XString*, text));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/** @brief 发射带 int 参数的信号。 */
static void xcompleter_emitIntSignal(XCompleter* self, size_t signal,
                                     int row)
{
    XVarList* args = XVarList_Create(XVar(int, row));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/** @brief 发射带 (int,int) 双参数的信号。 */
/* [死码清理] xcompleter_emitInt2Signal 已删除：全仓无调用点（见审计清单）。
 */

/** @brief 释放并替换拥有的 XString 槽位（src 为 NULL 时清空）。 */
static void xcompleter_replaceString(XString** slot, const XString* src)
{
    XString* copy;
    if (!slot) return;
    if (*slot) {
        XClassDelete((XClass*)*slot);
        *slot = NULL;
    }
    if (!src) return;
    copy = XString_create_copy(src);
    if (copy)
        *slot = copy;
}

/** @brief 判断文本是否按过滤模式命中前缀。 */
static bool xcompleter_matchText(const XCompleter* self,
                                 const XString* text)
{
    const XString* prefix;
    XChar_CaseSensitivity cs;
    if (!text) return false;
    /* 对标 Qt QCompleter::setCompletionMode（util/qcompleter.cpp:1121-1138）：
     * `d->proxy->setFiltered(mode != UnfilteredPopupCompletion);` ⇒
     * **UnfilteredPopupCompletion 下代理不过滤**，弹层列出模型全部行。
     * 此前本库三种模式同一条路径（恒按前缀过滤）⇒ 该枚举值是**死值**。 */
    if (self->m_completionMode ==
        XCompleterCompletionMode_UnfilteredPopupCompletion)
        return true;
    if (!self->m_prefix) return true; /* 空前缀命中全部非空单元格（Qt 语义）。 */
    prefix = self->m_prefix;
    if (XString_size_base((const XContainer*)prefix) == 0)
        return true; /* 空串前缀命中全部（Qt 语义）。 */
    cs = self->m_caseSensitivity;
    switch (self->m_filterMode) {
    case XCompleterFilterMode_Contains:
        return XString_contains(text, prefix, cs);
    case XCompleterFilterMode_EndsWith:
        return XString_endsWith(text, prefix, cs);
    case XCompleterFilterMode_StartsWith:
    default:
        return XString_startsWith(text, prefix, cs);
    }
}

/**
 * @brief 取 UTF-8 字节区间 [begin, begin+len) 新建 XString。
 * @return 新建对象（调用方拥有）；参数无效或分配失败返回 NULL；len 为
 *         0 时返回空串对象。
 */
static XString* xcompleter_subStringUtf8(const char* utf8, size_t begin,
                                         size_t len)
{
    XString* s;
    if (!utf8) return NULL;
    s = XString_create();
    if (!s) return NULL;
    if (len == 0) return s; /* XString_create 已是空串。 */
    if (!XString_assign_with_length_utf8(s, utf8 + begin, len)) {
        XClassDelete((XClass*)s);
        return NULL;
    }
    return s;
}

/**
 * @brief 排序模型下二分定位候选区间起点。
 * @details 仅在 modelSorting 非 UnsortedModel、filterMode 为 StartsWith、
 *          前缀非空且声明的大小写排序方式与 caseSensitivity 一致时调用
 *          （对齐 Qt 关于大小写不一致无法加速的约束）。按 XString_compare
 *          序找首个不小于前缀的行；大小写不敏感排序模型先对前缀与探测
 *          单元格做 XString_toLower 再比较。探测到 NULL 单元格（破坏
 *          有序假设）或分配失败时返回 false，调用方回退线性扫描。
 * @param self 目标补全对象；不可为 NULL（调用方已校验）。
 * @param rows 模型行数。
 * @param outStart 输出二分起点行号（成功时写 0..rows）。
 * @return 二分结果有效返回 true；应回退线性扫描返回 false。
 */
static bool xcompleter_sortedLowerBound(const XCompleter* self, int64_t rows,
                                        int64_t* outStart)
{
    int64_t lo = 0;
    int64_t hi = rows;
    bool insensitive;
    XString* prefixLower = NULL;
    if (rows <= 0 || !outStart) return false;
    insensitive = (self->m_modelSorting ==
                   XCompleterModelSorting_CaseInsensitivelySortedModel);
    if (insensitive) {
        if (self->m_caseSensitivity != XChar_CaseInsensitive) return false;
        prefixLower = XString_toLower(self->m_prefix);
        if (!prefixLower) return false;
    } else if (self->m_caseSensitivity != XChar_CaseSensitive) {
        return false; /* Qt：与模型排序大小写不一致时不加速。 */
    }
    while (lo < hi) {
        int64_t mid = lo + (hi - lo) / 2;
        const XString* cell = xc_cellText(self, (int)mid);
        int32_t cmp;
        if (!cell) { /* 空洞破坏有序假设：放弃二分。 */
            if (prefixLower) XClassDelete((XClass*)prefixLower);
            return false;
        }
        if (insensitive) {
            XString* cellLower = XString_toLower(cell);
            if (!cellLower) {
                XClassDelete((XClass*)prefixLower);
                return false;
            }
            cmp = XString_compare(cellLower, prefixLower);
            XClassDelete((XClass*)cellLower);
        } else {
            cmp = XString_compare(cell, self->m_prefix);
        }
        if (cmp < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (prefixLower) XClassDelete((XClass*)prefixLower);
    *outStart = lo;
    return true;
}

/**
 * @brief 把完成列表当前行切换到 row 并同步 currentCompletion。
 * @details row 应在 [0, 候选数) 内（调用方已归一）；越界或数据缺失时仅
 *          置 currentRow 并清空 currentCompletion。
 */
static void xcompleter_applyCurrentRow(XCompleter* self, int row)
{
    int* item;
    const XString* cell;
    int oldRow;
    if (!self) return;
    oldRow = self->m_currentRow;
    self->m_currentRow = row;
    xcompleter_replaceString(&self->m_currentCompletion, NULL);
    if (row < 0 || !self->m_matches) return;
    item = (int*)XVector_at_base(self->m_matches, row);
    if (!item) return;
    if (!self->m_model) return;
    cell = xc_cellText(self, *item);
    if (cell) xcompleter_replaceString(&self->m_currentCompletion, cell);
    /* Qt 6.8 QCompleterPrivate::_q_completionSelected → _q_complete(index,
       true)（qcompleter.cpp:838-876）：弹层当前导航/选择变化时成对发
       highlighted(QModelIndex)/highlighted(QString)。X 的弹层导航复用
       setCurrentRow，故在**行真变**时补这对信号（旧实现只有首命中变化
       才发，键盘导航全程静默）。 */
    if (row != oldRow && self->m_currentCompletion) {
        xcompleter_emitTextSignal(self,
                                  (size_t)XCompleter_highlighted_signal,
                                  self->m_currentCompletion);
        xcompleter_emitIntSignal(self,
                                 (size_t)XCompleter_highlightedRow_signal,
                                 row);
    }
}

/** @brief 重建完成列表；命中首项变化时发射 highlighted 系列信号。 */
/* ==================== 完成候选代理模型（C11） ==================== */

XCLASS_DEFINE_BEGING(XCompleterProxyModel)
XCLASS_DEFINE_EXTEND_END(XCompleterProxyModel, XAbstractItemModel)

/** @brief 完成候选代理模型（对标 Qt QCompletionModel 的有界等价）。
 *  @details Qt `QCompleter::completionModel()` 返回的 `d->proxy` 是过滤后
 *           的候选模型（qcompleter.cpp:1792-1795）：行集 = 命中候选、
 *           单列 = completionColumn、按过滤模式动态刷新。X 无通用代理层
 *           ⇒ 本模型在 completer 内部按 m_matches 重建行集与单元格文本
 *           （数据为副本，生命周期独立于源模型）；角色面仍受基类单值槽
 *           限制（矩阵 setCompletionRole 行登记）。 */
typedef struct XCompleterProxyModel
{
    XAbstractItemModel m_base; /**< 基类成员；必须是第一个。 */
} XCompleterProxyModel;

static void xcp_deinit(XCompleterProxyModel* self)
{
    if (!self) return;
    XClass_Parent(XAbstractItemModel, EXClass_Deinit,
                  void (*)(XAbstractItemModel*))(&self->m_base);
}

/* 命名必须与 XClassSetVtable(XCompleterProxyModel) 展开的符号一致。 */
static XVtable* XCompleterProxyModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XCompleterProxyModel)
    XVTABLE_INHERIT_XCLASS(XAbstractItemModel);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xcp_deinit);
    return XVTABLE_DEFAULT;
}

static XCompleterProxyModel* xcp_create(void)
{
    XCompleterProxyModel* self = (XCompleterProxyModel*)XMemory_malloc(
        sizeof(*self), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XAbstractItemModel_init(&self->m_base);
    XClassSetVtable(self, XCompleterProxyModel);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, true);
    return self;
}

/** @brief 把当前命中集同步到代理模型（行数 + 单列文本副本）。
 *  @details 只在代理已创建时执行（completionModel() 首次调用后）；
 *           rebuild 两个出口都调用，保证代理持有者无需重新取模型即可
 *           看到最新候选（Qt 代理由自身信号驱动）。 */
static void xcompleter_syncProxy(XCompleter* self)
{
    int n;
    int i;
    if (!self || !self->m_proxy) return;
    n = XCompleter_completionCount(self);
    XAbstractItemModel_setDimension((XAbstractItemModel*)self->m_proxy, n, 1);
    for (i = 0; i < n; ++i) {
        int* modelRow = self->m_matches
            ? (int*)XVector_at_base(self->m_matches, i) : NULL;
        const XString* text = modelRow ? xc_cellText(self, *modelRow) : NULL;
        (void)XAbstractItemModel_setData((XAbstractItemModel*)self->m_proxy,
                                         i, 0, text);
    }
}

static void xcompleter_rebuild(XCompleter* self)
{
    const XString* firstText;
    XString* oldCompletion;
    int64_t rows;
    int64_t i;
    int64_t start = 0;
    int firstRow = -1;
    bool hadOld;
    bool sorted;

    if (!self || !self->m_matches) return;
    XVector_clear_base((XContainer*)self->m_matches);
    if (self->m_currentCompletion) {
        oldCompletion = XString_create_copy(self->m_currentCompletion);
        hadOld = true;
    } else {
        oldCompletion = NULL;
        hadOld = false;
    }
    self->m_currentRow = -1;
    xcompleter_replaceString(&self->m_currentCompletion, NULL);

    if (!self->m_model) {
        /* 无模型早退同样跳过了函数尾的备份释放，须在此补齐。 */
        xcompleter_syncProxy(self);
        if (oldCompletion) XClassDelete((XClass*)oldCompletion);
        return;
    }
    rows = XAbstractItemModel_rowCount(self->m_model);
    firstText = NULL;
    /* 排序模型 + StartsWith + 前缀非空：二分定位候选区间起点。
     * **UnfilteredPopupCompletion 不过滤**（Qt：代理 setFiltered(false)，
     * util/qcompleter.cpp:1121-1138）⇒ 此时不做二分定位，候选从第 0 行起。 */
    sorted = false;
    if (self->m_completionMode !=
            XCompleterCompletionMode_UnfilteredPopupCompletion &&
        self->m_prefix &&
        XString_size_base((const XContainer*)self->m_prefix) > 0 &&
        self->m_filterMode == XCompleterFilterMode_StartsWith &&
        self->m_modelSorting != XCompleterModelSorting_UnsortedModel) {
        sorted = xcompleter_sortedLowerBound(self, rows, &start);
    }
    for (i = start; i < rows; ++i) {
        const XString* cell = xc_cellText(self, (int)i);
        if (cell && xcompleter_matchText(self, cell)) {
            int row = (int)i;
            XVector_push_back_1_base(self->m_matches, &row);
            if (firstRow < 0) {
                firstRow = row;
                firstText = cell;
            }
        } else if (sorted) {
            break; /* 有序模型命中区间连续：首个不命中即区间结束。 */
        }
    }
    if (firstText) {
        self->m_currentRow = 0;
        xcompleter_replaceString(&self->m_currentCompletion, firstText);
        /* Qt 发射点：高亮变化时发射 highlighted(text)/highlighted(index)。 */
        if (!hadOld ||
            !XString_equals(self->m_currentCompletion, oldCompletion,
                            XChar_CaseSensitive)) {
            xcompleter_emitTextSignal(self,
                (size_t)XCompleter_highlighted_signal,
                self->m_currentCompletion);
            /* 【P2-06 删除 2026-11-13】textHighlighted 是 highlighted 的旧
               命名重复别名（全仓 0 条外部连接）⇒ 信号与发射点一并删除。 */
            xcompleter_emitIntSignal(self,
                (size_t)XCompleter_highlightedRow_signal, firstRow);
        }
    }
    if (oldCompletion)
        XClassDelete((XClass*)oldCompletion);
    xcompleter_syncProxy(self);
}

/* ==================== 模型信号接线（对标 Qt QCompletionModel） ==================== */

/**
 * @brief 模型结构/数据变化槽：整体重建完成列表。
 * @details 对标 Qt 6.8 `QCompletionModel::setSourceModel`（qcompleter.cpp:
 *          146-168）连的 7 个模型信号——modelReset / layoutChanged /
 *          rowsInserted / rowsRemoved / columnsInserted / columnsRemoved /
 *          dataChanged，全部落到 `invalidate()`（qcompleter.cpp:378-382：
 *          清引擎缓存 + 重过滤）。本库无代理模型缓存层，等价口径就是
 *          `xcompleter_rebuild`（重算 m_matches/currentCompletion）。
 *          Qt 对 rowsInserted 额外发 rowsAdded（:372-376）供弹层增量更新，
 *          本库弹层由 complete() 全量同步，不另发。
 * @param receiver 接收者（本补全器）；args 不使用（各信号载荷形状不同）。
 */
static void xcompleter_modelChangedSlot(XObject* receiver, XVarList* args)
{
    XCompleter* self = (XCompleter*)receiver;
    XObject* sender = XObject_sender(receiver);

    (void)args;
    /* 只响应当前模型（换模型时旧连接若因任何原因残留，不得驱动新候选）。 */
    if (!self || sender != (XObject*)self->m_model) return;
    xcompleter_rebuild(self);
}

/**
 * @brief 模型销毁槽：摘空借用指针并清候选（对标 Qt
 *        `QCompletionModel::modelDestroyed`，qcompleter.cpp:366-370：
 *        `setSourceModel(nullptr); invalidate();`）。
 * @note  Qt 的源模型指针由 QAbstractProxyModel 持有并在 destroyed 时清空；
 *        X 侧 m_model 是裸借用指针，必须在槽内**先置 NULL 再重建**，否则
 *        rebuild 会读已释放模型。
 */
static void xcompleter_modelDestroyedSlot(XObject* receiver, XVarList* args)
{
    XCompleter* self = (XCompleter*)receiver;
    XObject* sender = XObject_sender(receiver);

    (void)args;
    if (!self || sender != (XObject*)self->m_model) return;
    self->m_model = NULL;
    xcompleter_rebuild(self);
}

/** @brief 断开旧模型上的全部连接（换模型/析构前调用）。
 *  @details 对标 Qt `QCompletionModel::setSourceModel` 开头的
 *           `QObject::disconnect(sourceModel(), nullptr, this, nullptr)`
 *           （qcompleter.cpp:146-147）：按「信号 + 接收者 + 槽」三元组逐条
 *           断开 8 个连接（7 个模型信号 + destroyed）。destroyed 的信号
 *           标识必须经 XSignal 取（直接调用会真的发射一次）。 */
static void xcompleter_detachModelSignals(XCompleter* self)
{
    XObject* m;
    if (!self || !self->m_model) return;
    m = (XObject*)self->m_model;
    XObject_disconnect(m, XSignal(XAbstractItemModel_modelReset_signal),
                       (XObject*)self, xcompleter_modelChangedSlot);
    XObject_disconnect(m, XSignal(XAbstractItemModel_layoutChanged_signal),
                       (XObject*)self, xcompleter_modelChangedSlot);
    XObject_disconnect(m, XSignal(XAbstractItemModel_rowsInserted_signal),
                       (XObject*)self, xcompleter_modelChangedSlot);
    XObject_disconnect(m, XSignal(XAbstractItemModel_rowsRemoved_signal),
                       (XObject*)self, xcompleter_modelChangedSlot);
    XObject_disconnect(m, XSignal(XAbstractItemModel_columnsInserted_signal),
                       (XObject*)self, xcompleter_modelChangedSlot);
    XObject_disconnect(m, XSignal(XAbstractItemModel_columnsRemoved_signal),
                       (XObject*)self, xcompleter_modelChangedSlot);
    XObject_disconnect(m, XSignal(XAbstractItemModel_dataChanged_signal),
                       (XObject*)self, xcompleter_modelChangedSlot);
    XObject_disconnect(m, XSignal(XObject_destroyed_signal),
                       (XObject*)self, xcompleter_modelDestroyedSlot);
}

/** @brief 在新模型上挂 8 个连接（与 Qt 代理的 setSourceModel 同集合）。
 *  @note  无模型不连；直连（同线程，与 Qt 默认 AutoConnection 在本场景
 *         同效）。同模型重复 setModel 不会重连（见 XCompleter_setModel）。 */
static void xcompleter_attachModelSignals(XCompleter* self)
{
    XObject* m;
    if (!self || !self->m_model) return;
    m = (XObject*)self->m_model;
    XObject_connect(m, XSignal(XAbstractItemModel_modelReset_signal),
                    (XObject*)self, xcompleter_modelChangedSlot,
                    XConnectionType_Direct);
    XObject_connect(m, XSignal(XAbstractItemModel_layoutChanged_signal),
                    (XObject*)self, xcompleter_modelChangedSlot,
                    XConnectionType_Direct);
    XObject_connect(m, XSignal(XAbstractItemModel_rowsInserted_signal),
                    (XObject*)self, xcompleter_modelChangedSlot,
                    XConnectionType_Direct);
    XObject_connect(m, XSignal(XAbstractItemModel_rowsRemoved_signal),
                    (XObject*)self, xcompleter_modelChangedSlot,
                    XConnectionType_Direct);
    XObject_connect(m, XSignal(XAbstractItemModel_columnsInserted_signal),
                    (XObject*)self, xcompleter_modelChangedSlot,
                    XConnectionType_Direct);
    XObject_connect(m, XSignal(XAbstractItemModel_columnsRemoved_signal),
                    (XObject*)self, xcompleter_modelChangedSlot,
                    XConnectionType_Direct);
    XObject_connect(m, XSignal(XAbstractItemModel_dataChanged_signal),
                    (XObject*)self, xcompleter_modelChangedSlot,
                    XConnectionType_Direct);
    XObject_connect(m, XSignal(XObject_destroyed_signal),
                    (XObject*)self, xcompleter_modelDestroyedSlot,
                    XConnectionType_Direct);
}

/* ==================== 生命周期与虚表 ==================== */

static void VX_completer_deinit(XCompleter* self)
{
    if (!self) return;
    xc_completerStopGuard(self);
    /* 摘模型信号链（接收者析构前显式断开 8 个连接；模型可能晚于本对象
       存亡，m_model 仅借用、不释放）。 */
    xcompleter_detachModelSignals(self);
    self->m_model = NULL;
    /* [2026-11-21] 摘补全宿主的 destroyed 自摘链。 */
    if (self->m_widget) {
        XObject_disconnect((XObject*)self->m_widget,
                             XSignal(XObject_destroyed_signal),
                             (XObject*)self, xc_widgetDestroyedSlot);
        self->m_widget = NULL;
    }
    /* 内部默认弹层归本类所有（对标 QCompleter 的 popup 为 QObject 子对象）：
     * 顶层窗口先亡时 destroyed 槽已把指针摘空，这里兜底释放存活弹层。 */
    xc_defaultPopupDestroy(self);
    /* 外接弹层自 setPopup 起**归本类所有**（Qt：setPopup 接管 +
     * QCompleterPrivate::~QCompleterPrivate 的 `delete popup`）：
     * 先摘 destroyed 自摘链再删除，删除帧上槽不再回写本对象。 */
    if (self->m_popup) {
        XWidget* popup = self->m_popup;
        self->m_popup = NULL;
        XObject_disconnect((XObject*)popup,
                           XSignal(XObject_destroyed_signal),
                           (XObject*)self, xc_popupDestroyedSlot);
        XClassDelete((XClass*)popup);
    }
    /* 完成候选代理模型归本类所有（C11）。 */
    if (self->m_proxy) {
        XClassDelete((XClass*)self->m_proxy);
        self->m_proxy = NULL;
    }
    if (self->m_prefix) {
        XClassDelete((XClass*)self->m_prefix);
        self->m_prefix = NULL;
    }
    if (self->m_completedPrefix) {
        XClassDelete((XClass*)self->m_completedPrefix);
        self->m_completedPrefix = NULL;
    }
    if (self->m_currentCompletion) {
        XClassDelete((XClass*)self->m_currentCompletion);
        self->m_currentCompletion = NULL;
    }
    if (self->m_matches) {
        XClassDelete((XClass*)self->m_matches);
        self->m_matches = NULL;
    }
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

/* 〔2026-11-21 开放〕pathFromIndex / splitPath 虚槽的基类缺省实现
 * （定义在文件后段；Qt 对应物：qcompleter.h:107 / :108）。 */
static XString* VXCompleter_pathFromIndex(const XCompleter* self, int row);
static void VXCompleter_splitPath(const XCompleter* self, const XString* path,
                                  XString** dirOut, XString** fileOut);

XVtable* XCompleter_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XCompleter)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VX_completer_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VX_completer_timerEvent);
    /* 〔2026-11-21 开放〕pathFromIndex / splitPath 虚槽（对标 Qt 6.8 的两个
       public virtual：qcompleter.h:107 / :108）。此前两者是普通函数、
       不在虚表 ⇒ 派生补全器无法覆写（矩阵 §2 的能力面缺口）。缺省业务
       挂表、分派入口走查槽；基类缺省行为与提槽前逐条等价。槽位号追加在
       枚举末尾，既有槽位序不变。 */
    XVTABLE_OVERLOAD_DEFAULT(EXCompleter_PathFromIndex,
                             VXCompleter_pathFromIndex);
    XVTABLE_OVERLOAD_DEFAULT(EXCompleter_SplitPath, VXCompleter_splitPath);
    return XVTABLE_DEFAULT;
}

void XCompleter_init(XCompleter* self, XObject* parent)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XObject_init(&self->m_base);
    if (parent)
        XObject_setParent((XObject*)self, parent);
    XClassSetVtable(self, XCompleter);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    self->m_completionMode = XCompleterCompletionMode_PopupCompletion;
    self->m_filterMode = XCompleterFilterMode_StartsWith;
    self->m_modelSorting = XCompleterModelSorting_UnsortedModel;
    self->m_completionColumn = 0;
    /* Qt 默认 Qt::EditRole=2（qcompleter.cpp:794；本机探针 role=2）。 */
    self->m_completionRole = 2;
    self->m_caseSensitivity = XChar_CaseSensitive;
    self->m_maxVisibleItems = 7;
    self->m_wrapAround = true; /* Qt 默认 true。 */
    self->m_popup = NULL;
    self->m_popupGuardTimer = XTIMER_INVALID_ID;
    self->m_proxy = NULL;
    self->m_completedPrefix = NULL; /* complete() 前缀快照（拥有）。 */
    self->m_currentRow = -1;
    self->m_matches = XVector_Create(int);
}

XCompleter* XCompleter_create_ex(XMemoryType memory, XObject* parent)
{
    XCompleter* self =
        (XCompleter*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XCompleter_init(self, parent);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

XCompleter* XCompleter_create_2_ex(XMemoryType memory,
                                   XAbstractItemModel* model,
                                   XObject* parent)
{
    XCompleter* self = XCompleter_create_ex(memory, parent);
    if (!self) return NULL;
    /* 对标 QCompleter(model, parent)：Qt 构造经 setModel 装模型，而
       QCompleter::setModel 在模型行数 > 0 时立即把代理当前行置 0
       （qcompleter.cpp 的 setModel 分支），即“空前缀 + 有模型”就已经有
       完成列表/当前补全（本机 Qt 6.8 探针：构造后 completionCount=6、
       currentRow=0、currentCompletion="Open File"）。此处走 setModel
       以复用同一条重建链路。 */
    XCompleter_setModel(self, model);
    return self;
}

/* ==================== 模型与属性（对标 QCompleter） ==================== */

void XCompleter_setModel(XCompleter* self, XAbstractItemModel* model)
{
    if (!self) return;
    /* 换模型：先断开旧模型的全部连接（对标 Qt QCompletionModel::
       setSourceModel 的 `QObject::disconnect(sourceModel(), nullptr, this,
       nullptr)`，qcompleter.cpp:146-147），再挂新模型的 8 个信号——旧模型
       日后的结构/数据变化不得再驱动本补全器；随后重建候选。同模型重复
       设置 = 完全空操作（对标 QCompleter::setModel 首句
       `if (oldModel == model) return;`，qcompleter.cpp:1067-1068）：既不
       重连也不重建——rebuild 会清完成列表、把当前行打回首命中行并按首项
       变化重发 highlighted（本文件 :298/:306-307/:342-344/:346-356），
       同模型重设等于丢调用方手工设置的高亮行。NULL→模型（构造路径
       XCompleter_create_2_ex）、模型→NULL、换模型都走本分支照常重建；
       NULL→NULL 与同模型同样早退（Qt 同款）。 */
    if (self->m_model != model) {
        xcompleter_detachModelSignals(self);
        self->m_model = model;
        xcompleter_attachModelSignals(self);
        xcompleter_rebuild(self);
    }
}

XAbstractItemModel* XCompleter_model(const XCompleter* self)
{
    return self ? self->m_model : NULL;
}

void XCompleter_setCompletionMode(XCompleter* self,
                                  XCompleterCompletionMode mode)
{
    if (!self || self->m_completionMode == mode) return;
    self->m_completionMode = mode;
    /* 对标 Qt QCompleter::setCompletionMode（util/qcompleter.cpp:1121-1138）：
     * `d->proxy->setFiltered(mode != UnfilteredPopupCompletion);` ⇒ 改模式
     * 会**立刻改变代理的过滤状态**（候选列表随之重算）。此前本库只存
     * 模式、不触发重建 ⇒ 候选列表与 completionCount 仍是旧口径。 */
    /* Inline 分支（同 Qt `d->popup->deleteLater(); d->popup = nullptr;`）：
     * Inline 模式不再使用弹层 ⇒ 外接弹层与内部默认弹层都摘空并**延迟**
     * 销毁（Qt 同款 deleteLater，避免在事件处理帧内同步销毁）。 */
    if (mode == XCompleterCompletionMode_InlineCompletion) {
        if (self->m_popup) {
            XWidget* popup = self->m_popup;
            self->m_popup = NULL;
            XObject_disconnect((XObject*)popup,
                               XSignal(XObject_destroyed_signal),
                               (XObject*)self, xc_popupDestroyedSlot);
            XObject_deleteLater((XObject*)popup);
        }
        if (self->m_defaultPopup) {
            XListWidget* popup = self->m_defaultPopup;
            self->m_defaultPopup = NULL;
            xc_completerStopGuard(self);
            XObject_deleteLater((XObject*)popup);
        }
    }
    xcompleter_rebuild(self);
}

XCompleterCompletionMode XCompleter_completionMode(const XCompleter* self)
{
    return self ? self->m_completionMode
                : XCompleterCompletionMode_PopupCompletion;
}

void XCompleter_setCompletionPrefix(XCompleter* self,
                                    const XString* prefix)
{
    if (!self) return;
    xcompleter_replaceString(&self->m_prefix, prefix);
    xcompleter_rebuild(self);
}

void XCompleter_setCompletionPrefix_2(XCompleter* self, const char* utf8)
{
    XString* prefix;
    if (!self) return;
    prefix = utf8 ? XString_create_utf8(utf8) : NULL;
    XCompleter_setCompletionPrefix(self, prefix);
    if (prefix)
        XClassDelete((XClass*)prefix);
}

XString* XCompleter_completionPrefix(const XCompleter* self)
{
    if (!self || !self->m_prefix) return NULL;
    return XString_create_copy(self->m_prefix);
}

void XCompleter_setCompletionColumn(XCompleter* self, int column)
{
    if (!self) return;
    self->m_completionColumn = column;
    xcompleter_rebuild(self);
}

int XCompleter_completionColumn(const XCompleter* self)
{
    return self ? self->m_completionColumn : 0;
}

void XCompleter_setCompletionRole(XCompleter* self, int role)
{
    if (!self || self->m_completionRole == role) return;
    /* 对标 QCompleter::setCompletionRole（qcompleter.cpp:1648-1655）：
     * 角色变化使代理模型失效 ⇒ 本实现等价重建完成列表（角色参与读取）。 */
    self->m_completionRole = role;
    xcompleter_rebuild(self);
}

int XCompleter_completionRole(const XCompleter* self)
{
    /* 默认 Qt::EditRole=2（qcompleter.cpp:794；本机 Qt 6.8 探针 role=2）。 */
    return self ? self->m_completionRole : 2;
}

void XCompleter_setCaseSensitivity(XCompleter* self,
                                   XChar_CaseSensitivity cs)
{
    if (!self) return;
    self->m_caseSensitivity = cs;
    xcompleter_rebuild(self);
}

XChar_CaseSensitivity XCompleter_caseSensitivity(const XCompleter* self)
{
    return self ? self->m_caseSensitivity : XChar_CaseSensitive;
}

void XCompleter_setFilterMode(XCompleter* self, XCompleterFilterMode mode)
{
    if (!self) return;
    /* Qt 6.8 qcompleter.cpp:1166-1183：同值早退；仅三值合法，非法值
       qWarning 后**原样保留**旧模式（旧实现无条件写入并重建）。 */
    if (self->m_filterMode == (uint8_t)mode) return;
    if (mode != XCompleterFilterMode_Contains &&
        mode != XCompleterFilterMode_StartsWith &&
        mode != XCompleterFilterMode_EndsWith) {
        XPrintf("[XCompleter] Unhandled QCompleter::filterMode flag is used.\n");
        return;
    }
    self->m_filterMode = (uint8_t)mode;
    xcompleter_rebuild(self);
}

XCompleterFilterMode XCompleter_filterMode(const XCompleter* self)
{
    return self ? self->m_filterMode : XCompleterFilterMode_StartsWith;
}

void XCompleter_setModelSorting(XCompleter* self,
                                XCompleterModelSorting sorting)
{
    if (!self || self->m_modelSorting == sorting) return;
    self->m_modelSorting = sorting;
    /* Qt 切换排序假设时重建补全引擎；本实现等价地重建完成列表。 */
    xcompleter_rebuild(self);
}

XCompleterModelSorting XCompleter_modelSorting(const XCompleter* self)
{
    return self ? self->m_modelSorting
                : XCompleterModelSorting_UnsortedModel;
}

void XCompleter_setWrapAround(XCompleter* self, bool wrap)
{
    if (!self) return;
    self->m_wrapAround = wrap;
}

bool XCompleter_wrapAround(const XCompleter* self)
{
    return self ? self->m_wrapAround : true;
}

void XCompleter_setMaxVisibleItems(XCompleter* self, int maxItems)
{
    if (!self) return;
    /* 对标 Qt 6.8 QCompleter::setMaxVisibleItems（util/qcompleter.cpp:
     * 1702-1711）：**负值被拒**（qWarning + 保留原值），X 侧无 qWarning
     * ⇒ 静默保留原值。0 合法（Qt 弹层按 qMin(0, rowCount) ⇒ 空弹层）。
     * 此前本库把负值钳成 0，而 0 在 Qt 口径下是「弹层空」⇒ 负值会
     * 误清空弹层。 */
    if (maxItems < 0) return;
    self->m_maxVisibleItems = maxItems;
}

int XCompleter_maxVisibleItems(const XCompleter* self)
{
    return self ? self->m_maxVisibleItems : 7;
}

void XCompleter_setWidget(XCompleter* self, XWidget* widget)
{
    if (!self) return;
    /* [2026-11-21 主线程 Qt 对齐] Qt 以 QPointer<QWidget> 持有补全宿主
     * （qcompleter_p.h:47 `QPointer<QWidget> widget;`）⇒ 宿主先销毁时指针自动
     * 置空；X 侧原为裸借用指针且无自摘 ⇒ 宿主销毁后 m_widget 悬垂，而
     * 弹层定位/尺寸/高亮路径（.c:575/:595/:688/:887/:1070）都会解引用它
     * ⇒ 用-after-free。现按本文件已有的「弹层销毁自摘」同款模式接线。 */
    if (self->m_widget && self->m_widget != widget) {
        XObject_disconnect((XObject*)self->m_widget,
                             XSignal(XObject_destroyed_signal),
                             (XObject*)self, xc_widgetDestroyedSlot);
    }
    self->m_widget = widget;
    if (widget) {
        XObject_connect((XObject*)widget,
                          XSignal(XObject_destroyed_signal),
                          (XObject*)self, xc_widgetDestroyedSlot,
                          XConnectionType_Direct);
    }
}

XWidget* XCompleter_widget(const XCompleter* self)
{
    return self ? self->m_widget : NULL;
}

void XCompleter_setPopup(XCompleter* self, XWidget* popup)
{
    if (!self) return;
    /* 传入内部默认弹层 = 同值无操作（它本就归本类所有；对标 Qt
     * setPopup(d->popup) 的 `if (popup == d->popup) return;`）。 */
    if (popup && popup == (XWidget*)self->m_defaultPopup) return;
    if (popup == self->m_popup) return;
    /* 对标 QCompleter::setPopup（qcompleter.cpp:1206-1222）：替换弹层时
       **删除旧弹层**（无论外接还是懒建默认）——Qt 对 d->popup 无条件
       `delete`；随后新弹层归补全器（析构删除）。2026-11-23 C8 起撤销
       原「外接视图借用不删」扩展。传 NULL 是 X 的显式清理扩展（Qt 侧
       Q_ASSERT，release 下未定义）：同样删除被接管弹层并回落默认弹层。 */
    if (self->m_popup) {
        XWidget* old = self->m_popup;
        self->m_popup = NULL;
        XObject_disconnect((XObject*)old,
                           XSignal(XObject_destroyed_signal),
                           (XObject*)self, xc_popupDestroyedSlot);
        XClassDelete((XClass*)old);
    }
    if (popup) xc_defaultPopupDestroy(self);
    self->m_popup = popup;
    if (popup) {
        /* 外部先销毁（违反所有权契约）时自摘，避免补全器存活期解引用
         * 悬垂弹层；正常路径由本类删除，删除前已摘链。 */
        XObject_connect((XObject*)popup,
                        XSignal(XObject_destroyed_signal),
                        (XObject*)self, xc_popupDestroyedSlot,
                        XConnectionType_Direct);
    }
}

/* ==================== 补全结果（对标 QCompleter） ==================== */

/* ---------- 默认弹层（对标 QCompleter popup；懒建于首次匹配） ---------- */

/** @brief 发射 activated 信号对（对标 QCompleterPrivate::_q_complete 的
 *  采纳分支，qcompleter.cpp:869-876：else 分支成对 emit activated(index)
 *  + activated(completion)；本库以 (row,col) 平铺承载 index）。 */
static void xc_emitActivated(XCompleter* self, int row)
{
    XString* completion;
    int col;
    if (!self || row < 0) return;
    col = self->m_completionColumn;
    xcompleter_emitIntSignal(self,
                             (size_t)XCompleter_activatedIndex_signal(
                                 self, row, col),
                             row);
    completion = XCompleter_currentCompletion(self);
    if (completion) {
        xcompleter_emitTextSignal(self,
                                  (size_t)XCompleter_activated_signal,
                                  completion);
        /* 【P2-31 删除 2026-11-13】textActivated 是 activated 的旧命名重复
           别名（语义完全重复）⇒ 信号与第二路成对发射一并删除。 */
        XClassDelete((XClass*)completion);
    }
}

void XCompleter_acceptCurrent(XCompleter* self)
{
    if (!self) return;
    /* Qt 的键盘采纳（eventFilter 的 Return/Enter/Tab，qcompleter.cpp:
       1394-1400）与鼠标点击走同一发射点 _q_complete(index,false)：
       activated(index) + activated(text) 成对发射。 */
    xc_emitActivated(self, self->m_currentRow);
}

/** @brief 补全弹层点击槽：行号 -> 候选文本 -> 写回编辑框并隐藏。 */
static void xc_popupClickedSlot(XObject* receiver, XVarList* args)
{
    XCompleter* self = (XCompleter*)receiver;
    XString* text;
    XWidget* editor;
    if (!self || !args) return;
    XVarList_args_1(args, int, row);
    if (row < 0) return;
    XCompleter_setCurrentRow(self, row);
    text = XCompleter_currentCompletion(self);
    /* 对标 Qt _q_complete 采纳分支：点击行即候选采纳，成对发射
       activated(index)/activated(completion)（qcompleter.cpp:869-876）。
       此前仅回写编辑框，调用方无从得知哪条候选被采纳（activated 系列零
       发射点）。 */
    xc_emitActivated(self, row);
    editor = self->m_widget;
    /* 写回编辑框（默认弹层服务于 XLineEdit 场景；其余编辑控件仅发
       activated 信号供调用方接线）。 */
    if (editor && XClassGetVtable(editor) == XLineEdit_class_init()) {
        XLineEdit_setText((XLineEdit*)editor,
                          text ? XString_toUtf8(text) : "");
        XLineEdit_cursorForward((XLineEdit*)editor, false, 1 << 20);
    }
    if (text) XClassDelete((XClass*)text);
    XCompleter_hidePopup(self);
}

/** @brief 编辑框在其顶层窗口中的偏移（弹层定位用）。 */
static void xc_editorTopOffset(XCompleter* self, int* outX, int* outY)
{
    XWidget* editor;
    XWidget* top;
    XWidget* w;
    int ox = 0;
    int oy = 0;
    editor = self ? self->m_widget : NULL;
    if (!editor) {
        if (outX) *outX = 0;
        if (outY) *outY = 0;
        return;
    }
    top = XWidget_topLevelWidget(editor);
    w = editor;
    while (w && w != top) {
        ox += XWidget_x(w);
        oy += XWidget_y(w);
        w = XWidget_parentWidget(w);
    }
    if (outX) *outX = ox;
    if (outY) *outY = oy;
}

void XCompleter_hidePopup(XCompleter* self)
{
    if (!self) return;
    /* 外接弹层优先：setPopup 挂接的外部视图同样响应隐藏（Esc 链路
       对两种弹层形态一致）。 */
    if (self->m_popup && XWidget_isVisible(self->m_popup))
        XWidget_setVisible(self->m_popup, false);
    if (self->m_defaultPopup &&
        XWidget_isVisible((XWidget*)self->m_defaultPopup))
        XWidget_setVisible((XWidget*)self->m_defaultPopup, false);
    /* 收层联动：解除鼠标抓取并停守护巡检（两者均幂等；弹层 HIDE
       事件链亦会执行一遍，双保险对齐"弹层不可见⇒无抓取无巡检"）。 */
    if (self->m_popup)
        XWidget_releaseMouse(self->m_popup);
    if (self->m_defaultPopup)
        XWidget_releaseMouse((XWidget*)self->m_defaultPopup);
    xc_completerStopGuard(self);
}

/* ==================== 弹层守护巡检（对标 QCompleter 编辑框事件过滤） ==================== */

/** @brief 停止弹层守护定时器（幂等）。 */
static void xc_completerStopGuard(XCompleter* self)
{
    if (!self || self->m_popupGuardTimer == XTIMER_INVALID_ID) return;
    XObject_killTimer((XObject*)self, self->m_popupGuardTimer);
    self->m_popupGuardTimer = XTIMER_INVALID_ID;
}

/** @brief 启动弹层守护定时器（幂等；仅弹层可见期间运行）。 */
static void xc_completerStartGuard(XCompleter* self)
{
    if (!self || self->m_popupGuardTimer != XTIMER_INVALID_ID) return;
    self->m_popupGuardTimer = XObject_startTimer(
        (XObject*)self, XC_POPUP_GUARD_INTERVAL_MS, XTimerType_CoarseTimer);
}

/** @brief 判断 w 是否位于 root 子树内（含相等）。 */
static bool xc_withinSubtree(const XWidget* root, const XWidget* w)
{
    const XWidget* it = w;
    while (it) {
        if (it == root) return true;
        it = XWidget_parentWidget(it);
    }
    return false;
}

/**
 * @brief 守护巡检：弹层可见期间编辑框离场即收层。
 * @details 对标 Qt QCompleter::eventFilter 对编辑框的 FocusOut（弹层
 *          可见时收层，qcompleter.cpp:1299-1304）与 Hide（编辑框隐藏
 *          即 popup->hide()，qcompleter.cpp:1306-1309）两分支。巡检面：
 *          ① 编辑框生效不可见（宿主页/祖先隐藏链，页切换场景）；
 *          ② 应用焦点移出"编辑框∪弹层"子树（对话框抢焦/点击其他可
 *          焦点控件）；点空白等无焦点迁移场景由弹层鼠标抓取的外点
 *          收层承担（见 XCompleterPopupList）。命中即 hidePopup（内部幂等）。
 */
static void VX_completer_timerEvent(XObject* object, XTimerEvent* event)
{
    XCompleter* self = (XCompleter*)object;
    XWidget* popup;
    XWidget* editor;
    XWidget* focus;
    if (!self || !event) return;
    if ((XTimerId)XTimerEvent_timerId(event) != self->m_popupGuardTimer) {
        /* 非守护定时器：交回基类（补全器当前无其他定时器，保守链回）。 */
        XClass_Parent(XObject, EXObject_TimerEvent,
                      void (*)(XObject*, XTimerEvent*))(object, event);
        return;
    }
    popup = XCompleter_popup(self);
    if (!popup || !XWidget_isVisible(popup)) {
        XCompleter_hidePopup(self);
        return;
    }
    editor = self->m_widget;
    if (!editor || !XWidget_isVisible(editor)) {
        /* 编辑框已隐藏（页切换/祖先隐藏链可达，孤儿浮层根修面②）。 */
        XCompleter_hidePopup(self);
        return;
    }
    focus = XWidget_appFocusWidget();
    if (focus && focus != editor &&
        !xc_withinSubtree(editor, focus) && !xc_withinSubtree(popup, focus)) {
        /* 焦点离场（孤儿浮层根修面①；Qt FocusOut 分支语义）。 */
        XCompleter_hidePopup(self);
    }
}

/* ==================== 默认弹层子类（外点收层 + 抓取联动） ==================== */

/**
 * @brief 默认弹层列表：XListWidget 派生（补全弹层专用行为）。
 * @details XGui 弹层是窗内子控件浮层（非独立 X 窗，xwininfo 实证），
 *          显示期抓取鼠标（对标 Qt 弹出列表的指针抓取语义）：全窗
 *          按压直投本层，落点在弹层矩形外即"点击弹层外"——收层并
 *          吞掉该按压（Qt QCompleter popup 的 MouseButtonPress
 *          !underMouse() 分支，qcompleter.cpp:1448/1467-1471）。修复
 *          第九轮活体 ①：弹层开着点空白/切页均不关的孤儿浮层。
 */
/* 子类槽位表注册：纯扩展（不新增槽位，END_SIZE 对齐 XListWidget）。 */
XCLASS_DEFINE_BEGING(XCompleterPopupList)
XCLASS_DEFINE_EXTEND_END(XCompleterPopupList, XListWidget)
typedef struct XCompleterPopupList
{
    XListWidget m_base;   /**< 基类成员；必须是第一个。 */
    XCompleter* m_owner;  /**< 拥有本弹层的补全器（借用，可为 NULL）。 */
} XCompleterPopupList;

static void VXCompleterPopupList_mousePressEvent(XWidget* self, XEvent* event)
{
    XCompleterPopupList* popup = (XCompleterPopupList*)self;
    XMouseEvent* mouse;
    XPoint pos;
    if (!self || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS) {
        if (self && event)
            XClass_Parent(XListWidget, EXWidget_MousePressEvent,
                          void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    mouse = (XMouseEvent*)event;
    pos = XMouseEvent_position(mouse);
    if (pos.x < 0 || pos.y < 0 ||
        pos.x >= XWidget_width(self) || pos.y >= XWidget_height(self)) {
        /* 抓取期直投的外点按压：收层并吞掉（Qt 对外点按压 return
           true 不透传底下控件——首击仅收层，与 QMenu 外点关闭同型）。 */
        if (popup->m_owner)
            XCompleter_hidePopup(popup->m_owner);
        else
            XWidget_releaseMouse(self);
        XEvent_accept(event);
        return;
    }
    XClass_Parent(XListWidget, EXWidget_MousePressEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

static void VXCompleterPopupList_hideEvent(XWidget* self, XEvent* event)
{
    XCompleterPopupList* popup = (XCompleterPopupList*)self;
    if (!self || !event || XEvent_type(event) != XEVENT_TYPE_HIDE) return;
    /* 收层联动：解除抓取 + 停守护（hidePopup 之外的隐藏路径兜底，
       如父窗口隐藏链直接压熄弹层）。 */
    XWidget_releaseMouse(self);
    if (popup->m_owner)
        xc_completerStopGuard(popup->m_owner);
    XClass_Parent(XListWidget, EXWidget_HideEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

static XVtable* XCompleterPopupList_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XCompleterPopupList)
    XVTABLE_INHERIT_XCLASS(XListWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent,
                             VXCompleterPopupList_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_HideEvent, VXCompleterPopupList_hideEvent);
    return XVTABLE_DEFAULT;
}

/** @brief 把补全器当前行同步为默认弹层 XListWidget 的视觉当前行。
 *  @details 对标 Qt：QCompleter 弹层（QListView）的 currentIndex 由
 *           QCompleterPrivate::setCurrentIndex 写入并绘制高亮条
 *           （qcompleter.cpp:816-831），complete() 弹出后当前候选与
 *           高亮随动。此前 xc_defaultPopupSync 只 addItem 不写视觉当
 *           前行，弹层列表恒纯白（Down 推进仅改标签/内联回填，列表
 *           无高亮反馈）。经 XListWidget_setCurrentRow 写当前行+选择
 *           集合（行模型单选联动）→ XListView paint 的 sel/cur 分支
 *           画 Highlight 高亮条，XWidget_update 随调随重绘。
 *  @note    无外接弹层（m_defaultPopup 空）或候选空时无操作；外接弹
 *           层的当前行由持有方自理（本通路不介入，同 m_popup 优先）。 */
static void xc_defaultPopupSyncCurrentRow(XCompleter* self)
{
    if (!self || !self->m_defaultPopup) return;
    if (XCompleter_completionCount(self) <= 0) return;
    XListWidget_setCurrentRow(self->m_defaultPopup, self->m_currentRow);
}

/** @brief 默认弹层 destroyed 自摘槽：弹层挂编辑框顶层窗口、设计上随
 *  顶层析构（本类不重复拥有），顶层先亡时必须清 m_defaultPopup 回
 *  指针，否则补全器存活期会触碰已释放弹层（反注册惯例对标 XMenu/
 *  XActionGroup 的动作 destroyed 自摘）。 */
static void xc_defaultPopupDestroyedSlot(XObject* receiver, XVarList* args){
    XCompleter* self = (XCompleter*)receiver;
    XObject* sender = XObject_sender(receiver);

    (void)args;
    if (!self || sender != (XObject*)self->m_defaultPopup) return;
    self->m_defaultPopup = NULL;
    /* 弹层已亡：守护巡检立即停表（巡检只触存活弹层）。 */
    xc_completerStopGuard(self);
}

/** @brief 外接弹层 destroyed 自摘槽。
 *  @details 外接弹层自 setPopup 起归本类所有，正常路径由本类删除
 *           （删除前先摘链）；若持有方违反契约先销毁，本槽把 m_popup
 *           摘回 NULL，避免补全器后续路径解引用悬垂指针。 */
static void xc_popupDestroyedSlot(XObject* receiver, XVarList* args){
    XCompleter* self = (XCompleter*)receiver;
    XObject* sender = XObject_sender(receiver);

    (void)args;
    if (!self || sender != (XObject*)self->m_popup) return;
    self->m_popup = NULL;
}

/** @brief 补全宿主 destroyed 自摘槽（= Qt 的 QPointer<QWidget> 语义）。
 * @details Qt 以 `QPointer<QWidget> widget;` 持有补全宿主
 *          （qcompleter_p.h:47）⇒ 宿主先销毁时指针**自动置空**。
 *          X 侧原为裸借用指针且无自摘 ⇒ 宿主销毁后 m_widget 悬垂，
 *          而弹层定位/尺寸/高亮路径（.c:575/:595/:688/:887/:1070）都会
 *          解引用它 ⇒ **用-after-free**。本槽在 destroyed 发射帧上清指针。
 * @note 〔2026-11-21 主线程 Qt 对齐〕与本文件既有的「弹层销毁自摘」同款模式。 */
static void xc_widgetDestroyedSlot(XObject* receiver, XVarList* args)
{
    XCompleter* self = (XCompleter*)receiver;
    XObject* sender = XObject_sender(receiver);

    (void)args;
    if (!self || sender != (XObject*)self->m_widget) return;
    self->m_widget = NULL;
    /* 宿主已亡 ⇒ 弹层无处定位 ⇒ 停守护巡检并释放弹层（不静默留悬垂弹层）。 */
    xc_completerStopGuard(self);
}

/**
 * @brief 确保默认弹层存在（懒建；parent 可为 NULL）。
 * @details 对标 QCompleter::popup 的懒建（qcompleter.cpp:1264-1279）：
 *          以补全专用子类实例化（XListWidget 布局前缀兼容；事件槽经
 *          虚表多态分派）；有编辑框顶层窗口时挂到顶层（z 序/生命周期），
 *          没有时先建为无父窗口，首次 complete 时再挂。
 * @param self 补全器；NULL 返回 NULL。
 * @param top 期望父控件（可为 NULL）。
 * @return 默认弹层借用指针；创建失败 NULL。
 */
static XListWidget* xc_defaultPopupEnsure(XCompleter* self, XWidget* top)
{
    XCompleterPopupList* list;
    if (!self) return NULL;
    if (self->m_defaultPopup) {
        /* 无父窗口的早期弹层在编辑框顶层可用后补挂（Qt setWidget 后
         * popup 仍为顶层窗；本库弹层是窗内子控件，须有父才能随窗显示）。 */
        if (top && !XWidget_parentWidget((XWidget*)self->m_defaultPopup))
            XWidget_setParent_2((XWidget*)self->m_defaultPopup, top);
        return self->m_defaultPopup;
    }
    list = (XCompleterPopupList*)XMemory_malloc(
        sizeof(*list), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!list) return NULL;
    XListWidget_init(&list->m_base, top, 0);
    XClassSetVtable(list, XCompleterPopupList);
    Set_Class_Memory(list, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(list, true);
    list->m_owner = self;
    self->m_defaultPopup = &list->m_base;
    XObject_connect((XObject*)self->m_defaultPopup,
                      XSignal(XListWidget_itemClicked_signal),
                      (XObject*)self, xc_popupClickedSlot,
                      XConnectionType_Direct);
    /* 弹层销毁反注册：顶层窗口先析构时自摘回指针（防悬垂）。 */
    XObject_connect((XObject*)self->m_defaultPopup,
                      XSignal(XObject_destroyed_signal),
                      (XObject*)self, xc_defaultPopupDestroyedSlot,
                      XConnectionType_Direct);
    return self->m_defaultPopup;
}

/** @brief 释放内部默认弹层（setPopup 替换 / deinit；幂等）。 */
static void xc_defaultPopupDestroy(XCompleter* self)
{
    XListWidget* popup;
    if (!self || !self->m_defaultPopup) return;
    popup = self->m_defaultPopup;
    self->m_defaultPopup = NULL;
    xc_completerStopGuard(self);
    XClassDelete((XClass*)popup);
}

/** @brief 按 completionRole 读取单元格文本（Display/Edit 之外无承载）。
 *  @details 模型文档口径：DisplayRole(0)/EditRole(2) 同走单元格文本，其余
 *           角色无数据（XAbstractItemModel.h 的 match/role 注释）。Qt 对
 *           不支持的 role 从模型拿到无效 QVariant ⇒ 无候选；本库以 NULL
 *           表达同一结果。 */
static const XString* xc_cellText(const XCompleter* self, int row)
{
    /* [GAP-05] 按 self->m_completionRole 取数（不再硬门 Display/Edit）：
     * 任意角色经模型 dataRole 查询——Display/Edit 走 m_cells 主通道，
     * 其余角色走逐角色稀疏表（setItemData/dataRole 可写可读）。 */
    if (!self || !self->m_model) return NULL;
    return XAbstractItemModel_dataRole(self->m_model, row,
                                       self->m_completionColumn,
                                       self->m_completionRole);
}

/** @brief 默认弹层同步显示（rect 为编辑框局部定位矩形，NULL=编辑框几何）。 */
static void xc_defaultPopupSyncRect(XCompleter* self, const XRect* rect)
{
    XWidget* editor;
    XWidget* top;
    int count;
    int rows;
    int ex = 0;
    int ey = 0;
    int width;
    int i;
    if (!self) return;
    editor = self->m_widget;
    count = XCompleter_completionCount(self);
    if (!editor || self->m_popup) return; /* 外接弹层优先，本通路不介入。 */
    if (count <= 0) {
        XCompleter_hidePopup(self);
        return;
    }
    top = XWidget_topLevelWidget(editor);
    if (!xc_defaultPopupEnsure(self, top)) return;
    XListWidget_clear(self->m_defaultPopup);
    for (i = 0; i < count; ++i) {
        int* modelRow = (int*)XVector_at_base(self->m_matches, i);
        const XString* cell;
        char buf[256];
        if (!modelRow) continue;
        cell = xc_cellText(self, *modelRow);
        if (!cell) continue;
        XSnprintf(buf, sizeof(buf), "%s",
                 XString_toUtf8(cell) ? XString_toUtf8(cell) : "");
        XListWidget_addItem_2(self->m_defaultPopup, buf);
    }
    /* 重建后同步视觉当前行（重建把 m_currentRow 复位/推进到首命中，
       弹层高亮条随动——初始弹出即首项高亮，对标 Qt 弹层）。 */
    xc_defaultPopupSyncCurrentRow(self);
    /* 可见行数上限取 maxVisibleItems（对标 Qt 6.8 QCompleterPrivate::
     * showPopup：`int h = (popup->sizeHintForRow(0) * qMin(maxVisibleItems,
     * popup->model()->rowCount()) + 3) + 3;`（util/qcompleter.cpp:892））
     * ——此前本库**写死 6 行**，⇒ maxVisibleItems 从不被消费（死开关，
     * 2026-11-21「仅状态承载」形态审计查出）。Qt 缺省 7
     * （util/qcompleter.cpp:796）⇒ 缺省弹层高度随之为 7 行；0 ⇒ 空弹层
     * （qMin 口径）。行高沿用本库固定 24px（Qt 取 sizeHintForRow(0)，
     * 本库列表无逐行 sizeHint 通道）。 */
    rows = self->m_maxVisibleItems < count ? self->m_maxVisibleItems : count;
    if (rows < 0) rows = 0;
    xc_editorTopOffset(self, &ex, &ey);
    if (rect && rect->width > 0 && rect->height > 0) {
        /* 对标 QCompleter::complete(const QRect&)：矩形有效时用其宽并把
         * 弹层锚到 bottomLeft（qcompleter.cpp:897-900）；本库坐标为编辑框
         * 局部，故平移到编辑器原点。宽度下限 160 为本库弹层可用性下限。 */
        ex += rect->x;
        ey += rect->y + rect->height;
        width = rect->width > 160 ? rect->width : 160;
    } else {
        ey += XWidget_height(editor);
        width = XWidget_width(editor) > 160 ? XWidget_width(editor) : 160;
    }
    XWidget_setGeometry((XWidget*)self->m_defaultPopup, ex, ey, width,
                        rows * 24 + 4);
    XWidget_setVisible((XWidget*)self->m_defaultPopup, true);
    /* 显示期抓取鼠标（点空白/点其他控件的外点按压直投弹层→收层）
       并启动守护巡检（编辑框隐藏/焦点离场→收层）。 */
    XWidget_grabMouse((XWidget*)self->m_defaultPopup);
    xc_completerStartGuard(self);
}

static void xc_defaultPopupSync(XCompleter* self)
{
    xc_defaultPopupSyncRect(self, NULL);
}

void XCompleter_complete(XCompleter* self)
{
    XCompleter_complete_2(self, NULL);
}

void XCompleter_complete_2(XCompleter* self, const XRect* rect)
{
    bool prefixChanged;
    if (!self) return;
    /* Qt 6.8 qcompleter.cpp:1500-1526：complete() 只取
       `proxy->currentIndex(false)` 显示候选 —— **不重建模型、不重置当前行**；
       过滤在 setCompletionPrefix() 时已完成。InlineCompletion 分支只以
       当前完成发 highlighted 并返回。旧 X 每次 complete 都 rebuild ⇒
       键盘导航后的当前行被打回 0。 */
    if (self->m_completionMode == XCompleterCompletionMode_InlineCompletion) {
        if (self->m_currentCompletion)
            xcompleter_emitTextSignal(self,
                                      (size_t)XCompleter_highlighted_signal,
                                      self->m_currentCompletion);
        return;
    }
    prefixChanged = ((self->m_prefix == NULL) !=
                     (self->m_completedPrefix == NULL));
    if (!prefixChanged && self->m_prefix && self->m_completedPrefix)
        prefixChanged = !XString_equals(self->m_prefix,
                                        self->m_completedPrefix,
                                        XChar_CaseSensitive);
    if (prefixChanged) {
        xcompleter_rebuild(self);
        xcompleter_replaceString(&self->m_completedPrefix, self->m_prefix);
    }
    /* 默认弹层同步：Popup/Unfiltered 模式且候选非空时于编辑框下方
       显示候选列表（对标 QCompleter popup）；无候选隐藏。 */
    if (self->m_completionMode == XCompleterCompletionMode_PopupCompletion ||
        self->m_completionMode ==
            XCompleterCompletionMode_UnfilteredPopupCompletion) {
        xc_defaultPopupSyncRect(self, rect);
    }
}

XString* XCompleter_currentCompletion(const XCompleter* self)
{
    if (!self || !self->m_currentCompletion) return NULL;
    return XString_create_copy(self->m_currentCompletion);
}

int XCompleter_currentRow(const XCompleter* self)
{
    return self ? self->m_currentRow : -1;
}

int XCompleter_currentIndex(const XCompleter* self)
{
    int* item;
    if (!self || self->m_currentRow < 0 || !self->m_matches) return -1;
    item = (int*)XVector_at_base(self->m_matches, self->m_currentRow);
    return item ? *item : -1;
}

int XCompleter_completionCount(const XCompleter* self)
{
    if (!self || !self->m_matches) return 0;
    return (int)XVector_size_base((const XContainer*)self->m_matches);
}

bool XCompleter_setCurrentRow(XCompleter* self, int row)
{
    int count;
    if (!self) return false;
    count = XCompleter_completionCount(self);
    /* 对标 QCompletionModel::setCurrentRow（qcompleter.cpp:256-269）：
       row<0 或 row>=matchCount 一律返回 false——环绕只发生在弹层按键
       导航层（XLineControl complete 的 Up/Down 分支已自带 wrap），不在
       setCurrentRow 内取模。调用方以返回值区分「设置成功」与「越界」。 */
    if (count <= 0) return false;
    if (row < 0 || row >= count) return false;
    xcompleter_applyCurrentRow(self, row);
    /* 当前候选行变化即时同步弹层视觉高亮（弹层可见时高亮条随
       Down/Up 推进逐行移动，对标 Qt 弹层 currentIndex 联动）。 */
    xc_defaultPopupSyncCurrentRow(self);
    return true;
}

XAbstractItemModel* XCompleter_completionModel(const XCompleter* self)
{
    XCompleter* mutableSelf = (XCompleter*)self;
    if (!self) return NULL;
    /* 对标 QCompleter::completionModel（qcompleter.cpp:1792-1795）：返回
     * **过滤后的代理模型**（Qt 的 d->proxy），不是源模型。X 无通用代理层
     * ⇒ 本类持有专用代理模型，按 m_matches 同步行集与单列文本（C11）。 */
    if (!mutableSelf->m_proxy) {
        mutableSelf->m_proxy = xcp_create();
        if (!mutableSelf->m_proxy) return NULL;
    }
    xcompleter_syncProxy(mutableSelf);
    return (XAbstractItemModel*)mutableSelf->m_proxy;
}

/** @brief pathFromIndex 虚槽的基类缺省实现（对标 Qt 6.8
 *         QCompleter::pathFromIndex(const QModelIndex&)，
 *         qcompleter.h:107；实现 qcompleter.cpp:1809-1844）。
 *  @details 语义与提槽前的公开实现**逐条等价**（本批只开「可覆写」
 *           能力，不改任何既有语义）：取底层模型第 row 行、
 *           completionColumn 列的单元格文本并返回其拷贝；无模型/
 *           row<0/行号越界/单元格无文本时返回 NULL。 */
static XString* VXCompleter_pathFromIndex(const XCompleter* self, int row)
{
    const XString* cell;
    if (!self || !self->m_model || row < 0) return NULL;
    if (row >= XAbstractItemModel_rowCount(self->m_model)) return NULL;
    cell = xc_cellText(self, row);
    if (!cell) return NULL;
    return XString_create_copy(cell);
}

/** @brief pathFromIndex 对外入口：按虚表槽分派（对标 Qt 的 virtual
 *         pathFromIndex，qcompleter.h:107）。
 *  @details 派生补全器覆写 `EXCompleter_PathFromIndex` 槽后，本入口
 *           转发到派生实现；未覆写（或槽未挂表）时走基类缺省
 *           `VXCompleter_pathFromIndex`（与提槽前逐条等价）。
 *  @note    NULL 自对象沿用提槽前的**静默**返回 NULL（不改既有语义）。 */
XString* XCompleter_pathFromIndex(const XCompleter* self, int row)
{
    if (!self || !XClassGetVtable((XClass*)self)) return NULL;
    if (!XClassGetVirtualFunc(self, EXCompleter_PathFromIndex, XString*))
        return VXCompleter_pathFromIndex(self, row);
    return XClassGetVirtualFunc(self, EXCompleter_PathFromIndex,
                                XString* (*)(const XCompleter*, int))(self,
                                                                       row);
}

/** @brief splitPath 虚槽的基类缺省实现（对标 Qt 6.8
 *         QCompleter::splitPath(const QString&)，qcompleter.h:108；实现
 *         qcompleter.cpp:1858-1891）。
 *  @details 语义与提槽前的公开实现**逐条等价**：按 POSIX 分隔符 '/'
 *           拆成 (目录, 文件名)——最后一个 '/' 之前的全部字节为目录
 *           （不含分隔符），之后为文件名；无 '/' 时目录为空串、文件名为
 *           整个路径；以 '/' 结尾时文件名为空串；两个输出均为**新建**
 *           XString（调用方拥有并负责 XClassDelete）。 */
static void VXCompleter_splitPath(const XCompleter* self, const XString* path,
                                  XString** dirOut, XString** fileOut)
{
    const char* utf8;
    size_t len;
    size_t i;
    size_t slash;
    size_t dirLen;
    size_t fileStart;
    (void)self; /* 保留 Qt 成员函数形态；XGui 无 QFileSystemModel 判定。 */
    if (dirOut) *dirOut = NULL;
    if (fileOut) *fileOut = NULL;
    utf8 = path ? XString_toUtf8(path) : NULL;
    if (!utf8) utf8 = "";
    len = XStrlen(utf8);
    slash = (size_t)-1;
    for (i = len; i > 0; --i) {
        if (utf8[i - 1] == '/') {
            slash = i - 1;
            break;
        }
    }
    dirLen = (slash == (size_t)-1) ? 0 : slash;
    fileStart = (slash == (size_t)-1) ? 0 : slash + 1;
    if (dirOut)
        *dirOut = xcompleter_subStringUtf8(utf8, 0, dirLen);
    if (fileOut)
        *fileOut = xcompleter_subStringUtf8(utf8, fileStart, len - fileStart);
}

/** @brief splitPath 对外入口：按虚表槽分派（对标 Qt 的 virtual
 *         splitPath，qcompleter.h:108）。
 *  @details 派生补全器覆写 `EXCompleter_SplitPath` 槽后，本入口转发到
 *           派生实现；未覆写（或槽未挂表）时走基类缺省
 *           `VXCompleter_splitPath`（与提槽前逐条等价）。
 *  @note    NULL 自对象沿用提槽前的**静默**语义（缺省实现不依赖 self，
 *           仍照常给出拆分结果，不改既有语义）。 */
void XCompleter_splitPath(const XCompleter* self, const XString* path,
                          XString** dirOut, XString** fileOut)
{
    if (!self || !XClassGetVtable((XClass*)self))
        return VXCompleter_splitPath(self, path, dirOut, fileOut);
    if (!XClassGetVirtualFunc(self, EXCompleter_SplitPath, void*))
        return VXCompleter_splitPath(self, path, dirOut, fileOut);
    XClassGetVirtualFunc(self, EXCompleter_SplitPath,
                         void (*)(const XCompleter*, const XString*,
                                  XString**, XString**))(self, path, dirOut,
                                                        fileOut);
}

void XCompleter_splitPath_2(const XCompleter* self, const char* path,
                            XString** dirOut, XString** fileOut)
{
    XString* tmp;
    if (!path) {
        XCompleter_splitPath(self, NULL, dirOut, fileOut);
        return;
    }
    tmp = XString_create_utf8(path);
    XCompleter_splitPath(self, tmp, dirOut, fileOut);
    if (tmp) XClassDelete((XClass*)tmp);
}

XWidget* XCompleter_popup(const XCompleter* self)
{
    XCompleter* mutableSelf = (XCompleter*)self;
    XWidget* top = NULL;
    if (!self) return NULL;
    if (self->m_popup) return self->m_popup;
    /* 对标 QCompleter::popup 的懒建（qcompleter.cpp:1264-1279：
       `if (!d->popup && completionMode() != InlineCompletion) { new
       QListView; setPopup(listView); }`）——首次查询即得到非空弹层，
       且它归补全器所有（析构释放）。 */
    if (self->m_completionMode == XCompleterCompletionMode_InlineCompletion)
        return NULL;
    if (self->m_widget) top = XWidget_topLevelWidget(self->m_widget);
    return (XWidget*)xc_defaultPopupEnsure(mutableSelf, top);
}

/* ==================== 信号 ==================== */

void* XCompleter_activated_signal(XCompleter* self, const XString* text)
{
    (void)self;
    (void)text;
    return (void*)(size_t)XCompleter_activated_signal;
}

/* 【P2-31 删除 2026-11-13】原 XCompleter_textActivated_signal 已删：它是
 * activated_signal 的旧命名重复别名（同一发射点、同一载荷），全仓改用
 * activated_signal。 */

void* XCompleter_highlighted_signal(XCompleter* self, const XString* text)
{
    (void)self;
    (void)text;
    return (void*)(size_t)XCompleter_highlighted_signal;
}

/* 【P2-06 删除 2026-11-13】原 XCompleter_textHighlighted_signal 已删：它是
 * highlighted_signal 的旧命名重复别名，全仓 0 调用。 */

void* XCompleter_highlightedRow_signal(XCompleter* self, int row)
{
    (void)self;
    (void)row;
    return (void*)(size_t)XCompleter_highlightedRow_signal;
}

void* XCompleter_activatedIndex_signal(XCompleter* self, int row, int col)
{
    (void)self;
    (void)row;
    (void)col;
    return (void*)(size_t)XCompleter_activatedIndex_signal;
}

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#endif /* XGUI_ON */
