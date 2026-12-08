/**
 * @file       XSlider.c
 * @brief      XSlider 滑块控件实现（对齐 Qt 6.8 QSlider；继承
 *             XAbstractSlider）。
 * @details    几何映射（水平为例）：
 *             - 凹槽：垂直居中 3px 凹陷线（Dark 上 / Light 下）；
 *             - handle：宽 12px、高 = 控件高-2 的凸起矩形（Button 底
 *               + Light 顶/左 + Dark 底/右），中心沿凹槽滑动；
 *             - 刻度：tickPosition 非 NoTicks 时按 tickInterval（0 时
 *               自动回退 pageStep→singleStep→1）从 minimum 起画短线，
 *               水平在上/下、垂直在左/右；
 *             - 值 ↔ 位置：handle 中心 x = x0 + handleW/2 +
 *               (value-min)/(max-min) * (width-handleW)；反向按拖动
 *               点（扣除按下偏移）反解 value 后钳位。
 *             交互（对标 QSlider 默认行为，P0-19 起重读样式提示）：
 *             - 点击 handle：记录拖动偏移 → setSliderDown(true) +
 *               sliderPressed，进入拖动；
 *             - 点击 handle 外凹槽：按键语义由
 *               `SH_Slider_AbsoluteSetButtons` / `SH_Slider_PageSetButtons`
 *               决定——中键（绝对定位键）= setSliderPosition 跳到点击处 +
 *               triggerAction(SliderMove) 并继续拖动；左键（翻页键）=
 *               按点击侧 triggerAction(PageStepAdd/Sub) 并布防 500/50 连发，
 *               **不进入拖动**（Qt 只在把手命中时才 setSliderDown）；
 *             - 拖动：setSliderPosition（内部发射 sliderMoved；
 *               tracking=true 时提交值发 valueChanged；**tracking=false 时
 *               只动位置，绘制/命中一律按 position**，释放才提交值）；
 *             - 释放：收连发 + setSliderDown(false) → sliderReleased；
 *             - 按下即 grabMouse、释放解除（拖动语义，XDial/XScrollBar
 *               同款）：真实鼠标拖出控件靠抓取回投，触摸合成事件不参与
 *               buttonDown 隐式抓取，触摸手势状态机转拖以「抓取者在位」
 *               续持仿真，缺抓取超阈值即转滚轮收口、拖动脱手。
 *             invertedAppearance 经 xslider_upsideDown 落到绘制端
 *             （水平 = invertedAppearance != RTL、垂直 = !invertedAppearance，
 *             对标 QSlider::initStyleOption）；invertedControls 翻转
 *             拖动方向由基类键盘/滚轮处理。
 * @author     XinYueC 团队
 ******************************************************************************/
#if XGUI_ON

#include "CXinYueConfig.h"
#if XWIDGET_ON && XABSTRACTSLIDER_ON && XSLIDER_ON

#include "XSlider.h"
#include "XStyle.h"
#include "XStyleOption.h"
#include "XWidget_Protected.h"
#include "XMemory.h"
#include "XEvent.h"
#include "XHoverEvent.h"
#if XWINDOWEVENT_ON
#include "XWindowEvent.h"
#endif /* XWINDOWEVENT_ON */
#include "XCoreApplication.h"
#include "XColor.h"
#include "XPainter.h"
#if XPALETTE_ON
#include "XPalette.h"
#endif /* XPALETTE_ON */
#include <stdint.h>

#if !XSTYLE_ON
/* 无样式层构建：XStyleOption.h 的枚举整体被 XSTYLE_ON 裁剪，但子控件
 * 标识是悬停状态机的键（与 XScrollBar.c 同款补齐，数值与
 * XStyleOption.h 的 XStyleSubControl 逐项一致）。 */
#define XStyleSC_None         0x00000000u
#define XStyleSC_SliderGroove 0x00000001u
#define XStyleSC_SliderHandle 0x00000002u
#endif /* !XSTYLE_ON */

/* handle 固定宽度（水平）/ 高度（垂直）与凹槽厚度、刻度线尺寸 */
#define XSLIDER_HANDLE_SIZE 16
#define XSLIDER_GROOVE_H    5
#define XSLIDER_TICK_SIZE   3
/* 刻度留白：Qt QSlider::sizeHint 的 const int TickSpace = 5
 * （qslider.cpp:428），每有一条刻度边就加一份厚度。 */
#define XSLIDER_TICK_SPACE  5
/* 槽长：Qt QSlider::sizeHint 的 const int SliderLength = 84
 * （qslider.cpp:428）。 */
#define XSLIDER_LENGTH      84

/* ==================== 前向声明 ==================== */
static bool VXSlider_event(XWidget* self, XEvent* event);
static void VXSlider_mousePressEvent(XWidget* self, XEvent* event);
static void VXSlider_mouseMoveEvent(XWidget* self, XEvent* event);
static void VXSlider_mouseReleaseEvent(XWidget* self, XEvent* event);
static void VXSlider_paintEvent(XWidget* self, XEvent* event);
static void VXSlider_copy(XSlider* self, const XSlider* other);
static void VXSlider_move(XSlider* self, XSlider* other);

/* ==================== 内部辅助 ==================== */

/** @brief 取指定角色颜色为 ARGB32；无调色板能力时回退纯黑。 */
static uint32_t xslider_color(const XSlider* self, XPaletteColorRole role)
{
#if XPALETTE_ON
    XPalette palette = XWidget_palette((XWidget*)self);
    XColor c = XPalette_color(&palette, XPaletteColorGroup_Current, role);
    return XColor_rgba(&c);
#else
    (void)self;
    (void)role;
    return 0xFF000000u;
#endif /* XPALETTE_ON */
}

/** @brief 基类快捷引用。 */
static XAbstractSlider* xslider_base(XSlider* self)
{
    return (XAbstractSlider*)self;
}

/** @brief 值域宽度（max-min）。 */
static int xslider_range(const XAbstractSlider* self)
{
    return self->m_max - self->m_min;
}

/** @brief Qt 口径的外观翻转位（对标 QSlider::initStyleOption
 *         qslider.cpp:113-116）：
 *         水平 = invertedAppearance != RTL；垂直 = !invertedAppearance。
 *  @note 无样式回退路径与样式选项填充共用本判定，保证绘制/命中同源。 */
static bool xslider_upsideDown(const XSlider* self)
{
    const XAbstractSlider* base = (const XAbstractSlider*)self;
    if (base->m_orientation == XGuiOrientation_Horizontal)
        return base->m_invertedAppearance !=
               (XWidget_layoutDirection((const XWidget*)self) ==
                XWidgetLayoutDirection_RightToLeft);
    return !base->m_invertedAppearance;
}

