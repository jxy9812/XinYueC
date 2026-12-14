/**
 * @file       XMenuBar.c
 * @brief      菜单栏控件实现（对标 Qt 6.8 QMenuBar 全部公共 API）。
 * @details    与同名头文件的公共 API 一一对应；内部实现细节见
 *             头文件 @note 与函数级 Doxygen 注释。
 * @author     XinYueC 团队
 */

#if XGUI_ON

#include "XMenuBar.h"
#include "XStyle.h"
#include "XStyleOption.h"
#include "XMemory.h"
#include "XEvent.h"
#include "XWindowEvent.h" /* [局部刷新 2026-11-22] XPaintEvent_rect（PAINT 区域裁剪）。 */
#include "XVarList.h"
#include "XPainter.h"
#include "XGuiConfig.h"

#include "XAlgorithm.h"
#include "XWidget_Protected.h"
#include "XShortcut.h" /* Alt 助记键登记（XShortcutContext 枚举）。 */
#include "XPrintf.h" /* setCornerWidget/cornerWidget 非法角告警（对标 qWarning）。 */
#include "XGuiApplication.h" /* defaultUp 上翻判据所在屏 geometry（B17）。 */
#include "XPlatformMenu.h"   /* 平台菜单后端：XMenu 同步消费端（QPA 镜像）。 */
#include "XPlatformMenuBar.h"

#if XWIDGET_ON && XMENU_ON && XMENUBAR_ON
#include "XAbstractButton.h"
static uint32_t xsb_color_bar(const XMenuBar* bar, XPaletteColorRole role);
static int xmenubar_itemWidth(const XMenuBar* bar, const XAction* action);
/* 角件接管（P3-25）三助手：定义在几何段，paintEvent 先用到。 */
static int xmb_cornerWidgetWidth(XWidget* widget);
static int xmenubar_itemsStartX(const XMenuBar* bar);
static void xmb_layoutCornerWidgets(XMenuBar* bar);
/* [角件显隐监视 2026-11-22] 角件 Show/Hide 事件过滤器（对标
 * qmenubar.cpp:1441-1449 的 ShowToParent/HideToParent → _q_updateLayout）：
 * 定义在几何段，class_init 先注册。 */
static bool VX_menuBar_eventFilter(XObject* object, XObject* watched,
                                   XEvent* event);
/* [Alt 助记键 2026-11-22] 助记键重建（定义在信号辅助段，动作销毁槽先
 * 用到——对标 qmenubar.cpp:167-179）。 */
static void xmb_mnemonicRefresh(XMenuBar* self);
/* [局部刷新 2026-11-22] 只标脏单个条目矩形（定义在几何段，鼠标高亮
 * 路径与公开 setter 先用；对标 qmenubar.cpp:360-372 的 actionRect 局部
 * update）。 */
static void xmb_updateActionRect(XMenuBar* bar, XAction* action);
/* [QPA 平台后端] 菜单表变化后的平台菜单栏同步收敛点（定义在文件后段）。 */
static void xmb_syncPlatformBackend(XMenuBar* self);


/* ==================== 内部工具 ==================== */

static int xmb_actionIndex(const XMenuBar* self, const XAction* action)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_actions || !action) return -1;
    n = XVector_size_base((const XContainer*)self->m_actions);
    for (i = 0; i < n; ++i) {
        XAction** item = (XAction**)XVector_at_base(self->m_actions, i);
        if (item && *item == action) return (int)i;
    }
    return -1;
}

/* [死码清理 2026-11-11 P0-37] xmb_ownedAt 已删除：自建动作改挂菜单栏为
 * QObject 父（对标 Qt QAction(this) 父子所有权）后，析构/clear 不再按
 * 标记决定是否 XClassDelete，读取点清零；m_actionOwned 平行表保留，仅作
 * 「动作创建归属」的登记（析构/摘表时同步收缩）。 */

/** @brief 追加一个空菜单占位，保持 m_menus 与 m_actions 一一对齐
 *         （普通动作/分隔条不关联子菜单，与 addMenu 的真实条目并存）。 */
static void xmb_pushMenuSlot(XMenuBar* self)
{
    XMenu* menu = NULL;
    if (!self || !self->m_menus) return;
    XVector_push_back_1_base(self->m_menus, &menu);
}

/** @brief 在 index 处插入一个空菜单占位；index 越界时退化为追加。 */
static void xmb_insertMenuSlot(XMenuBar* self, int index)
{
    XMenu* menu = NULL;
    int64_t n;
    if (!self || !self->m_menus) return;
    n = XVector_size_base((const XContainer*)self->m_menus);
    if (index < 0 || (int64_t)index >= n)
        XVector_push_back_1_base(self->m_menus, &menu);
    else
        XVector_insert_1_base(self->m_menus, index, &menu, 1);
}

/** @brief 追加动作所有权标记（与各创建路径的动作追加成对调用）。 */
static void xmb_pushOwnedFlag(XMenuBar* self, bool owned)
{
    if (!self || !self->m_actionOwned) return;
    XVector_push_back_1_base(self->m_actionOwned, &owned);
}

/** @brief 在 index 处插入动作所有权标记；index<0 或越界时追加。 */
static void xmb_insertOwnedFlag(XMenuBar* self, int index, bool owned)
{
    int64_t n;
    if (!self || !self->m_actionOwned) return;
    n = XVector_size_base((const XContainer*)self->m_actionOwned);
    if (index < 0 || (int64_t)index >= n)
        XVector_push_back_1_base(self->m_actionOwned, &owned);
    else
        XVector_insert_1_base(self->m_actionOwned, index, &owned, 1);
}

/** @brief 追加一个空桥占位（普通动作/分隔条不建桥，保持平行表对齐）。 */
static void xmb_pushBridgeSlot(XMenuBar* self)
{
    void* bridge = NULL;
    if (!self || !self->m_bridges) return;
    XVector_push_back_1_base(self->m_bridges, &bridge);
}

/** @brief 在 index 处插入空桥占位；越界时追加。 */
static void xmb_insertBridgeSlot(XMenuBar* self, int index)
{
    void* bridge = NULL;
    int64_t n;
    if (!self || !self->m_bridges) return;
    n = XVector_size_base((const XContainer*)self->m_bridges);
    if (index < 0 || (int64_t)index >= n)
        XVector_push_back_1_base(self->m_bridges, &bridge);
    else
        XVector_insert_1_base(self->m_bridges, index, &bridge, 1);
}

/** @brief 动作销毁槽（对标 QWidget 的动作销毁自摘，QWidgetPrivate::
 *         _q_actionDestroyed）：动作被外部释放时把三张平行表同步摘除，
 *         避免 m_actions/m_menus 留下悬垂指针。
 * @details addMenu(QMenu*) 复用的 menuAction 归**子菜单**所有
 *          （gaps 196/194 修复后），子菜单先于菜单栏释放是常规路径。 */
static void xmb_actionDestroyedSlot(XObject* receiver, XVarList* args)
{
    XMenuBar* bar = (XMenuBar*)receiver;
    XObject* sender = XObject_sender(receiver);
    int index;
    int64_t n;
    (void)args;
    if (!bar || !sender || !bar->m_actions) return;
    index = xmb_actionIndex(bar, (XAction*)sender);
    if (index < 0) return;
    n = XVector_size_base((const XContainer*)bar->m_actions);
    if (bar->m_actionOwned &&
        XVector_size_base((const XContainer*)bar->m_actionOwned) == n)
        XVector_remove_base(bar->m_actionOwned, index, 1);
    if (bar->m_menus &&
        XVector_size_base((const XContainer*)bar->m_menus) == n)
        XVector_remove_base(bar->m_menus, index, 1);
    if (bar->m_bridges &&
        XVector_size_base((const XContainer*)bar->m_bridges) == n) {
        void** bp = (void**)XVector_at_base(bar->m_bridges, index);
        void* bridge = bp ? *bp : NULL;
        XVector_remove_base(bar->m_bridges, index, 1);
        if (bridge) XObject_deleteLater((XObject*)bridge);
    }
    XVector_remove_base(bar->m_actions, index, 1);
    if (bar->m_activeAction == (XAction*)sender)
        bar->m_activeAction = NULL;
    xmb_syncPlatformBackend(bar); /* QPA 镜像：动作销毁自摘 */
    /* 动作先亡：释放其助记键登记（对标 ActionRemoved → shortcutIndexMap
     * 重建，qmenubar.cpp:1241-1242/167-179）；triggered/changed 连接随
     * 动作析构自动消亡，无需显式 disconnect。 */
    xmb_mnemonicRefresh(bar);
    XWidget_update((XWidget*)bar);
}

/** @brief 把菜单栏动作登记进销毁自摘槽（所有挂接路径共用）。 */
static void xmb_trackAction(XMenuBar* self, XAction* action)
{
    if (!self || !action) return;
    XObject_connect((XObject*)action, XSignal(XObject_destroyed_signal),
                      (XObject*)self, xmb_actionDestroyedSlot,
                      XConnectionType_Direct);
}

/* [死码清理] xmb_menuForAction 已删除：全仓无调用点（见审计清单）。
 */

/** @brief 发射带动作参数的信号。 */
static void xmb_emitAction(XMenuBar* self, size_t signal, XAction* action)
{
    XVarList* args = XVarList_Create(XVar(XAction*, action));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/* ============ 普通动作 triggered 转发（Qt 对齐 2026-11-22） ============ */

/** @brief 普通动作触发转发到菜单栏 triggered(action)（对标
 *         qmenubar.cpp:1239-1240：ActionAdded 时对**每个**动作
 *         `connect(action, SIGNAL(triggered()), this, SLOT(_q_actionTriggered()))`；
 *         槽体 :496-502 用 sender() 发 `triggered(action)`）。
 * @note   addMenu/insertMenu 复用的 menuAction **不走本槽**——它由
 *         XMBBridge 在弹出关联菜单后发射一次栏 triggered（再连本槽会双发）；
 *         普通动作/分隔条/insertAction 注入动作均走本槽（Qt 对分隔条同样连接）。 */
static void xmb_actionTriggeredSlot(XObject* receiver, XVarList* args)
{
    XMenuBar* bar = (XMenuBar*)receiver;
    XObject* sender = XObject_sender(receiver);
    (void)args;
    if (!bar || !sender)
        return;
    xmb_emitAction(bar, (size_t)XMenuBar_triggered_signal, (XAction*)sender);
}

/** @brief 连接普通动作的 triggered 转发（与 xmb_untrackTriggered 成对）。 */
static void xmb_trackTriggered(XMenuBar* self, XAction* action)
{
    if (!self || !action)
        return;
    XObject_connect((XObject*)action, XSignal(XAction_triggered_signal),
                      (XObject*)self, xmb_actionTriggeredSlot,
                      XConnectionType_Direct);
}

/** @brief 断开普通动作的 triggered 转发（对标 QMenuBar::event 的
 *         ActionRemoved 分支 `e->action()->disconnect(this)`，
 *         qmenubar.cpp:1241-1242）。
 * @details removeAction/clear **不 delete** 动作（动作仍归自身/调用方），
 *         若不断开，同一动作再 insertAction 会留下第二条连接（触发双发）。 */
static void xmb_untrackTriggered(XMenuBar* self, XAction* action)
{
    if (!self || !action)
        return;
    (void)XObject_disconnect((XObject*)action,
                             XSignal(XAction_triggered_signal),
                             (XObject*)self, xmb_actionTriggeredSlot);
}

/* ============ Alt 助记键（Qt 对齐 2026-11-22） ============ */

/** @brief 释放全部助记键快捷键登记（对标 QMenuBarPrivate::updateGeometries
 *         的 `releaseShortcut(shortcutIndexMap.value(j))` 段，
 *         qmenubar.cpp:171-176）。
 * @note  id 表与 m_actions 平行；id==0（文本无 & 助记键）不登记、不释放。 */
static void xmb_mnemonicClear(XMenuBar* self)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_mnemonicIds)
        return;
    n = (int64_t)XVector_size_base((const XContainer*)self->m_mnemonicIds);
    for (i = 0; i < n; ++i) {
        int* idp = (int*)XVector_at_base(self->m_mnemonicIds, i);
        if (idp && *idp != 0)
            XWidget_releaseShortcut((XWidget*)self, *idp);
    }
    XVector_clear_base((XContainer*)self->m_mnemonicIds);
}

