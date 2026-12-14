/**
 * @file       XMenu.c
 * @brief      XMenu 弹出菜单实现（对标 Qt 6.8 QMenu）。
 * @details    对齐 QMenu 的动作容器、属性、弹出与信号语义：
 *             - 动作容器：addAction/addMenu/addSeparator/addSection/
 *               clear/isEmpty、actions()/actionAt()/menuAction()；
 *               addMenu/insertMenu 复用子菜单自己的 menuAction（标题联动），
 *               addSection 产物是带文本且 enabled 的分隔条；
 *             - 属性：title、defaultAction、activeAction、separators-
 *               Collapsible（缺省 true，布局期折叠开头/相邻/尾部分隔条）、
 *               toolTipsVisible、tearOffEnabled（撕离把手 + 独立撕离窗，
 *               对标 QTornOffMenu）；
 *             - 弹出：popup(pos[, at]) 以顶层窗口显示并激活（at 是定位锚），
 *               点击条目触发动作后关闭；exec() 阻塞事件循环直至关闭并
 *               返回被选动作；
 *             - 信号：aboutToShow/aboutToHide/triggered(XAction*)/
 *               hovered(XAction*)。
 *             绘制使用固定调色（无 XPalette 主题依赖），键盘支持
 *             Up/Down/Left/Right/Enter/Escape；子菜单条目支持悬停延时
 *             展开/点击展开/Right 展开/Left 收起。本实现只使用 XinYueC
 *             的 XWidget/XAction/XString/XPainter 抽象层，不依赖任何
 *             平台 API。
 */
#if XGUI_ON

#include "XMenu.h"

#include "XAlgorithm.h"
#include "XStyle.h"
#include "XStyleOption.h"
#include "XCommonStyle.h" /* SP-07：标题省略复用公共样式 elidedText（ElideMiddle）。 */
#include "XFusionStyle.h" /* SP-07③：Fusion CT_MenuItem 120px 最小条宽判定。 */
#include "XWidget_Protected.h"
#include "XWindow.h"
#include "XWindowEvent.h" /* [局部刷新 2026-11-22] XPaintEvent_rect（PAINT 区域裁剪）。 */
#include "XGuiApplication.h"
#include "XMemory.h"
#include "XVector.h"
#include "XPainter.h"
#include "XFont.h"
#include "XCoreApplication.h"
#include "XVarList.h"
#include "XObject.h"
#include "XVariant.h"
#include "XIcon.h"      /* P3-18：菜单条目图标列绘制（对标 action->icon()）。 */
#include "XPixmap.h"    /* P3-18：XIcon_pixmap → XPixmap_toImage 解码链。 */
#include "XActionGroup.h" /* L5903：Exclusive 勾选类型判组（XAction_actionGroup）。 */
#include "XToolTip.h"   /* P3-20：条目悬停提示（对标 QToolTip::showText）。 */
#include "XCursor.h"    /* 撕离菜单缺位重载定位（showTearOffMenu →
                         * QCursor::pos 对应物）。 */
#include "XShortcut.h"  /* SP-07④：动作快捷键激活复用 QShortcutMap 等价物
                         * （XShortcut 全局注册表：匹配/歧义/启用位）。 */
#include "XStringUtils.h" /* XStrchr：条目文本 '\t' 拆分（qmenu.cpp:417）。 */


#if XWIDGET_ON && XMENU_ON

/* ==================== 信号发射辅助 ==================== */

