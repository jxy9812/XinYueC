/**
 * @file       XInputDialogAlignTest.c
 * @brief      XInputDialog × Qt 6.8 QInputDialog 对齐契约测试。
 * @details    对齐依据：/opt/Qt/6.8.3/gcc_64/include/QtWidgets/qinputdialog.h
 *             与 Qt 6.8 源码 src/widgets/dialogs/qinputdialog.cpp（jsdelivr
 *             v6.8.0 原文），关键行为用本机 Qt 6.8.0（QT_QPA_PLATFORM=
 *             offscreen）探针实测：
 *             - 值 setter 会切换 inputMode（setIntValue→IntInput、
 *               setDoubleValue→DoubleInput、setTextValue→TextInput，
 *               qinputdialog.cpp:690-707/768-773/884-889；实测 I1~I3）；
 *             - 值按当前范围钳位（QSpinBox/QDoubleSpinBox::setValue
 *               语义；实测默认范围 0..99 / 0..99.99 下
 *               setIntValue(500)→99、setDoubleValue(1234.5)→99.99）；
 *             - done(result!=0) 按当前模式发 textValueSelected/
 *               intValueSelected/doubleValueSelected，done(0) 不发
 *               （qinputdialog.cpp:1101-1121；实测 I4 顺序
 *               accepted→finished→textValueSelected、I5 无确认信号）。
 *
 *             **Qt 6.8 对齐项**（2026-11-11 由已登记偏差转为实现）：
 *             - 默认 int 范围 0..99、double 0..99.99（qinputdialog.cpp:
 *               786-830/894-940 的 `d->intSpinBox ? ... : 0` 分支；
 *               本机探针 I0 实测）；
 *             - labelText 缺省 "Enter a value:"（qinputdialog.cpp:
 *               203-207 ensureLayout 建 QLabel；探针 Z0）；
 *             - setVisible(true) 聚焦输入控件并全选（qinputdialog.cpp:
 *               1060-1080；探针 Z1/Z2：文本模式 QLineEdit 全选、整数/
 *               浮点模式自旋框聚焦）。静态便捷路径保留现场「点击输入框
 *               才弹虚拟键盘」裁定（m_suppressAutoFocus，见 XInputDialog.c
 *               xid_execDialog 注），实例 show() 路径按 Qt 语义。
 *
 *             **本批新增（2026-11-22，QInputDialog 虚函数/静态重载面）**：
 *             - sizeHint()/minimumSizeHint() 查询前先 ensureLayout
 *               （qinputdialog.cpp:1040-1055）——show 前查询即完成懒建，
 *               返回值与布局合计一致；
 *             - labelText() 先 ensureLayout（qinputdialog.cpp:569-573）
 *               ——查询即建标签/布局；
 *             - 静态 getText/getMultiLineText/getItem/getInt/getDouble 的
 *               flags 与 inputMethodHints 形参（qinputdialog.h:125-146 的
 *               非弃用重载）：`new QInputDialog(parent, flags)` +
 *               `setInputMethodHints(...)`（qinputdialog.cpp:1142-1147/
 *               1186-1195/1330-1342），输入控件经 Qt 的
 *               `inheritsInputMethodHints=1`（qinputdialog.cpp:234/249/263）
 *               取到同一提示。静态路径会阻塞 exec，用例以 20ms 定时器
 *               捕获父控件下的 XInputDialog 并 reject 收口、3s 兜底
 *               reject 反挂死（XFileDialogInstanceAlignTest 同款驱动）。
 *
 *             **本批新增（2026-11-26，getDouble 的 step 尾参）**：
 *             - XInputDialog_getDouble_4 承载 Qt 6.8 的 `double step = 1`
 *               （qinputdialog.h:143-146）；Qt 在 setDoubleDecimals/
 *               setDoubleRange/setDoubleValue 之后调 setDoubleStep(step)
 *               （qinputdialog.cpp:1286-1289）。
 *             - 锁 staticGetDoubleAppliesStep：step=0.5 ⇒ 捕获到的对话框
 *               doubleStep()==0.5（range/value/decimals 同批不受扰）；
 *               step=0（C 无缺省实参，作「不设」哨兵）与旧入口
 *               getDouble_3 ⇒ 缺省 1.0 不变；负值按
 *               QDoubleSpinBox::setSingleStep 钳 0。
 *
 *             **本批新增（2026-11-30，doubleStep 浮点步进消费）**：
 *             - doubleStep 的 Qt 语义是「值增减的步长」（qinputdialog.cpp:
 *               1355-1374 setDoubleStep → doubleSpinBox->setSingleStep）；
 *               本库浮点承载是行编辑（无 QDoubleSpinBox 等价物），此前
 *               step 只落存储、零消费。现由对话框作行编辑事件过滤器，
 *               DoubleInput 模式拦 Up/Down/PageUp/PageDown 按
 *               QAbstractSpinBox 步进语义改值（stepBy/bound/round）。
 *             - 锁 doubleStepStepsCarrierOnKeys（实例路径：步进/钳位/
 *               Ctrl×10/PageDown×10/decimals 舍入/未结算文本先解释/
 *               非法文本不步进/step=0 零变化/TextInput 不消费）+
 *               staticGetDoubleStepConsumedOnUpDown（静态便捷路径同点
 *               装配过滤器，同一消费实现）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XDIALOG_ON

#include "XInputDialog.h"
#include "XWidget_Protected.h" /* XWidget_applicationModalWidget（exec 期模态控件捕获）。 */
#include "XDialog.h"
#include "XWidget.h"
#include "XObject.h"
#include "XString.h"
#include "XStringList.h"
#include "XLineEdit.h"
#include "XSpinBox.h"
#include "XComboBox.h"
#include "XPlainTextEdit.h"
#include "XLabel.h"
#include "XBoxLayout.h"
#include "XLayout.h"
#include "XVarList.h"
#include "XClass.h"
#include "XMemory.h"
#include "XEvent.h"            /* XTimerEvent_timerId / XEvent_accept */
#include "XVector.h"           /* XObject_children 遍历（借用） */
#include "XCoreApplication.h"  /* sendPostedEvents：冲静态路径的 DeferredDelete */
#include "XWindow.h"           /* XWindowType_FramelessWindowHint */

static int g_xidTextSel;    /**< textValueSelected 次数。 */
static int g_xidIntSel;     /**< intValueSelected 次数。 */
static int g_xidDoubleSel;  /**< doubleValueSelected 次数。 */
static int g_xidIntChg;     /**< intValueChanged 次数。 */
static int g_xidLastInt;    /**< 最近 int 载荷。 */
static char g_xidText[64];  /**< 最近文本载荷（UTF-8）。 */

static void xidTextSelSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XString*, text);
    ++g_xidTextSel;
    {
        const char* utf8 = text ? XString_toUtf8(text) : "";
        snprintf(g_xidText, sizeof(g_xidText), "%s", utf8 ? utf8 : "");
    }
}

static void xidIntSelSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, value);
    ++g_xidIntSel;
    g_xidLastInt = value;
}

static void xidDoubleSelSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_xidDoubleSel;
}

static void xidIntChgSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, value);
    ++g_xidIntChg;
    g_xidLastInt = value;
}

/** @brief 清空计数。 */
static void xidSigReset(void)
{
    g_xidTextSel = 0;
    g_xidIntSel = 0;
    g_xidDoubleSel = 0;
    g_xidIntChg = 0;
    g_xidLastInt = -1;
    g_xidText[0] = '\0';
}

/** @brief 空串安全转换：本库 XString_toUtf8 对空串返回 NULL。 */
static const char* xidCStr(const char* s)
{
    return s ? s : "";
}

/** @brief 按 Qt 私有子对象名取对话框直接子控件（XObject::findChild 的
 *  测试侧封装；实例懒建与静态便捷路径共用同一批名字）。 */
static XWidget* xidTestChild(XInputDialog* dlg, const char* name)
{
    XString tmp;
    XObject* obj;
    XString_init(&tmp);
    XString_assign_utf8(&tmp, name);
    obj = XObject_findChild((XObject*)dlg, &tmp,
                            XFindChildOption_DirectChildrenOnly);
    XClassDeinit((XClass*)&tmp);
    return (XWidget*)obj;
}

/* ==================== ① 构造默认值 ==================== */