/** @brief 重建 Alt 助记键登记（对标 QMenuBarPrivate::updateGeometries 的
 *         `grabShortcut(QKeySequence::mnemonic(actions.at(i)->text()))`，
 *         qmenubar.cpp:167-179）。
 * @details 动作文本里的 `&X` 经 XKeySequence_mnemonic 折算成 Alt+X 快捷键，
 *          以窗口上下文挂在菜单栏自身（焦点控件与菜单栏同顶层窗即命中，
 *          与 Qt `QWidget::grabShortcut` 缺省 Qt::WindowShortcut 同口径）；
 *          命中后由 VX_menuBar_event 的 XEVENT_TYPE_SHORTCUT 分支激活
 *          （qmenubar.cpp:1389-1398）。 */
static void xmb_mnemonicRefresh(XMenuBar* self)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_mnemonicIds || !self->m_actions)
        return;
    xmb_mnemonicClear(self);
    n = (int64_t)XVector_size_base((const XContainer*)self->m_actions);
    for (i = 0; i < n; ++i) {
        XAction** item = (XAction**)XVector_at_base(self->m_actions, i);
        int id = 0;
        if (item && *item) {
            const XString* text = XAction_text_const(*item);
            if (text && XString_length_base(text) > 0) {
                XKeySequence seq =
                    XKeySequence_mnemonic(XString_toUtf8(text));
                if (!XKeySequence_isEmpty(&seq))
                    id = XWidget_grabShortcut(
                        (XWidget*)self, &seq,
                        (int)XShortcutContext_WindowShortcut);
            }
        }
        XVector_push_back_1_base(self->m_mnemonicIds, &id);
    }
}

/** @brief 动作属性变化 → 重建助记键 + 联动条目几何/重绘。
 *  @note  Qt 的 ActionChanged 分支（qmenubar.cpp:1246-1249）：
 *         `if (isVisible() || isNativeMenuBar()) updateGeometries();
 *          if (isVisible()) update();`——文本/可见性变化会让条目宽与
 *         sizeHint 变化。X 的条目宽本就按动作文本现算，但 sizeHint
 *         缓存与画面要主动失效（旧实现无此监听：菜单标题 setTitle
 *         后菜单栏条目不刷新）。 */
static void xmb_actionChangedSlot(XObject* receiver, XVarList* args)
{
    XMenuBar* bar = (XMenuBar*)receiver;
    (void)args;
    if (!bar)
        return;
    xmb_mnemonicRefresh(bar);
    XWidget_updateGeometry((XWidget*)bar);
    XWidget_update((XWidget*)bar);
}

/** @brief 登记动作属性变化监听（与 xmb_untrackChanged 成对）。 */
static void xmb_trackChanged(XMenuBar* self, XAction* action)
{
    if (!self || !action)
        return;
    XObject_connect((XObject*)action, XSignal(XAction_changed_signal),
                      (XObject*)self, xmb_actionChangedSlot,
                      XConnectionType_Direct);
}

/** @brief 断开动作属性变化监听（removeAction/clear 路径，防重复连接）。 */
static void xmb_untrackChanged(XMenuBar* self, XAction* action)
{
    if (!self || !action)
        return;
    (void)XObject_disconnect((XObject*)action,
                             XSignal(XAction_changed_signal),
                             (XObject*)self, xmb_actionChangedSlot);
}

/** @brief Alt 助记键激活（对标 QMenuBar::event 的 Shortcut 分支，
 *         qmenubar.cpp:1389-1398 → QMenuBarPrivate::_q_internalShortcutActivated，
 *         qmenubar.cpp:1670-1691）。
 * @details 本库快捷键事件只携带键码/修饰位（无 QShortcutEvent 的 id 载荷，
 *          见 XWidget_grabShortcut 头注）⇒ 按动作当前文本重算助记键反查。
 *          命中唯一动作且 enabled（对标 activateAction 的
 *          `!action->isEnabled()` 闸，qmenubar.cpp:482-484）时：置当前
 *          高亮（setCurrentAction）并触发——关联菜单经 addMenu 桥弹出，
 *          普通动作经 xmb_actionTriggeredSlot 转发栏 triggered。
 * @note  **歧义不动作**：XShortcut 歧义派发对每个命中登记件各投一条事件
 *        （XShortcut_activate_2 的集合广播），逐条激活会让同一动作触发
 *        N 次；Qt 只发一条事件（可能激活任意一个）。宁可不动作。
 * @return true 表示已消费该快捷键事件。 */
static bool xmb_mnemonicActivate(XMenuBar* self, XKeyEvent* keyEvent)
{
    int64_t i;
    int64_t n;
    int matches = 0;
    XAction* match = NULL;
    int key;
    XKeyboardModifiers mods;

    if (!self || !keyEvent || !self->m_actions)
        return false;
    key = XKeyEvent_key(keyEvent);
    mods = XKeyEvent_modifiers(keyEvent);
    n = (int64_t)XVector_size_base((const XContainer*)self->m_actions);
    for (i = 0; i < n; ++i) {
        XAction** item = (XAction**)XVector_at_base(self->m_actions, i);
        const XString* text;
        XKeySequence seq;

        if (!item || !*item)
            continue;
        text = XAction_text_const(*item);
        if (!text || XString_length_base(text) <= 0)
            continue;
        seq = XKeySequence_mnemonic(XString_toUtf8(text));
        if (XKeySequence_isEmpty(&seq))
            continue;
        if (seq.combos[0].key != key)
            continue;
        if ((seq.combos[0].modifiers & XKeyboardModifier_AltModifier) !=
            (mods & XKeyboardModifier_AltModifier))
            continue;
        ++matches;
        match = *item;
    }
    if (matches != 1 || !match)
        return false;
    if (!XAction_isEnabled(match))
        return false;
    XMenuBar_setActiveAction(self, match);
    XAction_trigger(match);
    return true;
}

/** @brief 桥：动作触发时弹出关联菜单（per-action 闭包等价物）。 */
XCLASS_DEFINE_BEGING(XMBBridge)
XCLASS_DEFINE_EXTEND_END(XMBBridge, XObject)

typedef struct XMBBridge
{
    XObject m_base;      /**< 基类成员；必须是第一个。 */
    XMenuBar* m_bar;     /**< 所属菜单栏（借用）。 */
    XMenu* m_menu;       /**< 动作关联的菜单（借用，可为 NULL）。 */
    XAction* m_action;   /**< 关联动作（借用）。 */
} XMBBridge;

static XVtable* XMBBridge_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XMBBridge)
    XVTABLE_INHERIT_XCLASS(XObject);
    return XVTABLE_DEFAULT;
}