static void xmenu_emitVoid(XMenu* self, size_t signal)
{
    XVarList* args = XVarList_create(0);

    if (!args)
        return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

static void xmenu_emitAction(XMenu* self, size_t signal, XAction* action)
{
    XVarList* args = XVarList_Create(XVar(XAction*, action));

    if (!args)
        return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/* 平台后端同步收敛点（定义见文件后段「平台菜单后端」节；动作增删处调用）。 */
static void xmenu_syncPlatformBackend(XMenu* self);

/* 尺寸/更新前向声明：changed 订阅槽与快捷键激活助手在文件前段定义，
 * 用到后段的尺寸槽/尺寸缓存刷新。 */
static void xmenu_updateSizeHint(XMenu* self);
static XSize VXMenu_sizeHint(const XWidget* self);
static void xmenu_actionChangedSlot(XObject* receiver, XVarList* args);

/* ==================== 通用动态属性助手（菜单/动作共用） ====================
 * 本批的上下文菜单标记、动作快捷键登记走 XObject 动态属性（XVarList 随
 * 对象析构自动释放），**不新增结构体字段**（XMenu.h 的结构布局保持稳定；
 * 既有弹出状态 hoverTimer/openSub 同款先例）。 */

static void xmenu_objRemoveProp(XObject* obj, const char* keyUtf8)
{
    XString key;

    if (!obj || !keyUtf8)
        return;
    XString_init(&key);
    XString_assign_utf8(&key, keyUtf8);
    /* Qt 6.8 删除动态属性的唯一入口是 setProperty(name, QVariant())； */
    (void)XObject_setProperty(obj, &key, NULL);
    XClassDeinit(&key);
}

static void xmenu_objSetInt64Prop(XObject* obj, const char* keyUtf8,
                                  int64_t value)
{
    XString key;
    XVariant* v;

    if (!obj || !keyUtf8)
        return;
    v = XVariant_create_int64(value);
    if (!v)
        return;
    XString_init(&key);
    XString_assign_utf8(&key, keyUtf8);
    (void)XObject_setProperty(obj, &key, v); /* 总是接管 v */
    XClassDeinit(&key);
}

static int64_t xmenu_objInt64Prop(const XObject* obj, const char* keyUtf8,
                                  int64_t fallback)
{
    XString key;
    XVariant* v;

    if (!obj || !keyUtf8)
        return fallback;
    XString_init(&key);
    XString_assign_utf8(&key, keyUtf8);
    v = XObject_property_const(obj, &key);
    XClassDeinit(&key);
    return v ? XVariant_toInt64(v) : fallback;
}

static void xmenu_objSetPtrProp(XObject* obj, const char* keyUtf8, void* value)
{
    XString key;
    XVariant* v;

    if (!obj || !keyUtf8)
        return;
    v = XVariant_create_ptr(value);
    if (!v)
        return;
    XString_init(&key);
    XString_assign_utf8(&key, keyUtf8);
    (void)XObject_setProperty(obj, &key, v); /* 总是接管 v */
    XClassDeinit(&key);
}

static void* xmenu_objPtrProp(const XObject* obj, const char* keyUtf8)
{
    XString key;
    XVariant* v;

    if (!obj || !keyUtf8)
        return NULL;
    XString_init(&key);
    XString_assign_utf8(&key, keyUtf8);
    v = XObject_property_const(obj, &key);
    XClassDeinit(&key);
    return v ? XVariant_toPtr(v) : NULL;
}

/* ==================== 上下文菜单判定（SP-07 残差②） ====================
 * Qt：`QMenuPrivate::isContextMenu() = topCausedWidget() 非 QMenuBar`
 * （qmenu.cpp:324-330）；菜单栏弹出时把 causedPopup.widget 记成菜单栏
 * （qmenubar.cpp:285-286）。本库用动态属性承载「菜单栏注册」标记，
 * 子菜单沿 m_parentMenu 链上溯继承（等价 topCausedWidget 穿过 QMenu 链）。 */
#define XMENU_PROP_MENU_BAR_POPUP "xgui.menu.menuBarPopup"

bool XMenu_isContextMenu(const XMenu* self)
{
    const XMenu* cur = self;

    if (!self)
        return true;
    while (cur) {
        if (xmenu_objInt64Prop((const XObject*)cur,
                               XMENU_PROP_MENU_BAR_POPUP, 0) != 0)
            return false;
        cur = cur->m_parentMenu;
    }
    return true;
}

void XMenu_setCausedByMenuBar(XMenu* self, bool caused)
{
    if (!self)
        return;
    if (caused)
        xmenu_objSetInt64Prop((XObject*)self, XMENU_PROP_MENU_BAR_POPUP, 1);
    else
        xmenu_objRemoveProp((XObject*)self, XMENU_PROP_MENU_BAR_POPUP);
}

/* ==================== 动作快捷键激活（SP-07 残差④） ====================
 * 对标 Qt：
 *  - QActionPrivate::redoGrab 把 shortcuts() 逐条登记进 QShortcutMap
 *    （qaction.cpp:81-108），context 缺省 Qt::WindowShortcut；
 *  - 可达性由 QShortcutMap 的 ContextMatcher 决定：QAction 分支遍历
 *    action->associatedObjects（菜单/控件），QMenu 再沿其 menuAction 递归
 *    （qshortcut_widgets.cpp:251-297）——菜单栏注册的菜单，其 menuAction
 *    关联到菜单栏控件 ⇒ 菜单关闭时快捷键仍随菜单栏所在窗口激活而可达；
 *    **未挂菜单栏的 standalone/上下文菜单动作没有这条关联 ⇒ 不可达**；
 *  - 同键多命中只派发 activatedAmbiguously、不 activate（QAction::event
 *    对 ambiguous 只告警，qaction.cpp:1038-1049）；禁用动作
 *    setShortcutEnabled(false)（qaction.cpp:940-956）⇒ 禁用条目不参与
 *    匹配与歧义计数。
 * 本库对应物是 XShortcut（全局注册表 + correctWidgetContext）。XAction 无
 * associatedObjects，故由 XMenu 侧按「菜单是否挂在菜单栏、挂在哪个菜单栏」
 * 计算可达锚：
 *  - 锚 = 根菜单登记的菜单栏控件（XMenu_setMenuBarWidget；子菜单沿
 *    m_parentMenu 链继承）；
 *  - 每个 (动作, 锚) 只登记一个 XShortcut：同一菜单栏下多菜单共享同一
 *    动作不制造假歧义；不同窗口的菜单栏各登记一个，只有活动窗口的锚通过
 *    上下文闸（对标 associatedObjects 多关联的逐对象可达性判定）；
 *  - XShortcut 以**锚控件为 QObject 父**（XShortcut_create_3 的 parent 同时
 *    是 m_parentWidget）⇒ 锚窗口销毁时登记件随之析构并自动从全局注册表
 *    摘除，m_parentWidget 不可能悬垂；显式摘除路径先摘链再销毁共享件；
 *  - 动作的快捷键显示文本（XAction_shortcutText）用
 *    XKeySequence_fromString 解析；Tab 内嵌文本只作显示，不是 QAction
 *    shortcut()（Qt 不在 QShortcutMap 登记文本 tab）。
 * 注：XAction.h 的「显示文本」契约已随本批更新——XCore 仍不依赖 XGui，
 * 但 XGui 的 XMenu 会把该文本作为动作快捷键声明解析/登记/触发。 */
#define XMENU_PROP_MENU_BAR_WIDGET "xgui.menu.menuBarWidget"

/** @brief 单条动作快捷键登记（模块静态链表；GUI 线程访问，同 XShortcut
 *         全局表口径）。 */
typedef struct XMenuShortcutReg
{
    struct XMenuShortcutReg* m_next; /**< 下一条登记。 */
    XAction* m_action;      /**< 动作借用指针。 */
    XMenu*   m_menu;        /**< 登记归属菜单借用指针。 */
    XWidget* m_anchor;      /**< 可达锚（菜单栏控件）借用指针；锚销毁后清 NULL。 */
    XShortcut* m_shortcut;  /**< 按 (动作, 锚) 共享的登记件借用指针；锚销毁后清 NULL。 */
} XMenuShortcutReg;

static XMenuShortcutReg* s_xmenuShortcutRegs = NULL;

/** @brief 若没有任何登记再引用 sc，则销毁登记件（同步从全局表注销）。 */
static void xmenu_shortcutRegDestroyIfUnused(XShortcut* sc)
{
    XMenuShortcutReg* it;

    if (!sc)
        return;
    for (it = s_xmenuShortcutRegs; it; it = it->m_next) {
        if (it->m_shortcut == sc)
            return;
    }
    XClassDelete((XClass*)sc);
}

/** @brief XShortcut destroyed 槽：锚窗口级联析构登记件时清空登记表里的
 *         悬垂引用（析构已自动从 XShortcut 全局注册表摘除，不再重复删）。 */
static void xmenu_shortcutDestroyedSlot(XObject* sender, XVarList* args)
{
    XMenuShortcutReg* it;

    (void)args;
    if (!sender)
        return;
    for (it = s_xmenuShortcutRegs; it; it = it->m_next) {
        if (it->m_shortcut == (XShortcut*)sender) {
            it->m_shortcut = NULL;
            it->m_anchor = NULL; /* 锚与登记件同寿，防后续误用。 */
        }
    }
}

/** @brief 按 (菜单, 动作) 查找登记。 */
static XMenuShortcutReg* xmenu_shortcutRegFind(const XMenu* menu,
                                               const XAction* action)
{
    XMenuShortcutReg* it;

    for (it = s_xmenuShortcutRegs; it; it = it->m_next) {
        if (it->m_menu == menu && it->m_action == action)
            return it;
    }
    return NULL;
}

/** @brief 按 (动作, 锚) 查找可共享的登记（同一动作同一菜单栏只登记一次）。 */
static XMenuShortcutReg* xmenu_shortcutRegFindShared(const XAction* action,
                                                     const XWidget* anchor)
{
    XMenuShortcutReg* it;

    for (it = s_xmenuShortcutRegs; it; it = it->m_next) {
        if (it->m_action == action && it->m_anchor == anchor &&
            it->m_shortcut)
            return it;
    }
    return NULL;
}

/** @brief 摘除一条登记；共享登记件已无引用则销毁（锚为其 QObject 父，
 *         销毁即自动从 XShortcut 全局注册表注销，m_parentWidget 不悬垂）。 */
static void xmenu_shortcutRegRelease(XMenuShortcutReg* reg)
{
    XMenuShortcutReg** pp;
    XShortcut* sc;

    if (!reg)
        return;
    pp = &s_xmenuShortcutRegs;
    while (*pp && *pp != reg)
        pp = &(*pp)->m_next;
    if (!*pp)
        return;
    *pp = reg->m_next;
    sc = reg->m_shortcut;
    reg->m_shortcut = NULL;
    /* 先摘链再判占用：剩余登记仍引用 sc 则保留。 */
    xmenu_shortcutRegDestroyIfUnused(sc);
    XMemory_free(reg, XCLASS_DEFAULT_MEMORY_TYPE);
}

/** @brief 归还某菜单的全部快捷键登记（clear/析构路径）。 */
static void xmenu_actionShortcutDetachAll(XMenu* self)
{
    XMenuShortcutReg** pp;

    if (!self)
        return;
    pp = &s_xmenuShortcutRegs;
    while (*pp) {
        XMenuShortcutReg* reg = *pp;

        if (reg->m_menu == self) {
            XShortcut* sc;

            *pp = reg->m_next;
            sc = reg->m_shortcut;
            reg->m_shortcut = NULL;
            xmenu_shortcutRegDestroyIfUnused(sc);
            XMemory_free(reg, XCLASS_DEFAULT_MEMORY_TYPE);
        } else {
            pp = &reg->m_next;
        }
    }
}

/** @brief 动作快捷键的可达锚：根菜单登记的菜单栏控件（无菜单栏 ⇒ NULL）。
 *  @details 对标 QAction associatedObjects 的菜单栏链：子菜单沿 m_parentMenu
 *           上溯到根菜单，根菜单经 XMenu_setMenuBarWidget 记录菜单栏；
 *           未挂菜单栏的 standalone 菜单无锚 ⇒ 不登记（Qt 同：菜单动作只经
 *           menuAction→菜单栏 的关联可达，qshortcut_widgets.cpp:251-297）。 */
static XWidget* xmenu_shortcutAnchor(const XMenu* self)
{
    const XMenu* cur = self;

    if (!self)
        return NULL;
    while (cur && cur->m_parentMenu)
        cur = cur->m_parentMenu;
    if (!cur)
        return NULL;
    return (XWidget*)xmenu_objPtrProp((const XObject*)cur,
                                      XMENU_PROP_MENU_BAR_WIDGET);
}

/** @brief XShortcut activated 槽：触发对应动作（禁用/歧义门已被
 *         XShortcut 的注册表过滤：禁用条目不匹配、歧义只发
 *         activatedAmbiguously ⇒ 本槽收不到）。 */
static void xmenu_actionShortcutActivatedSlot(XObject* receiver,
                                              XVarList* args)
{
    XAction* action = (XAction*)receiver;

    (void)args;
    if (!action)
        return;
    if (!XAction_isEnabled(action))
        return;
    /* Qt：QAction::event(Shortcut) 非歧义分支 → activate(Trigger)
     * （qaction.cpp:1038-1049）⇒ triggered(checked)，可选中动作先翻转。 */
    XAction_trigger(action);
}

/** @brief 解析动作快捷键显示文本，并为本菜单登记/更新可达快捷键。
 *  @details 无菜单栏锚（standalone/上下文菜单）、分隔条、空文本或解析失败
 *           ⇒ 撤销本菜单的登记（fail-closed，不误触）；锚变化（菜单移入/
 *           移出菜单栏）⇒ 先归还旧登记再按新锚登记；同 (动作, 锚) 已有登记
 *           则共享同一 XShortcut（Qt 每个动作一组 shortcutIds，重复登记会
 *           制造假歧义）。 */
static void xmenu_actionShortcutSync(XMenu* self, XAction* action)
{
    XMenuShortcutReg* reg;
    XMenuShortcutReg* shared;
    XWidget* anchor;
    XShortcut* sc;
    XKeySequence seq;
    const XString* text;
    const char* utf8;
    bool ok;

    if (!self || !action)
        return;
    /* [L5909-B3-CLOSE ③] 撕离镜像菜单 fail-closed（显式拒绝，不静默）：
     * m_tearOffTorn 的镜像与主菜单共享同一批 XAction，主菜单侧的登记已
     * 覆盖其全部动作（触发仍走原动作，qmenu.cpp:114-118 借用注入同款）；
     * 镜像若再登记同 (动作, 锚) 的 XShortcut，同键两件同时可达 ⇒ 全局表
     * 判歧义、只发 activatedAmbiguously 不激活（QShortcutMap 同口径），
     * 快捷键反而失效。镜像无菜单栏锚本就满足不了登记前提（锚恒 NULL），
     * 此处升级为显式闸，防将来镜像获得锚时静默双登记。 */
    if (self->m_tearOffTorn)
        return;
    anchor = xmenu_shortcutAnchor(self);
    text = XAction_shortcutText_const(action);
    utf8 = text ? XString_toUtf8((XString*)text) : NULL;
    ok = anchor && !XAction_isSeparator(action) && utf8 && utf8[0] &&
         XKeySequence_fromString(utf8, &seq) && !XKeySequence_isEmpty(&seq);
    reg = xmenu_shortcutRegFind(self, action);
    if (!ok) {
        if (reg)
            xmenu_shortcutRegRelease(reg);
        return;
    }
    if (reg && reg->m_anchor == anchor && reg->m_shortcut) {
        XShortcut_setKeySequence(reg->m_shortcut, &seq);
        XShortcut_setEnabled(reg->m_shortcut, XAction_isEnabled(action));
        return;
    }
    if (reg)
        xmenu_shortcutRegRelease(reg); /* 旧锚/失效登记件先归还 */
    shared = xmenu_shortcutRegFindShared(action, anchor);
    if (shared) {
        sc = shared->m_shortcut;
        XShortcut_setKeySequence(sc, &seq);
    } else {
        sc = XShortcut_create_3(&seq, (XObject*)anchor);
        if (!sc)
            return;
        XShortcut_setContext(sc, XShortcutContext_WindowShortcut);
        /* 锚控件即 QObject 父：锚销毁 ⇒ 登记件析构并自动注销（m_parentWidget
         * 与父同寿，不出现悬垂锚）。 */
        XObject_connect((XObject*)sc,
                          (size_t)XShortcut_activated_signal(NULL),
                          (XObject*)action,
                          xmenu_actionShortcutActivatedSlot,
                          XConnectionType_Direct);
        (void)XObject_connect_2((XObject*)sc,
                                  XSignal(XObject_destroyed_signal),
                                  xmenu_shortcutDestroyedSlot);
    }
    /* 与 QActionPrivate::setEnabled 的 setShortcutEnabled 同口径：
     * 禁用条目不参与匹配/歧义计数。 */
    XShortcut_setEnabled(sc, XAction_isEnabled(action));
    reg = (XMenuShortcutReg*)XMemory_malloc(sizeof(*reg),
                                            XCLASS_DEFAULT_MEMORY_TYPE);
    if (!reg) {
        /* 分配失败：新建的共享件无任何登记引用 ⇒ 回滚销毁；复用 shared 时
         * 保留原登记件（仍被其它菜单引用）。 */
        if (!shared)
            xmenu_shortcutRegDestroyIfUnused(sc);
        return;
    }
    XMemset(reg, 0, sizeof(*reg));
    reg->m_action = action;
    reg->m_menu = self;
    reg->m_anchor = anchor;
    reg->m_shortcut = sc;
    reg->m_next = s_xmenuShortcutRegs;
    s_xmenuShortcutRegs = reg;
}

/** @brief 刷新菜单（含其全部子菜单）内各动作的快捷键登记。
 *  @details 菜单挂入/摘出菜单栏、子菜单挂到父菜单、批量增删动作后调用：
 *           按当前锚重新收敛（锚变化 ⇒ 旧登记归还 + 新锚登记）。 */
static void xmenu_actionShortcutsRefresh(XMenu* self, int depth)
{
    int64_t i;
    int64_t n;

    if (!self || !self->m_actions || depth > 32)
        return;
    n = (int64_t)XContainer_size_base((const XContainer*)self->m_actions);
    for (i = 0; i < n; ++i) {
        XAction** item = (XAction**)XVector_at_base(
            self->m_actions, i);
        XAction* action = item ? *item : NULL;
        XMenu* child;

        if (!action)
            continue;
        xmenu_actionShortcutSync(self, action);
        child = XAction_menu(action);
        if (child)
            xmenu_actionShortcutsRefresh(child, depth + 1);
    }
}

void XMenu_setMenuBarWidget(XMenu* self, XWidget* bar)
{
    if (!self)
        return;
    if (bar)
        xmenu_objSetPtrProp((XObject*)self, XMENU_PROP_MENU_BAR_WIDGET, bar);
    else
        xmenu_objRemoveProp((XObject*)self, XMENU_PROP_MENU_BAR_WIDGET);
    /* 子树一起收敛：子菜单动作的锚经 m_parentMenu 链指向本菜单栏。 */
    xmenu_actionShortcutsRefresh(self, 0);
}

XWidget* XMenu_menuBarWidget(const XMenu* self)
{
    if (!self)
        return NULL;
    return (XWidget*)xmenu_objPtrProp((const XObject*)self,
                                      XMENU_PROP_MENU_BAR_WIDGET);
}

/** @brief 动作挂入菜单时登记快捷键（无锚自动跳过）。 */
static void xmenu_actionShortcutAttach(XMenu* self, XAction* action)
{
    xmenu_actionShortcutSync(self, action);
}

/** @brief 动作摘出菜单时归还本菜单的快捷键登记（共享件按引用销毁）。 */
static void xmenu_actionShortcutDetach(XMenu* self, XAction* action)
{
    xmenu_shortcutRegRelease(xmenu_shortcutRegFind(self, action));
}

/** @brief 动作属性变化槽（订阅 XAction_changed_signal，SP-07 ⑥）。
 *  @details Qt `QMenu::actionEvent` 收尾：`if (isVisible()) {
 *           resize(sizeHint()); update(); }`（qmenu.cpp:3533-3618）——
 *           菜单打开期间改快捷键文本/上下文显示门 ⇒ 即时 resize/重绘。
 *           同时按最新显示文本重同步快捷键激活登记与平台菜单后端镜像
 *           （按键序列/平台条目跟文本走）。 */
static void xmenu_actionChangedSlot(XObject* receiver, XVarList* args)
{
    XMenu* self = (XMenu*)receiver;
    XObject* sender = XObject_sender(receiver);

    (void)args;
    if (!self || !sender)
        return;
    xmenu_actionShortcutSync(self, (XAction*)sender);
    /* SP-07⑤：对标 QMenu::actionEvent(ActionChanged) 的平台后端更新
     * （qmenu.cpp:3596-3600：copyActionToPlatformItem + syncMenuItem）。 */
    xmenu_syncPlatformBackend(self);
    xmenu_updateSizeHint(self);
    if (XWidget_isVisible((const XWidget*)self)) {
        XSize hint = VXMenu_sizeHint((const XWidget*)self);
        XWidget_resize((XWidget*)self, hint.width, hint.height);
    }
    XWidget_updateGeometry((XWidget*)self);
    XWidget_update((XWidget*)self);
}

/* ==================== 条目显示面：正文/内嵌 '\t' 快捷键拆分 ====================
 * Qt qmenu.cpp:417-420（updateActionRects）与 :1636-1640（initStyleOption）：
 *  - action->text() 含 '\t' ⇒ tab 后为快捷键显示文本、tab 前为条目标题；
 *    该分支先于 action->shortcut()（if/else-if），且 initStyleOption 的
 *    `textAndAccel.indexOf('\t') == -1` 门保证显式 shortcut 不再附加；
 *  - 无 tab 且 `isShortcutVisibleInContextMenu() || !isContextMenu()` ⇒
 *    快捷键文本取显式 shortcutText；
 *  - context-menu 门控只作用于显式 shortcut 分支，tab 内嵌分支不受门控
 *    （qmenu.cpp:417-420 无 isContextMenu 判定）。 */

/** @brief 条目显示面（正文 + 快捷键列文本）。 */
typedef struct XMenuActionView
{
    char m_textBuf[1024];   /**< tab 前正文副本（仅 text 含 '\t' 时使用）。 */
    const char* m_text;     /**< 正文 UTF-8（借用或指向 m_textBuf）。 */
    const char* m_shortcut; /**< 快捷键列文本（借用；NULL=无）。 */
    bool m_hasTextAccel;    /**< text 自身含 '\t'（Qt 的 contains('\t') 判据）。 */
} XMenuActionView;

/** @brief 快捷键列显示门（qmenu.cpp:422/:1636）。 */
static bool xmenu_actionShortcutVisible(const XMenu* self,
                                        const XAction* action)
{
    if (!action)
        return false;
    return XAction_isShortcutVisibleInContextMenu(action) ||
           !XMenu_isContextMenu(self);
}

static void xmenu_actionView(const XMenu* self, const XAction* action,
                             XMenuActionView* view)
{
    const XString* text;
    const char* utf8;
    const char* tab;

    if (!view)
        return;
    view->m_text = "";
    view->m_shortcut = NULL;
    view->m_hasTextAccel = false;
    if (!action)
        return;
    text = XAction_text_const(action);
    utf8 = text ? XString_toUtf8((XString*)text) : NULL;
    if (!utf8)
        utf8 = "";
    view->m_text = utf8;
    tab = XStrchr(utf8, '\t');
    if (tab) {
        size_t n = (size_t)(tab - utf8);
        if (n >= sizeof(view->m_textBuf))
            n = sizeof(view->m_textBuf) - 1;
        XMemcpy(view->m_textBuf, utf8, n);
        view->m_textBuf[n] = '\0';
        view->m_text = view->m_textBuf;
        view->m_hasTextAccel = true;
        if (tab[1])
            view->m_shortcut = tab + 1;
        return;
    }
    if (xmenu_actionShortcutVisible(self, action)) {
        const XString* st = XAction_shortcutText_const(action);
        const char* su = st ? XString_toUtf8((XString*)st) : NULL;
        if (su && su[0])
            view->m_shortcut = su;
    }
}

/** @brief 当前有效样式是否为 Fusion（QFusionStyle 的 CT_MenuItem 才有
 *         120px 最小条宽，qfusionstyle.cpp:3087）。样式表包装按 Qt 的
 *         QStyleSheetStyle 代理语义解析到末端源样式。 */
static bool xmenu_styleIsFusion(const XMenu* self)
{
#if XSTYLE_ON
    XStyle* style;

    if (!self)
        return false;
    style = XWidget_style((const XWidget*)self);
    if (!style)
        return false;
    style = XStyle_proxy(style);
    return style &&
           XObject_isA_class((const XObject*)style, XFusionStyle_class_init());
#else
    (void)self;
    return false;
#endif
}

/* ==================== 动作管理 ==================== */

/* 动作 triggered 转发槽：动作被触发时转发菜单 triggered(action) 信号。
 * 根因修复（复扫 R-18）：子菜单容器动作（addMenu 产物）被"触发"在对标
 * Qt 里是打开子菜单而非激活条目，QMenu::triggered 从不为它发射；此前
 * addActionInternal/insertActionInternal 对容器动作照连 triggered 转发，
 * 导致打开子菜单路径误发菜单 triggered(容器动作)。此处按发射时点鉴别
 * 容器动作并抑制转发，同时覆盖 addMenu/insertMenu 两条挂接路径。 */
static void xmenu_actionTriggeredSlot(XObject* receiver, XVarList* args)
{
    XMenu* self = (XMenu*)receiver;
    XObject* sender = XObject_sender(receiver);

    (void)args;
    if (self && sender && !XAction_menu((XAction*)sender))
        xmenu_emitAction(self, (size_t)XMenu_triggered_signal,
                         (XAction*)sender);
}

/* 动作销毁槽：动作被外部释放时从菜单列表移除，避免悬挂指针。 */
static void xmenu_actionDestroyedSlot(XObject* receiver, XVarList* args)
{
    XMenu* self = (XMenu*)receiver;
    XObject* sender = XObject_sender(receiver);
    int64_t count;
    int64_t index;

    (void)args;
    if (!self || !sender || !self->m_actions)
        return;
    count = (int64_t)XVector_size_base((const XContainer*)self->m_actions);
    for (index = 0; index < count; ++index) {
        XAction** item = (XAction**)XVector_at_base(
            (XContainer*)self->m_actions, index);
        if (item && *item == (XAction*)sender) {
            /* SP-07④：动作被外部释放 ⇒ 归还本菜单的快捷键登记（共享件按
             * 引用销毁；不触碰正在析构的动作对象）。 */
            xmenu_actionShortcutDetach(self, (XAction*)sender);
            /* 所有权标记与动作列表同位收缩，保持索引对齐。 */
            if (self->m_actionOwned &&
                XVector_size_base(
                    (const XContainer*)self->m_actionOwned) == count)
                XVector_remove_base((XContainer*)self->m_actionOwned,
                                    index, 1);
            XVector_remove_base((XContainer*)self->m_actions, index, 1);
            xmenu_syncPlatformBackend(self); /* 平台后端镜像：动作销毁自摘 */
            break;
        }
    }
}

/** @brief 借用子菜单的「父菜单先亡」守卫槽。
 *  @details 对标 QMenu::addMenu(QMenu*) 不取得所有权（qmenu.cpp:1862-1867
 *           文档句 "This menu does not take ownership of \a menu."）：
 *           调用者按 Qt 契约继续持有子菜单，父菜单可能先亡。子菜单的
 *           m_parentMenu 是裸回链（快捷键锚 xmenu_shortcutAnchor 与
 *           isContextMenu 沿链上溯），父析构时必须清掉并重收敛快捷键锚
 *           （父亡 ⇒ 子菜单动作不再经父菜单关联可达，对标 Qt 中
 *           menuAction 失去挂载点后快捷键不可达），否则存活子菜单读到
 *           悬垂父。sender 不等于当前 m_parentMenu 时不动（菜单改挂
 *           其它父后旧父的连接作废）。 */
static void xmenu_submenuParentDestroyedSlot(XObject* receiver,
                                             XVarList* args)
{
    XMenu* self = (XMenu*)receiver;
    XObject* sender = XObject_sender(receiver);

    (void)args;
    if (!self || !sender)
        return;
    if ((XObject*)self->m_parentMenu != sender)
        return; /* 已改挂其它父菜单：旧连接作废，不动新登记。 */
    self->m_parentMenu = NULL;
    /* 锚随父链：父亡后无锚 ⇒ 登记归还（xmenu_actionShortcutSync 的
       空锚分支先摘旧登记）。 */
    xmenu_actionShortcutsRefresh(self, 0);
}

/* ---- 逐项所有权标记（对标 XMenuBar 的 m_actionOwned 定式）----
 * true=addAction/addMenu 等便捷路径自建（菜单拥有，析构/clear 级联
 * 删除）；false=insertAction 注入的外部动作（仅借用，不取所有权，
 * 对标 QWidget::addAction）。标记缺失/不对齐时保守按「拥有」处理。 */
static bool xmenu_ownedAt(const XMenu* self, int64_t index)
{
    bool* flag;
    if (!self || !self->m_actionOwned || !self->m_actions) return true;
    if (XVector_size_base((const XContainer*)self->m_actionOwned) !=
        XVector_size_base((const XContainer*)self->m_actions))
        return true;
    flag = (bool*)XVector_at_base(self->m_actionOwned, index);
    return flag ? *flag : true;
}

static void xmenu_pushOwnedFlag(XMenu* self, bool owned)
{
    if (!self || !self->m_actionOwned) return;
    XVector_push_back_1_base(self->m_actionOwned, &owned);
}

static void xmenu_insertOwnedFlag(XMenu* self, int index, bool owned)
{
    int64_t n;
    if (!self || !self->m_actionOwned) return;
    n = XVector_size_base((const XContainer*)self->m_actionOwned);
    if (index < 0 || (int64_t)index >= n)
        XVector_push_back_1_base(self->m_actionOwned, &owned);
    else
        XVector_insert_1_base(self->m_actionOwned, index, &owned, 1);
}

static void xmenu_removeOwnedFlagAt(XMenu* self, int64_t index, int64_t total)
{
    if (!self || !self->m_actionOwned) return;
    if (XVector_size_base((const XContainer*)self->m_actionOwned) == total)
        XVector_remove_base((XContainer*)self->m_actionOwned, index, 1);
}

/* ==================== 条目布局（separatorsCollapsible 折叠） ==================== */

/** @brief 动作索引；非成员返回 -1（前向声明，定义见文件后段）。 */
static int xmenu_findIndex(const XMenu* self, XAction* action);

/* 撕离窗镜像同步（定义见后段「撕离菜单」节；placeAction/
 * xmenu_insertActionInternal 的收敛点先于此调用）。 */
static void xmenu_tornSyncInsert(XMenu* self, XAction* before,
                                 XAction* action);
static void xmenu_tornSyncRemove(XMenu* self, XAction* action);

/** @brief 断开菜单对动作的两条转发/自摘连接（动作被摘出列表时调用）。
 * @details 不这么做会让「摘除后重新加入」重复建连（同一次 triggered 转发
 *          两次、destroyed 槽两次入表）；Qt 的动作转发是控件级单份监听，
 *          没有重复连接概念。 */
static void xmenu_disconnectAction(XMenu* self, XAction* action)
{
    if (!self || !action) return;
    XObject_disconnect((XObject*)action, XSignal(XAction_triggered_signal),
                         (XObject*)self, xmenu_actionTriggeredSlot);
    XObject_disconnect((XObject*)action, XSignal(XObject_destroyed_signal),
                         (XObject*)self, xmenu_actionDestroyedSlot);
    /* SP-07⑥：动作属性变化订阅（width 重算/重绘 + 快捷键登记重同步）。 */
    XObject_disconnect((XObject*)action, XSignal(XAction_changed_signal),
                         (XObject*)self, xmenu_actionChangedSlot);
}

/** @brief 纯分隔条判定（对标 qmenu.cpp:394-397 的 isPlainSeparator）。
 * @details 无文本的普通分隔条计入折叠；带文本/图标的节标题（addSection
 *          产物）在布局上按普通条目处理——Qt Fusion 的
 *          SH_Menu_SupportsSections 为 1（qfusionstyle.cpp:3550-3551），
 *          isSection 为真时 isPlainSeparator 为假，不参与折叠。
 * @param action 待判定动作；NULL 返回 false。
 * @return 纯分隔条返回 true。 */
static bool xmenu_isPlainSeparator(const XAction* action)
{
    const XString* text;
    if (!action || !XAction_isSeparator(action))
        return false;
    text = XAction_text_const(action);
    if (text && XString_length_base(text) > 0)
        return false;
    return true;
}

/** @brief 布局上界（对标 QMenuPrivate::getLastVisibleAction，
 *         qmenu.cpp:487-502）：自末项向前跳过不可见动作；开启折叠时
 *         继续跳过尾部分隔条。 */
static int64_t xmenu_lastLayoutIndex(const XMenu* self, int64_t n)
{
    int64_t i;
    if (!self || !self->m_actions)
        return -1;
    for (i = n - 1; i >= 0; --i) {
        XAction** item = (XAction**)XVector_at_base(
            (const XContainer*)self->m_actions, i);
        XAction* action = item ? *item : NULL;
        if (!action || !XAction_isVisible(action))
            continue;
        /* 尾部分隔条：Qt 的 getLastVisibleAction 对**所有**分隔条（含带文本
         * 的节标题）在 collapsible 下都跳过（qmenu.cpp:497-499）。 */
        if (self->m_separatorsCollapsible && XAction_isSeparator(action))
            continue;
        return i;
    }
    return -1;
}

/** @brief 动作的视觉行号；折叠/隐藏/尾部剔除时返回 -1。
 * @details 对标 QMenuPrivate::updateActionRects 的单遍扫描
 *          （qmenu.cpp:392-403）：
 *          - previousWasSeparator 初值 true（**去掉开头的分隔条**）；
 *          - separatorsCollapsible 开启时相邻纯分隔条只保留第一条；
 *          - 不可见动作不占行（Qt 同样给它们空 QRect）。
 * @param self 菜单对象；可为 NULL。
 * @param target 动作在 m_actions 中的索引。
 * @return 视觉行号（0 起）；不参与布局返回 -1。 */
static int xmenu_visualRow(const XMenu* self, int64_t target)
{
    int64_t i;
    int64_t n;
    int64_t last;
    int row = 0;
    bool previousWasSeparator = true;
    if (!self || !self->m_actions || target < 0)
        return -1;
    n = XVector_size_base((const XContainer*)self->m_actions);
    if (target >= n)
        return -1;
    last = xmenu_lastLayoutIndex(self, n);
    if (target > last)
        return -1;
    for (i = 0; i <= last; ++i) {
        XAction** item =
            (XAction**)XVector_at_base((const XContainer*)self->m_actions, i);
        XAction* action = item ? *item : NULL;
        bool plain;
        if (!action)
            continue;
        plain = xmenu_isPlainSeparator(action);
        if (!XAction_isVisible(action) ||
            (self->m_separatorsCollapsible && previousWasSeparator && plain)) {
            if (i == target)
                return -1;
            continue;
        }
        previousWasSeparator = plain;
        if (i == target)
            return row;
        ++row;
    }
    return -1;
}

/** @brief 视觉行号 → 动作（与 xmenu_visualRow 同一扫描规则）。
 * @param self 菜单对象；可为 NULL。
 * @param row 视觉行号（0 起）。
 * @return 该行动作借用指针；越界返回 NULL。 */
static XAction* xmenu_actionAtRow(const XMenu* self, int row)
{
    int64_t i;
    int64_t n;
    int64_t last;
    int current = 0;
    bool previousWasSeparator = true;
    if (!self || !self->m_actions || row < 0)
        return NULL;
    n = XVector_size_base((const XContainer*)self->m_actions);
    last = xmenu_lastLayoutIndex(self, n);
    for (i = 0; i <= last; ++i) {
        XAction** item =
            (XAction**)XVector_at_base((const XContainer*)self->m_actions, i);
        XAction* action = item ? *item : NULL;
        bool plain;
        if (!action)
            continue;
        plain = xmenu_isPlainSeparator(action);
        if (!XAction_isVisible(action) ||
            (self->m_separatorsCollapsible && previousWasSeparator && plain))
            continue;
        previousWasSeparator = plain;
        if (current == row)
            return action;
        ++current;
    }
    return NULL;
}

/** @brief 参与布局的视觉行数（用于 sizeHint 高度与命中越界判定）。 */
static int xmenu_layoutRowCount(const XMenu* self)
{
    int64_t i;
    int64_t n;
    int64_t last;
    int row = 0;
    bool previousWasSeparator = true;
    if (!self || !self->m_actions)
        return 0;
    n = XVector_size_base((const XContainer*)self->m_actions);
    last = xmenu_lastLayoutIndex(self, n);
    for (i = 0; i <= last; ++i) {
        XAction** item =
            (XAction**)XVector_at_base((const XContainer*)self->m_actions, i);
        XAction* action = item ? *item : NULL;
        bool plain;
        if (!action)
            continue;
        plain = xmenu_isPlainSeparator(action);
        if (!XAction_isVisible(action) ||
            (self->m_separatorsCollapsible && previousWasSeparator && plain))
            continue;
        previousWasSeparator = plain;
        ++row;
    }
    return row;
}

static XAction* xmenu_addActionInternal(XMenu* self, XAction* action)
{
    if (!self || !action || !self->m_actions)
        return NULL;

    XObject_connect((XObject*)action, XSignal(XAction_triggered_signal),
                      (XObject*)self, xmenu_actionTriggeredSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)action, XSignal(XObject_destroyed_signal),
                      (XObject*)self, xmenu_actionDestroyedSlot,
                      XConnectionType_Direct);
    /* SP-07⑥：订阅 changed（菜单打开期间改快捷键文本 ⇒ resize/重绘）。 */
    XObject_connect((XObject*)action, XSignal(XAction_changed_signal),
                      (XObject*)self, xmenu_actionChangedSlot,
                      XConnectionType_Direct);
    XVector_push_back_1_base(self->m_actions, &action);
    xmenu_pushOwnedFlag(self, true); /* 便捷路径自建：菜单拥有。 */
    /* 关联登记（对标 QWidget::insertAction → addAssociatedWidget）：
     * QMenu::clear 的删除判据依赖「本菜单摘除后是否仍有容器展示」。 */
    XAction_addAssociatedObject(action);
    /* SP-07④：登记动作快捷键（按动作所属窗口；Qt QAction 的 shortcutIds）。 */
    xmenu_actionShortcutAttach(self, action);
    XWidget_updateGeometry((XWidget*)self);
    XWidget_update((XWidget*)self);
    /* 便捷追加路径同样要收敛到撕离窗镜像（本路径不经 placeAction/
     * insertActionInternal——漏挂即 addAction 后撕离窗缺新条目）。 */
    xmenu_tornSyncInsert(self, NULL, action);
    xmenu_syncPlatformBackend(self); /* 平台后端镜像：动作新增 */
    return action;
}

/** @brief 对标 QWidget::insertAction 的通用挂接：before 为 NULL 或不在
 *  菜单内时等价追加；动作已在菜单内时先摘除再插入（移动语义，Qt 同
 *  口径）。owned 标记随挂接路径登记。 */
static void xmenu_placeAction(XMenu* self, XAction* before,
                              XAction* action, bool owned)
{
    int index;
    int64_t n;
    bool wasMember = false;
    if (!self || !action || !self->m_actions) return;
    if (before == action) return;
    /* 已在菜单内：先摘除（含所有权标记同步），再按 before 重插。
     * 摘除即断连，重插只建一次（避免同动作重复转发）。 */
    n = XVector_size_base((const XContainer*)self->m_actions);
    for (index = 0; (int64_t)index < n; ++index) {
        XAction** item = (XAction**)XVector_at_base(
            (XContainer*)self->m_actions, index);
        if (item && *item == action) {
            wasMember = true;
            xmenu_removeOwnedFlagAt(self, index, n);
            XVector_remove_base((XContainer*)self->m_actions, index, 1);
            break;
        }
    }
    if (wasMember) {
        /* SP-07④：先从本菜单注销快捷键，再断信号（重插会重新登记）。 */
        xmenu_actionShortcutDetach(self, action);
        xmenu_disconnectAction(self, action);
        /* 重插前先归还本菜单的关联登记（插入成功后重新登记，
         * 保证「同一容器对同一动作只登记一次」）。 */
        XAction_removeAssociatedObject(action);
    }
    index = -1;
    n = XVector_size_base((const XContainer*)self->m_actions);
    if (before) {
        int64_t i;
        for (i = 0; i < n; ++i) {
            XAction** item = (XAction**)XVector_at_base(
                (XContainer*)self->m_actions, i);
            if (item && *item == before) {
                index = (int)i;
                break;
            }
        }
    }
    XObject_connect((XObject*)action, XSignal(XAction_triggered_signal),
                      (XObject*)self, xmenu_actionTriggeredSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)action, XSignal(XObject_destroyed_signal),
                      (XObject*)self, xmenu_actionDestroyedSlot,
                      XConnectionType_Direct);
    /* SP-07⑥：订阅 changed。 */
    XObject_connect((XObject*)action, XSignal(XAction_changed_signal),
                      (XObject*)self, xmenu_actionChangedSlot,
                      XConnectionType_Direct);
    if (index < 0) {
        XVector_push_back_1_base(self->m_actions, &action);
        xmenu_pushOwnedFlag(self, owned);
    } else {
        XVector_insert_1_base(self->m_actions, index, &action, 1);
        xmenu_insertOwnedFlag(self, index, owned);
    }
    /* 关联登记（对标 QWidget::insertAction → addAssociatedWidget）。 */
    XAction_addAssociatedObject(action);
    /* SP-07④：登记快捷键（按动作所属窗口）。 */
    xmenu_actionShortcutAttach(self, action);
    XWidget_updateGeometry((XWidget*)self);
    XWidget_update((XWidget*)self);
    /* 撕离窗镜像（syncWithMenu ActionAdded；镜像再走本函数时
     * m_tarnPopup 恒 NULL ⇒ 天然无递归）。 */
    xmenu_tornSyncInsert(self, before, action);
    xmenu_syncPlatformBackend(self); /* 平台后端镜像：动作插入/移动 */
}

/* ==================== 动作容器（对标 QMenu） ==================== */
/* [Qt 对齐] sizeHint 重算（定义见后段；addAction 等先于此调用）。 */
static void xmenu_updateSizeHint(XMenu* self);

