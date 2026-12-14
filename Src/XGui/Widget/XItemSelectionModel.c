/**
 * @file       XItemSelectionModel.c
 * @brief      XItemSelectionModel 选择模型实现。
 * @author     XinYueC 团队
 ******************************************************************************/
#if XGUI_ON

#include "XItemSelectionModel.h"

#include "XAlgorithm.h"
#include "XMemory.h"
#include "XVarList.h"
#include "XEventType.h"
#include "XModelIndex.h"      /* §selrange 构造范围表的合成角标。 */
#include <stdlib.h>           /* qsort（rebuildSelection 坐标排序）。 */

#if XWIDGET_ON && XTABLEWIDGET_ON

/* [2026-11-25 H3] 平铺镜像键：**每轴 32 位**（int64 键）。
 * 旧实现 `(row<<16)|col` 在行号 ≥32768 时有符号溢出、≥65536 时解码回绕
 * （实测 70000 行选 69999 ⇒ selectedRows 返回 4463、selectedItems 空）；
 * 本批把表格容量抬到 int 后成为真缺陷。范围表（XItemSelectionRange）本来
 * 就是 int，只有这层镜像编码窄化，故只改编码位宽。 */
#define XISM_ENC(row, col) \
    ((((int64_t)(row)) << 32) | (int64_t)((uint32_t)(col)))
#define XISM_ROW(v)        ((int)(int32_t)(((int64_t)(v)) >> 32))
#define XISM_COL(v)        ((int)(int32_t)(((int64_t)(v)) & 0xFFFFFFFF))

/* ==================== [§4515 欠账②] 模型 move 族选区跟随 ====================
 * 对标 Qt 6.8.3：initModel 把 rows/columnsAboutToBeMoved → triggerLayoutTo
 * BeChanged、rows/columnsMoved → triggerLayoutChanged（qitemselectionmodel.
 * cpp:578-585，转 layout 族私有槽）；选区范围与 currentIndex（p.h:82，持久
 * 索引）随模型持久索引机制自动改指新位，重建段只排序+合并且**不发**
 * selectionChanged（:1003-1050）。X 无 QPersistentModelIndex 子系统 ⇒
 * 以 aboutTo/moved 信号载荷 (first,last,dest) 驱动**块映射平移**（源块内
 * 格随块搬移、夹段整体平移，公式与单次 moveRows 的行号映射一致），再经
 * rebuildSelection（内部即 Qt mergeIndexes 口径）重建范围表；迁移全程
 * quiet 静默、当前索引直写字段不发信号——通道差异（信号载荷 vs 持久
 * 索引）已登记矩阵，等效性由 selectionFollowsRowMove/ColumnMove 锁定。 */

static void xism_modelRowsAboutToBeMovedSlot(XObject* receiver,
                                             XVarList* args);
static void xism_modelRowsMovedSlot(XObject* receiver, XVarList* args);
/* 〔2026-12-09 B8③ 返修〕行删除前置槽（Qt initModel 首条连接，
 * qitemselectionmodel.cpp:578-580）。 */
static void xism_modelRowsAboutToBeRemovedSlot(XObject* receiver,
                                               XVarList* args);
static void xism_modelColsAboutToBeMovedSlot(XObject* receiver,
                                             XVarList* args);
static void xism_modelColsMovedSlot(XObject* receiver, XVarList* args);
/* [§sort 置换迁移 2026-12-10] layoutChanged(VerticalSortHint) 的选区/当前
 * 项迁移槽（声明与接线见下方同注节）。 */
static void xism_modelLayoutChangedSlot(XObject* receiver, XVarList* args);
/* 〔2026-12-11 VIEW modelReset〕Qt QItemSelectionModel::initModel 把模型
 * modelReset 直连 QItemSelectionModel::reset（qitemselectionmodel.cpp:590-591），
 * reset = 信号阻塞下 clear() + clearCurrentIndex()（:1359-1363）。 */
static void xism_modelResetSlot(XObject* receiver, XVarList* args);
static void xism_connectModelMoves(XItemSelectionModel* self);
static void xism_disconnectModelMoves(XItemSelectionModel* self);

/* ---- [§sort 置换迁移 2026-12-10] 标准模型 sort 置换发布点的消费声明 ----
 * 实现唯一落点在 XStandardItemModel.c（发布点私有，不进公共头）：
 *   bool XStandardItemModel_lastSortPermutation(
 *       const XAbstractItemModel* self, const int** outInv, int* outRows);
 * 取「本模型最近一次 sort」的置换 inv[原行号]=重排后行号；非本模型的
 * 最新发布 / 无置换返回 false。对齐依据见下方同注节。 */
extern bool XStandardItemModel_lastSortPermutation(
    const XAbstractItemModel* self, const int** outInv, int* outRows);

/** @brief 单轴块映射：v∈源块随块搬移、夹段整体平移、块外不动。
 *  @details 与单次 moveRows/moveColumns 的行/列号映射一致（Qt destination
 *           Child 按移动前下标解释，qabstractitemmodel.cpp:3120-3155）：
 *           dest>first 时源块落 [dest-count, dest-1]、夹段 (last, dest)
 *           左移 count；dest<first 时源块落 [dest, dest+count-1]、夹段
 *           [dest, first) 右移 count。 */
static int xism_mapAxis(int v, int first, int last, int dest)
{
    int count = last - first + 1;
    if (v >= first && v <= last)
        return dest > first ? dest - count + (v - first)
                            : dest + (v - first);
    if (dest > last && v > last && v < dest) return v - count;
    if (dest < first && v >= dest && v < first) return v + count;
    return v;
}

/** @brief 按 (first,last,dest) 对选区全集与当前索引做单轴块映射迁移。
 *  @details 前置条件：调用方已置 quiet（迁移静默）。选区侧把平铺镜像
 *           全集逐格映射后经 rebuildSelection 重建（内部即 Qt mergeIndexes
 *           的「排序→合并同行列段→合并同跨度行」，qitemselectionmodel.
 *           cpp:920-979 ⇒ 对应 Qt 恢复段「排序+几何重建」）；当前索引
 *           **直写字段**不发信号（Qt currentIndex 为持久索引 p.h:82，
 *           自动跟随无信号）。分配失败 fail-closed：选区与当前索引都
 *           保持旧坐标（宁可停在旧行号，不按半份映射错位）。 */
static void xism_followMoveAxis(XItemSelectionModel* self, int first, int last,
                                int dest, int isRow)
{
    int n;
    int* rows = NULL;
    int* cols = NULL;
    int i;
    if (!self) return;
    n = XItemSelectionModel_selectedCount(self);
    if (n > 0 && self->m_selected) {
        rows = (int*)XMalloc_System(sizeof(int) * (size_t)n);
        cols = (int*)XMalloc_System(sizeof(int) * (size_t)n);
        if (rows && cols) {
            n = XItemSelectionModel_selectedIndexes(self, rows, cols, n);
            for (i = 0; i < n; ++i) {
                if (isRow)
                    rows[i] = xism_mapAxis(rows[i], first, last, dest);
                else
                    cols[i] = xism_mapAxis(cols[i], first, last, dest);
            }
            (void)XItemSelectionModel_rebuildSelection(self, rows, cols, n);
        }
        if (rows) XFree_System(rows);
        if (cols) XFree_System(cols);
    }
    if (self->m_currentRow >= 0 && self->m_currentCol >= 0) {
        if (isRow)
            self->m_currentRow =
                xism_mapAxis(self->m_currentRow, first, last, dest);
        else
            self->m_currentCol =
                xism_mapAxis(self->m_currentCol, first, last, dest);
    }
}

static void xism_emitChanged(XItemSelectionModel* self)
{
    if (self && self->m_quiet) return;   /* 静默窗口（批量迁移） */
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
                           (size_t)XItemSelectionModel_selectionChanged_signal,
                           NULL, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    }
}

static void xism_emitVoid(XItemSelectionModel* self, size_t signal)
{
    if (self && self->m_quiet) return;   /* 静默窗口（批量迁移） */
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, NULL, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    }
}

