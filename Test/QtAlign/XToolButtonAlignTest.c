/**
 * @file       XToolButtonAlignTest.c
 * @brief      XToolButton × Qt 6.8 QToolButton 对齐契约测试。
 * @details    对齐依据：/opt/Qt/6.8.3/gcc_64/include/QtWidgets/qtoolbutton.h
 *             与 Qt 6.8.3 源码 …/src/widgets/widgets/qtoolbutton.cpp，
 *             关键行为用本机 Qt 6.8 探针（QT_QPA_PLATFORM=offscreen）实测：
 *             - 构造默认值：toolButtonStyle=ToolButtonIconOnly、
 *               arrowType=NoArrow、popupMode=DelayedPopup、autoRaise=false
 *               （普通父；父为 XToolBar 时 true，见 ④）、
 *               defaultAction=nullptr、menu=nullptr
 *               （qtoolbutton.cpp:98-110 QToolButtonPrivate::init）；
 *             - setDefaultAction 把动作的 text/checkable/checked/enabled
 *               镜像到按钮（qtoolbutton.cpp:913-955；探针 e0：
 *               checkable=1、checked=0）；
 *             - triggered(XAction*) 对按钮动作列表中的**任意**动作转发
 *               （不限于默认动作）：actionEvent 在 ActionAdded 时为每个
 *               动作连 QAction::triggered（qtoolbutton.cpp:430-445），
 *               onActionTriggered 发按钮 triggered(action)
 *               （qtoolbutton.cpp:486-491）；探针：addAction(extra) 后
 *               extra.trigger() 发 QToolButton::triggered(&extra)；
 *             - 点击时由 nextCheckState 触发动作（qtoolbutton.cpp:983-990），
 *               动作承担状态翻转；信号顺序（探针 e）：
 *               button.pressed → button.toggled → action.toggled →
 *               action.triggered → button.released → button.clicked；
 *             - checkStateSet 把按钮侧 setChecked 回写动作
 *               （qtoolbutton.cpp:971-977；探针 e2：action.checked 跟随变 0）；
 *             - 菜单指示宽只在 MenuButtonPopup + hasMenu 时预留
 *               （qtoolbutton.cpp:333-336；探针：无菜单 27、DelayedPopup
 *               27、MenuButtonPopup 39，arrowType 不加宽）；
 *             - hasMenu 含 defaultAction->menu()（qtoolbutton.cpp:73-78；
 *               探针：默认动作带菜单时 MenuButtonPopup 仍 +12）；
 *             - 文本助记符 '&' 的显示/度量与 shortcut 文本。
 *             - 构造缺省 autoRaise：父为 XToolBar ⇒ true、普通父/NULL ⇒
 *               false（qtoolbutton.cpp:171-178）；
 *             - setDefaultAction 的镜像面：文本取 iconText（未设回落 text）、
 *               toolTip/statusTip/whatsThis、动作带菜单且原先无菜单 ⇒
 *               popupMode 自动切 MenuButtonPopup（qtoolbutton.cpp:922-955）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XABSTRACTBUTTON_ON && XTOOLBUTTON_ON

#include "XToolButton.h"
#include "XAbstractButton.h"
#include "XAbstractButton_Protected.h"
#include "XAction.h"
#include "XWidget.h"
#include "XObject.h"
#include "XVarList.h"
#include "XString.h"
#include "XClass.h"
#include "XStyle.h"
#include "XStyleOption.h"
#include "XMenu.h"
#include "XVector.h" /* [2026-11-22 矩阵 2536] XWidget_actions 值拷贝遍历。 */
#include "XFont.h"   /* QAction::font / QToolButton 字体镜像（qtoolbutton.cpp:952）。 */
#include "XEvent.h"  /* showMenu 回归：Escape 键事件合成（XKeyEvent_init）。 */
#include "XCoreApplication.h" /* showMenu 阻塞 exec 内的 Escape 直发。 */
#include "XTimer.h"  /* showMenu 阻塞期关菜单的单次定时器。 */
#if XTOOLBAR_ON
#include "XToolBar.h" /* P0-64：工具栏内的构造缺省值断言。 */
#endif

#include <string.h>

/** @brief 信号顺序记录（p/t/o/a/r/c，按到达顺序拼接）。 */
static char g_xtbOrder[32];
static int g_xtbOrderLen;
static int g_xtbTriggered;
static const XAction* g_xtbLastAction;
static int g_xtbActionToggled;
/** @brief 动作 changed 计数（QAction::setFont 的唯一的 changed 通知点）。 */
static int g_xtbActionChanged;

static void xtb_reset(void)
{
    g_xtbOrder[0] = '\0';
    g_xtbOrderLen = 0;
    g_xtbTriggered = 0;
    g_xtbLastAction = NULL;
    g_xtbActionToggled = 0;
    g_xtbActionChanged = 0;
}

static void xtb_push(char tag)
{
    if (g_xtbOrderLen < (int)sizeof(g_xtbOrder) - 1) {
        g_xtbOrder[g_xtbOrderLen++] = tag;
        g_xtbOrder[g_xtbOrderLen] = '\0';
    }
}

static void xtb_pressedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    xtb_push('p');
}

static void xtb_releasedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    xtb_push('r');
}

static void xtb_clickedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    xtb_push('c');
}

static void xtb_toggledSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    xtb_push('t');
}

static void xtb_triggeredSlot(XObject* receiver, XVarList* args)
{
    XVarList_args_1(args, XAction*, action);

    (void)receiver;
    ++g_xtbTriggered;
    g_xtbLastAction = action;
    xtb_push('a');
}

static void xtb_actionToggledSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_xtbActionToggled;
    xtb_push('o');
}

static void xtb_actionChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_xtbActionChanged;
}