/* ==================== 撕离菜单（tear-off，对标 QTornOffMenu） ==================== */

/** @brief 撕离把手条带高度（对标 QStyle::PM_MenuTearoffHeight）。
 *  QCommonStyle 缺省 10（qcommonstyle.cpp:4746-4748 dpiScaled(10)；X 的
 *  逻辑坐标已按 DPR 折算，取未缩放基值）；XCommonStyle 未提供该 PM 入口，
 *  菜单侧以常量承载。Qt 把手绘制走 CE_MenuTearoff 样式控制
 *  （qmenu.cpp:987-1008 initStyleOption(TearOff) → drawControl），样式层
 *  无该 CE 分支 ⇒ 菜单侧自绘，同分隔线菜单侧自绘先例 xmenu_drawSeparator。 */
#define XMENU_TEAROFF_HEIGHT 10

/** @brief 菜单顶部把手条带高度（tearOffEnabled 且非撕离副本时 10，否则 0）。
 *  @note  actionGeometry/sizeHint/actionAt/drawContents/popup 锚点等
 *         布局公式均经本函数取偏移——与 Qt updateActionRects 给 tearoff
 *         让位同源（qmenu.cpp:360-361 base_y 计入 tearoffHeight），改布局
 *         必须同步改本函数口径，不得另写常量。 */
static int xmenu_tearoffHeight(const XMenu* self)
{
    if (!self || !self->m_tearOffEnabled || self->m_tearOffTorn)
        return 0;
    return XMENU_TEAROFF_HEIGHT;
}

/** @brief 取/建撕离窗口副本（对标 QTornOffMenu 构造，qmenu.cpp:91-123）。
 *  撕离窗是本菜单创建的**无父独立顶层窗**（Qt 为 sibling +
 *  Qt::Window|Qt::Tool；X 平台 Popup 型窗口无 WM 外框，呈现为无边框
 *  常驻面板——平台呈现差异已登记）：标题复制（updateWindowTitle 同口径），
 *  动作**借用注入**（xmenu_placeAction owned=false，触发仍走原动作；
 *  Qt `addAction(items.at(i))` 同款借用，qmenu.cpp:114-118），副本置
 *  m_tearOffTorn（条目点击触发后不关窗——QTornOffMenu::onTrigger 走
 *  activateAction(Trigger, false)，qmenu.cpp:146-149）。
 *  生命周期：m_tarnPopup 无父、不被父子链级联 ⇒ VXMenu_deinit 显式回收
 *  （Qt 由 WA_DeleteOnClose 删，X 复用实例直到持有者析构）。 */
static XMenu* xmenu_tornPopupEnsure(XMenu* self)
{
    XMenu* torn;
    int64_t i;
    int64_t n;
    if (!self)
        return NULL;
    if (self->m_tarnPopup)
        return self->m_tarnPopup;
    torn = XMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, NULL);
    if (!torn)
        return NULL;
    torn->m_tearOffTorn = true;  /* 副本形态：触发不关窗、不画把手。 */
    if (self->m_title)
        XMenu_setTitle(torn, self->m_title);
    /* 逐条借用注入（顺序一致；镜像 before 定位依赖两表同构）。 */
    n = self->m_actions
            ? (int64_t)XVector_size_base(
                  (const XContainer*)self->m_actions)
            : 0;
    for (i = 0; i < n; ++i) {
        XAction** item = (XAction**)XVector_at_base(self->m_actions, i);
        if (item && *item)
            xmenu_placeAction(torn, NULL, *item, false);
    }
    self->m_tarnPopup = torn;
    return torn;
}

/** @brief 主菜单动作插入的撕离窗镜像（对标 QTornOffMenu::syncWithMenu 的
 *         ActionAdded 分支，qmenu.cpp:127-133；在 placeAction/
 *         xmenu_insertActionInternal 收敛点调用）。撕离窗自身 m_tarnPopup
 *         恒 NULL ⇒ 镜像注入再走 placeAction 不会递归。 */
static void xmenu_tornSyncInsert(XMenu* self, XAction* before,
                                 XAction* action)
{
    if (!self || !self->m_tarnPopup || !action)
        return;
    /* before 不在撕离窗表内时 placeAction 等价追加（与主菜单回退口径
     * 一致）；同步完备时两表同构、before 定位精确。 */
    xmenu_placeAction(self->m_tarnPopup, before, action, false);
    xmenu_updateSizeHint(self->m_tarnPopup);
}

/** @brief 主菜单动作摘除的撕离窗镜像（对标 syncWithMenu 的 ActionRemoved
 *         分支，qmenu.cpp:133-136；XMenu_removeAction 收敛点调用）。 */
static void xmenu_tornSyncRemove(XMenu* self, XAction* action)
{
    if (!self || !self->m_tarnPopup || !action)
        return;
    XMenu_removeAction(self->m_tarnPopup, action);
    xmenu_updateSizeHint(self->m_tarnPopup);
}

/** @brief 绘制撕离把手条带（drawTearOff 的菜单侧自绘承载）。
 *  Qt 缺省 CE_MenuTearoff 画「虚线框 + 中央横划」（qcommonstyle.cpp
 *  CE_MenuTearoff 分支）；X 取其可读性核心：条带中线一条水平虚线
 *  （短划 4px、空 4px，深灰，1px 高——同分隔线 fillRect 先例）。 */
static void xmenu_drawTearOffHandle(const XMenu* self, XPainter* painter,
                                    const XRect* menuRect)
{
    int y;
    int x0, x1, x;
    if (!self || !painter || !menuRect)
        return;
    if (!xmenu_tearoffHeight(self))
        return;
    y = menuRect->y + xmenu_tearoffHeight(self) / 2;
    x0 = menuRect->x + 6;
    x1 = menuRect->x + menuRect->width - 6;
    for (x = x0; x < x1; x += 8) {
        XRect dash;
        int w = (x1 - x < 4) ? (x1 - x) : 4;
        XRect_init(&dash, x, y, w, 1);
        XPainter_fillRect(painter, &dash, 0xFF505050u);
    }
}



XAction* XMenu_addAction(XMenu* self, const XString* text)
{
    XAction* action;

    if (!self)
        return NULL;
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, NULL);
    if (!action)
        return NULL;
    if (text)
        XAction_setText(action, text);
    action = xmenu_addActionInternal(self, action);
    /* [Qt 对齐] addAction→itemsChanged→sizeHint 重算（须在入列之后）。 */
    xmenu_updateSizeHint((XMenu*)self);
    return action;
}

XAction* XMenu_addAction_2(XMenu* self, const char* utf8)
{
    XAction* action;

    if (!self)
        return NULL;
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, utf8);
    if (!action)
        return NULL;
    action = xmenu_addActionInternal(self, action);
    /* [Qt 对齐] addAction→itemsChanged→sizeHint 重算（须在入列之后）。 */
    xmenu_updateSizeHint((XMenu*)self);
    return action;
}

/* 便捷 addAction(icon,text)：复用 XMenu_addAction 建动作并入列，图标走
 * XAction 既有路径字符串约定（对标 qwidget.cpp:3258-3263 的
 * `new QAction(icon,text,this); addAction(ret);`）。setIcon 发射 changed，
 * 菜单已订阅（xmenu_actionChangedSlot）会重算 sizeHint/平台镜像。 */
XAction* XMenu_addActionIcon(XMenu* self, const XString* icon,
                             const XString* text)
{
    XAction* action = XMenu_addAction(self, text);
    if (!action)
        return NULL;
    if (icon)
        XAction_setIcon(action, icon);
    return action;
}

XAction* XMenu_addActionIcon_2(XMenu* self, const char* iconUtf8,
                               const char* textUtf8)
{
    XAction* action = XMenu_addAction_2(self, textUtf8);
    if (!action)
        return NULL;
    if (iconUtf8)
        XAction_setIcon_2(action, iconUtf8);
    return action;
}

/* 便捷 addAction(text,receiver,member,type)：对标 qwidget.cpp:3299-3305
 *   `QAction *action = addAction(text);
 *    QObject::connect(action, SIGNAL(triggered(bool)), receiver, member, type);
 *    return action;`
 * X 侧 member 用 XSlotFunc1 槽函数指针表达；receiver/slot 缺失时退化为纯
 * addAction（Qt 的 connect 失败亦不影响返回值）。 */
XAction* XMenu_addActionConnect(XMenu* self, const XString* text,
                                XObject* receiver, XSlotFunc1 slot,
                                XConnectionType type)
{
    XAction* action = XMenu_addAction(self, text);
    if (!action || !receiver || !slot)
        return action;
    XObject_connect((XObject*)action, XSignal(XAction_triggered_signal),
                    receiver, slot, type);
    return action;
}

XAction* XMenu_addActionConnect_2(XMenu* self, const char* utf8,
                                  XObject* receiver, XSlotFunc1 slot,
                                  XConnectionType type)
{
    XAction* action = XMenu_addAction_2(self, utf8);
    if (!action || !receiver || !slot)
        return action;
    XObject_connect((XObject*)action, XSignal(XAction_triggered_signal),
                    receiver, slot, type);
    return action;
}

XAction* XMenu_addSeparator(XMenu* self)
{
    XAction* action;

    if (!self)
        return NULL;
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, NULL);
    if (!action)
        return NULL;
    XAction_setSeparator(action, true);
    return xmenu_addActionInternal(self, action);
}

XAction* XMenu_addMenu(XMenu* self, XMenu* menu)
{
    XAction* action;

    if (!self)
        return NULL;
    /* Qt 的 QMenu::addMenu(QMenu*) 对 NULL 直接解引用（qmenu.cpp:1868-1873
       `menu->menuAction()`）；本库保留容忍扩展：NULL 时创建分隔占位。 */
    if (!menu)
        return XMenu_addSeparator(self);
    /* 对标 QMenu::addMenu(QMenu*)（qmenu.cpp:1866-1873）：
       `QAction *action = menu->menuAction(); addAction(action);`
       ——复用子菜单**自己的** menuAction，不再另建代表动作：子菜单
       setTitle 时该动作文本随之更新（QMenu::setTitle 写 menuAction），
       父菜单条目文本因此联动（旧实现另建动作，标题不跟随，gaps 194）。 */
    action = XMenu_menuAction(menu);
    if (!action)
        return NULL;
    if (menu->m_parentMenu == self && xmenu_findIndex(self, action) >= 0) {
        /* 已加入：幂等返回该子菜单的 menuAction。 */
        return action;
    }

    /* 对标 QMenu::addMenu(QMenu*) 不取得所有权（qmenu.cpp:1862-1867 文档
       句 "This menu does not take ownership of \a menu."；1868-1873 实现
       仅 addAction）：**不把子菜单挂成本菜单子控件**——旧实现
       XWidget_setParent ⇒ 父菜单析构级联删除子菜单，调用者按 Qt 契约
       继续持有即悬垂/双删。仅登记 m_parentMenu 回链（快捷键锚/
       isContextMenu 沿链上溯）；父先亡的回链清理由下方守卫连接承担。
       注意 addMenu(title)（XMenu_addMenu_2）仍以 self 为父创建子菜单
       （Qt 同：new QMenu(title, this)，取得所有权）。 */
    menu->m_parentMenu = self;
    /* 借用子菜单的父先亡守卫：父析构时清 m_parentMenu 并重收敛快捷键锚
       （先断后连防「摘除后重新加入」重复建连，同
       xmenu_disconnectAction 的口径）。 */
    XObject_disconnect((XObject*)self, XSignal(XObject_destroyed_signal),
                       (XObject*)menu, xmenu_submenuParentDestroyedSlot);
    XObject_connect((XObject*)self, XSignal(XObject_destroyed_signal),
                    (XObject*)menu, xmenu_submenuParentDestroyedSlot,
                    XConnectionType_Direct);
    /* SP-07④：子菜单动作的可达锚经父菜单链指向根菜单的菜单栏；挂上父
     * 菜单后立即刷新（覆盖「先在无父状态创建、后挂父」的路径）。 */
    xmenu_actionShortcutsRefresh(menu, 0);

    /* menuAction 由子菜单拥有（Qt 同：QAction 以 QMenu 为父）；父菜单
       仅借用登记，析构/clear 不删除它（menu->menuAction 随子菜单消亡，
       本菜单经 destroyed 槽自动摘除）。 */
    xmenu_placeAction(self, NULL, action, false);
    xmenu_updateSizeHint(self);
    return action;
}

XMenu* XMenu_addMenu_2(XMenu* self, const char* utf8Title)
{
    XMenu* child;

    if (!self)
        return NULL;
    child = XMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (XWidget*)self,
                            utf8Title);
    if (!child)
        return NULL;
    if (!XMenu_addMenu(self, child)) {
        XClassDelete(child);
        return NULL;
    }
    return child;
}

void XMenu_clear(XMenu* self)
{
    if (!self || !self->m_actions)
        return;
    /* 撕离窗镜像先清（syncWithMenu 的 ActionRemoved 逐条等价）：必须在
       拥有动作销毁**之前**摘除撕离窗内的借用条目——否则后续 XClassDelete
       释放动作本体时撕离窗仍挂着悬垂借用指针（Qt 由 ActionEvent 驱动
       syncWithMenu 逐条移除，时序同为先摘后删）。 */
    if (self->m_tarnPopup)
        XMenu_clear(self->m_tarnPopup);
    /* SP-07④：先归还本菜单的全部快捷键登记（共享件按引用销毁；拥有动作
     * 先删时锚定登记件已不在动作子链里，必须在此显式注销），再进入销毁/
     * 摘除循环。 */
    xmenu_actionShortcutDetachAll(self);
    /* 对标 QMenu::clear（qmenu.cpp:2216-2225）：
     *   `for (a : actions()) { removeAction(a);
     *      if (a->parent() == this &&
     *          a->d_func()->associatedObjects.isEmpty()) delete a; }`
     * ——只销毁**归本菜单拥有且摘除后没有任何其它动作容器展示**的动作；
     * insertAction 注入的外部动作仅随列表摘除（所有权归调用方），
     * 拥有但被其它容器借用的动作也保留本体（否则借用方悬垂）。
     * 关联计数由动作容器的 add/remove/clear 维护
     * （XAction_add/removeAssociatedObject）。逐头摘除：不可按索引正序
     * 迭代（每轮都从表头取并显式移除）。 */
    while (XVector_size_base((XContainer*)self->m_actions) > 0) {
        int64_t sizeBefore =
            XVector_size_base((XContainer*)self->m_actions);
        XAction* action =
            *(XAction**)XVector_at_base((XContainer*)self->m_actions, 0);
        bool owned = action ? xmenu_ownedAt(self, 0) : false;
        if (action) {
            /* 先归还本菜单的关联与信号监听（removeAction 的等价面）。 */
            xmenu_disconnectAction(self, action);
            XAction_removeAssociatedObject(action);
        }
        /* 与 Qt 同序：先 removeAction 出表，再按「拥有 ∧ 无其它容器
         * 展示」决定是否销毁——销毁期间动作已不在本表，外部槽即便重入
         * clear 也不会再看到它。
         * [根修 2026-10-14] 摘除必须同步收缩 m_actionOwned——否则标志
         * 数组与动作列表失同步，下一轮 ownedAt 走「尺寸不等→保守按拥有」
         * 兜底把借用动作误删（containers_menu_actions 实证：clear 误删
         * ext1/ext2 → 调用方 XClassDelete 双释放）。 */
        XVector_remove_base((XContainer*)self->m_actions, 0, 1);
        if (self->m_actionOwned &&
            XVector_size_base((XContainer*)self->m_actionOwned) ==
                sizeBefore)
            XVector_remove_base((XContainer*)self->m_actionOwned, 0, 1);
        if (action && owned && XAction_associatedObjectCount(action) == 0)
            XClassDelete(action);
    }
    if (self->m_actionOwned)
        XVector_clear_base((XContainer*)self->m_actionOwned);
    self->m_defaultAction = NULL;
    self->m_activeAction = NULL;
    XWidget_updateGeometry((XWidget*)self);
    XWidget_update((XWidget*)self);
    xmenu_syncPlatformBackend(self); /* 平台后端镜像：clear 清空动作表 */
}

bool XMenu_isEmpty(const XMenu* self)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_actions)
        return true;
    /* 对标 qmenu.cpp:2199-2211 QMenu::isEmpty：
       `if (!action->isSeparator() && action->isVisible()) return false;`
       ——判据是「没有**可见且非分隔条**的动作」，不是动作表为空：
       只有分隔条/节标题、或动作全部隐藏时 isEmpty() 为 true。 */
    n = XVector_size_base((const XContainer*)self->m_actions);
    for (i = 0; i < n; ++i) {
        XAction** item =
            (XAction**)XVector_at_base((const XContainer*)self->m_actions, i);
        if (item && *item && !XAction_isSeparator(*item) &&
            XAction_isVisible(*item))
            return false;
    }
    return true;
}

const XVector* XMenu_actions(const XMenu* self)
{
    return self ? self->m_actions : NULL;
}

XAction* XMenu_actionAt(const XMenu* self, const XPoint* pos)
{
    XRect rect;
    int row;
    int ah;
    int tearH;

    if (!self || !pos)
        return NULL;
    rect = XWidget_rect((XWidget*)self);
    /* X 必须落在菜单宽度内：此前只查 Y——点击菜单右侧/左侧之外的
     * 任意位置（y 恰在条目行内）都会被判为"点在条目上"，弹出菜单
     * 无法通过点击外部关闭（14.124 补充五）。 */
    if (pos->x < rect.x || pos->x >= rect.x + rect.width)
        return NULL;
    if (pos->y < rect.y)
        return NULL;
    /* 撕离把手条带不参与动作命中（Qt tearRect 命中走独立分支
     * qmenu.cpp:1348-1369，actionRects 不含把手条）。 */
    tearH = xmenu_tearoffHeight(self);
    if (pos->y < rect.y + tearH)
        return NULL;
    ah = self->m_actionHeight > 0 ? self->m_actionHeight : 1;
    row = (pos->y - rect.y - tearH) / ah;
    if (row < 0 || row >= xmenu_layoutRowCount(self))
        return NULL;
    /* 行号按布局口径反查：折叠/隐藏的条目已不占行
     * （QMenuPrivate::actionAt → actionRects，qmenu.cpp:478-485 的
     *  空矩形条目不参与命中）。 */
    return xmenu_actionAtRow(self, row);
}

XAction* XMenu_menuAction(XMenu* self)
{
    XString* title;

    if (!self)
        return NULL;
    if (!self->m_menuAction) {
        self->m_menuAction =
            XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, NULL);
        if (!self->m_menuAction)
            return NULL;
        title = XMenu_title(self);
        if (title) {
            XAction_setText(self->m_menuAction, title);
            XClassDelete((XClass*)title);
        }
        /* 对标 QMenuPrivate 的初始化（qmenu.cpp:165-166：
         * `defaultMenuAction = menuAction = new QAction(q);
         *  menuAction->setMenu(q);`）：代表动作自创建起就回指本菜单。
         * 这样 XAction_menu(menuAction) 在所有路径（addMenu、菜单栏
         * addMenu、外部 addAction）上都成立——父容器据此识别「子菜单
         * 入口」并抑制容器动作的 triggered 转发/绘制箭头。 */
        XAction_setMenu(self->m_menuAction, self);
    }
    return self->m_menuAction;
}

XMenu* XMenu_menuInAction(const XAction* action)
{
    /*
     * 对标 QMenu::menuInAction：qobject_cast<QMenu*>(action->menuObject())。
     * 本项目 XAction::m_menu 只承载 XMenu*，无第二对象类型，省去
     * qobject_cast 鉴别，直接返回登记的菜单（未关联返回 NULL）。
     */
    return XAction_menu(action);
}

/* ==================== 属性（对标 QMenu） ==================== */

XString* XMenu_title(const XMenu* self)
{
    if (!self || !self->m_title)
        return NULL;
    return XString_create_copy(self->m_title);
}

const XString* XMenu_title_const(const XMenu* self)
{
    return self ? self->m_title : NULL;
}

void XMenu_setTitle(XMenu* self, const XString* title)
{
    XString* copy;

    if (!self)
        return;
    if (self->m_title && title &&
        XString_equals(self->m_title, title, XChar_CaseSensitive)) {
        return;
    }
    copy = title ? XString_create_copy(title) : XString_create();
    if (!copy)
        return;
    if (self->m_title)
        XClassDelete((XClass*)self->m_title);
    self->m_title = copy;
    if (self->m_menuAction)
        XAction_setText(self->m_menuAction, self->m_title);
    XWidget_update((XWidget*)self);
}

void XMenu_setIcon(XMenu* self, const XString* icon)
{
    XString* copy;

    if (!self)
        return;
    /* P3-18① 对标 QMenu::setIcon（qmenu.cpp:1112-1115）：
     *   `d_func()->menuAction->setIcon(icon);`
     * ——图标的事实源是 menuAction（Qt 即 menuAction->setIcon），父容器
     * （菜单栏/父菜单条目）经该动作取图标。本菜单侧的 m_icon 只作镜像
     * （getter 以 menuAction 为准，与 XMenu::icon() 读 menuAction 同口径）。
     * menuAction 懒创建（Qt 在构造期即建，此处首次 setIcon 时补建）。 */
    copy = icon ? XString_create_copy(icon) : NULL;
    if (icon && !copy)
        return;                 /* 拷贝失败保持原状态不变 */
    if (self->m_icon)
        XClassDelete((XClass*)self->m_icon);
    self->m_icon = copy;
    /* 清图标且 menuAction 尚未懒创建时无需强建（无图标可清，两个承载
     * 位都已是「无图标」）；其余情况同步写 menuAction。 */
    if (!icon && !self->m_menuAction)
        return;
    {
        XAction* menuAction = XMenu_menuAction(self);
        if (menuAction)
            XAction_setIcon(menuAction, icon);
    }
}

void XMenu_setIcon_2(XMenu* self, const char* utf8)
{
    XString tmp;

    if (!self)
        return;
    if (!utf8) {
        XMenu_setIcon(self, NULL);
        return;
    }
    XString_init(&tmp);
    XString_assign_utf8(&tmp, utf8);
    XMenu_setIcon(self, &tmp);
    XClassDeinit(&tmp);
}

const XString* XMenu_icon(const XMenu* self)
{
    const XString* icon;

    /* P3-19 对标 QMenu::icon（qmenu.cpp:1107-1110）：
     *   `return d_func()->menuAction->icon();`
     * ——getter 以 menuAction 的图标为准（外部直接 XAction_setIcon 到
     * menuAction 的改动同样可见，Qt 同口径）；menuAction 未创建（从未
     * setIcon/setMenu 过）时无图标返回 NULL。 */
    if (!self || !self->m_menuAction)
        return NULL;
    icon = XAction_icon_const(self->m_menuAction);
    /* XAction 清图标后保留空串占位（XAction_setIcon(NULL) 口径）；
     * QMenu::icon() 未设置时是 null 图标——空串归一为未设置返回 NULL。 */
    if (icon && XString_length_base(icon) == 0)
        return NULL;
    return icon;
}