static XMBBridge* xmb_bridgeCreate(XMenuBar* bar, XMenu* menu, XAction* action)
{
    XMBBridge* bridge =
        (XMBBridge*)XMemory_malloc(sizeof(*bridge),
                                   XCLASS_DEFAULT_MEMORY_TYPE);
    if (!bridge) return NULL;
    XMemset(bridge, 0, sizeof(*bridge));
    XObject_init(&bridge->m_base);
    XClassSetVtable(bridge, XMBBridge);
    Set_Class_Memory(bridge, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(bridge, true);
    bridge->m_bar = bar;
    bridge->m_menu = menu;
    bridge->m_action = action;
    /* [所有权 2026-11-11] 桥改挂菜单栏为 QObject 父（此前挂动作）：addMenu
     * 复用 menu->menuAction() 后动作归子菜单所有（gaps 196），外部菜单
     * 可能先于菜单栏释放——桥随动作销毁会留下 m_bar 悬垂的窗口期。
     * 挂菜单栏后桥与菜单栏同寿；动作先亡时其连接表一并消亡，桥不再被
     * 回调（槽指针只是不再触发），菜单栏析构统一回收。 */
    if (bar)
        XObject_setParent(&bridge->m_base, (XObject*)bar);
    return bridge;
}

static void xmb_bridgeTriggeredSlot(XObject* receiver, XVarList* args)
{
    XMBBridge* bridge = (XMBBridge*)receiver;
    XMenuBar* bar;
    XMenu* menu;
    if (!bridge || !bridge->m_bar) return;
    bar = bridge->m_bar;
    menu = bridge->m_menu;
    if (menu) {
        /* SP-07②：对标 QMenuBarPrivate::popupAction 的
         * `activeMenuPriv->causedPopup.widget = q;`（qmenubar.cpp:285-286）——
         * 必须在 :298 的 `activeMenu->sizeHint()` **之前**置位，菜单便按
         * 「非上下文菜单」计算快捷键列（qmenu.cpp:324-330 的
         * isContextMenu 判据）；菜单关闭时由 xmenu_close 清除（对标
         * hideMenu 的 causedPopup.widget = nullptr，qmenu.cpp:619-622）。 */
        XMenu_setCausedByMenuBar(menu, true);
        /* 对标 QMenuBar:菜单弹出于触发动作的全局位置(动作矩形
         * 左下角),而非屏幕原点(0,0)。 */
        XRect r = XMenuBar_actionGeometry(bar, bridge->m_action);
        XPoint local;
        XPoint g;
        local.x = r.x;
        local.y = r.y + r.height;
        /* [弹窗随转·逻辑全局 2026-10-22] mapToGlobal 返回设备全局（旋转
           正变换后），XMenu_popup→setGeometryRect 需逻辑全局——90/270 下
           菜单错位（同 XComboBox xcombo_popupReposition 根修）。自持父链
           累加逻辑偏移+顶层逻辑原点，rot==0 与 mapToGlobal 逐位一致。 */
        XPoint_init(&g, 0, 0);
        {
            XWidget* top = XWidget_topLevelWidget((XWidget*)bar);
            const XWidget* w = (const XWidget*)bar;
            while (w && !w->m_isWindow) {
                g.x += w->m_windowRect.x;
                g.y += w->m_windowRect.y;
                w = (const XWidget*)XObject_parent((XObject*)w);
            }
            if (top) {
                g.x += top->m_windowRect.x;
                g.y += top->m_windowRect.y;
            }
        }
        g.x += local.x;
        g.y += local.y;
        /* [B17 defaultUp 上翻判定 2026-11-20] 对标 QMenuBarPrivate::
         * popupAction 上翻段（Qt 6.8.3 qmenubar.cpp:298/:307/:308/
         * :309/:331-332 原文逐字）：
         *   :298  const QSize popup_size = activeMenu->sizeHint();
         *   :307  pos = QPoint(qMax(pos.x(), screenRect.x()),
         *                      qMax(pos.y(), screenRect.y()));
         *   :308  const bool fitUp = (pos.y() - popup_size.height()
         *                             >= screenRect.top());
         *   :309  const bool fitDown = (pos.y() + popup_size.height()
         *                               <= screenRect.bottom());
         *   :331  if (!defaultPopDown || (fitUp && !fitDown))
         *   :332      pos.setY(qMax(screenRect.y(), q->mapToGlobal(
         *             QPoint(0, actionRect.top()-popup_size.height())).y()));
         * 且 :307 先把 pos.y 钳到 screenRect.y()；defaultPopDown =
         * !defaultUp（setDefaultUp 取反落位，qmenubar.cpp:871）。
         * 落法（本机 Qt 6.8.0 offscreen 探针四组合实测，见
         * XMenuBarAlignTest.defaultUpPopupPlacementMatrix）：
         * ① defaultUp=true：**无条件**上翻（不查 fitUp；上方放不下时
         *    y 被 qMax 钳到屏顶，Qt 此路菜单会盖住菜单栏——探针贴屏顶/
         *    屏中 defaultUp=true 时菜单均落屏顶 OVERLAP）。旧口径
         *    「上方放不下保持下方落位」与 Qt 可观察行为不符，作废。
         * ② defaultUp=false：仅 fitUp && !fitDown（下方放不下且上方
         *    放得下）自动上翻；探针贴屏底 defaultUp=false 实测
         *    y=actionTop-popupH 精确吻合（279=779-500）。
         * screenRect 用动作锚点所在屏的 **geometry**（Qt popupScreen->
         * geometry()，qmenubar.cpp:306，非 availableGeometry）；
         * popup_size 取菜单 sizeHint（:298）。本框架下翻缺省落位
         * y=动作矩形底边（Qt 为 bottomLeft+(0,1) 隔 1px 的视觉细节，
         * 维持既有口径），fitUp/fitDown 判据与上翻公式在同一 pos 上
         * 对齐；Qt :313-329「上下都放不下时水平移位」不在此层（XGui
         * 的水平钳制统一由 XMenu_popup 的屏幕钳制承担）。 */
        {
            XSize menuHint = XWidget_sizeHint_base((const XWidget*)menu);
            int menuH = menuHint.height > 0 ? (int)menuHint.height : 0;
            if (menuH > 0) {
                XScreen* screen = XGuiApplication_screenAt(&g);
                XRect screenRect;
                int topGlobal = g.y - r.height; /* 动作矩形顶边的全局 Y */
                int posY;       /* Qt :307 钳屏顶后的 pos.y */
                bool fitUp;
                bool fitDown;
                if (!screen) screen = XGuiApplication_primaryScreen();
                if (screen)
                    screenRect = XScreen_geometry(screen);
                else
                    XRect_init(&screenRect, 0, 0, 0, 0);
                posY = g.y > screenRect.y ? g.y : screenRect.y;
                fitUp = (posY - menuH >= screenRect.y);
                fitDown = (posY + menuH <=
                           screenRect.y + screenRect.height - 1);
                if (bar->m_defaultUp || (fitUp && !fitDown))
                    g.y = topGlobal - menuH > screenRect.y
                              ? topGlobal - menuH
                              : screenRect.y;
            }
        }
        XMenu_popup(menu, &g);
    }
    if (args)
        XVarList_args_1(args, bool, checkedIgnored);
    xmb_emitAction(bar, (size_t)XMenuBar_triggered_signal,
                   bridge->m_action);
}

static void xmb_bridgeHoveredSlot(XObject* receiver, XVarList* args)
{
    XMBBridge* bridge = (XMBBridge*)receiver;
    if (!bridge || !bridge->m_bar) return;
    /* 对标 QMenuBar::hovered(action)：载荷是被悬停的动作本身（此前
     * 取 m_activeAction，若悬停先于激活动作同步则载荷错位）。
     * XAction_hovered_signal 为无参信号（空 VarList），args 不可解包。 */
    (void)args;
    xmb_emitAction(bridge->m_bar,
                   (size_t)XMenuBar_hovered_signal,
                   bridge->m_action);
}

static void xmb_bridgeMenuAboutToHideSlot(XObject* receiver, XVarList* args)
{
    XMBBridge* bridge = (XMBBridge*)receiver;
    XMenuBar* bar;
    (void)args;
    if (!bridge || !bridge->m_bar) return;
    bar = bridge->m_bar;
    /* 对标 QMenu::hideEvent 的菜单栏回链（qmenu.cpp:2728-2730：
     * 「if (QMenuBar *mb = qobject_cast<QMenuBar*>(d->causedPopup.widget))
     * mb->d_func()->setCurrentAction(nullptr)」→ QMenuBarPrivate::
     * setCurrentAction 清 currentAction 并 q->update，qmenubar.cpp:341-373）：
     * 弹层关闭链必须复位菜单栏按压高亮并重绘——此前缺失该回链，Esc/
     * 点外/触发任一路径关闭弹层后「文件」蓝色按压态永不复位
     * （复扫 r2 lane2 #59 像素实证：基线 (40,126)=RGB(239,239,239) vs
     * 关闭后 RGB(48,140,198)）。Qt 侧该回链仅在弹层确由本菜单栏弹出
     * （causedPopup.widget==mb）时生效；此处回链挂在 addMenu/insertMenu
     * 建立的桥上，与 Qt 的弹出归因一一对应（demo/常规用法中该菜单
     * 仅经本菜单栏弹出）。aboutToHide 在 XMenu 关闭链中先于 hide 发射
     * （XMenu.c xmenu_close），此时菜单栏对象必然存活。
     * [局部刷新 2026-11-22] 清高亮只影响旧条目：按旧 actionRect 局部
     * 标脏（与 QMenuBarPrivate::setCurrentAction 的旧条目 update 同款，
     * qmenubar.cpp:367-368），不再整条重绘。 */
    if (bar->m_activeAction) {
        XAction* previous = bar->m_activeAction;

        bar->m_activeAction = NULL;
        xmb_updateActionRect(bar, previous);
    }
}

/* ==================== 生命周期与虚表 ==================== */

/** @brief 条目绘制矩形是否与 PAINT 脏区相交（局部刷新的行级跳过）。
 *  @details dirty 为 NULL 时（裁剪编译开关关闭，paintEvent 不带脏区）
 *          恒真，保持整条重绘的旧行为。
 *  @param rect 条目实际绘制矩形（控件局部坐标）。
 *  @param dirty PAINT 事件矩形（控件局部坐标）；NULL=整幅。
 *  @return 该条目需要绘制返回 true。 */
static bool xmb_rectNeedsPaint(const XRect* rect, const XRect* dirty)
{
    return !dirty || XRect_intersects(rect, dirty);
}

static void VX_menuBar_paintEvent(XWidget* self, XEvent* event)
{
    XMenuBar* bar = (XMenuBar*)self;
    XPainter painter;
    XImage* image;
    XPoint offset;
    int64_t i;
    int64_t n;
    int x;
    uint32_t text;
    const XRect* dirty = NULL; /* 非 NULL=PAINT 脏区（XPAINTER_CLIP_ON）。 */
#if XPAINTER_CLIP_ON
    XRect dirtyRect;
#endif
    /* PAINT 类型闸：下方要读 XPaintEvent 矩形做局部刷新，非 PAINT 事件
     * 一律不受理（与 XMenu.c VXMenu_paintEvent 同口径）。 */
    if (!bar || !event || XEvent_type(event) != XEVENT_TYPE_PAINT) return;
    /* [P3-25 角件接管] paint 前按 sizeHint 把左右角件贴到位（对标
     * QMenuBarPrivate::updateLayout 的角件定位；幂等，稳态无重排）。 */
    xmb_layoutCornerWidgets(bar);
    x = xmenubar_itemsStartX(bar);
    image = XWidget_paintImage(self);
    if (!image) return;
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
     * systemClip；与 XPushButton.c:847-850、XTreeView.c:2750-2756 同
     * 范式）：悬停换条目只重绘旧/新两条（qmenubar.cpp:360-372 对旧/新
     * actionRect 分别 update），面板底与条目文本都裁到脏区。事件矩形
     * 是控件局部坐标，translate 之后设置使裁剪与绘制同处 painter 坐标
     * 系。 */
    dirtyRect = XPaintEvent_rect((const XPaintEvent*)event);
    XPainter_setClipRect(&painter, &dirtyRect,
                         XPainterClipOperation_ReplaceClip);
    dirty = &dirtyRect;
#endif
    text = xsb_color_bar(bar, XPaletteColorRole_WindowText);
#if XSTYLE_ON
    if (XWidget_style((const XWidget*)self) != NULL) {
        /* Fusion/公共风格接管：面板 + 每项走 PE_PanelMenuBar/CE_MenuBarItem。 */
        XStyle* style = XWidget_style((const XWidget*)self);
        XStyleOption panel;
        XStyleOption_init(&panel, XStylePE_PanelMenuBar);
        {
            XRect pr;
            XRect_init(&pr, 0, 0, XWidget_width(self), XWidget_height(self));
            panel.m_rect = pr;
        }
        panel.m_state = XWidget_isEnabled(self) ? XStyleState_Enabled : 0;
#if XPALETTE_ON
        panel.m_palette = XWidget_palette(self);
#endif
        XStyle_drawPrimitive_base(style, XStylePE_PanelMenuBar, &panel, &painter,
                             self);
        if (bar->m_actions) {
            n = XVector_size_base((const XContainer*)bar->m_actions);
            for (i = 0; i < n; ++i) {
                XAction** item = (XAction**)XVector_at_base(bar->m_actions, i);
                XFont font = XWidget_font(self);
                const XString* title;
                if (item && *item) {
                    XStyleOption mi;
                    title = XAction_text_const(*item);
                    XStyleOption_init(&mi, XStyleCE_MenuBarItem);
                    {
                        int mw = title
                            ? XPainter_textWidth(&font, XString_toUtf8(title))
                              + 16 : 24;
                        XRect mr;
                        XRect_init(&mr, x - 8, 0, mw, XWidget_height(self));
                        mi.m_rect = mr;
                    }
                    mi.m_state = XWidget_isEnabled(self)
                        ? XStyleState_Enabled : 0;
                    if (*item == bar->m_activeAction) {
                        /* 悬停高亮（复扫 R-70）：激活条目按 Fusion 口径
                         * 置 selected+sunken（CE_MenuBarItem 据此画高亮
                         * 框，对标 Qt 菜单栏活动项）。 */
                        mi.m_state |= XStyleState_Selected |
                                      XStyleState_Sunken;
                        mi.m_selected = true;
                    }
                    mi.m_text = title ? XString_toUtf8(title) : "";
#if XPALETTE_ON
                    mi.m_palette = XWidget_palette(self);
#endif
                    /* [局部刷新 2026-11-22] 条目绘制矩形（mi.m_rect）与
                     * PAINT 脏区不相交则整条跳过；布局游标照常推进，
                     * 后续条目位置不变。 */
                    if (!xmb_rectNeedsPaint(&mi.m_rect, dirty)) {
                        x += mi.m_rect.width;
                        XClassDeinit(&font);
                        continue;
                    }
                    XPainter_setFont(&painter, &font);
                    XStyle_drawControl_base(style, XStyleCE_MenuBarItem, &mi,
                                            &painter, self);
                    x += mi.m_rect.width;
                }
                /* 字体深拷贝在守卫外分配（XWidget_font 返回独立副本），
                 * 释放必须与分配同层配对：NULL 条目迭代同样要释放，
                 * 否则 m_actions 混入 NULL 哨兵时 font 及其家族串泄漏。 */
                XClassDeinit(&font);
            }
        }
        XPainter_deinit(&painter);
        return;
    }
#endif /* XSTYLE_ON */
    if (bar->m_actions) {
        n = XVector_size_base((const XContainer*)bar->m_actions);
        for (i = 0; i < n; ++i) {
            XAction** item =
                (XAction**)XVector_at_base(bar->m_actions, i);
            XFont font = XWidget_font(self);
            const XString* title;
            if (item && *item) {
                title = XAction_text_const(*item);
                /* [局部刷新 2026-11-22] 条目探测矩形取高亮条宽与文本宽的
                 * 较大者：自绘回退分支文本无宽度限制，可能超出固定 60px
                 * 条目宽，只按条目宽探测会漏画溢出到脏区的文本像素。
                 * 不相交则整条跳过，游标推进与下方绘制分支同口径。 */
                {
                    int probeW = xmenubar_itemWidth(bar, *item);
                    int textW =
                        (title && XString_length_base(title) > 0)
                            ? XPainter_textWidth(&font,
                                                 XString_toUtf8(title))
                            : 0;
                    XRect probe;
                    int advance;

                    if (textW > probeW)
                        probeW = textW;
                    /* 字形墨迹可越出 advance 宽度（斜体/负 bearing），
                     * 探测宽再留 16px 余量，确保不漏画溢出像素。 */
                    probeW += 16;
                    XRect_init(&probe, x, 0, probeW,
                               XWidget_height(self));
                    advance = (title && XString_length_base(title) > 0)
                                  ? 60
                                  : 12;
                    if (!xmb_rectNeedsPaint(&probe, dirty)) {
                        x += advance;
                        XClassDeinit(&font);
                        continue;
                    }
                }
                if (*item == bar->m_activeAction) {
                    /* 悬停高亮（复扫 R-70）：高亮条与 actionAt 命中判定
                     * 同宽（xmenubar_itemWidth）。 */
                    XRect hl;
                    XRect_init(&hl, x, 0, xmenubar_itemWidth(bar, *item),
                               XWidget_height(self));
                    XPainter_fillRect(&painter, &hl, 0xFFB0C4DEu);
                }
                if (title && XString_length_base(title) > 0) {
                    XPainter_setFont(&painter, &font);
                    XPainter_drawText(&painter, x, 16,
                                      XString_toUtf8(title), text);
                    x += 60; /* 固定间距确保中文菜单文字不重叠。 */
                } else {
                    x += 12;
                }
            }
            /* 同上：释放挪出守卫，与守卫外的 XWidget_font 深拷贝配对。 */
            XClassDeinit(&font);
        }
    }
    XPainter_deinit(&painter);
}

static uint32_t xsb_color_bar(const XMenuBar* bar, XPaletteColorRole role)
{
#if XPALETTE_ON
    XPalette palette = XWidget_palette((XWidget*)bar);
    XColor c = XPalette_color(&palette, XPaletteColorGroup_Current, role);
    return XColor_rgba(&c);
#else
    (void)bar;
    (void)role;
    return 0xFF000000u;
#endif /* XPALETTE_ON */
}

static void VX_menuBar_deinit(XMenuBar* self)
{
    if (!self) return;
    if (self->m_actions) {
        /* [P0-37 所有权 2026-11-11] 自建动作（addAction 系/addSeparator 系）
         * 创建时已挂菜单栏为 QObject 父（对标 Qt QAction(this) 父子所有权，
         * 见各创建点），随基类子对象级联回收（XObject.c VXObject_deinit 的
         * 子表快照式析构）——此处**不再逐个 XClassDelete**，与 Qt ~QWidget
         * 同口径（析构只拆自身簿记，动作走父子链）。借用动作（insertAction
         * 注入 / addMenu 复用的 menuAction）归其所有者，本就只摘表。
         * 时序取证：本函数在前段只摘表并回收桥，随后才经
         * XClass_Deinit_Parent 链进入 VXObject_deinit 的子级联；动作子对象
         * 在级联里析构时 destroyed 槽（xmb_actionDestroyedSlot）会被触发，
         * 但 m_actions 已在本函数置 NULL ⇒ 槽守卫早退，不会触碰已释放的表
         * （XObject.c:82 destroyed 于析构起点发射、:84 起才删子对象）。 */
        while (XVector_size_base((const XContainer*)self->m_actions) > 0) {
            int64_t sizeBefore =
                XVector_size_base((const XContainer*)self->m_actions);
            /* 桥归菜单栏所有：同步 XClassDelete（析构路径不能 deleteLater
             * ——事件循环时点不定，桥析构时要从父（本对象）children 摘链，
             * 本对象须仍存活）。桥析构即从 m_children 自摘（XObject.c:135），
             * 后续子级联不会二次删除。 */
            if (self->m_bridges &&
                XVector_size_base((const XContainer*)self->m_bridges) ==
                    sizeBefore) {
                void** bp =
                    (void**)XVector_at_base(self->m_bridges, 0);
                void* bridge = bp ? *bp : NULL;
                XVector_remove_base(self->m_bridges, 0, 1);
                if (bridge) XClassDelete((XClass*)bridge);
            }
            if (self->m_actionOwned &&
                XVector_size_base(
                    (const XContainer*)self->m_actionOwned) == sizeBefore)
                XVector_remove_base(self->m_actionOwned, 0, 1);
            if (self->m_menus &&
                XVector_size_base((const XContainer*)self->m_menus) ==
                    sizeBefore) {
                /* SP-07④：菜单离开菜单栏（clear/析构）⇒ 清锚回收快捷键
                 * 登记（须在菜单控件仍存活时调用）。 */
                XMenu** mp = (XMenu**)XVector_at_base(self->m_menus, 0);
                if (mp && *mp)
                    XMenu_setMenuBarWidget(*mp, NULL);
                XVector_remove_base(self->m_menus, 0, 1);
            }
            {
                XAction** ap =
                    (XAction**)XVector_at_base(self->m_actions, 0);
                /* 析构摘表同步归还关联登记（此后不再展示这些动作）；
                 * 与 add/insert 的 XAction_addAssociatedObject 成对。 */
                XAction_removeAssociatedObject(ap ? *ap : NULL);
            }
            XVector_remove_base(self->m_actions, 0, 1);
        }
        XClassDelete(self->m_actions);
        self->m_actions = NULL;
    }
    if (self->m_menus) {
        XClassDelete(self->m_menus);
        self->m_menus = NULL;
    }
    if (self->m_bridges) {
        /* 残余桥（动作已先亡而槽被断开的罕见路径）：桥以菜单栏为父，
         * 由基类级联回收前先清容器。 */
        XClassDelete(self->m_bridges);
        self->m_bridges = NULL;
    }
    if (self->m_actionOwned) {
        XClassDelete((XClass*)self->m_actionOwned);
        self->m_actionOwned = NULL;
    }
    /* [Alt 助记键] id 表只存整数；XShortcut 登记件是菜单栏子对象，由
     * 基类级联回收，这里不逐个 release。 */
    if (self->m_mnemonicIds) {
        XClassDelete((XClass*)self->m_mnemonicIds);
        self->m_mnemonicIds = NULL;
    }
    /* 平台菜单栏后端由本栏拥有（对标 QMenuBar 析构 delete platformMenuBar，
     * qmenubar.cpp:728-729）：级联释放其全部平台子菜单。 */
    {
        XPlatformMenuBar* backend = XMenuBar_platformMenuBar_typed(self);
        if (backend) {
            self->m_platformMenuBar = NULL;
            XClassDelete((XClass*)backend);
        }
    }
    XClass_Deinit_Parent(XWidget, (XWidget*)self);
}

/** @brief 按下：命中动作即触发（triggered 桥接负责弹出对应菜单）。
 * @note  命中经 XMenuBar_actionAt 按条目宽度累计判定，与绘制布局
 *        同口径；未命中动作时忽略事件。 */
static void VX_menuBar_mousePressEvent(XWidget* self, XEvent* event)
{
    XMenuBar* bar = (XMenuBar*)self;
    XMouseEvent* me;
    XPoint pos;
    XAction* action;
    if (!bar || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS) return;
    me = (XMouseEvent*)event;
    pos = XMouseEvent_position(me);
    action = XMenuBar_actionAt(bar, &pos);
    if (action) {
        /* 对标 QMenuBar：按下即激活条目（高亮）再触发，triggered 桥接
         * 负责弹出关联菜单。[局部刷新 2026-11-22] 高亮变化只重绘旧/新
         * 条目（qmenubar.cpp:360-372 对旧 currentAction 与新 action 的
         * actionRect 分别 update），不整条重绘。 */
        if (action != bar->m_activeAction) {
            XAction* previous = bar->m_activeAction;

            bar->m_activeAction = action;
            xmb_updateActionRect(bar, previous);
            xmb_updateActionRect(bar, action);
        }
        XAction_trigger(action);
        XEvent_accept(event);
        return;
    }
    XEvent_ignore(event);
}

/** @brief 悬停：高亮条目并发射 hovered(action)（复扫 R-70，对标
 *  QMenuBar 悬停驱动：内部 hover 处理对任意动作——含不关联菜单的普通
 *  动作——发 hovered；条目变化才发射，避免同条目内移动重复刷）。 */
static void VX_menuBar_mouseMoveEvent(XWidget* self, XEvent* event)
{
    XMenuBar* bar = (XMenuBar*)self;
    XMouseEvent* me;
    XPoint pos;
    XAction* action;
    if (!bar || !event || XEvent_type(event) != XEVENT_TYPE_MOUSE_MOVE)
        return;
    me = (XMouseEvent*)event;
    pos = XMouseEvent_position(me);
    action = XMenuBar_actionAt(bar, &pos);
    if (action && action != bar->m_activeAction) {
        XAction* previous = bar->m_activeAction;

        bar->m_activeAction = action;
        /* [局部刷新 2026-11-22] 悬停换条目只重绘旧/新 actionRect
         * （对标 qmenubar.cpp:360-372），不整条重绘。 */
        xmb_updateActionRect(bar, previous);
        xmb_updateActionRect(bar, action);
        xmb_emitAction(bar, (size_t)XMenuBar_hovered_signal, action);
        XEvent_accept(event);
        return;
    }
    XEvent_ignore(event);
}

/** @brief 指针离开菜单栏：清除悬停高亮（对标 QMenuBar 移出条目去激活）。 */
static void VX_menuBar_leaveEvent(XWidget* self, XEvent* event)
{
    XMenuBar* bar = (XMenuBar*)self;
    if (!bar || !event) return;
    if (bar->m_activeAction) {
        XAction* previous = bar->m_activeAction;

        bar->m_activeAction = NULL;
        /* [局部刷新 2026-11-22] 移出只清旧高亮：按旧 actionRect 标脏。 */
        xmb_updateActionRect(bar, previous);
    }
    XEvent_accept(event);
}

/** @brief 事件槽（对标 QMenuBar::event 的 Shortcut 分支，
 *         qmenubar.cpp:1389-1398）：Alt 助记键快捷键事件 → 激活对应动作。
 * @details 快捷键事件由 XWidget_grabShortcut 登记的 XShortcut 激活后经
 *          XWidget_sendEvent 投递（type==XEVENT_TYPE_SHORTCUT 的 XKeyEvent，
 *          载荷只有键码/修饰位）；其余事件原样交父类。
 * @return 已消费返回 true（不再交给父类）。 */
static bool VX_menuBar_event(XWidget* self, XEvent* event)
{
    XMenuBar* bar = (XMenuBar*)self;

    if (bar && event && XEvent_type(event) == XEVENT_TYPE_SHORTCUT) {
        if (xmb_mnemonicActivate(bar, (XKeyEvent*)event)) {
            XEvent_accept(event);
            return true;
        }
    }
    return XClass_Parent(XWidget, EXObject_Event,
                         bool (*)(XObject*, XEvent*))((XObject*)self, event);
}

/* SizeHint 虚槽（对标 Qt 的 sizeHint/minimumSizeHint 虚函数；
 * 《api命名风格》`*_base` 契约：业务体收编在 static VX* 槽内，经
 * class_init 注册虚表，对外唯一入口是 XWidget_sizeHint_base /
 * XWidget_minimumSizeHint_base 虚分派，不再设无后缀公开函数与
 * 转发桥）。 */
static XSize VXMenuBar_sizeHint(const XWidget* self);
static XSize VXMenuBar_minimumSizeHint(const XWidget* self);

/** @brief 调整大小：交父类后按新宽重贴左右角件（P3-25，对标
 *         QMenuBarPrivate::updateLayout 随宽重排角件）。 */
static void VX_menuBar_resizeEvent(XWidget* self, XEvent* event)
{
    XMenuBar* bar = (XMenuBar*)self;
    if (!bar) return;
    XClass_Parent(XWidget, EXWidget_ResizeEvent,
                  void (*)(XWidget*, XEvent*))((XWidget*)self, event);
    xmb_layoutCornerWidgets(bar);
}

XVtable* XMenuBar_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XMenuBar)
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_SizeHint, VXMenuBar_sizeHint);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MinimumSizeHint, VXMenuBar_minimumSizeHint);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VX_menuBar_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent,
                             VX_menuBar_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent,
                             VX_menuBar_mouseMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_LeaveEvent, VX_menuBar_leaveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ResizeEvent, VX_menuBar_resizeEvent);
    /* [Alt 助记键 2026-11-22] 快捷键事件激活（对标 QMenuBar::event）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXObject_Event, VX_menuBar_event);
    /* [角件显隐监视 2026-11-22] 角件 Show/Hide → 重排（对标
     * QMenuBar::eventFilter 的 ShowToParent/HideToParent 分支）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXObject_EventFilter, VX_menuBar_eventFilter);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VX_menuBar_deinit);
    return XVTABLE_DEFAULT;
}

void XMenuBar_init(XMenuBar* self, XWidget* parent, XWidgetFlags flags)
{
    XSize hint;
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XWidget_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XMenuBar);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    self->m_actions = XVector_Create(XAction*);
    self->m_menus = XVector_Create(XMenu*);
    self->m_bridges = XVector_Create(void*);
    self->m_actionOwned = XVector_Create(bool);
    /* [Alt 助记键 2026-11-22] 与 m_actions 平行的 XShortcut id 表。 */
    self->m_mnemonicIds = XVector_Create(int);
    self->m_defaultUp = false;
    XRect_init(&self->m_base.m_windowRect, 0, 0, 0, 0);
    XWidget_resize(self, 200, 22);
    hint.width = 200;
    hint.height = 22;
    XWidget_setSizeHint((XWidget*)self, &hint);
    /* [minimumSizeHint 补齐 2026-10-27 框架对齐] Qt 同类控件的
     * minimumSizeHint 不低于其 sizeHint（对标 Qt 6.8.3 各控件
     * minimumSizeHint 实现）：补齐后布局竖排收缩有真实下界，
     * 此前 min=0 控件可被压塌至不可见。 */
    XWidget_setMinimumSizeHint((XWidget*)self, &hint);
}

