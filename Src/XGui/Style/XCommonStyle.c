#if XGUI_ON

#include "XCommonStyle.h"
#include "XStringUtils.h"
#include "XAlgorithm.h"
#include "XMemory.h"
#include "XClass.h"
#include "XPainter.h"
#include "XPalette.h"
#include "XAlignment.h"
#include "XImage.h"
#include "XPixmap.h"
#include "XIcon.h"
#include "XWidget.h" /* XWidget_focusWidget/isAncestorOf（CC_SpinBox 焦点子树判据）。 */
#include "XStyleOption.h" /* XStyleOptionHeader（表头标签省略模式）+ 规范枚举
                           * XAbstractItemViewTextElideMode（省略编号唯一来源）。 */
#include "XTextUtf8.h" /* UTF-8 码点序列长度（停靠标题省略号截断）。 */
#include <limits.h> /* INT_MAX（刻度循环溢出护栏）。 */
#include <math.h>

#if XSTYLE_ON

static void xcs_drawSpinArrow(XStyle* self, const XStyleOption* option,
                              XPainter* painter, bool up);
static void xcs_drawSpinSign(XStyle* self, const XStyleOption* option,
                             XPainter* painter, bool plus);
static void xcs_drawBarPanel(XStyle* self, const XStyleOption* option,
                             XPainter* painter);
static void xcs_drawComboBox(XStyle* self, const XStyleOption* option,
                             XPainter* painter, const XWidget* widget);
static void xcs_drawArrow(XStyle* self, const XStyleOption* option,
                          XPainter* painter, int dir);
/* 悬停子控件命中（§B8 定义在 CC_ScrollBar 段之前；CC_SpinBox 段在它
 * 之前就要用，故此处前置声明）。 */
static bool xcs_hoverSubHit(const XStyleOption* option, int sc);
static XIcon* xcs_standardIcon(XStyle* self, int sp,
                               const XStyleOption* option,
                               const XWidget* widget);
static XPixmap* VXCommonStyle_standardPixmap(XStyle* self, int sp,
                                             const XStyleOption* option,
                                             const XWidget* widget);
static int VXCommonStyle_layoutSpacing(XStyle* self, int control1, int control2,
                                       int orientation,
                                       const XStyleOption* option,
                                       const XWidget* widget);
static void VXCommonStyle_polish(XStyle* self, XWidget* widget);
static void VXCommonStyle_unpolish(XStyle* self, XWidget* widget);
static void VXCommonStyle_polishPalette(XStyle* self, XPalette* palette);
static XRect VXCommonStyle_subControlRect(XStyle* self, int cc,
                                          const XStyleOption* opt, int sc,
                                          const XWidget* widget);

/* ==================== 微调框步进列几何（唯一真值源） ==================== */

/** @brief 微调框步进列几何（对标 Qt 6.8.3 QCommonStyle::subControlRect
 *         CC_SpinBox，qcommonstyle.cpp:4203-4245）。
 *
 *  @details Qt 的公式（本库此前分散在四处推导，互不一致）：
 *      fw = PM_SpinBoxFrameWidth（frame 关闭时为 0）
 *      bh = qMax(8, rect.height()/2 - fw)
 *      bw = qMax(16, qMin(bh*8/5, rect.width()/4))
 *      x  = rect.x + rect.width - fw - bw   （按钮列左缘）
 *      y  = fw + rect.y
 *      EditField = (fw, fw, x-fw, height-2fw)
 *
 *  关键：Qt 的 SC_SpinBoxEditField 宽度是 `rx = x - fw`，其中 x 是
 *  按钮列**左缘**——故编辑区右缘恰落在按钮列左缘（贴合，无间隙）。
 *  本函数的 EditField 宽度即按此口径给出（rx 作 width，非右边界）。
 *
 *  本函数是步进列几何的**唯一真值源**：样式几何（subControlRect）、
 *  底层绘制（xcs_drawSpinBox）、QSS 子件镜像（xsss2_subControlRect）
 *  与命中检测（XSpinBox.c）全部经由本函数派生，杜绝四方分叉。
 *
 *  @param style  取度量用样式（PM_SpinBoxFrameWidth 的来源；须与
 *                实际绘制该控件的样式一致，否则预留区与实绘区错位）。
 *  @param opt    样式选项（m_rect/m_spinFrame 有效）。
 *  @param fwOut  输出边框宽（frame 关闭时为 0）。
 *  @param bwOut  输出按钮列宽。
 *  @param bhOut  输出上/下按钮各半高。
 *  @param bxOut  输出按钮列左缘（绝对坐标）。
 *  @param byOut  输出上按钮顶缘（绝对坐标）。
 */
static void xcs_spinBoxColumn(XStyle* style, const XStyleOption* opt,
                               int* fwOut, int* bwOut, int* bhOut,
                               int* bxOut, int* byOut)
{
    int fw = opt->m_spinFrame
        ? XStyle_pixelMetric_base(style, XStylePM_SpinBoxFrameWidth, opt)
        : 0;
    int bh = opt->m_rect.height / 2 - fw;
    int bw;
    if (bh < 8) bh = 8;
    /* Qt 口径：bw = qMax(16, qMin(bh*8/5, w/4))——qMax 在 qMin 之外，
     * 即 16px 下限**优先于** w/4 上限。本库此前顺序相反（先保底 16
     * 再按 w/4 压），窄控件下得出 bw=10 而 Qt 为 16：按钮列比 Qt 窄
     * 6px，绘制侧仍画 16px → 按钮列压住预留编辑区（w=40 时压 4px）。 */
    bw = bh * 8 / 5;
    if (bw > opt->m_rect.width / 4) bw = opt->m_rect.width / 4;
    if (bw < 16) bw = 16;
    *fwOut = fw;
    *bwOut = bw;
    *bhOut = bh;
    *bxOut = opt->m_rect.x + opt->m_rect.width - fw - bw;
    *byOut = fw + opt->m_rect.y;
}

/* 调色板角色取色（option 内嵌调色板）。 */

/* ==================== Fusion 色彩公式（对标 QColor lighter/darker） ==================== */

/** @brief 变亮（对标 QColor::lighter(factor)：每通道 v+(255-v)*f/100）。 */
static uint32_t xcs_lighter(uint32_t c, int factor)
{
    int r = (c >> 16) & 0xFF;
    int g = (c >> 8) & 0xFF;
    int b = c & 0xFF;
    int a = (c >> 24) & 0xFF;
    r = r + (255 - r) * factor / 100;
    g = g + (255 - g) * factor / 100;
    b = b + (255 - b) * factor / 100;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) |
           ((uint32_t)g << 8) | (uint32_t)b;
}

/** @brief 变暗（对标 QColor::darker(factor)：每通道 v*100/factor，
 *         factor > 100 时变暗；旧实现 v*f/100 对 255 输入会溢出字节） */
static uint32_t xcs_darker(uint32_t c, int factor)
{
    int r = ((c >> 16) & 0xFF);
    int g = ((c >> 8) & 0xFF);
    int b = (c & 0xFF);
    int a = (c >> 24) & 0xFF;
    if (factor <= 0) return c;
    r = r * 100 / factor;
    g = g * 100 / factor;
    b = b * 100 / factor;
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) |
           ((uint32_t)g << 8) | (uint32_t)b;
}

/** @brief 悬停面（相对常态 +4%：Qt 的 hover/normal 比）。
 *
 *  Qt 6.8.3 的 PE_PanelButtonCommand 悬停口径就是**相对提亮 104%**：
 *  `qt_fusion_gradient(rect, (isEnabled && option->state & State_MouseOver)
 *   ? buttonColor : buttonColor.darker(104))`（qfusionstyle.cpp:806）——
 *  常态基色是 `buttonColor.darker(104)`（每通道 `c*100/104`），悬停回到
 *  `buttonColor`，故 hover/normal = **104/100**。本函数逐通道按
 *  `c*104/100` 抬升（钳到 255），与 Qt 的比值逐值一致（`QColor::
 *  darker(104)` 的逆运算；Qt 侧 darker 自身带整数截断，逆运算取整后
 *  允许 ±1 落到同一值，测试调色板下同值）。
 *
 *  @note 为什么**不用** `xcs_lighter(c, 104)`（同文件命令按钮的既有悬停
 *        写法）：xcs_lighter 是 per-channel `c+(255-c)*f/100`，f=104 时
 *        任一输入都饱和到**纯白**（本文件 P0-67 偏差注已登记）。悬停面
 *        变纯白在深色主题下会把箭头/文字色压成不可读（箭头取
 *        buttonText、闭态文本取 Text，深色主题都是浅色），且第二步进
 *        半步之间也无从区分。这里按 Qt 原文的**相对**比值取色，任何
 *        主题下都只抬 4%，不改变可读性。
 *  @param c 常态面色（非预乘 ARGB32）。
 *  @return 悬停面色（alpha 保持）。
 */
static uint32_t xcs_hoverFace(uint32_t c)
{
    int r = ((c >> 16) & 0xFF) * 104 / 100;
    int g = ((c >> 8) & 0xFF) * 104 / 100;
    int b = (c & 0xFF) * 104 / 100;
    int a = (c >> 24) & 0xFF;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) |
           ((uint32_t)g << 8) | (uint32_t)b;
}

/** @brief 灰度（qGray：0.299R+0.587G+0.114B）。 */
static int xcs_gray(uint32_t c)
{
    return (((c >> 16) & 0xFF) * 299 + ((c >> 8) & 0xFF) * 587 +
            (c & 0xFF) * 114) / 1000;
}

/** @brief 两色按 t/100 混合（对标 mergedColors）。
 *  @note  通道差必须先落 **int**（Qt 原文 qfusionstyle.cpp:95-103 全程
 *         int 通道运算）：直接写 `((c2>>16)&0xFF) - ((c1>>16)&0xFF)` 是
 *         **无符号域相减**，c2<c1（向暗调）时下溢回绕 ⇒ r=42949818
 *         （2026-11-14 K-69 Sunken 按压底实测：merged(Button200, Dark80,
 *         45) 返回 0xFFFFFEBA 而非 0xFF929292；既有调用点全为向亮调
 *         未暴露）。通道差有符号化后，既有 c2≥c1 调用逐位不变。 */
static uint32_t xcs_merged(uint32_t c1, uint32_t c2, int t)
{
    int r1 = (int)((c1 >> 16) & 0xFF);
    int r2 = (int)((c2 >> 16) & 0xFF);
    int g1 = (int)((c1 >> 8) & 0xFF);
    int g2 = (int)((c2 >> 8) & 0xFF);
    int b1 = (int)(c1 & 0xFF);
    int b2 = (int)(c2 & 0xFF);
    int r = r1 + ((r2 - r1) * t) / 100;
    int g = g1 + ((g2 - g1) * t) / 100;
    int b = b1 + ((b2 - b1) * t) / 100;
    int a = (int)((c1 >> 24) & 0xFF);
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) |
           ((uint32_t)g << 8) | (uint32_t)b;
}

/** @brief Fusion buttonColor（button 变亮 + 饱和度 0.75，
 *         对标 QFusionStylePrivate::buttonColor）。 */
static uint32_t xcs_buttonColor(uint32_t button)
{
    int val = xcs_gray(button);
    int lift = 100 + (180 - val) / 6;
    if (lift < 101) lift = 101;
    {
        uint32_t c = xcs_lighter(button, lift);
        /* HSV 饱和度 * 0.75：RGB→HSV→降 S→RGB。 */
        int r = (c >> 16) & 0xFF;
        int g = (c >> 8) & 0xFF;
        int b = c & 0xFF;
        int mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
        int mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
        int delta = mx - mn;
        int v = mx;
        int sat = mx ? delta * 100 / mx : 0;
        int hue = 0;
        int nr;
        int ng;
        int nb;
        if (delta) {
            if (mx == r) hue = ((g - b) * 60 / delta + 360) % 360;
            else if (mx == g) hue = ((b - r) * 60 / delta + 120);
            else hue = ((r - g) * 60 / delta + 240);
        }
        sat = sat * 75 / 100;
        {
            /* HSV→RGB（v/sat/hue）。 */
            int region = (hue / 60) % 6;
            int rem = (hue % 60) * 255 / 60;
            int pv = (v * (100 - sat)) / 100;
            int qv = (v * (100 - sat * rem / 25500)) / 100;
            int tv = (v * (100 - sat * (255 - rem) / 25500)) / 100;
            switch (region) {
            case 0: nr = v; ng = tv; nb = pv; break;
            case 1: nr = qv; ng = v; nb = pv; break;
            case 2: nr = pv; ng = v; nb = tv; break;
            case 3: nr = pv; ng = qv; nb = v; break;
            case 4: nr = tv; ng = pv; nb = v; break;
            default: nr = v; ng = pv; nb = qv; break;
            }
        }
        return ((uint32_t)(c & 0xFF000000u)) |
               ((uint32_t)nr << 16) | ((uint32_t)ng << 8) | (uint32_t)nb;
    }
}

static uint32_t xcs_color(const XStyleOption* option,
                          XPaletteColorRole role)
{
#if XPALETTE_ON
    XColor c = XPalette_color((XPalette*)&option->m_palette,
                              XPaletteColorGroup_Current, role);
    return XColor_rgba(&c);
#else
    (void)option; (void)role;
    return 0xFF000000u;
#endif
}

static uint32_t xcs_buttonText(const XStyleOption* option)
{
    uint32_t c = xcs_color(option, XPaletteColorRole_ButtonText);
    return c ? c : 0xFF000000u;
}

/** @brief 取绘制用滑块句柄位置（P0-18）。
 *
 *  对标 QStyleOptionSlider::sliderPosition：句柄/表盘指针几何必须以
 *  「位置」为准而不是「值」——tracking=false 拖动时 QAbstractSlider 只
 *  改 position、释放才提交 value（qabstractslider.cpp:455-473），绘制端
 *  读 value 会让把手在拖动期间不动、释放瞬间跳变。
 *  X 的扁平选项以 m_sliderPositionSet 区分「已显式填位置」与「手搓选项
 *  只填了值」：未置位时回落 m_sliderValue（既有调用点行为不变）。
 */
static int xcs_sliderPosition(const XStyleOption* option)
{
    if (!option) return 0;
    return option->m_sliderPositionSet ? option->m_sliderPosition
                                       : option->m_sliderValue;
}

/** @brief 矩形内绘制单行文本（textlayout 裁剪时回退 drawText）。 */
static void xcs_drawTextInRect(XPainter* painter, const XRect* rect,
                               const char* text, uint32_t color)
{
#if XPAINTER_TEXTLAYOUT_ON
    XPainter_drawTextRect(painter, rect, 0, text, color);
#else
    (void)rect;
    XPainter_drawText(painter, rect->x + 2,
                      rect->y + rect->height - 6, text, color);
#endif
}

/** @brief 矩形内垂直居中绘制单行文本（对标 Qt AlignLeft|AlignVCenter）。 */
static void xcs_drawTextInRectVCenter(XPainter* painter, const XRect* rect,
                                      const char* text, uint32_t color)
{
#if XPAINTER_TEXTLAYOUT_ON
    XPainter_drawTextRect(painter, rect,
                          XPAINTER_TEXT_ALIGN_VCENTER |
                              XPAINTER_TEXT_ALIGN_LEFT |
                              XPAINTER_TEXT_SINGLE_LINE,
                          text, color);
#else
    XPainter_drawText(painter, rect->x + 2,
                      rect->y + rect->height - 6, text, color);
#endif
}

/** @brief 绘制普通边框（PE_Frame）。 */
static void xcs_drawFrame(XStyle* self, const XStyleOption* option,
                          XPainter* painter)
{
    uint32_t dark;
    uint32_t light;
    XRect r;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    if (r.width < 2 || r.height < 2) return;
    dark = xcs_color(option, XPaletteColorRole_Dark);
    light = xcs_color(option, XPaletteColorRole_Light);
    if (dark == 0) dark = 0xFF808080u;
    if (light == 0) light = 0xFFE0E0E0u;
    XPainter_fillRect(painter, &(XRect){r.x, r.y, r.width, 1}, dark);
    XPainter_fillRect(painter, &(XRect){r.x, r.y, 1, r.height}, dark);
    XPainter_fillRect(painter, &(XRect){r.x, r.y + r.height - 1,
                                        r.width, 1}, light);
    XPainter_fillRect(painter, &(XRect){r.x + r.width - 1, r.y,
                                        1, r.height}, light);
}

#if XPALETTE_ON
/**
 * @brief      调色板角色笔刷为渐变时按画笔填充（对标 QPalette 笔刷消费）。
 * @param      painter 目标绘制器。
 * @param      option 样式选项（取 m_palette 与启用态）。
 * @param      role 颜色角色。
 * @param      rect 目标矩形。
 * @return     已按笔刷填充返回 true；纯色/NoBrush/非法参数返回 false（交回纯色路径）。
 */
static bool xcs_fillWithBrush(XPainter* painter, const XStyleOption* option,
                              XPaletteColorRole role, const XRect* rect)
{
    XPaletteColorGroup g;
    XBrush b;
    XBrushStyle st;
    if (!painter || !option || !rect) return false;
    g = (option->m_state & XStyleState_Enabled) ? XPaletteColorGroup_Active
                                                : XPaletteColorGroup_Disabled;
    b = XPalette_brush(&option->m_palette, g, role);
    st = XBrush_style(&b);
    if (st != XBrushStyle_LinearGradientPattern &&
        st != XBrushStyle_RadialGradientPattern &&
        st != XBrushStyle_ConicalGradientPattern)
        return false;
    XBrush_applyToPainter(&b, painter, rect);
    return XPainter_fillRect_2(painter, rect);
}
#endif /* XPALETTE_ON */

/** @brief 绘制命令按钮面板（PE_PanelButtonCommand：Fusion 渐变入口）。 */
static void xcs_drawPanelButtonCommand(XStyle* self,
                                       const XStyleOption* option,
                                       XPainter* painter)
{
    uint32_t base;
    uint32_t light;
    uint32_t dark;
    XRect r;
    bool sunken;
    bool hover;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    if (r.width < 2 || r.height < 2) return;
    base = xcs_color(option, XPaletteColorRole_Button);
    if (base == 0) base = 0xFFCFCFCFu;
    sunken = (option->m_state & XStyleState_Sunken) != 0;
    /* 悬停提亮（Qt 6.8.3：Fusion 命令按钮的面渐变基底在悬停时由
     * `buttonColor.darker(104)` 换回 `buttonColor`——
     * `qt_fusion_gradient(rect, (isEnabled && option->state &
     * State_MouseOver) ? buttonColor : buttonColor.darker(104))`，
     * styles/qfusionstyle.cpp:806；同一守卫在 SpinBox 步进列 :1913。
     * 相对差值约 104%。本基类的常态底就是 Button 本色（XFusionStyle
     * 才画 Fusion 渐变，见 XFusionStyle.c 的 xfs_drawPanelButtonCommand），
     * 故悬停取 `lighter(base, 104)` 复现同一相对差值。
     * 两道闸：**按下(Sunken) 优先于悬停**、**禁用态不亮**
     * （Qt 同一行的 `isEnabled &&`）。 */
    hover = (option->m_state & XStyleState_Enabled) != 0 && !sunken &&
            (option->m_state & XStyleState_MouseOver) != 0;
    if (hover) base = xcs_lighter(base, 104);
    light = xcs_color(option, XPaletteColorRole_Light);
    dark = xcs_color(option, XPaletteColorRole_Dark);
    if (light == 0) light = 0xFFE0E0E0u;
    if (dark == 0) dark = 0xFF808080u;
    /* 对标 QFusionStyle::drawPrimitive PE_PanelButtonCommand（isDown 分支
     * "p->setBrush(isDown ? QBrush(buttonColor.darker(110)) : gradient)"，
     * qfusionstyle.cpp:805）：按下态整体填充加深 10%，而非仅反转 1px
     * 内斜面——浅色主题下 Button/Light/Midlight 近同色时，仅调换斜面
     * 亮暗线的按压态亮度均值差仅 ≈1%（问题 #5 量化证据），Qt 的可见
     * 按压感正来自整面 darker(110)。 */
    if (!xcs_fillWithBrush(painter, option, XPaletteColorRole_Button, &r))
        XPainter_fillRect(painter, &r, sunken ? xcs_darker(base, 110) : base);
    if (sunken) {
        /* 凹陷：内缩 1px 的高光上边 + 暗下边。 */
        XPainter_fillRect(painter,
            &(XRect){r.x + 1, r.y + 1, r.width - 2, 1}, dark);
        XPainter_fillRect(painter,
            &(XRect){r.x + 1, r.y + r.height - 2, r.width - 2, 1}, light);
    } else {
        /* 凸起：上/左亮，下/右暗（Fusion 渐变由派生类覆盖）。 */
        XPainter_fillRect(painter, &(XRect){r.x, r.y, r.width, 1}, light);
        XPainter_fillRect(painter, &(XRect){r.x, r.y, 1, r.height}, light);
        XPainter_fillRect(painter, &(XRect){r.x, r.y + r.height - 1,
                                            r.width, 1}, dark);
        XPainter_fillRect(painter, &(XRect){r.x + r.width - 1, r.y,
                                            1, r.height}, dark);
    }
}

/** @brief 绘制复选指示器（PE_IndicatorCheckBox）。 */
static void xcs_drawIndicatorCheckBox(XStyle* self,
                                      const XStyleOption* option,
                                      XPainter* painter)
{
    uint32_t fg;
    uint32_t base;
    XRect r;
    bool on;
    bool noChange;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    fg = xcs_color(option, XPaletteColorRole_Text);
    if (fg == 0) fg = 0xFF000000u;
    base = xcs_color(option, XPaletteColorRole_Base);
    if (base == 0) base = 0xFFFFFFFFu;
    on = (option->m_state & XStyleState_On) != 0;
    noChange = (option->m_state & XStyleState_NoChange) != 0;
    if (r.width < 4 || r.height < 4) return;
    /* 白底 + 灰边框。 */
    if (!xcs_fillWithBrush(painter, option, XPaletteColorRole_Base, &r))
        XPainter_fillRect(painter, &r, base);
    XPainter_fillRect(painter, &(XRect){r.x, r.y, r.width, 1}, fg);
    XPainter_fillRect(painter, &(XRect){r.x, r.y, 1, r.height}, fg);
    XPainter_fillRect(painter, &(XRect){r.x, r.y + r.height - 1,
                                        r.width, 1}, fg);
    XPainter_fillRect(painter, &(XRect){r.x + r.width - 1, r.y,
                                        1, r.height}, fg);
    if (on || noChange) {
        /* 对勾：drawLine 两段折线（完整复刻原 XCheckBox 实现）；
           部分选中画中横线。 */
        if (noChange) {
            XPainter_drawLine(painter, r.x + 3, r.y + r.height / 2,
                              r.x + r.width - 3, r.y + r.height / 2);
        } else {
            XPainter_drawLine(painter, r.x + 3, r.y + 7,
                              r.x + 6, r.y + 10);
            XPainter_drawLine(painter, r.x + 6, r.y + 10,
                              r.x + 10, r.y + 3);
        }
    }
}

/** @brief 对勾折线本体（qcommonstyle.cpp:238-250 的列循环逐步同序）。
 *  @details markW 列、每列一条 3px 竖线：前半（markW/2 条）逐列下移，
 *           衔接列先 `yy -= 2`（Qt 在两段循环之间执行），后半逐列上移。
 *  @param pen 画笔色（阴影遍传 Light、本体遍传 Text/HighlightedText）。 */
static void xcs_menuCheckLines(XPainter* painter, int posX, int posY,
                               int markW, uint32_t pen)
{
    int xx = posX;
    int yy = 3 + posY;
    int i;

    XPainter_setPen(painter, pen);
    for (i = 0; i < markW; ++i) {
        if (i == markW / 2)
            yy -= 2; /* Qt 两段循环衔接处（qcommonstyle.cpp:246）。 */
        XPainter_drawLine(painter, xx, yy, xx, yy + 2);
        if (i < markW / 2) {
            ++xx;
            ++yy;
        } else {
            ++xx;
            --yy;
        }
    }
}

/** @brief 菜单对勾指示（PE_IndicatorMenuCheckMark；L5903）。
 *  @details 对标 QCommonStyle::drawPrimitive 的
 *           PE_IndicatorMenuCheckMark（qcommonstyle.cpp:232-257）：
 *           markW=7（rect 更窄取 rect 宽），两段折线成「对勾」形；
 *           画笔色 = State_On ? HighlightedText : Text；禁用且非 On
 *           先画 (1,1) 偏移的 Light 阴影再画本体（Qt :251-255）。
 *           前置条件由调用方保证：rect 已是勾选列内的指示子矩形。 */
static void xcs_drawMenuCheckMark(XStyle* self, const XStyleOption* option,
                                  XPainter* painter)
{
    XRect r;
    int markW;
    int posX;
    int posY;
    uint32_t pen;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    if (r.width <= 0 || r.height <= 0) return;
    markW = r.width > 7 ? 7 : r.width;
    posX = r.x + (r.width - markW) / 2 + 1;
    posY = r.y + (r.height - markW) / 2;
    pen = (option->m_state & XStyleState_On)
        ? xcs_color(option, XPaletteColorRole_HighlightedText)
        : xcs_color(option, XPaletteColorRole_Text);
    if (pen == 0) pen = (option->m_state & XStyleState_On)
        ? 0xFFFFFFFFu : 0xFF000000u;
    if (!(option->m_state & XStyleState_Enabled) &&
        !(option->m_state & XStyleState_On)) {
        /* 禁用且非 On：Qt 先画 (1,1) 偏移的 Light 阴影（:251-255）。 */
        uint32_t shadow = xcs_color(option, XPaletteColorRole_Light);
        if (shadow == 0) shadow = 0xFFFFFFFFu;
        xcs_menuCheckLines(painter, posX + 1, posY + 1, markW, shadow);
    }
    xcs_menuCheckLines(painter, posX, posY, markW, pen);
}

/** @brief 绘制单选指示器（PE_IndicatorRadioButton）。 */
static void xcs_drawIndicatorRadioButton(XStyle* self,
                                         const XStyleOption* option,
                                         XPainter* painter)
{
    uint32_t fg;
    uint32_t base;
    XRect r;
    bool on;
    int cx;
    int cy;
    int rad;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    fg = xcs_color(option, XPaletteColorRole_Text);
    if (fg == 0) fg = 0xFF000000u;
    base = xcs_color(option, XPaletteColorRole_Base);
    if (base == 0) base = 0xFFFFFFFFu;
    on = (option->m_state & XStyleState_On) != 0;
    if (r.width < 4 || r.height < 4) return;
    cx = r.x + r.width / 2;
    cy = r.y + r.height / 2;
    rad = (r.width < r.height ? r.width : r.height) / 2;
    /* 圆底 + 圆边框 + 内点（drawEllipse 完整复刻；SHAPE 裁剪时
       逐行填充回退，与关闭形状时的既有裁剪行为一致）。
       对标 QFusionStyle PE_IndicatorRadioButton：环为不填充的
       ellipse 描边（画笔色=fg），选中点为填充小圆（半径约环的
       43%，Qt 用 outlineRadius/2.32），不再整块填 Base/方点。 */
    XPainter_setPen(painter, fg);
    XPainter_setBrush(painter, base);
#if XPAINTER_SHAPE_ON
    {
        XRect circle;
        XRect_init(&circle, cx - rad, cy - rad, rad * 2, rad * 2);
        XPainter_drawEllipse(painter, &circle);
    }
    XPainter_setBrush(painter, fg);
    if (on) {
        int rr = rad * 43 / 100;
        if (rr < 1) rr = 1;
        {
            XRect dot;
            XRect_init(&dot, cx - rr, cy - rr, rr * 2, rr * 2);
            XPainter_drawEllipse(painter, &dot);
        }
    }
    XPainter_setBrush(painter, 0u);
#else
    {
        int i;
        for (i = 0; i < rad; ++i) {
            int hw = (int)(0.8 * (rad - i));
            if (hw < 1) hw = 1;
            XPainter_fillRect(painter,
                &(XRect){cx - hw, cy - rad + i, hw * 2 + 1, 1}, fg);
        }
        if (on) {
            int rr = rad * 43 / 100;
            if (rr < 1) rr = 1;
            for (i = 0; i < rr * 2 + 1; ++i) {
                int hw = (int)(0.8 * (rr - i));
                if (hw < 1) hw = 1;
                XPainter_fillRect(painter,
                    &(XRect){cx - hw, cy - rr + i, hw * 2 + 1, 1}, fg);
            }
        }
    }
#endif /* XPAINTER_SHAPE_ON */
}

/** @brief 绘制箭头（PE_IndicatorArrow*：drawPolygon 实心三角形）。 */
static void xcs_drawArrow(XStyle* self, const XStyleOption* option,
                          XPainter* painter, int dir)
{
    uint32_t fg;
    XRect r;
    XPoint tri[3];
    int cx;
    int cy;
    int hw;
    int hh;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    fg = xcs_buttonText(option);
    cx = r.x + r.width / 2;
    cy = r.y + r.height / 2;
    /* [箭头比例 2026-10-27 视觉走查] 此前 hw=r.width/3、hh=r.height/3
     * 分别取半宽半高：下拉按钮区是 16x26 的窄条 → 三角形被拉成
     * 10x16 的**针状**（跨页通用缺陷：所有 combobox 下拉箭头皆如此）。
     * 改为同基准取小边的一半度：等边三角，宽高自洽。 */
    {
        int size = r.width < r.height ? r.width : r.height;
        hw = size / 3;
        if (hw < 2) hw = 2;
        hh = hw;
    }
    if (dir == 0) {          /* 下：顶边两点 + 底尖。 */
        tri[0].x = cx - hw; tri[0].y = cy - hh;
        tri[1].x = cx + hw; tri[1].y = cy - hh;
        tri[2].x = cx;      tri[2].y = cy + hh;
    } else if (dir == 1) {   /* 上：底边两点 + 顶尖。 */
        tri[0].x = cx - hw; tri[0].y = cy + hh;
        tri[1].x = cx + hw; tri[1].y = cy + hh;
        tri[2].x = cx;      tri[2].y = cy - hh;
    } else if (dir == 2) {   /* 左：右边两点 + 左尖。 */
        tri[0].x = cx + hw; tri[0].y = cy - hh;
        tri[1].x = cx + hw; tri[1].y = cy + hh;
        tri[2].x = cx - hw; tri[2].y = cy;
    } else {                 /* 右：左边两点 + 右尖。 */
        tri[0].x = cx - hw; tri[0].y = cy - hh;
        tri[1].x = cx - hw; tri[1].y = cy + hh;
        tri[2].x = cx + hw; tri[2].y = cy;
    }
#if XPAINTER_POLYGON_ON
    /* Qt 6.8 qcommonstyle.cpp:803-804（PE_IndicatorArrow*）：
       `setPen(palette.buttonText().color())` + `setBrush(palette.buttonText())`。
       drawPolygon 的填充色来自 brush，描边来自 pen ⇒ 两样都要设，
       否则三角形沿用调用方遗留的画笔/画刷（颜色不可控）。 */
    XPainter_setPen(painter, fg);
    XPainter_setBrush(painter, fg);
    XPainter_drawPolygon(painter, tri, 3, true);
#else
    /* POLYGON 裁剪时按填充行近似（与关闭形状时的既有裁剪行为一致）。 */
    {
        int i;
        for (i = 0; i < hh; ++i) {
            int w = (i + 1) * hw / hh;
            if (dir == 0)
                XPainter_fillRect(painter, &(XRect){cx - w, cy - hh + i,
                                                    w * 2, 1}, fg);
            else if (dir == 1)
                XPainter_fillRect(painter, &(XRect){cx - w,
                                                    cy + hh - 1 - i,
                                                    w * 2, 1}, fg);
            else if (dir == 2)
                XPainter_fillRect(painter, &(XRect){cx - hh + i, cy - w,
                                                    1, w * 2}, fg);
            else
                XPainter_fillRect(painter, &(XRect){cx + hh - 1 - i,
                                                    cy - w, 1, w * 2}, fg);
        }
    }
#endif /* XPAINTER_POLYGON_ON */
}

/** @brief 焦点框颜色（PE_FrameFocusRect 的 Qt 6.8 口径）。
 *
 *  Qt 6.8 `QCommonStyle::drawPrimitive(PE_FrameFocusRect)`
 *  （qcommonstyle.cpp:214-232）的取色顺序：
 *  - `QStyleOptionFocusRect::backgroundColor` 有效（qstyleoption.h:80）
 *    ⇒ 按 HSV 明度取黑/白：`v >= 128` 为黑，否则白；
 *  - 否则 `opt->palette.windowText().color()`。
 *
 *  **不是** ButtonText，也不是 Text。本机 Qt 6.8.0 offscreen 探针
 *  （QCommonStyle 直画，palette WindowText=红 / ButtonText=绿 / Text=蓝）
 *  实测焦点线像素为 `#FF0000`（WindowText）。X 侧没有 QColor 的
 *  “invalid” 态，`m_backgroundColor == 0` 即视为未设置（`*_init` 清零），
 *  且仅当 `m_optionType` 确为 SO_FocusRect 时才读取派生字段——Qt 侧
 *  `qstyleoption_cast` 做的正是同一类型闸。
 *
 *  @param option 非 NULL 的样式选项（调用方保证）。
 *  @return ARGB32 焦点框色；调色板缺省/透明时回落不透明黑。
 */
static uint32_t xcs_focusRectColor(const XStyleOption* option)
{
    uint32_t bg = 0;
    if (option->m_optionType == XStyleOptionType_FocusRect) {
        bg = ((const XStyleOptionFocusRect*)option)->m_backgroundColor;
    }
    if (bg != 0) {
        /* HSV 的 V 分量 = RGB 最大通道（Qt QColor::getHsv 的 v，0..255）。 */
        uint32_t r = (bg >> 16) & 0xFFu;
        uint32_t g = (bg >> 8) & 0xFFu;
        uint32_t b = bg & 0xFFu;
        uint32_t v = r > g ? r : g;
        if (b > v) v = b;
        return v >= 128u ? 0xFF000000u : 0xFFFFFFFFu;
    }
    {
        uint32_t c = xcs_color(option, XPaletteColorRole_WindowText);
        return c ? c : 0xFF000000u;
    }
}

/** @brief 绘制焦点框（PE_FrameFocusRect：虚线矩形）。
 *
 *  @note 画笔必须在绘制前显式设置：Qt 的焦点框色取自选项调色板
 *        （见 `xcs_focusRectColor`），不能沿用调用方遗留的画笔颜色
 *        （否则框色取决于最后一次 setPen，可能不是焦点色甚至不可见）。
 *        虚线节奏（每 4px 画 2px 段）沿用既有实现；Qt QCommonStyle 用
 *        `qDrawPlainRect` 实线且内缩 1px，属本框架既有的视觉取舍，
 *        不在本轮颜色修复范围内。 */
static void xcs_drawFocusRect(XStyle* self, const XStyleOption* option,
                              XPainter* painter)
{
    uint32_t fg;
    XRect r;
    int i;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    fg = xcs_focusRectColor(option);
    if (r.width < 2 || r.height < 2) return;
    XPainter_setPen(painter, fg);
    /* 四边虚线（drawLine 逐段，对标 Qt dotted 焦点框）。 */
    for (i = 0; i < r.width; i += 4) {
        int seg = (i + 2 <= r.width) ? 2 : (r.width - i);
        XPainter_drawLine(painter, r.x + i, r.y, r.x + i + seg, r.y);
        XPainter_drawLine(painter, r.x + i, r.y + r.height - 1,
                          r.x + i + seg, r.y + r.height - 1);
    }
    for (i = 0; i < r.height; i += 4) {
        int seg = (i + 2 <= r.height) ? 2 : (r.height - i);
        XPainter_drawLine(painter, r.x, r.y + i, r.x, r.y + i + seg);
        XPainter_drawLine(painter, r.x + r.width - 1, r.y + i,
                          r.x + r.width - 1, r.y + i + seg);
    }
}

/** @brief 绘制进度槽（CE_ProgressBarGroove）。 */
static void xcs_drawProgressGroove(XStyle* self,
                                   const XStyleOption* option,
                                   XPainter* painter)
{
    uint32_t base;
    uint32_t dark;
    uint32_t light;
    XRect r;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    base = xcs_color(option, XPaletteColorRole_Base);
    dark = xcs_color(option, XPaletteColorRole_Dark);
    light = xcs_color(option, XPaletteColorRole_Light);
    if (base == 0) base = 0xFFFFFFFFu;
    if (dark == 0) dark = 0xFF808080u;
    if (light == 0) light = 0xFFE0E0E0u;
    if (!xcs_fillWithBrush(painter, option, XPaletteColorRole_Base, &r))
        XPainter_fillRect(painter, &r, base);
    /* 凹陷描边：上/左 Dark，下/右 Light（对标原 XProgressBar 实现）。 */
    XPainter_fillRect(painter, &(XRect){r.x, r.y, r.width, 1}, dark);
    XPainter_fillRect(painter, &(XRect){r.x, r.y, 1, r.height}, dark);
    XPainter_fillRect(painter, &(XRect){r.x, r.y + r.height - 1,
                                        r.width, 1}, light);
    XPainter_fillRect(painter, &(XRect){r.x + r.width - 1, r.y,
                                        1, r.height}, light);
}

/** @brief 绘制进度内容（CE_ProgressBarContents：高亮块 / busy 游动块）。
 *
 *  2026-11-11（P0-65/P0-E9）补齐两处与 Qt 6.8 qcommonstyle.cpp
 *  CE_ProgressBarContents（:1569-1660）对齐的行为：
 *  - `invertedAppearance` 真正生效：反向时进度块从另一端生长
 *    （水平 = `r.x+1+(w-2-len)`、垂直 = `r.y+1`；缺省水平左→右、
 *    垂直下→上，与 XProgressBar 无样式回退路径同口径）；
 *  - `setRange(0,0)` 的 busy 态：Qt 画一条 4px 游动线（:1595-1610），
 *    位置 = `(progress-min) % (2w)` 过半折返，`reverse` 时从另一端数。
 *    X 的绘制原语只有矩形，这里等价为 4px 宽（水平）/4px 高（垂直）
 *    的高亮块；推进量由 progress 值驱动（Qt 同：QProgressBar 无内部
 *    动画定时器，靠 setValue 推进）。
 */
