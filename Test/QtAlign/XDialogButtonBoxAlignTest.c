/**
 * @file       XDialogButtonBoxAlignTest.c
 * @brief      XDialogButtonBox × Qt 6.8 QDialogButtonBox 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtWidgets/
 *               qdialogbuttonbox.h（ButtonRole/StandardButton 位值/
 *               ButtonLayout 枚举，addButton 三重载、removeButton/clear、
 *               buttons/buttonRole/setStandardButtons/standardButtons/
 *               standardButton/button、setCenterButtons/centerButtons、
 *               clicked/accepted/helpRequested/rejected 信号）；
 *             - 本机 Qt 6.8.3 + offscreen 实测（/tmp 探针）：
 *               ① 缺省 orientation==1（Qt::Horizontal）、centerButtons==0、
 *                  buttons() 空、standardButtons()==0；
 *               ② 标准按钮角色：Ok/Save→AcceptRole(0)、Abort→**RejectRole
 *                  (1)**、Cancel→RejectRole(1)、Discard→DestructiveRole(2)、
 *                  Help→HelpRole(4)、Reset→ResetRole(7)、Apply→ApplyRole(8)；
 *               ③ WinLayout 横排 x 序（Reset, Ok, Save, Discard, Abort,
 *                  Cancel, Apply, Help）——与 X 的角色序表一致；
 *               ④ setStandardButtons(Ok) 后用户 addButton 的按钮仍在
 *                  （count 由 9 变 2，customKept==1）；
 *               ⑤ 同按钮 addButton 两次：buttons().size()==1、
 *                  buttonRole 返回**新**角色；
 *               ⑥ addButton(btn, InvalidRole)：打印 "Invalid ButtonRole,
 *                  button not added"、count 不变；
 *               ⑦ Yes→accepted、No→rejected、Help→helpRequested、
 *                  Apply→仅 clicked（accepted=1/rejected=1/help=1/
 *                  clicked=4）。
 *             已对齐（r2，账本 234）：Qt 的 clear() **删除全部按钮**
 *             （实测 addButton 的自定义按钮在 clear 后被析构、QPointer
 *             变空）；本库同口径。**释放路径单一化（2026-11-27）**：Qt 的
 *             clear 对全部按钮走同一个立即 `delete button`
 *             （qdialogbuttonbox.cpp:642-657，无 deleteLater、无发射态
 *             判断）⇒ 本库也一律立即 XClassDelete（旧的「发射中按钮
 *             deleteLater」分流已废，锁见 clearUsesSingleImmediateReleasePath）。
 *             clear 后调用方不得再释放这些按钮。旧 apitest
 *             Test/XGuiDemo/xgui_demo_apitest_dialogs.c:806-816 的"clear
 *             后自行释放用户按钮"见 testMigrations。
 *             **销毁顺序（2026-12-03）**：Qt 的 clear 按 ButtonRole 升序、
 *             桶内登记正序 `delete button`（qdialogbuttonbox.cpp:648-656）
 *             ⇒ 本库同序，锁见 clearDeletesInRoleAscendingRegistrationOrder
 *             （派生探针按钮在 Deinit 槽记账角色+登记序）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XPUSHBUTTON_ON && XDIALOGBUTTONBOX_ON

#include "XDialogButtonBox.h"
#include "XAbstractButton.h"
#include "XPushButton.h"
#include "XWidget.h"
#include "XObject.h"
#include "XVariant.h"
#include "XVarList.h"
#include "XCoreApplication.h"
#include "XEventLoop.h"
#include "XMemory.h"

/* ==================== 信号探针 ==================== */

static int dbb_clicked = 0;
static int dbb_accepted = 0;
static int dbb_rejected = 0;
static int dbb_help = 0;
static int dbb_destroyed = 0;

static void dbb_destroyedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++dbb_destroyed;
}

static void dbb_clickedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++dbb_clicked;
}

static void dbb_acceptedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++dbb_accepted;
}

static void dbb_rejectedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++dbb_rejected;
}

static void dbb_helpSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++dbb_help;
}

static void dbb_sigReset(void)
{
    dbb_clicked = 0;
    dbb_accepted = 0;
    dbb_rejected = 0;
    dbb_help = 0;
}

/** @brief 成员按钮个数（buttons() 借用数组）。 */
static int dbb_count(const XDialogButtonBox* box)
{
    const XVector* v = XDialogButtonBox_buttons(box);
    return v ? (int)XVector_size_base((const XContainer*)v) : 0;
}

/* ==================== 用例 ==================== */

/** @brief 缺省值 + 标准按钮角色表（含 Abort→RejectRole 的本机实测口径）。 */
XQ_TEST(XDialogButtonBox, defaultsAndRoles)
{
    XDialogButtonBox* box = XDialogButtonBox_create(NULL, 0);
    XPushButton* ok;
    XQ_REQUIRE(box != NULL);

    /* 缺省：水平、不居中、空成员（实测 orientation==1、center==0）。 */
    XQ_EQ_I64(XDialogButtonBox_orientation(box), 1);
    XQ_CHECK(!XDialogButtonBox_centerButtons(box));
    XQ_EQ_I64(dbb_count(box), 0);
    XQ_EQ_I64(XDialogButtonBox_standardButtons(box), 0);

    ok = XDialogButtonBox_addButton_3(box, XDialogButtonBoxStandard_Ok);
    XQ_CHECK_PTR(ok);
    XQ_EQ_I64(XDialogButtonBox_standardButtons(box),
              (int)XDialogButtonBoxStandard_Ok);
    XQ_CHECK(XDialogButtonBox_button(box, XDialogButtonBoxStandard_Ok) == ok);
    XQ_EQ_I64((int)XDialogButtonBox_buttonRole(box, (XAbstractButton*)ok),
              (int)XDialogButtonBoxRole_AcceptRole);
    XQ_EQ_I64((int)XDialogButtonBox_standardButton(box, (XAbstractButton*)ok),
              (int)XDialogButtonBoxStandard_Ok);

    /* 标准按钮角色表（Qt 6.8.3 实测逐项）：Abort 是 RejectRole。 */
    {
        XPushButton* abortBtn =
            XDialogButtonBox_addButton_3(box, XDialogButtonBoxStandard_Abort);
        XPushButton* discardBtn =
            XDialogButtonBox_addButton_3(box, XDialogButtonBoxStandard_Discard);
        XPushButton* helpBtn =
            XDialogButtonBox_addButton_3(box, XDialogButtonBoxStandard_Help);
        XPushButton* resetBtn =
            XDialogButtonBox_addButton_3(box, XDialogButtonBoxStandard_Reset);
        XPushButton* applyBtn =
            XDialogButtonBox_addButton_3(box, XDialogButtonBoxStandard_Apply);
        XQ_CHECK_PTR(abortBtn);
        XQ_EQ_I64((int)XDialogButtonBox_buttonRole(box,
                                                   (XAbstractButton*)abortBtn),
                  (int)XDialogButtonBoxRole_RejectRole);
        XQ_EQ_I64((int)XDialogButtonBox_buttonRole(box,
                                                   (XAbstractButton*)discardBtn),
                  (int)XDialogButtonBoxRole_DestructiveRole);
        XQ_EQ_I64((int)XDialogButtonBox_buttonRole(box,
                                                   (XAbstractButton*)helpBtn),
                  (int)XDialogButtonBoxRole_HelpRole);
        XQ_EQ_I64((int)XDialogButtonBox_buttonRole(box,
                                                   (XAbstractButton*)resetBtn),
                  (int)XDialogButtonBoxRole_ResetRole);
        XQ_EQ_I64((int)XDialogButtonBox_buttonRole(box,
                                                   (XAbstractButton*)applyBtn),
                  (int)XDialogButtonBoxRole_ApplyRole);
    }

    /* 非成员按钮：role==InvalidRole、standardButton==NoButton。 */
    {
        XPushButton* outsider = XPushButton_create(NULL, 0);
        XQ_REQUIRE(outsider != NULL);
        XQ_EQ_I64((int)XDialogButtonBox_buttonRole(box,
                                                   (XAbstractButton*)outsider),
                  (int)XDialogButtonBoxRole_InvalidRole);
        XQ_EQ_I64((int)XDialogButtonBox_standardButton(box,
                                                       (XAbstractButton*)outsider),
                  (int)XDialogButtonBoxStandard_NoButton);
        /* 无效角色拒收（Qt 实测 count 不变）：按钮不入成员表。 */
        XDialogButtonBox_addButton(box, (XAbstractButton*)outsider,
                                   XDialogButtonBoxRole_InvalidRole);
        XQ_EQ_I64((int)XDialogButtonBox_buttonRole(box,
                                                   (XAbstractButton*)outsider),
                  (int)XDialogButtonBoxRole_InvalidRole);
        XClassDelete((XClass*)outsider);
    }

    /* button(NoButton) 恒 NULL（标准槽位 0 不存在）。 */
    XQ_CHECK(XDialogButtonBox_button(box,
                                     XDialogButtonBoxStandard_NoButton) == NULL);

    XClassDelete((XClass*)box);
}

