/******************************************************************************
 * @file       xgui_demo_apitest_labels.c
 * @brief      控件 API 测试族：labels（显示族）。
 * @details    覆盖 XLabel / XFrame / XGroupBox / XLcdNumber / XProgressBar
 *             五个控件类的公开 API（对标 Qt 6.8.3 同名控件）：
 *             - 属性 setter/getter 往返一致；
 *             - Qt 6.8.3 对齐默认值（有文档依据的直接断言，无依据的
 *               写注释不硬断言防误报）；
 *             - 信号发射与状态迁移（valueChanged/toggled/clicked/
 *               overflow/linkActivated/linkHovered 经 XObject_event_base
 *               直发合成事件或槽调用触发，与真实输入同路径）；
 *             - 边界（空串/NULL/0/极大值/重复 set/未 show 直接调 API）；
 *             - display 批修复回归（labels_batchFixups）：XLabel buddy
 *               destroyed 自摘、XLcdNumber 尺寸策略/位数收缩保持显示串、
 *               XToolTip 空文本隐藏与同文复用、XShortcut 同键歧义改派
 *               activatedAmbiguously、图形效果属性变化信号与 ChangeFlag
 *               位值对齐、XTimeEdit 带时间构造。
 *             全套件无头运行：控件直接构造、默认不 show（契约
 *             「控件不 show 也可调绝大多数 API」口径），坐标一律控件
 *             本地坐标；唯一例外是 XShortcut 同键歧义段——[2026-11-28
 *             shortcut-context] Qt 6.8 上下文闸要求活动窗口，该段宿主
 *             show + activateWindow 后才断言（见该段注）。
 * @note       文件所有权：仅本翻译单元，不改契约头、主文件与 Src/。
 * @author     XinYueC 团队
 ******************************************************************************/
#include <stdio.h>
#include "XObject_Protected.h"
#include <string.h>

#include "xgui_demo_apitest.h"

#if XWIDGET_ON && XFRAME_ON
#include "XObject.h"
#include "XEvent.h"
#include "XAlignment.h"
#include "XFrame.h"
#include "XStyle.h"       /* PM_DefaultFrameWidth（StyledPanel 边框宽随样式） */
#include "XStyleOption.h" /* XStylePM_DefaultFrameWidth */
#endif /* XWIDGET_ON && XFRAME_ON */

#if XWIDGET_ON && XFRAME_ON && XLABEL_ON
#include "XLabel.h"
#endif

#if XWIDGET_ON && XGROUPBOX_ON
#include "XGroupBox.h"
#endif

#if XWIDGET_ON && XFRAME_ON && XLCDNUMBER_ON
#include "XLcdNumber.h"
#endif

#if XWIDGET_ON && XPROGRESSBAR_ON
#include "XProgressBar.h"
#endif

/* ---- display 批修复回归所需（XToolTip/XShortcut/图形效果/XTimeEdit） ---- */
#if XWIDGET_ON
#include "XShortcut.h"
#include "XToolTip.h"
#include "XGraphicsEffect.h"
#include "XGraphicsBlurEffect.h"
#include "XGraphicsDropShadowEffect.h"
#include "XGraphicsOpacityEffect.h"
#include "XCoreApplication.h" /* processEventsWithMaxTime：ToolTip 300ms 淡出 */
#endif

#if XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON && XTIMEEDIT_ON
#include "XTimeEdit.h"
#endif

/* ==================== 共享：合成鼠标事件注入（与真实输入同路径） ==================== */

#if XWIDGET_ON && XFRAME_ON && (XLABEL_ON || XGROUPBOX_ON)
/** @brief 向目标控件直发一次左键合成鼠标事件（pos 为控件本地坐标）。 */
static void labels_injectMouse(XWidget* target, XEventType type, int x, int y)
{
    XMouseEvent me;
    XPoint pos;
    if (!target) return;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, type, XMouseButton_LeftButton, 0, pos);
    XObject_event_base((XObject*)target, (XEvent*)&me);
}
#endif /* XWIDGET_ON && XFRAME_ON && (XLABEL_ON || XGROUPBOX_ON) */

/* ==================== XFrame：框架样式（对标 QFrame） ==================== */

#if XWIDGET_ON && XFRAME_ON

static int labels_frame(void)
{
    int failures = 0;
    XFrame frame;
    XRect rect;
    XSize hint;
    XStyleOptionFrame option;

    XFrame_init(&frame, NULL, 0);

    /* 默认值（Qt QFrame 构造默认 NoFrame|Plain、lineWidth=1、
     * midLineWidth=0、frameWidth=0，qframe.cpp 构造口径）。 */
    XAPI_EXPECT(XFrame_frameStyle(&frame) ==
                    (int)(XFrameShape_NoFrame | XFrameShadow_Plain),
                "XFrame 默认样式=NoFrame|Plain(16)");
    XAPI_EXPECT(XFrame_lineWidth(&frame) == 1, "XFrame 默认线宽=1");
    XAPI_EXPECT(XFrame_midLineWidth(&frame) == 0, "XFrame 默认中间线宽=0");
    XAPI_EXPECT(XFrame_frameWidth(&frame) == 0, "XFrame NoFrame 综合边框宽=0");

    /* Shape|Shadow 组合读写（Qt frameStyle()=Shape|Shadow 组合值）。 */
    XFrame_setFrameStyle(&frame,
                         (int)XFrameShape_Box | (int)XFrameShadow_Raised);
    XAPI_EXPECT(XFrame_frameStyle(&frame) ==
                    ((int)XFrameShape_Box | (int)XFrameShadow_Raised) &&
                    XFrame_frameShape(&frame) == XFrameShape_Box &&
                    XFrame_frameShadow(&frame) == XFrameShadow_Raised,
                "XFrame setFrameStyle(Box|Raised) 形状/阴影往返");

    /* frameWidth 综合规则（Qt QFramePrivate::updateFrameWidth：
     * Box 立体=2*lineWidth+midLineWidth、Plain=lineWidth、
     * WinPanel=2、Panel=lineWidth、NoFrame=0；StyledPanel 取当前样式的
     * PM_DefaultFrameWidth（XCommonStyle=2、XFusionStyle=1））。 */
    XAPI_EXPECT(XFrame_frameWidth(&frame) == 2,
                "XFrame Box|Raised 边框宽=2*1+0");
    XFrame_setLineWidth(&frame, 3);
    XAPI_EXPECT(XFrame_frameWidth(&frame) == 6,
                "XFrame Box 立体边框宽随线宽=2*3");
    XFrame_setMidLineWidth(&frame, 2);
    XAPI_EXPECT(XFrame_frameWidth(&frame) == 8,
                "XFrame Box 立体边框宽含中间线宽=2*3+2");
    XFrame_setFrameShadow(&frame, XFrameShadow_Plain);
    XAPI_EXPECT(XFrame_frameShape(&frame) == XFrameShape_Box &&
                    XFrame_frameWidth(&frame) == 3,
                "XFrame setFrameShadow 保留形状且 Plain 边框宽=线宽");
    XFrame_setFrameShape(&frame, XFrameShape_StyledPanel);
    {
        /* Qt 6.8 `QFramePrivate::updateStyledFrameWidths` 取
         * `style()->subElementRect(SE_ShapedFrameContents)` 反算，而
         * QCommonStyle 的 StyledPanel 分支转 SE_FrameContents（按
         * PM_DefaultFrameWidth 内缩）⇒ StyledPanel 的 frameWidth 恒等于
         * 当前样式的 PM_DefaultFrameWidth：本机探针 QCommonStyle=2、
         * QFusionStyle=1（均与 lineWidth/midLineWidth/阴影无关）。此前
         * 固定断言 2 只在 QCommonStyle 下巧合成立。 */
        int pm = 2; /* 无样式层/度量无效时 XFrame 兜底 2（= QCommonStyle） */
#if XSTYLE_ON
        {
            XStyle* st = XWidget_style((const XWidget*)&frame);
            if (st) {
                int m = XStyle_pixelMetric_base(st, XStylePM_DefaultFrameWidth,
                                                NULL);
                if (m >= 0) pm = m; /* 与 XFrame 的 `metric >= 0` 同口径 */
            }
        }
#endif /* XSTYLE_ON */
        XAPI_EXPECT(XFrame_frameShadow(&frame) == XFrameShadow_Plain &&
                        XFrame_frameWidth(&frame) == pm,
                    "XFrame StyledPanel 边框宽=样式 PM_DefaultFrameWidth");
    }
    XFrame_setFrameStyle(&frame,
                         (int)XFrameShape_Panel | (int)XFrameShadow_Raised);
    XFrame_setLineWidth(&frame, 5);
    XAPI_EXPECT(XFrame_frameWidth(&frame) == 5,
                "XFrame Panel 边框宽=线宽");
    XFrame_setFrameShape(&frame, XFrameShape_NoFrame);
    XAPI_EXPECT(XFrame_frameWidth(&frame) == 0,
                "XFrame NoFrame 边框宽=0");

    /* 线宽 short 存储语义（Qt setFrameLineWidth 以 (short)width 保存，
     * 不钳位；70000 截断后=4464）。 */
    XFrame_setLineWidth(&frame, 70000);
    XAPI_EXPECT(XFrame_lineWidth(&frame) == 4464,
                "XFrame 线宽 70000 按 short 存储截断=4464");
    XFrame_setMidLineWidth(&frame, 1);
    XAPI_EXPECT(XFrame_midLineWidth(&frame) == 1,
                "XFrame setMidLineWidth(1) 往返");

    /* frameRect 往返（Qt setFrameRect 经 contentsMargins 保持
     * frameRect() 读回一致；先给几何 100x50）。 */
    XWidget_setGeometry((XWidget*)&frame.m_base, 0, 0, 100, 50);
    XRect_init(&rect, 10, 8, 70, 30);
    XFrame_setFrameRect(&frame, &rect);
    {
        XRect back = XFrame_frameRect(&frame);
        XAPI_EXPECT(back.x == 10 && back.y == 8 && back.width == 70 &&
                        back.height == 30,
                    "XFrame setFrameRect/frameRect 往返一致");
    }
    /* 无效矩形回退整个控件矩形（Qt setFrameRect(QRect()) 回退
     * QWidget::rect()）。 */
    XFrame_setFrameRect(&frame, NULL);
    {
        XRect back = XFrame_frameRect(&frame);
        XAPI_EXPECT(back.x == 0 && back.y == 0 && back.width == 100 &&
                        back.height == 50,
                    "XFrame setFrameRect(NULL) 回退控件矩形");
    }

    /* sizeHint 形状特例（Qt QFrame::sizeHint：HLine=(-1,3)、
     * VLine=(3,-1)）。 */
    XFrame_setFrameStyle(&frame, (int)XFrameShape_HLine |
                                     (int)XFrameShadow_Plain);
    hint = XWidget_sizeHint_base((const XWidget*)&frame);
    XAPI_EXPECT(hint.width == -1 && hint.height == 3,
                "XFrame HLine sizeHint=(-1,3)");
    XFrame_setFrameStyle(&frame, (int)XFrameShape_VLine |
                                     (int)XFrameShadow_Plain);
    hint = XWidget_sizeHint_base((const XWidget*)&frame);
    XAPI_EXPECT(hint.width == 3 && hint.height == -1,
                "XFrame VLine sizeHint=(3,-1)");

    /* initStyleOption 样式选项填充（对标 QFrame::initStyleOption：
     * 形状/阴影/线宽/外形矩形/凸起态）。 */
    XFrame_setFrameStyle(&frame,
                         (int)XFrameShape_Box | (int)XFrameShadow_Raised);
    XFrame_setLineWidth(&frame, 3);
    XFrame_initStyleOption(&frame, &option);
    XAPI_EXPECT(option.m_frameShape == XFrameShape_Box &&
                    (option.m_base.m_state & XStyleState_Raised) &&
                    !(option.m_base.m_state & XStyleState_Sunken) &&
                    option.m_lineWidth == 3,
                "XFrame initStyleOption 填充形状/阴影(state位)/线宽");

    /* 离屏绘制扩展入口对 NULL painter 为无操作（头文件契约；
     * 健壮性冒烟调用，渲染效果不在本套件断言职责内）。 */
    XFrame_drawFrame(&frame, NULL);

    /* NULL 口径（头文件：NULL 返回默认值而非崩溃）。 */
    XAPI_EXPECT(XFrame_frameStyle((const XFrame*)NULL) ==
                    (int)(XFrameShape_NoFrame | XFrameShadow_Plain) &&
                    XFrame_frameWidth((const XFrame*)NULL) == 0 &&
                    XFrame_lineWidth((const XFrame*)NULL) == 1,
                "XFrame NULL 查询返回默认值");

    XClassDeinit(&frame);
    return failures;
}