static void xcs_drawProgressContents(XStyle* self,
                                     const XStyleOption* option,
                                     XPainter* painter)
{
    uint32_t hl;
    XRect r;
    double frac;
    int len;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    hl = xcs_color(option, XPaletteColorRole_Highlight);
    if (hl == 0) hl = 0xFF2A82DAu;
    /* busy（minimum == maximum == 0）优先于比例填充。 */
    if (option->m_progressMin == 0 && option->m_progressMax == 0) {
        int span = option->m_horizontal ? (r.width - 2) : (r.height - 2);
        int pos;
        bool reverse;
        if (span <= 0) return;
        pos = (option->m_progressValue - option->m_progressMin) % (span * 2);
        if (pos < 0) pos = -pos; /* 负 progress：取模为负，折成正值防越界。 */
        if (pos > span) pos = 2 * span - pos;
        /* 水平看布局方向（Qt reverse = direction==RTL），垂直恒反向；
         * invertedAppearance 再翻一次（Qt 同式）。 */
        reverse = option->m_horizontal ? (option->m_direction == 1) : true;
        if (option->m_progressInverted) reverse = !reverse;
        if (reverse) pos = span - pos;
        if (option->m_horizontal)
            XPainter_fillRect(painter,
                &(XRect){r.x + 1 + pos, r.y + 1, 4, r.height - 2}, hl);
        else
            XPainter_fillRect(painter,
                &(XRect){r.x + 1, r.y + 1 + pos, r.width - 2, 4}, hl);
        return;
    }
    frac = (option->m_progressMax > option->m_progressMin)
        ? (double)(option->m_progressValue - option->m_progressMin)
          / (double)(option->m_progressMax - option->m_progressMin)
        : 0.0;
    if (frac < 0.0) frac = 0.0;
    if (frac > 1.0) frac = 1.0;
    if (option->m_horizontal) {
        /* 内缩 1px（对标 QProgressBar 内容与槽的 1px 边距）。 */
        len = (int)((r.width - 2) * frac);
        if (len < 1 && frac > 0.0) len = 1;
        if (len > r.width - 2) len = r.width - 2;
        XPainter_fillRect(painter,
            &(XRect){option->m_progressInverted
                         ? (r.x + 1 + (r.width - 2 - len))
                         : (r.x + 1),
                     r.y + 1, len, r.height - 2}, hl);
    } else {
        len = (int)((r.height - 2) * frac);
        if (len < 1 && frac > 0.0) len = 1;
        if (len > r.height - 2) len = r.height - 2;
        XPainter_fillRect(painter,
            &(XRect){r.x + 1,
                     option->m_progressInverted
                         ? (r.y + 1)
                         : (r.y + 1 + (r.height - 2) - len),
                     r.width - 2, len}, hl);
    }
}

/** @brief 绘制按钮控件（CE_PushButton：面板+标签+焦点）。 */
static void xcs_drawPushButton(XStyle* self, const XStyleOption* option,
                               XPainter* painter, const XWidget* widget)
{
    XStyleOption panel;
    XRect content;
    uint32_t textColor;
    (void)widget;
    if (!option || !painter) return;
    panel = *option;
    panel.m_type = XStylePE_PanelButtonCommand;
    xcs_drawPanelButtonCommand(self, &panel, painter);
    if (option->m_text && option->m_text[0]) {
        content = option->m_rect;
        content.x += 4;
        content.width -= 8;
        textColor = option->m_textColor;
        if (textColor == 0) textColor = xcs_buttonText(option);
        xcs_drawTextInRect(painter, &content, option->m_text, textColor);
    }
    if (option->m_state & XStyleState_HasFocus) {
        XStyleOption focus = *option;
        XRect fr = option->m_rect;
        focus.m_type = XStylePE_FrameFocusRect;
        fr.x += 3;
        fr.y += 3;
        fr.width -= 6;
        fr.height -= 6;
        focus.m_rect = fr;
        xcs_drawFocusRect(self, &focus, painter);
    }
}

/** @brief 绘制复选/单选控件（CE_CheckBox/CE_RadioButton：指示器+标签）。 */
static void xcs_drawCheckable(XStyle* self, int ce,
                              const XStyleOption* option,
                              XPainter* painter)
{
    XStyleOption ind;
    XRect indRect;
    XRect labelRect;
    uint32_t textColor;
    (void)ce;
    if (!option || !painter) return;
    int indW = XStyle_pixelMetric_base(self, XStylePM_IndicatorWidth, option);
    int spacing = XStyle_pixelMetric_base(self, XStylePM_CheckBoxLabelSpacing,
                                     option);
    ind = *option;
    indRect.x = option->m_rect.x;
    indRect.y = option->m_rect.y +
        (option->m_rect.height - indW) / 2;
    indRect.width = indW;
    indRect.height = indW;
    if (indRect.y < option->m_rect.y) indRect.y = option->m_rect.y;
    ind.m_rect = indRect;   /* 指示器子矩形：此前漏赋值，圆环画到了整按钮中心。 */
    if (ce == XStyleCE_CheckBox) {
        ind.m_type = XStylePE_IndicatorCheckBox;
        xcs_drawIndicatorCheckBox(self, &ind, painter);
    } else {
        ind.m_type = XStylePE_IndicatorRadioButton;
        xcs_drawIndicatorRadioButton(self, &ind, painter);
    }
    if (option->m_text && option->m_text[0]) {
        labelRect = option->m_rect;
        labelRect.x += indW + spacing;
        labelRect.width -= indW + spacing;
        textColor = option->m_textColor;
        if (textColor == 0) textColor = xcs_buttonText(option);
        xcs_drawTextInRectVCenter(painter, &labelRect, option->m_text,
                                  textColor);
    }
}

/** @brief 页签形状码（Qt QTabBar::Shape 编号 0..7）。
 * @details 选项是派生 XStyleOptionTab 时取 m_shape（对标 Qt
 *          `qstyleoption_cast<const QStyleOptionTab*>`，qcommonstyle.cpp:
 *          1847 / qfusionstyle.cpp:1661）；否则按缺省 RoundedNorth。
 *          下转守卫口径同本文件标题栏/复杂选项的既有写法
 *          （XCommonStyle.c:2602-2611：非目标类型不得越界读派生字段）。 */
static int xcs_tabShapeOf(const XStyleOption* option)
{
    if (option && option->m_optionType == XStyleOptionType_Tab)
        return ((const XStyleOptionTab*)option)->m_shape;
    return 0; /* RoundedNorth。 */
}

/** @brief 页签特性位（对标 QStyleOptionTab::features）。
 * @details 只在派生 XStyleOptionTab 上读取（`qstyleoption_cast<
 *          const QStyleOptionTab*>` 的下转守卫同 xcs_tabShapeOf）；非页签选项
 *          返回 0。当前唯一被样式层消费的位是 HasFrame：XTabBar 按父控件
 *          是否为 XTabWidget 置位（qtabbar.cpp:183-186），Fusion 用它选择
 *          「贴容器边框的页签底色」（qfusionstyle.cpp:1713-1715）。 */
static uint32_t xcs_tabFeaturesOf(const XStyleOption* option)
{
    if (option && option->m_optionType == XStyleOptionType_Tab)
        return ((const XStyleOptionTab*)option)->m_features;
    return 0;
}

/** @brief 页签段位置（对标 QStyleOptionTab::position）。
 * @details 样式层只消费**唯一可见页签**这一档：Qt 的
 *          `int tabOverlap = onlyOne ? 0 : proxy()->pixelMetric(
 *           PM_TabBarTabOverlap, ...)`（qcommonstyle.cpp:1851-1853）。
 *          XTabBar 按「首/末可见页签」置 Beginning/End/Middle/
 *          OnlyOneTab（XTabBar.c:1306-1313，对标 qtabbar.cpp:166-181）。
 *          下转守卫同 xcs_tabShapeOf（非页签选项不得越界读派生字段）；
 *          非页签选项返回 -1 —— 既不是 OnlyOneTab，也不与合法值 0..4
 *          混淆（XStyleOptionTabPosition_Moving=4）。 */
static int xcs_tabPositionOf(const XStyleOption* option)
{
    if (option && option->m_optionType == XStyleOptionType_Tab)
        return ((const XStyleOptionTab*)option)->m_position;
    return -1;
}

/** @brief 三角页签的 Qt **10 点**多边形（qcommonstyle.cpp:1894-1948 逐步同序）。
 *
 * @details [Qt 6.8 对齐 2026-11-26] 此前这里是「背离 pane 一侧斜切」的 4 点
 *          近似；Qt 的 QCommonStyle 对 Triangular* 四档实际用的是
 *          `QPolygon a(10)`（qcommonstyle.cpp:1894），点序/坐标分两族构造：
 *          - **N/S 族**（qcommonstyle.cpp:1896-1922）：
 *            `p0=(0,-1) p1=(0,0)`；`y = rect.height()-2`、`x = y/3`；
 *            `p2=(x++, y-1)`；`++x`；`p3=(x++, y++)`；`p4=(x, y)`
 *            —— 两个后自增使 p3/p4 比 p2 多走 2/3 px，形成
 *            「2px 竖壁 + 1px 台阶」的肩部（这就是 4 点近似唯一画不出的部分）；
 *            再以 `right = rect.width()-1` 镜像前 5 点为后 5 点
 *            （`p[9-i] = (right-p[i].x, p[i].y)`，:1908-1910）；
 *            TriangularNorth 最后把全部 y 翻成 `height-1-y`（:1911-1914），
 *            使台阶落在背离 pane 的顶边。
 *          - **E/W 族**（qcommonstyle.cpp:1923-1946）：同法，但
 *            `x = rect.width()-2`、`y = x/3`（:1927-1928），镜像轴换成
 *            `bottom = rect.height()-1`（:1934-1936），TriangularWest 再把
 *            x 翻成 `width-1-x`（:1937-1940）。
 *          - `p0/p1`（N/S 的 y=-1、E/W 的 x=-1）与镜像出的最后一点天然
 *            **越出页签矩形 1px**，压在 pane 一侧——Qt 靠这 1px 让页签与
 *            容器边无缝，**不是**笔误（见 :1896 的 `-1`）。
 *          - Rounded*（0..3）**不产生多边形**：Qt 的 switch 只列 Triangular
 *            四档（:1896/:1923 的 case 标签），圆角档由 Fusion 的
 *            `drawRoundedRect(..., 2.0, 2.0)` 绘制（qfusionstyle.cpp:1740/1745）。
 * @param shape 页签形状（Qt QTabBar::Shape，仅 4..7 有效）。
 * @param r 页签矩形（**已按 Qt 的 !selected 预处理**：先收 tabOverlap、
 *          再三边内缩 1px，见 xcs_drawTabShape；本函数不再动矩形）。
 * @param pts 输出 10 点（已平移到绝对坐标：`a.translate(rect.left(),
 *            rect.top())`，:1915/1940；Qt 在 :1917/:1942 还做 0.5 设备
 *            平移，本库由整数光栅的边界约定等价承担——见 xcs_drawTabShape
 *            绘制块注）。
 * @return 写入点数（10）；非三角档、参数无效或矩形过小时返回 0。
 */
static int xcs_tabPolygon(int shape, const XRect* r, XPoint pts[10])
{
    XPoint a[10];
    int w, h, x0, y0, right, bottom, i;
    if (!r || !pts || shape < 4 || shape > 7) return 0;
    w = r->width;
    h = r->height;
    if (w < 2 || h < 2) return 0;
    if (shape == 4 || shape == 5) {          /* TriangularNorth / South */
        right = w - 1;
        y0 = h - 2;
        x0 = y0 / 3;                         /* Qt：x = y / 3（整数除法）。 */
        a[0].x = 0;       a[0].y = -1;       /* a.setPoint(0, 0, -1) */
        a[1].x = 0;       a[1].y = 0;
        a[2].x = x0;      a[2].y = y0 - 1;   /* a.setPoint(2, x++, y - 1) */
        a[3].x = x0 + 2;  a[3].y = y0;       /* ++x; a.setPoint(3, x++, y++) */
        a[4].x = x0 + 3;  a[4].y = y0 + 1;   /* p3 的 y++ 落到 p4 */
        for (i = 0; i < 5; ++i) {            /* :1908-1910 右侧镜像 */
            a[9 - i].x = right - a[i].x;
            a[9 - i].y = a[i].y;
        }
        if (shape == 4) {                    /* :1911-1914 North 翻转 y */
            for (i = 0; i < 10; ++i)
                a[i].y = h - 1 - a[i].y;
        }
    } else {                                 /* TriangularWest / East */
        bottom = h - 1;
        x0 = w - 2;                          /* Qt：x = rect.width() - 2 */
        y0 = x0 / 3;                         /* Qt：y = x / 3 */
        a[0].x = -1;      a[0].y = 0;        /* a.setPoint(0, -1, 0) */
        a[1].x = 0;       a[1].y = 0;
        a[2].x = x0 - 1;  a[2].y = y0;       /* a.setPoint(2, x-1, y++) */
        a[3].x = x0;      a[3].y = y0 + 2;   /* ++y; a.setPoint(3, x++, y++) */
        a[4].x = x0 + 1;  a[4].y = y0 + 3;
        for (i = 0; i < 5; ++i) {            /* :1934-1936 下侧镜像 */
            a[9 - i].x = a[i].x;
            a[9 - i].y = bottom - a[i].y;
        }
        if (shape == 6) {                    /* :1937-1940 TriangularWest 翻转 x
                                              * （Qt 原文只对 West 翻转；East 不翻，
                                              *  故 East 的页面侧出血在左、West 在右） */
            for (i = 0; i < 10; ++i)
                a[i].x = w - 1 - a[i].x;
        }
    }
    for (i = 0; i < 10; ++i) {               /* a.translate(rect.left(), top()) */
        pts[i].x = a[i].x + r->x;
        pts[i].y = a[i].y + r->y;
    }
    return 10;
}

/** @brief 选中页签的「接地面」（HasFrame 时把贴 pane 一侧的 1px 画成
 *         容器底色，使页签与容器边框连成一体）。
 * @details Qt 6.8 的依据链：
 *          - `QTabBar::initStyleOption` 在父控件是 QTabWidget 时置
 *            `QStyleOptionTab::HasFrame`（qtabbar.cpp:183-186）；
 *          - QFusionStyle 的 CE_TabBarTabShape 用该位选页签底色
 *            `tabFrameColor`（否则 `palette.window()`，qfusionstyle.cpp:
 *            1713-1715），并在选中页签的贴 pane 边补一条 `tabFrameColor`
 *            （qfusionstyle.cpp:1752-1757：North 的底边）。
 *          本库的容器边框取 Mid 描边 + Window 填充（见
 *          xcs_drawFrameTabWidget），故「接地色」= Window：未选中页签在
 *          xcs_drawTabShape 里直接用 Window 作底，选中页签保留 Base 底、
 *          只把贴 pane 的 1px 换成 Window —— 页签与容器边框之间不再出现
 *          色阶断层（QCommonStyle 本身不消费该位，Fusion 才消费）。
 * @param painter 绘制器。
 * @param shape 页签形状（Qt QTabBar::Shape 0..7），决定 pane 在哪一侧：
 *        North 族底、South 族顶、West 族右、East 族左。
 * @param r 页签矩形。
 * @param color 接地色（调色板 Window）。 */
static void xcs_drawTabGroundStrip(XPainter* painter, int shape,
                                   const XRect* r, uint32_t color)
{
    int x0, y0, x1, y1;
    if (!painter || !r || r->width < 3 || r->height < 3) return;
    x0 = r->x;
    y0 = r->y;
    x1 = r->x + r->width - 1;
    y1 = r->y + r->height - 1;
    switch (shape) {
    case 1: /* RoundedSouth */
    case 5: /* TriangularSouth：pane 在顶。 */
        XPainter_fillRect(painter, &(XRect){x0 + 1, y0, r->width - 2, 1},
                          color);
        break;
    case 2: /* RoundedWest */
    case 6: /* TriangularWest：pane 在右。 */
        XPainter_fillRect(painter, &(XRect){x1, y0 + 1, 1, r->height - 2},
                          color);
        break;
    case 3: /* RoundedEast */
    case 7: /* TriangularEast：pane 在左。 */
        XPainter_fillRect(painter, &(XRect){x0, y0 + 1, 1, r->height - 2},
                          color);
        break;
    default: /* RoundedNorth / TriangularNorth：pane 在底。 */
        XPainter_fillRect(painter, &(XRect){x0 + 1, y1, r->width - 2, 1},
                          color);
        break;
    }
}

/** @brief 绘制页签形状（CE_TabBarTabShape）。
 * @details [2026-11-18 Qt 6.8 对齐：tabShape 绘制消费] 形状此前未消费
 *          （Rounded/Triangular 画法完全一致）。现按 Qt 口径分档：
 *          - **Rounded 档**（0..3）：圆角矩形，半径 2 —— Qt Fusion 的
 *            `drawRoundedRect(drawRect.adjusted(0,0,-1,-1), 2.0, 2.0)`
 *            （qfusionstyle.cpp:1740/1745，四种朝向由旋转矩阵统一成同一
 *            圆角矩形，qfusionstyle.cpp:1684-1705）；
 *          - **Triangular 档**（4..7）：Qt QCommonStyle 的 **10 点多边形**
 *            （qcommonstyle.cpp:1894-1948：`QPolygon a(10)` + 右侧/下侧
 *            镜像 + North 翻 y / West 翻 x；Fusion 对三角档回落
 *            `QCommonStyle::drawControl`，qfusionstyle.cpp:1703-1707）。
 *            [2026-11-26] 由 4 点梯形近似改为**逐点复刻**：台阶点序
 *            （2px 竖壁 + 1px 台阶）与 Antialiasing（qcommonstyle.cpp:
 *            1916-1917 / 1941-1942）全部按原文；Qt 在这两处还配了
 *            `translate(0, 0.5)`（N/S）/ `translate(0.5, 0)`（E/W），
 *            本库以其整数光栅的边界约定等价承担（见下方绘制块注，
 *            与 XFusionStyle.c:174-178 同口径）。
 *            [2026-11-27 补齐 tabOverlap 预调整] 未选中三角页签先按
 *            Qt 的 `rect.adjust(0,0,0,-tabOverlap)` 等把 tabOverlap
 *            （相邻页签互相压盖量）从**贴 pane 的一侧**收进来，再按
 *            `rect.adjust(1,1,-1,0)` 等三边内缩 1px
 *            （qcommonstyle.cpp:1851-1880）。tabOverlap 取
 *            `onlyOne ? 0 : pixelMetric(PM_TabBarTabOverlap)`（:1851-1853）：
 *            本样式自报 3（本文件 XStylePM_TabBarTabOverlap，XCommonStyle.c:
 *            4397，对标 qcommonstyle.cpp:4695），Fusion 覆盖层自报 1
 *            （XFusionStyle.c:419 对标 qfusionstyle.cpp:2977；三角档经
 *            Fusion 绘制时回落到本函数，故实际取 1，与 Qt 的
 *            QFusionStyle→QCommonStyle 回落同口径）。选中档按 Qt 原文
 *            **整块不执行**（`if (!selected)` 把两段都包住，:1855）——
 *            本机 Qt 6.8.0 offscreen 探针实测选中档在 position 四值下
 *            像素完全一致 ⇒ tabOverlap 对选中档恒不生效。矩形/圆角档
 *            不消费该度量（Qt 的预调整只在三角 switch 内）；
 *          - 非派生选项（缺省 RoundedNorth）：沿用原矩形画法。
 *          贴边亮/暗线随之只画在形状的实际边上（三角档不横穿斜角）。 */
static void xcs_drawTabShape(XStyle* self, const XStyleOption* option,
                             XPainter* painter)
{
    uint32_t base;
    uint32_t dark;
    uint32_t light;
    uint32_t window;
    XRect r;
    XRect polyRect;
    bool selected;
    bool hasFrame;
    int shape;
    int insetV = 0;
    int insetH = 0;
    XPoint pts[10];
    int pointCount;
    if (!option || !painter) return;
    r = option->m_rect;
    selected = option->m_tabSelected;
    /* [Qt 6.8 对齐 2026-11-18] 页签接地位（HasFrame）由 XTabBar 按父控件
     * 是否 XTabWidget 置位（qtabbar.cpp:183-186）。消费口径按
     * QFusionStyle 的 HasFrame 分支（qfusionstyle.cpp:1713-1715）：
     * 有边框 ⇒ 未选中页签以容器底色（本库边框颜色口径的 Window）作底，
     * 与容器连成一体；无边框（独立页签条）⇒ 维持原 Button 底。
     * 选中页签仍用 Base 底（页区前景色），贴 pane 的 1px 由
     * xcs_drawTabGroundStrip 换成挤接色。 */
    hasFrame = (xcs_tabFeaturesOf(option) &
                XStyleOptionTabFeature_HasFrame) != 0;
    window = xcs_color(option, XPaletteColorRole_Window);
    if (window == 0) window = 0xFFEFEFEFu;
    base = selected
        ? xcs_color(option, XPaletteColorRole_Base)
        : (hasFrame ? window : xcs_color(option, XPaletteColorRole_Button));
    dark = xcs_color(option, XPaletteColorRole_Dark);
    light = xcs_color(option, XPaletteColorRole_Light);
    if (base == 0) base = 0xFFCFCFCFu;
    if (dark == 0) dark = 0xFF808080u;
    if (light == 0) light = 0xFFE0E0E0u;
    if (r.width < 2 || r.height < 2) return;
    shape = xcs_tabShapeOf(option);
    /* Qt 的矩形预处理（qcommonstyle.cpp:1851-1880），两段**按原文顺序**
     * 叠加：
     * ① 相邻页签互相压盖量（:1851-1853）：
     *    `int tabOverlap = onlyOne ? 0 : proxy()->pixelMetric(
     *     PM_TabBarTabOverlap, opt, widget);` —— 唯一可见页签
     *    （position == OnlyOneTab）时取 0；其余（含非页签选项）取本样式
     *    上报值（本类 3 / Fusion 覆盖层 1，见函数头注）。
     * ② 未选中页签的预调整（:1855-1880）：先把 tabOverlap 从**贴 pane
     *    的一侧**收进来（North 收底、South 收顶、West 收右、East 收左），
     *    再按形状做 1px 三边内缩（故意让轮廓与邻页签/基线之间留缝）。
     *    选中档整块不执行（Qt 的 `if (!selected)` 把①的压盖量预调整与
     *    ②的内缩一起包住，:1855；本机 Qt 6.8.0 offscreen 探针实测选中档在
     *    position=Beginning/Middle/End/OnlyOneTab 下像素一致）⇒ 两档取
     *    **同一个度量来源**，但只有未选中档落预调整。
     * 度量为 3 时的净落位（相对页签矩形，Qt 6.8.0 探针实测，见
     * Test/QtAlign/XTabBarAlignTest.c 的 triangularShapeQtTenPointPolygon）：
     * North 底边收 3、South 顶边收 3、West 右边收 3、East 左边收 3；
     * 背离 pane 的一侧只受 1px 内缩影响（与改前一致）。 */
    polyRect = r;
    if (shape >= 4 && shape <= 7 && !selected) {
        int tabOverlap = 0;
        if (xcs_tabPositionOf(option) != XStyleOptionTabPosition_OnlyOneTab)
            tabOverlap = XStyle_pixelMetric_base(self,
                XStylePM_TabBarTabOverlap, option);
        switch (shape) {
        case 4: /* TriangularNorth：adjust(0,0,0,-tabOverlap)+(1,1,-1,0) */
            polyRect.height -= tabOverlap;
            polyRect.x += 1;
            polyRect.y += 1;
            polyRect.width -= 2;
            polyRect.height -= 1;
            break;
        case 5: /* TriangularSouth：adjust(0,tabOverlap,0,0)+(1,0,-1,-1) */
            polyRect.y += tabOverlap;
            polyRect.height -= tabOverlap;
            polyRect.x += 1;
            polyRect.width -= 2;
            polyRect.height -= 1;
            break;
        case 6: /* TriangularWest：adjust(0,0,-tabOverlap,0)+(1,1,0,-1) */
            polyRect.width -= tabOverlap;
            polyRect.x += 1;
            polyRect.y += 1;
            polyRect.width -= 1;
            polyRect.height -= 2;
            break;
        default: /* 7 = TriangularEast：adjust(tabOverlap,0,0,0)+(0,1,-1,-1) */
            polyRect.x += tabOverlap;
            polyRect.width -= tabOverlap;
            polyRect.y += 1;
            polyRect.width -= 1;
            polyRect.height -= 2;
            break;
        }
    }
    pointCount = xcs_tabPolygon(shape, &polyRect, pts);
    if (pointCount == 10) {
        /* 三角档：Qt QCommonStyle 的单一轮廓绘制 ——
         * `p->setPen(QPen(tab->palette.windowText(), 0))` 后
         * `path.addPolygon(a); p->drawPath(path)`（qcommonstyle.cpp:
         * 1886-1948），一次 drawPath 同时填充与描边。渐变刷对非矩形无
         * 裁剪路径，故仍用实色（与 Qt 的单色 drawPath 同观感；笔色沿用
         * 本库既有的「选中亮/普通暗」口径，不改调色板语义）。 */
        XPainter_save(painter);
        XPainter_setBrush(painter, base);
        XPainter_setPen(painter, selected ? light : dark);
#if XPAINTER_RENDERHINT_ON
        /* qcommonstyle.cpp:1916 / 1941：`p->setRenderHint(
         * QPainter::Antialiasing)` —— 台阶与斜边按覆盖率混合。 */
        XPainter_setRenderHint(painter, XPainterRenderHint_Antialiasing, true);
#endif /* XPAINTER_RENDERHINT_ON */
        /* [半像素平移的等价落法] Qt 在 AA 之后还做了
         * `p->translate(0, 0.5)`（N/S，qcommonstyle.cpp:1917）/
         * `p->translate(0.5, 0)`（E/W，:1942），目的是把 Qt 光栅器
         * **中心约定**的 1px cosmetic 描边挪进像素行内（描边带落在
         * `[c, c+1]`，而不是 `[c-0.5, c+0.5]` 跨两行各半）。
         * **本库的整数光栅没有半像素平移**：多边形顶点先经 painterRound
         * 取整（XPainter.c 的 painterDrawPolyLineFloat），横/竖边再走
         * Bresenham 直写第 c 行 —— 即 1px 描边本来就整行落在第 c 行上
         * （与填充在 c 处半覆盖的那一行重合，见
         * painterGlyphContoursAlphaCoverage 的 yc = py±0.375 采样）。
         * 因此 Qt 的 `translate(0.5)` 在这里是**恒等映射**：照抄只会把
         * 横/竖描边多推一行、与斜边的 AA 位置错开 1px（角上留台阶）。
         * 这条口径与 XFusionStyle.c:174-178 已经落地的
         * 「整数光栅没有半像素平移，QFusion 的 translate(0.5,-0.5) 用
         * 坐标内缩等价」同一处理。 */
        XPainter_drawPolygon(painter, pts, pointCount,
                             XPainterFillRule_OddEven);
        XPainter_restore(painter);
        if (hasFrame && selected)
            xcs_drawTabGroundStrip(painter, shape, &r, window);
        return;
    }
    if (option->m_optionType == XStyleOptionType_Tab) {
        /* 圆角档：Qt Fusion 的圆角矩形（半径 2）。描边同色，轮廓只来自
         * 填充；贴边线两端各让出半径，不越过圆角。 */
        XPainter_setBrush(painter, base);
        XPainter_setPen(painter, base);
        XPainter_drawRoundedRect(painter, &r, 2, 2);
        insetV = 2;
        insetH = 2;
    } else {
        if (!xcs_fillWithBrush(painter, option, XPaletteColorRole_Base, &r))
            XPainter_fillRect(painter, &r, base);
    }
    /* 贴边线：选中=上/左/右亮边（下边融入容器）；普通=顶亮、左右暗。
     * 圆角档四角让出圆角半径（insetV/insetH=2），否则直角页签取 0。 */
    {
        int lx = r.x + insetH;
        int rx = r.x + r.width - 1 - insetH;
        int ty = r.y + insetV;
        int by = r.y + r.height - 1 - insetV;
        if (rx < lx) rx = lx;
        if (by < ty) by = ty;
        if (selected) {
            XPainter_fillRect(painter, &(XRect){lx, ty, rx - lx + 1, 1}, light);
            XPainter_fillRect(painter, &(XRect){r.x, ty, 1, by - ty + 1}, light);
            XPainter_fillRect(painter, &(XRect){r.x + r.width - 1, ty, 1,
                                                by - ty + 1}, light);
        } else {
            XPainter_fillRect(painter, &(XRect){lx, ty, rx - lx + 1, 1}, light);
            XPainter_fillRect(painter, &(XRect){r.x, ty, 1, by - ty + 1}, dark);
            XPainter_fillRect(painter, &(XRect){r.x + r.width - 1, ty, 1,
                                                by - ty + 1}, dark);
        }
    }
    if (hasFrame && selected)
        xcs_drawTabGroundStrip(painter, shape, &r, window);
}

/** @brief 绘制进度块（PE_IndicatorProgressChunk：Highlight 色填充，
 *         水平时上下各留 3px，垂直时左右各留 2px）。 */
static void xcs_drawProgressChunk(XStyle* self, const XStyleOption* option,
                                  XPainter* painter)
{
    uint32_t hl;
    XRect r;
    bool vertical;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    hl = xcs_color(option, XPaletteColorRole_Highlight);
    if (hl == 0) hl = 0xFF2A82DAu;
    vertical = !(option->m_state & XStyleState_Horizontal);
    if (!vertical) {
        XPainter_fillRect(painter,
            &(XRect){r.x, r.y + 3, r.width - 2, r.height - 6}, hl);
    } else {
        XPainter_fillRect(painter,
            &(XRect){r.x + 2, r.y, r.width - 6, r.height - 2}, hl);
    }
}

/** @brief 绘制凸起面板（对标 qDrawShadePanel sunken=false）。 */
static void xcs_drawShadePanel(XStyle* self, const XStyleOption* option,
                               XPainter* painter, int lineWidth)
{
    uint32_t button;
    uint32_t light;
    uint32_t dark;
    XRect r;
    int i;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    button = xcs_color(option, XPaletteColorRole_Button);
    light = xcs_color(option, XPaletteColorRole_Light);
    dark = xcs_color(option, XPaletteColorRole_Dark);
    if (button == 0) button = 0xFFCFCFCFu;
    if (light == 0) light = 0xFFE0E0E0u;
    if (dark == 0) dark = 0xFF808080u;
    if (lineWidth < 1) lineWidth = 1;
    if (r.width <= lineWidth * 2 || r.height <= lineWidth * 2) return;
    if (!xcs_fillWithBrush(painter, option, XPaletteColorRole_Button, &r))
        XPainter_fillRect(painter, &r, button);
    for (i = 0; i < lineWidth; ++i) {
        XPainter_fillRect(painter,
            &(XRect){r.x + i, r.y + i, r.width - i * 2, 1}, light);
        XPainter_fillRect(painter,
            &(XRect){r.x + i, r.y + i, 1, r.height - i * 2}, light);
        XPainter_fillRect(painter,
            &(XRect){r.x + i, r.y + r.height - 1 - i,
                     r.width - i * 2, 1}, dark);
        XPainter_fillRect(painter,
            &(XRect){r.x + r.width - 1 - i, r.y + i,
                     1, r.height - i * 2}, dark);
    }
}

/** @brief 绘制工具栏把手（PE_IndicatorToolBarHandle：两段凸起面板）。 */
static void xcs_drawToolBarHandle(XStyle* self,
                                  const XStyleOption* option,
                                  XPainter* painter)
{
    XRect r;
    XStyleOption sub;
    if (!option || !painter) return;
    r = option->m_rect;
    sub = *option;
    if (option->m_state & XStyleState_Horizontal) {
        int x = r.width / 3;
        if (r.height > 4) {
            XRect_init(&sub.m_rect, r.x + x, r.y + 2, 3, r.height - 4);
            xcs_drawShadePanel(self, &sub, painter, 1);
            sub.m_rect.x = r.x + x + 3;
            xcs_drawShadePanel(self, &sub, painter, 1);
        }
    } else if (r.width > 4) {
        int y = r.height / 3;
        XRect_init(&sub.m_rect, r.x + 2, r.y + y, r.width - 4, 3);
        xcs_drawShadePanel(self, &sub, painter, 1);
        sub.m_rect.y = r.y + y + 3;
        xcs_drawShadePanel(self, &sub, painter, 1);
    }
}

/** @brief 绘制工具栏分隔线（PE_IndicatorToolBarSeparator：
 *         凹陷暗线 + 亮线偏移，对标 qDrawShadeLine）。 */
static void xcs_drawToolBarSeparator(XStyle* self,
                                     const XStyleOption* option,
                                     XPainter* painter)
{
    uint32_t dark;
    uint32_t light;
    XRect r;
    bool horizontal;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    dark = xcs_color(option, XPaletteColorRole_Dark);
    light = xcs_color(option, XPaletteColorRole_Light);
    if (dark == 0) dark = 0xFF808080u;
    if (light == 0) light = 0xFFE0E0E0u;
    horizontal = (option->m_state & XStyleState_Horizontal) != 0;
    /* 画笔色覆盖为 dark；偏移线用 light 重画（对标 qDrawShadeLine）。 */
    XPainter_setPen(painter, dark);
    if (horizontal)
        XPainter_drawLine(painter, r.x + r.width / 2, r.y,
                          r.x + r.width / 2, r.y + r.height);
    else
        XPainter_drawLine(painter, r.x, r.y + r.height / 2,
                          r.x + r.width, r.y + r.height / 2);
    XPainter_setPen(painter, light);
    if (horizontal)
        XPainter_drawLine(painter, r.x + r.width / 2 + 1, r.y,
                          r.x + r.width / 2 + 1, r.y + r.height);
    else
        XPainter_drawLine(painter, r.x, r.y + r.height / 2 + 1,
                          r.x + r.width, r.y + r.height / 2 + 1);
}

/** @brief 绘制树分支指示（PE_IndicatorBranch：9x9 展开框 +
 *         Dense4Pattern 连线，完整对标 QCommonStyle）。 */
static void xcs_drawBranch(XStyle* self, const XStyleOption* option,
                           XPainter* painter)
{
    static const int decoration_size = 9;
    int mid_h;
    int mid_v;
    int bef_h;
    int bef_v;
    int aft_h;
    int aft_v;
    uint32_t dark;
    XRect r;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    dark = xcs_color(option, XPaletteColorRole_Dark);
    if (dark == 0) dark = 0xFF808080u;
    mid_h = r.x + r.width / 2;
    mid_v = r.y + r.height / 2;
    bef_h = mid_h;
    bef_v = mid_v;
    aft_h = mid_h;
    aft_v = mid_v;
    if (option->m_state & XStyleState_Children) {
        int delta = decoration_size / 2;
        bef_h -= delta;
        bef_v -= delta;
        aft_h += delta;
        aft_v += delta;
        XPainter_drawLine(painter, bef_h + 2, bef_v + 4,
                          bef_h + 6, bef_v + 4);
        if (!(option->m_state & XStyleState_Open))
            XPainter_drawLine(painter, bef_h + 4, bef_v + 2,
                              bef_h + 4, bef_v + 6);
        XPainter_setPen(painter, dark);
        XPainter_drawLine(painter, bef_h, bef_v,
                          bef_h + decoration_size - 1, bef_v);
        XPainter_drawLine(painter, bef_h + decoration_size - 1, bef_v,
                          bef_h + decoration_size - 1,
                          bef_v + decoration_size - 1);
        XPainter_drawLine(painter, bef_h + decoration_size - 1,
                          bef_v + decoration_size - 1, bef_h,
                          bef_v + decoration_size - 1);
        XPainter_drawLine(painter, bef_h, bef_v + decoration_size - 1,
                          bef_h, bef_v);
    }
    /* Dense4Pattern 连线（XPAINTER_BRUSH_ON 裁剪时退化为纯色填充，
     * 与 XPainter 图案刷裁剪行为一致）。 */
#if XPAINTER_BRUSH_ON
    XPainter_setBrush_2(painter, XPainterBrushStyle_Dense4Pattern);
    XPainter_setPen(painter, dark);
#else
    XPainter_setPen(painter, dark);
#endif
    if (option->m_state & XStyleState_Item) {
        XPainter_fillRect(painter,
            &(XRect){aft_h, mid_v, r.x + r.width - aft_h, 1}, dark);
    }
    if (option->m_state & XStyleState_Sibling) {
        XPainter_fillRect(painter,
            &(XRect){mid_h, aft_v, 1, r.y + r.height - aft_v}, dark);
    }
    if (option->m_state &
        (XStyleState_Open | XStyleState_Children | XStyleState_Item |
         XStyleState_Sibling)) {
        XPainter_fillRect(painter,
            &(XRect){mid_h, r.y, 1, bef_v - r.y}, dark);
    }
#if XPAINTER_BRUSH_ON
    XPainter_setBrush_2(painter, XPainterBrushStyle_SolidPattern);
#endif
}

