/**
 * @file       XMessageBoxAlignTest.c
 * @brief      XMessageBox × Qt 6.8 QMessageBox 对齐契约测试。
 * @details    对齐依据：/opt/Qt/6.8.3/gcc_64/include/QtWidgets/qmessagebox.h
 *             与 Qt 6.8 源码 src/widgets/dialogs/qmessagebox.cpp（jsdelivr
 *             v6.8.0 原文），关键行为用本机 Qt 6.8.0（QT_QPA_PLATFORM=
 *             offscreen）探针实测：
 *             - 构造默认：icon=NoIcon(0)、standardButtons=NoButton(0)、
 *               text/informativeText 空；QMessageBoxPrivate::init 末尾
 *               q->setModal(true) ⇒ isModal=1、windowModality=2（M0/M1）；
 *             - defaultButton()/escapeButton() 只反映**显式**设置，未设
 *               返回 NULL（M2：setStandardButtons(Ok|Cancel) 后仍 NULL）；
 *             - 标准按钮位值与 QDialogButtonBox 一致（Ok=0x400、
 *               Cancel=0x400000），clickedButton 的 result 为标准位值
 *               （qmessagebox.cpp:448-469 execReturnCode）；
 *             - Esc 无修饰 → 点击探测转义按钮并 done(位值)；Esc+Shift 不
 *               匹配 QKeySequence::Cancel，不点击、事件不接受、窗口留存
 *               （W0/W1，qmessagebox.cpp:1564-1577）；
 *             - 无转义按钮时 closeEvent 被 ignore（qmessagebox.cpp:1513-
 *               1525）；有转义按钮时关闭等价点击转义按钮并回填 result；
 *             - setCheckBox 换框旧框归属（qmessagebox.cpp:1206-1228）：
 *               旧框一律 hide+摘布局，仅 parentWidget()==this 时
 *               setParent(nullptr)+deleteLater（⑨）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XDIALOG_ON && XMESSAGEBOX_ON && \
    XDIALOGBUTTONBOX_ON && XPUSHBUTTON_ON && XLABEL_ON

#include "XMessageBox.h"
#include "XDialogButtonBox.h"
#include "XAbstractButton.h"
#include "XPushButton.h"
#include "XWidget.h"
#include "XObject.h"
#include "XObject_Protected.h"
#include "XEvent.h"
#include "XVarList.h"
#include "XClass.h"
#include "XVector.h"         /* L6362：buttons() 计数。 */
#include "XImage.h"          /* ⑦b setIconPixmap(NULL) 图标像素锁。 */
#include "XWindowEvent.h"    /* ⑦b XPaintEvent_init（直接派发 PAINT）。 */
#include "XWidget_Protected.h" /* ⑦b XWidget_paintEvent_base（离屏直画）。 */
#if XCHECKBOX_ON
#include "XCheckBox.h"        /* ⑨ setCheckBox 换框归属。 */
#include "XCoreApplication.h" /* ⑨ 延迟删除拍（sendPostedEvents）。 */
#endif

/** @brief 消息框按钮点击计数（用例间复位）。 */
static int g_xmsgClicks;
/** @brief 按钮析构计数（用例间复位；钉「旧标准按钮同步销毁」）。 */
static int g_xmsgDestroyed;

static void xmsgClickedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_xmsgClicks;
}

static void xmsgDestroyedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_xmsgDestroyed;
}

/** @brief 向控件直发一次键盘事件。 */
static void xmsgKey(XWidget* target, int key, XKeyboardModifiers mods)
{
    XKeyEvent kev;
    XKeyEvent_init(&kev, XEVENT_TYPE_KEY_PRESS, key, mods);
    XObject_event_base((XObject*)target, (XEvent*)&kev);
}

/** @brief 空串安全转换：本库 XString_toUtf8 对空串返回 NULL。 */
static const char* xmsgCStr(const char* s)
{
    return s ? s : "";
}

/** @brief 按钮文本是否为空（NULL 安全；L6362 拒加判据同款）。 */
static bool xmsgBtnTextEmpty(const XAbstractButton* btn)
{
    const XString* text = btn ? XAbstractButton_text(btn) : NULL;
    return !text || XString_length_base((const XContainer*)text) == 0;
}

/** @brief 两张等尺寸抓图在 [x0,x1)×[y0,y1) 区间的差异像素数
 *         （同 XToolBoxIconAlignTest 的 regionDiff 口径；尺寸不等返回 -1）。 */
static int xmsgRegionDiff(const XImage* a, const XImage* b,
                          int x0, int y0, int x1, int y1)
{
    int diff = 0;
    int x;
    int y;
    int w;
    int h;
    if (!a || !b) return -1;
    w = XImage_width(a);
    h = XImage_height(a);
    if (w != XImage_width(b) || h != XImage_height(b)) return -1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    for (y = y0; y < y1; ++y) {
        for (x = x0; x < x1; ++x) {
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++diff;
        }
    }
    return diff;
}

/** @brief 把消息框整幅画到新建 ARGB32 画布（离屏重定向 + 直接派发
 *         PAINT，同 XCalendarWidgetAlignTest 的 xq_cal_paintInto 口径）。
 *  @details qt-align 宿主无平台窗口：XWidget_grab 对顶层窗可能先命中
 *           「未上屏的后备存储」而拿到空白/陈旧图；直接派发保证像素只
 *           反映本次绘制（子控件不参与，本用例只关心对话框自身画的图标）。
 *  @return 新画布；失败返回 NULL（调用方 XClassDelete 释放）。 */
static XImage* xmsgPaintInto(const XMessageBox* box)
{
    XWidget* w = (XWidget*)box;
    XImage* image;
    XImage* savedTarget;
    XPoint savedOrigin;
    XRect full;
    XRegion region;
    XPaintEvent pe;
    int width;
    int height;
    if (!box) return NULL;
    width = XWidget_width(w);
    height = XWidget_height(w);
    if (width <= 0 || height <= 0) return NULL;
    image = XImage_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!image) return NULL;
    if (!XImage_reinit_ex(image, width, height,
                          XImageFormat_ARGB32_Premultiplied)) {
        XClassDelete((XClass*)image);
        return NULL;
    }
    XImage_fillRect(image, NULL, 0x00000000u);
    XRect_init(&full, 0, 0, width, height);
    XRegion_init(&region);
    XRegion_addRect(&region, &full);
    XPaintEvent_init(&pe, XEVENT_TYPE_PAINT, &region);
    savedTarget = w->m_offscreenTarget;
    savedOrigin = w->m_offscreenOrigin;
    w->m_offscreenTarget = image;
    w->m_offscreenOrigin.x = 0;
    w->m_offscreenOrigin.y = 0;
    XWidget_paintEvent_base(w, (XEvent*)&pe);
    w->m_offscreenTarget = savedTarget;
    w->m_offscreenOrigin = savedOrigin;
    XClassDeinit((XClass*)&pe);
    XRegion_deinit(&region);
    return image;
}

/* ==================== ① 构造默认值（M0/M1） ==================== */

XQ_TEST(XMessageBox, constructorDefaults)
{
    XMessageBox* box = XMessageBox_create(NULL, 0);
    XQ_REQUIRE(box != NULL);

    /* qmessagebox.cpp:281 `q->setModal(true)`：构造即应用模态。 */
    XQ_CHECK(XDialog_isModal(&box->m_base));
    XQ_EQ_I64(XWidget_windowModality((XWidget*)box),
              XWindowModality_ApplicationModal);
    /* 属性默认：NoIcon / NoButton / 空文本。 */
    XQ_EQ_I64(XMessageBox_icon(box), XMessageBoxIcon_NoIcon);
    XQ_EQ_I64(XMessageBox_standardButtons(box), 0);
    XQ_EQ_STR(xmsgCStr(XMessageBox_text(box)), "");
    XQ_EQ_STR(xmsgCStr(XMessageBox_informativeText(box)), "");
    /* 显式默认/转义按钮未设时均为 NULL（M2）。 */
    XQ_CHECK(XMessageBox_defaultButton(box) == NULL);
    XQ_CHECK(XMessageBox_escapeButton(box) == NULL);
    XQ_CHECK(XMessageBox_clickedButton(box) == NULL);

    /* setText/setIcon 往返。 */
    XMessageBox_setText(box, "保存失败");
    XMessageBox_setIcon(box, XMessageBoxIcon_Warning);
    XQ_EQ_STR(XMessageBox_text(box), "保存失败");
    XQ_EQ_I64(XMessageBox_icon(box), XMessageBoxIcon_Warning);

    XClassDelete(box);
}