#endif /* XWIDGET_ON && XFRAME_ON */

/* ==================== XLabel：标签（对标 QLabel） ==================== */

#if XWIDGET_ON && XFRAME_ON && XLABEL_ON

/* ---- 链接信号捕获（XVarList 释放前拷出内容） ---- */
static char g_labels_lastLink[128];
static int g_labels_linkActivatedCount = 0;
static int g_labels_linkHoveredCount = 0;

static void labels_linkActivatedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XString*, link);
    snprintf(g_labels_lastLink, sizeof(g_labels_lastLink), "%s",
             link ? xapi_u8(link) : "");
    ++g_labels_linkActivatedCount;
}

static void labels_linkHoveredSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XString*, link);
    snprintf(g_labels_lastLink, sizeof(g_labels_lastLink), "%s",
             link ? xapi_u8(link) : "");
    ++g_labels_linkHoveredCount;
}

/* 富文本资源回调样例（仅验证 setter/getter 往返，不参与解析）。 */
static int g_labels_providerCtx = 0;

static int labels_label(void)
{
    int failures = 0;
    XLabel label;
    XLabel selectable;
    XLabel wrap;
    XLabel linkLabel;
    XWidget buddy;

    /* 默认值（Qt QLabel 构造默认：空文本、AutoText、Left|VCenter、
     * margin=0、indent=-1、wordWrap/scaledContents/openExternalLinks=
     * false、textInteractionFlags=LinksAccessibleByMouse、无 pixmap）。 */
    XLabel_init(&label, NULL, 0);
    XAPI_EXPECT(XString_equals_utf8(XLabel_text(&label), "",
                                    XChar_CaseSensitive),
                "XLabel 默认文本为空");
    XAPI_EXPECT(XLabel_textFormat(&label) == XLabelTextFormat_AutoText,
                "XLabel 默认格式=AutoText");
    XAPI_EXPECT(XLabel_alignment(&label) ==
                    (XAlignment_Left | XAlignment_VCenter),
                "XLabel 默认对齐=Left|VCenter");
    XAPI_EXPECT(XLabel_indent(&label) == -1, "XLabel 默认缩进=-1");
    XAPI_EXPECT(XLabel_margin(&label) == 0, "XLabel 默认边距=0");
    XAPI_EXPECT(!XLabel_wordWrap(&label), "XLabel 默认不自动换行");
    XAPI_EXPECT(!XLabel_hasScaledContents(&label), "XLabel 默认不缩放内容");
    XAPI_EXPECT(!XLabel_openExternalLinks(&label), "XLabel 默认不打开外链");
    XAPI_EXPECT(XLabel_textInteractionFlags(&label) ==
                    (XLabelTextInteractionFlags)
                        XLabelTextInteraction_LinksAccessibleByMouse,
                "XLabel 默认交互标志=LinksAccessibleByMouse");
    {
        XPixmap pm = XLabel_pixmap(&label);
        XAPI_EXPECT(XPixmap_isNull(&pm), "XLabel 默认像素图为空");
    }

    /* ---- 文本读写（Qt setText/text 往返；setNum(int)/(double)）。 ---- */
    XLabel_setText_2(&label, "Hello 世界");
    XAPI_EXPECT(XString_equals_utf8(XLabel_text(&label), "Hello 世界",
                                    XChar_CaseSensitive),
                "XLabel setText_2/text 往返（UTF-8）");
    XLabel_setText_2(&label, NULL);
    XAPI_EXPECT(XString_equals_utf8(XLabel_text(&label), "",
                                    XChar_CaseSensitive),
                "XLabel setText_2(NULL) 清空文本");
    XLabel_setNum(&label, 42);
    XAPI_EXPECT(XString_equals_utf8(XLabel_text(&label), "42",
                                    XChar_CaseSensitive),
                "XLabel setNum(int) 十进制文本=42");
    XLabel_setNum_2(&label, 1.5);
    XAPI_EXPECT(XString_equals_utf8(XLabel_text(&label), "1.5",
                                    XChar_CaseSensitive),
                "XLabel setNum(double) %g 表示=1.5");

    /* 文本格式（Qt setTextFormat/textFormat 往返）。 */
    XLabel_setTextFormat(&label, XLabelTextFormat_RichText);
    XAPI_EXPECT(XLabel_textFormat(&label) == XLabelTextFormat_RichText,
                "XLabel setTextFormat(RichText) 往返");
    XLabel_setTextFormat(&label, XLabelTextFormat_MarkdownText);
    XAPI_EXPECT(XLabel_textFormat(&label) == XLabelTextFormat_MarkdownText,
                "XLabel setTextFormat(MarkdownText) 往返");
    XLabel_setTextFormat(&label, XLabelTextFormat_AutoText);

    /* clear 清空全部内容（Qt QLabel::clear）。 */
    XLabel_setText_2(&label, "待清空");
    XLabel_clear(&label);
    XAPI_EXPECT(XString_equals_utf8(XLabel_text(&label), "",
                                    XChar_CaseSensitive),
                "XLabel clear 清空文本");

    /* setPixmap(NULL) 仅清空（Qt setPixmap 切换内容模式；NULL 仅清空，
     * 退出文本模式后 text() 为空）。 */
    XLabel_setText_2(&label, "将被像素图清空");
    XLabel_setPixmap(&label, NULL);
    XAPI_EXPECT(XString_equals_utf8(XLabel_text(&label), "",
                                    XChar_CaseSensitive),
                "XLabel setPixmap(NULL) 清空文本内容");

    /* ---- 布局属性往返（Qt setAlignment/setIndent/setMargin/
     * setWordWrap/setScaledContents/setOpenExternalLinks）。 ---- */
    XLabel_setAlignment(&label, XAlignment_Right | XAlignment_Bottom);
    XAPI_EXPECT(XLabel_alignment(&label) ==
                    (XAlignment_Right | XAlignment_Bottom),
                "XLabel setAlignment(Right|Bottom) 往返");
    /* 头文件口径：仅保留水平/垂直两组掩码位（越界位被剥除）。 */
    XLabel_setAlignment(&label,
                        (XAlignments)(XAlignment_Right | 0x0200));
    XAPI_EXPECT(XLabel_alignment(&label) == XAlignment_Right,
                "XLabel setAlignment 剥除非对齐掩码位");
    XLabel_setIndent(&label, 6);
    XAPI_EXPECT(XLabel_indent(&label) == 6, "XLabel setIndent(6) 往返");
    XLabel_setIndent(&label, -1);
    XAPI_EXPECT(XLabel_indent(&label) == -1, "XLabel 缩进 -1 表自动计算");
    XLabel_setMargin(&label, 7);
    XAPI_EXPECT(XLabel_margin(&label) == 7, "XLabel setMargin(7) 往返");
    XLabel_setWordWrap(&label, true);
    XAPI_EXPECT(XLabel_wordWrap(&label), "XLabel setWordWrap(true) 往返");
    XLabel_setScaledContents(&label, true);
    XAPI_EXPECT(XLabel_hasScaledContents(&label),
                "XLabel setScaledContents(true) 往返");
    XLabel_setOpenExternalLinks(&label, true);
    XAPI_EXPECT(XLabel_openExternalLinks(&label),
                "XLabel setOpenExternalLinks(true) 往返");


    /* 伙伴控件往返（Qt setBuddy/buddy）。助记符已实现：显示文本按 Qt
     * 口径删除单个 '&'（"&&" 折叠为字面 '&'）、首个助记字符画下划线，
     * 并以 XShortcut 全局表登记任意可打印字符；激活时把焦点转交 buddy
     * （XLabel.c 伙伴助记符节）。本段只验证 buddy 关系读写。 */
    XWidget_init(&buddy, NULL, 0);
    XLabel_setBuddy(&label, &buddy);
    XAPI_EXPECT(XLabel_buddy(&label) == &buddy, "XLabel setBuddy/buddy 往返");
    XLabel_setBuddy(&label, NULL);
    XAPI_EXPECT(XLabel_buddy(&label) == NULL, "XLabel setBuddy(NULL) 清除");

    /* ---- 交互标志与焦点策略联动（Qt setTextInteractionFlags：
     * 键盘链接→StrongFocus、可选中→ClickFocus、否则→NoFocus）。 ---- */
    XLabel_setTextInteractionFlags(
        &label, (XLabelTextInteractionFlags)
                    XLabelTextInteraction_TextSelectableByMouse);
    XAPI_EXPECT(XLabel_textInteractionFlags(&label) ==
                    (XLabelTextInteractionFlags)
                        XLabelTextInteraction_TextSelectableByMouse &&
                    XWidget_focusPolicy((XWidget*)&label.m_base) ==
                        XWidgetFocusPolicy_ClickFocus,
                "XLabel 可选中标志置 ClickFocus");
    XLabel_setTextInteractionFlags(
        &label, (XLabelTextInteractionFlags)(
                    XLabelTextInteraction_LinksAccessibleByMouse |
                    XLabelTextInteraction_LinksAccessibleByKeyboard));
    XAPI_EXPECT(XWidget_focusPolicy((XWidget*)&label.m_base) ==
                    XWidgetFocusPolicy_StrongFocus,
                "XLabel 键盘链接标志置 StrongFocus");
    XLabel_setTextInteractionFlags(
        &label, (XLabelTextInteractionFlags)
                    XLabelTextInteraction_NoTextInteraction);
    XAPI_EXPECT(XWidget_focusPolicy((XWidget*)&label.m_base) ==
                    XWidgetFocusPolicy_NoFocus,
                "XLabel 无交互标志置 NoFocus");

    /* ---- 程序化选择（Qt setSelection/hasSelectedText/selectedText/
     * selectionStart；UTF-16 码元契约）。 ---- */
    /* 边界：纯文本 + 无可选中标志 + NoFocus 时程序化选区被拒
     * （镜像 Qt needTextControl 的创建条件，见 XLabel.c 注释）。 */
    XLabel_init(&selectable, NULL, 0);
    XLabel_setText_2(&selectable, "Hello");
    XLabel_setSelection(&selectable, 0, 1);
    XAPI_EXPECT(!XLabel_hasSelectedText(&selectable) &&
                    XLabel_selectionStart(&selectable) == -1,
                "XLabel 不可交互纯文本程序化选区被拒");
    /* 置可选中后选区生效。 */
    XLabel_setTextInteractionFlags(
        &selectable, (XLabelTextInteractionFlags)
                         XLabelTextInteraction_TextSelectableByMouse);
    XLabel_setSelection(&selectable, 1, 3);
    XAPI_EXPECT(XLabel_hasSelectedText(&selectable) &&
                    XLabel_selectionStart(&selectable) == 1,
                "XLabel setSelection(1,3) 起点往返");
    {
        XString* sel = XLabel_selectedText(&selectable);
        XAPI_EXPECT(XString_equals_utf8(sel, "ell", XChar_CaseSensitive),
                    "XLabel selectedText=UTF-16 码元切片 ell");
        XClassDelete((XClass*)sel);
    }
    /* 〔2026-12-10 订正〕Qt QTextCursor::setPosition 对越界 start 直接拒
     * （qtextcursor.cpp:1121-1144）⇒ setSelection(-1,·) 是**无操作**，原选区保留。
     * 旧断言「清除选择」锁的正是被 F2 修掉的相反行为。 */
    XLabel_setSelection(&selectable, -1, 0);
    {
        XString* keep = XLabel_selectedText(&selectable);
        XAPI_EXPECT(XLabel_hasSelectedText(&selectable) &&
                        XLabel_selectionStart(&selectable) == 1 &&
                        keep != NULL &&
                        XString_equals_utf8(keep, "ell", XChar_CaseSensitive),
                    "XLabel setSelection(-1,·) 无操作，保留原选区（Qt 口径）");
        if (keep) XClassDelete((XClass*)keep);
    }
    /* 终点越界：Qt QLabel::setSelection（qlabel.cpp:700-710）走
     * QTextCursor::setPosition(pos+length, KeepAnchor)——位置越界被拒，
     * 光标停在起点 ⇒ **塌陷为无选区**（不是"截短到文本末"）。本机 Qt 6.8
     * 探针：setSelection(0,99)/setSelection(1,99) 后 hasSelectedText()==0、
     * selectionStart()==-1、selectedText()==""（终端打印
     * "QTextCursor::setPosition: Position ... out of range"）。 */
    XLabel_setSelection(&selectable, 0, 99);
    {
        XString* sel = XLabel_selectedText(&selectable);
        XAPI_EXPECT(!XLabel_hasSelectedText(&selectable) &&
                        XLabel_selectionStart(&selectable) == -1 &&
                        XString_equals_utf8(sel, "", XChar_CaseSensitive),
                    "XLabel 选区终点越界端点被拒 ⇒ 无选区（Qt setPosition 语义）");
        XClassDelete((XClass*)sel);
    }

    /* ---- 尺寸提示（Qt hasHeightForWidth/heightForWidth：wordWrap 时
     * 高度随宽度变化；heightForWidth(-1) 与 sizeHint 同口径）。 ---- */
    XLabel_init(&wrap, NULL, 0);
    XLabel_setWordWrap(&wrap, true);
    XLabel_setText_2(&wrap, "AAAA BBBB CCCC DDDD EEEE FFFF GGGG");
    XAPI_EXPECT(XLabel_heightForWidth(&wrap, 40) >
                    XLabel_heightForWidth(&wrap, 400),
                "XLabel wordWrap 窄宽换行更高（hasHeightForWidth）");
    {
        XSize hint = XWidget_sizeHint_base((const XWidget*)&wrap);
        XAPI_EXPECT(XLabel_heightForWidth(&wrap, -1) == hint.height,
                    "XLabel heightForWidth(-1) 与 sizeHint 同口径");
        hint = XWidget_minimumSizeHint_base((const XWidget*)&wrap);
        XAPI_EXPECT(hint.width > 0 && hint.height > 0,
                    "XLabel 文本最小尺寸提示非零");
    }

    /* ---- 链接信号（Qt linkHovered/linkActivated；经合成鼠标事件
     * 直发，坐标为控件本地坐标；未 show 直调）。 ---- */
    XLabel_init(&linkLabel, NULL, 0);
    XWidget_setGeometry((XWidget*)&linkLabel.m_base, 0, 0, 160, 32);
    XLabel_setText_2(&linkLabel, "<a href=\"xy://demo\">CLICK</a>");
    /* 只读字段校验：富文本链接表已记录 1 条 <a href>（对标 Qt
     * 链接区间记录；无公开计数 getter，故只读访问）。 */
    XAPI_EXPECT(linkLabel.m_linkCount == 1,
                "XLabel 富文本 <a href> 记录 1 条链接");
    g_labels_linkActivatedCount = 0;
    g_labels_linkHoveredCount = 0;
    g_labels_lastLink[0] = '\0';
    XObject_connect((XObject*)&linkLabel,
                      (size_t)XLabel_linkHovered_signal(NULL, NULL),
                      (XObject*)&linkLabel, labels_linkHoveredSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)&linkLabel,
                      (size_t)XLabel_linkActivated_signal(NULL, NULL),
                      (XObject*)&linkLabel, labels_linkActivatedSlot,
                      XConnectionType_Direct);
    /* 悬停于链接字形上（Left|VCenter 单行文本带覆盖 y=16，行首字形
     * 覆盖 x∈[0,advance)）：发射 linkHovered(href)。 */
    labels_injectMouse((XWidget*)&linkLabel.m_base, XEVENT_TYPE_MOUSE_MOVE, 4, 16);
    XAPI_EXPECT(g_labels_linkHoveredCount == 1 &&
                    strcmp(g_labels_lastLink, "xy://demo") == 0,
                "XLabel 悬停链接发射 linkHovered(href)");
    /* 链接上按下再释放于同一链接：发射 linkActivated(href)（Qt
     * pressed/released 命中同一锚点语义）。 */
    labels_injectMouse((XWidget*)&linkLabel.m_base, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                       4, 16);
    labels_injectMouse((XWidget*)&linkLabel.m_base, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                       4, 16);
    XAPI_EXPECT(g_labels_linkActivatedCount == 1 &&
                    strcmp(g_labels_lastLink, "xy://demo") == 0,
                "XLabel 链接点击发射 linkActivated(href)");

    /* 离屏绘制扩展入口对 NULL painter 为无操作（头文件契约冒烟；
     * 渲染效果不在本套件断言职责内）。 */
    XLabel_drawContents(&linkLabel, NULL);

    XClassDeinit(&linkLabel);
    XClassDeinit(&wrap);
    XClassDeinit(&selectable);
    XClassDeinit(&label);
    XClassDeinit(&buddy);
    return failures;
}