static void xism_emitInt2(XItemSelectionModel* self, size_t signal, int a,
                          int b)
{
    XVarList* args;
    if (self && self->m_quiet) return;   /* 静默窗口（批量迁移） */
    args = XVarList_Create(XVar(int, a), XVar(int, b));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

static void xism_emitCurrentChanged(XItemSelectionModel* self, int row,
                                    int col, int prevRow, int prevCol)
{
    XVarList* args;
    if (self && self->m_quiet) return;   /* 静默窗口（批量迁移） */
    args = XVarList_Create(XVar(int, row), XVar(int, col),
                                     XVar(int, prevRow),
                                     XVar(int, prevCol));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
                           (size_t)XItemSelectionModel_currentChanged_signal,
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/* ==================== §selrange 范围表辅助（Qt 命令历史模型） ====================
 * 取证：Qt 6.8 qitemselectionmodel.cpp:1284-1330（select）、:1816-1825
 * （selection）、qitemselectionmodel_p.h:66-83（finalize 与三段字段）。
 * 事实源 = m_ranges（已 finalize）+ m_currentSelection/m_currentCommand
 * （最后一条命令）；m_selected 平铺集仅为派生镜像（绘制/读热路径）。
 */

/** @brief 构造绑定模型下的根级合成角标基底（m_model 借用，parent 恒无效——
 *        平铺模型根级；与 §B2 XModelIndex 映射口径一致）。 */
static XModelIndex xism_baseIndex(const XItemSelectionModel* self)
{
    if (!self || !self->m_model) return XModelIndex_invalid();
    return XModelIndex_make(0, 0, 0, self->m_model);
}

/** @brief 把归一化后的矩形构造成单 range 的 XItemSelection（栈值，须 deinit）。
 *         两角经 XItemSelection_select 校验（同模型同父、四边归一）。 */
static void xism_makeRectSelection(const XItemSelectionModel* self, int top,
                                   int left, int bottom, int right,
                                   XItemSelection* out)
{
    XModelIndex base;
    XModelIndex tl;
    XModelIndex br;
    if (!out) return;
    (void)XItemSelection_init(out);
    if (!self || !self->m_model || top < 0 || left < 0) return;
    if (top > bottom || left > right) return;
    base = xism_baseIndex(self);
    tl = XModelIndex_withRowColumn(&base, top, left);
    br = XModelIndex_withRowColumn(&base, bottom, right);
    (void)XItemSelection_select(out, tl, br);
}

/** @brief 计算 selection() 视图 = ranges + merge(currentSelection,
 *         currentCommand)（Qt qitemselectionmodel.cpp:1816-1825 同款）。
 *         out 为已 init 的空集合；调用方用完 deinit。 */
static void xism_selectionView(const XItemSelectionModel* self,
                               XItemSelection* out)
{
    int i;
    int n;
    if (!self || !out) return;
    n = XItemSelection_count(&self->m_ranges);
    for (i = 0; i < n; ++i)
        (void)XItemSelection_append(out, XItemSelection_at(&self->m_ranges, i));
    (void)XItemSelection_merge(out, &self->m_currentSelection,
                               self->m_currentCommand);
}

/** @brief Qt QItemSelectionModelPrivate::finalize（qitemselectionmodel_p.h:
 *         66-71）：把当前命令选区并进固化范围表并清空当前选区。 */
static void xism_finalize(XItemSelectionModel* self)
{
    if (!self) return;
    (void)XItemSelection_merge(&self->m_ranges, &self->m_currentSelection,
                               self->m_currentCommand);
    if (!XItemSelection_isEmpty(&self->m_currentSelection))
        XItemSelection_clear(&self->m_currentSelection);
}

/** @brief 从 selection() 视图重建平铺镜像 m_selected（按 range 顺序、范围内
 *         行主序编码，与 Qt selectedIndexes 的顺序一致）。§selrange：镜像
 *         只作 O(1)/O(N) 快速通道，绝不反向决定范围表。 */
static void xism_rebuildMirror(XItemSelectionModel* self)
{
    XItemSelection view;
    int i;
    int n;
    if (!self || !self->m_selected) return;
    XVector_clear_base((XContainer*)self->m_selected);
    (void)XItemSelection_init(&view);
    xism_selectionView(self, &view);
    n = XItemSelection_count(&view);
    for (i = 0; i < n; ++i) {
        XItemSelectionRange r = XItemSelection_at(&view, i);
        int top = XItemSelectionRange_top(&r);
        int left = XItemSelectionRange_left(&r);
        int bottom = XItemSelectionRange_bottom(&r);
        int right = XItemSelectionRange_right(&r);
        int row;
        int col;
        if (!XItemSelectionRange_isValid(&r)) continue;
        for (row = top; row <= bottom; ++row) {
            for (col = left; col <= right; ++col) {
                int64_t enc = XISM_ENC(row, col);
                (void)XVector_push_back_1_base(self->m_selected, &enc);
            }
        }
    }
    XItemSelection_deinit(&view);
}

/** @brief 清空三段范围表 + 平铺镜像（clear/reset/setModel 共用，静默）。 */
static void xism_clearAll(XItemSelectionModel* self)
{
    if (!self) return;
    XItemSelection_clear(&self->m_ranges);
    XItemSelection_clear(&self->m_currentSelection);
    self->m_currentCommand = XItemSelectionModelSelectionFlag_NoUpdate;
    if (self->m_selected) XVector_clear_base((XContainer*)self->m_selected);
}

/** @brief int64 比较器（供 xism_sameCells 的 qsort；键已按 int64 编码）。 */
static int xism_int64Compare(const void* a, const void* b)
{
    int64_t x = *(const int64_t*)a;
    int64_t y = *(const int64_t*)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

/** @brief 把选择集合展开成**已排序**的 `(row<<32)|col` 编码向量（栈值，
 *         调用方用 XClassDeinit 释放）。用于幂等判定。
 *  @note 元素类型必须与镜像键一致（int64_t）：2026-11-25 H3 把键从
 *        16/16 位窄编码放开为 32/32 位后，本函数一度仍按 `sizeof(int)`
 *        建表并按 int 比较 ⇒ ① 每元素越界写 4 字节；② 只比较到列号低位，
 *        「等量换格」(2,1)→(1,1) 被判成同一集合 ⇒ selectionChanged 不发、
 *        镜像不重建（2026-11-26 apitest views 实锤）。 */
static void xism_expandCells(const XItemSelection* sel, XVector* out)
{
    int i;
    int n = XItemSelection_count(sel);
    XVector_init(out, sizeof(int64_t), false);
    for (i = 0; i < n; ++i) {
        XItemSelectionRange r = XItemSelection_at(sel, i);
        int top;
        int left;
        int bottom;
        int right;
        int row;
        int col;
        if (!XItemSelectionRange_isValid(&r)) continue;
        top = XItemSelectionRange_top(&r);
        left = XItemSelectionRange_left(&r);
        bottom = XItemSelectionRange_bottom(&r);
        right = XItemSelectionRange_right(&r);
        for (row = top; row <= bottom; ++row) {
            for (col = left; col <= right; ++col) {
                int64_t enc = XISM_ENC(row, col);
                (void)XVector_push_back_1_base(out, &enc);
            }
        }
    }
    {
        size_t cnt = XVector_size_base((const XContainer*)out);
        if (cnt > 1)
            qsort(XVector_at_base(out, 0), cnt, sizeof(int64_t), xism_int64Compare);
    }
}

/** @brief 判定两个选择集合是否覆盖**相同的格集合**（无序）。
 *
 *  §selrange：Qt emitSelectionChanged（qitemselectionmodel.cpp:1901-1967）
 *  的判据不是「范围表顺序相等」，而是「对称差为空」——重复 Select 已选中
 *  格时范围表顺序会变（本机 Qt 6.8 探针 idem_probe：(3,3) 从中间挪到
 *  末尾）却**不发信号**。故以格集合等价承载 Qt 的幂等判定，避免顺序敏感
 *  的 XItemSelection_equal 误报变化。 */
static bool xism_sameCells(const XItemSelection* a, const XItemSelection* b)
{
    XVector va;
    XVector vb;
    size_t na;
    size_t nb;
    size_t i;
    bool same;
    xism_expandCells(a, &va);
    xism_expandCells(b, &vb);
    na = XVector_size_base((const XContainer*)&va);
    nb = XVector_size_base((const XContainer*)&vb);
    same = (na == nb);
    if (same) {
        for (i = 0; i < na; ++i) {
            if (XVector_At_Base(&va, (int64_t)i, int64_t) !=
                XVector_At_Base(&vb, (int64_t)i, int64_t)) {
                same = false;
                break;
            }
        }
    }
    XClassDeinit((XClass*)&vb);
    XClassDeinit((XClass*)&va);
    return same;
}

/** @brief 深拷贝选择集合（值对象逐 range append，§selrange copy 用）。 */
static void xism_copySelection(XItemSelection* dst, const XItemSelection* src)
{
    int i;
    int n;
    if (!dst || !src) return;
    XItemSelection_clear(dst);
    n = XItemSelection_count(src);
    for (i = 0; i < n; ++i)
        (void)XItemSelection_append(dst, XItemSelection_at(src, i));
}

/** @brief 在选中集合中定位编码值；未命中返回 -1。 */
/** @brief 对矩形区间施加选择命令（§selrange 命令历史模型，逐条对齐 Qt 6.8
 *         qitemselectionmodel.cpp:1284-1330 + qitemselectionmodel_p.h:66-71）。
 *
 *  流程（与 Qt 原文同序）：
 *   ① old = ranges + merge(currentSelection, currentCommand)  [:1303-1304]
 *   ② sel = 单矩形选区（无效索引构造为空集）                  [:1295]
 *   ③ command & Clear ⇒ 清 ranges 与 currentSelection            [:1311-1314]
 *   ④ !(command & Current) ⇒ finalize()（上一条命令固化进 ranges）[:1317-1318]
 *   ⑤ Toggle/Select/Deselect ⇒ currentCommand=command、
 *      currentSelection=sel                                      [:1321-1324]
 *   ⑥ newSelection = ranges + merge(currentSelection, currentCommand) [:1327-1328]
 *   ⑦ emitSelectionChanged(new, old)：格集合等价则不发，否则发一次
 *      （qitemselectionmodel.cpp:1901-1967；本库以 xism_sameCells 承载
 *      Qt 的「selected/deselected 双空」判定——范围表顺序变化不算变化）。
 *
 *  退役了旧的「逐格 findIndex O(N²)」路径：矩形只走 XItemSelection_merge
 *  （O(R)，R=范围数），8000 格全选由一条矩形命令完成。
 */
static bool xism_selectRect(XItemSelectionModel* self, int topRow,
                            int leftCol, int bottomRow, int rightCol,
                            int command)
{
    XItemSelection old;
    XItemSelection sel;
    XItemSelection newSelection;
    bool changed;
    if (!self) return false;
    if (command == XItemSelectionModelSelectionFlag_NoUpdate) return false;
    /* 区间归一（对标 QItemSelectionRange 的 topLeft/bottomRight 收敛）。 */
    if (topRow > bottomRow) { int t = topRow; topRow = bottomRow; bottomRow = t; }
    if (leftCol > rightCol) { int t = leftCol; leftCol = rightCol; rightCol = t; }

    (void)XItemSelection_init(&old);
    (void)XItemSelection_init(&sel);
    (void)XItemSelection_init(&newSelection);

    /* ① old：固化范围表 + 上一条命令的合并结果。 */
    xism_selectionView(self, &old);
    /* ② sel：无效索引（负坐标）构造为空 QItemSelection（Qt :1295 + 无效
     *   索引不进 QItemSelection::select）。Clear 分支仍照常生效。 */
    if (topRow >= 0 && leftCol >= 0 && self->m_model)
        xism_makeRectSelection(self, topRow, leftCol, bottomRow, rightCol, &sel);
    /* ③ Clear：清 ranges 与 currentSelection。 */
    if (command & XItemSelectionModelSelectionFlag_Clear) {
        XItemSelection_clear(&self->m_ranges);
        XItemSelection_clear(&self->m_currentSelection);
    }
    /* ④ 非 Current ⇒ finalize 上一条命令（把 currentSelection 并进 ranges）。 */
    if (!(command & XItemSelectionModelSelectionFlag_Current))
        xism_finalize(self);
    /* ⑤ 更新当前命令选区。 */
    if (command & (XItemSelectionModelSelectionFlag_Toggle |
                   XItemSelectionModelSelectionFlag_Select |
                   XItemSelectionModelSelectionFlag_Deselect)) {
        self->m_currentCommand = command;
        xism_copySelection(&self->m_currentSelection, &sel);
    }
    /* ⑥ newSelection：固化范围表 + 当前命令的合并结果。 */
    xism_selectionView(self, &newSelection);
    /* ⑦ 格集合等价（含双空）⇒ 幂等不发；否则单次发射。
     * 对齐 Qt emitSelectionChanged:1901-1967：判据是对称差为空，而非范围表
     * 顺序相等（重复 Select 同格会改变 range 顺序但不发信号，本机 Qt 6.8
     * 探针 idem_probe 实测 hits 不变）。 */
    changed = !xism_sameCells(&old, &newSelection);

    /* 同步派生镜像（平铺集）：范围表为事实源，镜像只作 O(1)/O(N) 热路径。 */
    if (changed) xism_rebuildMirror(self);
    if (changed) xism_emitChanged(self);

    XItemSelection_deinit(&newSelection);
    XItemSelection_deinit(&sel);
    XItemSelection_deinit(&old);
    return changed;
}

static void VXItemSelectionModel_deinit(XItemSelectionModel* self)
{
    if (!self) return;
    /* 先断开绑定模型的 move 四信号（模型为借用指针、不归本对象所有；
     * Qt modelDestroyed 同款——不防悬挂回调则析构后模型 move 即段错误）。 */
    if (self->m_model) xism_disconnectModelMoves(self);
    if (self->m_selected) {
        XClassDelete(self->m_selected);
        self->m_selected = NULL;
    }
    /* §selrange：三段范围表值对象显式 deinit（内嵌 XVector 拥有存储）。 */
    XItemSelection_deinit(&self->m_ranges);
    XItemSelection_deinit(&self->m_currentSelection);
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

static void VXItemSelectionModel_copy(XItemSelectionModel* self,
                                      const XItemSelectionModel* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XItemSelectionModel_init(self);
    XClass_Parent(XObject, EXClass_Copy,
                  void(*)(XObject*, const XObject*))((XObject*)self,
                                                     (const XObject*)other);
    /* §selrange：范围表为事实源，逐 range 深拷贝三段（值对象语义）。 */
    xism_copySelection(&self->m_ranges, &other->m_ranges);
    xism_copySelection(&self->m_currentSelection, &other->m_currentSelection);
    self->m_currentCommand = other->m_currentCommand;
    /* 平铺镜像从拷贝后的范围表重建（不从 other 平铺集直拷，保证同源）。 */
    xism_rebuildMirror(self);
    /* 绑定模型为借用指针，浅拷贝即可（同 XHeaderView m_model 范式）。 */
    if (self->m_model && self->m_model != other->m_model)
        xism_disconnectModelMoves(self); /* 复用对象换绑：先断旧连接。 */
    self->m_model = other->m_model;
    self->m_currentRow = other->m_currentRow;
    self->m_currentCol = other->m_currentCol;
    /* move 在途标记不拷贝（半途状态属源对象；结构体铁律显式清零）。 */
    self->m_moveFirst = 0;
    self->m_moveLast = 0;
    self->m_moveDest = 0;
    self->m_movePending = 0;
    /* copy 件同样接线 move 四信号 ⇒ 后续模型 move 与原件同跟随
     * （Qt 无对应物：QObject 不可拷贝；本框架值拷贝语义两件各自跟随）。 */
    if (self->m_model) xism_connectModelMoves(self);
}

static void VXItemSelectionModel_move(XItemSelectionModel* self,
                                      XItemSelectionModel* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XItemSelectionModel_init(self);
    /* 源对象先断开其 move 四信号（连接不随所有权转移——防源壳析构后
     * 模型上残留悬挂槽；Qt 无对应物，QObject 本不可移动）。 */
    if (other->m_model) xism_disconnectModelMoves(other);
    XClass_Parent(XObject, EXClass_Move,
                  void(*)(XObject*, XObject*))((XObject*)self,
                                               (XObject*)other);
    if (self->m_selected) XClassDelete(self->m_selected);
    self->m_selected = other->m_selected;
    /* §selrange：三段范围表逐 range 转移（append 到 self 后清空 other 的
     * 值对象存储，other 保留已 init 的空壳，符合 _move「转移留壳」契约）。 */
    xism_copySelection(&self->m_ranges, &other->m_ranges);
    xism_copySelection(&self->m_currentSelection, &other->m_currentSelection);
    self->m_currentCommand = other->m_currentCommand;
    XItemSelection_clear(&other->m_ranges);
    XItemSelection_clear(&other->m_currentSelection);
    other->m_currentCommand = XItemSelectionModelSelectionFlag_NoUpdate;
    xism_rebuildMirror(self);
    self->m_model = other->m_model;
    self->m_currentRow = other->m_currentRow;
    self->m_currentCol = other->m_currentCol;
    /* 接线随模型转移到 self（Qt 无对应物：QObject 不可移动）。 */
    if (self->m_model) xism_connectModelMoves(self);
    /* 在途标记不转移（结构体铁律显式清零）。 */
    self->m_moveFirst = 0;
    self->m_moveLast = 0;
    self->m_moveDest = 0;
    self->m_movePending = 0;
    other->m_selected = XVector_Create(int64_t);
    other->m_model = NULL;
    other->m_currentRow = -1;
    other->m_currentCol = -1;
    other->m_movePending = 0;
}

/* 〔2026-11-21 开放〕select / setCurrentIndex 虚槽的基类缺省实现
 * （定义在文件后段；Qt 对应物：qitemselectionmodel.h:153 / :152）。 */
static bool VXItemSelectionModel_select(XItemSelectionModel* self, int row,
                                         int col, int command);
static void VXItemSelectionModel_setCurrentIndex(XItemSelectionModel* self,
                                                 int row, int col, int command);
static bool VXItemSelectionModel_selectSelection(XItemSelectionModel* self,
                                                 int topRow, int leftCol,
                                                 int bottomRow, int rightCol,
                                                 int command);

XVtable* XItemSelectionModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XItemSelectionModel)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXItemSelectionModel_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXItemSelectionModel_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXItemSelectionModel_move);
    /* 〔2026-11-21 开放〕select / setCurrentIndex 虚槽（对标 Qt 6.8 的两个
       virtual public slot：qitemselectionmodel.h:153 / :152）。此前两者
       是普通函数、不在虚表 ⇒ 派生选择模型无法覆写（矩阵 §2 的能力面
       缺口）。缺省业务挂表、分派入口走查槽；基类缺省行为与提槽前逐条
       等价。槽位号追加在枚举末尾，既有槽位序不变。 */
    XVTABLE_OVERLOAD_DEFAULT(EXItemSelectionModel_Select,
                             VXItemSelectionModel_select);
    XVTABLE_OVERLOAD_DEFAULT(EXItemSelectionModel_SetCurrentIndex,
                             VXItemSelectionModel_setCurrentIndex);
    /* 〔2026-11-21 开放〕区间版 select 虚槽（对标 Qt 6.8 的
       `virtual void select(const QItemSelection&, SelectionFlags)`，
       qitemselectionmodel.h:154）——矩阵里 `select` 条目合了两个重载，
       只提第一重载时该行只闭合一半 ⇒ 本槽补齐第二重载。 */
    XVTABLE_OVERLOAD_DEFAULT(EXItemSelectionModel_SelectSelection,
                             VXItemSelectionModel_selectSelection);
    return XVTABLE_DEFAULT;
}

void XItemSelectionModel_init(XItemSelectionModel* self)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XObject_init((XObject*)self);
    XClassSetVtable(self, XItemSelectionModel);
    self->m_selected = XVector_Create(int64_t);
    /* §selrange：三段范围表值对象显式 init（XMemset 只清字节，XVector
     * 的 typeSize/内存标记须由 XItemSelection_init 设置）；尾部追加字段
     * 的显式清零同时满足 MSVC /RTC1。 */
    (void)XItemSelection_init(&self->m_ranges);
    (void)XItemSelection_init(&self->m_currentSelection);
    self->m_currentCommand = XItemSelectionModelSelectionFlag_NoUpdate;
    self->m_currentRow = -1;
    self->m_currentCol = -1;
    /* move 跟随在途标记（2026-11-30 尾部追加字段；XMemset 已清零，此处
     * 按结构体铁律显式逐字段赋缺省）。 */
    self->m_moveFirst = 0;
    self->m_moveLast = 0;
    self->m_moveDest = 0;
    self->m_movePending = 0;
}

