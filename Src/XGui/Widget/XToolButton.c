/**
 * @file       XToolButton.c
 * @brief      XToolButton 工具按钮实现（对标 Qt 6.8 QToolButton）。
 * @details    对齐 QToolButton 的核心语义：
 *             - 默认动作：setDefaultAction 把动作的文本/可选中/选中/启用/
 *               字体（动作显式 setFont 时，qtoolbutton.cpp:952-953）
 *               镜像到按钮，按钮点击触发动作；按钮动作列表中的任意动作
 *               触发（triggered）都转发为按钮 triggered(XAction*) 信号
 *               （qtoolbutton.cpp:430-445 / 486-491）；
 *             - 外观：toolButtonStyle（四种排布 + FollowStyle）、
 *               autoRaise、arrowType；
 *             - 菜单：setMenu/popupMode/showMenu，弹出 XMenu 并在关闭时
 *               恢复按下状态；
 *             - 尺寸：sizeHint/minimumSizeHint 按样式与内容计算。
 *             点击路径对齐 Qt：click 的 nextCheckState 阶段触发默认动作
 *             （qtoolbutton.cpp:983-990），由动作承担状态翻转
 *             （action.toggled 镜像回按钮）；按钮自身不做二次翻转，
 *             最终选中状态与动作一致；checkStateSet 把按钮侧 setChecked
 *             回写动作（qtoolbutton.cpp:971-977）。
 */
#if XGUI_ON

#include "XToolButton.h"

#include "XAlgorithm.h"
#include "XStyle.h"
#include "XStyleOption.h"
#include "XAbstractButton_Protected.h"
#include "XWidget_Protected.h"
#include "XMemory.h"
#include "XString.h"
#include "XVariant.h"
#include "XIcon.h"
#include "XAlignment.h"
#include "XPainter.h"
#include "XFont.h"
#include "XVarList.h"
#include "XVector.h"    /* [2026-11-22 矩阵 2536] 已挂 triggered 转发的
                         * 动作集合（m_triggeredActions）与动作列表差集同步。 */
#include "XToolBar.h"   /* P0-64：构造期判定父是否为工具栏（Qt
                         * QToolButtonPrivate::init 的 qobject_cast<QToolBar*>；
                         * XToolBar_class_init 的声明在此头）。 */


#if XWIDGET_ON && XABSTRACTBUTTON_ON && XTOOLBUTTON_ON

/* ==================== 内部工具 ==================== */

static void toolbutton_refresh(XToolButton* self);
static void toolbutton_mirrorFromAction(XToolButton* self);
/* [2026-11-22 矩阵 2536] 动作列表 × triggered 转发（定义见“动作/菜单
 * 联动槽”段之后）：槽在前、实现在后，故先声明。 */
static bool toolbutton_actionInList(const XToolButton* self,
                                    const XAction* action);
static int64_t toolbutton_triggeredIndex(const XToolButton* self,
                                         const XAction* action);
static void toolbutton_forgetTrackedAction(XToolButton* self,
                                           XAction* action);
static void toolbutton_syncTrackedActions(XToolButton* self);

/* DelayedPopup 按住延时弹层的定时器记账（对标 Qt SH_ToolButton_PopupDelay
 * 的按住弹出）。定时器 ID 存动态属性，避免改动公开契约头（同 XMenu.c
 * hover 定时器的既有模式）。 */
#define XTOOLBUTTON_PROP_POPUP_TIMER "xgui.toolbutton.popupTimer"
/* 按住弹出延时（对标 QCommonStyle::SH_ToolButton_PopupDelay 缺省 500ms）。 */
#define XTOOLBUTTON_POPUP_DELAY_MS 500u

static int64_t toolbutton_int64Prop(const XToolButton* self,
                                    const char* keyUtf8, int64_t fallback)
{
    XString key;
    XVariant* v;

    if (!self || !keyUtf8)
        return fallback;
    XString_init(&key);
    XString_assign_utf8(&key, keyUtf8);
    v = XObject_property_const((const XObject*)self, &key);
    XClassDeinit(&key);
    return v ? XVariant_toInt64(v) : fallback;
}

static void toolbutton_setInt64Prop(XToolButton* self, const char* keyUtf8,
                                    int64_t value)
{
    XString key;
    XVariant* v;

    if (!self || !keyUtf8)
        return;
    v = XVariant_create_int64(value);
    if (!v)
        return;
    XString_init(&key);
    XString_assign_utf8(&key, keyUtf8);
    /* 2026-11-11 口径：XObject_setProperty **总是**接管 value 所有权
     * （对齐 Qt 的按值 QVariant 形参），返回值改为 Qt 语义「是否命中静态
     * 属性」（动态属性写入恒 false）⇒ 调用方不得再按返回值释放 value
     * （旧写法 `if (!setProperty(...)) 释放` 会双释放）。 */
    (void)XObject_setProperty((XObject*)self, &key, v);
    XClassDeinit(&key);
}

static void toolbutton_removeProp(XToolButton* self, const char* keyUtf8)
{
    XString key;

    if (!self || !keyUtf8)
        return;
    XString_init(&key);
    XString_assign_utf8(&key, keyUtf8);
    /* Qt 6.8 删除动态属性的唯一入口是 setProperty(name, QVariant())；
     * XObject_removeProperty 已于 2026-11-11 删除（Qt 无此名）。 */
    (void)XObject_setProperty((XObject*)self, &key, NULL);
    XClassDeinit(&key);
}

/** @brief 取消未决的按住弹出定时器（无未决时为幂等）。 */
static void toolbutton_cancelPopupTimer(XToolButton* self)
{
    int64_t id = toolbutton_int64Prop(self, XTOOLBUTTON_PROP_POPUP_TIMER,
                                      (int64_t)XTIMER_INVALID_ID);

    if (id != (int64_t)XTIMER_INVALID_ID)
        XObject_killTimer((XObject*)self, (XTimerId)id);
    toolbutton_removeProp(self, XTOOLBUTTON_PROP_POPUP_TIMER);
}

/** @brief 启动 DelayedPopup 按住弹出定时器（对标 Qt popupTimer.start）。 */
static void toolbutton_startPopupTimer(XToolButton* self)
{
    XTimerId id;

    toolbutton_cancelPopupTimer(self);
    id = XObject_startTimer((XObject*)self,
                               XTOOLBUTTON_POPUP_DELAY_MS,
                               XTimerType_PreciseTimer);
    if (id != XTIMER_INVALID_ID)
        toolbutton_setInt64Prop(self, XTOOLBUTTON_PROP_POPUP_TIMER,
                                (int64_t)id);
}

/* 有效样式：FollowStyle 按 TextBesideIcon 处理。 */
static XToolButtonStyle toolbutton_effectiveStyle(const XToolButton* self)
{
    if (!self)
        return XToolButtonStyle_IconOnly;
    if (self->m_toolButtonStyle == XToolButtonStyle_FollowStyle)
        return XToolButtonStyle_TextBesideIcon;
    return self->m_toolButtonStyle;
}

/* ==================== 动作/菜单联动槽 ==================== */

/* 动作 changed：刷新文本/可选中/选中/启用镜像。 */
static void toolbutton_actionChangedSlot(XObject* receiver, XVarList* args)
{
    XToolButton* self = (XToolButton*)receiver;

    (void)args;
    if (self)
        toolbutton_mirrorFromAction(self);
}

/* 动作 toggled(bool)：同步按钮选中状态。 */
static void toolbutton_actionToggledSlot(XObject* receiver, XVarList* args)
{
    XToolButton* self = (XToolButton*)receiver;

    if (!self)
        return;
    XVarList_args_1(args, bool, checked);
    XAbstractButton_setChecked((XAbstractButton*)self, checked);
}

/* 动作 enabledChanged(bool)：同步按钮启用状态。 */
static void toolbutton_actionEnabledSlot(XObject* receiver, XVarList* args)
{
    XToolButton* self = (XToolButton*)receiver;

    if (!self)
        return;
    XVarList_args_1(args, bool, enabled);
    XWidget_setEnabled((XWidget*)self, enabled);
}

/* 动作 destroyed：解除默认动作关联 + 摘除 triggered 转发记账。 */
static void toolbutton_actionDestroyedSlot(XObject* receiver, XVarList* args)
{
    XToolButton* self = (XToolButton*)receiver;
    XObject* sender = XObject_sender(receiver);

    (void)args;
    if (!self || !sender)
        return;
    if (self->m_defaultAction == (XAction*)sender) {
        self->m_defaultAction = NULL;
        toolbutton_refresh(self);
    }
    /* [2026-11-22 矩阵 2536] 非默认动作也挂本槽（动作销毁时摘记账）。
     * 动作正在析构：其连接由信号槽系统自行回收，这里只删记账指针，
     * 不得再对垂死对象调 XObject_disconnect。 */
    toolbutton_forgetTrackedAction(self, (XAction*)sender);
}

