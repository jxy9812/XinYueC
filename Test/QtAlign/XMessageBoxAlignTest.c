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
 *               1525）；有转义按钮时关闭等价点击转义按钮并回填 result。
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

/** @brief 消息框按钮点击计数（用例间复位）。 */
static int g_xmsgClicks;

static void xmsgClickedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_xmsgClicks;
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

#endif /* 模块开关 */