/** @brief 接满按钮四路信号 + triggered 转发 + 动作 toggled。 */
static void xtb_hook(XToolButton* button, XAction* action)
{
    XObject_connect((XObject*)button,
                      (size_t)XAbstractButton_pressed_signal(NULL),
                      (XObject*)button, xtb_pressedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)button,
                      (size_t)XAbstractButton_released_signal(NULL),
                      (XObject*)button, xtb_releasedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)button,
                      (size_t)XAbstractButton_clicked_signal(NULL, false),
                      (XObject*)button, xtb_clickedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)button,
                      (size_t)XAbstractButton_toggled_signal(NULL, false),
                      (XObject*)button, xtb_toggledSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)button,
                      (size_t)XToolButton_triggered_signal(NULL, NULL),
                      (XObject*)button, xtb_triggeredSlot,
                      XConnectionType_Direct);
    if (action)
        XObject_connect((XObject*)action,
                          (size_t)XAction_toggled_signal(NULL, false),
                          (XObject*)button, xtb_actionToggledSlot,
                          XConnectionType_Direct);
}

/** @brief 按钮文本的 UTF-8 借用指针（空串归一）。 */
static const char* xtb_text(const XToolButton* button)
{
    const XString* text = XAbstractButton_text((const XAbstractButton*)button);
    const char* utf8 = text ? XString_toUtf8(text) : NULL;

    return utf8 ? utf8 : "";
}

/** @brief 动作是否在按钮自身动作列表中（XWidget_actions 返回新建值拷贝）。 */
static bool xtb_hasAction(const XToolButton* button, const XAction* action)
{
    XVector* actions;
    size_t i;
    size_t n;
    bool found = false;

    if (!button || !action)
        return false;
    actions = XWidget_actions((const XWidget*)button);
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

/* ==================== ① 构造默认值 + 属性往返 ==================== */

XQ_TEST(XToolButton, constructorDefaultsAndSetters)
{
    XWidget* host = XWidget_create(NULL, 0);
    XToolButton* button;
    XSize hint;

    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 200, 120);
    button = XToolButton_create(host, 0);
    XQ_REQUIRE(button != NULL);
    XWidget_setGeometry((XWidget*)button, 0, 0, 40, 24);

    /* QToolButtonPrivate::init 默认值（qtoolbutton.cpp:98-110）。 */
    XQ_EQ_I64(XToolButton_toolButtonStyle(button),
              XToolButtonStyle_IconOnly);
    XQ_EQ_I64(XToolButton_arrowType(button), XArrowType_NoArrow);
    XQ_EQ_I64(XToolButton_popupMode(button),
              XToolButtonPopupMode_DelayedPopup);
    XQ_CHECK(!XToolButton_autoRaise(button));
    XQ_CHECK(XToolButton_defaultAction(button) == NULL);
    XQ_CHECK(XToolButton_menu(button) == NULL);
    XQ_EQ_STR(xtb_text(button), "");
    XQ_CHECK(!XAbstractButton_isCheckable((XAbstractButton*)button));

    /* 外观属性往返。 */
    XToolButton_setToolButtonStyle(button, XToolButtonStyle_TextUnderIcon);
    XQ_EQ_I64(XToolButton_toolButtonStyle(button),
              XToolButtonStyle_TextUnderIcon);
    XToolButton_setArrowType(button, XArrowType_Down);
    XQ_EQ_I64(XToolButton_arrowType(button), XArrowType_Down);
    XToolButton_setPopupMode(button, XToolButtonPopupMode_MenuButtonPopup);
    XQ_EQ_I64(XToolButton_popupMode(button),
              XToolButtonPopupMode_MenuButtonPopup);
    XToolButton_setAutoRaise(button, true);
    XQ_CHECK(XToolButton_autoRaise(button));
    XToolButton_setAutoRaise(button, false);
    XQ_CHECK(!XToolButton_autoRaise(button));

    /* sizeHint：NULL 安全、文本样式随文本增大（NULL 入口按基类
     * `*_base` 契约返回无效尺寸 (-1,-1)）。 */
    XQ_CHECK(XWidget_sizeHint_base(NULL).width == -1 &&
             XWidget_sizeHint_base(NULL).height == -1);
    XToolButton_setToolButtonStyle(button, XToolButtonStyle_TextOnly);
    {
        XSize emptyHint = XWidget_sizeHint_base((const XWidget*)button);

        XAbstractButton_setText_2((XAbstractButton*)button,
                                  "long tool button label");
        hint = XWidget_sizeHint_base((const XWidget*)button);
        XQ_CHECK(hint.width > emptyHint.width);
        XQ_CHECK(hint.height > 0);
    }

    XClassDelete((XClass*)host);
}

/* ==================== ② 默认动作：镜像 / 触发顺序 / 回写 ==================== */