/* 动作 triggered：按钮动作列表内**任一**动作触发 ⇒ 转发 triggered(action)。
 * 对标 Qt 6.8 QToolButtonPrivate::onActionTriggered（qtoolbutton.cpp:486-491：
 * sender 是动作即 emit q->triggered(action)）；actionEvent 在 ActionAdded
 * 时对每个动作建立该连接（qtoolbutton.cpp:430-445），不再只认默认动作。
 * 闸：sender 必须仍在按钮自身动作列表内——默认动作被移除后残留的旧连接
 * （或动作销毁顺序边角）不得再发 triggered。 */
static void toolbutton_actionTriggeredSlot(XObject* receiver, XVarList* args)
{
    XToolButton* self = (XToolButton*)receiver;
    XObject* sender;

    (void)args;
    if (!self)
        return;
    sender = XObject_sender(receiver);
    if (!sender || !toolbutton_actionInList(self, (const XAction*)sender))
        return;
    XToolButton_triggered_signal(self, (XAction*)sender);
}

/* 按钮点击对默认动作的联动改由 nextCheckState 保护槽承担（对标
 * QToolButton::nextCheckState，qtoolbutton.cpp:983-990）：Qt 在 click()
 * 内部先 nextCheckState 再发 released/clicked，动作触发因此落在
 * clicked 之前；此前用 clicked→trigger 的桥会把触发挪到 clicked 之后，
 * 与 Qt 的顺序相反（本机 Qt 6.8 探针实测顺序：
 * tb.pressed → tb.toggled → action.toggled → action.triggered →
 * tb.released → tb.clicked）。 */

/* 菜单 aboutToHide：恢复按钮按下状态。 */
static void toolbutton_menuHideSlot(XObject* receiver, XVarList* args)
{
    XToolButton* self = (XToolButton*)receiver;

    (void)args;
    if (self)
        XAbstractButton_setDown((XAbstractButton*)self, false);
}

/* 菜单 destroyed 自摘槽（= Qt 的 QPointer<QAction> menuAction 语义，
   qtoolbutton.cpp:53）。[2026-11-21 主线程] Qt 侧菜单先销毁时指针自动置空；
   X 侧原为裸借用指针且无自摘 ⇒ 菜单销毁后 m_menu 悬垂，弹层路径
   （showMenu / 尺寸测算）会解引用它 ⇒ 用-after-free。 */
static void toolbutton_menuDestroyedSlot(XObject* receiver, XVarList* args)
{
    XToolButton* self = (XToolButton*)receiver;
    XObject* sender;

    (void)args;
    if (!self) return;
    sender = XObject_sender(receiver);
    if (!sender || (XMenu*)sender != self->m_menu) return;
    self->m_menu = NULL;
    toolbutton_refresh(self);
}

static void toolbutton_connectAction(XToolButton* self, XAction* action)
{
    /* 全部连接带 Unique：destroyed 与动作列表记账（toolbutton_trackAction）
     * 共用同一槽，Unique（XSignalSlot_connect1 按 receiver/signal/slot
     * 比对）保证同一条只建一次，换默认动作/重插不会双发。
     * triggered 转发不在这里连——它对**任意**动作生效，由 ACTION_ADDED
     * 事件统一挂接（qtoolbutton.cpp:430-445）。 */
    XObject_connect((XObject*)action, XSignal(XAction_changed_signal),
                      (XObject*)self, toolbutton_actionChangedSlot,
                      (XConnectionType)(XConnectionType_Direct |
                                        XConnectionType_Unique));
    XObject_connect((XObject*)action, XSignal(XAction_toggled_signal),
                      (XObject*)self, toolbutton_actionToggledSlot,
                      (XConnectionType)(XConnectionType_Direct |
                                        XConnectionType_Unique));
    XObject_connect((XObject*)action,
                      XSignal(XAction_enabledChanged_signal),
                      (XObject*)self, toolbutton_actionEnabledSlot,
                      (XConnectionType)(XConnectionType_Direct |
                                        XConnectionType_Unique));
    XObject_connect((XObject*)action, XSignal(XObject_destroyed_signal),
                      (XObject*)self, toolbutton_actionDestroyedSlot,
                      (XConnectionType)(XConnectionType_Direct |
                                        XConnectionType_Unique));
}

static void toolbutton_disconnectAction(XToolButton* self, XAction* action)
{
    if (!action)
        return;
    /* triggered 转发由动作列表记账单独收口（toolbutton_untrackAction）：
     * 换默认动作时旧动作仍留在动作列表里，其 triggered 转发必须保留。 */
    XObject_disconnect((XObject*)action, XSignal(XAction_changed_signal),
                         (XObject*)self, toolbutton_actionChangedSlot);
    XObject_disconnect((XObject*)action, XSignal(XAction_toggled_signal),
                         (XObject*)self, toolbutton_actionToggledSlot);
    XObject_disconnect((XObject*)action,
                         XSignal(XAction_enabledChanged_signal),
                         (XObject*)self, toolbutton_actionEnabledSlot);
    /* destroyed 连接与动作列表记账共用：动作仍在记账集合里时（例如换默认
     * 动作、旧动作仍留在动作列表）必须保留——否则动作后销毁时记账摘不掉，
     * 集合里留悬垂指针，下一次差集同步会 XObject_disconnect 已释放对象。
     * 只有「未挂接记账」的默认动作（如拷贝路径）才在此摘镜像自摘连接。 */
    if (toolbutton_triggeredIndex(self, action) < 0)
        XObject_disconnect((XObject*)action,
                             XSignal(XObject_destroyed_signal),
                             (XObject*)self, toolbutton_actionDestroyedSlot);
}

/* ==================== 动作列表 × triggered 转发（矩阵 2536） ====================
 * Qt 6.8 QToolButton::actionEvent（qtoolbutton.cpp:430-445）：
 *   ActionAdded   → connect(action, &QAction::triggered, d,
 *                           &QToolButtonPrivate::onActionTriggered)
 *   ActionRemoved → if (d->defaultAction == action) d->defaultAction = nullptr;
 *                   action->disconnect(this)
 * onActionTriggered 直接 emit triggered(sender)（qtoolbutton.cpp:486-491）。
 * X 的 XEVENT_TYPE_ACTION_ADDED / ACTION_REMOVED **不携带动作载荷**
 * （XWidget.h「事件只携带类型」注释），故本组函数以 XWidget_actions 当前
 * 列表与已挂接集合 m_triggeredActions 做差集同步：新增项连接、消失项断开。
 * 集合元素为借用 XAction*，容器归按钮所有。 */

/* 动作是否在按钮自身的动作列表中。
 * @note XWidget_actions 返回**新建值拷贝**（Qt QList 语义），必须释放。 */
static bool toolbutton_actionInList(const XToolButton* self,
                                    const XAction* action)
{
    XVector* actions;
    size_t i;
    size_t n;
    bool found = false;

    if (!self || !action)
        return false;
    actions = XWidget_actions((const XWidget*)self);
    if (!actions)
        return false;
    n = XVector_size(actions);
    for (i = 0; i < n; ++i) {
        if (XVector_At_Base(actions, (int64_t)i, XAction*) == action) {
            found = true;
            break;
        }
    }
    XClassDelete((XClass*)actions);
    return found;
}

/* 已挂接动作在集合中的下标；未挂接返回 -1。 */
static int64_t toolbutton_triggeredIndex(const XToolButton* self,
                                         const XAction* action)
{
    size_t i;
    size_t n;

    if (!self || !action || !self->m_triggeredActions)
        return -1;
    n = XVector_size(self->m_triggeredActions);
    for (i = 0; i < n; ++i) {
        if (XVector_At_Base(self->m_triggeredActions, (int64_t)i, XAction*) ==
            action)
            return (int64_t)i;
    }
    return -1;
}

/* 已挂接动作集合惰性创建（元素借用，容器持有）。 */
static bool toolbutton_triggeredListEnsure(XToolButton* self)
{
    if (!self)
        return false;
    if (!self->m_triggeredActions) {
        self->m_triggeredActions =
            XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, sizeof(void*), true);
        if (!self->m_triggeredActions)
            return false;
    }
    return true;
}

/* 只摘记账（动作正在析构时用：连接由信号槽系统回收，不碰连接）。 */
static void toolbutton_forgetTrackedAction(XToolButton* self, XAction* action)
{
    int64_t pos = toolbutton_triggeredIndex(self, action);

    if (pos >= 0)
        XVector_remove_base(self->m_triggeredActions, pos, 1);
}

