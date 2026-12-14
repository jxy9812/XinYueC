/**
 * @file       XShortcutAlignTest.c
 * @brief      XShortcut × Qt 6.8 QShortcut 对齐契约测试。
 * @details    对齐依据：/opt/Qt/6.8.3/gcc_64/include/QtGui/qshortcut.h
 *             与本机 Qt 6.8.3 源码
 *             /home/xinyue/Qt-src/6.8.3/Src/qtbase/src/gui/kernel/qshortcut.cpp、
 *             qshortcutmap.cpp。
 *             关键语义：
 *             - 构造默认 enabled=true、autoRepeat=true、context=WindowShortcut、
 *               空序列（qshortcut.cpp:333-360、418-470）；
 *             - setKey 的 key 相等即替换序列；匹配由 QShortcutMap 统一管理，
 *               只有 **enabled** 的条目参与（qshortcutmap.cpp:373
 *               `(*it).enabled`）；
 *             - 同键同上下文多命中 ⇒ 派发 activatedAmbiguously 而非
 *               activated（QShortcutMap::dispatch）；
 *             - **ShortcutContext 全量门控（2026-11-28 shortcut-context 波次）**：
 *               无父级 QShortcut 告警且不注册（qshortcut.cpp:122-128）；
 *               顶层窗口未实现（从未 show）的宿主不再构造期预登记冒充可达
 *               （correctWidgetContext 的 visible/活动窗闸恒 false）；
 *               Application 走模态遮挡判定 tryModalHelper（:125-126）；
 *               Window 走 Tool/Popup 活动窗父窗回退（:138-168，Popup 分支
 *               要求活动窗带焦点代理）；
 *               Widget/WidgetWithChildren 焦点口径同 :128-136；
 *               父级非控件（裸 XObject）按 simpleContextMatcher 的
 *               qobject_cast 失败形态不可达（qshortcut.cpp:99-115，
 *               2026-11-29 收紧）；
 *             - 助记键按钮/标签以 owner 控件为 parent 登记（对齐 Qt
 *               QWidget::grabShortcut(owner)），不是无父级宽松口径；
 *             - What's This 模式内激活 ⇒ 先走 handleWhatsThis 显示文本，
 *               且**不发** activated/activatedAmbiguously
 *               （qshortcut_widgets.cpp:312-321、qshortcut.cpp:566-574）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON

#include "XShortcut.h"
#include "XWidget.h"
#include "XObject.h"
#include "XString.h"
#include "XVarList.h"
#include "XClass.h"
#include "XEvent.h"           /* XKeyEvent_init/setAutoRepeat（P3-33 事件形）。 */
#include "XCoreApplication.h" /* sendEvent：把按键投给桥接窗口走派发。 */
#include "XGuiApplication.h"  /* focusWindow：控件级闸的「活动窗口」事实源。 */
#include "XApplication.h"     /* activeWindow/activePopupWidget/焦点控件登记。 */
#include "XMessageHandler.h"  /* 无父级 QShortcut 的 qWarning 捕获。 */
#include "XWidget_Protected.h"/* setApplicationModalWidget 模态登记注入。 */
#include "XAbstractButton.h"  /* 助记键按钮的 owner-parent 登记锁。 */
#include "XLabel.h"           /* 标签 buddy 助记键的 owner-parent 登记锁。 */
#include "XWhatsThis.h"       /* handleWhatsThis 消费端（qshortcut_widgets.cpp）。 */
#include <stdio.h>            /* snprintf：告警文本捕获。 */
#include <string.h>           /* strstr：告警文本断言。 */

/** @brief activated / activatedAmbiguously 计数。 */
static int g_scActivated;
static int g_scAmbiguous;

static void sc_activatedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_scActivated;
}

static void sc_ambiguousSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_scAmbiguous;
}

static void sc_reset(void)
{
    g_scActivated = 0;
    g_scAmbiguous = 0;
}

static void sc_connectAll(XShortcut* shortcut)
{
    XObject_connect((XObject*)shortcut,
                      (size_t)XShortcut_activated_signal(NULL),
                      (XObject*)shortcut, sc_activatedSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)shortcut,
                      (size_t)XShortcut_activatedAmbiguously_signal(NULL),
                      (XObject*)shortcut, sc_ambiguousSlot,
                      XConnectionType_Direct);
}

/**
 * @brief 造一个满足 Qt 6.8 上下文闸的宿主：已 show（visible + 原生窗口句柄）
 *        并已 activate（活动窗口）。
 * @details 本波翻正后未实现的顶层窗口不再「构造期预登记冒充可达」
 *         （correctWidgetContext 的 visible=false / 无活动窗闸恒 false），
 *         故所有依赖 match/activate 的用例必须显式给出 live 宿主。X 的
 *         XWidget_show 不请求激活（showFullScreen 例外），激活位只由
 *         XWidget_activateWindow→XWindow_requestActivate 置位。
 */
static XWidget* sc_liveHost(void)
{
    XWidget* w = XWidget_create(NULL, 0);
    if (!w) return NULL;
    XWidget_resize(w, 200, 120);
    XWidget_show(w);
    XWidget_activateWindow(w);
    return w;
}

/* ==================== ① 默认值 + 注册表 + 启用位 ==================== */