XQ_TEST(XInputDialog, constructorDefaults)
{
    XInputDialog* dlg = XInputDialog_create(NULL, 0);
    XString* text;
    XQ_REQUIRE(dlg != NULL);

    /* qinputdialog.cpp:509-520：inputMode 缺省 TextInput。 */
    XQ_EQ_I64(XInputDialog_inputMode(dlg), XInputDialog_TextInput);
    XQ_EQ_I64(XInputDialog_options(dlg), 0);
    XQ_EQ_I64(XInputDialog_intValue(dlg), 0);
    XQ_CHECK(XInputDialog_doubleValue(dlg) == 0.0);
    XQ_EQ_I64(XInputDialog_intStep(dlg), 1);
    XQ_EQ_I64(XInputDialog_doubleDecimals(dlg), 2);
    XQ_CHECK(XInputDialog_doubleStep(dlg) == 1.0);
    XQ_CHECK(!XInputDialog_isComboBoxEditable(dlg));
    XQ_EQ_I64(XInputDialog_textEchoMode(dlg),
              XLineEditEchoMode_Normal);
    /* Qt 6.8 缺省范围：QSpinBox 0..99 / QDoubleSpinBox 0..99.99
     * （qinputdialog.cpp:786-830/894-940；本机探针 I0）。 */
    XQ_EQ_I64(XInputDialog_intMinimum(dlg), 0);
    XQ_EQ_I64(XInputDialog_intMaximum(dlg), 99);
    XQ_CHECK(XInputDialog_doubleMinimum(dlg) == 0.0);
    XQ_CHECK(XInputDialog_doubleMaximum(dlg) == 99.99);
    /* labelText 缺省 "Enter a value:"（qinputdialog.cpp:203-207；探针 Z0）。 */
    {
        XString* got = XInputDialog_labelText(dlg);
        XQ_REQUIRE(got != NULL);
        XQ_EQ_STR(xidCStr(XString_toUtf8(got)), "Enter a value:");
        XClassDelete((XClass*)got);
    }

    text = XInputDialog_textValue(dlg);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(xidCStr(XString_toUtf8(text)), "");
    XClassDelete((XClass*)text);

    /* 选项位往返（qinputdialog.h:43-47 位值）。 */
    XInputDialog_setOption(dlg, XInputDialog_NoButtons, true);
    XQ_CHECK(XInputDialog_testOption(dlg, XInputDialog_NoButtons));
    XInputDialog_setOptions(dlg,
                            (XInputDialogOptions)XInputDialog_NoButtons |
                                (XInputDialogOptions)
                                    XInputDialog_UsePlainTextEditForTextInput);
    XQ_EQ_I64(XInputDialog_options(dlg), 0x5);

    XClassDelete(dlg);
}

/* ==================== ② 值 setter 切模式 + 范围钳位 ==================== */

XQ_TEST(XInputDialog, valueSetterModeAndClamp)
{
    XInputDialog* dlg = XInputDialog_create(NULL, 0);
    XQ_REQUIRE(dlg != NULL);
    xidSigReset();
    XObject_connect((XObject*)dlg,
                      XSignal(XInputDialog_intValueChanged_signal),
                      (XObject*)dlg, xidIntChgSlot,
                      XConnectionType_Direct);

    /* qinputdialog.cpp:768-773：setIntValue → setInputMode(IntInput)。 */
    XInputDialog_setIntRange(dlg, 0, 10);
    XInputDialog_setIntValue(dlg, 20);
    XQ_EQ_I64(XInputDialog_intValue(dlg), 10);
    XQ_EQ_I64(XInputDialog_inputMode(dlg), XInputDialog_IntInput);
    XQ_EQ_I64(g_xidIntChg, 1);
    XQ_EQ_I64(g_xidLastInt, 10);

    /* qinputdialog.cpp:884-889：setDoubleValue → DoubleInput + 钳位。 */
    XInputDialog_setDoubleRange(dlg, -1.0, 1.0);
    XInputDialog_setDoubleValue(dlg, 2.0);
    XQ_CHECK(XInputDialog_doubleValue(dlg) == 1.0);
    XQ_EQ_I64(XInputDialog_inputMode(dlg), XInputDialog_DoubleInput);

    /* qinputdialog.cpp:690-707：setTextValue → 切回 TextInput。 */
    {
        XString* t = XString_create_utf8("abc");
        XQ_REQUIRE(t != NULL);
        XInputDialog_setTextValue(dlg, t);
        XClassDelete((XClass*)t);
    }
    XQ_EQ_I64(XInputDialog_inputMode(dlg), XInputDialog_TextInput);

    XClassDelete(dlg);
}

/* ==================== ②b 范围边界收敛与值钳位（QSpinBox 同口径） ====== */

XQ_TEST(XInputDialog, rangeBoundaryConvergence)
{
    XInputDialog* dlg = XInputDialog_create(NULL, 0);
    XQ_REQUIRE(dlg != NULL);

    /* qspinbox.cpp setRange：当前值钳入新范围（探针 I6：
     * setIntRange(10,20) 后 value=10）。 */
    XInputDialog_setIntRange(dlg, 10, 20);
    XQ_EQ_I64(XInputDialog_intValue(dlg), 10);

    /* setMinimum(min>max) → max 收敛 min、value=min
     * （探针 I6：10..20 上 setMinimum(30) → 30..30、value=30）。 */
    XInputDialog_setIntMinimum(dlg, 30);
    XQ_EQ_I64(XInputDialog_intMinimum(dlg), 30);
    XQ_EQ_I64(XInputDialog_intMaximum(dlg), 30);
    XQ_EQ_I64(XInputDialog_intValue(dlg), 30);

    /* setMaximum(max<value) → value 钳到 max（探针 I6：10..20 上
     * setIntValue(15)/setMaximum(12) → value=12）。 */
    XInputDialog_setIntRange(dlg, 10, 20); /* 自上一步 30..30 复位。 */
    XInputDialog_setIntValue(dlg, 15);
    XInputDialog_setIntMaximum(dlg, 12);
    XQ_EQ_I64(XInputDialog_intValue(dlg), 12);

    /* double 同口径（探针 I6：setDoubleRange(1.5,4.5)→value=1.5；
     * setDoubleRange(10.0,5.0)→10.0..10.0、value=10.0）。 */
    XInputDialog_setDoubleRange(dlg, 1.5, 4.5);
    XQ_CHECK(XInputDialog_doubleValue(dlg) == 1.5);
    XInputDialog_setDoubleRange(dlg, 10.0, 5.0);
    XQ_CHECK(XInputDialog_doubleMinimum(dlg) == 10.0);
    XQ_CHECK(XInputDialog_doubleMaximum(dlg) == 10.0);
    XQ_CHECK(XInputDialog_doubleValue(dlg) == 10.0);

    XClassDelete(dlg);
}

/* ==================== ②c setVisible(true) 聚焦输入控件并全选 ========== */

XQ_TEST(XInputDialog, showFocusesInputAndSelectsAll)
{
    XInputDialog* dlg = XInputDialog_create(NULL, 0);
    XLineEdit* edit;
    XQ_REQUIRE(dlg != NULL);
    /* 实例路径不再手搓子控件：show 时按 inputMode 懒建行编辑
     * （qinputdialog.cpp:190-240 的 ensureLayout/ensureLineEdit）。 */
    {
        XString* t = XString_create_utf8("hello");
        XQ_REQUIRE(t != NULL);
        XInputDialog_setTextValue(dlg, t);
        XClassDelete((XClass*)t);
    }
    XInputDialog_setInputMode(dlg, XInputDialog_TextInput);

    /* qinputdialog.cpp:1060-1080：show → inputWidget->setFocus() +
     * QLineEdit::selectAll()（探针 Z1/Z2）。 */
    XWidget_show((XWidget*)dlg);
    edit = (XLineEdit*)xidTestChild(dlg, "qt_input_dialog_edit");
    XQ_REQUIRE(edit != NULL);
    XQ_EQ_STR(xidCStr(XLineEdit_text(edit)), "hello");
    XQ_CHECK(XWidget_hasFocus((XWidget*)edit));
    XQ_CHECK(XLineEdit_hasSelectedText(edit));
    XQ_EQ_I64(XLineEdit_selectionStart(edit), 0);

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg); /* 懒建子控件随父析构释放。 */
}

/* ==================== ②d 实例懒建布局：三段装配 ====================
 * 对标 QInputDialogPrivate::ensureLayout（qinputdialog.cpp:196-240）：
 * label → inputWidget → buttonBox 竖排；控件按 inputMode 懒建。 */

XQ_TEST(XInputDialog, instanceBuildsLayoutOnShow)
{
    XInputDialog* dlg = XInputDialog_create(NULL, 0);
    XLabel* label;
    XSpinBox* spin;
    XQ_REQUIRE(dlg != NULL);
    {
        XString* t = XString_create_utf8("端口(1-5)");
        XQ_REQUIRE(t != NULL);
        XInputDialog_setLabelText(dlg, t);
        XClassDelete((XClass*)t);
    }
    XInputDialog_setIntRange(dlg, 1, 5);
    XInputDialog_setIntStep(dlg, 1);
    XInputDialog_setIntValue(dlg, 3);

    /* show 前**不建任何子控件**（懒建；对标 Qt 在 ensureLayout 前
     * d->label/inputWidget/buttonBox 均为空）。 */
    XQ_CHECK(XWidget_layout((XWidget*)dlg) == NULL);
    XQ_CHECK(xidTestChild(dlg, "qt_input_dialog_spin") == NULL);
    XQ_CHECK(xidTestChild(dlg, "qt_input_dialog_label") == NULL);

    XWidget_show((XWidget*)dlg);
    /* 根布局三段：标签 / 输入控件 / 按钮行（qinputdialog.cpp:215-221
     * addWidget 顺序；无按钮盒构建时按钮直挂根布局、条目数不同）。 */
    XQ_REQUIRE(XWidget_layout((XWidget*)dlg) != NULL);
#if XDIALOGBUTTONBOX_ON
    XQ_EQ_I64(XLayout_count_base(XWidget_layout((XWidget*)dlg)), 3);
#else
    XQ_EQ_I64(XLayout_count_base(XWidget_layout((XWidget*)dlg)), 5);
#endif
    /* 标签：懒建且文本来自 labelText（qinputdialog.cpp:203-207）。 */
    label = (XLabel*)xidTestChild(dlg, "qt_input_dialog_label");
    XQ_REQUIRE(label != NULL);
    XQ_EQ_STR(xidCStr(XString_toUtf8(XLabel_text(label))), "端口(1-5)");
    /* 输入控件：IntInput ⇒ 自旋框，范围/步进/值来自实例存储。 */
    spin = (XSpinBox*)xidTestChild(dlg, "qt_input_dialog_spin");
    XQ_REQUIRE(spin != NULL);
    XQ_EQ_I64(XSpinBox_minimum(spin), 1);
    XQ_EQ_I64(XSpinBox_maximum(spin), 5);
    XQ_EQ_I64(XSpinBox_singleStep(spin), 1);
    XQ_EQ_I64(XSpinBox_value(spin), 3);
    XQ_CHECK(XWidget_isVisible((XWidget*)spin));
    XQ_CHECK(XWidget_hasFocus((XWidget*)spin));
#if XDIALOGBUTTONBOX_ON
    /* 按钮行：标准 Ok/Cancel 盒（qinputdialog.cpp:208-215）。 */
    XQ_CHECK(xidTestChild(dlg, "qt_input_dialog_buttons") != NULL);
#endif

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}