/* 为一个动作挂 triggered 转发 + destroyed 记账（幂等）。
 * 已在记账集合里也重连一次：Unique 会对已存在的同 (receiver, signal, slot)
 * 返回 NULL，而对被外部断开的连接则重建（自愈）。 */
static void toolbutton_trackAction(XToolButton* self, XAction* action)
{
    void* elem;

    if (!self || !action)
        return;
    if (toolbutton_triggeredIndex(self, action) < 0) {
        if (!toolbutton_triggeredListEnsure(self))
            return;
        elem = (void*)action;
        if (!XVector_push_back_1_base(self->m_triggeredActions, &elem))
            return;
    }
    /* destroyed 先连：动作先于按钮销毁时把记账指针摘掉（否则集合里留
     * 悬垂指针，后续差集同步会把它交给 XObject_disconnect 解引用）。
     * 与默认动作的镜像连接共用同槽，Unique 收敛为一条。 */
    XObject_connect((XObject*)action, XSignal(XObject_destroyed_signal),
                      (XObject*)self, toolbutton_actionDestroyedSlot,
                      (XConnectionType)(XConnectionType_Direct |
                                        XConnectionType_Unique));
    XObject_connect((XObject*)action, XSignal(XAction_triggered_signal),
                      (XObject*)self, toolbutton_actionTriggeredSlot,
                      (XConnectionType)(XConnectionType_Direct |
                                        XConnectionType_Unique));
}

/* 摘除一个动作的 triggered 转发（动作仍在、只是离开动作列表时用）。 */
static void toolbutton_untrackAction(XToolButton* self, XAction* action)
{
    int64_t pos;

    if (!self || !action)
        return;
    pos = toolbutton_triggeredIndex(self, action);
    if (pos < 0)
        return;
    XObject_disconnect((XObject*)action, XSignal(XAction_triggered_signal),
                         (XObject*)self, toolbutton_actionTriggeredSlot);
    /* 默认动作仍需 destroyed 镜像自摘（connectAction 里有同槽连接，Unique
     * 下与记账共用一条）⇒ 只在非默认动作上断开。 */
    if (action != self->m_defaultAction)
        XObject_disconnect((XObject*)action,
                             XSignal(XObject_destroyed_signal),
                             (XObject*)self, toolbutton_actionDestroyedSlot);
    XVector_remove_base(self->m_triggeredActions, pos, 1);
}

/* 按当前动作列表同步（ACTION_ADDED / ACTION_REMOVED 的唯一入口）。 */
static void toolbutton_syncTrackedActions(XToolButton* self)
{
    XVector* actions;
    size_t i;
    size_t listCount;

    if (!self)
        return;
    actions = XWidget_actions((const XWidget*)self);
    if (!actions)
        return;
    listCount = XVector_size(actions);
    /* ① 清掉已离开列表的动作（倒序删记账，避免下标搬移）。 */
    if (self->m_triggeredActions) {
        for (i = XVector_size(self->m_triggeredActions); i > 0; --i) {
            XAction* action = XVector_At_Base(self->m_triggeredActions,
                                              (int64_t)(i - 1), XAction*);
            bool present = false;
            size_t j;

            if (!action) {
                XVector_remove_base(self->m_triggeredActions,
                                    (int64_t)(i - 1), 1);
                continue;
            }
            for (j = 0; j < listCount; ++j) {
                if (XVector_At_Base(actions, (int64_t)j, XAction*) == action) {
                    present = true;
                    break;
                }
            }
            if (present)
                continue;
            /* Qt qtoolbutton.cpp:437-443：默认动作被移除 ⇒ defaultAction
             * 置空，并断开该动作到按钮的全部镜像连接。 */
            if (self->m_defaultAction == action) {
                self->m_defaultAction = NULL;
                toolbutton_disconnectAction(self, action);
            }
            toolbutton_untrackAction(self, action);
        }
    }
    /* ② 为新加入列表的动作挂 triggered 转发。 */
    for (i = 0; i < listCount; ++i) {
        XAction* action = XVector_At_Base(actions, (int64_t)i, XAction*);

        if (action)
            toolbutton_trackAction(self, action);
    }
    XClassDelete((XClass*)actions);
}

/* 把默认动作属性镜像到按钮。 */
static void toolbutton_mirrorFromAction(XToolButton* self)
{
    XAction* action;
    const XString* iconText;
    const char* iconUtf8;
    XString* text;

    if (!self)
        return;
    action = self->m_defaultAction;
    /*
     * 文本（对标 QToolButton::setDefaultAction，qtoolbutton.cpp:925-930）：
     *   `QString buttonText = action->iconText();`
     *   `if (QActionPrivate::get(action)->iconText.isEmpty())`
     *   `    buttonText.replace("&", "&&");`
     * Qt 的 QAction::iconText() 在未显式设置时回落 qt_strippedText(text())；
     * 本库 XAction_iconText_const 无回落，故在此按 Qt 口径补：iconText
     * 非空取 iconText，否则取 text 并把 '&' 双写——双写的目的正是让动作
     * 的助记符**不会**变成按钮自己的助记符/快捷键（Qt 源码注释
     * 「so they don't turn into shortcuts」）。
     */
    iconText = action ? XAction_iconText_const(action) : NULL;
    iconUtf8 = iconText ? XString_toUtf8(iconText) : NULL;
    if (iconUtf8 && iconUtf8[0]) {
        text = XString_create_copy(iconText);
    } else {
        const XString* plain = action ? XAction_text_const(action) : NULL;

        text = plain ? XString_create_copy(plain) : NULL;
        if (text)
            (void)XString_replace_utf8(text, "&", "&&",
                                       XChar_CaseSensitive);
    }
    XAbstractButton_setText((XAbstractButton*)self, text);
    if (text)
        XClassDelete((XClass*)text);
    /* 对标 Qt 6.8 QToolButton::setDefaultAction：图标随动作镜像
       （QToolButtonPrivate 与动作 icon 联动）。XGui 动作图标以路径
       承载（XAction_icon），经 XIcon_init_file 落到按钮；动作无图
       标时置空按钮图标（动作镜像为覆盖语义）。 */
    if (action) {
        const XString* iconPath = XAction_icon_const(action);
        XIcon mirroredIcon;
        XIcon_init_file(&mirroredIcon,
                        iconPath); /* NULL 路径=空图标，置空按钮图标。 */
        XAbstractButton_setIcon((XAbstractButton*)self, &mirroredIcon);
        XClassDeinit((XClass*)&mirroredIcon);
    }
    /* 提示族镜像（qtoolbutton.cpp:932-940 的 setToolTip/setStatusTip/
     * setWhatsThis）：漏镜像会让工具栏按钮丢悬停提示与状态栏提示。
     * 三个数据源均为借用指针（XAction_*_const），setter 内部深拷贝。 */
    XWidget_setToolTip((XWidget*)self,
                       action ? XAction_toolTip_const(action) : NULL);
    XWidget_setStatusTip((XWidget*)self,
                         action ? XAction_statusTip_const(action) : NULL);
    XWidget_setWhatsThis((XWidget*)self,
                         action ? XAction_whatsThis_const(action) : NULL);
    XAbstractButton_setCheckable((XAbstractButton*)self,
                                 action ? XAction_isCheckable(action) : false);
    XAbstractButton_setChecked((XAbstractButton*)self,
                               action ? XAction_isChecked(action) : false);
    XWidget_setEnabled((XWidget*)self,
                       action ? XAction_isEnabled(action) : true);
    /*
     * 字体镜像（对标 QToolButton::setDefaultAction，qtoolbutton.cpp:952-953）：
     *   `if (action->d_func()->fontSet) setFont(action->font());`
     * ——只有动作**显式** setFont 过才把动作字体覆盖到按钮；动作无 font
     * （fontSet=false）时**不动**按钮自有字体（Qt 没有「恢复缺省字体」的
     * 分支，解除默认动作同理）。Qt 的 ActionChanged 会重跑 setDefaultAction
     * （qtoolbutton.cpp:435-437），本库对应 toolbutton_actionChangedSlot
     * 重调本函数 ⇒ setFont 后（changed 发出）按钮字体立即跟随。
     */
    if (action && XAction_isFontSet(action)) {
        XWidget* widget = (XWidget*)self;
        XFont actionFont;
        XFont currentFont;

        actionFont = XAction_font(action);
        /*
         * 同字体跳过（对标 QWidget::setFont → setFont_helper 的早退，
         * qwidget_p.h:274-277：`if (directFontResolveMask == font.resolveMask()
         * && data.fnt == font) return;` —— 比的是**控件自己的直接字体**，
         * 不是父链解析结果）。Qt 的 ActionChanged 会为**任何**属性变化重跑
         * setDefaultAction（qtoolbutton.cpp:435-437），而本库
         * XWidget_setFont 的早退暂时撤除（XWidget.c:12961 A/B 注释）⇒ 镜像
         * 侧必须自己挡住冗余：否则每次勾选/文本变化都触发一次
         * updateGeometry + 全量 FontChange 传播。
         */
        currentFont = XWidget_font((const XWidget*)self);
        if (!widget->m_fontSet || !XFont_equals(&currentFont, &actionFont))
            XWidget_setFont(widget, &actionFont);
        XClassDeinit((XClass*)&currentFont);
        XClassDeinit((XClass*)&actionFont);
    }
    toolbutton_refresh(self);
}

