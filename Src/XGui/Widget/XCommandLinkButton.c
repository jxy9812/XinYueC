/******************************************************************************
 * @file       XCommandLinkButton.c
 * @brief      XCommandLinkButton 命令链接按钮实现（对标 Qt 6.8 QCommandLinkButton，继承 XPushButton）。
 * @details    实现要点：
 *             - 继承 XPushButton（对齐 Qt QCommandLinkButton : QPushButton），
 *               QAbstractButton/QPushButton 的公共状态/激活/自动重复/自动互斥/
 *               输入事件/信号与 autoDefault/default/flat/menu 全部由基类提供；
 *             - 本类只实现 QCommandLinkButton 特有部分：
 *               - description 描述文本属性（拥有 XString，copy/move/deinit
 *                 经 XClass_Parent 先调 XPushButton 基类槽位再处理本字段）；
 *               - 构造默认图标尺寸 20x20（对标 qcommandlinkbutton.cpp:189）、
 *                 尺寸策略 Preferred/Preferred + PushButton +
 *                 heightForWidth 位（对标 :184-187），heightForWidth 按
 *                 描述折行行数计算（对标 :309-317；折行以
 *                 ceil(描述宽/可用宽) 轻量等价 QTextLayout）；
 *               - drawContents 绘制 Window 背景 + 左侧大图标 + 标题/描述
 *                 双行文本（双行块垂直居中，描述使用次要角色色）；
 *                 图标为构造/StyleChange 时经
 *                 style()->standardIcon(SP_CommandLink) 取得的图标对象
 *                 （QCommonStyle 将 SP_CommandLink 映射为 SP_ArrowRight，
 *                 qcommonstyle.cpp:5976-5980），无图标对象时降级自绘
 *                 14x14 右向三角兜底；
 *               - 重载 ContentChanged 刷新双行 sizeHint、ChangeEvent 在
 *                 StyleChange 时重取标准图标（对标
 *                 QCommandLinkButton::event 的 StyleChange 分支）；
 *             - 不依赖任何平台 API；嵌入式由 XCOMMANDLINKBUTTON_ON 裁剪，
 *               且依赖 XPUSHBUTTON_ON。
 * @note       近似边界：heightForWidth 的描述折行为 ceil 除法估算（Qt
 *             经 QTextLayout 逐行断词），逐词断行边界可能有出入。
 * @author     XinYueC 团队
 ******************************************************************************/
#if XGUI_ON

#include "XCommandLinkButton.h"

#include "XAlgorithm.h"
#include "XStyle.h"
#include "XStyleOption.h"
#include "XAbstractButton_Protected.h"
#include "XWidget_Protected.h"
#include "XPainter.h"
#include "XPalette.h"
#include "XColor.h"
#include "XFont.h"
#include "XWindowEvent.h"
#include "XMemory.h"
#include "XString.h"
#include "XAlignment.h"

#if XWIDGET_ON && XABSTRACTBUTTON_ON && XPUSHBUTTON_ON && XCOMMANDLINKBUTTON_ON

/* ==================== 内部工具 ==================== */

/** @brief 左侧图标与文本间距。 */
#define COMMANDLINK_ICON_SPACING 6
/** @brief 内容左右边距。 */
#define COMMANDLINK_MARGIN 8
/** @brief 标题与描述行间距。 */
#define COMMANDLINK_LINE_SPACING 2
/** @brief 右侧箭头预留宽度。 */
#define COMMANDLINK_ARROW_WIDTH 14

/** @brief 从控件调色板读取颜色；调色板裁剪时回退黑色。 */
static uint32_t commandlink_color(const XCommandLinkButton* self,
                                  XPaletteColorGroup group,
                                  XPaletteColorRole role)
{
#if XPALETTE_ON
    XPalette palette;
    XColor color;
    if (!self) return 0xFF000000u;
    palette = XWidget_palette((const XWidget*)self);
    color = XPalette_color(&palette, group, role);
    /* 显式护栏（取证结论A-2，值不变）：调色板未设该角色时返回 Invalid
     * 色，XColor_rgba(Invalid) 按无效存储（alpha=65535、分量全 0）换算
     * 恒得 0xFF000000 不透明黑（XColor.c XColor_rgba 尾注）。此前该契
     * 约是隐式的——未来某调用方接入不含 PlaceholderText 的裸调色板
     * （如基类 standardPalette）时描述行会静默变黑而无人察觉。写成显
     * 式分支逐位等价，回退语义集中一处可审计。 */
    if (!XColor_isValid(&color))
        return 0xFF000000u;
    return XColor_rgba(&color);
#else
    (void)self;
    (void)group;
    (void)role;
    return 0xFF000000u;
#endif /* XPALETTE_ON */
}

