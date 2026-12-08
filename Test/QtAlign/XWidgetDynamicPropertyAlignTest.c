/**
 * @file       XWidgetDynamicPropertyAlignTest.c
 * @brief      XWidget `_q_platform_*` 动态属性 → 原生窗转发桥（Qt 6.8 对齐）。
 * @details    取证链：Qt 6.8.3 qwidget.cpp:1296-1299（QWidgetPrivate::create()
 *             枚举 `q->dynamicPropertyNames()`，凡前 12 字节等于
 *             `"_q_platform_"` 的逐个 `win->setProperty(name, q->property(name))`
 *             拷到窗口对象）与 :9405-9406（QWidget::event 的
 *             DynamicPropertyChange 分支：已有 windowHandle 时即时转发）。
 *             本仓落点：XWidget.c 的 xwidget_forwardPlatformPropertiesOnCreate
 *             （建窗铺齐）+ VXWidget_event 的 XEVENT_TYPE_DYNAMIC_PROPERTY_CHANGE
 *             分支（运行期改/删转发）；XWindow 为 XObject 派生（动态属性表
 *             即 Qt 的 QWindow::setProperty 落点）。
 *
 *             覆盖：① 建窗前设 `_q_platform_*` ⇒ 建窗后窗口对象可回读同值；
 *             ② 非前缀属性**不**转发（区分度）；③ 运行期改值 ⇒ 已建窗即时
 *             可读；④ 运行期删除 ⇒ 窗口侧同步删除；⑤ 未建窗时设置不崩，
 *             建窗后补齐。
 * @note       C99；控件/窗口随对象树释放。窗口对象为借出指针（控件拥有）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XWINDOW_ON

#include "XWidget.h"
#include "XWindow.h"
#include "XObject.h"
#include "XString.h"
#include "XVariant.h"
#include "XClass.h"

/* ==================== 辅助 ==================== */

/** @brief 写一条动态属性（value<0 表示删除，同 Qt setProperty 空值）。 */
static void xwdp_set(XObject* o, const char* name, int value)
{
    XString* key = XString_create_utf8(name);
    if (!key) return;
    if (value < 0)
        (void)XObject_setProperty(o, key, NULL); /* NULL=删除该属性。 */
    else
        (void)XObject_setProperty(o, key, XVariant_create_int(value));
    XClassDelete((XClass*)key);
}

/** @brief 读同名动态属性整值；不存在返回 -1。 */
static int xwdp_get(XObject* o, const char* name)
{
    XString* key = XString_create_utf8(name);
    const XVariant* var;
    int out = -1;
    if (!key) return -1;
    var = XObject_property_const(o, key);
    if (var) out = (int)XVariant_toInt64(var);
    XClassDelete((XClass*)key);
    return out;
}

/** @brief 取同名动态属性的借用值指针（锁「转发是否值副本」用）。 */
static XVariant* xwdp_var(XObject* o, const char* name)
{
    XString* key = XString_create_utf8(name);
    XVariant* var;
    if (!key) return NULL;
    var = XObject_property_const(o, key);
    XClassDelete((XClass*)key);
    return var;
}

/* ==================== ① ② 建窗转发 / 前缀区分度 ==================== */