static void toolbutton_refresh(XToolButton* self)
{
    if (!self)
        return;
    XAbstractButton_contentChanged_base((XAbstractButton*)self);
    XWidget_updateGeometry((XWidget*)self);
    XWidget_update((XWidget*)self);
}

/* ==================== 菜单存在性与弹出区（对标 QToolButtonPrivate::hasMenu） ==================== */

/**
 * @brief 实际弹出的菜单（Qt menuAction->menu() 优先，其次默认动作的菜单）。
 * @details 对标 QToolButtonPrivate::popupTimerDone（qtoolbutton.cpp:748-759）：
 *          setMenu 的 menuAction 优先；否则取 defaultAction->menu()。
 *          Qt 还会把「按钮自身动作列表」临时装进菜单；该分支见
 *          toolbutton_hasMenu 的 @note（本库暂不登记）。
 */
static XMenu* toolbutton_menuToShow(const XToolButton* self)
{
    if (!self)
        return NULL;
    if (self->m_menu)
        return self->m_menu;
    if (self->m_defaultAction)
        return XMenu_menuInAction(self->m_defaultAction);
    return NULL;
}

/**
 * @brief 是否有可弹出菜单（Qt QToolButtonPrivate::hasMenu）。
 * @details qtoolbutton.cpp:73-78：`(defaultAction && defaultAction->menu())
 *          || (menuAction && menuAction->menu()) || actions.size() > ...`。
 *          本库用 setMenu 与默认动作菜单覆盖前两项——修复前只认
 *          setMenu 的 m_menu，defaultAction->menu() 既不预留指示宽
 *          也不能弹出/走菜单分区。
 * @note      Qt 的第三项（`actions.size() > (defaultAction ? 1 : 0)`）
 *           需要「按钮自身动作列表 ⇒ 临时 QMenu」的弹出路径；本库
 *           XMenu_popup 是非阻塞的、无法在 popup 返回后确定临时菜单的
 *           销毁点（Qt 用阻塞 exec 的栈生命周期），故不登记该分支，
 *           避免出现“有箭头但点了不弹”的假功能。
 */
static bool toolbutton_hasMenu(const XToolButton* self)
{
    return toolbutton_menuToShow(self) != NULL;
}

/**
 * @brief 菜单指示区宽度（对标 PM_MenuButtonIndicator）。
 * @details Qt 用 style()->pixelMetric(PM_MenuButtonIndicator) 同时决定
 *          sizeHint 预留宽度与 SC_ToolButtonMenu 分区宽
 *          （qtoolbutton.cpp:334-336 + qcommonstyle.cpp:4246-4260）。
 *          本库 XCommonStyle 缺省 12（含 DPI 缩放，XCommonStyle.c:3249）；
 *          无样式可查时回落 12。
 */
static int toolbutton_menuIndicatorWidth(const XToolButton* self)
{
#if XSTYLE_ON
    XStyle* style;
    XStyleOption opt;
#endif /* XSTYLE_ON */
    int width = 12;

    if (!self)
        return width;
#if XSTYLE_ON
    style = XWidget_style((const XWidget*)self);
    if (!style)
        return width;
    XStyleOption_init(&opt, XStyleCT_ToolButton);
    opt.m_rect = XWidget_rect((const XWidget*)self);
    width = XStyle_pixelMetric_base(style, XStylePM_MenuButtonIndicator, &opt);
#endif /* XSTYLE_ON */
    return width > 0 ? width : 12;
}

/** @brief 菜单箭头区宽度（sizeHint 预留 / 分区命中 / 绘制同源）；
 *         按钮过窄时整钮都算菜单区。 */
static int toolbutton_menuZoneWidth(const XToolButton* self)
{
    XRect rect;
    int zone;

    if (!self)
        return 0;
    rect = XWidget_rect((const XWidget*)self);
    zone = toolbutton_menuIndicatorWidth(self);
    return rect.width < zone ? rect.width : zone;
}

/** @brief 局部坐标是否落在右侧菜单箭头区（MenuButtonPopup 命中判定，
 *         对标 QToolButton::MenuButtonPopup 的独立菜单按钮分区）。 */
static bool toolbutton_inMenuZone(const XToolButton* self,
                                  const XPoint* pos)
{
    XRect rect;
    int zone;

    if (!self || !pos)
        return false;
    rect = XWidget_rect((XWidget*)self);
    zone = toolbutton_menuZoneWidth(self);
    return pos->x >= rect.x + rect.width - zone &&
           pos->x < rect.x + rect.width && pos->y >= rect.y &&
           pos->y < rect.y + rect.height;
}

/** @brief 按 popupMode 判定左键按下是否立即弹出菜单（对标
 *         QToolButtonPrivate::onButtonPressed 的分流：InstantPopup 或
 *         延时为 0 → 立即弹出；DelayedPopup → 走按住定时器；
 *         MenuButtonPopup → 仅箭头区在 mousePressEvent 里弹出）。 */
static bool toolbutton_popupImmediately(XToolButton* self)
{
    if (!self || !toolbutton_hasMenu(self))
        return false;
    if (self->m_popupMode == XToolButtonPopupMode_InstantPopup)
        return true;
    return false;
}

/* ==================== 默认动作 ==================== */

XAction* XToolButton_defaultAction(const XToolButton* self)
{
    return self ? self->m_defaultAction : NULL;
}

void XToolButton_setDefaultAction(XToolButton* self, XAction* action)
{
    bool hadMenu;

    if (!self || self->m_defaultAction == action)
        return;
    /*
     * hadMenu 必须在改 m_defaultAction **之前**取（Qt
     * qtoolbutton.cpp:916-919）：改完再取会恒为「有菜单」，
     * popupMode 的自动切换就永远不生效。
     */
    hadMenu = toolbutton_hasMenu(self);
    toolbutton_disconnectAction(self, self->m_defaultAction);
    self->m_defaultAction = action;
    if (action) {
        /* 对标 Qt 6.8 QToolButton::setDefaultAction（qtoolbutton.cpp:923-924）：
         *   `if (!actions().contains(action)) addAction(action);`
         * ——默认动作必须进入按钮自身动作列表，triggered 转发才有列表
         * 依据（按钮动作列表是「哪些动作触发 forwarded」的唯一事实源）。
         * XWidget_addAction 是**借用**：失败/成功都不改变动作所有权。 */
        if (!toolbutton_actionInList(self, action))
            XWidget_addAction((XWidget*)self, action);
        toolbutton_connectAction(self, action);
    }
    /*
     * 对标 QToolButton::setDefaultAction（qtoolbutton.cpp:941-947）：
     *   `if (action->menu() && !hadMenu) setPopupMode(MenuButtonPopup);`
     * ——动作带菜单而按钮原先没有菜单时，工具栏按钮自动变成「主区 + 箭头」
     * 分区式弹出（Qt 的「tool bar 引入的新缺省」）。放在镜像之前，让
     * toolbutton_refresh 一并按新 popupMode 重算 sizeHint（指示宽）。
     */
    if (action && XMenu_menuInAction(action) && !hadMenu)
        XToolButton_setPopupMode(self, XToolButtonPopupMode_MenuButtonPopup);
    toolbutton_mirrorFromAction(self);
}

/* ==================== 外观 ==================== */

XToolButtonStyle XToolButton_toolButtonStyle(const XToolButton* self)
{
    return self ? self->m_toolButtonStyle : XToolButtonStyle_IconOnly;
}

void XToolButton_setToolButtonStyle(XToolButton* self, XToolButtonStyle style)
{
    if (!self || self->m_toolButtonStyle == style)
        return;
    self->m_toolButtonStyle = style;
    toolbutton_refresh(self);
}

bool XToolButton_autoRaise(const XToolButton* self)
{
    return self ? self->m_autoRaise : false;
}

void XToolButton_setAutoRaise(XToolButton* self, bool enable)
{
    if (!self || self->m_autoRaise == enable)
        return;
    self->m_autoRaise = enable;
    XWidget_update((XWidget*)self);
}