/**
 * @brief      值 → handle 中心像素（沿主轴，控件本地坐标）。
 * @details    水平：返回 handle 中心 x；垂直：返回中心 y。
 *             翻转按 xslider_upsideDown（Qt 口径：垂直缺省下→上）。
 */
static int xslider_valueToPos(const XSlider* self, int value)
{
    const XAbstractSlider* base = (const XAbstractSlider*)self;
    int span;
    int len = 0;
    if (xslider_range(base) > 0) {
        span = ((base->m_orientation ==
                     XGuiOrientation_Horizontal)
                    ? XWidget_width((XWidget*)self)
                    : XWidget_height((XWidget*)self)) - XSLIDER_HANDLE_SIZE;
        if (span < 0) span = 0;
        len = (int)(((int64_t)(value - base->m_min) * (int64_t)span) /
                    xslider_range(base));
        if (xslider_upsideDown(self)) len = span - len;
    }
    return XSLIDER_HANDLE_SIZE / 2 + len;
}

/**
 * @brief      主轴像素（handle 中心语义）→ 值（钳位）。
 * @param      pos 主轴坐标（控件本地）。
 */
static int xslider_posToValue(const XSlider* self, int pos)
{
    const XAbstractSlider* base = (const XAbstractSlider*)self;
    int span = ((base->m_orientation ==
                     XGuiOrientation_Horizontal)
                    ? XWidget_width((XWidget*)self)
                    : XWidget_height((XWidget*)self)) - XSLIDER_HANDLE_SIZE;
    int rel;
    int value;
    if (span <= 0) return base->m_min;
    rel = pos - XSLIDER_HANDLE_SIZE / 2;
    if (rel < 0) rel = 0;
    if (rel > span) rel = span;
    value = base->m_min + (int)(((int64_t)rel * (int64_t)xslider_range(base)) /
                                span);
    if (xslider_upsideDown(self))
        value = base->m_min + (base->m_max - value);
    if (value < base->m_min) value = base->m_min;
    if (value > base->m_max) value = base->m_max;
    return value;
}

/** @brief 主轴坐标（水平取 x、垂直取 y）。 */
static int xslider_pick(const XAbstractSlider* base, XPoint pos)
{
    return (base->m_orientation == XGuiOrientation_Horizontal)
               ? pos.x : pos.y;
}

/* ==================== 子控件悬停（对标 QSliderPrivate） ==================== */

/** @brief 无样式层的兜底子控件几何（与 VXSlider_paintEvent 的无样式
 *         分支**同一函数**，保证命中/绘制同源）。
 *  @details 与 XCommonStyle 的 CC_Slider 绘制常量一致：handle 沿主轴厚
 *           16px、副轴铺满控件（上下各留 1px）；groove 居中 5px 带。
 *           upsideDown/位置语义由 xslider_valueToPos 统一处理
 *           （对标 QSlider::initStyleOption 的 upsideDown + sliderPosition）。
 *  @param      self 滑块对象；可为 NULL（返回空矩形）。
 *  @param      sc   XStyleSC_SliderHandle / XStyleSC_SliderGroove。
 *  @return     控件本地坐标矩形；未知 sc 返回空矩形。
 */
static XRect xslider_fallbackSubControlRect(const XSlider* self, int sc)
{
    const XAbstractSlider* base;
    XRect out;
    int w;
    int h;
    int handlePos;
    XRect_init(&out, 0, 0, 0, 0);
    if (!self) return out;
    base = (const XAbstractSlider*)self;
    w = XWidget_width((const XWidget*)self);
    h = XWidget_height((const XWidget*)self);
    if (sc == (int)XStyleSC_SliderHandle) {
        handlePos = xslider_valueToPos(self, base->m_position);
        if (base->m_orientation == XGuiOrientation_Horizontal) {
            out.x = handlePos - XSLIDER_HANDLE_SIZE / 2;
            if (out.x < 0) out.x = 0;
            out.y = 1;
            out.width = XSLIDER_HANDLE_SIZE;
            out.height = h - 2;
        } else {
            out.x = 1;
            out.y = handlePos - XSLIDER_HANDLE_SIZE / 2;
            if (out.y < 0) out.y = 0;
            out.width = w - 2;
            out.height = XSLIDER_HANDLE_SIZE;
        }
    } else if (sc == (int)XStyleSC_SliderGroove) {
        if (base->m_orientation == XGuiOrientation_Horizontal) {
            XRect_init(&out, 1, (h - XSLIDER_GROOVE_H) / 2,
                       w - 2, XSLIDER_GROOVE_H);
        } else {
            XRect_init(&out, (w - XSLIDER_GROOVE_H) / 2, 1,
                       XSLIDER_GROOVE_H, h - 2);
        }
    }
    return out;
}

/** @brief 取 CC_Slider 子控件矩形（对标 Qt
 *         `style()->subControlRect(CC_Slider, &opt, sc, this)`，
 *         QSliderPrivate::newHoverControl 的 subControlRect 调用，
 *         qslider.cpp:146-170）。
 *  @details 样式可用时与 xcs_drawSlider / VXCommonStyle_subControlRect /
 *           XStyleSheetStyle 共用同一套公式（命中与实绘同源）；无样式
 *           时回落到 xslider_fallbackSubControlRect（paint 无样式分支
 *           也调它）。**不另写几何**。
 */
static XRect xslider_subControlRect(const XSlider* self, int sc)
{
#if XSTYLE_ON
    XStyleOption opt;
    XStyle* style;
    if (self) {
        style = XWidget_style((const XWidget*)self);
        if (style) {
            XSlider_initStyleOption(self, &opt);
            return XStyle_subControlRect_base(style, XStyleCC_Slider, &opt,
                                              sc, (const XWidget*)self);
        }
    }
#endif /* XSTYLE_ON */
    return xslider_fallbackSubControlRect(self, sc);
}

/** @brief 按 Qt QSliderPrivate::newHoverControl（qslider.cpp:146-170）的
 *         顺序重算命中：先 handle 后 groove，其余 SC_None；命中矩形写回
 *         m_hoverRect（Qt 的 hoverRect 同义）。
 *  @note  Qt 还判 SC_SliderTickmarks（qslider.cpp:163-166）；本矩阵任务
 *         口径只要求 handle/groove（其余 SC_None），刻度不参与悬停。
 */