/** @brief 返回用于尺寸/绘制的图标渲染尺寸（显式未设置时按 20x20）。 */
static XSize commandlink_iconSize(const XCommandLinkButton* self)
{
    const XAbstractButton* ab = (const XAbstractButton*)self;
    XSize out;

    XSize_init(&out, 20, 20);
    if (ab && XSize_isValid(&ab->m_iconSize) &&
        ab->m_iconSize.width > 0 && ab->m_iconSize.height > 0) {
        out = ab->m_iconSize;
    }
    return out;
}

#if XSTYLE_ON
/**
 * @brief      从当前样式取 SP_CommandLink 标准图标写入控件。
 * @details    对标 Qt 6.8 QCommandLinkButtonPrivate::init（构造取图标，
 *             qcommandlinkbutton.cpp:189-192：setIconSize(20,20) 后
 *             `setIcon(style()->standardIcon(SP_CommandLink, &opt, q))`）
 *             与 QCommandLinkButton::event 的 StyleChange 分支（换样式
 *             重取，qcommandlinkbutton.cpp:277-286，同样经 initStyleOption
 *             组装选项）。QCommonStyle::standardIcon 把 SP_CommandLink
 *             映射为右向箭头（qcommonstyle.cpp:5976-5980，rtl 时左向；
 *             本库 Arrow 族不做 rtl 分支，同组取右向）。样式未提供
 *             SP_CommandLink（返回 NULL）时保持现状（Qt 同口径：图标
 *             维持原值，drawContents 走无图标兜底）。
 */
static void commandlink_refreshStandardIcon(XCommandLinkButton* self)
{
    XStyle* style;
    XStyleOptionButton opt;
    XIcon* icon;

    if (!self) return;
    style = XWidget_style((XWidget*)self);
    if (!style) return;
    /* Qt 6.8 qcommandlinkbutton.cpp:281 的 `initStyleOption(&opt)` 是虚调用
       （public virtual），经虚分派入口走派生覆写。 */
    XCommandLinkButton_initStyleOption_base(self, &opt);
    icon = XStyle_standardIcon_base(style, XStyleSP_CommandLink,
                                    &opt.m_base, (const XWidget*)self);
    if (!icon) return;
    XAbstractButton_setIcon((XAbstractButton*)self, icon);
    XClassDelete((XClass*)icon);
}
#endif /* XSTYLE_ON */

/** @brief 按标题+描述双行与左侧图标计算建议尺寸。 */
static XSize commandlink_computeSizeHint(const XCommandLinkButton* self)
{
    const XAbstractButton* ab = (const XAbstractButton*)self;
    XSize out;
    XSize iconSize;
    XFont font;
    const char* title;
    XString* titleDisplay = NULL;
    const char* desc;
    int lineHeight;
    int titleWidth;
    int descWidth;
    int w;
    int h;

    if (!self) { XSize_init(&out, -1, -1); return out; }
    iconSize = commandlink_iconSize(self);
    font = XWidget_font((XWidget*)self);
    /* 标题度量显示文本（Qt TextShowMnemonic：'&' 不占宽）。 */
    title = XAbstractButton_displayTextUtf8(ab, &titleDisplay);
    if (!title) title = "";
    desc = self->m_description ? XString_toUtf8(self->m_description) : NULL;
    if (!desc) desc = "";
    lineHeight = XPainter_textHeight(&font);
    titleWidth = XPainter_textWidth(&font, title[0] ? title : "XXXX");
    descWidth = XPainter_textWidth(&font, desc);
    XClassDeinit(&font);
    if (titleDisplay)
        XClassDelete((XClass*)titleDisplay);

    w = COMMANDLINK_MARGIN * 2 + iconSize.width + COMMANDLINK_ICON_SPACING;
    if (titleWidth > w - COMMANDLINK_MARGIN * 2 - COMMANDLINK_ARROW_WIDTH)
        w = COMMANDLINK_MARGIN * 2 + titleWidth + COMMANDLINK_ARROW_WIDTH;
    if (descWidth > w - COMMANDLINK_MARGIN * 2 - COMMANDLINK_ARROW_WIDTH)
        w = COMMANDLINK_MARGIN * 2 + descWidth + COMMANDLINK_ARROW_WIDTH;

    h = COMMANDLINK_MARGIN + lineHeight;
    if (desc[0] != '\0')
        h += COMMANDLINK_LINE_SPACING + lineHeight;
    h += COMMANDLINK_MARGIN;
    if (h < iconSize.height + COMMANDLINK_MARGIN * 2)
        h = iconSize.height + COMMANDLINK_MARGIN * 2;

    XSize_init(&out, w, h);
    return out;
}

