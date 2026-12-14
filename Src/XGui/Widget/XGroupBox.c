/**
 * @file       XGroupBox.c
 * @brief      XGroupBox 分组框控件实现（对标 Qt 6.8 QGroupBox）。
 * @details    绘制分层：
 *             - 标题区高度 = 文本行高 + 上下各 2px 间距（无标题时
 *               为 0）；
 *             - 边框：1px 凹陷线（上/左 Dark，下/右 Light），从标题
 *               区中部水平线起环绕左、右、下三边；标题文本以 Base
 *               底色矩形遮挡边框线（对标 QGroupBox 的标题挖空）；
 *             - flat 模式：只在标题文本左右两侧各画一段短边框线，
 *               不画完整环绕；
 *             - 可勾选（checkable）：标题左侧自绘 12px 小勾选框
 *               （Base 底 + 凹陷描边 + 勾选标记），标题文本右移；
 *               点击标题区切换勾选状态并发射 clicked/toggled，未勾选
 *               时递归禁用子控件（对标 _q_setChildrenEnabled）。
 *             标题对齐仅水平分量（Left/HCenter/Right）。
 *             [局部刷新 2026-11-22] paintEvent 消费 PAINT 矩形（裁剪收口
 *             + 按元素矩形相交跳过）；标题类 setter 的标脏收窄到标题带，
 *             与整幅绘制的像素结果逐位一致。
 * @author     XinYueC 团队
 ******************************************************************************/
#if XGUI_ON

#include "XPainter.h"
#include "XGroupBox.h"

#include "CXinYueConfig.h"
#include "XStringUtils.h"
#include "XAlgorithm.h"
#include "XStyle.h"
#include "XStyleOption.h"
#include "XString.h"
#include "XWidget_Protected.h"
#include "XMemory.h"
#include "XEvent.h"
#include "XWindowEvent.h" /* [局部刷新 2026-11-22] XPaintEvent_rect（PAINT 矩形）。 */
#include "XCoreApplication.h"
#include "XColor.h"
#include "XVector.h"
#include "XContainer.h"
#if XABSTRACTBUTTON_ON
#include "XAbstractButton.h" /* P0-79：键盘激活复用按钮族的按压键集合
                              * （XAbstractButton_isButtonPressKey，
                              * 对标 Qt 平台 ButtonPressKeys）。按钮族被
                              * 裁剪时没有共享口径可复用 ⇒ 键盘激活一并
                              * 裁剪（见文件末尾的键槽实现）。 */
#endif
#if XPALETTE_ON
#include "XPalette.h"
#endif /* XPALETTE_ON */

#if XWIDGET_ON && XGROUPBOX_ON

/* 标题区上下间距（像素） */
#define XGROUPBOX_TITLE_PAD 2
/* 标题带高度（文本行高 14 + 上下间距）；可勾选但无标题时同样占这条带，
 * 勾选框才画得进可视区（对标 QCommonStyle::subControlRect 的
 * `if (groupBox->text.size() || hasCheckBox) topHeight = ...`）。 */
#define XGROUPBOX_TITLE_HEIGHT (14 + XGROUPBOX_TITLE_PAD * 2)
/* 自绘勾选框尺寸（像素，正方形） */
#define XGROUPBOX_CHECKBOX_SIZE 12
/* 勾选框与标题文本间距（像素） */
#define XGROUPBOX_CHECKBOX_GAP 4
/* 非 flat 分组框的框体内缩（像素）：QGroupBox::minimumSizeHint 把
 * 标题+空格宽交 `style()->sizeFromContents(CT_GroupBox, …)`
 * （qgroupbox.cpp:472），QCommonStyle 在该分支对非 flat 加
 * `QSize(16, 0)`（qcommonstyle.cpp:5016-5019
 * `size += QSize(groupBoxOpt->features.testFlag(
 *               QStyleOptionFrame::Flat) ? 0 : 16, 0);`）；
 * 本仓样式层同口径（XCommonStyle.c:4851-4854）。 */
#define XGROUPBOX_FRAME_EXTRA_WIDTH 16
/* 标题内容（勾选框/文本）相对控件左缘的起点（像素） */
#define XGROUPBOX_CONTENT_LEFT 6
/* 标题带墨迹外扩（像素）：标题文本按真实字体基线绘制，字形可能越过
 * 14px 文本行 1~2px；标题带的「绘制门禁/标脏」范围据此外扩，保证局部
 * 刷新不把越界字形留在脏区外（不参与绘制几何，只影响退化判断）。 */
#define XGROUPBOX_TITLE_INK_SLOP 2

/* ==================== 内部辅助 ==================== */

/** @brief 取指定角色颜色为 ARGB32；无调色板能力时回退纯黑。 */
static uint32_t xgroupbox_color(const XGroupBox* self, XPaletteColorRole role)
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

/** @brief 读取标题文本（空串表示无标题）。 */
static const char* xgroupbox_titleText(const XGroupBox* self)
{
    const char* t;
    if (!self || !self->m_title) return "";
    t = XString_toUtf8(self->m_title);
    return (t && t[0]) ? t : "";
}

/** @brief 计算标题区高度（无标题且不可勾选返回 0）。
 *  @details 对标 QCommonStyle::subControlRect 的 CC_GroupBox 标题带：
 *           `if (groupBox->text.size() || hasCheckBox)
 *                topHeight = qMax(fontMetrics.height(), indicatorHeight);`
 *           —— **空标题但可勾选时同样有标题带**（勾选框要画在其中；
 *           旧实现只按文本判高度 ⇒ 空标题可勾选分组框的勾选框被画到
 *           y 负半轴、肉眼看不见，且命中区判不出来）。 */
static int xgroupbox_titleHeight(const XGroupBox* self)
{
    if (!self) return 0;
    if (self->m_checkable) return XGROUPBOX_TITLE_HEIGHT;
    return (xgroupbox_titleText(self)[0] != '\0')
        ? XGROUPBOX_TITLE_HEIGHT : 0;
}

/** @brief 按 Qt calculateFrame 口径写内容边距（P2-43：对标
 *         QGroupBoxPrivate::calculateFrame，qgroupbox.cpp:427-437——
 *         用 SC_GroupBoxContents 相对控件矩形的位移 setContentsMargins；
 *         本实现逐值为 (1, titleH+1, 1, 1)：标题带以下 + 四周 1px 边框，
 *         与旧 XGroupBox_contentsRect 算式逐值相同）。此后内容矩形由
 *         XWidget_contentsRect（QWidget::contentsRect 语义）提供。
 *         调用时机对齐 Qt 的 calculateFrame：init（qgroupbox.cpp:185
 *         构造）、setTitle（:200）、setCheckable 真变化（:550）；字体/
 *         样式变化（:661）不适用——titleH 是编译期常量
 *         XGROUPBOX_TITLE_HEIGHT。resize 无需重算：尺寸变化时
 *         XWidget_recomputeGeometry 已按现值 margins 重算内容矩形。 */