#endif /* XWIDGET_ON && XFRAME_ON && XLABEL_ON */

/* ==================== XGroupBox：分组框（对标 QGroupBox） ==================== */

#if XWIDGET_ON && XGROUPBOX_ON

/* ---- toggled/clicked 信号捕获 ---- */
static int g_labels_gbToggledCount = 0;
static int g_labels_gbClickedCount = 0;
static bool g_labels_gbLastToggled = false;
static bool g_labels_gbLastClicked = false;

static void labels_gbToggledSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, bool, checked);
    ++g_labels_gbToggledCount;
    g_labels_gbLastToggled = checked;
}

static void labels_gbClickedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, bool, checked);
    ++g_labels_gbClickedCount;
    g_labels_gbLastClicked = checked;
}

static int labels_groupbox(void)
{
    int failures = 0;
    XGroupBox box;
    XGroupBox box2;
    XLabel child;

    XGroupBox_init(&box, NULL, 0);
    XWidget_setGeometry((XWidget*)&box.m_base, 0, 0, 200, 120);

    /* 默认值（Qt QGroupBox 构造：无标题、左对齐、非 flat、
     * 不可勾选、未勾选）。 */
    XAPI_EXPECT(strcmp(xapi_cstr(XGroupBox_title(&box)), "") == 0,
                "XGroupBox 默认无标题");
    XAPI_EXPECT(XGroupBox_alignment(&box) == XAlignment_Left,
                "XGroupBox 默认标题左对齐");
    XAPI_EXPECT(!XGroupBox_isFlat(&box), "XGroupBox 默认非 flat");
    XAPI_EXPECT(!XGroupBox_isCheckable(&box), "XGroupBox 默认不可勾选");
    XAPI_EXPECT(!XGroupBox_isChecked(&box), "XGroupBox 默认未勾选");

    /* 标题与对齐（Qt setTitle/title、setAlignment 往返）。 */
    XGroupBox_setTitle(&box, "网络设置");
    XAPI_EXPECT(strcmp(xapi_cstr(XGroupBox_title(&box)), "网络设置") == 0,
                "XGroupBox setTitle/title 往返");
    /* 本库几何口径：标题区高 14+2*2=18，内容边距 (1, titleH+1, 1, 1)
     * 由 setTitle 按 Qt calculateFrame 写入，内容矩形走
     * XWidget_contentsRect（P2-43：XGroupBox_contentsRect 已删，与
     * QWidget::contentsRect 同名不同义；Qt 无固定数值，不硬断言 Qt 值）。 */
    {
        XRect cr = XWidget_contentsRect(&box.m_base);
        XAPI_EXPECT(cr.y == 19 && cr.x == 1,
                    "XGroupBox 有标题内容区自标题区下方开始");
    }
    XGroupBox_setTitle(&box, NULL);
    XAPI_EXPECT(strcmp(xapi_cstr(XGroupBox_title(&box)), "") == 0,
                "XGroupBox setTitle(NULL) 清空标题");
    {
        XRect cr = XWidget_contentsRect(&box.m_base);
        XAPI_EXPECT(cr.y == 1,
                    "XGroupBox 无标题内容区仅留 1px 边框");
    }
    XGroupBox_setAlignment(&box, XAlignment_HCenter);
    XAPI_EXPECT(XGroupBox_alignment(&box) == XAlignment_HCenter,
                "XGroupBox setAlignment(HCenter) 往返");
    /* Qt 6.8 QGroupBox::setAlignment（qgroupbox.cpp:259-264）原样存储
     * 传入值，alignment() 原样返回（含垂直位）：本机探针
     * setAlignment(Right|VCenter) → 130、setAlignment(0x00FF) → 255。
     * 绘制期才只消费水平分量（xgroupbox_horizAlign）。 */
    XGroupBox_setAlignment(&box, XAlignment_Right | XAlignment_VCenter);
    XAPI_EXPECT(XGroupBox_alignment(&box) ==
                    (XAlignment_Right | XAlignment_VCenter),
                "XGroupBox 标题对齐原样存储（Right|VCenter=130）");
    XGroupBox_setAlignment(&box, XAlignment_Top);
    XAPI_EXPECT(XGroupBox_alignment(&box) == XAlignment_Top,
                "XGroupBox 垂直位对齐原样存储（Top=0x20）");
    XGroupBox_setFlat(&box, true);
    XAPI_EXPECT(XGroupBox_isFlat(&box), "XGroupBox setFlat(true) 往返");
    XGroupBox_setFlat(&box, false);
    XAPI_EXPECT(!XGroupBox_isFlat(&box), "XGroupBox setFlat(false) 往返");

    /* 非勾选分组 setChecked 无效（Qt：checkable=false 时
     * setChecked 保持原状态）。 */
    XGroupBox_init(&box2, NULL, 0);
    XGroupBox_setChecked(&box2, true);
    XAPI_EXPECT(!XGroupBox_isChecked(&box2),
                "XGroupBox 非勾选分组 setChecked 无效");

    /* checkable 状态迁移（Qt 6.8 QGroupBox::setCheckable：checkable=true
     * 调 setChecked(true)，内部 checked 初值即 true ⇒ 同值早退**不发**
     * toggled；仅取 StrongFocus/恢复子控件/刷几何。见
     * XGroupBox_setCheckable 注释）。 */
    g_labels_gbToggledCount = 0;
    g_labels_gbClickedCount = 0;
    XLabel_init(&child, (XWidget*)&box.m_base, 0);
    XGroupBox_setTitle(&box, "设备组");
    XObject_connect((XObject*)&box,
                      (size_t)XGroupBox_toggled_signal(NULL, false),
                      (XObject*)&box, labels_gbToggledSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)&box,
                      (size_t)XGroupBox_clicked_signal(NULL, false),
                      (XObject*)&box, labels_gbClickedSlot,
                      XConnectionType_Direct);
    XGroupBox_setCheckable(&box, true);
    XAPI_EXPECT(XGroupBox_isChecked(&box) && g_labels_gbToggledCount == 0,
                "XGroupBox 启用 checkable 后勾选但不发 toggled（同值早退）");
    XAPI_EXPECT((XWidget_focusPolicy((XWidget*)&box.m_base) &
                 XWidgetFocusPolicy_StrongFocus) != 0,
                "XGroupBox 启用 checkable 取 StrongFocus");

    /* 勾选切换联动子控件可用性（Qt _q_setChildrenEnabled：未勾选
     * 递归禁用、勾选恢复）。 */
    XGroupBox_setChecked(&box, false);
    XAPI_EXPECT(!XWidget_isEnabled((XWidget*)&child.m_base) &&
                    g_labels_gbToggledCount == 1 && !g_labels_gbLastToggled,
                "XGroupBox 取消勾选禁用子控件并发 toggled(false)");
    XGroupBox_setChecked(&box, true);
    XAPI_EXPECT(XWidget_isEnabled((XWidget*)&child.m_base) &&
                    g_labels_gbToggledCount == 2,
                "XGroupBox 重新勾选恢复子控件可用");
    /* 重复 set 同值不发射（Qt setChecked 同值无 toggled）。 */
    XGroupBox_setChecked(&box, true);
    XAPI_EXPECT(g_labels_gbToggledCount == 2,
                "XGroupBox 重复 setChecked 同值不再发射 toggled");
    XAPI_EXPECT(g_labels_gbClickedCount == 0,
                "XGroupBox 程序化 setChecked 不发射 clicked");

    /* 鼠标点击标题区切换（Qt clicked(bool)/toggled(bool)；本库命中
     * 整个标题区 y∈[0,18)，行为近似 Qt 勾选框+标题行）。 */
    labels_injectMouse((XWidget*)&box.m_base, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 60, 8);
    labels_injectMouse((XWidget*)&box.m_base, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 60, 8);
    XAPI_EXPECT(!XGroupBox_isChecked(&box) &&
                    g_labels_gbToggledCount == 3 && !g_labels_gbLastToggled &&
                    g_labels_gbClickedCount == 1 && !g_labels_gbLastClicked,
                "XGroupBox 点击标题区切换并发 clicked(false)");
    XAPI_EXPECT(!XWidget_isEnabled((XWidget*)&child.m_base),
                "XGroupBox 点击取消勾选后子控件禁用");
    /* 标题区外释放不切换（Qt 指示器点击语义：按压与释放须同区）。 */
    labels_injectMouse((XWidget*)&box.m_base, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 60, 8);
    labels_injectMouse((XWidget*)&box.m_base, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 60, 100);
    XAPI_EXPECT(!XGroupBox_isChecked(&box) &&
                    g_labels_gbClickedCount == 1,
                "XGroupBox 标题区外释放不切换不发射");

    /* 关闭 checkable（Qt 6.8.3 qgroupbox.cpp setCheckable(false)：只恢复
     * 子控件可用、焦点策略归 NoFocus；**不动** checked、**不发射**
     * toggled——底层 checked 位保留，见 XGroupBox_setCheckable 注释）。 */
    XGroupBox_setChecked(&box, true);
    XAPI_EXPECT(XGroupBox_isChecked(&box) && g_labels_gbToggledCount == 4,
                "XGroupBox 重新勾选回计数（进入关闭 checkable 前置）");
    XGroupBox_setCheckable(&box, false);
    XAPI_EXPECT(!XGroupBox_isCheckable(&box) && !XGroupBox_isChecked(&box) &&
                    g_labels_gbToggledCount == 4 && g_labels_gbLastToggled,
                "XGroupBox 关闭 checkable 不发 toggled（checked 位保留）");
    XAPI_EXPECT(XWidget_isEnabled((XWidget*)&child.m_base),
                "XGroupBox 关闭 checkable 恢复子控件可用");

    /* NULL 口径（头文件：NULL 返回默认值）。 */
    XAPI_EXPECT(strcmp(xapi_cstr(XGroupBox_title(NULL)), "") == 0 &&
                    XGroupBox_alignment(NULL) == XAlignment_Left &&
                    !XGroupBox_isFlat(NULL) && !XGroupBox_isCheckable(NULL) &&
                    !XGroupBox_isChecked(NULL),
                "XGroupBox NULL 查询返回默认值");

    XClassDeinit(&child);
    XClassDeinit(&box2);
    XClassDeinit(&box);
    return failures;
}