/* ==================== ②e 建布局后按模式换装输入控件 ==================
 * 对标 setInputMode → ensure*SpinBox/chooseRightTextInputWidget →
 * setInputWidget（qinputdialog.cpp:509-533 + :319-354）。 */

XQ_TEST(XInputDialog, instanceSwitchesWidgetOnModeChange)
{
    XInputDialog* dlg = XInputDialog_create(NULL, 0);
    XLineEdit* edit;
    XSpinBox* spin;
    XQ_REQUIRE(dlg != NULL);

    XWidget_show((XWidget*)dlg);   /* 默认 TextInput ⇒ 行编辑上场 */
    edit = (XLineEdit*)xidTestChild(dlg, "qt_input_dialog_edit");
    XQ_REQUIRE(edit != NULL);
    XQ_CHECK(XWidget_isVisible((XWidget*)edit));

    /* 切 IntInput：自旋框就位、行编辑退场，布局仍是三段。 */
    XInputDialog_setInputMode(dlg, XInputDialog_IntInput);
    spin = (XSpinBox*)xidTestChild(dlg, "qt_input_dialog_spin");
    XQ_REQUIRE(spin != NULL);
    XQ_CHECK(XWidget_isVisible((XWidget*)spin));
    XQ_CHECK(!XWidget_isVisible((XWidget*)edit));
#if XDIALOGBUTTONBOX_ON
    XQ_EQ_I64(XLayout_count_base(XWidget_layout((XWidget*)dlg)), 3);
#else
    XQ_EQ_I64(XLayout_count_base(XWidget_layout((XWidget*)dlg)), 5);
#endif

    /* setTextValue 切回 TextInput：行编辑重新上场且文本落位。 */
    {
        XString* t = XString_create_utf8("abc");
        XQ_REQUIRE(t != NULL);
        XInputDialog_setTextValue(dlg, t);
        XClassDelete((XClass*)t);
    }
    XQ_CHECK(XWidget_isVisible((XWidget*)edit));
    XQ_CHECK(!XWidget_isVisible((XWidget*)spin));
    XQ_EQ_STR(xidCStr(XLineEdit_text(edit)), "abc");

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}

/* ==================== ②f UsePlainTextEditForTextInput ⇒ 纯文本编辑 ===== */

XQ_TEST(XInputDialog, instancePlainTextOption)
{
    XInputDialog* dlg = XInputDialog_create(NULL, 0);
    XPlainTextEdit* plain;
    char* buf;
    const XInputMethodHints hints =
        (XInputMethodHints)(uint32_t)XInputMethodHint_PreferNumbers;
    XQ_REQUIRE(dlg != NULL);
    /* 实例路径的对话级提示（对标 QInputDialog::setInputMethodHints 用法，
     * qinputdialog.cpp:249 的 inheritsInputMethodHints=1 等价口径）。 */
    XWidget_setInputMethodHints((XWidget*)dlg, hints);
    XInputDialog_setOption(dlg, XInputDialog_UsePlainTextEditForTextInput,
                           true);
    {
        XString* t = XString_create_utf8("line1");
        XQ_REQUIRE(t != NULL);
        XInputDialog_setTextValue(dlg, t);
        XClassDelete((XClass*)t);
    }

    XWidget_show((XWidget*)dlg);
    /* 对标 chooseRightTextInputWidget（qinputdialog.cpp:381-384）：
     * 无下拉条目 + UsePlainTextEdit ⇒ 纯文本编辑（行编辑不建）。 */
    plain = (XPlainTextEdit*)xidTestChild(dlg, "qt_input_dialog_plain");
    XQ_REQUIRE(plain != NULL);
    XQ_CHECK(xidTestChild(dlg, "qt_input_dialog_edit") == NULL);
    buf = XPlainTextEdit_toPlainText(plain);
    XQ_EQ_STR(xidCStr(buf), "line1");
    if (buf) XFree_System(buf);
    XQ_CHECK(XWidget_hasFocus((XWidget*)plain));
    XQ_CHECK(XPlainTextEdit_hasSelectedText(plain));
    /* 对标 qinputdialog.cpp:249（inheritsInputMethodHints=1）：纯文本编辑
     * 的报告值取对话框提示，覆盖自身构造时的 ImhMultiLine。 */
    XQ_EQ_I64((long long)XWidget_inputMethodHints((XWidget*)plain),
              (long long)hints);
    XQ_CHECK((XWidget_inputMethodHints((XWidget*)plain) &
              (XInputMethodHints)XInputMethodHint_MultiLine) == 0);

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}

/* ==================== ②g 有下拉条目 ⇒ 下拉框承载文本 ================= */

XQ_TEST(XInputDialog, instanceComboItemsBuildComboBox)
{
    XInputDialog* dlg = XInputDialog_create(NULL, 0);
    XStringList* items;
    XComboBox* combo;
    XQ_REQUIRE(dlg != NULL);
    items = XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(items != NULL);
    {
        XString* a = XString_create_utf8("HTTP");
        XString* b = XString_create_utf8("SOCKS");
        XQ_REQUIRE(a != NULL && b != NULL);
        XStringList_push_back_move_base((XVector*)items, a);
        XStringList_push_back_move_base((XVector*)items, b);
        XClassDelete((XClass*)a);
        XClassDelete((XClass*)b);
    }
    XInputDialog_setComboBoxItems(dlg, items);
    XClassDelete((XClass*)items);
    {
        XString* t = XString_create_utf8("SOCKS");
        XQ_REQUIRE(t != NULL);
        XInputDialog_setTextValue(dlg, t);
        XClassDelete((XClass*)t);
    }

    XWidget_show((XWidget*)dlg);
    /* 对标 useComboBoxOrListView（qinputdialog.cpp:167-170）：有条目即
     * 下拉框承载，文本模式不再建行编辑。 */
    combo = (XComboBox*)xidTestChild(dlg, "qt_input_dialog_combo");
    XQ_REQUIRE(combo != NULL);
    XQ_EQ_I64(XComboBox_count(combo), 2);
    XQ_EQ_STR(xidCStr(XComboBox_currentText_2(combo)), "SOCKS");
    XQ_CHECK(xidTestChild(dlg, "qt_input_dialog_edit") == NULL);
    XQ_CHECK(XWidget_hasFocus((XWidget*)combo));

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}

/* ==================== ②h NoButtons ⇒ 按钮行隐藏，取消选项后复现 ====== */

#if XDIALOGBUTTONBOX_ON
XQ_TEST(XInputDialog, instanceNoButtonsHidesButtonBox)
{
    XInputDialog* dlg = XInputDialog_create(NULL, 0);
    XWidget* box;
    XQ_REQUIRE(dlg != NULL);
    XInputDialog_setOption(dlg, XInputDialog_NoButtons, true);
    XWidget_show((XWidget*)dlg);
    box = xidTestChild(dlg, "qt_input_dialog_buttons");
    XQ_REQUIRE(box != NULL);
    /* 对标 ensureLayout + setOptions 的 buttonBox->setVisible(!(opts & NoButtons))。 */
    XQ_CHECK(!XWidget_isVisible(box));

    XInputDialog_setOption(dlg, XInputDialog_NoButtons, false);
    XQ_CHECK(XWidget_isVisible(box));

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}
#endif /* XDIALOGBUTTONBOX_ON */

/* ==================== ②i 程序化 done 结算控件当前值 =================== */

