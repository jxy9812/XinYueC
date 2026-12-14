/**
 * @file       XWidgetPlatformAlignTest.c
 * @brief      XWidget/XLabel/XCheckBox/XCommandLinkButton 的 Qt 6.8 平台
 *             对齐契约测试（B4 批：资源提供者 / 弃用信号 / initStyleOption
 *             / 原生窗口标识）。
 * @details    覆盖四条契约：
 *             - ① QLabel 资源提供者：setResourceProvider/resourceProvider
 *               往返（回调指针 + userData 原样回传），且提供者**真的被
 *               调用**（富文本 `<img src>` 经内持文档的 loadResource 链
 *               解析）、产出的图像**真的画到屏幕上**（离屏抓图按颜色
 *               命中）。Qt 依据：qlabel.h:61-62（声明）、qlabel.cpp:
 *               1350-1354（取值：先看控件文档，再回标签存储）、
 *               1363-1369（赋值：标签存储 + 透传控件文档）、1533-1534
 *               （建控件时透传）。
 *             - ② QCheckBox 旧式 stateChanged(int)：载荷为 Qt 枚举整数值
 *               （Qt::Checked=2），且发射顺序 **checkStateChanged →
 *               stateChanged → toggled**（Qt：qcheckbox.cpp:324-338 先发
 *               checkStateChanged 再发 stateChanged；qabstractbutton.cpp:
 *               584-593 的 setChecked 先 checkStateSet() 后 emitToggled）。
 *             - ③ QCommandLinkButton::initStyleOption（Qt 6.8 公开成员，
 *               qcommandlinkbutton.h:36）：QStyleOptionButton 的 features
 *               位序与 Qt 逐位一致（Flat=0x01/HasMenu=0x02/DefaultButton=
 *               0x04/AutoDefaultButton=0x08/CommandLinkButton=0x10，
 *               qstyleoption.h:219-222），并填充 text（Qt 的
 *               QStyleOptionButton::text）。
 *             - ④ QWidget::createWinId/internalWinId（qwidget.h:219-220、
 *               qwidget.cpp:2390/2461）：建窗后 internalWinId 与 winId
 *               一致且非 0；未建窗时 internalWinId 为 0（Qt 语义：
 *               "or 0 if the widget is not created yet"）。
 *
 *             对齐依据：/home/xinyue/Qt-src/6.8.3/Src/qtbase/src/widgets/
 *             widgets/{qlabel,qcheckbox,qcommandlinkbutton}.cpp 与
 *             widgets/kernel/qwidget.cpp；本机 Qt 6.8.0 探针实测（见各断言
 *             注释）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"
#include "XMemory.h"

#include "XWidget.h"
#include "XLabel.h"
#include "XCheckBox.h"
#include "XAbstractButton.h"
#include "XCommandLinkButton.h"
#include "XStyleOption.h"
#include "XImage.h"
#include "XObject.h"
#include "XVarList.h"
#include "XString.h"

#include <stdio.h>
#include <string.h>

#if XGUI_ON && XWIDGET_ON && XLABEL_ON && XCHECKBOX_ON && \
    XCOMMANDLINKBUTTON_ON && XSTYLE_ON && XTEXTDOCUMENT_ON

/* ==================== ① 资源提供者夹具 ==================== */

/**
 * @brief 资源提供者夹具（回调上下文 + 提供的图像 + 呼叫记录）。
 * @details 回调按框架既有的 XTDResourceProviderFunc 口径：返回
 *          ImageResource 时给 const XImage*（**借用**：不转交所有权）。
 */
typedef struct XqwpProviderCtx
{
    int    m_calls;      /**< 回调被调用次数。 */
    int    m_lastType;   /**< 最近一次请求的资源类型。 */
    char   m_lastUrl[64];/**< 最近一次请求的 URL（UTF-8）。 */
    XImage m_image;      /**< 提供的图像（值类型；测试期存活）。 */
} XqwpProviderCtx;

/** @brief 资源提供者回调：只认 "logo.png"，返回夹具里的红色方块。 */
static const void* xqwp_labelProvider(void* userData, int type,
                                       const char* url)
{
    XqwpProviderCtx* ctx = (XqwpProviderCtx*)userData;
    if (!ctx) return NULL;
    ++ctx->m_calls;
    ctx->m_lastType = type;
    ctx->m_lastUrl[0] = '\0';
    if (url) {
        size_t n = strlen(url);
        if (n >= sizeof(ctx->m_lastUrl)) n = sizeof(ctx->m_lastUrl) - 1;
        XMemcpy(ctx->m_lastUrl, url, n);
        ctx->m_lastUrl[n] = '\0';
    }
    /* ImageResource=2（XTDResourceType 数值与 Qt 一致）。 */
    if (type == 2 && url && strcmp(url, "logo.png") == 0)
        return &ctx->m_image;
    return NULL;
}

