/**
 * @file       XPlatformMenu.c
 * @brief      XPlatformMenu / XPlatformMenuItem 平台菜单后端实现。
 * @details    对标 Qt 6.8 QPlatformMenu / QPlatformMenuItem（均 : QObject）。
 *             真持有条目（文本/可见性/分隔条/启用/来源 tag/子菜单），由 XMenu
 *             在动作变化时经 syncFromMenu 同步；不参与 X 自绘。
 * @author     XinYueC 团队
 */
#if XGUI_ON

#include "XPlatformMenu.h"

#include "XMemory.h"
#include "XAction.h"
#include "XString.h"
#include "XVector.h"
#include "XObject.h"

#if XWIDGET_ON && XMENU_ON

/* ==================== 存活登记表（安全鉴别不透明句柄） ====================
 * XMenu_setPlatformMenu 的公共签名对标 Qt 为 void*（历史调用方传任意
 * 不透明值）。本表只做**地址比对**鉴别本模块创建的真实对象，绝不解引用
 * 入参——野指针/任意整数句柄均安全。静态数组不经框架分配器，不产生
 * 回归门禁的分配计数增长。并发约束：与 GUI 对象同线程访问。 */
#define XPLAT_MENU_LIVE_CAP 256
static XPlatformMenu* xplat_menu_live[XPLAT_MENU_LIVE_CAP];

static void xplat_menu_live_add(XPlatformMenu* p)
{
    size_t i;
    for (i = 0; i < XPLAT_MENU_LIVE_CAP; ++i) {
        if (!xplat_menu_live[i]) {
            xplat_menu_live[i] = p;
            return;
        }
    }
}

static void xplat_menu_live_remove(XPlatformMenu* p)
{
    size_t i;
    for (i = 0; i < XPLAT_MENU_LIVE_CAP; ++i) {
        if (xplat_menu_live[i] == p) {
            xplat_menu_live[i] = NULL;
            return;
        }
    }
}

bool XPlatformMenu_isLive(const XPlatformMenu* p)
{
    size_t i;
    if (!p)
        return false;
    for (i = 0; i < XPLAT_MENU_LIVE_CAP; ++i) {
        if (xplat_menu_live[i] == p)
            return true;
    }
    return false;
}

/* ==================== XPlatformMenuItem 生命周期 ==================== */

static void VXPlatformMenuItem_deinit(XPlatformMenuItem* self)
{
    if (!self)
        return;
    if (self->m_text) {
        XClassDelete((XClass*)self->m_text);
        self->m_text = NULL;
    }
    if (self->m_shortcutText) {
        XClassDelete((XClass*)self->m_shortcutText);
        self->m_shortcutText = NULL;
    }
    self->m_tag = NULL;
    self->m_subMenu = NULL;
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

XVtable* XPlatformMenuItem_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XPlatformMenuItem)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXPlatformMenuItem_deinit);
    return XVTABLE_DEFAULT;
}

void XPlatformMenuItem_init(XPlatformMenuItem* self, XObject* parent)
{
    if (!self)
        return;
    XMemset(self, 0, sizeof(*self));
    XObject_init(&self->m_base);
    if (parent)
        XObject_setParent((XObject*)self, parent);
    XClassSetVtable(self, XPlatformMenuItem);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    self->m_visible = true;
    self->m_enabled = true;
    self->m_separator = false;
    self->m_text = NULL;
    self->m_shortcutText = NULL;
    self->m_tag = NULL;
    self->m_subMenu = NULL;
}

XPlatformMenuItem* XPlatformMenuItem_create_ex(XMemoryType memory,
                                                XObject* parent)
{
    XPlatformMenuItem* self =
        (XPlatformMenuItem*)XMemory_malloc(sizeof(*self), memory);
    if (!self)
        return NULL;
    XPlatformMenuItem_init(self, parent);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== XPlatformMenu 生命周期 ==================== */

static void VXPlatformMenu_deinit(XPlatformMenu* self)
{
    if (!self)
        return;
    xplat_menu_live_remove(self);
    /* 菜单项由本对象拥有：逐条释放（对标 QPlatformMenu 析构释放其
     * createMenuItem 产物）。子表先清后置 NULL，防重入。 */
    if (self->m_items) {
        int64_t i;
        int64_t n = XVector_size_base((const XContainer*)self->m_items);
        for (i = 0; i < n; ++i) {
            XPlatformMenuItem** pp =
                (XPlatformMenuItem**)XVector_at_base(self->m_items, i);
            if (pp && *pp)
                XClassDelete((XClass*)*pp);
        }
        XClassDelete((XClass*)self->m_items);
        self->m_items = NULL;
    }
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

XVtable* XPlatformMenu_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XPlatformMenu)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXPlatformMenu_deinit);
    return XVTABLE_DEFAULT;
}