XQ_TEST(XInputDialog, instanceSettlesWidgetValueOnDone)
{
    XInputDialog* dlg = XInputDialog_create(NULL, 0);
    XLineEdit* edit;
    XSpinBox* spin;
    XQ_REQUIRE(dlg != NULL);
    xidSigReset();
    XObject_connect((XObject*)dlg,
                      XSignal(XInputDialog_textValueSelected_signal),
                      (XObject*)dlg, xidTextSelSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)dlg,
                      XSignal(XInputDialog_intValueSelected_signal),
                      (XObject*)dlg, xidIntSelSlot,
                      XConnectionType_Direct);

    /* 文本：控件被改写后 done(Accepted) 结算成 textValueSelected。 */
    XWidget_show((XWidget*)dlg);
    edit = (XLineEdit*)xidTestChild(dlg, "qt_input_dialog_edit");
    XQ_REQUIRE(edit != NULL);
    XLineEdit_setText(edit, "typed");
    XInputDialog_done(dlg, (int)XDialogCode_Accepted);
    XQ_EQ_I64(g_xidTextSel, 1);
    XQ_EQ_STR(g_xidText, "typed");

    /* 整数：切 IntInput 后直接改自旋框值，再 done。 */
    xidSigReset();
    XWidget_show((XWidget*)dlg);
    XInputDialog_setInputMode(dlg, XInputDialog_IntInput);
    spin = (XSpinBox*)xidTestChild(dlg, "qt_input_dialog_spin");
    XQ_REQUIRE(spin != NULL);
    XSpinBox_setValue(spin, 42);
    XInputDialog_done(dlg, (int)XDialogCode_Accepted);
    XQ_EQ_I64(g_xidIntSel, 1);
    XQ_EQ_I64(g_xidLastInt, 42);
    XQ_EQ_I64(XInputDialog_intValue(dlg), 42);

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
}

/* ==================== ②j 已有布局（静态便捷路径形态）⇒ 不懒建 ========
 * 静态便捷函数在同一个对话框上自建布局与控件；setVisible 的懒建必须
 * 早退，否则会叠出第二套控件、抢走 findChild 的结算目标。 */

XQ_TEST(XInputDialog, userLayoutSuppressesLazyBuild)
{
    XInputDialog* dlg = XInputDialog_create(NULL, 0);
    XBoxLayout* root;
    XQ_REQUIRE(dlg != NULL);
    root = XBoxLayout_create(XBoxLayoutDirection_TopToBottom, (XWidget*)dlg);
    XQ_REQUIRE(root != NULL);

    XWidget_show((XWidget*)dlg);
    XQ_CHECK(XWidget_layout((XWidget*)dlg) == (XLayout*)root);
    XQ_CHECK(xidTestChild(dlg, "qt_input_dialog_edit") == NULL);
    XQ_CHECK(xidTestChild(dlg, "qt_input_dialog_spin") == NULL);
    XQ_CHECK(xidTestChild(dlg, "qt_input_dialog_label") == NULL);
    XQ_CHECK(xidTestChild(dlg, "qt_input_dialog_buttons") == NULL);

    XWidget_hide((XWidget*)dlg);
    XClassDelete(dlg);
    /* 借用版布局归调用方（XBoxLayout_create 的 parent 形参走
     * XWidget_setLayout 借用语义），对话框析构不释放。 */
    XClassDelete((XClass*)root);
}

/* ==================== ③ done(result!=0) 发确认信号 ==================== */

XQ_TEST(XInputDialog, doneEmitsValueSelected)
{
    XInputDialog* dlg = XInputDialog_create(NULL, 0);
    XQ_REQUIRE(dlg != NULL);
    xidSigReset();
    XObject_connect((XObject*)dlg,
                      XSignal(XInputDialog_textValueSelected_signal),
                      (XObject*)dlg, xidTextSelSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)dlg,
                      XSignal(XInputDialog_intValueSelected_signal),
                      (XObject*)dlg, xidIntSelSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)dlg,
                      XSignal(XInputDialog_doubleValueSelected_signal),
                      (XObject*)dlg, xidDoubleSelSlot,
                      XConnectionType_Direct);

    /* 实测 I4：done(1) → textValueSelected("zz")。 */
    {
        XString* t = XString_create_utf8("zz");
        XQ_REQUIRE(t != NULL);
        XInputDialog_setTextValue(dlg, t);
        XClassDelete((XClass*)t);
    }
    XWidget_show((XWidget*)dlg);
    XInputDialog_done(dlg, (int)XDialogCode_Accepted);
    XQ_EQ_I64(g_xidTextSel, 1);
    XQ_EQ_STR(g_xidText, "zz");
    XQ_EQ_I64(XDialog_result(&dlg->m_base), XDialogCode_Accepted);
    XQ_CHECK(!XWidget_isVisible((XWidget*)dlg));

    /* 实测 I5：done(0) 不发确认信号。 */
    xidSigReset();
    XWidget_show((XWidget*)dlg);
    XInputDialog_done(dlg, (int)XDialogCode_Rejected);
    XQ_EQ_I64(g_xidTextSel, 0);
    XQ_EQ_I64(g_xidIntSel, 0);
    XQ_EQ_I64(g_xidDoubleSel, 0);

    /* 整数模式：done(1) → intValueSelected(7)。 */
    xidSigReset();
    XInputDialog_setIntValue(dlg, 7);
    XWidget_show((XWidget*)dlg);
    XInputDialog_done(dlg, (int)XDialogCode_Accepted);
    XQ_EQ_I64(g_xidIntSel, 1);
    XQ_EQ_I64(g_xidLastInt, 7);

    /* NULL 安全。 */
    XInputDialog_done(NULL, 1);

    XClassDelete(dlg);
}

/* ==================== ③b done 断开 open_2 接收者（QInputDialog::done） ===
 * 对标 qinputdialog.cpp:1086-1110：QInputDialog::done 在 QDialog::done 与
 * *ValueSelected 之后断开 receiverToDisconnectOnClose 并清记录。QDialog
 * 的 done 是虚函数（qdialog.h:54），QDialog::accept/reject 即
 * done(Accepted/Rejected)（qdialog.cpp:634-637/645-648）-> accept/reject
 * 与二次 done 都经派生覆写、收口后 receiver 不再回调。旧实现 done 无
 * 收口且 accept/reject 直调基类 done 绕过覆写 -> receiver 残留、二次
 * done 重复回调——本用例逐条杀死旧行为。 */

XQ_TEST(XInputDialog, doneDisconnectsOpenReceiver)
{
    XInputDialog* dlg = XInputDialog_create(NULL, 0);
    XString* t;
    XQ_REQUIRE(dlg != NULL);

    /* ① open_2 记录 receiver；done(Accepted) 回调恰一次，随后断开。 */
    xidSigReset();
    t = XString_create_utf8("first");
    XQ_REQUIRE(t != NULL);
    XInputDialog_setTextValue(dlg, t);
    XClassDelete((XClass*)t);
    XInputDialog_open_2(dlg, (XObject*)dlg, xidTextSelSlot,
                        XInputDialog_OpenTextValueSelected);
    XInputDialog_done(dlg, (int)XDialogCode_Accepted);
    XQ_EQ_I64(g_xidTextSel, 1);
    XQ_EQ_STR(g_xidText, "first");
    /* 二次 done：open_2 连接已在 done 内断开 -> 不再回调（旧实现计数 2）。 */
    XInputDialog_done(dlg, (int)XDialogCode_Accepted);
    XQ_EQ_I64(g_xidTextSel, 1);

    /* ② 基类 accept() = done(Accepted) 虚分派（qdialog.cpp:634-637）：
     * 必须走本类覆写（发确认信号并断开接收者）。旧实现直调基类 done
     * -> 确认信号 0 次。 */
    xidSigReset();
    t = XString_create_utf8("accept");
    XQ_REQUIRE(t != NULL);
    XInputDialog_setTextValue(dlg, t);
    XClassDelete((XClass*)t);
    XInputDialog_open_2(dlg, (XObject*)dlg, xidTextSelSlot,
                        XInputDialog_OpenTextValueSelected);
    XDialog_accept((XDialog*)dlg);
    XQ_EQ_I64(g_xidTextSel, 1);
    XQ_EQ_STR(g_xidText, "accept");
    XQ_EQ_I64(XDialog_result(&dlg->m_base), (int)XDialogCode_Accepted);
    /* 收口后接收者已断开：再次 done 不重复回调（旧实现残留连接 -> 2）。 */
    XInputDialog_done(dlg, (int)XDialogCode_Accepted);
    XQ_EQ_I64(g_xidTextSel, 1);

    /* ③ 基类 reject() = done(Rejected) 虚分派（qdialog.cpp:645-648）：
     * 不发确认信号，但同样断开接收者（qinputdialog.cpp:1104-1109）。 */
    xidSigReset();
    t = XString_create_utf8("reject");
    XQ_REQUIRE(t != NULL);
    XInputDialog_setTextValue(dlg, t);
    XClassDelete((XClass*)t);
    XInputDialog_open_2(dlg, (XObject*)dlg, xidTextSelSlot,
                        XInputDialog_OpenTextValueSelected);
    XDialog_reject((XDialog*)dlg);
    XQ_EQ_I64(g_xidTextSel, 0);
    XQ_EQ_I64(XDialog_result(&dlg->m_base), (int)XDialogCode_Rejected);
    /* 接收者已断开：随后 done(Accepted) 不再回调（旧实现残留连接 -> 1）。 */
    XInputDialog_done(dlg, (int)XDialogCode_Accepted);
    XQ_EQ_I64(g_xidTextSel, 0);

    XClassDelete(dlg);
}

/* ==================== ④ 文本属性往返（不触发模态 exec） ==================== */