/** @brief 读「装饰随选中高亮」位（`showDecorationSelected`）。
 *  @details 〔2026-11-25 G4〕字段有两个承载位，本函数按选项类型选源：
 *          ① **条目视图项选项**（`m_optionType == XStyleOptionType_ViewItem`）
 *             读 `XStyleOptionViewItem::m_showDecorationSelected`（Qt 形状位，
 *             qstyleoption.h:398）——`XStyleOptionViewItem_init` 置 false
 *             （XStyleOption.c:324），`QAbstractItemView::initViewItemOption`
 *             按样式 hint 写它（XAbstractItemView.c:4595-4599），
 *             `QTableView::initViewItemOption` 强置 true
 *             （XTableView.c 的 VXTableView_initViewItemOption）。
 *          ② 其余选项读扁平基类位 `XStyleOption::m_showDecorationSelected`
 *             （XStyleOption.h 位域组）——扁平样式层的既有承载。
 *          **修复前只有 ② 被消费**，而生产端（视图/委托）写的是 ① ⇒
 *          该位对真实条目绘制恒 false（PE_PanelItemViewItem 只铺
 *          `SE_ItemViewItemText` 子矩形，装饰/勾选区不高亮）。
 *          `XStyleOptionAny` 整份拷贝（XStyleSheetStyle.c:3076 的
 *          `XStyleOption_copyAny`）保留派生字段与 m_optionType ⇒ 经
 *          样式表转发后本函数同样读到真值。
 *  @param option 样式选项（可空）。
 *  @return 该位为真返回 true。 */
static bool xcs_showDecorationSelected(const XStyleOption* option)
{
    if (!option) return false;
    if (option->m_optionType == XStyleOptionType_ViewItem)
        return ((const XStyleOptionViewItem*)option)->m_showDecorationSelected;
    return option->m_showDecorationSelected != 0;
}

/** @brief 绘制条目视图项面板（PE_PanelItemViewItem：选中高亮）。
 *  @details 对标 Qt 6.8 QCommonStyle::drawPrimitive(PE_PanelItemViewItem)
 *           （qcommonstyle.cpp:723-733）：`showDecorationSelected ∧ 选中` ⇒
 *           铺满 `option->rect`（含装饰/勾选区），否则只铺
 *           `SE_ItemViewItemText` 子矩形。位读入口见
 *           `xcs_showDecorationSelected`（〔G4〕修复：此前读错承载位 ⇒
 *           视图写的是派生位、样式读的是扁平位，恒 false）。 */
static void xcs_drawPanelItemViewItem(XStyle* self,
                                      const XStyleOption* option,
                                      XPainter* painter,
                                      const XWidget* widget)
{
    uint32_t hl;
    bool selected;
    (void)self;
    (void)widget;
    if (!option || !painter) return;
    hl = xcs_color(option, XPaletteColorRole_Highlight);
    if (hl == 0) hl = 0xFF2A82DAu;
    selected = (option->m_state & XStyleState_Selected) != 0;
    if (xcs_showDecorationSelected(option) && selected) {
        XPainter_fillRect(painter, &option->m_rect, hl);
    } else if (selected) {
        XRect textRect = XStyle_subElementRect_base((XStyle*)self,
                                               XStyleSE_ItemViewItemText,
                                               option, widget);
        XPainter_fillRect(painter, &textRect, hl);
    }
}

/** @brief 绘制条目勾选框（PE_IndicatorItemViewItemCheck：委托复选指示器）。 */
static void xcs_drawItemViewItemCheck(XStyle* self,
                                      const XStyleOption* option,
                                      XPainter* painter)
{
    XStyleOption cb = *option;
    cb.m_type = XStylePE_IndicatorCheckBox;
    xcs_drawIndicatorCheckBox(self, &cb, painter);
}

/** @brief 绘制分组框边框（PE_FrameGroupBox：Flat 顶线 / 凹陷矩形）。 */
static void xcs_drawFrameGroupBox(XStyle* self,
                                  const XStyleOption* option,
                                  XPainter* painter)
{
    uint32_t dark;
    uint32_t light;
    XRect r;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    dark = xcs_color(option, XPaletteColorRole_Dark);
    light = xcs_color(option, XPaletteColorRole_Light);
    if (dark == 0) dark = 0xFF808080u;
    if (light == 0) light = 0xFFE0E0E0u;
    if (option->m_flat) {
        XPainter_fillRect(painter, &(XRect){r.x, r.y + 1, r.width, 1}, dark);
    } else {
        XPainter_fillRect(painter, &(XRect){r.x, r.y, r.width, 1}, dark);
        XPainter_fillRect(painter, &(XRect){r.x, r.y, 1, r.height}, dark);
        XPainter_fillRect(painter, &(XRect){r.x + 1, r.y + 1,
                                            r.width - 2, 1}, light);
        XPainter_fillRect(painter, &(XRect){r.x + 1, r.y + 1,
                                            1, r.height - 2}, light);
        XPainter_fillRect(painter, &(XRect){r.x, r.y + r.height - 1,
                                            r.width, 1}, light);
        XPainter_fillRect(painter, &(XRect){r.x + r.width - 1, r.y,
                                            1, r.height}, light);
    }
}

/** @brief 绘制页签容器边框（PE_FrameTabWidget）。
 * @details Qt 6.8 取证：
 *          - QCommonStyle 对该基元画「凸起 2px 面板」：
 *            `qDrawWinPanel(p, opt->rect, opt->palette, false, nullptr)`
 *            （qcommonstyle.cpp:430-434 → qdrawutil.cpp:538-550 与
 *            qDrawWinShades :426-471，四角色 Light/Shadow/Midlight/Dark）；
 *          - QFusionStyle 同分支为「tabFrameColor 填充 + outline 双层描边」
 *            （qfusionstyle.cpp:822-849，边框落在 option->rect 四周）。
 *          本库按任务口径取**调色板 Mid 描边 + Window 填充**：既保留
 *          「普通模式有容器边框、documentMode 不画」这一可观测语义
 *          （QTabWidget::paintEvent，qtabwidget.cpp:1254-1280），又与本框架
 *          页签的接地色同源（XTabBar 的 HasFrame 分支用 Window 作页签底，
 *          见 xcs_drawTabShape/xcs_drawTabGroundStrip）。**非逐像素复刻**
 *          Qt 的 2px 凹凸面板，属已登记的口径简化。
 * @param self 样式对象（未使用）。
 * @param option 选项；m_rect 为页区矩形（QTabWidget 的 panelRect 等价物）。
 * @param painter 绘制器。 */
static void xcs_drawFrameTabWidget(XStyle* self,
                                   const XStyleOption* option,
                                   XPainter* painter)
{
    uint32_t window;
    uint32_t mid;
    XRect r;
    int lineWidth;
    int i;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    /* 厚度取选项的 lineWidth（XTabWidget 依 PM_DefaultFrameWidth 下发：
     * QCommonStyle=2 / XFusionStyle=1，与 Qt initBasicStyleOption 同源），
     * 且页容器客户区按同一厚度内缩 ⇒ 边框不会被不透明页内容遮住。 */
    lineWidth = 1;
    if (option->m_optionType == XStyleOptionType_TabWidgetFrame)
        lineWidth = ((const XStyleOptionTabWidgetFrame*)option)->m_lineWidth;
    if (lineWidth < 1) lineWidth = 1;
    if (lineWidth * 2 >= r.width || lineWidth * 2 >= r.height) lineWidth = 1;
    if (r.width < 2 || r.height < 2) return;
    window = xcs_color(option, XPaletteColorRole_Window);
    mid = xcs_color(option, XPaletteColorRole_Mid);
    if (window == 0) window = 0xFFEFEFEFu;
    if (mid == 0) mid = 0xFFB8B8B8u;
    /* 页区底色：容器不靠 autoFillBackground 铺底（XTabWidget 自行绘制），
     * 且 Qt Fusion 同分支确实填 panelRect（qfusionstyle.cpp:824）。 */
    if (!xcs_fillWithBrush(painter, option, XPaletteColorRole_Window, &r))
        XPainter_fillRect(painter, &r, window);
    /* Mid 边框（上/下/左/右，厚度 lineWidth）。 */
    for (i = 0; i < lineWidth; ++i) {
        XPainter_fillRect(painter,
            &(XRect){r.x + i, r.y + i, r.width - i * 2, 1}, mid);
        XPainter_fillRect(painter,
            &(XRect){r.x + i, r.y + r.height - 1 - i,
                     r.width - i * 2, 1}, mid);
        XPainter_fillRect(painter,
            &(XRect){r.x + i, r.y + i + 1, 1, r.height - (i + 1) * 2}, mid);
        XPainter_fillRect(painter,
            &(XRect){r.x + r.width - 1 - i, r.y + i + 1,
                     1, r.height - (i + 1) * 2}, mid);
    }
}

/** @brief 绘制页签条基座（PE_FrameTabBarBase）。
 * @details Qt 6.8 QCommonStyle 原文（qcommonstyle.cpp:378-409）：
 *          - Rounded/TriangularNorth ⇒ `palette.light()` 画矩形顶边；
 *          - West ⇒ `palette.light()` 画矩形左边；
 *          - South ⇒ `palette.shadow()` 画底边、`palette.dark()` 画底边
 *            上一行；
 *          - East ⇒ `palette.dark()` 画矩形右边。
 *          本库仅由 XTabWidget 的 documentMode 分支在**可见角部件**区域
 *          调用（对标 qtabwidget.cpp:1258-1275），普通模式的容器边框
 *          取代了这条基底线。 */
static void xcs_drawFrameTabBarBase(XStyle* self,
                                    const XStyleOption* option,
                                    XPainter* painter)
{
    uint32_t light;
    uint32_t shadow;
    uint32_t dark;
    XRect r;
    int shape = 0;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    if (r.width < 1 || r.height < 1) return;
    if (option->m_optionType == XStyleOptionType_TabBarBase)
        shape = ((const XStyleOptionTabBarBase*)option)->m_shape;
    light = xcs_color(option, XPaletteColorRole_Light);
    shadow = xcs_color(option, XPaletteColorRole_Shadow);
    dark = xcs_color(option, XPaletteColorRole_Dark);
    if (light == 0) light = 0xFFE0E0E0u;
    if (shadow == 0) shadow = 0xFF808080u;
    if (dark == 0) dark = 0xFF606060u;
    switch (shape) {
    case 1: /* RoundedSouth */
    case 5: /* TriangularSouth */
        XPainter_setPen(painter, shadow);
        XPainter_drawLine(painter, r.x, r.y + r.height - 1,
                          r.x + r.width - 1, r.y + r.height - 1);
        XPainter_setPen(painter, dark);
        XPainter_drawLine(painter, r.x, r.y + r.height - 2,
                          r.x + r.width - 2, r.y + r.height - 2);
        break;
    case 2: /* RoundedWest */
    case 6: /* TriangularWest */
        XPainter_setPen(painter, light);
        XPainter_drawLine(painter, r.x, r.y, r.x, r.y + r.height - 1);
        break;
    case 3: /* RoundedEast */
    case 7: /* TriangularEast */
        XPainter_setPen(painter, dark);
        XPainter_drawLine(painter, r.x + r.width - 1, r.y,
                          r.x + r.width - 1, r.y + r.height - 1);
        break;
    default: /* RoundedNorth / TriangularNorth */
        XPainter_setPen(painter, light);
        XPainter_drawLine(painter, r.x, r.y, r.x + r.width - 1, r.y);
        break;
    }
}

static void VXCommonStyle_drawPrimitive(XStyle* self, int pe,
                                        const XStyleOption* option,
                                        XPainter* painter,
                                        const XWidget* widget)
{
    (void)widget;
    switch (pe) {
    case XStylePE_Frame:
    case XStylePE_FrameButtonBevel:
        xcs_drawFrame(self, option, painter);
        break;
    case XStylePE_FrameGroupBox:
        xcs_drawFrameGroupBox(self, option, painter);
        break;
    case XStylePE_FrameTabWidget:
        xcs_drawFrameTabWidget(self, option, painter);
        break;
    case XStylePE_FrameTabBarBase:
        xcs_drawFrameTabBarBase(self, option, painter);
        break;
    case XStylePE_PanelButtonCommand:
    case XStylePE_PanelButtonBevel:
    case XStylePE_PanelButtonTool:
        xcs_drawPanelButtonCommand(self, option, painter);
        break;
    case XStylePE_IndicatorCheckBox:
        xcs_drawIndicatorCheckBox(self, option, painter);
        break;
    case XStylePE_IndicatorItemViewItemCheck:
        xcs_drawItemViewItemCheck(self, option, painter);
        break;
    case XStylePE_IndicatorMenuCheckMark:
        xcs_drawMenuCheckMark(self, option, painter);
        break;
    case XStylePE_IndicatorRadioButton:
        xcs_drawIndicatorRadioButton(self, option, painter);
        break;
    case XStylePE_IndicatorProgressChunk:
        xcs_drawProgressChunk(self, option, painter);
        break;
    case XStylePE_IndicatorToolBarHandle:
        xcs_drawToolBarHandle(self, option, painter);
        break;
    case XStylePE_IndicatorToolBarSeparator:
        xcs_drawToolBarSeparator(self, option, painter);
        break;
    case XStylePE_IndicatorBranch:
        xcs_drawBranch(self, option, painter);
        break;
    case XStylePE_PanelItemViewItem:
        xcs_drawPanelItemViewItem(self, option, painter, widget);
        break;
    case XStylePE_IndicatorArrowDown:
        xcs_drawArrow(self, option, painter, 0);
        break;
    case XStylePE_IndicatorArrowUp:
        xcs_drawArrow(self, option, painter, 1);
        break;
    case XStylePE_IndicatorArrowLeft:
        xcs_drawArrow(self, option, painter, 2);
        break;
    case XStylePE_IndicatorArrowRight:
        xcs_drawArrow(self, option, painter, 3);
        break;
    case XStylePE_FrameFocusRect:
        xcs_drawFocusRect(self, option, painter);
        break;
    case XStylePE_PanelLineEdit:
        xcs_drawFrame(self, option, painter);
        break;
    case XStylePE_IndicatorSpinUp:
        xcs_drawSpinArrow(self, option, painter, true);
        break;
    case XStylePE_IndicatorSpinDown:
        xcs_drawSpinArrow(self, option, painter, false);
        break;
    case XStylePE_IndicatorSpinPlus:
        xcs_drawSpinSign(self, option, painter, true);
        break;
    case XStylePE_IndicatorSpinMinus:
        xcs_drawSpinSign(self, option, painter, false);
        break;
    case XStylePE_PanelMenuBar:
    case XStylePE_PanelToolBar:
        xcs_drawBarPanel(self, option, painter);
        break;
    case XStylePE_PanelMenu:
        xcs_drawBarPanel(self, option, painter);
        break;
    default:
        break;
    }
}


/** @brief 文本省略（§8.0g11）：按 mode 在文本内插入省略号使宽度不超
 *         maxW（对标 Qt fontMetrics elidedText；单行字节口径）。
 *  @return 栈缓冲指针（调用方直接使用；maxW 内原样返回入参）。 */
const char* XCommonStyle_elideText(char* buf, int bufCap, const char* text,
                                    int mode, int maxW, const XFont* font)
{
    int fullW;
    int len;
    const char* ell;
    int ellW;
    if (!text || !text[0] || maxW <= 0) return text;
    fullW = XPainter_textWidth(font, text);
    if (fullW <= maxW) return text;
    /* [容量闸 2026-11-10] 输出 = 截取片段 + 省略号（3 字节：U+2026 或
     * "..."）+ '\0'，三者合计必须 ≤ bufCap：扫描窗口最多取 bufCap-5 字节
     * （3 字节省略号 + 1 字节 '\0' + 1 字节余量）。旧实现只夹到
     * bufCap-1 ⇒ 文本长于 ~250 字节时，末尾 XStrncat 拼省略号会**越界写**
     * 1~4 字节（表头/单元格的长文本可触发；四种模式都按本窗口口径
     * head ≤ tail ⇒ 内容字节 ≤ len + 4）。bufCap 太小（< 8，装不下
     * 「省略号 + 至少 1 字节」）时直接原样返回，不做截断。 */
    if (!buf || bufCap < 8) return text;
    len = (int)XStrlen(text);
    if (len > bufCap - 5) len = bufCap - 5;
    /* 省略号字形：优先 U+2026；本库内置点阵字体缺该字形时回退 "..."。
     * 与 Qt 的 elidedText 缺字退化口径一致（Qt 亦优先 U+2026）。 */
    ell = "\xe2\x80\xa6";
    if (font && XPainter_textWidth(font, ell) <= 0) ell = "...";
    /* [对齐 Qt 2026-11-03] mode 参数改用 Qt::TextElideMode 编号：
     * 0=ElideLeft 省略头部 / 1=ElideRight 省略尾部 /
     * 2=ElideMiddle 省略中段 / 3=ElideNone 截断不加省略号。
     * 旧编号（0=截断/1=右/2=左/3=中）已废弃，全库只保留这一套。 */
    if (mode == 3) { /* ElideNone：截断不加省略号 */
        int w = 0;
        int cut = 0;
        int i = 0;
        while (i < len) {
            int seq = XTextUtf8_seqLen(text + i, len - i);
            int cw;
            if (seq <= 0 || i + seq > len) break;
            cw = XPainter_textWidthRange(font, text, i, i + seq);
            if (w + cw > maxW) break;
            w += cw;
            i += seq;
            cut = i;
        }
        XMemcpy(buf, text, (size_t)cut);
        buf[cut] = '\0';
        return buf;
    }
    ellW = XPainter_textWidth(font, ell);
    if (ellW > maxW) { buf[0] = '\0'; return buf; }
    if (mode == 0) { /* ElideLeft：保留尾部（回退只在序列首字节落刀） */
        int w = ellW;
        int startp = len;
        int i = len;
        while (i > 0) {
            int st = i - 1;
            int cw;
            while (st > 0 && ((unsigned char)text[st] & 0xC0) == 0x80)
                --st;
            cw = XPainter_textWidthRange(font, text, st, i);
            if (w + cw > maxW) break;
            w += cw;
            startp = st;
            i = st;
        }
        buf[0] = '\0';
        XStrncat(buf, ell, (size_t)bufCap - 1);
        XStrncat(buf, text + startp, (size_t)bufCap - 1);
        return buf;
    }
    if (mode == 1) { /* ElideRight：保留头部 */
        int w = ellW;
        int cut = 0;
        int i = 0;
        while (i < len) {
            int seq = XTextUtf8_seqLen(text + i, len - i);
            int cw;
            if (seq <= 0 || i + seq > len) break;
            cw = XPainter_textWidthRange(font, text, i, i + seq);
            if (w + cw > maxW) break;
            w += cw;
            i += seq;
            cut = i;
        }
        XMemcpy(buf, text, (size_t)cut);
        buf[cut] = '\0';
        XStrncat(buf, ell, (size_t)bufCap - 1);
        return buf;
    }
    /* ElideMiddle（mode==2）：头尾各留一半预算。 */
    {
        int w = ellW;
        int head = 0;
        int tail = len;
        int half = (maxW - ellW) / 2;
        int i = 0;
        while (i < len) {
            int seq = XTextUtf8_seqLen(text + i, len - i);
            int cw;
            if (seq <= 0 || i + seq > len) break;
            cw = XPainter_textWidthRange(font, text, i, i + seq);
            if (w + cw > half) break;
            w += cw;
            i += seq;
            head = i;
        }
        w = ellW;
        i = len;
        while (i > head) {
            int s2 = i - 1;
            int cw;
            while (s2 > head && ((unsigned char)text[s2] & 0xC0) == 0x80)
                --s2;
            cw = XPainter_textWidthRange(font, text, s2, i);
            if (w + cw > half) break;
            w += cw;
            tail = s2;
            i = s2;
        }
        XMemcpy(buf, text, (size_t)head);
        buf[head] = '\0';
        XStrncat(buf, ell, (size_t)bufCap - 1);
        XStrncat(buf, text + tail, (size_t)bufCap - 1);
        return buf;
    }
}

/** @brief 绘制页签标签（CE_TabBarTabLabel：居中文本 + 焦点框）。 */
static void xcs_drawTabLabel(XStyle* self, const XStyleOption* option,
                             XPainter* painter, const XWidget* widget)
{
    uint32_t textColor;
    int textW;
    int textH;
    XRect r;
    (void)widget;
    if (!option || !painter) return;
    r = option->m_rect;
    /* 文本统一用 WindowText：选中页签形状以 Base 填充，若按
       HighlightedText 取白字会白底白字不可见（对标 Qt Fusion：
       选中也用 WindowText 文本）。 */
    textColor = xcs_color(option, XPaletteColorRole_WindowText);
    if (textColor == 0) textColor = 0xFF000000u;
    /* [P3-58 2026-11-12] 逐页文本色非 0 时替代 WindowText（选项由
       XTabBar 只在普通态页签填充：选中仍走样式常规文本色，禁用态
       控件侧填 Disabled，见 XTabBar.c 的 CE_TabBarTabShape 填充段）。 */
    if (option->m_textColor != 0)
        textColor = option->m_textColor;
    if (option->m_text && option->m_text[0]) {
        const XFont* font = XPainter_font(painter);
        /* [对齐 Qt 2026-11-03] 样式层不再做省略：Qt 的 QStyleOptionTab
         * 没有 elide 字段，QTabBar::initStyleOption 在填 option->text 时
         * 就已经调用 elidedText（qtabbar.cpp:200-210）。此处直接用传进来的
         * 文本，避免「控件按 Qt 编号省略一次、样式层按另一套编号再省略
         * 一次」的双重省略与编号错配。 */
        const char* shown = option->m_text;
        textW = XPainter_textWidth(font, shown);
        textH = XPainter_textHeight(font);
        if (textH < 14) textH = 14;
        XPainter_drawText(painter,
            r.x + (r.width - textW) / 2,
            r.y + (r.height - textH) / 2 + textH - 4,
            shown, textColor);
    }
    if (option->m_state & XStyleState_HasFocus) {
        XStyleOption foc = *option;
        foc.m_type = XStylePE_FrameFocusRect;
        foc.m_rect.x = r.x + 2;
        foc.m_rect.y = r.y + 2;
        foc.m_rect.width = r.width - 4;
        foc.m_rect.height = r.height - 4;
        xcs_drawFocusRect(self, &foc, painter);
    }
}


/** @brief 绘制微调上/下按钮箭头（PE_IndicatorSpinUp/Down：折线箭头）。 */
static void xcs_drawSpinArrow(XStyle* self, const XStyleOption* option,
                              XPainter* painter, bool up)
{
    uint32_t fg;
    XRect r;
    int cx;
    int cy;
    int s;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    fg = xcs_buttonText(option);
    cx = r.x + r.width / 2;
    cy = r.y + r.height / 2;
    s = 4;
    /* Qt 6.8 qcommonstyle.cpp:584-585（PE_IndicatorSpinUp/Down）：
       pen/brush 均取 palette.buttonText()。X 侧以折线画箭头 ⇒ 设画笔即可
       （勿沿用调用方遗留画笔，否则箭头颜色取决于绘制顺序）。 */
    XPainter_setPen(painter, fg);
    if (up) {
        XPainter_drawLine(painter, cx - s, cy + 1, cx + s, cy + 1);
        XPainter_drawLine(painter, cx - s, cy + 1, cx, cy - s);
        XPainter_drawLine(painter, cx + s, cy + 1, cx, cy - s);
    } else {
        XPainter_drawLine(painter, cx - s, cy - 1, cx + s, cy - 1);
        XPainter_drawLine(painter, cx - s, cy - 1, cx, cy + s);
        XPainter_drawLine(painter, cx + s, cy - 1, cx, cy + s);
    }
}

/** @brief 绘制微调加/减号（PE_IndicatorSpinPlus/Minus）。 */
static void xcs_drawSpinSign(XStyle* self, const XStyleOption* option,
                             XPainter* painter, bool plus)
{
    uint32_t fg;
    XRect r;
    int cx;
    int cy;
    int s;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    fg = xcs_buttonText(option);
    cx = r.x + r.width / 2;
    cy = r.y + r.height / 2;
    s = 4;
    /* Qt 6.8 qcommonstyle.cpp:506-541（PE_IndicatorSpinPlus/Minus）：
       加减号以 palette.buttonText() 填充/落墨（:539-540）。 */
    XPainter_setPen(painter, fg);
    XPainter_drawLine(painter, cx - s, cy, cx + s, cy);
    if (plus)
        XPainter_drawLine(painter, cx, cy - s, cx, cy + s);
}


/** @brief 绘制微调框（CC_SpinBox：面板 + 上/下按钮 + 符号）。
 *
 *  完整对齐 QCommonStyle::drawComplexControl(CC_SpinBox)：frame 走
 *  PanelLineEdit；Up/Down 按钮走 PanelButtonBevel，按步进使能置
 *  Disabled 调色板组；按下活动按钮置 Sunken/On，否则 Raised。
 */
static void xcs_drawSpinBox(XStyle* self, const XStyleOption* option,
                            XPainter* painter, const XWidget* widget)
{
    XStyleOption copy;
    XRect r;
    int fw;
    int bw;
    int bh;
    int bx;
    int by;
    bool upEnabled;
    bool downEnabled;
    bool sunken;
    bool upHover = false;
    bool downHover = false;
    uint32_t buttonC;
    uint32_t hoverC;
    if (!option || !painter) return;
    copy = *option;
    r = option->m_rect;
    upEnabled = (option->m_spinStepEnabled & 0x01) != 0;
    downEnabled = (option->m_spinStepEnabled & 0x02) != 0;
    if (r.width <= 2 || r.height <= 2) return;
    /* ---- 悬停半步提亮（§B3 子控件悬停；Qt 6.8.3 原文口径） ----
     * Qt Fusion 在整列渐变之后按 activeSubControls 给**被悬停的半边**
     * 叠一层 `innerContrastLine()`：
     *   `if ((stepEnabled & StepUpEnabled) && upIsActive) {
     *        if (sunken) fillRect(upRect.adjusted(0,-1,0,0),
     *                            gradientStopColor.darker(110));
     *        else if (hover) fillRect(upRect.adjusted(0,-1,0,0),
     *                            d->innerContrastLine()); }`
     *   下端同构（:1935-1939 = 同一对 fillRect 的下按钮分支；上按钮分支
     *   在 :1928-1932）。`upIsActive = (activeSubControls ==
     *   SC_SpinBoxUp)`、`hover = isEnabled && (state & State_MouseOver)`
     *   （:1884-1887；Qt 的 hoverControl 由 QAbstractSpinBoxPrivate::
     *   updateHoverControl 命中测试写入，qabstractspinbox.cpp:1415-1427；
     *   initStyleOption 在未按下时 `activeSubControls = d->hoverControl`，
     *   qabstractspinbox.cpp:1691-1695）。`innerContrastLine()` =
     *   QColor(255,255,255,30)（styles/qfusionstyle_p_p.h:47-49）。
     *
     * 本框架的落法（与 Qt 的差异逐条登记）：
     *  - **色值取 Qt 的相对提亮 104%** `xcs_hoverFace(Button)`（= 常态
     *    `darker(104)` 的逆比值 `c*104/100`，即 :806 的 hover/normal 比）。
     *    不用 Qt 的 white@30：一层是 `xcs_lighter` 在 f=104 时任一输入都
     *    饱和到纯白（本文件 P0-67 偏差注），半步已白就再无可叠；更要紧
     *    的是纯白面在深色主题下压住浅色箭头/文字（不可读）。同一函数
     *    也被组合框箭头/编辑区复用（悬停面同色同公式）。
     *  - **只亮被点名的半步**：`State_MouseOver` 不透给半步的 bevel 原语
     *    （下面 `up.m_state` 显式清该位）——否则 MouseOver 会把两半一起
     *    提亮，「上/下按钮各自独立」就无从表达。代价是 Qt 的「整列随
     *    MouseOver 抬回 buttonColor」（:1913 的
     *    `(isEnabled && State_MouseOver) ? buttonColor :
     *    buttonColor.darker(104)`）不落地：X 的半步常态面本就是 Button
     *    本色（无 darker(104) 基线），整列抬升会改变既有常态观感。
     *  - **范围**：只铺半步的**面**（内缩 1px），1px 斜角边保持
     *    xcs_drawPanelButtonCommand 的常态明暗 ⇒ 常态/按下像素零变化
     *    （任务书「既有常态/按下像素不变」）。
     *  - **闸门**：`xcs_hoverSubHit` 已含 State_Enabled + State_MouseOver
     *    + 点名；此处再按 Qt 的先判分支压一层 —— **按下(Sunken) 优先**
     *    （按下半步由 xcs_drawPanelButtonCommand 的 darker(110) 与
     *    Sunken 斜面表达，悬停不再叠加）、**步进不可用的方向不亮**
     *    （Qt 的 `stepEnabled & StepUpEnabled` 条件）。 */
    sunken = (option->m_state & XStyleState_Sunken) != 0;
    buttonC = xcs_color(option, XPaletteColorRole_Button);
    if (buttonC == 0) buttonC = 0xFFCFCFCFu;
    hoverC = xcs_hoverFace(buttonC);
    if (!sunken) {
        if (upEnabled)
            upHover = xcs_hoverSubHit(option, XStyleSC_SpinBoxUp);
        if (downEnabled)
            downHover = xcs_hoverSubHit(option, XStyleSC_SpinBoxDown);
    }
    /* 步进列几何取自唯一真值源 xcs_spinBoxColumn（与样式几何
     * VXCommonStyle_subControlRect(CC_SpinBox) 同源）。此前本函数
     * 写死 16px 列 + h/2 均分 + 右缘齐平，与样式侧公式分叉：绘制
     * 列左缘 44（w=60）而预留编辑区右缘 42（fw=2 口径）——实绘
     * 步进列压住预留编辑区 2px，正是「上下箭头压输入框右边框」的
     * 成因（框架绘制级，非 demo 布局问题）。 */
    xcs_spinBoxColumn(self, option, &fw, &bw, &bh, &bx, &by);
    /* frame。 */
    if (option->m_spinFrame) {
        XStyleOption frame = *option;
        frame.m_type = XStylePE_PanelLineEdit;
        frame.m_rect = r;
        xcs_drawFrame(self, &frame, painter);
        /* 焦点指示（对标 Qt State_HasFocus：QAbstractSpinBox 聚焦时
         * frame 有聚焦色边框）。此前 frame 走 xcs_drawFrame 仅 1px
         * 明暗斜面、无 HasFocus 分支，XSpinBox 持焦时已置
         * HasFocus（XSpinBox.c:515）也画不出来——「焦点凭空消失」
         * 渲染域根因。观感取库既有按钮虚线焦点环同一语言
         * （xcs_drawPushButton HasFocus 分支的 PE_FrameFocusRect）；
         * 虚线画在 r 最外 1px 斜面上，EditField 自 fw=2 起步，与
         * 文本间留 1px 间隙，不遮挡内容。
         *
         * 置位侧补判：XSpinBox 未注册 focusProxy（对标
         * QAbstractSpinBox::setFocusProxy(d->edit)），点击步进框后
         * 焦点落在内嵌 XLineEdit 上，XWidget_hasFocus(容器) 恒假，
         * m_state 的 HasFocus 位永远到不了样式层。此处按渲染域
         * 等价语义兜底：焦点 widget 落在本控件子树内（含自身）
         * 即视为持焦——与 focusProxy 注册修复后的 hasFocus 判据
         * 同一真值，二者不冲突。 */
        {
            bool spinFocused =
                (option->m_state & XStyleState_HasFocus) != 0;
            if (!spinFocused && widget) {
                XWidget* fw = XWidget_focusWidget(widget);
                if (fw && (fw == widget ||
                           XWidget_isAncestorOf(widget, fw)))
                    spinFocused = true;
            }
            if (spinFocused) {
                XStyleOption focus = *option;
                focus.m_type = XStylePE_FrameFocusRect;
                focus.m_rect = r;
                xcs_drawFocusRect(self, &focus, painter);
            }
        }
    }
    /* 按钮区背景（与原 XSpinBox 一致：按钮列填充 + 分隔线）。
     * 分隔线画在按钮列**左缘之外 1px**（bx-1），与编辑区右缘
     * （=bx）相邻而不重叠——Qt 的编辑区右缘恰为按钮列左缘
     * （xcs_spinBoxColumn 注释），故分隔线落在两者之间的 1px 缝
     * 内，不再压住输入框右边框。 */
    {
        XRect area;
        XRect_init(&area, bx, by, bw, bh * 2);
        XPainter_fillRect(painter, &area,
            xcs_color(option, XPaletteColorRole_Button));
        XPainter_fillRect(painter,
            &(XRect){bx - 1, by, 1, bh * 2},
            xcs_color(option, XPaletteColorRole_Dark));
    }
    /* 上按钮。 */
    if (option->m_spinSymbols != 2 /* NoButtons 不达此处 */) {
        XStyleOption up = copy;
        up.m_rect.x = bx;
        up.m_rect.y = by;
        up.m_rect.width = bw;
        up.m_rect.height = bh;
        up.m_type = XStylePE_PanelButtonBevel;
        /* 悬停位不透给 bevel 原语（见函数头：只亮被点名的半步）。 */
        up.m_state = option->m_state &
                     ~(uint32_t)(XStyleState_Sunken | XStyleState_MouseOver);
        if (option->m_spinActiveUp &&
            (option->m_state & XStyleState_Sunken)) {
            up.m_state |= XStyleState_On | XStyleState_Sunken;
        } else {
            up.m_state |= XStyleState_Raised;
        }
        if (!upEnabled) up.m_state &= ~(uint32_t)XStyleState_Enabled;
        xcs_drawPanelButtonCommand(self, &up, painter);
        /* 悬停半步提亮（见函数头；斜角边内缩 1px 保住）。 */
        if (upHover && bw > 2 && bh > 2) {
            XRect face;
            XRect_init(&face, bx + 1, by + 1, bw - 2, bh - 2);
            XPainter_fillRect(painter, &face, hoverC);
        }
        {
            XStyleOption ind = up;
            ind.m_type = option->m_spinSymbols == 1
                ? XStylePE_IndicatorSpinPlus : XStylePE_IndicatorSpinUp;
            xcs_drawSpinArrow(self, &ind, painter, true);
            if (option->m_spinSymbols == 1)
                xcs_drawSpinSign(self, &ind, painter, true);
        }
        /* 下按钮。 */
        {
            XStyleOption down = copy;
            down.m_rect.x = bx;
            down.m_rect.y = by + bh;
            down.m_rect.width = bw;
            down.m_rect.height = bh;
            down.m_type = XStylePE_PanelButtonBevel;
            /* 悬停位不透给 bevel 原语（见函数头）。 */
            down.m_state = option->m_state &
                ~(uint32_t)(XStyleState_Sunken | XStyleState_MouseOver);
            if (option->m_spinActiveDown &&
                (option->m_state & XStyleState_Sunken)) {
                down.m_state |= XStyleState_On | XStyleState_Sunken;
            } else {
                down.m_state |= XStyleState_Raised;
            }
            if (!downEnabled) down.m_state &= ~(uint32_t)XStyleState_Enabled;
            xcs_drawPanelButtonCommand(self, &down, painter);
            /* 悬停半步提亮（见函数头；斜角边内缩 1px 保住）。 */
            if (downHover && bw > 2 && bh > 2) {
                XRect face;
                XRect_init(&face, bx + 1, by + bh + 1, bw - 2, bh - 2);
                XPainter_fillRect(painter, &face, hoverC);
            }
            {
                XStyleOption ind = down;
                ind.m_type = option->m_spinSymbols == 1
                    ? XStylePE_IndicatorSpinMinus
                    : XStylePE_IndicatorSpinDown;
                xcs_drawSpinArrow(self, &ind, painter, false);
                if (option->m_spinSymbols == 1)
                    xcs_drawSpinSign(self, &ind, painter, false);
            }
        }
    }
}


/** @brief 绘制表盘（CC_Dial：完整对标 QCommonStyle::drawComplexControl
 *         CC_Dial + QStyleHelper::drawDial/calcLines/calcArrow）。 */
