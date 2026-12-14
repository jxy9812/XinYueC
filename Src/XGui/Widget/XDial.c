/**
 * @file       XDial.c
 * @brief      XDial 旋钮控件实现（对标 Qt 6.8 QDial）。
 * @details    绘制：圆形凹槽（Dark/Light 立体描边）+ 值指示针（从圆心
 *             指向当前角度）+ notchesVisible 时按 notchTarget 沿圆周
 *             布置刻度短线。角度映射对标 QCommonStyle::calcArrow：
 *             数学角 240°（左下）起、顺时针扫 300°（屏上视觉为左下→上→
 *             右下，缺口在底部），即 `240 - 300×frac`；`frac` 由**句柄
 *             位置**（sliderPosition，P0-18）求得，invertedAppearance 时
 *             镜像为 `1-frac`（P0-17：QDial 的 upsideDown =
 *             !invertedAppearance，qdial.cpp:92）。wrapping 时越界环绕。
 *             鼠标：按下进入拖动（sliderPressed），按当前角度反解位置实时
 *             提交（tracking），释放结束。
 * @author     XinYueC 团队
 ******************************************************************************/
#if XGUI_ON

#include "CXinYueConfig.h"

#include "XAlgorithm.h"
#if XWIDGET_ON && XABSTRACTSLIDER_ON && XDIAL_ON

#include "XDial.h"
#include "XStyle.h"
#include "XStyleOption.h"
#include "XWidget_Protected.h"
#include "XPainter.h"
#include "XMemory.h"
#include "XEvent.h"
#include "XCoreApplication.h"
#include "XColor.h"
#include <math.h>
#if XPALETTE_ON
#include "XPalette.h"
#endif /* XPALETTE_ON */

/* 行程角（度）：对标 QCommonStyle::calcArrow/calcLines——
 * 数学角 240°（屏幕左下）起，顺时针（数学角递减）扫 300°，
 * 缺口位于底部。 */
#define XDIAL_START_ANGLE   (240.0)
#define XDIAL_SWEEP_ANGLE   (300.0)
#define XDIAL_HANDLE_LEN    8

/* ==================== 前向声明 ==================== */
static void VXDial_paintEvent(XWidget* self, XEvent* event);
static void VXDial_mousePressEvent(XWidget* self, XEvent* event);
static void VXDial_mouseMoveEvent(XWidget* self, XEvent* event);
static void VXDial_mouseReleaseEvent(XWidget* self, XEvent* event);
static void VXDial_changeEvent(XWidget* self, XEvent* event);
static void VXDial_copy(XDial* self, const XDial* other);
static void VXDial_move(XDial* self, XDial* other);

/* ==================== 前置声明 ==================== */
static int xdial_notchCount(const XDial* self);
static int VXDial_bound(XDial* self, int val);

/* ==================== 内部辅助 ==================== */

/** @brief 取指定角色颜色为 ARGB32；无调色板能力时回退纯黑。 */
static uint32_t xdial_color(const XDial* self, XPaletteColorRole role)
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

/** @brief 值 → 角度（度；0°=右，逆时针为正的数学角）。
 *  @details 位置参数为**句柄位置**（sliderPosition，P0-18），
 *           invertedAppearance 时镜像（Qt calcArrow 的
 *           `currentSliderPosition = upsideDown ? sliderPosition :
 *           (maximum - sliderPosition)`；QDial 的
 *           `upsideDown = !invertedAppearance`，qdial.cpp:92——故
 *           invertedAppearance=true ⇒ frac 翻成 1-frac）。 */
static double xdial_valueToAngle(const XDial* self, int position)
{
    int range = XAbstractSlider_maximum((const XAbstractSlider*)self) -
                XAbstractSlider_minimum((const XAbstractSlider*)self);
    double frac;
    if (range <= 0) return XDIAL_START_ANGLE;
    frac = (double)(position - XAbstractSlider_minimum((const XAbstractSlider*)self)) /
           (double)range;
    if (frac < 0.0) frac = 0.0;
    if (frac > 1.0) frac = 1.0;
    if (self->m_base.m_invertedAppearance) frac = 1.0 - frac;
    /* 屏幕顺时针 = 数学角递减（对标 calcArrow 的 a = (8π - Δ·10π/range)/6）。 */
    return XDIAL_START_ANGLE - frac * XDIAL_SWEEP_ANGLE;
}