XItemSelectionModel* XItemSelectionModel_create_ex(XMemoryType memory)
{
    XItemSelectionModel* self =
        (XItemSelectionModel*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XItemSelectionModel_init(self);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/** @brief select 虚槽的基类缺省实现（对标 Qt 6.8
 *         QItemSelectionModel::select(const QModelIndex&, SelectionFlags)，
 *         qitemselectionmodel.h:153；实现 qitemselectionmodel.cpp:
 *         1284-1330）。
 *  @details 语义与提槽前的公开实现**逐条等价**（本批只开「可覆写」
 *           能力，不改任何既有语义）：无模型空操作、NoUpdate 空操作、
 *           Rows/Columns 展开、无效索引走空选区命令、逐格并入/移出/
 *           翻转、仅集合实际变化时发射一次 selectionChanged。 */
static bool VXItemSelectionModel_select(XItemSelectionModel* self, int row,
                                         int col, int command)
{
    int topRow;
    int leftCol;
    int bottomRow;
    int rightCol;
    if (!self || !self->m_selected) return false;
    /* 未绑定模型 ⇒ 空操作（对齐 Qt 6.8 QItemSelectionModel::select，
     * qitemselectionmodel.cpp:1284-1290：无模型时告警并 return；本机
     * Qt 6.8.0 实测选区不变）。旧实现允许无模型维护选区，gap 164。 */
    if (!self->m_model) return false;
    if (command == XItemSelectionModelSelectionFlag_NoUpdate) return false;
    /* 无效索引：Qt 的 select(QModelIndex(), command) 以空 QItemSelection
     * 施加命令（仅 Clear 分支生效，qitemselectionmodel.cpp:1300-1327）。 */
    if (row < 0 || col < 0)
        return xism_selectRect(self, -1, -1, -1, -1, command);
    topRow = row;
    bottomRow = row;
    leftCol = col;
    rightCol = col;
    /* Rows/Columns 展开（对标 Qt expandSelection，
     * qitemselectionmodel.cpp:1309-1311）。 */
    if (command & XItemSelectionModelSelectionFlag_Rows) {
        int cols = self->m_model
                       ? XAbstractItemModel_columnCount(self->m_model)
                       : 0;
        if (cols > 0) { leftCol = 0; rightCol = cols - 1; }
    }
    if (command & XItemSelectionModelSelectionFlag_Columns) {
        int rows = self->m_model ? XAbstractItemModel_rowCount(self->m_model)
                                 : 0;
        if (rows > 0) { topRow = 0; bottomRow = rows - 1; }
    }
    return xism_selectRect(self, topRow, leftCol, bottomRow, rightCol,
                           command);
}

/** @brief select 对外入口：按虚表槽分派（对标 Qt 的 virtual select，
 *         qitemselectionmodel.h:153）。
 *  @details 派生选择模型覆写 `EXItemSelectionModel_Select` 槽后，本入口
 *           转发到派生实现；未覆写（或槽未挂表）时走基类缺省
 *           `VXItemSelectionModel_select`（与提槽前逐条等价）。
 *  @note    NULL 自对象沿用提槽前的**静默**返回（不改既有语义）；不
 *           使用 ISNULL（那会额外打印错误行，改变可观察行为）。 */
bool XItemSelectionModel_select(XItemSelectionModel* self, int row, int col,
                                int command)
{
    if (!self || !XClassGetVtable((XClass*)self)) return false;
    if (!XClassGetVirtualFunc(self, EXItemSelectionModel_Select, void*))
        return VXItemSelectionModel_select(self, row, col, command);
    return XClassGetVirtualFunc(self, EXItemSelectionModel_Select,
                                bool (*)(XItemSelectionModel*, int, int,
                                         int))(self, row, col, command);
}

/** @brief 区间选择虚槽的基类缺省（Qt 6.8 区间版 select 的缺省语义：
 *         未绑定模型 / NoUpdate ⇒ 空操作；否则按命令施加矩形区间）。
 *  @details Rows/Columns 在施加前先展开（对标
 *           `QItemSelectionModel::select(const QItemSelection&, command)` 的
 *           `d->expandSelection(sel, command)`，qitemselectionmodel.cpp:
 *           1308-1310 与 :613-643）：Rows ⇒ 每段扩到模型整行（列 0..N-1），
 *           Columns ⇒ 每段扩到整列（行 0..M-1）。视图层的段移动分支
 *           （QTableView::setSelection，qtableview.cpp:2119-2135）只给
 *           visualRect 角点的单元格/短区间，靠本展开还原成整行/整列；
 *           此前漏这一步 ⇒ 每行只选中首格、每列只选中首行
 *           （XTableViewSelectionCommand.sectionsMovedUsesVisualSpan 的
 *           577-579/594-596 断言即此）。selectionBehavior 只会给出
 *           Rows/Columns 其一（xaiv_behaviorFlags），不存在同时置位。 */
static bool VXItemSelectionModel_selectSelection(XItemSelectionModel* self,
                                                 int topRow, int leftCol,
                                                 int bottomRow, int rightCol,
                                                 int command)
{
    if (!self || !self->m_selected) return false;
    /* 同 select：未绑定模型 ⇒ 空操作（Qt 只在新 select(selection,command)
     * 里统一告警 return，selectSelection 是同一入口的 C 形态）。 */
    if (!self->m_model) return false;
    if (command == XItemSelectionModelSelectionFlag_NoUpdate) return false;
    if (command & XItemSelectionModelSelectionFlag_Rows) {
        leftCol = 0;
        rightCol = XAbstractItemModel_columnCount(self->m_model) - 1;
    }
    if (command & XItemSelectionModelSelectionFlag_Columns) {
        topRow = 0;
        bottomRow = XAbstractItemModel_rowCount(self->m_model) - 1;
    }
    return xism_selectRect(self, topRow, leftCol, bottomRow, rightCol,
                           command);
}

/** @brief 区间选择对外入口：按虚表槽分派（对标 virtual
 *         select(const QItemSelection&, SelectionFlags)，
 *         qitemselectionmodel.h:154）。 */
bool XItemSelectionModel_selectSelection(XItemSelectionModel* self, int topRow,
                                         int leftCol, int bottomRow,
                                         int rightCol, int command)
{
    if (!self || !XClassGetVtable(self)) return false;
    if (!XClassGetVirtualFunc(self, EXItemSelectionModel_SelectSelection, bool))
        return VXItemSelectionModel_selectSelection(self, topRow, leftCol,
                                                    bottomRow, rightCol,
                                                    command);
    return XClassGetVirtualFunc(self, EXItemSelectionModel_SelectSelection,
                                bool (*)(XItemSelectionModel*, int, int, int,
                                         int, int))(self, topRow, leftCol,
                                                    bottomRow, rightCol,
                                                    command);
}

/** @brief 判断某格是否在某 range 集合内（无效父级，平铺模型根级）。 */
static bool xism_rangeSetContains(const XItemSelection* sel, int row, int col)
{
    int i;
    int n = XItemSelection_count(sel);
    for (i = 0; i < n; ++i) {
        XItemSelectionRange r = XItemSelection_at(sel, i);
        if (XItemSelectionRange_isValid(&r) &&
            XItemSelectionRange_containsCell(&r, row, col, NULL))
            return true;
    }
    return false;
}

bool XItemSelectionModel_isSelected(const XItemSelectionModel* self,
                                    int row, int col)
{
    bool selected;
    int curIn;
    /* §selrange：走范围表事实源（Qt isSelected 同款算法，
     * qitemselectionmodel.cpp:1426-1456）：先看固化 ranges，再按
     * currentCommand 叠加 currentSelection 的 Deselect/Toggle/Select 语义。
     * 无分配、O(R)；平铺镜像 m_selected 与 §B4 的 R×C 位图快照仍是
     * 绘制快速通道，二者由 xism_rebuildMirror 保证与范围表同源，
     * 不互相顶掉。 */
    if (!self || !self->m_model || row < 0 || col < 0) return false;
    selected = xism_rangeSetContains(&self->m_ranges, row, col);
    curIn = xism_rangeSetContains(&self->m_currentSelection, row, col);
    if (XItemSelection_count(&self->m_currentSelection) > 0) {
        if ((self->m_currentCommand & XItemSelectionModelSelectionFlag_Deselect)
            && selected)
            selected = !curIn;
        else if (self->m_currentCommand & XItemSelectionModelSelectionFlag_Toggle)
            selected = selected != curIn; /* 异或翻转（Qt :1446-1447）。 */
        else if ((self->m_currentCommand & XItemSelectionModelSelectionFlag_Select)
                 && !selected)
            selected = curIn;
    }
    if (!selected) return false;
    /* Qt 末道门禁 isSelectableAndEnabled(model->flags(index))（:1452-1453）。 */
    {
        XModelIndex base = xism_baseIndex(self);
        XModelIndex idx = XModelIndex_withRowColumn(&base, row, col);
        int flags = XModelIndex_flags(&idx);
        int need = XItemFlag_ItemIsSelectable | XItemFlag_ItemIsEnabled;
        return (flags & need) == need;
    }
}

/* 注：整行/整列选择在 Qt 属 QTableView（qtableview.h:87-88），
 * QItemSelectionModel 无 selectRow/selectColumn；2026-11-13 P2-41/42
 * 已删本类同名包装。等价写法见 XItemSelectionModel.h 的迁移注
 * （selectSelection + 模型维度取界）。 */

bool XItemSelectionModel_clearSelection(XItemSelectionModel* self)
{
    if (!self || !self->m_selected) return false;
    /* §selrange：clearSelection 对齐 Qt `select(QItemSelection(), Clear)`
     * （qitemselectionmodel.cpp:1369-1376）：走命令历史模型的空选区 Clear
     * 路径，而不是直接清平铺集——保证 ranges/currentSelection/镜像一并
     * 收口、且 old/new 相等时不发信号。 */
    return XItemSelectionModel_selectSelection(
        self, -1, -1, -1, -1, XItemSelectionModelSelectionFlag_Clear);
}

bool XItemSelectionModel_clear(XItemSelectionModel* self)
{
    bool selectionChanged = XItemSelectionModel_clearSelection(self);
    /* 对标 Qt QItemSelectionModel::clear（qitemselectionmodel.cpp:1335-1339）：
     * clear = clearSelection() + clearCurrentIndex()。 */
    XItemSelectionModel_clearCurrentIndex(self);
    return selectionChanged;
}

/** @brief qsort 比较器：坐标按 (row,col) 升序（Qt mergeIndexes 假定已排序，
 *         qitemselectionmodel.cpp:918-919）。 */
typedef struct XismCoord { int row; int col; } XismCoord;

static int xism_coordCompare(const void* a, const void* b)
{
    const XismCoord* x = (const XismCoord*)a;
    const XismCoord* y = (const XismCoord*)b;
    if (x->row != y->row) return x->row < y->row ? -1 : 1;
    if (x->col != y->col) return x->col < y->col ? -1 : 1;
    return 0;
}

bool XItemSelectionModel_rebuildSelection(XItemSelectionModel* self,
                                          const int* rows, const int* cols,
                                          int n)
{
    XismCoord* coords = NULL;
    XItemSelection old;
    XItemSelection colSpans;
    int i;
    int m = 0;
    bool changed;
    if (!self || !self->m_selected) return false;
    /* §selrange：rebuildSelection 从零重建范围表（对齐 Qt 持久索引迁移后
     * layoutChanged 的 mergeIndexes，qitemselectionmodel.cpp:920-979）：
     * 排序 → 合并同行连续列段 → 合并同跨度连续行 → 无重叠矩形装入 m_ranges；
     * currentSelection/currentCommand 清空；平铺镜像同步重建。 */
    (void)XItemSelection_init(&old);
    xism_selectionView(self, &old);

    xism_clearAll(self);
    if (rows && cols && n > 0) {
        coords = (XismCoord*)XMalloc_System(sizeof(XismCoord) * (size_t)n);
        if (coords) {
            for (i = 0; i < n; ++i) {
                if (rows[i] < 0 || cols[i] < 0) continue;
                coords[m].row = rows[i];
                coords[m].col = cols[i];
                ++m;
            }
            if (m > 1) qsort(coords, (size_t)m, sizeof(XismCoord),
                             xism_coordCompare);
            (void)XItemSelection_init(&colSpans);
            /* ① 合并同行连续列段（先去重，避免 0 宽段）。 */
            i = 0;
            while (i < m) {
                int segLeft = coords[i].col;
                int segRight = segLeft;
                int r = coords[i].row;
                ++i;
                while (i < m && coords[i].row == r &&
                       (coords[i].col == segRight + 1 ||
                        coords[i].col == segRight)) {
                    if (coords[i].col > segRight) segRight = coords[i].col;
                    ++i;
                }
                {
                    XModelIndex base = xism_baseIndex(self);
                    XModelIndex tl = XModelIndex_withRowColumn(&base, r, segLeft);
                    XModelIndex br = XModelIndex_withRowColumn(&base, r, segRight);
                    (void)XItemSelection_append(
                        &colSpans, XItemSelectionRange_make(tl, br));
                }
            }
            /* ② 合并同 left/right 且行连续的列段为矩形（Qt :955-978）。 */
            i = 0;
            while (i < XItemSelection_count(&colSpans)) {
                XItemSelectionRange r0 = XItemSelection_at(&colSpans, i);
                int top = XItemSelectionRange_top(&r0);
                int left = XItemSelectionRange_left(&r0);
                int right = XItemSelectionRange_right(&r0);
                int bottom = top;
                int j = i + 1;
                while (j < XItemSelection_count(&colSpans)) {
                    XItemSelectionRange rj = XItemSelection_at(&colSpans, j);
                    if (XItemSelectionRange_top(&rj) == bottom + 1 &&
                        XItemSelectionRange_left(&rj) == left &&
                        XItemSelectionRange_right(&rj) == right) {
                        bottom = XItemSelectionRange_top(&rj);
                        ++j;
                    } else break;
                }
                {
                    XModelIndex base = xism_baseIndex(self);
                    XModelIndex tl = XModelIndex_withRowColumn(&base, top, left);
                    XModelIndex br = XModelIndex_withRowColumn(&base, bottom,
                                                               right);
                    (void)XItemSelection_append(&self->m_ranges,
                        XItemSelectionRange_make(tl, br));
                }
                i = j;
            }
            XItemSelection_deinit(&colSpans);
            XFree_System(coords);
        }
    }
    /* 镜像按新范围表重建（selectionView 此时 = m_ranges，命令段已清）。 */
    xism_rebuildMirror(self);
    {
        XItemSelection now;
        (void)XItemSelection_init(&now);
        xism_selectionView(self, &now);
        /* 格集合等价即无变化（rebuild 会把命令历史切分压成几何合并，
         * 范围表顺序可能变但选中格不变 ⇒ 不误报，§B4 remap/trim 单次发射）。 */
        changed = !xism_sameCells(&old, &now);
        XItemSelection_deinit(&now);
    }
    XItemSelection_deinit(&old);
    /* 单次发射（调用方多在桥事务闸内：信号照发、桥槽静默登记，尾部收口）。 */
    if (changed) xism_emitChanged(self);
    return changed;
}

bool XItemSelectionModel_hasSelection(const XItemSelectionModel* self)
{
    return XItemSelectionModel_selectedCount(self) > 0;
}

int XItemSelectionModel_selectedCount(const XItemSelectionModel* self)
{
    return (self && self->m_selected)
               ? (int)XVector_size_base((const XContainer*)self->m_selected)
               : 0;
}

void XItemSelectionModel_setQuiet(XItemSelectionModel* self, bool quiet)
{
    if (!self) return;
    self->m_quiet = quiet ? 1 : 0;
}

/* ==================== 选区查询族（对标 Qt selectedIndexes/selectedRows/
 * isRowSelected 等；语义见各头注释） ==================== */

/** @brief 行内选中格数（供整行/相交判定）。
 * @param colLimit >0 时只统计列号 < colLimit 的格（模型列上界校验，
 *        避免模型外的历史选中格把行误判为"整行"）；<=0 不限。 */
static int xism_rowSelectedCells(const XItemSelectionModel* self, int row,
                                 int colLimit)
{
    int i;
    int n;
    int hits = 0;
    if (!self || !self->m_selected) return 0;
    n = (int)XVector_size_base((const XContainer*)self->m_selected);
    for (i = 0; i < n; ++i) {
        int64_t v = XVector_At_Base(self->m_selected, (int64_t)i, int64_t);
        if (XISM_ROW(v) != row) continue;
        if (colLimit > 0 && XISM_COL(v) >= colLimit) continue;
        ++hits;
    }
    return hits;
}

/** @brief 列内选中格数（供整列/相交判定）。
 * @param rowLimit >0 时只统计行号 < rowLimit 的格；<=0 不限。 */
static int xism_colSelectedCells(const XItemSelectionModel* self, int col,
                                 int rowLimit)
{
    int i;
    int n;
    int hits = 0;
    if (!self || !self->m_selected) return 0;
    n = (int)XVector_size_base((const XContainer*)self->m_selected);
    for (i = 0; i < n; ++i) {
        int64_t v = XVector_At_Base(self->m_selected, (int64_t)i, int64_t);
        if (XISM_COL(v) != col) continue;
        if (rowLimit > 0 && XISM_ROW(v) >= rowLimit) continue;
        ++hits;
    }
    return hits;
}

bool XItemSelectionModel_isRowSelected(const XItemSelectionModel* self,
                                       int row)
{
    int rows;
    int cols;
    if (!self || !self->m_model || row < 0) return false;
    rows = XAbstractItemModel_rowCount(self->m_model);
    cols = XAbstractItemModel_columnCount(self->m_model);
    if (row >= rows || cols <= 0) return false; /* 无模型/空模型恒 false。 */
    /* 整行判定：行内每一列都在选区（实测 Qt：2/3 格选中 ⇒ false）。 */
    return xism_rowSelectedCells(self, row, cols) >= cols;
}

bool XItemSelectionModel_isColumnSelected(const XItemSelectionModel* self,
                                          int column)
{
    int rows;
    int cols;
    if (!self || !self->m_model || column < 0) return false;
    rows = XAbstractItemModel_rowCount(self->m_model);
    cols = XAbstractItemModel_columnCount(self->m_model);
    if (column >= cols || rows <= 0) return false;
    return xism_colSelectedCells(self, column, rows) >= rows;
}

bool XItemSelectionModel_rowIntersectsSelection(const XItemSelectionModel* self,
                                                int row)
{
    int rows;
    int cols;
    if (!self || row < 0) return false;
    if (!self->m_model) return xism_rowSelectedCells(self, row, 0) > 0;
    rows = XAbstractItemModel_rowCount(self->m_model);
    cols = XAbstractItemModel_columnCount(self->m_model);
    if (row >= rows) return false;
    /* 相交口径：行内任一格选中即 true（不要求整行，实测 Qt 同）。 */
    return xism_rowSelectedCells(self, row, cols) > 0;
}

bool XItemSelectionModel_columnIntersectsSelection(
    const XItemSelectionModel* self, int column)
{
    int rows;
    int cols;
    if (!self || column < 0) return false;
    if (!self->m_model) return xism_colSelectedCells(self, column, 0) > 0;
    rows = XAbstractItemModel_rowCount(self->m_model);
    cols = XAbstractItemModel_columnCount(self->m_model);
    if (column >= cols) return false;
    return xism_colSelectedCells(self, column, rows) > 0;
}

int XItemSelectionModel_selectedIndexes(const XItemSelectionModel* self,
                                        int* outRows, int* outCols,
                                        int maxCount)
{
    int i;
    int n;
    int written = 0;
    int total = 0;
    if (!self || !self->m_selected) return 0;
    n = (int)XVector_size_base((const XContainer*)self->m_selected);
    for (i = 0; i < n; ++i) {
        int64_t v = XVector_At_Base(self->m_selected, (int64_t)i, int64_t);
        if (outRows && outCols && written < maxCount) {
            outRows[written] = XISM_ROW(v);
            outCols[written] = XISM_COL(v);
            ++written;
        }
        ++total;
    }
    return total;
}

int XItemSelectionModel_selection(const XItemSelectionModel* self,
                                  XItemSelection* out)
{
    XItemSelection view;
    int i;
    int n;
    int written = 0;
    if (!out) {
        /* out 为 NULL 时仅计数（无分配）；同时剔除无效 range，与写出口径一致。 */
        if (!self) return 0;
        (void)XItemSelection_init(&view);
        xism_selectionView(self, &view);
        n = XItemSelection_count(&view);
        for (i = 0; i < n; ++i) {
            XItemSelectionRange r = XItemSelection_at(&view, i);
            if (XItemSelectionRange_isValid(&r)) ++written;
        }
        XItemSelection_deinit(&view);
        return written;
    }
    /* out 由调用方 init（空集合）；逐 range 按值追加，剔除无效 range
     * （对齐 Qt selection() 的 `selected.removeIf(IsNotValid())`，
     *  qitemselectionmodel.cpp:1821-1823）。 */
    if (!self) return 0;
    (void)XItemSelection_init(&view);
    xism_selectionView(self, &view);
    n = XItemSelection_count(&view);
    for (i = 0; i < n; ++i) {
        XItemSelectionRange r = XItemSelection_at(&view, i);
        if (!XItemSelectionRange_isValid(&r)) continue;
        (void)XItemSelection_append(out, r);
        ++written;
    }
    XItemSelection_deinit(&view);
    return written;
}

int XItemSelectionModel_selectedRows(const XItemSelectionModel* self,
                                     int column, int* outRows, int maxCount)
{
    int rows;
    int cols;
    int row;
    int written = 0;
    int total = 0;
    (void)column; /* Qt 只以该列取索引；本库以行号承载，列号不参与判定。 */
    if (!self || !self->m_model) return 0;
    rows = XAbstractItemModel_rowCount(self->m_model);
    cols = XAbstractItemModel_columnCount(self->m_model);
    if (cols <= 0) return 0;
    for (row = 0; row < rows; ++row) {
        if (xism_rowSelectedCells(self, row, cols) < cols) continue;
        if (outRows && written < maxCount) {
            outRows[written] = row;
            ++written;
        }
        ++total;
    }
    return total;
}

int XItemSelectionModel_selectedColumns(const XItemSelectionModel* self,
                                        int row, int* outCols, int maxCount)
{
    int rows;
    int cols;
    int col;
    int written = 0;
    int total = 0;
    (void)row;
    if (!self || !self->m_model) return 0;
    rows = XAbstractItemModel_rowCount(self->m_model);
    cols = XAbstractItemModel_columnCount(self->m_model);
    if (rows <= 0) return 0;
    for (col = 0; col < cols; ++col) {
        if (xism_colSelectedCells(self, col, rows) < rows) continue;
        if (outCols && written < maxCount) {
            outCols[written] = col;
            ++written;
        }
        ++total;
    }
    return total;
}

void XItemSelectionModel_reset(XItemSelectionModel* self)
{
    if (!self) return;
    /* 对标 Qt 6.8.0 实测：reset 静默清空选区与当前索引（两信号命中 0）。
     * §selrange：三段范围表 + 平铺镜像一并静默清空。 */
    xism_clearAll(self);
    self->m_currentRow = -1;
    self->m_currentCol = -1;
}

/** @brief 模型整体复位信号槽：静默 clear + clearCurrentIndex（对标 Qt
 *         QItemSelectionModel::reset 直连 modelReset，
 *         qitemselectionmodel.cpp:590-591/1359-1363）。 */
static void xism_modelResetSlot(XObject* receiver, XVarList* args)
{
    (void)args;
    XItemSelectionModel_reset((XItemSelectionModel*)receiver);
}

/* ==================== [§4515 欠账②] move 四信号接线（Qt initModel 同位） ==================== */

/** @brief 模型销毁槽（对标 Qt QItemSelectionModelPrivate::modelDestroyed，
 *         qitemselectionmodel.cpp:1063-1095）：模型析构时把绑定指针置空并
 *         停用 move 跟随。**不得 deref 已释放模型**（Qt 用 QPointer 自动
 *         置空 + disconnectModel；本库无 QPointer ⇒ 以 destroyed 信号等价
 *         实现，否则 deinit 的 disconnect 会打在已释放 model 上 ⇒ ASan UAF）。 */
static void xism_modelDestroyedSlot(XObject* receiver, XVarList* args)
{
    XItemSelectionModel* self = (XItemSelectionModel*)receiver;
    (void)args;
    if (!self) return;
    self->m_model = NULL;
    self->m_moveFirst = 0;
    self->m_moveLast = 0;
    self->m_moveDest = 0;
    self->m_movePending = 0;
}

/** @brief 对绑定模型连接 move 族四信号（rows/columns AboutToBeMoved +
 *         Moved，Direct；qitemselectionmodel.cpp:578-585 的四条连接位）+
 *         destroyed（Qt qitemselectionmodel.cpp:592 同位）+〔2026-12-09
 *         B8③ 返修〕rowsAboutToBeRemoved（Qt initModel 首条连接，
 *         qitemselectionmodel.cpp:578-580）+〔§sort 置换迁移 2026-12-10〕
 *         layoutChanged（Qt initModel 的 layout 族连接后半，:588-589；
 *         VerticalSortHint 时按模型发布置换迁移选区/当前项）。 */
static void xism_connectModelMoves(XItemSelectionModel* self)
{
    XObject* m;
    if (!self || !self->m_model) return;
    m = (XObject*)self->m_model;
    /* 模型销毁 ⇒ 置空绑定（Qt QPointer 语义的 X 等价物）。 */
    XObject_connect(m, XSignal(XObject_destroyed_signal),
                    (XObject*)self, xism_modelDestroyedSlot,
                    XConnectionType_Direct);
    /* 〔2026-12-11 VIEW modelReset〕静默复位选区与当前项（Qt
     * qitemselectionmodel.cpp:590-591）。Unique：换模型重连不叠加。 */
    XObject_connect(m, XSignal(XAbstractItemModel_modelReset_signal),
                    (XObject*)self, xism_modelResetSlot,
                    (XConnectionType)(XConnectionType_Direct |
                                      XConnectionType_Unique));
    /* 〔2026-12-09 B8③ 返修〕行删除前置：迁移当前索引 + 剔除/平移选区
     * （Qt QItemSelectionModelPrivate::rowsAboutToBeRemoved，
     * qitemselectionmodel.cpp:646-707）。此前本类完全没有该信号处理。 */
    XObject_connect(m, XSignal(XAbstractItemModel_rowsAboutToBeRemoved_signal),
                    (XObject*)self, xism_modelRowsAboutToBeRemovedSlot,
                    XConnectionType_Direct);
    XObject_connect(m, XSignal(XAbstractItemModel_rowsAboutToBeMoved_signal),
                    (XObject*)self, xism_modelRowsAboutToBeMovedSlot,
                    XConnectionType_Direct);
    XObject_connect(m, XSignal(XAbstractItemModel_rowsMoved_signal),
                    (XObject*)self, xism_modelRowsMovedSlot,
                    XConnectionType_Direct);
    XObject_connect(m, XSignal(XAbstractItemModel_columnsAboutToBeMoved_signal),
                    (XObject*)self, xism_modelColsAboutToBeMovedSlot,
                    XConnectionType_Direct);
    XObject_connect(m, XSignal(XAbstractItemModel_columnsMoved_signal),
                    (XObject*)self, xism_modelColsMovedSlot,
                    XConnectionType_Direct);
    /* [§sort 置换迁移 2026-12-10] layout 族 changed（Qt initModel 的
     * layoutAboutToBeChanged/layoutChanged 两条连接的后半，:588-589；
     * X 侧只需 changed——置换取自模型发布点，无 aboutTo 保存段）。
     * Unique 防重复：copy/move 的同模型分支会重走本连接函数（move 四
     * 信号既有同型），重复槽会把置换映射两次 ⇒ 本槽要求幂等连接。 */
    XObject_connect(m, XSignal(XAbstractItemModel_layoutChanged_signal),
                    (XObject*)self, xism_modelLayoutChangedSlot,
                    (XConnectionType)(XConnectionType_Direct |
                                      XConnectionType_Unique));
}

/** @brief 断开 move 族四信号 + rowsAboutToBeRemoved（换模型 / deinit；
 *         Qt modelDestroyed 同款）。 */
static void xism_disconnectModelMoves(XItemSelectionModel* self)
{
    XObject* m;
    if (!self || !self->m_model) return;
    m = (XObject*)self->m_model;
    /* destroyed 连接同批断开（否则换模型后旧模型析构会清空新绑定）。 */
    XObject_disconnect(m, XSignal(XObject_destroyed_signal),
                       (XObject*)self, xism_modelDestroyedSlot);
    XObject_disconnect(m, XSignal(XAbstractItemModel_modelReset_signal),
                       (XObject*)self, xism_modelResetSlot);
    XObject_disconnect(m, XSignal(XAbstractItemModel_rowsAboutToBeRemoved_signal),
                       (XObject*)self, xism_modelRowsAboutToBeRemovedSlot);
    XObject_disconnect(m, XSignal(XAbstractItemModel_rowsAboutToBeMoved_signal),
                       (XObject*)self, xism_modelRowsAboutToBeMovedSlot);
    XObject_disconnect(m, XSignal(XAbstractItemModel_rowsMoved_signal),
                       (XObject*)self, xism_modelRowsMovedSlot);
    XObject_disconnect(m,
                       XSignal(XAbstractItemModel_columnsAboutToBeMoved_signal),
                       (XObject*)self, xism_modelColsAboutToBeMovedSlot);
    XObject_disconnect(m, XSignal(XAbstractItemModel_columnsMoved_signal),
                       (XObject*)self, xism_modelColsMovedSlot);
    XObject_disconnect(m, XSignal(XAbstractItemModel_layoutChanged_signal),
                       (XObject*)self, xism_modelLayoutChangedSlot);
}

/** @brief aboutTo 槽公共体：记 (first,last,dest) 入 pending。
 *  @details X 无持久索引 ⇒ 选区坐标本身就是存储，Qt 的「拆持久索引快照」
 *           在 X 即免（qitemselectionmodel.cpp:837-871 的 savedPersistent
 *           Indexes 无对应物）；pending 只作在途标记与载荷对照存证。 */
static void xism_moveAboutToSlotImpl(XItemSelectionModel* self, XVarList* args)
{
    if (!self || !args) return;
    /* XVarList 是同信号各 Direct 槽共享的可变游标：读前重置（视图侧的
     * 并行消费槽与后续连接者都要从头读）。 */
    XVarList_start(args);
    self->m_moveFirst = XVarList_arg(args, int);
    self->m_moveLast = XVarList_arg(args, int);
    self->m_moveDest = XVarList_arg(args, int);
    self->m_movePending = 1;
}

/** @brief moved 槽公共体：按载荷块映射迁移选区与当前索引（全程静默）。 */
static void xism_moveMovedSlotImpl(XItemSelectionModel* self, XVarList* args,
                                   int isRow)
{
    int first;
    int last;
    int dest;
    int wasQuiet;
    if (!self) return;
    self->m_movePending = 0;
    if (!args || !self->m_model) return;
    /* 同 aboutTo：共享游标读前重置（视图侧 follow 槽与其它消费槽并行）。 */
    XVarList_start(args);
    first = XVarList_arg(args, int);
    last = XVarList_arg(args, int);
    dest = XVarList_arg(args, int);
    /* 载荷域校验（fail-closed）：负块/逆块/越模型界的载荷不平移选区
     * （aboutTo 的 pending 记录只作对照，映射以 moved 载荷为准——两载荷
     * 在本模型的发射点同参，qabstractitemmodel.cpp begin/endMoveRows
     * 同形）。 */
    if (first < 0 || last < first || dest < 0) return;
    if (isRow && dest > XAbstractItemModel_rowCount(self->m_model)) return;
    if (!isRow && dest > XAbstractItemModel_columnCount(self->m_model))
        return;
    /* 迁移静默（保存/恢复外部 quiet，不吞外层静默窗口）。 */
    wasQuiet = self->m_quiet;
    XItemSelectionModel_setQuiet(self, true);
    xism_followMoveAxis(self, first, last, dest, isRow);
    XItemSelectionModel_setQuiet(self, wasQuiet);
}

static void xism_modelRowsAboutToBeMovedSlot(XObject* receiver, XVarList* args)
{
    xism_moveAboutToSlotImpl((XItemSelectionModel*)receiver, args);
}

static void xism_modelRowsMovedSlot(XObject* receiver, XVarList* args)
{
    xism_moveMovedSlotImpl((XItemSelectionModel*)receiver, args, 1);
}

static void xism_modelColsAboutToBeMovedSlot(XObject* receiver, XVarList* args)
{
    xism_moveAboutToSlotImpl((XItemSelectionModel*)receiver, args);
}

static void xism_modelColsMovedSlot(XObject* receiver, XVarList* args)
{
    xism_moveMovedSlotImpl((XItemSelectionModel*)receiver, args, 0);
}

/* ==================== [§sort 置换迁移 2026-12-10] layoutChanged(VerticalSortHint) 选区跟随 ====================
 * 对标 Qt 6.8：模型排序发 layoutAboutToBeChanged/layoutChanged
 * （VerticalSortHint）；QStandardItemModel::sortChildren 在 changed 落点
 * 之前经 model->changePersistentIndexList(from,to) 把持久索引改指新位
 * （qstandarditemmodel.cpp:2002-2016 收集 / :347 落点），QItemSelectionModel
 * 的 layout 私有槽在 aboutTo 保存、changed 重建（qitemselectionmodel.cpp
 * :837-871 保存 / :1003-1058 重建，VerticalSortHint 走 row-lengths +
 * mergeRowLengths 通道）且**不发** selectionChanged。X 无持久索引子系统
 * ⇒ 标准模型把排序置换发布在 XStandardItemModel_lastSortPermutation
 * （inv[原行号]=重排后行号，XStandardItemModel.c 定义）；本类在
 * layoutChanged(VerticalSortHint) 时按置换对选区全集与当前项逐格映射
 * （行->inv[行]、列不变），再经 rebuildSelection（内部即 Qt 排序+合并，
 * 等效 mergeRowLengths）重建。通道差异（信号载荷 + 模型查询 vs 持久
 * 索引）已登记矩阵，等效性由 selectionFollowsStandardItemSort 锁定。
 * fail-closed：hint 非 VerticalSortHint、发布点模型指针不匹配、置换域外
 * （原行号 >= 置换行数的历史残留格）、数组分配失败——一律保持旧坐标。 */

/** @brief 按排序置换对选区全集与当前项逐格映射（行->inv[行]，列不变）。
 *  @details 前置条件：调用方已置 quiet（迁移静默，Qt 的 layoutChanged
 *           重建段只重排不发信号，:1003-1058 同口径）。置换域外的格/
 *           当前项保持旧坐标（Qt 只映射排序集合内的持久索引）。 */
static void xism_followSortPermutation(XItemSelectionModel* self,
                                       const int* inv, int rows)
{
    int n;
    int* mapRows = NULL;
    int* mapCols = NULL;
    int i;
    if (!self || !inv || rows <= 0) return;
    n = XItemSelectionModel_selectedCount(self);
    if (n > 0 && self->m_selected) {
        mapRows = (int*)XMalloc_System(sizeof(int) * (size_t)n);
        mapCols = (int*)XMalloc_System(sizeof(int) * (size_t)n);
        if (mapRows && mapCols) {
            n = XItemSelectionModel_selectedIndexes(self, mapRows, mapCols,
                                                    n);
            for (i = 0; i < n; ++i) {
                if (mapRows[i] >= 0 && mapRows[i] < rows)
                    mapRows[i] = inv[mapRows[i]];
            }
            (void)XItemSelectionModel_rebuildSelection(self, mapRows, mapCols,
                                                       n);
        }
        if (mapRows) XFree_System(mapRows);
        if (mapCols) XFree_System(mapCols);
    }
    if (self->m_currentRow >= 0 && self->m_currentCol >= 0 &&
        self->m_currentRow < rows) {
        self->m_currentRow = (int16_t)inv[self->m_currentRow];
    }
}

/** @brief 模型 layoutChanged 槽：VerticalSortHint 且发布点匹配才迁移。 */
static void xism_modelLayoutChangedSlot(XObject* receiver, XVarList* args)
{
    XItemSelectionModel* self = (XItemSelectionModel*)receiver;
    const int* inv = NULL;
    int rows = 0;
    int hint = XLayoutChangeHint_NoLayoutChangeHint;
    int wasQuiet;
    if (!self || !self->m_model || !args) return;
    /* 共享游标读前重置（同 move 族槽：视图侧并行消费槽与后续连接者
     * 都要从头读）。 */
    XVarList_start(args);
    hint = XVarList_arg(args, int);
    if (hint != XLayoutChangeHint_VerticalSortHint) return;
    /* 只认「本模型的最新一次排序」的置换（发布点模型指针匹配；
     * 匹配失败 = 本次 layoutChanged 无对应发布 ⇒ 保持旧坐标）。 */
    if (!XStandardItemModel_lastSortPermutation(self->m_model, &inv, &rows))
        return;
    /* 迁移静默（保存/恢复外部 quiet，不吞外层静默窗口）。 */
    wasQuiet = self->m_quiet;
    XItemSelectionModel_setQuiet(self, true);
    xism_followSortPermutation(self, inv, rows);
    XItemSelectionModel_setQuiet(self, wasQuiet);
}

/** @brief 行删除前置槽（对标 Qt QItemSelectionModelPrivate::
 *         rowsAboutToBeRemoved，qitemselectionmodel.cpp:646-707）。
 *  @details 载荷是**删前**闭区间 first..last（模型行数尚未收缩）。
 *           ① 当前索引（Qt :649-664）：在删除块内 ⇒ start-1 优先，
 *              否则 end+1，否则无效；块后 ⇒ **静默**上移块长（Qt 的
 *              currentIndex 是 QPersistentModelIndex，删除时由模型机制
 *              自动跟随、不发信号）。块内迁移按 Qt 发射 currentChanged /
 *              currentRowChanged /（列变化时）currentColumnChanged。
 *           ② 选区（Qt :666-707）：删除块内的格剔除、块后的行整体上移
 *              块长（Qt 范围表同样由持久索引自动跟随）⇒ 本库无持久
 *              索引，必须显式换算到**删后**坐标后 rebuildSelection
 *              （单次 selectionChanged）。
 *           fail-closed：载荷越界/逆块直接忽略；选区数组分配失败保持
 *           旧坐标（不按半份映射错位，与 move 跟随同纪律）。
 *  @note   此前本类只接了 move 族四信号 + destroyed（无行删除处理）
 *           ⇒ 删除块含当前行/选中行时选择模型停在已删行；2026-12-09
 *           B8③ 返修补齐。
 */
static void xism_modelRowsAboutToBeRemovedSlot(XObject* receiver,
                                               XVarList* args)
{
    XItemSelectionModel* self = (XItemSelectionModel*)receiver;
    int first;
    int last;
    int rowCount;
    int total;
    int n;
    int m;
    int i;
    int* rows = NULL;
    int* cols = NULL;
    if (!self || !self->m_model || !args) return;
    XVarList_start(args);
    first = XVarList_arg(args, int);
    last = XVarList_arg(args, int);
    rowCount = XAbstractItemModel_rowCount(self->m_model);
    if (first < 0 || last < first || rowCount <= 0 || first >= rowCount)
        return;
    if (last >= rowCount) last = rowCount - 1;
    total = last - first + 1;
    /* ① 当前索引迁移（Qt qitemselectionmodel.cpp:649-664）。 */
    if (self->m_currentRow >= 0) {
        if (self->m_currentRow >= first && self->m_currentRow <= last) {
            int prevRow = self->m_currentRow;
            int prevCol = self->m_currentCol;
            int newRow;
            int emitRow;
            if (first > 0)
                newRow = first - 1;
            else if (last < rowCount - 1)
                newRow = last + 1;
            else
                newRow = -1;
            /* 信号载荷用**删前**坐标（Qt 的持久索引在 endRemoveRows
             * 之前仍是旧行号；块后目标行在删除完成后才上移）。 */
            emitRow = newRow;
            if (newRow > last) newRow -= total;
            self->m_currentRow = (int16_t)newRow;
            if (newRow < 0) self->m_currentCol = -1;
            xism_emitCurrentChanged(self, emitRow,
                                    emitRow < 0 ? -1 : prevCol, prevRow,
                                    prevCol);
            xism_emitInt2(self,
                          (size_t)XItemSelectionModel_currentRowChanged_signal,
                          emitRow, prevRow);
            if (self->m_currentCol != prevCol)
                xism_emitInt2(
                    self,
                    (size_t)XItemSelectionModel_currentColumnChanged_signal,
                    self->m_currentCol, prevCol);
        } else if (self->m_currentRow > last) {
            /* 块后静默上移（Qt 持久索引自动跟随，不发信号）。 */
            self->m_currentRow = (int16_t)(self->m_currentRow - total);
        }
    }
    /* ② 选区裁剪/平移（Qt :666-707 的平铺等价）。 */
    n = XItemSelectionModel_selectedCount(self);
    if (n > 0) {
        rows = (int*)XMalloc_System(sizeof(int) * (size_t)n);
        cols = (int*)XMalloc_System(sizeof(int) * (size_t)n);
        if (rows && cols) {
            m = 0;
            n = XItemSelectionModel_selectedIndexes(self, rows, cols, n);
            for (i = 0; i < n; ++i) {
                int row = rows[i];
                if (row >= first && row <= last) continue; /* 删块内剔除。 */
                if (row > last) row -= total;              /* 块后上移。 */
                rows[m] = row;
                cols[m] = cols[i];
                ++m;
            }
            (void)XItemSelectionModel_rebuildSelection(self, rows, cols, m);
        }
        if (rows) XFree_System(rows);
        if (cols) XFree_System(cols);
    }
}

void XItemSelectionModel_setModel(XItemSelectionModel* self,
                                  XAbstractItemModel* model)
{
    /* 对标 Qt 6.8.0 实测：指针未变 ⇒ 空操作（不发射 modelChanged）；
     * 指针变化 ⇒ 静默清空选区与当前索引（不发 selectionChanged /
     * currentChanged），最后发射一次 modelChanged。 */
    if (!self || self->m_model == model) return;
    /* 换绑前先断开旧模型的 move 四信号（旧指针此刻仍有效；Qt 换模型 /
     * modelDestroyed 同款防悬空回调）。 */
    if (self->m_model) xism_disconnectModelMoves(self);
    /* §selrange：换模型静默清空三段范围表 + 平铺镜像（Qt setModel 同款）。 */
    xism_clearAll(self);
    self->m_currentRow = -1;
    self->m_currentCol = -1;
    /* move 跟随的在途标记一并复位（结构体清零铁律：显式逐字段）。 */
    self->m_moveFirst = 0;
    self->m_moveLast = 0;
    self->m_moveDest = 0;
    self->m_movePending = 0;
    self->m_model = model;
    /* 新模型接 move 四信号（§4515 欠账②；Qt initModel:578-585 同位）。 */
    if (model) xism_connectModelMoves(self);
    if (((XObject*)self)->m_signalSlot) {
        XVarList* args = XVarList_Create(XVar(XAbstractItemModel*, model));
        if (args) {
            XObject_emitSignal(
                (XObject*)self,
                (size_t)XItemSelectionModel_modelChanged_signal, args,
                NULL, NULL, XEVENT_PRIORITY_NORMAL);
        }
    }
}

XAbstractItemModel* XItemSelectionModel_model(const XItemSelectionModel* self)
{ return self ? self->m_model : NULL; }

/** @brief setCurrentIndex 虚槽的基类缺省实现（对标 Qt 6.8
 *         QItemSelectionModel::setCurrentIndex(const QModelIndex&,
 *         SelectionFlags)，qitemselectionmodel.h:152；实现
 *         qitemselectionmodel.cpp:1389-1409）。
 *  @details 语义与提槽前的公开实现**逐条等价**：无模型空操作；索引未变
 *           时仍按 command 施加选择命令、随后返回、**不发射**
 *           currentChanged 族；索引变化时先写当前索引、再施加选择命令
 *           （其 selectionChanged 先于 currentChanged）、最后发射
 *           currentChanged 及行/列分别变化时的 currentRowChanged/
 *           currentColumnChanged（载荷为当前/前值成对）。
 *  @note    Qt 的 setCurrentIndex 内部调用的是**虚函数** select
 *           （qitemselectionmodel.cpp:1398/1401）⇒ 此处同样经分派入口
 *           `XItemSelectionModel_select` 施加命令（派生覆写 select 后
 *           同样被触发）。 */
static void VXItemSelectionModel_setCurrentIndex(XItemSelectionModel* self,
                                                 int row, int col, int command)
{
    int prevRow;
    int prevCol;
    if (!self) return;
    /* 未绑定模型 ⇒ 空操作（对齐 Qt 6.8 setCurrentIndex，
     * qitemselectionmodel.cpp:1389-1395：无模型时告警并 return）。 */
    if (!self->m_model) return;
    prevRow = self->m_currentRow;
    prevCol = self->m_currentCol;
    /* 对标 Qt QItemSelectionModel::setCurrentIndex
     * （qitemselectionmodel.cpp:1389-1409）：索引未变时仍按 command
     * 施加选择命令（可"保持当前格但改变选择"），随后返回，不发射
     * currentChanged 族信号。 */
    if (row == prevRow && col == prevCol) {
        if (command != XItemSelectionModelSelectionFlag_NoUpdate)
            XItemSelectionModel_select(self, row, col, command);
        return;
    }
    self->m_currentRow = row;
    self->m_currentCol = col;
    /* Qt 序（qitemselectionmodel.cpp:1397-1400）：先写当前索引，再施加
     * 选择命令（其 selectionChanged 先于 currentChanged 发出），最后
     * 发射 currentChanged 族信号。 */
    if (command != XItemSelectionModelSelectionFlag_NoUpdate)
        XItemSelectionModel_select(self, row, col, command);
    xism_emitCurrentChanged(self, row, col, prevRow, prevCol);
    if (row != prevRow)
        xism_emitInt2(self,
                      (size_t)XItemSelectionModel_currentRowChanged_signal,
                      row, prevRow);
    if (col != prevCol)
        xism_emitInt2(self,
                      (size_t)XItemSelectionModel_currentColumnChanged_signal,
                      col, prevCol);
}

/** @brief setCurrentIndex 对外入口：按虚表槽分派（对标 Qt 的 virtual
 *         setCurrentIndex，qitemselectionmodel.h:152）。
 *  @details 派生选择模型覆写 `EXItemSelectionModel_SetCurrentIndex` 槽后，
 *           本入口转发到派生实现；未覆写（或槽未挂表）时走基类缺省
 *           `VXItemSelectionModel_setCurrentIndex`（与提槽前逐条等价）。
 *  @note    NULL 自对象沿用提槽前的**静默**返回（不改既有语义）。 */
void XItemSelectionModel_setCurrentIndex(XItemSelectionModel* self,
                                         int row, int col, int command)
{
    if (!self || !XClassGetVtable((XClass*)self)) return;
    if (!XClassGetVirtualFunc(self, EXItemSelectionModel_SetCurrentIndex,
                              void*))
        return VXItemSelectionModel_setCurrentIndex(self, row, col, command);
    XClassGetVirtualFunc(self, EXItemSelectionModel_SetCurrentIndex,
                         void (*)(XItemSelectionModel*, int, int, int))(
                             self, row, col, command);
}

void XItemSelectionModel_clearCurrentIndex(XItemSelectionModel* self)
{
    int prevRow;
    int prevCol;
    if (!self) return;
    prevRow = self->m_currentRow;
    prevCol = self->m_currentCol;
    if (prevRow < 0 && prevCol < 0) return;
    self->m_currentRow = -1;
    self->m_currentCol = -1;
    /* 对标 Qt clearCurrentIndex（qitemselectionmodel.cpp:1344-1353）：
     * 复位当前索引并发射 currentChanged/currentRowChanged/
     * currentColumnChanged。 */
    xism_emitCurrentChanged(self, -1, -1, prevRow, prevCol);
    xism_emitInt2(self, (size_t)XItemSelectionModel_currentRowChanged_signal,
                  -1, prevRow);
    xism_emitInt2(self,
                  (size_t)XItemSelectionModel_currentColumnChanged_signal,
                  -1, prevCol);
}

bool XItemSelectionModel_currentIndex(const XItemSelectionModel* self,
                                      int* outRow, int* outCol)
{
    if (outRow) *outRow = self ? self->m_currentRow : -1;
    if (outCol) *outCol = self ? self->m_currentCol : -1;
    return self && self->m_currentRow >= 0 && self->m_currentCol >= 0;
}

void* XItemSelectionModel_selectionChanged_signal(
    XItemSelectionModel* self)
{
    xism_emitChanged(self);
    return (void*)(size_t)XItemSelectionModel_selectionChanged_signal;
}

void* XItemSelectionModel_currentChanged_signal(XItemSelectionModel* self,
                                                int row, int col, int prevRow,
                                                int prevCol)
{
    xism_emitCurrentChanged(self, row, col, prevRow, prevCol);
    return (void*)(size_t)XItemSelectionModel_currentChanged_signal;
}

void* XItemSelectionModel_currentRowChanged_signal(XItemSelectionModel* self,
                                                   int row, int prevRow)
{
    xism_emitInt2(self,
                  (size_t)XItemSelectionModel_currentRowChanged_signal,
                  row, prevRow);
    return (void*)(size_t)XItemSelectionModel_currentRowChanged_signal;
}

void* XItemSelectionModel_currentColumnChanged_signal(
    XItemSelectionModel* self, int col, int prevCol)
{
    xism_emitInt2(self,
                  (size_t)XItemSelectionModel_currentColumnChanged_signal,
                  col, prevCol);
    return (void*)(size_t)XItemSelectionModel_currentColumnChanged_signal;
}

void* XItemSelectionModel_modelChanged_signal(XItemSelectionModel* self,
                                              XAbstractItemModel* model)
{
    /* 真实发射点：XItemSelectionModel_setModel（指针实际变化时一次）。 */
    if (self && ((XObject*)self)->m_signalSlot) {
        XVarList* args = XVarList_Create(XVar(XAbstractItemModel*, model));
        if (args) {
            XObject_emitSignal(
                (XObject*)self,
                (size_t)XItemSelectionModel_modelChanged_signal, args,
                NULL, NULL, XEVENT_PRIORITY_NORMAL);
        }
    }
    return (void*)(size_t)XItemSelectionModel_modelChanged_signal;
}

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#endif /* XGUI_ON */