static void xcs_drawDial(XStyle* self, const XStyleOption* option,
                         XPainter* painter, const XWidget* widget)
{
    uint32_t dark;
    uint32_t light;
    uint32_t button;
    uint32_t windowText;
    uint32_t base;
    XRect r;
    int width;
    int height;
    int radius;
    int bigLine;
    int br2;
    int bcx;
    int bcy;
    XRect br;
    int i;
    int notchCount;
    double angleRad;
    double ca;
    double sa;
    XPoint arrow[3];
    int len;
    int back;
    double aDeg;
    double dialFrac;
    (void)widget;
    if (!option || !painter) return;
    r = option->m_rect;
    if (r.width <= 8 || r.height <= 8) return;
    dark       = xcs_color(option, XPaletteColorRole_Dark);
    light      = xcs_color(option, XPaletteColorRole_Light);
    button     = xcs_color(option, XPaletteColorRole_Button);
    windowText = xcs_color(option, XPaletteColorRole_WindowText);
    base       = xcs_color(option, XPaletteColorRole_Base);
    if (dark == 0) dark = 0xFF808080u;
    if (light == 0) light = 0xFFE0E0E0u;
    if (button == 0) button = 0xFFCFCFCFu;
    if (windowText == 0) windowText = 0xFF000000u;
    if (base == 0) base = 0xFFFFFFFFu;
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
    bcx = br.x + br.width / 2;
    bcy = br.y + br.height / 2;
    br2 = br.width / 2;
    /* 1) 刻度线：区分大线/小线（对标 calcLines：i==0 或 pageStep 倍数
     *    画大线 bigLine，其余画小线 bigLine/2）。 */
    notchCount = option->m_notchSize;
    if (option->m_notchesVisible && notchCount > 0) {
        int smallLine = bigLine / 2;
        int range = option->m_sliderMax - option->m_sliderMin;
        XPainter_setPen(painter, windowText);
        for (i = 0; i <= notchCount; ++i) {
            double a = (240.0 - 300.0 * i / notchCount) *
                       3.14159265358979323846 / 180.0;
            double c = cos(a);
            double sn = -sin(a);
            bool big = (i == 0) ||
                (option->m_pageStep > 0 &&
                 ((notchCount * i) % option->m_pageStep) == 0) ||
                (range > 0 && ((option->m_sliderMin +
                    (option->m_sliderMax - option->m_sliderMin) * i /
                    notchCount) % option->m_pageStep) == 0);
            int inner = big ? (br2 - bigLine)
                            : (br2 - 1 - smallLine);
            int outer = big ? br2 : (br2 - 1);
            XPainter_drawLine(painter,
                              (int)(bcx + inner * c),
                              (int)(bcy + inner * sn),
                              (int)(bcx + outer * c),
                              (int)(bcy + outer * sn));
        }
    }
    /* 2) 表盘圆：Base 色填充（drawEllipse；SHAPE 裁剪退化扫描线圆）。 */
    XPainter_setBrush(painter, base);
    XPainter_setPen(painter, base);
#if XPAINTER_SHAPE_ON
    XPainter_drawEllipse(painter, &br);
#else
    {
        int rc = br.width / 2;
        int dy;
        for (dy = -rc; dy <= rc; ++dy) {
            int dx = (int)(sqrt((double)(rc * rc - dy * dy)));
            if (dx < 1) continue;
            XPainter_drawLine(painter, bcx - dx, bcy + dy,
                              bcx + dx, bcy + dy);
        }
    }
#endif
    /* 3) 凹槽双弧：dark 左上半 / light 右下半。 */
#if XPAINTER_SHAPE_ON
    XPainter_setPen(painter, dark);
    XPainter_drawArc(painter, &br, 60 * 16, 180 * 16);
    XPainter_setPen(painter, light);
    XPainter_drawArc(painter, &br, 240 * 16, 180 * 16);
#endif
    /* 4) 三角指示箭头（对标 Qt calcArrow；P0-17/P0-18）：
     *    角度以 sliderPosition 求值（tracking=false 拖动时指针跟手），
     *    upsideDown=false 时 Qt 用 (maximum - position) 代入，等价于
     *    frac → 1-frac（QDial 缺省 invertedAppearance=false ⇒
     *    option.upsideDown = !invertedAppearance = true，角度式不变）。 */
    {
        int range = option->m_sliderMax - option->m_sliderMin;
        int position = xcs_sliderPosition(option);
        double frac = (range > 0)
            ? (double)(position - option->m_sliderMin) / range
            : 0.0;
        if (frac < 0.0) frac = 0.0;
        if (frac > 1.0) frac = 1.0;
        if (!option->m_upsideDown) frac = 1.0 - frac;
        dialFrac = frac;
        angleRad = (240.0 - 300.0 * frac) *
                   3.14159265358979323846 / 180.0;
    }
    ca = cos(angleRad);
    sa = -sin(angleRad);
    len = br2 - bigLine - 5;
    if (len < 5) len = 5;
    back = len / 2;
    arrow[0].x = (int)(bcx + len * ca);
    arrow[0].y = (int)(bcy + len * sa);
    arrow[1].x = (int)(bcx + back * cos(angleRad +
        3.14159265358979323846 * 5.0 / 6.0));
    arrow[1].y = (int)(bcy + back * -sin(angleRad +
        3.14159265358979323846 * 5.0 / 6.0));
    arrow[2].x = (int)(bcx + back * cos(angleRad -
        3.14159265358979323846 * 5.0 / 6.0));
    arrow[2].y = (int)(bcy + back * -sin(angleRad -
        3.14159265358979323846 * 5.0 / 6.0));
    XPainter_setBrush(painter, button);
    XPainter_setPen(painter, dark);
#if XPAINTER_POLYGON_ON
    XPainter_drawConvexPolygon(painter, arrow, 3);
#else
    XPainter_drawLine(painter, arrow[0].x, arrow[0].y,
                      arrow[1].x, arrow[1].y);
    XPainter_drawLine(painter, arrow[1].x, arrow[1].y,
                      arrow[2].x, arrow[2].y);
    XPainter_drawLine(painter, arrow[2].x, arrow[2].y,
                      arrow[0].x, arrow[0].y);
#endif
    /* 5) 箭头描边：按箭头角度分区选 light/dark（对标按 a 区间的
     *    高光/阴影方向）。aDeg ∈ (200°, 360°] 为 XDial 起始 240° 体系。
     *     与第 4) 步同源：复用 dialFrac（含 upsideDown 翻转）。 */
    aDeg = 240.0 - 300.0 * dialFrac;
    if (aDeg < 0) aDeg += 360.0;
    if (aDeg <= 240.0 + 30.0 || aDeg > 360.0 - 30.0) {
        /* 起止附近：上表面受光。 */
        XPainter_setPen(painter, light);
        XPainter_drawLine(painter, arrow[0].x, arrow[0].y,
                          arrow[2].x, arrow[2].y);
        XPainter_drawLine(painter, arrow[1].x, arrow[1].y,
                          arrow[2].x, arrow[2].y);
        XPainter_setPen(painter, dark);
        XPainter_drawLine(painter, arrow[0].x, arrow[0].y,
                          arrow[1].x, arrow[1].y);
    } else if (aDeg <= 240.0 + 75.0) {
        XPainter_setPen(painter, light);
        XPainter_drawLine(painter, arrow[2].x, arrow[2].y,
                          arrow[0].x, arrow[0].y);
        XPainter_setPen(painter, dark);
        XPainter_drawLine(painter, arrow[1].x, arrow[1].y,
                          arrow[2].x, arrow[2].y);
        XPainter_drawLine(painter, arrow[0].x, arrow[0].y,
                          arrow[1].x, arrow[1].y);
    } else if (aDeg <= 240.0 + 225.0) {
        XPainter_setPen(painter, dark);
        XPainter_drawLine(painter, arrow[2].x, arrow[2].y,
                          arrow[0].x, arrow[0].y);
        XPainter_drawLine(painter, arrow[1].x, arrow[1].y,
                          arrow[2].x, arrow[2].y);
        XPainter_setPen(painter, light);
        XPainter_drawLine(painter, arrow[0].x, arrow[0].y,
                          arrow[1].x, arrow[1].y);
    } else {
        XPainter_setPen(painter, dark);
        XPainter_drawLine(painter, arrow[2].x, arrow[2].y,
                          arrow[0].x, arrow[0].y);
        XPainter_setPen(painter, light);
        XPainter_drawLine(painter, arrow[0].x, arrow[0].y,
                          arrow[1].x, arrow[1].y);
        XPainter_drawLine(painter, arrow[1].x, arrow[1].y,
                          arrow[2].x, arrow[2].y);
    }
    /* 6) 焦点框。 */
    if (option->m_state & XStyleState_HasFocus) {
        XStyleOption foc = *option;
        foc.m_type = XStylePE_FrameFocusRect;
        foc.m_rect = r;
        xcs_drawFocusRect(self, &foc, painter);
    }
}


/** @brief 绘制分组框（CC_GroupBox：镂空边框 + 标题 + 勾选框）。
 *
 *  完整对标 QCommonStyle::drawComplexControl(CC_GroupBox)：标题区
 *  裁剪镂空后画 PE_FrameGroupBox 边框，标题文本居中于左上，
 *  可勾选时指示器走 PE_IndicatorCheckBox。
 */
static void xcs_drawGroupBox(XStyle* self, const XStyleOption* option,
                             XPainter* painter, const XWidget* widget)
{
    XRect r;
    uint32_t dark;
    uint32_t light;
    uint32_t windowText;
    uint32_t base;
    int titleH;
    int textW;
    int textX;
    int midY;
    XRect textRect;
    (void)widget;
    if (!option || !painter) return;
    r = option->m_rect;
    if (r.width <= 2 || r.height <= 2) return;
    dark       = xcs_color(option, XPaletteColorRole_Dark);
    light      = xcs_color(option, XPaletteColorRole_Light);
    windowText = xcs_color(option, XPaletteColorRole_WindowText);
    base       = xcs_color(option, XPaletteColorRole_Base);
    if (dark == 0) dark = 0xFF808080u;
    if (light == 0) light = 0xFFE0E0E0u;
    if (windowText == 0) windowText = 0xFF000000u;
    if (base == 0) base = 0xFFFFFFFFu;
    titleH = 16;
    /* 标题文本区（勾选框占位在标题左缘）。 */
    textW = option->m_text ? (int)XStrlen(option->m_text) : 0;
    textRect.x = r.x + 6 + (option->m_checkable ? 16 : 0);
    textRect.y = r.y;
    textRect.width = textW;
    textRect.height = titleH;
    midY = r.y + titleH / 2;
    /* 边框：上边线绕开标题区（镂空，对标 clip region 减标题矩形）。 */
    if (option->m_text && option->m_text[0] && !option->m_flat) {
        int gapL = textRect.x - 2;
        int gapR = textRect.x + textRect.width + 2;
        XPainter_fillRect(painter, &(XRect){r.x, midY,
                                            (gapL > r.x) ? gapL - r.x : 0, 1},
                          dark);
        if (gapR < r.x + r.width)
            XPainter_fillRect(painter, &(XRect){gapR, midY,
                                                r.x + r.width - gapR, 1},
                              dark);
        XPainter_fillRect(painter, &(XRect){r.x, midY, 1,
                                            r.y + r.height - midY}, dark);
        XPainter_fillRect(painter, &(XRect){r.x + r.width - 1, midY, 1,
                                            r.y + r.height - midY}, dark);
        XPainter_fillRect(painter, &(XRect){r.x + 1, r.y + r.height - 1,
                                            r.width - 2, 1}, dark);
        XPainter_fillRect(painter, &(XRect){r.x + 1, midY + 1, 1,
                                            r.y + r.height - midY - 1},
                          light);
    } else if (option->m_flat) {
        /* 扁平：标题两侧短边框线。 */
        XPainter_fillRect(painter, &(XRect){r.x, midY, r.width, 1}, dark);
    } else {
        /* 无标题：四边完整凹陷边框。 */
        XPainter_fillRect(painter, &(XRect){r.x, r.y, r.width, 1}, dark);
        XPainter_fillRect(painter, &(XRect){r.x, r.y, 1, r.height}, dark);
        XPainter_fillRect(painter, &(XRect){r.x, r.y + r.height - 1,
                                            r.width, 1}, light);
        XPainter_fillRect(painter, &(XRect){r.x + r.width - 1, r.y,
                                            1, r.height}, light);
    }
    /* 勾选框（可勾选时）：PE_IndicatorCheckBox。 */
    if (option->m_checkable) {
        XStyleOption ind = *option;
        XRect cb;
        XRect_init(&cb, r.x + 6,
                   r.y + (titleH - 13) / 2, 13, 13);
        ind.m_type = XStylePE_IndicatorCheckBox;
        ind.m_rect = cb;
        ind.m_state = (option->m_state & XStyleState_Enabled);
        if (option->m_checked)
            ind.m_state |= XStyleState_On;
        else
            ind.m_state |= XStyleState_Off;
        xcs_drawIndicatorCheckBox(self, &ind, painter);
    }
    /* 标题文本。 */
    if (option->m_text && option->m_text[0]) {
        int textH = XPainter_textHeight(XPainter_font(painter));
        if (textH < 14) textH = 14;
        XPainter_drawText(painter,
            textRect.x, textRect.y + (titleH - textH) / 2 + textH - 4,
            option->m_text, windowText);
    }
}


/** @brief 绘制滑块（CC_Slider：凹槽 + 子页高亮 + 刻度 + 把手）。
 *
 *  几何复刻原 XSlider 实现；凹槽 Base+Dark 描边、handle 中心前
 *  Highlight 子页保持不变。把手对标 Qt 6.8 QFusionStyle
 *  drawComplexControl(CC_Slider) "draw handle" 段：buttonColor 填充 +
 *  outline（window().darker(140)）整圈描边 + innerContrastLine
 *  （白 alpha 30）内衬线 + 黑 alpha 40 投影。
 */
static void xcs_drawSlider(XStyle* self, const XStyleOption* option,
                           XPainter* painter, const XWidget* widget)
{
    uint32_t baseC;
    uint32_t dark;
    uint32_t button;
    uint32_t highlight;
    uint32_t windowC;
    XRect r;
    int handlePos;
    XRect groove;
    XRect handle;
    int range;
    (void)widget;
    if (!option || !painter) return;
    r = option->m_rect;
    if (r.width <= 2 || r.height <= 2) return;
    baseC     = xcs_color(option, XPaletteColorRole_Base);
    dark      = xcs_color(option, XPaletteColorRole_Dark);
    button    = xcs_color(option, XPaletteColorRole_Button);
    highlight = xcs_color(option, XPaletteColorRole_Highlight);
    windowC   = xcs_color(option, XPaletteColorRole_Window);
    if (baseC == 0) baseC = 0xFFFFFFFFu;
    if (dark == 0) dark = 0xFF808080u;
    if (button == 0) button = 0xFFCFCFCFu;
    if (highlight == 0) highlight = 0xFF2A82DAu;
    if (windowC == 0) windowC = 0xFFCFCFCFu;
    range = option->m_sliderMax - option->m_sliderMin;
    /* 几何以 sliderPosition 为准（P0-18），并支持 upsideDown（P0-17）。
     * 定位式与 VXCommonStyle_subControlRect / QCommonStyle 的
     * `sliderPositionFromValue(min,max,pos,span,upsideDown)` **同一函数**
     * （Qt 的绘制端也不自己算比例，见 QFusionStyle 走 subControlRect），
     * 否则命中矩形与实绘把手会差出取整误差。 */
    if (option->m_horizontal) {
        int avail = r.width - 16;
        handlePos = 8 + XStyle_sliderPositionFromValue(
            option->m_sliderMin, option->m_sliderMax,
            xcs_sliderPosition(option), avail, option->m_upsideDown != 0);
        groove.x = r.x + 1; groove.y = r.y + (r.height - 5) / 2;
        groove.width = r.width - 2; groove.height = 5;
        handle.width = 16; handle.height = r.height - 2;
        handle.x = handlePos - handle.width / 2;
        handle.y = r.y + 1;
    } else {
        int avail = r.height - 16;
        handlePos = 8 + XStyle_sliderPositionFromValue(
            option->m_sliderMin, option->m_sliderMax,
            xcs_sliderPosition(option), avail, option->m_upsideDown != 0);
        groove.x = r.x + (r.width - 5) / 2; groove.y = r.y + 1;
        groove.width = 5; groove.height = r.height - 2;
        handle.width = r.width - 2; handle.height = 16;
        handle.x = r.x + 1;
        handle.y = handlePos - handle.height / 2;
    }
    /* 凹槽：Base 底 + Dark 1px 边框。 */
    XPainter_fillRect(painter, &groove, baseC);
    XPainter_fillRect(painter, &(XRect){groove.x, groove.y,
                                        groove.width, 1}, dark);
    XPainter_fillRect(painter, &(XRect){groove.x,
                                        groove.y + groove.height - 1,
                                        groove.width, 1}, dark);
    XPainter_fillRect(painter, &(XRect){groove.x, groove.y, 1,
                                        groove.height}, dark);
    XPainter_fillRect(painter, &(XRect){groove.x + groove.width - 1,
                                        groove.y, 1, groove.height}, dark);
    /* 子页高亮：从凹槽起点到 handle 中心。 */
    if (option->m_horizontal) {
        int wgt = handlePos - groove.x;
        if (wgt > 0) {
            if (wgt > groove.width) wgt = groove.width;
            XPainter_fillRect(painter, &(XRect){groove.x, groove.y,
                                                wgt, groove.height},
                              highlight);
        }
    } else {
        int hgt = (groove.y + groove.height) - handlePos;
        if (hgt > 0) {
            if (hgt > groove.height) hgt = groove.height;
            XPainter_fillRect(painter, &(XRect){groove.x,
                                                groove.y + groove.height -
                                                    hgt,
                                                groove.width, hgt},
                              highlight);
        }
    }
    /* 刻度（tickInterval 0=自动 pageStep→singleStep→1；位置与把手一致）。 */
    if (option->m_sliderTickPosition != 0) {
        int interval = option->m_sliderTickInterval;
        int avail = option->m_horizontal ? r.width - 16 : r.height - 16;
        int v;
        if (interval <= 0)
            interval = option->m_sliderPageStep > 0
                ? option->m_sliderPageStep
                : (option->m_sliderSingleStep > 0
                       ? option->m_sliderSingleStep : 1);
        for (v = option->m_sliderMin; v <= option->m_sliderMax;) {
            double fv = (range > 0)
                ? (double)(v - option->m_sliderMin) / range : 0.0;
            int pos = 8 + (int)(avail *
                (option->m_horizontal ? fv : 1.0 - fv));
            if (option->m_horizontal) {
                if (option->m_sliderTickPosition & 1)
                    XPainter_fillRect(painter,
                        &(XRect){pos - 1, r.y + 1, 3, 3}, dark);
                if (option->m_sliderTickPosition & 2)
                    XPainter_fillRect(painter,
                        &(XRect){pos - 1, r.y + r.height - 4, 3, 3}, dark);
            } else {
                if (option->m_sliderTickPosition & 1)
                    XPainter_fillRect(painter,
                        &(XRect){r.x + 1, pos - 1, 3, 3}, dark);
                if (option->m_sliderTickPosition & 2)
                    XPainter_fillRect(painter,
                        &(XRect){r.x + r.width - 4, pos - 1, 3, 3}, dark);
            }
            /* 溢出护栏（R-89，对标 qtbase 同位置循环）：sliderMax 近
             * INT_MAX 时 v+=interval 有符号溢出（UB）。加法前先判——
             * 先算 next 再比 next<v 本身已构成 UB（UBSan 实测），
             * 故以 v > INT_MAX-interval 预判等价拦截。 */
            if (v > INT_MAX - interval) break;
            v += interval;
        }
    }
    /* 把手（对标 Qt 6.8 QFusionStyle::drawComplexControl CC_Slider
     * "draw handle" 段，qfusionstyle.cpp SC_SliderHandle 分支）：
     * 黑 alpha 40 投影 + buttonColor 填充 + outline 整圈描边 +
     * innerContrastLine 白 alpha 30 内衬线；键盘焦点
     * （HasFocus+KeyboardFocusChange，对标 State_KeyboardFocusChange）
     * 时描边换 highlightedOutline=Highlight.darker(125)。
     * 此前把手为 Button 底 + Light/Dark 单侧凸起角，浅色主题下
     * Button==Window==#EFEFEF，把手与轨道/背景几乎同色不可见；
     * Qt 把手的可见性正来自整圈窗色加深描边，两主题下均清晰。 */
    if (handle.x < r.x) handle.x = r.x;
    if (handle.y < r.y) handle.y = r.y;
    {
        uint32_t outlineC;
        uint32_t fillC;
        if ((option->m_state & XStyleState_HasFocus) &&
            (option->m_state & XStyleState_KeyboardFocusChange)) {
            /* highlightedOutline = highlight.darker(125)（Qt 私有头
             * qfusionstyle_p_p.h；亮色值钳制 l=160 未复刻）。 */
            outlineC = xcs_darker(highlight, 125);
        } else {
            /* outline = window().darker(140)（qfusionstyle_p_p.h
             * QFusionStylePrivate::outline）。 */
            outlineC = xcs_darker(windowC, 140);
        }
        fillC = xcs_buttonColor(button); /* 对标 d->buttonColor(pal)。 */
        /* 投影：右下 1px 偏移的黑 alpha 40（QColor(0,0,0,40)）。 */
        XPainter_fillRect(painter,
            &(XRect){handle.x + 1, handle.y + 1,
                     handle.width, handle.height}, 0x28000000u);
        /* 本体填充。 */
        XPainter_fillRect(painter, &handle, fillC);
        /* 整圈 outline 描边（把手对比度主体）。 */
        XPainter_fillRect(painter, &(XRect){handle.x, handle.y,
                                            handle.width, 1}, outlineC);
        XPainter_fillRect(painter, &(XRect){handle.x,
                                            handle.y + handle.height - 1,
                                            handle.width, 1}, outlineC);
        XPainter_fillRect(painter, &(XRect){handle.x, handle.y, 1,
                                            handle.height}, outlineC);
        XPainter_fillRect(painter, &(XRect){handle.x + handle.width - 1,
                                            handle.y, 1, handle.height},
                          outlineC);
        /* 内衬 innerContrastLine（白 alpha 30，qfusionstyle_p_p.h:39）。 */
        if (handle.width > 3 && handle.height > 3) {
            XPainter_fillRect(painter, &(XRect){handle.x + 1, handle.y + 1,
                                                handle.width - 2, 1},
                              0x1EFFFFFFu);
            XPainter_fillRect(painter,
                              &(XRect){handle.x + 1,
                                       handle.y + handle.height - 2,
                                       handle.width - 2, 1}, 0x1EFFFFFFu);
            XPainter_fillRect(painter, &(XRect){handle.x + 1, handle.y + 1,
                                                1, handle.height - 2},
                              0x1EFFFFFFu);
            XPainter_fillRect(painter,
                              &(XRect){handle.x + handle.width - 2,
                                       handle.y + 1, 1, handle.height - 2},
                              0x1EFFFFFFu);
        }
    }
}


/** @brief 悬停子控件命中判定（样式层 hover 高亮的**唯一**入口）。
 *
 *  Qt 口径（Qt 6.8.3，路径相对 `qtbase/src/widgets/`）：
 *  - Fusion 的每一处 hover 高亮都要求 **State_MouseOver 且 State_Enabled**：
 *    PE_PanelButtonCommand `(isEnabled && option->state & State_MouseOver)`，
 *    styles/qfusionstyle.cpp:806；SpinBox 步进列同一守卫，:1884 + :1913；
 *  - 滚动条再按 `activeSubControls & SC_xxx` 限定到具体子控件：
 *    Slider :2471-2474、SubLine :2498-2504、AddLine :2528-2534；
 *  - QCommonStyle 侧同义：`if (!(activeSubControls & SC_xxx))
 *    state &= ~(State_Sunken | State_MouseOver)`，styles/qcommonstyle.cpp:
 *    3336-3410——即「没被点名到该子控件的，不许带悬停位」。
 *
 *  X 的按下通道（m_scrollActiveSub/m_scrollActiveDir）只承载按下，悬停由
 *  `XStyleOption::m_hoverSubControl` 位掩码点名（见 XStyleOption.h）。
 *
 *  @param option 样式选项（读 m_state / m_hoverSubControl）。
 *  @param sc     被询问的子控件位（XStyleSC_*）。
 *  @return true 表示该子控件**当前应画悬停高亮**。
 *  @note 兼容口径：`m_hoverSubControl == 0`（本字段落地前的旧调用点）
 *        时，只把 `XStyleSC_ScrollBarSlider` 视为悬停命中——**子控件选择
 *        口径**（哪一块亮）与落地前一致；**高亮色已改**为本轮的近似口径
 *        `merged(Button, Highlight, 50)`（旧色是 highlightedGradient，而
 *        gradStart/gradStop 恒为白 ⇒ 旧悬停像素其实 ≈ 常态，见
 *        xcs_drawScrollBar 函数头）。即旧调用点的悬停像素会变，这是本批
 *        刻意的视觉变更。一旦点名了子控件，未点名的子控件（含滑块）
 *        一律不高亮，这才满足 Qt「悬停按钮不点亮滑块」。
 */
static bool xcs_hoverSubHit(const XStyleOption* option, int sc)
{
    if (!option) return false;
    if ((option->m_state & XStyleState_Enabled) == 0) return false;
    if ((option->m_state & XStyleState_MouseOver) == 0) return false;
    if (option->m_hoverSubControl == 0)
        return sc == (int)XStyleSC_ScrollBarSlider;
    return (option->m_hoverSubControl & (uint32_t)sc) != 0;
}

/** @brief 绘制滚动条（CC_ScrollBar：完整对标 QFusionStyle 非 transient 路径）。
 *
 *  groove：buttonColor.darker(107/105/105/107) 四点垂直渐变 +
 *  alphaOutline 顶边线 + subtleEdge(alpha 40) 内框；
 *  slider：gradientStart(lighter 124)→gradientStop(lighter 102) 渐变、
 *  hover 高亮（见下「悬停通道」）、sunken midColor2(merged 40)、
 *  alphaOutline 外框 + innerContrastLine (白 alpha 30) 内框。滑块几何由
 *  min/max/pageStep/value 推算（同 XScrollBar 公式）。
 *
 *  **悬停通道（2026-11-17 §B8 补齐）**：五个可悬停子控件
 *  （Slider/SubLine/AddLine/SubPage/AddPage）各自独立判定，入口是
 *  xcs_hoverSubHit（State_Enabled + State_MouseOver + m_hoverSubControl
 *  点名）。优先级：**按下(Sunken) > 悬停 > 常态**，禁用态一律不亮。
 *
 *  高亮色的取证与取舍（Qt 6.8.3 `styles/qfusionstyle.cpp`）：
 *  - 滑块：`State_MouseOver && activeSubControls & SC_ScrollBarSlider`
 *    ⇒ `highlightedGradient`（:2471-2474），其两端为
 *    `gradientStartColor.darker(102)` / `gradientStopColor.lighter(102)`
 *    （:2453-2454；gradientStartColor=buttonColor.lighter(118)、
 *    gradientStopColor=buttonColor，:1788-1791）；
 *  - SubLine：`activeSubControls & SC_ScrollBarSubLine` ⇒ 同样
 *    highlightedGradient（:2498-2504）；AddLine ⇒ `midColor2`
 *    = merged(gradientStartColor, gradientStopColor, 40)（:2528-2534）；
 *  - **但本框架的 gradStart/gradStop 是 per-channel lighter（见本文件
 *    P0-67 的偏差注），而 xcs_buttonColor 的 lighter 系数恒 ≥101
 *    （`lift = 100 + (180-g)/6; if (lift < 101) lift = 101`）⇒ 任一通道
 *    c + (255-c)*101/100 ≥ 255 ⇒ 恒被钳到白：gradStart/gradStop **恒为
 *    #FFFFFF**。照抄 highlightedGradient 会与常态**逐像素相同**（正是
 *    §B8 登记「视觉上无高亮」的机理）。
 *    故按任务口径改取**近似**：Highlight 与 Button 各半
 *    （`xcs_merged(Button, Highlight, 50)`），两主题下均有可辨差值；
 *  - 页区：Qt Fusion 不画页区 hover（:2400-2554 只有 Groove/Slider/
 *    SubLine/AddLine），QCommonStyle 把 CE_ScrollBarSubPage/AddPage 交给
 *    样式实现（:3336-3410 只负责清悬停位）。本框架仍按同一近似色给页区
 *    一个可辨反馈，属**近似**（非 Qt 取值）。
 */
static void xcs_drawScrollBar(XStyle* self, const XStyleOption* option,
                              XPainter* painter, const XWidget* widget)
{
    uint32_t buttonC;
    uint32_t buttonColor;
    uint32_t gradStart;
    uint32_t gradStop;
    uint32_t highlightC;
    uint32_t hoverFill;
    uint32_t windowC;
    uint32_t outline;
    uint32_t alphaOutline;
    uint32_t subtleEdge;
    uint32_t contrastLine;
    XRect rect;
    XRect groove;
    XRect slider;
    int contentLen;
    int range;
    int page;
    int handleLen;
    int handlePos;
    int travel;
    int i;
    bool horizontal;
    bool sunken;
    bool sliderHover;
    (void)widget;
    if (!option || !painter) return;
    rect = option->m_rect;
    if (rect.width <= 2 || rect.height <= 2) return;
    horizontal = option->m_horizontal;
    sunken = (option->m_state & XStyleState_Sunken) != 0;
    /* 悬停命中（逐子控件；按下优先 ⇒ 有 Sunken 时全部清掉）。 */
    sliderHover = !sunken && xcs_hoverSubHit(option, XStyleSC_ScrollBarSlider);
    buttonC    = xcs_color(option, XPaletteColorRole_Button);
    windowC    = xcs_color(option, XPaletteColorRole_Window);
    if (buttonC == 0) buttonC = 0xFFCFCFCFu;
    if (windowC == 0) windowC = 0xFFCFCFCFu;
    buttonColor = xcs_buttonColor(buttonC);
    gradStart = xcs_lighter(buttonColor, 124);
    gradStop = xcs_lighter(buttonColor, 102);
    highlightC = xcs_color(option, XPaletteColorRole_Highlight);
    if (highlightC == 0) highlightC = 0xFF308CC6u; /* Qt 缺省 highlight。 */
    /* 悬停高亮色（近似口径，详见函数头「悬停通道」段）：Highlight 与
     * Button 各半——Qt 的 highlightedGradient 在本框架的 per-channel
     * lighter 口径下会饱和到与常态同色，改取可辨的固定比例混合。 */
    hoverFill = xcs_merged(buttonC, highlightC, 50);
    outline = xcs_darker(windowC, 140);
    alphaOutline = (outline & 0x00FFFFFFu) | (180u << 24);
    subtleEdge = (outline & 0x00FFFFFFu) | (40u << 24);
    contrastLine = 0x1EFFFFFFu; /* 白 alpha 30。 */
    contentLen = horizontal ? rect.width : rect.height;
    /* [2026-12-10 滑块消失根修] 显示两端按钮时，滑块只在**扣除按钮后的
       滑轨**里移动（groove 起点=按钮厚度）。此前本处用整条 contentLen
       算 handleLen/travel，但滑块画在 groove 内（起点已是按钮厚度），
       最大位置时滑块被推到 groove 之外 ⇒ 完全消失（现场截图：滚动到底
       滑块整块不见）。与 subControlRect(CC_ScrollBar) 及框架层
       xsb_sliderLen/xsb_handlePos 口径统一：sliderLen = contentLen -
       2*按钮厚度，travel = sliderLen - handleLen，handlePos 在滑轨内
       解析，画到 groove 时用 groove 原点 + handlePos。 */
    {
        int btn = (option->m_scrollSubLine || option->m_scrollAddLine)
            ? 16 : 0;
        int btnAt = btn * 2;
        int sliderLen = contentLen - btnAt;
        if (sliderLen < 0) sliderLen = 0;
        range = option->m_sliderMax - option->m_sliderMin;
        page = option->m_sliderPageStep;
        if (range <= 0) handleLen = sliderLen;
        else {
            handleLen = (int)((int64_t)sliderLen * page / (range + page));
            if (handleLen < 16) handleLen = 16;
            if (handleLen > sliderLen) handleLen = sliderLen;
        }
        travel = sliderLen - handleLen;
        /* 滑块原点以 sliderPosition 为准（P0-18），upsideDown 时从另一
           端数（对标 QCommonStyle::subControlRect(CC_ScrollBar) 的
           `sliderstart = sbextent + sliderPositionFromValue(..., upsideDown)`；
           XScrollBar 填充口径：upsideDown = invertedAppearance）。 */
        if (range > 0 && travel > 0) {
            int pos = xcs_sliderPosition(option);
            handlePos = option->m_upsideDown
                ? (option->m_sliderMax - pos) * travel / range
                : (pos - option->m_sliderMin) * travel / range;
        } else {
            handlePos = 0;
        }
        /* groove 矩形（横条垂直居中 8px，与 XScrollBar 布局一致）。 */
        if (horizontal) {
            XRect_init(&groove, btn, (rect.height - 8) / 2,
                       sliderLen, 8);
        } else {
            XRect_init(&groove, (rect.width - 8) / 2, btn,
                       8, sliderLen);
        }
    }
    /* 1) groove 渐变（darker 107/105/105/107 四点）。 */
    for (i = 0; i < (horizontal ? groove.height : groove.width); ++i) {
        double t = (double)i / (double)((horizontal ? groove.height
                                        : groove.width) - 1);
        uint32_t c;
        if (t < 0.1)
            c = xcs_merged(xcs_darker(buttonColor, 107),
                           xcs_darker(buttonColor, 105),
                           (int)(t / 0.1 * 100));
        else if (t < 0.9)
            c = xcs_darker(buttonColor, 105);
        else
            c = xcs_merged(xcs_darker(buttonColor, 105),
                           xcs_darker(buttonColor, 107),
                           (int)((t - 0.9) / 0.1 * 100));
        if (horizontal)
            XPainter_fillRect(painter, &(XRect){groove.x, groove.y + i,
                                                groove.width, 1}, c);
        else
            XPainter_fillRect(painter, &(XRect){groove.x + i, groove.y,
                                                1, groove.height}, c);
    }
    /* 1b) 页区悬停高亮（近似：Qt Fusion 的 CC_ScrollBar 只画
     *     Groove/Slider/SubLine/AddLine 的底色（qfusionstyle.cpp:2400-2554），
     *     页区没有 hover 分支；QCommonStyle 把 CE_ScrollBarSubPage/AddPage
     *     交给样式实现（qcommonstyle.cpp:3336-3410 只负责给未命中的子控件
     *     清悬停位）。本框架按任务口径给页区一个可辨反馈：与滑块/按钮同一
     *     近似色（Highlight 与 Button 各半），画在槽渐变之上、描边之下。 */
    if (!sunken) {
        bool subPageHover = xcs_hoverSubHit(option, XStyleSC_ScrollBarSubPage);
        bool addPageHover = xcs_hoverSubHit(option, XStyleSC_ScrollBarAddPage);
        if (subPageHover || addPageHover) {
            int pageLen;
            XRect pg;
            if (subPageHover && handlePos > 0) {
                pageLen = handlePos;
                if (horizontal)
                    XRect_init(&pg, groove.x, groove.y, pageLen, groove.height);
                else
                    XRect_init(&pg, groove.x, groove.y, groove.width, pageLen);
                XPainter_fillRect(painter, &pg, hoverFill);
            }
            if (addPageHover) {
                pageLen = (horizontal ? groove.width : groove.height)
                          - handlePos - handleLen;
                if (pageLen > 0) {
                    if (horizontal)
                        XRect_init(&pg, groove.x + handlePos + handleLen,
                                   groove.y, pageLen, groove.height);
                    else
                        XRect_init(&pg, groove.x,
                                   groove.y + handlePos + handleLen,
                                   groove.width, pageLen);
                    XPainter_fillRect(painter, &pg, hoverFill);
                }
            }
        }
    }
    /* 2) alphaOutline 顶/左边线。
     *    Qt 6.8 qfusionstyle.cpp:2426-2430：`painter->setPen(alphaOutline)`。 */
    XPainter_setPen(painter, alphaOutline);
    if (horizontal)
        XPainter_drawLine(painter, groove.x, groove.y,
                          groove.x + groove.width - 1, groove.y);
    else
        XPainter_drawLine(painter, groove.x, groove.y,
                          groove.x, groove.y + groove.height - 1);
    /* 3) subtleEdge 内框（groove adjusted(1,0,-1,-1)）。
     *    Qt 6.8 qfusionstyle.cpp:2432-2436：`subtleEdge = alphaOutline;`
     *    `subtleEdge.setAlpha(40); setPen(subtleEdge); drawRect(...)`。 */
    XPainter_setPen(painter, subtleEdge);
    XPainter_drawLine(painter, groove.x + 1, groove.y,
                      groove.x + groove.width - 2, groove.y);
    XPainter_drawLine(painter, groove.x + 1,
                      groove.y + groove.height - 1,
                      groove.x + groove.width - 2,
                      groove.y + groove.height - 1);
    /* 4) slider 矩形。 */
    if (horizontal)
        XRect_init(&slider, groove.x + handlePos, groove.y,
                   handleLen, groove.height);
    else
        XRect_init(&slider, groove.x, groove.y + handlePos,
                   groove.width, handleLen);
    /* 5) slider 填充：渐变/悬停/按下（按下优先于悬停，禁用态不画悬停——
     *    悬停命中已由 xcs_hoverSubHit 过 Enabled+MouseOver 闸）。 */
    for (i = 0; i < (horizontal ? slider.height : slider.width); ++i) {
        double t = (double)i / (double)((horizontal ? slider.height
                                        : slider.width) - 1);
        uint32_t c;
        if (sunken)
            c = xcs_merged(gradStart, gradStop, 40);
        else if (sliderHover)
            c = hoverFill;
        else
            c = xcs_merged(gradStart, gradStop, (int)(t * 100));
        if (horizontal)
            XPainter_fillRect(painter, &(XRect){slider.x, slider.y + i,
                                                slider.width, 1}, c);
        else
            XPainter_fillRect(painter, &(XRect){slider.x + i, slider.y,
                                                1, slider.height}, c);
    }
    /* 6) alphaOutline 外框。
     *    Qt 6.8 qfusionstyle.cpp:2470：`painter->setPen(QPen(alphaOutline));`
     *    随后 drawRect(slider 外扩矩形)。 */
    XPainter_setPen(painter, alphaOutline);
    XPainter_drawLine(painter, slider.x, slider.y,
                      slider.x + slider.width - 1, slider.y);
    XPainter_drawLine(painter, slider.x + slider.width - 1, slider.y,
                      slider.x + slider.width - 1,
                      slider.y + slider.height - 1);
    XPainter_drawLine(painter, slider.x + slider.width - 1,
                      slider.y + slider.height - 1, slider.x,
                      slider.y + slider.height - 1);
    XPainter_drawLine(painter, slider.x, slider.y + slider.height - 1,
                      slider.x, slider.y);
    /* 6b) 两端步进按钮（SC_ScrollBarSubLine/AddLine：gradientStop 填充 +
     *     alphaOutline 边框 + 方向箭头，按下加深）。
     *     [P0-67] 按下态按 m_scrollActiveDir 分按钮取色：Qt 用
     *     activeSubControls 位掩码只加深被按的那一个（QCommonStyle
     *     CC_ScrollBar 对非活动子控件清 State_Sunken；QFusionStyle
     *     按下画 gradientStopColor、常态画 gradient）。
     *     X 的 gradStart/gradStop 是 per-channel lighter（见 xcs_lighter
     *     的偏差注），浅色主题下二者都已饱和到白 ⇒ 旧的
     *     `merged(gradStart,gradStop,40)` 与常态同色、按下完全不可见；
     *     这里取 `gradStop.darker(115)` 作为按下色（比常态明显暗一档，
     *     与 Qt「按下比常态暗」的方向一致）。
     *     m_scrollActiveDir 未填（0）时保留旧口径（SubLine 变色），
     *     兼容手搓选项。
     *     悬停（2026-11-17 §B8）：Qt Fusion 的两端按钮在
     *     `activeSubControls & SC_ScrollBarSubLine/AddLine` 时画高亮
     *     （SubLine 用 highlightedGradient :2498-2504、AddLine 用
     *     midColor2 :2528-2534）；本框架按同一近似口径填 hoverFill，
     *     优先级 **按下 > 悬停 > 常态**（Sunken 时悬停不生效）。 */
    if (option->m_scrollSubLine || option->m_scrollAddLine) {
        int bw = 16;
        XRect grow = option->m_rect;
        XRect b1;
        XRect b2;
        uint32_t btnFillDown = xcs_darker(gradStop, 115);
        bool subPressed;
        bool addPressed;
        bool subHover;
        bool addHover;
        if (option->m_scrollActiveDir == 1)
            subPressed = true, addPressed = false;
        else if (option->m_scrollActiveDir == 2)
            subPressed = false, addPressed = true;
        else {
            /* 方向未填：沿用旧的单 bool 口径（视为 SubLine 按下）。 */
            subPressed = option->m_scrollActiveSub != 0;
            addPressed = false;
        }
        if (!option->m_scrollActiveSub) {
            subPressed = false;
            addPressed = false;
        }
        subHover = !sunken &&
                   xcs_hoverSubHit(option, XStyleSC_ScrollBarSubLine);
        addHover = !sunken &&
                   xcs_hoverSubHit(option, XStyleSC_ScrollBarAddLine);
        if (horizontal) {
            XRect_init(&b1, grow.x, grow.y, bw, grow.height);
            XRect_init(&b2, grow.x + grow.width - bw, grow.y, bw,
                       grow.height);
        } else {
            XRect_init(&b1, grow.x, grow.y, grow.width, bw);
            XRect_init(&b2, grow.x, grow.y + grow.height - bw, grow.width,
                       bw);
        }
        if (option->m_scrollSubLine) {
            XStyleOption arrow = *option;
            if (subPressed)
                XPainter_fillRect(painter, &b1, btnFillDown);
            else if (subHover)
                XPainter_fillRect(painter, &b1, hoverFill);
            else
                XPainter_fillRect(painter, &b1, gradStop);
            XPainter_setPen(painter, alphaOutline);
            XPainter_drawLine(painter, b1.x, b1.y,
                              b1.x + b1.width - 1, b1.y);
            arrow.m_type = horizontal ? XStylePE_IndicatorArrowLeft
                                      : XStylePE_IndicatorArrowUp;
            arrow.m_rect = b1;
            xcs_drawArrow(self, &arrow, painter,
                          horizontal ? 2 : 1);
        }
        if (option->m_scrollAddLine) {
            XStyleOption arrow = *option;
            if (addPressed)
                XPainter_fillRect(painter, &b2, btnFillDown);
            else if (addHover)
                XPainter_fillRect(painter, &b2, hoverFill);
            else
                XPainter_fillRect(painter, &b2, gradStop);
            XPainter_setPen(painter, alphaOutline);
            XPainter_drawLine(painter, b2.x, b2.y,
                              b2.x + b2.width - 1, b2.y);
            arrow.m_type = horizontal ? XStylePE_IndicatorArrowRight
                                      : XStylePE_IndicatorArrowDown;
            arrow.m_rect = b2;
            xcs_drawArrow(self, &arrow, painter,
                          horizontal ? 3 : 0);
        }
    }
    /* 7) innerContrastLine 内框（adjusted(1,1,-1,-1)）。
     *    Qt 6.8 qfusionstyle.cpp:2482：`painter->setPen(d->innerContrastLine());`
     *    （qfusionstyle_p_p.h:47-49：QColor(255,255,255,30)，即 contrastLine）。 */
    XPainter_setPen(painter, contrastLine);
    XPainter_drawLine(painter, slider.x + 1, slider.y + 1,
                      slider.x + slider.width - 2, slider.y + 1);
    XPainter_drawLine(painter, slider.x + slider.width - 2,
                      slider.y + 1, slider.x + slider.width - 2,
                      slider.y + slider.height - 2);
    XPainter_drawLine(painter, slider.x + slider.width - 2,
                      slider.y + slider.height - 2, slider.x + 1,
                      slider.y + slider.height - 2);
    XPainter_drawLine(painter, slider.x + 1, slider.y + slider.height - 2,
                      slider.x + 1, slider.y + 1);
}