#endif /* XWIDGET_ON && XGROUPBOX_ON */

/* ==================== XLcdNumber：LCD 数码管（对标 QLCDNumber） ==================== */

#if XWIDGET_ON && XFRAME_ON && XLCDNUMBER_ON

static int g_labels_lcdOverflowCount = 0;

static void labels_lcdOverflowSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args; /* overflow() 无参数。 */
    ++g_labels_lcdOverflowCount;
}

static int labels_lcd(void)
{
    int failures = 0;
    XLcdNumber lcd;

    XLcdNumber_init(&lcd, NULL, 0);

    /* 默认值（Qt QLCDNumber 构造：5 位、Dec、Filled、非小数点并入、
     * setFrameStyle(Box|Raised)、值 0）。 */
    XAPI_EXPECT(XLcdNumber_digitCount(&lcd) == 5, "XLcdNumber 默认位数=5");
    XAPI_EXPECT(XLcdNumber_mode(&lcd) == XLcdNumberMode_Dec,
                "XLcdNumber 默认进制=Dec");
    XAPI_EXPECT(XLcdNumber_segmentStyle(&lcd) ==
                XLcdNumberSegmentStyle_Filled,
                "XLcdNumber 默认段风格=Filled");
    XAPI_EXPECT(!XLcdNumber_smallDecimalPoint(&lcd),
                "XLcdNumber 默认小数点独占位");
    XAPI_EXPECT(XLcdNumber_frameStyle(&lcd) ==
                    ((int)XFrameShape_Box | (int)XFrameShadow_Raised),
                "XLcdNumber 默认边框=Box|Raised");
    XAPI_EXPECT(XLcdNumber_value(&lcd) == 0.0 &&
                    XLcdNumber_intValue(&lcd) == 0,
                "XLcdNumber 默认数值=0");

    /* 位数钳位（Qt setDigitCount 0..99 越界钳位 + 警告）。 */
    XLcdNumber_setDigitCount(&lcd, 8);
    XAPI_EXPECT(XLcdNumber_digitCount(&lcd) == 8,
                "XLcdNumber setDigitCount(8) 往返");
    XLcdNumber_setDigitCount(&lcd, 200);
    XAPI_EXPECT(XLcdNumber_digitCount(&lcd) == 99,
                "XLcdNumber 位数上界钳位 99");
    XLcdNumber_setDigitCount(&lcd, -3);
    XAPI_EXPECT(XLcdNumber_digitCount(&lcd) == 0,
                "XLcdNumber 位数下界钳位 0");

    /* 段风格与小数点模式（Qt setSegmentStyle/setSmallDecimalPoint）。 */
    XLcdNumber_setDigitCount(&lcd, 5);
    XLcdNumber_setSegmentStyle(&lcd, XLcdNumberSegmentStyle_Flat);
    XAPI_EXPECT(XLcdNumber_segmentStyle(&lcd) == XLcdNumberSegmentStyle_Flat,
                "XLcdNumber setSegmentStyle(Flat) 往返");
    XLcdNumber_setSegmentStyle(&lcd, XLcdNumberSegmentStyle_Filled);
    XLcdNumber_setSmallDecimalPoint(&lcd, true);
    XAPI_EXPECT(XLcdNumber_smallDecimalPoint(&lcd),
                "XLcdNumber setSmallDecimalPoint(true) 往返");
    XLcdNumber_setSmallDecimalPoint(&lcd, false);

    /* 进制便捷槽（Qt setHexMode/setDecMode/setOctMode/setBinMode）。 */
    XLcdNumber_setHexMode(&lcd);
    XAPI_EXPECT(XLcdNumber_mode(&lcd) == XLcdNumberMode_Hex,
                "XLcdNumber setHexMode 切换 Hex");
    XLcdNumber_setOctMode(&lcd);
    XAPI_EXPECT(XLcdNumber_mode(&lcd) == XLcdNumberMode_Oct,
                "XLcdNumber setOctMode 切换 Oct");
    XLcdNumber_setBinMode(&lcd);
    XAPI_EXPECT(XLcdNumber_mode(&lcd) == XLcdNumberMode_Bin,
                "XLcdNumber setBinMode 切换 Bin");
    XLcdNumber_setDecMode(&lcd);
    XAPI_EXPECT(XLcdNumber_mode(&lcd) == XLcdNumberMode_Dec,
                "XLcdNumber setDecMode 切回 Dec");

    /* 溢出预估（Qt checkOverflow(int)/checkOverflow(double)：
     * 返回 true 表示无法按当前位数/进制显示。浮点 Dec 口径对标
     * qlcdnumber.cpp double2string：%*.*g 精度自 ndigits 逐级收缩，
     * 固定表示装不下时回退指数表示（123456→"1e+05" 5 位可显、不算
     * 溢出；负值 "-1e+05" 6 位装不下才算溢出）。 */
    XLcdNumber_setDigitCount(&lcd, 2);
    XAPI_EXPECT(!XLcdNumber_checkOverflowInt(&lcd, 99) &&
                    XLcdNumber_checkOverflowInt(&lcd, 100),
                "XLcdNumber checkOverflowInt 2 位 99 可显 100 溢出");
    XLcdNumber_setDigitCount(&lcd, 5);
    XAPI_EXPECT(!XLcdNumber_checkOverflowDouble(&lcd, 12345.0) &&
                    !XLcdNumber_checkOverflowDouble(&lcd, 123456.0) &&
                    XLcdNumber_checkOverflowDouble(&lcd, -123456.0),
                "XLcdNumber checkOverflowDouble 5 位 12345/123456(1e+05) 可显 负值溢出");

    /* 显示槽与数值（Qt display(int)/display(double) + value/intValue
     * qRound 语义）。 */
    XLcdNumber_display_2(&lcd, 42);
    XAPI_EXPECT(XLcdNumber_value(&lcd) == 42.0 &&
                    XLcdNumber_intValue(&lcd) == 42,
                "XLcdNumber display(int) 同步 value/intValue");
    XLcdNumber_display_3(&lcd, 1.5);
    XAPI_EXPECT(XLcdNumber_value(&lcd) == 1.5,
                "XLcdNumber display(double) 同步 value");
    XLcdNumber_display_3(&lcd, 2.6);
    XAPI_EXPECT(XLcdNumber_intValue(&lcd) == 3,
                "XLcdNumber intValue 四舍五入 2.6→3");

    /* 字符串显示（P2 批次起对标 Qt 6.8 整串解析：QString::toDouble
     * 失败置 0，"12.5px" 整串不可解析→0.0）。 */
    XLcdNumber_display(&lcd, "12.5px");
    XAPI_EXPECT(XLcdNumber_value(&lcd) == 0.0,
                "XLcdNumber display 整串解析失败置 0（对标 Qt toDouble）");
    XLcdNumber_display(&lcd, "xyz");
    XAPI_EXPECT(XLcdNumber_value(&lcd) == 0.0,
                "XLcdNumber display 不可解析字符串置 0");

    /* 溢出信号（Qt overflow()：显示超容量时发射并保留旧显示；
     * 显示串经公开字段只读校验——QLCDNumber 同样无显示串 getter）。 */
    XLcdNumber_setDigitCount(&lcd, 2);
    XLcdNumber_display_2(&lcd, 99);
    g_labels_lcdOverflowCount = 0;
    XObject_connect((XObject*)&lcd,
                      (size_t)XLcdNumber_overflow_signal(NULL),
                      (XObject*)&lcd, labels_lcdOverflowSlot,
                      XConnectionType_Direct);
    XLcdNumber_display_2(&lcd, 100);
    XAPI_EXPECT(g_labels_lcdOverflowCount == 1 &&
                    strcmp(lcd.m_digitStr, "99") == 0,
                "XLcdNumber 溢出发射 overflow 并保留旧显示 99");

    /* 进制切换按当前值重显（Qt setMode 后以 d->val 重新格式化）。 */
    XLcdNumber_display_2(&lcd, 255);
    XLcdNumber_setHexMode(&lcd);
    XAPI_EXPECT(XLcdNumber_value(&lcd) == 255.0 &&
                    XLcdNumber_intValue(&lcd) == 255,
                "XLcdNumber 切 Hex 后按当前值保留数值语义");

    /* NULL 口径（头文件：NULL 返回默认值）。 */
    XAPI_EXPECT(XLcdNumber_digitCount(NULL) == 0 &&
                    XLcdNumber_mode(NULL) == XLcdNumberMode_Dec &&
                    XLcdNumber_value(NULL) == 0.0,
                "XLcdNumber NULL 查询返回默认值");

    XClassDeinit(&lcd);
    return failures;
}