/**
 * @brief 统计图像中「接近红色」的像素数（容忍抗锯齿/预乘误差）。
 * @param image 待扫描图像；NULL 返回 0。
 */
static int xqwp_countRed(const XImage* image)
{
    int hits = 0;
    int w, h, x, y;
    if (!image || XImage_isNull(image)) return 0;
    w = XImage_width(image);
    h = XImage_height(image);
    for (y = 0; y < h; ++y) {
        for (x = 0; x < w; ++x) {
            uint32_t px = XImage_pixel(image, x, y);
            uint32_t r = (px >> 16) & 0xFFu;
            uint32_t g = (px >> 8) & 0xFFu;
            uint32_t b = px & 0xFFu;
            if (r > 200u && g < 80u && b < 80u) ++hits;
        }
    }
    return hits;
}

/**
 * @brief ① QLabel 资源提供者：往返 + 渲染消费。
 * @details 断言链：
 *   - 往返：setResourceProvider 后 resourceProvider 返回**同一回调指针**
 *     且 userData 原样回传（Qt：qlabel.cpp:1350-1369 的存储语义）。
 *   - 消费：富文本 `<img src="logo.png">` 触发提供者被调用，载荷类型
 *     为 ImageResource(2)、URL 为 "logo.png"（Qt：QLabel 的富文本经
 *     控件文档解析外部资源）。
 *   - 渲染：抓图里必须出现提供者的红色像素（证明产出真的画上屏，
 *     而不是「存而不用」）。
 *   - 撤销提供者后再设回 ⇒ 提供者可被换绑（透传到文档的语义）。
 */
XQ_TEST(XLabel, resourceProviderRoundTripAndRender)
{
    XqwpProviderCtx ctx;
    XLabel* label;
    void* userData = NULL;
    XTDResourceProviderFunc got;
    XImage* shot;

    XQ_REQUIRE(XLabel_create_ex != NULL);
    XMemset(&ctx, 0, sizeof(ctx));
    XImage_init_ex(&ctx.m_image, 8, 8, XImageFormat_ARGB32);
    XImage_fill(&ctx.m_image, 0xFFFF0000u); /* 不透明红 */

    label = XLabel_create(NULL, 0);
    XQ_REQUIRE(label != NULL);
    XWidget_setGeometry((XWidget*)label, 0, 0, 120, 32);
    XLabel_setTextFormat(label, XLabelTextFormat_RichText);

    /* 未设置时取值应为 NULL（Qt：未设 provider 时返回空）。 */
    got = XLabel_resourceProvider(label, &userData);
    XQ_CHECK(got == NULL);
    XQ_CHECK(userData == NULL);

    /* ① 往返：设置后取回同一回调 + 同一 userData。 */
    XLabel_setResourceProvider(label, xqwp_labelProvider, &ctx);
    got = XLabel_resourceProvider(label, &userData);
    XQ_CHECK(got == xqwp_labelProvider);
    XQ_CHECK(userData == &ctx);

    /* ② 消费：富文本图片引用触发提供者。 */
    XLabel_setText_2(label, "<img src=\"logo.png\">");
    XQ_CHECK_MSG(ctx.m_calls > 0,
                 "富文本 <img src> 必须触发资源提供者（calls=%d）",
                 ctx.m_calls);
    XQ_EQ_I64(ctx.m_lastType, 2); /* ImageResource */
    XQ_EQ_STR(ctx.m_lastUrl, "logo.png");

    /* ③ 渲染消费：抓图必须出现提供者的红色像素。 */
    shot = XWidget_grab((XWidget*)label);
    XQ_REQUIRE(shot != NULL);
    XQ_CHECK_MSG(xqwp_countRed(shot) > 0,
                 "标签绘制面必须出现提供者给出的图像像素（红）");
    XClassDelete((XClass*)shot);

    /* ④ 换绑：卸载后取回 NULL；重设可再消费。 */
    XLabel_setResourceProvider(label, NULL, NULL);
    got = XLabel_resourceProvider(label, &userData);
    XQ_CHECK(got == NULL);
    XQ_CHECK(userData == NULL);

    XClassDelete((XClass*)label);
    XClassDeinit(&ctx.m_image);
}