/* ==================== ② 标准按钮 / 角色 / 点击结果位值 ==================== */

XQ_TEST(XMessageBox, standardButtonsAndRole)
{
    XMessageBox* box = XMessageBox_create(NULL, 0);
    XAbstractButton* ok;
    XAbstractButton* cancel;
    XQ_REQUIRE(box != NULL);

    XMessageBox_setStandardButtons(
        box, (int)(XDialogButtonBoxStandard_Ok |
                   XDialogButtonBoxStandard_Cancel));
    XQ_EQ_I64(XMessageBox_standardButtons(box),
              (XDialogButtonBoxStandard_Ok | XDialogButtonBoxStandard_Cancel));

    ok = XMessageBox_button(box, XDialogButtonBoxStandard_Ok);
    cancel = XMessageBox_button(box, XDialogButtonBoxStandard_Cancel);
    XQ_CHECK(ok != NULL);
    XQ_CHECK(cancel != NULL);
    XQ_CHECK(ok != cancel);
    if (ok) {
        /* qmessagebox.h:71-83 按钮角色与 QDialogButtonBox 数值一致。 */
        XQ_EQ_I64(XMessageBox_standardButton(box, ok),
                  XDialogButtonBoxStandard_Ok);
        XQ_EQ_I64(XMessageBox_buttonRole(box, ok),
                  XMessageBoxButtonRole_AcceptRole);
    }
    if (cancel) {
        XQ_EQ_I64(XMessageBox_standardButton(box, cancel),
                  XDialogButtonBoxStandard_Cancel);
        XQ_EQ_I64(XMessageBox_buttonRole(box, cancel),
                  XMessageBoxButtonRole_RejectRole);
    }

    /* 点击 Ok：clickedButton 记录、result 为标准按钮位值
     * （qmessagebox.cpp:448-469）。 */
    g_xmsgClicks = 0;
    XWidget_show((XWidget*)box);
    if (ok) {
        XObject_connect((XObject*)ok,
                          XSignal(XAbstractButton_clicked_signal),
                          (XObject*)box, xmsgClickedSlot,
                          XConnectionType_Direct);
        XAbstractButton_click(ok);
        XQ_EQ_I64(g_xmsgClicks, 1);
        XQ_CHECK(XMessageBox_clickedButton(box) == ok);
        XQ_EQ_I64(XDialog_result(&box->m_base),
                  XDialogButtonBoxStandard_Ok);
        XQ_CHECK(!XWidget_isVisible((XWidget*)box));
    }

    XClassDelete(box);
}

/* ==================== ②b setStandardButtons 清除失配的 default/escape ==================== */

/**
 * 对齐依据（Qt 6.8.3 qmessagebox.cpp:985-996 原文）：
 *   d->buttonBox->setStandardButtons(QDialogButtonBox::StandardButtons(...));
 *   QList<QAbstractButton *> buttonList = d->buttonBox->buttons();
 *   if (!buttonList.contains(d->escapeButton))
 *       d->escapeButton = nullptr;
 *   if (!buttonList.contains(d->defaultButton))
 *       d->defaultButton = nullptr;
 * 且 QDialogButtonBox::setStandardButtons 先把旧标准按钮 qDeleteAll 再重建
 * （qdialogbuttonbox.cpp:820-830）⇒ 旧标准按钮指针必然不在新成员表，
 * 显式 default/escape 随之置空。X 旧实现只转发 + 清 autoAddOkButton，
 * 保留旧指针 ⇒ Enter 点击已摘除的旧 default、Esc 点击已摘除的旧 Cancel。
 * 用例分两段：① Enter 不再点旧 default；② Esc 重新探测新的唯一按钮。
 *
 * 〔2026-12-10 门禁修复〕原用例在 setStandardButtons **之后**才给旧按钮
 * 挂 clicked 槽，并断言 newOk != oldOk。批量修复已把按钮盒的旧标准按钮
 * 改成同步释放（XDialogButtonBox.c:1656，对齐 Qt qDeleteAll）⇒ 此时旧按钮
 * 已是悬空指针，再 connect 就是 UAF（本用例 +792 字节泄漏的根因）；而
 * newOk != oldOk 依赖分配器是否复用刚释放的地址（本机实测 LIFO 复用：
 * 新 Ok 与旧 Ok 同为 0x...4f30），并非 Qt 契约。改为在**销毁前**挂 clicked
 * 与 destroyed 槽：析构计数断言严格强于「指针不同」（证明旧对象真的当拍
 * 销毁），clicked 连接随析构自动摘除（不会点已死按钮），也不再泄漏。
 */
