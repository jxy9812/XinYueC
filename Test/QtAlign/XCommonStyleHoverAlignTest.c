/**
 * @file       XCommonStyleHoverAlignTest.c
 * @brief      XCommonStyle 悬停高亮视觉通道 × Qt 6.8 QFusionStyle 对齐契约
 *             （§B8 收口，2026-11-17）。
 * @details    §B8 登记的问题是：Qt Fusion 的子控件 hover 走
 *             `highlightedGradient`（qfusionstyle.cpp:2503-2504），而本框架
 *             样式层没有 hover 高亮通道——悬停只由 XScrollBar 的
 *             m_hoverControl + XScrollBar_hoverControl 公开 API 承载（P0-67
 *             刻意不让它借按下通道表达），视觉上无高亮。
 *
 *             本轮落地的通道：`XStyleOption::m_hoverSubControl`
 *             （XStyleSC_* 位掩码，尾部追加）+ XCommonStyle 的
 *             `xcs_hoverSubHit` 唯一入口。取证（Qt 6.8.3，路径相对
 *             `qtbase/src/widgets/`）：
 *             - styles/qfusionstyle.cpp:1788-1791：
 *               `gradientStartColor = buttonColor.lighter(118)`、
 *               `gradientStopColor = buttonColor`；
 *             - :2447-2454：`highlightedGradient` 两端 =
 *               `gradientStartColor.darker(102)` /
 *               `gradientStopColor.lighter(102)`；
 *             - :2471-2474 滑块：`State_Sunken && activeSubControls &
 *               SC_ScrollBarSlider` ⇒ midColor2（= mergedColors(start, stop,
 *               40)，:2449），否则 `State_MouseOver && activeSubControls &
 *               SC_ScrollBarSlider` ⇒ highlightedGradient；
 *             - :2498-2504 SubLine：activeSubControls 命中时按下
 *               gradientStopColor、否则 highlightedGradient；
 *             - :2528-2534 AddLine：按下 gradientStopColor、悬停 midColor2；
 *             - :2400-2554 页区**没有** hover 分支（只画 Groove/Slider/
 *               SubLine/AddLine）；QCommonStyle 只负责给未命中的子控件清
 *               悬停位（styles/qcommonstyle.cpp:3336-3410）；
 *             - :806 / :1884+:1913 命令按钮与 SpinBox 步进列的悬停守卫
 *               都是 `isEnabled && State_MouseOver`；
 *             - styles/qcommonstyle.cpp:3492-3496：AutoRaise 工具按钮的
 *               悬停抬升同样要求 `State_Enabled`；
 *             - styles/qcommonstyle.cpp:1847-1851：页签形状（CE_TabBarTabShape）
 *               **只**看 `State_Selected`，无 `State_MouseOver` 分支
 *               ⇒ 页签侧不扩展（Qt 6.8 无依据）。
 *
 *             **本框架的取舍（已在 XCommonStyle.c 函数头登记为「近似」）**：
 *             Qt 的 highlightedGradient 依赖 xcs_lighter 的 per-channel
 *             口径，而 gradStart/gradStop 在浅/深主题下都会饱和到白
 *             （XCommonStyle.c 的 P0-67 偏差注），照抄会与常态逐像素相同。
 *             故悬停色取任务口径的固定比例混合：Highlight 与 Button 各半
 *             （`xcs_merged(Button, Highlight, 50)`），页区同色（Qt 无此
 *             视觉，属近似）。
 *
 *             覆盖（§B8 悬停通道：14 个样式层用例 + 3 个控件层端到端
 *             用例；§B19 追加 4 个焦点框画笔/宿主用例）：
 *             ① 悬停滑块/SubLine/AddLine/SubPage/AddPage 的像素与常态
 *                不同，且差异**只落在被点名子控件的矩形内**（未点名的
 *                子控件逐像素不变——这是「逐子控件」而非「整控件」的锁）；
 *             ② 按下优先：Sunken 时悬停不叠加（滑块与按钮各一）；
 *             ③ 禁用不亮：不 Enabled 时 MouseOver + 点名也不画悬停；
 *             ④ 鼠标移出恢复：清 MouseOver/点名后逐像素回到常态；
 *             ⑤ 旧口径兜底：m_hoverSubControl=0 + MouseOver ⇒ 仍只点亮
 *                滑块（子控件选择口径同旧；颜色为新的近似色），按钮不变；
 *             ⑥ 命令按钮（PE_PanelButtonCommand）悬停提亮 + 按下/禁用闸；
 *             ⑦ §B3 组合框/微调框子控件悬停（Qt Fusion 有、X 原无）：
 *                - 组合框悬停箭头块只亮箭头块（编辑区逐像素不变）、
 *                  悬停编辑区只亮编辑区（箭头块逐像素不变）、点名未画
 *                  子控件不亮；按下/禁用优先；离开逐像素恢复；
 *                - 微调框悬停上/下按钮各自只亮自己的半步面（另一半与
 *                  编辑区逐像素不变、1px 斜角边保持常态）；点名编辑区/
 *                  Frame 不亮；按下/禁用/步进不可用优先；离开恢复；
 *             ⑧ 字段契约：XStyleOption_init 清零、值随结构体拷贝往返；
 *             ⑨ 控件层端到端（真 XScrollBar 的 grab）：悬停事件 ⇒
 *                xsb_initOption 写 m_hoverSubControl ⇒ 按钮/滑块逐子控件
 *                点亮，指针移出后逐像素恢复。**该用例依赖 XScrollBar.c 的
 *                接线**（跨域文件，本批以 sharedEdits 交付）——接线未落地
 *                时它会明确失败，避免「通道已落地但没人填」却被全绿掩盖；
 *             ⑩ 控件层端到端（真 XComboBox / XSpinBox 的 grab）：§B3 的
 *                生产者接线——命中刷新 ⇒ m_hoverSubControl ⇒ 选项字段 ⇒
 *                逐子控件提亮；指针移出后逐像素恢复；
 *             ⑪ §B19 焦点框画笔：PE_FrameFocusRect 必须用
 *                palette.windowText() 显式 setPen（不是 ButtonText/Text，
 *                更不是调用方遗留画笔）；backgroundColor 有效时按明度
 *                取黑/白（qcommonstyle.cpp:214-229）。
 * @note       渲染口径：①~⑧ 走 `hv_renderScrollBar` / `hv_buttonPixel` /
 *             `hv_renderComplex`，把 CC_ScrollBar / CC_ComboBox /
 *             CC_SpinBox / PE_PanelButtonCommand 直接渲染到 XImage
 *             后逐像素比对（等价 grab、不建窗口）；⑨/⑩ 用真控件 +
 *             XWidget_grab（控件层端到端）。
 *             控件层「悬停事件 ⇒ 选项点名」的接线在 XScrollBar.c 的
 *             xsb_initOption（跨域改动，见交付 sharedEdits）；组合框/
 *             微调框的接线在 XComboBox.c / XAbstractSpinBox.c 的
 *             `*_updateHoverControl` + XSpinBox.c 的 paintEvent。控件层
 *             既有回归在 XScrollBarHoverAlignTest.c（本文件不改它）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XSTYLE_ON && XPALETTE_ON && XPAINTDEVICE_ON

#include "XCommonStyle.h"
#include "XStyle.h"
#include "XStyleSheetStyle.h" /* §B19 复核：QSS 转发焦点框选项不得切片。 */
#include "XStyleOption.h"
#include "XPalette.h"
#include "XColor.h"
#include "XPainter.h"
#include "XImage.h"
#include "XClass.h"
/* §B3 控件层用例的事件真投递（ENTER/LEAVE 槽接线）与真控件。 */
#include "XEvent.h"
#include "XWindowEvent.h"
#include "XCoreApplication.h"
#if XWIDGET_ON && XABSTRACTSLIDER_ON && XSCROLLBAR_ON
#include "XWidget.h"
#include "XScrollBar.h"
#endif
#if XWIDGET_ON && XCOMBOBOX_ON
#include "XComboBox.h"
#endif
#if XWIDGET_ON && XSPINBOX_ON && XABSTRACTSPINBOX_ON && XLINEEDIT_ON
#include "XSpinBox.h"
#include "XAbstractSpinBox.h"
#endif

/* ==================== 场景构造 ==================== */

/** @brief 测试调色板（Active 组；Current 会归一化到 Active）。
 *  @note  Button/Highlight 刻意取互不相同的彩色：悬停色
 *         merged(Button, Highlight, 50) 与常态（xcs_buttonColor 之后饱和
 *         到白）必须存在可判差值，否则像素断言论不出结论。 */
static XPalette hv_palette(void)
{
    XPalette p = XPalette_create();
    XPalette_setColor(&p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Button,
                      XColor_create_rgb(0x33, 0x66, 0x99, 0xFF));
    XPalette_setColor(&p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Highlight,
                      XColor_create_rgb(0xFF, 0x80, 0x00, 0xFF));
    XPalette_setColor(&p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Window,
                      XColor_create_rgb(0xEF, 0xEF, 0xEF, 0xFF));
    XPalette_setColor(&p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Light,
                      XColor_create_rgb(0xFF, 0xFF, 0xFF, 0xFF));
    XPalette_setColor(&p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Dark,
                      XColor_create_rgb(0x80, 0x80, 0x80, 0xFF));
    XPalette_setColor(&p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Base,
                      XColor_create_rgb(0xFF, 0xFF, 0xFF, 0xFF));
    XPalette_setColor(&p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Text,
                      XColor_create_rgb(0x00, 0x00, 0x00, 0xFF));
    XPalette_setColor(&p, XPaletteColorGroup_Active,
                      XPaletteColorRole_ButtonText,
                      XColor_create_rgb(0x00, 0x00, 0x00, 0xFF));
    return p;
}

/** @brief 悬停高亮的期望色：Highlight 与 Button 各半（近似口径）。
 *  通道运算与 xcs_merged 逐位同口径（int 通道、t/100 截断）：
 *  Button=#336699、Highlight=#FF8000 ⇒ #99734D。 */
#define HV_HOVER_FILL 0xFF99734DU

/** @brief 纵向滚动条 16x200 的 CC_ScrollBar 选项（两端按钮可见）。
 *
 *  绘制几何推导（XCommonStyle 的 xcs_drawScrollBar；用例里直接断言）：
 *    btn = 16（两端按钮可见）⇒ groove = (4, 16, 8, 168)；
 *    handleLen = 200*20/(100+20) = 33；travel = 167；
 *    handlePos = 50*167/100 = 83
 *    ⇒ slider = (4, 99, 8, 33)；
 *    SubLine 按钮 = (0, 0, 16, 16)、AddLine 按钮 = (0, 184, 16, 16)；
 *    SubPage 带 = (4, 16, 8, 83)、AddPage 带 = (4, 132, 8, 52)。
 *  @param palette 调色板（按值拷进选项）。
 */
static XStyleOption hv_sbOption(XPalette palette)
{
    XStyleOption opt;
    XStyleOption_init(&opt, XStyleCC_ScrollBar);
    opt.m_rect = (XRect){0, 0, 16, 200};
    opt.m_state = XStyleState_Enabled;
    opt.m_palette = palette;
    opt.m_horizontal = 0;
    opt.m_sliderMin = 0;
    opt.m_sliderMax = 100;
    opt.m_sliderValue = 50;
    opt.m_sliderPosition = 50;
    opt.m_sliderPositionSet = 1;
    opt.m_sliderSingleStep = 1;
    opt.m_sliderPageStep = 20;
    opt.m_scrollSubLine = 1;
    opt.m_scrollAddLine = 1;
    opt.m_upsideDown = 0;
    return opt;
}

/** @brief 把一次复杂控件绘制渲染到独立图像（黑底，便于看出空绘制）。 */
static void hv_renderScrollBar(XCommonStyle* style, const XStyleOption* opt,
                               XImage* img)
{
    XPainter painter;
    XImage_init_ex(img, 16, 200, XImageFormat_ARGB32);
    XImage_fill(img, 0xFF000000u);
    XPainter_init(&painter, NULL);
    if (XPainter_begin_image(&painter, img)) {
        XStyle_drawComplexControl_base((XStyle*)style, XStyleCC_ScrollBar, opt,
                                       &painter, NULL);
        XPainter_end(&painter);
    }
    XPainter_deinit(&painter);
}

/** @brief 两张同尺寸图像的差异像素数（限定在矩形内）。 */
static int hv_diffRegion(const XImage* a, const XImage* b, const XRect* r)
{
    int x;
    int y;
    int n = 0;
    for (y = r->y; y < r->y + r->height; ++y) {
        for (x = r->x; x < r->x + r->width; ++x) {
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++n;
        }
    }
    return n;
}