/**
 * @brief      计算最小建议尺寸（对标 QCommandLinkButton::minimumSizeHint）。
 * @details    Qt 6.8 qcommandlinkbutton.cpp:222-230：
 *               size = sizeHint();
 *               size.setHeight(max(descriptionOffset + bottomMargin,
 *                                  iconHeight + topMargin));
 *             即**宽沿用 sizeHint、高只保证「标题行 + 上下边距」**（图标
 *             只加一侧边距），因此最小高恒小于双行 sizeHint 高（本机
 *             Qt 6.8 探针：带描述 172x60 / minHint 172x37；无描述
 *             172x41 / minHint 172x37）。本实现取同口径，边距用本类
 *             对称常量 COMMANDLINK_MARGIN（标题行上下各一份）。
 */
static XSize commandlink_computeMinimumSizeHint(
    const XCommandLinkButton* self)
{
    XSize out;
    XFont font;
    int lineHeight;
    int minimumHeight;

    out = commandlink_computeSizeHint(self);
    if (!self || out.width < 0)
        return out;
    font = XWidget_font((XWidget*)self);
    lineHeight = XPainter_textHeight(&font);
    XClassDeinit(&font);
    minimumHeight = COMMANDLINK_MARGIN + lineHeight + COMMANDLINK_MARGIN;
    if (commandlink_iconSize(self).height + COMMANDLINK_MARGIN >
        minimumHeight) {
        minimumHeight =
            commandlink_iconSize(self).height + COMMANDLINK_MARGIN;
    }
    out.height = minimumHeight;
    return out;
}

/** @brief 刷新基类 XWidget 的 sizeHint/minimumSizeHint 存储位。 */
static void commandlink_refreshSizeHint(XCommandLinkButton* self)
{
    XSize hint;
    XSize minimumHint;
    if (!self) return;
    hint = commandlink_computeSizeHint(self);
    minimumHint = commandlink_computeMinimumSizeHint(self);
    XWidget_setSizeHint((XWidget*)self, &hint);
    XWidget_setMinimumSizeHint((XWidget*)self, &minimumHint);
}

/* ==================== 按宽度算高（对标 QCommandLinkButton::heightForWidth） ==================== */

/**
 * @brief      描述文本在给定控件宽度下占用的行高总和。
 * @details    Qt 经 QTextLayout 精确折行（qcommandlinkbutton.cpp:197-218
 *             descriptionHeight）；本库 Painter 无公开折行测量入口，取
 *             轻量等价：可用宽度 = 控件宽 - 左缘（边距+图标+间距）-
 *             右侧（箭头+边距），行数 = ceil(描述宽/可用宽)（至少一行），
 *             行高用控件字体的点阵行高。空描述返回 0。
 */
static int commandlink_descriptionHeight(const XCommandLinkButton* self,
                                         int width)
{
    XSize iconSize;
    XFont font;
    const char* desc;
    int descWidth;
    int avail;
    int lines;
    int lineHeight;

    if (!self) return 0;
    desc = self->m_description ? XString_toUtf8(self->m_description) : NULL;
    if (!desc || desc[0] == '\0') return 0;
    iconSize = commandlink_iconSize(self);
    font = XWidget_font((XWidget*)self);
    descWidth = XPainter_textWidth(&font, desc);
    lineHeight = XPainter_textHeight(&font);
    XClassDeinit(&font);
    avail = width - COMMANDLINK_MARGIN * 2 - iconSize.width -
            COMMANDLINK_ICON_SPACING - COMMANDLINK_ARROW_WIDTH;
    if (avail < lineHeight) avail = lineHeight; /* 极窄宽度按一行兜底。 */
    lines = (descWidth + avail - 1) / avail;
    if (lines < 1) lines = 1;
    return lines * lineHeight;
}

/**
 * @brief      XWidget heightForWidth 回调（对标 Qt heightForWidth，
 *             qcommandlinkbutton.cpp:309-317）。
 * @details    高度 = max(标题行 + 上下边距 + 描述折行高,
 *             图标高 + 上下边距)，与 computeSizeHint 的双行高度公式同源，
 *             仅把描述行高换成按宽度折行的行数。
 */
static int commandlink_heightForWidthHandler(XWidget* widget, int width,
                                             void* userData)
{
    XCommandLinkButton* self = (XCommandLinkButton*)widget;
    XFont font;
    int lineHeight;
    int height;
    int minHeight;

    (void)userData;
    if (!self || width < 0) return -1;
    font = XWidget_font(widget);
    lineHeight = XPainter_textHeight(&font);
    XClassDeinit(&font);
    height = COMMANDLINK_MARGIN + lineHeight + COMMANDLINK_MARGIN +
             commandlink_descriptionHeight(self, width);
    minHeight = commandlink_iconSize(self).height + COMMANDLINK_MARGIN * 2;
    if (height < minHeight) height = minHeight;
    return height;
}