XQ_TEST(XShortcut, defaultsRegistryAndEnabled)
{
    XWidget* host = sc_liveHost();
    XShortcut* shortcut;

    XQ_REQUIRE(host != NULL);
    shortcut = XShortcut_create_2((int)XKey_F5, (XObject*)host);
    XQ_REQUIRE(shortcut != NULL);

    /* 构造默认（qshortcut.cpp:333-360、418-470）。 */
    XQ_EQ_I64(XShortcut_key(shortcut), (int)XKey_F5);
    XQ_CHECK(XShortcut_isEnabled(shortcut));
    XQ_CHECK(XShortcut_autoRepeat(shortcut));
    XQ_EQ_I64((int)XShortcut_context(shortcut),
              (int)XShortcutContext_WindowShortcut);
    XQ_CHECK(XShortcut_whatsThis(shortcut) == NULL);

    /* create 即进全局注册表（module 静态 XVector），match 可命中。 */
    XQ_CHECK(XShortcut_match((int)XKey_F5,
                             XShortcutContext_WindowShortcut, host) ==
             shortcut);
    XQ_CHECK(XShortcut_match((int)XKey_F7,
                             XShortcutContext_WindowShortcut, host) == NULL);

    /* 禁用：不再参与匹配（qshortcutmap.cpp:373 的 enabled 位）。 */
    XShortcut_setEnabled(shortcut, false);
    XQ_CHECK(!XShortcut_isEnabled(shortcut));
    XQ_CHECK(XShortcut_match((int)XKey_F5,
                             XShortcutContext_WindowShortcut, host) == NULL);
    XShortcut_setEnabled(shortcut, true);
    XQ_CHECK(XShortcut_match((int)XKey_F5,
                             XShortcutContext_WindowShortcut, host) ==
             shortcut);

    /* 换键往返（新键不与其他用例的按键冲突）。 */
    XShortcut_setKey(shortcut, (int)XKey_F7);
    XQ_EQ_I64(XShortcut_key(shortcut), (int)XKey_F7);
    XQ_CHECK(XShortcut_match((int)XKey_F5,
                             XShortcutContext_WindowShortcut, host) == NULL);

    /* 多序列（对标 Qt 6 QShortcut::keys()/setKeys()，gaps 208）：
     * 任一备选序列命中即匹配；key() 取首条，setKey 等价 setKeys 单条。 */
    {
        int keys[2];
        keys[0] = (int)XKey_F5;
        keys[1] = (int)XKey_F6;
        XShortcut_setKeys(shortcut, keys, 2);
        XQ_EQ_I64(XShortcut_keyCount(shortcut), 2);
        XQ_EQ_I64(XShortcut_keyAt(shortcut, 0), (int)XKey_F5);
        XQ_EQ_I64(XShortcut_keyAt(shortcut, 1), (int)XKey_F6);
        XQ_EQ_I64(XShortcut_key(shortcut), (int)XKey_F5); /* keys().value(0) */
        XQ_EQ_I64(XShortcut_keyAt(shortcut, 2), 0);       /* 越界 */
        XQ_EQ_I64(XShortcut_keyAt(shortcut, -1), 0);
        XQ_CHECK(XShortcut_match((int)XKey_F5,
                                 XShortcutContext_WindowShortcut, host) ==
                 shortcut);
        XQ_CHECK(XShortcut_match((int)XKey_F6,
                                 XShortcutContext_WindowShortcut, host) ==
                 shortcut);
        XQ_CHECK(XShortcut_match((int)XKey_F7,
                                 XShortcutContext_WindowShortcut, host) ==
                 NULL);
        /* setKey 是单序列替换（清空其它备选）。 */
        XShortcut_setKey(shortcut, (int)XKey_F7);
        XQ_EQ_I64(XShortcut_keyCount(shortcut), 1);
        XQ_EQ_I64(XShortcut_keyAt(shortcut, 0), (int)XKey_F7);
        /* setKeys(NULL,0) 清空 → 不再命中。 */
        XShortcut_setKeys(shortcut, NULL, 0);
        XQ_EQ_I64(XShortcut_keyCount(shortcut), 0);
        XQ_CHECK(XShortcut_match((int)XKey_F7,
                                 XShortcutContext_WindowShortcut, host) ==
                 NULL);
        XShortcut_setKey(shortcut, (int)XKey_F7);
    }

    /* context / autoRepeat 往返。 */
    XShortcut_setContext(shortcut, XShortcutContext_ApplicationShortcut);
    XQ_EQ_I64((int)XShortcut_context(shortcut),
              (int)XShortcutContext_ApplicationShortcut);
    XQ_CHECK(XShortcut_match((int)XKey_F7,
                             XShortcutContext_ApplicationShortcut,
                             NULL) == shortcut); /* 应用级不依赖焦点 */
    XShortcut_setContext(shortcut, XShortcutContext_WidgetShortcut);
    XQ_CHECK(XShortcut_match((int)XKey_F7, XShortcutContext_WidgetShortcut,
                             host) == shortcut);
    XQ_CHECK(XShortcut_match((int)XKey_F7, XShortcutContext_WidgetShortcut,
                             NULL) == NULL);
    XShortcut_setAutoRepeat(shortcut, false);
    XQ_CHECK(!XShortcut_autoRepeat(shortcut));
    XShortcut_setAutoRepeat(shortcut, true);
    XQ_CHECK(XShortcut_autoRepeat(shortcut));

    /* whatsThis：拷贝创建、深拷贝读取（借用/拷贝所有权契约）。 */
    XShortcut_setWhatsThis_2(shortcut, "帮助文本");
    {
        XString* text = XShortcut_whatsThis(shortcut);
        XQ_REQUIRE(text != NULL);
        XQ_EQ_STR(XString_toUtf8(text), "帮助文本");
        XClassDelete((XClass*)text);
    }
    XShortcut_setWhatsThis(shortcut, NULL);
    XQ_CHECK(XShortcut_whatsThis(shortcut) == NULL);

    /* 对象释放即注销注册表。 */
    XClassDelete((XClass*)shortcut);
    XQ_CHECK(XShortcut_match((int)XKey_F7, XShortcutContext_WidgetShortcut,
                             host) == NULL);
    XClassDelete((XClass*)host);
}

/* ==================== ② 激活：启用闸 + 歧义派发 ==================== */

XQ_TEST(XShortcut, activationAndAmbiguity)
{
    XWidget* host = sc_liveHost();
    XShortcut* s1;
    XShortcut* s2;

    XQ_REQUIRE(host != NULL);
    s1 = XShortcut_create_2((int)XKey_F7, (XObject*)host);
    XQ_REQUIRE(s1 != NULL);
    XShortcut_setContext(s1, XShortcutContext_WidgetShortcut);
    sc_reset();
    sc_connectAll(s1);

    /* 禁用的快捷键不发射任何信号（QShortcutMap 的 enabled 过滤；
       旧实现会误发 activated）。 */
    XShortcut_setEnabled(s1, false);
    XShortcut_activate(s1);
    XQ_EQ_I64(g_scActivated, 0);
    XQ_EQ_I64(g_scAmbiguous, 0);

    /* 启用且无歧义 ⇒ activated。 */
    XShortcut_setEnabled(s1, true);
    XShortcut_activate(s1);
    XQ_EQ_I64(g_scActivated, 1);
    XQ_EQ_I64(g_scAmbiguous, 0);

    /* 同键同上下文双命中 ⇒ 两者都收 activatedAmbiguously、都不收
       activated（Qt 歧义派发）。 */
    s2 = XShortcut_create_2((int)XKey_F7, (XObject*)host);
    XQ_REQUIRE(s2 != NULL);
    XShortcut_setContext(s2, XShortcutContext_WidgetShortcut);
    sc_connectAll(s2);
    sc_reset();
    XShortcut_activate(s1);
    XQ_EQ_I64(g_scActivated, 0);
    XQ_EQ_I64(g_scAmbiguous, 2);

    /* 移除其一后歧义消解。 */
    XClassDelete((XClass*)s2);
    sc_reset();
    XShortcut_activate(s1);
    XQ_EQ_I64(g_scActivated, 1);
    XQ_EQ_I64(g_scAmbiguous, 0);

    /* 手动注册/注销往返（头文件公开入口）。 */
    XShortcut_unregister(s1);
    XQ_CHECK(XShortcut_match((int)XKey_F7,
                             XShortcutContext_WidgetShortcut, host) == NULL);
    XShortcut_register(s1);
    XQ_CHECK(XShortcut_match((int)XKey_F7,
                             XShortcutContext_WidgetShortcut, host) == s1);

    XClassDelete((XClass*)s1);
    XClassDelete((XClass*)host);
}