/** @brief 同按钮重复登记、setStandardButtons 保留用户按钮、clear 删除全部。 */
XQ_TEST(XDialogButtonBox, membershipRules)
{
    XDialogButtonBox* box = XDialogButtonBox_create(NULL, 0);
    XPushButton* custom;
    XQ_REQUIRE(box != NULL);

    XDialogButtonBox_setStandardButtons(
        box, (int)(XDialogButtonBoxStandard_Ok |
                   XDialogButtonBoxStandard_Cancel));
    XQ_EQ_I64(XDialogButtonBox_standardButtons(box),
              (int)(XDialogButtonBoxStandard_Ok |
                    XDialogButtonBoxStandard_Cancel));
    XQ_EQ_I64(dbb_count(box), 2);
    XQ_CHECK_PTR(XDialogButtonBox_button(box, XDialogButtonBoxStandard_Ok));
    XQ_CHECK_PTR(XDialogButtonBox_button(box, XDialogButtonBoxStandard_Cancel));

    /* 用户自备按钮：ActionRole 登记，重设标准按钮后仍保留
     * （Qt 实测 setStandardButtons 只删标准按钮）。 */
    custom = XPushButton_create((XWidget*)box, 0);
    XQ_REQUIRE(custom != NULL);
    XDialogButtonBox_addButton(box, (XAbstractButton*)custom,
                               XDialogButtonBoxRole_ActionRole);
    XQ_EQ_I64(dbb_count(box), 3);
    XDialogButtonBox_setStandardButtons(box,
                                        (int)XDialogButtonBoxStandard_Ok);
    XQ_EQ_I64(dbb_count(box), 2);
    XQ_EQ_I64((int)XDialogButtonBox_buttonRole(box,
                                               (XAbstractButton*)custom),
              (int)XDialogButtonBoxRole_ActionRole);

    /* 同按钮重复 addButton：不产生第二条成员记录，角色更新为新值
     * （Qt 实测 buttons().size()==1、role==RejectRole）。 */
    XDialogButtonBox_addButton(box, (XAbstractButton*)custom,
                               XDialogButtonBoxRole_RejectRole);
    XQ_EQ_I64(dbb_count(box), 2);
    XQ_EQ_I64((int)XDialogButtonBox_buttonRole(box,
                                               (XAbstractButton*)custom),
              (int)XDialogButtonBoxRole_RejectRole);

    /* removeButton：只摘登记、不删按钮本体（Qt 里 setParent(nullptr)
     * 归还调用方）。 */
    XDialogButtonBox_removeButton(box, (XAbstractButton*)custom);
    XQ_EQ_I64(dbb_count(box), 1);
    XQ_EQ_I64((int)XDialogButtonBox_buttonRole(box,
                                               (XAbstractButton*)custom),
              (int)XDialogButtonBoxRole_InvalidRole);
    /* 归还后仍可自行使用/释放。 */
    XQ_CHECK(XWidget_parentWidget((XWidget*)custom) == NULL);
    XClassDelete((XClass*)custom);

    /* clear：对标 QDialogButtonBox::clear（qdialogbuttonbox.cpp:642-657）
     * ——**删除盒内全部按钮**（标准按钮与用户按钮一并删除），成员表清空
     * （账本 234；旧口径"归还用户按钮"已撤销，见 testMigrations）。 */
    {
        XPushButton* userBtn = XPushButton_create(NULL, 0);
        XQ_REQUIRE(userBtn != NULL);
        XDialogButtonBox_addButton(box, (XAbstractButton*)userBtn,
                                   XDialogButtonBoxRole_ActionRole);
        XQ_EQ_I64(dbb_count(box), 2);
        dbb_destroyed = 0;
        XObject_connect((XObject*)userBtn, XSignal(XObject_destroyed_signal),
                          (XObject*)box, dbb_destroyedSlot,
                          XConnectionType_Direct);
        XDialogButtonBox_clear(box);
        /* 成员表/标准掩码立即清空。 */
        XQ_EQ_I64(dbb_count(box), 0);
        XQ_EQ_I64(XDialogButtonBox_standardButtons(box), 0);
        XQ_CHECK(XDialogButtonBox_button(box,
                                         XDialogButtonBoxStandard_Ok) == NULL);
        /* 单一立即释放路径（Qt 循环体只有 :653 的 `delete button`，
         * qdialogbuttonbox.cpp:642-657）：**clear 返回时**按钮已释放
         * （计数 1），不需要排事件；排空事件后仍是 1（不重复销毁）。 */
        XQ_EQ_I64(dbb_destroyed, 1);
        (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
        XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
        XQ_EQ_I64(dbb_destroyed, 1);
    }

    XClassDelete((XClass*)box);
}

/** @brief 信号集成（clicked 先于角色信号、角色→信号映射）+ 布局/居中。 */
XQ_TEST(XDialogButtonBox, signalsAndLayout)
{
    XDialogButtonBox* box = XDialogButtonBox_create(NULL, 0);
    XPushButton* yes;
    XPushButton* no;
    XPushButton* help;
    XPushButton* apply;
    XQ_REQUIRE(box != NULL);

    XObject_connect((XObject*)box, XSignal(XDialogButtonBox_clicked_signal),
                      (XObject*)box, dbb_clickedSlot, XConnectionType_Direct);
    XObject_connect((XObject*)box, XSignal(XDialogButtonBox_accepted_signal),
                      (XObject*)box, dbb_acceptedSlot, XConnectionType_Direct);
    XObject_connect((XObject*)box, XSignal(XDialogButtonBox_rejected_signal),
                      (XObject*)box, dbb_rejectedSlot, XConnectionType_Direct);
    XObject_connect((XObject*)box,
                      XSignal(XDialogButtonBox_helpRequested_signal),
                      (XObject*)box, dbb_helpSlot, XConnectionType_Direct);

    yes = XDialogButtonBox_addButton_3(box, XDialogButtonBoxStandard_Yes);
    no = XDialogButtonBox_addButton_3(box, XDialogButtonBoxStandard_No);
    help = XDialogButtonBox_addButton_3(box, XDialogButtonBoxStandard_Help);
    apply = XDialogButtonBox_addButton_3(box, XDialogButtonBoxStandard_Apply);
    XQ_REQUIRE(yes && no && help && apply);

    dbb_sigReset();
    XAbstractButton_click((XAbstractButton*)yes);
    XAbstractButton_click((XAbstractButton*)no);
    XAbstractButton_click((XAbstractButton*)help);
    XAbstractButton_click((XAbstractButton*)apply);
    /* Qt 实测：accepted=1（Yes）、rejected=1（No）、help=1、clicked=4。 */
    XQ_EQ_I64(dbb_accepted, 1);
    XQ_EQ_I64(dbb_rejected, 1);
    XQ_EQ_I64(dbb_help, 1);
    XQ_EQ_I64(dbb_clicked, 4);

    /* 按钮成为盒的子控件（布局关系）。 */
    XQ_CHECK(XWidget_parentWidget((XWidget*)yes) == (XWidget*)box);

    /* 方向/居中：垂直排布时按钮 y 递增、x 一致（Qt 实测同为交叉轴居中）。 */
    XDialogButtonBox_setOrientation(box, 2);
    XQ_EQ_I64(XDialogButtonBox_orientation(box), 2);
    XDialogButtonBox_setCenterButtons(box, true);
    XQ_CHECK(XDialogButtonBox_centerButtons(box));
    {
        int y0 = XWidget_y((XWidget*)yes);
        int y1 = XWidget_y((XWidget*)no);
        XQ_CHECK(y1 > y0);
    }
    XDialogButtonBox_setOrientation(box, 1);
    XDialogButtonBox_setCenterButtons(box, false);

    /* 父子所有权：盒析构带走盒自建标准按钮（此处仅断言不崩溃并回收）。 */
    XClassDelete((XClass*)box);
}

/** @brief 带参构造 init_full（对标 QDialogButtonBox(StandardButtons,
 *         Qt::Orientation, QWidget*)）。 */
XQ_TEST(XDialogButtonBox, initFull)
{
    XDialogButtonBox box;
    XDialogButtonBox_init_full(&box,
                               (int)(XDialogButtonBoxStandard_Ok |
                                     XDialogButtonBoxStandard_Cancel),
                               2, NULL, 0);
    XQ_EQ_I64(XDialogButtonBox_orientation(&box), 2);
    XQ_EQ_I64(dbb_count(&box), 2);
    XQ_CHECK(XDialogButtonBox_button(&box,
                                     XDialogButtonBoxStandard_Ok) != NULL);
    XQ_CHECK(XDialogButtonBox_button(&box,
                                     XDialogButtonBoxStandard_Cancel) != NULL);
    XClassDeinit(&box);
}

/** @brief P0-E5：buttons() 按角色分桶拼接（对标 Qt
 *         QDialogButtonBoxPrivate::visibleButtons，qdialogbuttonbox.cpp
 *         :670-680：`for (int i = 0; i < NRoles; ++i) append(buttonLists[i])`
 *         ——不是登记序）。
 *         角色数值：Accept=0/Reject=1/Destructive=2/Action=3/Help=4。
 *         构造登记序 Reject(Cancel) → Action → Help → Accept(Ok)，期望
 *         按 Role 升序：Accept(Ok) → Reject(Cancel) → Action → Help。 */
XQ_TEST(XDialogButtonBox, buttonsOrderedByRole)
{
    XDialogButtonBox* box = XDialogButtonBox_create(NULL, 0);
    const XVector* members;
    XPushButton* cancelBtn;
    XPushButton* actionBtn;
    XPushButton* helpBtn;
    XPushButton* okBtn;
    XQ_REQUIRE(box != NULL);

    /* 登记序刻意打乱角色顺序（Reject → Action → Help → Accept）。 */
    cancelBtn = XDialogButtonBox_addButton_3(box,
                                             XDialogButtonBoxStandard_Cancel);
    actionBtn = XDialogButtonBox_addButton_2(box, "动作",
                                             XDialogButtonBoxRole_ActionRole);
    helpBtn = XDialogButtonBox_addButton_2(box, "帮助",
                                           XDialogButtonBoxRole_HelpRole);
    okBtn = XDialogButtonBox_addButton_3(box, XDialogButtonBoxStandard_Ok);
    XQ_REQUIRE(cancelBtn && actionBtn && helpBtn && okBtn);

    members = XDialogButtonBox_buttons(box);
    XQ_REQUIRE(members != NULL);
    XQ_EQ_I64((int)XVector_size_base((const XContainer*)members), 4);
    /* Role 升序桶序 ⇒ Accept(Ok) → Reject(Cancel) → Action → Help。 */
    XQ_CHECK(*(XAbstractButton**)XVector_at_base(members, 0) ==
             (XAbstractButton*)okBtn);
    XQ_CHECK(*(XAbstractButton**)XVector_at_base(members, 1) ==
             (XAbstractButton*)cancelBtn);
    XQ_CHECK(*(XAbstractButton**)XVector_at_base(members, 2) ==
             (XAbstractButton*)actionBtn);
    XQ_CHECK(*(XAbstractButton**)XVector_at_base(members, 3) ==
             (XAbstractButton*)helpBtn);

    /* 桶内保持登记序（同角色两颗：先登记者在前）。 */
    {
        XPushButton* ok2 = XDialogButtonBox_addButton_2(
            box, "确定2", XDialogButtonBoxRole_AcceptRole);
        XQ_REQUIRE(ok2 != NULL);
        members = XDialogButtonBox_buttons(box);
        XQ_EQ_I64((int)XVector_size_base((const XContainer*)members), 5);
        XQ_CHECK(*(XAbstractButton**)XVector_at_base(members, 0) ==
                 (XAbstractButton*)okBtn);
        XQ_CHECK(*(XAbstractButton**)XVector_at_base(members, 1) ==
                 (XAbstractButton*)ok2);
    }

    XClassDelete((XClass*)box);
}

/** @brief P0-E4：Show 时把首个 AcceptRole 按钮置 default（对标
 *         QDialogButtonBoxPrivate::ensureFirstAcceptIsDefault，
 *         qdialogbuttonbox.cpp:996-1042；event() 的 Show 分支 :1060-1061）。
 *         - 无既有 default ⇒ 首 Accept 按钮 isDefault()==true；
 *         - 已有**其它**按钮 explicit default ⇒ 不抢（Qt 的 hasDefault
 *           分支）。 */
XQ_TEST(XDialogButtonBox, firstAcceptBecomesDefaultOnShow)
{
    XDialogButtonBox* box = XDialogButtonBox_create(NULL, 0);
    XPushButton* rejectBtn;
    XPushButton* acceptBtn;
    XQ_REQUIRE(box != NULL);

    /* 登记序 Reject 先、Accept 后：Qt 只看 AcceptRole 桶首。 */
    rejectBtn = XDialogButtonBox_addButton_3(box,
                                             XDialogButtonBoxStandard_Cancel);
    acceptBtn = XDialogButtonBox_addButton_3(box,
                                             XDialogButtonBoxStandard_Ok);
    XQ_REQUIRE(rejectBtn && acceptBtn);
    XQ_CHECK(!XPushButton_isDefault(acceptBtn));

    /* 显示 ⇒ Show 槽收口 default。 */
    XWidget_show((XWidget*)box);
    XQ_CHECK(XWidget_isVisible((XWidget*)box));
    XQ_CHECK(XPushButton_isDefault(acceptBtn));
    XQ_CHECK(!XPushButton_isDefault(rejectBtn));
    XWidget_hide((XWidget*)box);

    /* 已有其它 explicit default（Reject 按钮）⇒ 不抢（Qt hasDefault
     * 分支）。 */
    {
        XDialogButtonBox* box2 = XDialogButtonBox_create(NULL, 0);
        XPushButton* r2;
        XPushButton* a2;
        XQ_REQUIRE(box2 != NULL);
        r2 = XDialogButtonBox_addButton_3(box2, XDialogButtonBoxStandard_Cancel);
        a2 = XDialogButtonBox_addButton_3(box2, XDialogButtonBoxStandard_Ok);
        XQ_REQUIRE(r2 && a2);
        XPushButton_setDefault(r2, true);
        XWidget_show((XWidget*)box2);
        XQ_CHECK(XPushButton_isDefault(r2));
        XQ_CHECK(!XPushButton_isDefault(a2));
        XWidget_hide((XWidget*)box2);
        XClassDelete((XClass*)box2);
    }

    /* 没有 AcceptRole 成员 ⇒ 不设 default（Qt：桶空即 return）。 */
    {
        XDialogButtonBox* box3 = XDialogButtonBox_create(NULL, 0);
        XPushButton* r3;
        XQ_REQUIRE(box3 != NULL);
        r3 = XDialogButtonBox_addButton_3(box3, XDialogButtonBoxStandard_Cancel);
        XQ_REQUIRE(r3 != NULL);
        XWidget_show((XWidget*)box3);
        XQ_CHECK(!XPushButton_isDefault(r3));
        XWidget_hide((XWidget*)box3);
        XClassDelete((XClass*)box3);
    }

    XClassDelete((XClass*)box);
}

/* ==================== clear 释放口径（偏差收口批 2026-11-27） ==================== */

/** @brief clear() 返回瞬间已销毁的按钮数（在 clear 之后**同一拍**取样的
 *         可观察点）。Qt 口径：clear 里对每枚按钮立即 `delete button`
 *         （qdialogbuttonbox.cpp:642-657），所以槽内调用也应当在 clear
 *         返回那一刻就看见该按钮已析构；旧口径（发射中走 deleteLater）
 *         此处只能读到 0。 */
static int dbbc_goneInsideClear = -1;
static int dbbc_goneCount = 0;
/** @brief 当前用例的"被测按钮"指针（仅供盒 clicked 槽做**指针值**比对，
 *         供调用方确认 clicked(button) 的参数确实是那枚按钮）。 */
static XAbstractButton* g_dbbc_probeButton = NULL;

static void dbbc_goneSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++dbbc_goneCount;
}