/** @brief 两张同尺寸图像在给定矩形**之外**的差异像素数。 */
static int hv_diffOutside(const XImage* a, const XImage* b, const XRect* keep)
{
    int x;
    int y;
    int n = 0;
    for (y = 0; y < XImage_height(a); ++y) {
        for (x = 0; x < XImage_width(a); ++x) {
            if (x >= keep->x && x < keep->x + keep->width &&
                y >= keep->y && y < keep->y + keep->height)
                continue;
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++n;
        }
    }
    return n;
}

/* 绘制几何常量（见 hv_sbOption 注释的推导）。 */
static const XRect hv_kSubLine  = {0, 0, 16, 16};
static const XRect hv_kAddLine  = {0, 184, 16, 16};
/* [2026-12-10 几何随滑块消失根修重算] 远端 546a6af2 修「滚动到底滑块
 * 整块消失」：滑块不再按整条 contentLen 算，而是只在**扣除两端按钮后的
 * 滑轨**里移动（XCommonStyle.c 的 sliderLen = contentLen - 2*按钮厚度，
 * 对标 QCommonStyle::subControlRect(CC_ScrollBar) 的 sbextent 口径）。
 * 本用例 hv_sbOption：rect 16×200、两端按钮各 16、range=100、page=20
 * ⇒ sliderLen=168、handleLen=168*20/120=28、travel=140、pos=50 ⇒
 * handlePos=70 ⇒ 滑块 {4, 86, 8, 28}；滑轨 16..184 ⇒
 * 上页区 16..86 = 70 高、下页区 114..184 = 70 高。
 * 旧常量 {4,99,8,33}/{4,16,8,83}/{4,132,8,52} 是按「整条 contentLen」
 * 的旧（有缺陷）公式推导，随根修一并订正。 */
static const XRect hv_kSlider   = {4, 86, 8, 28};
static const XRect hv_kSubPage  = {4, 16, 8, 70};
static const XRect hv_kAddPage  = {4, 114, 8, 70};

/* ==================== ① 逐子控件悬停高亮 ==================== */

/** @brief 悬停滑块：滑块矩形内像素全变、矩形外逐像素不变。
 *  Qt 依据：`State_MouseOver && activeSubControls & SC_ScrollBarSlider`
 *  ⇒ highlightedGradient（qfusionstyle.cpp:2471-2474）。 */
XQ_TEST(XCommonStyle, scrollBarHoverSliderOnly)
{
    XCommonStyle* style = XCommonStyle_create();
    XPalette palette = hv_palette();
    XStyleOption opt = hv_sbOption(palette);
    XImage base;
    XImage hover;
    int inside;
    int outside;

    XQ_REQUIRE(style != NULL);
    hv_renderScrollBar(style, &opt, &base);
    XQ_EQ_I64(XImage_pixel(&base, 7, 110), 0xFFFFFFFFu); /* 常态 = 白（饱和）。 */

    opt.m_state |= XStyleState_MouseOver;
    opt.m_hoverSubControl = (uint32_t)XStyleSC_ScrollBarSlider;
    hv_renderScrollBar(style, &opt, &hover);
    XQ_EQ_I64(XImage_pixel(&hover, 7, 110), HV_HOVER_FILL);

    inside = hv_diffRegion(&base, &hover, &hv_kSlider);
    outside = hv_diffOutside(&base, &hover, &hv_kSlider);
    /* 滑块整块换色（含四周描边）：步骤 6 外框用 alphaOutline（α180）、
     * 步骤 7 内框用 innerContrastLine（白 α30），二者都是**半透明**笔
     * （Qt 6.8 qfusionstyle.cpp:2470 / :2482），描边像素色随底层填充
     * 变化 ⇒ 悬停时 8×33 全部像素都与常态不同。此前步骤 6/7 漏设画笔，
     * 描边沿用不透明黑，才出现「外框像素与常态相同」的旧口径。 */
    XQ_CHECK_MSG(inside == hv_kSlider.width * hv_kSlider.height,
                 "悬停滑块应换掉整块像素（差异 %d / %d）", inside,
                 hv_kSlider.width * hv_kSlider.height);
    XQ_CHECK_MSG(outside == 0,
                 "悬停滑块不得影响其它子控件（矩形外差异 %d）", outside);

    XClassDeinit(&base);
    XClassDeinit(&hover);
    XClassDelete((XClass*)style);
}

/** @brief 悬停两端按钮：只该按钮变、滑块与另一按钮不变；两按钮各自
 *         独立点亮（悬停色**同色**——Qt 的 SubLine=highlightedGradient /
 *         AddLine=midColor2 不对称在本框架的近似口径下统一为 hoverFill，
 *         本用例不断言两色不同）。
 *  Qt 依据：qfusionstyle.cpp:2498-2504 / :2528-2534。 */
XQ_TEST(XCommonStyle, scrollBarHoverButtonsIndependent)
{
    XCommonStyle* style = XCommonStyle_create();
    XPalette palette = hv_palette();
    XStyleOption opt = hv_sbOption(palette);
    XImage base;
    XImage sub;
    XImage add;
    XImage none;

    XQ_REQUIRE(style != NULL);
    hv_renderScrollBar(style, &opt, &base);

    /* ① 悬停 SubLine（起始按钮）：只 SubLine 矩形内变。 */
    opt.m_state |= XStyleState_MouseOver;
    opt.m_hoverSubControl = (uint32_t)XStyleSC_ScrollBarSubLine;
    hv_renderScrollBar(style, &opt, &sub);
    XQ_EQ_I64(XImage_pixel(&sub, 1, 1), HV_HOVER_FILL);
    XQ_CHECK_MSG(hv_diffRegion(&base, &sub, &hv_kSubLine) > 0,
                 "悬停 SubLine 应有像素变化");
    XQ_CHECK_MSG(hv_diffOutside(&base, &sub, &hv_kSubLine) == 0,
                 "悬停 SubLine 不得改其它区域（滑块/AddLine/页区）");

    /* ② 悬停 AddLine（结束按钮）：只 AddLine 矩形内变。 */
    opt.m_hoverSubControl = (uint32_t)XStyleSC_ScrollBarAddLine;
    hv_renderScrollBar(style, &opt, &add);
    XQ_EQ_I64(XImage_pixel(&add, 1, 185), HV_HOVER_FILL);
    XQ_CHECK_MSG(hv_diffRegion(&base, &add, &hv_kAddLine) > 0,
                 "悬停 AddLine 应有像素变化");
    XQ_CHECK_MSG(hv_diffOutside(&base, &add, &hv_kAddLine) == 0,
                 "悬停 AddLine 不得改其它区域（滑块/SubLine/页区）");

    /* ③ 点名到按钮时滑块必须**不**亮（P0-67 的 option 级反向锁：
     *    悬停不得借按下通道，也不得被整体 MouseOver 误点亮）。 */
    XQ_EQ_I64(hv_diffRegion(&base, &sub, &hv_kSlider), 0);
    XQ_EQ_I64(hv_diffRegion(&base, &add, &hv_kSlider), 0);

    /* ④ 两按钮各自独立：互不点亮（差异仅来自自身矩形）。 */
    XQ_CHECK_MSG(XImage_pixel(&sub, 1, 185) == XImage_pixel(&base, 1, 185),
                 "悬停 SubLine 不得点亮 AddLine");
    XQ_CHECK_MSG(XImage_pixel(&add, 1, 1) == XImage_pixel(&base, 1, 1),
                 "悬停 AddLine 不得点亮 SubLine");

    /* ⑤ 点名到**未画**的子控件（Groove）时任何子控件都不高亮
     *    （Qt：activeSubControls 没点名 ⇒ 清悬停位，
     *    qcommonstyle.cpp:3336-3410）。 */
    opt.m_hoverSubControl = (uint32_t)XStyleSC_ScrollBarGroove;
    hv_renderScrollBar(style, &opt, &none);
    XQ_EQ_I64(hv_diffOutside(&base, &none, &(XRect){0, 0, 0, 0}), 0);

    XClassDeinit(&base);
    XClassDeinit(&sub);
    XClassDeinit(&add);
    XClassDeinit(&none);
    XClassDelete((XClass*)style);
}

/** @brief 悬停页区（SubPage/AddPage）：页带内变、页带外不变。
 *  @note Qt Fusion 的 CC_ScrollBar **没有**页区 hover 分支
 *        （qfusionstyle.cpp:2400-2554），本框架按任务口径以同一近似色
 *        给页区反馈——该用例锁的是「近似通道存在且逐子控件隔离」，
 *        不是 Qt 取值（见文件头与 XCommonStyle.c 的「近似」登记）。 */
XQ_TEST(XCommonStyle, scrollBarHoverPages)
{
    XCommonStyle* style = XCommonStyle_create();
    XPalette palette = hv_palette();
    XStyleOption opt = hv_sbOption(palette);
    XImage base;
    XImage sub;
    XImage add;

    XQ_REQUIRE(style != NULL);
    hv_renderScrollBar(style, &opt, &base);

    opt.m_state |= XStyleState_MouseOver;
    opt.m_hoverSubControl = (uint32_t)XStyleSC_ScrollBarSubPage;
    hv_renderScrollBar(style, &opt, &sub);
    XQ_EQ_I64(XImage_pixel(&sub, 5, 40), HV_HOVER_FILL);
    XQ_CHECK_MSG(hv_diffRegion(&base, &sub, &hv_kSubPage) > 0,
                 "悬停 SubPage 应有像素变化");
    XQ_CHECK_MSG(hv_diffOutside(&base, &sub, &hv_kSubPage) == 0,
                 "悬停 SubPage 不得改滑块/按钮/另一页区");

    opt.m_hoverSubControl = (uint32_t)XStyleSC_ScrollBarAddPage;
    hv_renderScrollBar(style, &opt, &add);
    XQ_EQ_I64(XImage_pixel(&add, 5, 160), HV_HOVER_FILL);
    XQ_CHECK_MSG(hv_diffRegion(&base, &add, &hv_kAddPage) > 0,
                 "悬停 AddPage 应有像素变化");
    XQ_CHECK_MSG(hv_diffOutside(&base, &add, &hv_kAddPage) == 0,
                 "悬停 AddPage 不得改滑块/按钮/另一页区");

    XClassDeinit(&base);
    XClassDeinit(&sub);
    XClassDeinit(&add);
    XClassDelete((XClass*)style);
}

/* ==================== ② 按下优先 ==================== */

/** @brief Sunken 优先于悬停：按下滑块/按钮时 MouseOver + 点名不得改变
 *         任何像素。
 *  Qt 依据：滑块先判 `State_Sunken && activeSubControls & Slider`
 *  ⇒ midColor2（qfusionstyle.cpp:2471-2472），SubLine/AddLine 同理
 *  （:2499-2500 / :2529-2530）——按下分支先于悬停分支。 */
XQ_TEST(XCommonStyle, scrollBarHoverPressedPriority)
{
    XCommonStyle* style = XCommonStyle_create();
    XPalette palette = hv_palette();
    XStyleOption pressed = hv_sbOption(palette);
    XStyleOption pressedHover;
    XImage a;
    XImage b;
    XImage c;
    XImage d;

    XQ_REQUIRE(style != NULL);

    /* ① 按下滑块：Sunken（无悬停）vs Sunken + MouseOver + 点名滑块。 */
    pressed.m_state |= XStyleState_Sunken;
    hv_renderScrollBar(style, &pressed, &a);
    pressedHover = pressed;
    pressedHover.m_state |= XStyleState_MouseOver;
    pressedHover.m_hoverSubControl = (uint32_t)XStyleSC_ScrollBarSlider;
    hv_renderScrollBar(style, &pressedHover, &b);
    XQ_CHECK_MSG(hv_diffOutside(&a, &b, &(XRect){0, 0, 0, 0}) == 0,
                 "按下滑块时悬停不得叠加任何像素变化");
    XQ_CHECK_MSG(XImage_pixel(&b, 7, 110) != HV_HOVER_FILL,
                 "按下滑块应保持按下色而非悬停色");

    /* ② 按下 AddLine：Sunken + 按下通道(dir=2) vs 再加悬停点名。 */
    pressed.m_state |= XStyleState_On;
    pressed.m_scrollActiveSub = 1;
    pressed.m_scrollActiveDir = 2;
    hv_renderScrollBar(style, &pressed, &c);
    pressedHover = pressed;
    pressedHover.m_state |= XStyleState_MouseOver;
    pressedHover.m_hoverSubControl = (uint32_t)XStyleSC_ScrollBarAddLine;
    hv_renderScrollBar(style, &pressedHover, &d);
    XQ_CHECK_MSG(hv_diffOutside(&c, &d, &(XRect){0, 0, 0, 0}) == 0,
                 "按下 AddLine 时悬停不得叠加任何像素变化");
    XQ_CHECK_MSG(XImage_pixel(&d, 1, 185) != HV_HOVER_FILL,
                 "按下 AddLine 应保持按下色而非悬停色");

    XClassDeinit(&a);
    XClassDeinit(&b);
    XClassDeinit(&c);
    XClassDeinit(&d);
    XClassDelete((XClass*)style);
}