int XCommandLinkButton_heightForWidth(const XCommandLinkButton* self,
                                      int width)
{
    return XWidget_heightForWidth((const XWidget*)self, width);
}

/* ==================== 描述文本（对标 QCommandLinkButton description） ==================== */

const XString* XCommandLinkButton_description(const XCommandLinkButton* self)
{
    return self ? self->m_description : NULL;
}

void XCommandLinkButton_setDescription(XCommandLinkButton* self,
                                       const XString* description)
{
    XString* copy;

    if (!self)
        return;
    if (self->m_description && description &&
        XString_equals(self->m_description, description,
                       XChar_CaseSensitive)) {
        return;
    }
    copy = description ? XString_create_copy(description) : XString_create();
    if (!copy)
        return;
    if (self->m_description)
        XClassDelete((XClass*)self->m_description);
    self->m_description = copy;
    commandlink_refreshSizeHint(self);
    XWidget_updateGeometry((XWidget*)self);
    XWidget_update((XWidget*)self);
}

void XCommandLinkButton_setDescription_2(XCommandLinkButton* self,
                                         const char* utf8)
{
    XString* text;

    if (!self)
        return;
    text = XString_create_utf8(utf8 ? utf8 : "");
    if (!text)
        return;
    XCommandLinkButton_setDescription(self, text);
    XClassDelete((XClass*)text);
}

/* ==================== 尺寸（对标 QCommandLinkButton sizeHint/minimumSizeHint） ==================== */

/** @brief SizeHint 基类默认实现（`VX*` 槽体，注册虚表默认槽；《api命名
 *         风格》`*_base` 契约：业务逻辑只放此处，外部唯一入口是虚分派
 *         `XWidget_sizeHint_base`，头文件提供 `XCommandLinkButton_sizeHint_base`
 *         宏别名。2026-11-12 命名契约整改：原无后缀公开函数 + VXSlot
 *         转发桥的二级跳形状已收敛）。 */
static XSize VXCommandLinkButton_sizeHint(const XWidget* self)
{
    return commandlink_computeSizeHint((const XCommandLinkButton*)self);
}

static XSize VXCommandLinkButton_minimumSizeHint(const XWidget* self)
{
    return commandlink_computeMinimumSizeHint((const XCommandLinkButton*)self);
}

/* ==================== 绘制（对标 QCommandLinkButton::paintEvent 内容） ==================== */

/**
 * @brief      填充按钮样式选项（P3-02，对标 QCommandLinkButton::
 *             initStyleOption，qcommandlinkbutton.cpp:232-236）。
 * @details    主体是 QPushButton::initStyleOption 等价填充
 *             （qpushbutton.cpp:388-409）：initFrom 承载
 *             state/rect/palette/字体度量；features 按
 *             XStyleOptionButtonFeature 位序（qstyleoption.h:219-222）
 *             落 Flat/HasMenu/AutoDefaultButton/DefaultButton，末尾置
 *             CommandLinkButton 位；Sunken/On/Raised 三分支按 Qt 逐条
 *             拆开（down→Sunken、checked→On、!flat&&!down→Raised）；
 *             text/icon/iconSize 借控件存储——m_text 取按钮文本的
 *             UTF-8 缓冲（同步消费期借用，同 XLineEdit_initStyleOption
 *             借占位文本口径），m_icon 借 XAbstractButton 的 XIcon 值
 *             成员。@note Qt 的 menuOpen→Sunken 分支未承载：XPushButton
 *             无菜单打开镜像位（弹出路径只在按压置 down）。
 * @note       **本函数按 Qt 的可见性公开**（Qt 6.8
 *             qcommandlinkbutton.h:36 的 initStyleOption 声明在 public
 *             段内，Qt 的 QCommandLinkButton::initStyleOption 是
 *             public virtual 覆写点，样式子类可覆写）。C 侧无虚表，
 *             以具名公开函数表达（XFrame/XLineEdit/XProgressBar 的
 *             X*_initStyleOption 同款公开先例）。
 */