XMenuBar* XMenuBar_create_ex(XMemoryType memory, XWidget* parent,
                             XWidgetFlags flags)
{
    XMenuBar* self = (XMenuBar*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XMenuBar_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 菜单管理 ==================== */

XAction* XMenuBar_addMenu(XMenuBar* self, XMenu* menu)
{
    XAction* action;
    XMBBridge* bridge;
    if (!self || !menu || !self->m_actions || !self->m_menus) return NULL;
    /* 对标 QMenuBar::addMenu(QMenu*)（qmenubar.cpp:768-775 /
     * qmenu.cpp:1866-1873）：直接加入菜单**自己的** menuAction，菜单栏
     * 不取得菜单/动作所有权。同一菜单重复加入是幂等的（QWidget::
     * insertAction 对已在表内的动作不再追加）。 */
    action = XMenu_menuAction(menu);
    if (!action) return NULL;
    /* SP-07④：登记菜单栏为动作快捷键的可达锚（等价 Qt 把 menuAction 加入
     * 菜单栏动作表后 correctActionContext 沿 associatedObjects 到 QMenuBar，
     * qshortcut_widgets.cpp:251-297）。重复加入同样刷新（幂等）。 */
    XMenu_setMenuBarWidget(menu, (XWidget*)self);
    if (xmb_actionIndex(self, action) >= 0) return action;
    bridge = xmb_bridgeCreate(self, menu, action);
    if (!bridge) return NULL;
    XObject_connect((XObject*)action, XSignal(XAction_triggered_signal),
                      (XObject*)bridge, xmb_bridgeTriggeredSlot,
                      XConnectionType_Direct);
    /* 悬停桥接（复扫 R-70）：桥槽此前已实现但从未连接，hovered 永不
     * 发射；动作被外部悬停驱动（XAction_hover）时经此转发菜单栏。 */
    XObject_connect((XObject*)action, XSignal(XAction_hovered_signal),
                      (XObject*)bridge, xmb_bridgeHoveredSlot,
                      XConnectionType_Direct);
    /* 弹层关闭回链（复扫 r2 #59）：菜单收起（Esc/点外/动作触发）时
     * 复位菜单栏按压高亮——对标 QMenu::hideEvent →
     * QMenuBarPrivate::setCurrentAction(nullptr)。 */
    XObject_connect((XObject*)menu, XSignal(XMenu_aboutToHide_signal),
                      (XObject*)bridge, xmb_bridgeMenuAboutToHideSlot,
                      XConnectionType_Direct);
    XVector_push_back_1_base(self->m_actions, &action);
    XAction_addAssociatedObject(action); /* 关联登记（qwidget.cpp:3182-3183） */
    XVector_push_back_1_base(self->m_menus, &menu);
    {
        void* bridgeSlot = (void*)bridge;
        XVector_push_back_1_base(self->m_bridges, &bridgeSlot);
    }
    /* menuAction 归子菜单所有：菜单栏仅借用登记（gaps 196）。 */
    xmb_pushOwnedFlag(self, false);
    xmb_trackAction(self, action);
    /* [Alt 助记键] 菜单标题里的 & 也参与助记键（Qt 对 menuAction 同样
     * grabShortcut）；triggered 转发由桥承担（见 addMenu 头注）。 */
    xmb_trackChanged(self, action);
    xmb_mnemonicRefresh(self);
    /* [P0-81 2026-11-11] 增删动作必须联动几何失效（addAction 触发
     * itemsChanged），否则增菜单后 sizeHint 已变却不通知父布局。 */
    XWidget_update((XWidget*)self);
    XWidget_updateGeometry((XWidget*)self);
    xmb_syncPlatformBackend(self); /* QPA 镜像：菜单新增 */
    return action;
}

XMenu* XMenuBar_addMenu_2(XMenuBar* self, const char* utf8Title)
{
    XMenu* menu;
    XAction* action;
    if (!self) return NULL;
    /* 对标 QMenuBar::addMenu(const QString&)（qmenubar.cpp:738-744）：
     * `QMenu *menu = new QMenu(title, this)` ——菜单以菜单栏为父，
     * 菜单栏持有并随析构级联释放（gaps 196）。 */
    menu = XMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (XWidget*)self,
                           utf8Title);
    if (!menu) return NULL;
    action = XMenuBar_addMenu(self, menu);
    if (!action) {
        XClassDelete(menu);
        return NULL;
    }
    return menu;
}

XAction* XMenuBar_addSeparator(XMenuBar* self)
{
    XAction* action;
    if (!self || !self->m_actions) return NULL;
    /* [P0-37 所有权 2026-11-11] 对标 Qt `QMenuBar::addSeparator()` 内部
     * 的 `new QAction(this)`：动作挂菜单栏为 QObject 父，随菜单栏析构
     * 级联回收——此前 parent=NULL 且靠析构/clear 显式 XClassDelete，
     * 与 Qt「clear()/removeAction() 只摘表不 delete」相悖。 */
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (XObject*)self,
                               NULL);
    if (!action) return NULL;
    XAction_setSeparator(action, true);
    XVector_push_back_1_base(self->m_actions, &action);
    XAction_addAssociatedObject(action); /* 关联登记（qwidget.cpp:3182-3183） */
    xmb_pushMenuSlot(self);
    xmb_pushBridgeSlot(self);
    xmb_pushOwnedFlag(self, true);
    xmb_trackAction(self, action);
    xmb_trackTriggered(self, action); /* 普通动作触发转发栏 triggered */
    xmb_trackChanged(self, action);
    xmb_mnemonicRefresh(self);
    XWidget_update((XWidget*)self);
    XWidget_updateGeometry((XWidget*)self); /* [P0-81 同类几何失效] */
    return action;
}