XArrowType XToolButton_arrowType(const XToolButton* self)
{
    return self ? self->m_arrowType : XArrowType_NoArrow;
}

void XToolButton_setArrowType(XToolButton* self, XArrowType type)
{
    if (!self || self->m_arrowType == type)
        return;
    self->m_arrowType = type;
    toolbutton_refresh(self);
}

/* ==================== 菜单 ==================== */

XMenu* XToolButton_menu(const XToolButton* self)
{
    return self ? self->m_menu : NULL;
}

void XToolButton_setMenu(XToolButton* self, XMenu* menu)
{
    if (!self || self->m_menu == menu)
        return;
    if (self->m_menu) {
        XObject_disconnect((XObject*)self->m_menu,
                             XSignal(XMenu_aboutToHide_signal),
                             (XObject*)self, toolbutton_menuHideSlot);
        /* [2026-11-21 主线程] 摘 destroyed 自摘链。 */
        XObject_disconnect((XObject*)self->m_menu,
                             XSignal(XObject_destroyed_signal),
                             (XObject*)self, toolbutton_menuDestroyedSlot);
    }
    self->m_menu = menu;
    if (menu) {
        /* [2026-11-21 主线程] 菜单 destroyed 自摘（= Qt 的 QPointer<QAction>
         * 语义，qtoolbutton.cpp:53 `QPointer<QAction> menuAction`）：Qt 侧菜单
         * 先销毁时指针自动置空；X 侧原为裸借用指针 ⇒ 菜单销毁后 m_menu 悬垂，
         * 弹层路径（showMenu / 尺寸测算）会解引用它 ⇒ 用-after-free。 */
        XObject_connect((XObject*)menu,
                          XSignal(XObject_destroyed_signal),
                          (XObject*)self, toolbutton_menuDestroyedSlot,
                          XConnectionType_Direct);
    }
    toolbutton_refresh(self);
}

XToolButtonPopupMode XToolButton_popupMode(const XToolButton* self)
{
    return self ? self->m_popupMode : XToolButtonPopupMode_DelayedPopup;
}

void XToolButton_setPopupMode(XToolButton* self, XToolButtonPopupMode mode)
{
    if (self)
        self->m_popupMode = mode;
}

void XToolButton_showMenu(XToolButton* self)
{
    XPoint global;
    XPoint pos;
    XMenu* menu;

    if (!self)
        return;
    /* 对标 QToolButton::showMenu（qtoolbutton.cpp:657-673）：!hasMenu()
     * 直接返回——defaultAction->menu() 同样算有菜单（见 hasMenu）。
     * **不判 isEnabled**（Qt 该函数只判 hasMenu/menuButtonDown；
     * 禁用只挡用户输入路径——onButtonPressed 不发射——编程直调照常
     * 置 down + 弹出，与 QPushButton::showMenu 同口径）。 */
    menu = toolbutton_menuToShow(self);
    if (!menu)
        return;
    /* 防重入闸（对标 qtoolbutton.cpp:665-668 的 menuButtonDown 分支
     * 「prevent recursions spinning another event loop」）：阻塞 exec 的
     * 嵌套事件循环期间本函数可能被再入（如按住弹出定时器到点），菜单
     * 仍处于 popupActive 时不得再旋一层事件循环。位查询沿本文件既有
     * 口径（VXToolButton_mouseReleaseEvent 同款直读 m_popupActive）。 */
    if (menu->m_popupActive)
        return;
    /* 菜单即将展开，取消未决的按住弹出定时器，防止到点后重复弹层。 */
    toolbutton_cancelPopupTimer(self);
    XAbstractButton_setDown((XAbstractButton*)self, true);
    XObject_disconnect((XObject*)menu,
                         XSignal(XMenu_aboutToHide_signal),
                         (XObject*)self, toolbutton_menuHideSlot);
    XObject_connect((XObject*)menu,
                      XSignal(XMenu_aboutToHide_signal),
                      (XObject*)self, toolbutton_menuHideSlot,
                      XConnectionType_Direct);
    /* 菜单在按钮左下方弹出（对标 QToolButton::showMenu 的按钮下方对齐）；
     * 用按钮全局坐标 + 高度计算弹出位置，避免出现在屏幕左上角。
     * [弹窗随转·逻辑全局 2026-10-22] mapToGlobal 返回设备全局（旋转正变
     * 换后），XMenu_exec_2→XMenu_popup_2→setGeometryRect 需逻辑全局——
     * 90/270 下菜单错位（同 XComboBox xcombo_popupReposition 根修）。
     * 自持父链累加逻辑偏移+顶层逻辑原点，rot==0 与 mapToGlobal 逐位一致。 */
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
    XPoint_init(&pos, global.x,
                global.y + XWidget_height((XWidget*)self));
    /* 阻塞弹出（P0-15）：对标 QToolButton::showMenu 弹出并阻塞到菜单被
     * 用户关闭（qtoolbutton.cpp:659-661「This function does not return
     * until the popup menu has been closed by the user」，实际阻塞在
     * popupTimerDone 的 actualMenu->exec，qtoolbutton.cpp:781）——改走
     * XMenu_exec_2（XMenu_exec 写死无位置，XMenu.h:630-644 注释点名本
     * 消费方），按钮下方位置经 pos 参数下发；嵌套事件循环在 XMenu_exec_2
     * 内部。关闭性点击的 release 已由 VXToolButton_mouseReleaseEvent 的
     * popupActive 分支吞掉，不会转成 clicked 误触发动作。 */
    XMenu_exec_2(menu, &pos, NULL);
}

/* ==================== 尺寸 ==================== */

/* SizeHint 虚槽体（对标 Qt QToolButton::sizeHint；《api命名风格》
 * `*_base` 契约：业务实现只放 VX* 槽，经 XToolButton_class_init 注册
 * 虚表，对外唯一入口是 XWidget_sizeHint_base 虚分派，不再设无后缀
 * 公开函数与转发桥）。 */
static XSize VXToolButton_sizeHint(const XWidget* self)
{
    const XToolButton* tb = (const XToolButton*)self;
    const XAbstractButton* ab;
    XSize out;
    XFont font;
    XString* display = NULL;
    const char* text;
    int margin = 4;
    int gap = 4;
    int iconW;
    int iconH;
    int textW;
    int textH;

    XSize_init(&out, 0, 0);
    if (!tb)
        return out;
    ab = (const XAbstractButton*)tb;
    iconW = ab->m_iconSize.width;
    iconH = ab->m_iconSize.height;
    if (iconW <= 0 || iconH <= 0) {
        iconW = 16;
        iconH = 16;
    }
    font = XWidget_font((XWidget*)self);
    /* 度量显示文本（Qt sizeHint 用 fm.size(Qt::TextShowMnemonic, text)，
     * 助记符 '&' 不占宽）；文本没有内容时不取行高（Qt 只在
     * toolButtonStyle != IconOnly 分支量文本）。 */
    text = XAbstractButton_displayTextUtf8(ab, &display);
    textW = (text && text[0] != '\0') ? XPainter_textWidth(&font, text) : 0;
    /* 空文本仍按一行高度（Qt fm.size(TextShowMnemonic, "") 的高度 =
     * 字体行高；TextOnly 分支 h = textSize.height()）。 */
    textH = ab->m_text ? XPainter_textHeight(&font) : 0;
    XClassDeinit((XClass*)&font);
    if (display)
        XClassDelete((XClass*)display);

    switch (toolbutton_effectiveStyle(tb)) {
    case XToolButtonStyle_IconOnly:
        out.width = iconW;
        out.height = iconH;
        break;
    case XToolButtonStyle_TextOnly:
        out.width = textW;
        out.height = textH;
        break;
    case XToolButtonStyle_TextUnderIcon:
        out.width = iconW > textW ? iconW : textW;
        out.height = iconH + gap + textH;
        break;
    default:
        out.width = iconW + gap + textW;
        out.height = iconH > textH ? iconH : textH;
        break;
    }
    out.width += margin * 2;
    out.height += margin * 2;
    /*
     * 对标 Qt 6.8 QToolButton::sizeHint（qtoolbutton.cpp:333-336）：
     *   opt.rect.setSize(QSize(w, h)); // PM_MenuButtonIndicator 依赖高度
     *   if (d->popupMode == MenuButtonPopup)
     *       w += style()->pixelMetric(PM_MenuButtonIndicator, &opt, this);
     * 只有 MenuButtonPopup + 有菜单才预留指示宽；DelayedPopup/
     * InstantPopup 不预留（本机 Qt 探针：无菜单 27、DelayedPopup 27、
     * MenuButtonPopup 39）。旧实现按「m_menu 或 arrowType」恒加 14px，
     * DelayedPopup 菜单按钮因此偏宽；arrowType 更不应加宽
     * （探针 setArrowType(Down) 仍 27）。
     */
    if (tb->m_popupMode == XToolButtonPopupMode_MenuButtonPopup &&
        toolbutton_hasMenu(tb)) {
        out.width += toolbutton_menuIndicatorWidth(tb);
    }
    return out;
}