/* ==================== ③ 禁用不亮 ==================== */

/** @brief 禁用态不画悬停：无 Enabled 时即便 MouseOver + 逐子控件点名，
 *         渲染结果与「禁用常态」逐像素相同（Qt：`isEnabled && State_MouseOver`，
 *         qfusionstyle.cpp:806 / :2470-2474 的祖先守卫 + :806 同款）。 */
XQ_TEST(XCommonStyle, scrollBarHoverDisabled)
{
    XCommonStyle* style = XCommonStyle_create();
    XPalette palette = hv_palette();
    XStyleOption off = hv_sbOption(palette);
    XStyleOption offHover;
    XStyleOption on = hv_sbOption(palette);
    XImage disabled;
    XImage disabledHover;
    XImage enabledBase;

    XQ_REQUIRE(style != NULL);

    off.m_state = 0; /* 禁用（无 Enabled）。 */
    hv_renderScrollBar(style, &off, &disabled);
    offHover = off;
    offHover.m_state = XStyleState_MouseOver;
    offHover.m_hoverSubControl = (uint32_t)XStyleSC_ScrollBarSlider;
    hv_renderScrollBar(style, &offHover, &disabledHover);
    XQ_CHECK_MSG(hv_diffOutside(&disabled, &disabledHover,
                                &(XRect){0, 0, 0, 0}) == 0,
                 "禁用态悬停不得改变任何像素");
    XQ_CHECK_MSG(XImage_pixel(&disabledHover, 7, 110) != HV_HOVER_FILL,
                 "禁用态不得画悬停色");

    /* 反证：同一选项启用后悬停必须可见（否则上面的「不变」无意义）。 */
    on.m_state |= XStyleState_MouseOver;
    on.m_hoverSubControl = (uint32_t)XStyleSC_ScrollBarSlider;
    hv_renderScrollBar(style, &on, &enabledBase);
    XQ_EQ_I64(XImage_pixel(&enabledBase, 7, 110), HV_HOVER_FILL);

    XClassDeinit(&disabled);
    XClassDeinit(&disabledHover);
    XClassDeinit(&enabledBase);
    XClassDelete((XClass*)style);
}

/* ==================== ④ 移出恢复 ==================== */

/** @brief 悬停结束（清 MouseOver + 清点名）后逐像素回到常态。
 *  对应控件层的 HoverLeave ⇒ m_hoverControl = SC_None
 *  （QScrollBarPrivate::updateHoverControl，qscrollbar.cpp:161-173）。 */
XQ_TEST(XCommonStyle, scrollBarHoverLeaveRestores)
{
    XCommonStyle* style = XCommonStyle_create();
    XPalette palette = hv_palette();
    XStyleOption opt = hv_sbOption(palette);
    XImage base;
    XImage hover;
    XImage restored;

    XQ_REQUIRE(style != NULL);
    hv_renderScrollBar(style, &opt, &base);

    opt.m_state |= XStyleState_MouseOver;
    opt.m_hoverSubControl = (uint32_t)XStyleSC_ScrollBarSlider;
    hv_renderScrollBar(style, &opt, &hover);
    XQ_CHECK_MSG(hv_diffOutside(&base, &hover, &(XRect){0, 0, 0, 0}) > 0,
                 "悬停态必须与常态不同（否则下面的恢复断言无意义）");

    opt.m_state &= ~(uint32_t)XStyleState_MouseOver;
    opt.m_hoverSubControl = 0;
    hv_renderScrollBar(style, &opt, &restored);
    XQ_CHECK_MSG(hv_diffOutside(&base, &restored, &(XRect){0, 0, 0, 0}) == 0,
                 "鼠标移出后应逐像素恢复常态");

    XClassDeinit(&base);
    XClassDeinit(&hover);
    XClassDeinit(&restored);
    XClassDelete((XClass*)style);
}

/* ==================== ⑤ 旧口径兜底 ==================== */

/** @brief m_hoverSubControl = 0（本字段落地前的旧调用点）+ MouseOver
 *         ⇒ 仍只点亮滑块、按钮不变。
 *  @details 这是「兼容」而非 Qt 语义：Qt 的 activeSubControls 不会为空
 *           却仍带 MouseOver（QScrollBar::paintEvent 总会填 hoverControl），
 *           但本框架的既有调用点/手搓选项可能只置 MouseOver。兼容的只是
 *           **子控件选择口径**（哪一块亮）；高亮**颜色**已换成本轮的近似
 *           口径（旧 highlightedGradient 在本框架恒为白、与常态同色），
 *           故旧调用点的悬停像素会变——本用例断言的正是新色。回归锁对应
 *           §B8 的 hoverDoesNotDarkenButton（悬停滑块不得把 SubLine 画成
 *           按下）。 */
XQ_TEST(XCommonStyle, scrollBarHoverLegacyWholeWidget)
{
    XCommonStyle* style = XCommonStyle_create();
    XPalette palette = hv_palette();
    XStyleOption opt = hv_sbOption(palette);
    XImage base;
    XImage legacy;

    XQ_REQUIRE(style != NULL);
    hv_renderScrollBar(style, &opt, &base);

    opt.m_state |= XStyleState_MouseOver;
    opt.m_hoverSubControl = 0;
    hv_renderScrollBar(style, &opt, &legacy);
    XQ_EQ_I64(XImage_pixel(&legacy, 7, 110), HV_HOVER_FILL);
    /* 整块（含半透明外框/内框描边）随底层填充换色，口径同
     * scrollBarHoverSliderOnly：Qt 6.8 qfusionstyle.cpp:2470 / :2482
     * 的外框 alphaOutline 与内框 innerContrastLine 都是半透明笔。 */
    XQ_EQ_I64(hv_diffRegion(&base, &legacy, &hv_kSlider),
              hv_kSlider.width * hv_kSlider.height);
    XQ_EQ_I64(hv_diffRegion(&base, &legacy, &hv_kSubLine), 0);
    XQ_EQ_I64(hv_diffRegion(&base, &legacy, &hv_kAddLine), 0);
    XQ_EQ_I64(hv_diffRegion(&base, &legacy, &hv_kSubPage), 0);
    XQ_EQ_I64(hv_diffRegion(&base, &legacy, &hv_kAddPage), 0);

    XClassDeinit(&base);
    XClassDeinit(&legacy);
    XClassDelete((XClass*)style);
}

/* ==================== ⑥ 命令按钮悬停 ==================== */

/** @brief 渲染一次 PE_PanelButtonCommand 到独立图像并返回 (x,y) 像素。 */
static uint32_t hv_buttonPixel(XCommonStyle* style, XPalette palette,
                               uint32_t state, int x, int y)
{
    XStyleOption opt;
    XImage img;
    XPainter painter;
    uint32_t px = 0u;
    XStyleOption_init(&opt, XStylePE_PanelButtonCommand);
    opt.m_rect = (XRect){0, 0, 40, 24};
    opt.m_state = state;
    opt.m_palette = palette;
    XImage_init_ex(&img, 40, 24, XImageFormat_ARGB32);
    XImage_fill(&img, 0xFF000000u);
    XPainter_init(&painter, NULL);
    if (XPainter_begin_image(&painter, &img)) {
        XStyle_drawPrimitive_base((XStyle*)style, XStylePE_PanelButtonCommand,
                                  &opt, &painter, NULL);
        XPainter_end(&painter);
        px = XImage_pixel(&img, x, y);
    }
    XPainter_deinit(&painter);
    XClassDeinit(&img);
    return px;
}

/** @brief 命令按钮悬停提亮 + 按下优先 + 禁用不亮。
 *  Qt 依据：`qt_fusion_gradient(rect, (isEnabled && option->state &
 *  State_MouseOver) ? buttonColor : buttonColor.darker(104))`
 *  （qfusionstyle.cpp:806）——悬停把面渐变基底抬回 buttonColor（相对
 *  非悬停约 104%）；isDown 分支（:808）优先；禁用不参与悬停。
 *  本基类常态底 = Button 本色 ⇒ 悬停取 lighter(Button, 104)：
 *  Button#336699 ⇒ 每通道 +4% 余量后饱和成白（xcs_lighter 的 per-channel
 *  口径），因此这里用 #EFEFEF/白 的默认主题色断言，差值可判。 */
XQ_TEST(XCommonStyle, buttonHoverHighlight)
{
    XCommonStyle* style = XCommonStyle_create();
    XPalette palette = hv_palette();
    uint32_t normal;
    uint32_t hovered;
    uint32_t sunken;
    uint32_t sunkenHover;
    uint32_t disabled;
    uint32_t disabledHover;

    XQ_REQUIRE(style != NULL);
    /* 本用例改用默认浅色主题的 Button（#EFEFEF）：xcs_buttonColor 不参与
     * PE_PanelButtonCommand，lighter(#EFEFEF,104) = 白，差 16/通道。 */
    XPalette_setColor(&palette, XPaletteColorGroup_Active,
                      XPaletteColorRole_Button,
                      XColor_create_rgb(0xEF, 0xEF, 0xEF, 0xFF));

    normal = hv_buttonPixel(style, palette, XStyleState_Enabled, 20, 12);
    hovered = hv_buttonPixel(style, palette,
                             XStyleState_Enabled | XStyleState_MouseOver,
                             20, 12);
    XQ_EQ_I64(normal, 0xFFEFEFEFu);
    XQ_EQ_I64(hovered, 0xFFFFFFFFu);
    XQ_CHECK_MSG(normal != hovered, "悬停必须提亮按钮面");

    /* 按下优先：Sunken + MouseOver 与 Sunken 同色。 */
    sunken = hv_buttonPixel(style, palette,
                            XStyleState_Enabled | XStyleState_Sunken, 20, 12);
    sunkenHover = hv_buttonPixel(style, palette,
                                 XStyleState_Enabled | XStyleState_Sunken |
                                     XStyleState_MouseOver, 20, 12);
    XQ_EQ_I64(sunkenHover, sunken);
    XQ_CHECK_MSG(sunken != hovered, "按下色必须区别于悬停色");

    /* 禁用不亮：无 Enabled 时 MouseOver 不改像素。 */
    disabled = hv_buttonPixel(style, palette, 0u, 20, 12);
    disabledHover = hv_buttonPixel(style, palette, XStyleState_MouseOver,
                                   20, 12);
    XQ_EQ_I64(disabledHover, disabled);
    XQ_EQ_I64(disabled, 0xFFEFEFEFu);

    /* 边框不变：悬停只换面，不换 Light/Dark 斜面（Qt 的边框与悬停无关）。 */
    XQ_EQ_I64(hv_buttonPixel(style, palette,
                             XStyleState_Enabled | XStyleState_MouseOver, 0,
                             12),
              hv_buttonPixel(style, palette, XStyleState_Enabled, 0, 12));

    XClassDelete((XClass*)style);
}

/* ==================== ⑦ 组合框 / 微调框子控件悬停（§B3） ==================== */

/** @brief 组合框 100x30 的 CC_ComboBox 选项（frame 开、非可编辑）。
 *  绘制几何（xcs_drawComboBox，用例里逐条断言）：箭头块 = 右端 16px
 *  整列 (84,0,16,30)；编辑区悬停面 = 箭头块之外的内圈 (1,1,83,28)。
 *  箭头三角（xcs_drawArrow：cx=92、cy=15、hw=hh=5）占 (87..97,10..20)，
 *  故箭头面采样点取 (86,4) —— 块内、三角外。 */
static XStyleOption hv_comboOption(XPalette palette)
{
    XStyleOption opt;
    XStyleOption_init(&opt, XStyleCC_ComboBox);
    opt.m_rect = (XRect){0, 0, 100, 30};
    opt.m_state = XStyleState_Enabled;
    opt.m_palette = palette;
    /* 组合框的 frame 经 m_spinFrame 承载（与 XComboBox.c 的填值同字段）。 */
    opt.m_spinFrame = true;
    opt.m_text = "";
    return opt;
}