#endif /* XWIDGET_ON && XFRAME_ON && XLCDNUMBER_ON */

/* ==================== XProgressBar：进度条（对标 QProgressBar） ==================== */

#if XWIDGET_ON && XPROGRESSBAR_ON

static int g_labels_pbValueChangedCount = 0;
static int g_labels_pbLastValue = -1;

static void labels_pbValueChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, value);
    ++g_labels_pbValueChangedCount;
    g_labels_pbLastValue = value;
}

static int labels_progress(void)
{
    int failures = 0;
    XProgressBar bar;
    XProgressBar bar2;
    XProgressBar bar3;
    char text[64];

    XProgressBar_init(&bar, NULL, 0);

    /* 默认值（Qt 6.8 QProgressBarPrivate 构造 qprogressbar.cpp:48：范围
     * 0..100、value=minimum-1=-1（未开始哨兵）、文本可见、格式 "%p%"、
     * alignment=AlignLeft(1)、水平、非翻转、TopToBottom。本机探针：
     * value=-1、text()==""、alignment()==1）。 */
    XAPI_EXPECT(XProgressBar_minimum(&bar) == 0, "XProgressBar 默认下限=0");
    XAPI_EXPECT(XProgressBar_maximum(&bar) == 100, "XProgressBar 默认上限=100");
    XAPI_EXPECT(XProgressBar_value(&bar) == -1, "XProgressBar 默认值=-1（min-1 哨兵）");
    XAPI_EXPECT(XProgressBar_isTextVisible(&bar), "XProgressBar 默认文本可见");
    XAPI_EXPECT(strcmp(xapi_cstr(XProgressBar_format(&bar)), "%p%") == 0,
                "XProgressBar 默认格式=%p%");
    XAPI_EXPECT(XProgressBar_alignment(&bar) == XAlignment_Left,
                "XProgressBar 默认文本左对齐（Qt 6.8 探针 alignment()==1）");
    XAPI_EXPECT(XProgressBar_orientation(&bar) ==
                XGuiOrientation_Horizontal,
                "XProgressBar 默认水平方向");
    XAPI_EXPECT(!XProgressBar_invertedAppearance(&bar),
                "XProgressBar 默认不翻转外观");
    XAPI_EXPECT(XProgressBar_textDirection(&bar) ==
                XProgressBarDirection_TopToBottom,
                "XProgressBar 默认文本自上而下");

    /* ---- 值迁移与 valueChanged（Qt 6.8 qprogressbar.cpp:277-294：
     * 实际变化才发射；**越界值忽略**（"outside range has no effect"），
     * 不钳位）。 ---- */
    g_labels_pbValueChangedCount = 0;
    g_labels_pbLastValue = -1;
    XObject_connect((XObject*)&bar,
                      (size_t)XProgressBar_valueChanged_signal(NULL, 0),
                      (XObject*)&bar, labels_pbValueChangedSlot,
                      XConnectionType_Direct);
    XProgressBar_setValue(&bar, 50);
    XAPI_EXPECT(XProgressBar_value(&bar) == 50 &&
                    g_labels_pbValueChangedCount == 1 &&
                    g_labels_pbLastValue == 50,
                "XProgressBar setValue(50) 发 valueChanged(50)");
    XProgressBar_setValue(&bar, 50);
    XAPI_EXPECT(g_labels_pbValueChangedCount == 1,
                "XProgressBar 重复 setValue 同值不再发射");
    XProgressBar_setValue(&bar, 150);
    XAPI_EXPECT(XProgressBar_value(&bar) == 50 &&
                    g_labels_pbValueChangedCount == 1 &&
                    g_labels_pbLastValue == 50,
                "XProgressBar setValue(150) 越界忽略（值保持 50、不发信号）");
    XProgressBar_setValue(&bar, -10);
    XAPI_EXPECT(XProgressBar_value(&bar) == 50 &&
                    g_labels_pbValueChangedCount == 1,
                "XProgressBar setValue(-10) 越界忽略（值保持 50、不发信号）");

    /* 格式化文本（Qt %p 百分比 / %v 当前值 / %m 最大值 + setFormat/
     * resetFormat/format 往返）。 */
    XProgressBar_text(&bar, text, sizeof(text));
    XAPI_EXPECT(strcmp(text, "50%") == 0,
                "XProgressBar %p 百分比文本=50%（越界写入被忽略后保持）");
    XProgressBar_setFormat(&bar, "%v/%m");
    XAPI_EXPECT(strcmp(xapi_cstr(XProgressBar_format(&bar)), "%v/%m") == 0,
                "XProgressBar setFormat 往返");
    XProgressBar_setValue(&bar, 30);
    XProgressBar_text(&bar, text, sizeof(text));
    XAPI_EXPECT(strcmp(text, "30/100") == 0,
                "XProgressBar %v/%m 数值文本=30/100");
    XProgressBar_resetFormat(&bar);
    XAPI_EXPECT(strcmp(xapi_cstr(XProgressBar_format(&bar)), "%p%") == 0,
                "XProgressBar resetFormat 恢复 %p%");
    XProgressBar_setFormat(&bar, NULL);
    XAPI_EXPECT(strcmp(xapi_cstr(XProgressBar_format(&bar)), "%p%") == 0,
                "XProgressBar setFormat(NULL) 恢复默认 %p%");

    /* [断言口径修正 2026-11-05] Qt reset 置 minimum-1 哨兵
     * （qprogressbar.cpp:225-232，"未开始"态；实现已对齐）——旧口径
     * value==minimum 无从区分初始态与复位态。 */
    XProgressBar_reset(&bar);
    XAPI_EXPECT(XProgressBar_value(&bar) == -1 &&
                    g_labels_pbValueChangedCount == 2,
                "XProgressBar reset 置 minimum-1 哨兵且不发 valueChanged");

    /* ---- 范围端点联动（Qt setRange = setMinimum(min) +
     * setMaximum(qMax(max, min))：min>max 收敛为 (min,min)，不交换；
     * setMinimum 抬升上限 qMax、setMaximum 下压下限 qMin）。 ---- */
    XProgressBar_init(&bar2, NULL, 0);
    XProgressBar_setRange(&bar2, 50, 10);
    XAPI_EXPECT(XProgressBar_minimum(&bar2) == 50 &&
                    XProgressBar_maximum(&bar2) == 50,
                "XProgressBar setRange(50,10) 收敛为 (50,50)");
    XProgressBar_setMinimum(&bar2, 200);
    XAPI_EXPECT(XProgressBar_minimum(&bar2) == 200 &&
                    XProgressBar_maximum(&bar2) == 200,
                "XProgressBar setMinimum 抬升上限到新下限");
    XProgressBar_init(&bar3, NULL, 0);
    XProgressBar_setMaximum(&bar3, 5);
    XAPI_EXPECT(XProgressBar_maximum(&bar3) == 5 &&
                    XProgressBar_minimum(&bar3) == 0,
                "XProgressBar setMaximum(5) 下限保持 0");

    /* ---- 外观属性（Qt setOrientation/setInvertedAppearance/
     * setTextDirection/setTextVisible/setAlignment；本库口径：方向
     * 与文本方向的非法值忽略）。 ---- */
    XProgressBar_setOrientation(&bar, XGuiOrientation_Vertical);
    XAPI_EXPECT(XProgressBar_orientation(&bar) ==
                XGuiOrientation_Vertical,
                "XProgressBar setOrientation(Vertical) 往返");
    XProgressBar_setOrientation(&bar, 99);
    XAPI_EXPECT(XProgressBar_orientation(&bar) ==
                XGuiOrientation_Vertical,
                "XProgressBar 非法方向值忽略");
    XProgressBar_setOrientation(&bar, XGuiOrientation_Horizontal);
    XProgressBar_setInvertedAppearance(&bar, true);
    XAPI_EXPECT(XProgressBar_invertedAppearance(&bar),
                "XProgressBar setInvertedAppearance(true) 往返");
    XProgressBar_setTextDirection(&bar, XProgressBarDirection_BottomToTop);
    XAPI_EXPECT(XProgressBar_textDirection(&bar) ==
                XProgressBarDirection_BottomToTop,
                "XProgressBar setTextDirection(BottomToTop) 往返");
    XProgressBar_setTextDirection(&bar, 99);
    XAPI_EXPECT(XProgressBar_textDirection(&bar) ==
                XProgressBarDirection_BottomToTop,
                "XProgressBar 非法文本方向值忽略");
    XProgressBar_setTextVisible(&bar, false);
    XAPI_EXPECT(!XProgressBar_isTextVisible(&bar),
                "XProgressBar setTextVisible(false) 往返");
    XProgressBar_setAlignment(&bar, XAlignment_Left | XAlignment_VCenter);
    XAPI_EXPECT(XProgressBar_alignment(&bar) ==
                    (XAlignment_Left | XAlignment_VCenter),
                "XProgressBar setAlignment(Left|VCenter) 往返");

    /* NULL 口径（头文件：NULL 返回默认值）。 */
    XAPI_EXPECT(XProgressBar_value(NULL) == 0 &&
                    XProgressBar_minimum(NULL) == 0 &&
                    XProgressBar_maximum(NULL) == 100 &&
                    XProgressBar_isTextVisible(NULL),
                "XProgressBar NULL 查询返回默认值");

    XClassDeinit(&bar3);
    XClassDeinit(&bar2);
    XClassDeinit(&bar);
    return failures;
}