XQ_TEST(XToolButton, defaultActionMirrorAndTrigger)
{
    XWidget* host = XWidget_create(NULL, 0);
    XToolButton* button;
    XAction* action;

    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 200, 120);
    button = XToolButton_create(host, 0);
    XQ_REQUIRE(button != NULL);
    XWidget_setGeometry((XWidget*)button, 0, 0, 80, 24);
    action = XAction_create();
    XQ_REQUIRE(action != NULL);

    XAction_setText_2(action, "动作");
    XAction_setCheckable(action, true);
    xtb_hook(button, action);

    /* setDefaultAction 镜像 text/checkable（qtoolbutton.cpp:913-955；
     * 探针 e0：checkable=1、checked=0）。 */
    XToolButton_setDefaultAction(button, action);
    XQ_CHECK(XToolButton_defaultAction(button) == action);
    XQ_EQ_STR(xtb_text(button), "动作");
    XQ_CHECK(XAbstractButton_isCheckable((XAbstractButton*)button));
    XQ_CHECK(!XAbstractButton_isChecked((XAbstractButton*)button));

    /* 动作选中态镜像到按钮（changed/toggled 桥）。 */
    XAction_setChecked(action, true);
    XQ_CHECK(XAbstractButton_isChecked((XAbstractButton*)button));
    XAction_setChecked(action, false);
    XQ_CHECK(!XAbstractButton_isChecked((XAbstractButton*)button));

    /* 点击：nextCheckState 触发动作，信号顺序
     * p(ressed) → t(oggled) → o(action toggled) → a(triggered) →
     * r(eleased) → c(licked)（本机 Qt 6.8 探针 e 的同一顺序）。 */
    xtb_reset();
    XAbstractButton_click((XAbstractButton*)button);
    XQ_EQ_STR(g_xtbOrder, "ptoarc");
    XQ_EQ_I64(g_xtbTriggered, 1); /* 每次点击只转发一次（无双桥重复触发） */
    XQ_CHECK(g_xtbLastAction == action);
    XQ_EQ_I64(g_xtbActionToggled, 1);
    /* 动作承担翻转：动作与按钮都变选中。 */
    XQ_CHECK(XAction_isChecked(action));
    XQ_CHECK(XAbstractButton_isChecked((XAbstractButton*)button));

    /* checkStateSet：按钮侧 setChecked 回写动作
     * （qtoolbutton.cpp:971-977；探针 e2：action.checked 跟随变 0）。 */
    XAbstractButton_setChecked((XAbstractButton*)button, false);
    XQ_CHECK(!XAction_isChecked(action));
    XQ_CHECK(!XAbstractButton_isChecked((XAbstractButton*)button));

    /* 动作禁用镜像到按钮；禁用后点击无信号。 */
    XAction_setEnabled(action, false);
    XQ_CHECK(!XWidget_isEnabled((XWidget*)button));
    xtb_reset();
    XAbstractButton_click((XAbstractButton*)button);
    XQ_EQ_STR(g_xtbOrder, "");
    XQ_EQ_I64(g_xtbTriggered, 0);

    /* 解除关联后恢复启用、按钮不再镜像动作。 */
    XToolButton_setDefaultAction(button, NULL);
    XQ_CHECK(XToolButton_defaultAction(button) == NULL);
    XQ_CHECK(XWidget_isEnabled((XWidget*)button));
    XQ_CHECK(!XAbstractButton_isCheckable((XAbstractButton*)button));

    /* 无默认动作时回落基类翻转：可选中按钮点击只翻自己，不触发动作。 */
    XAbstractButton_setCheckable((XAbstractButton*)button, true);
    xtb_reset();
    XAbstractButton_click((XAbstractButton*)button);
    XQ_CHECK(XAbstractButton_isChecked((XAbstractButton*)button));
    XQ_EQ_I64(g_xtbTriggered, 0);
    XQ_EQ_STR(g_xtbOrder, "ptrc");

    XClassDelete((XClass*)action);
    XClassDelete((XClass*)host);
}

/* ==================== ③ 菜单指示宽 + defaultAction 菜单（hasMenu） ==================== */

XQ_TEST(XToolButton, menuIndicatorAndDefaultActionMenu)
{
    XWidget* host = XWidget_create(NULL, 0);
    XToolButton* button;
    XMenu* menu;
    XMenu* actionMenu;
    XAction* action;
    XStyleOption opt;
    XSize plain;
    XSize delayed;
    XSize menuButton;
    XSize withActionDelayed;
    XSize withActionMenuButton;
    int indicator;
    XString* display = NULL;
    const char* text;
    const XString* shortcut;

    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 240, 160);
    button = XToolButton_create(host, 0);
    XQ_REQUIRE(button != NULL);
    XWidget_setGeometry((XWidget*)button, 0, 0, 80, 24);
    XToolButton_setToolButtonStyle(button, XToolButtonStyle_TextOnly);
    XAbstractButton_setText_2((XAbstractButton*)button, "Hi");

    /* 基准：无菜单。 */
    plain = XWidget_sizeHint_base((const XWidget*)button);

    menu = XMenu_create();
    XQ_REQUIRE(menu != NULL);
    XToolButton_setMenu(button, menu);

    /* DelayedPopup 不预留指示宽（Qt 探针 27 == 无菜单 27）。 */
    XToolButton_setPopupMode(button, XToolButtonPopupMode_DelayedPopup);
    delayed = XWidget_sizeHint_base((const XWidget*)button);
    XQ_EQ_I64(delayed.width, plain.width);

    /* MenuButtonPopup 预留 PM_MenuButtonIndicator（探针 39 - 27 = 12）。 */
    XToolButton_setPopupMode(button, XToolButtonPopupMode_MenuButtonPopup);
    menuButton = XWidget_sizeHint_base((const XWidget*)button);
    XStyleOption_init(&opt, XStyleCT_ToolButton);
    opt.m_rect = XWidget_rect((XWidget*)button);
    indicator = XStyle_pixelMetric_base(XWidget_style((const XWidget*)button),
                                        XStylePM_MenuButtonIndicator, &opt);
    XQ_CHECK(indicator > 0);
    XQ_EQ_I64(menuButton.width, plain.width + indicator);

    /* arrowType 自身不加宽（探针 setArrowType(Down) 仍 27）。 */
    XToolButton_setMenu(button, NULL);
    XToolButton_setPopupMode(button, XToolButtonPopupMode_DelayedPopup);
    XToolButton_setArrowType(button, XArrowType_Down);
    XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)button).width, plain.width);
    XToolButton_setArrowType(button, XArrowType_NoArrow);

    /* defaultAction->menu() 也算 hasMenu：XToolButton_menu() 仍是 NULL，
     * 但 MenuButtonPopup 必须预留指示宽（qtoolbutton.cpp:73-78）。 */
    actionMenu = XMenu_create();
    XQ_REQUIRE(actionMenu != NULL);
    action = XAction_create();
    XQ_REQUIRE(action != NULL);
    XAction_setText_2(action, "Hi");
    XAction_setMenu(action, actionMenu);
    XToolButton_setDefaultAction(button, action);
    XQ_CHECK(XToolButton_menu(button) == NULL);
    XQ_CHECK(XToolButton_defaultAction(button) == action);

    XToolButton_setPopupMode(button, XToolButtonPopupMode_DelayedPopup);
    withActionDelayed = XWidget_sizeHint_base((const XWidget*)button);
    XQ_EQ_I64(withActionDelayed.width, plain.width);
    XToolButton_setPopupMode(button, XToolButtonPopupMode_MenuButtonPopup);
    withActionMenuButton = XWidget_sizeHint_base((const XWidget*)button);
    XQ_EQ_I64(withActionMenuButton.width, plain.width + indicator);

    /* 文本助记符：显示/度量去 '&'，shortcut 文本 Alt+字符。 */
    XToolButton_setDefaultAction(button, NULL);
    XToolButton_setPopupMode(button, XToolButtonPopupMode_DelayedPopup);
    XAbstractButton_setText_2((XAbstractButton*)button, "&File");
    display = NULL;
    text = XAbstractButton_displayTextUtf8((XAbstractButton*)button,
                                           &display);
    XQ_EQ_STR(text ? text : "", "File");
    if (display) {
        XClassDelete((XClass*)display);
        display = NULL;
    }
    shortcut = XAbstractButton_shortcut((XAbstractButton*)button);
    XQ_CHECK(shortcut != NULL);
    XQ_EQ_STR(shortcut ? XString_toUtf8(shortcut) : "", "Alt+F");

    XClassDelete((XClass*)action);
    XClassDelete((XClass*)actionMenu);
    XClassDelete((XClass*)menu);
    XClassDelete((XClass*)host);
}

