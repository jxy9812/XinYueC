/******************************************************************************
 * @file       XWindowContainer.h
 * @brief      XWindowContainer 原生窗口嵌入容器（对标 Qt 6.8 QWindowContainer）。
 * @details    Qt 侧继承链（Qt 6.8 源码 qwindowcontainer.cpp:182-197）：
 *              QWindowContainer : public QWidget；createWindowContainer(window,
 *              parent, flags) 若 window 本身就是一个 QWidgetWindow（即有
 *              归属 QWidget），直接返回那个 QWidget；否则 new 一个
 *              QWindowContainer 把 window 嵌入。
 *              X 侧同构：XWindowContainer : XWidget（真派生，
 *              XCLASS_DEFINE_EXTEND_END(XWindowContainer, XWidget)），持有
 *              被嵌入的 XWindow*（真所有权：析构释放它），作为 XWidget 子控件
 *              参与对象树；提供 window() 回读。
 *              不要求接入完整窗口嵌入渲染管线；对象关系/所有权/查询语义
 *              真实可测（创建/持有/回读/父子/释放可观察）。
 * @note       对齐依据：qwindowcontainer.cpp:182-197（createWindowContainer
 *              返回原 widget 或 new 容器分支）、QWindowContainer : QWidget。
 *              无 Qt/Win32/POSIX 依赖。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XWINDOWCONTAINER_H
#define XWINDOWCONTAINER_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XWidget.h"

#if XWIDGET_ON && XWINDOW_ON

/* ==================== 虚函数表 ==================== */

/** @brief XWindowContainer 虚表枚举（继承 XWidget 全部槽位，本层不新增虚槽）。 */
XCLASS_DEFINE_BEGING(XWindowContainer)
XCLASS_DEFINE_EXTEND_END(XWindowContainer, XWidget)

/**
 * @brief      XWindowContainer 窗口嵌入容器对象。
 * @details    m_base 是第一个成员，可向上转换为 XWidget/XObject。
 *              m_window 是被嵌入的原生窗口（本对象拥有；NULL=无）。
 * @warning    结构体新增字段一律尾部追加（AGENTS.md 位置初始化器铁律）。
 */
typedef struct XWindowContainer
{
    XWidget  m_base;      /**< 基类控件；必须是第一个。 */
    XWindow* m_window;    /**< 被嵌入的窗口（拥有；NULL=无）。 */
    bool     m_ownsWindow;/**< 析构时是否释放 m_window（当前恒 true）。 */
    uint8_t  m_reserved[7];
} XWindowContainer;

/** @brief 初始化容器类共享虚表并返回表指针。 */
XVtable* XWindowContainer_class_init(void);

/**
 * @brief      初始化容器（栈对象）。
 * @param      self   目标对象；不可为 NULL，且必须尚未初始化。
 * @param      parent 宿主控件借用指针；可为 NULL（不取得所有权）。
 * @param      flags  窗口标志（作为子控件通常传 0）。
 * @param      window 被嵌入的窗口（借用传入，所有权转移给本容器）；可 NULL。
 */
void XWindowContainer_init(XWindowContainer* self, XWidget* parent,
                           XWidgetFlags flags, XWindow* window);

#define XWindowContainer_create(parent, flags, window) \
    XWindowContainer_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags), (window))

/** @brief 以指定内存类型创建容器；失败返回 NULL，调用方用 XClassDelete 释放。 */
XWindowContainer* XWindowContainer_create_ex(XMemoryType memory,
                                             XWidget* parent,
                                             XWidgetFlags flags,
                                             XWindow* window);

/** @brief 取被嵌入窗口（对标 QWindowContainer::window；无则 NULL）。 */
XWindow* XWindowContainer_window(const XWindowContainer* self);

/**
 * @brief      替换被嵌入窗口；同值早退，换装释放旧窗口（对标容器换嵌）。
 * @param      self   容器对象；不可为 NULL。
 * @param      window 新窗口（所有权转移给本容器）；NULL=仅摘除。
 */
void XWindowContainer_setWindow(XWindowContainer* self, XWindow* window);

#ifdef __cplusplus
}
#endif
#endif /* XWIDGET_ON && XWINDOW_ON */
#endif /* XGUI_ON */
#endif /* XWINDOWCONTAINER_H */