#endif /* XWIDGET_ON && XPROGRESSBAR_ON */

/* ==================== display 批修复回归（对标 Qt 6.8.3 行为） ==================== */

#if XWIDGET_ON

/* ---- XShortcut 歧义信号捕获 ---- */
static int g_lbl_scActivated = 0;
static int g_lbl_scAmbiguous = 0;

static void labels_scActivatedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args; /* activated() 空参。 */
    ++g_lbl_scActivated;
}

static void labels_scAmbiguousSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args; /* activatedAmbiguously() 空参。 */
    ++g_lbl_scAmbiguous;
}

/* ---- 图形效果属性信号捕获 ---- */
static int g_lbl_blurRadiusChanged = 0;
static float g_lbl_blurRadiusValue = -1.0f;
static int g_lbl_blurHintsChanged = 0;
static int g_lbl_blurHintsValue = -1;
static int g_lbl_dsOffsetChanged = 0;
static XPointF g_lbl_dsOffsetValue;
static int g_lbl_dsRadiusChanged = 0;
static float g_lbl_dsRadiusValue = -1.0f;
static int g_lbl_dsColorChanged = 0;
static uint32_t g_lbl_dsColorValue = 0;
static int g_lbl_opacityChanged = 0;
static float g_lbl_opacityValue = -1.0f;

static void labels_blurRadiusSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, float, v);
    g_lbl_blurRadiusValue = v;
    ++g_lbl_blurRadiusChanged;
}

static void labels_blurHintsSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, h);
    g_lbl_blurHintsValue = h;
    ++g_lbl_blurHintsChanged;
}

static void labels_dsOffsetSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XPointF, v);
    g_lbl_dsOffsetValue = v;
    ++g_lbl_dsOffsetChanged;
}

static void labels_dsRadiusSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, float, v);
    g_lbl_dsRadiusValue = v;
    ++g_lbl_dsRadiusChanged;
}

static void labels_dsColorSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XColor, c);
    g_lbl_dsColorValue = XColor_rgba(&c);
    ++g_lbl_dsColorChanged;
}

static void labels_opacitySlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, float, v);
    g_lbl_opacityValue = v;
    ++g_lbl_opacityChanged;
}