/* ==================== ④ 构造缺省：工具栏内的 autoRaise（P0-64） ========== */

#if XTOOLBAR_ON
XQ_TEST(XToolButton, autoRaiseDefaultsInToolBar)
{
    XToolBar* bar = XToolBar_create(NULL, 0);
    XWidget* plainHost = XWidget_create(NULL, 0);
    XToolButton* inBar;
    XToolButton* inPlain;
    XToolButton* standalone;

    XQ_REQUIRE(bar != NULL && plainHost != NULL);
    XWidget_resize((XWidget*)bar, 200, 40);
    XWidget_resize(plainHost, 200, 40);
    inBar = XToolButton_create((XWidget*)bar, 0);
    inPlain = XToolButton_create(plainHost, 0);
    standalone = XToolButton_create(NULL, 0);
    XQ_REQUIRE(inBar != NULL && inPlain != NULL && standalone != NULL);

    /* Qt 6.8.3 QToolButtonPrivate::init（qtoolbutton.cpp:171-178）：
     * `if (qobject_cast<QToolBar*>(parent)) autoRaise = true; else false;`
     * —— 工具栏内新建的工具按钮缺省自动凸起，普通父（含 NULL）不是。
     * 旧实现 m_autoRaise 由 memset 保持 0 ⇒ 工具栏按钮返回 false、
     * 外观是凸起边框（与 Qt 相反）。 */
    XQ_CHECK_MSG(XToolButton_autoRaise(inBar),
                 "XToolBar 为父 ⇒ autoRaise 缺省 true");
    XQ_CHECK_MSG(!XToolButton_autoRaise(inPlain),
                 "普通父控件 ⇒ autoRaise 缺省 false");
    XQ_CHECK_MSG(!XToolButton_autoRaise(standalone),
                 "无父 ⇒ autoRaise 缺省 false");

    /* 构造期只是缺省值：显式 setAutoRaise 覆盖仍生效。 */
    XToolButton_setAutoRaise(inBar, false);
    XQ_CHECK(!XToolButton_autoRaise(inBar));

    XClassDelete((XClass*)standalone);
    XClassDelete((XClass*)plainHost);
    XClassDelete((XClass*)bar); /* inBar/inPlain 随父释放。 */
}
#endif /* XTOOLBAR_ON */

/* ==================== ⑤ 默认动作镜像面：iconText/提示族/popupMode（P0-16） */

XQ_TEST(XToolButton, defaultActionMirrorsIconTextTipsAndPopupMode)
{
    XWidget* host = XWidget_create(NULL, 0);
    XToolButton* button;
    XAction* action;
    XAction* action2;
    XAction* action3;
    XAction* action4;
    XMenu* menu;
    XMenu* menu2;
    const XString* tip;

    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 240, 160);
    button = XToolButton_create(host, 0);
    XQ_REQUIRE(button != NULL);
    XWidget_setGeometry((XWidget*)button, 0, 0, 80, 24);
    action = XAction_create();
    XQ_REQUIRE(action != NULL);

    /* 只设 text（iconText 未设）：按钮文本回落 text
     * （qtoolbutton.cpp:925-930 + QAction::iconText 的 strippedText 回落）。 */
    XAction_setText_2(action, "保存");
    XAction_setToolTip_2(action, "保存文件");
    XAction_setStatusTip_2(action, "把当前文档写入磁盘");
    XAction_setWhatsThis_2(action, "点这里保存当前文档");
    XToolButton_setDefaultAction(button, action);
    XQ_EQ_STR(xtb_text(button), "保存");
    tip = XWidget_toolTip((XWidget*)button);
    XQ_EQ_STR(tip ? XString_toUtf8(tip) : NULL, "保存文件");
    tip = XWidget_statusTip((XWidget*)button);
    XQ_EQ_STR(tip ? XString_toUtf8(tip) : NULL, "把当前文档写入磁盘");
    tip = XWidget_whatsThis((XWidget*)button);
    XQ_EQ_STR(tip ? XString_toUtf8(tip) : NULL, "点这里保存当前文档");
    /* 动作无菜单 ⇒ popupMode 不动（缺省 DelayedPopup）。 */
    XQ_EQ_I64(XToolButton_popupMode(button),
              XToolButtonPopupMode_DelayedPopup);

    /* 设了 iconText ⇒ 按钮标题改取 iconText（动作 changed 触发重镜像）。 */
    XAction_setIconText_2(action, "保存图标文本");
    XQ_EQ_STR(xtb_text(button), "保存图标文本");

    /* 动作带菜单且按钮原先无菜单 ⇒ 自动切 MenuButtonPopup
     * （qtoolbutton.cpp:941-947）。 */
    menu = XMenu_create();
    XQ_REQUIRE(menu != NULL);
    action2 = XAction_create();
    XQ_REQUIRE(action2 != NULL);
    XAction_setText_2(action2, "更多");
    XAction_setMenu(action2, menu);
    XToolButton_setDefaultAction(button, action2);
    XQ_CHECK(XToolButton_defaultAction(button) == action2);
    XQ_EQ_I64(XToolButton_popupMode(button),
              XToolButtonPopupMode_MenuButtonPopup);
    XQ_EQ_STR(xtb_text(button), "更多");

    /* 按钮原先**已有**菜单（setMenu）⇒ hadMenu 为 true，popupMode 不动
     * （Qt `if (action->menu() && !hadMenu)`）。 */
    XToolButton_setPopupMode(button, XToolButtonPopupMode_DelayedPopup);
    action3 = XAction_create();
    XQ_REQUIRE(action3 != NULL);
    XAction_setText_2(action3, "无菜单");
    XToolButton_setDefaultAction(button, action3); /* action3 无菜单 ⇒ 不切 */
    XQ_EQ_I64(XToolButton_popupMode(button),
              XToolButtonPopupMode_DelayedPopup);
    menu2 = XMenu_create();
    XQ_REQUIRE(menu2 != NULL);
    XToolButton_setMenu(button, menu2); /* 按钮自己有菜单 ⇒ hasMenu=true */
    action4 = XAction_create();
    XQ_REQUIRE(action4 != NULL);
    XAction_setText_2(action4, "又带菜单");
    XAction_setMenu(action4, menu);
    XToolButton_setDefaultAction(button, action4);
    XQ_EQ_I64(XToolButton_popupMode(button),
              XToolButtonPopupMode_DelayedPopup);

    /* 解除关联：提示族与文本一起清空（动作镜像为覆盖语义）。 */
    XToolButton_setDefaultAction(button, NULL);
    XQ_EQ_STR(xtb_text(button), "");
    XQ_CHECK(XWidget_toolTip((XWidget*)button) == NULL);

    XToolButton_setMenu(button, NULL);
    XClassDelete((XClass*)action4);
    XClassDelete((XClass*)action3);
    XClassDelete((XClass*)action2);
    XClassDelete((XClass*)action);
    XClassDelete((XClass*)menu2);
    XClassDelete((XClass*)menu);
    XClassDelete((XClass*)host); /* button 随父释放。 */
}