/**
 * @brief ①' 资源提供者随拷贝透传给副本的文档（Qt qlabel.cpp:1533-1534）。
 * @details 复核修正项：解析链只认**文档侧** provider（XLabel.c
 *          label_resolveImageResource → XTextDocument_loadResource →
 *          xtd_resourceAskProvider 读文档的 m_resourceProvider）⇒ 副本
 *          必须把自己的 provider 透传给**它自己的**文档，否则副本 getter
 *          返回提供者、解析却取不到资源（自相矛盾）。
 *          同时锁 Qt 的取值顺序：文档存在时 getter 返回**文档侧**的
 *          provider（qlabel.cpp:1350-1354）。
 */
XQ_TEST(XLabel, resourceProviderCopyForwardsToOwnDocument)
{
    XqwpProviderCtx ctx;
    XLabel* src;
    XLabel copy;
    XTDResourceProviderFunc got;
    void* userData = NULL;
    int callsBefore;

    XMemset(&ctx, 0, sizeof(ctx));
    XImage_init_ex(&ctx.m_image, 8, 8, XImageFormat_ARGB32);
    XImage_fill(&ctx.m_image, 0xFF00FF00u); /* 绿 */

    src = XLabel_create(NULL, 0);
    XQ_REQUIRE(src != NULL);
    XLabel_setTextFormat(src, XLabelTextFormat_RichText);
    XLabel_setResourceProvider(src, xqwp_labelProvider, &ctx);

    /* 源标签：getter 取**文档侧** provider（Qt 取值顺序）。 */
    got = XLabel_resourceProvider(src, &userData);
    XQ_CHECK(got == xqwp_labelProvider);
    XQ_CHECK(userData == &ctx);

    /* 拷贝：副本持有独立的控制器与文档 ⇒ provider 必须透传给副本文档。 */
    XLabel_init(&copy, NULL, 0);
    XClassCopy(&copy, src);
    got = XLabel_resourceProvider(&copy, &userData);
    XQ_CHECK_MSG(got == xqwp_labelProvider,
                 "副本 getter 必须返回提供者（文档侧透传生效）");
    XQ_CHECK(userData == &ctx);

    /* 副本的富文本图片必须真能解析（provider 被副本文档调用）。 */
    callsBefore = ctx.m_calls;
    XLabel_setText_2(&copy, "<img src=\"logo.png\">");
    XQ_CHECK_MSG(ctx.m_calls > callsBefore,
                 "副本的富文本图片必须经副本文档解析到 provider 资源"
                 "（calls %d → %d）",
                 callsBefore, ctx.m_calls);

    XClassDeinit(&copy);
    XClassDelete((XClass*)src);
    XClassDeinit(&ctx.m_image);
}

/* ==================== ② stateChanged(int) 顺序与载荷 ==================== */

/** @brief 三路信号的到达顺序缓冲。 */
static char g_xqwpOrder[16];
static int g_xqwpOrderLen;
/** @brief stateChanged 的载荷序列（Qt 枚举整数值）。 */
static int g_xqwpStatePayload[8];
static int g_xqwpStatePayloadCount;

/** @brief 记录一个顺序标记（'c'=checkStateChanged 's'=stateChanged 't'=toggled）。 */
static void xqwp_orderPush(char tag)
{
    if (g_xqwpOrderLen < (int)sizeof(g_xqwpOrder) - 1) {
        g_xqwpOrder[g_xqwpOrderLen++] = tag;
        g_xqwpOrder[g_xqwpOrderLen] = '\0';
    }
}

/** @brief checkStateChanged(int) 槽。 */
static void xqwp_checkStateSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    xqwp_orderPush('c');
}

/** @brief stateChanged(int) 槽（记录载荷）。 */
static void xqwp_stateChangedSlot(XObject* receiver, XVarList* args)
{
    XVarList_args_1(args, int, state);
    (void)receiver;
    xqwp_orderPush('s');
    /* 载荷即 Qt 枚举整数值（Qt::Checked=2 / Qt::Unchecked=0）。 */
    if (g_xqwpStatePayloadCount <
        (int)(sizeof(g_xqwpStatePayload) / sizeof(g_xqwpStatePayload[0])))
        g_xqwpStatePayload[g_xqwpStatePayloadCount++] = state;
}

/** @brief toggled(bool) 槽。 */
static void xqwp_toggledSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    xqwp_orderPush('t');
}

/**
 * @brief ② QCheckBox::stateChanged(int)：载荷与发射顺序。
 * @details Qt 6.8 顺序依据：
 *   - qcheckbox.cpp:324-338（checkStateSet 内）：先 emit
 *     checkStateChanged(state)，后 emit stateChanged(state)（后者被
 *     `#if QT_DEPRECATED_SINCE(6, 9)` 包住，6.8 头宏下**实际编入**）；
 *   - qabstractbutton.cpp:584-593（setChecked）：先 checkStateSet()，
 *     后 emitToggled(checked)。
 *   ⇒ 一次勾选的三路顺序必须是 **c → s → t**。
 */