/** @brief 绘制工具按钮（CC_ToolButton：AutoRaise 面板 + 图标/文本/箭头）。
 *
 *  完整对标 QCommonStyle::drawComplexControl(CC_ToolButton)：
 *  非按下/AutoRaise 时不画面板（PE_PanelButtonTool 条件分派），
 *  箭头经 PE_IndicatorArrow*，文本/图标居中组合。
 */
static void xcs_drawToolButton(XStyle* self, const XStyleOption* option,
                               XPainter* painter, const XWidget* widget)
{
    XStyleOption bevel = *option;
    bool autoRaise = false;
    bool sunken;
    bool hover;
    bool enabled;
    if (!option || !painter) return;
    autoRaise = (option->m_state & XStyleState_AutoRaise) != 0;
    sunken = (option->m_state & XStyleState_Sunken) != 0;
    hover = (option->m_state & XStyleState_MouseOver) != 0;
    /* 禁用态不画悬停（Qt `if (!(bflags & State_MouseOver) ||
     * !(bflags & State_Enabled)) bflags &= ~State_Raised;`，
     * styles/qcommonstyle.cpp:3492-3496——悬停抬升同样要求 Enabled）。 */
    enabled = (option->m_state & XStyleState_Enabled) != 0;
    bevel.m_type = XStylePE_PanelButtonTool;
    bevel.m_rect = option->m_rect;
    if (!autoRaise || sunken || (hover && !sunken && enabled)) {
        xcs_drawBarPanel(self, &bevel, painter);
    }
    /* 箭头（SP_ArrowLeft/Right 等价）：居中绘制。 */
    if (option->m_checkState == 1) { /* 复用 checkState 传箭头方向 0-3。 */
        XStyleOption arrow = *option;
        int dir = option->m_progressMin;
        int s = 5;
        XRect ar;
        uint32_t fg = xcs_buttonText(option);
        int cx = option->m_rect.x + option->m_rect.width / 2;
        int cy = option->m_rect.y + option->m_rect.height / 2;
        (void)s;
        XRect_init(&ar, cx - 4, cy - 4, 8, 8);
        arrow.m_type = XStylePE_IndicatorArrowDown;
        arrow.m_rect = ar;
        switch (dir) {
        case 0: arrow.m_type = XStylePE_IndicatorArrowUp; break;
        case 1: arrow.m_type = XStylePE_IndicatorArrowDown; break;
        case 2: arrow.m_type = XStylePE_IndicatorArrowLeft; break;
        default: arrow.m_type = XStylePE_IndicatorArrowRight; break;
        }
        XPainter_setPen(painter, fg);
        xcs_drawArrow(self, &arrow, painter, dir);
    }
}

/* ==================== CC_TitleBar（窗口标题栏） ====================
 * 对标 Qt 6.8 样式族的 CC_TitleBar 家族：SC_TitleBar* 子控件位、
 * SP_TitleBar* 标准图标与 PM_TitleBar* 度量在本仓库早已定义
 * （XStyleOption.h），此前无实现消费。主要使用方是窗口装饰层
 * （XWindowDecoration，无窗口管理器环境的框架自绘系统标题栏）；
 * 绘制全部经调色板角色与标准图标（xcs_standardIcon → xcsi_p_title*
 * 字形），应用换风格/换调色板时标题栏自动跟随——与桌面由 WM 绘制
 * 的标题栏共用同一套风格开关。 */
#define XCS_TITLEBAR_BTN_GAP 2 /**< 标题栏按钮水平间距。 */

/** @brief 标题栏一次排版结果（绘制/子控件矩形/命中测试三方同源）。 */
typedef struct XcsTitleBarLayout
{
    XRect m_sysMenu; /**< 系统菜单按钮（无该子控件时 width<=0）。 */
    XRect m_min;     /**< 最小化按钮。 */
    XRect m_max;     /**< 最大化/还原按钮（SC_TitleBarMaxButton 或
                           SC_TitleBarNormalButton 共用，由位定）。 */
    XRect m_close;   /**< 关闭按钮。 */
    XRect m_label;   /**< 标题文本区。 */
} XcsTitleBarLayout;

/** @brief 按子控件位排版标题栏（option->m_rect 为整条矩形）。
 *  布局对标桌面 WM：左端系统菜单钮，右端从右到左 ✕/□(还原)/—。 */
static void xcs_titleBarLayoutBars(XStyle* self, const XStyleOption* option,
                                   XcsTitleBarLayout* out)
{
    const XStyleOptionTitleBar* tb;
    XStyleOptionTitleBar tbLocal;
    uint32_t sc;
    XRect bar;
    int btn;
    int y;
    int xRight;
    int xLeft;
    if (!out) return;
    XMemset(out, 0, sizeof(*out));
    if (!self || !option) return;
    /* 向下转型守卫（对标 Qt 的 qstyleoption_cast<QStyleOptionComplex>
       守卫，qstyleoption.h:661-672）：非复杂选项不得越界读派生字段——
       改用零值副本兜底（子控件位全 0 = 无按钮条），确定性优先。 */
    if (XStyleOption_isComplex(option)) {
        tb = (const XStyleOptionTitleBar*)option;
    } else {
        XMemset(&tbLocal, 0, sizeof(tbLocal));
        tbLocal.m_base.m_base = *option;
        tb = &tbLocal;
    }
    sc = tb->m_base.m_subControls;
    bar = option->m_rect;
    if (bar.width <= 0 || bar.height <= 0) return;
    btn = XStyle_pixelMetric_base(self, XStylePM_TitleBarButtonSize, option);
    if (btn > bar.height) btn = bar.height;
    if (btn < 1) return;
    y = bar.y + (bar.height - btn) / 2;
    xRight = bar.x + bar.width;
    if (sc & XStyleSC_TitleBarCloseButton) {
        xRight -= btn;
        XRect_init(&out->m_close, xRight, y, btn, btn);
        xRight -= XCS_TITLEBAR_BTN_GAP;
    }
    if (sc & (XStyleSC_TitleBarMaxButton | XStyleSC_TitleBarNormalButton)) {
        xRight -= btn;
        XRect_init(&out->m_max, xRight, y, btn, btn);
        xRight -= XCS_TITLEBAR_BTN_GAP;
    }
    if (sc & XStyleSC_TitleBarMinButton) {
        xRight -= btn;
        XRect_init(&out->m_min, xRight, y, btn, btn);
        xRight -= XCS_TITLEBAR_BTN_GAP;
    }
    xLeft = bar.x;
    if (sc & XStyleSC_TitleBarSysMenu) {
        XRect_init(&out->m_sysMenu, xLeft, y, btn, btn);
        xLeft += btn + XCS_TITLEBAR_BTN_GAP;
    }
    if (xRight < xLeft) xRight = xLeft; /* 极窄窗口防负宽。 */
    XRect_init(&out->m_label, xLeft, bar.y, xRight - xLeft, bar.height);
}

/** @brief 取调色板组/角色色的 ARGB32 值（XPalette_color 的 uint32 便捷形）。 */
static uint32_t xcs_paletteRoleColor(const XPalette* palette, int group,
                                     XPaletteColorRole role)
{
    XColor c = XPalette_color(palette, (XPaletteColorGroup)group, role);
    return XColor_rgba(&c);
}

/** @brief 绘制单个标题栏按钮（悬停/按住底色 + 图元直绘字形）。
 *  @details 字形用画笔图元直绘（对标旧 demo 自绘系统标题栏的粗笔触
 *  观感），不经 XIcon 标准图标管线——图标位图链路（48px 位图构建+
 *  缩放混贴）在 fbdev RGB16 直写路径上存在首帧/改尺寸后不渲染的竞态
 *  （昆仑通态真机两轮工作流量化复现），图元直绘零依赖恒稳定。
 *  overrideIcon 仅系统菜单钮的窗口图标路径保留。 */
static void xcs_titleBarDrawButton(
    XStyle* self, const XStyleOption* option, XPainter* painter,
    const XWidget* widget, const XPalette* palette, const XRect* rect,
    int sc, int standardIcon, const XIcon* overrideIcon)
{
    uint32_t group = (option->m_state & XStyleState_Active)
                         ? XPaletteColorGroup_Active
                         : XPaletteColorGroup_Inactive;
    XStyleOptionComplex cxLocal;
    const XStyleOptionComplex* cx;
    uint32_t glyph;
    int x = rect->x;
    int y = rect->y;
    bool hovered;
    bool pressed;
    (void)self; (void)widget;
    /* 向下转型守卫（对标 Qt qstyleoption_cast 守卫）：非复杂选项改用
       零值副本，避免越界读派生字段。 */
    if (XStyleOption_isComplex(option)) {
        cx = (const XStyleOptionComplex*)option;
    } else {
        XMemset(&cxLocal, 0, sizeof(cxLocal));
        cxLocal.m_base = *option;
        cx = &cxLocal;
    }
    hovered = (option->m_state & XStyleState_MouseOver) != 0 &&
              (cx->m_activeSubControls & (uint32_t)sc) != 0;
    pressed = (option->m_state & XStyleState_Sunken) != 0 &&
              (cx->m_activeSubControls & (uint32_t)sc) != 0;
    if (pressed)
        XPainter_fillRect(painter, rect,
                          xcs_paletteRoleColor(palette, (int)group,
                                               XPaletteColorRole_Mid));
    else if (hovered)
        XPainter_fillRect(painter, rect,
                          xcs_paletteRoleColor(palette, (int)group,
                                               XPaletteColorRole_Midlight));
    if (overrideIcon &&
        (sc == (int)XStyleSC_TitleBarSysMenu || standardIcon < 0)) {
        XIcon_paint(overrideIcon, painter, rect->x, rect->y, rect->width,
                    rect->height, XAlignment_Center, XIconMode_Normal,
                    XIconState_Off);
        return;
    }
    glyph = xcs_paletteRoleColor(palette, (int)group,
                                 XPaletteColorRole_WindowText);
    /* 24px 钮内 12x12 字形域（钮心 ±6），线宽 2~3px 触屏可辨。 */
    if (sc == (int)XStyleSC_TitleBarCloseButton) {
        int k;
        for (k = 0; k < 10; k += 2) { /* ✕：双向对角阶梯。 */
            XPainter_fillRect(painter, &(XRect){x + 6 + k, y + 6 + k, 2, 2},
                              glyph);
            XPainter_fillRect(painter,
                              &(XRect){x + 6 + (8 - k), y + 6 + k, 2, 2},
                              glyph);
        }
    } else if (sc == (int)XStyleSC_TitleBarMaxButton) {
        /* □：12x12 空心方框（2px 边）。 */
        XPainter_fillRect(painter, &(XRect){x + 6, y + 6, 12, 2}, glyph);
        XPainter_fillRect(painter, &(XRect){x + 6, y + 16, 12, 2}, glyph);
        XPainter_fillRect(painter, &(XRect){x + 6, y + 6, 2, 12}, glyph);
        XPainter_fillRect(painter, &(XRect){x + 16, y + 6, 2, 12}, glyph);
    } else if (sc == (int)XStyleSC_TitleBarNormalButton) {
        /* 还原：前后两个错位 9x9 空心方框。 */
        XPainter_fillRect(painter, &(XRect){x + 9, y + 6, 9, 2}, glyph);
        XPainter_fillRect(painter, &(XRect){x + 9, y + 6, 2, 9}, glyph);
        XPainter_fillRect(painter, &(XRect){x + 9, y + 13, 9, 2}, glyph);
        XPainter_fillRect(painter, &(XRect){x + 16, y + 8, 2, 9}, glyph);
        XPainter_fillRect(painter, &(XRect){x + 6, y + 9, 9, 2}, glyph);
        XPainter_fillRect(painter, &(XRect){x + 6, y + 9, 2, 9}, glyph);
        XPainter_fillRect(painter, &(XRect){x + 6, y + 16, 9, 2}, glyph);
        XPainter_fillRect(painter, &(XRect){x + 13, y + 16, 2, 2}, glyph);
    } else if (sc == (int)XStyleSC_TitleBarMinButton) {
        /* —：居中 12x3 横线。 */
        XPainter_fillRect(painter, &(XRect){x + 6, y + 10, 12, 3}, glyph);
    } else if (sc == (int)XStyleSC_TitleBarSysMenu) {
        /* ☰：三条 12x2 横线。 */
        XPainter_fillRect(painter, &(XRect){x + 6, y + 7, 12, 2}, glyph);
        XPainter_fillRect(painter, &(XRect){x + 6, y + 11, 12, 2}, glyph);
        XPainter_fillRect(painter, &(XRect){x + 6, y + 15, 12, 2}, glyph);
    }
}

/** @brief CC_TitleBar 绘制：整条底色 + 1px 底规线 + 居中标题 + 按钮组。 */
static void xcs_drawTitleBar(XStyle* self, const XStyleOption* option,
                             XPainter* painter, const XWidget* widget)
{
    const XStyleOptionTitleBar* tb;
    XStyleOptionTitleBar tbLocal;
    XPalette palette;
    XPaletteColorGroup group;
    XcsTitleBarLayout layout;
    char buf[512];
    if (!self || !option || !painter) return;
    if (option->m_rect.width <= 0 || option->m_rect.height <= 0) return;
    /* 向下转型守卫（对标 Qt qstyleoption_cast 守卫）：非复杂选项改用
       零值副本，避免越界读派生字段。 */
    if (XStyleOption_isComplex(option)) {
        tb = (const XStyleOptionTitleBar*)option;
    } else {
        XMemset(&tbLocal, 0, sizeof(tbLocal));
        tbLocal.m_base.m_base = *option;
        tb = &tbLocal;
    }
    palette = option->m_palette;
    group = (option->m_state & XStyleState_Active)
                ? XPaletteColorGroup_Active
                : XPaletteColorGroup_Inactive;
    /* 底条 + 底部 1px 规线（对标桌面标题栏的窗口/分隔双角色）。 */
    XPainter_fillRect(painter, &option->m_rect,
                      xcs_paletteRoleColor(&palette, (int)group,
                                           XPaletteColorRole_Window));
    XPainter_fillRect(painter,
                      &(XRect){option->m_rect.x,
                               option->m_rect.y + option->m_rect.height - 1,
                               option->m_rect.width, 1},
                      xcs_paletteRoleColor(&palette, (int)group,
                                           XPaletteColorRole_Dark));
    xcs_titleBarLayoutBars(self, option, &layout);
    /* 标题文本：按钮区之间居中，超宽右省略（同 WM 标题省略语义）。
     * 经样式文本通道 drawItemText：与菜单/列表 CJK 文字同路径（fbdev
     * XFO 后端已验证），避免顶层字体直书在部分后端的不渲染差异。 */
    if ((tb->m_base.m_subControls & XStyleSC_TitleBarLabel) &&
        tb->m_base.m_base.m_text && tb->m_base.m_base.m_text[0] &&
        layout.m_label.width > 8) {
        const char* text =
            XCommonStyle_elideText(buf, (int)sizeof(buf), tb->m_base.m_base.m_text,
                          /* ElideRight */ 1,
                          layout.m_label.width - 8, XPainter_font(painter));
        XStyle_drawItemText_base(self, painter, &layout.m_label,
                            XAlignment_Center, &palette, true, text,
                            XPaletteColorRole_WindowText);
    }
    /* 按钮组：系统菜单钮优先绘制窗口图标（无图标回落标准菜单钮形）。 */
    if (layout.m_sysMenu.width > 0)
        xcs_titleBarDrawButton(self, option, painter, widget, &palette,
                               &layout.m_sysMenu, XStyleSC_TitleBarSysMenu,
                               -1, tb->m_base.m_base.m_icon);
    if (layout.m_min.width > 0)
        xcs_titleBarDrawButton(self, option, painter, widget, &palette,
                               &layout.m_min, XStyleSC_TitleBarMinButton,
                               -1, NULL);
    if (layout.m_max.width > 0)
        xcs_titleBarDrawButton(
            self, option, painter, widget, &palette, &layout.m_max,
            (tb->m_base.m_subControls & XStyleSC_TitleBarNormalButton)
                ? XStyleSC_TitleBarNormalButton
                : XStyleSC_TitleBarMaxButton,
            -1, NULL);
    if (layout.m_close.width > 0)
        xcs_titleBarDrawButton(self, option, painter, widget, &palette,
                               &layout.m_close, XStyleSC_TitleBarCloseButton,
                               -1, NULL);
}

static void VXCommonStyle_drawComplexControl(XStyle* self, int cc,
                                             const XStyleOption* option,
                                             XPainter* painter,
                                             const XWidget* widget)
{
    switch (cc) {
    case XStyleCC_SpinBox:
        xcs_drawSpinBox(self, option, painter, widget);
        break;
    case XStyleCC_Dial:
        xcs_drawDial(self, option, painter, widget);
        break;
    case XStyleCC_GroupBox:
        xcs_drawGroupBox(self, option, painter, widget);
        break;
    case XStyleCC_Slider:
        xcs_drawSlider(self, option, painter, widget);
        break;
    case XStyleCC_ScrollBar:
        xcs_drawScrollBar(self, option, painter, widget);
        break;
    case XStyleCC_ComboBox:
        xcs_drawComboBox(self, option, painter, widget);
        break;
    case XStyleCC_ToolButton:
        xcs_drawToolButton(self, option, painter, widget);
        break;
    case XStyleCC_TitleBar:
        xcs_drawTitleBar(self, option, painter, widget);
        break;
    default:
        break;
    }
}


/* ==================== 菜单/工具栏/组合框基元 ==================== */

/** @brief 菜单栏/工具栏面板（PE_PanelMenuBar/PE_PanelToolBar：
 *         Button 色填充 + 底部 1px 暗线，完整对标 qDrawShadePanel
 *         的非 sunken 分支）。 */
static void xcs_drawBarPanel(XStyle* self, const XStyleOption* option,
                             XPainter* painter)
{
    uint32_t button;
    uint32_t dark;
    XRect r;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    button = xcs_color(option, XPaletteColorRole_Button);
    dark = xcs_color(option, XPaletteColorRole_Dark);
    if (button == 0) button = 0xFFCFCFCFu;
    if (dark == 0) dark = 0xFF808080u;
    XPainter_fillRect(painter, &r, button);
    if (r.height > 1)
        XPainter_fillRect(painter, &(XRect){r.x, r.y + r.height - 1,
                                            r.width, 1}, dark);
}

/** @brief 菜单栏项（CE_MenuBarItem：Fusion 选中高亮框 + 底部阴影线）。
 *
 *  完整对标 QFusionStyle：选中且按下时 highlight 填充 +
 *  highlight.darker(125) 边框 + HighlightedText 居中文本；未选中时画
 *  mergedColors(window.darker(120), outline.lighter(140), 60) 底部阴影线。
 */
static void xcs_drawMenuBarItem(XStyle* self, const XStyleOption* option,
                                XPainter* painter, const XWidget* widget)
{
    uint32_t windowC;
    uint32_t highlight;
    uint32_t outline;
    uint32_t shadow;
    uint32_t textColor;
    XRect r;
    int textW;
    int textH;
    bool selected;
    bool sunken;
    bool enabled;
    (void)widget;
    if (!option || !painter) return;
    r = option->m_rect;
    windowC   = xcs_color(option, XPaletteColorRole_Window);
    highlight = xcs_color(option, XPaletteColorRole_Highlight);
    if (windowC == 0) windowC = 0xFFCFCFCFu;
    if (highlight == 0) highlight = 0xFF2A82DAu;
    outline = xcs_darker(windowC, 140);
    selected = (option->m_state & XStyleState_Selected) != 0;
    sunken = (option->m_state & XStyleState_Sunken) != 0;
    enabled = (option->m_state & XStyleState_Enabled) != 0;
    XPainter_fillRect(painter, &r, windowC);
    if (selected && sunken) {
        uint32_t hiOutline = xcs_darker(highlight, 125);
        XPainter_fillRect(painter, &r, highlight);
        XPainter_drawLine(painter, r.x, r.y, r.x + r.width - 1, r.y);
        XPainter_drawLine(painter, r.x + r.width - 1, r.y,
                          r.x + r.width - 1, r.y + r.height - 1);
        XPainter_drawLine(painter, r.x + r.width - 1, r.y + r.height - 1,
                          r.x, r.y + r.height - 1);
        XPainter_drawLine(painter, r.x, r.y + r.height - 1, r.x, r.y);
        (void)hiOutline;
        textColor = enabled
            ? xcs_color(option, XPaletteColorRole_HighlightedText)
            : xcs_color(option, XPaletteColorRole_Text);
        if (textColor == 0) textColor = 0xFFFFFFFFu;
    } else {
        /* 底部阴影线：mergedColors(window.darker(120), outline.lighter(140), 60)。 */
        shadow = xcs_merged(xcs_darker(windowC, 120),
                            xcs_lighter(outline, 140), 60);
        if (r.height > 1)
            XPainter_drawLine(painter, r.x, r.y + r.height - 1,
                              r.x + r.width - 1, r.y + r.height - 1);
        {
            /* 用阴影色重画该线（drawLine 用当前画笔色）。 */
            XPainter_setPen(painter, shadow);
            XPainter_drawLine(painter, r.x, r.y + r.height - 1,
                              r.x + r.width - 1, r.y + r.height - 1);
        }
        textColor = xcs_color(option, XPaletteColorRole_WindowText);
        if (textColor == 0) textColor = 0xFF000000u;
        if (!enabled) textColor = xcs_color(option, XPaletteColorRole_Mid);
    }
    if (option->m_text && option->m_text[0]) {
        textW = XPainter_textWidth(XPainter_font(painter), option->m_text);
        textH = XPainter_textHeight(XPainter_font(painter));
        if (textH < 14) textH = 14;
        XPainter_drawText(painter, r.x + (r.width - textW) / 2,
                          r.y + (r.height - textH) / 2 + textH - 4,
                          option->m_text, textColor);
    }
}

/** @brief 菜单项勾选列宽（L5903；对标 qcommonstyle.cpp:4936-4958 的
 *         `if (checkable && maxpmw < 20) width += 20 - maxpmw`）。
 *  @details 下转守卫同 xcs_tabShapeOf（非菜单项选项不得越界读派生字段）。
 *           非菜单项选项 / 菜单无可勾选条目 / 图标列满 20 返回 0。 */
static int xcs_menuCheckColOf(const XStyleOption* option)
{
    if (option && option->m_optionType == XStyleOptionType_MenuItem) {
        const XStyleOptionMenuItem* mi = (const XStyleOptionMenuItem*)option;
        if (mi->m_menuHasCheckableItems && mi->m_maxIconWidth < 20)
            return 20 - mi->m_maxIconWidth;
    }
    return 0;
}

/** @brief 弹出菜单项（CE_MenuItem：选中 highlight 填充 + 勾选指示 + 文本）。
 *  @details L5903 勾选分支对标 QFusionStyle::drawControl 的 CE_MenuItem
 *           勾选段（qfusionstyle.cpp:1447-1500）：checkType==Exclusive 且
 *           选中 → 实心圆点（未选中不画，:1476-1489 仅 On/checked/sunken
 *           才画椭圆）；非独占 → PE_IndicatorCheckBox（未选中空框
 *           State_Off / 选中对勾 State_On，:1491-1498 的 icon.isNull()
 *           门在 X 侧由菜单级 20−maxIconWidth 折算承载——图标列在位时
 *           勾选列为 0，本函数不画）。文本起点随勾选列右移（Qt
 *           :1549-1551 `xpos = rect.x() + xm`，xm 含 checkcol）。 */
static void xcs_drawMenuItem(XStyle* self, const XStyleOption* option,
                             XPainter* painter, const XWidget* widget)
{
    uint32_t windowC;
    uint32_t highlight;
    uint32_t textColor;
    XRect r;
    bool selected;
    bool enabled;
    int checkCol;
    const XStyleOptionMenuItem* mi;
    (void)widget;
    if (!option || !painter) return;
    r = option->m_rect;
    windowC   = xcs_color(option, XPaletteColorRole_Window);
    highlight = xcs_color(option, XPaletteColorRole_Highlight);
    if (windowC == 0) windowC = 0xFFEFEFEFu;
    if (highlight == 0) highlight = 0xFF2A82DAu;
    selected = (option->m_state & XStyleState_Selected) != 0;
    enabled = (option->m_state & XStyleState_Enabled) != 0;
    XPainter_fillRect(painter, &r, selected ? highlight : windowC);
    if (selected)
        XPainter_fillRect(painter, &r, highlight);
    textColor = selected
        ? xcs_color(option, XPaletteColorRole_HighlightedText)
        : xcs_color(option, XPaletteColorRole_WindowText);
    if (textColor == 0) textColor = selected ? 0xFFFFFFFFu : 0xFF000000u;
    if (!enabled) textColor = xcs_color(option, XPaletteColorRole_Mid);
    /* 勾选指示（列宽内左对齐、13px 方框垂直居中：Fusion boxMargin=3.5、
     * boxWidth=checkcol−7 ≈ 13 的 X 侧整数化）。 */
    mi = (option->m_optionType == XStyleOptionType_MenuItem)
        ? (const XStyleOptionMenuItem*)option : NULL;
    checkCol = xcs_menuCheckColOf(option);
    if (mi && checkCol > 0 &&
        mi->m_checkType != XStyleOptionMenuItemCheckType_NotCheckable) {
        XRect box;
        XRect_init(&box, r.x + 4 + 3, r.y + (r.height - 13) / 2, 13, 13);
        if (box.y < r.y) box.y = r.y;
        if (mi->m_checkType == XStyleOptionMenuItemCheckType_Exclusive) {
            if (mi->m_checked) {
                /* Fusion：选中实心圆点（NoPen + textRole 色填充，
                 * :1476-1489；adjustment=checkRect 高 30% 内缩）。 */
                int cx = box.x + box.width / 2;
                int cy = box.y + box.height / 2;
                int rad = box.height * 7 / 10 / 2;
                if (rad < 2) rad = 2;
#if XPAINTER_SHAPE_ON
                {
                    XRect circle;
                    XRect_init(&circle, cx - rad, cy - rad, rad * 2,
                               rad * 2);
                    XPainter_setPen(painter, textColor);
                    XPainter_setBrush(painter, textColor);
                    XPainter_drawEllipse(painter, &circle);
                    XPainter_setBrush(painter, 0u);
                }
#else
                {
                    /* 逐行填充回退（xcs_drawIndicatorRadioButton 的
                     * #else 分支同款：直径行数逐行收窄）。 */
                    int i;
                    for (i = 0; i < rad * 2; ++i) {
                        int hw = (int)(0.8 * (rad - i));
                        if (hw < 1) hw = 1;
                        XPainter_fillRect(painter,
                            &(XRect){cx - hw, cy - rad + i, hw * 2 + 1, 1},
                            textColor);
                    }
                }
#endif
            }
            /* 未选中：Exclusive 不画（Fusion 同）。 */
        } else {
            /* 非独占：PE_IndicatorCheckBox，选中态经 State_On 对勾。 */
            XStyleOption ind = *option;
            ind.m_type = XStylePE_IndicatorCheckBox;
            ind.m_rect = box;
            if (mi->m_checked)
                ind.m_state |= XStyleState_On;
            xcs_drawIndicatorCheckBox(self, &ind, painter);
        }
    }
    if (option->m_text && option->m_text[0]) {
        int textH = XPainter_textHeight(XPainter_font(painter));
        if (textH < 14) textH = 14;
        XPainter_drawText(painter, r.x + 4 + checkCol,
                          r.y + (r.height - textH) / 2 + textH - 4,
                          option->m_text, textColor);
    }
}

/** @brief 组合框（CC_ComboBox：面板 + 下拉箭头，常态完整对标
 *         Fusion 的分支矩阵：非可编辑整块 PE_PanelButtonCommand、
 *         可编辑 PE_FrameLineEdit（frame 闸）+ 裁剪按钮面板。
 *         [B11 订正] QCommonStyle::drawComplexControl **没有**
 *         CC_ComboBox case（qcommonstyle.cpp:3269-3940 的 case 全表：
 *         Slider/ScrollBar/SpinBox/ToolButton/TitleBar/Dial/GroupBox/
 *         MdiControls）→ default 仅 qCWarning（:3930-3933）——普通样式
 *         下组合框连箭头/面板都不画（本机 Qt 6.8.0 offscreen 探针实拍：
 *         `Control 1 not handled` 警告 ×4；四组合中三组合边缘差为 0，
 *         ed=0 frame=0 左缘有 5 像素差 = CE_ComboBoxLabel 文本残迹，
 *         并非 CC_ComboBox 绘制），不存在
 *         「QCommonStyle 的面板分支」可对；Qt 唯一真实的 CC_ComboBox
 *         绘制语义在 Fusion（qfusionstyle.cpp:2560-2647），本函数的
 *         面板/箭头映射即按其分支矩阵落码）。
 *
 *  **悬停通道（2026-11-17 §B3 子控件悬停）**：X 的组合框是「frame +
 *  独立箭头块」结构，Qt 6.8.3 的 Fusion CC_ComboBox 也按子控件分区绘制：
 *  - **箭头块**：非可编辑分支把整个面板交给 PE_PanelButtonCommand
 *    （styles/qfusionstyle.cpp:2636-2646：
 *    `buttonOption.state = comboBox->state & (State_Enabled |
 *    State_MouseOver | State_HasFocus | State_KeyboardFocusChange);`
 *    （:2640）且 `if (sunken) { buttonOption.state |= State_Sunken;
 *    buttonOption.state &= ~State_MouseOver; }`（:2641-2644）——按下把
 *    悬停位清掉，即**按下优先于悬停**；`drawPrimitive(...)` 在 :2645）。
 *    该原语的悬停面取
 *    `qt_fusion_gradient(..., (isEnabled && option->state & State_MouseOver)
 *    ? buttonColor : buttonColor.darker(104))`（:806）。
 *    本函数按**同一相对比值**取悬停面：`xcs_hoverFace(Button)`
 *    （常态 `darker(104)` 的逆比值 `c*104/100`，见 xcs_hoverFace 注）；
 *    只换面、不动 1px 斜面（任务书「既有常态/按下像素不变」）。**不**复用
 *    同文件命令按钮的 `xcs_lighter(c, 104)`：该式任一输入都饱和到纯白
 *    （P0-67 注），深色主题下会把箭头（buttonText）压成不可读。
 *  - **编辑区**：Qt 的**可编辑**分支只把面板按钮裁到箭头块
 *    （`cachePainter.setClipRect(downArrowRect.adjusted(0,0,1,0))` 在
 *    :2610、`drawPrimitive` 在 :2613，整块 :2608-2614），编辑区不画悬停；
 *    非可编辑分支则整块面板提亮。
 *    本框架的组合框恒为「行编辑式」外观，故编辑区（非箭头区）按非
 *    可编辑分支的口径给同一 PE_PanelButtonCommand 悬停面（任务口径
 *    「在编辑区→编辑区亮」）；**可编辑组合框**由控件侧不点名
 *    SC_ComboBoxEditField 关掉这条（XComboBox_paintEvent 的可编辑闸，
 *    与 Qt 可编辑分支一致）。
 *
 *  闸门：`xcs_hoverSubHit`（State_Enabled + State_MouseOver +
 *  `m_hoverSubControl` 点名）+ 本函数先判的 `State_Sunken`
 *  （弹层打开/按压时悬停一律不画，对齐 qfusionstyle.cpp:2640-2644 的
 *  `state &= ~State_MouseOver`）。
 *  @note 箭头块几何与实绘同源（右端 16px 整列、满高）；样式侧
 *        `subControlRect(SC_ComboBoxArrow)` 用的是 Qt 的 bmarg/frame
 *        margin 内缩口径（VXCommonStyle_subControlRect），与实绘不是
 *        同一块——控件侧命中判定按本函数的 16px 整列算（与 XSpinBox
 *        「命中区恒等于实绘区」同一纪律）。 */
static void xcs_drawComboBox(XStyle* self, const XStyleOption* option,
                             XPainter* painter, const XWidget* widget)
{
    XRect r;
    XRect arrowR;
    XRect fieldR;
    int arrowW = 16;
    uint32_t buttonC;
    uint32_t hoverC;
    bool sunken;
    bool arrowHover = false;
    bool fieldHover = false;
    (void)widget;
    if (!option || !painter) return;
    r = option->m_rect;
    if (r.width <= 2 || r.height <= 2) return;
    /* [B11 editable 感知 frame 闸（Fusion 分支矩阵）]：
     * - **非可编辑分支**（qfusionstyle.cpp:2637-2647）：整块
     *   PE_PanelButtonCommand **无条件**绘制（:2645），frame 不改变
     *   外框——本机 Qt 6.8.0 offscreen 探针实拍：非可编辑 frame 两态
     *   外框四边像素完全相同（edges 140/140/28/27 逐值一致）。X 映射 =
     *   恒画既有 1px 斜面框（常态像素不变，见函数头订正）。
     * - **可编辑分支**（qfusionstyle.cpp:2584-2636）：仅
     *   `if (comboBox->frame)`（:2597）画 PE_FrameLineEdit；frame=false
     *   时整条外框不画，箭头块按钮面板（:2608-2614 裁剪绘制）照画。
     * editable 位经扁平选项 m_comboEditable 下发（XComboBox.c，
     * qcombobox.cpp:1239 `option->editable = isEditable()`）。 */
    if (!option->m_comboEditable || option->m_spinFrame) {
        XStyleOption frame = *option;
        frame.m_type = XStylePE_PanelLineEdit;
        frame.m_rect = r;
        xcs_drawFrame(self, &frame, painter);
    }
    /* 下拉箭头区（右端 16px，Button 面板 + 下箭头）。太窄时整块不画
     * （与既有口径一致：无箭头块也就没有箭头/编辑区悬停）。 */
    if (r.width <= arrowW + 4) return;
    XRect_init(&arrowR, r.x + r.width - arrowW, r.y, arrowW, r.height);
    buttonC = xcs_color(option, XPaletteColorRole_Button);
    /* 悬停面 = Qt 的相对提亮 104%（xcs_hoverFace；理由与深色主题可读性
     * 见函数头与 xcs_hoverFace 注）。取不到 Button 时用同一兜底底色，
     * 避免零色算成近黑。 */
    hoverC = xcs_hoverFace(buttonC ? buttonC : 0xFFCFCFCFu);
    sunken = (option->m_state & XStyleState_Sunken) != 0;
    if (!sunken) {
        arrowHover = xcs_hoverSubHit(option, XStyleSC_ComboBoxArrow);
        fieldHover = xcs_hoverSubHit(option, XStyleSC_ComboBoxEditField);
    }
    /* 编辑区（含 frame 内圈，但保住 1px 斜面）：整块换成命令按钮悬停面。 */
    if (fieldHover) {
        XRect_init(&fieldR, r.x + 1, r.y + 1,
                   arrowR.x - r.x - 1, r.height - 2);
        if (fieldR.width > 0 && fieldR.height > 0)
            XPainter_fillRect(painter, &fieldR, hoverC);
    }
    {
        XStyleOption arrow;
        arrow = *option;
        arrow.m_type = XStylePE_IndicatorArrowDown;
        arrow.m_rect = arrowR;
        XPainter_fillRect(painter, &arrowR, arrowHover ? hoverC : buttonC);
        xcs_drawArrow(self, &arrow, painter, 0);
    }
}