static void xgroupbox_applyContentsMargins(XGroupBox* self)
{
    int titleH;
    if (!self) return;
    titleH = xgroupbox_titleHeight(self);
    XWidget_setContentsMargins((XWidget*)self, 1, titleH + 1, 1, 1);
}

/** @brief 标题内容（勾选框/文本）的起始 X 坐标；可勾选时勾选框居前，
 *         文本顺延到勾选框之后。 */
static int xgroupbox_contentX(const XGroupBox* self, int leftMargin)
{
    if (self->m_checkable)
        return leftMargin + XGROUPBOX_CHECKBOX_SIZE + XGROUPBOX_CHECKBOX_GAP;
    return leftMargin;
}

/** @brief 标题绘制的水平对齐分量（Qt 把 setAlignment 入参**原样**存储，
 *         绘制期只消费水平位——QStyle::alignedRect 同样只读
 *         AlignHorizontal_Mask，其余位不影响单行标题）。
 *  @details 判定顺序按 QStyle::alignedRect（qstyle.cpp）：先 AlignRight、
 *           再 AlignHCenter，都没有才按左对齐（0x00FF 这类冲突位组合在
 *           Qt 下同样落到 Right）。 */
static int xgroupbox_horizAlign(const XGroupBox* self)
{
    int h = self ? (self->m_alignment & XAlignment_HorizontalMask) : 0;
    if (h & XAlignment_Right) return XAlignment_Right;
    if (h & XAlignment_HCenter) return XAlignment_HCenter;
    return XAlignment_Left;
}

/** @brief 自绘勾选框的矩形（控件局部坐标，与绘制路径同源同参）。
 *  @details 绘制路径 `XGroupBox_drawControl` 用
 *           `{ r.x + 6, r.y + (titleH - 12)/2, 12, 12 }`（它把 r.x/r.y
 *           归零）⇒ 这里是等价的 0 基局部矩形。可勾选但无标题时同样
 *           落在标题带内（titleHeight 对 checkable 恒为标题带高）。 */
static XRect xgroupbox_indicatorRect(const XGroupBox* self)
{
    XRect cb;
    int titleH = xgroupbox_titleHeight(self);

    XRect_init(&cb, XGROUPBOX_CONTENT_LEFT,
               (titleH - XGROUPBOX_CHECKBOX_SIZE) / 2,
               XGROUPBOX_CHECKBOX_SIZE, XGROUPBOX_CHECKBOX_SIZE);
    return cb;
}

/** @brief 标题文本矩形（控件局部坐标）；无标题文本时返回空矩形。
 *  @details 与绘制路径同源同参：宽度按绘制使用的 `XStrlen * 8` 估算、
 *           水平位置按 xgroupbox_horizAlign 平移（Left 从
 *           xgroupbox_contentX 起、HCenter/Right 在控件宽内对齐），
 *           纵向取标题带内的 14px 文本行。命中判定与绘制共用本函数，
 *           避免两处各算一套几何而产生「点得到但画不到」的偏差。 */
static XRect xgroupbox_titleTextRect(const XGroupBox* self)
{
    XRect r;
    const char* text;
    int titleH;
    int textW;
    int textX;
    int w;

    XMemset(&r, 0, sizeof(r));
    if (!self) return r;
    text = xgroupbox_titleText(self);
    titleH = xgroupbox_titleHeight(self);
    if (text[0] == '\0' || titleH <= 0) return r;
    textW = (int)XStrlen(text) * 8;
    w = XWidget_width((XWidget*)self);
    textX = xgroupbox_contentX(self, XGROUPBOX_CONTENT_LEFT);
    if (xgroupbox_horizAlign(self) == XAlignment_HCenter)
        textX = (w - textW) / 2;
    else if (xgroupbox_horizAlign(self) == XAlignment_Right)
        textX = w - XGROUPBOX_CONTENT_LEFT - textW;
    XRect_init(&r, textX, (titleH - 14) / 2, textW, 14);
    return r;
}

/** @brief 局部矩形是否与 dirty 相交（dirty=NULL 表示整幅绘制）。
 *  @details 局部刷新的元素级跳过判据：**只有元素的完整墨迹矩形与 dirty
 *           不相交时才允许跳过**；相交即整元素照旧落墨，由 PAINT 裁剪把
 *           像素收口在脏区内。这样绘制顺序/参数与整幅路径完全相同，
 *           脏区内像素必然逐位一致。 */
static bool xgroupbox_rectHits(const XRect* rect, const XRect* dirty)
{
    if (!rect) return false;
    return !dirty || XRect_intersects(rect, dirty);
}

/** @brief 标题带（含外扩）矩形：标题文本/勾选框/上框线所在横带。
 *  @details 复用绘制几何（标题带高度 = xgroupbox_titleHeight，勾选框/
 *           文本矩形都在其内），仅纵向加 XGROUPBOX_TITLE_INK_SLOP 覆盖
 *           字形越界；宽度取控件全宽（标题可左/中/右对齐）。
 *           标题类 setter 的标脏与绘制门禁经 xgroupbox_titleInkRect
 *           在本带区基础上再并入文本实测墨迹。 */
static XRect xgroupbox_titleBandRect(const XGroupBox* self)
{
    XRect r;
    int titleH;
    int w;

    XMemset(&r, 0, sizeof(r));
    if (!self) return r;
    titleH = xgroupbox_titleHeight(self);
    if (titleH <= 0) return r;
    w = XWidget_width((XWidget*)self);
    XRect_init(&r, 0, 0, w, titleH + XGROUPBOX_TITLE_INK_SLOP);
    return r;
}

/** @brief 标题墨迹矩形：标题带 ∪ 标题文本实测墨迹（含字体基线外扩）。
 *  @details 标题带高度是编译期常量（14px 文本行 + 2px 间距），字号放大
 *           后字形会越出该带；局部刷新若只按带区判相交，越界字形会被
 *           留在脏区外。这里用**绘制同源几何**（xgroupbox_titleTextRect
 *           的基线 = tr.y + tr.height - 2）配 XPainter_textAscent/Descent
 *           实测墨迹，与带区求并——常见字号并集仍只是顶部约 20px 的
 *           横带，不退回整控件。 */
static XRect xgroupbox_titleInkRect(const XGroupBox* self)
{
    XRect out;
    const char* text;
    if (!self) {
        XMemset(&out, 0, sizeof(out));
        return out;
    }
    out = xgroupbox_titleBandRect(self);
    if (out.height <= 0) return out;
    text = xgroupbox_titleText(self);
    if (text[0] != '\0') {
        XFont font = XWidget_font((XWidget*)self);
        XRect tr = xgroupbox_titleTextRect(self);
        int baseline = tr.y + tr.height - 2; /* 与 drawControl 的 drawText 同源。 */
        int asc = XPainter_textAscent(&font);
        int desc = XPainter_textDescent(&font);
        int w = XPainter_textWidth(&font, text);
        XRect ink;
        if (asc + desc <= 0) { asc = 14; desc = 4; }
        /* 左右/上下各留 1px 覆盖字形盒取整与抗锯齿溢出。 */
        XRect_init(&ink, tr.x, baseline - asc - 1,
                   (w > 0 ? w : tr.width) + 2, asc + desc + 2);
        out = XRect_united(&out, &ink);
        XClassDeinit(&font);
    }
    return out;
}