XAction* XMenuBar_addAction(XMenuBar* self, const XString* text)
{
    XAction* action;
    if (!self || !self->m_actions) return NULL;
    /* [P0-37] 同 addSeparator：动作挂菜单栏为 QObject 父（对标
     * QWidget::addAction 创建 QAction(this) 的父子所有权）。 */
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (XObject*)self,
                               NULL);
    if (!action) return NULL;
    if (text) XAction_setText(action, text);
    XVector_push_back_1_base(self->m_actions, &action);
    XAction_addAssociatedObject(action); /* 关联登记（qwidget.cpp:3182-3183） */
    xmb_pushMenuSlot(self);
    xmb_pushBridgeSlot(self);
    /* 对标 QMenuBar::addAction(text)：动作由菜单栏创建并持有。 */
    xmb_pushOwnedFlag(self, true);
    xmb_trackAction(self, action);
    xmb_trackTriggered(self, action); /* 普通动作触发转发栏 triggered */
    xmb_trackChanged(self, action);
    xmb_mnemonicRefresh(self);
    /* [P0-81 2026-11-11] addAction 触发 itemsChanged（更新几何）——原
     * XWidget_updateGeometry 写在 return 之后（不可达代码），移到
     * return 之前。 */
    XWidget_update((XWidget*)self);
    XWidget_updateGeometry((XWidget*)self);
    return action;
}

XAction* XMenuBar_addAction_2(XMenuBar* self, const char* utf8Text)
{
    XAction* action;
    if (!self || !self->m_actions) return NULL;
    /* [P0-37] 同 addAction：动作挂菜单栏为 QObject 父。 */
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (XObject*)self,
                               NULL);
    if (!action) return NULL;
    XAction_setText_2(action, utf8Text ? utf8Text : "");
    XVector_push_back_1_base(self->m_actions, &action);
    XAction_addAssociatedObject(action); /* 关联登记（qwidget.cpp:3182-3183） */
    xmb_pushMenuSlot(self);
    xmb_pushBridgeSlot(self);
    /* 对标 QMenuBar::addAction(text) 的字符串重载：动作由菜单栏持有。 */
    xmb_pushOwnedFlag(self, true);
    xmb_trackAction(self, action);
    xmb_trackTriggered(self, action); /* 普通动作触发转发栏 triggered */
    xmb_trackChanged(self, action);
    xmb_mnemonicRefresh(self);
    /* [P0-81 2026-11-11] 原 XWidget_updateGeometry 写在 return 之后
     * （不可达代码），移到 return 之前。 */
    XWidget_update((XWidget*)self);
    XWidget_updateGeometry((XWidget*)self);
    return action;
}

XAction* XMenuBar_insertMenu(XMenuBar* self, XAction* before, XMenu* menu)
{
    int index;
    XAction* action;
    XMBBridge* bridge;
    if (!self || !menu || !self->m_actions || !self->m_menus) return NULL;
    /* 对标 QMenuBar::insertMenu（qmenubar.cpp:780-786）：
     * `QAction *action = menu->menuAction(); insertAction(before, action);`
     * ——复用子菜单自己的 menuAction（gaps 194/196）。 */
    action = XMenu_menuAction(menu);
    if (!action) return NULL;
    /* SP-07④：与 addMenu 同款——菜单栏即动作快捷键可达锚。 */
    XMenu_setMenuBarWidget(menu, (XWidget*)self);
    if (xmb_actionIndex(self, action) >= 0) return action;
    index = xmb_actionIndex(self, before);
    if (index < 0) return XMenuBar_addMenu(self, menu);
    bridge = xmb_bridgeCreate(self, menu, action);
    if (!bridge) return NULL;
    XObject_connect((XObject*)action, XSignal(XAction_triggered_signal),
                      (XObject*)bridge, xmb_bridgeTriggeredSlot,
                      XConnectionType_Direct);
    /* 悬停桥接（复扫 R-70）：与 addMenu 同款连接。 */
    XObject_connect((XObject*)action, XSignal(XAction_hovered_signal),
                      (XObject*)bridge, xmb_bridgeHoveredSlot,
                      XConnectionType_Direct);
    /* 弹层关闭回链（复扫 r2 #59）：与 addMenu 同款连接。 */
    XObject_connect((XObject*)menu, XSignal(XMenu_aboutToHide_signal),
                      (XObject*)bridge, xmb_bridgeMenuAboutToHideSlot,
                      XConnectionType_Direct);
    XVector_insert_1_base(self->m_actions, index, &action, 1);
    XAction_addAssociatedObject(action); /* 关联登记（qwidget.cpp:3182-3183） */
    XVector_insert_1_base(self->m_menus, index, &menu, 1);
    {
        void* bridgeSlot = (void*)bridge;
        XVector_insert_1_base(self->m_bridges, index, &bridgeSlot, 1);
    }
    /* menuAction 归子菜单所有：菜单栏仅借用登记。 */
    xmb_insertOwnedFlag(self, index, false);
    xmb_trackAction(self, action);
    xmb_trackChanged(self, action);
    xmb_mnemonicRefresh(self);
    XWidget_update((XWidget*)self);
    XWidget_updateGeometry((XWidget*)self); /* [P0-81 同类几何失效] */
    xmb_syncPlatformBackend(self); /* QPA 镜像：菜单插入 */
    return action;
}