void XCommandLinkButton_initStyleOption(const XCommandLinkButton* self,
                                        XStyleOptionButton* option)
{
    const XAbstractButton* ab;

    if (!self || !option) return;
    XStyleOptionButton_init(option, XStyleCE_PushButton);
    XStyleOption_initFrom(&option->m_base, (const XWidget*)self);
    option->m_base.m_type = (uint8_t)XStyleCE_PushButton;
    option->m_base.m_optionType = XStyleOptionType_Button;
    ab = (const XAbstractButton*)self;
    /* features（qpushbutton.cpp:392-399 位序 + CommandLinkButton）。 */
    option->m_features = XStyleOptionButtonFeature_None;
    if (self->m_base.m_flat)
        option->m_features |= XStyleOptionButtonFeature_Flat;
    if (self->m_base.m_menu)
        option->m_features |= XStyleOptionButtonFeature_HasMenu;
    if (XPushButton_autoDefault((const XPushButton*)self))
        option->m_features |= XStyleOptionButtonFeature_AutoDefaultButton;
    if (XPushButton_isDefault((const XPushButton*)self))
        option->m_features |= XStyleOptionButtonFeature_DefaultButton;
    option->m_features |= XStyleOptionButtonFeature_CommandLinkButton;
    /* state 三分支（qpushbutton.cpp:400-403）。 */
    if (ab->m_down)
        option->m_base.m_state |= XStyleState_Sunken;
    if (ab->m_checked)
        option->m_base.m_state |= XStyleState_On;
    if (!self->m_base.m_flat && !ab->m_down)
        option->m_base.m_state |= XStyleState_Raised;
    /* text/icon/iconSize（qpushbutton.cpp:406-408）。
       m_base.m_text 是扁平样式层（XStyleOption 通用文本槽）的消费入口，
       派生 m_text 是 Qt QStyleOptionButton::text 的形状位（Qt 侧
       QStyleOption 基类无 text 成员）；两者同源同值。 */
    option->m_base.m_text =
        ab->m_text ? XString_toUtf8(ab->m_text) : NULL;
    option->m_text = option->m_base.m_text;
    option->m_icon = (XIcon*)&ab->m_icon;
    option->m_iconSize = commandlink_iconSize(self);
}

void XCommandLinkButton_initStyleOption_base(const XCommandLinkButton* self,
                                             XStyleOptionButton* option)
{
    XCommandLinkButtonInitStyleOptionSlot slot;

    if (!self || !option)
        return;
    /* XVtableGetFunc 不查界，先按 XAbstractButton_*_base 同款守卫：
       虚表为空或未登记该尾部槽时回落默认填充体。 */
    if (!XClassGetVtable(self) ||
        XVtable_size(XClassGetVtable(self)) <=
            (size_t)EXCommandLinkButton_InitStyleOption) {
        XCommandLinkButton_initStyleOption(self, option);
        return;
    }
    slot = XClassGetVirtualFunc(self, EXCommandLinkButton_InitStyleOption,
                                XCommandLinkButtonInitStyleOptionSlot);
    if (slot)
        slot(self, option);
    else
        XCommandLinkButton_initStyleOption(self, option);
}