/** @brief 槽内 clear（连在**按钮** clicked 上：Direct）。 */
static void dbbc_clearSlot(XObject* receiver, XVarList* args)
{
    (void)args;
    XDialogButtonBox_clear((XDialogButtonBox*)receiver);
    dbbc_goneInsideClear = dbbc_goneCount;
}

/** @brief 槽内 clear（连在**盒** clicked 上：QDialog 里 accepted/rejected
 *         处理顺带清空按钮盒的常见形态，此时桥接自己的槽还在栈上）。 */
static int dbbc_seenArgIsButton = 0;
static void dbbc_clearSlotFromBoxClicked(XObject* receiver, XVarList* args)
{
    /* 盒 clicked 的唯一参数是那枚按钮的借用指针；此处只做指针值比较，
     * 不解引用（clear 之后它已释放）。 */
    if (args) {
        XVarList_args_1(args, XAbstractButton*, argButton);
        if ((const void*)argButton == (const void*)g_dbbc_probeButton)
            dbbc_seenArgIsButton = 1;
    }
    XDialogButtonBox_clear((XDialogButtonBox*)receiver);
    dbbc_goneInsideClear = dbbc_goneCount;
}

/** @brief clear 的释放路径锁（Qt 6.8.3 qdialogbuttonbox.cpp:642-657：全部
 *         按钮走**同一**立即 `delete button`）：
 *         ① 空闲调用：clear 返回即全部释放、成员表清空（无须排事件）；
 *         ② 标准按钮与用户按钮同一路径；
 *         ③ **发射中**调用（连在按钮 clicked 上的槽里 clear）：不崩，
 *            且 clear 返回那一拍按钮**已**释放（单一路径；旧 deleteLater
 *            分流在此读到 0）；
 *         ④ 发射返回后对象仍只释放一次（不重复、不泄漏）。 */
