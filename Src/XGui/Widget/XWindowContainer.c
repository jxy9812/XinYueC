/******************************************************************************
 * @file       XWindowContainer.c
 * @brief      XWindowContainer 原生窗口嵌入容器实现。
 * @details    真派生 XWidget，持有被嵌入 XWindow 所有权；构造经
 *              XWidget_init(parent, flags) 挂入控件树，析构经
 *              XClass_Deinit_Parent(XWidget, ...) 让控件基类摘父链/级联子控件，
 *              本层先释放持有的窗口。无渲染管线接入（按任务书有界）。
 * @author     XinYueC 团队
 ******************************************************************************/
#include "XGuiConfig.h"
#if XGUI_ON

#include "XWindowContainer.h"

#if XWIDGET_ON && XWINDOW_ON

#include "XClass.h"
#include "XMemory.h"

/* ==================== 生命周期 ==================== */

static void VXWindowContainer_deinit(XWindowContainer* self);

XVtable* XWindowContainer_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XWindowContainer)
    XVTABLE_INHERIT_XCLASS(XWidget);
    /* 覆写 Deinit：先释放本层持有的窗口，再交 XWidget 基类清理。 */
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXWindowContainer_deinit);
    return XVTABLE_DEFAULT;
}

void XWindowContainer_init(XWindowContainer* self, XWidget* parent,
                           XWidgetFlags flags, XWindow* window)
{
    if (!self) return;
    /* AGENTS.md 铁律：全字段显式清零（MSVC /RTC1 栈垃圾防线）。 */
    XMemset(self, 0, sizeof(*self));
    XWidget_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XWindowContainer);
    self->m_window = window;
    self->m_ownsWindow = true;
}

XWindowContainer* XWindowContainer_create_ex(XMemoryType memory,
                                             XWidget* parent,
                                             XWidgetFlags flags,
                                             XWindow* window)
{
    XWindowContainer* self =
        (XWindowContainer*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XWindowContainer_init(self, parent, flags, window);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 公开 API ==================== */

XWindow* XWindowContainer_window(const XWindowContainer* self)
{
    return self ? self->m_window : NULL;
}

void XWindowContainer_setWindow(XWindowContainer* self, XWindow* window)
{
    if (!self || self->m_window == window) return;
    if (self->m_window && self->m_ownsWindow)
        XClassDelete((XClass*)self->m_window);
    self->m_window = window;
}

/* ==================== Deinit ==================== */

static void VXWindowContainer_deinit(XWindowContainer* self)
{
    if (!self) return;
    if (self->m_window && self->m_ownsWindow) {
        XWindow* win = self->m_window;
        self->m_window = NULL;
        XClassDelete((XClass*)win);
    }
    XClass_Deinit_Parent(XWidget, (XWidget*)self);
}

#endif /* XWIDGET_ON && XWINDOW_ON */
#endif /* XGUI_ON */