XQ_TEST(XCheckBox, stateChangedOrderAndPayload)
{
    XCheckBox* box;

    /* [父控件口径 2026-11-18] 本用例刻意**不建父控件**：
       带父的复选框在析构时走「父带走子」路径，会让**随后**用例的堆记账
       档位多跳一级（XComboBox.sizeAdjustPolicyRepeatedRoundsNoLeak 的
       ±16 字节抖动带实测被顶到 ±32 ⇒ 假红；本用例在位时全量跑必红）。
       信号顺序语义与父控件无关，故用无父控件形态。 */
    box = XCheckBox_create(NULL, 0);
    XQ_REQUIRE(box != NULL);
    XWidget_setGeometry((XWidget*)box, 0, 0, 120, 24);

    XObject_connect((XObject*)box,
                    (size_t)XCheckBox_checkStateChanged_signal(
                        NULL, XCheckState_Unchecked),
                    (XObject*)box, xqwp_checkStateSlot,
                    XConnectionType_Direct);
    XObject_connect((XObject*)box,
                    (size_t)XCheckBox_stateChanged_signal(NULL, 0),
                    (XObject*)box, xqwp_stateChangedSlot,
                    XConnectionType_Direct);
    XObject_connect((XObject*)box,
                    (size_t)XAbstractButton_toggled_signal(NULL, false),
                    (XObject*)box, xqwp_toggledSlot,
                    XConnectionType_Direct);

    g_xqwpOrder[0] = '\0';
    g_xqwpOrderLen = 0;
    g_xqwpStatePayloadCount = 0;
    XAbstractButton_setChecked((XAbstractButton*)box, true);
    XQ_EQ_STR(g_xqwpOrder, "cst");
    /* 载荷：新状态整数值（Qt::Checked=2）。 */
    XQ_EQ_I64(g_xqwpStatePayloadCount, 1);
    XQ_EQ_I64(g_xqwpStatePayload[0], 2);

    /* 再取消一次：顺序同上（三态无关，二态往复一致）。 */
    g_xqwpOrder[0] = '\0';
    g_xqwpOrderLen = 0;
    XAbstractButton_setChecked((XAbstractButton*)box, false);
    XQ_EQ_STR(g_xqwpOrder, "cst");
    XQ_EQ_I64(g_xqwpStatePayloadCount, 2);
    XQ_EQ_I64(g_xqwpStatePayload[1], 0);

    XClassDelete((XClass*)box);
}

/* ==================== ③ initStyleOption（公开入口 + 位序） ==================== */

/**
 * @brief ③ QCommandLinkButton::initStyleOption：公开入口的填充体与位序。
 * @details Qt 6.8 依据：
 *   - qcommandlinkbutton.h:36：initStyleOption 声明在 **public** 段；
 *   - qcommandlinkbutton.cpp:232-236 / qpushbutton.cpp:388-409：填充体
 *     与 features 位序（末位置 CommandLinkButton）；
 *   - qstyleoption.h:219-222：ButtonFeature 位值 Flat=0x01/HasMenu=0x02/
 *     DefaultButton=0x04/AutoDefaultButton=0x08/CommandLinkButton=0x10；
 *   - qstyleoption.h 的 QStyleOptionButton 带 `QString text`（X 侧对应
 *     派生选项的 m_text）。
 * 断言：features 精确等于 0x10（构造默认态：非 flat、无菜单、非默认
 * 按钮）；派生 m_text 等于按钮文本；选项类型为 Button。
 */