/** @brief 微调框 80x40 的 CC_SpinBox 选项（frame 开、上下箭头、两步可用）。
 *  几何取自样式自身（用例用 subControlRect 求出上/下半矩形再断言数值），
 *  避免测试写死像素与绘制分叉。 */
static XStyleOption hv_spinOption(XPalette palette)
{
    XStyleOption opt;
    XStyleOption_init(&opt, XStyleCC_SpinBox);
    opt.m_rect = (XRect){0, 0, 80, 40};
    opt.m_state = XStyleState_Enabled;
    opt.m_palette = palette;
    opt.m_spinFrame = true;
    opt.m_spinSymbols = 0;        /* UpDownArrows。 */
    opt.m_spinStepEnabled = 0x03; /* StepUpEnabled | StepDownEnabled。 */
    opt.m_spinActiveUp = false;
    opt.m_spinActiveDown = false;
    return opt;
}

/** @brief 把一次复杂控件绘制渲染到独立图像（黑底，便于看出空绘制）。 */
static void hv_renderComplex(XCommonStyle* style, int cc,
                             const XStyleOption* opt, XImage* img, int w, int h)
{
    XPainter painter;
    XImage_init_ex(img, w, h, XImageFormat_ARGB32);
    XImage_fill(img, 0xFF000000u);
    XPainter_init(&painter, NULL);
    if (XPainter_begin_image(&painter, img)) {
        XStyle_drawComplexControl_base((XStyle*)style, cc, opt, &painter,
                                       NULL);
        XPainter_end(&painter);
    }
    XPainter_deinit(&painter);
}

/** @brief §B3 组合框/微调框的「悬停提亮面」期望色。
 *  @details 组合框箭头/编辑区与微调框半步共用 XCommonStyle 的
 *           `xcs_hoverFace(Button)`：Qt 的 hover/normal 相对比 104%
 *           （PE_PanelButtonCommand，qfusionstyle.cpp:806——常态基色是
 *           `buttonColor.darker(104)`，悬停回到 `buttonColor`，故比值为
 *           104/100；本框架逐通道按 `c*104/100` 抬升并钳到 255）。
 *           测试调色板 Button=#336699 ⇒ 每通道 `c*104/100`：
 *           51→53(0x35)、102→106(0x6A)、153→159(0x9F) ⇒ #356A9F。
 *           若公式改成饱和型（如既有按钮的 lighter(104)）或改了比值，
 *           下面「常态 vs 悬停」的逐像素断言立刻失败。 */
#define HV_HOVER_FACE 0xFF356A9Fu

/** @brief 组合框：悬停箭头块只提亮箭头块，编辑区逐像素不变。
 *  Qt 依据：非可编辑分支把面板交给 PE_PanelButtonCommand（整块分支
 *  qfusionstyle.cpp:2636-2646），悬停时
 *  `buttonOption.state = comboBox->state & (... State_MouseOver ...)`
 *  （:2640），该原语的悬停面是
 *  `(isEnabled && State_MouseOver) ? buttonColor : buttonColor.darker(104)`
 *  （:806）。 */
XQ_TEST(XCommonStyle, comboBoxHoverArrowOnly)
{
    XCommonStyle* style = XCommonStyle_create();
    XPalette palette = hv_palette();
    XStyleOption opt = hv_comboOption(palette);
    XImage base;
    XImage hover;
    int inside;
    int outside;

    XQ_REQUIRE(style != NULL);
    hv_renderComplex(style, XStyleCC_ComboBox, &opt, &base, 100, 30);
    /* 常态：箭头面 = Button 本色（既有像素口径不变）。 */
    XQ_EQ_I64(XImage_pixel(&base, 86, 4), 0xFF336699u);

    opt.m_state |= XStyleState_MouseOver;
    opt.m_hoverSubControl = (uint32_t)XStyleSC_ComboBoxArrow;
    hv_renderComplex(style, XStyleCC_ComboBox, &opt, &hover, 100, 30);
    XQ_EQ_I64(XImage_pixel(&hover, 86, 4), HV_HOVER_FACE);

    inside = hv_diffRegion(&base, &hover, &(XRect){84, 0, 16, 30});
    outside = hv_diffOutside(&base, &hover, &(XRect){84, 0, 16, 30});
    XQ_CHECK_MSG(inside > 0, "悬停箭头块应有像素变化（差异 %d）", inside);
    XQ_CHECK_MSG(outside == 0,
                 "悬停箭头块不得改编辑区/边框（块外差异 %d）", outside);
    /* 反证编辑区：悬停箭头时编辑区像素与常态逐一相同。 */
    XQ_EQ_I64(XImage_pixel(&hover, 20, 15), XImage_pixel(&base, 20, 15));

    XClassDeinit(&base);
    XClassDeinit(&hover);
    XClassDelete((XClass*)style);
}

/** @brief 组合框：悬停编辑区只提亮编辑区，箭头块逐像素不变。
 *  @note Qt 的**可编辑**分支只把面板按钮裁到箭头块、编辑区不画悬停
 *        （qfusionstyle.cpp:2608-2614）；本框架的组合框恒为行编辑式外观，
 *        编辑区（非箭头区）按非可编辑分支的整块面板口径给同一悬停面，
 *        属任务口径（「在编辑区→编辑区亮」）下的**近似**，可编辑组合框
 *        由控件侧不点名该位关掉（XComboBox_updateHoverControl）。 */
XQ_TEST(XCommonStyle, comboBoxHoverFieldOnly)
{
    XCommonStyle* style = XCommonStyle_create();
    XPalette palette = hv_palette();
    XStyleOption opt = hv_comboOption(palette);
    XImage base;
    XImage hover;
    int inside;
    int outside;

    XQ_REQUIRE(style != NULL);
    hv_renderComplex(style, XStyleCC_ComboBox, &opt, &base, 100, 30);
    /* 常态：编辑区不铺面（frame 只画 1px 四边）⇒ 黑底。 */
    XQ_EQ_I64(XImage_pixel(&base, 20, 15), 0xFF000000u);

    opt.m_state |= XStyleState_MouseOver;
    opt.m_hoverSubControl = (uint32_t)XStyleSC_ComboBoxEditField;
    hv_renderComplex(style, XStyleCC_ComboBox, &opt, &hover, 100, 30);
    XQ_EQ_I64(XImage_pixel(&hover, 20, 15), HV_HOVER_FACE);

    inside = hv_diffRegion(&base, &hover, &(XRect){1, 1, 83, 28});
    outside = hv_diffOutside(&base, &hover, &(XRect){1, 1, 83, 28});
    XQ_CHECK_MSG(inside > 0, "悬停编辑区应有像素变化（差异 %d）", inside);
    XQ_CHECK_MSG(outside == 0,
                 "悬停编辑区不得改箭头块/边框（区域外差异 %d）", outside);
    /* 反证箭头块：逐像素与常态一致。 */
    XQ_EQ_I64(XImage_pixel(&hover, 86, 4), XImage_pixel(&base, 86, 4));

    /* 点名到**未画**的子控件（弹出列表）⇒ 任何区域都不亮
     * （Qt：activeSubControls 未点名 ⇒ 清悬停位，qcommonstyle.cpp:
     * 3336-3410 的逐子控件清位纪律）。 */
    opt.m_hoverSubControl = (uint32_t)XStyleSC_ComboBoxListBoxPopup;
    /* 复用图像前必须先收掉上一张（XImage_init_ex 只用于首次初始化，
     * 直接覆盖会漏掉旧 m_data；复用口径是 XImage_reinit_ex）。
     * 既有用例每张图只渲染一次，故无此步。 */
    XClassDeinit(&hover);
    hv_renderComplex(style, XStyleCC_ComboBox, &opt, &hover, 100, 30);
    XQ_EQ_I64(hv_diffOutside(&base, &hover, &(XRect){0, 0, 0, 0}), 0);

    XClassDeinit(&base);
    XClassDeinit(&hover);
    XClassDelete((XClass*)style);
}

/** @brief 组合框：按下(Sunken)/禁用优先于悬停；离开恢复。
 *  Qt 依据：`if (sunken) { buttonOption.state |= State_Sunken;
 *  buttonOption.state &= ~State_MouseOver; }`（qfusionstyle.cpp:
 *  2641-2644）——弹层打开/按下时悬停位被清；禁用闸是
 *  `State_Enabled`（xcs_hoverSubHit 内含同款守卫）。 */
XQ_TEST(XCommonStyle, comboBoxHoverPressedDisabledLeave)
{
    XCommonStyle* style = XCommonStyle_create();
    XPalette palette = hv_palette();
    XStyleOption normal = hv_comboOption(palette);
    XStyleOption pressed;
    XStyleOption disabled;
    XImage base;
    XImage a;
    XImage b;

    XQ_REQUIRE(style != NULL);
    hv_renderComplex(style, XStyleCC_ComboBox, &normal, &base, 100, 30);

    /* ① 按下优先：Sunken（无悬停）vs Sunken+MouseOver+点名箭头。 */
    pressed = normal;
    pressed.m_state |= XStyleState_Sunken | XStyleState_On;
    hv_renderComplex(style, XStyleCC_ComboBox, &pressed, &a, 100, 30);
    pressed.m_state |= XStyleState_MouseOver;
    pressed.m_hoverSubControl = (uint32_t)XStyleSC_ComboBoxArrow;
    hv_renderComplex(style, XStyleCC_ComboBox, &pressed, &b, 100, 30);
    XQ_EQ_I64(hv_diffOutside(&a, &b, &(XRect){0, 0, 0, 0}), 0);
    XQ_CHECK(XImage_pixel(&b, 86, 4) != HV_HOVER_FACE);

    /* ② 禁用不亮：无 Enabled 时 MouseOver+点名不改任何像素。 */
    disabled = normal;
    disabled.m_state = 0;
    /* 复用图像前先收掉上一张（XImage_init_ex 只用于首次初始化）。 */
    XClassDeinit(&a);
    XClassDeinit(&b);
    hv_renderComplex(style, XStyleCC_ComboBox, &disabled, &a, 100, 30);
    disabled.m_state = XStyleState_MouseOver;
    disabled.m_hoverSubControl = (uint32_t)XStyleSC_ComboBoxArrow;
    hv_renderComplex(style, XStyleCC_ComboBox, &disabled, &b, 100, 30);
    XQ_EQ_I64(hv_diffOutside(&a, &b, &(XRect){0, 0, 0, 0}), 0);

    /* 反证：同一选项启用后悬停可见（否则上面的「不变」无意义）。 */
    normal.m_state |= XStyleState_MouseOver;
    normal.m_hoverSubControl = (uint32_t)XStyleSC_ComboBoxArrow;
    XClassDeinit(&a);
    XClassDeinit(&b);
    hv_renderComplex(style, XStyleCC_ComboBox, &normal, &a, 100, 30);
    XQ_EQ_I64(XImage_pixel(&a, 86, 4), HV_HOVER_FACE);

    /* ③ 离开恢复：清 MouseOver + 清点名 ⇒ 逐像素回常态。 */
    normal.m_state &= ~(uint32_t)XStyleState_MouseOver;
    normal.m_hoverSubControl = 0;
    XClassDeinit(&b);
    hv_renderComplex(style, XStyleCC_ComboBox, &normal, &b, 100, 30);
    XQ_EQ_I64(hv_diffOutside(&base, &b, &(XRect){0, 0, 0, 0}), 0);

    XClassDeinit(&base);
    XClassDeinit(&a);
    XClassDeinit(&b);
    XClassDelete((XClass*)style);
}

/** @brief 微调框：悬停上/下按钮各自只亮自己的半步（编辑区不变）。
 *  Qt 依据：`upIsActive = (activeSubControls == SC_SpinBoxUp)` /
 *  `downIsActive = ...`、`hover = isEnabled && (state & State_MouseOver)`
 *  （qfusionstyle.cpp:1884-1887），命中时
 *  `fillRect(upRect.adjusted(0,-1,0,0), innerContrastLine())`
 *  （上按钮 :1928-1932；下端同构 :1935-1939）。
 *  本框架的提亮面取 Qt 的相对提亮 104%（`xcs_hoverFace(Button)`，同
 *  :806 的 hover/normal 比；理由见 XCommonStyle.c 的 xcs_hoverFace 注），
 *  只铺半步的**面**（内缩 1px，保住 1px 斜角边）。 */