XQ_TEST(XInputDialog, textPropertiesRoundTrip)
{
    XInputDialog* dlg = XInputDialog_create(NULL, 0);
    XQ_REQUIRE(dlg != NULL);

    /* 注：static getText/getInt 等便捷函数在**有应用实例**时进入阻塞
     * exec（本测试宿主创建了 XCoreApplication），无输入源会挂起，
     * 故本用例只测属性存取，不调用静态便捷入口。 */
    {
        XString* t = XString_create_utf8("请输入端口");
        XQ_REQUIRE(t != NULL);
        XInputDialog_setLabelText(dlg, t);
        XClassDelete((XClass*)t);
    }
    {
        XString* got = XInputDialog_labelText(dlg);
        XQ_REQUIRE(got != NULL);
        XQ_EQ_STR(XString_toUtf8(got), "请输入端口");
        XClassDelete((XClass*)got);
    }
    {
        XString* t = XString_create_utf8("确定");
        XQ_REQUIRE(t != NULL);
        XInputDialog_setOkButtonText(dlg, t);
        XClassDelete((XClass*)t);
        t = XString_create_utf8("取消");
        XQ_REQUIRE(t != NULL);
        XInputDialog_setCancelButtonText(dlg, t);
        XClassDelete((XClass*)t);
    }
    {
        XString* ok = XInputDialog_okButtonText(dlg);
        XString* cancel = XInputDialog_cancelButtonText(dlg);
        XQ_REQUIRE(ok != NULL);
        XQ_REQUIRE(cancel != NULL);
        XQ_EQ_STR(XString_toUtf8(ok), "确定");
        XQ_EQ_STR(XString_toUtf8(cancel), "取消");
        XClassDelete((XClass*)ok);
        XClassDelete((XClass*)cancel);
    }
    /* 下拉条目深拷贝往返（qinputdialog.h:78-79）。 */
    {
        XStringList* items =
            XStringList_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        XStringList* got;
        XQ_REQUIRE(items != NULL);
        {
            XString* a = XString_create_utf8("HTTP");
            XString* b = XString_create_utf8("SOCKS");
            XQ_REQUIRE(a != NULL && b != NULL);
            XStringList_push_back_move_base((XVector*)items, a);
            XStringList_push_back_move_base((XVector*)items, b);
            XClassDelete((XClass*)a);
            XClassDelete((XClass*)b);
        }
        XInputDialog_setComboBoxItems(dlg, items);
        XClassDelete((XClass*)items);
        got = XInputDialog_comboBoxItems(dlg);
        XQ_REQUIRE(got != NULL);
        XQ_EQ_I64(XStringList_size_base((const XContainer*)got), 2);
        XClassDelete((XClass*)got);
    }

    XClassDelete(dlg);
}

/* ==================== ⑤ 父子所有权 ==================== */

XQ_TEST(XInputDialog, parentOwnership)
{
    XWidget* parent = XWidget_create(NULL, 0);
    XInputDialog* dlg;
    XQ_REQUIRE(parent != NULL);
    dlg = XInputDialog_create(parent, 0);
    XQ_REQUIRE(dlg != NULL);
    XQ_CHECK(XWidget_parentWidget((XWidget*)dlg) == parent);
    /* 继承链贯通：XDialog_init 的「恒为顶层对话框窗口」对派生类生效，
     * 且虚表即本类（FRAME/XDIALOG 基类槽已继承）。 */
    XQ_CHECK(XClassGetVtable((XObject*)dlg) == XInputDialog_class_init());
    XQ_CHECK(XWidget_isWindow((XWidget*)dlg));
    XClassDelete(dlg);
    XClassDelete(parent);
}

/* ==================== ⑥ sizeHint/minimumSizeHint 查询即懒建 ==========
 * 对标 QInputDialog::sizeHint/minimumSizeHint 覆写
 * （qinputdialog.cpp:1040-1055：`d->ensureLayout(); return
 * QDialog::sizeHint();`）。旧实现没有 SizeHint 槽，实例路径 show 前
 * 查询读基类缓存 (-1,-1)；本用例锁「show 前查询 = 已完成布局 + 取
 * 布局合计」。 */

XQ_TEST(XInputDialog, sizeHintEnsuresLayoutBeforeShow)
{
    XInputDialog* dlg = XInputDialog_create(NULL, 0);
    XLayout* root;
    XSize hint;
    XSize minHint;
    XQ_REQUIRE(dlg != NULL);
    /* 懒建基线：show 前无布局、无输入控件（对标 Qt ensureLayout 前
     * d->label/inputWidget/buttonBox 均空）。 */
    XQ_CHECK(XWidget_layout((XWidget*)dlg) == NULL);
    XQ_CHECK(xidTestChild(dlg, "qt_input_dialog_edit") == NULL);

    /* qinputdialog.cpp:1050-1055：sizeHint() 先 ensureLayout 再取
     * QDialog::sizeHint()——查询本身完成懒建。 */
    hint = XWidget_sizeHint_base((const XWidget*)dlg);
    root = XWidget_layout((XWidget*)dlg);
    XQ_REQUIRE(root != NULL);
    XQ_REQUIRE(xidTestChild(dlg, "qt_input_dialog_edit") != NULL);
    XQ_CHECK(hint.width > 0);
    XQ_CHECK(hint.height > 0);
    {
        /* 返回值与布局合计同口径（基类实现有布局即取 totalSizeHint）。 */
        XSize total = XLayout_totalSizeHint(root);
        XQ_EQ_I64(hint.width, total.width);
        XQ_EQ_I64(hint.height, total.height);
    }

    /* qinputdialog.cpp:1040-1048：minimumSizeHint 同口径。 */
    minHint = XWidget_minimumSizeHint_base((const XWidget*)dlg);
    {
        XSize totalMin = XLayout_totalMinimumSize(root);
        XQ_EQ_I64(minHint.width, totalMin.width);
        XQ_EQ_I64(minHint.height, totalMin.height);
    }
    XQ_CHECK(minHint.width > 0);
    XQ_CHECK(minHint.height > 0);

    /* 幂等：重复查询不重建控件（ensureLayout 以「已有布局即早退」）。 */
    {
        XWidget* edit = xidTestChild(dlg, "qt_input_dialog_edit");
        (void)XWidget_sizeHint_base((const XWidget*)dlg);
        XQ_CHECK(xidTestChild(dlg, "qt_input_dialog_edit") == edit);
    }

    XClassDelete(dlg);
}

/* ==================== ⑦ labelText 查询即懒建 =========================
 * 对标 QInputDialog::labelText（qinputdialog.cpp:569-573：
 * `d->ensureLayout(); return d->label->text();`）。 */

XQ_TEST(XInputDialog, labelTextEnsuresLayoutBeforeShow)
{
    XInputDialog* dlg = XInputDialog_create(NULL, 0);
    XString* got;
    XLabel* label;
    XQ_REQUIRE(dlg != NULL);
    XQ_CHECK(XWidget_layout((XWidget*)dlg) == NULL);
    XQ_CHECK(xidTestChild(dlg, "qt_input_dialog_label") == NULL);

    /* qinputdialog.cpp:569-573：labelText 先 ensureLayout。 */
    got = XInputDialog_labelText(dlg);
    XQ_REQUIRE(got != NULL);
    XQ_EQ_STR(xidCStr(XString_toUtf8(got)), "Enter a value:");
    XClassDelete((XClass*)got);

    XQ_CHECK(XWidget_layout((XWidget*)dlg) != NULL);
    label = (XLabel*)xidTestChild(dlg, "qt_input_dialog_label");
    XQ_REQUIRE(label != NULL);
    XQ_EQ_STR(xidCStr(XString_toUtf8(XLabel_text(label))),
              "Enter a value:");

    XClassDelete(dlg);
}

/* ==================== ⑧～⑪ 静态便捷函数 flags/inputMethodHints ======
 * 静态路径会阻塞 XDialog_exec，无人收口会挂住用例：以 20ms 定时器在
 * exec 循环内找到父控件下的 XInputDialog 并 reject（避免凭指针捕获：
 * 静态函数不暴露对话框），3s 兜底 reject 反挂死
 * （XFileDialogInstanceAlignTest ⑦ 同款驱动模式）。 */

XCLASS_DEFINE_BEGING(XIdStaticDriver)
XCLASS_DEFINE_EXTEND_END(XIdStaticDriver, XObject)

typedef struct XIdStaticDriver
{
    XObject m_base;        /**< 基类；必须是第一个成员。 */
    XWidget* m_parent;     /**< 静态便捷路径的父控件（借用）。 */
    XWidget* m_dialog;     /**< 定时器捕获的对话框（借用，先断言后冲队列）。 */
    XTimerId m_captureId;  /**< 20ms：捕获并 reject（收口 exec）。 */
    XTimerId m_backstopId; /**< 3000ms：兜底 reject（防挂死）。 */
    int m_captureHits;     /**< 捕获定时器命中次数。 */
    int m_backstopHits;    /**< 兜底定时器命中次数。 */
} XIdStaticDriver;

/** @brief 在 parent 的直接子对象里找 XInputDialog（静态便捷路径以
 *  窗口形态挂 parent，见 XInputDialog.c xid_buildDialog 注）。 */