static uint32_t xslider_newHoverControl(XSlider* self, int x, int y)
{
    XRect handleRect;
    XRect grooveRect;
    if (!self) return (uint32_t)XStyleSC_None;
    handleRect = xslider_subControlRect(self, (int)XStyleSC_SliderHandle);
    if (XRect_contains(&handleRect, x, y)) {
        self->m_hoverRect = handleRect;
        self->m_hoverSubControl = (uint32_t)XStyleSC_SliderHandle;
        return self->m_hoverSubControl;
    }
    grooveRect = xslider_subControlRect(self, (int)XStyleSC_SliderGroove);
    if (XRect_contains(&grooveRect, x, y)) {
        self->m_hoverRect = grooveRect;
        self->m_hoverSubControl = (uint32_t)XStyleSC_SliderGroove;
        return self->m_hoverSubControl;
    }
    XRect_init(&self->m_hoverRect, 0, 0, 0, 0);
    self->m_hoverSubControl = (uint32_t)XStyleSC_None;
    return self->m_hoverSubControl;
}

/** @brief 拖动期鼠标抓取（按下即抓，释放解除；对标 QWidget::grabMouse
 *         拖动语义，XDial/XScrollBar 同款）。
 * @details 真实鼠标靠按下登记的 buttonDown 隐式抓取改投即可跟手，但
 *          触摸合成事件按设计不参与该隐式抓取（见 XWidget.c
 *          dispatchPointerEvent 合成豁免注）：触摸手势状态机转拖时以
 *          「抓取者在位」为准续持左键仿真，缺抓取则超拖动阈值即转滚轮
 *          并在远点合成 RELEASE 收口——触摸拖动只跟 startDragDistance
 *          就脱手，且该远点 RELEASE 按命中派发多不落回本控件，
 *          m_sliderDown 卡死。按下即抓取消除两条分叉。 */
static void xslider_grabForDrag(XWidget* self)
{
    XWidget_grabMouse(self);
}

/* ==================== 鼠标交互（对标 QSlider） ==================== */

/** @brief 按下：按样式提示分派按键语义（对标 QSlider::mousePressEvent
 *         qslider.cpp:324-384）。
 *
 *  [P0-19] Qt 的凹槽点击语义由两个样式提示决定：
 *  - `SH_Slider_AbsoluteSetButtons`（QCommonStyle = MiddleButton）⇒
 *    **绝对定位**：`setSliderPosition` + `triggerAction(SliderMove)`，
 *    并以点击点相对新把手位置的偏移继续拖动；
 *  - `SH_Slider_PageSetButtons`（QCommonStyle = LeftButton）⇒
 *    **翻页**：按点击落在把手哪一侧发 PageStepAdd/Sub，并
 *    `setRepeatAction(action, 500, 50)` 布防长按连发，**不进入拖动**
 *    （Qt 只在 hitTest 命中 SC_SliderHandle 时才 setSliderDown）；
 *  - 其余按键忽略。
 *  旧实现「左键凹槽 = 绝对跳位、中键无响应」与 Qt 相反；样式层回报的
 *  正是 Middle/Left 这组值（XCommonStyle VXCommonStyle_styleHint）。
 *  无样式对象时按 QCommonStyle 缺省值（Middle/Left）安全回落。
 */
static void VXSlider_mousePressEvent(XWidget* self, XEvent* event)
{
    XSlider* slider = (XSlider*)self;
    XAbstractSlider* base;
    XMouseEvent* me;
    XPoint pos;
    XMouseButton button;
    int pickPos;
    int handlePos;
    int value;
    int absButtons = XMouseButton_MiddleButton; /* QCommonStyle 缺省。 */
    int pageButtons = XMouseButton_LeftButton;

    if (!slider || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS) return;
    base = xslider_base(slider);
    me = (XMouseEvent*)event;
    button = XMouseEvent_button(me);
    /* Qt 首行守卫：值域退化、或按下时已按着别的键 ⇒ 忽略。 */
    if (base->m_max == base->m_min ||
        (XMouseEvent_buttons(me) & ~(XMouseButton)button)) {
        XEvent_ignore(event);
        return;
    }
    /* 左键按下交付键盘焦点（对标 Qt QApplicationPrivate::
     * giveFocusAccordingToFocusPolicy 点击聚焦：QSlider 经
     * qslider.cpp:46 SH_Button_FocusPolicy 取 Qt::StrongFocus，点击
     * 即持焦点、方向键步进可达；XGui 无应用级点击聚焦层，沿
     * XLineEdit.c:768 / XTreeWidget.c:2038 首轮范式在按下路径显式
     * setFocus，窗口型滑块不抢焦点）。修复 night #41②：此前焦点
     * 滞留页3 行编辑，Right 被其消费，XAbstractSlider::keyPressEvent
     * 永不触达（41y_mid_r_srow.png 手柄恒 50% 实证）。 */
    if (!self->m_isWindow) XWidget_setFocus(self);
    pos = XMouseEvent_position(me);
    pickPos = xslider_pick(base, pos);
    /* 把手命中带按**句柄位置**算（P0-18：tracking=false 拖动中位置≠值，
     * 画面把手在 position 处）。 */
    handlePos = xslider_valueToPos(slider,
                                   XAbstractSlider_sliderPosition(base));
#if XSTYLE_ON
    {
        XStyle* style = XWidget_style((const XWidget*)self);
        if (style) {
            XStyleOption opt;
            XSlider_initStyleOption(slider, &opt);
            absButtons = XStyle_styleHint_base(
                style, XStyleSH_Slider_AbsoluteSetButtons, &opt, self);
            pageButtons = XStyle_styleHint_base(
                style, XStyleSH_Slider_PageSetButtons, &opt, self);
        }
    }
#endif /* XSTYLE_ON */

    if ((button & absButtons) == button) {
        /* 绝对定位：把手中心贴到点击处（与 xslider_posToValue 的
         * 「中心语义」一致），再把拖动偏移设成点击点相对**新**把手
         * 中心的偏移（Qt 的 clickOffset = pos - 新把手矩形左上）。 */
        value = xslider_posToValue(slider, pickPos);
        XAbstractSlider_setSliderPosition(base, value);
        XAbstractSlider_triggerAction(base, XAbstractSliderSliderAction_Move);
        slider->m_dragOffset = pickPos -
            xslider_valueToPos(slider, XAbstractSlider_sliderPosition(base));
        XAbstractSlider_setSliderDown(base, true);
        xslider_grabForDrag(self);
        XEvent_accept(event);
        return;
    }
    if ((button & pageButtons) == button) {
        if (pickPos >= handlePos - XSLIDER_HANDLE_SIZE / 2 &&
            pickPos <= handlePos + XSLIDER_HANDLE_SIZE / 2) {
            /* 翻页键按在把手上 ⇒ Qt hitTest 给 SC_SliderHandle，不翻页，
             * 只进入拖动并发射 sliderPressed。 */
            slider->m_dragOffset = pickPos - handlePos;
            XAbstractSlider_setSliderDown(base, true);
            xslider_grabForDrag(self);
            XEvent_accept(event);
            return;
        }
        /* 凹槽：向点击侧翻一页（Qt 用 pressValue 与 value 比较，与
         * 「点击在把手中心哪一侧」单调等价），布防 500ms/50ms 连发。 */
        {
            XAbstractSliderSliderAction action =
                (pickPos > handlePos)
                    ? XAbstractSliderSliderAction_PageStepAdd
                    : XAbstractSliderSliderAction_PageStepSub;
            XAbstractSlider_triggerAction(base, action);
            XAbstractSlider_setRepeatAction(base, action, 500, 50);
        }
        XEvent_accept(event);
        return;
    }
    XEvent_ignore(event);
}

