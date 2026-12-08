/******************************************************************************
 * @file       XGraphicsWidget.c
 * @brief      XGraphicsWidget 图形控件基类实现（对标 Qt 6.8 QGraphicsWidget）。
 * @details    纯新文件派生自 XGraphicsItem，类身份/继承链经 XVTABLE 登记；
 *              不修改 XGraphicsItem.h / XGraphicsItem.c。构造走 XGraphicsItem_init
 *              + 覆写虚表，析构经 XClass_Deinit_Parent(XGraphicsItem, ...) 让
 *              图形项基类完成场景注销/父链摘除/子项级联删除。
 * @author     XinYueC 团队
 ******************************************************************************/
#include "XGuiConfig.h"
#if XGUI_ON

#include "XGraphicsWidget.h"

#if XPAINTER_PATH_ON

#include "XMemory.h"

/* ==================== 生命周期 ==================== */

XVtable* XGraphicsWidget_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XGraphicsWidget)
    XVTABLE_INHERIT_XCLASS(XGraphicsItem);
    /* 本层无新虚槽、无自有资源 → 不覆写任何虚函数。继承链登记靠上面
     * 的 XVTABLE_INHERIT_XCLASS(XGraphicsItem)：XObject_inherits/
     * XObject_isA_class 会沿 m_parent 逐级命中 "XGraphicsWidget" 与
     * "XGraphicsItem"/"XObject"（Qt 6.8 QGraphicsWidget 元对象在链上同义）。 */
    return XVTABLE_DEFAULT;
}

void XGraphicsWidget_init(XGraphicsWidget* self)
{
    if (!self) return;
    /* AGENTS.md 铁律：全字段显式清零（MSVC /RTC1 栈垃圾防线）。 */
    XMemset(self, 0, sizeof(*self));
    XGraphicsItem_init(&self->m_base);
    XClassSetVtable(self, XGraphicsWidget);
    /* QGraphicsLayoutItem 无效尺寸口径：-1 表示未设置。 */
    XSizeF_init(&self->m_preferredSize, -1.0f, -1.0f);
    XSizeF_init(&self->m_minimumSize, -1.0f, -1.0f);
    XSizeF_init(&self->m_maximumSize, -1.0f, -1.0f);
}

XGraphicsWidget* XGraphicsWidget_create_ex(XMemoryType memory)
{
    XGraphicsWidget* self =
        (XGraphicsWidget*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XGraphicsWidget_init(self);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 尺寸提示 ==================== */

XSizeF XGraphicsWidget_preferredSize(const XGraphicsWidget* self)
{
    if (!self) { XSizeF s; XSizeF_init(&s, -1.0f, -1.0f); return s; }
    return self->m_preferredSize;
}

void XGraphicsWidget_setPreferredSize(XGraphicsWidget* self, const XSizeF* size)
{
    if (!self || !size) return;
    self->m_preferredSize = *size;
}

XSizeF XGraphicsWidget_minimumSize(const XGraphicsWidget* self)
{
    if (!self) { XSizeF s; XSizeF_init(&s, -1.0f, -1.0f); return s; }
    return self->m_minimumSize;
}

void XGraphicsWidget_setMinimumSize(XGraphicsWidget* self, const XSizeF* size)
{
    if (!self || !size) return;
    self->m_minimumSize = *size;
}

XSizeF XGraphicsWidget_maximumSize(const XGraphicsWidget* self)
{
    if (!self) { XSizeF s; XSizeF_init(&s, -1.0f, -1.0f); return s; }
    return self->m_maximumSize;
}

void XGraphicsWidget_setMaximumSize(XGraphicsWidget* self, const XSizeF* size)
{
    if (!self || !size) return;
    self->m_maximumSize = *size;
}

#endif /* XPAINTER_PATH_ON */
#endif /* XGUI_ON */