/** @brief 标题类 setter 脏区收窄：只标脏标题墨迹区；无标题带时回落整控件。
 *  @details 标题类 setter（文本/对齐/勾选标记）只改变标题带内的墨迹；
 *           框线几何只由 titleH/flat 决定（二者不变时框线像素不变）⇒
 *           无需整控件重绘。标题带高度为 0（无标题且不可勾选）说明本
 *           控件没有可见标题墨迹，回落 update() 保持既有语义。 */
static void xgroupbox_updateTitleBand(XGroupBox* self)
{
    XRect band;
    if (!self) return;
    band = xgroupbox_titleInkRect(self);
    if (band.width > 0 && band.height > 0)
        XWidget_updateRect((XWidget*)self, &band);
    else
        XWidget_update((XWidget*)self);
}

/** @brief 判断局部坐标是否落在「可点击切换勾选」区。
 *  @details 对标 QGroupBox::mousePressEvent / mouseReleaseEvent
 *           （qgroupbox.cpp:667-729）：`hitTestComplexControl(CC_GroupBox)`
 *           命中 `SC_GroupBoxCheckBox | SC_GroupBoxLabel` 才算可切换。
 *           X 无样式命中查询，按 **指示器矩形 ∪ 标题文本矩形** 等价实现
 *           （两矩形都与绘制同源）：
 *             - 指示器矩形：可勾选时勾选框自身——**空标题也能点中**
 *               （旧实现要求标题非空，空标题 + 可勾选时压根点不动）；
 *             - 标题文本矩形：标题非空时的文本区。
 *           不可勾选时调用方本就早退，这里不再重复判。 */
static bool xgroupbox_titleRowHit(const XGroupBox* self, const XPoint* pos)
{
    XRect ind;
    XRect text;

    if (!self || !pos) return false;
    if (self->m_checkable) {
        ind = xgroupbox_indicatorRect(self);
        if (XRect_contains(&ind, pos->x, pos->y)) return true;
    }
    text = xgroupbox_titleTextRect(self);
    if (text.width <= 0 || text.height <= 0) return false;
    return XRect_contains(&text, pos->x, pos->y);
}

/** @brief 把全部子控件的启用状态同步为 enabled（递归由 XWidget_setEnabled
 *         传播；对标 QGroupBoxPrivate::_q_setChildrenEnabled）。 */
static void xgroupbox_setChildrenEnabled(XGroupBox* self, bool enabled)
{
    const XVector* children;
    size_t n;
    size_t i;
    if (!self) return;
    children = XObject_children((XObject*)self);
    n = children ? XVector_size_base((const XContainer*)children) : 0;
    for (i = 0; i < n; ++i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
        XWidget* widget;
        if (!child || !child->m_is_widget) continue;
        widget = (XWidget*)child;
        /* 对标 Qt：顶层子窗口不受分组框勾选状态影响。 */
        if (widget->m_isWindow) continue;
        if (XWidget_isEnabled(widget) != enabled)
            XWidget_setEnabled(widget, enabled);
    }
}

/** @brief 发射 bool 参数信号（对标 abstractbutton_emitBool 模式）。 */
static void xgroupbox_emitBool(XGroupBox* self, size_t signal, bool value)
{
    XVarList* arguments = XVarList_Create(XVar(bool, value));
    if (!arguments) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, arguments, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(arguments);
    }
}

/* ==================== 绘制 ==================== */

/** @brief 绘制边框 + 标题（标题以 Base 底色挖空边框线）。
 *  @param self    分组框对象。
 *  @param painter 画笔（已绑定绘制图像并应用平移/裁剪）。
 *  @param dirty   脏区矩形（局部坐标；NULL=整幅绘制，与旧路径逐位一致）。
 *  @details 元素级跳过只改变「画不画」，不改变任何绘制参数与先后顺序；
 *           相交元素整段照画、由调用方设置的 PAINT 裁剪收口。因此
 *           脏区内像素与 dirty=NULL 的整幅绘制逐位相同。
 */
