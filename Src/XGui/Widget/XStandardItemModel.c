/**
 * @file       XStandardItemModel.c
 * @brief      XStandardItemModel 标准条目模型实现（排序虚槽覆写本体）。
 * @author     XinYueC 团队
 ******************************************************************************/
#if XGUI_ON

#include "XStandardItemModel.h"
/* 排序本体复用基类内部工具（单元格定位 / layout 信号发射 / 逐角色稀疏表
 * 重排）——GAP-06 拆分配套，见 XAbstractItemModel_Protected.h。 */
#include "XAbstractItemModel_Protected.h"

#include "XMemory.h"
#include "XStringUtils.h"
#include "XMap.h"

#if XWIDGET_ON && XTABLEWIDGET_ON

/* ==================== sort 虚槽覆写（GAP-06 排序本体落点） ====================
 * [§sort 置换迁移 2026-12-10] Qt 的 sortChildren 末尾经
 * changePersistentIndexList 把持久索引改指新位（qstandarditemmodel.cpp
 * :2002-2016 收集、:347 落点）⇒ QItemSelectionModel 的 layout 私有槽在
 * layoutChanged(VerticalSortHint) 时按持久索引重建选区/当前项
 * （qitemselectionmodel.cpp:837-871 保存 / :1003-1058 重建）。X 无持久
 * 索引子系统 ⇒ 置换（inv[原行号]=重排后行号）经下方模块级发布点交给
 * 绑定模型的 XItemSelectionModel（其 layoutChanged Direct 槽内同步取用，
 * 消费侧声明见 XItemSelectionModel.c）。 */

/* ---- sort 置换发布点（本文件私有存储；消费侧 extern 取用） ----
 * - s_stdSortModel：发布者模型指针（**只做等值比较，绝不 deref**——模型
 *   可能已析构；析构时由 VXStandardItemModel_deinit 撤发布，不悬挂）；
 * - s_stdSortInv / s_stdSortRows / s_stdSortCap：inv 数组（容量随最大
 *   模型行数单调增长）与逻辑行数。
 * 发布时机：sort 算完置换之后、发射 layoutChanged **之前**——本库
 * VerticalSortHint 只在本文件发射（全树唯一发射点，已 grep 取证），
 * Direct 连接在 emit 内同步消费 ⇒ 消费侧读到的必是「本次排序」的
 * 置换；数组常驻到下次 sort 覆盖（不在函数尾释放）。分配失败/未跟踪
 * ⇒ 撤发布（消费侧 fail-closed 停旧坐标，不按半份映射错位）。 */
static int* s_stdSortInv = NULL;
static int s_stdSortRows = 0;
static int s_stdSortCap = 0;
static const XAbstractItemModel* s_stdSortModel = NULL;

/** @brief 取「本模型最近一次 sort」的置换（inv[原行号]=重排后行号）。
 *  @details 实现与发布点同落本文件（XItemSelectionModel.c 的
 *           layoutChanged(VerticalSortHint) 槽 extern 声明取用，承载
 *           Qt changePersistentIndexList 的等效通道）；非本模型的最新
 *           发布 / 无置换 ⇒ false（消费侧不迁移）。 */
bool XStandardItemModel_lastSortPermutation(const XAbstractItemModel* self,
                                            const int** outInv, int* outRows)
{
    if (outInv) *outInv = NULL;
    if (outRows) *outRows = 0;
    if (!self || self != s_stdSortModel || !s_stdSortInv || s_stdSortRows <= 0)
        return false;
    if (outInv) *outInv = s_stdSortInv;
    if (outRows) *outRows = s_stdSortRows;
    return true;
}

/** @brief 模型析构：本模型是发布者则撤发布（发布指针不悬挂），随后
 *         回落基类析构（既有 EXClass_Deinit 槽覆写，槽序不变）。 */
static void VXStandardItemModel_deinit(XStandardItemModel* self)
{
    if (!self) return;
    if (s_stdSortModel == (const XAbstractItemModel*)self) {
        s_stdSortModel = NULL;
        s_stdSortRows = 0;
    }
    XClass_Parent(XAbstractItemModel, EXClass_Deinit,
                  void (*)(XAbstractItemModel*))((XAbstractItemModel*)self);
}

/** @brief sort 跟随重排回调：inv[原行号]=重排后行号（perm 的逆映射）。
 *  @details 原基类 sort 的配套回调（XAimRemapPerm 上下文），随排序本体
 *           一起迁入标准模型（本文件内 static，不再跨 TU）；不变式外
 *           行号剪除（fail-closed）。 */
