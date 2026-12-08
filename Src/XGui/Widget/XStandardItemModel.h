/**
 * @file       XStandardItemModel.h
 * @brief      XStandardItemModel 标准条目模型（本框架 QStandardItemModel
 *             职责位的承载：现成可用、自带按列排序的内存二维模型）。
 * @details    GAP-06（2026-11-24）从 XAbstractItemModel 拆出的标准模型：
 *             基类对标 QAbstractItemModel（sort 缺省空操作，Qt 口径
 *             "The base class implementation does nothing."，
 *             qabstractitemmodel.cpp:2471-2476）；本类覆写
 *             EXAbstractItemModel_Sort 给出现成排序——按列文本对整行
 *             稳定交换重排、逐角色条目（GAP-05 的 m_roleCells 稀疏表）
 *             随排列跟随重建（分配失败降级全清，绝不错位）、发射
 *             layoutAboutToBeChanged/layoutChanged（VerticalSortHint）。
 *             除 sort 覆写外全部行为继承基类（维度/单元格/表头/信号/
 *             逐角色数据槽同用一套基类字段）。
 * @note       模块总开关 XTABLEWIDGET_ON；XStandardItemModel 为
 *             XAbstractItemModel 派生（C 虚表子类）。消费口径：视图
 *             （XTableView/XTreeView）的 sortByColumn/表头点击走
 *             XAbstractItemModel_sort 虚槽分派入口 ⇒ 挂本类即有序
 *             （Qt 的 QTableView + QStandardItemModel + setSortingEnabled
 *             场景）；挂未实现排序的模型（含裸基类）表头点击只动指示器
 *             不排数据（Qt 同款契约：setSortingEnabled 要求模型实现
 *             sort）。条目层控件不走本类：XTableWidget/XTreeWidget/
 *             XListWidget 各自覆写条目排序（Qt 的 QTableWidget 族同款）。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XSTANDARDITEMMODEL_H
#define XSTANDARDITEMMODEL_H

#if XGUI_ON

#ifdef __cplusplus
extern "C" {
#endif

#include "XGuiConfig.h"
#include "XAbstractItemModel.h"

#if XWIDGET_ON && XTABLEWIDGET_ON

/* ==================== 类定义 ==================== */
/* 无新虚槽：只覆写基类的 EXAbstractItemModel_Sort（槽内回落父类口径
 * ——即 Qt 的「基类空实现」——用 XClass_Parent(XAbstractItemModel,
 * EXAbstractItemModel_Sort, void(*)(XAbstractItemModel*, int, int))）。 */
XCLASS_DEFINE_BEGING(XStandardItemModel)
XCLASS_DEFINE_EXTEND_END(XStandardItemModel, XAbstractItemModel)

/**
 * @brief      标准条目模型对象（XAbstractItemModel 派生；无自有字段）。
 * @details    排序行为承载在类虚表（EXAbstractItemModel_Sort 覆写），
 *             数据承载全在基类字段 ⇒ 结构与裸基类逐字节同形。
 */
typedef struct XStandardItemModel
{
    XAbstractItemModel m_base; /**< 基类成员；必须是第一个。 */
} XStandardItemModel;

/* ==================== 生命周期 ==================== */

/** @brief 初始化标准模型类虚函数表（覆写 EXAbstractItemModel_Sort）。
 *  @return 共享虚函数表指针。 */
XVtable* XStandardItemModel_class_init(void);
/** @brief 初始化空标准模型（0 行 0 列）。
 *  @param self 目标模型；不可为 NULL。 */
void XStandardItemModel_init(XStandardItemModel* self);
/** @brief 使用指定内存类型创建标准模型。
 *  @param memory 内存类型。 @return 新建对象；失败 NULL。 */
XStandardItemModel* XStandardItemModel_create_ex(XMemoryType memory);
#define XStandardItemModel_create() \
    XStandardItemModel_create_ex(XCLASS_DEFAULT_MEMORY_TYPE)

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XSTANDARDITEMMODEL_H */