/* MinimumSizeHint 虚槽体（对标 Qt 6.8 qtoolbutton.h：minimumSizeHint
 * 恒等 sizeHint。同文件业务直调 VXToolButton_sizeHint，不经虚表再入，
 * 避免递归；无后缀公开入口 XToolButton_minimumSizeHint 已按《api命名
 * 风格》`*_base` 契约删除，多态取值走 XWidget_minimumSizeHint_base）。 */
static XSize VXToolButton_minimumSizeHint(const XWidget* self)
{
    return VXToolButton_sizeHint(self);
}

/* ==================== 绘制 ==================== */

/* 画一个方向箭头（中心 cx,cy，半尺寸 size）。 */
static void toolbutton_drawArrow(XPainter* painter, int cx, int cy,
                                 int size, XArrowType type,
                                 uint32_t color)
{
    int i;
    int x0;
    int y0;

    if (!painter)
        return;
    if (type == XArrowType_NoArrow)
        return;
    for (i = 0; i < size; ++i) {
        XRect r;
        int half = i;

        if (type == XArrowType_RightArrow ||
            type == XArrowType_LeftArrow) {
            x0 = cx + (type == XArrowType_RightArrow ? i : -i);
            XRect_init(&r, x0, cy - half, 1, half * 2 + 1);
        } else {
            y0 = cy + (type == XArrowType_DownArrow ? i : -i);
            XRect_init(&r, cx - half, y0, half * 2 + 1, 1);
        }
        XPainter_fillRect(painter, &r, color);
    }
}

static void VXToolButton_paintEvent(XWidget* self, XEvent* event)
{
#if !XWINDOWEVENT_ON
    (void)self;
    (void)event;
    return;
#else
    XToolButton* tb = (XToolButton*)self;
    XAbstractButton* ab = (XAbstractButton*)self;
    XImage* image;
    XPoint offset;
    XPainter painter;
    XRect rect;
    XFont font;
    XSize iconSize;
    const char* text;
    XString* display = NULL;
    bool hasIcon;
    bool hasText;
    int margin = 4;
    int gap = 4;
    int textW;
    int textH;
    int ascent;
    int iconX = 0;
    int iconY = 0;
    int textX = 0;
    int textY = 0;
    XToolButtonStyle style;
    bool enabled;

    if (!tb || !event || XEvent_type(event) != XEVENT_TYPE_PAINT)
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

    rect = XWidget_rect((XWidget*)tb);
    enabled = XWidget_isEnabled((XWidget*)tb);

    /* 背景与边框：非 autoRaise 或按下/悬停时绘制。 */
#if XSTYLE_ON
    if (XWidget_style((const XWidget*)self) != NULL) {
        /* Fusion/公共风格接管：面板走 PE_PanelButtonTool（AutoRaise
         * 时仅按下/悬停凸起，完整对标 QFusionStyle 工具按钮语义）。 */
        XStyle* style = XWidget_style((const XWidget*)self);
        XStyleOption opt;
        XStyleOption_init(&opt, XStylePE_PanelButtonTool);
        opt.m_rect = rect;
        opt.m_state = enabled ? XStyleState_Enabled : 0;
        if (ab->m_down)
            opt.m_state |= XStyleState_Sunken | XStyleState_On;
        else
            opt.m_state |= XStyleState_Raised;
        if (XWidget_underMouse((XWidget*)tb) && enabled)
            opt.m_state |= XStyleState_MouseOver;
        if (XWidget_hasFocus((XWidget*)tb))
            opt.m_state |= XStyleState_HasFocus;
        if (tb->m_autoRaise && !ab->m_down &&
            !(opt.m_state & XStyleState_MouseOver))
            opt.m_state |= XStyleState_AutoRaise;
        opt.m_flat = tb->m_autoRaise;
#if XPALETTE_ON
        opt.m_palette = XWidget_palette((XWidget*)tb);
#endif
        if (!tb->m_autoRaise || ab->m_down ||
            (opt.m_state & XStyleState_MouseOver))
            XStyle_drawPrimitive_base(style, XStylePE_PanelButtonTool, &opt,
                                 &painter, (XWidget*)tb);
        goto xtb_style_label;
    }
#endif /* XSTYLE_ON */
    if (!tb->m_autoRaise || ab->m_down) {
        XRect edge;
        XPainter_fillRect(&painter, &rect,
                          enabled ? 0xFFE0E0E0u : 0xFFF0F0F0u);
        XRect_init(&edge, rect.x, rect.y, rect.width, 1);
        XPainter_fillRect(&painter, &edge, 0xFFA0A0A0u);
        XRect_init(&edge, rect.x, rect.y + rect.height - 1, rect.width, 1);
        XPainter_fillRect(&painter, &edge, 0xFFA0A0A0u);
        XRect_init(&edge, rect.x, rect.y, 1, rect.height);
        XPainter_fillRect(&painter, &edge, 0xFFA0A0A0u);
        XRect_init(&edge, rect.x + rect.width - 1, rect.y, 1, rect.height);
        XPainter_fillRect(&painter, &edge, 0xFFA0A0A0u);
    }
    goto xtb_style_label;
#if XSTYLE_ON
xtb_style_label:
#endif
    hasIcon = !XIcon_isNull(&ab->m_icon);
    /* 显示文本去助记符 '&'（Qt TextShowMnemonic）。 */
    text = XAbstractButton_displayTextUtf8(ab, &display);
    if (!text)
        text = "";
    hasText = text[0] != '\0';

    font = XWidget_font((XWidget*)tb);
    XPainter_setFont(&painter, &font);
    textW = hasText ? XPainter_textWidth(&font, text) : 0;
    textH = hasText ? XPainter_textHeight(&font) : 0;
    ascent = XPainter_textAscent(&font);
    iconSize = ab->m_iconSize;
    if (iconSize.width <= 0 || iconSize.height <= 0) {
        iconSize.width = 16;
        iconSize.height = 16;
    }

    style = toolbutton_effectiveStyle(tb);
    if (style == XToolButtonStyle_IconOnly) {
        iconX = rect.x + (rect.width - iconSize.width) / 2;
        iconY = rect.y + (rect.height - iconSize.height) / 2;
    } else if (style == XToolButtonStyle_TextOnly) {
        textX = rect.x + (rect.width - textW) / 2;
        textY = rect.y + (rect.height - textH) / 2 + ascent;
    } else if (style == XToolButtonStyle_TextUnderIcon) {
        iconX = rect.x + (rect.width - iconSize.width) / 2;
        iconY = rect.y + margin;
        textX = rect.x + (rect.width - textW) / 2;
        textY = rect.y + margin + iconSize.height + gap + ascent;
    } else {
        if (hasIcon && hasText) {
            iconX = rect.x + margin;
            iconY = rect.y + (rect.height - iconSize.height) / 2;
            textX = rect.x + margin + iconSize.width + gap;
            textY = rect.y + (rect.height - textH) / 2 + ascent;
        } else if (hasIcon) {
            iconX = rect.x + (rect.width - iconSize.width) / 2;
            iconY = rect.y + (rect.height - iconSize.height) / 2;
        } else {
            textX = rect.x + (rect.width - textW) / 2;
            textY = rect.y + (rect.height - textH) / 2 + ascent;
        }
    }

    if (hasIcon) {
        XIcon_paint(&ab->m_icon, &painter, iconX, iconY, iconSize.width,
                    iconSize.height, XAlignment_Center,
                    enabled ? XIconMode_Normal : XIconMode_Disabled,
                    ab->m_checked ? XIconState_On : XIconState_Off);
    }
    if (hasText) {
        XPainter_drawText(&painter, textX, textY, text,
                          enabled ? 0xFF000000u : 0xFF808080u);
    }

    /* 箭头：菜单优先，其次 arrowType。MenuButtonPopup 画分区竖线 +
     * 箭头居中（复扫 R-20：让箭头区命中判定可见可发现）；其余模式
     * 绘制在右下角。 */
    {
        XArrowType arrow = tb->m_arrowType;
        bool menu = toolbutton_hasMenu(tb);

        /* 对标 Qt QToolButtonPrivate::hasMenu：默认动作自带的菜单也算
         * “有菜单”（qtoolbutton.cpp:73-78）。 */
        if (menu && arrow == XArrowType_NoArrow)
            arrow = XArrowType_DownArrow;
        if (menu &&
            tb->m_popupMode == XToolButtonPopupMode_MenuButtonPopup &&
            arrow != XArrowType_NoArrow) {
            int zone = toolbutton_menuZoneWidth(tb);
            int zx = rect.x + rect.width - zone;
            XRect sepLine;

            XRect_init(&sepLine, zx, rect.y + 2, 1,
                       rect.height > 4 ? rect.height - 4 : rect.height);
            XPainter_fillRect(&painter, &sepLine, 0xFFA0A0A0u);
            toolbutton_drawArrow(&painter, zx + zone / 2,
                                 rect.y + rect.height / 2, 3, arrow,
                                 0xFF606060u);
        } else if (arrow != XArrowType_NoArrow) {
            int ax = rect.x + rect.width - 8;
            int ay = rect.y + rect.height - 8;

            toolbutton_drawArrow(&painter, ax, ay, 3, arrow, 0xFF606060u);
        }
    }

    XClassDeinit((XClass*)&font);
    if (display)
        XClassDelete((XClass*)display);
    XPainter_end(&painter);
    XPainter_deinit(&painter);
#endif /* XWINDOWEVENT_ON */
}