XAction* XMenuBar_insertSeparator(XMenuBar* self, XAction* before)
{
    int index;
    XAction* action;
    if (!self || !self->m_actions) return NULL;
    index = xmb_actionIndex(self, before);
    if (index < 0) return XMenuBar_addSeparator(self);
    /* [P0-37] 同 addSeparator：动作挂菜单栏为 QObject 父。 */
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (XObject*)self,
                               NULL);
    if (!action) return NULL;
    XAction_setSeparator(action, true);
    XVector_insert_1_base(self->m_actions, index, &action, 1);
    XAction_addAssociatedObject(action); /* 关联登记（qwidget.cpp:3182-3183） */
    xmb_insertMenuSlot(self, index);
    xmb_insertBridgeSlot(self, index);
    xmb_insertOwnedFlag(self, index, true);
    xmb_trackAction(self, action);
    xmb_trackTriggered(self, action); /* 普通动作触发转发栏 triggered */
    xmb_trackChanged(self, action);
    xmb_mnemonicRefresh(self);
    XWidget_update((XWidget*)self);
    XWidget_updateGeometry((XWidget*)self); /* [P0-81 同类几何失效] */
    return action;
}

XAction* XMenuBar_insertAction(XMenuBar* self, XAction* before,
                               XAction* action)
{
    int index;
    if (!self || !action || !self->m_actions || !self->m_menus ||
        !self->m_actionOwned)
        return NULL;
    /* [L5909-B3-CLOSE ③] 无父菜单动作挂栏 fail-closed：**安全跳过 + 记
     * 日志**，不静默 UB。SP-07④ 的快捷键激活只经「动作 → 菜单 → 菜单栏
     * 锚」链登记（XMenu.c xmenu_actionShortcutSync；对标 Qt
     * qshortcut_widgets.cpp:251-297 的 associatedObjects 沿 menuAction→
     * QMenuBar 分支）。无关联菜单的动作没有这条链 ⇒ 其快捷键在本实现
     * **不可激活**（shortcutText 仅作显示列）。Qt 的 QMenuBar 允许纯动作
     * 挂栏且快捷键经 associatedObjects→QMenuBar 自身可达——该形状本库未
     * 支持，挂栏显示照常（不拒绝、不注册、不改动作），显式记日志提示
     * （对标 qWarning；同 setCornerWidget 的告警风格）。 */
    if (!XAction_menu(action) && XAction_shortcutText_const(action)) {
        XPrintf("[XMenuBar] insertAction: action has shortcut text but "
                "no menu attached; shortcut activation unavailable "
                "(display only)\n");
    }
    /* 对标 Qt：动作已在栏内时先摘除再插入（移动语义）。 */
    if (xmb_actionIndex(self, action) >= 0)
        XMenuBar_removeAction(self, action);
    index = xmb_actionIndex(self, before);
    if (index < 0) {
        /* before 为 NULL 或不在栏内：等价追加到末尾（对标 Qt pos<0 分支）。 */
        XVector_push_back_1_base(self->m_actions, &action);
        XAction_addAssociatedObject(action); /* 关联登记（qwidget.cpp:3182-3183） */
        xmb_pushMenuSlot(self);
        xmb_pushBridgeSlot(self);
        /* 借用语义：外部动作仅挂接，菜单栏不取得所有权。 */
        xmb_pushOwnedFlag(self, false);
    } else {
        XMenu* menuSlot = NULL;
        void* bridgeSlot = NULL;
        XVector_insert_1_base(self->m_actions, index, &action, 1);
        XAction_addAssociatedObject(action); /* 关联登记（qwidget.cpp:3182-3183） */
        XVector_insert_1_base(self->m_menus, index, &menuSlot, 1);
        XVector_insert_1_base(self->m_bridges, index, &bridgeSlot, 1);
        xmb_insertOwnedFlag(self, index, false);
    }
    xmb_trackAction(self, action);
    xmb_trackTriggered(self, action); /* 借用动作同样转发栏 triggered */
    xmb_trackChanged(self, action);
    xmb_mnemonicRefresh(self);
    XWidget_update((XWidget*)self);
    XWidget_updateGeometry((XWidget*)self); /* [P0-81 同类几何失效] */
    return action;
}

void XMenuBar_removeAction(XMenuBar* self, XAction* action)
{
    int index;
    int64_t nAct;
    if (!self || !action || !self->m_actions) return;
    index = xmb_actionIndex(self, action);
    if (index < 0) return;
    nAct = XVector_size_base((const XContainer*)self->m_actions);
    /* 平行容器按「移除前长度一致」守卫同步收缩，保持索引对齐。 */
    if (self->m_actionOwned &&
        XVector_size_base((const XContainer*)self->m_actionOwned) == nAct)
        XVector_remove_base(self->m_actionOwned, index, 1);
    if (self->m_menus &&
        XVector_size_base((const XContainer*)self->m_menus) == nAct) {
        /* SP-07④：菜单摘出菜单栏 ⇒ 其动作快捷键可达锚失效，先清锚让
         * 登记件回收（xmenu_shortcutRegRelease 销毁共享登记件）。 */
        XMenu** mp = (XMenu**)XVector_at_base(self->m_menus, index);
        if (mp && *mp)
            XMenu_setMenuBarWidget(*mp, NULL);
        XVector_remove_base(self->m_menus, index, 1);
    }
    if (self->m_bridges &&
        XVector_size_base((const XContainer*)self->m_bridges) == nAct) {
        void** bp = (void**)XVector_at_base(self->m_bridges, index);
        void* bridge = bp ? *bp : NULL;
        XVector_remove_base(self->m_bridges, index, 1);
        /* 桥归菜单栏所有，摘除动作即回收（Qt 的 removeAction 同步删除
         * 该动作对应的工具按钮/内部承载）。 */
        if (bridge) XObject_deleteLater((XObject*)bridge);
    }
    /* 关联归还（qwidget.cpp:3215-3216），与 add/insert 登记成对。 */
    XAction_removeAssociatedObject(action);
    XVector_remove_base(self->m_actions, index, 1);
    /* 摘除的是当前激活动作时清空引用，避免悬挂（对标 Qt 的
     * ActionRemoved 处理）。 */
    if (self->m_activeAction == action)
        self->m_activeAction = NULL;
    /* 对标 ActionRemoved 的 `action->disconnect(this)`（qmenubar.cpp:1241-1242）
     * 与 shortcutIndexMap 重建（同文件 :167-179）：断开普通动作转发/属性
     * 监听并重算助记键，否则同一动作再插入会双连接、旧助记键仍可达。 */
    xmb_untrackTriggered(self, action);
    xmb_untrackChanged(self, action);
    xmb_mnemonicRefresh(self);
    XWidget_update((XWidget*)self);
    XWidget_updateGeometry((XWidget*)self); /* [P0-81 同类几何失效] */
    xmb_syncPlatformBackend(self); /* QPA 镜像：动作摘除 */
}

void XMenuBar_clear(XMenuBar* self)
{
    if (!self) return;
    if (self->m_actions) {
        /* [P0-37 所有权 2026-11-11 对标 QWidget::clear()] Qt 的 clear()
         * 只逐条 removeAction、**不 delete** 任何动作——此前对自建动作
         * 直接 XClassDelete，调用方先前从 addAction 拿到的指针被悄悄
         * 悬垂（悬垂后再触发即 UAF）。改「只摘表」必须配套：自建动作
         * 创建时已挂菜单栏为 QObject 父（见各创建点），清空后留待菜单
         * 析构随父子链回收；借用动作（含 addMenu 复用的 menuAction）
         * 归还其所有者。本循环不删除任何动作 ⇒ 无 destroyed 槽重入，
         * 四张平行表逐头同步收缩即可。 */
        while (XVector_size_base((const XContainer*)self->m_actions) > 0) {
            int64_t sizeBefore =
                XVector_size_base((const XContainer*)self->m_actions);
            /* 桥归菜单栏所有：摘除动作即回收（与 removeAction 同款
             * 延迟删除；事件循环未及处理时仍为菜单栏子对象，析构子级联
             * 兜底回收）。 */
            if (self->m_bridges &&
                XVector_size_base((const XContainer*)self->m_bridges) ==
                    sizeBefore) {
                void** bp =
                    (void**)XVector_at_base(self->m_bridges, 0);
                void* bridge = bp ? *bp : NULL;
                XVector_remove_base(self->m_bridges, 0, 1);
                if (bridge) XObject_deleteLater((XObject*)bridge);
            }
            if (self->m_actionOwned &&
                XVector_size_base(
                    (const XContainer*)self->m_actionOwned) == sizeBefore)
                XVector_remove_base(self->m_actionOwned, 0, 1);
            if (self->m_menus &&
                XVector_size_base((const XContainer*)self->m_menus) ==
                    sizeBefore) {
                /* SP-07④：菜单离开菜单栏（clear/析构）⇒ 清锚回收快捷键
                 * 登记（须在菜单控件仍存活时调用）。 */
                XMenu** mp = (XMenu**)XVector_at_base(self->m_menus, 0);
                if (mp && *mp)
                    XMenu_setMenuBarWidget(*mp, NULL);
                XVector_remove_base(self->m_menus, 0, 1);
            }
            /* 对标 clear→逐条 removeAction 的 disconnect（qmenubar.cpp:
             * 1241-1242）：断开普通动作转发/属性监听，动作对象存活、
             * 可被再次 insertAction。 */
            {
                XAction** ap = (XAction**)XVector_at_base(self->m_actions, 0);
                XAction* dropped = ap ? *ap : NULL;

                if (dropped) {
                    xmb_untrackTriggered(self, dropped);
                    xmb_untrackChanged(self, dropped);
                    /* 关联归还（qwidget.cpp:3215-3216）。 */
                    XAction_removeAssociatedObject(dropped);
                }
            }
            XVector_remove_base(self->m_actions, 0, 1);
        }
    }
    if (self->m_menus)
        XVector_clear_base((XContainer*)self->m_menus);
    if (self->m_actionOwned)
        XVector_clear_base((XContainer*)self->m_actionOwned);
    if (self->m_bridges)
        XVector_clear_base((XContainer*)self->m_bridges);
    xmb_mnemonicRefresh(self); /* 清空助记键登记（对标 :167-179 重建） */
    self->m_activeAction = NULL;
    XWidget_update((XWidget*)self);
    XWidget_updateGeometry((XWidget*)self); /* [P0-81 同类几何失效] */
    xmb_syncPlatformBackend(self); /* QPA 镜像：清空平台后端子菜单 */
}

XAction* XMenuBar_activeAction(const XMenuBar* self)
{
    return self ? self->m_activeAction : NULL;
}

void XMenuBar_setActiveAction(XMenuBar* self, XAction* action)
{
    XAction* previous;
    if (!self || self->m_activeAction == action) return;
    previous = self->m_activeAction;
    self->m_activeAction = action;
    /* [局部刷新 2026-11-22] 高亮变化只重绘旧/新条目（对标
     * QMenuBarPrivate::setCurrentAction 的旧 :367-368 / 新 :376 update，
     * qmenubar.cpp:360-372），不整条重绘；结构面变化仍走各增删 setter
     * 的整块 update。此前本 setter 只赋值不标脏（视觉不刷新）。 */
    xmb_updateActionRect(self, previous);
    xmb_updateActionRect(self, action);
}

bool XMenuBar_isDefaultUp(const XMenuBar* self)
{
    return self ? self->m_defaultUp : false;
}

void XMenuBar_setDefaultUp(XMenuBar* self, bool up)
{
    if (!self) return;
    self->m_defaultUp = up;
}

int XMenuBar_actionCount(const XMenuBar* self)
{
    return (self && self->m_actions)
               ? (int)XVector_size_base(
                     (const XContainer*)self->m_actions)
               : 0;
}

/* ==================== 信号 ==================== */

void* XMenuBar_triggered_signal(XMenuBar* self, XAction* action)
{
    (void)self;
    (void)action;
    return (void*)(size_t)XMenuBar_triggered_signal;
}

void* XMenuBar_hovered_signal(XMenuBar* self, XAction* action)
{
    (void)self;
    (void)action;
    return (void*)(size_t)XMenuBar_hovered_signal;
}

/* ==================== Task 2.10：几何/角落/尺寸 API ================== */

/** @brief 是否处于样式接管模式（决定条目宽度公式）。 */
static bool xmenubar_styleMode(const XMenuBar* bar)
{
#if XSTYLE_ON
    (void)bar;
    return XWidget_style((const XWidget*)bar) != NULL;
#else
    (void)bar;
    return false;
#endif
}