/* ==================== ⑥ 任意动作 triggered 转发（矩阵 2536） ==========
 * Qt 6.8 QToolButton::actionEvent（qtoolbutton.cpp:430-445）在 ActionAdded
 * 时对**每个**加入按钮的动作连接 QAction::triggered，
 * QToolButtonPrivate::onActionTriggered（qtoolbutton.cpp:486-491）再发
 * QToolButton::triggered(action)。本机 Qt 6.8 探针实测：addAction(extra)
 * 后 extra.trigger() 发出 QToolButton::triggered(&extra)。
 * 旧口径「只转发默认动作」由本用例迁移（XToolButton.c 原
 * toolbutton_actionTriggeredSlot 只看 m_defaultAction）。
 */
XQ_TEST(XToolButton, forwardsTriggeredForAnyActionInList)
{
    XWidget* host = XWidget_create(NULL, 0);
    XToolButton* button;
    XAction* defaultAction;
    XAction* extra;
    XAction* removedDefault;

    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 240, 160);
    button = XToolButton_create(host, 0);
    XQ_REQUIRE(button != NULL);
    XWidget_setGeometry((XWidget*)button, 0, 0, 80, 24);
    defaultAction = XAction_create();
    extra = XAction_create();
    removedDefault = XAction_create();
    XQ_REQUIRE(defaultAction != NULL && extra != NULL &&
               removedDefault != NULL);
    XAction_setText_2(defaultAction, "默认");
    XAction_setText_2(extra, "附加");
    XAction_setText_2(removedDefault, "待移除默认");
    xtb_hook(button, NULL);

    /* setDefaultAction 把默认动作加入按钮动作列表
     * （qtoolbutton.cpp:923-924 `if (!actions().contains(action)) addAction`）。 */
    XToolButton_setDefaultAction(button, defaultAction);
    XQ_CHECK_MSG(xtb_hasAction(button, defaultAction),
                 "setDefaultAction 把动作放进 XWidget_actions");

    /* 非默认动作同样转发：ACTION_ADDED 时为任意动作连 triggered。 */
    XWidget_addAction((XWidget*)button, extra);
    XQ_CHECK(xtb_hasAction(button, extra));
    xtb_reset();
    XAction_trigger(extra);
    XQ_EQ_I64(g_xtbTriggered, 1);
    XQ_CHECK(g_xtbLastAction == extra);

    /* 默认动作触发仍 +1（不因新增动作被顶掉）。 */
    xtb_reset();
    XAction_trigger(defaultAction);
    XQ_EQ_I64(g_xtbTriggered, 1);
    XQ_CHECK(g_xtbLastAction == defaultAction);

    /* removeAction 后旧连接必须断开：触发不再轮到。 */
    XWidget_removeAction((XWidget*)button, extra);
    XQ_CHECK(!xtb_hasAction(button, extra));
    xtb_reset();
    XAction_trigger(extra);
    XQ_EQ_I64(g_xtbTriggered, 0);
    XQ_CHECK(g_xtbLastAction == NULL);

    /* 重插后仅 +1（Unique 去重锁：不得残留双连接）。 */
    XWidget_addAction((XWidget*)button, extra);
    xtb_reset();
    XAction_trigger(extra);
    XQ_EQ_I64(g_xtbTriggered, 1);
    XQ_CHECK(g_xtbLastAction == extra);
    xtb_reset();
    XAction_trigger(extra);
    XQ_EQ_I64(g_xtbTriggered, 1);

    /* 默认动作被移除 ⇒ defaultAction 置空、连接断开（qtoolbutton.cpp:
     * 437-443 `if (d->defaultAction == action) d->defaultAction = nullptr;
     * action->disconnect(this);`）。 */
    XToolButton_setDefaultAction(button, removedDefault);
    XQ_CHECK(XToolButton_defaultAction(button) == removedDefault);
    XWidget_removeAction((XWidget*)button, removedDefault);
    XQ_CHECK_MSG(XToolButton_defaultAction(button) == NULL,
                 "默认动作被移除 ⇒ defaultAction 置空");
    xtb_reset();
    XAction_trigger(removedDefault);
    XQ_EQ_I64(g_xtbTriggered, 0);

    XClassDelete((XClass*)removedDefault);
    XClassDelete((XClass*)extra);
    XClassDelete((XClass*)defaultAction);
    XClassDelete((XClass*)host);
}