static XWidget* xidTestFindDialogChild(XWidget* parent)
{
    const XVector* kids;
    int64_t i;
    int64_t n;
    /* [2026-11-22] 首选**应用模态控件**：静态便捷路径的 exec 每轮都
     * `XWidget_setApplicationModalWidget(self)`，且带 window-type 位的
     * 对话框是**顶层窗**、不在 parent 的子表里（旧「扫 parent 直接子」
     * 捕获不到 ⇒ 定时器 reject 空转 ⇒ exec 永不退出，qt-align 挂死）。
     */
    {
        XWidget* modal = XWidget_applicationModalWidget();
        if (modal && XClassGetVtable((XObject*)modal) == XInputDialog_class_init())
            return modal;
    }
    if (!parent) return NULL;
    kids = XObject_children((XObject*)parent);
    if (!kids) return NULL;
    n = (int64_t)XVector_size_base(kids);
    for (i = 0; i < n; ++i) {
        XObject* child = (XObject*)XVector_at_base(kids, i);
        if (child && XClassGetVtable(child) == XInputDialog_class_init())
            return (XWidget*)child;
    }
    return NULL;
}

static void VXIdStaticDriver_timerEvent(XObject* self, XTimerEvent* event)
{
    XIdStaticDriver* driver = (XIdStaticDriver*)self;
    XTimerId id = XTimerEvent_timerId(event);
    XEvent_accept((XEvent*)event);
    if (!driver) return;
    if (id == driver->m_captureId) {
        XWidget* dlg;
        ++driver->m_captureHits;
        dlg = xidTestFindDialogChild(driver->m_parent);
        if (dlg) {
            driver->m_dialog = dlg;
            /* 静态 exec 循环在事件派发返回后检查 m_inExec：reject 即收口。 */
            XDialog_reject((XDialog*)dlg);
        }
        return;
    }
    if (id == driver->m_backstopId) {
        XWidget* dlg;
        ++driver->m_backstopHits;
        dlg = xidTestFindDialogChild(driver->m_parent);
        if (dlg) {
            if (!driver->m_dialog)
                driver->m_dialog = dlg;
            XDialog_reject((XDialog*)dlg);
        }
    }
}

static XVtable* XIdStaticDriver_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XIdStaticDriver)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXIdStaticDriver_timerEvent);
    return XVTABLE_DEFAULT;
}