/** @brief 绘制停靠窗标题（CE_DockWidgetTitle：highlight 标题条 +
 *         左对齐标题文本（超宽省略号截断）+ 底部分隔线）。
 *  @details 对标 Qt 6.8.3 qcommonstyle.cpp:2164-2191 的
 *           CE_DockWidgetTitle：标题文本经 drawItemText 绘制
 *           （qcommonstyle.cpp:2184-2188，文本矩形按左缩进收紧后
 *           左对齐；QStyle::drawItemText 实现见 qstyle.cpp:572-598），
 *           矩形放不下时由文本引擎省略号截断——保留可容纳的最长
 *           码点前缀并追加省略号（qtextengine.cpp:3048-3102 的 elide
 *           语义；Qt 优先 U+2026、字形缺失时回退三个 ASCII 点，本
 *           字库固定取三 ASCII 点 "..."）。可用文本宽度 = 标题条宽
 *           减左缩进 6px 减右侧按钮区（m_closable/m_floatable 各
 *           18px、同在时 36px，与本函数后半按钮绘制几何一致）。
 *  @param self 样式实例指针。
 *  @param option 样式选项（m_rect/m_text/m_floatable/m_closable）。
 *  @param painter 绘制器指针。
 *  @param widget 目标控件（未使用）。
 *  @return 无返回值。 */
static void xcs_drawDockTitle(XStyle* self, const XStyleOption* option,
                              XPainter* painter, const XWidget* widget)
{
    uint32_t highlight;
    uint32_t highlightedText;
    uint32_t windowText;
    XRect r;
    int textH;
    (void)widget;
    if (!option || !painter) return;
    r = option->m_rect;
    highlight = xcs_color(option, XPaletteColorRole_Highlight);
    highlightedText = xcs_color(option, XPaletteColorRole_HighlightedText);
    windowText = xcs_color(option, XPaletteColorRole_WindowText);
    if (highlight == 0) highlight = 0xFF2A82DAu;
    if (highlightedText == 0) highlightedText = 0xFFFFFFFFu;
    if (windowText == 0) windowText = 0xFF000000u;
    XPainter_fillRect(painter, &r, highlight);
    if (option->m_text && option->m_text[0]) {
        const char* title = option->m_text;
        const XFont* font = XPainter_font(painter);
        /* 右侧按钮区宽度：close/float 各占 18px（与本函数后半按钮
         * 几何一致：close 位于右缘 18px、float 位于右缘 36px）。 */
        int btnW = (option->m_closable ? 18 : 0) +
                   (option->m_floatable ? 18 : 0);
        int availW = r.width - 6 - btnW;
        int textW = XPainter_textWidth(font, title);
        textH = XPainter_textHeight(font);
        if (textH < 14) textH = 14;
        if (textW <= availW) {
            /* 放得下：整串原样绘制（不触发省略）。 */
            XPainter_drawText(painter, r.x + 6,
                              r.y + (r.height - textH) / 2 + textH - 4,
                              title, highlightedText);
        } else {
            /* 超宽：按 UTF-8 码点边界截断并补 "..."（截断后
             * 前缀宽 + 省略号宽 <= availW；逐码点推进用
             * XTextUtf8_seqLen 钳位序列长度，绝不切在多字节
             * 序列中间，宽度经 XPainter_textWidthRange 逐级
             * 复测，直至放得下或一个码点都放不下）。 */
            int titleLen = (int)XStrlen(title);
            int dotsW = XPainter_textWidth(font, "...");
            int maxW = availW - dotsW;
            int keep = 0;
            int len = 0;
            if (maxW > 0) {
                while (len < titleLen) {
                    int w;
                    len += XTextUtf8_seqLen(title + len, titleLen - len);
                    w = XPainter_textWidthRange(font, title, 0, len);
                    if (w > maxW) break;
                    keep = len;
                }
            }
            if (keep > 0) {
                /* 前缀 + 三个点 + NUL，恰好 keep+4 字节。 */
                char* buf = (char*)XMalloc_System((size_t)keep + 4);
                if (buf) {
                    XStrncpy(buf, title, (size_t)keep);
                    buf[keep] = '\0';
                    XStrcpy(buf + keep, "...");
                    XPainter_drawText(painter, r.x + 6,
                                      r.y + (r.height - textH) / 2 + textH - 4,
                                      buf, highlightedText);
                    XFree_System(buf);
                }
            }
        }
    }
    /* 对标 Qt：标题条右侧按 features 绘制浮动/关闭按钮（从右缘向左
     * 排，close 最右、float 次之；可见性门禁经 opt 标志携带，对标
     * qdockwidget.cpp:693-702）。命中判定在 XDockWidget 侧按同格
     * 几何（右缘两格、每格 18px）完成。 */
    if (option->m_floatable) {
        XRect box;
        int bx = r.x + r.width - 36;
        int by = r.y + (r.height - 12) / 2;
        box = (XRect){bx + 2, by, 10, 1};
        XPainter_fillRect(painter, &box, highlightedText);
        box = (XRect){bx + 2, by + 11, 10, 1};
        XPainter_fillRect(painter, &box, highlightedText);
        box = (XRect){bx + 2, by, 1, 12};
        XPainter_fillRect(painter, &box, highlightedText);
        box = (XRect){bx + 11, by, 1, 12};
        XPainter_fillRect(painter, &box, highlightedText);
    }
    if (option->m_closable) {
        /* 关闭钮与浮动框同一中心的两条对角线（2x2 块逐格推进，9 步
         * 跨度 11px）。原实现走文本基线公式绘制 "×"：位图字库的乘号
         * 字形沉底，实测贴齐标题条下缘（浮出窗口截图"图标没对齐"
         * 根因，与居中的浮动框错位半格）——原语绘制不依赖字体度量，
         * 命中区（XDockWidget 侧右缘 18px 格）不变。 */
        XRect box;
        int cx = r.x + r.width - 9;              /* 关闭格中心 X */
        int cy = r.y + (r.height - 12) / 2 + 6;  /* 与浮动框同中心 Y */
        int i;
        for (i = -4; i <= 4; ++i) {
            box = (XRect){cx + i - 1, cy + i - 1, 2, 2};
            XPainter_fillRect(painter, &box, highlightedText);
            box = (XRect){cx - i - 1, cy + i - 1, 2, 2};
            XPainter_fillRect(painter, &box, highlightedText);
        }
    }
    XPainter_fillRect(painter, &(XRect){r.x, r.y + r.height,
                                        r.width, 1}, windowText);
}


/** @brief 绘制分隔条（CE_Splitter：Mid 底 + 中央把手点线）。 */
static void xcs_drawSplitter(XStyle* self, const XStyleOption* option,
                             XPainter* painter, const XWidget* widget)
{
    uint32_t mid;
    uint32_t light;
    XRect r;
    int i;
    (void)widget;
    if (!option || !painter) return;
    r = option->m_rect;
    mid = xcs_color(option, XPaletteColorRole_Mid);
    light = xcs_color(option, XPaletteColorRole_Light);
    if (mid == 0) mid = 0xFFA0A0A0u;
    if (light == 0) light = 0xFFE0E0E0u;
    XPainter_fillRect(painter, &r, mid);
    if (option->m_horizontal) {
        /* 垂直分隔条（水平布局）：中央竖排 3 点。 */
        for (i = -1; i <= 1; ++i)
            XPainter_fillRect(painter, &(XRect){r.x + r.width / 2 - 1,
                                                r.y + r.height / 2 + i * 4 - 1,
                                                3, 3}, light);
    } else {
        for (i = -1; i <= 1; ++i)
            XPainter_fillRect(painter, &(XRect){r.x + r.width / 2 + i * 4 - 1,
                                                r.y + r.height / 2 - 1,
                                                3, 3}, light);
    }
}

/** @brief 绘制尺寸手柄（CE_SizeGrip：右下角斜点阵）。 */
static void xcs_drawSizeGrip(XStyle* self, const XStyleOption* option,
                             XPainter* painter, const XWidget* widget)
{
    uint32_t mid;
    uint32_t light;
    XRect r;
    int i;
    int j;
    (void)widget;
    if (!option || !painter) return;
    r = option->m_rect;
    mid = xcs_color(option, XPaletteColorRole_Mid);
    light = xcs_color(option, XPaletteColorRole_Light);
    if (mid == 0) mid = 0xFFA0A0A0u;
    if (light == 0) light = 0xFFE0E0E0u;
    XPainter_fillRect(painter, &r, mid);
    /* 斜点阵（对标 QStyle::drawPrimitive CE_SizeGrip 的 dot matrix）。 */
    for (i = 0; i < 4; ++i)
        for (j = 0; j <= i; ++j) {
            int x = r.x + r.width - 4 - i * 4;
            int y = r.y + r.height - 4 - j * 4;
            XPainter_fillRect(painter, &(XRect){x, y, 2, 2}, light);
        }
}

/** @brief 绘制橡皮筋（CE_RubberBand：半透明蓝填充 + 边框）。 */
static void xcs_drawRubberBand(XStyle* self, const XStyleOption* option,
                               XPainter* painter, const XWidget* widget)
{
    uint32_t highlight;
    uint32_t fill;
    XRect r;
    (void)widget;
    if (!option || !painter) return;
    r = option->m_rect;
    highlight = xcs_color(option, XPaletteColorRole_Highlight);
    if (highlight == 0) highlight = 0xFF2A82DAu;
    /* 半透明填充（alpha 60）+ 不透明边框（对标
       QStyle::CE_RubberBand 的 alpha blend）。 */
    fill = (highlight & 0x00FFFFFFu) | (60u << 24);
    XPainter_fillRect(painter, &r, fill);
    XPainter_drawLine(painter, r.x, r.y, r.x + r.width - 1, r.y);
    XPainter_drawLine(painter, r.x + r.width - 1, r.y,
                      r.x + r.width - 1, r.y + r.height - 1);
    XPainter_drawLine(painter, r.x + r.width - 1, r.y + r.height - 1,
                      r.x, r.y + r.height - 1);
    XPainter_drawLine(painter, r.x, r.y + r.height - 1, r.x, r.y);
}

/** @brief 绘制工具箱页（CE_ToolBoxTab：highlight 头 + 文本 + 边框）。 */
static void xcs_drawToolBoxTab(XStyle* self, const XStyleOption* option,
                               XPainter* painter, const XWidget* widget)
{
    uint32_t highlight;
    uint32_t highlightedText;
    uint32_t windowText;
    XRect r;
    int textH;
    bool selected;
    (void)widget;
    if (!option || !painter) return;
    r = option->m_rect;
    highlight = xcs_color(option, XPaletteColorRole_Highlight);
    highlightedText = xcs_color(option, XPaletteColorRole_HighlightedText);
    windowText = xcs_color(option, XPaletteColorRole_WindowText);
    if (highlight == 0) highlight = 0xFF2A82DAu;
    if (highlightedText == 0) highlightedText = 0xFFFFFFFFu;
    if (windowText == 0) windowText = 0xFF000000u;
    selected = option->m_tabSelected;
    XPainter_fillRect(painter, &r, selected ? highlight
                                            : xcs_color(option, XPaletteColorRole_Button));
    if (option->m_text && option->m_text[0]) {
        textH = XPainter_textHeight(XPainter_font(painter));
        if (textH < 14) textH = 14;
        XPainter_drawText(painter, r.x + 6,
                          r.y + (r.height - textH) / 2 + textH - 4,
                          option->m_text, selected ? highlightedText
                                                   : windowText);
    }
    XPainter_drawLine(painter, r.x, r.y + r.height - 1,
                      r.x + r.width - 1, r.y + r.height - 1);
}


/** @brief 绘制表头段（CE_HeaderSection：Button 底 + 状态底色 + 边框）。
 *  @details [K-69 2026-11-14] 消费选中/按压状态位（此前恒画 Button 底
 *           ⇒ 高亮不可见）。状态位由表头选项构造方按 Qt
 *           QHeaderView::initStyleOptionForIndex 的口径给出
 *           （qheaderview.cpp:2868-2878）：按压段 State_Sunken；选中列
 *           **相交** State_On；**整列选中**再补 State_Sunken。
 *           - State_On ⇒ Highlight 底（缺省 #2A82DA）。Qt 的
 *             QCommonStyle CE_HeaderSection 分支本体
 *             （qcommonstyle.cpp:2218-2222）只把 State_Sunken 转给
 *             qDrawShadePanel（sunken ⇒ 边线 pal.dark()/pal.light()
 *             翻转，qdrawutil.cpp:353-370），**不消费 State_On**——选中
 *             段的可见高亮在 Qt 里由样式侧承接（QSS ::section 伪态规则，
 *             qstylesheetstyle.cpp:4103-4111 经 renderRule 的
 *             PseudoElement_HeaderViewSection 伪态匹配；QFusion 的
 *             CE_HeaderSection 画按钮渐变、同样不消费 On）。本样式按
 *             选中口径取 Highlight 角色（与条目选中同角色；On|Sunken
 *             同现即整列选中，仍 Highlight 底）。
 *           - State_Sunken（无 On）⇒ 按压底：Button 向 palette Dark
 *             调暗（qDrawShadePanel 的 sunken 边线取 pal.dark()
 *             （qdrawutil.cpp:355 `QColor shade = pal.dark().color()`），
 *             同族按压语义；混合走本文件既有 mergedColors 对标
 *             helper）。
 *           几何逻辑（底/右 1px 分隔线）不变。 */
static void xcs_drawHeaderSection(XStyle* self, const XStyleOption* option,
                                  XPainter* painter, const XWidget* widget)
{
    uint32_t button;
    uint32_t mid;
    uint32_t dark;
    uint32_t fill;
    XRect r;
    (void)widget;
    if (!option || !painter) return;
    r = option->m_rect;
    button = xcs_color(option, XPaletteColorRole_Button);
    mid = xcs_color(option, XPaletteColorRole_Mid);
    dark = xcs_color(option, XPaletteColorRole_Dark);
    if (button == 0) button = 0xFFCFCFCFu;
    if (mid == 0) mid = 0xFFA0A0A0u;
    if (dark == 0) dark = 0xFF808080u;
    fill = button;
    if (option->m_state & XStyleState_On) {
        /* 选中段（列相交）：Highlight 底（见函数头注释）。 */
        fill = xcs_color(option, XPaletteColorRole_Highlight);
        if (fill == 0) fill = 0xFF2A82DAu;
    } else if (option->m_state & XStyleState_Sunken) {
        /* 按压段（未中选）：Button 向 Dark 调暗的按压底。 */
        fill = xcs_merged(button, dark, 45);
    }
    XPainter_fillRect(painter, &r, fill);
    XPainter_drawLine(painter, r.x, r.y + r.height - 1,
                      r.x + r.width - 1, r.y + r.height - 1);
    XPainter_drawLine(painter, r.x + r.width - 1, r.y,
                      r.x + r.width - 1, r.y + r.height - 1);
    (void)mid;
}

/** @brief 取表头选项的省略模式（非表头选项 ⇒ 缺省 ElideRight）。
 *  @note  表头选项以 m_optionType 判别（XStyleOptionType_Header）；只有
 *         确认是表头选项才回读其段语义字段，避免按基类指针越界读。 */
static int xcs_headerElideMode(const XStyleOption* option)
{
    if (option && option->m_optionType == XStyleOptionType_Header) {
        const XStyleOptionHeader* hdr = (const XStyleOptionHeader*)option;
        int mode = (int)hdr->m_textElideMode;
        if (mode >= (int)XAbstractItemViewTextElideMode_ElideLeft &&
            mode <= (int)XAbstractItemViewTextElideMode_ElideNone)
            return mode;
    }
    return (int)XAbstractItemViewTextElideMode_ElideRight;
}

/** @brief 绘制表头标签（CE_HeaderLabel：居中文本；放不下→省略号）。
 *  @details [Qt 6.8 对齐 2026-11-10] 与 QSS 表头分支
 *           （XStyleSheetStyle 的 xsssHdr_drawSectionHeader）**同一口径**：
 *           段宽放不下文本时按 m_textElideMode 省略后**照画**，绝不整段
 *           空白、也绝不溢出压到邻段。Qt 两条路最终都汇到 QCommonStyle 的
 *           CE_HeaderLabel 省略（qcommonstyle.cpp:1694-1699）。 */
static void xcs_drawHeaderLabel(XStyle* self, const XStyleOption* option,
                                XPainter* painter, const XWidget* widget)
{
    uint32_t textColor;
    XRect r;
    XSize tsz;
    XRect tr;
    int ta = 0;
    int textW;
    int textH;
    (void)widget;
    if (!option || !painter) return;
    r = option->m_rect;
    textColor = xcs_color(option, XPaletteColorRole_WindowText);
    if (textColor == 0) textColor = 0xFF000000u;
    if (option->m_text && option->m_text[0]) {
        const char* shown = option->m_text;
        const XFont* font = XPainter_font(painter);
        textW = XPainter_textWidth(font, option->m_text);
        textH = XPainter_textHeight(font);
        if (textH < 14) textH = 14;
        if (textW > r.width) {
            char elideBuf[256];
            shown = XCommonStyle_elideText(elideBuf, (int)sizeof(elideBuf),
                                           option->m_text,
                                           xcs_headerElideMode(option),
                                           r.width, font);
            textW = XPainter_textWidth(font, shown);
        }
        /* [L5257 2026-11-30] 文本对齐消费（对标 QCommonStyle
         * CE_HeaderLabel 的 drawItemText(p, rect, header->textAlignment,
         * …)，qcommonstyle.cpp:1699）：对齐由 QHeaderView::initStyleOption
         * 下发（qheaderview.cpp:2887-2891），X 侧经
         * XHeaderView_setDefaultAlignment → xhv_initSectionOption →
         * XStyleOptionHeader::m_textAlignment（XHeaderView.c）。非表头
         * 选项直调（无派生字段可读）或 0 位 ⇒ AlignCenter 保持既有口径。
         * 框架定位复用 XStyle_alignedRect，基线 y 沿「顶部 + textH − 4」
         * 惯例，缺省 Center 时坐标与旧公式逐位相同。 */
        if (option->m_optionType == XStyleOptionType_Header)
            ta = (int)((const XStyleOptionHeader*)option)->m_textAlignment;
        if ((ta & XAlignment_HorizontalMask) == 0)
            ta |= (int)XAlignment_HCenter;
        if ((ta & XAlignment_VerticalMask) == 0)
            ta |= (int)XAlignment_VCenter;
        XSize_init(&tsz, textW, textH);
        tr = XStyle_alignedRect(0, ta, &tsz, &r);
        XPainter_drawText(painter, tr.x, tr.y + textH - 4,
                          shown, textColor);
    }
}

/** @brief 绘制进度条标签（CE_ProgressBarLabel：居中文本，对标
 *         QCommonStyle 的 Qt::AlignCenter）。 */
static void xcs_drawProgressBarLabel(XStyle* self,
                                     const XStyleOption* option,
                                     XPainter* painter)
{
    uint32_t textColor;
    XRect r;
    int textW;
    int textH;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    if (!option->m_text || !option->m_text[0]) return;
    textColor = option->m_textColor;
    if (textColor == 0)
        textColor = xcs_color(option, XPaletteColorRole_HighlightedText);
    if (textColor == 0) textColor = 0xFFFFFFFFu;
    textW = XPainter_textWidth(XPainter_font(painter), option->m_text);
    textH = XPainter_textHeight(XPainter_font(painter));
    if (textH < 14) textH = 14;
    XPainter_drawText(painter, r.x + (r.width - textW) / 2,
                      r.y + (r.height - textH) / 2 + textH - 4,
                      option->m_text, textColor);
}

/** @brief 绘制进度条控件（CE_ProgressBar：槽 + 内容 + 可选标签，
 *         完整对标 QCommonStyle）。 */
static void xcs_drawProgressBar(XStyle* self, const XStyleOption* option,
                                XPainter* painter, const XWidget* widget)
{
    XStyleOption sub;
    if (!option || !painter) return;
    sub = *option;
    sub.m_type = XStyleCE_ProgressBarGroove;
    sub.m_rect = XStyle_subElementRect_base((XStyle*)self,
                                       XStyleSE_ProgressBarGroove,
                                       option, widget);
    xcs_drawProgressGroove(self, &sub, painter);
    sub.m_type = XStyleCE_ProgressBarContents;
    sub.m_rect = XStyle_subElementRect_base((XStyle*)self,
                                       XStyleSE_ProgressBarContents,
                                       option, widget);
    xcs_drawProgressContents(self, &sub, painter);
    if (option->m_progressTextVisible) {
        sub.m_type = XStyleCE_ProgressBarLabel;
        sub.m_rect = XStyle_subElementRect_base((XStyle*)self,
                                           XStyleSE_ProgressBarLabel,
                                           option, widget);
        xcs_drawProgressBarLabel(self, &sub, painter);
    }
}

/** @brief 绘制表头控件（CE_Header：段 + 标签，对标 QCommonStyle 子集）。 */
static void xcs_drawHeader(XStyle* self, const XStyleOption* option,
                           XPainter* painter, const XWidget* widget)
{
    XStyleOptionHeader sub;
    if (!option || !painter) return;
    /* [表头选项整份保留 2026-11-10] 段语义字段（m_textElideMode 等）在
     * 基类选项**之外**：按基类拷贝会丢字段（而 m_optionType 仍是 Header
     * ⇒ 样式层回读 m_textElideMode 会越界）——故表头选项整份拷贝。 */
    if (option->m_optionType == XStyleOptionType_Header) {
        sub = *(const XStyleOptionHeader*)option;
    } else {
        XStyleOptionHeader_init(&sub, XStyleCE_Header);
        sub.m_base = *option;              /* 基类字段（文本/调色板/状态）照旧。 */
        sub.m_base.m_optionType = XStyleOptionType_Header;
    }
    sub.m_base.m_type = XStyleCE_HeaderSection;
    sub.m_base.m_rect = option->m_rect;
    xcs_drawHeaderSection(self, &sub.m_base, painter, widget);
    sub.m_base.m_type = XStyleCE_HeaderLabel;
    sub.m_base.m_rect = XStyle_subElementRect_base((XStyle*)self,
                                              XStyleSE_HeaderLabel,
                                              option, widget);
    if (sub.m_base.m_rect.width > 0 && sub.m_base.m_rect.height > 0)
        xcs_drawHeaderLabel(self, &sub.m_base, painter, widget);
}

/** @brief 绘制工具栏控件（CE_ToolBar：面板 + 顶层工具栏分隔线，
 *         对标 QCommonStyle）。 */
static void xcs_drawToolBar(XStyle* self, const XStyleOption* option,
                            XPainter* painter, const XWidget* widget)
{
    XStyleOption panel;
    (void)widget;
    if (!option || !painter) return;
    panel = *option;
    panel.m_type = XStylePE_PanelToolBar;
    xcs_drawBarPanel(self, &panel, painter);
}

/** @brief 绘制组合框标签（CE_ComboBoxLabel：左对齐文本）。 */
static void xcs_drawComboBoxLabel(XStyle* self,
                                  const XStyleOption* option,
                                  XPainter* painter)
{
    uint32_t textColor;
    XRect r;
    int textH;
    (void)self;
    if (!option || !painter) return;
    r = option->m_rect;
    if (!option->m_text || !option->m_text[0]) return;
    textColor = option->m_textColor;
    if (textColor == 0)
        textColor = xcs_color(option, XPaletteColorRole_ButtonText);
    if (textColor == 0) textColor = 0xFF000000u;
    textH = XPainter_textHeight(XPainter_font(painter));
    if (textH < 14) textH = 14;
    XPainter_drawText(painter, r.x + 2,
                      r.y + (r.height - textH) / 2 + textH - 4,
                      option->m_text, textColor);
}

/** @brief 绘制条目视图项（CE_ItemViewItem：面板 + 勾选 + 文本 + 焦点，
 *         完整对标 QCommonStyle 子集）。 */
static void xcs_drawItemViewItem(XStyle* self, const XStyleOption* option,
                                 XPainter* painter, const XWidget* widget)
{
    XRect checkRect;
    XRect iconRect;
    XRect textRect;
    uint32_t textColor;
    int textH;
    if (!option || !painter) return;
    checkRect = XStyle_subElementRect_base((XStyle*)self,
                                      XStyleSE_ItemViewItemCheckIndicator,
                                      option, widget);
    iconRect = XStyle_subElementRect_base((XStyle*)self,
                                     XStyleSE_ItemViewItemDecoration,
                                     option, widget);
    textRect = XStyle_subElementRect_base((XStyle*)self,
                                     XStyleSE_ItemViewItemText,
                                     option, widget);
    xcs_drawPanelItemViewItem(self, option, painter, widget);
    /* 勾选指示。 */
    if ((option->m_viewFeatures & 0x1) && checkRect.width > 0) {
        XStyleOption check = *option;
        check.m_type = XStylePE_IndicatorItemViewItemCheck;
        check.m_rect = checkRect;
        check.m_state &= ~(uint32_t)XStyleState_HasFocus;
        if (option->m_checkState2 == 2)
            check.m_state |= XStyleState_On;
        else if (option->m_checkState2 == 1)
            check.m_state |= XStyleState_NoChange;
        else
            check.m_state |= XStyleState_Off;
        xcs_drawItemViewItemCheck(self, &check, painter);
    }
    /* 图标：XGui 条目视图当前经 m_icon 借用 XIcon，绘制由控件层
     * 完成（Ruling：见 Task 2.12 报告，QIcon::paint 未在此处接线）。 */
    (void)iconRect;
    /* 文本。 */
    if (option->m_text && option->m_text[0] && textRect.width > 0) {
        if (option->m_state & XStyleState_Selected)
            textColor = xcs_color(option, XPaletteColorRole_HighlightedText);
        else
            textColor = xcs_color(option, XPaletteColorRole_Text);
        if (textColor == 0)
            textColor = (option->m_state & XStyleState_Selected)
                ? 0xFFFFFFFFu : 0xFF000000u;
        if (!(option->m_state & XStyleState_Enabled))
            textColor = xcs_color(option, XPaletteColorRole_Mid);
        textH = XPainter_textHeight(XPainter_font(painter));
        if (textH < 14) textH = 14;
        XPainter_drawText(painter, textRect.x,
                          textRect.y + (textRect.height - textH) / 2 +
                              textH - 4,
                          option->m_text, textColor);
    }
    /* 焦点框。Qt 6.8 qcommonstyle.cpp:2362-2373（CE_ItemViewItem）：
     * 焦点选项是完整 QStyleOptionFocusRect，`o.QStyleOption::operator=(*vopt)`
     * 后再置 rect/state/backgroundColor；backgroundColor 取
     * `cg = enabled ? Normal : Disabled` 下
     * `selected ? Highlight : Window`，QCommonStyle 据此按明度选黑/白
     * （qcommonstyle.cpp:216-227）。X 侧必须走派生结构体（m_optionType
     * 置 SO_FocusRect），否则样式层无从取得 m_backgroundColor。 */
    if (option->m_state & XStyleState_HasFocus) {
        XStyleOptionFocusRect foc;
        XStyleOptionFocusRect_init(&foc, XStylePE_FrameFocusRect);
        foc.m_base = *option; /* 对标 o.QStyleOption::operator=(*vopt)。 */
        foc.m_base.m_type = XStylePE_FrameFocusRect;
        foc.m_base.m_optionType = XStyleOptionType_FocusRect;
        foc.m_base.m_rect = XStyle_subElementRect_base(
            (XStyle*)self, XStyleSE_ItemViewItemFocusRect, option, widget);
        foc.m_base.m_state |= XStyleState_KeyboardFocusChange |
                              XStyleState_Item;
#if XPALETTE_ON
        {
            XPaletteColorGroup cg =
                (option->m_state & XStyleState_Enabled)
                    ? XPaletteColorGroup_Active
                    : XPaletteColorGroup_Disabled;
            XColor bg = XPalette_color(
                &option->m_palette, cg,
                (option->m_state & XStyleState_Selected)
                    ? XPaletteColorRole_Highlight
                    : XPaletteColorRole_Window);
            foc.m_backgroundColor = XColor_rgba(&bg);
        }
#endif
        xcs_drawFocusRect(self, (const XStyleOption*)&foc, painter);
    }
}

static void VXCommonStyle_drawControl(XStyle* self, int ce,
                                      const XStyleOption* option,
                                      XPainter* painter,
                                      const XWidget* widget)
{
    switch (ce) {
    case XStyleCE_PushButton:
    case XStyleCE_PushButtonBevel:
        xcs_drawPushButton(self, option, painter, widget);
        break;
    case XStyleCE_CheckBox:
        xcs_drawCheckable(self, XStyleCE_CheckBox, option, painter);
        break;
    case XStyleCE_RadioButton:
        xcs_drawCheckable(self, XStyleCE_RadioButton, option, painter);
        break;
    case XStyleCE_ProgressBar:
        xcs_drawProgressBar(self, option, painter, widget);
        break;
    case XStyleCE_ProgressBarGroove:
        xcs_drawProgressGroove(self, option, painter);
        break;
    case XStyleCE_ProgressBarContents:
        xcs_drawProgressContents(self, option, painter);
        break;
    case XStyleCE_ProgressBarLabel:
        xcs_drawProgressBarLabel(self, option, painter);
        break;
    case XStyleCE_TabBarTabShape:
        /* 页签**不做** hover 高亮（2026-11-17 §B8 核对结论）：Qt 6.8 的两层
         * 实现都只判 `State_Selected`，没有 State_MouseOver 分支——
         *  · QCommonStyle::drawControl CE_TabBarTabShape：
         *    styles/qcommonstyle.cpp:1847-1851
         *    `bool selected = tab->state & State_Selected;`；
         *  · QFusionStyle::drawControl（:872 起）**同样覆盖**该元素：
         *    styles/qfusionstyle.cpp:1661 `case CE_TabBarTabShape:`，
         *    :1668 `bool selected = tab->state & State_Selected;`，
         *    该 case 到 :1759 结束（:1760 `#endif //QT_CONFIG(tabbar)`）
         *    通篇无 State_MouseOver。
         * ⇒ 页签没有 hover 分支可对齐（结论与「Fusion 不实现页签」的旧说法
         * 不同：Fusion 实现了形状，只是也没做悬停）。
         * XTabBar 仍会下发 MouseOver 位（供样式表 :hover 伪状态消费），
         * 本函数的形状绘制按 Qt 忽略它。 */
        xcs_drawTabShape(self, option, painter);
        break;
    case XStyleCE_TabBarTabLabel:
        xcs_drawTabLabel(self, option, painter, widget);
        break;
    case XStyleCE_MenuBarItem:
        xcs_drawMenuBarItem(self, option, painter, widget);
        break;
    case XStyleCE_MenuItem:
        xcs_drawMenuItem(self, option, painter, widget);
        break;
    case XStyleCE_DockWidgetTitle:
        xcs_drawDockTitle(self, option, painter, widget);
        break;
    case XStyleCE_Splitter:
        xcs_drawSplitter(self, option, painter, widget);
        break;
    case XStyleCE_SizeGrip:
        xcs_drawSizeGrip(self, option, painter, widget);
        break;
    case XStyleCE_RubberBand:
        xcs_drawRubberBand(self, option, painter, widget);
        break;
    case XStyleCE_ToolBoxTab:
        xcs_drawToolBoxTab(self, option, painter, widget);
        break;
    case XStyleCE_HeaderSection:
        xcs_drawHeaderSection(self, option, painter, widget);
        break;
    case XStyleCE_HeaderLabel:
        xcs_drawHeaderLabel(self, option, painter, widget);
        break;
    case XStyleCE_Header:
        xcs_drawHeader(self, option, painter, widget);
        break;
    case XStyleCE_ToolBar:
        xcs_drawToolBar(self, option, painter, widget);
        break;
    case XStyleCE_ItemViewItem:
        xcs_drawItemViewItem(self, option, painter, widget);
        break;
    case XStyleCE_ComboBoxLabel:
        xcs_drawComboBoxLabel(self, option, painter);
        break;
    case XStyleCE_MenuBarEmptyArea:
    case XStyleCE_HeaderEmptyArea:
    case XStyleCE_ScrollBarAddLine:
    case XStyleCE_ScrollBarSubLine:
    case XStyleCE_ScrollBarAddPage:
    case XStyleCE_ScrollBarSubPage:
    case XStyleCE_ScrollBarSlider:
    case XStyleCE_ScrollBarFirst:
    case XStyleCE_ScrollBarLast:
        /* 对标 Qt：QCommonStyle::drawControl 不处理 CE_ScrollBar* 与
         * 空区元素，滚动条经 CC_ScrollBar 复杂控件绘制；此处显式
         * 列出以覆盖计划清单，保持与 Qt 一致的空操作。 */
        break;
    default:
        break;
    }
}