XQ_TEST(XCommonStyle, spinBoxHoverHalves)
{
    XCommonStyle* style = XCommonStyle_create();
    XPalette palette = hv_palette();
    XStyleOption opt = hv_spinOption(palette);
    XRect up;
    XRect down;
    XRect edit;
    XImage base;
    XImage hover;
    uint32_t upPx;

    XQ_REQUIRE(style != NULL);
    /* 几何取自样式自身（与绘制同源），并断言数值以锁住坐标。 */
    up = XStyle_subControlRect_base((XStyle*)style, XStyleCC_SpinBox, &opt,
                                    XStyleSC_SpinBoxUp, NULL);
    down = XStyle_subControlRect_base((XStyle*)style, XStyleCC_SpinBox, &opt,
                                      XStyleSC_SpinBoxDown, NULL);
    edit = XStyle_subControlRect_base((XStyle*)style, XStyleCC_SpinBox, &opt,
                                      XStyleSC_SpinBoxEditField, NULL);
    /* 80x40、fw=2 ⇒ bh=18、bw=min(28,20)=20、bx=58、by=2。 */
    XQ_EQ_I64(up.x, 58);
    XQ_EQ_I64(up.y, 2);
    XQ_EQ_I64(up.width, 20);
    XQ_EQ_I64(up.height, 18);
    XQ_EQ_I64(down.y, 20);
    XQ_EQ_I64(edit.width, 56);

    /* MouseOver 但未点名：半步维持常态（悬停位不透给 bevel 原语）。 */
    opt.m_state |= XStyleState_MouseOver;
    hv_renderComplex(style, XStyleCC_SpinBox, &opt, &base, 80, 40);
    XQ_EQ_I64(XImage_pixel(&base, 61, 5), 0xFF336699u);
    XQ_EQ_I64(XImage_pixel(&base, 61, 23), 0xFF336699u);
    upPx = XImage_pixel(&base, 20, 20); /* 编辑区（frame 内圈外的空地）。 */

    /* ① 悬停上按钮：上半面亮、下半与编辑区逐像素不变。 */
    opt.m_hoverSubControl = (uint32_t)XStyleSC_SpinBoxUp;
    hv_renderComplex(style, XStyleCC_SpinBox, &opt, &hover, 80, 40);
    XQ_EQ_I64(XImage_pixel(&hover, 61, 5), HV_HOVER_FACE);
    XQ_EQ_I64(XImage_pixel(&hover, 61, 23), 0xFF336699u);
    XQ_EQ_I64(XImage_pixel(&hover, 20, 20), upPx);
    XQ_CHECK_MSG(hv_diffRegion(&base, &hover, &up) > 0,
                 "悬停上按钮应点亮上半步");
    XQ_CHECK_MSG(hv_diffOutside(&base, &hover, &up) == 0,
                 "悬停上按钮不得改下半步/编辑区/边框");
    /* 1px 斜角边保持常态明暗（只换面）。 */
    XQ_EQ_I64(XImage_pixel(&hover, up.x, up.y + 3),
              XImage_pixel(&base, up.x, up.y + 3));

    /* ② 悬停下按钮：下半面亮、上半与编辑区逐像素不变。 */
    opt.m_hoverSubControl = (uint32_t)XStyleSC_SpinBoxDown;
    XClassDeinit(&hover);
    hv_renderComplex(style, XStyleCC_SpinBox, &opt, &hover, 80, 40);
    XQ_EQ_I64(XImage_pixel(&hover, 61, 23), HV_HOVER_FACE);
    XQ_EQ_I64(XImage_pixel(&hover, 61, 5), 0xFF336699u);
    XQ_CHECK_MSG(hv_diffRegion(&base, &hover, &down) > 0,
                 "悬停下按钮应点亮下半步");
    XQ_CHECK_MSG(hv_diffOutside(&base, &hover, &down) == 0,
                 "悬停下按钮不得改上半步/编辑区/边框");

    /* ③ 点名编辑区 / 未画子控件（Frame）⇒ 两半步都不亮（Qt 无编辑区
     *    悬停视觉；编辑区只跟踪不画）。 */
    opt.m_hoverSubControl = (uint32_t)XStyleSC_SpinBoxEditField;
    XClassDeinit(&hover);
    hv_renderComplex(style, XStyleCC_SpinBox, &opt, &hover, 80, 40);
    XQ_EQ_I64(hv_diffOutside(&base, &hover, &(XRect){0, 0, 0, 0}), 0);
    opt.m_hoverSubControl = (uint32_t)XStyleSC_SpinBoxFrame;
    XClassDeinit(&hover);
    hv_renderComplex(style, XStyleCC_SpinBox, &opt, &hover, 80, 40);
    XQ_EQ_I64(hv_diffOutside(&base, &hover, &(XRect){0, 0, 0, 0}), 0);

    XClassDeinit(&base);
    XClassDeinit(&hover);
    XClassDelete((XClass*)style);
}

/** @brief 微调框：按下/禁用/步进不可用优先于悬停；离开恢复。
 *  Qt 依据：`if (sunken) ... else if (hover)`（qfusionstyle.cpp:1929-1932
 *  上按钮 / :1936-1939 下按钮）——按下分支先于悬停；两处都挂在
 *  `stepEnabled & StepUp/Down` 之下（:1928 / :1935），步进不可用的方向
 *  不亮。 */
XQ_TEST(XCommonStyle, spinBoxHoverPressedDisabled)
{
    XCommonStyle* style = XCommonStyle_create();
    XPalette palette = hv_palette();
    XStyleOption opt = hv_spinOption(palette);
    XStyleOption probe;
    XImage base;
    XImage a;
    XImage b;
    XImage c;

    XQ_REQUIRE(style != NULL);

    /* ① 按下优先：**同一条按下选项**下，未点名 vs 点名 Up。
     *    两次渲染的选项只在 m_hoverSubControl 上不同（其余字段逐位相同），
     *    故「逐像素相同」只可能来自样式层的 Sunken 闸；若把
     *    xcs_drawSpinBox 的 `if (!sunken)` 闸删掉，第二次渲染会点亮上半
     *    ⇒ 本断言失败（有判别力；下面还配了反证：同样的点名在**未按下**
     *    时确实会点亮）。 */
    opt.m_state |= XStyleState_MouseOver | XStyleState_Sunken;
    opt.m_spinActiveUp = true;
    opt.m_hoverSubControl = 0;
    hv_renderComplex(style, XStyleCC_SpinBox, &opt, &a, 80, 40);
    XQ_CHECK_MSG(XImage_pixel(&a, 61, 5) != HV_HOVER_FACE,
                 "按下的半步不得是悬停面（按下色应来自 darker(110)）");
    probe = opt;
    probe.m_hoverSubControl = (uint32_t)XStyleSC_SpinBoxUp;
    hv_renderComplex(style, XStyleCC_SpinBox, &probe, &b, 80, 40);
    XQ_EQ_I64(hv_diffOutside(&a, &b, &(XRect){0, 0, 0, 0}), 0);
    XQ_CHECK_MSG(XImage_pixel(&b, 61, 5) != HV_HOVER_FACE,
                 "Sunken + 点名 Up 时不得叠画悬停面");
    /* 反证（判别力）：同一选项去掉 Sunken 后，点名 Up 必须点亮上半。 */
    probe.m_state &= ~(uint32_t)XStyleState_Sunken;
    probe.m_spinActiveUp = false;
    hv_renderComplex(style, XStyleCC_SpinBox, &probe, &c, 80, 40);
    XQ_CHECK_MSG(XImage_pixel(&c, 61, 5) == HV_HOVER_FACE,
                 "未按下 + 点名 Up 时上半必须提亮（否则①的「不变」无判别力）");
    XQ_CHECK_MSG(hv_diffOutside(&a, &c, &(XRect){0, 0, 0, 0}) > 0,
                 "去按下后应出现可见差异（证明①比较的是两种不同状态）");

    /* ② 禁用不亮。 */
    opt = hv_spinOption(palette);
    opt.m_state = XStyleState_MouseOver; /* 无 Enabled。 */
    hv_renderComplex(style, XStyleCC_SpinBox, &opt, &base, 80, 40);
    opt.m_hoverSubControl = (uint32_t)XStyleSC_SpinBoxUp;
    /* 复用图像前先收掉上一张（XImage_init_ex 只用于首次初始化，
     * 复用口径是 XImage_reinit_ex）。 */
    XClassDeinit(&a);
    hv_renderComplex(style, XStyleCC_SpinBox, &opt, &a, 80, 40);
    XQ_EQ_I64(hv_diffOutside(&base, &a, &(XRect){0, 0, 0, 0}), 0);

    /* ③ 步进不可用（stepEnabled 清位）⇒ 该方向不亮。 */
    opt = hv_spinOption(palette);
    opt.m_state |= XStyleState_MouseOver;
    opt.m_spinStepEnabled = 0x02; /* 只剩 Down。 */
    opt.m_hoverSubControl = (uint32_t)XStyleSC_SpinBoxUp;
    XClassDeinit(&a);
    hv_renderComplex(style, XStyleCC_SpinBox, &opt, &a, 80, 40);
    opt.m_spinStepEnabled = 0x03;
    XClassDeinit(&b);
    hv_renderComplex(style, XStyleCC_SpinBox, &opt, &b, 80, 40);
    XQ_CHECK_MSG(hv_diffOutside(&a, &b, &(XRect){0, 0, 0, 0}) > 0,
                 "同一选项把 Up 置可用后必须出现提亮（否则③无判别力）");
    XQ_CHECK_MSG(XImage_pixel(&b, 61, 5) == HV_HOVER_FACE,
                 "Up 可用且被点名时上半应提亮");

    /* ④ 离开恢复：清 MouseOver + 清点名 ⇒ 与常态逐像素一致。 */
    opt = hv_spinOption(palette);
    XClassDeinit(&base);
    XClassDeinit(&a);
    XClassDeinit(&b);
    hv_renderComplex(style, XStyleCC_SpinBox, &opt, &base, 80, 40);
    opt.m_state |= XStyleState_MouseOver;
    opt.m_hoverSubControl = (uint32_t)XStyleSC_SpinBoxDown;
    hv_renderComplex(style, XStyleCC_SpinBox, &opt, &a, 80, 40);
    XQ_CHECK_MSG(hv_diffOutside(&base, &a, &(XRect){0, 0, 0, 0}) > 0,
                 "悬停态必须与常态不同（否则恢复断言无意义）");
    opt.m_state &= ~(uint32_t)XStyleState_MouseOver;
    opt.m_hoverSubControl = 0;
    hv_renderComplex(style, XStyleCC_SpinBox, &opt, &b, 80, 40);
    XQ_EQ_I64(hv_diffOutside(&base, &b, &(XRect){0, 0, 0, 0}), 0);

    XClassDeinit(&base);
    XClassDeinit(&a);
    XClassDeinit(&b);
    XClassDeinit(&c);
    XClassDelete((XClass*)style);
}

/* ==================== ⑧ 字段契约 ==================== */

/** @brief m_hoverSubControl：init 清零、随结构体拷贝原样往返、
 *         且不影响既有字段（尾部追加不挪旧值）。 */
XQ_TEST(XCommonStyle, hoverSubControlFieldContract)
{
    XStyleOption opt;
    XStyleOption copy;
    XStyleOption_init(&opt, XStyleCC_ScrollBar);
    XQ_EQ_I64(opt.m_hoverSubControl, 0);
    /* 旧字段的 init 缺省不变（越界/挪位会在这里暴露）。 */
    XQ_EQ_I64(opt.m_sliderMax, 100);
    XQ_EQ_I64(opt.m_sliderMin, 0);
    XQ_EQ_I64(opt.m_sliderSingleStep, 1);
    XQ_EQ_I64(opt.m_sliderPageStep, 10);
    XQ_EQ_I64(opt.m_type, XStyleCC_ScrollBar);
    XQ_CHECK(opt.m_spinFrame);

    opt.m_state = XStyleState_Enabled | XStyleState_MouseOver;
    opt.m_hoverSubControl = (uint32_t)(XStyleSC_ScrollBarSubLine |
                                       XStyleSC_ScrollBarAddPage);
    opt.m_scrollActiveSub = 1;
    opt.m_scrollActiveDir = 2;
    copy = opt; /* 按值拷贝（全库大量 `XStyleOption x = *option`）。 */
    XQ_EQ_I64(copy.m_hoverSubControl, (int)XStyleSC_ScrollBarSubLine |
                                      (int)XStyleSC_ScrollBarAddPage);
    XQ_EQ_I64(copy.m_scrollActiveSub, 1);
    XQ_EQ_I64(copy.m_scrollActiveDir, 2);
    XQ_EQ_I64(copy.m_state, (int)(XStyleState_Enabled | XStyleState_MouseOver));
}