/* ==================== 虚槽实现（尺寸与生命周期） ==================== */

/* 左键按下：按 popupMode 与箭头区分流弹层与触发（对标
 * QToolButton::mousePressEvent + QToolButtonPrivate::onButtonPressed）：
 * - InstantPopup：立即弹层且不链基类（Qt 同款吞掉按压，菜单弹出路径
 *   不触发默认动作）；
 * - MenuButtonPopup：仅箭头区弹层，其余走普通按钮链；
 * - DelayedPopup：链基类进入正常按压（保留点击触发动作的回退路径），
 *   同时启动按住延时定时器，按住到点弹层（Qt popupTimer 语义）。
 * 修复 night #1：原实现 DelayedPopup 一律 accept+return 吞掉整条点击
 * 链且无回退，菜单未可见时按钮彻底无响应。 */
static void VXToolButton_mousePressEvent(XWidget* self, XEvent* event)
{
    XToolButton* tb = (XToolButton*)self;

    if (tb && event &&
        XEvent_type(event) == XEVENT_TYPE_MOUSE_BUTTON_PRESS &&
        XMouseEvent_button((XMouseEvent*)event) ==
            XMouseButton_LeftButton &&
        XWidget_isEnabled(self)) {
        XPoint pos = XMouseEvent_position((XMouseEvent*)event);

        if (toolbutton_popupImmediately(tb) ||
            (tb->m_popupMode ==
                 XToolButtonPopupMode_MenuButtonPopup &&
             toolbutton_hasMenu(tb) &&
             toolbutton_inMenuZone(tb, &pos))) {
            XEvent_accept(event);
            XToolButton_showMenu(tb);
            return;
        }
    }
    XClass_Parent(XAbstractButton, EXWidget_MousePressEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
    /* 对标 Qt onButtonPressed：DelayedPopup 在基类按压（pressed）之后
     * 启动按住弹出定时器；快速释放则由 mouseReleaseEvent 取消，按压
     * 保持普通点击语义。hasMenu 含默认动作菜单（qtoolbutton.cpp:675-686）。 */
    if (tb && toolbutton_hasMenu(tb) &&
        tb->m_popupMode == XToolButtonPopupMode_DelayedPopup &&
        XWidget_isEnabled(self))
        toolbutton_startPopupTimer(tb);
}

/* 左键释放：两种分流（对标 Qt）：
 * - 弹出菜单仍打开：吞掉释放——按下开菜单后、菜单关闭前到来的
 *   release 不得转成 clicked 误触发动作（对标 Qt 由弹出窗口抓取鼠标
 *   承接释放；无抓取环境由此分支兜底）；
 * - 按住弹出定时器未到期就释放：取消定时器并链基类，本次按压回归
 *   普通点击（对标 QToolButtonPrivate::onButtonReleased 停表后由
 *   QAbstractButton 正常发 clicked）——即 night #1 要求的回退路径。 */
static void VXToolButton_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    XToolButton* tb = (XToolButton*)self;
    XMenu* menu = toolbutton_menuToShow(tb);

    if (tb && event &&
        XEvent_type(event) == XEVENT_TYPE_MOUSE_BUTTON_RELEASE &&
        menu && menu->m_popupActive) {
        XEvent_accept(event);
        return;
    }
    if (tb && event &&
        XEvent_type(event) == XEVENT_TYPE_MOUSE_BUTTON_RELEASE) {
        int64_t id = toolbutton_int64Prop(
            tb, XTOOLBUTTON_PROP_POPUP_TIMER, (int64_t)XTIMER_INVALID_ID);

        if (id != (int64_t)XTIMER_INVALID_ID) {
            toolbutton_cancelPopupTimer(tb);
        }
    }
    XClass_Parent(XAbstractButton, EXWidget_MouseReleaseEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/* 定时器事件：DelayedPopup 按住延时到点弹层（对标 QToolButton::
 * timerEvent → QToolButtonPrivate::popupTimerDone）。 */
static void VXToolButton_timerEvent(XObject* object, XTimerEvent* event)
{
    XToolButton* tb = (XToolButton*)object;

    if (tb && event &&
        XTimerEvent_timerId(event) ==
            (XTimerId)toolbutton_int64Prop(
                tb, XTOOLBUTTON_PROP_POPUP_TIMER,
                (int64_t)XTIMER_INVALID_ID)) {
        toolbutton_removeProp(tb, XTOOLBUTTON_PROP_POPUP_TIMER);
        XToolButton_showMenu(tb);
        return;
    }
    XClass_Parent(XObject, EXObject_TimerEvent,
                  void(*)(XObject*, XTimerEvent*))(object, event);
}

/* 事件入口：动作列表变化（ACTION_ADDED / ACTION_REMOVED）同步 triggered
 * 转发连接，其余交基类。对标 Qt 6.8 QToolButton::actionEvent 的
 * ActionAdded / ActionRemoved 两支（qtoolbutton.cpp:430-445）；X 的事件
 * 无动作载荷，同步逻辑见 toolbutton_syncTrackedActions。 */
static bool VXToolButton_event(XWidget* self, XEvent* event)
{
    XEventType type;

    if (!self || !event)
        return false;
    type = XEvent_type(event);
    if (type == XEVENT_TYPE_ACTION_ADDED ||
        type == XEVENT_TYPE_ACTION_REMOVED)
        toolbutton_syncTrackedActions((XToolButton*)self);
    return XClass_Parent(XAbstractButton, EXObject_Event,
                         bool(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/* ==================== 选中状态与默认动作（对标 QToolButton 保护槽） ==================== */

/**
 * @brief      重载 nextCheckState：有默认动作时把翻转交给动作。
 * @details    对标 Qt 6.8 QToolButton::nextCheckState（qtoolbutton.cpp:
 *             983-990）：设置默认动作后按钮自身不再翻转 checked，改由
 *             action->trigger() 承担（动作的可选中/选中态经镜像回按钮）；
 *             无默认动作时回落基类的二态翻转。该槽在 click() 的
 *             nextCheckState 阶段被调用（qabstractbutton.cpp:359），故
 *             triggered(action) 落在 released/clicked 之前——与 Qt 一致。
 */
static void VXToolButton_nextCheckState(XAbstractButton* base)
{
    XToolButton* self = (XToolButton*)base;

    if (self && self->m_defaultAction) {
        XAction_trigger(self->m_defaultAction);
        return;
    }
    XClass_Parent(XAbstractButton, EXAbstractButton_NextCheckState,
                  void(*)(XAbstractButton*))((XAbstractButton*)self);
}

/**
 * @brief      重载 checkStateSet：把按钮选中态回写到默认动作。
 * @details    对标 Qt 6.8 QToolButton::checkStateSet（qtoolbutton.cpp:
 *             971-977）：默认动作可选中时 action->setChecked(isChecked())，
 *             使 setChecked() 程序化设置也同步动作。动作侧 setChecked
 *             对同值早退，镜像回写不会递归。
 */
static void VXToolButton_checkStateSet(XAbstractButton* base)
{
    XToolButton* self = (XToolButton*)base;

    if (!self || !self->m_defaultAction)
        return;
    if (!XAction_isCheckable(self->m_defaultAction))
        return;
    XAction_setChecked(self->m_defaultAction,
                       XAbstractButton_isChecked(base));
}

static void VXToolButton_contentChanged(XAbstractButton* base)
{
    XToolButton* self = (XToolButton*)base;
    XSize hint;

    if (!self)
        return;
    hint = VXToolButton_sizeHint((const XWidget*)self);
    XWidget_setSizeHint((XWidget*)self, &hint);
    XWidget_setMinimumSizeHint((XWidget*)self, &hint);
}

static void VXToolButton_copy(XToolButton* self, const XToolButton* other)
{
    if (!self || !other || self == other)
        return;
    if (XClassIsVtableNull(self))
        XToolButton_init(self, NULL, 0);

    XClass_Parent(XAbstractButton, EXClass_Copy,
                  void(*)(XAbstractButton*, const XAbstractButton*))(
        (XAbstractButton*)self, (const XAbstractButton*)other);
    toolbutton_disconnectAction(self, self->m_defaultAction);
    self->m_defaultAction = other->m_defaultAction;
    self->m_menu = other->m_menu;
    self->m_toolButtonStyle = other->m_toolButtonStyle;
    self->m_arrowType = other->m_arrowType;
    self->m_popupMode = other->m_popupMode;
    self->m_autoRaise = other->m_autoRaise;
    if (self->m_defaultAction) {
        /* 维持 Qt 不变量：默认动作必在按钮动作列表内（qtoolbutton.cpp:
         * 923-924），triggered 转发的列表闸才成立。 */
        if (!toolbutton_actionInList(self, self->m_defaultAction))
            XWidget_addAction((XWidget*)self, self->m_defaultAction);
        toolbutton_connectAction(self, self->m_defaultAction);
    }
    /* [2026-11-22 矩阵 2536] 动作列表不随父类拷贝继承；按目标自身现有
     * 列表重建 triggered 转发记账（无列表则空操作）。 */
    toolbutton_syncTrackedActions(self);
    toolbutton_refresh(self);
}

static void VXToolButton_move(XToolButton* self, XToolButton* other)
{
    if (!self || !other || self == other)
        return;
    if (XClassIsVtableNull(self))
        XToolButton_init(self, NULL, 0);

    XClass_Parent(XAbstractButton, EXClass_Move,
                  void(*)(XAbstractButton*, XAbstractButton*))(
        (XAbstractButton*)self, (XAbstractButton*)other);
    toolbutton_disconnectAction(self, self->m_defaultAction);
    self->m_defaultAction = other->m_defaultAction;
    other->m_defaultAction = NULL;
    self->m_menu = other->m_menu;
    other->m_menu = NULL;
    self->m_toolButtonStyle = other->m_toolButtonStyle;
    other->m_toolButtonStyle = XToolButtonStyle_IconOnly;
    self->m_arrowType = other->m_arrowType;
    other->m_arrowType = XArrowType_NoArrow;
    self->m_popupMode = other->m_popupMode;
    other->m_popupMode = XToolButtonPopupMode_DelayedPopup;
    self->m_autoRaise = other->m_autoRaise;
    other->m_autoRaise = false;
    if (self->m_defaultAction) {
        /* 同拷贝路径：默认动作必须落在目标自身动作列表内。 */
        if (!toolbutton_actionInList(self, self->m_defaultAction))
            XWidget_addAction((XWidget*)self, self->m_defaultAction);
        toolbutton_connectAction(self, self->m_defaultAction);
    }
    /* [2026-11-22 矩阵 2536] 按目标自身动作列表重建 triggered 转发记账；
     * 被搬空对象的列表/记账留在 other，由 other 的析构统一收口。 */
    toolbutton_syncTrackedActions(self);
    toolbutton_refresh(self);
}

static void VXToolButton_deinit(XToolButton* self)
{
    if (!self)
        return;
    /* [2026-11-22 矩阵 2536] 先摘全部动作的 triggered 转发与记账
     * （默认动作的 destroyed 镜像随下方 disconnectAction 收口）。 */
    if (self->m_triggeredActions) {
        size_t i;
        for (i = XVector_size(self->m_triggeredActions); i > 0; --i) {
            XAction* action = XVector_At_Base(self->m_triggeredActions,
                                              (int64_t)(i - 1), XAction*);
            toolbutton_untrackAction(self, action);
        }
        XClassDelete((XClass*)self->m_triggeredActions);
        self->m_triggeredActions = NULL;
    }
    toolbutton_disconnectAction(self, self->m_defaultAction);
    self->m_defaultAction = NULL;
    if (self->m_menu) {
        XObject_disconnect((XObject*)self->m_menu,
                             XSignal(XMenu_aboutToHide_signal),
                             (XObject*)self, toolbutton_menuHideSlot);
        /* [2026-11-21] 摘 destroyed 自摘链。 */
        XObject_disconnect((XObject*)self->m_menu,
                             XSignal(XObject_destroyed_signal),
                             (XObject*)self, toolbutton_menuDestroyedSlot);
        self->m_menu = NULL;
    }
    XClass_Deinit_Parent(XAbstractButton, (XAbstractButton*)self);
}

/* ==================== 类初始化与生命周期 ==================== */

XVtable* XToolButton_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XToolButton)
    XVTABLE_INHERIT_XCLASS(XAbstractButton);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_SizeHint, VXToolButton_sizeHint);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MinimumSizeHint, VXToolButton_minimumSizeHint);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractButton_ContentChanged,
                             VXToolButton_contentChanged);
    /* 对标 QToolButton 的两个保护槽：有默认动作时翻转/回写交给动作
       （qtoolbutton.cpp:971-990）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractButton_NextCheckState,
                             VXToolButton_nextCheckState);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractButton_CheckStateSet,
                             VXToolButton_checkStateSet);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VXToolButton_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent,
                             VXToolButton_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent,
                             VXToolButton_mouseReleaseEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXToolButton_timerEvent);
    /* [2026-11-22 矩阵 2536] ACTION_ADDED/ACTION_REMOVED 接线（对标
       QToolButton::actionEvent，qtoolbutton.cpp:430-445）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXObject_Event, VXToolButton_event);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXToolButton_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXToolButton_move);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXToolButton_deinit);
    /* 登记派生虚表：XAbstractButton 自动互斥/实例识别依赖该登记表。 */
    XAbstractButton_registerClass(XVTABLE_DEFAULT);
    return XVTABLE_DEFAULT;
}