static bool xstd_remapPermRows(void* ctx, int row, int col,
                               int* outRow, int* outCol)
{
    XAimRemapPerm* p = (XAimRemapPerm*)ctx;
    *outCol = col;
    if (row < 0 || row >= p->rows) return false;  /* 防御：不变式外剪除。 */
    *outRow = p->inv[row];
    return true;
}

/** @brief sort 虚槽的标准模型覆写：按列文本对整行稳定重排（原基类缺省
 *         口径原样随迁，矩阵表 B GAP-06 拆分的「标准模型保持现行为」）。
 *  @details 对标 Qt：QAbstractItemModel::sort 缺省空操作（基类口径，
 *           VXAbstractItemModel_sort）；「设上就能排」是
 *           QStandardItemModel 一族的职责位，本框架由本类承载。语义：
 *           按 column 列单元格文本（UTF-8，XStrcmp 字典序）对全部行
 *           重排（稳定交换排序，同 XTableWidget_sortItems 口径）；
 *           order 0=升序（AscOrder）、非 0=降序；空单元格按空串参与
 *           比较；重排后发射 layoutAboutToBeChanged/layoutChanged。
 *           GAP-05 定案（评审「sort 定案不足」收口）：sort 是**整行
 *           交换**（swap 对 c=0..m_cols 全列换指针）⇒ 逐角色条目必须
 *           **跟随重排**（按排列重建），只清比较列会让其余列条目仍挂
 *           旧行号而 Display 已整行换位 ⇒ 错位（layoutChanged 连着
 *           Completer rebuild ⇒ 按错位 role 文本匹配）。排列跟踪数组
 *           分配失败 ⇒ 降级**全部列**逐角色条目全清——绝不把旧行号
 *           条目留在重排后的模型上（错位比丢失更危险）[本口径随注释
 *           写死，防后续被当 bug 改回错位实现]。 */