XQ_TEST(XDialogButtonBox, clearUsesSingleImmediateReleasePath)
{
    XDialogButtonBox* box = XDialogButtonBox_create(NULL, 0);
    XPushButton* b1;
    XPushButton* b2;
    XQ_REQUIRE(box != NULL);

    b1 = XPushButton_create(NULL, 0);
    b2 = XPushButton_create(NULL, 0);
    XQ_REQUIRE(b1 != NULL && b2 != NULL);
    XDialogButtonBox_addButton(box, (XAbstractButton*)b1,
                               XDialogButtonBoxRole_ActionRole);
    XDialogButtonBox_addButton(box, (XAbstractButton*)b2,
                               XDialogButtonBoxRole_ActionRole);
    dbbc_goneCount = 0;
    XObject_connect((XObject*)b1, XSignal(XObject_destroyed_signal),
                    (XObject*)box, dbbc_goneSlot, XConnectionType_Direct);
    XObject_connect((XObject*)b2, XSignal(XObject_destroyed_signal),
                    (XObject*)box, dbbc_goneSlot, XConnectionType_Direct);

    /* ① 空闲 clear：返回即已删除（不经事件循环）。 */
    XDialogButtonBox_clear(box);
    XQ_EQ_I64(dbbc_goneCount, 2);
    XQ_EQ_I64(dbb_count(box), 0);

    /* ② 标准按钮同样走立即路径（盒自建按钮与用户按钮不分开处置）。 */
    {
        XPushButton* ok = XDialogButtonBox_addButton_3(
            box, XDialogButtonBoxStandard_Ok);
        XPushButton* cancel = XDialogButtonBox_addButton_3(
            box, XDialogButtonBoxStandard_Cancel);
        XQ_REQUIRE(ok != NULL && cancel != NULL);
        dbbc_goneCount = 0;
        XObject_connect((XObject*)ok, XSignal(XObject_destroyed_signal),
                        (XObject*)box, dbbc_goneSlot, XConnectionType_Direct);
        XObject_connect((XObject*)cancel,
                        XSignal(XObject_destroyed_signal),
                        (XObject*)box, dbbc_goneSlot, XConnectionType_Direct);
        XDialogButtonBox_clear(box);
        XQ_EQ_I64(dbbc_goneCount, 2);
        XQ_EQ_I64(dbb_count(box), 0);
        XQ_EQ_I64(XDialogButtonBox_standardButtons(box), 0);
    }

    /* ③ 发射中 clear（连在按钮 clicked 上）：clear 返回那一拍按钮已释放；
     *    click() 返回后恰好销毁一次，且盒内无残留成员。 */
    {
        XPushButton* b3 = XPushButton_create(NULL, 0);
        XQ_REQUIRE(b3 != NULL);
        XDialogButtonBox_addButton(box, (XAbstractButton*)b3,
                                   XDialogButtonBoxRole_ActionRole);
        dbbc_goneCount = 0;
        dbbc_goneInsideClear = -1;
        g_dbbc_probeButton = b3;
        XObject_connect((XObject*)b3, XSignal(XObject_destroyed_signal),
                        (XObject*)box, dbbc_goneSlot, XConnectionType_Direct);
        /* 槽内 clear：直连 clicked 到一个调 clear 的槽（Direct）。
         * 注意连接顺序：addButton 先接桥接、这里后接 clear 槽，故桥接
         * 槽先跑完（Qt 侧同序），clear 落在按钮的 clicked 发射帧内。 */
        XObject_connect((XObject*)b3, XSignal(XAbstractButton_clicked_signal),
                        (XObject*)box, dbbc_clearSlot, XConnectionType_Direct);
        XAbstractButton_click((XAbstractButton*)b3);
        /* 关键判据：clear 返回瞬间已销毁（单一立即路径），不是 0。 */
        XQ_EQ_I64(dbbc_goneInsideClear, 1);
        XQ_EQ_I64(dbbc_goneCount, 1);
        XQ_EQ_I64(dbb_count(box), 0);
    }

    /* ④ 排空事件：仍只销毁一次（桥接的内部延迟回收不重复删按钮）。 */
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_EQ_I64(dbbc_goneCount, 1);
    XQ_EQ_I64(dbb_count(box), 0);

    /* ⑤ 发射中 clear 的另一形态：槽连在**盒** clicked 上（桥接槽仍在栈上）。
     *    角色信号应按点击当时的角色照发（Qt 实测：clicked 槽删掉按钮后
     *    仍发 accepted——角色在 :878 先取定、clicked 后按 :886-899 发），
     *    且 clear 返回即已释放。 */
    {
        XPushButton* b4 = XPushButton_create(NULL, 0);
        XQ_REQUIRE(b4 != NULL);
        XDialogButtonBox_addButton(box, (XAbstractButton*)b4,
                                   XDialogButtonBoxRole_AcceptRole);
        dbbc_goneCount = 0;
        dbbc_goneInsideClear = -1;
        dbbc_seenArgIsButton = 0;
        g_dbbc_probeButton = b4;
        dbb_sigReset();
        XObject_connect((XObject*)b4, XSignal(XObject_destroyed_signal),
                        (XObject*)box, dbbc_goneSlot, XConnectionType_Direct);
        XObject_connect((XObject*)box,
                        XSignal(XDialogButtonBox_clicked_signal),
                        (XObject*)box, dbbc_clearSlotFromBoxClicked,
                        XConnectionType_Direct);
        XObject_connect((XObject*)box,
                        XSignal(XDialogButtonBox_accepted_signal),
                        (XObject*)box, dbb_acceptedSlot,
                        XConnectionType_Direct);
        XAbstractButton_click((XAbstractButton*)b4);
        XQ_EQ_I64(dbbc_seenArgIsButton, 1);   /* clicked(button) 收到的是本按钮 */
        XQ_EQ_I64(dbbc_goneInsideClear, 1);   /* clear 返回即已释放 */
        XQ_EQ_I64(dbbc_goneCount, 1);
        XQ_EQ_I64(dbb_count(box), 0);
        XQ_EQ_I64(dbb_accepted, 1);           /* 角色信号照发（Qt 同口径） */
    }

    /* ⑥ 收尾排空：⑤ 里被延迟回收的**桥接**（内部对象）在此时释放，
     *    按钮侧仍只销毁一次（不重复删）。 */
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_EQ_I64(dbbc_goneCount, 1);
    XQ_EQ_I64(dbb_count(box), 0);

    XClassDelete((XClass*)box);
}