/** @brief 点击坐标 → 值（对标 QDialPrivate::valueFromPoint，qdial.cpp:106-139）。
 *  @details 与 Qt 逐行同构：
 *           1) a = atan2(h/2 - y, x - w/2)（数学角，y 向上）；a < -π/2
 *              时 +2π 归一到 [-π/2, 3π/2)；
 *           2) minimum<0 时把值域平移到 0 起点算角度，最后再平移回来；
 *           3) wrapping：整圆 360°（3π/2 为零点）映射；非 wrapping：300°
 *              行程（4π/3 为零点，分母 10π/6），越界部分由 bound 钳位；
 *           4) invertedAppearance 时取 maximum - bound(v) 镜像。
 *          **修复**：旧实现 wrapping 分支仍按 300° 行程（240° 起点）
 *          折算 ⇒ 3 点方向 wrapping 表盘读数偏 5 个百分点（0.8r vs Qt
 *          0.75r）、6 点方向反向（X=min 对 Qt=max 端的映射错位）；同时
 *          旧实现没有 invertedAppearance 镜像与负数起点平移。 */
static int xdial_posToValue(const XDial* self, const XPoint* pos)
{
    const XAbstractSlider* base = (const XAbstractSlider*)self;
    const double pi = 3.14159265358979323846;
    double yy = XWidget_height((XWidget*)self) / 2.0 - (double)pos->y;
    double xx = (double)pos->x - XWidget_width((XWidget*)self) / 2.0;
    double a = (xx != 0.0 || yy != 0.0) ? atan2(yy, xx) : 0.0;
    int dist = 0;
    int minv = base->m_min;
    int maxv = base->m_max;
    int r;
    int v;
    if (a < -pi / 2.0) a += pi * 2.0;
    if (base->m_min < 0) {
        dist = -base->m_min;
        minv = 0;
        maxv = base->m_max + dist;
    }
    r = maxv - minv;
    if (self->m_wrapping) {
        v = (int)(0.5 + (double)minv +
                  (double)r * (pi * 3.0 / 2.0 - a) / (2.0 * pi));
    } else {
        v = (int)(0.5 + (double)minv +
                  (double)r * (pi * 4.0 / 3.0 - a) / (pi * 10.0 / 6.0));
    }
    if (dist > 0) v -= dist;
    if (!base->m_invertedAppearance)
        return XAbstractSlider_bound_base((XAbstractSlider*)self, v);
    return base->m_max - XAbstractSlider_bound_base((XAbstractSlider*)self, v);
}

/* ==================== 虚槽实现 ==================== */

/** @brief 绘制：对标 QCommonStyle::drawComplexControl(CC_Dial)——
 *         刻度线（windowText）、表盘圆（背景色填充）、凹槽双弧
 *         （dark 左上/light 右下）、三角指示箭头（button 填充 +
 *         light/dark 描边，随值旋转）、聚焦框省略。 */