/** @brief 条目逻辑宽度：样式模式=文本宽+16（空 24），否则固定 60（空 12）。 */
static int xmenubar_itemWidth(const XMenuBar* bar, const XAction* action)
{
    const XString* text;
    XFont font;
    if (!action) return xmenubar_styleMode(bar) ? 24 : 12;
    text = XAction_text_const(action);
    if (!text || XString_length_base(text) <= 0)
        return xmenubar_styleMode(bar) ? 24 : 12;
    if (xmenubar_styleMode(bar)) {
        int w;
        font = XWidget_font((XWidget*)bar);
        w = XPainter_textWidth(&font, XString_toUtf8(text)) + 16;
        XClassDeinit(&font);
        return w;
    }
    return 60;
}

/** @brief 角件宽（P3-25）：未设置或无量测回 0。
 * @note  本函数是 **sizeHint 口径**：对标 QMenuBar::sizeHint 对
 *        leftWidget/rightWidget **无条件**取 sizeHint 计入首选宽
 *        （qmenubar.cpp:1605-1614），隐藏角件仍计入首选尺寸。
 *        条目区让位另有显隐闸，见 xmb_cornerWidgetLayoutWidth。 */
static int xmb_cornerWidgetWidth(XWidget* widget)
{
    XSize s;
    if (!widget) return 0;
    s = XWidget_sizeHint_base(widget);
    return s.width > 0 ? (int)s.width : 0;
}

/** @brief 条目区让位宽：角件**可见**才占位（对标 QMenuBarPrivate::
 *         menuRect/updateGeometries 的 `leftWidget()->isVisible()` /
 *         `rightWidget()->isVisible()` 闸，qmenubar.cpp:105-119、141-158）。
 * @details X 以显式隐藏位（XWidget_isHidden，等价 Qt WA_WState_Hidden）
 *          判定；显式隐藏的角件既不占条目区、也不由菜单栏强制 show。 */
static int xmb_cornerWidgetLayoutWidth(XWidget* widget)
{
    if (!widget || XWidget_isHidden(widget)) return 0;
    return xmb_cornerWidgetWidth(widget);
}

/** @brief 条目区起点：左基线 4px + 左角件让位（与 paint/actionAt/
 *         actionRectAt 同一累加模型）。 */
static int xmenubar_itemsStartX(const XMenuBar* bar)
{
    if (!bar) return 4;
    return 4 + xmb_cornerWidgetLayoutWidth(bar->m_cornerWidgetL);
}

/** @brief 菜单栏样式度量（对标 qmenubar.cpp:137-140 的
 *         `q->style()->pixelMetric(PM_MenuBarVMargin/HMargin, nullptr, q)`）。
 * @details Qt 这两处 option 传 nullptr；X 侧同样传 NULL。控件级样式为空
 *          时 XWidget_style 回落默认样式（等价 QWidget::style() 恒有样式），
 *          与 QMenuBar 取度量同口径。 */
#if XSTYLE_ON
static int xmb_pixelMetric(const XMenuBar* bar, int pm)
{
    XStyle* style = XWidget_style((const XWidget*)bar);
    return style ? XStyle_pixelMetric_base(style, pm, NULL) : 0;
}
#endif /* XSTYLE_ON */

/** @brief 按 Qt `QStyle::visualRect` 落角件几何（qmenubar.cpp:145-146/
 *         152-153）。
 * @details 入参为 **LTR 逻辑矩形**（x/y/宽/高）；RTL 时经
 *          XStyle_visualRect 以菜单栏矩形为包围盒镜像成视觉矩形后落几何
 *          （对标 `QRect vRect = QStyle::visualRect(q->layoutDirection(),
 *          q->rect(), QRect(pos, sz))`）。**尺寸取 sizeHint（调用方已把负值
 *          归零），不裁到栏高**——Qt 的 sz 直接作 size，角件高于菜单栏时
 *          几何照旧，菜单栏不做子件裁剪。幂等：几何没变不重设（paint 每
 *          帧都会进来，XWidget_setGeometryRect 无同值早退）。 */
static void xmb_setCornerGeometry(XMenuBar* bar, XWidget* widget,
                                  const XRect* logical)
{
    XRect visual = *logical;
#if XSTYLE_ON
    XRect barRect;
    XRect_init(&barRect, 0, 0, XWidget_width((XWidget*)bar),
               XWidget_height((XWidget*)bar));
    visual = XStyle_visualRect((int)XWidget_layoutDirection((XWidget*)bar),
                               &barRect, logical);
#endif
    if (visual.x == XWidget_x(widget) && visual.y == XWidget_y(widget) &&
        visual.width == XWidget_width(widget) &&
        visual.height == XWidget_height(widget))
        return;
    XWidget_setGeometryRect(widget, &visual);
}

/** @brief 角件接管排版（P3-25）：逐字对齐 Qt 6.8.3
 *         QMenuBarPrivate::updateGeometries（qmenubar.cpp:130-158）：
 *         - hmargin = PM_MenuBarHMargin + PM_MenuBarPanelWidth；
 *         - vmargin = PM_MenuBarVMargin + PM_MenuBarPanelWidth；
 *         - 左：`QPoint pos(hmargin, (q->height() - leftWidget->height())/2)`，
 *           size = sizeHint；
 *         - 右：`QPoint pos(q->width() - sz.width() - hmargin, vmargin)`，
 *           size = sizeHint；
 *         - 两者经 QStyle::visualRect(layoutDirection, rect, QRect(pos, sz))
 *           镜像（RTL 视觉在位）；
 *         - 高度取 sizeHint 原高，**不裁到栏高**（旧实现 `ch > h ? h : ch`
 *           与 Qt 的 `setGeometry(vRect)` 不符）。
 *         左角件 y 用 sizeHint 高（Qt 用 leftWidget->height()，首拍随时
 *         收敛到 sz 高，稳态同式；此处直接取 sz 免一次回读）。
 * @note  **显式隐藏的角件跳过且不强制 show**：对标 QMenuBarPrivate::
 *        updateGeometries 的 isVisible 闸（qmenubar.cpp:141-158，隐藏角件
 *        既不定位也不占位）；setCornerWidget 也不再代调用方 show（
 *        qmenubar.cpp:1735-1738 只有 setParent + installEventFilter）。显隐
 *        切换由 VX_menuBar_eventFilter 监听 Show/Hide 后回来重排。 */
static void xmb_layoutCornerWidgets(XMenuBar* bar)
{
    int hmargin = 0;
    int vmargin = 0;
    if (!bar) return;
#if XSTYLE_ON
    hmargin = xmb_pixelMetric(bar, XStylePM_MenuBarHMargin) +
              xmb_pixelMetric(bar, XStylePM_MenuBarPanelWidth);
    vmargin = xmb_pixelMetric(bar, XStylePM_MenuBarVMargin) +
              xmb_pixelMetric(bar, XStylePM_MenuBarPanelWidth);
#endif /* XSTYLE_ON（硬裁剪构建无样式度量，条距按 0 回落） */
    if (bar->m_cornerWidgetL && !XWidget_isHidden(bar->m_cornerWidgetL)) {
        XSize s = XWidget_sizeHint_base(bar->m_cornerWidgetL);
        /* 负 sizeHint（未设提示的控件 m_sizeHint=(-1,-1)）按 0 作尺寸
         * （Qt setGeometry 同样把负尺寸钳到最小尺寸 0）；位置仍按原式。 */
        int cw = s.width > 0 ? (int)s.width : 0;
        int ch = s.height > 0 ? (int)s.height : 0;
        XRect r;
        /* qmenubar.cpp:144: pos(hmargin, (height() - leftWidget->height())/2) */
        XRect_init(&r, hmargin,
                   (XWidget_height((XWidget*)bar) - s.height) / 2,
                   cw, ch);
        xmb_setCornerGeometry(bar, bar->m_cornerWidgetL, &r);
    }
    if (bar->m_cornerWidgetR && !XWidget_isHidden(bar->m_cornerWidgetR)) {
        XSize s = XWidget_sizeHint_base(bar->m_cornerWidgetR);
        int cw = s.width > 0 ? (int)s.width : 0;
        int ch = s.height > 0 ? (int)s.height : 0;
        XRect r;
        /* qmenubar.cpp:151: pos(width() - sz.width() - hmargin, vmargin) */
        XRect_init(&r, XWidget_width((XWidget*)bar) - s.width - hmargin,
                   vmargin, cw, ch);
        xmb_setCornerGeometry(bar, bar->m_cornerWidgetR, &r);
    }
}

/** @brief 角件显隐事件过滤器（对标 QMenuBar::eventFilter 的
 *         `object == d->leftWidget || object == d->rightWidget` 分支，
 *         qmenubar.cpp:1441-1449：ShowToParent/HideToParent → _q_updateLayout）。
 * @details X 框架把显隐事件发到控件**自身**：XWidget_setVisible 经
 *          XWidget_sendShowHide 派发 XEVENT_TYPE_SHOW / XEVENT_TYPE_HIDE，
 *          并走控件的事件过滤器链（见 XWidget_sendShowHide 头注）。故本
 *          过滤器监听 SHOW/HIDE；SHOW_TO_PARENT/HIDE_TO_PARENT 枚举一并
 *          接受（与 Qt 事件名对齐，当前框架未派发）。
 *          重排 = 失效尺寸提示（让位宽随显隐变化）+ 重贴角件 + 重绘整条
 *          （角件占位变化会平移全部条目文本）。
 * @return 恒 false：不吞事件，控件自身仍照常处理显隐。 */
static bool VX_menuBar_eventFilter(XObject* object, XObject* watched,
                                   XEvent* event)
{
    XMenuBar* bar = (XMenuBar*)object;
    XEventType type;

    if (!bar || !watched || !event)
        return false;
    if ((const XWidget*)watched != bar->m_cornerWidgetL &&
        (const XWidget*)watched != bar->m_cornerWidgetR)
        return false;
    type = XEvent_type(event);
    if (type != XEVENT_TYPE_SHOW && type != XEVENT_TYPE_HIDE &&
        type != XEVENT_TYPE_SHOW_TO_PARENT &&
        type != XEVENT_TYPE_HIDE_TO_PARENT)
        return false;
    XWidget_updateGeometry((XWidget*)bar);
    xmb_layoutCornerWidgets(bar);
    XWidget_update((XWidget*)bar);
    return false;
}

/** @brief 计算第 index 个动作的逻辑矩形（与绘制同一累加模型）。 */
static XRect xmenubar_actionRectAt(const XMenuBar* bar, int64_t index)
{
    XRect out;
    int64_t i;
    int64_t n;
    int x;
    int h;
    XRect_init(&out, 0, 0, 0, 0);
    if (!bar || !bar->m_actions) return out;
    n = XVector_size_base((const XContainer*)bar->m_actions);
    if (index < 0 || index >= n) return out;
    h = XWidget_height((XWidget*)bar);
    x = xmenubar_itemsStartX(bar); /* [P3-25] 左角件让位 */
    for (i = 0; i <= index; ++i) {
        XAction** item =
            (XAction**)XVector_at_base((const XContainer*)bar->m_actions,
                                       i);
        int w = xmenubar_itemWidth(bar, item ? *item : NULL);
        if (i == index) {
            XRect_init(&out, x, 0, w, h);
            return out;
        }
        x += w;
    }
    return out;
}

XAction* XMenuBar_actionAt(const XMenuBar* self, const XPoint* pos)
{
    int64_t i;
    int64_t n;
    int x;
    if (!self || !pos || !self->m_actions) return NULL;
    if (pos->y < 0 || pos->y >= XWidget_height((XWidget*)self))
        return NULL;
    x = xmenubar_itemsStartX(self); /* [P3-25] 左角件让位 */
    n = XVector_size_base((const XContainer*)self->m_actions);
    for (i = 0; i < n; ++i) {
        XAction** item =
            (XAction**)XVector_at_base((const XContainer*)self->m_actions,
                                       i);
        int w = xmenubar_itemWidth(self, item ? *item : NULL);
        if (pos->x >= x && pos->x < x + w)
            return item ? *item : NULL;
        x += w;
    }
    return NULL;
}