/* ==================== ③ autoRepeat 守卫（P3-33/P3-34） ==================== */

/**
 * @brief 自动重复键对 autoRepeat=false 的快捷键**不激活**；true（缺省）
 *        时照常激活；非重复键不受影响。
 * @details 对齐 Qt QShortcutMap::tryShortcut（qshortcutmap.cpp:588-591）：
 *              // Don't trigger shortcut if we're autorepeating and the
 *              // shortcut is grabbed with not accepting autorepeats.
 *              if (!next || (e->isAutoRepeat() && !next->autorepeat))
 *                  return;
 *          X 的派发点在 XWidget_dispatchKeyEvent（KEY_PRESS）：命中快捷键
 *          且「事件 autoRepeat && !快捷键 autoRepeat」⇒ 跳过激活，按键
 *          继续走下方焦点控件投递（Qt 那个 return 也只放弃快捷键激活，
 *          QKeyEvent 照常发给控件）。事件形 XKeyEvent::m_autoRepeat 由
 *          平台后端端到端携带（XKeyEvent_setAutoRepeat），无需新事件。
 *          【P3-33 2026-11-11】此前 XShortcut_autoRepeat 仅存位、零消费；
 *          P3-34 的 getter 随之获得真实语义。
 * @note    按键必须经**桥接窗口**投递（XWidget_nativeWindow(top)）：
 *          快捷键表只在 VXWidgetWindow_event → XWidget_dispatchKeyEvent
 *          这一段参与，直投控件（XObject_event_base）不经过它。
 *          上下文用 ApplicationShortcut，不依赖焦点控件；键码用 F9（本
 *          测试套其它用例未占用，避免注册表残留造成的歧义派发）。
 */
XQ_TEST(XShortcut, autoRepeatGuard)
{
    XWidget* top = XWidget_create(NULL, 0);
    XShortcut* shortcut = NULL;
    XKeyEvent key;
    XQ_REQUIRE(top != NULL);
    XWidget_resize(top, 200, 120);
    XWidget_show(top); /* 惰性建桥接窗（内存对象；无平台后端时仅存储）。 */
    XWidget_activateWindow(top); /* Qt 6.8 闸要求活动窗（本波严格化）。 */
    XQ_REQUIRE(XWidget_nativeWindow(top) != NULL);

    shortcut = XShortcut_create_2((int)XKey_F9, (XObject*)top);
    XQ_REQUIRE(shortcut != NULL);
    XShortcut_setContext(shortcut, XShortcutContext_ApplicationShortcut);
    sc_connectAll(shortcut);
    sc_reset();

    /* ① 缺省 autoRepeat=true：自动重复键照常激活（P3-34 getter 读真值）。 */
    XQ_CHECK(XShortcut_autoRepeat(shortcut));
    XKeyEvent_init(&key, XEVENT_TYPE_KEY_PRESS, (int)XKey_F9, 0);
    XKeyEvent_setAutoRepeat(&key, true);
    XCoreApplication_sendEvent((XObject*)XWidget_nativeWindow(top),
                               (XEvent*)&key);
    XQ_EQ_I64(g_scActivated, 1);
    XClassDeinit((XClass*)&key);

    /* ② autoRepeat=false：自动重复键不激活（计数不再增长）。 */
    XShortcut_setAutoRepeat(shortcut, false);
    XQ_CHECK(!XShortcut_autoRepeat(shortcut));
    XKeyEvent_init(&key, XEVENT_TYPE_KEY_PRESS, (int)XKey_F9, 0);
    XKeyEvent_setAutoRepeat(&key, true);
    XCoreApplication_sendEvent((XObject*)XWidget_nativeWindow(top),
                               (XEvent*)&key);
    XQ_EQ_I64(g_scActivated, 1);
    XClassDeinit((XClass*)&key);

    /* ③ 同一禁用重复的快捷键：**首次按下**（非 autoRepeat）必须激活。 */
    XKeyEvent_init(&key, XEVENT_TYPE_KEY_PRESS, (int)XKey_F9, 0);
    XCoreApplication_sendEvent((XObject*)XWidget_nativeWindow(top),
                               (XEvent*)&key);
    XQ_EQ_I64(g_scActivated, 2);
    XClassDeinit((XClass*)&key);

    /* ④ autoRepeat=false 置回 true 后：重复键恢复激活（标志双向有效）。 */
    XShortcut_setAutoRepeat(shortcut, true);
    XKeyEvent_init(&key, XEVENT_TYPE_KEY_PRESS, (int)XKey_F9, 0);
    XKeyEvent_setAutoRepeat(&key, true);
    XCoreApplication_sendEvent((XObject*)XWidget_nativeWindow(top),
                               (XEvent*)&key);
    XQ_EQ_I64(g_scActivated, 3);
    XClassDeinit((XClass*)&key);

    XClassDelete((XClass*)shortcut);
    XClassDelete((XClass*)top);
}

/* ==================== ④ What's This 模式消费（不发 activated） ========= */

/**
 * @brief What's This 模式内激活快捷键 ⇒ 显示 whatsThis 文本且**不发**
 *        activated；非模式 ⇒ 正常发 activated。
 * @details 对齐 QtWidgetsShortcutPrivate::handleWhatsThis
 *          （qshortcut_widgets.cpp:312-321：`if (QWhatsThis::inWhatsThisMode())
 *          { QWhatsThis::showText(QCursor::pos(), sc_whatsthis); return true; }`）
 *          与 QShortcut::event 的分支（qshortcut.cpp:566-574：handleWhatsThis
 *          为真时只走 QObject::event，不 emit activated/activatedAmbiguously）。
 *          键码用 F8（本测试套其它用例未占用，避免注册表歧义）。
 */