void XToolButton_init(XToolButton* self, XWidget* parent,
                      XWidgetFlags flags)
{
    if (!self)
        return;
    XMemset(self, 0, sizeof(XToolButton));
    XAbstractButton_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XToolButton);
    self->m_toolButtonStyle = XToolButtonStyle_IconOnly;
    self->m_arrowType = XArrowType_NoArrow;
    self->m_popupMode = XToolButtonPopupMode_DelayedPopup;
    /*
     * 对标 Qt 6.8.3 QToolButtonPrivate::init（qtoolbutton.cpp:171-178）：
     *   `if (qobject_cast<QToolBar*>(parent)) autoRaise = true; else false;`
     * ——「工具栏内的工具按钮缺省自动凸起」（只在指针悬停时画 3D 边框）。
     * X 无 qobject_cast：按父对象虚表判定（先例 XDialog.c:701-705 的
     * `XClassGetVtable(widget) == XTextEdit_class_init()`）。只在构造期
     * 判定一次（Qt 同）；XToolBar_setToolButtonStyle 整批刷样式时**不得**
     * 顺手改 autoRaise（那是用户可显式覆盖的属性）。
     */
#if XTOOLBAR_ON
    if (parent && XClassGetVtable((XObject*)parent) == XToolBar_class_init())
        self->m_autoRaise = true;
#endif /* XTOOLBAR_ON */
    /* 默认动作的触发/回写走 nextCheckState/checkStateSet 保护槽
       （对标 QToolButton），不再用 clicked 信号桥。 */
    toolbutton_refresh(self);
}

XToolButton* XToolButton_create_ex(XMemoryType memory, XWidget* parent,
                                   XWidgetFlags flags)
{
    XToolButton* self =
        (XToolButton*)XMemory_malloc(sizeof(XToolButton), memory);

    if (!self)
        return NULL;
    XMemset(self, 0, sizeof(XToolButton));
    XToolButton_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 公开信号 ==================== */

void* XToolButton_triggered_signal(XToolButton* self, XAction* action)
{
    XVarList* args;

    if (!self)
        return (void*)(size_t)XToolButton_triggered_signal;
    args = XVarList_Create(XVar(XAction*, action));
    if (!args)
        return (void*)(size_t)XToolButton_triggered_signal;
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
                           (size_t)XToolButton_triggered_signal, args, NULL,
                           NULL, XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
    return (void*)(size_t)XToolButton_triggered_signal;
}







#endif /* XWIDGET_ON && XABSTRACTBUTTON_ON && XTOOLBUTTON_ON */

#endif /* XGUI_ON */