/** @brief 拖动：按拖动偏移换算位置 → setSliderPosition（内部发射
 *         sliderMoved；tracking 时提交值）。 */
static void VXSlider_mouseMoveEvent(XWidget* self, XEvent* event)
{
    XSlider* slider = (XSlider*)self;
    XAbstractSlider* base;
    XMouseEvent* me;
    XPoint pos;
    int value;
    if (!slider || !event || XEvent_type(event) != XEVENT_TYPE_MOUSE_MOVE)
        return;
    base = xslider_base(slider);
    if (!base->m_sliderDown) { XEvent_ignore(event); return; }
    me = (XMouseEvent*)event;
    pos = XMouseEvent_position(me);
    value = xslider_posToValue(slider, xslider_pick(base, pos) -
                                           slider->m_dragOffset);
    XAbstractSlider_setSliderPosition(base, value);
    XEvent_accept(event);
}

/** @brief 释放：收连发 + setSliderDown(false)（内部发射 sliderReleased；
 *         位置≠值时提交值）。对标 QSlider::mouseReleaseEvent
 *         qslider.cpp:402-419：`pressedControl` 清空 → setRepeatAction
 *         (SliderNoAction) → 原按下若为把手才 setSliderDown(false)。
 *         [P0-19] 中键（绝对定位）同样走把手拖动，故左键/中键都接受；
 *         还有别的键按着时等最后一个释放（Qt 的 `ev->buttons()` 守卫）。 */
static void VXSlider_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    XSlider* slider = (XSlider*)self;
    XAbstractSlider* base;
    XMouseEvent* me;
    XMouseButton button;
    if (!slider || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_RELEASE) return;
    base = xslider_base(slider);
    me = (XMouseEvent*)event;
    button = XMouseEvent_button(me);
    if (button != XMouseButton_LeftButton &&
        button != XMouseButton_MiddleButton) {
        XEvent_ignore(event);
        return;
    }
    /* 还有别的键按着：等最后一个释放收口（对标 Qt 的 `ev->buttons()`
     * 守卫；X 的合成事件把 m_buttons 置为本次按键本身，故按
     * 「含其它键」判定而非「非空」）。 */
    if (XMouseEvent_buttons(me) & ~(XMouseButton)button) {
        XEvent_ignore(event);
        return;
    }
    /* 释放即收连发（翻页连按的 500/50 定时器）。 */
    XAbstractSlider_setRepeatAction(base,
                                    XAbstractSliderSliderAction_NoAction,
                                    0, 0);
    if (base->m_sliderDown) XAbstractSlider_setSliderDown(base, false);
    XWidget_releaseMouse(self);
    XEvent_accept(event);
}

/* ==================== 事件入口（对标 QSlider::event） ==================== */

/** @brief 事件总入口：HoverEnter/HoverLeave/HoverMove → 悬停子控件追踪
 *         （对标 QSlider::event 的 hover 分支，qslider.cpp:300-318：
 *         `if (const QHoverEvent *he = static_cast<const QHoverEvent *>(event))
 *              d->updateHoverControl(he->position().toPoint());`）。
 *  @details Qt 6.8 三条 hover 事件都带坐标，故三条走同一段逻辑；
 *           HoverLeave 的位置是 (-1,-1)（qapplication.cpp:2094-2095），
 *           命中必然落到 SC_None ⇒ 清空悬停态，与「指针离开」等价。
 *           处理完即 accept（Qt 的 QWidget::event 对 Hover* 有独立分支，
 *           消费后不再转 enterEvent/leaveEvent）；随后照常回落父类，
 *           保证 MOUSE_* 等事件仍走既有虚槽链。
 *           ENTER/MOUSE_MOVE 兜底：本框架的悬停合成器在指针移动派发上
 *           按 WA_Hover 父链扇出 HoverMove（XWidget.c
 *           xwidget_dispatchHoverMove，Qt qapplication.cpp:2788-2806），
 *           ENTER 链上补 HoverEnter/HoverLeave（XWindowSystemInterface.c）；
 *           兜底分支让直接注入 ENTER/MOUSE_MOVE 的旧测试与未合成 hover
 *           事件的平台路径同样能刷新命中（与 XScrollBar 同款口径）。
 *           MOUSE_MOVE 兜底只在未拖动时生效：拖动中的真实 hover 事件由
 *           上述合成器在 MOUSE_MOVE **之后**投递（此时 sliderPosition 已
 *           更新），若在本分支提前算会用上一拍的位置、把手命中滞后一拍。
 *           （Qt 的 HoverMove 合成本身不区分按键，qapplication.cpp:
 *           2790-2806；拖动态的刷新走合成路径而非本兜底。） */
static bool VXSlider_event(XWidget* self, XEvent* event)
{
    XSlider* slider = (XSlider*)self;
    if (!slider || !event)
        return XClass_Parent(XWidget, EXObject_Event,
                             bool(*)(XObject*, XEvent*))((XObject*)self,
                                                         event);
    switch (XEvent_type(event)) {
    case XEVENT_TYPE_HOVER_ENTER:
    case XEVENT_TYPE_HOVER_LEAVE:
    case XEVENT_TYPE_HOVER_MOVE: {
        XPoint pos = XHoverEvent_position((const XHoverEvent*)event);
        XSlider_updateHoverControl(slider, pos.x, pos.y);
        XEvent_accept(event);
        break;
    }
    case XEVENT_TYPE_ENTER:
#if XWINDOWEVENT_ON
        {
            XPoint p = XEnterEvent_position((const XEnterEvent*)event);
            XSlider_updateHoverControl(slider, p.x, p.y);
        }
#endif /* XWINDOWEVENT_ON */
        break;
    case XEVENT_TYPE_MOUSE_MOVE: {
        XMouseEvent* me = (XMouseEvent*)event;
        XPoint p = XMouseEvent_position(me);
        /* 拖动期不在此兜底重算（见函数头注：真实 HoverMove 在位置更新
         * 之后投递；提前算会滞后一拍）。 */
        if (!XAbstractSlider_isSliderDown((const XAbstractSlider*)slider))
            XSlider_updateHoverControl(slider, p.x, p.y);
        break;
    }
    default:
        break;
    }
    return XClass_Parent(XWidget, EXObject_Event,
                         bool(*)(XObject*, XEvent*))((XObject*)self, event);
}

