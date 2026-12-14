/**
 * @file       XMessageBox.c
 * @brief      消息对话框控件实现（对标 Qt 6.8 QMessageBox 全部公共 API）。
 * @details    与同名头文件的公共 API 一一对应；内部实现细节见
 *             头文件 @note 与函数级 Doxygen 注释。
 * @author     XinYueC 团队
 */
#include "XGuiConfig.h"
#if XGUI_ON

#include "XMessageBox.h"
#include "XMemory.h"
#include "XEvent.h"
#include "XWindowEvent.h"
#include "XCoreApplication.h"


#include "XAlgorithm.h"
#include "XStringUtils.h"
#include "XPrintf.h"          /* L6362：拒加护栏告警（对标 qWarning）。 */
#include "XWidget_Protected.h"
#include "XObject.h"          /* XObject_deleteLater/XObject_children：
                               * 取消崩溃根修（2026-10-21，XFileDialog
                               * xff_teardown 同款移植）延迟回收与子树
                               * 输入侧摘除依赖。 */
#include "XVector.h"          /* XVector_size_base/at_base：子树遍历。 */
#include "XDialog.h"
#include "XApplication.h"
#include "XGuiApplication.h"
#include "XStyle.h"
#include "XStyleOption.h"
#include "XIcon.h"
#include "XImage.h"
#include "XPixmap.h"
#include "XPainter.h"
#if XCLIPBOARD_ON
#include "XClipboard.h"
#endif
#if XPLAINTEXTEDIT_ON
#include "XPlainTextEdit.h"
#endif
#if XCHECKBOX_ON
#include "XCheckBox.h"
#endif

#if XWIDGET_ON && XDIALOGBUTTONBOX_ON && XPUSHBUTTON_ON && XLABEL_ON && XMESSAGEBOX_ON

/* ==================== 内部工具 ==================== */

/** @brief 图标区是否存在（对标 Qt QMessageBoxPrivate::setupLayout 的
 *         hasIcon：iconPixmap 优先，其次非 NoIcon 的分级标准图标）。 */
static bool xmsg_hasIconArea(const XMessageBox* self)
{
    if (!self) return false;
    if (self->m_iconPixmap) return true;
    return self->m_icon != (int)XMessageBoxIcon_NoIcon;
}

/** @brief 内容区顶部 y（对标 Qt：标题栏以下为内容区起点）。
 *  @details 仅「自绘标题带」形态需要内容让位：XDialog 面板顶部带在
 *           「子控件形态 + 已设标题」时绘制（与 XDialog 的标题带 gate
 *           同口径）；窗口形态对话框由平台标题栏承载标题，内容恒从
 *           12px 起。CSD 追加避让（用户实测：合并框架自绘标题栏后独
 *           立顶层消息盒首行内容被遮半截）：框架自绘标题条画在客户区
 *           顶部（系统标题栏在客户区外），窗口形态消息盒在 CSD 激活
 *           时从「基线 + 装饰条高」起——偏移经
 *           XDialog_decorationTopOffset 查询（XWindowDecoration_
 *           marginsFor 同源），系统标题栏/CSD 抑制态恒 0 布局零变化；
 *           子控件形态对话框装饰判定恒假，28/12 历史口径不变。
 *           updateSize 高度按同一 top 累加（按钮盒仍贴底 h-40），
 *           resizeEvent 重排与本文件图标区绘制（xmsg_drawIcon）同源
 *           自动随动。 */
static int xmsg_contentTop(const XMessageBox* self)
{
    const XWidget* selfw;
    const XString* title;
    const char* utf8;
    int base;
    if (!self) return 12;
    selfw = (const XWidget*)self;
    base = 12;
    if (!selfw->m_isWindow) {
        title = XWidget_windowTitle(selfw);
        utf8 = title ? XString_toUtf8(title) : NULL;
        if (utf8 && utf8[0]) base = 28;
    }
    return base + XDialog_decorationTopOffset((const XDialog*)self);
}

/** @brief  文本标签在给定可用宽下的实测块高（行数×行高；账本 r2#2）。
 *  @details 单一几何事实源：XLabel_heightForWidth 统一承载显式 '\n'
 *           行与 wordWrap 折行（label_sizeForWidth 同一布局器），杜绝
 *           旧版 setupText 硬编码 60px 高与 updateSize 行模型两套口径
 *           的漂移——r2 猎捕实证：主题字模行高 30 时 60px 矩形恰容 2
 *           行，第 3 行起垂直裁剪（a-91），且矩形底 y=102 与 120 高框
 *           按钮行顶 y=87 重叠 15px，childAt 把按钮上半带的按压抢给
 *           文本标签=标准按钮「间歇性点击失效」（r2#1，DBGPRESS 实锚
 *           hit 目标=(56,42 108x60)）。字模未落控件建窗前实测可为
 *           0：退 sizeHint，再退 1 行行高（r1#4 同款兜底），SHOW 复
 *           算（updateSize in showEvent）按真字模纠正。 */
static int xmsg_textBlockHeight(const XMessageBox* self,
                               const XLabel* label, int availW)
{
    int h;
    (void)self;
    if (!label) return 0;
    h = availW > 0 ? XLabel_heightForWidth(label, availW) : -1;
    if (h <= 0) {
        XSize hint = XWidget_sizeHint_base((const XWidget*)label);
        h = hint.height;
    }
    if (h <= 0) h = 18; /* 字模全未就绪的建窗前下限（1 行基线）。 */
    return h;
}

static void xmsg_setupText(XMessageBox* self)
{
    XRect r;
    int w = XWidget_width((XWidget*)self);
    int top;
    int x;
    int availW;
    if (!self || !self->m_textLabel) return;
    top = xmsg_contentTop(self);
    /* 对标 Qt QMessageBox 布局：图标列在文本左侧（indentSpacer 7px +
     * 图标区），无图标时文本占满内容行。高度=实测块高（不再硬编码
     * 60：60 是两行主题字模的历史口径，多行文本被裁、且矩形侵按钮
     * 行——r2#1/#2 根因），标签鼠标穿透（纯展示件，压按钮带时不得
     * 抢按压，r2#1 防回归）。 */
    x = xmsg_hasIconArea(self) ? 56 : 16;
    availW = w > x + 16 ? w - x - 16 : 0;
    XRect_init(&r, x, top,
               availW, xmsg_textBlockHeight(self, self->m_textLabel, availW));
    XWidget_setAttribute((XWidget*)self->m_textLabel,
                         XWidgetAttribute_TransparentForMouseEvents, true);
    XWidget_setGeometry((XWidget*)self->m_textLabel,
                        r.x, r.y, r.width, r.height);
}

/** @brief 补充文本行几何（对标 setupLayout：informativeText 在消息文
 *         本下一行；行高按 60 让位口径，随详细区压缩）。
 *  @details y 随主文本实测块高（r2#2 同源：旧固定 top+64 在多行主文
 *           本下与文本矩形重叠），高=自身实测块高；标签鼠标穿透同
 *           xmsg_setupText。 */
static void xmsg_setupInformative(XMessageBox* self)
{
    XRect r;
    int w = XWidget_width((XWidget*)self);
    int top;
    int x;
    int availW;
    int textH;
    if (!self || !self->m_informativeLabel) return;
    top = xmsg_contentTop(self);
    x = xmsg_hasIconArea(self) ? 56 : 16;
    availW = w > x + 16 ? w - x - 16 : 0;
    textH = xmsg_textBlockHeight(self, self->m_textLabel, availW);
    XRect_init(&r, x, top + textH + 8,
               availW,
               xmsg_textBlockHeight(self, self->m_informativeLabel, availW));
    XWidget_setAttribute((XWidget*)self->m_informativeLabel,
                         XWidgetAttribute_TransparentForMouseEvents, true);
    XWidget_setGeometry((XWidget*)self->m_informativeLabel,
                        r.x, r.y, r.width, r.height);
}

static void xmsg_setupCheckBox(XMessageBox* self)
{
#if XCHECKBOX_ON
    int w = XWidget_width((XWidget*)self);
    int top;
    int x;
    int availW;
    int row;
    if (!self || !self->m_checkBox) return;
    top = xmsg_contentTop(self);
    x = xmsg_hasIconArea(self) ? 56 : 16;
    availW = w > x + 16 ? w - x - 16 : 0;
    /* 复选框行位于消息文本/补充文本实测块高之后（r2#2 同源：旧固定
     * 64/128 偏移随多行文本漂移）、按钮盒（底部 40）之前。 */
    row = top + xmsg_textBlockHeight(self, self->m_textLabel, availW) + 8;
    if (self->m_informativeLabel)
        row += xmsg_textBlockHeight(self, self->m_informativeLabel,
                                    availW) + 8;
    if (XWidget_height((XWidget*)self) > row + 20 + 40)
        XWidget_setGeometry((XWidget*)self->m_checkBox, 16, row,
                            w > 32 ? w - 32 : 0, 20);
#else
    (void)self;
#endif
}

static void xmsg_setupButtonBox(XMessageBox* self)
{
    XRect r;
    int w = XWidget_width((XWidget*)self);
    int h = XWidget_height((XWidget*)self);
    if (!self || !self->m_buttonBox) return;
    XRect_init(&r, 0, h > 40 ? h - 40 : 0, w, 40);
    XWidget_setGeometryRect((XWidget*)self->m_buttonBox, &r);
}

#if XPLAINTEXTEDIT_ON
/** @brief 详细文本区几何（对标 setupLayout：detailsText 在按钮盒之下，
 *         未见展开时零高隐藏）。 */
static void xmsg_setupDetailsText(XMessageBox* self)
{
    XRect r;
    int w = XWidget_width((XWidget*)self);
    int h = XWidget_height((XWidget*)self);
    if (!self || !self->m_detailsText) return;
    if (self->m_detailsVisible) {
        XRect_init(&r, 8, h > 40 + 120 ? h - 40 - 120 : 0,
                   w > 16 ? w - 16 : 0, 120);
        XWidget_setGeometry((XWidget*)self->m_detailsText,
                            r.x, r.y, r.width, r.height);
        XWidget_show((XWidget*)self->m_detailsText);
    } else {
        XWidget_hide((XWidget*)self->m_detailsText);
    }
}
#endif /* XPLAINTEXTEDIT_ON */

/** @brief Show Details... 切换按钮几何（按钮盒上方右缘；无详细区时
 *         隐藏）。 */
static void xmsg_setupDetailsButton(XMessageBox* self)
{
#if XPLAINTEXTEDIT_ON
    int w = XWidget_width((XWidget*)self);
    int h = XWidget_height((XWidget*)self);
    if (!self || !self->m_detailsButton) return;
    if (w > 160 && h > 40 + 24) {
        XWidget_setGeometry((XWidget*)self->m_detailsButton,
                            w - 150, h - 40 - 26, 140, 24);
        XWidget_show((XWidget*)self->m_detailsButton);
    } else {
        XWidget_hide((XWidget*)self->m_detailsButton);
    }
#else
    (void)self;
#endif
}

/** @brief 尺寸收口（对标 QMessageBoxPrivate::updateSize，qmessagebox.cpp:
 *         349-420）：软限 min(屏宽/2,500)、硬限 min(屏宽-480,1000)（小
 *         屏=屏宽），超软限先整词换行（XLabel wordWrap），超硬限以硬
 *         限封顶；窗口标题宽度参与计算；结果以 setFixedSize 固定。 */