static void VXStandardItemModel_sort(XAbstractItemModel* self, int column,
                                     int order)
{
    int i;
    int j;
    int* pos = NULL;   /* pos[r]=重排后行 r 的原行号（无条件跟踪；见下）。 */
    int* inv = NULL;   /* 逆映射 inv[原行号]=重排后行号。 */
    bool reflow = false;
    if (!self || column < 0 || column >= self->m_cols || self->m_rows < 2)
        return;
    /* 布局重排前置信号（对标 Qt layoutAboutToBeChanged：视图借此保存
       持久索引/几何快照）。hint 取 VerticalSortHint——按列对整行重排即
       Qt 的「竖向排序」提示（qsortfilterproxymodel.cpp:609/619 的
       `layoutAboutToBeChanged(..., VerticalSortHint)` / `layoutChanged(
       ..., VerticalSortHint)` 同款；本库 move 族只发 rowsMoved/
       columnsMoved，不发布局族信号，与 Qt 一致）。 */
    xaim_emitHint(
        self, (size_t)XAbstractItemModel_layoutAboutToBeChanged_signal,
        XLayoutChangeHint_VerticalSortHint);
    /* [§sort 置换迁移 2026-12-10] 置换跟踪**无条件**进行（原只在逐角色
     * 表非空时跟踪）：layoutChanged(VerticalSortHint) 的选区/当前项迁移
     * 通道（XStandardItemModel_lastSortPermutation 消费）与逐角色条目
     * 重排共用同一份 pos/inv；两份 int[rows] 开销可忽略。reflow 仍只
     * 表示「逐角色表需要跟随重排」。 */
    pos = (int*)XCalloc_System((size_t)self->m_rows, sizeof(int));
    inv = (int*)XCalloc_System((size_t)self->m_rows, sizeof(int));
    if (pos && inv) {
        for (i = 0; i < self->m_rows; ++i) pos[i] = i;
        reflow = (self->m_roleCells &&
                  XMap_size_base((XMapBase*)self->m_roleCells) > 0);
    } else {
        if (pos) XFree_System(pos);
        if (inv) XFree_System(inv);
        pos = NULL;
        inv = NULL;
    }
    /* 稳定交换排序（同 XTableWidget_sortItems 口径）：按 UTF-8 字典序
       比较 column 列文本，order 0=升序、非 0=降序；整行单元格交换。 */
    for (i = 0; i < self->m_rows; ++i) {
        for (j = 0; j < self->m_rows - 1 - i; ++j) {
            XString** a = xaim_cellSlot(self, j, column);
            XString** b = xaim_cellSlot(self, j + 1, column);
            const char* sa = (a && *a) ? XString_toUtf8(*a) : "";
            const char* sb = (b && *b) ? XString_toUtf8(*b) : "";
            bool swap = (order == 0) ? (XStrcmp(sa, sb) > 0)
                                     : (XStrcmp(sa, sb) < 0);
            if (swap) {
                int c;
                for (c = 0; c < self->m_cols; ++c) {
                    XString** x = xaim_cellSlot(self, j, c);
                    XString** y = xaim_cellSlot(self, j + 1, c);
                    XString* tmp = *x;
                    *x = *y;
                    *y = tmp;
                }
                if (pos) {
                    /* [§sort 置换迁移 2026-12-10] 跟踪门从 reflow 放宽到
                     * pos 非空：发布通道不依赖逐角色表是否存在。 */
                    int t = pos[j];
                    pos[j] = pos[j + 1];
                    pos[j + 1] = t;
                }
            }
        }
    }
    /* [§sort 置换迁移 2026-12-10] inv 无条件先重建（原只在 reflow 分支
     * 里算——逐角色表为空时 inv 全 0 ⇒ 发布通道会拿到错置换）：发布
     * 与逐角色重排共用同一份逆映射。 */
    if (pos && inv) {
        int r;
        for (r = 0; r < self->m_rows; ++r) inv[pos[r]] = r;
    }
    if (self->m_roleCells &&
        XMap_size_base((XMapBase*)self->m_roleCells) > 0) {
        if (reflow) {
            XAimRemapPerm ctx;
            ctx.inv = inv;
            ctx.rows = self->m_rows;
            xaim_roleCellsRemap(self, xstd_remapPermRows, &ctx);
        } else {
            /* 降级口径（注释写死）：全部列逐角色条目全清（值经登记析构
               释放）——排序照常、逐角色数据不残留旧位。 */
            XMap_clear_base((XMapBase*)self->m_roleCells);
        }
    }
    /* [ASan 2026-12-11] pos/inv 的释放在发布块之后（发布块要读 inv；
     * 原序在发布前释放 ⇒ heap-use-after-free，ASan 实锤）。 */
    /* [§sort 置换迁移 2026-12-10] 发布置换（必须在 layoutChanged 之前，
     * 消费槽在 emit 内同步取用）：inv 拷进常驻发布缓冲；容量随最大行数
     * 单调增长。缓冲分配失败 ⇒ 撤发布（消费侧停旧坐标，fail-closed）。 */
    if (inv) {
        if (self->m_rows > s_stdSortCap) {
            int* grown = (int*)XRealloc_System(
                s_stdSortInv, sizeof(int) * (size_t)self->m_rows);
            if (grown) {
                s_stdSortInv = grown;
                s_stdSortCap = self->m_rows;
            }
        }
        if (s_stdSortInv && s_stdSortCap >= self->m_rows) {
            XMemmove(s_stdSortInv, inv, sizeof(int) * (size_t)self->m_rows);
            s_stdSortRows = self->m_rows;
            s_stdSortModel = self;
        } else {
            s_stdSortModel = NULL;
            s_stdSortRows = 0;
        }
    } else {
        s_stdSortModel = NULL;
        s_stdSortRows = 0;
    }
    if (pos) XFree_System(pos);
    if (inv) XFree_System(inv);
    xaim_emitHint(self, (size_t)XAbstractItemModel_layoutChanged_signal,
                  XLayoutChangeHint_VerticalSortHint);
}

/* ==================== 类注册与生命周期 ==================== */

XVtable* XStandardItemModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XStandardItemModel)
    XVTABLE_INHERIT_XCLASS(XAbstractItemModel);
    /* GAP-06：标准模型覆写排序虚槽（基类缺省 = 空操作，Qt 口径）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Sort,
                             VXStandardItemModel_sort);
    /* [§sort 置换迁移 2026-12-10] 覆写既有 EXClass_Deinit 槽（槽位序
     * 不变）：析构时撤回本模型的 sort 置换发布，发布点不悬挂指针。 */
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXStandardItemModel_deinit);
    return XVTABLE_DEFAULT;
}

void XStandardItemModel_init(XStandardItemModel* self)
{
    if (!self) return;
    /* 基类 init 先建好字段/信号面，再换成本类虚表（覆写 sort 生效）。 */
    XAbstractItemModel_init(&self->m_base);
    XClassSetVtable(self, XStandardItemModel);
}

XStandardItemModel* XStandardItemModel_create_ex(XMemoryType memory)
{
    XStandardItemModel* self =
        (XStandardItemModel*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XStandardItemModel_init(self);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#endif /* XGUI_ON */