/* ==================== 绘制 ==================== */

/** @brief 绘制刻度短线（tickPosition 非 NoTicks 时）。
 *  @note 按位判定 TicksAbove/TicksBelow（对标 QSlider::sizeHint 与
 *        QCommonStyle 的 `tickPosition & TicksAbove` 口径）：越界值如 9
 *        含 bit0 ⇒ 画上/左侧刻度，与 Qt 一致（此前按等值匹配会整段不画）。 */
static void VXSlider_paintTicks(XSlider* slider, XPainter* painter,
                                const XRect* r, uint32_t color)
{
    XAbstractSlider* base = xslider_base(slider);
    int interval = slider->m_tickInterval;
    int above;
    int below;
    int v;
    if (interval <= 0) {
        /* 自动间隔：pageStep → singleStep → 1（对标 QSlider 文档）。 */
        interval = base->m_pageStep > 0
                       ? base->m_pageStep
                       : (base->m_singleStep > 0 ? base->m_singleStep : 1);
    }
    above = (slider->m_tickPosition & XSliderTickPosition_TicksAbove) != 0;
    below = (slider->m_tickPosition & XSliderTickPosition_TicksBelow) != 0;
    if (!above && !below) return;

    for (v = base->m_min; v <= base->m_max; v += interval) {
        int pos = xslider_valueToPos(slider, v);
        XRect tick;
        if (base->m_orientation == XGuiOrientation_Horizontal) {
            if (above) {
                tick.x = pos - XSLIDER_TICK_SIZE / 2;
                tick.y = 1;
                tick.width = XSLIDER_TICK_SIZE;
                tick.height = XSLIDER_TICK_SIZE;
                XPainter_fillRect(painter, &tick, color);
            }
            if (below) {
                tick.x = pos - XSLIDER_TICK_SIZE / 2;
                tick.y = r->height - 1 - XSLIDER_TICK_SIZE;
                tick.width = XSLIDER_TICK_SIZE;
                tick.height = XSLIDER_TICK_SIZE;
                XPainter_fillRect(painter, &tick, color);
            }
        } else {
            if (above) {
                tick.x = 1;
                tick.y = pos - XSLIDER_TICK_SIZE / 2;
                tick.width = XSLIDER_TICK_SIZE;
                tick.height = XSLIDER_TICK_SIZE;
                XPainter_fillRect(painter, &tick, color);
            }
            if (below) {
                tick.x = r->width - 1 - XSLIDER_TICK_SIZE;
                tick.y = pos - XSLIDER_TICK_SIZE / 2;
                tick.width = XSLIDER_TICK_SIZE;
                tick.height = XSLIDER_TICK_SIZE;
                XPainter_fillRect(painter, &tick, color);
            }
        }
    }
}

#if XSTYLE_ON
/** @brief 填充滑块样式选项（对标 QSlider::initStyleOption
 *         qslider.cpp:98-127）。
 *  @details 与 Qt 逐项同口径：
 *           - `upsideDown = 水平 ? (invertedAppearance != RTL) :
 *             !invertedAppearance`，随后把 direction 固定为 LTR
 *             （Qt 原文 "we use the upsideDown option instead"）——
 *             样式层只按 upsideDown 翻转几何，不再二次镜像；
 *           - `sliderPosition = d->position`（P0-18）：句柄几何以位置为
 *             准，tracking=false 拖动期间画面跟手；扁平选项另用
 *             m_sliderPositionSet 标记「已显式填位置」。
 *           - tickPosition **原样**写入（越界值也保留，样式层按位判定）。
 */
void XSlider_initStyleOption(const XSlider* self, XStyleOption* option)
{
    const XAbstractSlider* base;
    bool horizontal;
    if (!self || !option) return;
    base = (const XAbstractSlider*)self;
    XStyleOption_initFrom(option, (const XWidget*)self);
    option->m_type = (uint8_t)XStyleCC_Slider;
    /* 对标 QStyleOptionSlider::Type = SO_Slider。 */
    option->m_optionType = XStyleOptionType_Slider;
    option->m_rect = XWidget_rect((const XWidget*)self);
    horizontal = base->m_orientation == XGuiOrientation_Horizontal;
    option->m_horizontal = horizontal;
    /* P0-17：外观翻转落到样式层可消费的 upsideDown（Qt qslider.cpp:113-116）。 */
    option->m_upsideDown = horizontal
        ? (base->m_invertedAppearance != (option->m_direction == 1))
        : (!base->m_invertedAppearance);
    /* Qt 在此把 direction 固定为 LeftToRight（翻转已由 upsideDown 表达），
     * 否则样式层 visualRect 会再镜像一次。 */
    option->m_direction = 0;
    option->m_sliderMin = base->m_min;
    option->m_sliderMax = base->m_max;
    option->m_sliderValue = base->m_value;
    /* P0-18：句柄绘制位置（与值可能分离：tracking=false 拖动中）。 */
    option->m_sliderPosition = base->m_position;
    option->m_sliderPositionSet = 1;
    option->m_sliderSingleStep = base->m_singleStep;
    option->m_sliderPageStep = base->m_pageStep;
    option->m_sliderTickInterval = self->m_tickInterval;
    /* m_sliderTickPosition 为 int（对标 Qt 的 QSlider::TickPosition 字段
     * 宽度）；调用方传 int 原值，位判定所需的低 2 位在 0..255 内无损。 */
    option->m_sliderTickPosition = self->m_tickPosition;
    option->m_state |= XWidget_isEnabled((const XWidget*)self)
        ? XStyleState_Enabled | XStyleState_Raised : 0;
    /* 对标 Qt：State_KeyboardFocusChange 由持焦控件随 State_HasFocus
     * 一并携带；样式侧把手键盘焦点高亮 outline（XCommonStyle.c
     * CC_Slider 把手段）要求 HasFocus&&KeyboardFocusChange 双位。 */
    if (XWidget_hasFocus((const XWidget*)self))
        option->m_state |= XStyleState_HasFocus |
                           XStyleState_KeyboardFocusChange;
    /* [2026-11-22 矩阵 2705] 悬停只经子控件点名表达（对标 Qt
     * QSlider::initStyleOption 的 `activeSubControls = d->hoverControl`，
     * qslider.cpp:126-129）。XStyleOption_initFrom 会按 WA_UnderMouse
     * 置整控件 MouseOver，这里先撤掉，只有命中的具体子控件才恢复
     * ——否则「指针在控件内但不在 handle/groove」仍会被样式层当成
     * 整控件悬停（XStyleOption.h 的 m_hoverSubControl 消费契约要求
     * State_MouseOver + 点名位同时成立）。XSlider 没有 pressedControl
     * 状态机，按压/焦点等既有状态位保持不变。 */
    option->m_state &= ~(uint32_t)XStyleState_MouseOver;
    option->m_hoverSubControl = self->m_hoverSubControl;
    if (self->m_hoverSubControl != (uint32_t)XStyleSC_None &&
        XWidget_isEnabled((const XWidget*)self))
        option->m_state |= XStyleState_MouseOver;
}
#endif /* XSTYLE_ON */