XQ_TEST(XShortcut, whatsThisConsumesActivation)
{
    XWidget* host = XWidget_create(NULL, 0);
    XShortcut* shortcut;
    XString* shown;
    XQ_REQUIRE(host != NULL);
    shortcut = XShortcut_create_2((int)XKey_F8, (XObject*)host);
    XQ_REQUIRE(shortcut != NULL);
    XShortcut_setContext(shortcut, XShortcutContext_ApplicationShortcut);
    XShortcut_setWhatsThis_2(shortcut, "快捷帮助");
    sc_reset();
    sc_connectAll(shortcut);

    /* 进入 What's This 模式：激活被消费，不发射 activated。 */
    XWhatsThis_enterWhatsThisMode();
    XQ_CHECK(XWhatsThis_inWhatsThisMode());
    XShortcut_activate_2(shortcut, (int)XKey_F8,
                         XKeyboardModifier_NoModifier);
    XQ_EQ_I64(g_scActivated, 0);
    XQ_EQ_I64(g_scAmbiguous, 0);
    /* 文本确实被展示（XWhatsThis_showText 先退出模式，Qt 同：
     * qwhatsthis.cpp showText 首句 leaveWhatsThisMode）。 */
    XQ_CHECK(!XWhatsThis_inWhatsThisMode());
    shown = XWhatsThis_text();
    XQ_CHECK_PTR(shown);
    if (shown) {
        XQ_EQ_STR(XString_toUtf8(shown), "快捷帮助");
        XClassDelete((XClass*)shown);
    }
    XQ_CHECK(XWhatsThis_isTextVisible());
    XWhatsThis_hideText();
    XQ_CHECK(!XWhatsThis_isTextVisible());
    XWhatsThis_leaveWhatsThisMode(); /* 幂等收尾 */

    /* 非 What's This 模式：正常发射 activated。 */
    XShortcut_activate_2(shortcut, (int)XKey_F8,
                         XKeyboardModifier_NoModifier);
    XQ_EQ_I64(g_scActivated, 1);
    XQ_EQ_I64(g_scAmbiguous, 0);

    XClassDelete((XClass*)shortcut);
    XClassDelete((XClass*)host);
}

/* ==================== ⑤ 控件级上下文闸（可见/启用/活动窗口） ========= */

/**
 * @brief 父级是控件的快捷键按 Qt 6.8 correctWidgetContext 判定：**活动窗口
 *        存在** + 锚控件 visible + enabled，再按 context 比焦点。
 * @details qWidgetShortcutContextMatcher（qshortcut_widgets.cpp:43-98）→
 *          correctWidgetContext（:101-186）：`if (!active_window) return
 *          false;`（:103-104）、`if (!visible || !w->isEnabled()) return
 *          false;`（:106-123）、Widget ⇒ `w == focusWidget()`（:128-129）、
 *          WidgetWithChildren ⇒ 焦点沿父链上溯到 w（:131-136）、Window ⇒
 *          active_window == w->window()（:138-168）。
 * @note    活动窗口用「另一顶层窗口激活 ⇒ 不可达；activateWindow 到锚窗 ⇒
 *          可达」两向锁定（Qt 宿主只建 XCoreApplication，锁激活位事实源）。
 *          键码 F13~F15。
 */
XQ_TEST(XShortcut, widgetContextGating)
{
    XWidget* top;
    XWidget* page;
    XWidget* child;
    XWidget* other;
    XShortcut* winSc;
    XShortcut* widgetSc;
    XShortcut* childrenSc;

    top = XWidget_create(NULL, 0);
    XQ_REQUIRE(top != NULL);
    XWidget_resize(top, 240, 160);
    XWidget_show(top);
    XQ_REQUIRE(XWidget_nativeWindow(top) != NULL);
    page = XWidget_create(top, 0);
    XQ_REQUIRE(page != NULL);
    XWidget_show(page);
    child = XWidget_create(page, 0);
    XQ_REQUIRE(child != NULL);
    XWidget_show(child);
    XQ_REQUIRE(XWidget_isVisible(page));
    XQ_REQUIRE(XWidget_isEnabled(page));

    winSc = XShortcut_create_2((int)XKey_F13, (XObject*)page);
    widgetSc = XShortcut_create_2((int)XKey_F14, (XObject*)page);
    childrenSc = XShortcut_create_2((int)XKey_F15, (XObject*)page);
    XQ_REQUIRE(winSc != NULL && widgetSc != NULL && childrenSc != NULL);
    XShortcut_setContext(winSc, XShortcutContext_WindowShortcut);
    XShortcut_setContext(widgetSc, XShortcutContext_WidgetShortcut);
    XShortcut_setContext(childrenSc,
                         XShortcutContext_WidgetWithChildrenShortcut);

    /* ① 锚控件所在顶层不是活动窗口 ⇒ 三类全不可达。 */
    other = XWidget_create(NULL, 0);
    XQ_REQUIRE(other != NULL);
    XWidget_resize(other, 160, 100);
    XWidget_show(other);
    XQ_REQUIRE(XWidget_nativeWindow(other) != NULL);
    XWidget_activateWindow(other);
    XQ_CHECK(XWidget_isActiveWindow(other));
    XQ_CHECK(!XWidget_isActiveWindow(top));
    XQ_CHECK(XShortcut_match_2((int)XKey_F13, XKeyboardModifier_NoModifier,
                               XShortcutContext_WindowShortcut,
                               child) == NULL);
    XQ_CHECK(XShortcut_match_2((int)XKey_F14, XKeyboardModifier_NoModifier,
                               XShortcutContext_WidgetShortcut,
                               page) == NULL);
    XQ_CHECK(XShortcut_match_2((int)XKey_F15, XKeyboardModifier_NoModifier,
                               XShortcutContext_WidgetWithChildrenShortcut,
                               child) == NULL);

    /* ② 激活锚窗 ⇒ 三类恢复可达，焦点口径与 Qt（:128-136）一致。 */
    XWidget_activateWindow(top);
    XQ_CHECK(XWidget_isActiveWindow(top));
    XQ_CHECK(XShortcut_match_2((int)XKey_F13, XKeyboardModifier_NoModifier,
                               XShortcutContext_WindowShortcut,
                               child) == winSc);
    XQ_CHECK(XShortcut_match_2((int)XKey_F14, XKeyboardModifier_NoModifier,
                               XShortcutContext_WidgetShortcut,
                               page) == widgetSc);
    XQ_CHECK(XShortcut_match_2((int)XKey_F14, XKeyboardModifier_NoModifier,
                               XShortcutContext_WidgetShortcut,
                               child) == NULL);
    XQ_CHECK(XShortcut_match_2((int)XKey_F15, XKeyboardModifier_NoModifier,
                               XShortcutContext_WidgetWithChildrenShortcut,
                               child) == childrenSc);
    /* 焦点在锚控件兄弟（顶层自身，非 page 后代）⇒ 不可达。 */
    XQ_CHECK(XShortcut_match_2((int)XKey_F15, XKeyboardModifier_NoModifier,
                               XShortcutContext_WidgetWithChildrenShortcut,
                               top) == NULL);

    /* ③ 锚控件不可见 ⇒ 三类全不可达（:106-123）。 */
    XWidget_hide(page);
    XQ_CHECK(!XWidget_isVisible(page));
    XQ_CHECK(XShortcut_match_2((int)XKey_F13, XKeyboardModifier_NoModifier,
                               XShortcutContext_WindowShortcut,
                               child) == NULL);
    XQ_CHECK(XShortcut_match_2((int)XKey_F14, XKeyboardModifier_NoModifier,
                               XShortcutContext_WidgetShortcut,
                               page) == NULL);
    XQ_CHECK(XShortcut_match_2((int)XKey_F15, XKeyboardModifier_NoModifier,
                               XShortcutContext_WidgetWithChildrenShortcut,
                               child) == NULL);
    XWidget_show(page);
    XQ_CHECK(XShortcut_match_2((int)XKey_F14, XKeyboardModifier_NoModifier,
                               XShortcutContext_WidgetShortcut,
                               page) == widgetSc);

    /* ④ 锚控件禁用 ⇒ 三类全不可达（:106-123 的 `!w->isEnabled()`）。 */
    XWidget_setEnabled(page, false);
    XQ_CHECK(!XWidget_isEnabled(page));
    XQ_CHECK(XShortcut_match_2((int)XKey_F13, XKeyboardModifier_NoModifier,
                               XShortcutContext_WindowShortcut,
                               child) == NULL);
    XQ_CHECK(XShortcut_match_2((int)XKey_F15, XKeyboardModifier_NoModifier,
                               XShortcutContext_WidgetWithChildrenShortcut,
                               child) == NULL);
    XWidget_setEnabled(page, true);
    XQ_CHECK(XShortcut_match_2((int)XKey_F15, XKeyboardModifier_NoModifier,
                               XShortcutContext_WidgetWithChildrenShortcut,
                               child) == childrenSc);

    XGuiApplication_setFocusWindow(NULL, NULL);
    XClassDelete((XClass*)childrenSc);
    XClassDelete((XClass*)widgetSc);
    XClassDelete((XClass*)winSc);
    XClassDelete((XClass*)other);
    XClassDelete((XClass*)top);
}