static void xmsg_updateSize(XMessageBox* self)
{
    int width;
    int height;
    int top;
    int textW;
    int screenW = 0;
    int softLimit;
    int hardLimit;
    XSize hint;
    if (!self || !self->m_textLabel) return; /* 无文本标签无从测量。 */
#if XGUIAPPLICATION_ON && XSCREEN_ON
    XScreen* screen = XGuiApplication_primaryScreen();
    if (screen) {
        XRect avail = XScreen_availableGeometry(screen);
        screenW = avail.width;
    }
#endif
    if (screenW <= 0) screenW = 800; /* 无屏幕信息的退化基线。 */
    hardLimit = screenW - 480;
    if (hardLimit > 1000) hardLimit = 1000;
    if (screenW <= 1024) hardLimit = screenW;
    softLimit = screenW / 2;
    if (softLimit > 500) softLimit = 500;
    if (softLimit < 1) softLimit = 1;
    if (hardLimit < softLimit) hardLimit = softLimit;

    /* 主文本最小宽（未换行 sizeHint）+ 图标列/边距构成布局最小宽。 */
    hint = XWidget_sizeHint_base((const XWidget*)self->m_textLabel);
    textW = hint.width > 0 ? hint.width : 0;
    width = textW + (xmsg_hasIconArea(self) ? 56 : 16) + 16;
    if (self->m_informativeLabel) {
        XSize ih = XWidget_sizeHint_base((const XWidget*)self->m_informativeLabel);
        int w2 = (ih.width > 0 ? ih.width : 0) +
                 (xmsg_hasIconArea(self) ? 56 : 16) + 16;
        if (w2 > width) width = w2;
    }
    if (width > softLimit) {
        /* 超软限：整词换行（对标 label->setWordWrap(true) +
         * qMax(softLimit, layoutMinimumWidth())）；行数不再估算，块高
         * 由 xmsg_textBlockHeight（heightForWidth）按折行实测（r2#2：
         * 旧「最长行宽/折行宽」整除估算与 label 贪心断行两套口径在
         * 中英混排下偏差可达数行）。 */
        if (self->m_textLabel) {
            XLabel_setWordWrap(self->m_textLabel, true);
            width = softLimit;
        }
    }
    if (width > hardLimit) width = hardLimit; /* 硬限封顶（对标 WrapAnywhere）。 */

    /* 窗口标题宽度参与（qmessagebox.cpp:408-411）：近似以 8px/字符
     * 估算标题单行宽 +50 余量，同样受硬限约束。 */
    {
        const XString* title = XWidget_windowTitle((const XWidget*)self);
        const char* utf8 = title ? XString_toUtf8(title) : NULL;
        if (utf8 && utf8[0]) {
            int titleW = (int)XStrlen(utf8) * 8 + 50;
            if (titleW > hardLimit) titleW = hardLimit;
            if (titleW > width) width = titleW;
        }
    }

    /* 高度：主文本实测块高（显式 '\n' 行 + 折行统一由 label 布局器
     * 承载，r2#2：旧「行数估算×行高」模型在多行长文本下只按 2 行
     * 收口、且与 setupText 的 60px 矩形两套口径漂移）+ 补充文本/复
     * 选框实测 + 按钮盒 40（+ 展开的详细区 120）。单一事实源与
     * setupText/setupInformative/setupCheckBox 同一 helper。 */
    top = xmsg_contentTop(self);
    {
        int contentW = width - (xmsg_hasIconArea(self) ? 56 : 16) - 16;
        height = top +
                 xmsg_textBlockHeight(self, self->m_textLabel, contentW);
        if (self->m_informativeLabel)
            height += 8 +
                      xmsg_textBlockHeight(self, self->m_informativeLabel,
                                           contentW);
#if XCHECKBOX_ON
        if (self->m_checkBox) height += 20 + 8;
#endif
    }
    height += 40 + 8;
#if XPLAINTEXTEDIT_ON
    if (self->m_detailsVisible) height += 120;
#endif
    if (width < 180) width = 180;  /* 按钮盒/图标的最小可用宽。 */
    if (height < 120) height = 120;
    XWidget_setFixedSize((XWidget*)self, width, height);
    xmsg_setupText(self);
    xmsg_setupInformative(self);
    xmsg_setupCheckBox(self);
    xmsg_setupButtonBox(self);
#if XPLAINTEXTEDIT_ON
    xmsg_setupDetailsText(self);
    xmsg_setupDetailsButton(self);
#endif
}

/** @brief 探测转义按钮（对标 QMessageBoxPrivate::detectEscapeButton，
 *         qmessagebox.cpp:1084-1136）：显式设置 > Cancel > 唯一按钮 >
 *         两按钮含 Show Details 取另一个 > 恰一个 RejectRole > 恰一个
 *         NoRole > 探测失败（NULL，Esc 无效果）。 */
static XAbstractButton* xmsg_detectEscapeButton(const XMessageBox* self)
{
    XAbstractButton* detected;
    const XVector* buttons;
    int64_t i;
    int64_t n;
    if (!self || !self->m_buttonBox) return NULL;
    if (self->m_escapeButton) return self->m_escapeButton;
    detected = (XAbstractButton*)XDialogButtonBox_button(
        self->m_buttonBox, XDialogButtonBoxStandard_Cancel);
    if (detected) return detected;
    buttons = XDialogButtonBox_buttons(self->m_buttonBox);
    if (!buttons) return NULL;
    n = XVector_size_base((const XContainer*)buttons);
    if (n == 1)
        return XVector_At_Base(buttons, 0, XAbstractButton*);
#if XPLAINTEXTEDIT_ON
    if (n == 2 && self->m_detailsButton) {
        for (i = 0; i < n; ++i) {
            XAbstractButton* b =
                XVector_At_Base(buttons, i, XAbstractButton*);
            if (b == self->m_detailsButton)
                return XVector_At_Base(buttons, 1 - i, XAbstractButton*);
        }
    }
#endif
    /* 恰一个 RejectRole 按钮 → 转义按钮；多于一个则探测失败。 */
    detected = NULL;
    for (i = 0; i < n; ++i) {
        XAbstractButton* b =
            XVector_At_Base(buttons, i, XAbstractButton*);
        if (XDialogButtonBox_buttonRole(self->m_buttonBox, b) ==
            XDialogButtonBoxRole_RejectRole) {
            if (detected) { detected = NULL; break; }
            detected = b;
        }
    }
    if (detected) return detected;
    /* 恰一个 NoRole 按钮 → 转义按钮；多于一个则探测失败。 */
    for (i = 0; i < n; ++i) {
        XAbstractButton* b =
            XVector_At_Base(buttons, i, XAbstractButton*);
        if (XDialogButtonBox_buttonRole(self->m_buttonBox, b) ==
            XDialogButtonBoxRole_NoRole) {
            if (detected) { detected = NULL; break; }
            detected = b;
        }
    }
    return detected;
}

/** @brief 按钮点击的 exec 返回码（对标 QMessageBoxPrivate::
 *         execReturnCode，qmessagebox.cpp:448-469）：标准按钮返回位
 *         值；自定义按钮返回 Accepted+1+索引（保持对话框码域之外）；
 *         未找到返回 -1。 */
static int xmsg_execReturnCode(const XMessageBox* self,
                               XAbstractButton* button)
{
    int standard;
    const XVector* buttons;
    int64_t i;
    int64_t n;
    if (!self || !self->m_buttonBox) return -1;
    standard = (int)XDialogButtonBox_standardButton(self->m_buttonBox,
                                                    button);
    if (standard)
        return standard;
    if (!button) return -1;
    buttons = XDialogButtonBox_buttons(self->m_buttonBox);
    if (!buttons) return -1;
    n = XVector_size_base((const XContainer*)buttons);
    for (i = 0; i < n; ++i) {
        XAbstractButton* b =
            XVector_At_Base(buttons, i, XAbstractButton*);
        if (b == button)
            return (int)XDialogCode_Accepted + 1 + (int)i;
    }
    return -1;
}

/* ==================== 事件处理 ==================== */

static void VXMessageBox_resizeEvent(XWidget* self, XEvent* event)
{
    XMessageBox* box = (XMessageBox*)self;
    (void)event;
    if (!box) return;
    xmsg_setupText(box);
    xmsg_setupInformative(box);
    xmsg_setupCheckBox(box);
    xmsg_setupButtonBox(box);
#if XPLAINTEXTEDIT_ON
    xmsg_setupDetailsText(box);
    xmsg_setupDetailsButton(box);
#endif
}

/* R-80/R-26 收口：对标 Qt 6.8 QMessageBox——按钮盒 accepted/rejected
   信号不参与消息盒收口（QMessageBox 只订阅 buttonBox 的 clicked，自行
   done(execReturnCode(button))，qmessagebox.cpp:274-275、516-525）。
   此处删去 accepted/rejected 桥接：clicked → buttonClicked 信号 →
   done(标准按钮位值)，done 内按角色映射发射 accepted/rejected 后再发
   finished——顺序对标验收（buttonClicked→accepted→finished），与 Esc
   路径（keyPressEvent → click(escapeButton) → 同一收口）对称。 */

/** @brief open(receiver,member) 收口清理：断开临时连接并清空记录字段。
 *  @details 对标 qmessagebox.cpp:506-512 的断开收尾，并按头文件契约
 *           「对话框关闭时自动断开」补齐（Qt 关闭路径自身不清理，此
 *           处为 X 侧健壮性收口）。按钮点击与 [×]/reject 关闭两条收口
 *           路径共用；未 open 过或已清理时为空操作（幂等）。 */
static void xmsg_openCleanup(XMessageBox* box)
{
    if (!box) return;
    if (box->m_openReceiver && box->m_openMember) {
        XObject_disconnect(
            (XObject*)box,
            (size_t)(box->m_openButtonPayload
                         ? XMessageBox_buttonClicked_signal
                         : XDialog_finished_signal),
            box->m_openReceiver, box->m_openMember);
    }
    box->m_openReceiver = NULL;
    box->m_openMember = NULL;
    box->m_openButtonPayload = false;
}

/* 〔FIX-MBX B2C 2026-12-08 弱引用〕m_clicked 按弱引用维护：按钮被外部
 * delete 后 clickedButton() 必须返回 NULL 而不是悬垂指针。Qt 依据：
 * QMessageBoxPrivate::clickedButton 是裸指针（qmessagebox.cpp:239、
 * clickedButton() :1151-1155），Qt 自身在此场景同样悬垂（依赖按钮随盒
 * 存活）；本任务书把 X 侧定为弱引用语义——记录时挂按钮 destroyed 直连，
 * 析构即置空（超出 Qt 严格对等的有界健壮性收口，同仓内 QPointer 等价
 * 惯例：XSizeGrip xsg_topLevelDestroyedSlot、XDialogButtonBox
 * xdb_hiddenDestroyedSlot 同款）。安全窗口：destroyed 在 VXObject_deinit
 * 顶部发射（XObject.c:82），彼时收发双方内存均有效，槽内只比对地址并
 * 置空、不 disconnect（发送者连接表随其析构自行回收，接收者侧由
 * XSignalSlot_deinit 摘除）。 */