void XMenu_setTitle_2(XMenu* self, const char* utf8)
{
    XString* text;

    if (!self)
        return;
    text = XString_create_utf8(utf8 ? utf8 : "");
    if (!text)
        return;
    XMenu_setTitle(self, text);
    XClassDelete((XClass*)text);
}

XAction* XMenu_defaultAction(const XMenu* self)
{
    return self ? self->m_defaultAction : NULL;
}

void XMenu_setDefaultAction(XMenu* self, XAction* action)
{
    if (!self || self->m_defaultAction == action)
        return;
    self->m_defaultAction = action;
    /* P3-16：缺省动作有视觉线索（样式按 DefaultItem 用粗体）。Qt 的
     * setDefaultAction 只记指针（qmenu.cpp:2055-2058）无 update 调用，
     * 视觉随下一次重绘；本库补一次 update 让线索立即生效（无重绘则
     * 「设置了线索但看不出来」，与项目「选了要兑现」约定相悖）。 */
    XWidget_update((XWidget*)self);
}

XAction* XMenu_activeAction(const XMenu* self)
{
    return self ? self->m_activeAction : NULL;
}

void XMenu_setActiveAction(XMenu* self, XAction* action)
{
    XAction* previous;

    if (!self || self->m_activeAction == action)
        return;
    previous = self->m_activeAction;
    self->m_activeAction = action;
    /* [局部刷新 2026-11-22] 对标 QMenuPrivate::setCurrentAction
     * （qmenu.cpp:725-726 对旧 currentAction 的 actionRect 调
     * `q->update(actionRect(currentAction))`；:742 再更新新高亮条目的
     * actionRect）：高亮换条目只重绘**旧/新两条**，不再整菜单 update。
     * 隐藏/被折叠/不在本菜单的动作 actionGeometry 为空矩形，按空跳过
     * （Qt 对空 QRect 的 update 同样是 no-op）。整菜单重绘只留给结构面
     * （条目增删/重排/字体/折叠开关等）——那些路径在各自 setter 里显式
     * XWidget_update，勿改。 */
    if (previous) {
        XRect rect = XMenu_actionGeometry(self, previous);

        if (!XRect_isEmpty(&rect))
            XWidget_updateRect((XWidget*)self, &rect);
    }
    if (action) {
        XRect rect = XMenu_actionGeometry(self, action);

        if (!XRect_isEmpty(&rect))
            XWidget_updateRect((XWidget*)self, &rect);
    }
}

bool XMenu_separatorsCollapsible(const XMenu* self)
{
    return self ? self->m_separatorsCollapsible : false;
}

void XMenu_setSeparatorsCollapsible(XMenu* self, bool collapse)
{
    if (!self || self->m_separatorsCollapsible == collapse)
        return;
    self->m_separatorsCollapsible = collapse;
    XWidget_update((XWidget*)self);
}

bool XMenu_toolTipsVisible(const XMenu* self)
{
    return self ? self->m_toolTipsVisible : false;
}

void XMenu_setToolTipsVisible(XMenu* self, bool visible)
{
    if (self)
        self->m_toolTipsVisible = visible;
}

bool XMenu_isTearOffEnabled(const XMenu* self)
{
    return self ? self->m_tearOffEnabled : false;
}

void XMenu_setTearOffEnabled(XMenu* self, bool enable)
{
    /* 对标 QMenu::setTearOffEnabled（qmenu.cpp:2083-2096 原文）：
     *   :2086-2087  if (d->tearoff == b) return;
     *   :2088-2089  if (!b) hideTearOffMenu();
     *   :2091       d->itemsDirty = true;
     *   :2093-2094  if (isVisible()) resize(sizeHint());
     * 可见中**必须真 resize**：撕离把手条带（XMENU_TEAROFF_HEIGHT）令
     * sizeHint 长高，而菜单是 Popup 顶层窗、无父布局代劳——只
     * updateGeometry/update 时窗口尺寸不变，末行被挤出窗口/被裁。
     * 该 resize 在启用/关闭**两分支**都执行（qmenu.cpp:2093 不在
     * `if (b)` 内）：关闭时按无条带的 sizeHint 收缩回去。 */
    if (!self || self->m_tearOffEnabled == enable)
        return;
    if (!enable)
        XMenu_hideTearOffMenu(self);
    self->m_tearOffEnabled = enable;
    XWidget_updateGeometry((XWidget*)self);
    if (XWidget_isVisible((const XWidget*)self)) {
        /* sizeHint 已含条带（VXMenu_sizeHint 的 xmenu_tearoffHeight 项）。 */
        XSize hint = XWidget_sizeHint_base((const XWidget*)self);
        if (hint.width >= 0 && hint.height >= 0)
            XWidget_resize((XWidget*)self, hint.width, hint.height);
    }
    XWidget_update((XWidget*)self);
}

/* ==================== 弹出（对标 QMenu） ==================== */

/* ---- 子菜单弹出状态（复扫 R-18） ----
 * XMenu.h 归主线头文件批次、不在本批改动范围：悬停延时弹出定时器与
 * 当前展开子菜单的记账经对象动态属性（XObject_setProperty，XVariant
 * 随对象析构自动释放）承载，对标 Qt QMenuPrivate 的 popupDelay 定时器
 * 与 sloppy/active 状态，不引入跨对象静态量。 */

/** @brief 动态属性键：未决的悬停弹出定时器 id（int64 变体承载 XTimerId）。 */
#define XMENU_PROP_HOVER_TIMER "xgui.menu.hoverTimer"
/** @brief 动态属性键：当前展开的子菜单（Ptr 变体承载 XMenu*，借用）。 */
#define XMENU_PROP_OPEN_SUB "xgui.menu.openSub"

/** @brief 悬停子菜单条目后的延时弹出间隔（对标 Qt
 *         SH_Menu_SubMenuPopupDelay 缺省 300ms）。 */
#define XMENU_SUBMENU_POPUP_DELAY_MS 300

/* 菜单对象上的属性存取：口径与 xmenu_obj* 通用助手一致（后者同时服务
 * 动作对象，见文件前段「通用动态属性助手」）。 */
static void xmenu_removeProp(XMenu* self, const char* keyUtf8)
{
    xmenu_objRemoveProp((XObject*)self, keyUtf8);
}

static void xmenu_setInt64Prop(XMenu* self, const char* keyUtf8,
                               int64_t value)
{
    xmenu_objSetInt64Prop((XObject*)self, keyUtf8, value);
}

static int64_t xmenu_int64Prop(const XMenu* self, const char* keyUtf8,
                               int64_t fallback)
{
    return xmenu_objInt64Prop((const XObject*)self, keyUtf8, fallback);
}

static void xmenu_setPtrProp(XMenu* self, const char* keyUtf8, void* value)
{
    xmenu_objSetPtrProp((XObject*)self, keyUtf8, value);
}

static void* xmenu_ptrProp(const XMenu* self, const char* keyUtf8)
{
    return xmenu_objPtrProp((const XObject*)self, keyUtf8);
}

/** @brief 取消未决的悬停弹出定时器（无未决时为幂等）。 */
static void xmenu_cancelHoverPopup(XMenu* self)
{
    int64_t id;

    if (!self)
        return;
    id = xmenu_int64Prop(self, XMENU_PROP_HOVER_TIMER,
                         (int64_t)XTIMER_INVALID_ID);
    if (id != (int64_t)XTIMER_INVALID_ID)
        XObject_killTimer((XObject*)self, (XTimerId)id);
    xmenu_removeProp(self, XMENU_PROP_HOVER_TIMER);
}

/** @brief 为子菜单条目安排延时弹出（悬停展开，对标 QMenu 悬停延时）。 */
static void xmenu_scheduleHoverPopup(XMenu* self, XAction* action)
{
    int64_t id;

    if (!self || !action || !XAction_menu(action))
        return;
    if (XAction_menu(action)->m_popupActive)
        return;
    xmenu_cancelHoverPopup(self);
    id = (int64_t)XObject_startTimer(
        (XObject*)self, XMENU_SUBMENU_POPUP_DELAY_MS,
        XTimerType_PreciseTimer);
    if (id == (int64_t)XTIMER_INVALID_ID)
        return;
    xmenu_setInt64Prop(self, XMENU_PROP_HOVER_TIMER, id);
}

/** @brief 立即展开 action 承载的子菜单：弹出位置对标 QMenu（条目右缘
 *         外侧、顶对齐），并登记为父菜单当前展开子菜单（悬停切换/
 *         再次点击可收起、父级关闭时级联收起）。幂等：已展开不重复弹。 */
static void xmenu_popupSubmenu(XMenu* self, XAction* action)
{
    XMenu* sub;
    XRect geo;
    XPoint local;
    XPoint global;

    if (!self || !action)
        return;
    sub = XAction_menu(action);
    if (!sub || sub->m_popupActive)
        return;
    geo = XMenu_actionGeometry(self, action);
    local.x = geo.x + geo.width;
    local.y = geo.y;
    /* [弹窗随转·逻辑全局 2026-10-22] mapToGlobal 返回设备全局（旋转正变
       换后），XMenu_popup→setGeometryRect 需逻辑全局——90/270 下子菜单
       错位（同 XComboBox xcombo_popupReposition 根修）。自持父链累加逻
       辑偏移+顶层逻辑原点，rot==0 与 mapToGlobal 逐位一致。 */
    XPoint_init(&global, 0, 0);
    {
        XWidget* top = XWidget_topLevelWidget((XWidget*)self);
        const XWidget* w = (const XWidget*)self;
        while (w && !w->m_isWindow) {
            global.x += w->m_windowRect.x;
            global.y += w->m_windowRect.y;
            w = (const XWidget*)XObject_parent((XObject*)w);
        }
        if (top) {
            global.x += top->m_windowRect.x;
            global.y += top->m_windowRect.y;
        }
    }
    global.x += local.x;
    global.y += local.y;
    xmenu_setPtrProp(self, XMENU_PROP_OPEN_SUB, sub);
    XMenu_popup(sub, &global);
}

static void xmenu_close(XMenu* self)
{
    if (!self || !self->m_popupActive)
        return;
    self->m_popupActive = false;
    /* 对标 QMenu：父菜单关闭时级联收起其展开的子菜单（子菜单是独立
     * 顶层弹窗，父级 hide 不会自动带隐）；先摘记账再收起，防自删后
     * 悬垂（DeleteOnClose）。 */
    {
        XMenu* openSub = xmenu_ptrProp(self, XMENU_PROP_OPEN_SUB);
        xmenu_removeProp(self, XMENU_PROP_OPEN_SUB);
        xmenu_cancelHoverPopup(self);
        /* P3-20：菜单关闭即收起条目提示（Qt 关层不再有 ToolTip 目标）。 */
        XToolTip_hideText();
        if (openSub && openSub != self && openSub->m_popupActive)
            xmenu_close(openSub);
    }
    if (self->m_grabTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_grabTimer);
        self->m_grabTimer = XTIMER_INVALID_ID;
    }
    /* 释放模态鼠标抓取：公共层直投 + 平台 XUngrabPointer。
       键盘抓取同步解除（对标 Qt closePopup→ungrabMouseForPopup/
       ungrabKeyboardForPopup 成对解抓，qapplication.cpp:3362-3365）；
       漏解会使菜单收起后全局按键仍被劫持。 */
    XWidget_releaseMouse((XWidget*)self);
    XWidget_releaseKeyboard((XWidget*)self);
    {
        XWindow* handle = XWidget_windowHandle((XWidget*)self);
        if (handle) {
            XWindow_setMouseGrabEnabled(handle, false);
            XWindow_setKeyboardGrabEnabled(handle, false);
        }
    }
    /* 嵌套弹层交接（对标 QApplicationPrivate::closePopup 的
       qapplication.cpp:3379-3386「A popup was closed, so the previous
       popup gets the focus … grabForPopup(popupWin->widget())」）：
       子菜单关闭后由仍存活的父菜单重新抓取鼠标+键盘，否则父菜单失去
       平台抓取，Esc/菜单外点击关闭随之失效。 */
    if (self->m_parentMenu && self->m_parentMenu->m_popupActive) {
        XWindow* parentHandle =
            XWidget_windowHandle((XWidget*)self->m_parentMenu);
        if (parentHandle) {
            XWindow_setMouseGrabEnabled(parentHandle, true);
            XWindow_setKeyboardGrabEnabled(parentHandle, true);
        }
    }
    /* 本菜单若为子菜单：清父菜单的展开记账，防父菜单悬挂本对象。 */
    if (self->m_parentMenu &&
        xmenu_ptrProp(self->m_parentMenu, XMENU_PROP_OPEN_SUB) == self)
        xmenu_removeProp(self->m_parentMenu, XMENU_PROP_OPEN_SUB);
    /* SP-07②：对标 QMenuPrivate::hideMenu 的
     * `menu->d_func()->causedPopup.widget = nullptr;`（qmenu.cpp:619-622）：
     * 菜单收起即恢复「上下文菜单」缺省（下次菜单栏弹出会重新置位）。 */
    XMenu_setCausedByMenuBar(self, false);
    xmenu_emitVoid(self, (size_t)XMenu_aboutToHide_signal);
    XWidget_hide((XWidget*)self);
    /* 焦点回交（对标 Qt closePopup 的焦点还原，qapplication.cpp:
       3368-3377）：弹出时 activateWindow 曾把应用焦点窗口指向菜单
       窗口；收起后若焦点仍滞留菜单窗口，按键会投递给已隐藏窗口，
       宿主顶层窗口重新激活以恢复按键链。 */
    {
        XWidget* host = XWidget_topLevelWidget((XWidget*)self);
        if (host && host != (XWidget*)self && host->m_isWindow &&
            XGuiApplication_focusWindow() ==
                (XWindow*)XWidget_windowHandle((XWidget*)self))
            XWidget_activateWindow(host);
    }
    /* 对标 Qt WA_DeleteOnClose：设置该属性的弹出菜单在关闭时自删。
       仅在交互关闭路径（动作触发/菜单外点击/Escape）执行；对象析构
       路径不经过本函数，无二次删除风险。同步删改为延迟：本函数由
       mouseRelease/keyPress/triggered 槽路径进入，aboutToHide 已在本帧
       发射，事件分发帧返回途中仍会访问本控件——立即释放 UAF，
       Qt 的 close() 自删即 deleteLater 语义。 */
    if (XWidget_testAttribute((XWidget*)self,
                              XWidgetAttribute_DeleteOnClose))
        XObject_deleteLater((XObject*)self);
}

/* 移动高亮到下一个/上一个可选条目；wrap 循环。 */
static void xmenu_moveActive(XMenu* self, int direction)
{
    int64_t count;
    int64_t index;
    int64_t next;
    int steps;

    if (!self || !self->m_actions)
        return;
    count = (int64_t)XVector_size_base(
        (const XContainer*)self->m_actions);
    if (count <= 0)
        return;
    index = -1;
    if (self->m_activeAction) {
        for (index = 0; index < count; ++index) {
            XAction** item = (XAction**)XVector_at_base(
                (XContainer*)self->m_actions, index);
            if (item && *item == self->m_activeAction)
                break;
        }
        if (index >= count)
            index = -1;
    }
    for (steps = 0; steps < (int)count; ++steps) {
        XAction** item;

        next = index + direction;
        if (next < 0)
            next = count - 1;
        else if (next >= count)
            next = 0;
        index = next;
        item = (XAction**)XVector_at_base((XContainer*)self->m_actions,
                                          index);
        if (item && *item && XAction_isEnabled(*item) &&
            XAction_isVisible(*item) && !XAction_isSeparator(*item)) {
            XMenu_setActiveAction(self, *item);
            xmenu_emitAction(self, (size_t)XMenu_hovered_signal, *item);
            return;
        }
    }
}

/* SizeHint 虚槽前置声明（《api命名风格》`*_base` 契约：业务体收编在
 * static VX* 槽内，经 class_init 注册虚表，对外唯一入口是
 * XWidget_sizeHint_base / XWidget_minimumSizeHint_base 虚分派；
 * 实现在下方「尺寸」节与 class_init 注册点前）。 */
static XSize VXMenu_sizeHint(const XWidget* self);

void XMenu_popup(XMenu* self, const XPoint* pos)
{
    XMenu_popup_2(self, pos, NULL);
}

void XMenu_popup_2(XMenu* self, const XPoint* pos, XAction* at)
{
    XSize hint;
    XRect rect;
    XPoint p;

    if (!self || self->m_popupActive)
        return;
    /* P3-22 卫生位：重新弹出时清掉上一轮残留的 NoMouseReplay（Qt 由
     * 内核在收到新鼠标事件时清位；X 侧弹出即视为新的一轮点击序）。 */
    XWidget_setAttribute((XWidget*)self, XWidgetAttribute_NoMouseReplay,
                         false);
    hint = VXMenu_sizeHint((const XWidget*)self);
    p.x = pos ? pos->x : 0;
    p.y = pos ? pos->y : 0;
    /* 对标 QMenu::popup(const QPoint&, QAction*)（qmenu.cpp:2301-2305 →
     * QMenuPrivate::popup，qmenu.cpp:2426-2450）：atAction 不是「高亮项」，
     * 而是**定位锚**——菜单上移「atAction 之前各条高度」使该条目正好落在
     * p 处（本机 Qt 6.8 探针：popup((100,100), second) 后菜单 y=75、
     * 第二行 y=25、activeAction 仍为 null）。折叠/隐藏条目按布局行号
     * 计入高度（与 xmenu_visualRow 同源）。 */
    if (at) {
        int index = xmenu_findIndex(self, at);
        int row = xmenu_visualRow(self, (int64_t)index);
        /* 锚行顶部 = 撕离把手条带 + 行偏移（actionRects 首行 base_y 含
         * tearoffHeight，qmenu.cpp:360-361），菜单整体上移同量。 */
        if (row >= 0)
            p.y -= xmenu_tearoffHeight(self) +
                   row * (self->m_actionHeight > 0
                              ? self->m_actionHeight : 20);
    }
    XRect_init(&rect, p.x, p.y,
               hint.width > 0 ? hint.width : 120,
               hint.height > 0 ? hint.height : 20);
    /* [屏幕钳制 2026-10-07] 对标 Qt QMenu::popup 的 adjustToDesktop 段
     * （qmenu.cpp：size boundedTo 屏幕尺寸，随后依屏幕边界回钳 x/y）：
     * 先按锚点所在屏可用区收敛宽高，再把 x/y 钳回屏内——屏幕边缘的
     * 菜单/子菜单不再溢出屏幕，超屏高的菜单收缩到可用区高（滚动
     * 降级留作后续扩展项）。 */
    {
        XScreen* screen = XGuiApplication_screenAt(&p);
        XRect avail;
        if (!screen)
            screen = XGuiApplication_primaryScreen();
        if (screen)
        {
            avail = XScreen_availableGeometry(screen);
            if (rect.width > avail.width) rect.width = avail.width;
            if (rect.height > avail.height) rect.height = avail.height;
            if (rect.x + rect.width > avail.x + avail.width)
                rect.x = avail.x + avail.width - rect.width;
            if (rect.y + rect.height > avail.y + avail.height)
            {
                rect.y = avail.y + avail.height - rect.height;
                if (rect.y < avail.y) rect.y = avail.y;
            }
            if (rect.x < avail.x) rect.x = avail.x;
            if (rect.y < avail.y) rect.y = avail.y;
        }
    }
    xmenu_emitVoid(self, (size_t)XMenu_aboutToShow_signal);
    XWidget_setGeometryRect((XWidget*)self, &rect);
    XWidget_show((XWidget*)self);
    /* 对标 Qt QWidgetPrivate::show_helper 的 Popup 分支（qwidget.cpp:
     * 8038-8043「new popups and tools need to be raised」）：弹层每次
     * show 都必须置顶。XWidget_raise→XWindow_raise 当前为平台无关
     * no-op（XWindow.c:2019 无平台 Z 序接口），而 X11 规范 MapWindow
     * 不改堆叠序（x11protocol.txt MapWindow 节）——菜单 X11 窗口若早
     * 于主窗口建立即永居其下，表现为「已映射、缓冲有内容、屏幕不可
     * 见」。平台唯一置顶通道是 requestActivate→XRaiseWindow
     * （XPlatformNativeWindow_posix.c:5144）；未映射窗口的激活在平台
     * 层挂起（m_deferredActivation，MapNotify 后补做），旧注释担忧的
     * BadMatch 已由该挂起机制消除。 */
    XWidget_activateWindow((XWidget*)self);
    XWidget_raise((XWidget*)self);
    /* 立即建立后备存储并完成首帧绘制上屏：菜单作为独立顶层窗口没有
     * 宿主帧泵，若不主动 flush，backingStore 一直为空、paintDevice 返回
     * NULL，弹出后内容空白。 */
    XWidget_flushBackingStore((XWidget*)self, NULL);
    /* 模态鼠标抓取（对标 QMenu 弹窗）：公共层立即设置直投目标；平台层
     * XGrabPointer 需要窗口已完成映射，因此延迟到 1ms 定时器（事件循环
     * 处理时窗口已映射）再执行，避免对未映射窗口抓取失败。
     * 键盘抓取同步建立（对标 Qt openPopup→grabForPopup 鼠标+键盘成对
     * 抓取，qapplication.cpp:3327-3396）——Esc/方向键直达菜单，修复
     * 「Esc 不关闭、点击外部不关闭」。 */
    XWidget_grabMouse((XWidget*)self);
    XWidget_grabKeyboard((XWidget*)self);
    if (self->m_grabTimer == XTIMER_INVALID_ID) {
        self->m_grabTimer = XObject_startTimer(
            (XObject*)self, 1u, XTimerType_PreciseTimer);
    }
    self->m_popupActive = true;
}

XAction* XMenu_exec(XMenu* self)
{
    /* 无参 exec 等价 `exec(pos, at = nullptr)`（Qt 同名内联转发，
       qmenu.cpp exec() → exec(QPoint(), nullptr) 口径）。 */
    return XMenu_exec_2(self, NULL, NULL);
}

XAction* XMenu_exec_2(XMenu* self, const XPoint* pos, XAction* at)
{
    bool deleteOnClose;
    XAction* result;

    if (!self)
        return NULL;
    /* exec 阻塞循环期间关闭路径仍在本帧事件分发中执行：若此时
       DeleteOnClose 自删，删除将处于对象自身事件分发帧，同步删 UAF。
       进入 exec 暂存并清除该属性，使菜单 exec 期间不自删，退出时按
       原状态兑现删除（与 XDialog_exec 同口径）。 */
    deleteOnClose = XWidget_testAttribute((XWidget*)self,
                                          XWidgetAttribute_DeleteOnClose);
    XWidget_setAttribute((XWidget*)self, XWidgetAttribute_DeleteOnClose,
                         false);
    self->m_execResult = NULL;
    /* 带位置/锚定动作弹出（对标 exec(const QPoint&, QAction*) 的
       popup(p, at) 前置）；pos==NULL 时 popup 按缺省位置处理。 */
    XMenu_popup_2(self, pos, at);
    while (self->m_popupActive)
        XCoreApplication_processEvents(XEventLoop_AllEvents);
    /* 先取结果再兑现删除：删除后不得再解引用 self。 */
    result = self->m_execResult;
    if (deleteOnClose)
        XClassDelete(self);
    return result;
}