void XPlatformMenu_init(XPlatformMenu* self, XObject* parent)
{
    if (!self)
        return;
    XMemset(self, 0, sizeof(*self));
    XObject_init(&self->m_base);
    if (parent)
        XObject_setParent((XObject*)self, parent);
    XClassSetVtable(self, XPlatformMenu);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    self->m_items = XVector_Create(XPlatformMenuItem*);
    self->m_visible = true;
    xplat_menu_live_add(self);
}

XPlatformMenu* XPlatformMenu_create_ex(XMemoryType memory, XObject* parent)
{
    XPlatformMenu* self = (XPlatformMenu*)XMemory_malloc(sizeof(*self), memory);
    if (!self)
        return NULL;
    XPlatformMenu_init(self, parent);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 菜单级状态 ==================== */

void XPlatformMenu_setVisible(XPlatformMenu* self, bool visible)
{
    if (self)
        self->m_visible = visible ? true : false;
}

bool XPlatformMenu_isVisible(const XPlatformMenu* self)
{
    return self ? (self->m_visible != 0) : false;
}

/* ==================== 条目容器 ==================== */

void XPlatformMenu_clearItems(XPlatformMenu* self)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_items)
        return;
    /* 条目是对象拥有的子对象：逐个 XClassDelete 真释放（XObject 析构
     * 自动从父 children 自摘），再清容器。只清容器会泄漏对象并让存活表
     * 残留悬垂地址——判活函数只做地址比对，悬垂地址会误判为真对象。 */
    n = XVector_size_base((const XContainer*)self->m_items);
    for (i = 0; i < n; ++i) {
        XPlatformMenuItem** pp =
            (XPlatformMenuItem**)XVector_at_base(self->m_items, i);
        if (pp && *pp)
            XClassDelete((XClass*)*pp);
    }
    XVector_clear_base((XContainer*)self->m_items);
}

XPlatformMenuItem* XPlatformMenu_createItem(XPlatformMenu* self)
{
    XPlatformMenuItem* item;
    if (!self || !self->m_items)
        return NULL;
    item = XPlatformMenuItem_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                       (XObject*)self);
    if (!item)
        return NULL;
    XPlatformMenu_appendItem(self, item);
    return item;
}

void XPlatformMenu_appendItem(XPlatformMenu* self, XPlatformMenuItem* item)
{
    if (!self || !self->m_items || !item)
        return;
    XVector_push_back_1_base(self->m_items, &item);
}

void XPlatformMenu_insertItem(XPlatformMenu* self, XPlatformMenuItem* before,
                              XPlatformMenuItem* item)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_items || !item)
        return;
    n = XVector_size_base((const XContainer*)self->m_items);
    for (i = 0; i < n; ++i) {
        XPlatformMenuItem** pp =
            (XPlatformMenuItem**)XVector_at_base(self->m_items, i);
        if (pp && *pp == before) {
            XVector_insert_1_base(self->m_items, (int)i, &item, 1);
            return;
        }
    }
    XVector_push_back_1_base(self->m_items, &item);
}

void XPlatformMenu_removeItem(XPlatformMenu* self, XPlatformMenuItem* item)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_items || !item)
        return;
    n = XVector_size_base((const XContainer*)self->m_items);
    for (i = 0; i < n; ++i) {
        XPlatformMenuItem** pp =
            (XPlatformMenuItem**)XVector_at_base(self->m_items, i);
        if (pp && *pp == item) {
            XVector_remove_base((XContainer*)self->m_items, i, 1);
            return;
        }
    }
}

size_t XPlatformMenu_itemCount(const XPlatformMenu* self)
{
    if (!self || !self->m_items)
        return 0;
    return (size_t)XVector_size_base((const XContainer*)self->m_items);
}

XPlatformMenuItem* XPlatformMenu_itemAt(const XPlatformMenu* self, size_t index)
{
    XPlatformMenuItem** pp;
    if (!self || !self->m_items)
        return NULL;
    pp = (XPlatformMenuItem**)XVector_at_base(
        (const XContainer*)self->m_items, (int64_t)index);
    return pp ? *pp : NULL;
}

/* ==================== 真同步入口 ==================== */

void XPlatformMenu_syncFromMenu(XPlatformMenu* self, const XVector* actions)
{
    int64_t i;
    int64_t n;

    if (!self)
        return;
    /* 清空旧项：条目以本菜单为 XObject 父，XClassDelete 会从父 children
     * 自摘；这里仅清容器（释放由 XPlatformMenuItem_createItem 的路径完成）。 */
    XPlatformMenu_clearItems(self);
    if (!actions || !self->m_items)
        return;
    n = XVector_size_base((const XContainer*)actions);
    for (i = 0; i < n; ++i) {
        XAction** slot = (XAction**)XVector_at_base(
            (const XContainer*)actions, i);
        XAction* action = slot ? *slot : NULL;
        XPlatformMenuItem* item;
        const XString* text;
        const XString* shortcutText;

        if (!action)
            continue;
        item = XPlatformMenu_createItem(self);
        if (!item)
            continue;
        text = XAction_text_const(action);
        if (text)
            XPlatformMenuItem_setText(item, text);
        /* SP-07⑤：对标 QMenuPrivate::copyActionToPlatformItem 的
         * `item->setShortcut(action->shortcut())`（qmenu.cpp:246-248）——
         * X 动作侧只存快捷键显示文本，原样同步给平台后端。 */
        shortcutText = XAction_shortcutText_const(action);
        if (shortcutText)
            XPlatformMenuItem_setShortcutText(item, shortcutText);
        XPlatformMenuItem_setVisible(item, XAction_isVisible(action));
        XPlatformMenuItem_setSeparator(item, XAction_isSeparator(action));
        XPlatformMenuItem_setEnabled(item, XAction_isEnabled(action));
        XPlatformMenuItem_setTag(item, (void*)action);
    }
}