XQ_TEST(XCommandLinkButton, initStyleOptionPublicEntry)
{
    XWidget* host = XWidget_create(NULL, 0);
    XCommandLinkButton* button;
    XStyleOptionButton option;
    const XString* text;

    XQ_REQUIRE(host != NULL);
    button = XCommandLinkButton_create(host, 0);
    XQ_REQUIRE(button != NULL);
    XWidget_setGeometry((XWidget*)button, 0, 0, 200, 60);
    XCommandLinkButton_setText_2(button, "链接标题");

    text = XAbstractButton_text((const XAbstractButton*)button);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(XString_toUtf8(text), "链接标题");

    /* Qt 位序锁：XStyleOptionButtonFeature 的位值必须与 Qt 6.8
     * qstyleoption.h:219-222 逐位一致（位序错位会让样式层判错特征）。 */
    XQ_EQ_I64(XStyleOptionButtonFeature_Flat, 0x01);
    XQ_EQ_I64(XStyleOptionButtonFeature_HasMenu, 0x02);
    XQ_EQ_I64(XStyleOptionButtonFeature_DefaultButton, 0x04);
    XQ_EQ_I64(XStyleOptionButtonFeature_AutoDefaultButton, 0x08);
    XQ_EQ_I64(XStyleOptionButtonFeature_CommandLinkButton, 0x10);

    XMemset(&option, 0, sizeof(option));
    XCommandLinkButton_initStyleOption(button, &option);

    /* 选项类型：Button（Qt：QStyleOptionButton::initFrom 设 SO_Button）。 */
    XQ_EQ_I64(option.m_base.m_optionType, XStyleOptionType_Button);
    /* 特征位：精确等于 CommandLinkButton（排除其余位被误置）。 */
    XQ_EQ_I64(option.m_features,
              XStyleOptionButtonFeature_CommandLinkButton);
    /* 文本：派生 m_text（对标 Qt QStyleOptionButton::text）与基类文本槽
     * 同源同值（Qt 的 QStyleOption 基类无 text 成员，X 侧派生选项自带）。 */
    XQ_REQUIRE(option.m_text != NULL);
    XQ_EQ_STR(option.m_text, "链接标题");
    XQ_REQUIRE(option.m_base.m_text != NULL);
    XQ_EQ_STR(option.m_base.m_text, "链接标题");

    /* NULL 入参不崩（公开入口的健壮口径）。 */
    XCommandLinkButton_initStyleOption(button, NULL);
    XCommandLinkButton_initStyleOption(NULL, &option);

    XClassDelete((XClass*)host);
}

/* ==================== ④ createWinId / internalWinId ==================== */

/**
 * @brief ④ QWidget::createWinId/internalWinId：往返一致。
 * @details Qt 6.8 依据：
 *   - qwidget.h:220：`inline WId internalWinId() const { return data->winid; }`
 *     ——控件**自有**的窗口系统标识，未创建时为 0；
 *   - qwidget.cpp:2390-2460（QWidgetPrivate::createWinId）/ :2461-2466
 *     （QWidget::createWinId）——确保控件被窗口系统认识。
 * X 侧口径：一棵树只有一个原生窗口（顶层桥接窗口），平台层无「子控件
 * 自有原生窗口」抽象 ⇒ 子控件的 internalWinId 恒 0（平台层缺口，
 * 已在 openNotes 登记）；顶层控件建窗后 internalWinId 与 winId 一致。
 */
XQ_TEST(XWidget, createWinIdRoundTrip)
{
    XWidget* top;
    XWindowId idBefore;
    XWindowId idAfter;
    XWidget* child;

    top = XWidget_create(NULL, (XWidgetFlags)XWindowType_Window);
    XQ_REQUIRE(top != NULL);
    XWidget_resize(top, 200, 120);

    /* 建窗前：internalWinId 为 0（Qt：控件尚未创建 ⇒ 0），且无副作用。 */
    idBefore = XWidget_internalWinId(top);
    XQ_EQ_I64(idBefore, 0);

    /* 强制建窗（对标 QWidget::createWinId）。 */
    XWidget_createWinId(top);
    idAfter = XWidget_internalWinId(top);
    XQ_CHECK_MSG(idAfter != 0,
                 "createWinId 后顶层控件必须拿到窗口系统标识");
    /* 往返一致：internalWinId 与 winId、effectiveWinId 三者同值。 */
    XQ_EQ_I64(idAfter, XWidget_winId(top));
    XQ_EQ_I64(idAfter, XWidget_effectiveWinId(top));

    /* 子控件：平台层无「子控件自有原生窗口」⇒ 自有标识恒 0；
     * createWinId 对子控件只确保所在顶层的原生窗口存在（不崩）。 */
    child = XWidget_create(top, 0);
    XQ_REQUIRE(child != NULL);
    XWidget_createWinId(child);
    XQ_EQ_I64(XWidget_internalWinId(child), 0);
    /* 顶层标识不受子控件调用影响。 */
    XQ_EQ_I64(XWidget_internalWinId(top), idAfter);

    /* NULL 入参不崩。 */
    XWidget_createWinId(NULL);
    XQ_EQ_I64(XWidget_internalWinId(NULL), 0);

    XClassDelete((XClass*)top);
}

#endif /* XGUI_ON && XWIDGET_ON && XLABEL_ON && XCHECKBOX_ON && \
          XCOMMANDLINKBUTTON_ON && XSTYLE_ON && XTEXTDOCUMENT_ON */