XQ_TEST(XWidgetDynamicProperty, forwardedOnCreateOnlyForPlatformPrefix)
{
    /* 顶层控件（parent=NULL ⇒ XWidget_init 自动补 Window 位）。建窗是惰性
     * 的：show() 之前没有桥接窗口对象（对标 Qt 未 create 时
     * windowHandle()==nullptr）。 */
    XWidget* w = XWidget_create(NULL, 0);
    XWindow* win;
    XQ_REQUIRE(w != NULL);

    /* ④ 建窗前设置：不崩、窗口不存在。 */
    xwdp_set((XObject*)w, "_q_platform_probe", 11);
    xwdp_set((XObject*)w, "plain_probe", 22);
    /* 前缀按**前 12 字节**比较（Qt `qstrncmp(..., 12)`）：少一个下划线的
     * "_q_platform"（第 12 字节是 '\0'）与第 12 字节不同的 "_q_platformX"
     * 都不算平台属性。 */
    xwdp_set((XObject*)w, "_q_platform", 33);
    xwdp_set((XObject*)w, "_q_platformX", 44);
    XQ_CHECK(XWidget_windowHandle(w) == NULL);

    /* 建窗（XWidget_show 走惰性建窗路径）。 */
    XWidget_show(w);
    win = (XWindow*)XWidget_windowHandle(w);
    XQ_REQUIRE(win != NULL);

    /* ① 平台前缀已转发；② 普通前缀与「近似前缀」都不转发。 */
    XQ_EQ_I64(xwdp_get((XObject*)win, "_q_platform_probe"), 11);
    XQ_EQ_I64(xwdp_get((XObject*)win, "plain_probe"), -1);
    XQ_EQ_I64(xwdp_get((XObject*)win, "_q_platform"), -1);
    XQ_EQ_I64(xwdp_get((XObject*)win, "_q_platformX"), -1);
    /* 负例的对照：这些属性在控件侧**确实有值**（不是写入失败）。 */
    XQ_EQ_I64(xwdp_get((XObject*)w, "plain_probe"), 22);
    XQ_EQ_I64(xwdp_get((XObject*)w, "_q_platform"), 33);
    XQ_EQ_I64(xwdp_get((XObject*)w, "_q_platformX"), 44);
    /* 转发的是**值副本**：XObject_setProperty 无条件接管 value 所有权
     * （XObject.h「所有权与返回值解耦」），与控件侧同址即双释放。 */
    XQ_CHECK_PTR(xwdp_var((XObject*)win, "_q_platform_probe"));
    XQ_CHECK_MSG(xwdp_var((XObject*)win, "_q_platform_probe") !=
                     xwdp_var((XObject*)w, "_q_platform_probe"),
                 "窗口侧值必须是副本，不能与控件侧借用指针同址");

    XWidget_hide(w);
    XClassDelete((XClass*)w);
}

/* ==================== ③ ④ 运行期转发 ==================== */

XQ_TEST(XWidgetDynamicProperty, forwardedOnRuntimeChange)
{
    XWidget* w = XWidget_create(NULL, 0);
    XWindow* win;
    XQ_REQUIRE(w != NULL);
    XWidget_show(w);
    win = (XWindow*)XWidget_windowHandle(w);
    XQ_REQUIRE(win != NULL);

    /* ③ 已建窗后设置平台属性 ⇒ 即时同步到窗口对象。 */
    xwdp_set((XObject*)w, "_q_platform_live", 1);
    XQ_EQ_I64(xwdp_get((XObject*)win, "_q_platform_live"), 1);

    /* 改值 ⇒ 跟随。 */
    xwdp_set((XObject*)w, "_q_platform_live", 2);
    XQ_EQ_I64(xwdp_get((XObject*)win, "_q_platform_live"), 2);

    /* ④ 删除（setProperty NULL）⇒ 窗口侧同步删除。 */
    xwdp_set((XObject*)w, "_q_platform_live", -1);
    XQ_EQ_I64(xwdp_get((XObject*)win, "_q_platform_live"), -1);

    /* 非前缀属性运行期也不转发。 */
    xwdp_set((XObject*)w, "plain_live", 3);
    XQ_EQ_I64(xwdp_get((XObject*)win, "plain_live"), -1);

    XWidget_hide(w);
    XClassDelete((XClass*)w);
}

/* ==================== ⑤ 无窗反复改值 ⇒ 建窗补最终值 ==================== */

/**
 * @brief 未建窗时多次改值：不崩，建窗后补齐的是**最终值**。
 * @details Qt 依据：qwidget.cpp:9406 的 `windowHandle()` 守卫（未 create
 *          时分支不做事），属性留在控件上；:1296-1299 在建窗时按
 *          `q->property(name)` 的**当前值**铺齐 —— 中间几次写入必须被
 *          最终值覆盖，不能是首值也不能乱序。
 */