static XIdStaticDriver* XIdStaticDriver_create(void)
{
    XIdStaticDriver* d = (XIdStaticDriver*)XMemory_malloc(
        sizeof(XIdStaticDriver), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!d) return NULL;
    XObject_init(&d->m_base);
    XClassGetVtable(d) = XIdStaticDriver_class_init();
    Set_Class_Memory(d, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(d, true);
    d->m_parent = NULL;
    d->m_dialog = NULL;
    d->m_captureId = XTIMER_INVALID_ID;
    d->m_backstopId = XTIMER_INVALID_ID;
    d->m_captureHits = 0;
    d->m_backstopHits = 0;
    return d;
}

/** @brief 起一轮捕获/兜底定时器（每轮静态调用前）。 */
static bool xidDriverArm(XIdStaticDriver* d, XWidget* parent)
{
    if (!d) return false;
    d->m_parent = parent;
    d->m_dialog = NULL;
    d->m_captureHits = 0;
    d->m_backstopHits = 0;
    d->m_captureId = XObject_startTimer((XObject*)d, 20,
                                        XTimerType_CoarseTimer);
    d->m_backstopId = XObject_startTimer((XObject*)d, 3000,
                                         XTimerType_CoarseTimer);
    return d->m_captureId != XTIMER_INVALID_ID &&
           d->m_backstopId != XTIMER_INVALID_ID;
}

/** @brief 收一轮：断定时器并冲掉静态路径 teardown 的 DeferredDelete。
 *  @note 必须冲队列：下一轮按父控件子表捕获时，旧对话框若仍挂着会被
 *        误当成目标（reject 空转 → 新对话框永不收口）。 */
static void xidDriverFinish(XIdStaticDriver* d)
{
    if (!d) return;
    if (d->m_captureId != XTIMER_INVALID_ID)
        XObject_killTimer((XObject*)d, d->m_captureId);
    if (d->m_backstopId != XTIMER_INVALID_ID)
        XObject_killTimer((XObject*)d, d->m_backstopId);
    d->m_captureId = XTIMER_INVALID_ID;
    d->m_backstopId = XTIMER_INVALID_ID;
    d->m_parent = NULL;
    d->m_dialog = NULL;
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
}

XQ_TEST(XInputDialog, staticGetTextAppliesFlagsAndHints)
{
    XWidget* parent = XWidget_create(NULL, 0);
    XIdStaticDriver* driver;
    XString* got;
    XWidget* edit;
    bool ok = true;
    const XWidgetFlags flags = (XWidgetFlags)XWindowType_FramelessWindowHint;
    const XInputMethodHints hints = (XInputMethodHints)(
        (uint32_t)XInputMethodHint_PreferNumbers |
        (uint32_t)XInputMethodHint_NoPredictiveText);
    XQ_REQUIRE(parent != NULL);
    driver = XIdStaticDriver_create();
    XQ_REQUIRE(driver != NULL);
    XQ_REQUIRE(xidDriverArm(driver, parent));

    got = XInputDialog_getText_4(parent, "标题", "请输入口令",
                                 XLineEditEchoMode_Normal, "abc", &ok,
                                 flags, hints);
    XQ_REQUIRE(driver->m_dialog != NULL);
    XQ_CHECK(driver->m_captureHits >= 1);
    XQ_EQ_I64(driver->m_backstopHits, 0);
    XQ_CHECK(!ok); /* 驱动器以 reject 收口（与用户取消同路径）。 */

    /* flags：Qt `new QInputDialog(parent, flags)`（qinputdialog.cpp:1142）。 */
    XQ_CHECK((XWidget_windowFlags(driver->m_dialog) & flags) == flags);
    XQ_CHECK(XWidget_parentWidget(driver->m_dialog) == parent);
    /* hints：对话框本体持有（qinputdialog.cpp:1147）。 */
    XQ_EQ_I64((long long)XWidget_inputMethodHints(driver->m_dialog),
              (long long)hints);
    /* 输入控件取到同一提示（Qt 的 inheritsInputMethodHints=1 等价落地，
     * qinputdialog.cpp:234）。 */
    edit = xidTestChild((XInputDialog*)driver->m_dialog,
                        "qt_input_dialog_edit");
    XQ_REQUIRE(edit != NULL);
    XQ_EQ_I64((long long)XWidget_inputMethodHints(edit), (long long)hints);

    if (got) XClassDelete((XClass*)got);
    xidDriverFinish(driver);
    XClassDelete((XClass*)driver);
    XClassDelete(parent);
}

XQ_TEST(XInputDialog, staticGetItemAppliesFlagsAndHints)
{
    static const char* const items[] = {"HTTP", "SOCKS"};
    XWidget* parent = XWidget_create(NULL, 0);
    XIdStaticDriver* driver;
    XString* got;
    XWidget* combo;
    bool ok = true;
    const XWidgetFlags flags = (XWidgetFlags)XWindowType_FramelessWindowHint;
    const XInputMethodHints hints =
        (XInputMethodHints)(uint32_t)XInputMethodHint_EmailCharactersOnly;
    XQ_REQUIRE(parent != NULL);
    driver = XIdStaticDriver_create();
    XQ_REQUIRE(driver != NULL);
    XQ_REQUIRE(xidDriverArm(driver, parent));

    got = XInputDialog_getItem_3(parent, "标题", "选择协议", items, 2, 1,
                                 true, &ok, flags, hints);
    XQ_REQUIRE(driver->m_dialog != NULL);
    XQ_CHECK(driver->m_captureHits >= 1);
    XQ_EQ_I64(driver->m_backstopHits, 0);
    XQ_CHECK(!ok);
    XQ_CHECK((XWidget_windowFlags(driver->m_dialog) & flags) == flags);
    XQ_EQ_I64((long long)XWidget_inputMethodHints(driver->m_dialog),
              (long long)hints);
    combo = xidTestChild((XInputDialog*)driver->m_dialog,
                         "qt_input_dialog_combo");
    XQ_REQUIRE(combo != NULL);
    XQ_EQ_I64((long long)XComboBox_count((XComboBox*)combo), 2);
    XQ_EQ_I64((long long)XWidget_inputMethodHints(combo), (long long)hints);

    if (got) XClassDelete((XClass*)got);
    xidDriverFinish(driver);
    XClassDelete((XClass*)driver);
    XClassDelete(parent);
}

XQ_TEST(XInputDialog, staticMultiLineTextHintsOverrideMultiLineDefault)
{
    XWidget* parent = XWidget_create(NULL, 0);
    XIdStaticDriver* driver;
    XString* got;
    XWidget* plain;
    bool ok = true;
    const XWidgetFlags flags = (XWidgetFlags)XWindowType_FramelessWindowHint;
    const XInputMethodHints hints =
        (XInputMethodHints)(uint32_t)XInputMethodHint_NoPredictiveText;
    XQ_REQUIRE(parent != NULL);
    driver = XIdStaticDriver_create();
    XQ_REQUIRE(driver != NULL);
    XQ_REQUIRE(xidDriverArm(driver, parent));

    got = XInputDialog_getMultiLineText_3(parent, "标题", "请输入说明",
                                          "line1", &ok, flags, hints);
    XQ_REQUIRE(driver->m_dialog != NULL);
    XQ_CHECK(driver->m_captureHits >= 1);
    XQ_EQ_I64(driver->m_backstopHits, 0);
    XQ_CHECK(!ok);
    XQ_CHECK((XWidget_windowFlags(driver->m_dialog) & flags) == flags);
    XQ_EQ_I64((long long)XWidget_inputMethodHints(driver->m_dialog),
              (long long)hints);
    plain = xidTestChild((XInputDialog*)driver->m_dialog,
                         "qt_input_dialog_plain");
    XQ_REQUIRE(plain != NULL);
    /* 对标 qinputdialog.cpp:249（inheritsInputMethodHints=1）：纯文本编辑
     * 的报告值取对话框提示，**覆盖 QPlainTextEdit 自身的 ImhMultiLine**。 */
    XQ_EQ_I64((long long)XWidget_inputMethodHints(plain), (long long)hints);
    XQ_CHECK((XWidget_inputMethodHints(plain) &
              (XInputMethodHints)XInputMethodHint_MultiLine) == 0);

    if (got) XClassDelete((XClass*)got);
    xidDriverFinish(driver);
    XClassDelete((XClass*)driver);
    XClassDelete(parent);
}

XQ_TEST(XInputDialog, staticNumericOverloadsApplyFlags)
{
    XWidget* parent = XWidget_create(NULL, 0);
    XIdStaticDriver* driver;
    bool ok = true;
    const XWidgetFlags flags = (XWidgetFlags)XWindowType_FramelessWindowHint;
    XQ_REQUIRE(parent != NULL);
    driver = XIdStaticDriver_create();
    XQ_REQUIRE(driver != NULL);

    /* getInt_3：Qt 该重载只收 flags（qinputdialog.h:139-141），自旋框
     * 自带 DigitsOnly。 */
    XQ_REQUIRE(xidDriverArm(driver, parent));
    (void)XInputDialog_getInt_3(parent, "标题", "端口", 3, 1, 5, 1, &ok,
                                flags);
    XQ_REQUIRE(driver->m_dialog != NULL);
    XQ_CHECK(driver->m_captureHits >= 1);
    XQ_EQ_I64(driver->m_backstopHits, 0);
    XQ_CHECK((XWidget_windowFlags(driver->m_dialog) & flags) == flags);
    XQ_CHECK(xidTestChild((XInputDialog*)driver->m_dialog,
                          "qt_input_dialog_spin") != NULL);
    xidDriverFinish(driver);

    /* getDouble_3：同上（qinputdialog.h:143-146 的 flags 在 ok 之后）。 */
    XQ_REQUIRE(xidDriverArm(driver, parent));
    (void)XInputDialog_getDouble_3(parent, "标题", "阈值", 1.5, 0.0, 10.0,
                                   2, &ok, flags);
    XQ_REQUIRE(driver->m_dialog != NULL);
    XQ_CHECK(driver->m_captureHits >= 1);
    XQ_EQ_I64(driver->m_backstopHits, 0);
    XQ_CHECK((XWidget_windowFlags(driver->m_dialog) & flags) == flags);
    XQ_CHECK(xidTestChild((XInputDialog*)driver->m_dialog,
                          "qt_input_dialog_edit") != NULL);
    xidDriverFinish(driver);

    XClassDelete((XClass*)driver);
    XClassDelete(parent);
}

XQ_TEST(XInputDialog, staticGetDoubleAppliesStep)
{
    XWidget* parent = XWidget_create(NULL, 0);
    XIdStaticDriver* driver;
    bool ok = true;
    const XWidgetFlags flags = (XWidgetFlags)XWindowType_FramelessWindowHint;
    XQ_REQUIRE(parent != NULL);
    driver = XIdStaticDriver_create();
    XQ_REQUIRE(driver != NULL);

    /* getDouble_4：Qt 的静态函数在 setDoubleDecimals/setDoubleRange/
     * setDoubleValue 之后调 setDoubleStep(step)
     * （qinputdialog.cpp:1286-1289）⇒ 捕获到的对话框步进必须是 0.5。 */
    XQ_REQUIRE(xidDriverArm(driver, parent));
    (void)XInputDialog_getDouble_4(parent, "标题", "阈值", 1.5, 0.0, 10.0,
                                   2, &ok, flags, 0.5);
    XQ_REQUIRE(driver->m_dialog != NULL);
    XQ_CHECK(driver->m_captureHits >= 1);
    XQ_EQ_I64(driver->m_backstopHits, 0);
    XQ_CHECK(!ok); /* 驱动以 reject 收口（qinputdialog.cpp:1291-1295 的
                    * `if (ok) *ok = !!ret`）。 */
    XQ_CHECK(XInputDialog_doubleStep((XInputDialog*)driver->m_dialog) == 0.5);
    /* 同一批的 range/value/decimals 仍按 Qt 顺序落地、互不干扰。 */
    XQ_CHECK(XInputDialog_doubleMinimum((XInputDialog*)driver->m_dialog)
             == 0.0);
    XQ_CHECK(XInputDialog_doubleMaximum((XInputDialog*)driver->m_dialog)
             == 10.0);
    XQ_EQ_I64(XInputDialog_doubleDecimals((XInputDialog*)driver->m_dialog), 2);
    XQ_CHECK(XInputDialog_doubleValue((XInputDialog*)driver->m_dialog) == 1.5);
    /* step 不扰动输入控件内容（除存储属性外零副作用）。 */
    {
        XLineEdit* edit = (XLineEdit*)xidTestChild(
            (XInputDialog*)driver->m_dialog, "qt_input_dialog_edit");
        XQ_REQUIRE(edit != NULL);
        XQ_EQ_STR(xidCStr(XLineEdit_text(edit)), "1.50");
    }
    xidDriverFinish(driver);

    /* 显式 step = 0：Qt 无条件 setDoubleStep(0)（qinputdialog.cpp:1287-1289），
     * QDoubleSpinBox::setSingleStep 接受 0 ⇒ 步进为 0.0（不是「未给」哨兵）。 */
    XQ_REQUIRE(xidDriverArm(driver, parent));
    (void)XInputDialog_getDouble_4(parent, "标题", "阈值", 1.5, 0.0, 10.0,
                                   2, &ok, flags, 0.0);
    XQ_REQUIRE(driver->m_dialog != NULL);
    XQ_CHECK(XInputDialog_doubleStep((XInputDialog*)driver->m_dialog) == 0.0);
    xidDriverFinish(driver);

    /* 旧入口 getDouble_3 不传 step：原行为不变（缺省 1.0）。 */
    XQ_REQUIRE(xidDriverArm(driver, parent));
    (void)XInputDialog_getDouble_3(parent, "标题", "阈值", 1.5, 0.0, 10.0,
                                   2, &ok, flags);
    XQ_REQUIRE(driver->m_dialog != NULL);
    XQ_CHECK(XInputDialog_doubleStep((XInputDialog*)driver->m_dialog) == 1.0);
    xidDriverFinish(driver);

    /* 负值：QDoubleSpinBox::setSingleStep 直接忽略（qspinbox.cpp:774-782）
     * ⇒ 保持缺省 1.0（旧「钳 0」口径与 Qt 相反，2026-11-27 复核订正）。 */
    XQ_REQUIRE(xidDriverArm(driver, parent));
    (void)XInputDialog_getDouble_4(parent, "标题", "阈值", 1.5, 0.0, 10.0,
                                   2, &ok, flags, -2.5);
    XQ_REQUIRE(driver->m_dialog != NULL);
    XQ_CHECK(XInputDialog_doubleStep((XInputDialog*)driver->m_dialog) == 1.0);
    xidDriverFinish(driver);

    XClassDelete((XClass*)driver);
    XClassDelete(parent);
}

/* ==================== ⑫ doubleStep 浮点步进消费 ====================
 * Qt 的 doubleStep 属性语义（qinputdialog.cpp:1355-1374）：setDoubleStep
 * 落到 doubleSpinBox->setSingleStep，「the step by which the double
 * value is increased and decreased」，只在 DoubleInput 模式相关。本库
 * 浮点承载是行编辑（XInputDialog.c 差异②），步进消费 = 对话框作为行
 * 编辑的事件过滤器，在 DoubleInput 模式拦步进键按 QAbstractSpinBox
 * 语义改值：
 * - Up/Down：stepBy(±(Ctrl?10:1))，事件先 accept（qabstractspinbox.cpp:
 *   995-1025；stepModifier=Ctrl ×10 只作用于普通 Up/Down）；
 * - PageUp/PageDown：stepBy(±10)（:999-1002）；
 * - 步进先解释未结算编辑文本（stepBy 的 pendingEmit 段 :620-627），
 *   文本不可解析 = validate 非 Acceptable ⇒ 不步进；
 * - bound 非循环分支：越界钳到 min/max（:1712-1740，wrapping=false）；
 * - QDoubleSpinBoxPrivate::round 按 decimals 文本化舍入（qspinbox.cpp:
 *   1219-1223 QString::number('f')→toDouble）；
 * - 行编辑被消费（返回 true）——Qt 的焦点在自旋框壳上，行编辑根本
 *   看不到这些键。
 * 投递口径：XCoreApplication_sendEvent（notify 先走对象过滤器链再进
 * 控件 event 入口）——XObject_event_base 直投会绕过过滤器，测不到
 * 消费行为。 */

static int g_xidDoubleChg;    /**< doubleValueChanged 次数。 */
static double g_xidLastDouble; /**< 最近 double 载荷。 */

static void xidDoubleChgSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, double, value);
    ++g_xidDoubleChg;
    g_xidLastDouble = value;
}