/* ==================== ⑥ 无父级登记：告警且不注册 ==================== */

/** @brief 捕获 XMessageHandler 的 warning（对标 qInstallMessageHandler）。 */
static int g_scWarnCount;
static XMessageHandlerType g_scWarnType;
static char g_scWarnText[256];
static XMessageHandlerFn g_scSavedHandler;
static void* g_scSavedUserData;

static void sc_warningCapture(XMessageHandlerType type,
                              const XMessageHandlerContext* context,
                              const char* message)
{
    (void)context;
    ++g_scWarnCount;
    g_scWarnType = type;
    snprintf(g_scWarnText, sizeof(g_scWarnText), "%s", message ? message : "");
}

/**
 * @brief 无父级 QShortcut 按 Qt 处理：告警且不注册（qshortcut.cpp:122-128）。
 * @details `QShortcutPrivate::redoGrab` 在 `!parent` 时
 *          `qWarning("QShortcut: No window parent defined"); return;`
 *          ⇒ 不进 shortcutMap。X 侧 XShortcut_register 同口径：XMessageHandler
 *          Warning + 不进全局表 ⇒ XShortcut_match 永不命中；原来「任意焦点」
 *          的宽松口径作废。
 *          键码 F18/F19（本套件未占用）。
 */
XQ_TEST(XShortcut, noParentWarnsAndDoesNotRegister)
{
    XShortcut* orphan;
    XWidget* host = XWidget_create(NULL, 0);
    XQ_REQUIRE(host != NULL);

    g_scWarnCount = 0;
    g_scWarnText[0] = '\0';
    /* 先存旧 userData（install 会把它改成新 handler 的 userData）。 */
    g_scSavedUserData = XMessageHandler_userData();
    g_scSavedHandler = XMessageHandler_install(sc_warningCapture, NULL);

    orphan = XShortcut_create_2((int)XKey_F18, NULL);
    XQ_REQUIRE(orphan != NULL);
    /* 告警一条、类型 Warning、文案含 No window parent defined。 */
    XQ_EQ_I64(g_scWarnCount, 1);
    XQ_EQ_I64((int)g_scWarnType, (int)XMessageHandlerType_Warning);
    XQ_CHECK(strstr(g_scWarnText, "No window parent defined") != NULL);
    /* 不进注册表：任意焦点都查不到。 */
    XQ_CHECK(XShortcut_match((int)XKey_F18,
                             XShortcutContext_WindowShortcut, host) == NULL);
    XQ_CHECK(XShortcut_match((int)XKey_F18,
                             XShortcutContext_ApplicationShortcut,
                             NULL) == NULL);

    /* 还原消息处理器，避免污染后续用例。 */
    XMessageHandler_install(g_scSavedHandler, g_scSavedUserData);
    XClassDelete((XClass*)orphan);
    XClassDelete((XClass*)host);
}

/* ==================== ⑦ 顶层窗口尚未实现：不再构造期预登记冒充可达 ==== */

/**
 * @brief 顶层从未 show（无原生窗口句柄）时，快捷键照常登记，但
 *        correctWidgetContext 的 visible=false / 无活动窗闸使匹配恒 false
 *        （未显示的窗收不到按键，与 Qt 同口径）。
 * @details 旧口径以「构造期预登记 + legacy 宽松」让未 show 的宿主仍命中，
 *          本波翻正：XWidget_isVisible(top)==false ⇒ 四类上下文全不可达。
 *          键码 F19。
 */
XQ_TEST(XShortcut, unrealizedTopLevelNotReachable)
{
    XWidget* bare = XWidget_create(NULL, 0);
    XShortcut* sc;
    XQ_REQUIRE(bare != NULL);
    sc = XShortcut_create_2((int)XKey_F19, (XObject*)bare);
    XQ_REQUIRE(sc != NULL);
    XQ_CHECK(XWidget_nativeWindow(bare) == NULL);
    XQ_CHECK(!XWidget_isVisible(bare));
    /* 四类上下文全不可达（含 Application，锚控件不可见）。 */
    XQ_CHECK(XShortcut_match_2((int)XKey_F19, XKeyboardModifier_NoModifier,
                               XShortcutContext_WindowShortcut, bare) == NULL);
    XQ_CHECK(XShortcut_match_2((int)XKey_F19, XKeyboardModifier_NoModifier,
                               XShortcutContext_WidgetShortcut, bare) == NULL);
    XQ_CHECK(XShortcut_match_2((int)XKey_F19, XKeyboardModifier_NoModifier,
                               XShortcutContext_WidgetWithChildrenShortcut,
                               bare) == NULL);
    XQ_CHECK(XShortcut_match_2((int)XKey_F19, XKeyboardModifier_NoModifier,
                               XShortcutContext_ApplicationShortcut,
                               bare) == NULL);
    XClassDelete((XClass*)sc);
    XClassDelete((XClass*)bare);
}