void XCommandLinkButton_drawContents(XCommandLinkButton* self,
                                     XPainter* painter)
{
    XAbstractButton* ab = (XAbstractButton*)self;
    XRect rect;
    XPaletteColorGroup group;
    uint32_t window, titleColor, descColor, arrowColor;
    XSize iconSize;
    XFont font;
    const char* title;
    XString* titleDisplay = NULL;
    const char* desc;
    int lineHeight;
    int textX;
    int titleBaseline;
    int descBaseline;

    if (!self || !painter) return;
    if (!XPainter_save(painter)) return;
    rect = XWidget_rect((XWidget*)self);
    group = XWidget_isEnabled((XWidget*)self) ? XPaletteColorGroup_Current
                                              : XPaletteColorGroup_Disabled;
#if XPALETTE_ON
    window = commandlink_color(self, group, XPaletteColorRole_Window);
    titleColor = commandlink_color(self, group, XPaletteColorRole_ButtonText);
    descColor = commandlink_color(self, group, XPaletteColorRole_PlaceholderText);
    /* 箭头取 ButtonText（对标 Qt 6.8：QCommandLinkButton 默认图标为
     * standardIcon(SP_CommandLink)，QCommonStyle 将其映射为
     * SP_ArrowRight 右向箭头标准图标，以文本类深色渲染）。 */
    arrowColor = commandlink_color(self, group, XPaletteColorRole_ButtonText);
#else
    window = 0xFFCFCFCFu;
    titleColor = 0xFF000000u;
    descColor = 0xFF808080u;
    arrowColor = 0xFF000000u;
#endif /* XPALETTE_ON */
    if (window == 0u)
        window = 0xFFCFCFCFu;
    if (titleColor == 0u)
        titleColor = 0xFF000000u;
    if (descColor == 0u)
        descColor = 0xFF808080u;
    if (arrowColor == 0u)
        arrowColor = 0xFF000000u;

#if XSTYLE_ON
    if (XWidget_style((const XWidget*)self) != NULL) {
        /* Fusion/公共风格接管：面板走 CE_PushButton（xcs 内部画
         * PE_PanelButtonCommand 悬停渐变/按下反转 + 焦点框），标题/
         * 描述/图标保留本控件绘制。选项经虚分派入口
         * XCommandLinkButton_initStyleOption_base 填充（对标 Qt
         * QCommandLinkButton::paintEvent 的 `initStyleOption(&opt)`
         * public virtual 调用，qcommandlinkbutton.cpp:326）；text/icon
         * 置空由本控件自绘（Qt 同款 option.text=QString();
         * option.icon=QIcon()，qcommandlinkbutton.cpp:328-329）。 */
        XStyle* style = XWidget_style((const XWidget*)self);
        XStyleOptionButton opt;
        XCommandLinkButton_initStyleOption_base(self, &opt);
        opt.m_base.m_text = NULL;
        opt.m_base.m_icon = NULL;
        opt.m_icon = NULL;
        opt.m_text = NULL;
        XStyle_drawControl_base(style, XStyleCE_PushButton, &opt.m_base,
                                painter, (XWidget*)self);
        goto xcl_style_label;
    }
#endif /* XSTYLE_ON */
    XPainter_fillRect(painter, &rect, window);

xcl_style_label:
    iconSize = commandlink_iconSize(self);
    font = XWidget_font((XWidget*)self);
    XPainter_setFont(painter, &font);
    /* 标题显示文本去助记符 '&'（Qt TextShowMnemonic）。 */
    title = XAbstractButton_displayTextUtf8(ab, &titleDisplay);
    if (!title) title = "";
    desc = XString_toUtf8(self->m_description ? self->m_description : NULL);
    if (!desc) desc = "";
    lineHeight = XPainter_textHeight(&font);
    textX = rect.x + COMMANDLINK_MARGIN + iconSize.width +
            COMMANDLINK_ICON_SPACING;

    /* 左侧大图标（垂直居中于整体）。 */
    if (!XIcon_isNull(&ab->m_icon)) {
        int iconX = rect.x + COMMANDLINK_MARGIN;
        int iconY = rect.y + (rect.height - iconSize.height) / 2;
        XIcon_paint(&ab->m_icon, painter, iconX, iconY,
                    iconSize.width, iconSize.height, XAlignment_Center,
                    XWidget_isEnabled((XWidget*)self) ? XIconMode_Normal
                                                      : XIconMode_Disabled,
                    ab->m_checked ? XIconState_On : XIconState_Off);
    }

    /* 标题（第一行）+ 描述（第二行）双行块整体垂直居中排布。
     * 结构对标 Qt 6.8 QCommandLinkButtonPrivate::titleRect()/
     * descriptionRect()（标题行在上、描述行紧随，行距
     * COMMANDLINK_LINE_SPACING）；但 Qt 固定 topMargin/bottomMargin=10
     * （qcommandlinkbutton.cpp:81-84），在 320x54 固定几何与本库字体
     * 度量（行高 22px 量级）下描述行会越过按钮下缘被削掉半截，故改为
     * 按双行块实际高度在按钮高度内垂直居中（整块高于按钮的极端情况
     * 退化为 2px 顶边距顶对齐，标题行优先保持可见）。 */
    if (title[0] != '\0' || desc[0] != '\0') {
        int ascent = XPainter_textAscent(&font);
        int blockH = lineHeight;
        int top;
        if (title[0] != '\0' && desc[0] != '\0')
            blockH += COMMANDLINK_LINE_SPACING + lineHeight;
        top = rect.y + (rect.height - blockH) / 2;
        if (top < rect.y + 2)
            top = rect.y + 2;
        if (title[0] != '\0') {
            titleBaseline = top + ascent;
            XPainter_drawText(painter, textX, titleBaseline, title,
                              titleColor);
            if (desc[0] != '\0') {
                descBaseline = titleBaseline + lineHeight +
                               COMMANDLINK_LINE_SPACING;
                XPainter_drawText(painter, textX, descBaseline, desc,
                                  descColor);
            }
        } else {
            descBaseline = top + ascent;
            XPainter_drawText(painter, textX, descBaseline, desc, descColor);
        }
    }

    /* 右侧大号右向箭头（14x14 实心三角，垂直居中）——**无图标兜底**。
     * Qt 6.8 QCommandLinkButton 构造/StyleChange 即持有
     * style()->standardIcon(SP_CommandLink) 图标对象（图标尺寸
     * 20x20），绘制只走左缘图标路径（qcommandlinkbutton.cpp:338-345
     * 的 `if (!icon().isNull())`），右缘**不再**另画箭头；本库仅在
     * 图标对象为空（样式未提供 SP_CommandLink，或被显式 setIcon(NULL)
     * 清掉）时保留旧的自绘右缘三角，避免"箭头彻底消失"的退化。 */
    if (XIcon_isNull(&ab->m_icon) &&
        rect.width >= COMMANDLINK_MARGIN * 2 + COMMANDLINK_ARROW_WIDTH) {
        int arrowX = rect.x + rect.width - COMMANDLINK_MARGIN -
                     COMMANDLINK_ARROW_WIDTH;
        int arrowY = rect.y + (rect.height - COMMANDLINK_ARROW_WIDTH) / 2;
        int k;
        for (k = 0; k < COMMANDLINK_ARROW_WIDTH; ++k) {
            int t = (k < COMMANDLINK_ARROW_WIDTH / 2)
                        ? k
                        : (COMMANDLINK_ARROW_WIDTH - 1 - k);
            int rowW = 2 * (t + 1);
            if (rowW > COMMANDLINK_ARROW_WIDTH)
                rowW = COMMANDLINK_ARROW_WIDTH;
            /* 左对齐行：左缘竖直、右缘向中线收尖，成右向三角（▶）。
             * 右对齐会得到镜像的左向三角（◀，方向 bug）。 */
            XPainter_fillRect(painter,
                &(XRect){arrowX, arrowY + k, rowW, 1}, arrowColor);
        }
    }
    XClassDeinit(&font);
    if (titleDisplay)
        XClassDelete((XClass*)titleDisplay);
    XPainter_restore(painter);
}