/* ==================== clear 销毁顺序锁（2026-12-03 对齐） ==================== */

/** @brief 销毁顺序探针按钮：XPushButton 派生，EXClass_Deinit 槽把
 *         「角色 + 桶内登记序号」追加进静态日志。
 *  @details Qt 6.8.3 的 clear（qdialogbuttonbox.cpp:642-657）按 ButtonRole
 *           桶**升序**（:648 `for (int i = 0; i < NRoles; ++i)`）、桶内
 *           **登记正序**（:650 `for (auto button : std::as_const(list))`）
 *           逐个 `delete button`（:653）——本探针让该销毁顺序成为可观测
 *           事实（`delete` 本身只能由析构槽观察）。 */
XCLASS_DEFINE_BEGING(XDBOrderProbeButton)
XCLASS_DEFINE_EXTEND_END(XDBOrderProbeButton, XPushButton)

typedef struct XDBOrderProbeButton
{
    XPushButton m_base; /**< 基类；必须第一个。 */
    int m_role;         /**< 登记角色（XDialogButtonBoxRole 值）。 */
    int m_regOrder;     /**< 桶内登记序号（0 起，按 addButton 先后）。 */
} XDBOrderProbeButton;

#define XDB_ORDER_LOG_MAX 16
static int s_orderLogRole[XDB_ORDER_LOG_MAX];
static int s_orderLogOrder[XDB_ORDER_LOG_MAX];
static int s_orderLogCount = 0;
static int s_orderProbeAlive = 0;

static void xdbOrderProbe_deinit(XDBOrderProbeButton* self)
{
    if (self) {
        if (s_orderLogCount < XDB_ORDER_LOG_MAX) {
            s_orderLogRole[s_orderLogCount] = self->m_role;
            s_orderLogOrder[s_orderLogCount] = self->m_regOrder;
        }
        ++s_orderLogCount;
        --s_orderProbeAlive;
    }
    /* 回落父类（XPushButton）Deinit：菜单摘链 + XAbstractButton/XWidget
     * 资源回收（_base 契约：派生槽内回落父类必须 XClass_Deinit_Parent）。 */
    XClass_Deinit_Parent(XPushButton, (XPushButton*)self);
}

static XVtable* XDBOrderProbeButton_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XDBOrderProbeButton)
    XVTABLE_INHERIT_XCLASS(XPushButton);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xdbOrderProbe_deinit);
    return XVTABLE_DEFAULT;
}