static void xmsg_clickedButtonDestroyedSlot(XObject* receiver,
                                            XVarList* args)
{
    XMessageBox* box = (XMessageBox*)receiver;
    XObject* dead = NULL;
    if (!box) return;
    if (args) {
        XVarList_args_1(args, XObject*, o_);
        dead = (XObject*)o_;
    }
    /* 防御：只清当前记录的那颗按钮（args 缺失=OOM 退化路径，仍清空）。 */
    if (dead && (XAbstractButton*)dead != box->m_clicked) return;
    box->m_clicked = NULL;
}

/** @brief 记录最近点击按钮并维护其 destroyed 弱引用连接。
 *  @details 同指针幂等（连接已在位不叠连）；换按钮/清空时先断旧连接
 *           （m_clicked 非 NULL 恒为活按钮——destroyed 槽已把析构者置空，
 *           故 disconnect 不会触碰已释放内存）。 */
static void xmsg_setClickedButton(XMessageBox* box, XAbstractButton* button)
{
    if (!box || box->m_clicked == button) return;
    if (box->m_clicked) {
        XObject_disconnect((XObject*)box->m_clicked,
                           XSignal(XObject_destroyed_signal),
                           (XObject*)box, xmsg_clickedButtonDestroyedSlot);
    }
    box->m_clicked = button;
    if (button) {
        (void)XObject_connect((XObject*)button,
                              XSignal(XObject_destroyed_signal),
                              (XObject*)box, xmsg_clickedButtonDestroyedSlot,
                              XConnectionType_Direct);
    }
}

/* 〔2026-12-10 门禁修复〕default/escape 同 m_clicked 走 destroyed 弱引用。
 * 为什么不能只靠 XMessageBox_setStandardButtons 的成员表比对：按钮盒的
 * 同步 qDeleteAll + 重建会把新按钮分配在刚释放的同一地址（本机实测旧
 * Ok=0x...4f30，重建的新 Ok 仍是 0x...4f30——分配器 LIFO 复用），裸指针
 * 比对分不出「旧对象已死」与「新对象复用了地址」⇒ Enter 仍点已被重建的
 * default、Esc 可能点到语义完全不同的新按钮。Qt 的裸指针在此同样受
 * 分配器摆布；本库沿用 m_clicked 的 QPointer 等价健壮性收口（同仓
 * XSizeGrip/XDialogButtonBox 惯例），析构沿即置空，与内存是否复用无关。 */
static void xmsg_defaultButtonDestroyedSlot(XObject* receiver, XVarList* args)
{
    XMessageBox* box = (XMessageBox*)receiver;
    XObject* dead = NULL;
    if (!box) return;
    if (args) {
        XVarList_args_1(args, XObject*, o_);
        dead = (XObject*)o_;
    }
    if (dead && (XAbstractButton*)dead != box->m_defaultButton) return;
    box->m_defaultButton = NULL;
}

static void xmsg_escapeButtonDestroyedSlot(XObject* receiver, XVarList* args)
{
    XMessageBox* box = (XMessageBox*)receiver;
    XObject* dead = NULL;
    if (!box) return;
    if (args) {
        XVarList_args_1(args, XObject*, o_);
        dead = (XObject*)o_;
    }
    if (dead && (XAbstractButton*)dead != box->m_escapeButton) return;
    box->m_escapeButton = NULL;
}

/** @brief 登记显式 default/escape 的弱引用连接（同按钮幂等，换按钮先摘旧）。 */
static void xmsg_setDefaultRef(XMessageBox* box, XAbstractButton* button)
{
    XAbstractButton* old = box->m_defaultButton;
    if (old && old != button)
        XObject_disconnect((XObject*)old, XSignal(XObject_destroyed_signal),
                           (XObject*)box, xmsg_defaultButtonDestroyedSlot);
    box->m_defaultButton = button;
    if (button && button != old)
        (void)XObject_connect((XObject*)button,
                              XSignal(XObject_destroyed_signal),
                              (XObject*)box, xmsg_defaultButtonDestroyedSlot,
                              XConnectionType_Direct);
}

static void xmsg_setEscapeRef(XMessageBox* box, XAbstractButton* button)
{
    XAbstractButton* old = box->m_escapeButton;
    if (old && old != button)
        XObject_disconnect((XObject*)old, XSignal(XObject_destroyed_signal),
                           (XObject*)box, xmsg_escapeButtonDestroyedSlot);
    box->m_escapeButton = button;
    if (button && button != old)
        (void)XObject_connect((XObject*)button,
                              XSignal(XObject_destroyed_signal),
                              (XObject*)box, xmsg_escapeButtonDestroyedSlot,
                              XConnectionType_Direct);
}

/** @brief 子树输入侧登记摘除：先子后父逐控件显式隐藏（隐藏分支在
 *  各自 oldVisible=1 现场执行，清按钮按压靶/焦点/抓取/触点表）。
 *  取消崩溃根修（2026-10-21，XFileDialog xff_detachInputRecursive
 *  同款移植）：静态便捷路径 exec 返回后对话框经 DeferredDelete 延迟
 *  析构，事件层不得再持有指向子树成员的登记（否则下一记落在对话框
 *  区域的鼠标事件派发到已释放按钮，UAF——Windows MSVC 必现）。
 *  须在父对话框尚未隐藏时调用；跳过子窗（弹层另行收口）。 */
static void xmsg_detachInputRecursive(XWidget* w)
{
    /* [根修 2026-10-27] 原实现"逐控件 setVisible(false)"会把子控件永久
     * 标记为显式隐藏（WA_WState_Hidden），对话框复用时 showChildren 跳过
     * 它们 → 复开空面板（XMessageBox 二次 open 用例实证）。真正需要的
     * 只是"清事件层指向子树的输入侧登记"，与显隐状态无关——改用框架
     * 新增的 XWidget_deactivateInputRegistrations（与析构路径同一份清单，
     * 对标 Qt QWidget::destroy → deactivateWidgetCleanup）。 */
    XWidget_deactivateInputRegistrations(w);
}

/** @brief 按钮盒 clicked 收口：Show Details... 切换分支 + 记录点击、
 *         发射 buttonClicked、done(标准位值)。
 *  @details 对标 QMessageBoxPrivate::buttonClicked/setClickedButton
 *           （qmessagebox.cpp:493-525）。 */
static void xmsg_clickedSlot(XObject* receiver, XVarList* args)
{
    XMessageBox* box = (XMessageBox*)receiver;
    if (!box || !args) return;
    /* XVarList_args_1 宏自带变量声明（name1），不可再前置声明。 */
    XVarList_args_1(args, XAbstractButton*, button);
#if XPLAINTEXTEDIT_ON
    if (button == box->m_detailsButton) {
        /* Show Details... 切换详细区显隐并重算尺寸（对标 Qt DetailButton
         * 分支：detailsButton->setLabel + detailsText->setHidden +
         * updateSize）。 */
        box->m_detailsVisible = !box->m_detailsVisible;
        if (box->m_detailsText) {
            XWidget_setVisible((XWidget*)box->m_detailsText,
                               box->m_detailsVisible);
        }
        xmsg_updateSize(box);
        XWidget_update((XWidget*)box);
        return;
    }
#endif
    xmsg_setClickedButton(box, (XAbstractButton*)button);
    if (((XObject*)box)->m_signalSlot) {
        XVarList* out = XVarList_Create(XVar(XAbstractButton*, button));
        if (out) {
            XObject_emitSignal((XObject*)box,
                               (size_t)XMessageBox_buttonClicked_signal,
                               out, NULL, NULL, XEVENT_PRIORITY_NORMAL);
        }
    }
    /* open(receiver,member) 的临时连接在收口时自动断开（对标
     * receiverToDisconnectOnClose）。时序对标 qmessagebox.cpp:503-512：
     * setClickedButton 先行、disconnect 收尾——finished/accepted/
     * rejected 仅由 XDialog_done 发射，须先送达 open-receiver 再断开
     * （此前断开在 done 之前，finished 载荷的 receiver 永远收不到
     * 收口回调）。 */
    /* 收口前置子树输入侧摘除（取消崩溃根修，见 xmsg_detachInputRecursive
     * 注）：便捷 exec 路径收尾经 DeferredDelete 延迟析构本框，收口后
     * 事件层不得再有登记指向子树成员。open_2 复用路径跳过摘除——
     * 对话框 done 后仍存活可复开，子树显式隐藏会使复开呈现空面板。 */
    if (!box->m_openReceiver)
        xmsg_detachInputRecursive(&box->m_base.m_base);
    XDialog_done(&box->m_base, xmsg_execReturnCode(box, button));
    xmsg_openCleanup(box);
}

/* ==================== 生命周期与虚表 ==================== */

static void VXMessageBox_deinit(XMessageBox* self)
{
    if (!self) return;
    if (self->m_text) {
        XClassDelete(self->m_text);
        self->m_text = NULL;
    }
    if (self->m_detailedText) {
        XClassDelete(self->m_detailedText);
        self->m_detailedText = NULL;
    }
    if (self->m_informativeText) {
        XClassDelete(self->m_informativeText);
        self->m_informativeText = NULL;
    }
    /* 补充标签/详细区/Show Details 按钮为消息框子控件，随父子链级联
       释放，此处不重复 delete（对标 Qt deleteLater 语义由析构兜住）。 */
    self->m_informativeLabel = NULL;
#if XPLAINTEXTEDIT_ON
    self->m_detailsText = NULL;
#endif
    self->m_detailsButton = NULL;
    if (self->m_iconPixmap) {
        XClassDelete((XClass*)self->m_iconPixmap);
        self->m_iconPixmap = NULL;
    }
#if XCHECKBOX_ON
    /* 复选框不在这里显式释放（对标 QMessageBox 析构为空、复选框作为子
     * 对象随父子链析构：qmessagebox.cpp:877-879；setCheckBox 的
     * parentWidget()==this 归属门同款 qmessagebox.cpp:1216-1218）：
     * 收编中的复选框（parent==this）随 XObject 子表级联恰好释放一次；
     * 被外部换父收回所有权的旧框归外部所有，消息框不得删除——旧口径
     * 无条件 XClassDelete 会把外部父旧框提前析构并摘出外部子树（外部
     * 持有的指针随即悬空）。这里只清借用指针。 */
    self->m_checkBox = NULL;
#endif
    XClass_Deinit_Parent(XDialog, (XDialog*)self);
}

/** @brief 键盘：Esc=点击探测转义按钮（探测失败时无任何效果，不
 *         reject 不关闭——QMessageBox 覆盖了 QDialog 的 Esc→reject）；
 *         Ctrl+C=复制消息文本到剪贴板（Windows 语义）；Enter/Return=
 *         显式默认按钮（无显式值时交基类 autoDefault 探测）。
 *         （对标 QMessageBox::keyPressEvent，qmessagebox.cpp:1564-
 *         1636。） */
