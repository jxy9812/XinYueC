/**
 * @file       XPlatformMenuBar.c
 * @brief      XPlatformMenuBar 平台菜单栏后端实现（对标 Qt 6.8 QPlatformMenuBar : QObject）。
 * @details    真持有 XPlatformMenu 子菜单列表，由 XMenuBar 在增删菜单时同步；
 *             不参与 X 自绘。析构级联释放子菜单。
 * @author     XinYueC 团队
 */
#if XGUI_ON

#include "XPlatformMenuBar.h"

#include "XMemory.h"
#include "XVector.h"
#include "XObject.h"
#include "XPlatformMenu.h"

#if XWIDGET_ON && XMENU_ON && XMENUBAR_ON

/* ==================== 存活登记表（同 XPlatformMenu 口径） ==================== */
#define XPLAT_MENUBAR_LIVE_CAP 128
static XPlatformMenuBar* xplat_menubar_live[XPLAT_MENUBAR_LIVE_CAP];

static void xplat_menubar_live_add(XPlatformMenuBar* p)
{
    size_t i;
    for (i = 0; i < XPLAT_MENUBAR_LIVE_CAP; ++i) {
        if (!xplat_menubar_live[i]) {
            xplat_menubar_live[i] = p;
            return;
        }
    }
}

static void xplat_menubar_live_remove(XPlatformMenuBar* p)
{
    size_t i;
    for (i = 0; i < XPLAT_MENUBAR_LIVE_CAP; ++i) {
        if (xplat_menubar_live[i] == p) {
            xplat_menubar_live[i] = NULL;
            return;
        }
    }
}

bool XPlatformMenuBar_isLive(const XPlatformMenuBar* p)
{
    size_t i;
    if (!p)
        return false;
    for (i = 0; i < XPLAT_MENUBAR_LIVE_CAP; ++i) {
        if (xplat_menubar_live[i] == p)
            return true;
    }
    return false;
}

/* ==================== 生命周期 ==================== */

static void VXPlatformMenuBar_deinit(XPlatformMenuBar* self)
{
    if (!self)
        return;
    xplat_menubar_live_remove(self);
    if (self->m_menus) {
        int64_t i;
        int64_t n = XVector_size_base((const XContainer*)self->m_menus);
        for (i = 0; i < n; ++i) {
            XPlatformMenu** pp =
                (XPlatformMenu**)XVector_at_base(self->m_menus, i);
            if (pp && *pp)
                XClassDelete((XClass*)*pp);
        }
        XClassDelete((XClass*)self->m_menus);
        self->m_menus = NULL;
    }
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

XVtable* XPlatformMenuBar_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XPlatformMenuBar)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXPlatformMenuBar_deinit);
    return XVTABLE_DEFAULT;
}

void XPlatformMenuBar_init(XPlatformMenuBar* self, XObject* parent)
{
    if (!self)
        return;
    XMemset(self, 0, sizeof(*self));
    XObject_init(&self->m_base);
    if (parent)
        XObject_setParent((XObject*)self, parent);
    XClassSetVtable(self, XPlatformMenuBar);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    self->m_menus = XVector_Create(XPlatformMenu*);
    xplat_menubar_live_add(self);
}

XPlatformMenuBar* XPlatformMenuBar_create_ex(XMemoryType memory,
                                             XObject* parent)
{
    XPlatformMenuBar* self =
        (XPlatformMenuBar*)XMemory_malloc(sizeof(*self), memory);
    if (!self)
        return NULL;
    XPlatformMenuBar_init(self, parent);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 子菜单容器 ==================== */

XPlatformMenu* XPlatformMenuBar_createMenu(XPlatformMenuBar* self)
{
    XPlatformMenu* menu;
    if (!self || !self->m_menus)
        return NULL;
    menu = XPlatformMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                   (XObject*)self);
    if (!menu)
        return NULL;
    XPlatformMenuBar_appendMenu(self, menu);
    return menu;
}

void XPlatformMenuBar_appendMenu(XPlatformMenuBar* self, XPlatformMenu* menu)
{
    if (!self || !self->m_menus || !menu)
        return;
    XVector_push_back_1_base(self->m_menus, &menu);
}

void XPlatformMenuBar_insertMenu(XPlatformMenuBar* self,
                                 XPlatformMenu* before, XPlatformMenu* menu)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_menus || !menu)
        return;
    n = XVector_size_base((const XContainer*)self->m_menus);
    for (i = 0; i < n; ++i) {
        XPlatformMenu** pp =
            (XPlatformMenu**)XVector_at_base(self->m_menus, i);
        if (pp && *pp == before) {
            XVector_insert_1_base(self->m_menus, (int)i, &menu, 1);
            return;
        }
    }
    XVector_push_back_1_base(self->m_menus, &menu);
}

void XPlatformMenuBar_removeMenu(XPlatformMenuBar* self, XPlatformMenu* menu)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_menus || !menu)
        return;
    n = XVector_size_base((const XContainer*)self->m_menus);
    for (i = 0; i < n; ++i) {
        XPlatformMenu** pp =
            (XPlatformMenu**)XVector_at_base(self->m_menus, i);
        if (pp && *pp == menu) {
            XVector_remove_base((XContainer*)self->m_menus, i, 1);
            return;
        }
    }
}

void XPlatformMenuBar_clearMenus(XPlatformMenuBar* self)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_menus)
        return;
    n = XVector_size_base((const XContainer*)self->m_menus);
    for (i = 0; i < n; ++i) {
        XPlatformMenu** pp =
            (XPlatformMenu**)XVector_at_base(self->m_menus, i);
        if (pp && *pp)
            XClassDelete((XClass*)*pp);
    }
    XVector_clear_base((XContainer*)self->m_menus);
}

size_t XPlatformMenuBar_menuCount(const XPlatformMenuBar* self)
{
    if (!self || !self->m_menus)
        return 0;
    return (size_t)XVector_size_base((const XContainer*)self->m_menus);
}

XPlatformMenu* XPlatformMenuBar_menuAt(const XPlatformMenuBar* self,
                                       size_t index)
{
    XPlatformMenu** pp;
    if (!self || !self->m_menus)
        return NULL;
    pp = (XPlatformMenu**)XVector_at_base((const XContainer*)self->m_menus,
                                          (int64_t)index);
    return pp ? *pp : NULL;
}

#endif /* XWIDGET_ON && XMENU_ON && XMENUBAR_ON */

#endif /* XGUI_ON */