static int labels_batchFixups(void)
{
    int failures = 0;
#if XWIDGET_ON && XFRAME_ON && XLABEL_ON
    /* ------------------------------------------------------------
     * 1. XLabel::setBuddy 伙伴 destroyed 自摘（对标 QLabel QPointer
     *    语义，qlabel.cpp:1126-1137）：伙伴先亡 buddy() 自动置空。
     * ------------------------------------------------------------ */
    {
        XLabel lbl;
        XWidget* b1 = XWidget_create(NULL, 0);
        XWidget* b2 = XWidget_create(NULL, 0);
        XLabel_init(&lbl, NULL, 0);
        XLabel_setBuddy(&lbl, b1);
        XAPI_EXPECT(XLabel_buddy(&lbl) == b1, "XLabel setBuddy/b1 往返");
        XLabel_setBuddy(&lbl, b2);
        XAPI_EXPECT(XLabel_buddy(&lbl) == b2, "XLabel setBuddy 换绑到 b2");
        XClassDelete((XClass*)b1); /* 旧伙伴销毁不得污染现绑定 */
        XAPI_EXPECT(XLabel_buddy(&lbl) == b2,
                    "XLabel 旧伙伴销毁不影响现绑定（换绑已断连）");
        XClassDelete((XClass*)b2); /* 现伙伴销毁 → 自动置空 */
        XAPI_EXPECT(XLabel_buddy(&lbl) == NULL,
                    "XLabel 伙伴销毁后 buddy() 自动置空（QPointer 语义）");
        XClassDeinit(&lbl);
    }
#endif /* XWIDGET_ON && XFRAME_ON && XLABEL_ON */

#if XWIDGET_ON && XFRAME_ON && XLCDNUMBER_ON
    /* ------------------------------------------------------------
     * 2. XLcdNumber 默认尺寸策略 Minimum/Minimum（对标
     *    QLCDNumberPrivate::init 末行，qlcdnumber.cpp:330）+
     *    setFrameStyle 不再冲掉 sizeHint（与 XFrame 修复联动）+
     *    setDigitCount 保持显示串（qlcdnumber.cpp:379-405）。
     * ------------------------------------------------------------ */
    {
        XLcdNumber lcd;
        XWidgetSizePolicy policy;
        XSize hint;
        XLcdNumber_init(&lcd, NULL, 0);
        policy = XWidget_sizePolicy((XWidget*)&lcd.m_base);
        XAPI_EXPECT(XWidgetSizePolicy_horizontalPolicy(&policy) ==
                        XWidgetSizePolicy_Minimum &&
                    XWidgetSizePolicy_verticalPolicy(&policy) ==
                        XWidgetSizePolicy_Minimum,
                    "XLcdNumber 默认尺寸策略=Minimum/Minimum（qlcdnumber.cpp:330）");
        hint = XWidget_sizeHint_base((XWidget*)&lcd.m_base);
        XAPI_EXPECT(hint.width == 10 + 9 * (5 + 1) && hint.height == 23,
                    "XLcdNumber 默认 sizeHint=(64,23)（5 位公式）");
        XLcdNumber_setFrameStyle(&lcd,
                                 (int)XFrameShape_Box |
                                     (int)XFrameShadow_Raised);
        hint = XWidget_sizeHint_base((XWidget*)&lcd.m_base);
        XAPI_EXPECT(hint.width == 10 + 9 * (5 + 1) && hint.height == 23,
                    "XLcdNumber setFrameStyle 后 sizeHint 不被冲掉");
        /* [对齐 Qt 6.8.3] QLCDNumber::sizeHint（qlcdnumber.cpp:1164-1167）
         * 覆写了 QFrame::sizeHint 的 HLine/VLine 特例——返回恒为数字公
         * 式，与边框形状无关（此前期望 (-1,3) 测的是 QFrame 基类行为，
         * 对 QLCDNumber 而言 Qt 里并不存在该行为）。 */
        XLcdNumber_setFrameShape(&lcd, XFrameShape_HLine);
        hint = XWidget_sizeHint_base((XWidget*)&lcd.m_base);
        XAPI_EXPECT(hint.width == 10 + 9 * (5 + 1) && hint.height == 23,
                    "XLcdNumber HLine 边框 sizeHint 仍=数字公式（覆写屏蔽特例）");
        XLcdNumber_setFrameShape(&lcd, XFrameShape_Box);
        hint = XWidget_sizeHint_base((XWidget*)&lcd.m_base);
        XAPI_EXPECT(hint.width == 10 + 9 * (5 + 1) && hint.height == 23,
                    "XLcdNumber 改回 Box 后 sizeHint 恢复存储值");
        /* setDigitCount 保持显示串：display 设定非数值内容 "12:34"
         * （冒号合法）后扩容左端插空格、收缩右对齐截取，不再按
         * m_value 重格式化（Qt: "   12:34" 口径）。 */
        XLcdNumber_display(&lcd, "12:34");
        XAPI_EXPECT(XLcdNumber_value(&lcd) == 0.0,
                    "XLcdNumber display(\"12:34\") 整串解析失败置 0");
        XLcdNumber_setDigitCount(&lcd, 7);
        XAPI_EXPECT(strcmp(lcd.m_digitStr, "  12:34") == 0,
                    "XLcdNumber setDigitCount(7) 扩容左端插空格保持 12:34");
        XLcdNumber_setDigitCount(&lcd, 3);
        XAPI_EXPECT(strcmp(lcd.m_digitStr, ":34") == 0,
                    "XLcdNumber setDigitCount(3) 收缩右对齐截取 :34");
        /* 原位数为 0 时按 value() 重显（qlcdnumber.cpp:383,400）。 */
        XLcdNumber_setDigitCount(&lcd, 0);
        XLcdNumber_setDigitCount(&lcd, 5);
        XAPI_EXPECT(strcmp(lcd.m_digitStr, "    0") == 0,
                    "XLcdNumber 0 位扩展回按 value 重显（value=0）");
        XClassDeinit(&lcd);
    }
#endif /* XWIDGET_ON && XFRAME_ON && XLCDNUMBER_ON */

#if XWIDGET_ON
    /* ------------------------------------------------------------
     * 3. XToolTip 空文本等价 hideText（qtooltip.cpp:439-446）+ 同
     *    文本复用不重摆（qtooltip.cpp:402-414,444-455；提示位置无
     *    公开 getter，不移动属性由实现保证，此处断言可观察面）。
     * ------------------------------------------------------------ */
    {
        XString* empty = XString_create();
        XToolTip_hideText();
        XToolTip_showText_2(10, 10, "前置文本", NULL, NULL, -1);
        XAPI_EXPECT(XToolTip_isVisible(), "ToolTip showText 后可见（前置）");
        /* 零长度 XString（非 NULL）走 hideText 路径。Qt 6.8
         * qtooltip.cpp:251-262：hideText 只启动 300ms 淡出定时器——期间
         * isVisible() 仍 true、text() 仍可取；300ms 到点才真正隐藏并清
         * 文本（本机 Qt 6.8.0 offscreen 探针：showText 后 isVisible()==1、
         * hideText 后立即仍 ==1 且 text()=="前置文本"，泵 400ms 后
         * isVisible()==0、text()==""）。因此先泵事件等淡出结束再断言；
         * 上限 1000ms 只防定时器派发迟到，不改变「淡出后必须隐藏」的
         * Qt 语义（若 1s 后仍可见即真回归）。 */
        XToolTip_showText(20, 20, empty, NULL, NULL, -1);
        XAPI_EXPECT(XToolTip_isVisible(),
                    "ToolTip showText(零长度 XString) 进入 300ms 淡出");
        {
            int waitedMs = 0;
            while (XToolTip_isVisible() && waitedMs < 1000) {
                XCoreApplication_processEventsWithMaxTime(
                    XEventLoop_AllEvents, 50);
                waitedMs += 50;
            }
        }
        XAPI_EXPECT(!XToolTip_isVisible() && XToolTip_text() == NULL,
                    "ToolTip showText(零长度 XString) 淡出后隐藏并清文本");
        /* showText_2 空串同路径（已隐藏时 hideText 为无操作）。 */
        XToolTip_showText_2(30, 30, "", NULL, NULL, -1);
        XAPI_EXPECT(!XToolTip_isVisible(),
                    "ToolTip showText_2(空串) 隐藏");
        /* 同文本重复 showText：保持可见且文本不变（复用分支）。 */
        XToolTip_showText_2(11, 12, "同文", NULL, NULL, -1);
        XToolTip_showText_2(50, 60, "同文", NULL, NULL, -1);
        {
            XString* txt = XToolTip_text();
            XAPI_EXPECT(XToolTip_isVisible() && txt &&
                            XString_equals_utf8(txt, "同文",
                                                XChar_CaseSensitive),
                        "ToolTip 同文本重复 showText 复用不重摆");
            if (txt) XClassDelete((XClass*)txt);
        }
        /* 换文本后正常更新（复用判定失效 → 移动重摆）。 */
        XToolTip_showText_2(70, 80, "换文", NULL, NULL, -1);
        {
            XString* txt = XToolTip_text();
            XAPI_EXPECT(XToolTip_isVisible() && txt &&
                            XString_equals_utf8(txt, "换文",
                                                XChar_CaseSensitive),
                        "ToolTip 换文本后更新显示");
            if (txt) XClassDelete((XClass*)txt);
        }
        /* setFont(NULL)/setPalette(NULL)=显式忽略保持原状态（头文件
         * 口径与实现一致，消除「恢复默认」文档自相矛盾；Qt 引用入参
         * 无 NULL 概念，见 XToolTip_setFont 注释）。 */
        {
            XFont f;
            XFont got;
            XFont_init(&f);
            XFont_setPixelSize(&f, 21);
            XToolTip_setFont(&f);
            XToolTip_setFont(NULL);
            got = XToolTip_font();
            XAPI_EXPECT(XFont_pixelSize(&got) == 21,
                        "ToolTip setFont(NULL) 忽略保持原字体（头文件口径）");
            XClassDeinit((XClass*)&got);
            XClassDeinit((XClass*)&f);
        }
#if XPALETTE_ON
        {
            XPalette pal = XToolTip_palette();
            XColor c = XColor_create_argb(0xFF010203u);
            XPalette_setColor(&pal, XPaletteColorGroup_Active,
                              XPaletteColorRole_Window, c);
            XToolTip_setPalette(&pal);
            XToolTip_setPalette(NULL);
            {
                XPalette gotPal = XToolTip_palette();
                XColor wc = XPalette_color(&gotPal,
                                           XPaletteColorGroup_Active,
                                           XPaletteColorRole_Window);
                XAPI_EXPECT(XColor_equals(&wc, &c),
                            "ToolTip setPalette(NULL) 忽略保持原调色板");
            }
        }
#endif /* XPALETTE_ON */
        XToolTip_hideText();
        XClassDelete((XClass*)empty);
    }
#endif /* XWIDGET_ON */

#if XWIDGET_ON && XFRAME_ON /* XEvent.h（XKey 枚举）随 XFRAME_ON 引入 */
    /* ------------------------------------------------------------
     * 4. XShortcut 同键歧义改派 activatedAmbiguously（对标 Qt
     *    QShortcutMap；QShortcutMap 同键命中多个启用快捷键时不发
     *    activated）。用 WidgetShortcut + 专用宿主隔离注册表残留。
     * ------------------------------------------------------------ */
    {
        XWidget* host = XWidget_create(NULL, 0);
        XShortcut* sc1;
        XShortcut* sc2;
        g_lbl_scActivated = 0;
        g_lbl_scAmbiguous = 0;
        /* [2026-11-28 shortcut-context] Qt 6.8 correctWidgetContext 首闸
         * `if (!active_window) return false;`（qshortcut_widgets.cpp:103-104）
         * + visible（:106-123）⇒ 同键歧义派发（activate 内部的
         * xshortcut_countMatches 走同一 accept 闸）要求宿主 live：
         * show + activateWindow。 */
        XWidget_show(host);
        XWidget_activateWindow(host);
        sc1 = XShortcut_create_2((int)XKey_F7, (XObject*)host);
        sc2 = XShortcut_create_2((int)XKey_F7, (XObject*)host);
        XShortcut_setContext(sc1, XShortcutContext_WidgetShortcut);
        XShortcut_setContext(sc2, XShortcutContext_WidgetShortcut);
        XObject_connect((XObject*)sc1,
                          XSignal(XShortcut_activated_signal),
                          (XObject*)sc1, labels_scActivatedSlot,
                          XConnectionType_Direct);
        XObject_connect((XObject*)sc1,
                          XSignal(XShortcut_activatedAmbiguously_signal),
                          (XObject*)sc1, labels_scAmbiguousSlot,
                          XConnectionType_Direct);
        XObject_connect((XObject*)sc2,
                          XSignal(XShortcut_activatedAmbiguously_signal),
                          (XObject*)sc2, labels_scAmbiguousSlot,
                          XConnectionType_Direct);
        XShortcut_activate(sc1);
        XAPI_EXPECT(g_lbl_scActivated == 0 && g_lbl_scAmbiguous == 2,
                    "Shortcut 同键双命中：改发 activatedAmbiguously×2 且不发 activated");
        XClassDelete((XClass*)sc2);
        XShortcut_activate(sc1);
        XAPI_EXPECT(g_lbl_scActivated == 1 && g_lbl_scAmbiguous == 2,
                    "Shortcut 歧义消解后 activate 恢复发 activated");
        XClassDelete((XClass*)sc1);
        XClassDelete((XClass*)host);
    }
#endif /* XWIDGET_ON && XFRAME_ON */

#if XWIDGET_ON
    /* ------------------------------------------------------------
     * 5. 图形效果属性变化信号（对标 qgraphicseffect.h:146-147/203-205/
     *    233）+ ChangeFlag 位值对齐（qgraphicseffect.h:31-37）。
     * ------------------------------------------------------------ */
    XAPI_EXPECT((int)XGraphicsEffectChange_SourceAttached == 0x1 &&
                (int)XGraphicsEffectChange_SourceDetached == 0x2 &&
                (int)XGraphicsEffectChange_SourceBoundingRectChanged ==
                    0x4 &&
                (int)XGraphicsEffectChange_SourceInvalidated == 0x8,
                "GraphicsEffect ChangeFlag 位值对齐 Qt（P2-22/23：废弃别名枚举项已删）");
    {
        XGraphicsBlurEffect* blur = XGraphicsBlurEffect_create();
        XGraphicsDropShadowEffect* ds = XGraphicsDropShadowEffect_create();
        XGraphicsOpacityEffect* op = XGraphicsOpacityEffect_create();
        if (blur) {
            XObject_connect(
                (XObject*)blur,
                XSignal(XGraphicsBlurEffect_blurRadiusChanged_signal),
                (XObject*)blur, labels_blurRadiusSlot,
                XConnectionType_Direct);
            XObject_connect(
                (XObject*)blur,
                XSignal(XGraphicsBlurEffect_blurHintsChanged_signal),
                (XObject*)blur, labels_blurHintsSlot,
                XConnectionType_Direct);
            XAPI_EXPECT(XGraphicsBlurEffect_blurHints(blur) ==
                            (int)XGraphicsBlurEffectHint_Performance,
                        "BlurEffect 默认 blurHints=PerformanceHint（Qt 默认）");
            /* 缺省 radius 已对齐 Qt 为 5.0（QPixmapBlurFilterPrivate
             * radius(5)）⇒ 再设 5.0 是同值早退、不发信号；改用 3.0 验证
             * 发射路径（qgraphicseffect.cpp setBlurRadius 变化才 emit）。 */
            XGraphicsBlurEffect_setBlurRadius(blur, 3.0f);
            XAPI_EXPECT(g_lbl_blurRadiusChanged == 1 &&
                            g_lbl_blurRadiusValue == 3.0f,
                        "BlurEffect setBlurRadius(3.0) 发 blurRadiusChanged(3.0)");
            XGraphicsBlurEffect_setBlurRadius(blur, 3.0f);
            XAPI_EXPECT(g_lbl_blurRadiusChanged == 1,
                        "BlurEffect 同值 setBlurRadius 不重复发射");
            XGraphicsBlurEffect_setBlurHints(
                blur, (int)XGraphicsBlurEffectHint_Quality |
                          (int)XGraphicsBlurEffectHint_Animation);
            XAPI_EXPECT(g_lbl_blurHintsChanged == 1 &&
                            g_lbl_blurHintsValue ==
                                ((int)XGraphicsBlurEffectHint_Quality |
                                 (int)XGraphicsBlurEffectHint_Animation) &&
                            XGraphicsBlurEffect_blurHints(blur) ==
                                ((int)XGraphicsBlurEffectHint_Quality |
                                 (int)XGraphicsBlurEffectHint_Animation),
                        "BlurEffect setBlurHints 发 blurHintsChanged 且往返");
            XClassDelete((XClass*)blur);
        }
        if (ds) {
            XPointF off;
            XColor color;
            off.x = 2.0f;
            off.y = 3.0f;
            XObject_connect(
                (XObject*)ds,
                XSignal(XGraphicsDropShadowEffect_offsetChanged_signal),
                (XObject*)ds, labels_dsOffsetSlot, XConnectionType_Direct);
            XObject_connect(
                (XObject*)ds,
                XSignal(XGraphicsDropShadowEffect_blurRadiusChanged_signal),
                (XObject*)ds, labels_dsRadiusSlot, XConnectionType_Direct);
            XObject_connect(
                (XObject*)ds,
                XSignal(XGraphicsDropShadowEffect_colorChanged_signal),
                (XObject*)ds, labels_dsColorSlot, XConnectionType_Direct);
            XGraphicsDropShadowEffect_setOffset(ds, off);
            XAPI_EXPECT(g_lbl_dsOffsetChanged == 1 &&
                            g_lbl_dsOffsetValue.x == 2.0f &&
                            g_lbl_dsOffsetValue.y == 3.0f,
                        "DropShadowEffect setOffset 发 offsetChanged((2,3))");
            XGraphicsDropShadowEffect_setBlurRadius(ds, 4.0f);
            XAPI_EXPECT(g_lbl_dsRadiusChanged == 1 &&
                            g_lbl_dsRadiusValue == 4.0f,
                        "DropShadowEffect setBlurRadius 发 blurRadiusChanged(4.0)");
            color = XColor_create_argb(0x11223344u);
            XGraphicsDropShadowEffect_setColor(ds, color);
            XAPI_EXPECT(g_lbl_dsColorChanged == 1 &&
                            g_lbl_dsColorValue == 0x11223344u,
                        "DropShadowEffect setColor 发 colorChanged(0x11223344)");
            XClassDelete((XClass*)ds);
        }
        if (op) {
            /* [补连 2026-10-25] 槽已定义未连接（对比上方 DropShadow 三
             * 槽均连接）→ 计数器恒 0，三条断言必挂（显示族存量失败根
             * 因）。 */
            XObject_connect(
                (XObject*)op,
                XSignal(XGraphicsOpacityEffect_opacityChanged_signal),
                (XObject*)op, labels_opacitySlot, XConnectionType_Direct);
            XGraphicsOpacityEffect_setOpacity(op, 0.5f);
            XAPI_EXPECT(g_lbl_opacityChanged == 1 &&
                            g_lbl_opacityValue == 0.5f,
                        "OpacityEffect setOpacity(0.5) 发 opacityChanged(0.5)");
            XGraphicsOpacityEffect_setOpacity(op, 5.0f);
            XAPI_EXPECT(g_lbl_opacityChanged == 2 &&
                            g_lbl_opacityValue == 1.0f,
                        "OpacityEffect setOpacity 钳位后发 opacityChanged(1.0)");
            XGraphicsOpacityEffect_setOpacity(op, 1.0f);
            XAPI_EXPECT(g_lbl_opacityChanged == 2,
                        "OpacityEffect 同值 setOpacity 不重复发射");
            XClassDelete((XClass*)op);
        }
    }
#endif /* XWIDGET_ON */

#if XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON && XTIMEEDIT_ON
    /* ------------------------------------------------------------
     * 6. XTimeEdit 带时间构造重载（对标 QTimeEdit(QTime,QWidget*)，
     *    qdatetimeedit.cpp:1644-1648）：无效时间回退 00:00:00.000。
     * ------------------------------------------------------------ */
    {
        XTimeEdit te;
        XTime t = XTime_create_time(10, 20, 30, 0);
        XTime bad = XTime_create(); /* 无效时间（m_msecs=-1）。 */
        XTimeEdit_init_2(&te, &t, NULL, 0);
        XAPI_EXPECT(XDateTimeEdit_time(&te.m_base).m_msecs == t.m_msecs,
                    "TimeEdit init_2(10:20:30) 初值往返");
        XClassDeinit(&te);
        XTimeEdit_init_2(&te, &bad, NULL, 0);
        XAPI_EXPECT(XDateTimeEdit_time(&te.m_base).m_msecs == 0,
                    "TimeEdit init_2(无效时间) 回退 00:00:00.000（TIME_MIN）");
        XClassDeinit(&te);
        XTimeEdit_init_2(&te, NULL, NULL, 0);
        XAPI_EXPECT(XDateTimeEdit_time(&te.m_base).m_msecs == 0,
                    "TimeEdit init_2(NULL) 回退默认初值");
        XClassDeinit(&te);
        {
            XTimeEdit* tep = XTimeEdit_create_2(&t, NULL, 0);
            XAPI_EXPECT(tep != NULL &&
                            XDateTimeEdit_time(&tep->m_base).m_msecs ==
                                t.m_msecs,
                        "TimeEdit create_2 带时间堆构造往返");
            if (tep) XClassDelete((XClass*)tep);
        }
    }
#endif /* XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON && XTIMEEDIT_ON */

    return failures;
}

#endif /* XWIDGET_ON */

/* ==================== 族入口 ==================== */

int xapi_labels_run(void)
{
    int failures = 0;

#if XWIDGET_ON && XFRAME_ON
    failures += labels_frame();
#endif
#if XWIDGET_ON && XFRAME_ON && XLABEL_ON
    failures += labels_label();
#endif
#if XWIDGET_ON && XGROUPBOX_ON
    failures += labels_groupbox();
#endif
#if XWIDGET_ON && XFRAME_ON && XLCDNUMBER_ON
    failures += labels_lcd();
#endif
#if XWIDGET_ON && XPROGRESSBAR_ON
    failures += labels_progress();
#endif
#if XWIDGET_ON
    failures += labels_batchFixups();
#endif

    XPrintf("XGuiApiTest: [显示族 labels] %s\n",
            failures == 0 ? "PASS" : "FAIL");
    return failures;
}