/* ==================== ⑦ 动作字体属性（QAction::font / fontSet） ==========
 * Qt 6.8 依据：
 *   - `Q_PROPERTY(QFont font READ font WRITE setFont NOTIFY changed)`
 *     （qaction.h:44）、`void setFont(const QFont &font); QFont font() const;`
 *     （qaction.h:160-161）；
 *   - `QAction::setFont`：`if (d->font == font) return;` **先于**
 *     `d->fontSet = true;`，随后 `sendDataChanged()`（qaction.cpp:426-435）；
 *   - `QAction::font` 返回 `d->font` 值拷贝（qaction.cpp:437-441）；
 *   - `fontSet` 是私有位（qaction_p.h:82），QToolButton 据此决定镜像
 *     （qtoolbutton.cpp:952-953）⇒ 本库以 XAction_isFontSet 公开同一判据。
 */
XQ_TEST(XAction, fontPropertySemantics)
{
    XAction* action = XAction_create();
    XAction* copy;
    XAction* moved;
    XFont def;
    XFont probe;
    XFont got;
    XFont zero;

    XQ_REQUIRE(action != NULL);
    XObject_connect((XObject*)action, XSignal(XAction_changed_signal),
                      (XObject*)action, xtb_actionChangedSlot,
                      XConnectionType_Direct);
    xtb_reset();

    /* 缺省：未显式设置；font() 与缺省构造字体等价（qaction.cpp:422
     * 「By default, this property contains the application's default font」）。 */
    XQ_CHECK_MSG(!XAction_isFontSet(action), "新动作 fontSet 为 false");
    XFont_init(&def);
    got = XAction_font(action);
    XQ_CHECK_MSG(XFont_equals(&got, &def), "未 setFont 时 font() 是缺省构造");
    XClassDeinit((XClass*)&got);
    XClassDeinit((XClass*)&def);

    /* 同值早退（Qt 怪癖）：传入与当前值相同的字体 ⇒ **不置** fontSet、
     * 不发 changed——因为 qaction.cpp:429-430 的早退在 `fontSet = true`
     * 之前。此前实现若先置显式位再比较，工具栏按钮会被「缺省字体的
     * 动作」无意义地覆盖一次。 */
    XFont_init(&probe);
    XAction_setFont(action, &probe);
    XQ_CHECK_MSG(!XAction_isFontSet(action), "同值 setFont 不置 fontSet");
    XQ_EQ_I64(g_xtbActionChanged, 0);

    /* 真正变化：置 fontSet + 恰一次 changed + font() 反映新值。 */
    XFont_setFamily(&probe, "XTbActionFontFamily");
    XFont_setPointSize(&probe, 33);
    XAction_setFont(action, &probe);
    XQ_CHECK_MSG(XAction_isFontSet(action), "变化后 fontSet 置位");
    XQ_EQ_I64(g_xtbActionChanged, 1);
    got = XAction_font(action);
    XQ_EQ_STR(XFont_family(&got), "XTbActionFontFamily");
    XQ_EQ_I64(XFont_pointSize(&got), 33);
    /* 深拷贝契约（同 XWidget_font）：改副本不得回写动作。 */
    XFont_setPointSize(&got, 7);
    XClassDeinit((XClass*)&got);
    got = XAction_font(action);
    XQ_EQ_I64(XFont_pointSize(&got), 33);
    XClassDeinit((XClass*)&got);

    /* 再设同值：早退，changed 不再涨，fontSet 保持。 */
    XAction_setFont(action, &probe);
    XQ_EQ_I64(g_xtbActionChanged, 1);
    XQ_CHECK(XAction_isFontSet(action));
    /* NULL 入口防御性早退（Qt 无此重载；本库 const XFont* 形态需要）。 */
    XAction_setFont(action, NULL);
    XQ_EQ_I64(g_xtbActionChanged, 1);

    /* 拷贝：字体与显式位都属属性值域（XAction_create_copy）。 */
    copy = XAction_create_copy(action);
    XQ_REQUIRE(copy != NULL);
    XQ_CHECK_MSG(XAction_isFontSet(copy), "拷贝保留 fontSet");
    got = XAction_font(copy);
    XQ_EQ_STR(XFont_family(&got), "XTbActionFontFamily");
    XQ_EQ_I64(XFont_pointSize(&got), 33);
    XClassDeinit((XClass*)&got);

    /* 移动：资源转移，源复位为缺省字体且 fontSet 清位。 */
    moved = XAction_create_move(action);
    XQ_REQUIRE(moved != NULL);
    XQ_CHECK(XAction_isFontSet(moved));
    XQ_CHECK_MSG(!XAction_isFontSet(action), "移动后源 fontSet 复位");
    got = XAction_font(moved);
    XQ_EQ_STR(XFont_family(&got), "XTbActionFontFamily");
    XQ_EQ_I64(XFont_pointSize(&got), 33);
    XClassDeinit((XClass*)&got);
    XFont_init(&zero);
    got = XAction_font(action);
    XQ_CHECK_MSG(XFont_equals(&got, &zero), "移动后源字体复位为缺省");
    XClassDeinit((XClass*)&got);
    XClassDeinit((XClass*)&zero);

    XClassDeinit((XClass*)&probe);
    XClassDelete((XClass*)moved);
    XClassDelete((XClass*)copy);
    XClassDelete((XClass*)action); /* create_move 不释放源，调用方拥有。 */
}

/* ==================== ⑧ 默认动作字体镜像（QToolButton::setDefaultAction） ==
 * Qt 6.8 依据（qtoolbutton.cpp:952-953）：
 *   `if (action->d_func()->fontSet)`
 *   `    setFont(action->font());`
 * ——① 动作**显式** setFont 过 ⇒ 按钮字体跟随；
 *    ② 动作没有 font（fontSet=false）⇒ **不动**按钮自有字体（Qt 没有
 *       「恢复缺省字体」分支）；
 *    ③ 解除默认动作（setDefaultAction(nullptr)）在 `if (!action) return;`
 *       处提前返回，字体同样不动；
 *    ④ 动作后设 setFont 也生效：QAction::setFont 发 changed ⇒
 *       ActionChanged ⇒ Qt 重跑 setDefaultAction（qtoolbutton.cpp:435-437），
 *       本库对应 toolbutton_actionChangedSlot 重调镜像函数。
 */