static void xgroupbox_drawControlDirty(const XGroupBox* self,
                                       XPainter* painter,
                                       const XRect* dirty)
{
    XRect r = XWidget_rect((XWidget*)self);
    uint32_t base;
    uint32_t dark;
    uint32_t light;
    uint32_t windowText;
    int titleH;
    char text[64];
    r.x = 0;
    r.y = 0;
    if (r.width <= 2 || r.height <= 2) return;

    base       = xgroupbox_color(self, XPaletteColorRole_Base);
    dark       = xgroupbox_color(self, XPaletteColorRole_Dark);
    light      = xgroupbox_color(self, XPaletteColorRole_Light);
    windowText = xgroupbox_color(self, XPaletteColorRole_WindowText);
    titleH = xgroupbox_titleHeight(self);

#if XSTYLE_ON
    if (XWidget_style((const XWidget*)self) != NULL) {
        /* Fusion/公共风格接管：分组框整体走 CC_GroupBox（镂空边框 +
         * 标题 + 勾选框完整复刻）。**样式路径不做元素级跳过**——样式实现
         * 可能不止边框/标题/指示器（QSS 样式会给整个 m_rect 画背景/边框，
         * 见 VXStyleSheetStyle_drawComplexControl），按「边框带」门禁会漏
         * 掉内容区墨迹；拆样式内部实现又会随样式漂移 ⇒ 整段绘制、由
         * PAINT 裁剪收口（脏区内像素与整幅一致，脏区外不落墨）。 */
        XStyle* style = XWidget_style((const XWidget*)self);
        XStyleOption opt;
        XStyleOption_init(&opt, XStyleCC_GroupBox);
        opt.m_rect = r;
        opt.m_state = XWidget_isEnabled((XWidget*)self)
            ? XStyleState_Enabled : 0;
        if (XWidget_hasFocus((XWidget*)self))
            opt.m_state |= XStyleState_HasFocus;
        if (XWidget_underMouse((XWidget*)self) &&
            XWidget_isEnabled((XWidget*)self))
            opt.m_state |= XStyleState_MouseOver;
        opt.m_text = xgroupbox_titleText(self);
        opt.m_flat = self->m_flat;
        opt.m_checkable = self->m_checkable;
        opt.m_checked = self->m_checked;
#if XPALETTE_ON
        opt.m_palette = XWidget_palette((XWidget*)self);
#endif
        XStyle_drawComplexControl_base(style, XStyleCC_GroupBox, &opt,
                                       painter, (XWidget*)self);
        return;
    }
#endif /* XSTYLE_ON */
    /*
     * 边框与「勾选框 + 标题文本」解耦：不再因无标题文本而早退。标题带
     * （titleH）在「有标题文本」或「可勾选」时都非零，勾选框必须画在
     * 这条带里（旧实现在无标题时先 return ⇒ 空标题可勾选分组框连勾选
     * 框都不显示，而样式路径却会画 ⇒ 两条路径外观不一致）。
     */
    XSnprintf(text, sizeof(text), "%s", xgroupbox_titleText(self));

    if (self->m_flat) {
        /* 扁平：有标题文本时只在文本两侧各画一段短边框线；无标题文本时
         * 整条上边线（对标 QCommonStyle::drawComplexControl 的 flat 分支
         * `drawLine(rect.x, rect.y+1, rect.right, ...)`）。上边线取标题带
         * 中部（titleH/2），与 PE_FrameGroupBox 的 frameRect.setTop(
         * topMargin) 同口径。 */
        int midY = r.y + titleH / 2;
        int leftEnd;
        int rightStart;
        if (text[0] == '\0') {
            XRect line = { r.x, midY, r.width, 1 };
            if (xgroupbox_rectHits(&line, dirty))
                XPainter_fillRect(painter, &line, dark);
        } else {
            XRect tr = xgroupbox_titleTextRect(self);
            /* 左侧短线止于勾选框（可勾选时）或文本前；右侧从文本后开始。 */
            leftEnd = self->m_checkable
                          ? (r.x + XGROUPBOX_CONTENT_LEFT - 2)
                          : (r.x + tr.x - 2);
            {
                XRect line = { r.x, midY,
                               (leftEnd > r.x) ? (leftEnd - r.x) : 0, 1 };
                if (xgroupbox_rectHits(&line, dirty))
                    XPainter_fillRect(painter, &line, dark);
            }
            rightStart = r.x + tr.x + tr.width + 2;
            {
                XRect line = { rightStart, midY,
                               (rightStart < r.x + r.width)
                                   ? (r.x + r.width - rightStart) : 0, 1 };
                if (xgroupbox_rectHits(&line, dirty))
                    XPainter_fillRect(painter, &line, dark);
            }
        }
    } else {
        /* 常规（对标 Fusion PE_FrameGroupBox 的 1px 中性边框）：
         * 左/右/下三边整段 1px Dark；上边线在标题两侧（起于标题区中部）。 */
        int midY = r.y + titleH / 2;
        XRect left = { r.x, midY, 1, r.y + r.height - midY };
        if (xgroupbox_rectHits(&left, dirty))
            XPainter_fillRect(painter, &left, dark);
        {
            XRect right = { r.x + r.width - 1, midY, 1,
                            r.y + r.height - midY };
            if (xgroupbox_rectHits(&right, dirty))
                XPainter_fillRect(painter, &right, dark);
        }
        {
            XRect bottom = { r.x + 1, r.y + r.height - 1, r.width - 2, 1 };
            if (xgroupbox_rectHits(&bottom, dirty))
                XPainter_fillRect(painter, &bottom, dark);
        }
        {
            XRect innerL = { r.x + 1, midY + 1, 1, r.y + r.height - midY - 1 };
            if (xgroupbox_rectHits(&innerL, dirty))
                XPainter_fillRect(painter, &innerL, light);
        }
        {
            XRect topSeg = { r.x, midY, r.width, 1 };
            if (xgroupbox_rectHits(&topSeg, dirty))
                XPainter_fillRect(painter, &topSeg, dark);
        }
    }

    /* 勾选框（可勾选时）：标题带左侧自绘 12px 小勾选框；矩形与命中判定
     * 同源（xgroupbox_indicatorRect）。画在边框之后，底矩形盖住边框线。
     * 指示器全部墨迹（底/四边/对勾线段）都落在 cb 矩形内 ⇒ 以 cb 作
     * 整块门禁。 */
    if (self->m_checkable) {
        XRect cb = xgroupbox_indicatorRect(self);
        XRect edge;
        cb.x += r.x;
        cb.y += r.y;
        if (xgroupbox_rectHits(&cb, dirty)) {
            edge = cb;
            XPainter_fillRect(painter, &cb, base);      /* 底（覆盖边框线） */
            edge = cb; edge.height = 1;                 /* 上 Dark */
            XPainter_fillRect(painter, &edge, dark);
            edge = cb; edge.width = 1;                  /* 左 Dark */
            XPainter_fillRect(painter, &edge, dark);
            edge = cb; edge.x = cb.x + cb.width - 1; edge.width = 1; /* 右 Light */
            XPainter_fillRect(painter, &edge, light);
            edge = cb; edge.y = cb.y + cb.height - 1; edge.height = 1; /* 下 Light */
            XPainter_fillRect(painter, &edge, light);
            if (self->m_checked) {
                /* 勾选标记：两段斜线（近似对勾）。 */
                XPainter_setPen(painter, windowText);
                XPainter_drawLine(painter, cb.x + 2, cb.y + 6,
                                  cb.x + 5, cb.y + 9);
                XPainter_drawLine(painter, cb.x + 5, cb.y + 9,
                                  cb.x + 10, cb.y + 3);
            }
        }
    }

    /* 标题文本：Base 底色矩形挖空边框线 + WindowText 文本（几何与命中
     * 判定同源：xgroupbox_titleTextRect）。无标题文本时整段跳过。
     * 门禁用「标题带（含外扩）」而非窄文本矩形：字形按真实字体基线
     * 绘制，可能越过 14px 文本行 1~2px；用带区保证越界字形也参与重绘。 */
    if (text[0] != '\0') {
        XRect tr = xgroupbox_titleTextRect(self);
        int backX;
        int backW;
        bool titleHit = !dirty;
        /* 挖空矩形：可勾选时从勾选框右缘起（覆盖间隔），否则文本左 2px。 */
        backX = self->m_checkable
            ? (r.x + XGROUPBOX_CONTENT_LEFT + XGROUPBOX_CHECKBOX_SIZE)
            : (r.x + tr.x - 2);
        backW = r.x + tr.x + tr.width + 2 - backX;
        if (backW < 0) backW = 0;
        if (dirty) {
            XRect band = xgroupbox_titleInkRect(self);
            titleHit = XRect_intersects(&band, dirty);
        }
        if (titleHit) {
            XRect back = { backX, r.y + tr.y, backW, tr.height };
            XPainter_fillRect(painter, &back, base);
            XPainter_drawText(painter, r.x + tr.x,
                              back.y + tr.height - 2, text, windowText);
        }
    }
}

/** @brief 公共绘制入口（整幅语义；供既有调用方/调试路径使用）。 */
void XGroupBox_drawControl(const XGroupBox* self, XPainter* painter)
{
    xgroupbox_drawControlDirty(self, painter, NULL);
}

/* ==================== 虚槽实现 ==================== */

/** @brief 控件事件入口（对标 QGroupBox::event）。
 *  @details 本框架的子对象事件（CHILD_ADDED 等）经事件入口分派而不走
 *           EXObject_ChildEvent 槽位，故在此拦截（对标 QGroupBox::
 *           childEvent，qgroupbox.cpp:362-391）：可勾选分组框新增子控件
 *           时按当前勾选态同步其可用性——已勾选恢复可用、未勾选立即禁用
 *           （Qt `if (d->checkable) { if (d->checked) w->setEnabled(true);
 *           else w->setEnabled(false); }`）。 */