/* ==================== P3-18：条目图标列（对标 maxIconWidth） ==================== */

/* 图标列宽 = 小图标尺寸(16) + 4（对标 QMenuPrivate::updateActionRects 的
 * `maxIconWidth = qMax<uint>(maxIconWidth, icone + 4)`，qmenu.cpp:376-380；
 * icone = PM_SmallIconSize = 16）。 */
#define XMENU_ICON_COLUMN_WIDTH 20
#define XMENU_ICON_PAINT_SIZE   16

/** @brief 菜单级图标列宽：任一可见非分隔条动作带「菜单中可见」的图标时
 *         返回列宽，否则 0。
 * @details 对标 qmenu.cpp:367-380 的 maxIconWidth 预扫（整列宽度对所有
 *          条目生效——有图标的菜单所有行文本起点统一右移，Qt 同口径）；
 *          门控加 XAction_isIconVisibleInMenu（台账 P3-18 定案：图标在
 *          菜单中被关闭的条目不贡献列宽；Qt 把该门控放在 initStyleOption
 *          清 opt.icon，净效果一致）。 */
static int xmenu_iconColumnWidth(const XMenu* self)
{
    int64_t i;
    int64_t n;

    if (!self || !self->m_actions)
        return 0;
    n = XVector_size_base((const XContainer*)self->m_actions);
    for (i = 0; i < n; ++i) {
        XAction** item = (XAction**)XVector_at_base(
            (const XContainer*)self->m_actions, i);
        XAction* action = item ? *item : NULL;
        const XString* path;

        if (!action || !XAction_isVisible(action) ||
            XAction_isSeparator(action) ||
            !XAction_isIconVisibleInMenu(action))
            continue;
        path = XAction_icon_const(action);
        if (path && XString_length_base(path) > 0)
            return XMENU_ICON_COLUMN_WIDTH;
    }
    return 0;
}

/* L5903 勾选列（对标 QStyleOptionMenuItem 的 checkable 列宽公式
 * qcommonstyle.cpp:4936-4962：`if (checkable && maxpmw < 20)
 * width += 20 - maxpmw`——勾选列与图标列合计封顶 20）。 */
#define XMENU_CHECK_COLUMN_WIDTH 20

/** @brief 菜单是否含可见可勾选条目（对标 QMenuPrivate::hasCheckableItems）。
 * @details L5903：预扫门与 maxIconWidth 同款（qmenu.cpp:371-373——
 *          `if (action->isSeparator() || !action->isVisible()) continue;
 *          hasCheckableItems |= action->isCheckable();`）。菜单级旗标：
 *          任一条目可勾选 ⇒ 所有条目文本起点统一右移（勾选列对所有行
 *          生效，同图标列口径）。 */
static bool xmenu_hasCheckableItems(const XMenu* self)
{
    int64_t i;
    int64_t n;

    if (!self || !self->m_actions)
        return false;
    n = XVector_size_base((const XContainer*)self->m_actions);
    for (i = 0; i < n; ++i) {
        XAction** item = (XAction**)XVector_at_base(
            (const XVector*)self->m_actions, i);
        XAction* action = item ? *item : NULL;

        if (!action || !XAction_isVisible(action) ||
            XAction_isSeparator(action))
            continue;
        if (XAction_isCheckable(action))
            return true;
    }
    return false;
}

/** @brief 勾选列宽：菜单含可见可勾选条目且图标列不足 20 时返回
 *         20−图标列宽，否则 0。
 * @details 对标 qcommonstyle.cpp:4957-4958 的
 *          `if (checkable && maxpmw < 20) width += 20 - maxpmw`——
 *          勾选列与图标列共享 20px 预算（图标列满 20 时勾选列折算为 0，
 *          Qt 以图标替代勾选指示，qfusionstyle.cpp:1491 的 icon.isNull()
 *          分支同口径）。 */
static int xmenu_checkColumnWidth(const XMenu* self)
{
    int iconCol = xmenu_iconColumnWidth(self);

    if (!xmenu_hasCheckableItems(self))
        return 0;
    return iconCol < XMENU_CHECK_COLUMN_WIDTH
        ? XMENU_CHECK_COLUMN_WIDTH - iconCol : 0;
}

/* ==================== 快捷键列（对标 QMenu 的 tabWidth / reservedShortcutWidth） ==================== */

/* 条目左右内边距：sizeHint 宽 = 文本列 + 快捷键列 + 左 6 + 右 18
 * （原公式的 `+ 24` 即 6 + 18，数值不变）。快捷键列右对齐到条目右缘
 * 减 XMENU_ITEM_RIGHT_MARGIN（= 文本区右缘），见 xmenu_drawShortcut。 */
#define XMENU_ITEM_LEFT_MARGIN  6
#define XMENU_ITEM_RIGHT_MARGIN 18

/** @brief 动作快捷键显示文本的实测宽（无快捷键/NULL/空文本返回 0）。
 * @details 度量字体取菜单字体（对标 Qt 的 qfm = q->fontMetrics()，
 *          qmenu.cpp:417-426 的 `horizontalAdvance(seq.toString(...))`）。
 *          显示文本按 Qt 口径解析：text 内嵌 '\t' 后缀优先于显式
 *          shortcutText（xmenu_actionView；qmenu.cpp:417-420/:1636-1640）。
 * @param self 菜单对象（上下文门控判定）；可为 NULL。
 * @param action 动作借用指针；可为 NULL。
 * @param font 度量字体（借用）；可为 NULL。
 * @return 文本宽（像素）；无快捷键返回 0。 */
static int xmenu_actionShortcutWidth(const XMenu* self,
                                     const XAction* action,
                                     const XFont* font)
{
    XMenuActionView view;

    if (!action || !font)
        return 0;
    xmenu_actionView(self, action, &view);
    if (!view.m_shortcut || !view.m_shortcut[0])
        return 0;
    return XPainter_textWidth(font, view.m_shortcut);
}

/** @brief 菜单级快捷键列宽（对标 QMenuPrivate::tabWidth 的最终值：
 *         可见普通条目快捷键显示文本实测宽的最大值）。
 * @details 整列宽在 sizeHint 末尾再加（qmenu.cpp:456
 *          `max_column_width += tabWidth`）；绘制路径用本函数取列宽作
 *          是否预留的开关，见 xmenu_drawShortcut。空文本/隐藏条目/
 *          分隔条不贡献列宽。
 * @param self 菜单对象；可为 NULL。
 * @param font 度量字体（借用）；可为 NULL。
 * @return 快捷键列宽（像素）；无快捷键条目返回 0。 */
static int xmenu_shortcutColumnWidth(const XMenu* self, const XFont* font)
{
    int64_t i;
    int64_t n;
    int maxWidth = 0;

    if (!self || !self->m_actions || !font)
        return 0;
    n = XVector_size_base((const XContainer*)self->m_actions);
    for (i = 0; i < n; ++i) {
        XAction** item = (XAction**)XVector_at_base(self->m_actions, i);
        XAction* action = item ? *item : NULL;
        int width;

        if (!action || !XAction_isVisible(action) ||
            XAction_isSeparator(action))
            continue;
        width = xmenu_actionShortcutWidth(self, action, font);
        if (width > maxWidth)
            maxWidth = width;
    }
    return maxWidth;
}

/** @brief 快捷键文本颜色（对齐样式层条目标题色：选中 HighlightedText、
 *         否则 WindowText；禁用取 Mid）。
 * @details 与 XCommonStyle.c:3632-3636 的标题取色同源（selected →
 *          HighlightedText，否则 WindowText，!enabled → Mid），对齐
 *          qfusionstyle.cpp:1548-1551 先按 selected 选 pen、:1589 用同一
 *          pen 画快捷键。深色调色板下 WindowText=(240,240,240)
 *          （XPalette.c:217），不会出现黑字落深底不可见。
 * @param self 菜单对象（取调色板）；可为 NULL。
 * @param action 条目动作（取 enabled）；可为 NULL。
 * @param selected 条目是否高亮/选中。
 * @return ARGB 颜色；调色板无该色时回退白（选中）/黑（未选中）。 */
static uint32_t xmenu_shortcutColor(const XMenu* self, const XAction* action,
                                    bool selected)
{
    uint32_t color = 0;

    if (!self || !action)
        return selected ? 0xFFFFFFFFu : 0xFF000000u;
#if XPALETTE_ON
    {
        XPalette palette = XWidget_palette((const XWidget*)self);
        XPaletteColorRole role = selected ? XPaletteColorRole_HighlightedText
                                          : XPaletteColorRole_WindowText;
        XColor c;

        if (!XAction_isEnabled(action))
            role = XPaletteColorRole_Mid;
        c = XPalette_color(&palette, XPaletteColorGroup_Current, role);
        color = XColor_rgba(&c);
    }
#endif
    if (color == 0)
        color = selected ? 0xFFFFFFFFu : 0xFF000000u;
    return color;
}

/**
 * @brief 在条目右侧预留的快捷键列内右对齐绘制快捷键文本（空则不画）。
 * @details 对齐 qfusionstyle.cpp:1567-1589：文本矩形宽度扣除
 *          reservedShortcutWidth，快捷键画在文本区右侧的预留列，且与
 *          标题同一 pen（调用方按调色板/选中态算好 color）。列右缘 =
 *          条目右缘 − XMENU_ITEM_RIGHT_MARGIN，与 VXMenu_sizeHint 的
 *          加宽公式同源。
 * @param painter 目标绘制器；可为 NULL。
 * @param shortcutUtf8 快捷键显示文本（借用；由 xmenu_actionView 解析
 *                     tab 内嵌/上下文门控后的结果）；可为 NULL/空。
 * @param cell 条目行矩形；可为 NULL。
 * @param shortcutColumn 菜单级快捷键列宽；≤0 表示无快捷键列，不画。
 * @param font 菜单字体（借用，度量/基线用）。
 * @param color 文本颜色（ARGB）。
 */
static void xmenu_drawShortcut(XPainter* painter, const char* shortcutUtf8,
                               const XRect* cell, int shortcutColumn,
                               const XFont* font, uint32_t color)
{
    const char* utf8 = shortcutUtf8;
    int width;
    int x;
    int y;

    if (!painter || !cell || !font || shortcutColumn <= 0)
        return;
    if (!utf8 || !utf8[0])
        return;
    width = XPainter_textWidth(font, utf8);
    if (width <= 0)
        return;
    x = cell->x + cell->width - XMENU_ITEM_RIGHT_MARGIN - width;
    if (x < cell->x + XMENU_ITEM_LEFT_MARGIN)
        x = cell->x + XMENU_ITEM_LEFT_MARGIN;
    y = cell->y + (cell->height - XPainter_textHeight(font)) / 2 +
        XPainter_textAscent(font);
    XPainter_drawText(painter, x, y, utf8, color);
}

/** @brief 在 (x, 行内垂直居中) 画动作图标（P3-18②）。
 * @details 解码链与 XTabBar 页签图标同款：XIcon_init_file_2 →
 *          XIcon_pixmap → XPixmap_toImage → XPainter_drawImage；
 *          isIconVisibleInMenu 关闭/路径为空/解码失败一律不画。 */
static void xmenu_drawActionIcon(const XAction* action, XPainter* painter,
                                 int x, int y, int cellHeight)
{
    const XString* path;
    const char* utf8;
    XIcon icon;
    XPixmap pixmap;
    XImage image;

    if (!action || !painter || cellHeight <= 0)
        return;
    if (!XAction_isIconVisibleInMenu(action))
        return;
    path = XAction_icon_const(action);
    if (!path || XString_length_base(path) == 0)
        return;
    utf8 = XString_toUtf8((XString*)path);
    if (!utf8 || !utf8[0])
        return;
    XIcon_init_file_2(&icon, utf8);
    if (XIcon_isNull(&icon)) {
        XClassDeinit((XClass*)&icon);
        return;
    }
    XPixmap_init(&pixmap);
    XIcon_pixmap(&icon, XMENU_ICON_PAINT_SIZE, XMENU_ICON_PAINT_SIZE,
                 XIconMode_Normal, XIconState_Off, &pixmap);
    XImage_init(&image);
    XPixmap_toImage(&pixmap, &image);
    if (XImage_width(&image) > 0 && XImage_height(&image) > 0) {
        int iy = y + (cellHeight - XImage_height(&image)) / 2;
        if (iy < y)
            iy = y;
        XPainter_drawImage(painter, &image, x, iy);
    }
    XClassDeinit((XClass*)&image);
    XClassDeinit((XClass*)&pixmap);
    XClassDeinit((XClass*)&icon);
}

/** @brief 条目行是否与 PAINT 脏区相交（局部刷新的行级跳过）。
 *  @details dirty 为 NULL 时（公开 XMenu_drawContents 整幅绘制 / 裁剪
 *          编译开关关闭）恒真，绘制路径与引入局部刷新前完全一致。
 *          探测矩形在行下缘外再放一档图标高：条目图标垂直居中后可能
 *          越过行底（xmenu_drawActionIcon 的 iy 只钳上界），不放会漏画
 *          脏区紧贴行底外的图标像素。
 *  @param cell 条目行矩形（控件局部坐标）。
 *  @param dirty PAINT 事件矩形（控件局部坐标；NULL=整幅）。
 *  @return 该行需要绘制返回 true。 */
static bool xmenu_cellNeedsPaint(const XRect* cell, const XRect* dirty)
{
    XRect probe;

    if (!dirty)
        return true;
    probe = *cell;
    probe.height += XMENU_ICON_PAINT_SIZE;
    return XRect_intersects(&probe, dirty);
}

/* ==================== 尺寸（对标 QMenu::sizeHint） ==================== */

/* SizeHint 虚槽体（对标 QMenu::sizeHint；《api命名风格》`*_base` 契约：
 * 业务实现只放 VX* 槽，经 XMenu_class_init 注册虚表，对外唯一入口是
 * XWidget_sizeHint_base 虚分派，不再设无后缀公开函数与转发桥）。 */
static XSize VXMenu_sizeHint(const XWidget* self)
{
    XSize out;
    const XMenu* menu = (const XMenu*)self;
    XFont font;
    int64_t count;
    int64_t i;
    int maxWidth;
    int shortcutCol = 0;

    XSize_init(&out, 0, 0);
    if (!menu)
        return out;
    count = menu->m_actions
                ? (int64_t)XVector_size_base(
                      (const XContainer*)menu->m_actions)
                : 0;
    font = XWidget_font((XWidget*)menu);
    maxWidth = 0;
    /* P3-18③：有「菜单中可见」图标的条目存在时整列右移（Qt 的
     * sizeFromContents(CT_MenuItem) 把 maxIconWidth 计入每条宽度，
     * qmenu.cpp:435-466）。L5903：菜单含可见可勾选条目时勾选列同样
     * 计入每条宽度（qcommonstyle.cpp:4957-4958 的 20−maxIconWidth
     * 折算——与图标列共享 20px 预算，不叠加）。 */
    {
        int iconCol = xmenu_iconColumnWidth(menu);
        int checkCol = xmenu_checkColumnWidth(menu);
        /* SP-07：快捷键列宽按菜单字体实测，且按 Qt 的**逐条累计**口径
         * 参与每条宽度（见循环内注释）；shortcutCol 在循环中累计成
         * 最终 tabWidth，末尾整列加宽（qmenu.cpp:456）。 */
        for (i = 0; i < count; ++i) {
            XAction** item = (XAction**)XVector_at_base(
                (XContainer*)menu->m_actions, i);
            const XString* label;
            if (!item || !*item || !XAction_isVisible(*item))
                continue;
            label = XAction_text_const(*item);
            /* 宽只取**参与绘制文本**的条目：普通分隔条不贡献宽度；带文本的
             * 节标题（addSection）与普通动作一样计文本宽（Qt 的
             * updateActionRects 对 separator+text 同样量 text 宽）。 */
            if (XAction_isSeparator(*item) &&
                (!label || XString_length_base(label) == 0))
                continue;
            {
                XMenuActionView view;
                int width;
                int scWidth;

                /* SP-07：正文/快捷键列按 Qt 口径拆分——text 内嵌 '\t'
                 * 后缀优先于显式 shortcutText（qmenu.cpp:417-420/:1636）。 */
                xmenu_actionView(menu, *item, &view);
                scWidth = (view.m_shortcut && view.m_shortcut[0])
                              ? XPainter_textWidth(&font, view.m_shortcut)
                              : 0;
                width = XPainter_textWidth(&font, view.m_text) + iconCol +
                        checkCol;
                if (scWidth > 0 || view.m_hasTextAccel) {
                    /* Qt 的 per-item partial reservedShortcutWidth：
                     * initStyleOption 在 qmenu.cpp:405 早于本条快捷键的
                     * 累计（:419/:425），故本条只拿到**上一条为止**的
                     * tabWidth；本条快捷键在本条之后才并入累计。CT_MenuItem
                     * 对带快捷文本的条目加该 partial 值
                     * （qfusionstyle.cpp:3056-3057），最后整列再加最终
                     * tabWidth（qmenu.cpp:456）⇒ 菜单宽随动作顺序变化。
                     * `view.m_hasTextAccel`：text 含 tab 但后缀为空时 Qt 仍走
                     * 「contains('\t')」分支（不叠子菜单箭头宽，:3056）。 */
                    width += shortcutCol;
                    if (scWidth > shortcutCol)
                        shortcutCol = scWidth;
                } else if (XAction_menu(*item)) {
                    /* 子菜单箭头与快捷列二选一：带快捷文本的条目按快捷列
                     * 计，不再叠加 16px 箭头宽（qfusionstyle.cpp:3056-3059
                     * 的 `if (text.contains('\t')) ... else if (SubMenu)`）。 */
                    width += 16;
                }
                if (width > maxWidth)
                    maxWidth = width;
            }
        }
    }
    XClassDeinit(&font);
    /* SP-07：宽度 = 文本列 + 快捷键列 + 左 6 + 右 18。快捷键列整列加宽，
     * 与 Qt `max_column_width += tabWidth`（qmenu.cpp:456）同口径。 */
    out.width = maxWidth + shortcutCol +
                XMENU_ITEM_LEFT_MARGIN + XMENU_ITEM_RIGHT_MARGIN;
    /* SP-07③：Fusion `QFusionStyle::sizeFromContents(CT_MenuItem)` 对每个
     * 条目钳 `newSize.setWidth(qMax:int(newSize.width(),
     * QStyleHelper::dpiScaled(120, dpi)))`（qfusionstyle.cpp:3087），随后
     * QMenu 才 `max_column_width += tabWidth`（qmenu.cpp:456）。X 的菜单级
     * 列宽 = maxItem + tabWidth ⇒ 在**加 tabWidth 之前**把列宽下限钳到
     * dpiScaled(120)；空菜单（无布局行）不钳（Qt 空 actionRects 无下限）。
     * 只对 Fusion 生效：QCommonStyle 的 CT_MenuItem 无该分支。 */
#if XSTYLE_ON
    if (xmenu_styleIsFusion(menu) && xmenu_layoutRowCount(menu) > 0) {
        int minColumn = XStyle_dpiScaled(120, NULL);
        int column = maxWidth + XMENU_ITEM_LEFT_MARGIN +
                     XMENU_ITEM_RIGHT_MARGIN;
        if (column < minColumn)
            column = minColumn;
        out.width = column + shortcutCol;
    }
#endif
    /* 高 = 撕离把手条带 + 参与布局的视觉行数 × 条目高：折叠的分隔条/
     * 隐藏动作不占行（QMenu::sizeHint 取 actionRects 并集——tearoff 条
     * 带计入 actionRects 高度预算，qmenu.cpp:2260-2276 + 457）。 */
    out.height = xmenu_tearoffHeight(menu) +
                 xmenu_layoutRowCount(menu) *
                     (menu->m_actionHeight > 0 ? menu->m_actionHeight : 20);
    return out;
}

/* ==================== 虚槽实现（绘制与交互） ==================== */

/** @brief 绘制分隔条/节标题（对标 Fusion CE_MenuItem 的 Separator 分支，
 *         qfusionstyle.cpp:1424-1441）：带文本时节标题画在左侧，分隔线
 *         从其右侧延伸到右边距；无文本时只画居中分隔线。
 * @param self 菜单对象（取字体）。
 * @param painter 目标绘制器。
 * @param action 分隔动作（文本可空）。
 * @param cell 条目矩形（已含行偏移）。 */
static void xmenu_drawSeparator(const XMenu* self, XPainter* painter,
                                const XAction* action, const XRect* cell)
{
    const XString* label = XAction_text_const(action);
    const char* text = label ? XString_toUtf8((XString*)label) : NULL;
    const int margin = 6;
    int lineX = cell->x + margin;
    const int lineRight = cell->x + cell->width - margin;
    int lineY = cell->y + cell->height / 2;

    if (text && text[0]) {
        XFont font = XWidget_font((XWidget*)self);
        int textWidth;
        XPainter_setFont(painter, &font);
        textWidth = XPainter_textWidth(&font, text);
        XPainter_drawText(painter, cell->x + margin,
                          cell->y + (cell->height -
                                     XPainter_textHeight(&font)) / 2 +
                              XPainter_textAscent(&font),
                          text, 0xFF505050u);
        XClassDeinit(&font);
        lineX += textWidth + margin;
    }
    if (lineRight > lineX) {
        XRect line;
        XRect_init(&line, lineX, lineY, lineRight - lineX, 1);
        XPainter_fillRect(painter, &line, 0xFFA0A0A0u);
    }
}

/** @brief 菜单绘制体（可带 PAINT 脏区；公开整幅入口为
 *         XMenu_drawContents）。
 *  @details dirty 非 NULL 时跳过与脏区不相交的条目行（行级跳过，配合
 *          paintEvent 的 XPainter_setClipRect 把悬停高亮重绘收敛到脏区）；
 *          dirty 为 NULL 时逐像素按整幅绘制（离屏渲染/测试口径不变）。
 *  @param self 菜单对象；可为 NULL。
 *  @param painter 目标绘制器；可为 NULL。
 *  @param dirty PAINT 事件矩形借用（控件局部坐标）；NULL 表示整幅。 */