#if XWIDGET_ON && XABSTRACTSLIDER_ON && XSCROLLBAR_ON

/* ==================== ⑨ 控件层端到端：悬停事件 ⇒ 选项点名 ⇒ 高亮 ==================== */

/** @brief 真 XScrollBar 的 grab 级端到端：悬停滑块后滑块像素变化、按钮
 *         不变；指针移出（清 UnderMouse）后逐像素回到常态。
 *  @details 锁的是**接线**：XScrollBar::xsb_initOption 把 m_hoverControl
 *           写进 opt.m_hoverSubControl（对标 QScrollBar::paintEvent 的
 *           `opt.activeSubControls = d->hoverControl`，qscrollbar.cpp:516），
 *           样式层再按 xcs_hoverSubHit 点亮。
 *           该接线在 XScrollBar.c（**跨域文件**，本批以 sharedEdits 交付，
 *           本子任务不直接改它）；若该编辑未落地，本用例会在第一条像素
 *           断言处失败——那正是「通道没接上」的信号，不是噪声。
 *  @note 无窗口系统下的「指针在控件内」用 WA_UnderMouse 属性模拟
 *        （XWidget_underMouse 读的就是它，XWidget.c:10321-10325），
 *        与事件流里 HoverEnter 置位同一真值。 */
XQ_TEST(XCommonStyle, scrollBarHoverWidgetWiring)
{
    XWidget* host = XWidget_create(NULL, 0);
    XScrollBar* sb;
    XImage* base;
    XImage* hoverSubLine;
    XImage* hoverSlider;
    XImage* back;
    XRect slider;
    XRect subLine;
    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 20, 200);
    sb = XScrollBar_create(host, 0);
    XQ_REQUIRE(sb != NULL);
    XWidget_setGeometry((XWidget*)sb, 0, 0, 20, 200);
    XWidget_show((XWidget*)host);
    XScrollBar_setRange(sb, 0, 100);
    XScrollBar_setPageStep(sb, 20);
    XScrollBar_setValue(sb, 50);
    base = XWidget_grab((XWidget*)sb);
    XQ_REQUIRE(base != NULL);
    /* 控件宽 20 ⇒ 绘制几何（2026-12-10 随滑块消失根修重算）：
     * groove.x=(20-8)/2=6、btn=16、sliderLen=200-2*16=168、
     * handleLen=168*20/120=28、travel=140、handlePos=50*140/100=70
     * ⇒ 滑块 (6,16+70=86,8,28)、SubLine 按钮 (0,0,20,16)。 */
    slider = (XRect){6, 86, 8, 28};
    subLine = (XRect){0, 0, 20, 16};

    /* ① **决定性断言**：悬停起始按钮 ⇒ 只有按钮亮、滑块不亮。
     *    若控件层没把 m_hoverControl 写进 opt.m_hoverSubControl，
     *    样式层会落回「整体悬停 ⇒ 滑块高亮」的旧口径：按钮不亮、
     *    滑块亮 ⇒ 下面两条断言左右互斥地失败（这正是本用例的用意）。 */
    XWidget_setAttribute((XWidget*)sb, XWidgetAttribute_UnderMouse, true);
    XQ_CHECK(XScrollBar_updateHoverControl(sb, 10, 8));
    XQ_EQ_I64(XScrollBar_hoverControl(sb), (int)XStyleSC_ScrollBarSubLine);
    hoverSubLine = XWidget_grab((XWidget*)sb);
    XQ_REQUIRE(hoverSubLine != NULL);
    XQ_CHECK_MSG(hv_diffRegion(base, hoverSubLine, &subLine) > 0,
                 "悬停起始按钮应点亮按钮（hover 通道未接上？）");
    XQ_EQ_I64(hv_diffRegion(base, hoverSubLine, &slider), 0);

    /* ② 悬停滑块 ⇒ 滑块亮、按钮回到常态（逐子控件切换）。 */
    XQ_CHECK(XScrollBar_updateHoverControl(sb, 10, 100));
    XQ_EQ_I64(XScrollBar_hoverControl(sb), (int)XStyleSC_ScrollBarSlider);
    hoverSlider = XWidget_grab((XWidget*)sb);
    XQ_REQUIRE(hoverSlider != NULL);
    XQ_CHECK_MSG(hv_diffRegion(base, hoverSlider, &slider) > 0,
                 "悬停滑块应点亮滑块");
    XQ_EQ_I64(hv_diffRegion(base, hoverSlider, &subLine), 0);
    XQ_CHECK_MSG(hv_diffOutside(base, hoverSlider, &slider) == 0,
                 "悬停滑块时其它区域必须与常态一致");

    /* ③ 指针移出（清 UnderMouse + 命中归 None）⇒ 逐像素恢复常态。 */
    XWidget_setAttribute((XWidget*)sb, XWidgetAttribute_UnderMouse, false);
    XQ_CHECK(XScrollBar_updateHoverControl(sb, 10, 100) == 0);
    back = XWidget_grab((XWidget*)sb);
    XQ_REQUIRE(back != NULL);
    XQ_EQ_I64(hv_diffOutside(base, back, &(XRect){0, 0, 0, 0}), 0);

    XClassDelete((XClass*)base);
    XClassDelete((XClass*)hoverSubLine);
    XClassDelete((XClass*)hoverSlider);
    XClassDelete((XClass*)back);
    XClassDelete((XClass*)sb);
    XClassDelete((XClass*)host);
}

#endif /* XWIDGET_ON && XABSTRACTSLIDER_ON && XSCROLLBAR_ON */

/* ==================== ⑩ 控件层端到端：组合框 / 微调框（§B3） ==================== */

#if XWIDGET_ON && XCOMBOBOX_ON

/** @brief 真 XComboBox 的 grab 级端到端：悬停箭头块 ⇒ 只有箭头块亮；
 *         悬停编辑区 ⇒ 只有编辑区亮；指针移出 ⇒ 逐像素恢复。
 *  @details 锁的是**接线**：XComboBox 的 enter/leave/move ⇒
 *           XComboBox_updateHoverControl（命中）⇒ XComboBox_hoverControl
 *           （读取面）⇒ paintEvent 写 opt.m_hoverSubControl ⇒
 *           xcs_drawComboBox 按点名提亮。若任一环未接上，下面「箭头亮 /
 *           编辑区不亮」这对互斥断言会失败。
 *  @note 无窗口系统下的「指针在控件内」用 WA_UnderMouse 属性模拟
 *        （XWidget_underMouse 读的就是它），与事件流里 ENTER 置位同一
 *        真值（同 §⑨ 的滚动条用例口径）。 */
XQ_TEST(XCommonStyle, comboBoxHoverWidgetWiring)
{
    XWidget* host = XWidget_create(NULL, 0);
    XComboBox* combo;
    XImage* base;
    XImage* hoverArrow;
    XImage* hoverField;
    XImage* back;
    XRect arrow;
    XRect field;

    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 130, 40);
    combo = XComboBox_create(host, 0);
    XQ_REQUIRE(combo != NULL);
    XWidget_setGeometry((XWidget*)combo, 0, 0, 120, 30);
    XWidget_show((XWidget*)host);
    XComboBox_addItem_2(combo, "abc");
    /* 绘制几何（xcs_drawComboBox）：箭头块 = 右端 16px 整列；
     * 编辑区 = 箭头块之外的内圈。 */
    arrow = (XRect){104, 0, 16, 30};
    field = (XRect){1, 1, 103, 28};
    base = XWidget_grab((XWidget*)combo);
    XQ_REQUIRE(base != NULL);

    /* ① 悬停箭头块：命中 = Arrow；只有箭头块变。 */
    XWidget_setAttribute((XWidget*)combo, XWidgetAttribute_UnderMouse, true);
    XComboBox_updateHoverControl(combo, 110, 15);
    XQ_EQ_I64((int)XComboBox_hoverControl(combo),
              (int)XStyleSC_ComboBoxArrow);
    hoverArrow = XWidget_grab((XWidget*)combo);
    XQ_REQUIRE(hoverArrow != NULL);
    XQ_CHECK_MSG(hv_diffRegion(base, hoverArrow, &arrow) > 0,
                 "悬停箭头块应点亮箭头块（hover 通道未接上？）");
    XQ_EQ_I64(hv_diffRegion(base, hoverArrow, &field), 0);

    /* ② 悬停编辑区：命中 = EditField；只有编辑区变。 */
    XComboBox_updateHoverControl(combo, 20, 15);
    XQ_EQ_I64((int)XComboBox_hoverControl(combo),
              (int)XStyleSC_ComboBoxEditField);
    hoverField = XWidget_grab((XWidget*)combo);
    XQ_REQUIRE(hoverField != NULL);
    XQ_CHECK_MSG(hv_diffRegion(base, hoverField, &field) > 0,
                 "悬停编辑区应点亮编辑区");
    XQ_EQ_I64(hv_diffRegion(base, hoverField, &arrow), 0);

    /* ③ 指针移出（命中归 None）⇒ 逐像素恢复常态。 */
    XComboBox_updateHoverControl(combo, -1, -1);
    XQ_EQ_I64((int)XComboBox_hoverControl(combo), 0);
    back = XWidget_grab((XWidget*)combo);
    XQ_REQUIRE(back != NULL);
    XQ_EQ_I64(hv_diffOutside(base, back, &(XRect){0, 0, 0, 0}), 0);

    /* ④ 可编辑组合框：编辑区不点名（Qt 可编辑分支不画编辑区悬停）。 */
    XComboBox_setEditable(combo, true);
    XComboBox_updateHoverControl(combo, 20, 15);
    XQ_EQ_I64((int)XComboBox_hoverControl(combo), 0);
    /* 箭头块仍点名（可编辑分支照画箭头块）。 */
    XComboBox_updateHoverControl(combo, 110, 15);
    XQ_EQ_I64((int)XComboBox_hoverControl(combo),
              (int)XStyleSC_ComboBoxArrow);

#if XWINDOWEVENT_ON
    /* ⑤ 事件真投递（vtable 接线，不是只测函数）：ENTER 带局部坐标 ⇒
     *    XComboBox_enterEvent 槽写命中；LEAVE ⇒ 清命中。
     *    （框架的悬停合成器只产 ENTER/LEAVE，见
     *    XWindowSystemInterface_hoverSynthesizeMouseMove。） */
    {
        XEnterEvent* enter;
        XEvent leave;
        XPoint p;
        XPoint_init(&p, 110, 15);
        enter = XEnterEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                      XEVENT_TYPE_ENTER, &p, NULL);
        XQ_REQUIRE(enter != NULL);
        XCoreApplication_sendEvent((XObject*)combo, (XEvent*)enter);
        XClassDelete((XEvent*)enter);
        XQ_EQ_I64((int)XComboBox_hoverControl(combo),
                  (int)XStyleSC_ComboBoxArrow);
        /* 编辑区位置再来一次 ENTER（可编辑 ⇒ 记 0，Qt 可编辑分支口径）。 */
        XPoint_init(&p, 20, 15);
        enter = XEnterEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                      XEVENT_TYPE_ENTER, &p, NULL);
        XQ_REQUIRE(enter != NULL);
        XCoreApplication_sendEvent((XObject*)combo, (XEvent*)enter);
        XClassDelete((XEvent*)enter);
        XQ_EQ_I64((int)XComboBox_hoverControl(combo), 0);
        /* LEAVE ⇒ 清命中（槽口径）。 */
        XEvent_init(&leave, XEVENT_TYPE_LEAVE);
        XCoreApplication_sendEvent((XObject*)combo, &leave);
        XClassDeinit(&leave);
        XQ_EQ_I64((int)XComboBox_hoverControl(combo), 0);
    }
#endif /* XWINDOWEVENT_ON */

    XWidget_setAttribute((XWidget*)combo, XWidgetAttribute_UnderMouse, false);
    XClassDelete((XClass*)base);
    XClassDelete((XClass*)hoverArrow);
    XClassDelete((XClass*)hoverField);
    XClassDelete((XClass*)back);
    XClassDelete((XClass*)combo);
    XClassDelete((XClass*)host);
}

#endif /* XWIDGET_ON && XCOMBOBOX_ON */

#if XWIDGET_ON && XSPINBOX_ON && XABSTRACTSPINBOX_ON && XLINEEDIT_ON