/* ==================== ⑧ Application 模态遮挡判定 ==================== */

/**
 * @brief ApplicationShortcut 的锚控件可见启用，但若被模态窗遮挡则不可达
 *        （qshortcut_widgets.cpp:125-126 的 tryModalHelper）；
 *        弹层活动时放行（qapplication.cpp:2216-2218）。
 * @details X 的模态阻断单源 XWidget_modalityBlockingTopFor；测试经
 *          XApplication_setActiveModalWidget 注入应用模态（对标 QApplication
 *          ::activeModalWidget）。键码 F20。
 */
XQ_TEST(XShortcut, applicationShortcutModalityGate)
{
    XWidget* top = XWidget_create(NULL, 0);
    XWidget* modal = XWidget_create(NULL, XWindowType_Window);
    XShortcut* sc;
    XQ_REQUIRE(top != NULL && modal != NULL);
    XWidget_resize(top, 200, 120);
    XWidget_show(top);
    XWidget_resize(modal, 120, 80);
    XWidget_show(modal);
    XWidget_activateWindow(top);
    XQ_REQUIRE(XWidget_nativeWindow(top) != NULL);

    sc = XShortcut_create_2((int)XKey_F20, (XObject*)top);
    XQ_REQUIRE(sc != NULL);
    XShortcut_setContext(sc, XShortcutContext_ApplicationShortcut);

    /* 无模态：Application 可达（锚控件可见启用 + 无遮挡）。 */
    XApplication_setActiveModalWidget(NULL);
    XQ_CHECK(XShortcut_match_2((int)XKey_F20, XKeyboardModifier_NoModifier,
                               XShortcutContext_ApplicationShortcut,
                               top) == sc);
    /* 应用模态登记且锚窗被遮挡 ⇒ 不可达（qapplication.cpp:2210-2221
     * 的 tryModalHelper → isBlockedByModal）。 */
    XApplication_setActiveModalWidget(modal);
    XQ_CHECK(XShortcut_match_2((int)XKey_F20, XKeyboardModifier_NoModifier,
                               XShortcutContext_ApplicationShortcut,
                               top) == NULL);
    /* 模态顶层自身不阻断自己（modalityBlockingTopFor 的 `amt != top` 判据）；
     * 模态只遮挡「别的」顶层，不会把自身判成被遮。 */
    XQ_CHECK(XWidget_modalityBlockingTopFor(top) == modal);
    XQ_CHECK(XWidget_modalityBlockingTopFor(modal) == NULL);
    XApplication_setActiveModalWidget(NULL);
    XGuiApplication_setFocusWindow(NULL, NULL);
    XClassDelete((XClass*)sc);
    XClassDelete((XClass*)modal);
    XClassDelete((XClass*)top);
}

/* ==================== ⑨ Tool/Popup 活动窗父窗回退 ==================== */

/**
 * @brief WindowShortcut：活动窗是带父窗的 Tool 时回退到父窗顶层
 *        （qshortcut_widgets.cpp:149-157），快捷键仍可达。
 * @details 场景：锚控件在 main 窗口；浮动工具窗（Tool）激活 ⇒ Qt 让
 *          main 窗口的 WindowShortcut 继续工作。X 侧经
 *          XWidget_setWindowFlags(..., XWindowType_Tool) + 设置 XObject 父
 *          关系构造，XWidget_parentWidget 取到父窗。
 *          键码 F21。
 */
XQ_TEST(XShortcut, windowShortcutToolPopupFallback)
{
    XWidget* main = XWidget_create(NULL, 0);
    XWidget* tool;
    XShortcut* sc;
    XQ_REQUIRE(main != NULL);
    XWidget_resize(main, 240, 160);
    XWidget_show(main);
    XQ_REQUIRE(XWidget_nativeWindow(main) != NULL);
    tool = XWidget_create(main, XWindowType_Tool);
    XQ_REQUIRE(tool != NULL);
    XWidget_resize(tool, 120, 80);
    XWidget_show(tool);
    XQ_REQUIRE(XWidget_nativeWindow(tool) != NULL);
    XQ_EQ_I64((int)XWidget_windowType(tool), (int)XWindowType_Tool);

    sc = XShortcut_create_2((int)XKey_F21, (XObject*)main);
    XQ_REQUIRE(sc != NULL);
    XShortcut_setContext(sc, XShortcutContext_WindowShortcut);

    /* 只激活工具窗（焦点在 tool 内）：锚窗 main 自身未激活 ⇒ Qt 的活动窗
     * 回退到 tool 的父窗（main），main 的 WindowShortcut 仍可达。 */
    XWidget_activateWindow(tool);
    XQ_CHECK(XWidget_isActiveWindow(tool));
    XQ_CHECK(!XWidget_isActiveWindow(main));
    XQ_CHECK(XWidget_parentWidget(tool) == main);
    XQ_CHECK(XWidget_topLevelWidget(XWidget_parentWidget(tool)) == main);
    XQ_CHECK(XShortcut_match_2((int)XKey_F21, XKeyboardModifier_NoModifier,
                               XShortcutContext_WindowShortcut,
                               tool) == sc);

    XGuiApplication_setFocusWindow(NULL, NULL);
    XClassDelete((XClass*)sc);
    XClassDelete((XClass*)tool);
    XClassDelete((XClass*)main);
}

/**
 * @brief WindowShortcut 的 **Popup 分支**：活动窗是带焦点代理的 Popup 时
 *        回退到代理所在顶层（qshortcut_widgets.cpp:155-157）；无焦点代理
 *        的 Popup 不回退 ⇒ 不可达。
 * @details Qt 的 completer 弹层场景：popup 窗口的 focusProxy 指向主窗内
 *          的行编辑控件，`active_window->focusProxy()->window()` 落回
 *          主窗，主窗的 WindowShortcut 继续工作。X 的落点在
 *          xshortcut_windowIsActive（XShortcut.c）：type==Popup 且
 *          focusProxy 非空 ⇒ topLevelWidget(proxy)。与 Tool 分支的差别：
 *          Tool 走 `parentWidget()->window()`，Popup 走 `focusProxy()->
 *          window()`——没有焦点代理的 Popup 在 Qt 里不回退（else 分支
 *          保持 active_window == popup ≠ tlw ⇒ false），X 同口径。
 *          键码 F22（本套件未占用）。
 */
