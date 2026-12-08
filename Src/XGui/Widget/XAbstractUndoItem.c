/**
 * @file       XAbstractUndoItem.c
 * @brief      命令式撤销项抽象基类实现（对标 Qt 6.8.3 QAbstractUndoItem）。
 * @details    「纯虚」落法：基类 class_init 只继承 XObject 槽位、追加两个
 *             槽位容量，但**不注册** Undo/Redo 缺省实现 ⇒ 两槽为 NULL；
 *             具体派生条目在自己的 class_init 里 XVTABLE_INHERIT_XCLASS
 *             (XAbstractUndoItem) 后 XVTABLE_OVERLOAD_DEFAULT 两槽，
 *             对外入口 XAbstractUndoItem_undo/redo 查槽分派即命中派生实现。
 * @author     XinYueC 团队
 ******************************************************************************/
#if XGUI_ON

#include "XAbstractUndoItem.h"
#include "XMemory.h"
#include "XClass.h"
#include "XObject.h"
#include "XGuiConfig.h"

#if XTEXTDOCUMENT_ON

/* ==================== 生命周期 ==================== */

/** @brief 析构：本类无自有资源，仅透传 XObject 析构（含子对象释放）。 */
static void VXAbstractUndoItem_deinit(XAbstractUndoItem* self)
{
    if (!self) return;
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

XVtable* XAbstractUndoItem_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XAbstractUndoItem)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXAbstractUndoItem_deinit);
    /* 两个纯虚槽 EXAbstractUndoItem_Undo / EXAbstractUndoItem_Redo
     * **故意不注册缺省实现** —— XVTABLE_INIT_DEFAULT 的静态槽位数组
     * 已零初始化 ⇒ 两槽为 NULL（即 C 侧的「纯虚」）。派生类必须覆盖，
     * 否则 isAbstract 返回 true、undo/redo 安全空转。 */
    return XVTABLE_DEFAULT;
}

void XAbstractUndoItem_init(XAbstractUndoItem* self)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XObject_init(&self->m_base);
    XClassSetVtable(self, XAbstractUndoItem);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
}

XAbstractUndoItem* XAbstractUndoItem_create_ex(XMemoryType memory)
{
    XAbstractUndoItem* self =
        (XAbstractUndoItem*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XAbstractUndoItem_init(self);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 纯虚入口（虚槽分派） ==================== */

void XAbstractUndoItem_undo(XAbstractUndoItem* self)
{
    XAbstractUndoItem_Func fn;
    if (!self || !XClassGetVtable(self)) return;
    fn = (XAbstractUndoItem_Func)XClassGetVirtualFunc(
        self, EXAbstractUndoItem_Undo, void*);
    if (!fn) return; /* 抽象态：无实现，安全空转（不假执行）。 */
    fn(self);
}

void XAbstractUndoItem_redo(XAbstractUndoItem* self)
{
    XAbstractUndoItem_Func fn;
    if (!self || !XClassGetVtable(self)) return;
    fn = (XAbstractUndoItem_Func)XClassGetVirtualFunc(
        self, EXAbstractUndoItem_Redo, void*);
    if (!fn) return;
    fn(self);
}

bool XAbstractUndoItem_isAbstract(const XAbstractUndoItem* self)
{
    if (!self || !XClassGetVtable(self)) return true;
    return XClassGetVirtualFunc(self, EXAbstractUndoItem_Undo, void*) == NULL ||
           XClassGetVirtualFunc(self, EXAbstractUndoItem_Redo, void*) == NULL;
}

#endif /* XTEXTDOCUMENT_ON */

#endif /* XGUI_ON */