static void VXDial_paintEvent(XWidget* self, XEvent* event)
{
    XDial* dial = (XDial*)self;
    XPainter painter;
    XImage* image;
    XPoint offset;
    XRect r = XWidget_rect(self);
    uint32_t dark;
    uint32_t light;
    uint32_t button;
    uint32_t windowText;
    uint32_t base;
    int width;
    int height;
    int radius;
    int bigLine;
    int i;
    int notchCount;
    int len;
    int back;
    double angleRad;
    double ca;
    double sa;
    XPoint arrow[3];
    XRect br;
    if (!dial || r.width <= 8 || r.height <= 8) return;
    r.x = 0; r.y = 0;
    dark       = xdial_color(dial, XPaletteColorRole_Dark);
    light      = xdial_color(dial, XPaletteColorRole_Light);
    button     = xdial_color(dial, XPaletteColorRole_Button);
    windowText = xdial_color(dial, XPaletteColorRole_WindowText);
    base       = xdial_color(dial, XPaletteColorRole_Base);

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
        /* Fusion/公共风格接管：表盘绘制走 CC_Dial（刻度/圆/双弧/箭头
         * 描边分区完整复刻）。 */
        XStyle* style = XWidget_style((const XWidget*)self);
        XStyleOption opt;
        XStyleOption_init(&opt, XStyleCC_Dial);
        opt.m_rect = r;
        opt.m_state = XWidget_isEnabled(self)
            ? XStyleState_Enabled | XStyleState_Raised : 0;
        if (XWidget_hasFocus(self))
            opt.m_state |= XStyleState_HasFocus;
        if (XWidget_underMouse(self) && XWidget_isEnabled(self))
            opt.m_state |= XStyleState_MouseOver;
        opt.m_dialWrapping = dial->m_wrapping;
        opt.m_notchesVisible = dial->m_notchesVisible;
        /* 刻度数换算：XCommonStyle.c:1374 目前按“刻度数”消费
         * m_notchSize（其内部按 i/notchCount 均分角度），而 Qt 侧该字段
         * 是 tickInterval（qdial.cpp:103）。此处显式换算为
         * (max+ns-1-min)/ns（= QStyleHelper::calcLines 的 notches），
         * 使几何与 Qt 一致；待样式层切到 tickInterval 口径后可去掉
         * 本换算。 */
        opt.m_notchSize = xdial_notchCount(dial);
        opt.m_pageStep = XAbstractSlider_pageStep(
            (const XAbstractSlider*)dial);
        opt.m_sliderMin = XAbstractSlider_minimum(
            (const XAbstractSlider*)dial);
        opt.m_sliderMax = XAbstractSlider_maximum(
            (const XAbstractSlider*)dial);
        opt.m_sliderValue = XAbstractSlider_value(
            (const XAbstractSlider*)dial);
        /* P0-17/P0-18：指针角度以句柄位置为准并支持外观翻转
         * （QDial 的 upsideDown = !invertedAppearance，qdial.cpp:92）。 */
        opt.m_sliderPosition = XAbstractSlider_sliderPosition(
            (const XAbstractSlider*)dial);
        opt.m_sliderPositionSet = 1;
        opt.m_upsideDown = !dial->m_base.m_invertedAppearance;
#if XPALETTE_ON
        opt.m_palette = XWidget_palette(self);
#endif
        XStyle_drawComplexControl_base(style, XStyleCC_Dial, &opt,
                                       &painter, self);
        XPainter_end(&painter);
        XPainter_deinit(&painter);
        return;
    }