/* ==================== 虚槽实现（对标 QCommandLinkButton 事件与生命周期） ==================== */

/** @brief 重载 ContentChanged 保护槽：文本/图标变化后刷新本类双行 sizeHint。 */
static void VXCommandLinkButton_contentChanged(XAbstractButton* base)
{
    XCommandLinkButton* self = (XCommandLinkButton*)base;

    if (self)
        commandlink_refreshSizeHint(self);
}

/** @brief 重载 ChangeEvent 保护槽：StyleChange 重取 SP_CommandLink 标准图标。
 *  @details XWidget 把 XEVENT_TYPE_STYLE_CHANGE 路由进 EXWidget_ChangeEvent
 *           槽（XWidget.c case XEVENT_TYPE_STYLE_CHANGE →
 *           XWidget_changeEvent_base），即 Qt QWidget::event 的
 *           `case QEvent::StyleChange: changeEvent(e)` 同位路径；Qt 侧
 *           QCommandLinkButton::event 在该事件里无条件重取标准图标
 *           （qcommandlinkbutton.cpp:277-286）——本类在 ChangeEvent 槽里
 *           做同一件事（换样式后图标跟随新样式，连用户 setIcon 的图标
 *           也被覆盖，Qt 同口径）。 */
static void VXCommandLinkButton_changeEvent(XWidget* self, XEvent* event)
{
#if XSTYLE_ON
    if (self && event && XEvent_type(event) == XEVENT_TYPE_STYLE_CHANGE)
        commandlink_refreshStandardIcon((XCommandLinkButton*)self);
#else
    (void)self;
    (void)event;
#endif /* XSTYLE_ON */
    XClass_Parent(XPushButton, EXWidget_ChangeEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

static void VXCommandLinkButton_paintEvent(XWidget* self, XEvent* event)
{
#if !XPALETTE_ON || !XWINDOWEVENT_ON
    (void)self;
    (void)event;
    return;
#else
    XImage* image;
    XPoint offset;
    XPainter painter;
#if XPAINTER_CLIP_ON
    XPaintEvent* pe;
    XRect clip;
#endif
    if (!self || !event || XEvent_type(event) != XEVENT_TYPE_PAINT) return;
#if XPAINTER_CLIP_ON
    pe = (XPaintEvent*)event;
#endif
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
    clip = XPaintEvent_rect(pe);
    XPainter_setClipRect(&painter, &clip, XPainterClipOperation_ReplaceClip);
#endif
    XCommandLinkButton_drawContents((XCommandLinkButton*)self, &painter);
    XPainter_end(&painter);
    XPainter_deinit(&painter);
#endif /* XPALETTE_ON && XWINDOWEVENT_ON */
}

static void VXCommandLinkButton_copy(XCommandLinkButton* self,
                                     const XCommandLinkButton* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XCommandLinkButton_init(self, NULL, 0);
    XClass_Parent(XPushButton, EXClass_Copy,
                  void(*)(XPushButton*, const XPushButton*))(
                      (XPushButton*)self, (const XPushButton*)other);
    if (self->m_description) {
        XClassDelete((XClass*)self->m_description);
        self->m_description = NULL;
    }
    self->m_description =
        other->m_description ? XString_create_copy(other->m_description)
                             : XString_create();
}

static void VXCommandLinkButton_move(XCommandLinkButton* self,
                                     XCommandLinkButton* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XCommandLinkButton_init(self, NULL, 0);
    XClass_Parent(XPushButton, EXClass_Move,
                  void(*)(XPushButton*, XPushButton*))(
                      (XPushButton*)self, (XPushButton*)other);
    if (self->m_description) {
        XClassDelete((XClass*)self->m_description);
        self->m_description = NULL;
    }
    self->m_description = other->m_description;
    other->m_description = XString_create();
}

static void VXCommandLinkButton_deinit(XCommandLinkButton* self)
{
    if (!self) return;
    if (self->m_description) {
        XClassDelete((XClass*)self->m_description);
        self->m_description = NULL;
    }
    XClass_Deinit_Parent(XPushButton, (XPushButton*)self);
}

/* ==================== 类虚表 ==================== */

XVtable* XCommandLinkButton_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XCommandLinkButton)
    XVTABLE_INHERIT_XCLASS(XPushButton);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_SizeHint, VXCommandLinkButton_sizeHint);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MinimumSizeHint, VXCommandLinkButton_minimumSizeHint);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractButton_ContentChanged,
                             VXCommandLinkButton_contentChanged);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ChangeEvent,
                             VXCommandLinkButton_changeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent,
                             VXCommandLinkButton_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXCommandLinkButton_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXCommandLinkButton_move);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXCommandLinkButton_deinit);
    /* 尾部追加槽的默认实现 = 现 public 填充体（Qt public virtual 覆写点）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXCommandLinkButton_InitStyleOption,
                             XCommandLinkButton_initStyleOption);
    /* 登记派生虚表：XAbstractButton 的自动互斥/实例识别依赖该登记表。 */
    XAbstractButton_registerClass(XVTABLE_DEFAULT);
    return XVTABLE_DEFAULT;
}