static void xmenu_drawContentsClipped(XMenu* self, XPainter* painter,
                                      const XRect* dirty)
{
    XRect rect;
    XFont font;
    int64_t count;
    int64_t i;
    int iconColumn;
    int checkColumn; /* L5903：勾选列宽（自绘回退分支）。 */
    int shortcutColumn; /* SP-07：快捷键列宽（自绘回退分支）。 */

    if (!self || !painter)
        return;
    rect = XWidget_rect((XWidget*)self);
#if XSTYLE_ON
    if (XWidget_style((const XWidget*)self) != NULL) {
        /* Fusion/公共接管：菜单面板 + 条目走 PE_PanelMenu/CE_MenuItem
         * （分隔线保留原实现；选中项 highlight + HighlightedText）。 */
        XStyle* style = XWidget_style((const XWidget*)self);
        XStyleOption panel;
        int64_t n;
        int64_t k;
        int iconCol;
        int checkCol;
        int shortcutCol;
        bool menuHasCheckable;
        int tearH = xmenu_tearoffHeight(self);
        XStyleOption_init(&panel, XStylePE_PanelMenu);
        panel.m_rect = rect;
        panel.m_state = XWidget_isEnabled((XWidget*)self)
            ? XStyleState_Enabled : 0;
#if XPALETTE_ON
        panel.m_palette = XWidget_palette((XWidget*)self);
#endif
        XPainter_fillRect(painter, &rect, 0xFFF0F0F0u);
        /* 撕离把手条带必须在背景填充**之后**画（后画者胜；首次实现
         * 画在 fillRect 之前被整矩形背景无条件盖掉——复核 2026-11-15）。
         * 撕离副本窗不画——Qt「撕离副本不含把手」，qmenu.cpp:2076-2078。 */
        xmenu_drawTearOffHandle(self, painter, &rect);
        font = XWidget_font((XWidget*)self);
        XPainter_setFont(painter, &font);
        iconCol = xmenu_iconColumnWidth(self);
        /* L5903：菜单级旗标（任一可见条目可勾选）随条目选项下发，
         * 供样式层 CT_MenuItem 同款列宽/勾选指示消费。 */
        menuHasCheckable = xmenu_hasCheckableItems(self);
        checkCol = xmenu_checkColumnWidth(self);
        /* SP-07：菜单级快捷键列宽（与 VXMenu_sizeHint 同源同参）。 */
        shortcutCol = xmenu_shortcutColumnWidth(self, &font);
        n = self->m_actions
                ? (int64_t)XVector_size_base((const XContainer*)self->m_actions)
                : 0;
        for (k = 0; k < n; ++k) {
            XAction** it = (XAction**)XVector_at_base(
                (XContainer*)self->m_actions, k);
            XAction* act = it ? *it : NULL;
            XRect cell;
            int row;
            if (!act) continue;
            /* 行号按布局口径（折叠/隐藏条目不占行，gaps 195）；条目区
             * 在撕离把手条带之下（updateActionRects base_y 口径）。 */
            row = xmenu_visualRow(self, k);
            if (row < 0) continue;
            XRect_init(&cell, rect.x,
                       rect.y + tearH + row * self->m_actionHeight,
                       rect.width, self->m_actionHeight);
            /* [局部刷新 2026-11-22] 行级跳过：与 PAINT 脏区不相交的条目
             * 不画（文字整形/省略号计算的开销裁剪兜不住）。cell 是全宽
             * 行矩形，条目绘制（背景/文本/箭头/图标）均落在该行内或
             * 行下一档图标高内，跳过不影响脏区内像素。 */
            if (!xmenu_cellNeedsPaint(&cell, dirty))
                continue;
            if (XAction_isSeparator(act)) {
                xmenu_drawSeparator(self, painter, act, &cell);
                continue;
            }
            {
                /* P3-16/18：升级为派生选项 XStyleOptionMenuItem——
                 * m_menuItemType（DefaultItem 粗体由样式层消费，B2 串行；
                 * SubMenu 对标 QMenu::initStyleOption 的子菜单条目分类）、
                 * m_maxIconWidth（图标列有效值：无可见图标为 0，样式层
                 * 按此右移文本，qfusionstyle 同口径）。 */
                XStyleOptionMenuItem mi;
                XMenuActionView view;
                const char* label;
                char elided[1024];
                bool selected = (act == self->m_activeAction);
                /* SP-07：正文/快捷键列按 Qt 口径拆分（tab 内嵌优先于显式
                 * shortcutText，qmenu.cpp:417-420/:1636-1640）。 */
                xmenu_actionView(self, act, &view);
                label = view.m_text;
                XStyleOptionMenuItem_init(&mi, XStyleCE_MenuItem);
                mi.m_base.m_rect = cell;
                mi.m_base.m_state = XAction_isEnabled(act)
                    ? XStyleState_Enabled : 0;
                if (selected) {
                    mi.m_base.m_state |= XStyleState_Selected;
                    mi.m_base.m_selected = true;
                }
                mi.m_base.m_text = label;
                /* SP-07：标题按预留的快捷键列收窄并 ElideMiddle（Qt
                 * qfusionstyle.cpp:1567-1569 的 textRect 扣除
                 * reservedShortcutWidth、:1605-1607 的 elidedText）——
                 * 屏幕钳窄/运行期文本变长时标题不压到快捷键列上。 */
                if (shortcutCol > 0 && label && label[0]) {
                    int avail = cell.width - iconCol - 4 - checkCol -
                                shortcutCol - XMENU_ITEM_RIGHT_MARGIN;
                    if (avail < 0)
                        avail = 0;
                    mi.m_base.m_text = XCommonStyle_elideText(
                        elided, (int)sizeof(elided), label,
                        (int)XAbstractItemViewTextElideMode_ElideMiddle,
                        avail, &font);
                }
                if (XAction_menu(act))
                    mi.m_menuItemType = XStyleOptionMenuItemType_SubMenu;
                else if (act == self->m_defaultAction)
                    mi.m_menuItemType =
                        XStyleOptionMenuItemType_DefaultItem;
                mi.m_maxIconWidth = iconCol;
                mi.m_menuHasCheckableItems = menuHasCheckable;
                /* SP-07：快捷键列宽随选项下发（对标 option->reservedShortcutWidth，
                 * qmenu.cpp:1644）；文本区收窄与绘制由菜单侧承载。 */
                mi.m_reservedShortcutWidth = shortcutCol;
                if (!XAction_isCheckable(act)) {
                    mi.m_checkType =
                        XStyleOptionMenuItemCheckType_NotCheckable;
                } else {
                    const XActionGroup* group =
                        (const XActionGroup*)XAction_actionGroup(act);
                    mi.m_checkType =
                        (group && XActionGroup_isExclusive(group))
                            ? XStyleOptionMenuItemCheckType_Exclusive
                            : XStyleOptionMenuItemCheckType_NonExclusive;
                    mi.m_checked = XAction_isChecked(act);
                }
                /* P3-18③：图标列在菜单侧承载——传给样式的条目矩形收窄
                 * 到图标列右侧（样式在此起点画文本），图标本体由本函数在
                 * 收窄区外侧自画（见 drawControl 之后）。 */
                if (iconCol > 0) {
                    XRect_init(&mi.m_base.m_rect, cell.x + iconCol, cell.y,
                               cell.width - iconCol > 0
                                   ? cell.width - iconCol : 0,
                               cell.height);
                }
#if XPALETTE_ON
                mi.m_base.m_palette = XWidget_palette((XWidget*)self);
#endif
                XStyle_drawControl_base(style, XStyleCE_MenuItem, &mi.m_base,
                                        painter, (XWidget*)self);
                if (iconCol > 0)
                    xmenu_drawActionIcon(act, painter, rect.x + 6, cell.y,
                                         self->m_actionHeight);
                /* SP-07：快捷键文本右对齐画在预留列（空则不画），颜色与
                 * 样式层标题同源（选中 HighlightedText / 否则 WindowText）。
                 * 文本由 xmenu_actionView 按 tab/上下文门控解析。 */
                xmenu_drawShortcut(painter, view.m_shortcut, &cell,
                                   shortcutCol, &font,
                                   xmenu_shortcutColor(self, act, selected));
            }
        }
        XClassDeinit(&font);
        return;
    }
#endif /* XSTYLE_ON */
    XPainter_fillRect(painter, &rect, 0xFFF0F0F0u);
    /* 撕离把手条带在背景填充之后画（同样式路径的顺序纪律）；
     * 撕离副本窗不画（tearoffHeight=0 兜底）。 */
    xmenu_drawTearOffHandle(self, painter, &rect);
    font = XWidget_font((XWidget*)self);
    XPainter_setFont(painter, &font);
    count = self->m_actions
                ? (int64_t)XVector_size_base(
                      (const XContainer*)self->m_actions)
                : 0;
    iconColumn = xmenu_iconColumnWidth(self);
    /* L5903：勾选列宽（20−图标列折算；样式分支同源公式）。 */
    checkColumn = xmenu_checkColumnWidth(self);
    /* SP-07：菜单级快捷键列宽（与 VXMenu_sizeHint 同源同参）。 */
    shortcutColumn = xmenu_shortcutColumnWidth(self, &font);
    for (i = 0; i < count; ++i) {
        XAction** item = (XAction**)XVector_at_base(
            (XContainer*)self->m_actions, i);
        XAction* action = item ? *item : NULL;
        XRect cell;
        int row;
        int y;

        if (!action)
            continue;
        row = xmenu_visualRow(self, i);
        if (row < 0)
            continue;
        /* 条目区在撕离把手条带之下（updateActionRects base_y 口径，
         * qmenu.cpp:360-361）。 */
        y = rect.y + xmenu_tearoffHeight(self) +
            row * self->m_actionHeight;
        XRect_init(&cell, rect.x, y, rect.width, self->m_actionHeight);
        /* [局部刷新 2026-11-22] 同行级跳过（自绘回退分支）：脏区外的
         * 条目整行不画，脏区内的像素由 clip + 未跳过行保证。 */
        if (!xmenu_cellNeedsPaint(&cell, dirty))
            continue;
        if (XAction_isSeparator(action)) {
            xmenu_drawSeparator(self, painter, action, &cell);
            continue;
        }
        if (action == self->m_activeAction)
            XPainter_fillRect(painter, &cell, 0xFFB0C4DEu);
        {
            XMenuActionView view;
            const char* text;
            const XFont* drawFont = &font;
            XFont boldFont;
            char elided[1024];
            bool bold = (action == self->m_defaultAction);
            int ascent;
            int textX;
            uint32_t color;

            /* SP-07：正文/快捷键列按 Qt 口径拆分（tab 内嵌优先于显式
             * shortcutText，qmenu.cpp:417-420/:1636-1640）。 */
            xmenu_actionView(self, action, &view);
            text = view.m_text;
            /* P3-18②：图标列在文本起点左侧（列宽内垂直居中）。 */
            if (iconColumn > 0)
                xmenu_drawActionIcon(action, painter, rect.x + 6, y,
                                     self->m_actionHeight);
            /* L5903：勾选指示（自绘回退分支；语义与样式层 xcs_drawMenuItem
             * 勾选分支同口径——Exclusive 选中实心圆点 / 非独占空框+对勾，
             * qfusionstyle.cpp:1447-1500）。 */
            if (checkColumn > 0 && XAction_isCheckable(action)) {
                const XActionGroup* group =
                    (const XActionGroup*)XAction_actionGroup(action);
                bool exclusive = group && XActionGroup_isExclusive(group);
                bool checked = XAction_isChecked(action);
                uint32_t fg = XAction_isEnabled(action)
                    ? 0xFF000000u : 0xFF808080u;
                XRect box;
                XRect_init(&box, rect.x + 6 + 3,
                           y + (self->m_actionHeight - 13) / 2, 13, 13);
                if (box.y < y) box.y = y;
                if (exclusive) {
                    if (checked) {
                        /* 实心圆点（逐行收窄填充，无形状层回退同款）。 */
                        int cx = box.x + box.width / 2;
                        int cy = box.y + box.height / 2;
                        int rad = box.height * 7 / 10 / 2;
                        int r2;
                        if (rad < 2) rad = 2;
                        for (r2 = 0; r2 < rad * 2; ++r2) {
                            int hw = (int)(0.8 * (rad - r2));
                            if (hw < 1) hw = 1;
                            XPainter_fillRect(painter,
                                &(XRect){cx - hw, cy - rad + r2,
                                         hw * 2 + 1, 1}, fg);
                        }
                    }
                } else {
                    /* 空框；选中补对勾（与 xcs_drawIndicatorCheckBox 同形）。 */
                    XPainter_fillRect(painter,
                        &(XRect){box.x, box.y, box.width, 1}, fg);
                    XPainter_fillRect(painter,
                        &(XRect){box.x, box.y, 1, box.height}, fg);
                    XPainter_fillRect(painter,
                        &(XRect){box.x, box.y + box.height - 1,
                                 box.width, 1}, fg);
                    XPainter_fillRect(painter,
                        &(XRect){box.x + box.width - 1, box.y, 1,
                                 box.height}, fg);
                    if (checked) {
                        XPainter_setPen(painter, fg);
                        XPainter_drawLine(painter, box.x + 3, box.y + 7,
                                          box.x + 6, box.y + 10);
                        XPainter_drawLine(painter, box.x + 6, box.y + 10,
                                          box.x + 10, box.y + 3);
                    }
                }
            }
            /* P3-16 自绘分支：缺省动作用粗体（对标 Fusion CE_MenuItem
             * 的 DefaultItem 分支 qfusionstyle.cpp:1502-1512
             * `QFont f = opt->font; f.setBold(true)`）。 */
            if (bold) {
                boldFont = XWidget_font((XWidget*)self);
                XFont_setBold(&boldFont, true);
                XPainter_setFont(painter, &boldFont);
                drawFont = &boldFont;
            }
            /* SP-07：标题按预留的快捷键列收窄并 ElideMiddle（同样式分支，
             * Qt qfusionstyle.cpp:1567-1569 + :1605-1607）——窗口被屏幕
             * 钳窄或运行期文本变长时标题不压到快捷键列上。样式关闭的
             * 构建没有公共省略设施，保持旧口径不省略。 */
#if XSTYLE_ON
            if (shortcutColumn > 0 && text[0]) {
                int avail = cell.width - (6 + iconColumn + checkColumn) -
                            shortcutColumn - XMENU_ITEM_RIGHT_MARGIN;
                if (avail < 0)
                    avail = 0;
                text = XCommonStyle_elideText(
                    elided, (int)sizeof(elided), text,
                    (int)XAbstractItemViewTextElideMode_ElideMiddle, avail,
                    drawFont);
            }
#endif
            /* L5903：文本起点随勾选列右移（同 P3-18③ 图标列口径）。 */
            textX = rect.x + 6 + iconColumn + checkColumn;
            ascent = XPainter_textAscent(drawFont);
            color = XAction_isEnabled(action) ? 0xFF000000u : 0xFF808080u;
            XPainter_drawText(painter, textX,
                              y + (self->m_actionHeight -
                                   XPainter_textHeight(drawFont)) /
                                      2 +
                                  ascent,
                              text, color);
            if (bold) {
                /* 恢复普通字重：后续条目/子菜单箭头不继承粗体。 */
                XPainter_setFont(painter, &font);
                XClassDeinit(&boldFont);
            }
        }
        /* SP-07：快捷键文本右对齐画在预留列（空则不画；子菜单箭头的
         * 5px 三角形在右缘 −14..−9，列右缘 −18 留 4px 间隙不重叠）。
         * 回退分支背景是固定浅色（本函数自绘口径），快捷键保持黑/灰，
         * 与同分支标题色一致；样式分支走调色板（见上方）。 */
        {
            XMenuActionView scView;

            xmenu_actionView(self, action, &scView);
            xmenu_drawShortcut(painter, scView.m_shortcut, &cell,
                               shortcutColumn, &font,
                               XAction_isEnabled(action)
                                   ? 0xFF000000u : 0xFF808080u);
        }
        if (XAction_menu(action)) {
            int arrowX = rect.x + rect.width - 14;
            int arrowY = y + (self->m_actionHeight / 2) - 2;
            XRect tri;
            XRect_init(&tri, arrowX + 2, arrowY, 1, 1);
            XPainter_fillRect(painter, &tri, 0xFF606060u);
            XRect_init(&tri, arrowX + 1, arrowY + 1, 3, 1);
            XPainter_fillRect(painter, &tri, 0xFF606060u);
            XRect_init(&tri, arrowX, arrowY + 2, 5, 1);
            XPainter_fillRect(painter, &tri, 0xFF606060u);
            XRect_init(&tri, arrowX + 1, arrowY + 3, 3, 1);
            XPainter_fillRect(painter, &tri, 0xFF606060u);
            XRect_init(&tri, arrowX + 2, arrowY + 4, 1, 1);
            XPainter_fillRect(painter, &tri, 0xFF606060u);
        }
    }
    XClassDeinit(&font);
}

void XMenu_drawContents(XMenu* self, XPainter* painter)
{
    /* 公开离屏绘制入口：不带 PAINT 脏区，整幅绘制（行为与局部刷新前
     * 逐像素一致）；带脏区的局部刷新路径在 VXMenu_paintEvent 内走
     * xmenu_drawContentsClipped。 */
    xmenu_drawContentsClipped(self, painter, NULL);
}

static void VXMenu_paintEvent(XWidget* self, XEvent* event)
{
#if !XWINDOWEVENT_ON
    (void)self;
    (void)event;
    return;
#else
    XMenu* menu = (XMenu*)self;
    XImage* image;
    XPoint offset;
    XPainter painter;
#if XPAINTER_CLIP_ON
    XRect dirty;
#endif

    if (!menu || !event || XEvent_type(event) != XEVENT_TYPE_PAINT)
        return;
    image = XWidget_paintImage(self);
    if (!image)
        return;
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, image)) {
        XPainter_deinit(&painter);
        return;
    }
    offset = XWidget_paintOffset(self);
    if (offset.x != 0 || offset.y != 0)
        XPainter_translate(&painter, (float)offset.x, (float)offset.y);
#if XPAINTER_CLIP_ON
    /* [局部刷新 2026-11-22] 消费 PAINT 矩形（对标 Qt drawWidget 的
     * systemClip；与 XPushButton.c:847-850、XTreeView.c:2750-2756
     * 同范式）：先裁剪到脏区，再按行跳过不相交条目。事件矩形是控件
     * 局部坐标，在 translate 之后设置使裁剪与绘制同处 painter 坐标系
     * （与上述两处先例同序）。 */
    dirty = XPaintEvent_rect((const XPaintEvent*)event);
    XPainter_setClipRect(&painter, &dirty,
                         XPainterClipOperation_ReplaceClip);
    xmenu_drawContentsClipped(menu, &painter, &dirty);
#else
    /* 裁剪构建（XPAINTER_CLIP_ON=0）：无裁剪时保留整幅重绘，行级跳过
     * 一并关闭（否则整幅背景填充会抹掉被跳过行的像素）。 */
    XMenu_drawContents(menu, &painter);
#endif
    XPainter_end(&painter);
    XPainter_deinit(&painter);
#endif /* XWINDOWEVENT_ON */
}

/* ---- P3-22：setNoReplayFor 的置位/消费（对标 qmenu.cpp:2902-2904）---- */

/** @brief 控件的全局矩形（mapToGlobal 原点 + 自身尺寸）。 */
static void xmenu_globalRectOf(XWidget* widget, XRect* out)
{
    XPoint origin;

    origin.x = 0;
    origin.y = 0;
    origin = XWidget_mapToGlobal(widget, &origin);
    out->x = origin.x;
    out->y = origin.y;
    out->width = XWidget_width(widget);
    out->height = XWidget_height(widget);
}

/** @brief 关闭性点击落在 noReplayFor 目标矩形内时，给本菜单置
 *         XWidgetAttribute_NoMouseReplay（P3-22）。
 * @details 对标 QMenu::mousePressEvent 的关层分支（qmenu.cpp:2902-2904）：
 *          `if (noReplayFor && QRect(noReplayFor->mapToGlobal(0,0),
 *          noReplayFor->size()).contains(globalPos)) setAttribute(
 *          WA_NoMouseReplay)`。全局坐标平台未注入（恒 0,0，XEvent.h
 *          globalPosition 契约）时按局部坐标换算兜底（虚拟键盘同款）。 */
static void xmenu_markNoReplayIfHit(XMenu* menu,
                                    const XMouseEvent* mouseEvent)
{
    XPoint g;
    XRect hit;

    if (!menu || !menu->m_noReplayFor)
        return;
    g = XMouseEvent_globalPosition(mouseEvent);
    if (g.x == 0 && g.y == 0) {
        XPoint local = XMouseEvent_position(mouseEvent);
        g = XWidget_mapToGlobal((XWidget*)menu, &local);
    }
    xmenu_globalRectOf(menu->m_noReplayFor, &hit);
    if (g.x >= hit.x && g.x < hit.x + hit.width &&
        g.y >= hit.y && g.y < hit.y + hit.height) {
        XWidget_setAttribute((XWidget*)menu,
                             XWidgetAttribute_NoMouseReplay, true);
    }
}

static void VXMenu_mousePressEvent(XWidget* self, XEvent* event)
{
    XMenu* menu = (XMenu*)self;
    XMouseEvent* mouseEvent;
    XPoint pos;
    XAction* action;

    if (!menu || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS) {
        return;
    }
    mouseEvent = (XMouseEvent*)event;
    /* 菜单外点击（任意按键，含左/中/右键）一律关闭并释放抓取；只有
     * 落在菜单条目上时才保留，等待 release 触发动作。 */
    pos = XMouseEvent_position(mouseEvent);
    action = XMenu_actionAt(menu, &pos);
    if (!action) {
        menu->m_execResult = NULL;
        /* P3-22：关闭性点击落在 setNoReplayFor 目标矩形内 → 置位
         * （Qt 同款在关层分支置 WA_NoMouseReplay）。 */
        xmenu_markNoReplayIfHit(menu, mouseEvent);
        xmenu_close(menu);
        XEvent_accept(event);
        return;
    }
    /* 子菜单条目按下即展开（复扫 R-18，对标 QMenu）：不触发容器动作、
     * 不关父菜单；对已展开的子菜单再次按下则收起（Qt 反复点击切换）。 */
    if (!XAction_isSeparator(action) && XAction_isEnabled(action) &&
        XAction_menu(action)) {
        if (action != menu->m_activeAction) {
            XMenu_setActiveAction(menu, action);
            xmenu_emitAction(menu, (size_t)XMenu_hovered_signal, action);
        }
        xmenu_cancelHoverPopup(menu);
        if (xmenu_ptrProp(menu, XMENU_PROP_OPEN_SUB) == XAction_menu(action))
            xmenu_close(XAction_menu(action));
        else
            xmenu_popupSubmenu(menu, action);
    }
    XEvent_accept(event);
}