#endif /* XSTYLE_ON */
    width  = r.width;
    height = r.height;
    radius = (width < height ? width : height) / 2;
    bigLine = radius / 6;
    if (bigLine < 4) bigLine = 4;
    if (bigLine > radius / 2) bigLine = radius / 2;
    br.x = radius / 6 + (width - 2 * radius) / 2 + 1;
    br.y = radius / 6 + (height - 2 * radius) / 2 + 1;
    br.width  = radius * 2 - 2 * (radius / 6) - 2;
    br.height = br.width;
    {
        int bcx = br.x + br.width / 2;
        int bcy = br.y + br.height / 2;
        int br2 = br.width / 2;

        /* 1) 刻度线：窗口文本色，从 (r-bigLine) 到 r（对标
         *    QStyleHelper::calcLines + SC_DialTickmarks）。 */
        notchCount = xdial_notchCount(dial);
        if (dial->m_notchesVisible && notchCount > 0) {
            int smallLine = bigLine / 2;
            int pageStep = XAbstractSlider_pageStep(
                (const XAbstractSlider*)dial);
            /* 刻度间隔（tickInterval，= notchSize）：大线判定按
             * (ns × i) % pageStep，与 QStyleHelper::calcLines
             * (qstylehelper.cpp:222) 同构。 */
            int ns = XDial_notchSize(dial);
            XPainter_setPen(&painter, windowText);
            for (i = 0; i <= notchCount; ++i) {
                bool big = (i == 0) ||
                    (((ns * i) % (pageStep ? pageStep : 1)) == 0);
                int inner = big ? (br2 - bigLine)
                                : (br2 - 1 - smallLine);
                int outer = big ? br2 : (br2 - 1);
                double a = (XDIAL_START_ANGLE +
                            XDIAL_SWEEP_ANGLE * i / notchCount) *
                           3.14159265358979323846 / 180.0;
                double c = cos(a);
                double sn = -sin(a);
                XPainter_drawLine(&painter,
                                  (int)(bcx + inner * c),
                                  (int)(bcy + inner * sn),
                                  (int)(bcx + outer * c),
                                  (int)(bcy + outer * sn));
            }
        }

        /* 2) 表盘圆：Base 色填充（对标 drawEllipse(br) + 背景色画刷）；
         *    shape 关闭的裁剪构建退化为扫描线圆。 */
        XPainter_setBrush(&painter, base);
        XPainter_setPen(&painter, base);
#if XPAINTER_SHAPE_ON
        XPainter_drawEllipse(&painter, &br);
#else
        {
            int rc = br.width / 2;
            int bcx = br.x + rc;
            int bcy = br.y + rc;
            int dy;
            for (dy = -rc; dy <= rc; ++dy) {
                int dx = (int)(sqrt((double)(rc * rc - dy * dy)));
                if (dx < 1) continue;
                XPainter_drawLine(&painter, bcx - dx, bcy + dy,
                                  bcx + dx, bcy + dy);
            }
        }
#endif

        /* 3) 凹槽双弧：dark 左上半 / light 右下半（对标 drawArc
         *    60*16,180*16 与 240*16,180*16 的 3D 凹陷效果）。 */
#if XPAINTER_SHAPE_ON
        XPainter_setPen(&painter, dark);
        XPainter_drawArc(&painter, &br, 60 * 16, 180 * 16);
        XPainter_setPen(&painter, light);
        XPainter_drawArc(&painter, &br, 240 * 16, 180 * 16);
#endif

        /* 4) 三角指示箭头（对标 calcArrow + drawPolygon）：tip 指向
         *    当前**句柄位置**角度（P0-18：tracking=false 拖动时指针跟手），
         *    底边两角在 ±150°，填 Button 色。 */
        angleRad = xdial_valueToAngle(
            dial, XAbstractSlider_sliderPosition(
                      (const XAbstractSlider*)dial)) *
            3.14159265358979323846 / 180.0;
        ca = cos(angleRad);
        sa = -sin(angleRad);
        len = br2 - bigLine - 5;
        if (len < 5) len = 5;
        back = len / 2;
        arrow[0].x = (int)(bcx + len * ca);
        arrow[0].y = (int)(bcy + len * sa);
        arrow[1].x = (int)(bcx + back * cos(angleRad + 3.14159265358979323846 * 5.0 / 6.0));
        arrow[1].y = (int)(bcy + back * -sin(angleRad + 3.14159265358979323846 * 5.0 / 6.0));
        arrow[2].x = (int)(bcx + back * cos(angleRad - 3.14159265358979323846 * 5.0 / 6.0));
        arrow[2].y = (int)(bcy + back * -sin(angleRad - 3.14159265358979323846 * 5.0 / 6.0));
        XPainter_setBrush(&painter, button);
        XPainter_setPen(&painter, dark);
#if XPAINTER_POLYGON_ON
        XPainter_drawConvexPolygon(&painter, arrow, 3);
#else
        XPainter_drawLine(&painter, arrow[0].x, arrow[0].y,
                          arrow[1].x, arrow[1].y);
        XPainter_drawLine(&painter, arrow[1].x, arrow[1].y,
                          arrow[2].x, arrow[2].y);
        XPainter_drawLine(&painter, arrow[2].x, arrow[2].y,
                          arrow[0].x, arrow[0].y);
#endif
        /* 箭头描边：按箭头角度分区选 light/dark（对标 QCommonStyle
         * CC_Dial 按 a 角度区间的 3D 高光/阴影方向）。
         * 与第 4) 步同源：直接由角度换算回度数（含 invertedAppearance
         * 镜像与范围钳位），不再各自按 value 重算一遍。 */
        {
            double aDeg = angleRad * 180.0 / 3.14159265358979323846;
            if (aDeg < 0) aDeg += 360.0;
            if (aDeg <= 240.0 + 30.0 || aDeg > 360.0 - 30.0) {
                XPainter_setPen(&painter, light);
                XPainter_drawLine(&painter, arrow[0].x, arrow[0].y,
                                  arrow[2].x, arrow[2].y);
                XPainter_drawLine(&painter, arrow[1].x, arrow[1].y,
                                  arrow[2].x, arrow[2].y);
                XPainter_setPen(&painter, dark);
                XPainter_drawLine(&painter, arrow[0].x, arrow[0].y,
                                  arrow[1].x, arrow[1].y);
            } else if (aDeg <= 240.0 + 75.0) {
                XPainter_setPen(&painter, light);
                XPainter_drawLine(&painter, arrow[2].x, arrow[2].y,
                                  arrow[0].x, arrow[0].y);
                XPainter_setPen(&painter, dark);
                XPainter_drawLine(&painter, arrow[1].x, arrow[1].y,
                                  arrow[2].x, arrow[2].y);
                XPainter_drawLine(&painter, arrow[0].x, arrow[0].y,
                                  arrow[1].x, arrow[1].y);
            } else if (aDeg <= 240.0 + 225.0) {
                XPainter_setPen(&painter, dark);
                XPainter_drawLine(&painter, arrow[2].x, arrow[2].y,
                                  arrow[0].x, arrow[0].y);
                XPainter_drawLine(&painter, arrow[1].x, arrow[1].y,
                                  arrow[2].x, arrow[2].y);
                XPainter_setPen(&painter, light);
                XPainter_drawLine(&painter, arrow[0].x, arrow[0].y,
                                  arrow[1].x, arrow[1].y);
            } else {
                XPainter_setPen(&painter, dark);
                XPainter_drawLine(&painter, arrow[2].x, arrow[2].y,
                                  arrow[0].x, arrow[0].y);
                XPainter_setPen(&painter, light);
                XPainter_drawLine(&painter, arrow[0].x, arrow[0].y,
                                  arrow[1].x, arrow[1].y);
                XPainter_drawLine(&painter, arrow[1].x, arrow[1].y,
                                  arrow[2].x, arrow[2].y);
            }
        }
    }

    XPainter_end(&painter);
    XPainter_deinit(&painter);
}