XQ_TEST(XWidgetDynamicProperty, deferredUntilCreateKeepsFinalValue)
{
    XWidget* w = XWidget_create(NULL, 0);
    XWindow* win;
    XQ_REQUIRE(w != NULL);

    XQ_CHECK(XWidget_windowHandle(w) == NULL);
    xwdp_set((XObject*)w, "_q_platform_deferred", 11);
    xwdp_set((XObject*)w, "_q_platform_deferred", 12);
    XQ_CHECK(XWidget_windowHandle(w) == NULL); /* 写入不触发建窗 */

    XWidget_show(w);
    win = (XWindow*)XWidget_windowHandle(w);
    XQ_REQUIRE(win != NULL);
    XQ_EQ_I64(xwdp_get((XObject*)win, "_q_platform_deferred"), 12);
    /* 控件侧值不变（转发是拷贝不是搬移）。 */
    XQ_EQ_I64(xwdp_get((XObject*)w, "_q_platform_deferred"), 12);

    XWidget_hide(w);
    XClassDelete((XClass*)w);
}

/* ==================== ⑥ 「自有窗口」才转发（Direct 语义） ==================== */

/**
 * @brief 带 Window 位的子控件有**自有**桥接窗口：属性只进它自己的窗口，
 *        不进父窗口。
 * @details Qt 依据：`QWidget::windowHandle()`（qwidget.cpp:2503-2507）→
 *          `QWidgetPrivate::windowHandle()` 缺省 `WindowHandleMode::Direct`
 *          （qwidget_p.h:232）——只返回**该控件自有的 QWindow**，不会沿
 *          父链去找。本仓转发点直接用 `self->m_windowHandle`（同样只认自
 *          有窗口，不用 `XWidget_windowHandle` 那种沿顶层解析的访问器）
 *          ⇒ 带 Window 位的子控件转发到自己的窗口，父窗口不受影响。
 *
 * @note 不带 Window 位的普通子控件「不转发」这一点**不适合在本层做终态
 *       断言**：桥接窗口把 DynamicPropertyChange 反射给所属控件
 *       （VXWidgetWindow_event 的 default → XWidget_event_base），父控件
 *       随即按**自己**的值把父窗口上的同名属性收敛/删除 ⇒ 无论子控件是否
 *       错误转发，父窗口的终态都一样。该语义由实现点（`self->m_windowHandle`）
 *       直接保证，见 XWidget.c 的事件分支注释。
 */
XQ_TEST(XWidgetDynamicProperty, childWindowMirrorsOwnWindowOnly)
{
    XWidget* w = XWidget_create(NULL, 0);
    XWidget* sub = NULL;
    XWindow* win;
    XWindow* subWin;
    XQ_REQUIRE(w != NULL);
    XWidget_show(w);
    win = (XWindow*)XWidget_windowHandle(w);
    XQ_REQUIRE(win != NULL);

    /* 带 Window 位的子控件＝窗口（XWidget_init：!parent || Window 位）。 */
    sub = XWidget_create(w, (XWidgetFlags)XWindowType_Window);
    XQ_REQUIRE(sub != NULL);
    XWidget_show(sub);
    subWin = (XWindow*)XWidget_windowHandle(sub);
    XQ_REQUIRE(subWin != NULL);
    XQ_CHECK_MSG(subWin != win, "窗口形态子控件必须有自有桥接窗口");

    xwdp_set((XObject*)sub, "_q_platform_sub", 21);
    XQ_EQ_I64(xwdp_get((XObject*)subWin, "_q_platform_sub"), 21);
    XQ_EQ_I64(xwdp_get((XObject*)win, "_q_platform_sub"), -1);
    XQ_EQ_I64(xwdp_get((XObject*)w, "_q_platform_sub"), -1);

    XWidget_hide(sub);
    XWidget_hide(w);
    XClassDelete((XClass*)w); /* 子控件随父析构 */
}

#endif /* XGUI_ON && XWIDGET_ON && XWINDOW_ON */