XRect XMenuBar_actionGeometry(const XMenuBar* self, XAction* action)
{
    int64_t i;
    int64_t n;
    if (!self || !action || !self->m_actions) {
        XRect out;
        XRect_init(&out, 0, 0, 0, 0);
        return out;
    }
    n = XVector_size_base((const XContainer*)self->m_actions);
    for (i = 0; i < n; ++i) {
        XAction** item =
            (XAction**)XVector_at_base((const XContainer*)self->m_actions,
                                       i);
        if (item && *item == action)
            return xmenubar_actionRectAt(self, i);
    }
    {
        XRect out;
        XRect_init(&out, 0, 0, 0, 0);
        return out;
    }
}

/** @brief 只标脏一个条目的绘制矩形（局部刷新）。
 *  @details 对标 QMenuBarPrivate::setCurrentAction 对旧/新 action 的
 *           `q->update(actionRect(...))`（qmenubar.cpp:360-372）。动作不
 *           在栏内时 actionGeometry 返回空矩形，按空跳过（Qt 对空 QRect
 *           的 update 同样是 no-op）。
 *           样式接管路径的条目**绘制**矩形 = `(actionRect.x - 8, 0, w, h)`
 *           ——paint 的 CE_MenuBarItem 选项矩形按 `x - 8` 起（见
 *           VX_menuBar_paintEvent 的 mr 初始化），比 actionRect/hit 模型
 *           左移 8px；标脏按绘制矩形扩出左缘 8px，否则悬停高亮左缘一条
 *           漏刷（整条重绘时不存在该差异）。非样式回退路径的高亮条与
 *           actionRect 同源（x 起、itemWidth 宽），不扩。
 *  @param bar 目标菜单栏；NULL/动作 NULL 无操作。
 *  @param action 待标脏的动作借用指针；可为 NULL。 */
static void xmb_updateActionRect(XMenuBar* bar, XAction* action)
{
    XRect rect;

    if (!bar || !action)
        return;
    rect = XMenuBar_actionGeometry(bar, action);
    if (XRect_isEmpty(&rect))
        return;
    if (xmenubar_styleMode(bar))
        rect.x -= 8;
    XWidget_updateRect((XWidget*)bar, &rect);
}

XWidget* XMenuBar_cornerWidget(const XMenuBar* self, int corner)
{
    /* [P3-26] getter 回读槽位；角件已随 P3-25 真实接管（参与排版/让位），
     * 不再是「只存不排」的占位指针。
     * [corner 校验 2026-11-22] 对标 QMenuBar::cornerWidget
     * （qmenubar.cpp:1750-1767）：仅 TopLeft/TopRight 有槽位，其余角值
     * 告警并返回 nullptr——旧实现对任意非 TopLeft 值都返回右槽。 */
    if (!self) return NULL;
    switch (corner) {
    case (int)XMenuBarCorner_TopLeft:
        return self->m_cornerWidgetL;
    case (int)XMenuBarCorner_TopRight:
        return self->m_cornerWidgetR;
    default:
        XPrintf("[XMenuBar] cornerWidget: Only TopLeftCorner and "
                "TopRightCorner are supported\n");
        return NULL;
    }
}

void XMenuBar_setCornerWidget(XMenuBar* self, XWidget* widget, int corner)
{
    XWidget* previous;
    if (!self) return;
    /* 对标 QMenuBar::setCornerWidget（qmenubar.cpp:1716-1741）：仅
       TopLeft/TopRight 有槽位，其余角值告警并返回、不改动任何槽
       （此前 BottomLeft/BottomRight/非法值一律静默写到右上角槽）。 */
    previous = NULL;
    switch (corner) {
    case (int)XMenuBarCorner_TopLeft:
        previous = self->m_cornerWidgetL;
        self->m_cornerWidgetL = widget;
        break;
    case (int)XMenuBarCorner_TopRight:
        previous = self->m_cornerWidgetR;
        self->m_cornerWidgetR = widget;
        break;
    default:
        XPrintf("[XMenuBar] setCornerWidget: Only TopLeftCorner and "
                "TopRightCorner are supported\n");
        return;
    }
    /* [角件显隐监视 2026-11-22] 对标 qmenubar.cpp:1724-1727 的
     * `if (d->leftWidget) d->leftWidget->removeEventFilter(this)`：
     * 被替换/清除的旧角件解除显隐监视（仍留在菜单栏成为普通可见子件，
     * 不再参与贴角排版）。 */
    if (previous && previous != widget)
        XObject_removeEventFilter((XObject*)previous, (XObject*)self);
    /* [P3-25 角件接管 2026-11-11] 对标 qmenubar.cpp:1736
     * `w->setParent(this)`——菜单栏接管角件并参与排版：换父（两参重载
     * 保留非窗口类型位）后控件处于隐藏态（XWidget_setParent 头注口径）。
     * **[角件不代 show 2026-11-26] 与 Qt 6.8 逐行对齐：setCornerWidget
     * 只做 `w->setParent(this)` + `w->installEventFilter(this)`**
     * （qmenubar.cpp:1735-1738），**不 show、不 raise**——Qt 的 setParent
     * 令控件重新隐藏，是否显示由调用方 `show()` 决定；旧实现在此代
     * show + raise 是反 Qt 行为（角件无法保持"随调用方显隐"）。显式 show
     * 后由 Show 事件过滤器重排落位（xmb_layoutCornerWidgets，Qt 公式）。
     * 被替换/清除的旧角件与 Qt 同：不再管理、仍为菜单栏可见子件（文档
     * 「will still be a visible child of the menu bar」）。
     * [角件显隐监视] 安装 Show/Hide 事件过滤器（对标同段
     * `w->installEventFilter(this)`，qmenubar.cpp:1737）：角件被显式
     * 隐藏/重新显示时重排让位（xmb_layoutCornerWidgets 不再强制 show）。 */
    if (widget) {
        XWidget_setParent_2(widget, (XWidget*)self);
        XObject_installEventFilter((XObject*)widget, (XObject*)self);
    }
    XWidget_updateGeometry((XWidget*)self); /* 让位宽可能变化 */
    xmb_layoutCornerWidgets(self);
    XWidget_update((XWidget*)self);
}

int XMenuBar_heightForWidth(const XMenuBar* self, int width)
{
    XSize hint;
    (void)width;
    if (!self) return 0;
    hint = VXMenuBar_sizeHint((const XWidget*)self);
    return hint.height;
}

/* SizeHint 虚槽体（对标 QMenuBar::sizeHint；《api命名风格》`*_base`
 * 契约：业务实现只放 VX* 槽，经 XMenuBar_class_init 注册虚表，对外
 * 唯一入口是 XWidget_sizeHint_base 虚分派）。 */
static XSize VXMenuBar_sizeHint(const XWidget* self)
{
    XSize out;
    const XMenuBar* bar = (const XMenuBar*)self;
    int64_t i;
    int64_t n;
    int w = 8;
    if (!bar) {
        XSize_init(&out, 0, 0);
        return out;
    }
    /* [P3-25] 角件让位计入提示宽度：条目区已从左角件右侧起算
     * （xmenubar_itemsStartX），提示必须同时覆盖左右角件，否则角件
     * 会被布局压缩出栏外。 */
    w += xmb_cornerWidgetWidth(bar->m_cornerWidgetL);
    w += xmb_cornerWidgetWidth(bar->m_cornerWidgetR);
    if (bar->m_actions) {
        n = XVector_size_base((const XContainer*)bar->m_actions);
        for (i = 0; i < n; ++i) {
            XAction** item =
                (XAction**)XVector_at_base((const XContainer*)bar->m_actions,
                                           i);
            w += xmenubar_itemWidth(bar, item ? *item : NULL);
        }
    }
    XSize_init(&out, w > 8 ? w : 8, 30);
    return out;
}

/* MinimumSizeHint 虚槽体（对标 QMenuBar::minimumSizeHint；Qt 的
 * QMenuBar 未另算最小提示，取 sizeHint 同值——同文件业务直调
 * VXMenuBar_sizeHint，不经虚表）。 */
static XSize VXMenuBar_minimumSizeHint(const XWidget* self)
{
    return VXMenuBar_sizeHint(self);
}

/* ==================== 平台菜单栏后端（对标 QPA QPlatformMenuBar） ==================== */

/** @brief 动作/菜单表变化后的平台后端同步收敛助手。 */
static void xmb_syncPlatformBackend(XMenuBar* self)
{
    XMenuBar_syncPlatformMenuBar(self);
}

XPlatformMenuBar* XMenuBar_platformMenuBar_typed(const XMenuBar* self)
{
    XPlatformMenuBar* p;
    if (!self)
        return NULL;
    p = self->m_platformMenuBar;
    return XPlatformMenuBar_isLive(p) ? p : NULL;
}

void* XMenuBar_platformMenuBar(const XMenuBar* self)
{
    return (void*)XMenuBar_platformMenuBar_typed(self);
}

bool XMenuBar_isNativeMenuBar(const XMenuBar* self)
{
    /* 对标 qmenubar.cpp:1808-1809：`return bool(d->platformMenuBar);`
     * ——后端存在即「原生」，与 Qt 逐字一致（X 缺省未创建 ⇒ false）。 */
    return XMenuBar_platformMenuBar_typed(self) != NULL;
}

void XMenuBar_setNativeMenuBar(XMenuBar* self, bool nativeMenuBar)
{
    /* 对标 Qt 文档口径（qmenubar.cpp:1781-1783，本平台为非原生菜单栏）：
     * 「On other platforms, setting this attribute has no effect」⇒
     * setter 空操作。真实平台后端经 XMenuBar_ensurePlatformMenuBar 显式
     * 创建（对应 Qt 的 createPlatformMenuBar，由平台主题在构造期调用，
     * 而非由本属性设置器驱动）——这样既保留既有「set 无效果」对外契约，
     * 又提供真对象/真同步/真释放的完整 QPA 语义。 */
    (void)self;
    (void)nativeMenuBar;
}

XPlatformMenuBar* XMenuBar_ensurePlatformMenuBar(XMenuBar* self)
{
    XPlatformMenuBar* backend;

    if (!self)
        return NULL;
    backend = XMenuBar_platformMenuBar_typed(self);
    if (backend)
        return backend;
    backend = XPlatformMenuBar_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL);
    if (!backend)
        return NULL;
    self->m_platformMenuBar = backend;
    XMenuBar_syncPlatformMenuBar(self);
    return backend;
}

void XMenuBar_syncPlatformMenuBar(XMenuBar* self)
{
    XPlatformMenuBar* backend;
    int64_t i;
    int64_t n;

    if (!self)
        return;
    backend = XMenuBar_platformMenuBar_typed(self);
    if (!backend)
        return; /* 未创建后端：不 lazy 创建，保持 isNativeMenuBar 缺省 false */
    /* 逐条重建平台子菜单镜像（数量与 m_menus 对齐；XMenuBar 的
     * m_menus 与 m_actions 平行，NULL 槽表示普通动作/分隔条）。
     * 对标 qmenubar.cpp:1198-1233 的 insertMenu/removeMenu/syncMenu。 */
    XPlatformMenuBar_clearMenus(backend);
    if (!self->m_menus)
        return;
    n = XVector_size_base((const XContainer*)self->m_menus);
    for (i = 0; i < n; ++i) {
        XMenu** slot = (XMenu**)XVector_at_base(self->m_menus, i);
        XMenu* menu = slot ? *slot : NULL;
        XPlatformMenu* pm;

        if (!menu)
            continue;
        /* 单一所有权：平台子菜单由 XPlatformMenuBar 创建并拥有；
         * 不写进 XMenu::m_platformMenu（那是 XMenu 自有的后端槽，
         * 两边都写会双释放）。对齐 Qt：QPlatformMenuBar 拥有其
         * createMenu 产物，QMenu::platformMenu 另由 menu 自己持有。 */
        pm = XPlatformMenuBar_createMenu(backend);
        if (!pm)
            continue;
        /* 真同步：把该菜单的动作表镜像进平台子菜单（文本/可见性/
         * 分隔条/启用/来源 tag），并记来源菜单为 tag。 */
        XPlatformMenu_syncFromMenu(pm, XMenu_actions(menu));
    }
}

#endif /* XWIDGET_ON && XMENU_ON && XMENUBAR_ON */

#endif /* XGUI_ON */