/** @brief 按下：进入拖动 + 按角度定位 + sliderPressed
 *         （对标 QDial::mousePressEvent qdial.cpp:239-258）。 */
static void VXDial_mousePressEvent(XWidget* self, XEvent* event)
{
    XDial* dial = (XDial*)self;
    XMouseEvent* me;
    XPoint pos;
    if (!dial || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS) return;
    me = (XMouseEvent*)event;
    if (XMouseEvent_button(me) != XMouseButton_LeftButton) {
        XEvent_ignore(event);
        return;
    }
    /* 对标 Qt：值域退化（max==min）时不接受按下（连 sliderPressed 也不发）。 */
    if (XAbstractSlider_maximum((const XAbstractSlider*)dial) ==
        XAbstractSlider_minimum((const XAbstractSlider*)dial)) {
        XEvent_ignore(event);
        return;
    }
    pos = XMouseEvent_position(me);
    dial->m_dragging = true;
    XWidget_grabMouse(self);
    /* Qt 顺序：先 setSliderPosition（tracking 时经 SliderMove 提交值并发
     * valueChanged），再 setSliderDown(true) 发 sliderPressed
     * （qdial.cpp:250-257）。旧实现先 setSliderDown 再 setValue，信号顺序
     * 与 tracking=false 语义（只动 position、释放时提交）都与 Qt 相反。 */
    XAbstractSlider_setSliderPosition((XAbstractSlider*)dial,
                                      xdial_posToValue(dial, &pos));
    XAbstractSlider_setSliderDown((XAbstractSlider*)dial, true);
    XEvent_accept(event);
}

/** @brief 拖动：实时按角度调位置（对标 QDial::mouseMoveEvent）。 */
static void VXDial_mouseMoveEvent(XWidget* self, XEvent* event)
{
    XDial* dial = (XDial*)self;
    XMouseEvent* me;
    XPoint pos;
    if (!dial || !event || XEvent_type(event) != XEVENT_TYPE_MOUSE_MOVE) return;
    if (!dial->m_dragging) { XEvent_ignore(event); return; }
    me = (XMouseEvent*)event;
    pos = XMouseEvent_position(me);
    /* 对标 qdial.cpp:280-296：拖动只改 sliderPosition，值由 tracking 决定
     * （false 时释放才提交）。 */
    XAbstractSlider_setSliderPosition((XAbstractSlider*)dial,
                                      xdial_posToValue(dial, &pos));
    XEvent_accept(event);
}

/** @brief 释放：按释放点提交值再抬滑块（对标 qdial.cpp:262-278）。 */
static void VXDial_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    XDial* dial = (XDial*)self;
    XMouseEvent* me;
    XPoint pos;
    if (!dial || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_RELEASE) return;
    me = (XMouseEvent*)event;
    if (XMouseEvent_button(me) != XMouseButton_LeftButton) {
        XEvent_ignore(event);
        return;
    }
    pos = XMouseEvent_position(me);
    dial->m_dragging = false;
    /* Qt：释放时先 setValue(valueFromPoint)（tracking=false 的最终提交），
     * 再 setSliderDown(false) 发 sliderReleased（qdial.cpp:272-277）。 */
    XAbstractSlider_setValue((XAbstractSlider*)dial,
                             xdial_posToValue(dial, &pos));
    XAbstractSlider_setSliderDown((XAbstractSlider*)dial, false);
    XWidget_releaseMouse(self);
    XEvent_accept(event);
}