XQ_TEST(XMessageBox, setStandardButtonsClearsStaleDefaultEscape)
{
    XMessageBox* box = XMessageBox_create(NULL, 0);
    XAbstractButton* oldOk;
    XAbstractButton* oldCancel;
    XAbstractButton* newOk;
    XMessageBox* box2;
    XAbstractButton* ok2;
    XAbstractButton* cancel2;
    XQ_REQUIRE(box != NULL);

    XMessageBox_setStandardButtons(
        box, (int)(XDialogButtonBoxStandard_Ok |
                   XDialogButtonBoxStandard_Cancel));
    oldOk = XMessageBox_button(box, XDialogButtonBoxStandard_Ok);
    oldCancel = XMessageBox_button(box, XDialogButtonBoxStandard_Cancel);
    XQ_REQUIRE(oldOk != NULL && oldCancel != NULL);
    XMessageBox_setDefaultButton(box, oldOk);
    XMessageBox_setEscapeButton(box, oldCancel);
    XQ_CHECK(XMessageBox_defaultButton(box) == oldOk);
    XQ_CHECK(XMessageBox_escapeButton(box) == oldCancel);

    /* 先挂槽（旧按钮尚存活）：clicked 用于验「Enter 不点已摘除的按钮」，
     * destroyed 用于验「旧按钮同步析构」——两者都随析构自动摘除。 */
    g_xmsgClicks = 0;
    g_xmsgDestroyed = 0;
    XObject_connect((XObject*)oldOk, XSignal(XAbstractButton_clicked_signal),
                    (XObject*)box, xmsgClickedSlot, XConnectionType_Direct);
    XObject_connect((XObject*)oldCancel,
                    XSignal(XAbstractButton_clicked_signal),
                    (XObject*)box, xmsgClickedSlot, XConnectionType_Direct);
    XObject_connect((XObject*)oldOk, XSignal(XObject_destroyed_signal),
                    (XObject*)box, xmsgDestroyedSlot, XConnectionType_Direct);
    XObject_connect((XObject*)oldCancel, XSignal(XObject_destroyed_signal),
                    (XObject*)box, xmsgDestroyedSlot, XConnectionType_Direct);

    /* 重设标准按钮：旧 Ok/Cancel 同步摘除销毁、按新掩码重建。
     * Qt :989-994：不在新成员表的 default/escape 必须置空。 */
    XMessageBox_setStandardButtons(box, (int)XDialogButtonBoxStandard_Ok);
    newOk = XMessageBox_button(box, XDialogButtonBoxStandard_Ok);
    XQ_REQUIRE(newOk != NULL);
    XQ_EQ_I64(g_xmsgDestroyed, 2);
    XQ_CHECK(XMessageBox_button(box, XDialogButtonBoxStandard_Cancel) == NULL);
    XQ_CHECK_MSG(XMessageBox_defaultButton(box) == NULL,
                 "旧 default 已析构 -> 必须置空（qmessagebox.cpp:993-994）");
    XQ_CHECK_MSG(XMessageBox_escapeButton(box) == NULL,
                 "旧 escape 已析构 -> 必须置空（qmessagebox.cpp:991-992）");

    /* ① Enter 不得再点击已摘除的旧 default（旧实现 m_defaultButton 仍
     * 指向 oldOk，Enter 直达 oldOk->click）；destroyed 已把 clicked 连接
     * 摘除，任何点击都不会落到旧对象上。 */
    g_xmsgClicks = 0;
    xmsgKey((XWidget*)box, (int)XKey_Return, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(g_xmsgClicks, 0);
    XClassDelete(box);

    /* ② Esc 必须重新探测（新 Ok 成为唯一按钮）而不是点击旧 Cancel。 */
    box2 = XMessageBox_create(NULL, 0);
    XQ_REQUIRE(box2 != NULL);
    XMessageBox_setStandardButtons(
        box2, (int)(XDialogButtonBoxStandard_Ok |
                    XDialogButtonBoxStandard_Cancel));
    ok2 = XMessageBox_button(box2, XDialogButtonBoxStandard_Ok);
    cancel2 = XMessageBox_button(box2, XDialogButtonBoxStandard_Cancel);
    XQ_REQUIRE(ok2 != NULL && cancel2 != NULL);
    XMessageBox_setEscapeButton(box2, cancel2);
    /* 同样先挂槽，避免给已释放的 cancel2 connect（原用例的泄漏源）。 */
    g_xmsgClicks = 0;
    XObject_connect((XObject*)cancel2,
                    XSignal(XAbstractButton_clicked_signal),
                    (XObject*)box2, xmsgClickedSlot, XConnectionType_Direct);
    XMessageBox_setStandardButtons(box2, (int)XDialogButtonBoxStandard_Ok);
    XQ_CHECK_MSG(XMessageBox_escapeButton(box2) == NULL,
                 "旧 escape 已析构 -> 必须置空（qmessagebox.cpp:991-992）");
    g_xmsgClicks = 0;
    xmsgKey((XWidget*)box2, (int)XKey_Escape, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(g_xmsgClicks, 0);
    XQ_CHECK_MSG(XDialog_result(&box2->m_base) ==
                     (int)XDialogButtonBoxStandard_Ok,
                 "Esc 必须点击重新探测出的新 Ok（旧实现点击已摘除的旧 Cancel）");
    XQ_CHECK(XMessageBox_clickedButton(box2) != cancel2);
    XClassDelete(box2);
}

/* ==================== ②c default/escape 盒外按钮成员闸 ==================== */

/**
 * 对齐依据（Qt 6.8.3 qmessagebox.cpp:1176-1184 原文）：
 *   void QMessageBox::setDefaultButton(QPushButton *button)
 *   {
 *       Q_D(QMessageBox);
 *       if (!d->buttonBox->buttons().contains(button))
 *           return;
 *       d->defaultButton = button;
 *       button->setDefault(true);
 *       button->setFocus();
 *   }
 * 盒外按钮（另造一颗、从未 addButton 的独立按钮）不得改变 defaultButton，
 * 也不得被置 default 位。X 旧实现无条件记录并置位 -> 两条断言均杀旧。
 */
XQ_TEST(XMessageBox, setDefaultButtonIgnoresButtonOutsideBox)
{
    XMessageBox* box = XMessageBox_create(NULL, 0);
    XAbstractButton* outside;
    XAbstractButton* inside;
    XQ_REQUIRE(box != NULL);

    XMessageBox_setStandardButtons(box, (int)XDialogButtonBoxStandard_Ok);
    inside = XMessageBox_button(box, XDialogButtonBoxStandard_Ok);
    XQ_REQUIRE(inside != NULL);

    outside = (XAbstractButton*)XPushButton_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(outside != NULL);
    XAbstractButton_setText_2(outside, "盒外按钮");
    XQ_CHECK(XMessageBox_standardButton(box, outside) ==
             (int)XDialogButtonBoxStandard_NoButton); /* 前置：确非成员 */

    XMessageBox_setDefaultButton(box, outside);
    XQ_CHECK_MSG(XMessageBox_defaultButton(box) == NULL,
                 "盒外按钮不得改变 defaultButton（qmessagebox.cpp:1179-1180）");
#if XPUSHBUTTON_ON
    XQ_CHECK_MSG(!XPushButton_isDefault((XPushButton*)outside),
                 "盒外按钮不得被置 default 位（qmessagebox.cpp:1182）");
#endif

    /* 阳性对照：盒内按钮照旧生效（闸不能把正常路径也拦掉）。 */
    XMessageBox_setDefaultButton(box, inside);
    XQ_CHECK(XMessageBox_defaultButton(box) == inside);

    XClassDelete(outside);
    XClassDelete(box);
}

/**
 * 对齐依据（Qt 6.8.3 qmessagebox.cpp:1065-1070 原文）：
 *   void QMessageBox::setEscapeButton(QAbstractButton *button)
 *   {
 *       Q_D(QMessageBox);
 *       if (d->buttonBox->buttons().contains(button))
 *           d->escapeButton = button;
 *   }
 * 盒外按钮不得被登记为显式转义按钮（否则 Esc 会点击一个本框不管理的
 * 按钮）。X 旧实现无条件记录 -> 首条断言杀旧；NULL 的清值扩展不变。
 */
XQ_TEST(XMessageBox, setEscapeButtonIgnoresButtonOutsideBox)
{
    XMessageBox* box = XMessageBox_create(NULL, 0);
    XAbstractButton* outside;
    XAbstractButton* inside;
    XQ_REQUIRE(box != NULL);

    XMessageBox_setStandardButtons(
        box, (int)(XDialogButtonBoxStandard_Ok |
                   XDialogButtonBoxStandard_Cancel));
    inside = XMessageBox_button(box, XDialogButtonBoxStandard_Cancel);
    XQ_REQUIRE(inside != NULL);

    outside = (XAbstractButton*)XPushButton_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(outside != NULL);
    XAbstractButton_setText_2(outside, "盒外转义");
    XQ_CHECK(XMessageBox_standardButton(box, outside) ==
             (int)XDialogButtonBoxStandard_NoButton); /* 前置：确非成员 */

    XMessageBox_setEscapeButton(box, outside);
    XQ_CHECK_MSG(XMessageBox_escapeButton(box) == NULL,
                 "盒外按钮不得登记为 escapeButton（qmessagebox.cpp:1068-1069）");

    /* 阳性对照：盒内按钮照旧生效。 */
    XMessageBox_setEscapeButton(box, inside);
    XQ_CHECK(XMessageBox_escapeButton(box) == inside);

    /* X 既有 NULL 清值扩展保持（scope 外 apitest 依赖）：不得被成员闸误杀。 */
    XMessageBox_setEscapeButton(box, NULL);
    XQ_CHECK(XMessageBox_escapeButton(box) == NULL);

    XClassDelete(outside);
    XClassDelete(box);
}

/* ==================== ③ Esc 修饰键门（W0/W1） ==================== */

XQ_TEST(XMessageBox, escapeKeyModifiers)
{
    XMessageBox* box = XMessageBox_create(NULL, 0);
    XQ_REQUIRE(box != NULL);
    XMessageBox_setStandardButtons(
        box, (int)(XDialogButtonBoxStandard_Ok |
                   XDialogButtonBoxStandard_Cancel));
    XWidget_show((XWidget*)box);
    g_xmsgClicks = 0;
    XObject_connect((XObject*)box, XSignal(XMessageBox_buttonClicked_signal),
                      (XObject*)box, xmsgClickedSlot,
                      XConnectionType_Direct);

    /* 实测 W0：Esc+Shift 不匹配 Cancel 快捷键 → 不点击、不关窗。 */
    xmsgKey((XWidget*)box, (int)XKey_Escape,
            XKeyboardModifier_ShiftModifier);
    XQ_EQ_I64(g_xmsgClicks, 0);
    XQ_CHECK(XWidget_isVisible((XWidget*)box));
    XQ_EQ_I64(XDialog_result(&box->m_base), 0);

    /* 实测 W1：无修饰 Esc 点击探测转义按钮（Cancel）并 done(位值)。 */
    xmsgKey((XWidget*)box, (int)XKey_Escape, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(g_xmsgClicks, 1);
    XQ_CHECK(!XWidget_isVisible((XWidget*)box));
    XQ_EQ_I64(XDialog_result(&box->m_base),
              XDialogButtonBoxStandard_Cancel);

    XClassDelete(box);
}

/* ==================== ④ 关闭事件：无转义按钮时 ignore ==================== */

XQ_TEST(XMessageBox, closeEventNeedsEscapeButton)
{
    XMessageBox* bare = XMessageBox_create(NULL, 0);
    XMessageBox* withOk = XMessageBox_create(NULL, 0);
    XQ_REQUIRE(bare != NULL);
    XQ_REQUIRE(withOk != NULL);

    /* 构造两个「无转义按钮」形态：Ok+Yes 都不是 Cancel/RejectRole/
     * NoRole，且按钮数不为 1 ⇒ detectEscapeButton 探测失败
     * （qmessagebox.cpp:1084-1136）⇒ closeEvent ignore、窗口留存
     * （qmessagebox.cpp:1513-1520）。
     * 注：不能用「零按钮」——autoAddOkButton 会在 show 时自动补 Ok
     * （qmessagebox.cpp:1663-1664，本库 VXMessageBox_showEvent 同口径）。 */
    XMessageBox_setStandardButtons(
        bare, (int)(XDialogButtonBoxStandard_Ok |
                    XDialogButtonBoxStandard_Yes));
    XWidget_show((XWidget*)bare);
    XQ_CHECK(!XWidget_close((XWidget*)bare));
    XQ_CHECK(XWidget_isVisible((XWidget*)bare));

    /* Ok 单按钮 ⇒ 转义按钮即该按钮 ⇒ 关闭等价点击并回填 result。 */
    XMessageBox_setStandardButtons(withOk,
                                   (int)XDialogButtonBoxStandard_Ok);
    XWidget_show((XWidget*)withOk);
    (void)XWidget_close((XWidget*)withOk);
    XQ_CHECK(XMessageBox_clickedButton(withOk) != NULL);
    XQ_EQ_I64(XDialog_result(&withOk->m_base),
              XDialogButtonBoxStandard_Ok);

    XClassDelete(bare);
    XClassDelete(withOk);
}

/* ==================== ⑤ 父子所有权 ==================== */

XQ_TEST(XMessageBox, parentOwnership)
{
    XWidget* parent = XWidget_create(NULL, 0);
    XMessageBox* box;
    XQ_REQUIRE(parent != NULL);
    box = XMessageBox_create(parent, 0);
    XQ_REQUIRE(box != NULL);

    XQ_CHECK(XWidget_parentWidget((XWidget*)box) == parent);
    /* 内部文本标签/按钮盒是对话框子对象，所有权随对话框。 */
    XQ_CHECK(box->m_textLabel != NULL);
    XQ_CHECK(XWidget_parentWidget((XWidget*)box->m_textLabel) ==
             (XWidget*)box);

    XClassDelete(box);
    /* 父控件仍可用（对话框删除不反噬父）。 */
    XQ_CHECK(XWidget_parentWidget(parent) == NULL);
    XClassDelete(parent);
}

/* ==================== ⑤b setWindowModality 覆写（Qt 三步） ==================== */

/**
 * 对齐依据（Qt 6.8.3 qmessagebox.cpp:2721-2730 原文，无平台守卫）：
 *   QDialog::setWindowModality(windowModality);
 *   if (parentWidget() && windowModality == Qt::WindowModal)
 *       setParent(parentWidget(), Qt::Sheet);
 *   else
 *       setParent(parentWidget(), Qt::Dialog);
 *   setDefaultButton(d_func()->defaultButton);
 * 三步：①基类收口；②有父+WindowModal ⇒ 窗口类型换 Sheet、否则 Dialog
 * （setParent 的 flags **全量替换**）；③默认按钮重设 default 并移焦点
 * （setDefaultButton 内 setDefault(true)+setFocus()，qmessagebox.cpp:
 * 1176-1183；按钮不在盒中则整体跳过）。Qt setParent 对已创建（可见）
 * 控件先 hide（qwidget.cpp:10740-10747，不受 newParent 门控——父未变
 * 只换 flags 也隐藏）。旧 X 实现只继承基类存档模态：类型位不变、可见
 * 不隐藏、默认钮不动——以下断言逐条可杀死旧行为。
 */
XQ_TEST(XMessageBox, setWindowModalityQtThreeSteps)
{
    XMessageBox* box = NULL;
    XMessageBox* box2 = NULL;
    XWidget* parent = NULL;
    XAbstractButton* ok = NULL;
    XWidgetFlags flags;

    /* 对照组：构造末态 flags = Dialog|四 hint。构造期 setModal(true)
     * 经虚槽覆写触发过一次 Qt 三步（全量替换），init 按构造原值回补
     * （Qt 构造路径只置 WA_ShowModal 不经 setWindowModality）——回补
     * 一旦丢失本断言红。 */
    box = XMessageBox_create(NULL, 0);
    XQ_REQUIRE(box != NULL);
    flags = ((XWidget*)box)->m_windowFlags;
    XQ_CHECK_MSG(((int)flags & (int)XWindowType_TypeMask) ==
                     (int)XWindowType_Dialog,
                 "构造类型位=Dialog");
    XQ_CHECK_MSG(
        (flags & (XWidgetFlags)XWindowType_MSWindowsFixedSizeDialogHint) &&
        (flags & (XWidgetFlags)XWindowType_WindowTitleHint) &&
        (flags & (XWidgetFlags)XWindowType_WindowSystemMenuHint) &&
        (flags & (XWidgetFlags)XWindowType_WindowCloseButtonHint),
        "构造四 hint 在位");

    /* ①②③ 无父 + WindowModal：基类收口 + Dialog 换型 + 默认按钮重设
     * 与焦点（旧实现三件全无）。 */
    ok = XMessageBox_addButton_3(box, (int)XDialogButtonBoxStandard_Ok);
    XQ_REQUIRE(ok != NULL);
    XMessageBox_setDefaultButton(box, ok);
    /* 先清 default 标志：覆写第③步须重新置位（旧实现不会置回）。 */
    XPushButton_setDefault((XPushButton*)ok, false);
    XWidget_setWindowModality((XWidget*)box, XWindowModality_WindowModal);
    XQ_EQ_I64(XWidget_windowModality((XWidget*)box),
              XWindowModality_WindowModal);
    flags = ((XWidget*)box)->m_windowFlags;
    XQ_CHECK_MSG(((int)flags & (int)XWindowType_TypeMask) ==
                     (int)XWindowType_Dialog,
                 "无父+WindowModal => Dialog 换型");
    XQ_CHECK(XPushButton_isDefault((XPushButton*)ok));
    XQ_CHECK(XWidget_hasFocus(ok));

    /* 有父 + WindowModal => Sheet 换型（旧实现类型位仍 Dialog）。 */
    parent = XWidget_create(NULL, 0);
    XQ_REQUIRE(parent != NULL);
    box2 = XMessageBox_create(parent, 0);
    XQ_REQUIRE(box2 != NULL);
    XWidget_setWindowModality((XWidget*)box2, XWindowModality_WindowModal);
    flags = ((XWidget*)box2)->m_windowFlags;
    XQ_CHECK_MSG(((int)flags & (int)XWindowType_TypeMask) ==
                     (int)XWindowType_Sheet,
                 "有父+WindowModal => Sheet 换型");
    XQ_CHECK(XWidget_parentWidget((XWidget*)box2) == parent);
    XQ_EQ_I64(XWidget_windowModality((XWidget*)box2),
              XWindowModality_WindowModal);

    /* 已可见则先 hide（旧实现 setWindowModality 后仍可见）；非
     * WindowModal 档回落 Dialog 换型。 */
    XWidget_show((XWidget*)box2);
    XQ_CHECK(XWidget_isVisible((XWidget*)box2));
    XWidget_setWindowModality((XWidget*)box2,
                              XWindowModality_ApplicationModal);
    XQ_CHECK(!XWidget_isVisible((XWidget*)box2));
    XQ_CHECK(XWidget_isHidden((XWidget*)box2));
    flags = ((XWidget*)box2)->m_windowFlags;
    XQ_CHECK_MSG(((int)flags & (int)XWindowType_TypeMask) ==
                     (int)XWindowType_Dialog,
                 "非 WindowModal 档 => Dialog 换型");

    XClassDelete(box);
    XClassDelete(box2);
    /* 父控件仍可用（对话框删除不反噬父，parentOwnership 同款）。 */
    XQ_CHECK(XWidget_parentWidget(parent) == NULL);
    XClassDelete(parent);
}

/* ==================== ⑥ addButton 空文本补齐 / 拒加（L6362） ==================== */

/**
 * 对齐依据（Qt 6.8.3 qmessagebox.cpp:892-938 原文）：
 *  - addButton(QAbstractButton*, role)：空文本按钮先按角色补标准文案
 *    （:894-898 standardButtonForRole + platformTheme standardButtonText）；
 *    仍空 → qWarning("Cannot add ... without title") + return **拒加**
 *    （:900-903，早退于 :906 入盒 / :907 登记 / :908 autoAddOkButton=false
 *    三步之前 ⇒ 拒加路径不清 autoAddOkButton）；
 *  - :911-924 standardButtonForRole 八角色映射：Accept→Ok / Reject→Cancel /
 *    Destructive→Discard / Help / Apply / Yes / No / Reset，其余角色
 *    （如 ActionRole）→ NoButton（无文案可补）；
 *  - addButton(QString, role)（:932-938）：`new QPushButton(text)` 后委托
 *    第一重载并**无条件** `return pushButton` ⇒ 拒加时按钮对象**仍然
 *    存活并返回**（不在盒中、无父），不是 NULL。
 * X 侧文案取 XDialogButtonBox.c g_xdbStandards 同源同值（Ok="确定" 等）。
 */
XQ_TEST(XMessageBox, addButtonEmptyTextFillAndReject)
{
    XMessageBox* box = XMessageBox_create(NULL, 0);
    XAbstractButton* btn;
    XAbstractButton* rejected;
    XAbstractButton* stdBtn;
    XVector* buttons;
    XQ_REQUIRE(box != NULL);
    XQ_REQUIRE(box->m_buttonBox != NULL);
    XQ_CHECK(box->m_autoAddOkButton); /* 构造态自动补 Ok 开（:872）。 */

    /* ① 空文本 + AcceptRole → 按角色补 Ok 标准文案「确定」并入盒。 */
    btn = (XAbstractButton*)XPushButton_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                                  NULL, 0);
    XQ_REQUIRE(btn != NULL);
    XMessageBox_addButton(box, btn, (int)XMessageBoxButtonRole_AcceptRole);
    XQ_EQ_STR(xmsgCStr(XString_toUtf8((XString*)XAbstractButton_text(btn))),
              "确定");
    buttons = XMessageBox_buttons(box);
    XQ_REQUIRE(buttons != NULL);
    XQ_EQ_I64(XVector_size_base((const XContainer*)buttons), 1);
    XClassDelete((XClass*)buttons);
    XQ_EQ_I64((int)XMessageBox_buttonRole(box, btn),
              (int)XMessageBoxButtonRole_AcceptRole);
    XQ_CHECK(!box->m_autoAddOkButton); /* 成功加钮清标志（:908）。 */

    /* ② 空文本 + 无映射角色（ActionRole）→ 拒加：不入盒、不清标志；
     * addButton_2 **仍返回按钮指针**（Qt :932-938 无条件 return）。 */
    XQ_CHECK(box->m_autoAddOkButton == false);
    rejected = XMessageBox_addButton_2(box, "",
                                       (int)XMessageBoxButtonRole_ActionRole);
    XQ_CHECK_MSG(rejected != NULL,
                 "addButton_2 拒加后仍返回按钮指针（Qt :932-938）");
    XQ_CHECK_MSG(xmsgBtnTextEmpty(rejected),
                 "无映射角色：文案不可补，保持空串");
    buttons = XMessageBox_buttons(box);
    XQ_REQUIRE(buttons != NULL);
    XQ_EQ_I64(XVector_size_base((const XContainer*)buttons), 1); /* 未入盒 */
    XClassDelete((XClass*)buttons);
    XQ_EQ_I64((int)XMessageBox_buttonRole(box, rejected),
              (int)XMessageBoxButtonRole_InvalidRole); /* 不在盒中 */

    /* ③ 拒加路径不动 autoAddOkButton：回补 true 后拒加一次仍为 true
     * （Qt 拒加早退于 :908 之前）；随后成功加钮才清。 */
    XMessageBox_removeButton(box, btn);
    box->m_autoAddOkButton = true;
    if (rejected)
        XMessageBox_addButton(box, rejected,
                              (int)XMessageBoxButtonRole_ActionRole);
    XQ_CHECK_MSG(box->m_autoAddOkButton,
                 "拒加路径不得清 autoAddOkButton（Qt :900-903 早退）");
    buttons = XMessageBox_buttons(box);
    XQ_REQUIRE(buttons != NULL);
    XQ_EQ_I64(XVector_size_base((const XContainer*)buttons), 0);
    XClassDelete((XClass*)buttons);

    /* ④ addButton_3（标准按钮）既有行为不变：文案入盒俱在。 */
    stdBtn = XMessageBox_addButton_3(box, (int)XDialogButtonBoxStandard_Ok);
    XQ_REQUIRE(stdBtn != NULL);
    XQ_EQ_STR(xmsgCStr(XString_toUtf8((XString*)XAbstractButton_text(stdBtn))),
              "确定");
    buttons = XMessageBox_buttons(box);
    XQ_REQUIRE(buttons != NULL);
    XQ_EQ_I64(XVector_size_base((const XContainer*)buttons), 1);
    XClassDelete((XClass*)buttons);
    XQ_CHECK(!box->m_autoAddOkButton);

    /* 清理：btn 已 removeButton（所有权归还）；rejected/stdbtn 同理自管。 */
    XClassDelete(btn);
    if (rejected) XClassDelete(rejected);
    XMessageBox_removeButton(box, stdBtn);
    XClassDelete(stdBtn);
    XClassDelete(box);
}

/* ==================== ⑦ hide 后 button() 成员查询（FIX-MBX B2C 2026-12-08） ==================== */

/** 对齐依据（Qt 6.8.3 原文，本机源码树 /home/xinyue/Qt-src/6.8.3）：
 *  - QMessageBox::button(StandardButton) 委托 buttonBox->button()
 *    （qmessagebox.cpp:1029-1033）；QDialogButtonBox::button 查
 *    standardButtonMap（qdialogbuttonbox.cpp:847-856），而 HideEvent
 *    分支**保留**该表（:725-727「HideEvent keeps connections alive,
 *    standard buttons remain in standardButtonMap」；removeButton 的
 *    HideEvent case :731-760 直接 break）⇒ 按标准值查按钮与可见性无关；
 *  - 任务书锁定口径：hide() 后 button(Ok) 仍非 NULL，且指针与 addButton
 *    返回一致。
 *  X 侧 SP-01 在成员按钮 HideToParent 时把它摘进按钮盒 hidden 表
 *  （xdb_trackHide），XDialogButtonBox_button 现与 standardButton/
 *  buttonRole/standardButtons 三个同族查询同口径回查隐藏表 ⇒ 指针保持。 */
XQ_TEST(XMessageBox, buttonLookupSurvivesHide)
{
    XMessageBox* box = XMessageBox_create(NULL, 0);
    XAbstractButton* ok;
    XQ_REQUIRE(box != NULL);

    /* 指针与 addButton 返回一致（锁定口径的前半句）。 */
    ok = XMessageBox_addButton_3(box, (int)XDialogButtonBoxStandard_Ok);
    XQ_REQUIRE(ok != NULL);
    XQ_CHECK(XMessageBox_button(box, XDialogButtonBoxStandard_Ok) == ok);

    /* hide 跟踪以「可见→隐藏」为触发（SP-01 前提，同
     * XDialogButtonBoxAlignTest hiddenButtonLayer）：先显式显示盒。 */
    XWidget_show((XWidget*)box);
    XQ_CHECK(XWidget_isVisible((XWidget*)box));

    /* hide() 整盒：HideToParent 沿子树传播到成员按钮（XWidget_
     * propagateVisibility → 事件过滤器 → xdb_trackHide），Qt 探针同款
     * 场景（消息盒收口隐藏后 button(Ok) 仍返回原按钮）。 */
    XWidget_hide((XWidget*)box);
    XQ_CHECK(!XWidget_isVisible((XWidget*)box));
    XQ_CHECK_MSG(XMessageBox_button(box, XDialogButtonBoxStandard_Ok) == ok,
                 "hide 后 button(Ok) 应仍返回 addButton 登记的原指针"
                 "（Qt standardButtonMap 跨 HideEvent 存活）");
    /* 同族查询既有口径不回退：standardButton 对隐藏者仍报原掩码（SP-01）。 */
    XQ_EQ_I64((int)XMessageBox_standardButton(box, ok),
              (int)XDialogButtonBoxStandard_Ok);

    /* 回显：Show 放回可见表，仍同一指针（Qt 探针 re-shown→原指针）。 */
    XWidget_show((XWidget*)box);
    XQ_CHECK(XMessageBox_button(box, XDialogButtonBoxStandard_Ok) == ok);

    XClassDelete(box);
}

/* ==================== ⑦b setIconPixmap(NULL) 复位 icon() 与图标像素 ==================== */

/**
 * 对齐依据（Qt 6.8.3 qmessagebox.cpp:1423-1429 原文）：
 *   void QMessageBox::setIconPixmap(const QPixmap &pixmap)
 *   {
 *       Q_D(QMessageBox);
 *       d->iconLabel->setPixmap(pixmap);
 *       d->icon = NoIcon;
 *       d->setupLayout();
 *   }
 * 无空位图早退：setIcon(Warning) 之后 setIconPixmap(QPixmap())，icon()
 * 回读 NoIcon、iconLabel 不再持图 ⇒ 标准警告图标不再绘制、文本列回填
 * 占满内容行。X 旧实现空位图分支只在确有 m_iconPixmap 时清位图、且不碰
 * m_icon ⇒ icon() 回读旧分级、图标区继续画标准图标（文本列仍从 56px
 * 起）。像素锁全部在**同一控件**上闭环，避免跨控件激活态/调色板差异：
 * ① 清除前（有图标）与清除后（应无图标）的图标矩形必须有差异——前置
 * 同时证明标准图标确实被画过；② 清除后必须与「显式 setIcon(NoIcon)」
 * 逐像素同图——旧实现清除后 m_icon 仍是 Warning，与 NoIcon 态图不同。
 * 空文本让图标矩形内除图标外无可绘制内容。
 */
XQ_TEST(XMessageBox, setIconPixmapNullResetsIcon)
{
    XMessageBox* box = XMessageBox_create(NULL, 0);
    XIcon* probe;
    XImage* gIcon = NULL;
    XImage* gCleared = NULL;
    XImage* gNoIcon = NULL;
    int iconY;
    XQ_REQUIRE(box != NULL);

    /* 前置：标准图标源必须可用（否则像素断言没有意义）。旧/新实现
     * 绘制都走同一 XMessageBox_standardIcon → XApplication_style()。 */
    probe = XMessageBox_standardIcon((int)XMessageBoxIcon_Warning);
    XQ_REQUIRE(probe != NULL);
    XClassDelete((XClass*)probe);

    XMessageBox_setIcon(box, XMessageBoxIcon_Warning);
    XQ_EQ_I64(XMessageBox_icon(box), XMessageBoxIcon_Warning);
    XQ_CHECK(XMessageBox_iconPixmap(box) == NULL);

    /* resize 触发 VXMessageBox_resizeEvent → updateSize（布局就位），
     * 随后的离屏直画不依赖 show/上屏。 */
    XWidget_resize((XWidget*)box, 180, 120);
    gIcon = xmsgPaintInto(box);
    XQ_REQUIRE(gIcon != NULL);
    /* 图标矩形与实现同源（xmsg_drawIcon：x=16、y=内容区顶=文本标签 y、
     * 32×32）。 */
    iconY = XWidget_y((XWidget*)box->m_textLabel);

    /* Qt：setIconPixmap(NULL) 后 icon()=NoIcon、标准图标不再绘制。 */
    XMessageBox_setIconPixmap(box, NULL);
    XQ_EQ_I64(XMessageBox_icon(box), XMessageBoxIcon_NoIcon);
    XQ_CHECK(XMessageBox_iconPixmap(box) == NULL);
    /* 图标列消失 ⇒ 文本回填 x=16（xmsg_setupText 无图标分支）。 */
    XQ_EQ_I64(XWidget_x((XWidget*)box->m_textLabel), 16);

    gCleared = xmsgPaintInto(box);
    XQ_REQUIRE(gCleared != NULL);
    XQ_EQ_I64(XImage_width(gIcon), XImage_width(gCleared));
    XQ_EQ_I64(XImage_height(gIcon), XImage_height(gCleared));
    /* ① 前置 + 杀旧：清除前图标矩形有真实图标像素、清除后消失
     * （旧实现两态都画旧分级图标 -> 差异恒 0，本条红）。 */
    XQ_CHECK_MSG(xmsgRegionDiff(gIcon, gCleared, 16, iconY, 48, iconY + 32) > 0,
                 "清除前/后图标矩形必须有差异（图标确实画过且清除后消失）");

    /* ② 清除后的图标矩形必须与显式 NoIcon 态逐像素一致——旧实现清除
     * 后 m_icon 仍是 Warning（继续画标准图标），此处必红。 */
    XMessageBox_setIcon(box, XMessageBoxIcon_NoIcon);
    gNoIcon = xmsgPaintInto(box);
    XQ_REQUIRE(gNoIcon != NULL);
    XQ_EQ_I64(XImage_width(gCleared), XImage_width(gNoIcon));
    XQ_EQ_I64(XImage_height(gCleared), XImage_height(gNoIcon));
    XQ_CHECK_MSG(xmsgRegionDiff(gCleared, gNoIcon, 16, iconY, 48, iconY + 32) == 0,
                 "setIconPixmap(NULL) 后必须与 setIcon(NoIcon) 同图"
                 "（旧实现保留旧分级、继续绘制标准图标）");

    XClassDelete((XClass*)gNoIcon);
    XClassDelete((XClass*)gCleared);
    XClassDelete((XClass*)gIcon);
    XClassDelete((XClass*)box);
}

/* ==================== ⑦c setIcon 覆盖自定义位图、按新分级重取标准图标 ==================== */

/**
 * 对齐依据（Qt 6.8.3 qmessagebox.cpp:1397-1403 原文）：
 *   void QMessageBox::setIcon(Icon icon)
 *   {
 *       Q_D(QMessageBox);
 *       setIconPixmap(QMessageBoxPrivate::standardIcon((Icon)icon, this));
 *       d->icon = icon;
 *   }
 * 每次 setIcon 都无条件以「新分级的样式标准图标」覆盖 iconLabel 位图
 * （standardIcon 无图时回空位图，qmessagebox.cpp:2733-2756），没有
 * 「icon 相同就早退」的分支。X 旧实现既早退又不清 m_iconPixmap
 * （xmsg_drawIcon 里自定义位图优先于分级图标）⇒ 旧红色位图残留。
 * 像素锁在同一批尺寸一致的盒上闭环：被测盒 setIconPixmap(红)->setIcon
 * (Warning)，参照盒只 setIcon(Warning)，图标矩形必须逐像素同图。
 */
XQ_TEST(XMessageBox, setIconOverwritesCustomPixmap)
{
    XMessageBox* box = XMessageBox_create(NULL, 0);
    XMessageBox* ref = XMessageBox_create(NULL, 0);
    XImage* custom = NULL;
    XImage* gBefore = NULL;
    XImage* gAfter = NULL;
    XImage* gRef = NULL;
    XIcon* probe = NULL;
    int iconY;
    XQ_REQUIRE(box != NULL && ref != NULL);

    /* 前置：标准图标源必须可用，否则「同图」断言无意义。 */
    probe = XMessageBox_standardIcon((int)XMessageBoxIcon_Warning);
    XQ_REQUIRE(probe != NULL);
    XClassDelete((XClass*)probe);

    /* 自定义红位图（setIconPixmap 深拷贝，源图本用例自管）。 */
    custom = XImage_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(custom != NULL);
    XQ_REQUIRE(XImage_reinit_ex(custom, 32, 32,
                                XImageFormat_ARGB32_Premultiplied));
    XImage_fillRect(custom, NULL, 0xFFFF0000u);
    XMessageBox_setIconPixmap(box, custom);
    XQ_EQ_I64(XMessageBox_icon(box), XMessageBoxIcon_NoIcon);
    XQ_CHECK(XMessageBox_iconPixmap(box) != NULL);

    XWidget_resize((XWidget*)box, 180, 120);
    XWidget_resize((XWidget*)ref, 180, 120);
    gBefore = xmsgPaintInto(box);
    XQ_REQUIRE(gBefore != NULL);
    iconY = XWidget_y((XWidget*)box->m_textLabel);

    /* 关键路径：setIconPixmap(红) 后 setIcon(Warning) —— 旧实现不清位图，
     * 依旧画红块；新实现清位图并按 Warning 分级重取标准图标。 */
    XMessageBox_setIcon(box, XMessageBoxIcon_Warning);
    XQ_EQ_I64(XMessageBox_icon(box), XMessageBoxIcon_Warning);
    XQ_CHECK_MSG(XMessageBox_iconPixmap(box) == NULL,
                 "setIcon 后自定义位图必须被标准图标覆盖（qmessagebox.cpp:1400）");

    gAfter = xmsgPaintInto(box);
    XQ_REQUIRE(gAfter != NULL);
    XMessageBox_setIcon(ref, XMessageBoxIcon_Warning);
    gRef = xmsgPaintInto(ref);
    XQ_REQUIRE(gRef != NULL);
    XQ_EQ_I64(XImage_width(gAfter), XImage_width(gRef));
    XQ_EQ_I64(XImage_height(gAfter), XImage_height(gRef));
    /* 前置对照：红位图与标准图标确有差异（否则同图断言恒真）。 */
    XQ_CHECK_MSG(xmsgRegionDiff(gBefore, gAfter, 16, iconY, 48, iconY + 32) > 0,
                 "自定义红位图与标准图标必须不同（否则同图断言无意义）");
    /* 杀旧：旧保留红位图 -> 与参照盒不同；新逐像素同图。 */
    XQ_CHECK_MSG(xmsgRegionDiff(gAfter, gRef, 16, iconY, 48, iconY + 32) == 0,
                 "setIcon 后图标矩形须与只 setIcon(Warning) 的盒逐像素同图");

    /* 二次覆盖：再塞一次红位图后换分级 setIcon(Critical)，新分级也必须
     * 接管绘制（不是一次性清除）。 */
    XMessageBox_setIconPixmap(box, custom);
    XMessageBox_setIcon(box, XMessageBoxIcon_Critical);
    XQ_EQ_I64(XMessageBox_icon(box), XMessageBoxIcon_Critical);
    XQ_CHECK_MSG(XMessageBox_iconPixmap(box) == NULL,
                 "换分级 setIcon 同样必须清自定义位图");

    XClassDelete((XClass*)gRef);
    XClassDelete((XClass*)gAfter);
    XClassDelete((XClass*)gBefore);
    XClassDelete((XClass*)custom);
    XClassDelete((XClass*)box);
    XClassDelete((XClass*)ref);
}

/* ==================== ⑧ clickedButton 弱引用（FIX-MBX B2C 2026-12-08） ==================== */

/** 对齐/健壮性依据：Qt 的 QMessageBoxPrivate::clickedButton 是裸指针
 *  （qmessagebox.cpp:239、clickedButton() :1151-1155），按钮被外部
 *  delete 后即悬垂；任务书把 X 侧定为**弱引用**语义——按钮 destroyed
 *  时清空（不崩、返回 NULL）。X 的 XMessageBox 在记录 m_clicked 时挂
 *  按钮 destroyed 直连（槽内比对地址置空；destroyed 于 VXObject_deinit
 *  顶部发射，彼时收发双方内存均有效）。
 *  外部 delete 的安全窗口：点击收口后按钮已随对话框隐藏进入按钮盒
 *  hidden 表（xdb_trackHide 挂了析构跟踪，析构时摘表并回收桥）⇒ 直接
 *  XClassDelete 不会留下盒侧悬垂条目。 */
XQ_TEST(XMessageBox, clickedButtonClearedWhenButtonDestroyed)
{
    XMessageBox* box = XMessageBox_create(NULL, 0);
    XAbstractButton* ok;
    XQ_REQUIRE(box != NULL);

    ok = XMessageBox_addButton_3(box, (int)XDialogButtonBoxStandard_Ok);
    XQ_REQUIRE(ok != NULL);
    XWidget_show((XWidget*)box);

    XAbstractButton_click(ok);
    XQ_CHECK(XMessageBox_clickedButton(box) == ok);
    /* 点击收口 → 盒隐藏 → 按钮进 hidden 表（外部 delete 安全窗口）。 */
    XQ_CHECK(!XWidget_isVisible((XWidget*)box));
    XQ_CHECK(!XWidget_isVisible((XWidget*)ok));

    /* 外部 delete：clickedButton() 必须返回 NULL 且不崩（弱引用清空）。 */
    XClassDelete((XClass*)ok);
    XQ_CHECK_MSG(XMessageBox_clickedButton(box) == NULL,
                 "按钮被 delete 后 clickedButton() 应返回 NULL（弱引用清空）");

    XClassDelete(box);
}

/* ==================== ⑨ setCheckBox 换框旧框归属 ==================== */

/** 对齐/健壮性依据：QMessageBox::setCheckBox（qmessagebox.cpp:1206-1228
 *  原文）：换框时旧框一律 hide() + layout()->removeWidget()；**仅当
 *  `d->checkbox->parentWidget() == this`** 才 setParent(nullptr)+
 *  deleteLater()（qmessagebox.cpp:1216-1219）。parent 在外的旧框对象
 *  存活、所有权归外部。旧实现无条件立即 XClassDelete：外部收回所有权
 *  （换父出去）后再换框，外部持有的指针被当场打成悬空。
 *  X 复选框为手工几何不入布局（xmsg_setupCheckBox 直接 setGeometry），
 *  Qt 的 removeWidget 无对应动作，旧框处理 = hide + parent==this 门；
 *  收编分支（新框 setParent 到消息框）不变。 */

#if XCHECKBOX_ON

static int xmsgCbDestroyed;

static void xmsgCbDestroyedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++xmsgCbDestroyed;
}

/** 外部父旧框换新（含换 NULL）：旧框仍存活可读、parent 不变。杀旧
 *  口径「无条件立即 XClassDelete」——旧口径下 destroyed 计数在换框
 *  当拍即 1，存活哨兵（XQ_REQUIRE）红并收口，后续指针读取不执行。 */
XQ_TEST(XMessageBox, setCheckBoxKeepsExternallyOwnedOldBox)
{
    XMessageBox* box = XMessageBox_create(NULL, 0);
    XWidget* holder = XWidget_create(NULL, 0);
    XCheckBox* cb;
    XQ_REQUIRE(box != NULL);
    XQ_REQUIRE(holder != NULL);

    cb = XCheckBox_create(holder, 0);
    XQ_REQUIRE(cb != NULL);
    /* 先收编、再由外部换父收回所有权——Qt 的 parentWidget()==this
     * 门正是为这个状态兜底（qmessagebox.cpp:1216）。 */
    XMessageBox_setCheckBox(box, cb);
    XWidget_setParent_2((XWidget*)cb, holder);
    XQ_CHECK(XWidget_parentWidget((XWidget*)cb) == holder);

    xmsgCbDestroyed = 0;
    XObject_connect((XObject*)cb, XSignal(XObject_destroyed_signal),
                    (XObject*)box, xmsgCbDestroyedSlot,
                    XConnectionType_Direct);
    XMessageBox_setCheckBox(box, NULL);
    /* 存活哨兵先行：旧口径此处计数=1。 */
    XQ_REQUIRE(xmsgCbDestroyed == 0);
    XQ_CHECK_MSG(XWidget_parentWidget((XWidget*)cb) == holder,
                 "外部父旧框换新后 parent 必须不变（所有权归外部）");
    XQ_CHECK(XWidget_isHidden((XWidget*)cb));
    XQ_CHECK(XMessageBox_checkBox(box) == NULL);
    /* 排空延迟删除拍后仍存活（外部所有权路径无 deleteLater 入队）。 */
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_EQ_I64(xmsgCbDestroyed, 0);

    XClassDelete((XClass*)cb);      /* 外部所有者自行释放 */
    XClassDelete((XClass*)holder);
    XClassDelete(box);
}

/** 本盒收编旧框换新：换框当拍仍存活、已脱离消息框
 *  （setParent(nullptr)），排空延迟删除拍后恰好析构一次（deleteLater
 *  兑现、重复排空不重复析构）。旧口径换框当拍立即 XClassDelete，
 *  存活哨兵直接红。 */
XQ_TEST(XMessageBox, setCheckBoxDefersAdoptedOldBoxDelete)
{
    XMessageBox* box = XMessageBox_create(NULL, 0);
    XCheckBox* cb;
    XCheckBox* cb2;
    XQ_REQUIRE(box != NULL);

    cb = XCheckBox_create(NULL, 0);
    cb2 = XCheckBox_create(NULL, 0);
    XQ_REQUIRE(cb != NULL);
    XQ_REQUIRE(cb2 != NULL);
    XMessageBox_setCheckBox(box, cb);
    XQ_CHECK(XWidget_parentWidget((XWidget*)cb) == (XWidget*)box);

    xmsgCbDestroyed = 0;
    XObject_connect((XObject*)cb, XSignal(XObject_destroyed_signal),
                    (XObject*)box, xmsgCbDestroyedSlot,
                    XConnectionType_Direct);
    XMessageBox_setCheckBox(box, cb2);
    /* 存活哨兵先行：旧口径此处计数=1。 */
    XQ_REQUIRE(xmsgCbDestroyed == 0);
    XQ_CHECK_MSG(XWidget_parentWidget((XWidget*)cb) == NULL,
                 "收编旧框换新后须脱离消息框（对标 setParent(nullptr)）");
    XQ_CHECK(XWidget_isHidden((XWidget*)cb));
    XQ_CHECK(XMessageBox_checkBox(box) == cb2);
    XQ_CHECK(XWidget_parentWidget((XWidget*)cb2) == (XWidget*)box);

    /* 事件循环排空后兑现（对标 deleteLater）：恰好一次、不重复。 */
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_EQ_I64(xmsgCbDestroyed, 1);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_EQ_I64(xmsgCbDestroyed, 1);

    XClassDelete(box);   /* cb2 随消息框析构释放 */
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/** 消息框析构的复选框归属（setCheckBox 邻面）：Qt 的 QMessageBox 析构
 *  为空（qmessagebox.cpp:877-879），复选框作为 QObject 子对象随 parent
 *  析构删除；setCheckBox 只在 parentWidget()==this 时收回旧框
 *  （qmessagebox.cpp:1216-1218）。故「本盒收编的复选框随盒恰好析构
 *  一次；被外部换父收回所有权的复选框不属于本盒子树，消息框析构不得
 *  删除」。旧实现 VXMessageBox_deinit 无条件 XClassDelete(m_checkBox)：
 *  外部父旧框被当场删除并摘出外部父的子树（外部持有的指针变悬空）。
 *  杀旧口径：外部框存活哨兵（XQ_REQUIRE）先行——旧口径下计数=1 直接红，
 *  后续指针读取不执行。 */
XQ_TEST(XMessageBox, deinitRespectsCheckBoxOwnership)
{
    XMessageBox* box = XMessageBox_create(NULL, 0);
    XWidget* holder = XWidget_create(NULL, 0);
    XCheckBox* external;
    XMessageBox* box2;
    XCheckBox* child;
    XQ_REQUIRE(box != NULL);
    XQ_REQUIRE(holder != NULL);

    external = XCheckBox_create(holder, 0);
    XQ_REQUIRE(external != NULL);
    XMessageBox_setCheckBox(box, external);          /* 收编：parent=box。 */
    XWidget_setParent_2((XWidget*)external, holder); /* 外部收回所有权。 */
    XQ_CHECK(XWidget_parentWidget((XWidget*)external) == holder);

    xmsgCbDestroyed = 0;
    XObject_connect((XObject*)external, XSignal(XObject_destroyed_signal),
                    (XObject*)holder, xmsgCbDestroyedSlot,
                    XConnectionType_Direct);
    XClassDelete(box);
    /* 存活哨兵先行：旧口径 deinit 无条件 XClassDelete 使计数=1 且外部
     * 父子树被摘链，后续指针读取不执行。 */
    XQ_REQUIRE(xmsgCbDestroyed == 0);
    XQ_CHECK_MSG(XWidget_parentWidget((XWidget*)external) == holder,
                 "外部父复选框必须存活且 parent 不变（消息框析构不得删除）");

    /* 收编子框：随消息框父子链级联恰好析构一次（去掉显式 delete 后
     * 不得漏删或双删）。 */
    box2 = XMessageBox_create(NULL, 0);
    XQ_REQUIRE(box2 != NULL);
    child = XCheckBox_create(NULL, 0);
    XQ_REQUIRE(child != NULL);
    XMessageBox_setCheckBox(box2, child);
    XQ_CHECK(XWidget_parentWidget((XWidget*)child) == (XWidget*)box2);
    xmsgCbDestroyed = 0;
    XObject_connect((XObject*)child, XSignal(XObject_destroyed_signal),
                    (XObject*)box2, xmsgCbDestroyedSlot,
                    XConnectionType_Direct);
    XClassDelete(box2);
    XQ_EQ_I64(xmsgCbDestroyed, 1);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_EQ_I64(xmsgCbDestroyed, 1);

    /* 外部框由外部所有者释放。 */
    XClassDelete((XClass*)external);
    XClassDelete((XClass*)holder);
}

#endif /* XCHECKBOX_ON */

#endif /* 模块开关 */