/** @brief 真 XSpinBox 的 grab 级端到端：悬停上/下按钮 ⇒ 只有该半步亮；
 *         悬停编辑区 ⇒ 半步不亮；指针移出 ⇒ 逐像素恢复。
 *  @details 锁的是**接线**：enter/leave/move ⇒
 *           XAbstractSpinBox_updateHoverControl（样式命中测试）⇒
 *           XAbstractSpinBox_hoverControl（读取面）⇒
 *           XSpinBox_paintEvent 写 opt.m_hoverSubControl ⇒
 *           xcs_drawSpinBox 按点名提亮半步。
 *  @note 几何取自样式自身（subControlRect），与绘制同源；本用例断言
 *        80x40 下的数值以防实现漂移。 */
XQ_TEST(XCommonStyle, spinBoxHoverWidgetWiring)
{
    XWidget* host = XWidget_create(NULL, 0);
    XSpinBox* spin;
    XStyleOption opt;
    XRect up;
    XRect down;
    XImage* base;
    XImage* hoverUp;
    XImage* hoverDown;
    XImage* hoverEdit;
    XImage* back;

    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 100, 60);
    spin = XSpinBox_create(host, 0);
    XQ_REQUIRE(spin != NULL);
    XWidget_setGeometry((XWidget*)spin, 0, 0, 80, 40);
    XWidget_show((XWidget*)host);
    /* 步进使能的真值源是当前值：value==minimum 时 Down 不可用
     * （QSpinBox::stepEnabled 口径），下半悬停会被 stepEnabled 闸挡住
     * ⇒ 取区间中点让两步都可用。 */
    XSpinBox_setValue(spin, 50);
    XQ_REQUIRE(XWidget_style((const XWidget*)spin) != NULL);
    opt = hv_spinOption(XWidget_palette((XWidget*)spin));
    up = XStyle_subControlRect_base(XWidget_style((const XWidget*)spin),
                                    XStyleCC_SpinBox, &opt,
                                    XStyleSC_SpinBoxUp, NULL);
    down = XStyle_subControlRect_base(XWidget_style((const XWidget*)spin),
                                      XStyleCC_SpinBox, &opt,
                                      XStyleSC_SpinBoxDown, NULL);
    XQ_EQ_I64(up.x, 58);
    XQ_EQ_I64(up.y, 2);
    XQ_EQ_I64(down.y, 20);
    base = XWidget_grab((XWidget*)spin);
    XQ_REQUIRE(base != NULL);

    /* ① 悬停上按钮（up 面内一点，避开箭头三角）：命中 = Up；只有上半变。 */
    XWidget_setAttribute((XWidget*)spin, XWidgetAttribute_UnderMouse, true);
    XAbstractSpinBox_updateHoverControl((XAbstractSpinBox*)spin, 61, 5);
    XQ_EQ_I64((int)XSpinBox_hoverControl(spin),
              (int)XStyleSC_SpinBoxUp);
    hoverUp = XWidget_grab((XWidget*)spin);
    XQ_REQUIRE(hoverUp != NULL);
    XQ_CHECK_MSG(hv_diffRegion(base, hoverUp, &up) > 0,
                 "悬停上按钮应点亮上半步（hover 通道未接上？）");
    XQ_EQ_I64(hv_diffRegion(base, hoverUp, &down), 0);

    /* ② 悬停下按钮：命中 = Down；只有下半变。 */
    XAbstractSpinBox_updateHoverControl((XAbstractSpinBox*)spin, 61, 23);
    XQ_EQ_I64((int)XSpinBox_hoverControl(spin),
              (int)XStyleSC_SpinBoxDown);
    hoverDown = XWidget_grab((XWidget*)spin);
    XQ_REQUIRE(hoverDown != NULL);
    XQ_CHECK_MSG(hv_diffRegion(base, hoverDown, &down) > 0,
                 "悬停下按钮应点亮下半步");
    XQ_EQ_I64(hv_diffRegion(base, hoverDown, &up), 0);

    /* ③ 悬停编辑区：命中 = EditField（只跟踪）；半步不亮
     *    （编辑区悬停无视觉，Qt 6.8 Fusion 同口径）。 */
    XAbstractSpinBox_updateHoverControl((XAbstractSpinBox*)spin, 20, 20);
    XQ_EQ_I64((int)XSpinBox_hoverControl(spin),
              (int)XStyleSC_SpinBoxEditField);
    hoverEdit = XWidget_grab((XWidget*)spin);
    XQ_REQUIRE(hoverEdit != NULL);
    XQ_EQ_I64(hv_diffOutside(base, hoverEdit, &(XRect){0, 0, 0, 0}), 0);

    /* ④ 指针移出（命中归 None）⇒ 逐像素恢复常态。 */
    XAbstractSpinBox_updateHoverControl((XAbstractSpinBox*)spin, -1, -1);
    XQ_EQ_I64((int)XSpinBox_hoverControl(spin), 0);
    back = XWidget_grab((XWidget*)spin);
    XQ_REQUIRE(back != NULL);
    XQ_EQ_I64(hv_diffOutside(base, back, &(XRect){0, 0, 0, 0}), 0);

#if XWINDOWEVENT_ON
    /* ⑤ 事件真投递（vtable 接线）：ENTER 带局部坐标 ⇒ 基类 enterEvent
     *    槽写命中；LEAVE ⇒ 清命中。 */
    {
        XEnterEvent* enter;
        XEvent leave;
        XPoint p;
        XPoint_init(&p, 61, 5);
        enter = XEnterEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                      XEVENT_TYPE_ENTER, &p, NULL);
        XQ_REQUIRE(enter != NULL);
        XCoreApplication_sendEvent((XObject*)spin, (XEvent*)enter);
        XClassDelete((XEvent*)enter);
        XQ_EQ_I64((int)XSpinBox_hoverControl(spin),
                  (int)XStyleSC_SpinBoxUp);
        XEvent_init(&leave, XEVENT_TYPE_LEAVE);
        XCoreApplication_sendEvent((XObject*)spin, &leave);
        XClassDeinit(&leave);
        XQ_EQ_I64((int)XSpinBox_hoverControl(spin), 0);
    }
#endif /* XWINDOWEVENT_ON */

    XWidget_setAttribute((XWidget*)spin, XWidgetAttribute_UnderMouse, false);
    XClassDelete((XClass*)base);
    XClassDelete((XClass*)hoverUp);
    XClassDelete((XClass*)hoverDown);
    XClassDelete((XClass*)hoverEdit);
    XClassDelete((XClass*)back);
    XClassDelete((XClass*)spin);
    XClassDelete((XClass*)host);
}

#endif /* XWIDGET_ON && XSPINBOX_ON && XABSTRACTSPINBOX_ON && XLINEEDIT_ON */

/* ==================== ⑪ 焦点框画笔色（B19 style-focus） ==================== */

/** @brief 把 PE_FrameFocusRect 渲染到独立图像，并预置一把「调用方遗留画笔」。
 *  @details 修复前的 xcs_drawFocusRect 算了 fg 却未 setPen，焦点框会沿
 *           用这里的 stalePen（洋红），本组用例即针对该缺陷取证。 */
static void fr_renderFocusRect(XStyle* style, const XStyleOption* opt,
                               uint32_t canvas, uint32_t stalePen,
                               XImage* img)
{
    XPainter painter;
    XImage_init_ex(img, 40, 40, XImageFormat_ARGB32);
    XImage_fill(img, canvas);
    XPainter_init(&painter, NULL);
    if (XPainter_begin_image(&painter, img)) {
        XPainter_setPen(&painter, stalePen);
        XStyle_drawPrimitive_base(style, XStylePE_FrameFocusRect, opt,
                                  &painter, NULL);
        XPainter_end(&painter);
    }
    XPainter_deinit(&painter);
}

/** @brief 两张同尺寸图像的差异像素数（全图）。 */
static int fr_diffImage(const XImage* a, const XImage* b)
{
    int x;
    int y;
    int n = 0;
    for (y = 0; y < XImage_height(a); ++y)
        for (x = 0; x < XImage_width(a); ++x)
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++n;
    return n;
}

/** @brief 把 CE_ItemViewItem 渲染到独立图像（Canvas 供焦点框对比）。 */
static void fr_renderItemViewItem(XCommonStyle* style,
                                  const XStyleOption* opt,
                                  uint32_t canvas, XImage* img)
{
    XPainter painter;
    XImage_init_ex(img, 30, 22, XImageFormat_ARGB32);
    XImage_fill(img, canvas);
    XPainter_init(&painter, NULL);
    if (XPainter_begin_image(&painter, img)) {
        XStyle_drawControl_base((XStyle*)style, XStyleCE_ItemViewItem, opt,
                                &painter, NULL);
        XPainter_end(&painter);
    }
    XPainter_deinit(&painter);
}

/** @brief 图中指定颜色的像素数。 */
static int fr_countPixel(const XImage* img, uint32_t color)
{
    int x;
    int y;
    int n = 0;
    for (y = 0; y < XImage_height(img); ++y)
        for (x = 0; x < XImage_width(img); ++x)
            if (XImage_pixel(img, x, y) == color) ++n;
    return n;
}

/** @brief 焦点框落墨色 = palette.windowText()（不是 ButtonText/Text，
 *         也不是调用方遗留画笔）。
 *
 *  Qt 6.8 依据：`QCommonStyle::drawPrimitive(PE_FrameFocusRect)`
 *  （styles/qcommonstyle.cpp:214-232）在
 *  `QStyleOptionFocusRect::backgroundColor` 无效时取
 *  `opt->palette.windowText().color()`。本机 Qt 6.8.0 offscreen 探针
 *  （QCommonStyle 直画；palette WindowText=红 / ButtonText=绿 / Text=蓝）
 *  实测焦点线像素为 `#FF0000`（WindowText）。
 *
 *  修复前缺陷：xcs_drawFocusRect 里 `fg = xcs_buttonText(option)` 算了却
 *  从未 `XPainter_setPen`，四边虚线沿调用方最后一次 setPen 的颜色落墨。
 *  本用例把遗留画笔设为洋红：修复前画面是洋红（甚至与角色色都无关），
 *  修复后必须是 WindowText 红。 */
XQ_TEST(XCommonStyle, focusRectUsesWindowText)
{
    XCommonStyle* style = XCommonStyle_create();
    XPalette palette = XPalette_create();
    XStyleOption opt;
    XImage img;
    int red;
    int green;
    int blue;
    int stale;
    int stray = 0;
    int x;
    int y;

    XQ_REQUIRE(style != NULL);
    /* 三种文本角色刻意取互异原色：用错 role 或沿用遗留画笔都会暴露。 */
    XPalette_setColor(&palette, XPaletteColorGroup_Active,
                      XPaletteColorRole_WindowText,
                      XColor_create_rgb(0xFF, 0x00, 0x00, 0xFF));
    XPalette_setColor(&palette, XPaletteColorGroup_Active,
                      XPaletteColorRole_ButtonText,
                      XColor_create_rgb(0x00, 0xFF, 0x00, 0xFF));
    XPalette_setColor(&palette, XPaletteColorGroup_Active,
                      XPaletteColorRole_Text,
                      XColor_create_rgb(0x00, 0x00, 0xFF, 0xFF));
    XStyleOption_init(&opt, XStylePE_FrameFocusRect);
    opt.m_rect = (XRect){10, 10, 20, 20};
    opt.m_state = XStyleState_Enabled | XStyleState_HasFocus;
    opt.m_palette = palette;

    fr_renderFocusRect((XStyle*)style, &opt, 0xFFFFFFFFu, 0xFFFF00FFu, &img);
    red = fr_countPixel(&img, 0xFFFF0000u);
    green = fr_countPixel(&img, 0xFF00FF00u);
    blue = fr_countPixel(&img, 0xFF0000FFu);
    stale = fr_countPixel(&img, 0xFFFF00FFu);
    XQ_CHECK_MSG(red > 0, "焦点框应以 WindowText 落墨（red 像素=%d）", red);
    XQ_EQ_I64(stale, 0); /* 不得沿用调用方遗留的洋红画笔。 */
    XQ_EQ_I64(green, 0); /* Qt 用的不是 ButtonText。 */
    XQ_EQ_I64(blue, 0);  /* 也不是 Text。 */
    /* 只描四边：红色像素不得越出 rect（两轴 10..29）。 */
    for (y = 0; y < XImage_height(&img); ++y) {
        for (x = 0; x < XImage_width(&img); ++x) {
            if (XImage_pixel(&img, x, y) != 0xFFFF0000u) continue;
            if (x < 10 || x > 29 || y < 10 || y > 29) ++stray;
        }
    }
    XQ_EQ_I64(stray, 0);
    XQ_EQ_I64(XImage_pixel(&img, 20, 20), 0xFFFFFFFFu); /* 内部不填充。 */

    XClassDeinit(&img);
    XClassDelete((XClass*)style);
}