/** @brief 绘制凹槽 + handle + 刻度（水平/垂直）。 */
static void VXSlider_paintEvent(XWidget* self, XEvent* event)
{
    XSlider* slider = (XSlider*)self;
    XAbstractSlider* base;
    XPainter painter;
    XImage* image;
    XPoint offset;
    XRect r = XWidget_rect(self);
    uint32_t baseColor;
    uint32_t dark;
    uint32_t light;
    uint32_t button;
    int handlePos;
    XRect groove;
    XRect handle;
    (void)event;
    if (!slider || r.width <= 2 || r.height <= 2) return;
    base    = xslider_base(slider);

    r.x = 0; r.y = 0;
    baseColor = xslider_color(slider, XPaletteColorRole_Base);
    dark      = xslider_color(slider, XPaletteColorRole_Dark);
    light     = xslider_color(slider, XPaletteColorRole_Light);
    button    = xslider_color(slider, XPaletteColorRole_Button);
    /* 把手位置取 sliderPosition（P0-18）：tracking=false 拖动期间画面
     * 跟手，释放时才提交到 value。 */
    handlePos = xslider_valueToPos(slider,
                                   XAbstractSlider_sliderPosition(base));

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

#if XSTYLE_ON
    if (XWidget_style((const XWidget*)self) != NULL) {
        /* Fusion/公共风格接管：凹槽/子页高亮/刻度/把手走 CC_Slider。 */
        XStyle* style = XWidget_style((const XWidget*)self);
        XStyleOption opt;
        XSlider_initStyleOption(slider, &opt);
#if XPALETTE_ON
        opt.m_palette = XWidget_palette(self);
#endif
        XStyle_drawComplexControl_base(style, XStyleCC_Slider, &opt,
                                       &painter, self);
        XPainter_end(&painter);
        XPainter_deinit(&painter);
        return;
    }
#endif /* XSTYLE_ON */
    /* [2026-11-22 矩阵 2705] 无样式分支的凹槽/把手几何与
     * xslider_subControlRect 共用 xslider_fallbackSubControlRect——
     * 命中矩形与实绘几何同源，不再各写一套公式。 */
    groove = xslider_fallbackSubControlRect(
        slider, (int)XStyleSC_SliderGroove);
    handle = xslider_fallbackSubControlRect(
        slider, (int)XStyleSC_SliderHandle);

    /* 凹槽：Base 底 + Dark 1px 边框（凹陷），已走过部分填 Highlight
     * （对标 Fusion 风格 sub-page 高亮）。 */
    XPainter_fillRect(&painter, &groove, baseColor);
    {
        XRect line;
        line = groove;
        line.height = 1;
        XPainter_fillRect(&painter, &line, dark);
        line = groove;
        line.y = groove.y + groove.height - 1;
        line.height = 1;
        XPainter_fillRect(&painter, &line, dark);
        line = groove;
        line.width = 1;
        XPainter_fillRect(&painter, &line, dark);
        line = groove;
        line.x = groove.x + groove.width - 1;
        line.width = 1;
        XPainter_fillRect(&painter, &line, dark);
    }
    {
        /* 子页高亮：从凹槽起点到 handle 中心（仅水平/垂直主方向）。 */
        uint32_t highlight = xslider_color(slider, XPaletteColorRole_Highlight);
        XRect sub = groove;
        if (base->m_orientation == XGuiOrientation_Vertical) {
            int h = handlePos - sub.y;
            if (h > 0) {
                if (h > sub.height) h = sub.height;
                sub.height = h;
                XPainter_fillRect(&painter, &sub, highlight);
            }
        } else {
            int wgt = handlePos - sub.x;
            if (wgt > 0) {
                if (wgt > sub.width) wgt = sub.width;
                sub.width = wgt;
                XPainter_fillRect(&painter, &sub, highlight);
            }
        }
    }

    /* 刻度线（在 handle 之下绘制）。 */
    VXSlider_paintTicks(slider, &painter, &r, dark);

    /* handle：Button 底 + Light 顶/左 + Dark 底/右（凸起）。 */
    if (handle.x < r.x) handle.x = r.x;
    if (handle.y < r.y) handle.y = r.y;
    XPainter_fillRect(&painter, &handle, button);
    {
        XRect e = handle;
        e.height = 1;
        XPainter_fillRect(&painter, &e, light);
        e = handle; e.width = 1;
        XPainter_fillRect(&painter, &e, light);
        e = handle; e.x = handle.x + handle.width - 1; e.width = 1;
        XPainter_fillRect(&painter, &e, dark);
        e = handle; e.y = handle.y + handle.height - 1; e.height = 1;
        XPainter_fillRect(&painter, &e, dark);
    }
    XPainter_end(&painter);
    XPainter_deinit(&painter);
}

/** @brief 深拷贝：基类 XAbstractSlider 深拷贝后复制刻度字段。 */
static void VXSlider_copy(XSlider* self, const XSlider* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XSlider_init(self, NULL, 0);
    XClass_Parent(XAbstractSlider, EXClass_Copy,
                  void(*)(XAbstractSlider*, const XAbstractSlider*))(
        (XAbstractSlider*)self, (const XAbstractSlider*)other);
    self->m_tickPosition = other->m_tickPosition;
    self->m_tickInterval = other->m_tickInterval;
    self->m_dragOffset = 0; /* 拖动偏移为瞬态，不复制。 */
    /* 悬停为瞬态，不复制（对标 Qt 的私有 hoverControl 不入拷贝）。 */
    self->m_hoverSubControl = (uint32_t)XStyleSC_None;
    XRect_init(&self->m_hoverRect, 0, 0, 0, 0);
}

/** @brief 移动语义：基类移动后转移刻度字段，源对象归构造默认值。 */
static void VXSlider_move(XSlider* self, XSlider* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XSlider_init(self, NULL, 0);
    XClass_Parent(XAbstractSlider, EXClass_Move,
                  void(*)(XAbstractSlider*, XAbstractSlider*))(
        (XAbstractSlider*)self, (XAbstractSlider*)other);
    self->m_tickPosition = other->m_tickPosition;
    self->m_tickInterval = other->m_tickInterval;
    self->m_dragOffset = 0;
    self->m_hoverSubControl = (uint32_t)XStyleSC_None;
    XRect_init(&self->m_hoverRect, 0, 0, 0, 0);
    other->m_tickPosition = XSliderTickPosition_NoTicks;
    other->m_tickInterval = 0;
    other->m_dragOffset = 0;
    other->m_hoverSubControl = (uint32_t)XStyleSC_None;
    XRect_init(&other->m_hoverRect, 0, 0, 0, 0);
}