static void VXMenu_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    XMenu* menu = (XMenu*)self;
    XMouseEvent* mouseEvent;
    XPoint pos;
    XAction* action;

    if (!menu || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_RELEASE) {
        return;
    }
    mouseEvent = (XMouseEvent*)event;
    /* P3-22：置位期间本次 release **不重放**（忽略）并清位。口径差异写
     * 注释：Qt 的 WA_NoMouseReplay 拦截的是「弹层关层后内核向光标下控件
     * 重放按下」（qapplication.cpp:3355-3359）且由内核在弹层收到新鼠标
     * 事件时清除；X 无通用关层重放管线（平台 hint
     * ReplayMousePressOutsidePopup 缺省 false，虚拟键盘自有重放路径），
     * 故以「release 见置位即忽略并清位」承载同一 setNoReplayFor 语义
     * （整改台账 P3-22 定案），并符合「收到新鼠标事件即清位」的属性契约。
     */
    if (XWidget_testAttribute((XWidget*)menu,
                              XWidgetAttribute_NoMouseReplay)) {
        XWidget_setAttribute((XWidget*)menu,
                             XWidgetAttribute_NoMouseReplay, false);
        XEvent_ignore(event);
        return;
    }
    if (XMouseEvent_button(mouseEvent) != XMouseButton_LeftButton) {
        XEvent_ignore(event);
        return;
    }
    pos = XMouseEvent_position(mouseEvent);
    /* 撕离把手命中（对标 Qt release 在 tearRect 内的分支，qmenu.cpp:1354-1367：
     * 复用/新建撕离窗、几何取本菜单几何、显示后收起本菜单弹层——
     * hideUpToMenuBar）。 */
    if (!menu->m_tearOffTorn && menu->m_tearOffEnabled) {
        XRect menuRect = XWidget_rect((XWidget*)menu);
        if (pos.y >= menuRect.y &&
            pos.y < menuRect.y + xmenu_tearoffHeight(menu)) {
            XMenu* torn = xmenu_tornPopupEnsure(menu);
            XSize hint;
            XRect tornRect;
            if (torn) {
                hint = VXMenu_sizeHint((const XWidget*)torn);
                XRect_init(&tornRect, menuRect.x, menuRect.y,
                           hint.width > 0 ? hint.width : 120,
                           hint.height > 0 ? hint.height : 20);
                XWidget_setGeometryRect((XWidget*)torn, &tornRect);
                XWidget_show((XWidget*)torn);
                XWidget_activateWindow((XWidget*)torn);
                XWidget_flushBackingStore((XWidget*)torn, NULL);
            }
            /* 打开撕离窗后收起本菜单弹层（Qt hideUpToMenuBar）。 */
            xmenu_close(menu);
            XEvent_accept(event);
            return;
        }
    }
    action = XMenu_actionAt(menu, &pos);
    if (!action || XAction_isSeparator(action) || !XAction_isEnabled(action)) {
        XEvent_ignore(event);
        return;
    }
    if (XAction_menu(action)) {
        /* 子菜单条目（复扫 R-18）：release 只确保子菜单展开，不触发
         * 容器动作、不关父菜单；press 路径已展开时此处幂等 no-op。 */
        xmenu_popupSubmenu(menu, action);
        XEvent_accept(event);
        return;
    }
    if (menu->m_tearOffTorn) {
        /* 撕离副本（QTornOffMenu::onTrigger → activateAction(Trigger,
         * false)，qmenu.cpp:146-149）：触发动作但**不**关闭撕离窗、
         * 不记 exec 结果（exec 语义只属于弹出会话）。 */
        XAction_trigger(action);
        XWidget_update((XWidget*)menu);
        XEvent_accept(event);
        return;
    }
    menu->m_execResult = action;
    /* 先触发后关闭：动作由菜单拥有，设置 DeleteOnClose 的菜单会在
       关闭路径中自删，必须保证触发时对象仍存活。 */
    XAction_trigger(action);
    xmenu_close(menu);
    XEvent_accept(event);
}

/* ---- P3-20：条目悬停提示（setToolTipsVisible 的消费路径）---- */

/** @brief 按 toolTipsVisible + 动作 toolTip 刷新悬停提示（P3-20）。
 * @details Qt 走 QEvent::ToolTip（qmenu.cpp:3044-3057：toolTipsVisible
 *          且 actionAt 命中时，tooltip 非空 → QToolTip::showText，
 *          为空 → hideText）；X 平台无 ToolTip 事件派发 → 改用 hover
 *          驱动（台账 P3-20 定案的口径差异，勿再补 Qt 式事件）。
 *          提示锚定条目全局矩形；移出（VXMenu_leaveEvent）与关闭
 *          （xmenu_close）时由 XToolTip_hideText 收起。 */
static void xmenu_updateHoverToolTip(XMenu* menu, XAction* action)
{
    const XString* tip;
    const char* utf8;

    if (!menu)
        return;
    if (!menu->m_toolTipsVisible || !action) {
        XToolTip_hideText();
        return;
    }
    tip = XAction_toolTip_const(action);
    utf8 = tip ? XString_toUtf8((XString*)tip) : NULL;
    if (!utf8 || !utf8[0]) {
        XToolTip_hideText();    /* Qt 同款：tip 为空 → hideText。 */
        return;
    }
    {
        XRect cell = XMenu_actionGeometry(menu, action);
        XPoint origin;
        XPoint g;
        XRect anchor;

        origin.x = cell.x;
        origin.y = cell.y;
        g = XWidget_mapToGlobal((XWidget*)menu, &origin);
        XRect_init(&anchor, g.x, g.y, cell.width, cell.height);
        XToolTip_showText_2(g.x, g.y, utf8, (XWidget*)menu, &anchor,
                            XWidget_toolTipDuration((XWidget*)menu));
    }
}

static void VXMenu_mouseMoveEvent(XWidget* self, XEvent* event)
{
    XMenu* menu = (XMenu*)self;
    XMouseEvent* mouseEvent;
    XPoint pos;
    XAction* action;

    if (!menu || !event || XEvent_type(event) != XEVENT_TYPE_MOUSE_MOVE)
        return;
    mouseEvent = (XMouseEvent*)event;
    pos = XMouseEvent_position(mouseEvent);
    action = XMenu_actionAt(menu, &pos);
    if (action && !XAction_isSeparator(action)) {
        if (action != menu->m_activeAction) {
            /* 移入新条目（复扫 R-18）：取消未决的悬停弹出并收起上一个
             * 已展开的子菜单（对标 QMenu 悬停切换条目），随后高亮 +
             * hovered。 */
            xmenu_cancelHoverPopup(menu);
            {
                XMenu* openSub = xmenu_ptrProp(menu, XMENU_PROP_OPEN_SUB);
                if (openSub && openSub != XAction_menu(action) &&
                    openSub->m_popupActive)
                    xmenu_close(openSub);
            }
            XMenu_setActiveAction(menu, action);
            xmenu_emitAction(menu, (size_t)XMenu_hovered_signal, action);
            /* P3-20：命中条目且高亮变化后刷新提示（toolTipsVisible 关闭
             * 或条目无 toolTip 时收起旧提示，见 helper）。 */
            xmenu_updateHoverToolTip(menu, action);
        }
        /* 子菜单条目悬停即安排延时展开——高亮未变（如键盘选中后再悬停
         * 同一条目）而子菜单未开时同样适用（对标 QMenu 悬停展开；
         * xmenu_scheduleHoverPopup 内部幂等：已展开不再安排）。 */
        if (XAction_isEnabled(action))
            xmenu_scheduleHoverPopup(menu, action);
    }
}

static void VXMenu_keyPressEvent(XWidget* self, XEvent* event)
{
    XMenu* menu = (XMenu*)self;
    int key;

    if (!menu || !event || XEvent_type(event) != XEVENT_TYPE_KEY_PRESS)
        return;
    key = XKeyEvent_key((XKeyEvent*)event);
    if (key == XKey_Up) {
        xmenu_cancelHoverPopup(menu);
        xmenu_moveActive(menu, -1);
        XEvent_accept(event);
    } else if (key == XKey_Down) {
        xmenu_cancelHoverPopup(menu);
        xmenu_moveActive(menu, 1);
        XEvent_accept(event);
    } else if (key == XKey_Right) {
        /* Right 打开高亮条目的子菜单（复扫 R-18，对标 QMenu 键盘导航）。 */
        XAction* action = menu->m_activeAction;

        if (action && XAction_isEnabled(action) &&
            !XAction_isSeparator(action) && XAction_menu(action)) {
            xmenu_cancelHoverPopup(menu);
            xmenu_popupSubmenu(menu, action);
        }
        XEvent_accept(event);
    } else if (key == XKey_Left) {
        /* Left 收起当前子菜单回到父菜单（对标 QMenu）；顶层菜单无父级
         * 不消费，交由上层（菜单栏）处理。 */
        if (menu->m_parentMenu) {
            menu->m_execResult = NULL;
            xmenu_close(menu);
            XEvent_accept(event);
        } else {
            XEvent_ignore(event);
        }
    } else if (key == XKey_Return || key == XKey_Enter) {
        XAction* action = menu->m_activeAction;

        if (action && XAction_isEnabled(action) &&
            !XAction_isSeparator(action)) {
            if (XAction_menu(action)) {
                /* 高亮条目是子菜单入口：Enter 展开，不触发动作、不关
                 * 父菜单（复扫 R-18）。 */
                xmenu_cancelHoverPopup(menu);
                xmenu_popupSubmenu(menu, action);
            } else {
                menu->m_execResult = action;
                /* 先触发后关闭（动作由菜单拥有，DeleteOnClose 自删后
                   不得再访问 action）。 */
                XAction_trigger(action);
                xmenu_close(menu);
            }
        }
        XEvent_accept(event);
    } else if (key == XKey_Escape) {
        menu->m_execResult = NULL;
        xmenu_close(menu);
        XEvent_accept(event);
    } else {
        XEvent_ignore(event);
    }
}

static void VXMenu_leaveEvent(XWidget* self, XEvent* event)
{
    XMenu* menu = (XMenu*)self;

    if (menu && event) {
        /* 指针移出菜单：未决的悬停弹出一并取消（已展开的子菜单保留，
         * 指针可能正移入该子菜单，对标 QMenu 的 sloppy 保留语义）。 */
        xmenu_cancelHoverPopup(menu);
        /* P3-20：移出即收起条目提示（Qt 的 hideText 同口径）。 */
        XToolTip_hideText();
        XMenu_setActiveAction(menu, NULL);
        XEvent_accept(event);
    }
}

/* 外部 hide（平台关闭/失焦收起）时结束弹出状态，避免 exec 卡死。 */
static void VXMenu_hideEvent(XWidget* self, XEvent* event)
{
    XMenu* menu = (XMenu*)self;

    if (menu && event) {
        if (menu->m_popupActive)
            xmenu_close(menu);
        XEvent_accept(event);
    }
}

/* 弹出后的延迟抓取定时器：窗口映射完成后执行平台 XGrabPointer，
 * 使点击菜单外部的按键都送达本窗口（模态关闭）。 */
static void VXMenu_timerEvent(XObject* object, XTimerEvent* event)
{
    XMenu* self = (XMenu*)object;
    XTimerId id;
    XWindow* handle;

    if (self && event &&
        XTimerEvent_timerId(event) == self->m_grabTimer) {
        id = self->m_grabTimer;
        self->m_grabTimer = XTIMER_INVALID_ID;
        XObject_killTimer((XObject*)self, id);
        handle = XWidget_windowHandle((XWidget*)self);
        if (handle) {
            XWindow_setMouseGrabEnabled(handle, true);
            /* 对标 Qt grabForPopup 双抓取：平台 XGrabKeyboard 同在此
             * 延迟点执行（需窗口完成映射）；键盘事件自此直达菜单。 */
            XWindow_setKeyboardGrabEnabled(handle, true);
        }
        XEvent_accept((XEvent*)event);
        return;
    }
    /* 悬停延时弹出（复扫 R-18）：到期弹出当前高亮条目的子菜单；先摘
     * 定时器记账再展开（展开内部会登记 OPEN_SUB 记账，二者互不冲突）。 */
    if (self && event &&
        XTimerEvent_timerId(event) ==
            (XTimerId)xmenu_int64Prop(self, XMENU_PROP_HOVER_TIMER,
                                      (int64_t)XTIMER_INVALID_ID)) {
        XAction* action;

        xmenu_removeProp(self, XMENU_PROP_HOVER_TIMER);
        action = self->m_activeAction;
        if (action && XAction_isEnabled(action) &&
            !XAction_isSeparator(action))
            xmenu_popupSubmenu(self, action);
        XEvent_accept((XEvent*)event);
        return;
    }
    XClass_Parent(XObject, EXObject_TimerEvent,
                  void(*)(XObject*, XTimerEvent*))(object, event);
}

/* ==================== 生命周期 ==================== */

static void VXMenu_copy(XMenu* self, const XMenu* other)
{
    int64_t count;
    int64_t i;

    if (!self || !other || self == other)
        return;
    if (XClassIsVtableNull(self))
        XMenu_init(self, NULL);

    XMenu_clear(self);
    if (self->m_title) {
        XClassDelete((XClass*)self->m_title);
        self->m_title = NULL;
    }
    self->m_title = other->m_title ? XString_create_copy(other->m_title)
                                   : NULL;
    /* P3-18：图标走 setIcon 同步（拷贝镜像的同时写入本菜单 menuAction，
     * 保持「getter 以 menuAction 为准」不变式；move 路径 m_menuAction 随
     * 移动迁移、天然成对，无需处理）。 */
    XMenu_setIcon(self, other->m_icon);
    self->m_separatorsCollapsible = other->m_separatorsCollapsible;
    self->m_toolTipsVisible = other->m_toolTipsVisible;
    self->m_tearOffEnabled = other->m_tearOffEnabled;
    self->m_actionHeight = other->m_actionHeight;
    /* 撕离态不参与拷贝：other 的撕离窗是运行时产物（XMenu_clear 已同步
     * 清空 self 自己撕离窗的借用条目）；copy 目标归位为非副本形态。 */
    self->m_tearOffTorn = false;
    count = other->m_actions
                ? (int64_t)XVector_size_base(
                      (const XContainer*)other->m_actions)
                : 0;
    for (i = 0; i < count; ++i) {
        XAction** item = (XAction**)XVector_at_base(
            (XContainer*)other->m_actions, i);
        XAction* src = item ? *item : NULL;
        XAction* dst;

        if (!src)
            continue;
        if (XAction_isSeparator(src)) {
            /* 节标题（addSection：带文本的分隔条）复制为同样的带文本
             * 分隔条；无文本的普通分隔条保持 addSeparator。 */
            const XString* label = XAction_text_const(src);
            if (label && XString_length_base(label) > 0)
                dst = XMenu_addSection(self, label);
            else
                dst = XMenu_addSeparator(self);
        } else if (XAction_menu(src)) {
            XMenu* sub = XAction_menu(src);
            XMenu* subCopy;

            /* P2-13：XMenu_create_copy 公开包装已删（Qt QObject 禁止
             * 拷贝）；泛型拷贝走本虚槽（EXClass_Copy），子菜单深拷贝
             * 就地 create + XClassCopy。 */
            subCopy = XMenu_create();
            if (subCopy) {
                XClassCopy(subCopy, sub);
                XMenu_addMenu(self, subCopy);
                /* 拷贝件由本菜单创建 ⇒ 归本菜单所有（对标 addMenu(title)
                 * 的 new QMenu(title, this)：自建即拥有）；addMenu(QMenu*)
                 * 的借用契约只约束调用者传入的菜单（qmenu.cpp:1862-1867），
                 * 这里显式挂子控件保住「拷贝目标析构级联释放拷贝件」，
                 * 不因 addMenu 改借用而泄漏。 */
                XWidget_setParent((XWidget*)subCopy, (XWidget*)self, 0);
            }
            continue;
        } else {
            dst = XMenu_addAction(self, XAction_text_const(src));
        }
        (void)dst;
    }
    self->m_defaultAction = NULL;
    self->m_activeAction = NULL;
    /* 平台后端不共享：源有真实后端时，拷贝也建自己的后端并同步拷贝后的
     * 动作表（对标 QObject 不可拷贝——这里仅泛型拷贝槽的防御语义）。 */
    self->m_platformMenu = NULL;
    if (XMenu_platformMenu_typed(other))
        XMenu_ensurePlatformMenu(self);
}

static void VXMenu_move(XMenu* self, XMenu* other)
{
    if (!self || !other || self == other)
        return;
    if (XClassIsVtableNull(self))
        XMenu_init(self, NULL);

    XMenu_clear(self);
    if (self->m_title) {
        XClassDelete((XClass*)self->m_title);
        self->m_title = NULL;
    }
    self->m_title = other->m_title;
    other->m_title = NULL;
    self->m_icon = other->m_icon;
    other->m_icon = NULL;
    self->m_actions = other->m_actions;
    other->m_actions = XVector_create(sizeof(XAction*));
    self->m_actionOwned = other->m_actionOwned;
    other->m_actionOwned = XVector_create(sizeof(bool));
    self->m_menuAction = other->m_menuAction;
    other->m_menuAction = NULL;
    self->m_parentMenu = other->m_parentMenu;
    other->m_parentMenu = NULL;
    self->m_defaultAction = other->m_defaultAction;
    other->m_defaultAction = NULL;
    self->m_activeAction = other->m_activeAction;
    other->m_activeAction = NULL;
    self->m_popupActive = false;
    other->m_popupActive = false;
    self->m_separatorsCollapsible = other->m_separatorsCollapsible;
    other->m_separatorsCollapsible = true;
    self->m_toolTipsVisible = other->m_toolTipsVisible;
    other->m_toolTipsVisible = false;
    self->m_tearOffEnabled = other->m_tearOffEnabled;
    other->m_tearOffEnabled = false;
    self->m_actionHeight = other->m_actionHeight;
    other->m_actionHeight = 20;
    /* 撕离窗随移动转手（无父独立窗，持有者负责回收——VXMenu_deinit）；
     * other 侧清指针防双删。副本形态位随之归位（新持有者可重新撕离）。 */
    self->m_tarnPopup = other->m_tarnPopup;
    other->m_tarnPopup = NULL;
    self->m_tearOffTorn = other->m_tearOffTorn;
    other->m_tearOffTorn = false;
    /* 平台后端所有权随移动转手（历史不透明句柄按位一并转手）。 */
    self->m_platformMenu = other->m_platformMenu;
    other->m_platformMenu = NULL;
}

static void VXMenu_deinit(XMenu* self)
{
    if (!self)
        return;

    /* 撕离窗**最先**回收：它是无父独立顶层窗（不被父子链级联），且其
     * 动作表挂着对**本菜单动作的借用指针**——必须在本菜单销毁拥有动作
     * 之前整体删除（撕离窗自己的 deinit 只摘借用条目不删动作本体）。
     * 先摘引用防悬垂：摘除后把字段置 NULL，后续步骤不再触碰。 */
    if (self->m_tarnPopup) {
        XMenu* torn = self->m_tarnPopup;
        self->m_tarnPopup = NULL;
        XClassDelete((XClass*)torn);
    }
    /* 防御：析构前撤销未决的悬停弹出定时器（动态属性随 XObject 析构
     * 自动释放，无需手工清理）。 */
    xmenu_cancelHoverPopup(self);
    self->m_defaultAction = NULL;
    self->m_activeAction = NULL;
    self->m_execResult = NULL;
    /* SP-07④：析构前归还本菜单的全部快捷键登记（共享件按引用销毁）。
     * 登记件以菜单栏为 QObject 父，不随动作子链；借用动作可存活到菜单
     * 之后，必须在此归还，否则会留下无效锚。 */
    xmenu_actionShortcutDetachAll(self);
    if (self->m_actions) {
        while (XVector_size_base((XContainer*)self->m_actions) > 0) {
            int64_t sizeBefore =
                XVector_size_base((XContainer*)self->m_actions);
            XAction** item = (XAction**)XVector_at_base(
                (XContainer*)self->m_actions, 0);
            /* 析构等价 QWidget 析构的关联摘除（qwidget.cpp:1473-1478
             * `associatedObjects.removeAll(this)`）：本菜单不再展示这些
             * 动作（拥有动作随后销毁，借用动作归还调用方）。 */
            if (item && *item)
                XAction_removeAssociatedObject(*item);
            /* 仅销毁菜单拥有的动作；insertAction 注入的外部动作仅随
               列表摘除（对标 QWidget::addAction 不取得所有权）。 */
            if (item && *item && xmenu_ownedAt(self, 0))
                XClassDelete(*item);
            /* 动作析构经 destroyed 信号自摘（xmenu_actionDestroyedSlot
             * 已把自身移出向量）——尺寸已缩时不可再补 remove，否则会把
             * 下一个动作指针丢弃不删（隔个漏删，§8.0g6 ASan 复扫定位的
             * 真缺陷）；自摘未发生时（防御）手动摘除防死循环。
             * [根修 2026-10-15] 手动摘除必须同步收缩 m_actionOwned
             * （与 XMenu_clear 2026-10-14 根修同款失同步）：borrow 动作
             * 摘除后旗数>动作数，ownedAt 对齐守卫失效走「保守按拥有」，
             * 析构循环把剩余借用动作全部误删——containers_mainwindow
             * 实证：popup 借挂工具栏 toggleViewAction，析构误删后
             * XToolBar_deinit 悬垂 delete（ASan heap-use-after-free）。 */
            if (XVector_size_base((XContainer*)self->m_actions) == sizeBefore) {
                XVector_remove_base((XContainer*)self->m_actions, 0, 1);
                if (self->m_actionOwned &&
                    XVector_size_base((XContainer*)self->m_actionOwned) ==
                        sizeBefore)
                    XVector_remove_base((XContainer*)self->m_actionOwned,
                                        0, 1);
            }
        }
        XClassDelete(self->m_actions);
        self->m_actions = NULL;
    }
    if (self->m_actionOwned) {
        XClassDelete(self->m_actionOwned);
        self->m_actionOwned = NULL;
    }
    if (self->m_menuAction) {
        XClassDelete(self->m_menuAction);
        self->m_menuAction = NULL;
    }
    if (self->m_title) {
        XClassDelete((XClass*)self->m_title);
        self->m_title = NULL;
    }
    if (self->m_icon) {
        XClassDelete((XClass*)self->m_icon);
        self->m_icon = NULL;
    }
    /* 平台后端由本菜单拥有（对标 QMenu 析构释放 platformMenu）；
     * 历史不透明句柄非本模块对象，绝不释放。XPlatformMenu 的析构
     * 会级联释放其全部菜单项。 */
    {
        XPlatformMenu* backend = XMenu_platformMenu_typed(self);
        if (backend) {
            self->m_platformMenu = NULL;
            XClassDelete((XClass*)backend);
        }
    }
    XClass_Deinit_Parent(XWidget, (XWidget*)self);
}

/* MinimumSizeHint 虚槽体（对标 Qt 的 minimumSizeHint 虚函数；Qt 的
 * QMenu 未覆写最小提示——槽内经 XClass_Parent 直调 XWidget 基类默认
 * 实现，不经对象自身虚表再入。《api命名风格》`*_base` 契约：对外唯一
 * 入口是 XWidget_minimumSizeHint_base 虚分派）。 */
static XSize VXMenu_minimumSizeHint(const XWidget* self)
{
    return XClass_Parent(XWidget, EXWidget_MinimumSizeHint,
                         XSize (*)(const XWidget*))(self);
}

XVtable* XMenu_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XMenu)
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_SizeHint, VXMenu_sizeHint);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MinimumSizeHint, VXMenu_minimumSizeHint);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VXMenu_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent,
                             VXMenu_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent,
                             VXMenu_mouseReleaseEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent, VXMenu_mouseMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyPressEvent, VXMenu_keyPressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_LeaveEvent, VXMenu_leaveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_HideEvent, VXMenu_hideEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXMenu_timerEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXMenu_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXMenu_move);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXMenu_deinit);
    return XVTABLE_DEFAULT;
}