static int VXCommonStyle_pixelMetric(XStyle* self, int pm,
                                     const XStyleOption* option)
{
    (void)self;
    /* 像素度量基准值统一经 XStyle_dpiScaled 接线（对标 QStyleHelper::
     * dpiScaled 切入点）：乘数 = scaleDpi/96，scaleDpi = (dpr>1 ?
     * 逻辑DPI : 96)（守卫）——当前桌面（dpr=1）与安卓（logicalDpi=96）
     * 乘数恒 1.0，逐位等于原写死值；几何物理放大由 present 链承担，
     * 此处只乘 logicalDpi 不乘 dpr。零值/委托父类调用/语义哨兵不包裹
     * （零值缩放无意义；委托与计算值经被调 metric 自动跟随）。 */
    switch (pm) {
    case XStylePM_ButtonMargin:
        return XStyle_dpiScaled(6, option);
    case XStylePM_DockWidgetTitleBarButtonMargin:
        return XStyle_dpiScaled(2, option);
    case XStylePM_ButtonDefaultIndicator:
        return 0;
    case XStylePM_MenuButtonIndicator:
        return XStyle_dpiScaled(12, option);
    case XStylePM_ButtonShiftHorizontal:
    case XStylePM_ButtonShiftVertical:
    case XStylePM_DefaultFrameWidth:
        return XStyle_dpiScaled(2, option);
    case XStylePM_ComboBoxFrameWidth:
    case XStylePM_SpinBoxFrameWidth:
    case XStylePM_MenuPanelWidth:
    case XStylePM_TabBarBaseOverlap:
    case XStylePM_TabBarBaseHeight:
        return XStyle_pixelMetric_base((XStyle*)self, XStylePM_DefaultFrameWidth,
                                  option);
    case XStylePM_ScrollBarExtent:
        return XStyle_dpiScaled(16, option);
    case XStylePM_ScrollBarSliderMin:
        return XStyle_dpiScaled(9, option);
    case XStylePM_SliderThickness:
        return XStyle_dpiScaled(16, option);
    case XStylePM_SliderLength:
        return XStyle_dpiScaled(16, option);
    case XStylePM_DockWidgetSeparatorExtent:
        return XStyle_dpiScaled(6, option);
    case XStylePM_DockWidgetHandleExtent:
        return XStyle_dpiScaled(8, option);
    case XStylePM_DockWidgetFrameWidth:
        return XStyle_dpiScaled(1, option);
    case XStylePM_DockWidgetTitleMargin:
        return 0;
    case XStylePM_SpinBoxSliderHeight:
    case XStylePM_MenuBarPanelWidth:
        return XStyle_dpiScaled(2, option);
    case XStylePM_MenuBarItemSpacing:
        return 0;
    case XStylePM_ToolBarFrameWidth:
        return XStyle_dpiScaled(1, option);
    case XStylePM_ToolBarItemMargin:
        return 0;
    case XStylePM_ToolBarItemSpacing:
        return XStyle_dpiScaled(4, option);
    case XStylePM_ToolBarHandleExtent:
        return XStyle_dpiScaled(8, option);
    case XStylePM_ToolBarSeparatorExtent:
        return XStyle_dpiScaled(6, option);
    case XStylePM_ToolBarExtensionExtent:
        return XStyle_dpiScaled(12, option);
    case XStylePM_TabBarTabOverlap:
        return XStyle_dpiScaled(3, option);
    case XStylePM_TabBarTabHSpace:
        return XStyle_dpiScaled(24, option);
    case XStylePM_TabBarTabShiftHorizontal:
        return 0;
    case XStylePM_TabBarTabShiftVertical:
        return XStyle_dpiScaled(2, option);
    case XStylePM_TabBarTabVSpace:
        /* RoundedNorth/South/West/East=8；TriangularWest/East=3；其余 2。 */
        if (option &&
            (option->m_tabPosition == 0 || option->m_tabPosition == 1))
            return XStyle_dpiScaled(8, option);
        if (option && option->m_tabPosition >= 2)
            return XStyle_dpiScaled(3, option);
        return XStyle_dpiScaled(2, option);
    case XStylePM_ProgressBarChunkWidth:
        return XStyle_dpiScaled(9, option);
    case XStylePM_IndicatorWidth:
        return XStyle_dpiScaled(13, option);
    case XStylePM_IndicatorHeight:
        return XStyle_dpiScaled(13, option);
    case XStylePM_ExclusiveIndicatorWidth:
        return XStyle_dpiScaled(12, option);
    case XStylePM_ExclusiveIndicatorHeight:
        return XStyle_dpiScaled(12, option);
    case XStylePM_MenuTearoffHeight:
        return XStyle_dpiScaled(10, option);
    case XStylePM_MenuScrollerHeight:
        return XStyle_dpiScaled(10, option);
    case XStylePM_MenuDesktopFrameWidth:
    case XStylePM_MenuHMargin:
    case XStylePM_MenuVMargin:
        return 0;
    case XStylePM_HeaderMargin:
        return XStyle_dpiScaled(4, option);
    case XStylePM_HeaderMarkSize:
        return XStyle_dpiScaled(16, option);
    case XStylePM_HeaderGripMargin:
        return XStyle_dpiScaled(4, option);
    case XStylePM_HeaderDefaultSectionSizeHorizontal:
        return XStyle_dpiScaled(100, option);
    case XStylePM_HeaderDefaultSectionSizeVertical:
        return XStyle_dpiScaled(30, option);
    case XStylePM_TabBarScrollButtonWidth:
        return XStyle_dpiScaled(16, option);
    case XStylePM_ToolBarIconSize:
        return XStyle_dpiScaled(24, option);
    case XStylePM_ButtonIconSize:
    case XStylePM_SmallIconSize:
        return XStyle_dpiScaled(16, option);
    case XStylePM_LargeIconSize:
        return XStyle_dpiScaled(32, option);
    case XStylePM_LineEditIconSize:
        return XStyle_dpiScaled(16, option);
    case XStylePM_LineEditIconMargin:
        return XStyle_dpiScaled(4, option);
    case XStylePM_ToolTipLabelFrameWidth:
        return XStyle_dpiScaled(1, option);
    case XStylePM_CheckBoxLabelSpacing:
    case XStylePM_RadioButtonLabelSpacing:
        return XStyle_dpiScaled(6, option);
    case XStylePM_SizeGripSize:
        return XStyle_dpiScaled(13, option);
    case XStylePM_MessageBoxIconSize:
        return XStyle_dpiScaled(32, option);
    case XStylePM_TabBarIconSize:
        return XStyle_dpiScaled(16, option);
    case XStylePM_TextCursorWidth:
        return XStyle_dpiScaled(1, option);
    case XStylePM_TabBar_ScrollButtonOverlap:
        return XStyle_dpiScaled(1, option);
    case XStylePM_TabCloseIndicatorWidth:
    case XStylePM_TabCloseIndicatorHeight:
        return XStyle_dpiScaled(16, option);
    case XStylePM_ScrollView_ScrollBarSpacing:
        return 2 * XStyle_pixelMetric_base((XStyle*)self,
                                      XStylePM_DefaultFrameWidth, option);
    case XStylePM_ScrollView_ScrollBarOverlap:
        return 0;
    case XStylePM_SubMenuOverlap:
        return -XStyle_pixelMetric_base((XStyle*)self, XStylePM_MenuPanelWidth,
                                   option);
    case XStylePM_TreeViewIndentation:
        return XStyle_dpiScaled(20, option);
    case XStylePM_TitleBarHeight:
        /* 触屏目标观感：对齐旧 demo 自绘系统标题栏（28px 条+大钮），
           16-19px 级小钮在电阻屏上难以辨认（昆仑通态真机用户指正）。 */
        return XStyle_dpiScaled(28, option);
    case XStylePM_TitleBarButtonSize:
        return XStyle_dpiScaled(24, option);
    case XStylePM_TitleBarButtonIconSize:
        return XStyle_dpiScaled(22, option);
    case XStylePM_LayoutLeftMargin:
    case XStylePM_LayoutTopMargin:
    case XStylePM_LayoutRightMargin:
    case XStylePM_LayoutBottomMargin:
        return XStyle_dpiScaled(
            (option && (option->m_state & XStyleState_Window)) ? 11 : 9,
            option);
    case XStylePM_LayoutHorizontalSpacing:
    case XStylePM_LayoutVerticalSpacing:
        return XStyle_dpiScaled(6, option);
    case XStylePM_FocusFrameVMargin:
    case XStylePM_FocusFrameHMargin:
        return XStyle_dpiScaled(2, option);
    case XStylePM_MdiSubWindowFrameWidth:
        return XStyle_dpiScaled(4, option);
    case XStylePM_MdiSubWindowMinimizedWidth:
        return XStyle_dpiScaled(196, option);
    case XStylePM_MaximumDragDistance:
        return XStyle_dpiScaled(60, option);
    case XStylePM_ListViewIconSize:
    case XStylePM_IconViewIconSize:
        return XStyle_dpiScaled(24, option);
    case XStylePM_SliderControlThickness:
    case XStylePM_SliderTickmarkOffset:
    case XStylePM_SliderSpaceAvailable:
        return 0;
    case XStylePM_SplitterWidth:
        return 0; /* QCommonStyle 无定义；XWindowsStyle 覆盖为 4。 */
    default:
        return 0;
    }
}

/* ==================== 尺寸计算（对标 QCommonStyle::sizeFromContents） ==================== */

static XSize VXCommonStyle_sizeFromContents(XStyle* self, int ct,
                                            const XStyleOption* option,
                                            XSize contentSize)
{
    XSize size;
    (void)self;
    size = contentSize;
    switch (ct) {
    case XStyleCT_PushButton:
        if (option) {
            int width = contentSize.width;
            int height = contentSize.height;
            int buttonMargin = XStyle_pixelMetric_base((XStyle*)self,
                                                  XStylePM_ButtonMargin,
                                                  option);
            int defaultFrameWidth = XStyle_pixelMetric_base(
                (XStyle*)self, XStylePM_DefaultFrameWidth, option) * 2;
            width += buttonMargin + defaultFrameWidth;
            height += buttonMargin + defaultFrameWidth;
            if (option->m_checkable) { /* 复用 m_checkable 传
                                            AutoDefaultButton 特性。 */
                int buttonIndicator = XStyle_pixelMetric_base(
                    (XStyle*)self, XStylePM_ButtonDefaultIndicator,
                    option) * 2;
                width += buttonIndicator;
                height += buttonIndicator;
            }
            XSize_init(&size, width, height);
        }
        break;
    case XStyleCT_RadioButton:
    case XStyleCT_CheckBox:
        if (option) {
            bool isRadio = (ct == XStyleCT_RadioButton);
            int width = XStyle_pixelMetric_base(
                (XStyle*)self,
                isRadio ? XStylePM_ExclusiveIndicatorWidth
                        : XStylePM_IndicatorWidth, option);
            int height = XStyle_pixelMetric_base(
                (XStyle*)self,
                isRadio ? XStylePM_ExclusiveIndicatorHeight
                        : XStylePM_IndicatorHeight, option);
            int margins = 0;
            if (option->m_text && option->m_text[0]) {
                margins = 4 + XStyle_pixelMetric_base(
                    (XStyle*)self,
                    isRadio ? XStylePM_RadioButtonLabelSpacing
                            : XStylePM_CheckBoxLabelSpacing, option);
            }
            size.width += width + margins;
            size.height += 4;
            if (size.height < height) size.height = height;
        }
        break;
    case XStyleCT_ToolButton:
        size.width += 6;
        size.height += 5;
        break;
    case XStyleCT_ComboBox:
        if (option) {
            int frameWidth = option->m_spinFrame
                ? XStyle_pixelMetric_base((XStyle*)self,
                                     XStylePM_ComboBoxFrameWidth,
                                     option) * 2 : 0;
            int textMargins = 2 * (XStyle_pixelMetric_base(
                (XStyle*)self, XStylePM_FocusFrameHMargin, option) + 1);
            int other = 23 > 2 * textMargins + XStyle_pixelMetric_base(
                (XStyle*)self, XStylePM_ScrollBarExtent, option)
                ? 23 : 2 * textMargins + XStyle_pixelMetric_base(
                (XStyle*)self, XStylePM_ScrollBarExtent, option);
            size.width += frameWidth + other;
            size.height += frameWidth;
        }
        break;
    case XStyleCT_HeaderSection:
        if (option) {
            int margin = XStyle_pixelMetric_base((XStyle*)self,
                                            XStylePM_HeaderMargin, option);
            int iconSize = option->m_icon
                ? XStyle_pixelMetric_base((XStyle*)self, XStylePM_SmallIconSize,
                                     option) : 0;
            int textW = 0;       /* §B3 2026-11-15：按 UTF-8 码点数 × 真实
                                  * 平均字宽，CJK 计 2 单位（对齐 Qt
                                  * QCommonStyle CT_HeaderSection 的
                                  * fontMetrics.size(0, text)，qcommonstyle.cpp:
                                  * 4988-5004）；旧口径 XStrlen(字节数)*8 对
                                  * 多字节中文严重高估（3 字节记 24px、实际
                                  * 约 13px）。码点计数只读字符串、不引第三
                                  * 方组件。 */
            if (option->m_text && option->m_text[0]) {
                const unsigned char* p =
                    (const unsigned char*)option->m_text;
                int acw = option->m_fontMetrics.m_averageCharWidth;
                int cw = acw > 0 ? acw : 8;   /* 指标缺省回落旧近似基。 */
                int units = 0;     /* 当前行码点单位（CJK 计 2）。 */
                int maxUnits = 0;  /* 最宽行单位数。 */
                while (*p) {
                    unsigned int ch = *p;
                    int adv;
                    if (ch == 0x0A) {
                        /* [L5071 2026-12-01] 对齐 Qt：QFontMetrics::size
                         * (TextFlags=0) 把 \n 当换行（qfontmetrics.cpp:744/
                         * :791 文档明写 Newline characters are processed
                         * as linebreaks）⇒ 宽 = 最大行宽，不是全串累加
                         * （旧口径 \n 计 1 单位、两行相加 ⇒ 含 \n 的表头
                         * 比 Qt 显著偏宽；安全：最大行宽 ≥ 自家绘制层
                         * XPainter 的首行宽，不引入裁字）。height 侧维持
                         * 单行行高口径（X 绘制层遇 \n 即停，只画首行，
                         * XPainter.c:16348-16349/:16427）。 */
                        if (units > maxUnits) maxUnits = units;
                        units = 0;
                        p += 1;
                        continue;
                    }
                    if (ch < 0x80) { p += 1; adv = 1; }
                    else if ((ch & 0xE0) == 0xC0) { p += 2; adv = 2; }
                    else if ((ch & 0xF0) == 0xE0) { p += 3; adv = 2; }
                    else if ((ch & 0xF8) == 0xF0) { p += 4; adv = 2; }
                    else { p += 1; adv = 1; }
                    units += adv;
                }
                if (units > maxUnits) maxUnits = units;
                textW = maxUnits * cw;
            }
            int textH = option->m_fontMetrics.m_height > 0
                ? option->m_fontMetrics.m_height : 14;
            size.height = margin +
                (iconSize > textH ? iconSize : textH) + margin;
            size.width = (option->m_icon ? margin : 0) + iconSize +
                (option->m_text ? margin : 0) + textW + margin;
            /* 排序指示器（Qt qcommonstyle.cpp:5002-5004：横向时宽 +段高
             * +margin）。m_sortIndicator 在派生 XStyleOptionHeader 中，
             * **必须先判 m_optionType 再回读**（与本文件 xcs_headerElideMode
             * 的 :3062-3072 同一先例）——CT_HeaderSection 是公开样式入口
             * （XStyle.h:199），调用方传基类 XStyleOption 时其 sizeof 远小于
             * XStyleOptionHeader，盲转型即越界读。 */
            if (option->m_optionType == XStyleOptionType_Header &&
                ((const XStyleOptionHeader*)option)->m_sortIndicator !=
                    (int)XStyleOptionHeaderSortIndicator_None)
                size.width += textH + margin;
        }
        break;
    case XStyleCT_TabWidget:
        size.width += 4;
        size.height += 4;
        break;
    case XStyleCT_LineEdit:
        if (option) {
            int lw = option->m_spinFrame ? 1 : 0;
            size.width += 2 * lw;
            size.height += 2 * lw;
        }
        break;
    case XStyleCT_GroupBox:
        if (option && !option->m_flat)
            size.width += 16;
        break;
    case XStyleCT_SizeGrip:
        /* 对标 QFusionStyle::sizeFromContents 的 CT_SizeGrip 分支
         * （qfusionstyle.cpp:3090-3092：`newSize += QSize(4, 4)`）。
         * QSizeGrip::sizeHint 以 QSize(13,13) 起算
         * （qsizegrip.cpp:199-204）⇒ 13+4 = 17x17。本机 Qt 6.8.3
         * offscreen 实测：QCommonStyle/Windows=13x13、QFusionStyle=17x17。
         *
         * X 侧把该分支放在共享的 Common 实现里而不是单独重载
         * XFusionStyle：XFusionStyle 不重载 sizeFromContents（继承本
         * 函数），且本项目缺省样式是 XCommonStyle（XStyle_defaultStyle
         * 懒建 XCommonStyle），用户 2026-11-11 定案「XSizeGrip 缺省
         * sizeHint = 17x17」。代价是 XCommonStyle 与 Qt QCommonStyle
         * （无此分支 ⇒ 13x13）在 CT_SizeGrip 上不再逐值一致，属有意
         * 偏离；该 CT 的消费点只有 XSizeGrip 一处（xsg_sizeHintOf）。 */
        size.width += 4;
        size.height += 4;
        break;
    case XStyleCT_SpinBox:
        if (option) {
            int frameWidth = option->m_spinFrame
                ? XStyle_pixelMetric_base((XStyle*)self,
                                     XStylePM_SpinBoxFrameWidth, option) : 0;
            size.width += 2 * frameWidth;
            size.height += 2 * frameWidth;
            if (option->m_spinSymbols != 2) { /* NoButtons=2。 */
                int h = size.height / 2 - frameWidth;
                if (h < 8) h = 8;
                int bw = 16;
                int maxbw = h * 8 / 5;
                if (maxbw > size.width / 3) maxbw = size.width / 3;
                if (bw > maxbw) bw = maxbw;
                if (bw < 16) bw = 16;
                size.width += bw;
            }
        }
        break;
    case XStyleCT_ScrollBar:
    case XStyleCT_MenuBar:
    case XStyleCT_Menu:
    case XStyleCT_MenuBarItem:
    case XStyleCT_Slider:
    case XStyleCT_ProgressBar:
    case XStyleCT_TabBarTab:
    default:
        break;
    }
    return size;
}

/* ==================== 样式提示（对标 QCommonStyle::styleHint 子集） ==================== */

static int VXCommonStyle_styleHint(XStyle* self, int sh,
                                   const XStyleOption* opt,
                                   const XWidget* widget)
{
    (void)self;
    switch (sh) {
    case XStyleSH_Menu_KeyboardSearch:
        return 0;
    case XStyleSH_Slider_AbsoluteSetButtons:
        /* Qt QCommonStyle 该 hint = Qt::MiddleButton（qcommonstyle.cpp:5092-5094），
         * 数值 0x4（qnamespace.h MiddleButton=4）。**旧值 0x10 是
         * Qt::ForwardButton** ⇒ XSlider 按 hint 分派按键语义时（P0-19）
         * 中键永远匹配不上、前进键反被当绝对定位。 */
        return XMouseButton_MiddleButton;
    case XStyleSH_Slider_PageSetButtons:
        return XMouseButton_LeftButton; /* Qt::LeftButton（qcommonstyle.cpp:5095-5097）。 */
    case XStyleSH_ScrollBar_ContextMenu:
        return 1;
    case XStyleSH_ScrollBar_MiddleClickAbsolutePosition:
    case XStyleSH_ScrollBar_ScrollWhenPointerLeavesControl:
    case XStyleSH_ScrollBar_LeftClickAbsolutePosition:
        /* Qt QCommonStyle 三枚滚动条点击/驻留提示全 false（B8 终裁
         * 2026-11-15：中键=非绝对定位 ⇒ QScrollBar::mousePressEvent
         * 首段守卫整体 return，中键点击被忽略）——qcommonstyle.cpp:5441
         * /:5442/:5464 归入同一 case 组，组尾 `ret = false`（:5475）。
         * Fusion 只覆盖 MiddleClickAbsolutePosition=1（qfusionstyle.cpp，
         * 本机 Qt 6.8.0 offscreen 探针实测：QCommonStyle 三枚全 0，
         * Fusion mid=1 且中键点轨道 value 跳 50）。 */
        return 0;
    case XStyleSH_GroupBox_TextLabelVerticalAlignment:
        return XAlignment_VCenter;
    case XStyleSH_GroupBox_TextLabelColor:
        if (opt) {
            XColor c = XPalette_color((XPalette*)&opt->m_palette,
                                      XPaletteColorGroup_Current,
                                      XPaletteColorRole_Text);
            return (int)XColor_rgba(&c);
        }
        return 0;
    case XStyleSH_ListViewExpand_SelectMouseType:
    case XStyleSH_TabBar_SelectMouseType:
        return 0; /* QEvent::MouseButtonPress=0。 */
    case XStyleSH_TabBar_Alignment:
        return XAlignment_Left;
    case XStyleSH_Header_ArrowAlignment:
        return XAlignment_Right | XAlignment_VCenter;
    case XStyleSH_TitleBar_AutoRaise:
        return 0;
    case XStyleSH_Menu_SubMenuPopupDelay:
        return 256;
    case XStyleSH_Menu_SloppySubMenus:
        return 1;
    case XStyleSH_Menu_SubMenuUniDirection:
        return 0;
    case XStyleSH_Menu_SubMenuUniDirectionFailCount:
        return 1;
    case XStyleSH_Menu_SubMenuSloppySelectOtherActions:
        return 1;
    case XStyleSH_Menu_SubMenuSloppyCloseTimeout:
        return 1000;
    case XStyleSH_Menu_SubMenuResetWhenReenteringParent:
        return 0;
    case XStyleSH_Menu_SubMenuDontStartSloppyOnLeave:
        return 0;
    case XStyleSH_ProgressDialog_TextLabelAlignment:
        return XAlignment_Center;
    case XStyleSH_BlinkCursorWhenTextSelected:
        return 1;
    case XStyleSH_Table_GridLineColor:
        if (opt) {
            XColor c = XPalette_color((XPalette*)&opt->m_palette,
                                      XPaletteColorGroup_Current,
                                      XPaletteColorRole_Mid);
            return (int)XColor_rgba(&c);
        }
        return -1;
    case XStyleSH_LineEdit_PasswordCharacter:
        return 0x25CF; /* U+25CF ●（对标平台默认）。 */
    case XStyleSH_LineEdit_PasswordMaskDelay:
        return 1000;
    case XStyleSH_ToolBox_SelectedPageTitleBold:
        return 1;
    case XStyleSH_UnderlineShortcut:
        return 0;
    case XStyleSH_SpinBox_ClickAutoRepeatRate:
        return 150;
    case XStyleSH_SpinBox_ClickAutoRepeatThreshold:
        return 500;
    case XStyleSH_ToolTipLabel_Opacity:
        return 255;
    case XStyleSH_SpinControls_DisableOnBounds:
        return 1;
    case XStyleSH_Dial_BackgroundRole:
        return XPaletteColorRole_Window;
    case XStyleSH_ComboBox_LayoutDirection:
        return opt ? opt->m_direction : 0;
    case XStyleSH_ItemView_ShowDecorationSelected:
        (void)widget;
        return 0;
    case XStyleSH_ItemView_ActivateItemOnSingleClick:
        return 0;
    case XStyleSH_ItemView_ScrollMode:
        /* Qt QCommonStyle 缺省 ScrollPerItem（qcommonstyle.cpp:5414-5416，
         * 数值 0 == XAbstractItemViewScrollMode_ScrollPerItem，枚举首元
         * XAbstractItemView.h）。〔L4596〕此前全仓对该 hint 只有枚举定义
         * （XStyleOption.h:541）而无任何 case/消费方 ⇒ 视图 reset 只能
         * 写死缺省；本 case 落地后 XAbstractItemView 的
         * reset{Vertical,Horizontal}ScrollMode 经样式取缺省（Qt 构造
         * 缺省同源 qabstractitemview.cpp:119-120）。未实现该 hint 的
         * 样式经本 switch default 与 XStyle_styleHint_base（XStyle.c
         * 无实现回 0）同样得 0 == ScrollPerItem ⇒ 零回归垫。 */
        return 0; /* ScrollPerItem。 */
    case XStyleSH_ScrollBar_RollBetweenButtons:
        return 0;
    case XStyleSH_Menu_SelectionWrap:
        return 0;
    case XStyleSH_TabWidget_DefaultTabPosition:
        return 0; /* QTabWidget::North=0。 */
    case XStyleSH_ToolBar_Movable:
        return 1;
    case XStyleSH_ComboBox_UseNativePopup:
        return 0;
    case XStyleSH_TabBar_ChangeCurrentDelay:
        return 0;
    case XStyleSH_Widget_Animate:
        return 0;
    case XStyleSH_Splitter_OpaqueResize:
        return 1;
    case XStyleSH_Widget_Animation_Duration:
        return 250;
    case XStyleSH_ComboBox_AllowWheelScrolling:
        return 1;
    case XStyleSH_SpinBox_ButtonsInsideFrame:
        return 1;
    case XStyleSH_SpinBox_StepModifier:
        return 0; /* Qt::ControlModifier=0x04000000 于 Qt6 为 0x02000000；
                     简化记录为 0。 */
    case XStyleSH_TabBar_AllowWheelScrolling:
        return 0;
    case XStyleSH_Table_AlwaysDrawLeftTopGridLines:
        return 0;
    case XStyleSH_SpinBox_SelectOnStep:
        return 1;
    case XStyleSH_DialogButtonBox_ButtonsHaveIcons:
        return 0;
    case XStyleSH_Menu_SupportsSections:
        return 0;
    case XStyleSH_ToolTip_WakeUpDelay:
        return 0;
    case XStyleSH_ToolTip_FallAsleepDelay:
        return 0;
    case XStyleSH_ScrollBar_Transient:
        return 0;
    default:
        return 0;
    }
}

/* ==================== 子元素矩形（对标 QCommonStyle::subElementRect 子集） ==================== */

static XRect VXCommonStyle_subElementRect(XStyle* self, int sr,
                                          const XStyleOption* opt,
                                          const XWidget* widget)
{
    XRect r;
    XRect_init(&r, 0, 0, 0, 0);
    (void)widget;
    if (!opt) return r;
    switch (sr) {
    case XStyleSE_PushButtonContents: {
        int dx1 = XStyle_pixelMetric_base((XStyle*)self,
                                     XStylePM_DefaultFrameWidth, opt);
        if (opt->m_checkable) /* AutoDefaultButton 特性复用。 */
            dx1 += XStyle_pixelMetric_base((XStyle*)self,
                                      XStylePM_ButtonDefaultIndicator, opt);
        XRect_init(&r, opt->m_rect.x + dx1, opt->m_rect.y + dx1,
                   opt->m_rect.width - dx1 * 2,
                   opt->m_rect.height - dx1 * 2);
        r = XStyle_visualRect(opt->m_direction, &opt->m_rect, &r);
        break;
    }
    case XStyleSE_PushButtonFocusRect: {
        int dbw1 = 0;
        if (opt->m_checkable)
            dbw1 = XStyle_pixelMetric_base((XStyle*)self,
                                      XStylePM_ButtonDefaultIndicator, opt);
        int dfw1 = XStyle_pixelMetric_base((XStyle*)self,
                                      XStylePM_DefaultFrameWidth, opt) + 1;
        XRect_init(&r, opt->m_rect.x + dfw1 + dbw1,
                   opt->m_rect.y + dfw1 + dbw1,
                   opt->m_rect.width - dfw1 * 2 - dbw1 * 2,
                   opt->m_rect.height - dfw1 * 2 - dbw1 * 2);
        r = XStyle_visualRect(opt->m_direction, &opt->m_rect, &r);
        break;
    }
    case XStyleSE_PushButtonBevel:
        r = opt->m_rect;
        r = XStyle_visualRect(opt->m_direction, &opt->m_rect, &r);
        break;
    case XStyleSE_CheckBoxIndicator: {
        int h = XStyle_pixelMetric_base((XStyle*)self, XStylePM_IndicatorHeight,
                                   opt);
        XRect_init(&r, opt->m_rect.x,
                   opt->m_rect.y + (opt->m_rect.height - h) / 2,
                   XStyle_pixelMetric_base((XStyle*)self, XStylePM_IndicatorWidth,
                                      opt), h);
        r = XStyle_visualRect(opt->m_direction, &opt->m_rect, &r);
        break;
    }
    case XStyleSE_CheckBoxContents: {
        XRect ir = VXCommonStyle_subElementRect(
            self, XStyleSE_CheckBoxIndicator, opt, widget);
        int spacing = XStyle_pixelMetric_base((XStyle*)self,
                                         XStylePM_CheckBoxLabelSpacing, opt);
        XRect_init(&r, ir.x + ir.width + spacing, opt->m_rect.y,
                   opt->m_rect.width - ir.width - spacing,
                   opt->m_rect.height);
        r = XStyle_visualRect(opt->m_direction, &opt->m_rect, &r);
        break;
    }
    case XStyleSE_CheckBoxFocusRect: {
        XRect cr = VXCommonStyle_subElementRect(
            self, XStyleSE_CheckBoxContents, opt, widget);
        int tw = opt->m_text ? (int)XStrlen(opt->m_text) * 8 : 0;
        if (tw <= 0) {
            r = VXCommonStyle_subElementRect(
                self, XStyleSE_CheckBoxIndicator, opt, widget);
            r = XRect_adjusted(&r, 1, 1, -1, -1);
            break;
        }
        XRect_init(&r, cr.x - 3, cr.y - 2,
                   (tw > cr.width ? cr.width : tw) + 6,
                   cr.height + 4);
        r = XRect_intersected(&r, &opt->m_rect);
        r = XStyle_visualRect(opt->m_direction, &opt->m_rect, &r);
        break;
    }
    case XStyleSE_CheckBoxClickRect: {
        XRect f = VXCommonStyle_subElementRect(
            self, XStyleSE_CheckBoxFocusRect, opt, widget);
        XRect i = VXCommonStyle_subElementRect(
            self, XStyleSE_CheckBoxIndicator, opt, widget);
        r = XRect_united(&f, &i);
        break;
    }
    case XStyleSE_RadioButtonIndicator: {
        int h = XStyle_pixelMetric_base((XStyle*)self,
                                   XStylePM_ExclusiveIndicatorHeight, opt);
        XRect_init(&r, opt->m_rect.x,
                   opt->m_rect.y + (opt->m_rect.height - h) / 2,
                   XStyle_pixelMetric_base((XStyle*)self,
                                      XStylePM_ExclusiveIndicatorWidth,
                                      opt), h);
        r = XStyle_visualRect(opt->m_direction, &opt->m_rect, &r);
        break;
    }
    case XStyleSE_RadioButtonContents: {
        XRect ir = VXCommonStyle_subElementRect(
            self, XStyleSE_RadioButtonIndicator, opt, widget);
        int spacing = XStyle_pixelMetric_base((XStyle*)self,
                                         XStylePM_RadioButtonLabelSpacing,
                                         opt);
        XRect_init(&r, ir.x + ir.width + spacing, opt->m_rect.y,
                   opt->m_rect.width - ir.width - spacing,
                   opt->m_rect.height);
        r = XStyle_visualRect(opt->m_direction, &opt->m_rect, &r);
        break;
    }
    case XStyleSE_RadioButtonFocusRect: {
        XRect cr = VXCommonStyle_subElementRect(
            self, XStyleSE_RadioButtonContents, opt, widget);
        int tw = opt->m_text ? (int)XStrlen(opt->m_text) * 8 : 0;
        if (tw <= 0) {
            r = VXCommonStyle_subElementRect(
                self, XStyleSE_RadioButtonIndicator, opt, widget);
            r = XRect_adjusted(&r, 1, 1, -1, -1);
            break;
        }
        XRect_init(&r, cr.x - 3, cr.y - 2,
                   (tw > cr.width ? cr.width : tw) + 6,
                   cr.height + 4);
        r = XRect_intersected(&r, &opt->m_rect);
        r = XStyle_visualRect(opt->m_direction, &opt->m_rect, &r);
        break;
    }
    case XStyleSE_RadioButtonClickRect: {
        XRect f = VXCommonStyle_subElementRect(
            self, XStyleSE_RadioButtonFocusRect, opt, widget);
        XRect i = VXCommonStyle_subElementRect(
            self, XStyleSE_RadioButtonIndicator, opt, widget);
        r = XRect_united(&f, &i);
        break;
    }
    case XStyleSE_ComboBoxFocusRect: {
        int margin = opt->m_spinFrame ? 3 : 0;
        XRect_init(&r, opt->m_rect.x + margin, opt->m_rect.y + margin,
                   opt->m_rect.width - 2 * margin - 16,
                   opt->m_rect.height - 2 * margin);
        r = XStyle_visualRect(opt->m_direction, &opt->m_rect, &r);
        break;
    }
    case XStyleSE_SliderFocusRect: {
        XRect_init(&r, opt->m_rect.x, opt->m_rect.y,
                   opt->m_rect.width, opt->m_rect.height);
        r = XRect_intersected(&r, &opt->m_rect);
        r = XStyle_visualRect(opt->m_direction, &opt->m_rect, &r);
        break;
    }
    case XStyleSE_ProgressBarGroove:
    case XStyleSE_ProgressBarContents:
    case XStyleSE_ProgressBarLabel: {
        int textw = 0;
        bool vertical = !(opt->m_state & XStyleState_Horizontal);
        if (!vertical && opt->m_progressTextVisible && opt->m_text)
            textw = ((int)XStrlen(opt->m_text) > 4
                     ? (int)XStrlen(opt->m_text) : 4) * 8 + 6;
        if (sr == XStyleSE_ProgressBarLabel) {
            if (textw > 0)
                XRect_init(&r, opt->m_rect.x + opt->m_rect.width - textw,
                           opt->m_rect.y, textw, opt->m_rect.height);
            else
                r = opt->m_rect;
        } else {
            if (textw > 0)
                XRect_init(&r, opt->m_rect.x, opt->m_rect.y,
                           opt->m_rect.width - textw, opt->m_rect.height);
            else
                r = opt->m_rect;
        }
        r = XStyle_visualRect(opt->m_direction, &opt->m_rect, &r);
        break;
    }
    case XStyleSE_HeaderLabel: {
        int margin = XStyle_pixelMetric_base((XStyle*)self, XStylePM_HeaderMargin,
                                        opt);
        XRect_init(&r, opt->m_rect.x + margin, opt->m_rect.y + margin,
                   opt->m_rect.width - margin * 2,
                   opt->m_rect.height - margin * 2);
        r = XStyle_visualRect(opt->m_direction, &opt->m_rect, &r);
        break;
    }
    case XStyleSE_HeaderArrow: {
        int h = opt->m_rect.height;
        int w = opt->m_rect.width;
        int margin = XStyle_pixelMetric_base((XStyle*)self, XStylePM_HeaderMargin,
                                        opt);
        if (opt->m_state & XStyleState_Horizontal) {
            int horiz_size = h / 2;
            XRect_init(&r, opt->m_rect.x + w - margin * 2 - horiz_size,
                       opt->m_rect.y + 5, horiz_size,
                       h - margin * 2 - 5);
        } else {
            int vert_size = w / 2;
            XRect_init(&r, opt->m_rect.x + 5,
                       opt->m_rect.y + h - margin * 2 - vert_size,
                       w - margin * 2 - 5, vert_size);
        }
        r = XStyle_visualRect(opt->m_direction, &opt->m_rect, &r);
        break;
    }
    case XStyleSE_ItemViewItemCheckIndicator:
    case XStyleSE_ItemViewItemDecoration:
    case XStyleSE_ItemViewItemText:
    case XStyleSE_ItemViewItemFocusRect: {
        int checkW = 13;
        int margin = 2;
        int decoW = 16;
        XRect_init(&r, opt->m_rect.x + margin, opt->m_rect.y + margin,
                   opt->m_rect.width - margin * 2,
                   opt->m_rect.height - margin * 2);
        if (sr == XStyleSE_ItemViewItemCheckIndicator) {
            XRect_init(&r, opt->m_rect.x, opt->m_rect.y,
                       checkW, opt->m_rect.height);
        } else if (sr == XStyleSE_ItemViewItemDecoration) {
            XRect_init(&r, opt->m_rect.x + checkW + margin, opt->m_rect.y,
                       decoW, opt->m_rect.height);
        } else if (sr == XStyleSE_ItemViewItemText) {
            XRect_init(&r, opt->m_rect.x + checkW + decoW + margin * 2,
                       opt->m_rect.y,
                       opt->m_rect.width - checkW - decoW - margin * 2,
                       opt->m_rect.height);
        } else {
            XRect_init(&r, opt->m_rect.x + 1, opt->m_rect.y + 1,
                       opt->m_rect.width - 2, opt->m_rect.height - 2);
        }
        r = XStyle_visualRect(opt->m_direction, &opt->m_rect, &r);
        break;
    }
    case XStyleSE_LineEditContents:
    case XStyleSE_FrameContents:
        r = opt->m_rect;
        r = XStyle_visualRect(opt->m_direction, &opt->m_rect, &r);
        break;
    case XStyleSE_TabBarTabText:
        r = opt->m_rect;
        break;
    case XStyleSE_ToolBarHandle: {
        XRect_init(&r, 0, 0, 3,
                   opt->m_rect.height > 0 ? opt->m_rect.height : 1);
        break;
    }
    default:
        r = opt->m_rect;
        break;
    }
    return r;
}

/* ==================== 子控件矩形（对标 QCommonStyle::subControlRect 子集） ==================== */