/* ==================== 尺寸提示（对标 Qt QSlider） ==================== */

/** @brief 刷新尺寸提示（sizeHint + minimumSizeHint）。
 *  @details 对标 Qt 6.8.3 QSlider::sizeHint（qslider.cpp:424-445）：
 *           槽长 84（Qt 的 SliderLength 常量）+ 厚度
 *           （PM_SliderThickness；刻度每占一条边再加 TickSpace=5），
 *           水平方向时宽=槽长、高=厚度；再经样式 CT_Slider 收口。
 *           minimumSizeHint 同 Qt（qslider.cpp:447-460）：取 sizeHint
 *           但主轴回落到 PM_SliderLength（其余轴含刻度留白不变）。
 *  @note    此前本类**既无 sizeHint 也无 minimumSizeHint** ⇒ 布局
 *           条目首选/最小尺寸皆为 0：放进盒布局竖排时控件高度塌 0
 *           （不可见，同 XSpinBox 2026-10-27 的暴露面）。 */
static void xslider_updateSizeHint(XSlider* self)
{
    XSize hint;
    XSize minHint;
    XStyleOption opt;
    int thick;
    int length = XSLIDER_LENGTH;
    int w;
    int h;
    bool horizontal;
    bool ticksAbove;
    bool ticksBelow;
    if (!self) return;
    horizontal = XAbstractSlider_orientation((XAbstractSlider*)self) ==
                XGuiOrientation_Horizontal;
    XStyleOption_init(&opt, XStyleCT_Slider);
    opt.m_horizontal = horizontal ? 1 : 0;
    opt.m_sliderMin = 0;
    opt.m_sliderMax = 0;
    opt.m_sliderValue = 0;
    opt.m_sliderTickPosition = (int)self->m_tickPosition;
    opt.m_sliderTickInterval = self->m_tickInterval;
    thick = XStyle_pixelMetric_base(XWidget_style((const XWidget*)self),
                                    XStylePM_SliderThickness, &opt);
    if (thick <= 0) thick = 16;
    /* 对标 Qt qslider.cpp:428-440：刻度每占一条边，厚度加 TickSpace
     * （Qt 6.8 实测 84x15 → TicksAbove 84x20 → Both 84x25；Windows 风格
     * 16→21/26，可见是常量 5 而非按 PM_SliderLength 折算）。判定用
     * **位与**（Qt 原文 `d->tickPosition & TicksAbove`）——越界值 9 的
     * bit0 同样加一份厚度。 */
    ticksAbove = (self->m_tickPosition & XSliderTickPosition_TicksAbove) != 0;
    ticksBelow = (self->m_tickPosition & XSliderTickPosition_TicksBelow) != 0;
    if (ticksAbove) thick += XSLIDER_TICK_SPACE;
    if (ticksBelow) thick += XSLIDER_TICK_SPACE;
    w = horizontal ? length : thick;
    h = horizontal ? thick : length;
    {
        XSize content;
        XSize_init(&content, w, h);
        hint = XStyle_sizeFromContents_base(XWidget_style((const XWidget*)self),
                                            XStyleCT_Slider, &opt, content);
    }
    XWidget_setSizeHint((XWidget*)self, &hint);
    /* minimumSizeHint（qslider.cpp:447-460）：主轴回落到 PM_SliderLength，
     * 另一轴保持含刻度留白的厚度（Qt 实测竖直 TicksAbove 20x15、水平
     * TicksAbove 15x20）。 */
    minHint = hint;
    {
        int minLen = XStyle_pixelMetric_base(XWidget_style((const XWidget*)self),
                                             XStylePM_SliderLength, &opt);
        if (minLen <= 0) minLen = 16;
        if (horizontal) minHint.width = minLen;
        else minHint.height = minLen;
    }
    XWidget_setMinimumSizeHint((XWidget*)self, &minHint);
}

/* ==================== 生命周期 ==================== */

/* update 函数定义在后段，此处先声明供槽桥接调用。 */
static void xslider_updateSizeHint(XSlider* self);

/* SizeHint 虚槽桥接（对标 Qt 的 sizeHint 虚函数）：先按当前内容
   重算缓存，再读回，等价「查询时重算」语义。 */
static XSize VXSlider_sizeHintSlot(const XWidget* self);
static XSize VXSlider_minimumSizeHintSlot(const XWidget* self);

static XSize VXSlider_sizeHintSlot(const XWidget* self)
{
    if (!self) { XSize out; XSize_init(&out, -1, -1); return out; }
    xslider_updateSizeHint((XSlider*)self);
    return XClass_Parent(XWidget, EXWidget_SizeHint,
                         XSize (*)(const XWidget*))(self);
}

static XSize VXSlider_minimumSizeHintSlot(const XWidget* self)
{
    if (!self) { XSize out; XSize_init(&out, -1, -1); return out; }
    xslider_updateSizeHint((XSlider*)self);
    return XClass_Parent(XWidget, EXWidget_MinimumSizeHint,
                         XSize (*)(const XWidget*))(self);
}

XVtable* XSlider_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XSlider)
    XVTABLE_INHERIT_XCLASS(XAbstractSlider);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_SizeHint, VXSlider_sizeHintSlot);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MinimumSizeHint, VXSlider_minimumSizeHintSlot);

    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent, VXSlider_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent, VXSlider_mouseMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent, VXSlider_mouseReleaseEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VXSlider_paintEvent);
    /* [2026-11-22 矩阵 2705] 对标 QSlider::event 的 Hover* 分支
     * （qslider.cpp:300-318）；其余事件回落父类，MOUSE_* 虚槽链不变。 */
    XVTABLE_OVERLOAD_DEFAULT(EXObject_Event, VXSlider_event);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXSlider_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXSlider_move);

    return XVTABLE_DEFAULT;
}

void XSlider_init(XSlider* self, XWidget* parent, XWidgetFlags flags)
{
    /* 缺省垂直——对齐 Qt 6.8 `QSlider(QWidget*)` 委托
     * `QSlider(Qt::Vertical, parent)`（qslider.cpp:253-255，实测方向=2）。
     * 需要水平的调用方显式用 XSlider_init_2(Horizontal, ...)。 */
    XSlider_init_2(self, XGuiOrientation_Vertical, parent, flags);
}