/** @brief 焦点框 backgroundColor 分支：亮背景 ⇒ 黑框，暗背景 ⇒ 白框。
 *
 *  Qt 6.8 qcommonstyle.cpp:218-227：`QStyleOptionFocusRect::backgroundColor`
 *  有效时 `getHsv` 取明度，`v >= 128` 用 `Qt::black`，否则 `Qt::white`，
 *  优先于 `palette.windowText()`（qstyleoption.h:80 的派生字段）。
 *  `XStyleOptionFocusRect_init` 把 `m_optionType` 置为 SO_FocusRect，
 *  样式层据此安全读取派生字段（等价 Qt `qstyleoption_cast` 的类型闸）。 */
XQ_TEST(XCommonStyle, focusRectBackgroundColorBranch)
{
    XCommonStyle* style = XCommonStyle_create();
    XPalette palette = XPalette_create();
    XStyleOptionFocusRect foc;
    XImage img;
    int black;
    int white;
    int red;

    XQ_REQUIRE(style != NULL);
    XPalette_setColor(&palette, XPaletteColorGroup_Active,
                      XPaletteColorRole_WindowText,
                      XColor_create_rgb(0xFF, 0x00, 0x00, 0xFF));
    XStyleOptionFocusRect_init(&foc, XStylePE_FrameFocusRect);
    foc.m_base.m_rect = (XRect){10, 10, 20, 20};
    foc.m_base.m_state = XStyleState_Enabled | XStyleState_HasFocus;
    foc.m_base.m_palette = palette;

    /* 亮背景 #F0F0F0（V=240 >= 128）⇒ 黑框。 */
    foc.m_backgroundColor = 0xFFF0F0F0u;
    fr_renderFocusRect((XStyle*)style, (const XStyleOption*)&foc,
                       0xFF00FFFFu, 0xFFFF00FFu, &img);
    black = fr_countPixel(&img, 0xFF000000u);
    white = fr_countPixel(&img, 0xFFFFFFFFu);
    red = fr_countPixel(&img, 0xFFFF0000u);
    XQ_CHECK_MSG(black > 0, "亮背景焦点框应为黑（black=%d）", black);
    XQ_EQ_I64(white, 0);
    XQ_EQ_I64(red, 0); /* 背景色分支优先于 palette.windowText()。 */
    XClassDeinit(&img);

    /* 暗背景 #101010（V=16 < 128）⇒ 白框（青底画布以区分白框）。 */
    foc.m_backgroundColor = 0xFF101010u;
    fr_renderFocusRect((XStyle*)style, (const XStyleOption*)&foc,
                       0xFF00FFFFu, 0xFFFF00FFu, &img);
    black = fr_countPixel(&img, 0xFF000000u);
    white = fr_countPixel(&img, 0xFFFFFFFFu);
    red = fr_countPixel(&img, 0xFFFF0000u);
    XQ_CHECK_MSG(white > 0, "暗背景焦点框应为白（white=%d）", white);
    XQ_EQ_I64(black, 0);
    XQ_EQ_I64(red, 0);
    XClassDeinit(&img);

    XClassDelete((XClass*)style);
}

/** @brief QSS 包装转发 PE_FrameFocusRect 时不得把派生选项按基类切片。
 *
 *  回归对象：XStyleSheetStyle::drawPrimitive 旧实现
 *  `XStyleOption opt; opt = *option;` 只保留基类字节，
 *  `m_optionType` 却仍为 SO_FocusRect；样式层据类型标签下转读
 *  `m_backgroundColor` 即越界读基类局部对象之后的栈字节（UB，取到栈
 *  垃圾色）。Qt 侧 `QStyleSheetStyle::drawPrimitive` 把同一个完整
 *  `QStyleOption*` 交给 baseStyle()->drawPrimitive（对象仍是派生类型，
 *  `qstyleoption_cast` 安全）；对齐后 QSS 路径必须在转交时保留完整
 *  `XStyleOptionFocusRect`。
 *
 *  像素判据：同一选项分别取 bright #F0F0F0（V=240 ⇒ 黑框）与
 *  dark #101010（V=16 ⇒ 白框），直调 XCommonStyle 与经
 *  QSS(XCommonStyle 为源) 渲染必须各自逐像素一致；且 QSS 两档图必须
 *  不同（切片丢失派生字段时两档都读同一份栈垃圾 ⇒ 两图相同 ⇒ 本用
 *  例失败）。不得出现 windowText 红（分支被吃掉）或画布青（框丢了）。
 *
 *  @note 本用例依赖跨域 sharedEdit（XStyleSheetStyle::drawPrimitive 在
 *        m_optionType==SO_FocusRect 时保留完整 XStyleOptionFocusRect）；
 *        该 sharedEdit 未应用时本用例按设计失败（已实测 2 断言红），
 *        应用后 6 断言全绿。 */
XQ_TEST(XCommonStyle, focusRectBackgroundColorThroughStyleSheet)
{
    XCommonStyle* base = XCommonStyle_create();
    XStyleSheetStyle* qss = XStyleSheetStyle_create();
    XPalette palette = XPalette_create();
    XStyleOptionFocusRect foc;
    XImage directLight;
    XImage directDark;
    XImage wrappedLight;
    XImage wrappedDark;
    int directBlack;
    int directWhite;
    int wrappedRed;

    XQ_REQUIRE(base != NULL);
    XQ_REQUIRE(qss != NULL);
    /* QSS 只做转发（不设任何 CSS 规则），源样式为 XCommonStyle。 */
    XStyleSheetStyle_setSourceStyle(qss, (XStyle*)base);
    XPalette_setColor(&palette, XPaletteColorGroup_Active,
                      XPaletteColorRole_WindowText,
                      XColor_create_rgb(0xFF, 0x00, 0x00, 0xFF));
    XStyleOptionFocusRect_init(&foc, XStylePE_FrameFocusRect);
    foc.m_base.m_rect = (XRect){10, 10, 20, 20};
    foc.m_base.m_state = XStyleState_Enabled | XStyleState_HasFocus;
    foc.m_base.m_palette = palette;

    /* 亮背景 #F0F0F0（V=240）⇒ 黑框；暗背景 #101010（V=16）⇒ 白框。
     * 两档同时走直调与 QSS：切片丢失 m_backgroundColor 时 QSS 两档会
     * 落到同一份栈垃圾（或同取 windowText），两图必然相同 ⇒ 断言失败；
     * 保留派生字段时两图分别与直调逐像素一致。 */
    foc.m_backgroundColor = 0xFFF0F0F0u;
    fr_renderFocusRect((XStyle*)base, (const XStyleOption*)&foc,
                       0xFF00FFFFu, 0xFFFF00FFu, &directLight);
    fr_renderFocusRect((XStyle*)qss, (const XStyleOption*)&foc,
                       0xFF00FFFFu, 0xFFFF00FFu, &wrappedLight);
    foc.m_backgroundColor = 0xFF101010u;
    fr_renderFocusRect((XStyle*)base, (const XStyleOption*)&foc,
                       0xFF00FFFFu, 0xFFFF00FFu, &directDark);
    fr_renderFocusRect((XStyle*)qss, (const XStyleOption*)&foc,
                       0xFF00FFFFu, 0xFFFF00FFu, &wrappedDark);

    directBlack = fr_countPixel(&directLight, 0xFF000000u);
    directWhite = fr_countPixel(&directDark, 0xFFFFFFFFu);
    wrappedRed = fr_countPixel(&wrappedLight, 0xFFFF0000u);
    XQ_CHECK_MSG(directBlack > 0, "直调亮背景应有黑框（black=%d）",
                 directBlack);
    XQ_CHECK_MSG(directWhite > 0, "直调暗背景应有白框（white=%d）",
                 directWhite);
    XQ_EQ_I64(fr_diffImage(&directLight, &wrappedLight), 0);
    XQ_EQ_I64(fr_diffImage(&directDark, &wrappedDark), 0);
    XQ_CHECK_MSG(fr_diffImage(&wrappedLight, &wrappedDark) > 0,
                 "QSS 转发必须保留 backgroundColor（两档取色不得相同）");
    XQ_EQ_I64(wrappedRed, 0); /* 不得丢成 windowText。 */

    XClassDeinit(&directLight);
    XClassDeinit(&directDark);
    XClassDeinit(&wrappedLight);
    XClassDeinit(&wrappedDark);
    XClassDelete((XClass*)qss);  /* m_sourceOwned=false：base 单独释放。 */
    XClassDelete((XClass*)base);
}

/** @brief CE_ItemViewItem 焦点框按「选中 ? Highlight : Window」选背景，
 *         样式层再按明度取黑/白（Qt 6.8 qcommonstyle.cpp:2362-2373）。
 *
 *  生产可达性回归：旧 xcs_drawItemViewItem 只构造基类 XStyleOption
 *  （m_optionType=Default），backgroundColor 分支永远不可达、焦点恒
 *  windowText。现在必须构造完整 XStyleOptionFocusRect：
 *  - 选中 + Highlight 暗（V=16）⇒ 白框；
 *  - 未选中 + Window 亮（V=240）⇒ 黑框；
 *  - 两态都不得画成 windowText 红（错误路径签名）。 */
XQ_TEST(XCommonStyle, itemViewItemFocusBackgroundColor)
{
    XCommonStyle* style = XCommonStyle_create();
    XPalette palette = XPalette_create();
    XStyleOption opt;
    XImage selected;
    XImage normal;
    int white;
    int black;
    int red;

    XQ_REQUIRE(style != NULL);
    XPalette_setColor(&palette, XPaletteColorGroup_Active,
                      XPaletteColorRole_Window,
                      XColor_create_rgb(0xF0, 0xF0, 0xF0, 0xFF));
    XPalette_setColor(&palette, XPaletteColorGroup_Active,
                      XPaletteColorRole_Highlight,
                      XColor_create_rgb(0x10, 0x10, 0x10, 0xFF));
    XPalette_setColor(&palette, XPaletteColorGroup_Active,
                      XPaletteColorRole_WindowText,
                      XColor_create_rgb(0xFF, 0x00, 0x00, 0xFF));
    XPalette_setColor(&palette, XPaletteColorGroup_Active,
                      XPaletteColorRole_Dark,
                      XColor_create_rgb(0x80, 0x80, 0x80, 0xFF));
    XPalette_setColor(&palette, XPaletteColorGroup_Active,
                      XPaletteColorRole_Light,
                      XColor_create_rgb(0xE0, 0xE0, 0xE0, 0xFF));
    XStyleOption_init(&opt, XStyleCE_ItemViewItem);
    opt.m_rect = (XRect){5, 5, 20, 12};
    opt.m_palette = palette;
    opt.m_showDecorationSelected = true; /* 选中填充整矩形，便于判色。 */

    /* ① 选中：Highlight 暗 ⇒ 白框。 */
    opt.m_state = XStyleState_Enabled | XStyleState_HasFocus |
                  XStyleState_Selected;
    fr_renderItemViewItem(style, &opt, 0xFF00FFFFu, &selected);
    white = fr_countPixel(&selected, 0xFFFFFFFFu);
    red = fr_countPixel(&selected, 0xFFFF0000u);
    XQ_CHECK_MSG(white > 0, "选中暗背景应画白框（white=%d）", white);
    XQ_EQ_I64(red, 0); /* 走 windowText 的错误路径会留红。 */
    XClassDeinit(&selected);

    /* ② 未选中：Window 亮 ⇒ 黑框。 */
    opt.m_state = XStyleState_Enabled | XStyleState_HasFocus;
    fr_renderItemViewItem(style, &opt, 0xFF00FFFFu, &normal);
    black = fr_countPixel(&normal, 0xFF000000u);
    red = fr_countPixel(&normal, 0xFFFF0000u);
    XQ_CHECK_MSG(black > 0, "未选中亮背景应画黑框（black=%d）", black);
    XQ_EQ_I64(red, 0);
    XClassDeinit(&normal);

    XClassDelete((XClass*)style);
}

#endif /* XGUI_ON && XSTYLE_ON && XPALETTE_ON && XPAINTDEVICE_ON */