static XRect VXCommonStyle_subControlRect(XStyle* self, int cc,
                                          const XStyleOption* opt, int sc,
                                          const XWidget* widget)
{
    XRect ret;
    XRect_init(&ret, 0, 0, 0, 0);
    (void)widget;
    if (!opt) return ret;
    switch (cc) {
    case XStyleCC_TitleBar: {
        XcsTitleBarLayout layout;
        xcs_titleBarLayoutBars(self, opt, &layout);
        switch (sc) {
        case XStyleSC_TitleBarSysMenu: ret = layout.m_sysMenu; break;
        case XStyleSC_TitleBarMinButton: ret = layout.m_min; break;
        case XStyleSC_TitleBarMaxButton:
        case XStyleSC_TitleBarNormalButton: ret = layout.m_max; break;
        case XStyleSC_TitleBarCloseButton: ret = layout.m_close; break;
        case XStyleSC_TitleBarLabel: ret = layout.m_label; break;
        default: break;
        }
        ret = XStyle_visualRect(opt->m_direction, &opt->m_rect, &ret);
        break;
    }
    case XStyleCC_Slider: {
        int len = XStyle_pixelMetric_base((XStyle*)self, XStylePM_SliderLength,
                                     opt);
        bool horizontal = opt->m_horizontal;
        if (sc == XStyleSC_SliderHandle) {
            /* 与 xcs_drawSlider 同源：位置取 sliderPosition（P0-18）、
             * 方向取 upsideDown（P0-17），否则命中矩形与绘制把手错位。 */
            int sliderPos = XStyle_sliderPositionFromValue(
                opt->m_sliderMin, opt->m_sliderMax, xcs_sliderPosition(opt),
                (horizontal ? opt->m_rect.width : opt->m_rect.height) - len,
                opt->m_upsideDown != 0);
            if (horizontal)
                XRect_init(&ret, opt->m_rect.x + sliderPos, opt->m_rect.y,
                           len, opt->m_rect.height);
            else
                XRect_init(&ret, opt->m_rect.x, opt->m_rect.y + sliderPos,
                           opt->m_rect.width, len);
        } else if (sc == XStyleSC_SliderGroove) {
            if (horizontal)
                XRect_init(&ret, opt->m_rect.x, opt->m_rect.y,
                           opt->m_rect.width, opt->m_rect.height);
            else
                XRect_init(&ret, opt->m_rect.x, opt->m_rect.y,
                           opt->m_rect.width, opt->m_rect.height);
        }
        ret = XStyle_visualRect(opt->m_direction, &opt->m_rect, &ret);
        break;
    }
    case XStyleCC_ScrollBar: {
        int sbextent = XStyle_pixelMetric_base((XStyle*)self,
                                          XStylePM_ScrollBarExtent, opt);
        int maxlen = (opt->m_horizontal ? opt->m_rect.width
                                        : opt->m_rect.height) - sbextent * 2;
        int sliderlen;
        int sliderstart;
        int range = opt->m_sliderMax - opt->m_sliderMin;
        if (range != 0) {
            sliderlen = (int)((int64_t)opt->m_sliderPageStep * maxlen /
                              (range + opt->m_sliderPageStep));
            {
                int slidermin = XStyle_pixelMetric_base(
                    (XStyle*)self, XStylePM_ScrollBarSliderMin, opt);
                if (sliderlen < slidermin) sliderlen = slidermin;
                if (sliderlen > maxlen) sliderlen = maxlen;
            }
        } else {
            sliderlen = maxlen;
        }
        sliderstart = sbextent + XStyle_sliderPositionFromValue(
            opt->m_sliderMin, opt->m_sliderMax, xcs_sliderPosition(opt),
            maxlen - sliderlen, opt->m_upsideDown != 0);
        if (opt->m_horizontal) {
            switch (sc) {
            case XStyleSC_ScrollBarSubLine: {
                int bw = opt->m_rect.width / 2 < sbextent
                    ? opt->m_rect.width / 2 : sbextent;
                XRect_init(&ret, 0, 0, bw, opt->m_rect.height);
                break;
            }
            case XStyleSC_ScrollBarAddLine: {
                int bw = opt->m_rect.width / 2 < sbextent
                    ? opt->m_rect.width / 2 : sbextent;
                XRect_init(&ret, opt->m_rect.width - bw, 0, bw,
                           opt->m_rect.height);
                break;
            }
            case XStyleSC_ScrollBarSubPage:
                XRect_init(&ret, sbextent, 0, sliderstart - sbextent,
                           opt->m_rect.height);
                break;
            case XStyleSC_ScrollBarAddPage:
                XRect_init(&ret, sliderstart + sliderlen, 0,
                           maxlen - sliderstart - sliderlen + sbextent,
                           opt->m_rect.height);
                break;
            case XStyleSC_ScrollBarGroove:
                XRect_init(&ret, sbextent, 0,
                           opt->m_rect.width - sbextent * 2,
                           opt->m_rect.height);
                break;
            case XStyleSC_ScrollBarSlider:
                XRect_init(&ret, sliderstart, 0, sliderlen,
                           opt->m_rect.height);
                break;
            default:
                break;
            }
        } else {
            switch (sc) {
            case XStyleSC_ScrollBarSubLine: {
                int bh = opt->m_rect.height / 2 < sbextent
                    ? opt->m_rect.height / 2 : sbextent;
                XRect_init(&ret, 0, 0, opt->m_rect.width, bh);
                break;
            }
            case XStyleSC_ScrollBarAddLine: {
                int bh = opt->m_rect.height / 2 < sbextent
                    ? opt->m_rect.height / 2 : sbextent;
                XRect_init(&ret, 0, opt->m_rect.height - bh,
                           opt->m_rect.width, bh);
                break;
            }
            case XStyleSC_ScrollBarSubPage:
                XRect_init(&ret, 0, sbextent, opt->m_rect.width,
                           sliderstart - sbextent);
                break;
            case XStyleSC_ScrollBarAddPage:
                XRect_init(&ret, 0, sliderstart + sliderlen,
                           opt->m_rect.width,
                           maxlen - sliderstart - sliderlen + sbextent);
                break;
            case XStyleSC_ScrollBarGroove:
                XRect_init(&ret, 0, sbextent, opt->m_rect.width,
                           opt->m_rect.height - sbextent * 2);
                break;
            case XStyleSC_ScrollBarSlider:
                XRect_init(&ret, 0, sliderstart, opt->m_rect.width,
                           sliderlen);
                break;
            default:
                break;
            }
        }
        ret = XStyle_visualRect(opt->m_direction, &opt->m_rect, &ret);
        break;
    }
    case XStyleCC_SpinBox: {
        int fw;
        int bw;
        int bh;
        int x;
        int y;
        int lx;
        int rx;
        /* 步进列几何取自唯一真值源（与 xcs_drawSpinBox 同源，见
         * xcs_spinBoxColumn）。 */
        xcs_spinBoxColumn(self, opt, &fw, &bw, &bh, &x, &y);
        lx = fw;
        /* rx 是编辑区**宽度**（Qt QRect(lx, fw, rx, h-2fw) 同义），
         * 其右缘恰落在按钮列左缘 x 上（贴合，无间隙）。 */
        rx = x - fw;
        switch (sc) {
        case XStyleSC_SpinBoxUp:
            if (opt->m_spinSymbols == 2) break; /* NoButtons。 */
            XRect_init(&ret, x, y, bw, bh);
            break;
        case XStyleSC_SpinBoxDown:
            if (opt->m_spinSymbols == 2) break;
            XRect_init(&ret, x, y + bh, bw, bh);
            break;
        case XStyleSC_SpinBoxEditField:
            if (opt->m_spinSymbols == 2)
                XRect_init(&ret, lx, fw, opt->m_rect.width - 2 * fw,
                           opt->m_rect.height - 2 * fw);
            else
                XRect_init(&ret, lx, fw, rx,
                           opt->m_rect.height - 2 * fw);
            break;
        case XStyleSC_SpinBoxFrame:
            ret = opt->m_rect;
            break;
        default:
            break;
        }
        ret = XStyle_visualRect(opt->m_direction, &opt->m_rect, &ret);
        break;
    }
    case XStyleCC_ComboBox: {
        int margin = opt->m_spinFrame ? 3 : 0;
        int bmarg = opt->m_spinFrame ? 2 : 0;
        int xpos = opt->m_rect.x + opt->m_rect.width - bmarg - 16;
        switch (sc) {
        case XStyleSC_ComboBoxFrame:
            ret = opt->m_rect;
            break;
        case XStyleSC_ComboBoxArrow:
            XRect_init(&ret, xpos, opt->m_rect.y + bmarg, 16,
                       opt->m_rect.height - 2 * bmarg);
            break;
        case XStyleSC_ComboBoxEditField:
            XRect_init(&ret, opt->m_rect.x + margin,
                       opt->m_rect.y + margin,
                       opt->m_rect.width - 2 * margin - 16,
                       opt->m_rect.height - 2 * margin);
            break;
        case XStyleSC_ComboBoxListBoxPopup:
            ret = opt->m_rect;
            break;
        default:
            break;
        }
        ret = XStyle_visualRect(opt->m_direction, &opt->m_rect, &ret);
        break;
    }
    case XStyleCC_ToolButton: {
        int mbi = XStyle_pixelMetric_base((XStyle*)self,
                                     XStylePM_MenuButtonIndicator, opt);
        ret = opt->m_rect;
        if (sc == XStyleSC_ToolButton) {
            if (opt->m_checkState == 1) /* MenuButtonPopup 特性复用。 */
                ret.width -= mbi;
        } else if (sc == XStyleSC_ToolButtonMenu) {
            if (opt->m_checkState == 1) {
                ret.x += ret.width - mbi;
                ret.width = mbi;
            } else {
                XRect_init(&ret, 0, 0, 0, 0);
            }
        } else {
            XRect_init(&ret, 0, 0, 0, 0);
        }
        ret = XStyle_visualRect(opt->m_direction, &opt->m_rect, &ret);
        break;
    }
    default:
        break;
    }
    return ret;
}

/* ==================== 复杂控件命中测试（对标 QCommonStyle 子集） ==================== */

static int VXCommonStyle_hitTestComplexControl(XStyle* self, int cc,
                                               const XStyleOption* opt,
                                               int x, int y,
                                               const XWidget* widget)
{
    int sc = XStyleSC_None;
    uint32_t ctrl;
    switch (cc) {
    case XStyleCC_TitleBar: {
        /* 标题栏命中：按一次排版逐钮测试（无匹配回落 SC_None，调用方
           据此把条内空白判为拖拽移动区）。 */
        XcsTitleBarLayout layout;
        xcs_titleBarLayoutBars(self, opt, &layout);
        if (layout.m_close.width > 0 && XRect_contains(&layout.m_close, x, y))
            sc = XStyleSC_TitleBarCloseButton;
        else if (layout.m_max.width > 0 && XRect_contains(&layout.m_max, x, y))
            sc = ((const XStyleOptionTitleBar*)opt)->m_base.m_subControls &
                         XStyleSC_TitleBarNormalButton
                     ? XStyleSC_TitleBarNormalButton
                     : XStyleSC_TitleBarMaxButton;
        else if (layout.m_min.width > 0 &&
                 XRect_contains(&layout.m_min, x, y))
            sc = XStyleSC_TitleBarMinButton;
        else if (layout.m_sysMenu.width > 0 &&
                 XRect_contains(&layout.m_sysMenu, x, y))
            sc = XStyleSC_TitleBarSysMenu;
        else if (layout.m_label.width > 0 &&
                 XRect_contains(&layout.m_label, x, y))
            sc = XStyleSC_TitleBarLabel;
        break;
    }
    case XStyleCC_Slider:
    case XStyleCC_ScrollBar:
    case XStyleCC_SpinBox:
    case XStyleCC_ComboBox:
    case XStyleCC_ToolButton:
        ctrl = (cc == XStyleCC_Slider) ? XStyleSC_SliderHandle
             : (cc == XStyleCC_ComboBox) ? XStyleSC_ComboBoxArrow
             : (cc == XStyleCC_ToolButton) ? XStyleSC_ToolButton
             : (cc == XStyleCC_SpinBox) ? XStyleSC_SpinBoxUp
             : XStyleSC_ScrollBarAddLine;
        while (ctrl != 0) {
            XRect r = VXCommonStyle_subControlRect(self, cc, opt, (int)ctrl,
                                                   widget);
            if (r.width > 0 && r.height > 0 &&
                XRect_contains(&r, x, y)) {
                sc = (int)ctrl;
                break;
            }
            if (cc == XStyleCC_Slider) {
                if (ctrl == XStyleSC_SliderHandle)
                    ctrl = XStyleSC_SliderGroove;
                else
                    ctrl = 0;
            } else if (cc == XStyleCC_ComboBox || cc == XStyleCC_ToolButton) {
                ctrl >>= 1;
            } else if (cc == XStyleCC_SpinBox) {
                ctrl <<= 1;
                if (ctrl > XStyleSC_SpinBoxEditField) ctrl = 0;
            } else {
                ctrl <<= 1;
                if (ctrl > XStyleSC_ScrollBarGroove) ctrl = 0;
            }
        }
        break;
    default:
        break;
    }
    return sc;
}

/* ==================== 标准图标生成(对标 QCommonStyle::standardIcon) ==================== */

/** @brief 标准图标位图边长(px,正方形)。 */
#define XCSI_ICON_SIZE 48

/** @brief 图标绘制回调(原点坐标系 0..size)。 */
typedef void (*XcsiIconPainter)(XPainter* painter, int size);

/** @brief 实心圆(扫描线逐行填充)。 */
static void xcsi_fillCircle(XPainter* painter, int cx, int cy, int r,
                            uint32_t color)
{
    int dy;
    for (dy = -r; dy <= r; ++dy) {
        int dx = (int)(sqrt((double)r * r - (double)dy * dy) + 0.5);
        XRect row;
        XRect_init(&row, cx - dx, cy + dy, dx * 2, 1);
        XPainter_fillRect(painter, &row, color);
    }
}

/** @brief 粗线段(纵向堆叠 width 条 1px 线近似)。 */
static void xcsi_line(XPainter* painter, int x1, int y1, int x2, int y2,
                      int width, uint32_t color)
{
    int i;
    int lo = -(width - 1) / 2;
    for (i = lo; i < lo + width; ++i)
        XPainter_drawLine(painter, x1, y1 + i, x2, y2 + i);
}

/** @brief 实心三角形。 */
static void xcsi_fillTri(XPainter* painter, int x1, int y1, int x2, int y2,
                         int x3, int y3, uint32_t color)
{
    XPoint pts[3];
    pts[0].x = (short)x1; pts[0].y = (short)y1;
    pts[1].x = (short)x2; pts[1].y = (short)y2;
    pts[2].x = (short)x3; pts[2].y = (short)y3;
    XPainter_setBrush(painter, color);
    XPainter_setPen_2(painter, XPainterPenStyle_NoPen);
    XPainter_drawPolygon(painter, pts, 3, XPainterFillRule_OddEven);
}

/** @brief 实心矩形。 */
static void xcsi_rect(XPainter* painter, int x, int y, int w, int h,
                      uint32_t color)
{
    XRect r;
    XRect_init(&r, x, y, w, h);
    XPainter_fillRect(painter, &r, color);
}

/** @brief 空心矩形(1px 边框)。 */
static void xcsi_frame(XPainter* painter, int x, int y, int w, int h,
                       uint32_t color)
{
    XPainter_setPen(painter, color);
    XPainter_drawLine(painter, x, y, x + w - 1, y);
    XPainter_drawLine(painter, x, y + h - 1, x + w - 1, y + h - 1);
    XPainter_drawLine(painter, x, y, x, y + h - 1);
    XPainter_drawLine(painter, x + w - 1, y, x + w - 1, y + h - 1);
}

/** @brief 圆底消息图标:实心圆 + 居中字形(几何线画,不依赖字体)。 */
static void xcsi_circleGlyph(XPainter* painter, uint32_t bg, uint32_t fg,
                             char glyph)
{
    int s = XCSI_ICON_SIZE;
    int cx = s / 2, cy = s / 2;
    xcsi_fillCircle(painter, cx, cy, s * 5 / 12, bg);
    switch (glyph) {
    case 'i':
        xcsi_rect(painter, cx - 2, (int)(s * 0.40), 4, (int)(s * 0.32), fg);
        xcsi_rect(painter, cx - 2, (int)(s * 0.22), 4, 4, fg);
        break;
    case '!':
        xcsi_rect(painter, cx - 2, (int)(s * 0.28), 4, (int)(s * 0.34), fg);
        xcsi_rect(painter, cx - 2, (int)(s * 0.70), 4, 4, fg);
        break;
    case 'x':
        xcsi_line(painter, (int)(s * 0.32), (int)(s * 0.32),
                  (int)(s * 0.68), (int)(s * 0.68), 4, fg);
        xcsi_line(painter, (int)(s * 0.68), (int)(s * 0.32),
                  (int)(s * 0.32), (int)(s * 0.68), 4, fg);
        break;
    case 'v':
        xcsi_line(painter, (int)(s * 0.28), (int)(s * 0.52),
                  (int)(s * 0.44), (int)(s * 0.66), 5, fg);
        xcsi_line(painter, (int)(s * 0.44), (int)(s * 0.66),
                  (int)(s * 0.72), (int)(s * 0.32), 5, fg);
        break;
    default:
        break;
    }
}

/* ---- 各标准图标绘制回调 ---- */

static void xcsi_p_msgInfo(XPainter* painter, int size)
{ (void)size; xcsi_circleGlyph(painter, 0xFF2A82DAu, 0xFFFFFFFFu, 'i'); }

static void xcsi_p_msgWarning(XPainter* painter, int size)
{
    (void)size;
    xcsi_fillTri(painter, 24, 5, 3, 41, 45, 41, 0xFFFFC845u);
    xcsi_rect(painter, 22, 18, 4, 12, 0xFF303030u);
    xcsi_rect(painter, 22, 33, 4, 4, 0xFF303030u);
}

static void xcsi_p_msgCritical(XPainter* painter, int size)
{ (void)size; xcsi_circleGlyph(painter, 0xFFCC2020u, 0xFFFFFFFFu, 'x'); }

static void xcsi_p_msgQuestion(XPainter* painter, int size)
{
    (void)size;
    xcsi_circleGlyph(painter, 0xFF2A82DAu, 0xFFFFFFFFu, 0);
    XPainter_setPen(painter, 0xFFFFFFFFu);
    XPainter_drawText(painter, 19, 32, "?", 0xFFFFFFFFu);
}

static void xcsi_p_dirClosed(XPainter* painter, int size)
{
    (void)size;
    xcsi_rect(painter, 6, 14, 24, 6, 0xFFFFD870u);   /* 顶盖 */
    xcsi_rect(painter, 6, 19, 36, 20, 0xFFF0B840u);  /* 主体 */
    xcsi_rect(painter, 6, 19, 36, 2, 0xFFFFE9A8u);   /* 高光边 */
}

static void xcsi_p_dirOpen(XPainter* painter, int size)
{
    (void)size;
    xcsi_rect(painter, 6, 12, 24, 6, 0xFFFFD870u);
    xcsi_rect(painter, 6, 17, 36, 8, 0xFFF0B840u);
    xcsi_fillTri(painter, 12, 25, 44, 25, 38, 41, 0xFFFFC845u);
    xcsi_fillTri(painter, 12, 25, 38, 41, 12, 41, 0xFFF0B840u);
}

static void xcsi_p_file(XPainter* painter, int size)
{
    (void)size;
    xcsi_rect(painter, 12, 6, 22, 34, 0xFFF8F8F8u);
    xcsi_frame(painter, 12, 6, 22, 34, 0xFF9A9A9Au);
    xcsi_fillTri(painter, 26, 6, 34, 14, 26, 14, 0xFFC8C8C8u); /* 折角 */
    xcsi_rect(painter, 15, 18, 16, 2, 0xFFB0B0B0u);
    xcsi_rect(painter, 15, 23, 16, 2, 0xFFB0B0B0u);
    xcsi_rect(painter, 15, 28, 12, 2, 0xFFB0B0B0u);
}

static void xcsi_p_titleMin(XPainter* painter, int size)
{ (void)size; xcsi_line(painter, 12, 36, 36, 36, 6, 0xFF404040u); }

static void xcsi_p_titleMax(XPainter* painter, int size)
{ (void)size; xcsi_frame(painter, 10, 10, 28, 28, 0xFF404040u); }

static void xcsi_p_titleClose(XPainter* painter, int size)
{
    (void)size;
    xcsi_line(painter, 13, 13, 35, 35, 6, 0xFF404040u);
    xcsi_line(painter, 35, 13, 13, 35, 6, 0xFF404040u);
}

static void xcsi_p_titleNormal(XPainter* painter, int size)
{
    (void)size;
    xcsi_frame(painter, 8, 18, 24, 20, 0xFF404040u);
    xcsi_frame(painter, 16, 10, 24, 20, 0xFF404040u);
}

static void xcsi_p_titleMenu(XPainter* painter, int size)
{
    (void)size;
    xcsi_line(painter, 12, 15, 36, 15, 5, 0xFF404040u);
    xcsi_line(painter, 12, 24, 36, 24, 5, 0xFF404040u);
    xcsi_line(painter, 12, 33, 36, 33, 5, 0xFF404040u);
}

static void xcsi_p_arrow(XPainter* painter, int size, int dir)
{
    uint32_t c = 0xFF404040u;
    switch (dir) {
    case 0: xcsi_fillTri(painter, 24, 8, 8, 28, 40, 28, c); break;    /* 上 */
    case 1: xcsi_fillTri(painter, 24, 40, 8, 20, 40, 20, c); break;   /* 下 */
    case 2: xcsi_fillTri(painter, 8, 24, 28, 8, 28, 40, c); break;    /* 左 */
    default: xcsi_fillTri(painter, 40, 24, 20, 8, 20, 40, c); break;  /* 右 */
    }
}

static void xcsi_p_mediaPlay(XPainter* painter, int size)
{ (void)size; xcsi_fillTri(painter, 14, 8, 14, 40, 42, 24, 0xFF208040u); }

static void xcsi_p_mediaStop(XPainter* painter, int size)
{ (void)size; xcsi_rect(painter, 12, 12, 24, 24, 0xFF208040u); }

static void xcsi_p_skipFwd(XPainter* painter, int size)
{
    (void)size;
    xcsi_fillTri(painter, 12, 10, 12, 38, 32, 24, 0xFF404040u);
    xcsi_rect(painter, 34, 10, 5, 28, 0xFF404040u);
}

/* ---- 设备与场所类图标（桌面/电脑/回收站/驱动器/主目录） ---- */

/** @brief 桌面图标：蓝色屏幕 + 支架 + 底座线。 */
static void xcsi_p_desktop(XPainter* painter, int size)
{
    (void)size;
    xcsi_rect(painter, 8, 8, 32, 22, 0xFF2A82DAu);   /* 蓝色屏幕 */
    xcsi_frame(painter, 8, 8, 32, 22, 0xFF202020u);
    xcsi_rect(painter, 8, 8, 32, 2, 0xFF5AA6F0u);    /* 顶部高光 */
    xcsi_rect(painter, 22, 30, 4, 6, 0xFF404040u);   /* 支架 */
    xcsi_line(painter, 14, 39, 34, 39, 4, 0xFF404040u); /* 底座线 */
}

/** @brief 电脑图标：显示器（屏幕+支架）+ 立式主机。 */
static void xcsi_p_computer(XPainter* painter, int size)
{
    (void)size;
    xcsi_rect(painter, 6, 6, 26, 20, 0xFFBFE0F8u);   /* 显示器屏幕 */
    xcsi_frame(painter, 6, 6, 26, 20, 0xFF404040u);
    xcsi_rect(painter, 16, 26, 6, 4, 0xFF404040u);   /* 支架 */
    xcsi_rect(painter, 10, 30, 18, 3, 0xFF404040u);  /* 底盘 */
    xcsi_rect(painter, 36, 8, 8, 30, 0xFF909090u);   /* 主机机箱 */
    xcsi_frame(painter, 36, 8, 8, 30, 0xFF404040u);
    xcsi_rect(painter, 38, 12, 4, 2, 0xFF505050u);   /* 光驱槽 */
    xcsi_rect(painter, 38, 18, 4, 2, 0xFF505050u);   /* 软驱槽 */
    xcsi_rect(painter, 38, 32, 3, 3, 0xFF30C040u);   /* 电源灯 */
}

/** @brief 回收站图标：灰色桶身 + 桶盖提手。 */
static void xcsi_p_trash(XPainter* painter, int size)
{
    (void)size;
    xcsi_rect(painter, 20, 6, 8, 3, 0xFF606468u);    /* 提手 */
    xcsi_line(painter, 11, 11, 37, 11, 3, 0xFF8A8F98u); /* 桶盖 */
    xcsi_rect(painter, 14, 13, 20, 26, 0xFF9AA0A6u); /* 灰色桶身 */
    xcsi_rect(painter, 14, 13, 20, 2, 0xFFC4C9CFu);  /* 口沿高光 */
    xcsi_rect(painter, 20, 17, 2, 18, 0xFF7A8088u);  /* 竖纹 */
    xcsi_rect(painter, 26, 17, 2, 18, 0xFF7A8088u);
}

/** @brief 硬盘驱动器图标：硬驱方盒 + 状态指示灯。 */
static void xcsi_p_driveHD(XPainter* painter, int size)
{
    (void)size;
    xcsi_rect(painter, 6, 16, 36, 18, 0xFF787E86u);  /* 驱动方盒 */
    xcsi_frame(painter, 6, 16, 36, 18, 0xFF404040u);
    xcsi_rect(painter, 6, 16, 36, 2, 0xFFA8AEB6u);   /* 顶部高光 */
    xcsi_rect(painter, 10, 22, 20, 2, 0xFF50555Cu);  /* 读写槽 */
    xcsi_rect(painter, 34, 27, 4, 4, 0xFF30C040u);   /* 状态指示灯 */
}

/** @brief 软盘驱动器图标：盘体 + 金属滑片 + 标签。 */
static void xcsi_p_driveFD(XPainter* painter, int size)
{
    (void)size;
    xcsi_rect(painter, 8, 8, 32, 32, 0xFF3060A8u);   /* 盘体 */
    xcsi_frame(painter, 8, 8, 32, 32, 0xFF203860u);
    xcsi_rect(painter, 15, 8, 16, 11, 0xFFC8C8C8u);  /* 金属滑片 */
    xcsi_rect(painter, 26, 10, 4, 7, 0xFF404040u);   /* 读写孔 */
    xcsi_rect(painter, 14, 25, 20, 15, 0xFFF0F0F0u); /* 标签 */
    xcsi_rect(painter, 17, 29, 14, 2, 0xFFB0B0B0u);
    xcsi_rect(painter, 17, 33, 14, 2, 0xFFB0B0B0u);
}

/** @brief 光盘驱动器图标：圆盘 + 中心孔 + 盘面反光。 */
static void xcsi_p_driveCD(XPainter* painter, int size)
{
    (void)size;
    xcsi_fillCircle(painter, 24, 24, 17, 0xFFB8C4D0u); /* 外圈银盘 */
    xcsi_fillCircle(painter, 24, 24, 13, 0xFFDCE6EEu); /* 内圈高光 */
    xcsi_fillCircle(painter, 24, 24, 6, 0xFFB8C4D0u);
    xcsi_fillCircle(painter, 24, 24, 3, 0xFF303030u);  /* 中心孔 */
    xcsi_fillTri(painter, 14, 12, 22, 8, 12, 20, 0xFFF4FAFFu); /* 反光 */
}

/** @brief DVD 图标：同 CD 几何，紫罗兰配色区分。 */
static void xcsi_p_driveDVD(XPainter* painter, int size)
{
    (void)size;
    xcsi_fillCircle(painter, 24, 24, 17, 0xFFC090D8u);
    xcsi_fillCircle(painter, 24, 24, 13, 0xFFEDDCF4u);
    xcsi_fillCircle(painter, 24, 24, 6, 0xFFC090D8u);
    xcsi_fillCircle(painter, 24, 24, 3, 0xFF303030u);
    xcsi_fillTri(painter, 14, 12, 22, 8, 12, 20, 0xFFF8EEFCu);
}

/** @brief 网络驱动器图标：驱动方盒 + 网线连至远端节点。 */
static void xcsi_p_driveNet(XPainter* painter, int size)
{
    (void)size;
    xcsi_rect(painter, 6, 26, 24, 14, 0xFF787E86u);  /* 驱动方盒 */
    xcsi_frame(painter, 6, 26, 24, 14, 0xFF404040u);
    xcsi_rect(painter, 10, 31, 12, 2, 0xFF50555Cu);
    xcsi_rect(painter, 24, 32, 3, 3, 0xFF30C040u);   /* 指示灯 */
    xcsi_line(painter, 30, 33, 38, 33, 2, 0xFF404040u); /* 网线 */
    xcsi_line(painter, 38, 33, 38, 16, 2, 0xFF404040u);
    xcsi_fillCircle(painter, 38, 12, 5, 0xFF2A82DAu); /* 远端节点 */
    xcsi_fillCircle(painter, 38, 12, 2, 0xFFFFFFFFu);
}

/** @brief 主目录图标：三角屋顶 + 方形房身 + 门。 */
static void xcsi_p_dirHome(XPainter* painter, int size)
{
    (void)size;
    xcsi_fillTri(painter, 24, 6, 6, 22, 42, 22, 0xFFC0504Du); /* 屋顶 */
    xcsi_rect(painter, 10, 22, 28, 20, 0xFFE8C06Au); /* 房身 */
    xcsi_frame(painter, 10, 22, 28, 20, 0xFF8A6A30u);
    xcsi_rect(painter, 20, 30, 8, 12, 0xFF8A5A2Au);  /* 门 */
}

static void xcsi_p_dialogOk(XPainter* painter, int size)
{ (void)size; xcsi_circleGlyph(painter, 0xFF2E9E4Fu, 0xFFFFFFFFu, 'v'); }

static void xcsi_p_arrowUp(XPainter* painter, int size)
{ xcsi_p_arrow(painter, size, 0); }

static void xcsi_p_arrowDown(XPainter* painter, int size)
{ xcsi_p_arrow(painter, size, 1); }

static void xcsi_p_arrowLeft(XPainter* painter, int size)
{ xcsi_p_arrow(painter, size, 2); }

static void xcsi_p_arrowRight(XPainter* painter, int size)
{ xcsi_p_arrow(painter, size, 3); }

/** @brief 组装:绘制回调 → XImage → XPixmap → XIcon(调用方 delete_base)。 */
static XIcon* xcsi_build(XcsiIconPainter fn)
{
    XImage img;
    XPixmap pm;
    XMemset(&pm, 0, sizeof(pm)); /* 裸栈清零：防 init 的 vtable 探测把前序帧残留误判为已初始化而释放陈旧 m_data */
    XIcon* icon = NULL;
    XPainter painter;
    XImage_init(&img);
    XImage_init_ex(&img, XCSI_ICON_SIZE, XCSI_ICON_SIZE,
                   XImageFormat_ARGB32);
    XPainter_init(&painter, NULL);
    if (XPainter_begin_image(&painter, &img)) {
        fn(&painter, XCSI_ICON_SIZE);
        XPainter_end(&painter);
        XPixmap_init(&pm);
        XPixmap_init_image(&pm, &img, 0);
        icon = XIcon_create();
        if (icon) XIcon_init_pixmap(icon, &pm);
        XClassDeinit(&pm);
    }
    XPainter_deinit(&painter);
    XClassDeinit(&img);
    return icon;
}

/** @brief 标准图标生成(分派到几何绘制;未知值返回 NULL)。 */
static XIcon* xcs_standardIcon(XStyle* self, int sp,
                               const XStyleOption* option,
                               const XWidget* widget)
{
    (void)self; (void)option; (void)widget;
    switch (sp) {
    case XStyleSP_MessageBoxInformation:
        return xcsi_build(xcsi_p_msgInfo);
    case XStyleSP_MessageBoxWarning:
        return xcsi_build(xcsi_p_msgWarning);
    case XStyleSP_MessageBoxCritical:
        return xcsi_build(xcsi_p_msgCritical);
    case XStyleSP_MessageBoxQuestion:
        return xcsi_build(xcsi_p_msgQuestion);
    case XStyleSP_DirClosedIcon:
    case XStyleSP_DirIcon:
        return xcsi_build(xcsi_p_dirClosed);
    case XStyleSP_DirOpenIcon:
        return xcsi_build(xcsi_p_dirOpen);
    case XStyleSP_FileIcon:
        return xcsi_build(xcsi_p_file);
    case XStyleSP_TitleBarMinButton:
        return xcsi_build(xcsi_p_titleMin);
    case XStyleSP_TitleBarMaxButton:
        return xcsi_build(xcsi_p_titleMax);
    case XStyleSP_TitleBarCloseButton:
        return xcsi_build(xcsi_p_titleClose);
    case XStyleSP_TitleBarNormalButton:
        return xcsi_build(xcsi_p_titleNormal);
    case XStyleSP_TitleBarMenuButton:
        return xcsi_build(xcsi_p_titleMenu);
    case XStyleSP_DialogOkButton:
    case XStyleSP_DialogYesButton:
    case XStyleSP_DialogApplyButton:
        return xcsi_build(xcsi_p_dialogOk);
    case XStyleSP_DialogCancelButton:
    case XStyleSP_DialogCloseButton:
    case XStyleSP_DialogNoButton:
        return xcsi_build(xcsi_p_msgCritical);
    case XStyleSP_DialogHelpButton:
        return xcsi_build(xcsi_p_msgQuestion);
    case XStyleSP_ArrowUp:
        return xcsi_build(xcsi_p_arrowUp);
    case XStyleSP_ArrowDown:
        return xcsi_build(xcsi_p_arrowDown);
    case XStyleSP_ArrowLeft:
    case XStyleSP_ArrowBack:
        return xcsi_build(xcsi_p_arrowLeft);
    case XStyleSP_ArrowRight:
    case XStyleSP_ArrowForward:
    /* SP_CommandLink→右向箭头（QCommonStyle::standardIcon 同组口径：
     * qcommonstyle.cpp:5976-5980 case SP_CommandLink: 与 SP_ArrowForward
     * 一并回落 SP_ArrowRight（rtl 时 SP_ArrowLeft；本库 Arrow 族均未做
     * rtl 分支，同既有口径取右向）。QCommandLinkButton 构造/StyleChange
     * 即经 standardIcon(SP_CommandLink) 取本图标（qcommandlinkbutton.cpp:
     * 192,282）。 */
    case XStyleSP_CommandLink:
        return xcsi_build(xcsi_p_arrowRight);
    case XStyleSP_MediaPlay:
        return xcsi_build(xcsi_p_mediaPlay);
    case XStyleSP_MediaStop:
        return xcsi_build(xcsi_p_mediaStop);
    case XStyleSP_MediaSkipForward:
        return xcsi_build(xcsi_p_skipFwd);
    case XStyleSP_DesktopIcon:
        return xcsi_build(xcsi_p_desktop);
    case XStyleSP_ComputerIcon:
        return xcsi_build(xcsi_p_computer);
    case XStyleSP_TrashIcon:
        return xcsi_build(xcsi_p_trash);
    case XStyleSP_DriveHDIcon:
        return xcsi_build(xcsi_p_driveHD);
    case XStyleSP_DriveFDIcon:
        return xcsi_build(xcsi_p_driveFD);
    case XStyleSP_DriveCDIcon:
        return xcsi_build(xcsi_p_driveCD);
    case XStyleSP_DriveDVDIcon:
        return xcsi_build(xcsi_p_driveDVD);
    case XStyleSP_DriveNetIcon:
        return xcsi_build(xcsi_p_driveNet);
    case XStyleSP_DirHomeIcon:
        return xcsi_build(xcsi_p_dirHome);
    default:
        return NULL;
    }
}

/* ==================== QCommonStyle 覆盖族补齐 ==================== */

/** @brief 标准位图（对标 QCommonStyle::standardPixmap）。
 *
 *  @details Qt 6.8 的实现（qcommonstyle.cpp:5527-5560）依次尝试
 *           windows/application/mac/resource 四级主题图标，取其 16x16
 *           位图；全空时回落内嵌 XPM 资源。X 侧无平台主题链，改由本类
 *           的标准图标集（xcs_standardIcon）派生 16x16 位图——语义等价
 *           于「同名标准图标 → 16x16 位图」，且与 Qt 的 16x16 尺寸
 *           口径一致（qcommonstyle.cpp:5532 `icon.pixmap(QSize(16, 16), …)`）。
 *
 *  @param self  样式。
 *  @param sp     标准位图枚举。
 *  @param option 选项（可空）。
 *  @param widget 关联控件（可空）。
 *  @return 新建位图（调用方用 XClassDelete 释放）；无对应图标返回 NULL。 */
static XPixmap* VXCommonStyle_standardPixmap(XStyle* self, int sp,
                                             const XStyleOption* option,
                                             const XWidget* widget)
{
    XIcon* icon;
    XPixmap* pixmap;
    if (!self) return NULL;
    icon = xcs_standardIcon(self, sp, option, widget);
    if (!icon) return NULL;
    pixmap = XPixmap_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!pixmap) {
        XClassDelete(icon);
        return NULL;
    }
    XIcon_pixmap(icon, 16, 16, XIconMode_Normal, XIconState_Off, pixmap);
    XClassDelete(icon);
    if (XPixmap_isNull(pixmap)) {
        XClassDelete(pixmap);
        return NULL;
    }
    return pixmap;
}

/** @brief 布局间距（对标 QCommonStyle::layoutSpacing）。
 *
 *  @details Qt 6.8 的 QCommonStyle::layoutSpacing 直接返回 -1
 *           （qcommonstyle.cpp:6229-6236，注释即「未实现」语义），
 *           由布局层回落默认间距；X 侧同口径返回 -1。基类兜底本也是
 *           -1（XStyle.c 的分派兜底），但**槽位缺失**意味着派生样式
 *           无法覆写——补齐槽位后 XFusionStyle 等可按 Qt 方式覆写。 */
static int VXCommonStyle_layoutSpacing(XStyle* self, int control1, int control2,
                                       int orientation,
                                       const XStyleOption* option,
                                       const XWidget* widget)
{
    (void)self; (void)control1; (void)control2;
    (void)orientation; (void)option; (void)widget;
    return -1;
}

/** @brief 控件 polish（对标 QCommonStyle::polish(QWidget *)）。
 *
 *  @details Qt 6.8 的 QCommonStyle::polish(QWidget *) 转调
 *           QStyle::polish(widget)（qcommonstyle.cpp:6249-6252，
 *           基类为**空实现虚函数** qstyle.cpp:434-436）。X 侧同口径：
 *           沿父类链 XClass_Parent(XStyle, EXStyle_Polish) 转调基类
 *           缺省空实现 VXStyle_polish（XStyle.c 的 class_init 挂表），
 *           回落链永不为 NULL —— XWidget_setStyle 对已 polished 控件
 *           装本类派生样式即走此链，不再段错误。 */
static void VXCommonStyle_polish(XStyle* self, XWidget* widget)
{
    if (!self || !widget) return;
    XClass_Parent(XStyle, EXStyle_Polish, void (*)(XStyle*, XWidget*))
        (self, widget);
}

/** @brief 控件 unpolish（对标 QCommonStyle::unpolish(QWidget *)）。
 *
 *  @details Qt 6.8 的 QCommonStyle::unpolish(QWidget *) 转调
 *           QStyle::unpolish(widget)（qcommonstyle.cpp:6257-6260，
 *           基类空实现虚函数 qstyle.cpp:453-455）。X 同口径：回落
 *           XStyle 基类缺省空实现 VXStyle_unpolish。 */
static void VXCommonStyle_unpolish(XStyle* self, XWidget* widget)
{
    if (!self || !widget) return;
    XClass_Parent(XStyle, EXStyle_Unpolish, void (*)(XStyle*, XWidget*))
        (self, widget);
}

/** @brief 调色板 polish（对标 QCommonStyle::polish(QPalette &)）。
 *
 *  @details Qt 6.8 的 QCommonStyle::polish(QPalette &) 转调
 *           QStyle::polish(pal)（qcommonstyle.cpp:6241-6244，基类空
 *           实现虚函数 qstyle.cpp:486-488）。X 同口径：沿父类链回落
 *           XStyle 基类缺省空实现 VXStyle_polishPalette。 */
static void VXCommonStyle_polishPalette(XStyle* self, XPalette* palette)
{
    if (!self || !palette) return;
    XClass_Parent(XStyle, EXStyle_PolishPalette, void (*)(XStyle*, XPalette*))
        (self, palette);
}

XVtable* XCommonStyle_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XCommonStyle)
    XVTABLE_INHERIT_XCLASS(XStyle);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_DrawPrimitive,
                             VXCommonStyle_drawPrimitive);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_DrawControl,
                             VXCommonStyle_drawControl);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_PixelMetric,
                             VXCommonStyle_pixelMetric);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_SizeFromContents,
                             VXCommonStyle_sizeFromContents);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_DrawComplexControl,
                             VXCommonStyle_drawComplexControl);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_StyleHint,
                             VXCommonStyle_styleHint);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_SubElementRect,
                             VXCommonStyle_subElementRect);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_SubControlRect,
                             VXCommonStyle_subControlRect);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_HitTestComplexControl,
                             VXCommonStyle_hitTestComplexControl);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_StandardIcon,
                             xcs_standardIcon);
    /* 对标 QCommonStyle 的其余覆盖族（qcommonstyle.h:43-56）：标准位图、
       布局间距、polish/unpolish 三族。缺槽不是「未实现」而是「行为退化
       为默认值」——基类兜底分别返回 NULL/0/-1，与 Qt 实际语义不等价，
       故此处补齐槽位，使派生样式可覆写（Qt 侧同名 override 语义）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_StandardPixmap,
                             VXCommonStyle_standardPixmap);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_LayoutSpacing,
                             VXCommonStyle_layoutSpacing);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_Polish,
                             VXCommonStyle_polish);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_Unpolish,
                             VXCommonStyle_unpolish);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_PolishPalette,
                             VXCommonStyle_polishPalette);
    return XVTABLE_DEFAULT;
}

void XCommonStyle_init(XCommonStyle* self)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XStyle_init(&self->m_base);
    XClassSetVtable(self, XCommonStyle);
}

XCommonStyle* XCommonStyle_create_ex(XMemoryType memory)
{
    XCommonStyle* self = (XCommonStyle*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XCommonStyle_init(self);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

#endif /* XSTYLE_ON */

#endif /* XGUI_ON */