/** @brief 变更事件：转 QAbstractSlider::changeEvent（禁用时收闸）再转父类。
 *  @note  Qt 的 QDial 不重载 changeEvent（qdial.cpp 全文无该函数），落到
 *         QAbstractSlider::changeEvent（qabstractslider.cpp:893-906：禁用时
 *         停重复定时器 + setSliderDown(false)）再转 QWidget。此前本槽直接
 *         `XEvent_ignore(event)` 返回，把基类与父类的变更处理整段吞掉。 */
static void VXDial_changeEvent(XWidget* self, XEvent* event)
{
    XClass_Parent(XAbstractSlider, EXWidget_ChangeEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief 深拷贝：基类拷贝后复制旋钮字段。 */
static void VXDial_copy(XDial* self, const XDial* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XDial_init(self, NULL, 0);
    XClass_Parent(XAbstractSlider, EXClass_Copy,
                  void(*)(XAbstractSlider*, const XAbstractSlider*))(
                      (XAbstractSlider*)self, (const XAbstractSlider*)other);
    self->m_notchTarget = other->m_notchTarget;
    self->m_notchesVisible = other->m_notchesVisible;
    self->m_wrapping = other->m_wrapping;
    self->m_dragging = other->m_dragging;
}

static void VXDial_move(XDial* self, XDial* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XDial_init(self, NULL, 0);
    XClass_Parent(XAbstractSlider, EXClass_Move,
                  void(*)(XAbstractSlider*, XAbstractSlider*))(
                      (XAbstractSlider*)self, (XAbstractSlider*)other);
    self->m_notchTarget = other->m_notchTarget;
    self->m_notchesVisible = other->m_notchesVisible;
    self->m_wrapping = other->m_wrapping;
    self->m_dragging = other->m_dragging;
    other->m_notchTarget = 3.7;
    other->m_notchesVisible = false;
    other->m_dragging = false;
}

/* [死码清理] 上一轮遗留的「基类桩」注释已随 VXSliderBase_dialStub 一起
 * 删除：全仓无调用点（见审计清单）。 */

/* ==================== 生命周期 ==================== */

/* update 函数定义在后段，此处先声明供槽桥接调用。 */
static void xdial_updateSizeHint(XDial* self);

/* SizeHint 虚槽桥接（对标 Qt 的 sizeHint 虚函数）：先按当前内容
   重算缓存，再读回，等价「查询时重算」语义。 */
static XSize VXDial_sizeHintSlot(const XWidget* self);
static XSize VXDial_minimumSizeHintSlot(const XWidget* self);

static XSize VXDial_sizeHintSlot(const XWidget* self)
{
    if (!self) { XSize out; XSize_init(&out, -1, -1); return out; }
    xdial_updateSizeHint((XDial*)self);
    return XClass_Parent(XWidget, EXWidget_SizeHint,
                         XSize (*)(const XWidget*))(self);
}

static XSize VXDial_minimumSizeHintSlot(const XWidget* self)
{
    if (!self) { XSize out; XSize_init(&out, -1, -1); return out; }
    xdial_updateSizeHint((XDial*)self);
    return XClass_Parent(XWidget, EXWidget_MinimumSizeHint,
                         XSize (*)(const XWidget*))(self);
}

XVtable* XDial_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XDial)
    XVTABLE_INHERIT_XCLASS(XAbstractSlider);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_SizeHint, VXDial_sizeHintSlot);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MinimumSizeHint, VXDial_minimumSizeHintSlot);

    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VXDial_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent, VXDial_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent, VXDial_mouseMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent, VXDial_mouseReleaseEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ChangeEvent, VXDial_changeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractSlider_Bound, VXDial_bound);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXDial_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXDial_move);

    return XVTABLE_DEFAULT;
}

/** @brief 刷新尺寸提示（对标 Qt QDial）。
 *  @details Qt 6.8.3（qdial.cpp:425-428）：sizeHint 恒 100x100（表盘
 *           固定直径，不随内容）；minimumSizeHint 恒 50x50
 *           （qdial.cpp:416-419）。
 *  @note    此前本类**无 sizeHint** ⇒ 布局条目首选尺寸 0（竖排时高度
 *           塌 0、控件不可见）。 */