XQ_TEST(XToolButton, defaultActionFontMirror)
{
    XWidget* host = XWidget_create(NULL, 0);
    XToolButton* button;
    XAction* noFont;
    XAction* withFont;
    XAction* anotherNoFont;
    XFont own;
    XFont actionFont;
    XFont secondFont;
    XFont got;

    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 240, 160);
    button = XToolButton_create(host, 0);
    XQ_REQUIRE(button != NULL);
    XWidget_setGeometry((XWidget*)button, 0, 0, 96, 32);

    /* 按钮自有字体（动作无 font 时必须原样保留）。 */
    XFont_init(&own);
    XFont_setFamily(&own, "XTbOwnFontFamily");
    XFont_setPointSize(&own, 11);
    XWidget_setFont((XWidget*)button, &own);

    /* ① 动作**无** font ⇒ 不覆盖按钮自有字体。 */
    noFont = XAction_create();
    XQ_REQUIRE(noFont != NULL);
    XAction_setText_2(noFont, "无字体动作");
    XQ_CHECK(!XAction_isFontSet(noFont));
    XToolButton_setDefaultAction(button, noFont);
    got = XWidget_font((const XWidget*)button);
    XQ_CHECK_MSG(XFont_equals(&got, &own),
                 "动作无 font 时按钮自有字体不被覆盖");
    XQ_EQ_STR(XFont_family(&got), "XTbOwnFontFamily");
    XQ_EQ_I64(XFont_pointSize(&got), 11);
    XClassDeinit((XClass*)&got);

    /* ② 绑定后再给动作 setFont ⇒ changed 重镜像，按钮字体跟随。 */
    XFont_init(&actionFont);
    XFont_setFamily(&actionFont, "XTbActionFontFamily");
    XFont_setPointSize(&actionFont, 33);
    XAction_setFont(noFont, &actionFont);
    got = XWidget_font((const XWidget*)button);
    XQ_CHECK_MSG(XFont_equals(&got, &actionFont),
                 "动作 setFont 的 changed 触发重镜像");
    XQ_EQ_STR(XFont_family(&got), "XTbActionFontFamily");
    XQ_EQ_I64(XFont_pointSize(&got), 33);
    XClassDeinit((XClass*)&got);

    /* ③ 动作**先**设字体再 setDefaultAction ⇒ 立即镜像
     *    （qtoolbutton.cpp:952 的同步 setFont）。 */
    withFont = XAction_create();
    XQ_REQUIRE(withFont != NULL);
    XAction_setText_2(withFont, "带字体动作");
    XFont_init(&secondFont);
    XFont_setFamily(&secondFont, "XTbSecondFontFamily");
    XFont_setPointSize(&secondFont, 22);
    XAction_setFont(withFont, &secondFont);
    XQ_CHECK(XAction_isFontSet(withFont));
    XToolButton_setDefaultAction(button, withFont);
    got = XWidget_font((const XWidget*)button);
    XQ_CHECK_MSG(XFont_equals(&got, &secondFont),
                 "setDefaultAction 同步镜像动作字体");
    XQ_EQ_STR(XFont_family(&got), "XTbSecondFontFamily");
    XQ_EQ_I64(XFont_pointSize(&got), 22);
    XClassDeinit((XClass*)&got);

    /* ④ 换成**无** font 的另一个动作 ⇒ 字体保持现状（不回落、不清空）。 */
    anotherNoFont = XAction_create();
    XQ_REQUIRE(anotherNoFont != NULL);
    XAction_setText_2(anotherNoFont, "又一个无字体动作");
    XToolButton_setDefaultAction(button, anotherNoFont);
    got = XWidget_font((const XWidget*)button);
    XQ_CHECK_MSG(XFont_equals(&got, &secondFont),
                 "换成无 font 的动作不覆盖/不重置按钮字体");
    XClassDeinit((XClass*)&got);

    /* ⑤ 解除默认动作 ⇒ 字体仍不变（Qt `if (!action) return;`）。 */
    XToolButton_setDefaultAction(button, NULL);
    XQ_CHECK(XToolButton_defaultAction(button) == NULL);
    got = XWidget_font((const XWidget*)button);
    XQ_CHECK_MSG(XFont_equals(&got, &secondFont),
                 "解除默认动作不重置按钮字体");
    XClassDeinit((XClass*)&got);

    XClassDeinit((XClass*)&own);
    XClassDeinit((XClass*)&actionFont);
    XClassDeinit((XClass*)&secondFont);
    XClassDelete((XClass*)anotherNoFont);
    XClassDelete((XClass*)withFont);
    XClassDelete((XClass*)noFont);
    XClassDelete((XClass*)host); /* button 随父释放。 */
}

/* ============ showMenu：禁用直调仍弹出（Qt 不判 isEnabled） ============ */

static XMenu* g_xtbShowMenuProbe;
static XToolButton* g_xtbShowMenuButton;
static int g_xtbShowMenuSawPopup;
static int g_xtbShowMenuSawDown;

/** @brief exec 阻塞期内观测弹层/down，再投 Escape 关闭菜单。
 *  @details showMenu 走阻塞 XMenu_exec_2（qtoolbutton.cpp:659-661
 *           「does not return until the popup menu has been closed」）；
 *           本槽由**周期**定时器在嵌套事件循环里反复触发：弹层尚未建立
 *           （popup 前奏段可能的早拍）直接返回等下一拍；建立后先记录
 *           「弹层已开且 down 已置位」，再合成 Escape（VXMenu_keyPressEvent
 *           的 Escape 分支 → xmenu_close：清 m_popupActive +
 *           aboutToHide→down 复位）。 */