static void VXMessageBox_keyPressEvent(XWidget* self, XEvent* event)
{
    XMessageBox* box = (XMessageBox*)self;
    if (box && event &&
        XEvent_type(event) == XEVENT_TYPE_KEY_PRESS) {
        int key = ((XKeyEvent*)event)->m_key;
        int mods = (int)((XKeyEvent*)event)->m_modifiers;
        /* 对标 QMessageBox::keyPressEvent（qmessagebox.cpp:1564-1577）
         * 的 `e->matches(QKeySequence::Cancel)`：只有**无修饰键**的
         * Escape 才点击探测转义按钮；Esc+Shift 等组合不匹配，落到
         * QDialog::keyPressEvent 后由基类 ignore（本机 Qt 6.8 实测：
         * Esc+Shift 在消息盒上不点击按钮、事件未被接受、对话框留在
         * 屏上；无修饰 Esc 点击 Cancel 并 done(位值)）。 */
        if (key == (int)XKey_Escape &&
            (mods & ~(int)XKeyboardModifier_KeypadModifier) == 0) {
            /* 对标 qmessagebox.cpp:1568-1577：有探测转义按钮则点击，
               否则直接消费（Esc 无效果），一律不落回 reject。 */
            XAbstractButton* escape = xmsg_detectEscapeButton(box);
            if (escape) {
                XAbstractButton_click(escape);
            }
            XEvent_accept(event);
            return;
        }
#if XCLIPBOARD_ON
        /* 对标 qmessagebox.cpp:1589 的 `e == QKeySequence::Copy`：
         * 仅 Ctrl+C（不叠加 Shift/Alt/Meta）复制。 */
        if (key == (int)XKey_C &&
            (mods & (int)XKeyboardModifier_ControlModifier) &&
            (mods & ((int)XKeyboardModifier_ShiftModifier |
                     (int)XKeyboardModifier_AltModifier |
                     (int)XKeyboardModifier_MetaModifier)) == 0) {
            /* 对标 qmessagebox.cpp:1595-1616（Q_OS_WIN）：Ctrl+C 复制
               「分隔线+标题+主文本+补充文本+按钮文本列表」到剪贴板。 */
            const XVector* buttons =
                box->m_buttonBox
                    ? XDialogButtonBox_buttons(box->m_buttonBox) : NULL;
            XString* payload = XString_create();
            int64_t i;
            int64_t n = buttons ? XVector_size_base(
                (const XContainer*)buttons) : 0;
            const XString* title =
                XWidget_windowTitle((const XWidget*)box);
            const char* sep = "---------------------------\n";
            if (payload) {
                XString_assign_utf8(payload, sep);
                XString_append_utf8(
                    payload,
                    title ? XString_toUtf8(title) : "");
                XString_append_utf8(payload, "\n");
                XString_append_utf8(payload, sep);
                XString_append_utf8(payload,
                                    XMessageBox_text(box));
                XString_append_utf8(payload, "\n");
                XString_append_utf8(payload, sep);
                if (box->m_informativeText) {
                    XString_append_utf8(
                        payload,
                        XString_toUtf8(box->m_informativeText));
                    XString_append_utf8(payload, "\n");
                    XString_append_utf8(payload, sep);
                }
                for (i = 0; i < n; ++i) {
                    XAbstractButton* b =
                        XVector_At_Base(buttons, i, XAbstractButton*);
                    const XString* text =
                        b ? XAbstractButton_text(b) : NULL;
                    XString_append_utf8(
                        payload, text ? XString_toUtf8(text) : "");
                    XString_append_utf8(payload, "   ");
                }
                XString_append_utf8(payload, "\n");
                XString_append_utf8(payload, sep);
                {
                    XClipboard* clipboard = XGuiApplication_clipboard();
                    if (clipboard)
                        XClipboard_setText(clipboard, payload,
                                           XClipboardMode_Clipboard);
                }
                XClassDelete((XClass*)payload);
            }
            XEvent_accept(event);
            return;
        }
#endif /* XCLIPBOARD_ON */
        if (key == (int)XKey_Return || key == (int)XKey_Enter) {
            if (box->m_defaultButton) {
                XAbstractButton_click(box->m_defaultButton);
                XEvent_accept(event);
                return;
            }
            /* 无显式默认：下落基类 QDialog::keyPressEvent 语义（首个
               可见可用 autoDefault 按钮）。 */
        }
    }
    /* 其余按键静态转发父类 XDialog 实现（对标 QMessageBox::keyPress
       Event 末尾 QDialog::keyPressEvent(e)）：经 XClass_Parent 取
       XDialog 类虚表 keyPress 槽位。此前经 XWidget_keyPressEvent_base
       转发：该 _base 入口按对象虚表再分派回最派生重载，未处理的按键
       即无界自递归栈溢出（复扫 P0-1）。 */
    XClass_Parent(XDialog, EXWidget_KeyPressEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/** @brief 显示事件：显示时刻收尾装配（对标 QMessageBoxPrivate::
 *         setVisible 的 last-minute setup + QMessageBox::showEvent）。
 *         ①零按钮自动补 Ok（autoAddOkButton）；②探测转义按钮；③清
 *         空最近点击；④尺寸收口；⑤末尾交 QDialog::showEvent 居中。 */
static void VXMessageBox_showEvent(XWidget* self, XEvent* event)
{
    XMessageBox* box = (XMessageBox*)self;
    if (box && event && XEvent_type(event) == XEVENT_TYPE_SHOW) {
        /* 对标 QMessageBox::showEvent（qmessagebox.cpp:1706-1707 清
           clickedButton）；经弱引用助手走，同步摘 destroyed 连接。 */
        xmsg_setClickedButton(box, NULL);
        if (box->m_autoAddOkButton && box->m_buttonBox &&
            XContainer_isEmpty_base(
                (const XContainer*)XDialogButtonBox_buttons(
                    box->m_buttonBox))) {
            /* 对标 autoAddOkButton（qmessagebox.cpp:1663-1664）：
               显示时刻一个按钮都没有则自动加 Ok。 */
            XMessageBox_addButton_3(box,
                                    (int)XDialogButtonBoxStandard_Ok);
        }
        (void)xmsg_detectEscapeButton(box); /* 对标 detectEscapeButton。 */
        xmsg_updateSize(box); /* 对标 updateSize（setFixedSize 收口）。 */
    }
    /* 末尾静态父调用 QDialog::showEvent：未显式定位时按父窗口居中。 */
    XClass_Parent(XDialog, EXWidget_ShowEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/** @brief 关闭事件：无转义按钮则忽略关闭（X 不可关）；有则等价点击
 *         转义按钮——基类 QDialog::closeEvent 走 reject 收口后回填
 *         clickedButton/result 为转义按钮位值。（对标 QMessageBox::
 *         closeEvent，qmessagebox.cpp:1513-1525。） */
static void VXMessageBox_closeEvent(XWidget* self, XEvent* event)
{
    XMessageBox* box = (XMessageBox*)self;
    if (box && event && XEvent_type(event) == XEVENT_TYPE_CLOSE) {
        XAbstractButton* escape = xmsg_detectEscapeButton(box);
        if (!escape) {
            XEvent_ignore(event);
            return;
        }
        XClass_Parent(XDialog, EXWidget_CloseEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        if (!box->m_clicked) {
            xmsg_setClickedButton(box, escape);
            XDialog_setResult(&box->m_base,
                              xmsg_execReturnCode(box, escape));
        }
        /* 超出 Qt 严格对等（Qt 关闭路径同样不断开 open 连接）：按头
         * 文件契约「对话框关闭时自动断开」补的健壮性收口——关闭经
         * reject→done 发射 finished 时连接仍在（receiver 恰回调一次），
         * 收口后断开，防止连接与记录字段跨关闭存活、下次 open 叠连。 */
        xmsg_openCleanup(box);
        return;
    }
    XClass_Parent(XDialog, EXWidget_CloseEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/** @brief 图标区绘制（对标 Qt 6.8 qmessagebox.cpp
 *         QMessageBoxPrivate::standardIcon + setupLayout：图标按
 *         PM_MessageBoxIconSize 尺寸显示于文本左侧、内容区顶部对
 *         齐。此前 setIcon 仅存 m_icon、全文件无绘制调用，四种级别
 *         标准图标全部不渲染——夜间台账 #19）。图标来源优先级与
 *         Qt 一致：setIconPixmap 自定义位图优先，其次按 m_icon 分
 *         级取样式标准图标（XMessageBox_standardIcon → 样式
 *         SP_MessageBox* 图标，调用方持有，画后即删）。
 *  @details 历史（复扫-5 #31附1）：此前 XPainter drawImage 逐像素
 *           兜底路径丢源补偿量 sx0/sy0，图标目标被脏区/表面裁剪钳
 *           位后内容平移钳位偏移量（真机实测伪影 (391,341)=真身
 *           (259,262)+(132,79)，5 轮复现），当时以"脏区完全包含图
 *           标矩形才盖章"绕行。现根修已落在 XPainter.c
 *           painterRaster_drawImage：兜底循环按 dst(bx+i,by+j) ←
 *           src(sx0+i,sy0+j) 映射、双级裁剪源偏移累积，与
 *           blitImageRegion 行内核一致（对标 Qt drawImage 源/目标矩
 *           形映射 + systemClip 只限写入域不平移内容），绕行门撤
 *           除、直画恢复；裁剪语义交给 painter 统一处理，部分相交
 *           批内图标按裁剪截断、不越域不平移。 */
static void xmsg_drawIcon(XMessageBox* box, XEvent* event)
{
    XImage* image;
    XPainter painter;
    XPoint offset;
    XIcon* icon = NULL;
    int top;
    XRect dirty;
    XRect iconRect;
    int w;
    int h;
    if (!box || !event || XEvent_type(event) != XEVENT_TYPE_PAINT) return;
    if (!xmsg_hasIconArea(box)) return;
    top = xmsg_contentTop(box);
    /* 事件脏区钳到控件自身矩形（paintTree 已按子树裁剪，此处防御
     * 性再裁一次；对标 qwidget.cpp paintEvent 内 dirty 区域语义）。 */
    dirty = XPaintEvent_rect((XPaintEvent*)event);
    w = XWidget_width((XWidget*)box);
    h = XWidget_height((XWidget*)box);
    if (dirty.x < 0) { dirty.width += dirty.x; dirty.x = 0; }
    if (dirty.y < 0) { dirty.height += dirty.y; dirty.y = 0; }
    if (dirty.x + dirty.width > w) dirty.width = w - dirty.x;
    if (dirty.y + dirty.height > h) dirty.height = h - dirty.y;
    if (dirty.width <= 0 || dirty.height <= 0) return;
    XRect_init(&iconRect, 16, top, 32, 32);
    /* 脏区包含判定绕行门已撤（XPainter drawImage 源补偿根修，见上
     * @details）：恢复直画，由 painter 裁剪统一保证不越脏区、不平
     * 移内容。 */
    image = XWidget_paintImage((XWidget*)box);
    if (!image) return;
    if (box->m_iconPixmap) {
        XPixmap pm;
        icon = XIcon_create();
        if (!icon) return;
        XPixmap_init(&pm);
        XPixmap_init_image(&pm, (const XImage*)box->m_iconPixmap, 0);
        XIcon_init_pixmap(icon, &pm);
        XClassDeinit(&pm);
    } else {
        icon = XMessageBox_standardIcon(box->m_icon);
    }
    if (!icon) return;
    XPainter_init(&painter, NULL);
    if (XPainter_begin_image(&painter, image)) {
        offset = XWidget_paintOffset((XWidget*)box);
        if (offset.x != 0 || offset.y != 0)
            XPainter_translate(&painter, (float)offset.x, (float)offset.y);
        XIcon_paint(icon, &painter, iconRect.x, iconRect.y,
                    iconRect.width, iconRect.height,
                    (uint32_t)(XAlignment_Left | XAlignment_Top),
                    XIconMode_Normal, XIconState_Off);
        XPainter_end(&painter);
    }
    XPainter_deinit(&painter);
    XClassDelete(icon);
}

/** @brief 绘制：先静态父调用 XDialog 面板绘制，再叠画图标区。 */
static void VXMessageBox_paintEvent(XWidget* self, XEvent* event)
{
    XMessageBox* box = (XMessageBox*)self;
    if (!self || !event) return;
    /* 面板底色/描边/标题沿用 XDialog 实现（XClass_Parent 静态父调
       用，避免经对象虚表再分派回本重载）。 */
    XClass_Parent(XDialog, EXWidget_PaintEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
    xmsg_drawIcon(box, event);
}

/** @brief 按钮是否仍是按钮盒成员（对标 Qt setDefaultButton 的
 *         `d->buttonBox->buttons().contains(button)` 闸，
 *         qmessagebox.cpp:1179；setStandardButtons 对 default/escape
 *         的失配清理同用此判据，qmessagebox.cpp:989-994）。
 * @details 查全量成员视图（XDialogButtonBox_buttons 含可见段与隐藏段，
 *          对标 Qt allButtons）；NULL 按钮恒返回 false。 */
static bool xmsg_buttonInBox(const XMessageBox* box,
                             const XAbstractButton* button)
{
    const XVector* buttons;
    size_t n;
    size_t i;
    if (!box || !box->m_buttonBox || !button) return false;
    buttons = XDialogButtonBox_buttons(box->m_buttonBox);
    if (!buttons) return false;
    n = XVector_size_base((const XContainer*)buttons);
    for (i = 0; i < n; ++i)
        if (XVector_At_Base(buttons, (int64_t)i, XAbstractButton*) == button)
            return true;
    return false;
}

/** @brief SetWindowModality 虚槽覆写（对标 Qt 6.8.3
 *         QMessageBox::setWindowModality，qmessagebox.cpp:2721-2730）。
 *  @details Qt 原文（无平台守卫，全平台执行）：
   @code
   void QMessageBox::setWindowModality(Qt::WindowModality windowModality)
   {
       QDialog::setWindowModality(windowModality);
       if (parentWidget() && windowModality == Qt::WindowModal)
           setParent(parentWidget(), Qt::Sheet);
       else
           setParent(parentWidget(), Qt::Dialog);
       setDefaultButton(d_func()->defaultButton);
   }
   @endcode
 *  三步缺一不可（2026-12-10 对齐收口，此前 X 只继承基类存档）：
 *  ① 基类收口（QDialog::setWindowModality 即 QWidget 版）；
 *  ② 有父且 WindowModal ⇒ 窗口类型换 Sheet，否则 Dialog——setParent
 *     的 flags 参数**全量替换**窗口标志（qwidget.cpp:10702 起）；Qt
 *     setParent 对已创建（可见）控件**先 hide**（qwidget.cpp:10740-
 *     10747 的 hide 块不受 newParent 门控，父未变只换 flags 也隐藏）
 *     ——X 三参 setParent 只在父变化时 hide，故先显式补 hide 对齐；
 *  ③ setDefaultButton(d->defaultButton)：重设 default 标志并移焦点
 *     （qmessagebox.cpp:1176-1183；按钮不在盒中则整个跳过）。 */
static void VXMessageBox_setWindowModality(XWidget* self,
                                           XWindowModality modality)
{
    XMessageBox* box = (XMessageBox*)self;
    XWidget* parent;
    XWidgetFlags type;
    XAbstractButton* def;
    if (!box) return;
    /* ① 基类收口（静态父调，避免经对象虚表再分派回本重载）。 */
    XClass_Parent(XDialog, EXWidget_SetWindowModality,
                  void (*)(XWidget*, XWindowModality))(self, modality);
    /* ② Sheet/Dialog 换型（全量替换 flags）。 */
    parent = XWidget_parentWidget(self);
    if (parent && modality == XWindowModality_WindowModal)
        type = (XWidgetFlags)XWindowType_Sheet;
    else
        type = (XWidgetFlags)XWindowType_Dialog;
    if (XWidget_isVisible(self))
        XWidget_setVisible(self, false);
    XWidget_setParent(self, parent, type);
    /* ③ 默认按钮重设 default 并移焦点（Qt：setDefaultButton 内含
     * setDefault(true) + setFocus()；不在盒中 ⇒ 跳过）。 */
    def = box->m_defaultButton;
    if (def && xmsg_buttonInBox(box, def)) {
        XMessageBox_setDefaultButton(box, def);
        XWidget_setFocus((XWidget*)def);
    }
}

XVtable* XMessageBox_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XMessageBox)
    XVTABLE_INHERIT_XCLASS(XDialog);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ResizeEvent,
                             VXMessageBox_resizeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VXMessageBox_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_SetWindowModality,
                             VXMessageBox_setWindowModality);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyPressEvent,
                             VXMessageBox_keyPressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ShowEvent, VXMessageBox_showEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_CloseEvent, VXMessageBox_closeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXMessageBox_deinit);
    return XVTABLE_DEFAULT;
}

void XMessageBox_init(XMessageBox* self, XWidget* parent,
                      XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    /* 对标 QMessageBox 构造（qmessagebox.cpp:838/865 + qdialog.cpp:
     * 374-378）：默认窗口标志 = Dialog | MSWindowsFixedSizeDialogHint |
     * WindowTitleHint | WindowSystemMenuHint | WindowCloseButtonHint。
     * Dialog 类型使消息盒恒为独立顶层窗口（win32 后端映射
     * WS_OVERLAPPEDWINDOW：系统标题栏+系统菜单+关闭钮；固定尺寸 hint
     * 去厚边框），四个 hint 无条件叠加（Qt 亦然）。 */
    if ((flags & (XWidgetFlags)XWindowType_TypeMask) == 0)
        flags |= (XWidgetFlags)XWindowType_Dialog;
    flags |= (XWidgetFlags)XWindowType_MSWindowsFixedSizeDialogHint |
             (XWidgetFlags)XWindowType_WindowTitleHint |
             (XWidgetFlags)XWindowType_WindowSystemMenuHint |
             (XWidgetFlags)XWindowType_WindowCloseButtonHint;
    XDialog_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XMessageBox);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    self->m_icon = (int)XMessageBoxIcon_NoIcon;
    self->m_options = 0;
    self->m_autoAddOkButton = true; /* 对标 autoAddOkButton(true)。 */
    self->m_detailsVisible = false;
    /* 对标 QMessageBoxPrivate::init 的 q->setModal(true)
       （qmessagebox.cpp:281）：消息盒构造即应用模态（modal 属性）。 */
    XDialog_setModal(&self->m_base, true);
    /* 【setWindowModality 虚槽 2026-12-10】上一行经 XDialog_setModal →
     * XWidget_setWindowModality 虚分派到本类覆写，Qt 三步在构造期生效
     * （setParent(parent, Dialog) 全量替换 flags）。Qt 的构造路径只置
     * WA_ShowModal、不经 setWindowModality（qdialog.cpp QDialog::setModal
     * 原文仅 `setAttribute(Qt::WA_ShowModal, modal)`），构造末态 flags
     * 应保持 Dialog|四 hint（上文原值）——按构造原值回补，只还原覆写
     * 在构造期引入的 flags 副作用；用户此后显式 setWindowModality 仍按
     * Qt 全量替换（丢 hint），与 Qt 行为一致。 */
    XWidget_overrideWindowFlags((XWidget*)self, flags);
    self->m_text = XString_create();
    self->m_detailedText = XString_create();
    self->m_informativeText = XString_create();
#if XDIALOGBUTTONBOX_ON
    self->m_buttonBox = XDialogButtonBox_create(self, 0);
    if (self->m_buttonBox) {
        /* 对标 setupLayout：SH_MessageBox_CenterButtons 在 Windows 上
           为真——消息盒按钮居中。 */
        XDialogButtonBox_setCenterButtons(self->m_buttonBox, true);
        /* 对标 qmessagebox.cpp:274-275：QMessageBox 只订阅按钮盒的
           clicked 自行收口 done(标准位值)；不经 accepted/rejected
           桥接（那只能产出 0/1，破坏 exec 返回标准按钮位值语义）。 */
        XObject_connect((XObject*)self->m_buttonBox,
            XSignal(XDialogButtonBox_clicked_signal),
            (XObject*)self, xmsg_clickedSlot, XConnectionType_Direct);
    }
#endif
#if XLABEL_ON
    self->m_textLabel = XLabel_create(self, 0);
    if (self->m_textLabel)
        XLabel_setText_2(self->m_textLabel, "");
#endif
    XWidget_resize(self, 320, 140);
}

XMessageBox* XMessageBox_create_ex(XMemoryType memory, XWidget* parent,
                                   XWidgetFlags flags)
{
    XMessageBox* self =
        (XMessageBox*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XMessageBox_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 文本与图标 ==================== */

void XMessageBox_setText(XMessageBox* self, const char* utf8)
{
    if (!self || !self->m_textLabel) return;
    XLabel_setText_2(self->m_textLabel, utf8 ? utf8 : "");
    if (!self->m_text) self->m_text = XString_create();
    if (self->m_text)
        XString_assign_utf8(self->m_text, utf8 ? utf8 : "");
    /* 对标 QMessageBox::setText 末尾 updateSize：可见时按新文本宽度
       重算固定尺寸（不可见时 showEvent 会再算）。 */
    if (XWidget_isVisible((XWidget*)self))
        xmsg_updateSize(self);
}

const char* XMessageBox_text(const XMessageBox* self)
{
    if (!self || !self->m_textLabel)
        return "";
    return self->m_text ? XString_toUtf8(self->m_text) : "";
}

void XMessageBox_setIcon(XMessageBox* self, XMessageBoxIcon icon)
{
    if (!self) return;
    /* 对标 QMessageBox::setIcon（qmessagebox.cpp:1397-1403 原文）：
     *   setIconPixmap(QMessageBoxPrivate::standardIcon((Icon)icon, this));
     *   d->icon = icon;
     * 每次 setIcon 都无条件以「新分级的样式标准图标」覆盖 iconLabel 位图
     * （standardIcon 无图时回空位图，qmessagebox.cpp:2733-2756），没有
     * 「icon 相同就早退」分支；自定义位图先被 setIconPixmap 换掉、再由
     * 末行改写 icon 分级。X 的自定义位图由 m_iconPixmap 承载、绘制时
     * 优先于分级图标（xmsg_drawIcon），故必须先清掉它，否则即便 m_icon
     * 已更新仍画旧位图（旧实现的早退 + 不清位图双重偏差）。 */
    if (self->m_iconPixmap) {
        XClassDelete((XClass*)self->m_iconPixmap);
        self->m_iconPixmap = NULL;
    }
    self->m_icon = (int)icon;
    /* 图标区存在性/内容随分级变化（对标 setIconPixmap 内 setupLayout）。 */
    xmsg_setupText(self);
    XWidget_update((XWidget*)self);
}

XMessageBoxIcon XMessageBox_icon(const XMessageBox* self)
{
    return self ? (XMessageBoxIcon)self->m_icon
                : XMessageBoxIcon_NoIcon;
}

/* ==================== 按钮管理 ==================== */

void XMessageBox_setStandardButtons(XMessageBox* self, int buttons)
{
    if (!self || !self->m_buttonBox) return;
    XDialogButtonBox_setStandardButtons(self->m_buttonBox, buttons);
    /* 对标 QMessageBox::setStandardButtons（qmessagebox.cpp:985-996）：
     * QDialogButtonBox::setStandardButtons 会摘除/重建全部标准按钮
     * （qdialogbuttonbox.cpp:820-830），随后 Qt 把**不在按钮盒成员表**
     * 里的 default/escape 显式置空——否则 Enter/Esc 仍会点击已摘除的
     * 旧按钮。escape 置空后 Esc 走 xmsg_detectEscapeButton 重新探测
     * （Qt 的 detectedEscapeButton 在每次 setVisible 时重探，
     * qmessagebox.cpp:1661-1665）。 */
    if (self->m_defaultButton &&
        !xmsg_buttonInBox(self, self->m_defaultButton))
        self->m_defaultButton = NULL;
    if (self->m_escapeButton &&
        !xmsg_buttonInBox(self, self->m_escapeButton))
        self->m_escapeButton = NULL;
    /* 对标 QMessageBox::setStandardButtons：显式设置清除自动补 Ok 标志
       （qmessagebox.cpp:954）。 */
    self->m_autoAddOkButton = false;
    xmsg_setupButtonBox(self);
}

int XMessageBox_standardButtons(const XMessageBox* self)
{
    if (!self || !self->m_buttonBox) return 0;
    return XDialogButtonBox_standardButtons(self->m_buttonBox);
}

/* 〔FIX-MBX B2C 2026-12-08〕对标 QMessageBox::button（qmessagebox.cpp:
   1029-1033，纯委托 buttonBox->button）。Qt 的 QDialogButtonBox::button
   查 standardButtonMap，该表跨 HideEvent 存活（qdialogbuttonbox.cpp:
   725-727、847-856）⇒ 隐藏不影响成员查询；X 侧同口径由
   XDialogButtonBox_button 回查隐藏表实现（本函数保持纯委托），hide()
   /收口隐藏后仍返回 addButton 登记的原按钮指针。 */
XAbstractButton* XMessageBox_button(const XMessageBox* self,
                                    XDialogButtonBoxStandardButton which)
{
    if (!self || !self->m_buttonBox) return NULL;
    return (XAbstractButton*)XDialogButtonBox_button(
        self->m_buttonBox, which);
}

XAbstractButton* XMessageBox_clickedButton(const XMessageBox* self)
{
    return self ? self->m_clicked : NULL;
}

/* ==================== 模态执行 ==================== */

XDialogButtonBoxStandardButton XMessageBox_exec(XMessageBox* self)
{
    /* 单一收口：委托 QDialog::exec 语义的 XDialog_exec（应用模态、
       WaitForMoreEvents 防忙等、递归检测 -1）。返回值为 result()——
       按钮点击经 done(标准位值) 回填，即被点标准按钮位值（对标
       Qt 6.8 QMessageBox 无 exec 重写、result 被回填的运行时形态）。 */
    if (!self) return XDialogButtonBoxStandard_NoButton;
    return (XDialogButtonBoxStandardButton)
        XDialog_exec(&self->m_base);
}

/* ==================== 非阻塞打开（对标 QMessageBox::open） ==================== */

void XMessageBox_open_2(XMessageBox* self, XObject* receiver,
                               XSlotFunc1 member, bool buttonPayload)
{
    if (!self || !member) return;
    /* 重复 open 防叠连：旧记录尚存时先按旧载荷断开旧连接（disconnect_1
     * 只移除首个匹配，直接叠连会残留旧连接，receiver 每次收口被多路
     * 误触发）。 */
    if (self->m_openReceiver || self->m_openMember)
        xmsg_openCleanup(self);
    self->m_openReceiver = receiver;
    self->m_openMember = member;
    self->m_openButtonPayload = buttonPayload;
    if (receiver) {
        XObject_connect(
            (XObject*)self,
            (size_t)(buttonPayload ? XMessageBox_buttonClicked_signal
                                   : XDialog_finished_signal),
            receiver, member, XConnectionType_Direct);
    }
    /* 对标 QDialog::open：窗口模态显示并立即返回。 */
    XDialog_open(&self->m_base);
}

/* ==================== 静态便捷方法 ==================== */

/** @brief 静态便捷统一实现（对标 showNewMessageBox，qmessagebox.cpp:
 *         1724-1762）：装配按钮并按 defaultButton/首个 AcceptRole 选
 *         默认按钮，exec 阻塞返回被点标准按钮位值。 */
static XDialogButtonBoxStandardButton xmsg_runStatic(
    XWidget* parent, const char* title, const char* text, int buttons,
    int icon, XDialogButtonBoxStandardButton defaultButton)
{
    XMessageBox* box = XMessageBox_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, parent, 0);
    XDialogButtonBoxStandardButton result;
    if (!box) return XDialogButtonBoxStandard_NoButton;
    if (title && title[0]) {
        XString* windowTitle = XString_create_utf8(title);
        XWidget_setWindowTitle((XWidget*)box, windowTitle);
        if (windowTitle) XClassDelete((XClass*)windowTitle);
    }
    XMessageBox_setText(box, text);
    XMessageBox_setIcon(box, (XMessageBoxIcon)icon);
    /* 按位序装配标准按钮；defaultButton==NoButton 时取第一个
       AcceptRole 按钮为默认（qmessagebox.cpp:1745-1757）。 */
    {
        uint32_t mask = (uint32_t)XDialogButtonBoxStandard_FirstButton;
        while (mask <= (uint32_t)XDialogButtonBoxStandard_LastButton) {
            uint32_t sb = (uint32_t)buttons & mask;
            mask <<= 1;
            if (!sb) continue;
            {
                XAbstractButton* button =
                    XMessageBox_addButton_3(box, (int)sb);
                if (box->m_defaultButton) continue;
                if ((defaultButton == XDialogButtonBoxStandard_NoButton &&
                     button &&
                     XMessageBox_buttonRole(box, button) ==
                         XMessageBoxButtonRole_AcceptRole) ||
                    (XDialogButtonBoxStandardButton)sb == defaultButton)
                    XMessageBox_setDefaultButton(box, button);
            }
        }
    }
    result = XMessageBox_exec(box);
    /* 递归 exec 的 -1 防护（对标 exec()==-1 → Cancel）。 */
    if ((int)result == -1)
        result = XDialogButtonBoxStandard_Cancel;
    /* 延迟回收（取消崩溃根修，见 xmsg_detachInputRecursive 注）：
     * exec 返回仍处于按钮 clicked 发射帧内（按压靶正指向该钮），
     * 同步删除后下一记落在对话框区域的鼠标事件即派发到已释放按钮
     * （UAF，Windows MSVC 消息时序必现）；DeferredDelete 的
     * loopLevel 语义保证析构发生在控制权返回事件循环之后，返回值
     * 已在上方提取，删除时机不影响结果回读。本路径无外部布局句柄，
     * 无需登记表（对照 XFileDialog/XInputDialog）。 */
    XObject_deleteLater((XObject*)box);
    return result;
}

XDialogButtonBoxStandardButton XMessageBox_information(
    XWidget* parent, const char* title, const char* text, int buttons)
{
    return XMessageBox_information_2(parent, title, text, buttons,
                                     XDialogButtonBoxStandard_NoButton);
}

XDialogButtonBoxStandardButton XMessageBox_information_2(
    XWidget* parent, const char* title, const char* text, int buttons,
    XDialogButtonBoxStandardButton defaultButton)
{
    return xmsg_runStatic(parent, title, text, buttons,
                          (int)XMessageBoxIcon_Information, defaultButton);
}

XDialogButtonBoxStandardButton XMessageBox_warning(
    XWidget* parent, const char* title, const char* text, int buttons)
{
    return XMessageBox_warning_2(parent, title, text, buttons,
                                 XDialogButtonBoxStandard_NoButton);
}

XDialogButtonBoxStandardButton XMessageBox_warning_2(
    XWidget* parent, const char* title, const char* text, int buttons,
    XDialogButtonBoxStandardButton defaultButton)
{
    return xmsg_runStatic(parent, title, text, buttons,
                          (int)XMessageBoxIcon_Warning, defaultButton);
}

XDialogButtonBoxStandardButton XMessageBox_critical(
    XWidget* parent, const char* title, const char* text, int buttons)
{
    return XMessageBox_critical_2(parent, title, text, buttons,
                                  XDialogButtonBoxStandard_NoButton);
}

XDialogButtonBoxStandardButton XMessageBox_critical_2(
    XWidget* parent, const char* title, const char* text, int buttons,
    XDialogButtonBoxStandardButton defaultButton)
{
    return xmsg_runStatic(parent, title, text, buttons,
                          (int)XMessageBoxIcon_Critical, defaultButton);
}

XDialogButtonBoxStandardButton XMessageBox_question(
    XWidget* parent, const char* title, const char* text, int buttons)
{
    return XMessageBox_question_2(parent, title, text, buttons,
                                  XDialogButtonBoxStandard_NoButton);
}

XDialogButtonBoxStandardButton XMessageBox_question_2(
    XWidget* parent, const char* title, const char* text, int buttons,
    XDialogButtonBoxStandardButton defaultButton)
{
    return xmsg_runStatic(parent, title, text, buttons,
                          (int)XMessageBoxIcon_Question, defaultButton);
}

void XMessageBox_about(XWidget* parent, const char* title,
                       const char* text)
{
    xmsg_runStatic(parent, title, text,
                   (int)XDialogButtonBoxStandard_Ok,
                   (int)XMessageBoxIcon_Information,
                   XDialogButtonBoxStandard_NoButton);
}







































/* ==================== 补充文本 ==================== */

void XMessageBox_setDetailedText(XMessageBox* self, const char* utf8)
{
    if (!self) return;
    if (!utf8 || !utf8[0]) {
        /* 对标 setDetailedText(空串)：移除详细区与 Show Details 按钮
           （qmessagebox.cpp:2608-2622）。按钮必须经 removeButton 从按
           钮盒摘除（仅置 NULL 会残留僵尸按钮：保持几何可见可点，点击
           走普通收口误关对话框），再隐藏本体；控件为消息框子控件，
           随父子链级联释放，此处不 delete。复位后再次 setDetailedText
           (非空) 按需重建，不累积重复按钮。 */
        if (self->m_detailedText)
            XString_assign_utf8(self->m_detailedText, "");
#if XPLAINTEXTEDIT_ON
        if (self->m_detailsButton) {
            XAbstractButton* detailsBtn = self->m_detailsButton;
            XMessageBox_removeButton(self, detailsBtn);
            XWidget_hide((XWidget*)detailsBtn);
        }
        if (self->m_detailsText)
            XWidget_hide((XWidget*)self->m_detailsText);
        self->m_detailsText = NULL;
        self->m_detailsButton = NULL;
        self->m_detailsVisible = false;
#endif
        xmsg_updateSize(self);
        XWidget_update((XWidget*)self);
        return;
    }
    if (!self->m_detailedText) self->m_detailedText = XString_create();
    if (self->m_detailedText)
        XString_assign_utf8(self->m_detailedText, utf8);
#if XPLAINTEXTEDIT_ON
    if (!self->m_detailsText) {
        /* 对标 setDetailedText(非空)：自动追加只读详细区（默认隐藏）
           与 Show Details... 切换按钮（ActionRole；追加按钮不改变
           autoAddOkButton 语义，QTBUG-39334 口径）。 */
        self->m_detailsText = XPlainTextEdit_create(self, 0);
        if (self->m_detailsText) {
            XPlainTextEdit_setPlainText(self->m_detailsText, utf8);
            XPlainTextEdit_setReadOnly(self->m_detailsText, true);
            XWidget_hide((XWidget*)self->m_detailsText);
        }
        if (!self->m_detailsButton) {
            XPushButton* details = XPushButton_create(self, 0);
            if (details) {
                bool autoAdd = self->m_autoAddOkButton;
                XPushButton_setText_2(details, "Show Details...");
                XMessageBox_addButton(self,
                                      (XAbstractButton*)details,
                                      (int)XMessageBoxButtonRole_ActionRole);
                self->m_autoAddOkButton = autoAdd; /* QTBUG-39334。 */
                self->m_detailsButton = (XAbstractButton*)details;
                XWidget_show((XWidget*)details);
            }
        }
    } else if (self->m_detailsText) {
        XPlainTextEdit_setPlainText(self->m_detailsText, utf8);
    }
#endif
    xmsg_updateSize(self);
    XWidget_update((XWidget*)self);
}

const char* XMessageBox_detailedText(const XMessageBox* self)
{
    if (!self || !self->m_detailedText) return "";
    return XString_toUtf8(self->m_detailedText);
}

void XMessageBox_setInformativeText(XMessageBox* self, const char* utf8)
{
    if (!self) return;
    if (!utf8 || !utf8[0]) {
        /* 对标 setInformativeText(空串)：移除补充标签
           （qmessagebox.cpp:2668-2673）。 */
        if (self->m_informativeText)
            XString_assign_utf8(self->m_informativeText, "");
        self->m_informativeLabel = NULL;
        xmsg_updateSize(self);
        XWidget_update((XWidget*)self);
        return;
    }
    if (!self->m_informativeText)
        self->m_informativeText = XString_create();
    if (self->m_informativeText)
        XString_assign_utf8(self->m_informativeText, utf8);
#if XLABEL_ON
    if (!self->m_informativeLabel) {
        /* 对标：补充文本标签对象（qt_msgbox_informativelabel）按需
           创建，位于消息文本下一行。 */
        self->m_informativeLabel = XLabel_create(self, 0);
        if (self->m_informativeLabel) {
            XLabel_setWordWrap(self->m_informativeLabel, true);
            XWidget_show((XWidget*)self->m_informativeLabel);
        }
    }
    if (self->m_informativeLabel)
        XLabel_setText_2(self->m_informativeLabel, utf8);
#endif
    xmsg_updateSize(self);
    XWidget_update((XWidget*)self);
}

const char* XMessageBox_informativeText(const XMessageBox* self)
{
    if (!self || !self->m_informativeText) return "";
    return XString_toUtf8(self->m_informativeText);
}

/* ==================== 按钮管理 ==================== */

/* ---- L6362：addButton 空文本补齐 / 拒加（对标 qmessagebox.cpp:892-938）---- */

/** @brief 角色 → 标准按钮文案（Qt QMessageBoxPrivate::standardButtonForRole
 *         的 X 侧承载，qmessagebox.cpp:910-924）。
 * @details 八角色映射：Accept→Ok / Reject→Cancel / Destructive→Discard /
 *          Help / Apply / Yes / No / Reset；其余角色（ActionRole、
 *          InvalidRole 等）返回 NULL = 无文案可补。文案取
 *          XDialogButtonBox.c g_xdbStandards 的同源同值（Ok="确定"、
 *          Cancel="取消"、Discard="放弃"、Help="帮助"、Apply="应用"、
 *          Yes="是"、No="否"、Reset="重置"）。 */
static const char* xmsg_standardTextForRole(int role)
{
    switch (role) {
    case (int)XMessageBoxButtonRole_AcceptRole:      return "确定";
    case (int)XMessageBoxButtonRole_RejectRole:      return "取消";
    case (int)XMessageBoxButtonRole_DestructiveRole: return "放弃";
    case (int)XMessageBoxButtonRole_HelpRole:        return "帮助";
    case (int)XMessageBoxButtonRole_ApplyRole:       return "应用";
    case (int)XMessageBoxButtonRole_YesRole:         return "是";
    case (int)XMessageBoxButtonRole_NoRole:          return "否";
    case (int)XMessageBoxButtonRole_ResetRole:       return "重置";
    default: return NULL;
    }
}

/** @brief 按钮文本是否为空（对标 Qt `button->text().isEmpty()`）。 */
static bool xmsg_buttonTextEmpty(const XAbstractButton* button)
{
    const XString* text = button ? XAbstractButton_text(button) : NULL;
    return !text || XString_length_base((const XContainer*)text) == 0;
}

/** @brief addButton 共享实现（按钮对象形态与文本形态统一走此路径）。
 * @details 对标 QMessageBox::addButton(QAbstractButton*, role)
 *          （qmessagebox.cpp:892-909）：
 *          ① 空文本按钮先按角色补标准文案（:894-898）；
 *          ② 仍空 → 告警日志（qWarning「Cannot add ... without title」
 *             的 XPrintf 口径）+ **拒加**：不入盒、不登记，且**不清**
 *             m_autoAddOkButton（Qt 的拒加 return 早退于 :906 入盒 /
 *             :907 登记 / :908 autoAddOkButton=false 三步之前）。
 *          拒加时按钮对象存活、所有权仍归调用方（XMessageBox_addButton_2
 *          无条件返回按钮指针的语义基础，Qt :932-938 同）。 */
static void xmsg_addButtonImpl(XMessageBox* self, XAbstractButton* button,
                               int role)
{
    if (!self || !self->m_buttonBox || !button) return;
    if (xmsg_buttonTextEmpty(button)) {
        const char* standardText = xmsg_standardTextForRole(role);
        if (standardText)
            XAbstractButton_setText_2(button, standardText);
        if (xmsg_buttonTextEmpty(button)) {
            XPrintf("[XMessageBox] Cannot add a button without title\n");
            return;
        }
    }
    XDialogButtonBox_addButton(self->m_buttonBox, button, role);
    /* 对标 QMessageBox::addButton：显式加钮清除自动补 Ok 标志
       （qmessagebox.cpp:908）。 */
    self->m_autoAddOkButton = false;
}

void XMessageBox_addButton(XMessageBox* self, XAbstractButton* button,
                           int role)
{
    xmsg_addButtonImpl(self, button, role);
}

XAbstractButton* XMessageBox_addButton_2(XMessageBox* self,
                                         const char* text, int role)
{
    XPushButton* btn;
    if (!self || !self->m_buttonBox || !text) return NULL;
    /* 对标 Qt addButton(QString, role)（qmessagebox.cpp:932-938）：
     * `new QPushButton(text)`（无父）→ 委托第一重载 → **无条件**返回
     * 按钮指针。拒加时按钮对象存活但不在盒中（无父、调用方删除），
     * 不是 NULL。 */
    btn = XPushButton_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    if (!btn) return NULL;
    if (text[0])
        XAbstractButton_setText_2((XAbstractButton*)btn, text);
    xmsg_addButtonImpl(self, (XAbstractButton*)btn, role);
    return (XAbstractButton*)btn;
}

XAbstractButton* XMessageBox_addButton_3(XMessageBox* self, int button)
{
    XAbstractButton* btn;
    if (!self || !self->m_buttonBox) return NULL;
    btn = (XAbstractButton*)XDialogButtonBox_addButton_3(
        self->m_buttonBox, button);
    self->m_autoAddOkButton = false;
    return btn;
}

void XMessageBox_setDefaultButton(XMessageBox* self,
                                  XAbstractButton* button)
{
    if (!self) return;
    /* 对标 QMessageBox::setDefaultButton（qmessagebox.cpp:1176-1184）：
     * `if (!d->buttonBox->buttons().contains(button)) return;` —— 不在
     * 按钮盒全量成员表里的按钮（含 NULL）直接早退，defaultButton 不变、
     * 也不置按钮 default 位/移焦点。F2 已把判据泛化为 xmsg_buttonInBox
     * （含可见段与隐藏段，对标 Qt allButtons），此处直接复用。 */
    if (!xmsg_buttonInBox(self, button)) return;
    xmsg_setDefaultRef(self, button);
    /* 同步按钮 default 标志：对话框 Enter 探测（XDialog keyPress 的
       autoDefault/default 扫描）与消息盒显式默认双通道一致。 */
#if XPUSHBUTTON_ON
    if (button && XClassGetVtable((XObject*)button) ==
                      XPushButton_class_init())
        XPushButton_setDefault((XPushButton*)button, true);
#endif
}

void XMessageBox_setDefaultButton_2(XMessageBox* self, int button)
{
    XAbstractButton* btn;
    if (!self) return;
    btn = (XAbstractButton*)XDialogButtonBox_button(self->m_buttonBox,
                                                    button);
    if (!btn && self->m_buttonBox) {
        btn = XMessageBox_addButton_3(self, button);
    }
    if (btn) XMessageBox_setDefaultButton(self, btn);
}

XAbstractButton* XMessageBox_defaultButton(const XMessageBox* self)
{ return self ? self->m_defaultButton : NULL; }

void XMessageBox_setEscapeButton(XMessageBox* self, XAbstractButton* button)
{
    if (!self) return;
    /* 对标 QMessageBox::setEscapeButton（qmessagebox.cpp:1065-1070）：
     * `if (d->buttonBox->buttons().contains(button)) d->escapeButton = button;`
     * —— 盒外按钮不得被登记为显式转义按钮（否则 Esc 会点击一个本框
     * 不管理的按钮）。NULL 沿袭 X 既有「清显式值」扩展：Qt 无公开清除
     * 入口，而 scope 外 xgui_demo_apitest_dialogs.c:1112 依赖 setEscape
     * Button(NULL) 后 Esc 重探测；本 lane 只补盒外按钮的成员闸。 */
    if (button && !xmsg_buttonInBox(self, button)) return;
    xmsg_setEscapeRef(self, button);
}

void XMessageBox_setEscapeButton_2(XMessageBox* self, int button)
{
    XAbstractButton* btn;
    if (!self) return;
    btn = (XAbstractButton*)XDialogButtonBox_button(self->m_buttonBox,
                                                    button);
    if (!btn && self->m_buttonBox) {
        XDialogButtonBox_addButton_3(self->m_buttonBox, button);
        btn = (XAbstractButton*)XDialogButtonBox_button(self->m_buttonBox,
                                                        button);
    }
    if (btn) xmsg_setEscapeRef(self, btn);
}

XAbstractButton* XMessageBox_escapeButton(const XMessageBox* self)
{ return self ? self->m_escapeButton : NULL; }

XVector* XMessageBox_buttons(const XMessageBox* self)
{
    const XVector* src;
    XVector* out;
    size_t i;
    size_t n;
    if (!self || !self->m_buttonBox) return NULL;
    src = XDialogButtonBox_buttons(self->m_buttonBox);
    if (!src) return NULL;
    n = XVector_size_base((const XContainer*)src);
    out = XVector_Create(XAbstractButton*);
    if (!out) return NULL;
    for (i = 0; i < n; ++i) {
        XAbstractButton* b = XVector_At_Base(src, (int64_t)i,
                                             XAbstractButton*);
        XVector_push_back_1_base(out, &b);
    }
    return out;
}

int XMessageBox_standardButton(const XMessageBox* self,
                               XAbstractButton* button)
{
    /* 对标 Qt QMessageBox::standardButton：标准值登记在按钮盒的
     * m_buttons/m_standards 平行表里，直接委托反查（自定义按钮返回
     * NoButton）。此前走自持 m_standards 向量——该向量 init 创建后
     * 从未写入，恒为空，任何按钮都反查成 NoButton。 */
    if (!self || !self->m_buttonBox)
        return (int)XDialogButtonBoxStandard_NoButton;
    return (int)XDialogButtonBox_standardButton(self->m_buttonBox, button);
}

void XMessageBox_setOptions(XMessageBox* self, XMessageBoxOptions options)
{
    if (self) self->m_options = options;
}

XMessageBoxOptions XMessageBox_options(const XMessageBox* self)
{ return self ? self->m_options : 0; }

bool XMessageBox_testOption(const XMessageBox* self, XMessageBoxOption option)
{
    return self ? ((self->m_options & (int)option) != 0) : false;
}

void XMessageBox_setOption(XMessageBox* self, XMessageBoxOption option,
                           bool on)
{
    if (!self) return;
    if (on) self->m_options |= (int)option;
    else self->m_options &= ~(int)option;
}

void* XMessageBox_buttonClicked_signal(XMessageBox* self,
                                       XAbstractButton* button)
{
    (void)self; (void)button;
    return (void*)(size_t)XMessageBox_buttonClicked_signal;
}

/* ==================== 复选框 / 图标位图 / 文本呈现 ==================== */

#if XCHECKBOX_ON
void XMessageBox_setCheckBox(XMessageBox* self, XCheckBox* checkBox)
{
    if (!self || self->m_checkBox == checkBox) return;
    if (self->m_checkBox) {
        /* 旧框归属门（对标 qmessagebox.cpp:1213-1220）：一律 hide +
         * 摘出展示；仅当旧框 parentWidget()==this（此前被收编）才
         * setParent(NULL)+deleteLater 延迟释放。parent 在外的旧框
         * （外部曾换父收回所有权）归外部所有——旧口径无条件立即
         * XClassDelete 会把外部指针打成悬空。X 复选框为手工几何不入
         * 布局（xmsg_setupCheckBox 直接 setGeometry），Qt 的
         * layout()->removeWidget 无对应动作，故仅 hide。 */
        XCheckBox* old = self->m_checkBox;
        XWidget_hide((XWidget*)old);
        if (XWidget_parentWidget((XWidget*)old) == (XWidget*)self) {
            XWidget_setParent_2((XWidget*)old, NULL);
            XObject_deleteLater((XObject*)old);
        }
        self->m_checkBox = NULL;
    }
    self->m_checkBox = checkBox;
    if (self->m_checkBox) {
        /* 收编：改为消息框子控件并显示在文本与按钮盒之间。 */
        XWidget_setParent_2((XWidget*)self->m_checkBox, (XWidget*)self);
        XWidget_show((XWidget*)self->m_checkBox);
        xmsg_setupCheckBox(self);
    }
}

XCheckBox* XMessageBox_checkBox(const XMessageBox* self)
{ return self ? self->m_checkBox : NULL; }
#endif /* XCHECKBOX_ON */

void XMessageBox_setIconPixmap(XMessageBox* self, const XImage* pixmap)
{
    if (!self) return;
    if (!pixmap) {
        if (self->m_iconPixmap) {
            XClassDelete((XClass*)self->m_iconPixmap);
            self->m_iconPixmap = NULL;
        }
        /* 对标 Qt setIconPixmap(QPixmap())（qmessagebox.cpp:1423-1429）：
         * iconLabel->setPixmap(空位图) 清空图标后**无条件**
         * `d->icon = NoIcon`——即便此前没有自定义位图、只有 setIcon 的
         * 分级图标，清除调用同样把 icon() 归 NoIcon、标准图标不再绘制。
         * 旧实现只在确有位图时清位图、且不清分级 ⇒ icon() 回读旧分级，
         * 图标区继续画标准图标。 */
        self->m_icon = (int)XMessageBoxIcon_NoIcon;
        /* 图标列消失 ⇒ 文本回填让位（对标 Qt setupLayout 布局刷新）。 */
        xmsg_setupText(self);
        XWidget_update((XWidget*)self);
        return;
    }
    if (!self->m_iconPixmap) {
        self->m_iconPixmap = XImage_create();
        if (!self->m_iconPixmap) return;
    }
    XClassCopy(self->m_iconPixmap, (const XClass*)pixmap);
    /* 对标 Qt setPixmap：设置后 icon() 回读为 NoIcon
       （qmessagebox.cpp:1423-1429 口径），图标列布局按位图让位。 */
    self->m_icon = (int)XMessageBoxIcon_NoIcon;
    xmsg_setupText(self);
    XWidget_update((XWidget*)self);
}

const XImage* XMessageBox_iconPixmap(const XMessageBox* self)
{ return self ? self->m_iconPixmap : NULL; }

void XMessageBox_setTextFormat(XMessageBox* self, XLabelTextFormat format)
{
    if (!self || !self->m_textLabel) return;
    XLabel_setTextFormat(self->m_textLabel, format);
}

XLabelTextFormat XMessageBox_textFormat(const XMessageBox* self)
{
    if (!self || !self->m_textLabel) return XLabelTextFormat_AutoText;
    return XLabel_textFormat(self->m_textLabel);
}

void XMessageBox_setTextInteractionFlags(XMessageBox* self,
                                         XLabelTextInteractionFlags flags)
{
    if (!self || !self->m_textLabel) return;
    XLabel_setTextInteractionFlags(self->m_textLabel, flags);
}

XLabelTextInteractionFlags XMessageBox_textInteractionFlags(
    const XMessageBox* self)
{
    if (!self || !self->m_textLabel) return 0;
    return XLabel_textInteractionFlags(self->m_textLabel);
}

/* ==================== 按钮角色 / 移除 / 文本 ==================== */

XMessageBoxButtonRole XMessageBox_buttonRole(const XMessageBox* self,
                                             XAbstractButton* button)
{
    if (!self || !self->m_buttonBox || !button)
        return XMessageBoxButtonRole_InvalidRole;
    return (XMessageBoxButtonRole)XDialogButtonBox_buttonRole(
        self->m_buttonBox, button);
}

void XMessageBox_removeButton(XMessageBox* self, XAbstractButton* button)
{
    if (!self || !self->m_buttonBox || !button) return;
    XDialogButtonBox_removeButton(self->m_buttonBox, button);
    if (self->m_defaultButton == button) self->m_defaultButton = NULL;
    if (self->m_escapeButton == button) self->m_escapeButton = NULL;
    if (self->m_clicked == button) xmsg_setClickedButton(self, NULL);
#if XPLAINTEXTEDIT_ON
    if (self->m_detailsButton == button) self->m_detailsButton = NULL;
#endif
    xmsg_setupButtonBox(self);
}

/** @brief 按标准按钮值取按钮盒中对应按钮（内部工具）。 */
static XAbstractButton* xmsg_standardButtonAt(XMessageBox* self, int button)
{
    if (!self || !self->m_buttonBox) return NULL;
    return (XAbstractButton*)XDialogButtonBox_button(
        self->m_buttonBox, (XDialogButtonBoxStandardButton)button);
}

XString* XMessageBox_buttonText(const XMessageBox* self, int button)
{
    XString* out;
    const XString* text;
    XAbstractButton* btn = xmsg_standardButtonAt((XMessageBox*)self, button);
    out = XString_create();
    if (!out) return NULL;
    text = btn ? XAbstractButton_text(btn) : NULL;
    if (text) XString_assign(out, text);
    else XString_assign_utf8(out, "");
    return out;
}

void XMessageBox_setButtonText(XMessageBox* self, int button,
                               const XString* text)
{
    XAbstractButton* btn = xmsg_standardButtonAt(self, button);
    if (!btn) return;
    if (text) XAbstractButton_setText(btn, text);
    else XAbstractButton_setText_2(btn, "");
}

void XMessageBox_setButtonText_2(XMessageBox* self, int button,
                                 const char* utf8)
{
    XAbstractButton* btn = xmsg_standardButtonAt(self, button);
    if (!btn) return;
    XAbstractButton_setText_2(btn, utf8 ? utf8 : "");
}

/* ==================== 静态便捷 ==================== */

void XMessageBox_aboutQt(XWidget* parent, const XString* title)
{
    /* 对标 QMessageBox::aboutQt：弹出模态 About Qt 消息盒（Ok 单按
       钮、Information 图标）。Qt 原文含 Qt 版本号与官网链接；XGui 无
       Qt 运行时信息，以固定文档化文案等价呈现（对标 about 呈现形态：
       分级图标 + 正文 + Ok）。 */
    XString* boxTitle = XString_create_utf8(
        (title && XString_toUtf8(title) && XString_toUtf8(title)[0])
            ? XString_toUtf8(title) : "About Qt");
    if (!boxTitle) return;
    {
        const char* utf8 = XString_toUtf8(boxTitle);
        XMessageBox_about(parent, utf8 ? utf8 : "About Qt",
                          "<h3>About Qt</h3>\n"
                          "XGui 对标 Qt 6.8 QMessageBox 的等效实现。"
                          "Qt 为跨平台应用框架，更多信息参见 "
                          "qt.io。本对话框用于演示 aboutQt 便捷入口。");
    }
    XClassDelete((XClass*)boxTitle);
}

XIcon* XMessageBox_standardIcon(int icon)
{
    XStyle* style;
    int sp;
    switch (icon) {
    case XMessageBoxIcon_Information:
        sp = XStyleSP_MessageBoxInformation; break;
    case XMessageBoxIcon_Warning:
        sp = XStyleSP_MessageBoxWarning; break;
    case XMessageBoxIcon_Critical:
        sp = XStyleSP_MessageBoxCritical; break;
    case XMessageBoxIcon_Question:
        sp = XStyleSP_MessageBoxQuestion; break;
    default:
        return NULL;
    }
    style = XApplication_style();
    if (!style) return NULL;
    return XStyle_standardIcon_base(style, sp, NULL, NULL);
}

#endif /* XWIDGET_ON && XDIALOGBUTTONBOX_ON && XPUSHBUTTON_ON && XLABEL_ON && XMESSAGEBOX_ON */

#endif /* XGUI_ON */