static void xdial_updateSizeHint(XDial* self)
{
    XSize hint;
    XSize minHint;
    if (!self) return;
    XSize_init(&hint, 100, 100);
    XWidget_setSizeHint((XWidget*)self, &hint);
    XSize_init(&minHint, 50, 50);
    XWidget_setMinimumSizeHint((XWidget*)self, &minHint);
}

void XDial_init(XDial* self, XWidget* parent, XWidgetFlags flags)
{
    if (!self) return;
    XAbstractSlider_init((XAbstractSlider*)self, parent, flags);
    XClassSetVtable(self, XDial);

    self->m_notchTarget = 3.7;
    self->m_notchesVisible = false;
    self->m_wrapping = false;
    self->m_dragging = false;
    /* 对标 QDialPrivate::init：焦点策略 WheelFocus（qdial.cpp:53）。 */
    XWidget_setFocusPolicy((XWidget*)self, XWidgetFocusPolicy_WheelFocus);
    /* 悬停外观 opt-in：绘制按 State_MouseOver 出悬停高亮，ENTER/
     * LEAVE 须标脏自矩形（对标 Qt polish 的 WA_Hover 收口）。 */
    XWidget_setAttribute((XWidget*)self, XWidgetAttribute_Hover, true);
    xdial_updateSizeHint(self);
}

