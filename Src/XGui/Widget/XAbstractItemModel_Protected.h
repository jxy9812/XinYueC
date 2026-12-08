/**
 * @file       XAbstractItemModel_Protected.h
 * @brief      XAbstractItemModel 内部实现接口（仅供基类实现与标准模型使用）。
 * @details    GAP-06（2026-11-24）基类/标准模型拆分的配套：sort 虚槽的
 *             本体（稳定交换 + 逐角色条目跟随重排 + layout 族信号）落
 *             XStandardItemModel.c，它需要基类存储（m_cells/m_roleCells）
 *             的内部定位与重排工具——本文件把这几个跨 TU 工具集中声明
 *             （XAbstractItemModel.c 定义）。普通应用代码不应包含或调用
 *             本文件中的接口；以下名字是实现细节（非 Qt 对齐面、非 ABI），
 *             随实现可变。
 * @note       本文件依赖 XAbstractItemModel.h；模块任一总开关关闭时，
 *             以下内部接口全部裁剪。
 * @author     XinYueC 团队
 */
#ifndef XABSTRACTITEMMODEL_PROTECTED_H
#define XABSTRACTITEMMODEL_PROTECTED_H

#if XGUI_ON

#ifdef __cplusplus
extern "C" {
#endif

#include "XAbstractItemModel.h"

#if XWIDGET_ON && XTABLEWIDGET_ON

/* ==================== 逐角色条目（GAP-05 m_roleCells）重排工具 ==== */

/** @brief 逐角色条目重排回调：把 (row,col) 映射到新坐标。
 *  @param ctx 调用方上下文（回调自带）。
 *  @param row/col 条目当前坐标（重排前）。
 *  @param outRow/outCol 输出新坐标。
 *  @return true=条目保留在新坐标；false=条目剪除（值释放）。 */
typedef bool (*XAimRoleCellRemap)(void* ctx, int row, int col,
                                  int* outRow, int* outCol);

/** @brief sort 跟随重排：inv[原行号]=重排后行号（perm 的逆映射）。 */
typedef struct XAimRemapPerm
{
    const int* inv; /**< 逆映射表（调用方拥有，行数 = rows）。 */
    int rows;       /**< 模型行数（不变式外行号剪除防御）。 */
} XAimRemapPerm;

/* ---- 跨 TU 工具（XAbstractItemModel.c 定义；同名 static 已去修饰）----
   语义与 XAbstractItemModel.c 内部使用完全一致，此处仅为标准模型
   （XStandardItemModel.c）复用而导出；调用方不得绕过公开 API 改写
   m_cells/m_roleCells——本组工具只读定位/重建稀疏表，不做维度校验
   之外的业务（越界格返回 NULL/剪除）。 */

/** @brief 定位单元格槽位（行主序；越界或 self 为空返回 NULL）。 */
XString** xaim_cellSlot(const XAbstractItemModel* self, int row, int col);

/** @brief 发射单 int 载荷信号（layout 族的 XLayoutChangeHint）。
 *  @note self 为 NULL 或无信号槽时先短路（XSignal 以单参 NULL 调用
 *        信号函数采集 id，hint 形参此时是寄存器/栈残值，不读取）。 */
void xaim_emitHint(XAbstractItemModel* self, size_t signal, int hint);

/** @brief 逐角色稀疏表整体按回调重排（新表接管 + 旧表析构的所有权
 *         平移口径，见 XAbstractItemModel.c 的实现注释）。 */
void xaim_roleCellsRemap(XAbstractItemModel* self, XAimRoleCellRemap fn,
                         void* ctx);

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XABSTRACTITEMMODEL_PROTECTED_H */