void XSlider_init_2(XSlider* self, int orientation, XWidget* parent,
                    XWidgetFlags flags)
{
    XWidgetSizePolicy policy;
    if (!self) return;
    if (orientation != XGuiOrientation_Vertical)
        orientation = XGuiOrientation_Horizontal;
    XAbstractSlider_init((XAbstractSlider*)self, parent, flags);
    XAbstractSlider_setOrientation((XAbstractSlider*)self, orientation);
    XClassSetVtable(self, XSlider);

    self->m_tickPosition = XSliderTickPosition_NoTicks;
    self->m_tickInterval = 0;
    self->m_dragOffset = 0;
    /* [2026-11-22 矩阵 2705] 对标 QSliderPrivate 的 hover 初值：
     * `hoverControl = SC_None`（qslider.cpp:44）；hoverRect 由成员声明
     * 缺省构造为空 QRect（qslider.cpp:35）。 */
    self->m_hoverSubControl = (uint32_t)XStyleSC_None;
    XRect_init(&self->m_hoverRect, 0, 0, 0, 0);
    /* 对标 Qt QSliderPrivate::init 的
     * setFocusPolicy(style()->styleHint(SH_Button_FocusPolicy))
     * （QCommonStyle 该 hint 恒为 Qt::StrongFocus）：滑块可经 Tab/
     * 点击取得焦点并接受方向键步进——修复 night #41：默认 NoFocus
     * 使 Tab 焦点链跳过滑块、XAbstractSlider::keyPressEvent 的方向
     * 键步进永不触发。 */
    XWidget_setFocusPolicy((XWidget*)self, XWidgetFocusPolicy_StrongFocus);
    /* 悬停外观 opt-in（对标 Qt polish 的 WA_Hover 收口）：
     * HoverEnter/HoverLeave/HoverMove 经 VXSlider_event 追踪
     * handle/groove 命中，绘制只对该子控件点名悬停（矩阵 2705）。 */
    XWidget_setAttribute((XWidget*)self, XWidgetAttribute_Hover, true);
    /* 对标 QSliderPrivate::init（qslider.cpp:57-63）：QSizePolicy sp(
     * Expanding, Fixed, Slider)，垂直方向转置；随后把 OwnSizePolicy
     * **清回 false**（Qt 同函数末尾），使后续 setOrientation 继续按
     * 转置跟随。两参 setSizePolicy 会丢 controlType，故用 Full 版。 */
    policy = XWidgetSizePolicy_create_ex(XWidgetSizePolicy_Expanding,
                                         XWidgetSizePolicy_Fixed,
                                         XWidgetSizePolicyControl_Slider);
    if (orientation == XGuiOrientation_Vertical)
        policy = XWidgetSizePolicy_transposed(&policy);
    XWidget_setSizePolicyFull((XWidget*)self, &policy);
    XWidget_setAttribute((XWidget*)self,
                         XWidgetAttribute_WState_OwnSizePolicy, false);
    xslider_updateSizeHint(self);
}

XSlider* XSlider_create_ex(XMemoryType memory, XWidget* parent,
                           XWidgetFlags flags)
{
    XSlider* self = (XSlider*)XMemory_malloc(sizeof(XSlider), memory);
    if (!self) return NULL;
    XSlider_init(self, parent, flags);
    Set_Class_Memory(self, memory); Set_Class_IsHeap(self, true);
    return self;
}

XSlider* XSlider_create_ex_2(XMemoryType memory, int orientation,
                             XWidget* parent, XWidgetFlags flags)
{
    XSlider* self = (XSlider*)XMemory_malloc(sizeof(XSlider), memory);
    if (!self) return NULL;
    XSlider_init_2(self, orientation, parent, flags);
    Set_Class_Memory(self, memory); Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 刻度（对标 QSlider） ==================== */

int XSlider_tickPosition(const XSlider* self)
{
    return self ? self->m_tickPosition : XSliderTickPosition_NoTicks;
}

void XSlider_setTickPosition(XSlider* self, int position)
{
    if (!self || self->m_tickPosition == position) return;
    /* 对标 QSlider::setTickPosition（qslider.cpp:472-479）：Qt **不校验**
     * 枚举范围，原样存 int（实测 setTickPosition(9) 读回 9）。绘制/尺寸
     * 提示按位判定（&TicksAbove / &TicksBelow），越界值自然落到「含该位
     * 就画那一边」，与 Qt 一致。 */
    self->m_tickPosition = position;
    /* 刻度位置参与 sizeHint（每多一条刻度边厚度 +TickSpace，见
     * xslider_updateSizeHint），故这里同时刷缓存并通知布局重算。 */
    xslider_updateSizeHint(self);
    XWidget_updateGeometry((XWidget*)self);
    XWidget_update((XWidget*)self);
}

int XSlider_tickInterval(const XSlider* self)
{
    return self ? self->m_tickInterval : 0;
}

void XSlider_setTickInterval(XSlider* self, int interval)
{
    if (!self) return;
    if (interval < 0) interval = 0; /* Qt：qMax(0, ts)。 */
    if (self->m_tickInterval == interval) return;
    self->m_tickInterval = interval;
    XWidget_update((XWidget*)self);
}

/* ==================== 子控件悬停（对标 QSliderPrivate） ==================== */

int XSlider_hoverControl(const XSlider* self)
{
    return self ? (int)self->m_hoverSubControl : (int)XStyleSC_None;
}

bool XSlider_updateHoverControl(XSlider* self, int x, int y)
{
    uint32_t lastHoverControl;
    XRect lastHoverRect;
    bool doesHover;
    if (!self) return false;
    /* Qt :135-136 快照旧值 + 读 WA_Hover。 */
    lastHoverControl = self->m_hoverSubControl;
    lastHoverRect = self->m_hoverRect;
    doesHover = XWidget_testAttribute((const XWidget*)self,
                                      XWidgetAttribute_Hover);
    if (lastHoverControl != xslider_newHoverControl(self, x, y) && doesHover) {
        /* Qt :137-140：先 update(旧矩形) 再 update(新矩形)——两段标脏。
         * 空矩形按 XWidget_updateRect 的 addDirty 语义（宽或高 <=0
         * 不入账），故直接调不会产生伪脏区。 */
        if (lastHoverRect.width > 0 && lastHoverRect.height > 0)
            XWidget_updateRect((XWidget*)self, &lastHoverRect);
        if (self->m_hoverRect.width > 0 && self->m_hoverRect.height > 0)
            XWidget_updateRect((XWidget*)self, &self->m_hoverRect);
        return true;
    }
    /* Qt :142：`return !doesHover;`——未声明 Hover 属性时返回 true
     * （调用方据此不额外标脏）；注意命中状态仍已在左侧调用中更新
     * （Qt 的 `newHoverControl(pos)` 位于 `&&` 左侧，短路求值不跳过）。 */
    return !doesHover;
}

#endif /* XWIDGET_ON && XABSTRACTSLIDER_ON && XSLIDER_ON */

#endif /* XGUI_ON */