void XCommandLinkButton_init(XCommandLinkButton* self, XWidget* parent,
                             XWidgetFlags flags)
{
    XWidgetSizePolicy policy;
    XSize iconSize;

    if (!self) return;
    XMemset(self, 0, sizeof(XCommandLinkButton));
    XPushButton_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XCommandLinkButton);
    self->m_description = XString_create();
    /* 对标 Qt 6.8 QCommandLinkButtonPrivate::init：尺寸策略
       Preferred/Preferred + PushButton 且 heightForWidth 位开启
       （qcommandlinkbutton.cpp:184-187），图标尺寸 20x20。 */
    policy = XWidgetSizePolicy_create_ex(XWidgetSizePolicy_Preferred,
                                         XWidgetSizePolicy_Preferred,
                                         XWidgetSizePolicyControl_PushButton);
    XWidgetSizePolicy_setHeightForWidth(&policy, true);
    XWidget_setSizePolicyFull((XWidget*)self, &policy);
    XWidget_setHeightForWidthHandler((XWidget*)self,
                                     commandlink_heightForWidthHandler,
                                     NULL);
    XSize_init(&iconSize, 20, 20);
    XAbstractButton_setIconSize((XAbstractButton*)self, &iconSize);
    /* 构造即带 SP_CommandLink 标准图标（qcommandlinkbutton.cpp:189-192：
     * setIconSize(20,20) 后 setIcon(style()->standardIcon(SP_CommandLink))，
     * icon() 非空、绘于左缘）。样式层裁剪时跳过（drawContents 走无图标
     * 兜底）。 */
#if XSTYLE_ON
    commandlink_refreshStandardIcon(self);
#endif /* XSTYLE_ON */
    commandlink_refreshSizeHint(self);
}

XCommandLinkButton* XCommandLinkButton_create_ex(XMemoryType memory,
                                                 XWidget* parent,
                                                 XWidgetFlags flags)
{
    XCommandLinkButton* self = (XCommandLinkButton*)XMemory_malloc(
        sizeof(XCommandLinkButton), memory);
    if (!self) return NULL;
    XMemset(self, 0, sizeof(XCommandLinkButton));
    XCommandLinkButton_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

#endif /* XWIDGET_ON && XABSTRACTBUTTON_ON && XPUSHBUTTON_ON && XCOMMANDLINKBUTTON_ON */

#endif /* XGUI_ON */