static void xtb_escapeShowMenuSlot(XObject* receiver, XVarList* args)
{
    XKeyEvent key;
    (void)receiver;
    (void)args;
    if (!g_xtbShowMenuProbe) return;
    /* 早拍守卫：popup 完成前 m_popupActive 仍为 false，此时投 Escape
       无意义（且单次定时器会把唯一机会浪费掉）⇒ 等下一拍。 */
    if (!g_xtbShowMenuProbe->m_popupActive)
        return;
    g_xtbShowMenuSawPopup = 1;
    g_xtbShowMenuSawDown =
        XAbstractButton_isDown((XAbstractButton*)g_xtbShowMenuButton) ? 1 : 0;
    XKeyEvent_init(&key, XEVENT_TYPE_KEY_PRESS, XKey_Escape, 0);
    XCoreApplication_sendEvent((XObject*)g_xtbShowMenuProbe, (XEvent*)&key);
}

/**
 * @brief 禁用按钮编程直调 showMenu ⇒ 仍弹出（Qt 不判 isEnabled）。
 * @details Qt QToolButton::showMenu（qtoolbutton.cpp:657-673）只判
 *          `!d->hasMenu()`（复位 menuButtonDown 后返回）与 `d->menuButtonDown`
 *          防重入——**不判 isEnabled**；禁用挡的是用户输入路径
 *          （onButtonPressed 不发射），编程直调照常置 down + 弹出。
 *          旧实现在 hasMenu 之后多一条 `if (!XWidget_isEnabled(self))
 *          return;` ⇒ 本用例「弹层已开 + down 已置位」两条观测在旧实现下
 *          恒为 0（showMenu 立即返回、定时器没机会跑）⇒ 必红。
 *          关闭后 down 经 aboutToHide 复位链归位（同
 *          XPushButton.showMenuOnDisabledButtonStillPops 的收尾口径）。
 */
XQ_TEST(XToolButton, showMenuOnDisabledButtonStillPops)
{
    XWidget* host = XWidget_create(NULL, 0);
    XToolButton* button;
    XMenu* menu;
    XAction* act;
    XTimer* timer;

    XQ_REQUIRE(host != NULL);
    button = XToolButton_create(host, 0);
    XQ_REQUIRE(button != NULL);
    menu = XMenu_create();
    XQ_REQUIRE(menu != NULL);
    act = XMenu_addAction_2(menu, "打开");
    XQ_REQUIRE(act != NULL);
    XToolButton_setMenu(button, menu);

    XWidget_setEnabled((XWidget*)button, false);
    XQ_CHECK(!XWidget_isEnabled((XWidget*)button));
    XQ_CHECK(!XAbstractButton_isDown((XAbstractButton*)button));
    XQ_CHECK(!menu->m_popupActive);

    g_xtbShowMenuProbe = menu;
    g_xtbShowMenuButton = button;
    g_xtbShowMenuSawPopup = 0;
    g_xtbShowMenuSawDown = 0;
    timer = XTimer_create();
    XQ_REQUIRE(timer != NULL);
    /* 周期定时器（不是单次）：popup 前奏段的早拍直接跳过，
       直到弹层建立后由同一槽投 Escape（见槽注释）。 */
    XTimer_setSingleShot(timer, false);
    XTimer_setAutoDelete(timer, false);
    XTimer_setInterval(timer, 10);
    XTimer_callOnTimeout1(timer, (XObject*)host, xtb_escapeShowMenuSlot,
                          XConnectionType_Direct);
    XTimer_start_base(timer);

    /* 禁用 + 编程直调：阻塞到定时器投 Escape 关闭菜单。旧 isEnabled
       早退时本调用立即返回、定时器不触发 ⇒ 下面两条观测为 0。 */
    XToolButton_showMenu(button);

    XQ_CHECK_MSG(g_xtbShowMenuSawPopup,
                 "disabled button showMenu must pop the menu");
    XQ_CHECK_MSG(g_xtbShowMenuSawDown,
                 "showMenu must set down regardless of enabled");
    XQ_CHECK_MSG(!menu->m_popupActive,
                 "escape must close the menu (exec returned)");
    XQ_CHECK_MSG(!XAbstractButton_isDown((XAbstractButton*)button),
                 "aboutToHide must reset down");

    g_xtbShowMenuProbe = NULL;
    g_xtbShowMenuButton = NULL;
    XTimer_stop_base(timer);
    XClassDelete((XClass*)timer);
    XClassDelete((XClass*)menu);
    XClassDelete((XClass*)host);
}

#endif /* XGUI_ON && XWIDGET_ON && XABSTRACTBUTTON_ON && XTOOLBUTTON_ON */

/**
 * @brief 菜单先销毁 ⇒ 借用指针自摘（= Qt 的 QPointer<QAction> 语义）。
 * @details Qt 以 `QPointer<QAction> menuAction;`（qtoolbutton.cpp:53）持有
 *          菜单动作 ⇒ 菜单先销毁时指针**自动置空**。X 侧原为裸借用指针且
 *          无自摘 ⇒ 菜单销毁后 `menu()` 返**悬垂指针**，而弹层路径
 *          （showMenu / 尺寸测算）会解引用它 ⇒ 用-after-free。
 * @note 〔2026-11-21 主线程 Qt 对齐〕新增 `toolbutton_menuDestroyedSlot` +
 *       `XToolButton_setMenu` 的 destroyed 连接后，本用例锁住该语义。
 */
XQ_TEST(XToolButton, menuDestroyedSelfClears)
{
    XWidget* host = XWidget_create(NULL, 0);
    XToolButton* button;
    XMenu* menu;

    XQ_REQUIRE(host != NULL);
    button = XToolButton_create(host, 0);
    XQ_REQUIRE(button != NULL);
    menu = XMenu_create();
    XQ_REQUIRE(menu != NULL);
    XToolButton_setMenu(button, menu);
    XQ_CHECK(XToolButton_menu(button) == menu);
    /* 菜单先销毁 ⇒ 借用指针必须自摘（Qt QPointer 语义）。 */
    XClassDelete((XClass*)menu);
    XQ_CHECK(XToolButton_menu(button) == NULL);
    XClassDelete((XClass*)host);
}