/** @brief 给控件投一次键盘按下（经应用 notify：过滤器链先于控件）。 */
static void xidSendKey(XWidget* w, int key, int mods)
{
    XKeyEvent ke;
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, key,
                   (XKeyboardModifiers)mods);
    XCoreApplication_sendEvent((XObject*)w, (XEvent*)&ke);
}

XQ_TEST(XInputDialog, doubleStepStepsCarrierOnKeys)
{
    XInputDialog* dlg = XInputDialog_create(NULL, 0);
    XLineEdit* edit;
    XString* got;
    int chgBefore;
    XQ_REQUIRE(dlg != NULL);
    xidSigReset();
    g_xidDoubleChg = 0;
    g_xidLastDouble = 0.0;
    XObject_connect((XObject*)dlg,
                      XSignal(XInputDialog_doubleValueChanged_signal),
                      (XObject*)dlg, xidDoubleChgSlot,
                      XConnectionType_Direct);

    XInputDialog_setDoubleRange(dlg, 0.0, 10.0);
    XInputDialog_setDoubleValue(dlg, 1.5); /* → DoubleInput 模式。 */
    XInputDialog_setDoubleDecimals(dlg, 2);
    XInputDialog_setDoubleStep(dlg, 0.5);
    /* 查询即建布局（qinputdialog.cpp:569-573 同口径）⇒ 行编辑在位。 */
    got = XInputDialog_labelText(dlg);
    XQ_REQUIRE(got != NULL);
    XClassDelete((XClass*)got);
    edit = (XLineEdit*)xidTestChild(dlg, "qt_input_dialog_edit");
    XQ_REQUIRE(edit != NULL);
    XQ_EQ_STR(xidCStr(XLineEdit_text(edit)), "1.50");
    /* setup 期的 setter 各发过信号；从此处起只数**按键**引发的发射。 */
    g_xidDoubleChg = 0;

    /* Up → stepBy(+1)：1.5+0.5=2.0，行编辑回灌 "2.00"，一发
     * doubleValueChanged(2.0)。 */
    xidSendKey((XWidget*)edit, XKey_Up, 0);
    XQ_CHECK(XInputDialog_doubleValue(dlg) == 2.0);
    XQ_EQ_STR(xidCStr(XLineEdit_text(edit)), "2.00");
    XQ_EQ_I64(g_xidDoubleChg, 1);
    XQ_CHECK(g_xidLastDouble == 2.0);

    /* Down → stepBy(-1)：2.0-0.5=1.5。 */
    xidSendKey((XWidget*)edit, XKey_Down, 0);
    XQ_CHECK(XInputDialog_doubleValue(dlg) == 1.5);
    XQ_EQ_STR(xidCStr(XLineEdit_text(edit)), "1.50");
    XQ_EQ_I64(g_xidDoubleChg, 2);

    /* bound 非循环钳位：值在 max 时 Up 不越界也不发信号。 */
    XInputDialog_setDoubleValue(dlg, 10.0);
    XQ_EQ_I64(g_xidDoubleChg, 3);
    xidSendKey((XWidget*)edit, XKey_Up, 0);
    XQ_CHECK(XInputDialog_doubleValue(dlg) == 10.0);
    XQ_EQ_I64(g_xidDoubleChg, 3);

    /* Ctrl+Up ×10（stepModifier 只作用于普通 Up/Down）：3.0+5.0=8.0。 */
    XInputDialog_setDoubleValue(dlg, 3.0);
    XQ_EQ_I64(g_xidDoubleChg, 4);
    xidSendKey((XWidget*)edit, XKey_Up,
               (int)XKeyboardModifier_ControlModifier);
    XQ_CHECK(XInputDialog_doubleValue(dlg) == 8.0);
    XQ_EQ_I64(g_xidDoubleChg, 5);

    /* PageDown ×10：8.0-5.0=3.0。 */
    xidSendKey((XWidget*)edit, XKey_PageDown, 0);
    XQ_CHECK(XInputDialog_doubleValue(dlg) == 3.0);
    XQ_EQ_I64(g_xidDoubleChg, 6);

    /* decimals 舍入（QDoubleSpinBoxPrivate::round）：step=0.333、值 3.0
     * Down → 2.667 → "2.67"（setDoubleValue 写同值不发信号，计数不增）。 */
    XInputDialog_setDoubleStep(dlg, 0.333);
    XInputDialog_setDoubleValue(dlg, 3.0);
    XQ_EQ_I64(g_xidDoubleChg, 6);
    xidSendKey((XWidget*)edit, XKey_Down, 0);
    XQ_CHECK(XInputDialog_doubleValue(dlg) == 2.67);
    XQ_EQ_STR(xidCStr(XLineEdit_text(edit)), "2.67");
    XQ_EQ_I64(g_xidDoubleChg, 7);

    /* 未结算编辑文本先解释（stepBy 的 pendingEmit interpret）：文本改写
     * "5.25" 后 Down → 5.25-0.333=4.917 → "4.92"（解释静默、只发最终
     * 值一发）。 */
    XLineEdit_setText(edit, "5.25");
    xidSendKey((XWidget*)edit, XKey_Down, 0);
    XQ_CHECK(XInputDialog_doubleValue(dlg) == 4.92);
    XQ_EQ_STR(xidCStr(XLineEdit_text(edit)), "4.92");
    XQ_EQ_I64(g_xidDoubleChg, 8);

    /* 非法文本不步进（validate 非 Acceptable ⇒ dontstep）：值不变。 */
    XLineEdit_setText(edit, "abc");
    xidSendKey((XWidget*)edit, XKey_Up, 0);
    XQ_CHECK(XInputDialog_doubleValue(dlg) == 4.92);
    XQ_EQ_I64(g_xidDoubleChg, 8);

    /* step = 0：步进零变化、不发信号（setDoubleStep(0) 的回灌会把行
     * 编辑文本重铺为存储值的 "4.92"）。 */
    XInputDialog_setDoubleStep(dlg, 0.0);
    chgBefore = g_xidDoubleChg;
    xidSendKey((XWidget*)edit, XKey_Up, 0);
    XQ_CHECK(XInputDialog_doubleValue(dlg) == 4.92);
    XQ_EQ_I64(g_xidDoubleChg, chgBefore);

    /* TextInput 模式该承载不消费（doubleStep 只在 DoubleInput 相关，
     * qinputdialog.cpp:1358-1361）：Up 不改文本、不发 double 信号。 */
    XInputDialog_setInputMode(dlg, XInputDialog_TextInput);
    XLineEdit_setText(edit, "hello");
    chgBefore = g_xidDoubleChg;
    xidSendKey((XWidget*)edit, XKey_Up, 0);
    XQ_EQ_I64(XInputDialog_inputMode(dlg), XInputDialog_TextInput);
    XQ_EQ_STR(xidCStr(XLineEdit_text(edit)), "hello");
    XQ_EQ_I64(g_xidDoubleChg, chgBefore);

    XClassDelete((XClass*)dlg);
}

XQ_TEST(XInputDialog, staticGetDoubleStepConsumedOnUpDown)
{
    XWidget* parent = XWidget_create(NULL, 0);
    XIdStaticDriver* driver;
    XLineEdit* edit;
    bool ok = true;
    const XWidgetFlags flags = (XWidgetFlags)XWindowType_FramelessWindowHint;
    XQ_REQUIRE(parent != NULL);
    driver = XIdStaticDriver_create();
    XQ_REQUIRE(driver != NULL);

    /* 静态 getDouble_4（step=0.5）：行编辑上的 Up 同样按步进语义改值
     * （消费逻辑与实例路径共用同一实现；过滤器在便捷路径建行编辑时
     * 同点装配）。 */
    XQ_REQUIRE(xidDriverArm(driver, parent));
    (void)XInputDialog_getDouble_4(parent, "标题", "阈值", 1.5, 0.0, 10.0,
                                   2, &ok, flags, 0.5);
    XQ_REQUIRE(driver->m_dialog != NULL);
    XQ_CHECK(!ok); /* 驱动器以 reject 收口。 */
    edit = (XLineEdit*)xidTestChild((XInputDialog*)driver->m_dialog,
                                    "qt_input_dialog_edit");
    XQ_REQUIRE(edit != NULL);
    XQ_EQ_STR(xidCStr(XLineEdit_text(edit)), "1.50");
    /* exec 已收口但对象仍存活（xidDriverFinish 才冲 DeferredDelete）：
     * 行编辑 Up → 1.5+0.5=2.0（静态路径行编辑不在 m_inputWidget，新值
     * 由步进实现按同一 dec 口径直写行编辑）。 */
    xidSendKey((XWidget*)edit, XKey_Up, 0);
    XQ_CHECK(XInputDialog_doubleValue((XInputDialog*)driver->m_dialog)
             == 2.0);
    XQ_EQ_STR(xidCStr(XLineEdit_text(edit)), "2.00");
    xidDriverFinish(driver);

    XClassDelete((XClass*)driver);
    XClassDelete(parent);
}

#endif /* 模块开关 */
