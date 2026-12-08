/******************************************************************************
 * @file       XGraphicsProxyWidget.h
 * @brief      XGraphicsProxyWidget 场景图控件代理（对标 Qt 6.8 QGraphicsProxyWidget）。
 * @details    Qt 6.8 继承链（头文件核实）：
 *              QGraphicsProxyWidget : QGraphicsWidget : QGraphicsObject :
 *              (QObject, QGraphicsItem)。X 侧对应：
 *              XGraphicsProxyWidget : XGraphicsWidget : XGraphicsItem(XObject)。
 *              本代理持有被嵌入的 XWidget*（真所有权：setWidget 接管旧对象
 *              的释放、析构级联删被代理控件），并在被嵌入控件上回写一条
 *              「代理回指」动态属性（XObject 动态属性 + XVariant ptr），
 *              供 XWidget_graphicsProxyWidget() 从控件侧回读到非空代理——
 *              对应 Qt qwidget.cpp:12489-12496 从 d->extra->proxyWidget
 *              回读的语义。
 *              不要求接入完整场景渲染管线；对象关系/所有权/查询语义
 *              真实可测（创建/持有/回读/释放可观察）。
 * @note       对齐依据：qgraphicsproxywidget.h:16（继承）、qwidget.cpp:
 *              12489-12496（proxyWidget 回读）、qgraphicsproxywidget.cpp
 *              setWidget 的所有权口径。无 Qt/Win32/POSIX 依赖。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XGRAPHICSPROXYWIDGET_H
#define XGRAPHICSPROXYWIDGET_H

#ifdef __cplusplus
extern "C" {
#endif

#if XGUI_ON

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XGraphicsWidget.h"

#if XPAINTER_PATH_ON

#include "XWidget.h"          /* 被代理控件 XWidget*（完整类型，需读几何）。 */

/* ==================== 虚函数表 ==================== */

/** @brief XGraphicsProxyWidget 虚表枚举（继承 XGraphicsWidget 全部槽位）。 */
XCLASS_DEFINE_BEGING(XGraphicsProxyWidget)
XCLASS_DEFINE_EXTEND_END(XGraphicsProxyWidget, XGraphicsWidget)

/**
 * @brief      XGraphicsProxyWidget 代理对象。
 * @details    m_base 是第一个成员，可向上转换为 XGraphicsWidget/
 *              XGraphicsItem/XObject。m_widget 是被嵌入的控件（本对象
 *              拥有；NULL 表示尚未嵌入）。m_ownsWidget 保留所有权开关，
 *              供未来「仅观察不接管」的扩展使用（当前 setWidget 恒真）。
 * @warning    结构体新增字段一律尾部追加（AGENTS.md 位置初始化器铁律）。
 */
typedef struct XGraphicsProxyWidget
{
    XGraphicsWidget m_base;      /**< 基类图形控件；必须是第一个。 */
    XWidget*        m_widget;    /**< 被代理控件（拥有；NULL=无）。 */
    bool            m_ownsWidget;/**< 析构时是否删除 m_widget（当前恒 true）。 */
    uint8_t         m_reserved[7];
} XGraphicsProxyWidget;

/** @brief 初始化代理类共享虚表并返回表指针。 */
XVtable* XGraphicsProxyWidget_class_init(void);

#define XGraphicsProxyWidget_create() \
    XGraphicsProxyWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE)

/** @brief 以指定内存类型创建代理；失败返回 NULL，调用方用 XClassDelete 释放。 */
XGraphicsProxyWidget* XGraphicsProxyWidget_create_ex(XMemoryType memory);

/**
 * @brief      设置被代理控件（对标 QGraphicsProxyWidget::setWidget）。
 * @details    同值早退；换装时先摘旧控件的代理回指，按所有权释放旧控件，
 *              再挂载新控件并写入回指。新控件为 NULL 等价于摘除。
 * @param      self  代理对象；不可为 NULL。
 * @param      widget 被嵌入控件（借用指针传入，所有权转移给本代理）。
 */
void XGraphicsProxyWidget_setWidget(XGraphicsProxyWidget* self, XWidget* widget);

/** @brief 取被代理控件（对标 QGraphicsProxyWidget::widget；无则 NULL）。 */
XWidget* XGraphicsProxyWidget_widget(const XGraphicsProxyWidget* self);

/**
 * @brief      控件析构反通知：清掉本代理对该控件的悬空引用。
 * @details    经 XWidget 析构钩子调用；只清代理侧 m_widget，不回写控件
 *              （控件正在析构），不删除控件（避免递归）。代理析构路径
 *              不走本入口（它自己先清回指再删控件）。
 * @param      self   代理对象；可为 NULL。
 * @param      widget 正在析构的控件；与 m_widget 不符时忽略。
 */
void XGraphicsProxyWidget_widgetDestroyed(XGraphicsProxyWidget* self,
                                          XWidget* widget);

#endif /* XPAINTER_PATH_ON */
#endif /* XGUI_ON */
#ifdef __cplusplus
}
#endif
#endif /* XGRAPHICSPROXYWIDGET_H */