XQ_TEST(XShortcut, windowShortcutPopupFocusProxyFallback)
{
    XWidget* main = XWidget_create(NULL, 0);
    XWidget* proxy;
    XWidget* popup;
    XShortcut* sc;
    XQ_REQUIRE(main != NULL);
    XWidget_resize(main, 240, 160);
    XWidget_show(main);
    XQ_REQUIRE(XWidget_nativeWindow(main) != NULL);
    proxy = XWidget_create(main, 0);
    XQ_REQUIRE(proxy != NULL);
    XWidget_show(proxy);
    popup = XWidget_create(main, XWindowType_Popup);
    XQ_REQUIRE(popup != NULL);
    XWidget_resize(popup, 120, 80);
    XWidget_show(popup);
    XQ_REQUIRE(XWidget_nativeWindow(popup) != NULL);
    XQ_EQ_I64((int)XWidget_windowType(popup), (int)XWindowType_Popup);

    sc = XShortcut_create_2((int)XKey_F22, (XObject*)main);
    XQ_REQUIRE(sc != NULL);
    XShortcut_setContext(sc, XShortcutContext_WindowShortcut);

    /* ① popup 激活但**无焦点代理**：回退条件不成立 ⇒ active_window 停在
     *    popup ≠ main ⇒ 不可达（qshortcut_widgets.cpp:155-157 else 形）。 */
    XWidget_activateWindow(popup);
    XQ_CHECK(XWidget_isActiveWindow(popup));
    XQ_CHECK(!XWidget_isActiveWindow(main));
    XQ_CHECK(XWidget_focusProxy(popup) == NULL);
    XQ_CHECK(XShortcut_match_2((int)XKey_F22, XKeyboardModifier_NoModifier,
                               XShortcutContext_WindowShortcut,
                               popup) == NULL);

    /* ② popup 以 main 内控件为焦点代理：回退到代理所在顶层（main）⇒
     *    main 的 WindowShortcut 可达（completer 场景，:155-156）。 */
    XWidget_setFocusProxy(popup, proxy);
    XQ_CHECK(XWidget_focusProxy(popup) == proxy);
    XQ_CHECK(XShortcut_match_2((int)XKey_F22, XKeyboardModifier_NoModifier,
                               XShortcutContext_WindowShortcut,
                               popup) == sc);

    XGuiApplication_setFocusWindow(NULL, NULL);
    XClassDelete((XClass*)sc);
    XClassDelete((XClass*)popup);
    XClassDelete((XClass*)proxy);
    XClassDelete((XClass*)main);
}

/* ==================== ⑩ 助记键按钮/标签走 owner-parent 登记 ========= */

/**
 * @brief XAbstractButton/XLabel 的助记键绑定以 owner 控件为 XObject parent
 *        登记（对齐 Qt QWidget::grabShortcut(owner)），不再是「无父级任意
 *        焦点」宽松口径。按钮/标签绑定挂在父链上，XShortcut_parentWidget
 *        即 owner；无父级注册闸仍告警不注册，故若回退旧口径会全哑。
 */
XQ_TEST(XShortcut, mnemonicBindingsUseOwnerParent)
{
    XAbstractButton* button = XAbstractButton_create(NULL, 0);
    XLabel* label = XLabel_create(NULL, 0);
    XWidget* buddy = XWidget_create(NULL, 0);
    XQ_REQUIRE(button != NULL && label != NULL && buddy != NULL);

    /* 严格的 Qt 闸要求宿主 live（show + activate）。 */
    XWidget_resize((XWidget*)button, 160, 60);
    XWidget_show((XWidget*)button);
    XWidget_activateWindow((XWidget*)button);
    XWidget_resize((XWidget*)label, 160, 60);
    XWidget_show((XWidget*)label);
    XWidget_activateWindow((XWidget*)label);

    XAbstractButton_setShortcut_2(button, "F5");
    XQ_CHECK(XShortcut_match_2((int)XKey_F5, XKeyboardModifier_NoModifier,
                               XShortcutContext_WidgetShortcut,
                               (XWidget*)button) != NULL);
    /* 绑定的 parentWidget = 按钮自身（owner-parent 登记）。 */
    {
        XShortcut* b = XShortcut_match_2(
            (int)XKey_F5, XKeyboardModifier_NoModifier,
            XShortcutContext_WidgetShortcut, (XWidget*)button);
        XQ_REQUIRE(b != NULL);
        XQ_CHECK(XShortcut_parentWidget(b) == (XObject*)button);
    }

    XLabel_setBuddy(label, buddy);
    XLabel_setText_2(label, "&P");
    XQ_CHECK(XShortcut_match_2((int)XKey_P, XKeyboardModifier_NoModifier,
                               XShortcutContext_WidgetShortcut,
                               (XWidget*)label) != NULL);
    {
        XShortcut* b = XShortcut_match_2(
            (int)XKey_P, XKeyboardModifier_NoModifier,
            XShortcutContext_WidgetShortcut, (XWidget*)label);
        XQ_REQUIRE(b != NULL);
        XQ_CHECK(XShortcut_parentWidget(b) == (XObject*)label);
    }

    XGuiApplication_setFocusWindow(NULL, NULL);
    XClassDelete((XClass*)buddy);
    XClassDelete((XClass*)label);
    XClassDelete((XClass*)button);
}

/* ==================== ⑪ 非控件父级：simpleContextMatcher 字面口径 ==== */

/**
 * @brief 父级是**非控件 XObject** 的快捷键走 simpleContextMatcher：
 *        Qt 先 `qobject_cast<const QWindow*>(parent())`（qshortcut.cpp
 *        :109-111），cast 失败 ⇒ Window/WidgetWithChildren/Widget 一律
 *        false；Application 需应用活动（:102-105）。
 * @details X 的非控件父级（此处以宿主常驻的 XCoreApplication 实例为父级，
 *          真实生产路径全为控件父级）不携带窗口身份，与 cast 失败同形。
 *          2026-11-29 收紧：此前「任意焦点控件即放行 Window/
 *          WidgetWithChildren」是 legacy 宽松口径，已删；本用例把收紧
 *          锁死——若回潮，Window/WidgetWithChildren 两查会红。
 *          Application 分支：qt-align 宿主只建 XCoreApplication、无
 *          XGuiApplication ⇒ 按「进程内」口径放行（XShortcut.c 函数注
 *          披露的平台适配）；若宿主未来建了 XGuiApplication，此分支应
 *          改断言 applicationState。
 *          键码 F23（本套件未占用）。
 */