static bool VXGroupBox_event(XWidget* self, XEvent* event)
{
    XEventType type;
    bool result;
    if (!self || !event) return false;
    type = XEvent_type(event);
    result = XClass_Parent(XWidget, EXObject_Event,
                           bool(*)(XObject*, XEvent*))((XObject*)self, event);
    if (type == XEVENT_TYPE_CHILD_ADDED) {
        XObject* child = XChildEvent_child((const XChildEvent*)event);
        if (child && child->m_is_widget) {
            XGroupBox* box = (XGroupBox*)self;
            /* 顶层子窗口不受分组框勾选状态影响（Qt `w->isWindow()` 早退）。 */
            if (box->m_checkable && !((XWidget*)child)->m_isWindow) {
                bool enable = box->m_checked;
                if (XWidget_isEnabled((XWidget*)child) != enable)
                    XWidget_setEnabled((XWidget*)child, enable);
            }
        }
    }
    return result;
}

/** @brief 调整大小事件：交父类后重绘（对标 QGroupBox::resizeEvent）。 */
static void VXGroupBox_resizeEvent(XWidget* self, XEvent* event)
{
    XClass_Parent(XWidget, EXWidget_ResizeEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
    XWidget_update(self);
}

/** @brief 焦点进入事件：交父类后重绘（对标 QGroupBox::focusInEvent）。 */
static void VXGroupBox_focusInEvent(XWidget* self, XEvent* event)
{
    XClass_Parent(XWidget, EXWidget_FocusInEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
    XWidget_update(self);
}

/** @brief 变更事件：交父类后按启用状态变化同步子控件可用性并重绘
 *         （对标 QGroupBox::changeEvent 的 EnabledChange 分支，
 *         qgroupbox.cpp:647-664）。 */
static void VXGroupBox_changeEvent(XWidget* self, XEvent* event)
{
    XGroupBox* box = (XGroupBox*)self;
    XEventType type;
    XClass_Parent(XWidget, EXWidget_ChangeEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
    if (!box || !event) return;
    type = XEvent_type(event);
    /* Qt 只在「被启用」且未勾选时把子控件禁用；禁用分组框本身不再改
     * 子控件状态（父链禁用自然生效）。此前任何启用变化都按勾选态重写
     * 一次子控件启用位（禁用分组框时反而把子控件置回启用）。 */
    if (type == XEVENT_TYPE_ENABLED_CHANGE && box->m_checkable &&
        XWidget_isEnabled((XWidget*)box) && !box->m_checked)
        xgroupbox_setChildrenEnabled(box, false);
    XWidget_update((XWidget*)box);
}

/** @brief 鼠标按下：标题区仅记录按压态，不立即切换（对标
 *  QGroupBox::mousePressEvent——设置 pressed 并重绘，勾选切换发生在
 *  标题区内的释放，对齐复选框点击语义）。非左键或非标题区交父类。 */
static void VXGroupBox_mousePressEvent(XWidget* self, XEvent* event)
{
    XGroupBox* box = (XGroupBox*)self;
    XMouseEvent* me;
    XPoint pos;
    if (!box || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS)
        return;
    me = (XMouseEvent*)event;
    if (XMouseEvent_button(me) != XMouseButton_LeftButton) {
        XEvent_ignore(event);
        return;
    }
    pos = XMouseEvent_position(me);
    box->m_pressed = box->m_checkable && xgroupbox_titleRowHit(box, &pos);
    if (box->m_pressed) {
        XEvent_accept(event);
        XWidget_update((XWidget*)self);
        return;
    }
    XClass_Parent(XWidget, EXWidget_MousePressEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief 鼠标移动：第一版无拖选语义，交父类处理（后续扩展拖选）。 */
static void VXGroupBox_mouseMoveEvent(XWidget* self, XEvent* event)
{
    XClass_Parent(XWidget, EXWidget_MouseMoveEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief 鼠标释放：按压源于标题区且在标题区内释放时切换勾选并发射
 *  clicked（对标 QGroupBox::mouseReleaseEvent 的指示器点击语义）。 */
static void VXGroupBox_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    XGroupBox* box = (XGroupBox*)self;
    XMouseEvent* me;
    XPoint pos;
    bool wasPressed;
    if (!box || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_RELEASE) {
        XClass_Parent(XWidget, EXWidget_MouseReleaseEvent,
                      void(*)(XWidget*, XEvent*))((XWidget*)self, event);
        return;
    }
    me = (XMouseEvent*)event;
    wasPressed = box->m_pressed;
    box->m_pressed = false;
    if (wasPressed && XMouseEvent_button(me) == XMouseButton_LeftButton) {
        pos = XMouseEvent_position(me);
        if (xgroupbox_titleRowHit(box, &pos)) {
            XGroupBox_setChecked(box, !box->m_checked); /* 变化时发射 toggled */
            XGroupBox_clicked_signal(box, box->m_checked);
            XEvent_accept(event);
            return;
        }
    }
    XClass_Parent(XWidget, EXWidget_MouseReleaseEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief 键盘按下：平台按压键（缺省 Space/Select，非自动重复）进入
 *         「勾选框按下」态并重绘（对标 QGroupBox::event 的 KeyPress 分支，
 *         qgroupbox.cpp:327-339）。其余按键交父类。
 *  @details 键集与按钮族**同源**（XAbstractButton_isButtonPressKey，
 *           = Qt 平台 ButtonPressKeys 的 {Key_Space, Key_Select}），不在此
 *           另抄一份。checkable 分组框在 setCheckable(true) 时取
 *           StrongFocus（qgroupbox.cpp:536），所以这条路径真能被走到——
 *           旧实现的虚表**没有登记** KeyPress/KeyRelease，焦点框里按空格
 *           毫无反应。
 *  @note      XABSTRACTBUTTON_ON=0（按钮族裁剪）时没有共享键集可复用，
 *             本槽与 KeyRelease 槽一并裁剪，行为回到裁剪前（不响应键盘）。 */
#if XABSTRACTBUTTON_ON
static void VXGroupBox_keyPressEvent(XWidget* self, XEvent* event)
{
    XGroupBox* box = (XGroupBox*)self;
    XKeyEvent* keyEvent;

    if (!box || !event)
        return;
    if (XEvent_type(event) != XEVENT_TYPE_KEY_PRESS) {
        XClass_Parent(XWidget, EXWidget_KeyPressEvent,
                      void(*)(XWidget*, XEvent*))((XWidget*)self, event);
        return;
    }
    keyEvent = (XKeyEvent*)event;
    if (XAbstractButton_isButtonPressKey(XKeyEvent_key(keyEvent)) &&
        !XKeyEvent_autoRepeat(keyEvent)) {
        box->m_pressed = true;
        XEvent_accept(event);
        XWidget_update((XWidget*)self);
        return;
    }
    XClass_Parent(XWidget, EXWidget_KeyPressEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief 键盘释放：按压键（非自动重复）且在按下态 ⇒ 切换勾选并发
 *         clicked（对标 QGroupBox::event 的 KeyRelease 分支，
 *         qgroupbox.cpp:340-355：`pressedControl` 为勾选框/标签时
 *         `d->click()`），其余按键交父类。
 *  @details 勾选切换与信号口径与鼠标释放路径完全一致
 *           （XGroupBox_setChecked 变化时发 toggled，随后 clicked）：
 *           `setChecked(!checked)` 在不可勾选时早退（同 Qt
 *           QGroupBox::setChecked 的 `!d->checkable` 闸）。 */
static void VXGroupBox_keyReleaseEvent(XWidget* self, XEvent* event)
{
    XGroupBox* box = (XGroupBox*)self;
    XKeyEvent* keyEvent;
    bool wasPressed;

    if (!box || !event)
        return;
    if (XEvent_type(event) != XEVENT_TYPE_KEY_RELEASE) {
        XClass_Parent(XWidget, EXWidget_KeyReleaseEvent,
                      void(*)(XWidget*, XEvent*))((XWidget*)self, event);
        return;
    }
    keyEvent = (XKeyEvent*)event;
    if (XAbstractButton_isButtonPressKey(XKeyEvent_key(keyEvent)) &&
        !XKeyEvent_autoRepeat(keyEvent)) {
        wasPressed = box->m_pressed;
        box->m_pressed = false;
        if (wasPressed) {
            XGroupBox_setChecked(box, !box->m_checked); /* 变化时发射 toggled */
            XGroupBox_clicked_signal(box, box->m_checked);
        }
        XEvent_accept(event);
        if (wasPressed)
            XWidget_update((XWidget*)self);
        return;
    }
    XClass_Parent(XWidget, EXWidget_KeyReleaseEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}
#endif /* XABSTRACTBUTTON_ON */

/** @brief 绘制事件：消费 PAINT 矩形，在 paintDevice 上平移裁剪后按脏区
 *         过滤元素并调用 drawControl。
 *  @details [局部刷新 2026-11-22] 与框架范式（XFrame/XCheckBox/XLabel）
 *           同式：`XPaintEvent_rect` 取脏区 → `XPainter_setClipRect`
 *           （ReplaceClip）收口；元素级跳过只决定「画不画」，不改绘制
 *           参数与顺序 ⇒ 脏区内像素与整幅绘制逐位一致（回归锁见
 *           XGroupBoxAlignTest.partialPaintConsumesPaintRect）。 */
static void VXGroupBox_paintEvent(XWidget* self, XEvent* event)
{
    XImage* image;
    XPoint offset;
    XPainter painter;
    XRect dirty;
#if XPAINTER_CLIP_ON && XWINDOWEVENT_ON
    XPaintEvent* pe;
#endif
    if (!self || !event || XEvent_type(event) != XEVENT_TYPE_PAINT) return;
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
    XMemset(&dirty, 0, sizeof(dirty));
    {
        /* dirty 恒为局部坐标（与下方绘制坐标同域）；XPAINTER_CLIP_ON=0
         * 的裁剪关闭构建里元素级跳过一并关闭（dirty 宽高=0 ⇒ 不传）。 */
        const XRect* dirtyPtr = NULL;
#if XPAINTER_CLIP_ON && XWINDOWEVENT_ON
        pe = (XPaintEvent*)event;
        dirty = XPaintEvent_rect(pe);
        XPainter_setClipRect(&painter, &dirty,
                             XPainterClipOperation_ReplaceClip);
        if (dirty.width > 0 && dirty.height > 0)
            dirtyPtr = &dirty;
#endif
        xgroupbox_drawControlDirty((XGroupBox*)self, &painter, dirtyPtr);
    }
    XPainter_end(&painter);
    XPainter_deinit(&painter);
}

/** @brief 深拷贝：基类 XWidget 深拷贝后复制全部分组框字段。 */
static void VXGroupBox_copy(XGroupBox* self, const XGroupBox* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XGroupBox_init(self, NULL, 0);
    XClass_Parent(XWidget, EXClass_Copy,
                  void(*)(XWidget*, const XWidget*))((XWidget*)self,
                                                     (const XWidget*)other);
    if (self->m_title && other->m_title)
        XString_assign(self->m_title, other->m_title);
    self->m_alignment = other->m_alignment;
    self->m_flat = other->m_flat;
    self->m_checkable = other->m_checkable;
    self->m_checked = other->m_checked;
}

/** @brief 移动语义：基类移动后转移字段，源对象归构造默认值。 */
static void VXGroupBox_move(XGroupBox* self, XGroupBox* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XGroupBox_init(self, NULL, 0);
    XClass_Parent(XWidget, EXClass_Move,
                  void(*)(XWidget*, XWidget*))((XWidget*)self,
                                               (XWidget*)other);
    if (self->m_title) XClassDelete(self->m_title);
    self->m_title = other->m_title;
    other->m_title = XString_create();
    self->m_alignment = other->m_alignment;
    self->m_flat = other->m_flat;
    self->m_checkable = other->m_checkable;
    self->m_checked = other->m_checked;
    /* m_title 已转移并重建。 */
    other->m_alignment = XAlignment_Left;
    other->m_flat = false;
    other->m_checkable = false;
    other->m_checked = false;
}

/* ==================== 生命周期 ==================== */

static void VXGroupBox_deinit(XGroupBox* self)
{
    if (!self) return;
    if (self->m_title) {
        XClassDelete(self->m_title);
        self->m_title = NULL;
    }
    XClass_Deinit_Parent(XWidget, (XWidget*)self);
}

XVtable* XGroupBox_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XGroupBox)
    XVTABLE_INHERIT_XCLASS(XWidget);

    XVTABLE_OVERLOAD_DEFAULT(EXObject_Event, VXGroupBox_event);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VXGroupBox_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ResizeEvent, VXGroupBox_resizeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_FocusInEvent, VXGroupBox_focusInEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ChangeEvent, VXGroupBox_changeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent,
                             VXGroupBox_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent,
                             VXGroupBox_mouseMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent,
                             VXGroupBox_mouseReleaseEvent);
    /* P0-79：可勾选分组框的键盘激活（Qt 走 event() 的 KeyPress/KeyRelease
     * 分支，qgroupbox.cpp:327-355）；此前虚表没有这两个槽 ⇒ 焦点框里按
     * 空格毫无反应。按钮族被裁剪时没有共享按压键集，两个槽一并裁剪。 */
#if XABSTRACTBUTTON_ON
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyPressEvent,
                             VXGroupBox_keyPressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyReleaseEvent,
                             VXGroupBox_keyReleaseEvent);
#endif /* XABSTRACTBUTTON_ON */
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXGroupBox_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXGroupBox_move);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXGroupBox_deinit);

    return XVTABLE_DEFAULT;
}

/** @brief 按当前标题计算最小尺寸提示（对标 QGroupBox::minimumSizeHint：
 *         标题文本宽 + 一个空格，可勾选时另加指示器宽与标签间距，非 flat
 *         再经样式 sizeFromContents(CT_GroupBox) 加 16；高取字体高与指示器
 *         高的较大者）。纯函数，不写缓存。
 * @details Qt 6.8 qgroupbox.cpp:456-473：
 *          `int baseWidth = metrics.horizontalAdvance(d->title) +
 *                          metrics.horizontalAdvance(u' ');`
 *          ——**空标题也加空格宽**（horizontalAdvance(QString()) 为 0，
 *          空格项无条件相加）；随后
 *          `style()->sizeFromContents(CT_GroupBox, &option, QSize(baseWidth,
 *          baseHeight), this)`，QCommonStyle 对非 flat 加 16
 *          （qcommonstyle.cpp:5016-5019）。旧实现两者都无 ⇒ 空标题分组框
 *          最小宽少一个空格、非 flat 少 16px。 */
static XSize xgroupbox_computeMinHint(const XGroupBox* self)
{
    XSize out;
    XFont font;
    const char* title;
    int baseW = 0;
    int baseH = 0;
    if (!self) { XSize_init(&out, 0, 0); return out; }
    font = XWidget_font((XWidget*)self);
    title = self->m_title ? XString_toUtf8(self->m_title) : NULL;
    /* 空标题也加空格宽（qgroupbox.cpp:464 的 horizontalAdvance(u' ')
     * 无条件相加，horizontalAdvance(QString()) 为 0）。 */
    baseW = XPainter_textWidth(&font, title ? title : "") +
            XPainter_textWidth(&font, " ");
    baseH = XPainter_textHeight(&font);
    XClassDeinit(&font);
    if (baseH <= 0) baseH = 14;
    /* 对标 QGroupBox::minimumSizeHint（qgroupbox.cpp:456-480）：可勾选时
     * baseWidth += PM_IndicatorWidth + PM_CheckBoxLabelSpacing，
     * baseHeight = max(baseHeight, PM_IndicatorHeight)。本框架的指示器即
     * 自绘勾选框（XGROUPBOX_CHECKBOX_SIZE）与它的间距
     * （XGROUPBOX_CHECKBOX_GAP），与绘制路径同源。 */
    if (self->m_checkable) {
        baseW += XGROUPBOX_CHECKBOX_SIZE + XGROUPBOX_CHECKBOX_GAP;
        if (baseH < XGROUPBOX_CHECKBOX_SIZE)
            baseH = XGROUPBOX_CHECKBOX_SIZE;
    }
    /* 样式 sizeFromContents(CT_GroupBox) 的非 flat 内缩
     * （qcommonstyle.cpp:5016-5019）。 */
    if (!self->m_flat)
        baseW += XGROUPBOX_FRAME_EXTRA_WIDTH;
    XSize_init(&out, baseW, baseH);
    return out;
}

/** @brief 刷新基类尺寸缓存（init 与 setTitle 共用；Qt 里 setTitle 会
 *         updateGeometry 并重算 minimumSizeHint）。 */
static void xgroupbox_refreshSizeHints(XGroupBox* self)
{
    XSize minHint;
    if (!self) return;
    minHint = xgroupbox_computeMinHint(self);
    XWidget_setMinimumSizeHint((XWidget*)self, &minHint);
}

void XGroupBox_init(XGroupBox* self, XWidget* parent, XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(XGroupBox));
    XWidget_init((XWidget*)self, parent, flags);
    XClassSetVtable(self, XGroupBox);

    self->m_title = XString_create();
    self->m_alignment = XAlignment_Left;
    self->m_flat = false;
    self->m_checkable = false;
    /* [Qt 对齐 2026-11-11] 内部 checked 初值即 true（qgroupbox.cpp:178
     * `checked = true`），与 checkable 无关：isChecked() = checkable &&
     * checked 仍为 false。这条初值决定了 setCheckable(true) 的
     * `setChecked(true)` 是同值早退 ⇒ **不发射** toggled（Qt 本机实测
     * toggled 计数 0），也决定 setCheckable(false) 不清勾选位。 */
    self->m_checked = true;
    self->m_pressed = false;
    /* 悬停外观 opt-in：面板绘制按 State_MouseOver 出悬停高亮，
     * ENTER/LEAVE 须标脏自矩形（对标 Qt polish 的 WA_Hover 收口）。 */
    XWidget_setAttribute((XWidget*)self, XWidgetAttribute_Hover, true);
    /* [minimumSizeHint 补齐 2026-10-27 框架对齐] Qt QGroupBox 不 override
     * sizeHint（继承 QWidget 缺省空尺寸），但 override minimumSizeHint
     * （qgroupbox.cpp:456-480）：标题文本宽 + 空格宽（**空标题也含空格**；
     * 可勾选时另加指示器宽与标签间距；非 flat 再经样式加 16），高取字高
     * （可勾选时取指示器高较大者）。
     * 补齐后布局竖排收缩有真实下界（此前 min=0，容器可被压塌）。 */
    xgroupbox_refreshSizeHints(self);
    /* P2-43：构造期即落内容边距（对标 Qt 构造里的 calculateFrame，
     * qgroupbox.cpp:185）——无标题时 (1,1,1,1)，后续标题/勾选变化
     * 各自重算。 */
    xgroupbox_applyContentsMargins(self);
}

XGroupBox* XGroupBox_create_ex(XMemoryType memory, XWidget* parent,
                               XWidgetFlags flags)
{
    XGroupBox* self = (XGroupBox*)XMemory_malloc(sizeof(XGroupBox), memory);
    if (!self) return NULL;
    XGroupBox_init(self, parent, flags);
    Set_Class_Memory(self, memory); Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 标题与样式 ==================== */

const char* XGroupBox_title(const XGroupBox* self)
{
    return xgroupbox_titleText(self);
}

void XGroupBox_setTitle(XGroupBox* self, const char* title)
{
    int oldTitleH;
    int newTitleH;
    if (!self) return;
    if (!title) title = "";
    /* [Qt 对齐 2026-11-22] 同值早退（qgroupbox.cpp:190-194：
     * `if (d->title == title) return;`）。文本相等时跳过
     * calculateFrame/尺寸提示/updateGeometry/update 全套失效；
     * 用 XString_equals_utf8（UTF-8 比较，不触碰内码缓冲）。 */
    if (self->m_title &&
        XString_equals_utf8(self->m_title, title, XChar_CaseSensitive))
        return;
    /* 标脏收窄（2026-11-22）：标题带高度不变 ⇒ 框线几何不变，墨迹只
     * 落在标题带内；高度变了（空⇔非空）⇒ 上框线起点/内容边距整体换
     * 轨，走整幅 update。 */
    oldTitleH = xgroupbox_titleHeight(self);
    if (!self->m_title) self->m_title = XString_create();
    if (self->m_title)
        XString_assign_utf8(self->m_title, title ? title : "");
    /* [Qt 对齐 2026-11-02] Qt 的 setTitle 会 updateGeometry() 并按新标题
       重算 minimumSizeHint；此前只 update() 不刷 hint → 标题变长后最小
       尺寸仍是旧值，布局按旧宽排。 */
    /* P2-43：标题变化重算内容边距（对标 Qt setTitle 的 calculateFrame，
     * qgroupbox.cpp:200；标题清空 ⇒ titleH=0 ⇒ 边距回落 (1,1,1,1)）。 */
    xgroupbox_applyContentsMargins(self);
    xgroupbox_refreshSizeHints(self);
    XWidget_updateGeometry((XWidget*)self);
    newTitleH = xgroupbox_titleHeight(self);
    if (newTitleH == oldTitleH)
        xgroupbox_updateTitleBand(self);
    else
        XWidget_update((XWidget*)self);
}

int XGroupBox_alignment(const XGroupBox* self)
{
    return self ? self->m_alignment : XAlignment_Left;
}

void XGroupBox_setAlignment(XGroupBox* self, int alignment)
{
    if (!self) return;
    /* 对标 QGroupBox::setAlignment（qgroupbox.cpp:259-264）：`d->align =
     * alignment;` **原样**存储（含垂直位/冲突位），alignment() 原样返回。
     * 本机 Qt 6.8 实测：setAlignment(Right|VCenter) 后 alignment()==130、
     * setAlignment(0x00FF) 后 ==255。绘制期只消费水平分量
     * （xgroupbox_horizAlign），等价 QStyle::alignedRect 的
     * AlignHorizontal_Mask 口径。此前只存水平分量并把非法值回退 Left，
     * 与 Qt 的存储语义不一致（既有回归用例按旧口径锁定，已登记迁移）。 */
    self->m_alignment = alignment;
    XWidget_updateGeometry((XWidget*)self);
    /* 标题对齐只移动标题带内的文本/边框缺口 ⇒ 标脏收窄到标题带。 */
    xgroupbox_updateTitleBand(self);
}

bool XGroupBox_isFlat(const XGroupBox* self)
{
    return self ? self->m_flat : false;
}

void XGroupBox_setFlat(XGroupBox* self, bool flat)
{
    if (!self || self->m_flat == flat) return;
    self->m_flat = flat;
    /* 非 flat 的 +16 进入 minimumSizeHint 算式（qcommonstyle.cpp:5016-5019
     * 经 QGroupBox::minimumSizeHint 消费）；Qt 的提示按需重算，本框架
     * minimumSizeHint 槽读缓存 ⇒ 这里同步刷新（与 setTitle/setCheckable
     * 同款；否则 flat 切换后缓存仍是旧值）。 */
    xgroupbox_refreshSizeHints(self);
    /* 对标 QGroupBox::setFlat（qgroupbox.cpp:499-506）：updateGeometry + update。 */
    XWidget_updateGeometry((XWidget*)self);
    XWidget_update((XWidget*)self);
}

/* ==================== 勾选状态 ==================== */

bool XGroupBox_isCheckable(const XGroupBox* self)
{
    return self ? self->m_checkable : false;
}

void XGroupBox_setCheckable(XGroupBox* self, bool checkable)
{
    bool wasCheckable;
    if (!self) return;
    /* 对标 QGroupBox::setCheckable（qgroupbox.cpp:526-553）逐行口径：
     *   ① 先写 checkable（Qt 在同值调用时**也**继续走完流程）；
     *   ② checkable=true ⇒ setChecked(true)（内部 checked 初值即 true ⇒
     *      首次同值早退、**不发** toggled）；仅「不可勾选→可勾选」时取
     *      StrongFocus、恢复子控件可用并 updateGeometry；
     *   ③ checkable=false ⇒ 只把焦点策略置 NoFocus、恢复子控件可用；
     *      **不**动 checked、**不**发 toggled（Qt 本机实测 toggled 计数
     *      不变）。底层 checked 位保留 ⇒ 再 setCheckable(true) 时
     *      setChecked(true) 仍同值早退（用户此前手动取消勾选过则真迁移
     *      并随之发 toggled，Qt 同）。
     *   ④ 仅在可勾选性真正变化时 updateGeometry + update。 */
    wasCheckable = self->m_checkable;
    self->m_checkable = checkable;
    if (checkable) {
        XGroupBox_setChecked(self, true);
        if (!wasCheckable) {
            XWidget_setFocusPolicy((XWidget*)self,
                                   XWidgetFocusPolicy_StrongFocus);
            xgroupbox_setChildrenEnabled(self, true);
        }
    } else {
        if (wasCheckable) {
            XWidget_setFocusPolicy((XWidget*)self,
                                   XWidgetFocusPolicy_NoFocus);
            xgroupbox_setChildrenEnabled(self, true);
        }
        /* Qt 末尾无条件再调一次 _q_setChildrenEnabled(true)（即便本次
         * 调用前就不可勾选）。 */
        xgroupbox_setChildrenEnabled(self, true);
        self->m_pressed = false;
    }
    if (wasCheckable != checkable) {
        /* P2-43：可勾选性变化重算内容边距（对标 Qt setCheckable 真变化
         * 分支的 calculateFrame，qgroupbox.cpp:548-551——可勾选后即便
         * 空标题也保标题带，titleH 恒为标题带高）。 */
        xgroupbox_applyContentsMargins(self);
        xgroupbox_refreshSizeHints(self);
        XWidget_updateGeometry((XWidget*)self);
        XWidget_update((XWidget*)self);
    }
}

bool XGroupBox_isChecked(const XGroupBox* self)
{
    /* 对标 Qt：isChecked() = checkable && checked。 */
    return self ? (self->m_checkable && self->m_checked) : false;
}

void XGroupBox_setChecked(XGroupBox* self, bool checked)
{
    if (!self || !self->m_checkable) return;
    if (self->m_checked == checked) return;
    self->m_checked = checked;
    /* 子控件可用性随勾选状态同步（未勾选禁用、勾选恢复，递归传播）：
     * 子控件各自随启用位变化标脏自己的矩形，不需要本控件整幅。 */
    xgroupbox_setChildrenEnabled(self, checked);
    XGroupBox_toggled_signal(self, checked);
    /* 勾选标记/指示器底只落在标题带；框线与标题文本不变 ⇒ 收窄标脏。 */
    xgroupbox_updateTitleBand(self);
}

/* ==================== 信号 ==================== */

void* XGroupBox_clicked_signal(XGroupBox* self, bool checked)
{
    if (!self)
        return (void*)(size_t)XGroupBox_clicked_signal;
    xgroupbox_emitBool(self, (size_t)XGroupBox_clicked_signal, checked);
    return (void*)(size_t)XGroupBox_clicked_signal;
}

void* XGroupBox_toggled_signal(XGroupBox* self, bool checked)
{
    if (!self)
        return (void*)(size_t)XGroupBox_toggled_signal;
    xgroupbox_emitBool(self, (size_t)XGroupBox_toggled_signal, checked);
    return (void*)(size_t)XGroupBox_toggled_signal;
}










#endif /* XWIDGET_ON && XGROUPBOX_ON */

#endif /* XGUI_ON */