void XMenu_init(XMenu* self, XWidget* parent)
{
    XMenu_init_2(self, parent, NULL);
}

/** @brief 刷新尺寸提示（对标 Qt QMenu）。
 *  @details Qt 6.8.3（qmenu.cpp:2260-2276）：sizeHint = 全部动作矩形
 *           （actionRects）的并集尺寸——XMenu 侧对应 XMenu_actionGeometry
 *           逐动作矩形。菜单是 Popup 窗口、通常不参与盒布局分配，本项
 *           补齐是为「按尺寸摆放」类调用方（如弹层定位）提供同源口径。 */
static void xmenu_updateSizeHint(XMenu* self)
{
    XSize hint;
    const XVector* actions;
    size_t i;
    int bx = 0, by = 0, bx2 = 0, by2 = 0;
    bool any = false;
    if (!self) return;
    actions = XMenu_actions(self);
    if (actions) {
        size_t n = XVector_size_base((const XContainer*)actions);
        for (i = 0; i < n; ++i) {
            XAction* a = (XAction*)XVector_at_base(actions, (int64_t)i);
            XRect r;
            if (!a) continue;
            r = XMenu_actionGeometry(self, a);
            if (r.width <= 0 || r.height <= 0) continue;
            if (!any) {
                bx = r.x; by = r.y; bx2 = r.x + r.width; by2 = r.y + r.height;
                any = true;
                continue;
            }
            if (r.x < bx) bx = r.x;
            if (r.y < by) by = r.y;
            if (r.x + r.width > bx2) bx2 = r.x + r.width;
            if (r.y + r.height > by2) by2 = r.y + r.height;
        }
    }
    if (!any) XSize_init(&hint, 0, 0);
    else XSize_init(&hint, bx2 - bx, by2 - by);
    XWidget_setSizeHint((XWidget*)self, &hint);
    /* Qt QMenu 未 override minimumSizeHint（继承 QWidget 缺省）——保持同口径：
     * 不另设最小尺寸。 */
}

void XMenu_init_2(XMenu* self, XWidget* parent, const char* utf8Title)
{
    if (!self)
        return;
    XMemset(self, 0, sizeof(XMenu));
    /* 菜单使用 Popup 窗口类型（对标 Qt::Popup）：无边框、无标题栏、
     * 无关闭按钮，弹出时覆盖式显示；X11 平台据此设置 override-redirect。 */
    XWidget_init(&self->m_base, parent, (XWidgetFlags)XWindowType_Popup);
    XClassSetVtable(self, XMenu);
    self->m_actions = XVector_create(sizeof(XAction*));
    self->m_actionOwned = XVector_create(sizeof(bool));
    self->m_actionHeight = 20;
    self->m_separatorsCollapsible = true;
    self->m_grabTimer = XTIMER_INVALID_ID;
    if (utf8Title && utf8Title[0])
        XMenu_setTitle_2(self, utf8Title);
    xmenu_updateSizeHint(self);
}

XMenu* XMenu_create(void)
{
    return XMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, NULL);
}

XMenu* XMenu_create_ex(XMemoryType memory, XWidget* parent,
                       const char* utf8Title)
{
    XMenu* self = (XMenu*)XMemory_malloc(sizeof(XMenu), memory);

    if (!self)
        return NULL;
    XMemset(self, 0, sizeof(XMenu));
    XMenu_init_2(self, parent, utf8Title);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* P2-13/14：XMenu_create_copy / XMenu_create_move 公开包装已删
 * （Qt QObject 禁止拷贝/移动语义不对外）；VXMenu_copy / VXMenu_move
 * 虚槽保留给 XClass 泛型拷贝/移动（上方 EXClass_Copy / EXClass_Move
 * 虚表挂载）。 */

/* ==================== 公开信号 ==================== */

void* XMenu_aboutToShow_signal(XMenu* self)
{
    if (!self)
        return (void*)(size_t)XMenu_aboutToShow_signal;
    xmenu_emitVoid(self, (size_t)XMenu_aboutToShow_signal);
    return (void*)(size_t)XMenu_aboutToShow_signal;
}

void* XMenu_aboutToHide_signal(XMenu* self)
{
    if (!self)
        return (void*)(size_t)XMenu_aboutToHide_signal;
    xmenu_emitVoid(self, (size_t)XMenu_aboutToHide_signal);
    return (void*)(size_t)XMenu_aboutToHide_signal;
}

void* XMenu_triggered_signal(XMenu* self, XAction* action)
{
    if (!self)
        return (void*)(size_t)XMenu_triggered_signal;
    xmenu_emitAction(self, (size_t)XMenu_triggered_signal, action);
    return (void*)(size_t)XMenu_triggered_signal;
}

void* XMenu_hovered_signal(XMenu* self, XAction* action)
{
    if (!self)
        return (void*)(size_t)XMenu_hovered_signal;
    xmenu_emitAction(self, (size_t)XMenu_hovered_signal, action);
    return (void*)(size_t)XMenu_hovered_signal;
}

/* ==================== Task 2.10：节/插入/几何/平台 API ============== */

/** @brief 查找动作在菜单列表中的索引；未找到返回 -1。 */
static int xmenu_findIndex(const XMenu* self, XAction* action)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_actions || !action) return -1;
    n = XVector_size_base((const XContainer*)self->m_actions);
    for (i = 0; i < n; ++i) {
        XAction** item =
            (XAction**)XVector_at_base((const XContainer*)self->m_actions,
                                       i);
        if (item && *item == action) return (int)i;
    }
    return -1;
}

/** @brief 连接动作信号并在指定位置插入；index<0 或越界时追加。 */
static XAction* xmenu_insertActionInternal(XMenu* self, XAction* action,
                                           int index)
{
    int64_t n;
    if (!self || !action || !self->m_actions) return NULL;
    XObject_connect((XObject*)action, XSignal(XAction_triggered_signal),
                      (XObject*)self, xmenu_actionTriggeredSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)action, XSignal(XObject_destroyed_signal),
                      (XObject*)self, xmenu_actionDestroyedSlot,
                      XConnectionType_Direct);
    /* SP-07⑥：订阅 changed。 */
    XObject_connect((XObject*)action, XSignal(XAction_changed_signal),
                      (XObject*)self, xmenu_actionChangedSlot,
                      XConnectionType_Direct);
    n = XVector_size_base((const XContainer*)self->m_actions);
    if (index < 0 || index >= (int)n) {
        XVector_push_back_1_base(self->m_actions, &action);
        xmenu_pushOwnedFlag(self, true); /* insert* 便捷路径自建：菜单拥有。 */
    }
    else {
        XVector_Insert(self->m_actions, index, XAction*, action);
        xmenu_insertOwnedFlag(self, index, true);
    }
    /* 关联登记（对标 QWidget::insertAction → addAssociatedWidget）。 */
    XAction_addAssociatedObject(action);
    /* SP-07④：登记快捷键（按动作所属窗口）。 */
    xmenu_actionShortcutAttach(self, action);
    XWidget_updateGeometry((XWidget*)self);
    XWidget_update((XWidget*)self);
    {
        /* 撕离窗镜像按同构前驱定位：主菜单表中该动作的前驱即撕离窗
         * 的 before（自建路径支持中部插入，不能一律追加）。 */
        int64_t m = XVector_size_base((const XContainer*)self->m_actions);
        int64_t at;
        XAction* prev = NULL;
        for (at = 0; at < m; ++at) {
            XAction** item =
                (XAction**)XVector_at_base(self->m_actions, at);
            if (item && *item == action) {
                if (at > 0) {
                    XAction** prevItem =
                        (XAction**)XVector_at_base(self->m_actions,
                                                   at - 1);
                    prev = prevItem ? *prevItem : NULL;
                }
                break;
            }
        }
        xmenu_tornSyncInsert(self, prev, action);
    }
    xmenu_syncPlatformBackend(self); /* 平台后端镜像：insert* 便捷路径新增 */
    return action;
}

XAction* XMenu_addSection(XMenu* self, const XString* text)
{
    XAction* action;
    if (!self) return NULL;
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, NULL);
    if (!action) return NULL;
    if (text) XAction_setText(action, text);
    /* 对标 QMenu::addSection（qmenu.cpp:1945-1951）：
     *   `QAction *action = new QAction(text, this);
     *    action->setSeparator(true); addAction(action);`
     * ——节标题是 **isSeparator()==true 且保持 enabled** 的动作（文本
     * 作为节提示由样式决定是否绘制），不是「禁用的普通动作」。本机
     * Qt 6.8 探针实测 isSeparator=1/enabled=1/visible=1。 */
    XAction_setSeparator(action, true);
    return xmenu_insertActionInternal(self, action, -1);
}

XAction* XMenu_addSection_2(XMenu* self, const char* utf8)
{
    XAction* action;
    if (!self) return NULL;
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL,
                               utf8 ? utf8 : "");
    if (!action) return NULL;
    /* 同 XMenu_addSection：节标题 = 带文本的分隔条（qmenu.cpp:1945-1951）。 */
    XAction_setSeparator(action, true);
    return xmenu_insertActionInternal(self, action, -1);
}

void XMenu_addActionAction(XMenu* self, XAction* action)
{
    /* 对标 QMenu 经 `using QWidget::addAction` 继承的
       addAction(QAction*)（qmenu.h:42）：追加既有动作，借用不接管。 */
    xmenu_placeAction(self, NULL, action, false);
    /* [Qt 对齐 2026-11-02] addAction 触发 itemsChanged（更新几何）。 */
    xmenu_updateSizeHint((XMenu*)self);
}

void XMenu_insertAction(XMenu* self, XAction* before, XAction* action)
{
    xmenu_placeAction(self, before, action, false);
}

void XMenu_removeAction(XMenu* self, XAction* action)
{
    int64_t count;
    int64_t index;
    if (!self || !action || !self->m_actions) return;
    count = (int64_t)XVector_size_base((const XContainer*)self->m_actions);
    for (index = 0; index < count; ++index) {
        XAction** item = (XAction**)XVector_at_base(
            (XContainer*)self->m_actions, index);
        if (item && *item == action) {
            xmenu_removeOwnedFlagAt(self, index, count);
            XVector_remove_base((XContainer*)self->m_actions, index, 1);
            /* 归还本菜单的关联登记（动作归还调用方后仍可加入其它容器）。 */
            XAction_removeAssociatedObject(action);
            /* SP-07④：先从本菜单注销快捷键（引用计数归零即销毁登记件），
             * 再断信号（动作归还调用方后仍可加入其它菜单重新登记）。 */
            xmenu_actionShortcutDetach(self, action);
            /* 摘除即断连：动作归还调用方后再加入不重复转发。 */
            xmenu_disconnectAction(self, action);
            /* 摘除的是当前默认/激活动作时清空引用，避免悬挂。 */
            if (self->m_defaultAction == action)
                self->m_defaultAction = NULL;
            if (self->m_activeAction == action)
                self->m_activeAction = NULL;
            if (self->m_execResult == action)
                self->m_execResult = NULL;
            XWidget_updateGeometry((XWidget*)self);
            XWidget_update((XWidget*)self);
            /* 撕离窗镜像（syncWithMenu ActionRemoved）：借用条目从撕离窗
             * 摘除归还，动作对象不动。 */
            xmenu_tornSyncRemove(self, action);
            xmenu_syncPlatformBackend(self); /* 平台后端镜像：动作摘除 */
            return;
        }
    }
}

XAction* XMenu_insertSeparator(XMenu* self, XAction* before)
{
    XAction* action;
    int index;
    if (!self) return NULL;
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, NULL);
    if (!action) return NULL;
    XAction_setSeparator(action, true);
    index = xmenu_findIndex(self, before);
    return xmenu_insertActionInternal(self, action, index);
}

XAction* XMenu_insertMenu(XMenu* self, XAction* before, XMenu* menu)
{
    XAction* action;
    if (!self) return NULL;
    if (!menu) return XMenu_insertSeparator(self, before);
    /* 对标 QMenu::insertMenu（qmenu.cpp:1974-1979）：
       `QAction *action = menu->menuAction(); insertAction(before, action);`
       ——复用子菜单自己的 menuAction（标题联动同 addMenu，gaps 194）。 */
    action = XMenu_menuAction(menu);
    if (!action) return NULL;
    /* 借用口径同 addMenu(QMenu*)（qmenu.cpp:1862-1867 文档句 "This menu
       does not take ownership of \a menu."；insertMenu 实现仅复用 menuAction
       + insertAction，同样不取得子菜单所有权）：删旧实现的
       XWidget_setParent（挂父 ⇒ 父析构级联删借用子菜单），只登记
       m_parentMenu 回链 + 父亡守卫（与 addMenu 同款，先断后连防重复建连）。 */
    menu->m_parentMenu = self;
    XObject_disconnect((XObject*)self, XSignal(XObject_destroyed_signal),
                       (XObject*)menu, xmenu_submenuParentDestroyedSlot);
    XObject_connect((XObject*)self, XSignal(XObject_destroyed_signal),
                    (XObject*)menu, xmenu_submenuParentDestroyedSlot,
                    XConnectionType_Direct);
    /* SP-07④：子菜单动作的可达锚随父链；挂上后立即刷新。 */
    xmenu_actionShortcutsRefresh(menu, 0);
    /* before 不在表内时等价追加（placeAction 的 before=NULL 分支）。 */
    if (xmenu_findIndex(self, before) < 0)
        before = NULL;
    xmenu_placeAction(self, before, action, false);
    xmenu_updateSizeHint(self);
    return action;
}

XAction* XMenu_insertSection(XMenu* self, XAction* before,
                             const XString* text)
{
    XAction* action;
    int index;
    if (!self) return NULL;
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, NULL);
    if (!action) return NULL;
    if (text) XAction_setText(action, text);
    /* 对标 QMenu::insertSection（qmenu.cpp:2025-2031）：节标题 =
     * 带文本的分隔条，保持 enabled（同 addSection）。 */
    XAction_setSeparator(action, true);
    index = xmenu_findIndex(self, before);
    return xmenu_insertActionInternal(self, action, index);
}

XAction* XMenu_insertSection_2(XMenu* self, XAction* before,
                               const char* utf8)
{
    XAction* action;
    int index;
    if (!self) return NULL;
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL,
                               utf8 ? utf8 : "");
    if (!action) return NULL;
    /* 同 insertSection：带文本的分隔条（qmenu.cpp:2025-2031）。 */
    XAction_setSeparator(action, true);
    index = xmenu_findIndex(self, before);
    return xmenu_insertActionInternal(self, action, index);
}

/* 便捷 insertSection(before,icon,text)：对标 qmenu.cpp:2040-2046 原文——
 *   `QAction *action = new QAction(icon, text, this);
 *    action->setSeparator(true); insertAction(before, action); return action;`
 * 节标题仍是带文本/图标的分隔条且保持 enabled；图标走 XAction 路径字符串
 * 约定。图标在插入前写入（Qt 构造期即带图标，避免入列后再改触发多余 changed）。 */
XAction* XMenu_insertSectionIcon(XMenu* self, XAction* before,
                                 const XString* icon, const XString* text)
{
    XAction* action;
    int index;
    if (!self) return NULL;
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, NULL);
    if (!action) return NULL;
    if (text) XAction_setText(action, text);
    if (icon) XAction_setIcon(action, icon);
    XAction_setSeparator(action, true);
    index = xmenu_findIndex(self, before);
    return xmenu_insertActionInternal(self, action, index);
}

XAction* XMenu_insertSectionIcon_2(XMenu* self, XAction* before,
                                   const char* iconUtf8, const char* textUtf8)
{
    XAction* action;
    int index;
    if (!self) return NULL;
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL,
                               textUtf8 ? textUtf8 : "");
    if (!action) return NULL;
    if (iconUtf8) XAction_setIcon_2(action, iconUtf8);
    XAction_setSeparator(action, true);
    index = xmenu_findIndex(self, before);
    return xmenu_insertActionInternal(self, action, index);
}

XRect XMenu_actionGeometry(const XMenu* self, XAction* action)
{
    XRect rect;
    XRect out;
    int index;
    int row;
    int ah;
    if (!self || !action || !self->m_actions) {
        XRect_init(&out, 0, 0, 0, 0);
        return out;
    }
    rect = XWidget_rect((XWidget*)self);
    ah = self->m_actionHeight > 0 ? self->m_actionHeight : 1;
    /* 折叠/隐藏/尾部分隔条在 Qt 里得到空 QRect
     * （QMenuPrivate::updateActionRects，qmenu.cpp:392-403 + 487-502）。 */
    index = xmenu_findIndex(self, action);
    row = xmenu_visualRow(self, (int64_t)index);
    if (row < 0) {
        XRect_init(&out, 0, 0, 0, 0);
        return out;
    }
    /* 条目区在撕离把手条带之下（updateActionRects base_y 计入
     * tearoffHeight，qmenu.cpp:360-361）。 */
    XRect_init(&out, rect.x,
               rect.y + xmenu_tearoffHeight(self) + (int)row * ah,
               rect.width, ah);
    return out;
}

void XMenu_setNoReplayFor(XMenu* self, XWidget* widget)
{
    if (self) self->m_noReplayFor = widget;
}

/* ==================== 平台菜单后端（对标 QPlatformMenu / QMenu::setPlatformMenu） ==================== */

/** @brief 动作树变化后的平台后端同步收敛助手（供各增删点调用）。 */
static void xmenu_syncPlatformBackend(XMenu* self)
{
    XMenu_syncPlatformMenu(self);
}

void XMenu_syncPlatformMenu(XMenu* self)
{
    XPlatformMenu* backend;
    if (!self)
        return;
    backend = XMenu_platformMenu_typed(self);
    if (backend)
        XPlatformMenu_syncFromMenu(backend, self->m_actions);
}

XPlatformMenu* XMenu_platformMenu_typed(const XMenu* self)
{
    XPlatformMenu* p;
    if (!self)
        return NULL;
    p = self->m_platformMenu;
    /* 只有**当前存活**的真实后端才是类型化对象；历史不透明句柄
     * （含任意整数位模式）按位存储，绝不解引用。 */
    return XPlatformMenu_isLive(p) ? p : NULL;
}

XPlatformMenu* XMenu_ensurePlatformMenu(XMenu* self)
{
    XPlatformMenu* backend;

    if (!self)
        return NULL;
    backend = XMenu_platformMenu_typed(self);
    if (backend)
        return backend;
    /* 历史不透明句柄占用时不覆盖（保持既有调用方往返语义）。 */
    if (self->m_platformMenu && !XPlatformMenu_isLive(self->m_platformMenu))
        return NULL;
    backend = XPlatformMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL);
    if (!backend)
        return NULL;
    self->m_platformMenu = backend;
    XMenu_syncPlatformMenu(self);
    return backend;
}

void XMenu_setPlatformMenu(XMenu* self, void* platformMenu)
{
    XPlatformMenu* incoming;
    XPlatformMenu* old;

    if (!self)
        return;
    incoming = XPlatformMenu_isLive((XPlatformMenu*)platformMenu)
                   ? (XPlatformMenu*)platformMenu
                   : NULL;
    old = XMenu_platformMenu_typed(self);
    /* 位模式相同即幂等（涵盖「同一真实后端」与「同一历史不透明句柄」
     * 两种情形）——不能只比 typed 结果，否则 0x1234 这类不透明句柄
     * 会被误判为「前后都 NULL」而跳过写入，破坏既有往返语义。 */
    if (self->m_platformMenu == (XPlatformMenu*)platformMenu)
        return;
    /* 旧真实后端由本菜单拥有：替换前释放（对标 QMenuPrivate::
     * setPlatformMenu 的「旧 platformMenu 无父则 delete」）。
     * 历史不透明句柄不是本模块对象，绝不释放。 */
    if (old)
        XClassDelete((XClass*)old);
    self->m_platformMenu = incoming ? incoming : (XPlatformMenu*)platformMenu;
    /* 新真实后端：立即真同步当前动作表（qmenu.cpp:3728-3731 的
     * syncPlatformMenu 语义）。 */
    if (incoming)
        XMenu_syncPlatformMenu(self);
}

void* XMenu_platformMenu(const XMenu* self)
{
    return self ? (void*)self->m_platformMenu : NULL;
}

void XMenu_setAsDockMenu(XMenu* self)
{
    /* 跨平台裁剪：无 macOS Dock 概念；沿用历史不透明哨兵记录调用
     * （非本模块对象，永不被当作真实后端解引用/释放）。 */
    if (self && !XMenu_platformMenu_typed(self))
        self->m_platformMenu = (XPlatformMenu*)(size_t)1;
}

void XMenu_showTearOffMenu(XMenu* self)
{
    /* 对标 QMenu::showTearOffMenu()（qmenu.cpp:2138-2142）：缺位重载
     * 定位在光标处（XCursor_pos 即 QCursor::pos 对应物，qcursor.h:52）。 */
    XPoint pos;
    if (!self)
        return;
    pos = XCursor_pos();
    XMenu_showTearOffMenu_2(self, &pos);
}

void XMenu_showTearOffMenu_2(XMenu* self, const XPoint* pos)
{
    XMenu* torn;
    XSize hint;
    XRect rect;

    /* 对标 QMenu::showTearOffMenu(const QPoint&)（qmenu.cpp:2119-2131）：
     * tornPopup 复用/惰性新建，sizeHint 定尺、pos 定位后显示。 */
    if (!self)
        return;
    torn = xmenu_tornPopupEnsure(self);
    if (!torn)
        return;
    hint = VXMenu_sizeHint((const XWidget*)torn);
    XRect_init(&rect, pos ? pos->x : 0, pos ? pos->y : 0,
               hint.width > 0 ? hint.width : 120,
               hint.height > 0 ? hint.height : 20);
    XWidget_setGeometryRect((XWidget*)torn, &rect);
    XWidget_show((XWidget*)torn);
    XWidget_activateWindow((XWidget*)torn);
    /* 独立顶层窗无宿主帧泵：show 后立即出首帧（popup 同款口径）。 */
    XWidget_flushBackingStore((XWidget*)torn, NULL);
}

void XMenu_hideTearOffMenu(XMenu* self)
{
    /* 对标 QMenu::hideTearOffMenu（qmenu.cpp:2149-2161）：close +
     * 指针置 NULL。X 侧撕离窗实例**复用**（隐藏不销毁，下次 show 复用
     * 同一实例；Qt WA_DeleteOnClose 即删——对外语义等价：隐藏后
     * isTearOffMenuVisible 为 false），指针保留由持有者析构统一回收。 */
    if (!self || !self->m_tarnPopup)
        return;
    XToolTip_hideText();   /* 撕离窗条目提示同步收起（关层口径）。 */
    XWidget_hide((XWidget*)self->m_tarnPopup);
}

bool XMenu_isTearOffMenuVisible(const XMenu* self)
{
    /* 对标 QMenu::isTearOffMenuVisible（qmenu.cpp:2110-2113）：
     * tornPopup 存在且可见。 */
    return self && self->m_tarnPopup &&
           XWidget_isVisible((const XWidget*)self->m_tarnPopup);
}





















#endif /* XWIDGET_ON && XMENU_ON */

#endif /* XGUI_ON */