XQ_TEST(XShortcut, nonWidgetParentSimpleContext)
{
    XCoreApplication* app = XCoreApplication_instance();
    XWidget* host = XWidget_create(NULL, 0);
    XShortcut* sc;
    XQ_REQUIRE(host != NULL);
    XQ_REQUIRE(app != NULL); /* xq_align_run.c:302 宿主常驻。 */
    XWidget_resize(host, 200, 120);
    XWidget_show(host);
    XWidget_activateWindow(host);
    XQ_REQUIRE(XWidget_isActiveWindow(host));

    sc = XShortcut_create_2((int)XKey_F23, (XObject*)app);
    XQ_REQUIRE(sc != NULL);
    XQ_CHECK(XShortcut_parentWidget(sc) == (XObject*)app);

    /* Window/Widget/WidgetWithChildren：非窗口父级 ⇒ 恒不可达
     * （qshortcut.cpp:109-111 cast 失败即 false；激活的 live 宿主
     * 也不能救——宽松口径已删）。 */
    XQ_CHECK(XShortcut_match_2((int)XKey_F23, XKeyboardModifier_NoModifier,
                               XShortcutContext_WindowShortcut,
                               host) == NULL);
    XQ_CHECK(XShortcut_match_2((int)XKey_F23, XKeyboardModifier_NoModifier,
                               XShortcutContext_WidgetShortcut,
                               host) == NULL);
    XQ_CHECK(XShortcut_match_2((int)XKey_F23, XKeyboardModifier_NoModifier,
                               XShortcutContext_WidgetWithChildrenShortcut,
                               host) == NULL);

    /* Application：无 XGuiApplication 实例 ⇒「进程内」放行；有实例时
     * 要求 applicationState==Active（qshortcut.cpp:102-105）。 */
    XShortcut_setContext(sc, XShortcutContext_ApplicationShortcut);
    if (XGuiApplication_instance())
        XQ_CHECK(XShortcut_match_2(
                     (int)XKey_F23, XKeyboardModifier_NoModifier,
                     XShortcutContext_ApplicationShortcut,
                     host) ==
                 (XGuiApplication_applicationState() ==
                          XGuiApplicationState_Active
                      ? sc
                      : NULL));
    else
        XQ_CHECK(XShortcut_match_2(
                    (int)XKey_F23, XKeyboardModifier_NoModifier,
                    XShortcutContext_ApplicationShortcut, host) == sc);

    XGuiApplication_setFocusWindow(NULL, NULL);
    XClassDelete((XClass*)sc);
    XClassDelete((XClass*)host);
}

/* ==================== ⑬ 换键重分配 id（redoGrab 语义） ==================== */

/**
 * @brief 换键（序列内容变化）⇒ id 全部重新分配：新 id ≠ 旧 id 且递减。
 * @details Qt 的 redoGrab（qshortcut.cpp:122-147）先把旧 id 逐条
 *          `map.removeShortcut(id, q)`、清空 sc_ids，再对每条**非空**
 *          序列 `map.addShortcut(...)` 取全新 id——QShortcutMap 的分配
 *          是 `QShortcutEntry newEntry(..., --(d->currentId), ...)`
 *          （qshortcutmap.cpp:129）⇒ 换键后 `id()` 必 ≠ 旧 id。
 *          同值早退（qshortcut.cpp:382 `if (d->sc_sequences == keys)
 *          return;`）保留旧 id。
 *          回归背景：X 旧实现「同位置序列沿用旧 id」⇒ 换键前后
 *          id() 相等（对 Qt 的偏离）；本用例的全部「≠ 旧 id」断言
 *          在旧实现下直接红。
 */
XQ_TEST(XShortcut, keyChangeReallocatesFreshDecreasingIds)
{
    XWidget* host = sc_liveHost();
    XShortcut* sc;
    XKeySequence seqs[2];
    int idA;
    int idB;

    XQ_REQUIRE(host != NULL);
    sc = XShortcut_create((XObject*)host);
    XQ_REQUIRE(sc != NULL);
    XShortcut_setContext(sc, XShortcutContext_WidgetShortcut);

    /* 首次设键：非 0 id。 */
    seqs[0] = XKeySequence_fromKey(XKeyboardModifier_ControlModifier,
                                   (int)XKey_O);
    XShortcut_setKeySequence(sc, &seqs[0]);
    idA = XShortcut_id(sc);
    XQ_CHECK(idA != 0);

    /* 换键：id 必变（旧实现沿用旧 id ⇒ 此处红），且递减分配器取更小值。 */
    seqs[0] = XKeySequence_fromKey(XKeyboardModifier_ControlModifier,
                                   (int)XKey_S);
    XShortcut_setKeySequence(sc, &seqs[0]);
    idB = XShortcut_id(sc);
    XQ_CHECK(idB != 0);
    XQ_CHECK_MSG(idB != idA, "id must change after setKey: %d -> %d",
                 idA, idB);
    XQ_CHECK(idB < idA);

    /* 同值早退：重设同键保留 id（qshortcut.cpp:382）。 */
    XShortcut_setKeySequence(sc, &seqs[0]);
    XQ_EQ_I64(XShortcut_id(sc), idB);

    /* 清空 -> id 归 0；再设 -> 又一枚全新递减 id（不是旧 id 复活）。 */
    XShortcut_setKeySequence(sc, NULL);
    XQ_EQ_I64(XShortcut_id(sc), 0);
    seqs[0] = XKeySequence_fromKey(XKeyboardModifier_NoModifier,
                                   (int)XKey_F1);
    XShortcut_setKeySequence(sc, &seqs[0]);
    XQ_CHECK(XShortcut_id(sc) != 0);
    XQ_CHECK(XShortcut_id(sc) != idA);
    XQ_CHECK(XShortcut_id(sc) < idB);

    /* 多序列整体重设：每条非空序列各拿全新 id——互异、递减、首条即 id()；
     * 两条都 != 换键前的单序列 id（整体重分配，无沿用）。 */
    seqs[0] = XKeySequence_fromKey(XKeyboardModifier_ControlModifier,
                                   (int)XKey_K);
    seqs[1] = XKeySequence_fromKey(XKeyboardModifier_ControlModifier,
                                   (int)XKey_L);
    XShortcut_setSequences(sc, seqs, 2);
    XQ_EQ_I64(XShortcut_sequenceCount(sc), 2);
    XQ_CHECK(XShortcut_sequenceId(sc, 0) != 0);
    XQ_CHECK(XShortcut_sequenceId(sc, 1) != 0);
    XQ_CHECK(XShortcut_sequenceId(sc, 0) != XShortcut_sequenceId(sc, 1));
    XQ_CHECK(XShortcut_sequenceId(sc, 1) < XShortcut_sequenceId(sc, 0));
    XQ_EQ_I64(XShortcut_id(sc), XShortcut_sequenceId(sc, 0));
    XQ_CHECK(XShortcut_sequenceId(sc, 0) != idB);
    XQ_CHECK(XShortcut_sequenceId(sc, 1) != idB);

    XClassDelete((XClass*)sc);
    XClassDelete((XClass*)host);
}

#endif /* XGUI_ON && XWIDGET_ON */