XDial* XDial_create_ex(XMemoryType memory, XWidget* parent, XWidgetFlags flags)
{
    XDial* self = (XDial*)XMemory_malloc(sizeof(XDial), memory);
    if (!self) return NULL;
    XDial_init(self, parent, flags);
    Set_Class_Memory(self, memory); Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 专属属性 ==================== */

double XDial_notchTarget(const XDial* self)
{
    return self ? self->m_notchTarget : 3.7;
}

void XDial_setNotchTarget(XDial* self, double target)
{
    /* 对标 QDial::setNotchTarget (qdial.cpp:355-359)：只赋值 + update，
     * 不做范围校验（setNotchTarget(0) 时 notchSize 退化为 singleStep×1，
     * 负值由 notchSize 换算自行收敛）。此前 target<=0 直接 return，
     * 调用方设 0 后读回旧值且无任何反馈。 */
    if (!self || self->m_notchTarget == target) return;
    self->m_notchTarget = target;
    XWidget_update((XWidget*)self);
}

bool XDial_notchesVisible(const XDial* self)
{
    return self ? self->m_notchesVisible : false;
}

void XDial_setNotchesVisible(XDial* self, bool visible)
{
    if (!self || self->m_notchesVisible == visible) return;
    self->m_notchesVisible = visible;
    XWidget_update((XWidget*)self);
}

bool XDial_wrapping(const XDial* self)
{
    return self ? self->m_wrapping : false;
}

void XDial_setWrapping(XDial* self, bool on)
{
    if (!self || self->m_wrapping == on) return;
    self->m_wrapping = on;
    XWidget_update((XWidget*)self);
}

/** @brief 四舍五入（对标 Qt qRound：floor(v+0.5)）。 */
static int xdial_qRound(double v)
{
    return (int)((v >= 0.0) ? (v + 0.5) : (v - 0.5));
}

/** @brief 刻度间隔值（对标 QDial::notchSize qdial.cpp:346-362）。
 *  @details 量纲为**范围单位**（不是刻度数），singleStep>0 时恒为其非零
 *           倍数（singleStep=0 时按 Qt 公式收敛为 0）——Qt 由
 *           initStyleOption (qdial.cpp:103) 赋给 option->tickInterval，
 *           绘制端按 i += tickInterval 遍历。
 *           换算步骤与 Qt 逐行同构：
 *           1) 弧长 l = round(r × (wrapping ? 6 : 5) × π / 6)；
 *           2) pageStep 段占全程时按比例收缩；
 *           3) 换算到单步弧长 l = max(l × singleStep / pageStep, 1)；
 *           4) l = max(round(target / l), 1)；
 *           5) 返回 singleStep × l。 */
int XDial_notchSize(const XDial* self)
{
    const XAbstractSlider* base = (const XAbstractSlider*)self;
    int minimum, maximum, pageStep, singleStep;
    int w, h, pixels;
    int l;                       /* 全程 int 运算（Qt 同，qBound 语义） */
    double r;
    if (!self) return 0;
    minimum = XAbstractSlider_minimum(base);
    maximum = XAbstractSlider_maximum(base);
    pageStep = XAbstractSlider_pageStep(base);
    singleStep = XAbstractSlider_singleStep(base);
    /* 不设 singleStep 下限：Qt 无该保护——singleStep=0 时第 3 步
     * `l * singleStep / pageStep` 收敛为 0 → `qMax(...,1)` 抬到 1，
     * 末步 `singleStep * l` = 0（qdial.cpp:346-362；100x100/0..99、
     * pageStep=10、target=3.7、singleStep=0 代入：l=131→13→0→1→4，
     * 返回 0×4=0）。旧实现把 0 抬成 1 ⇒ 返回 4。
     * 负值不经此路进入：XAbstractSlider_setSingleStep 已按 Qt
     * QAbstractSliderPrivate::setSteps 取 qAbs（qabstractslider.cpp:225）。 */
    w = XWidget_width((XWidget*)self);
    h = XWidget_height((XWidget*)self);
    pixels = w < h ? w : h;      /* 弧半径基准（qMin(width,height)）。 */
    r = pixels / 2.0;
    /* 不设 r<=0 早退：Qt qdial.cpp:346-362 在 r=0 时 l=0，随后
     * `qMax(l*single/page,1)` ⇒ 1、`qMax(qRound(target/l),1)` ⇒ target
     * 取整（缺省 3.7→4），结果 singleStep*4。旧早退返回 singleStep，
     * 与 Qt 探针 `resize(0,0)` ⇒ notchSize()==4 不符（2026-11-22）。 */
    l = xdial_qRound(r * (self->m_wrapping ? 6.0 : 5.0) *
                     3.14159265358979323846 / 6.0);
    if (maximum > minimum + pageStep)
        /* int64 中间量防 l*pageStep 溢出（Qt 同式，无溢出保护）。 */
        l = xdial_qRound((double)((int64_t)l * pageStep) /
                         (double)(maximum - minimum));
    l = l * singleStep / (pageStep ? pageStep : 1);
    if (l < 1) l = 1;
    l = xdial_qRound(self->m_notchTarget / (double)l);
    if (l < 1) l = 1;
    return singleStep * l;
}

/** @brief 刻度个数（对标 QStyleHelper::calcLines 的 notches：
 *         (maximum + tickInterval - 1 - minimum) / tickInterval，
 *         qstylehelper.cpp:207）。绘制端按此均分角度遍历。 */
static int xdial_notchCount(const XDial* self)
{
    int ns = XDial_notchSize(self);
    int minimum = XAbstractSlider_minimum((const XAbstractSlider*)self);
    int maximum = XAbstractSlider_maximum((const XAbstractSlider*)self);
    int notches;
    if (ns <= 0) return 0;
    notches = (maximum + ns - 1 - minimum) / ns;
    return notches > 0 ? notches : 0;
}

/** @brief 基类 bound 缺省语义的本地等价（纯钳位；对应
 *         QAbstractSliderPrivate::bound 的非 wrapping 分支）。 */
static int xdial_plainBound(const XDial* self, int val)
{
    const XAbstractSlider* base = (const XAbstractSlider*)self;
    int minimum = XAbstractSlider_minimum(base);
    int maximum = XAbstractSlider_maximum(base);
    if (val < minimum) return minimum;
    if (val > maximum) return maximum;
    return val;
}

/** @brief bound 覆写：wrapping=true 时越界回绕（对标
 *         QDialPrivate::bound qdial.cpp:47-63）。经基类 bound 虚槽生效，
 *         故 setValue/setSliderPosition/triggerAction/stepBy/滚轮全链路
 *         自动环绕（此前仅 stepBy 一条路径回绕，键鼠路径仍钳位）。 */
static int VXDial_bound(XDial* self, int val)
{
    const XAbstractSlider* base = (const XAbstractSlider*)self;
    int minimum, maximum;
    if (!self || !self->m_wrapping) return xdial_plainBound(self, val);
    minimum = XAbstractSlider_minimum(base);
    maximum = XAbstractSlider_maximum(base);
    if (val >= minimum && val <= maximum) return val;
    if (minimum == maximum) return minimum;
    val = minimum + ((val - minimum) % (maximum - minimum));
    if (val < minimum) val += maximum - minimum;
    return val;
}

#endif /* XWIDGET_ON && XABSTRACTSLIDER_ON && XDIAL_ON */

#endif /* XGUI_ON */
