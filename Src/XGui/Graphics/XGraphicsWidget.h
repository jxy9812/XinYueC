/******************************************************************************
 * @file       XGraphicsWidget.h
 * @brief      XGraphicsWidget 图形控件基类（对标 Qt 6.8 QGraphicsWidget）。
 * @details    Qt 侧真实继承链（Qt 6.8.3 头文件逐行核实）：
 *              - QGraphicsProxyWidget : public QGraphicsWidget
 *                （qgraphicsproxywidget.h:16）；
 *              - QGraphicsWidget : public QGraphicsObject,
 *                public QGraphicsLayoutItem（qgraphicswidget.h:31）；
 *              - QGraphicsObject : public QObject, public QGraphicsItem
 *                （qgraphicsitem.h:485）；
 *              即 QGraphicsProxyWidget 的图形项能力经
 *              QGraphicsWidget → QGraphicsObject → QGraphicsItem 继承而来，
 *              QObject 对象能力则经 QGraphicsObject → QObject 继承。
 *              X 侧有界对应（**不声称逐位等价**）：X 的对象模型是
 *              XClass/XObject 单继承，没有 C++ 多继承，也没有独立的
 *              QGraphicsLayoutItem 布局项抽象（XGui 的布局契约落在
 *              XLayout/XWidget 一侧）。故本层以「XObject 单继承 +
 *              组合承载布局项语义」提供与 QGraphicsWidget 同位置的
 *              图形控件基类：XGraphicsWidget : XGraphicsItem（图形项
 *              路径继承，XGraphicsItem 本身已是 XObject 派生），并把
 *              QGraphicsLayoutItem 的面积/尺寸提示语义以
 *              m_preferredSize/m_minimumSize/m_maximumSize 三个值成员
 *              承载（同一进程内 XGraphicsItem 仍保有 XObject 身份，
 *              因此「是 XObject」的查询链天然成立）。
 *              本层不触碰 XGraphicsItem.h：纯新文件派生，派生类用
 *              XCLASS_DEFINE_EXTEND_END(派生类, XGraphicsWidget) 从本类槽位续号。
 * @note       对齐依据：/opt/Qt/6.8.3/gcc_64/include/QtWidgets/
 *              qgraphicsproxywidget.h:16、qgraphicswidget.h:31、
 *              qgraphicsitem.h:485。无 Qt/Win32/POSIX 依赖。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XGRAPHICSWIDGET_H
#define XGRAPHICSWIDGET_H

#ifdef __cplusplus
extern "C" {
#endif

#if XGUI_ON

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XGraphicsItem.h"
#include "XGeometry.h"

#if XPAINTER_PATH_ON

/* ==================== 虚函数表（新增槽位自 XGraphicsItem 之后追加） ==================== */

/**
 * @brief XGraphicsWidget 虚函数表枚举。
 * @details 继承 XGraphicsItem 的全部槽位（几何/绘制/命中/事件/itemChange），
 *          本层不新增虚槽——QGraphicsWidget 在 Qt 侧主要的虚函数
 *          （setGeometry/paint/type）在本映射里由 XGraphicsItem 已提供的
 *          Paint/BoundingRect/事件槽承载，子类按需要覆写即可。槽位枚举留
 *          一行占位以固定「本类有独立虚表」这一事实；类身份/继承链由
 *          class_init 的 XVTABLE_INHERIT_XCLASS(XGraphicsItem) 登记，供
 *          XObject_inherits / XObject_isA_class 查询（对齐 Qt 的
 *          qgraphicswidget 元对象在继承链上的位置）。
 */
XCLASS_DEFINE_BEGING(XGraphicsWidget)
XCLASS_DEFINE_EXTEND_END(XGraphicsWidget, XGraphicsItem)

/**
 * @brief      XGraphicsWidget 图形控件对象。
 * @details    m_base 是第一个成员，可向上转换为 XGraphicsItem/XObject。
 *              三个尺寸成员对应 QGraphicsLayoutItem 的
 *              preferredSize()/minimumSize()/maximumSize()（值语义，
 *              缺省 -1 表示「未设置/沿用图元包围盒」，与 Qt 的
 *              QGraphicsLayoutItem 无效尺寸口径一致）；Qt 侧这些是
 *              QGraphicsLayoutItem 的虚函数，X 侧以组合字段承载，
 *              故本层是「有界对应」而非逐位等价。
 * @warning    结构体新增字段一律**尾部追加**（AGENTS.md 位置初始化器
 *              铁律；本结构 init 全字段显式清零）。
 */
typedef struct XGraphicsWidget
{
    XGraphicsItem m_base;      /**< 基类图形项；必须是第一个。 */
    XSizeF        m_preferredSize; /**< 首选尺寸（QGraphicsLayoutItem::preferredSize）。 */
    XSizeF        m_minimumSize;   /**< 最小尺寸。 */
    XSizeF        m_maximumSize;   /**< 最大尺寸。 */
} XGraphicsWidget;

/** @brief 初始化 XGraphicsWidget 类共享虚函数表并返回表指针。 */
XVtable* XGraphicsWidget_class_init(void);

/**
 * @brief 初始化 XGraphicsWidget（栈对象；对标 QGraphicsWidget 构造）。
 * @param self 目标对象；不可为 NULL，且必须尚未初始化。
 */
void XGraphicsWidget_init(XGraphicsWidget* self);

#define XGraphicsWidget_create() \
    XGraphicsWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE)

/** @brief 以指定内存类型创建图形控件；失败返回 NULL，调用方用 XClassDelete 释放。 */
XGraphicsWidget* XGraphicsWidget_create_ex(XMemoryType memory);

/* ==================== 尺寸提示（QGraphicsLayoutItem 有界映射） ==================== */

/** @brief 取首选尺寸（缺省 (-1,-1) = 未设置）。 */
XSizeF XGraphicsWidget_preferredSize(const XGraphicsWidget* self);
/** @brief 设置首选尺寸；对标 QGraphicsLayoutItem::setPreferredSize。 */
void XGraphicsWidget_setPreferredSize(XGraphicsWidget* self, const XSizeF* size);
/** @brief 取最小尺寸（缺省 (-1,-1) = 未设置）。 */
XSizeF XGraphicsWidget_minimumSize(const XGraphicsWidget* self);
/** @brief 设置最小尺寸；对标 QGraphicsLayoutItem::setMinimumSize。 */
void XGraphicsWidget_setMinimumSize(XGraphicsWidget* self, const XSizeF* size);
/** @brief 取最大尺寸（缺省 (-1,-1) = 未设置）。 */
XSizeF XGraphicsWidget_maximumSize(const XGraphicsWidget* self);
/** @brief 设置最大尺寸；对标 QGraphicsLayoutItem::setMaximumSize。 */
void XGraphicsWidget_setMaximumSize(XGraphicsWidget* self, const XSizeF* size);

#endif /* XPAINTER_PATH_ON */
#endif /* XGUI_ON */
#ifdef __cplusplus
}
#endif
#endif /* XGRAPHICSWIDGET_H */