/* ==================== 条目状态 ==================== */

void XPlatformMenuItem_setText(XPlatformMenuItem* self, const XString* text)
{
    XString* copy;
    if (!self)
        return;
    copy = text ? XString_create_copy(text) : XString_create();
    if (!copy)
        return;
    if (self->m_text)
        XClassDelete((XClass*)self->m_text);
    self->m_text = copy;
}

void XPlatformMenuItem_setText_utf8(XPlatformMenuItem* self, const char* utf8)
{
    XString* copy;
    if (!self)
        return;
    copy = XString_create_utf8(utf8 ? utf8 : "");
    if (!copy)
        return;
    if (self->m_text)
        XClassDelete((XClass*)self->m_text);
    self->m_text = copy;
}

const XString* XPlatformMenuItem_text_const(const XPlatformMenuItem* self)
{
    return self ? self->m_text : NULL;
}

void XPlatformMenuItem_setShortcutText(XPlatformMenuItem* self,
                                       const XString* shortcut)
{
    XString* copy;

    if (!self)
        return;
    /* NULL/空串 = 无快捷键（清理字段），与 XAction_setShortcutText_utf8
     * 的「未设置 = 无快捷键」口径一致。 */
    if (!shortcut || XString_length_base((const XContainer*)shortcut) == 0) {
        if (self->m_shortcutText) {
            XClassDelete((XClass*)self->m_shortcutText);
            self->m_shortcutText = NULL;
        }
        return;
    }
    copy = XString_create_copy(shortcut);
    if (!copy)
        return;
    if (self->m_shortcutText)
        XClassDelete((XClass*)self->m_shortcutText);
    self->m_shortcutText = copy;
}

void XPlatformMenuItem_setShortcutText_utf8(XPlatformMenuItem* self,
                                            const char* utf8)
{
    XString* copy;

    if (!self)
        return;
    if (!utf8 || !utf8[0]) {
        if (self->m_shortcutText) {
            XClassDelete((XClass*)self->m_shortcutText);
            self->m_shortcutText = NULL;
        }
        return;
    }
    copy = XString_create_utf8(utf8);
    if (!copy)
        return;
    if (self->m_shortcutText)
        XClassDelete((XClass*)self->m_shortcutText);
    self->m_shortcutText = copy;
}

const XString* XPlatformMenuItem_shortcutText_const(
    const XPlatformMenuItem* self)
{
    return self ? self->m_shortcutText : NULL;
}

void XPlatformMenuItem_setVisible(XPlatformMenuItem* self, bool visible)
{
    if (self)
        self->m_visible = visible ? true : false;
}

bool XPlatformMenuItem_isVisible(const XPlatformMenuItem* self)
{
    return self ? (self->m_visible != 0) : false;
}

void XPlatformMenuItem_setSeparator(XPlatformMenuItem* self, bool separator)
{
    if (self)
        self->m_separator = separator ? true : false;
}

bool XPlatformMenuItem_isSeparator(const XPlatformMenuItem* self)
{
    return self ? (self->m_separator != 0) : false;
}

void XPlatformMenuItem_setEnabled(XPlatformMenuItem* self, bool enabled)
{
    if (self)
        self->m_enabled = enabled ? true : false;
}

bool XPlatformMenuItem_isEnabled(const XPlatformMenuItem* self)
{
    return self ? (self->m_enabled != 0) : false;
}

void XPlatformMenuItem_setTag(XPlatformMenuItem* self, void* tag)
{
    if (self)
        self->m_tag = tag;
}

void* XPlatformMenuItem_tag(const XPlatformMenuItem* self)
{
    return self ? self->m_tag : NULL;
}

void XPlatformMenuItem_setSubMenu(XPlatformMenuItem* self,
                                  XPlatformMenu* subMenu)
{
    if (self)
        self->m_subMenu = subMenu;
}

XPlatformMenu* XPlatformMenuItem_subMenu(const XPlatformMenuItem* self)
{
    return self ? self->m_subMenu : NULL;
}

#endif /* XWIDGET_ON && XMENU_ON */

#endif /* XGUI_ON */