/** @brief 堆上创建顺序探针（盒 clear 负责删除；用例自带兜底释放）。 */
static XDBOrderProbeButton* xdbOrderProbeCreate(int role, int regOrder)
{
    XDBOrderProbeButton* p =
        (XDBOrderProbeButton*)XMemory_malloc(sizeof(*p),
                                             XCLASS_DEFAULT_MEMORY_TYPE);
    if (!p) return NULL;
    XMemset(p, 0, sizeof(*p));
    XPushButton_init(&p->m_base, NULL, 0);
    XClassSetVtable(p, XDBOrderProbeButton);
    Set_Class_Memory(p, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(p, true);
    p->m_role = role;
    p->m_regOrder = regOrder;
    ++s_orderProbeAlive;
    return p;
}

/** @brief clear 销毁顺序 = ButtonRole **升序** + 桶内**登记正序**
 *         （Qt 6.8.3 qdialogbuttonbox.cpp:648-656：外层角色桶升序、内层
 *         `for (auto button : list)` 登记序 `delete button`；桶在
 *         visibleButtons :670-680 也是同序拼接）。
 *         登记序刻意打乱角色序，且 Accept/Reject 两桶各两枚：
 *           reg0 Reject(r0) → reg1 Accept(a0) → reg2 Help(h0) →
 *           reg3 Accept(a1) → reg4 Reject(r1) → reg5 Destructive(d0)
 *         稳定分桶后成员表（buttons()）为
 *           Accept(a0,a1) → Reject(r0,r1) → Destructive(d0) → Help(h0)
 *         ⇒ Qt 的 Deinit 日志顺序应为
 *           (Accept,0) (Accept,1) (Reject,0) (Reject,1)
 *           (Destructive,0) (Help,0)。
 *         旧实现从表尾倒序删（角色降序、桶内逆序）：
 *           (Help,0) (Destructive,0) (Reject,1) (Reject,0)
 *           (Accept,1) (Accept,0) —— 本用例首条角色断言即红（A/B 取证
 *           见返回说明）。
 *         同时保留既有立即释放语义：clear 返回那一拍全部析构完成
 *         （与 clearUsesSingleImmediateReleasePath 同口径）。 */
XQ_TEST(XDialogButtonBox, clearDeletesInRoleAscendingRegistrationOrder)
{
    XDialogButtonBox* box = XDialogButtonBox_create(NULL, 0);
    XDBOrderProbeButton* r0;
    XDBOrderProbeButton* a0;
    XDBOrderProbeButton* h0;
    XDBOrderProbeButton* a1;
    XDBOrderProbeButton* r1;
    XDBOrderProbeButton* d0;
    XQ_REQUIRE(box != NULL);

    s_orderLogCount = 0;
    s_orderProbeAlive = 0;

    r0 = xdbOrderProbeCreate((int)XDialogButtonBoxRole_RejectRole, 0);
    a0 = xdbOrderProbeCreate((int)XDialogButtonBoxRole_AcceptRole, 0);
    h0 = xdbOrderProbeCreate((int)XDialogButtonBoxRole_HelpRole, 0);
    a1 = xdbOrderProbeCreate((int)XDialogButtonBoxRole_AcceptRole, 1);
    r1 = xdbOrderProbeCreate((int)XDialogButtonBoxRole_RejectRole, 1);
    d0 = xdbOrderProbeCreate((int)XDialogButtonBoxRole_DestructiveRole, 0);
    XQ_REQUIRE(r0 && a0 && h0 && a1 && r1 && d0);

    XDialogButtonBox_addButton(box, (XAbstractButton*)r0,
                               XDialogButtonBoxRole_RejectRole);
    XDialogButtonBox_addButton(box, (XAbstractButton*)a0,
                               XDialogButtonBoxRole_AcceptRole);
    XDialogButtonBox_addButton(box, (XAbstractButton*)h0,
                               XDialogButtonBoxRole_HelpRole);
    XDialogButtonBox_addButton(box, (XAbstractButton*)a1,
                               XDialogButtonBoxRole_AcceptRole);
    XDialogButtonBox_addButton(box, (XAbstractButton*)r1,
                               XDialogButtonBoxRole_RejectRole);
    XDialogButtonBox_addButton(box, (XAbstractButton*)d0,
                               XDialogButtonBoxRole_DestructiveRole);
    XQ_EQ_I64(dbb_count(box), 6);
    XQ_EQ_I64(s_orderLogCount, 0); /* 登记不动按钮（未析构）。 */

    XDialogButtonBox_clear(box);

    /* 立即释放路径不变：clear 返回即全部析构、成员表已空。 */
    XQ_EQ_I64(s_orderLogCount, 6);
    XQ_EQ_I64(s_orderProbeAlive, 0);
    XQ_EQ_I64(dbb_count(box), 0);

    /* Qt 顺序：角色升序、桶内登记正序。 */
    XQ_EQ_I64(s_orderLogRole[0], (int)XDialogButtonBoxRole_AcceptRole);
    XQ_EQ_I64(s_orderLogOrder[0], 0);
    XQ_EQ_I64(s_orderLogRole[1], (int)XDialogButtonBoxRole_AcceptRole);
    XQ_EQ_I64(s_orderLogOrder[1], 1);
    XQ_EQ_I64(s_orderLogRole[2], (int)XDialogButtonBoxRole_RejectRole);
    XQ_EQ_I64(s_orderLogOrder[2], 0);
    XQ_EQ_I64(s_orderLogRole[3], (int)XDialogButtonBoxRole_RejectRole);
    XQ_EQ_I64(s_orderLogOrder[3], 1);
    XQ_EQ_I64(s_orderLogRole[4], (int)XDialogButtonBoxRole_DestructiveRole);
    XQ_EQ_I64(s_orderLogOrder[4], 0);
    XQ_EQ_I64(s_orderLogRole[5], (int)XDialogButtonBoxRole_HelpRole);
    XQ_EQ_I64(s_orderLogOrder[5], 0);

    XClassDelete((XClass*)box);
}

/* ==================== SP-01：hiddenButtons 隐藏成员层 ==================== */
/** @brief 隐藏成员语义（对齐 Qt 6.8 qdialogbuttonbox.cpp:925-936 +
 *         :731-760 HideEvent 分支）：
 *         ① Hide ⇒ 移出角色桶（buttons() 改为**尾部追加**仍列出，SP-02
 *            allButtons 口径）、buttonRole 仍报、父仍是盒；
 *         ② Show ⇒ 按原角色回表；
 *         ③ 标准按钮隐藏 ⇒ standardButtons()/standardButton() 保留；
 *         ④ 隐藏后 clear() ⇒ 可见按钮全删、隐藏者存活**且仍在 buttons()**
 *            （Qt clear 只遍历角色桶、不触 hiddenButtons，qdialogbuttonbox
 *            .cpp:642-657）；盒析构时隐藏者随子级联回收。 */
XQ_TEST(XDialogButtonBox, hiddenButtonLayer)
{
    XDialogButtonBox* box = XDialogButtonBox_create(NULL, 0);
    XPushButton* a;
    XPushButton* b;
    XPushButton* c;
    XPushButton* ok;
    XQ_REQUIRE(box != NULL);
    a = XPushButton_create((XWidget*)box, 0);
    b = XPushButton_create((XWidget*)box, 0);
    c = XPushButton_create((XWidget*)box, 0);
    XQ_REQUIRE(a != NULL && b != NULL && c != NULL);
    XDialogButtonBox_addButton(box, (XAbstractButton*)a,
                               XDialogButtonBoxRole_AcceptRole);
    XDialogButtonBox_addButton(box, (XAbstractButton*)b,
                               XDialogButtonBoxRole_RejectRole);
    XDialogButtonBox_addButton(box, (XAbstractButton*)c,
                               XDialogButtonBoxRole_HelpRole);
    XQ_EQ_I64(dbb_count(box), 3);
    /* 〔SP-01 测试前提〕Hide 跟踪以「可见→隐藏」事件为触发（Qt 的
     * HideToParent 同款）：先显式显示盒，让子按钮获得生效可见，
     * 否则对从未显示过的控件 hide 不派发 HIDE（同值可见早退）。 */
    XWidget_show((XWidget*)box);
    XQ_CHECK(XWidget_isVisible((XWidget*)b));

    /* ① Hide：buttons() 仍列出（〔SP-02 订正〕旧口径断 2 = 只含可见，
     *    与 Qt allButtons 的增员语义不符——hide 成员改列尾部不减员）、
     *    角色仍可查、父保持为盒（Qt HideEvent 分支不置 parent 0）。 */
    XWidget_hide((XWidget*)b);
    XQ_EQ_I64(dbb_count(box), 3);
    XQ_EQ_I64((int)XDialogButtonBox_buttonRole(box, (XAbstractButton*)b),
              (int)XDialogButtonBoxRole_RejectRole);
    XQ_CHECK_MSG(XWidget_parentWidget((XWidget*)b) == (XWidget*)box,
                 "隐藏成员父仍应是盒（Qt HideEvent 不置 parent 0）");

    /* ② Show：回表且角色不变。 */
    XWidget_show((XWidget*)b);
    XQ_EQ_I64(dbb_count(box), 3);
    XQ_EQ_I64((int)XDialogButtonBox_buttonRole(box, (XAbstractButton*)b),
              (int)XDialogButtonBoxRole_RejectRole);

    /* ③ 标准按钮隐藏：standardButtons/standardButton 保留（Qt
     *    standardButtonMap 在 HideEvent 分支不清）。 */
    ok = XDialogButtonBox_addButton_3(box, XDialogButtonBoxStandard_Ok);
    XQ_REQUIRE(ok != NULL);
    XQ_CHECK((XDialogButtonBox_standardButtons(box) &
              (int)XDialogButtonBoxStandard_Ok) != 0);
    XWidget_hide((XWidget*)ok);
    XQ_CHECK_MSG((XDialogButtonBox_standardButtons(box) &
                  (int)XDialogButtonBoxStandard_Ok) != 0,
                 "隐藏的标准按钮仍应计入 standardButtons（Qt 同位）");
    XQ_EQ_I64((int)XDialogButtonBox_standardButton(box,
                                                   (XAbstractButton*)ok),
              (int)XDialogButtonBoxStandard_Ok);
    XWidget_show((XWidget*)ok);

    /* ④ 隐藏一枚后 clear：可见按钮全删、隐藏者存活且角色仍可查
     *    （Qt clear 只遍历 NRoles 桶，隐藏桶不删）。
     *    〔SP-02 订正〕旧口径断 hide 后 3 / clear 后 0 = buttons() 只含
     *    可见；Qt buttons()=allButtons()（qdialogbuttonbox.cpp:681-688）
     *    隐藏者尾部追加 ⇒ hide 后 4（a、b、ok 可见 + 隐藏的 c）、
     *    clear 后 1（只剩隐藏的 c）。 */
    XWidget_hide((XWidget*)c);
    XQ_EQ_I64(dbb_count(box), 4);
    XDialogButtonBox_clear(box);
    XQ_EQ_I64(dbb_count(box), 1);
    XQ_EQ_I64((int)XDialogButtonBox_buttonRole(box, (XAbstractButton*)c),
              (int)XDialogButtonBoxRole_HelpRole);

    /* 隐藏者随盒析构回收（父仍是盒 ⇒ 子级联释放，无需单独删）。 */
    XClassDelete((XClass*)box);
}

/* ==================== SP-02：buttons() 全量视图（allButtons 层） ==================== */

/** @brief buttons() 含隐藏成员且尾部追加（对齐 Qt 6.8
 *         QDialogButtonBox::buttons() → QDialogButtonBoxPrivate::allButtons，
 *         qdialogbuttonbox.cpp:664-668 + :681-688：
 *         `ret(visibleButtons()); for (hiddenButtons) ret.push_back(it.first)`
 *         ——Qt 文档 "Returns a list of all buttons that have been added to
 *         the button box"，hide 不减员只改列位；qdialogbuttonbox.h:99 的
 *         文档注 \sa buttonRole() 也以隐藏者可查（buttonRole :706 回查
 *         hiddenButtons）为前提）。
 *         角色数值：Accept=0/Reject=1/Help=4 ⇒ 可见桶序 [A,R,H]。
 *         旧口径（buttons()==m_buttons 只含可见）在本用例首条计数断言即红
 *         （hide 后旧读 2、新读 3）；顺序断言杀掉"隐藏成员留在原桶位"的
 *         中间态实现（Qt 的隐藏段恒在**尾部**）。 */
XQ_TEST(XDialogButtonBox, buttonsIncludesHiddenAtTail)
{
    XDialogButtonBox* box = XDialogButtonBox_create(NULL, 0);
    const XVector* v;
    XPushButton* a;
    XPushButton* r;
    XPushButton* h;
    XQ_REQUIRE(box != NULL);
    /* 登记序 A(Accept) -> R(Reject) -> H(Help)：分桶后可见序 [A,R,H]。 */
    a = XDialogButtonBox_addButton_2(box, "A",
                                     XDialogButtonBoxRole_AcceptRole);
    r = XDialogButtonBox_addButton_2(box, "R",
                                     XDialogButtonBoxRole_RejectRole);
    h = XDialogButtonBox_addButton_2(box, "H",
                                     XDialogButtonBoxRole_HelpRole);
    XQ_REQUIRE(a != NULL && r != NULL && h != NULL);
    /* 〔SP-01 测试前提〕Hide 跟踪以「可见->隐藏」事件为触发：先显示盒。 */
    XWidget_show((XWidget*)box);
    XQ_CHECK(XWidget_isVisible((XWidget*)r));
    XQ_EQ_I64(dbb_count(box), 3);
    XQ_CHECK(XDialogButtonBox_buttons(box) ==
             XDialogButtonBox_buttons(box)); /* 借用指针：同一内部视图。 */

    /* ① hide(R)：计数不变（3；旧口径读 2 即红），R 从桶位移到尾部。
     *    Qt allButtons = visibleButtons() + hiddenButtons 尾部追加。 */
    XWidget_hide((XWidget*)r);
    v = XDialogButtonBox_buttons(box);
    XQ_EQ_I64((int)XVector_size_base((const XContainer*)v), 3);
    XQ_CHECK(*(XAbstractButton**)XVector_at_base(v, 0) ==
             (XAbstractButton*)a);
    XQ_CHECK(*(XAbstractButton**)XVector_at_base(v, 1) ==
             (XAbstractButton*)h);
    XQ_CHECK(*(XAbstractButton**)XVector_at_base(v, 2) ==
             (XAbstractButton*)r);

    /* ② hide(A)：隐藏段按隐藏次序尾部追加（R 先 A 后），可见段只剩 H。 */
    XWidget_hide((XWidget*)a);
    v = XDialogButtonBox_buttons(box);
    XQ_EQ_I64((int)XVector_size_base((const XContainer*)v), 3);
    XQ_CHECK(*(XAbstractButton**)XVector_at_base(v, 0) ==
             (XAbstractButton*)h);
    XQ_CHECK(*(XAbstractButton**)XVector_at_base(v, 1) ==
             (XAbstractButton*)r);
    XQ_CHECK(*(XAbstractButton**)XVector_at_base(v, 2) ==
             (XAbstractButton*)a);

    /* ③ show(A)：回 Accept 桶首（可见段恢复桶序），R 仍在隐藏段尾部。 */
    XWidget_show((XWidget*)a);
    v = XDialogButtonBox_buttons(box);
    XQ_EQ_I64((int)XVector_size_base((const XContainer*)v), 3);
    XQ_CHECK(*(XAbstractButton**)XVector_at_base(v, 0) ==
             (XAbstractButton*)a);
    XQ_CHECK(*(XAbstractButton**)XVector_at_base(v, 1) ==
             (XAbstractButton*)h);
    XQ_CHECK(*(XAbstractButton**)XVector_at_base(v, 2) ==
             (XAbstractButton*)r);

    /* ④ show(R)：全员可见，桶序完全恢复 [A,R,H]（隐藏表已空）。 */
    XWidget_show((XWidget*)r);
    v = XDialogButtonBox_buttons(box);
    XQ_EQ_I64((int)XVector_size_base((const XContainer*)v), 3);
    XQ_CHECK(*(XAbstractButton**)XVector_at_base(v, 0) ==
             (XAbstractButton*)a);
    XQ_CHECK(*(XAbstractButton**)XVector_at_base(v, 1) ==
             (XAbstractButton*)r);
    XQ_CHECK(*(XAbstractButton**)XVector_at_base(v, 2) ==
             (XAbstractButton*)h);

    /* ⑤ removeButton 是真摘除（Qt removeButton 同时清角色桶与
     *    hiddenButtons，qdialogbuttonbox.cpp:736-739）：从视图消失。 */
    XDialogButtonBox_removeButton(box, (XAbstractButton*)r);
    XQ_EQ_I64(dbb_count(box), 2);
    XClassDelete((XClass*)r); /* removeButton 已摘父归还调用方。 */

    /* ⑥ hide + clear：clear 只删角色桶（不触隐藏表，qdialogbuttonbox
     *    .cpp:642-657 无 hiddenButtons 清理）⇒ buttons() 只剩隐藏的 H
     *    （旧口径读 0 即红）。 */
    XWidget_hide((XWidget*)h);
    XQ_EQ_I64(dbb_count(box), 2); /* A 可见 + H 隐藏 */
    XDialogButtonBox_clear(box);
    v = XDialogButtonBox_buttons(box);
    XQ_EQ_I64((int)XVector_size_base((const XContainer*)v), 1);
    XQ_CHECK(*(XAbstractButton**)XVector_at_base(v, 0) ==
             (XAbstractButton*)h);
    XQ_EQ_I64((int)XDialogButtonBox_buttonRole(box, (XAbstractButton*)h),
              (int)XDialogButtonBoxRole_HelpRole);

    /* ⑦ clear 后再登记：视图同步收口（成员进可见段，隐藏的 H 仍在尾部）。 */
    {
        XPushButton* a2 = XDialogButtonBox_addButton_2(
            box, "A2", XDialogButtonBoxRole_AcceptRole);
        XQ_REQUIRE(a2 != NULL);
        v = XDialogButtonBox_buttons(box);
        XQ_EQ_I64((int)XVector_size_base((const XContainer*)v), 2);
        XQ_CHECK(*(XAbstractButton**)XVector_at_base(v, 0) ==
                 (XAbstractButton*)a2);
        XQ_CHECK(*(XAbstractButton**)XVector_at_base(v, 1) ==
                 (XAbstractButton*)h);
    }

    /* 隐藏的 H 父仍是盒，随盒析构级联回收（A2 由盒自建同批带走）。 */
    XClassDelete((XClass*)box);
}

/* ==================== setStandardButtons 同步释放口径（DIALOGBUTTONBOX2 审计修复） ==================== */

/** @brief setStandardButtons 重设标准按钮时对旧标准按钮走**同步**释放
 *         （对标 Qt 6.8.3 qdialogbuttonbox.cpp:825-827
 *         `const auto oldButtons = d->standardButtonMap.keys();
 *          d->standardButtonMap.clear(); qDeleteAll(oldButtons);`），不再像
 *         旧口径 XObject_deleteLater 那样拖到下一事件循环拍（旧按钮同拍内
 *         仍在对象树、可被默认按钮遍历命中——F2 登记的相邻偏差源头）。
 *         判据（旧实现必红）：
 *         ① 函数返回那一刻旧标准按钮已析构，无需排事件；
 *         ② 排空事件后不重复析构（桥接延迟回收不二次删按钮）；
 *         ③ 用户经 addButton 登记的按钮不在删除之列（只删标准按钮）；
 *         ④ setStandardButtons(0) 同样同步清空并释放。 */
XQ_TEST(XDialogButtonBox, setStandardButtonsDeletesOldStandardsSync)
{
    XDialogButtonBox* box = XDialogButtonBox_create(NULL, 0);
    XPushButton* ok;
    XPushButton* cancel;
    XPushButton* custom;
    XQ_REQUIRE(box != NULL);

    /* 首设 Ok|Cancel，另登记一枚用户按钮（ActionRole）。 */
    XDialogButtonBox_setStandardButtons(
        box, (int)(XDialogButtonBoxStandard_Ok |
                   XDialogButtonBoxStandard_Cancel));
    ok = XDialogButtonBox_button(box, XDialogButtonBoxStandard_Ok);
    cancel = XDialogButtonBox_button(box, XDialogButtonBoxStandard_Cancel);
    XQ_REQUIRE(ok != NULL && cancel != NULL);
    custom = XPushButton_create(NULL, 0);
    XQ_REQUIRE(custom != NULL);
    XDialogButtonBox_addButton(box, (XAbstractButton*)custom,
                               XDialogButtonBoxRole_ActionRole);
    XQ_EQ_I64(dbb_count(box), 3);

    /* ① 重设为 Ok：两枚旧标准按钮当拍同步释放。 */
    dbb_destroyed = 0;
    XObject_connect((XObject*)ok, XSignal(XObject_destroyed_signal),
                    (XObject*)box, dbb_destroyedSlot, XConnectionType_Direct);
    XObject_connect((XObject*)cancel, XSignal(XObject_destroyed_signal),
                    (XObject*)box, dbb_destroyedSlot, XConnectionType_Direct);
    XDialogButtonBox_setStandardButtons(
        box, (int)XDialogButtonBoxStandard_Ok);
    /* 关键：返回瞬间已析构==2。旧 deleteLater 口径此处读到 0 -> 红。 */
    XQ_EQ_I64(dbb_destroyed, 2);
    /* ③ 用户按钮存活、父仍是盒、角色不变；掩码只剩 Ok。 */
    XQ_EQ_I64((int)XDialogButtonBox_buttonRole(box,
                                               (XAbstractButton*)custom),
              (int)XDialogButtonBoxRole_ActionRole);
    XQ_CHECK(XWidget_parentWidget((XWidget*)custom) == (XWidget*)box);
    XQ_CHECK(XDialogButtonBox_button(box,
                                     XDialogButtonBoxStandard_Ok) != NULL);
    XQ_EQ_I64(XDialogButtonBox_standardButtons(box),
              (int)XDialogButtonBoxStandard_Ok);
    XQ_EQ_I64(dbb_count(box), 2);

    /* ② 排空事件：桥接延迟回收不二次删按钮，销毁计数保持 2。 */
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_EQ_I64(dbb_destroyed, 2);
    XQ_EQ_I64(dbb_count(box), 2);

    /* ④ setStandardButtons(0)：新 Ok 也同步释放，用户按钮仍在。 */
    {
        XPushButton* ok2 = XDialogButtonBox_button(
            box, XDialogButtonBoxStandard_Ok);
        XQ_REQUIRE(ok2 != NULL);
        dbb_destroyed = 0;
        XObject_connect((XObject*)ok2, XSignal(XObject_destroyed_signal),
                        (XObject*)box, dbb_destroyedSlot,
                        XConnectionType_Direct);
        XDialogButtonBox_setStandardButtons(box, 0);
        XQ_EQ_I64(dbb_destroyed, 1);
        XQ_EQ_I64(XDialogButtonBox_standardButtons(box), 0);
        XQ_EQ_I64(dbb_count(box), 1);
        XQ_EQ_I64((int)XDialogButtonBox_buttonRole(
                      box, (XAbstractButton*)custom),
                  (int)XDialogButtonBoxRole_ActionRole);
    }
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_EQ_I64(dbb_destroyed, 1);
    XQ_EQ_I64(dbb_count(box), 1);

    /* 自定义按钮父是盒，随盒析构回收。 */
    XClassDelete((XClass*)box);
}

#endif /* XGUI_ON && XWIDGET_ON && XPUSHBUTTON_ON && XDIALOGBUTTONBOX_ON */
