/**
 * @file       XAbstractSpinBoxAlignTest.c
 * @brief      XAbstractSpinBox × Qt 6.8 QAbstractSpinBox 对齐契约测试。
 * @details    对齐依据：/opt/Qt/6.8.3/gcc_64/include/QtWidgets/
 *             qabstractspinbox.h 与 Qt 6.8 源码
 *             src/widgets/widgets/qabstractspinbox.cpp，关键行为用本机
 *             Qt 6.8.0（系统 Qt，offscreen）探针实测：
 *             - 构造默认值：buttonSymbols=UpDownArrows(0)、wrapping=false、
 *               keyboardTracking=true、frame=true、
 *               correctionMode=CorrectToPreviousValue(0)、accelerated=false、
 *               groupSeparatorShown=false、readOnly=false、
 *               specialValueText 为空；焦点策略 WheelFocus
 *               （qabstractspinbox.cpp:1605 setFocusPolicy(Qt::WheelFocus)）；
 *             - 基类 stepEnabled（QMetaType::UnknownType）恒 StepNone
 *               （qabstractspinbox.cpp:537-552）；
 *             - 公共槽 clear()：清成「前缀+后缀」并置内部 cleared
 *               （qabstractspinbox.cpp:510-517，子类保留前后缀/分段）；
 *             - editingFinished 信号：内嵌编辑框 editingFinished 的转发
 *               （qabstractspinbox.cpp focusOutEvent 的 emit editingFinished）；
 *             - Return/Enter：interpret + selectAll + 忽略事件 +
 *               editingFinished + 转发内嵌编辑框 returnPressed
 *               （qabstractspinbox.cpp:1048-1052，探针实测两者各 1 次）；
 *             - Up/Down/PageUp/PageDown 事件先 accept 再判步进使能
 *               （qabstractspinbox.cpp:1006-1010），禁用时也吞键、不转投
 *               内嵌编辑框；
 *             - 步进按钮长按：spinButtonPress 在基类（无值域）下不启动
 *               连发（stepEnabled 恒 StepNone），状态位保持 None。
 * @note       本文件只测「基类」行为；QSpinBox 专有量程/文本转换见
 *             XSpinBoxAlignTest.c，日期时间子类见各自文件。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XABSTRACTSPINBOX_ON && XLINEEDIT_ON

#include "XAbstractSpinBox.h"
#include "XLineEdit.h"
#include "XWidget.h"
#include "XObject.h"
#include "XObject_Protected.h"
#include "XEvent.h"
#include "XVarList.h"
#include "XCoreApplication.h" /* 真实派发链：sendEvent 到桥接窗口 */

/** @brief editingFinished 转发计数（静态单槽，用例内清零）。 */
static int xq_asb_editingFinished = 0;
/** @brief 内嵌编辑框 returnPressed 计数（Return 转发口径，用例内清零）。 */
static int xq_asb_editReturnPressed = 0;
/** @brief 内嵌编辑框**自身** editingFinished 计数（用于判明「谁结算了回车」：
 *         过滤器生效时它必须为 0——键根本到不了编辑框；若为 1 说明键被编辑框
 *         处理了（那就是双发路径的第一发）。 */
static int xq_asb_editEditingFinished = 0;

static void xq_asb_onEditingFinished(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++xq_asb_editingFinished;
}

static void xq_asb_onEditReturnPressed(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++xq_asb_editReturnPressed;
}

static void xq_asb_onEditEditingFinished(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++xq_asb_editEditingFinished;
}

/** @brief P3-04：inputMethodQuery 转发内嵌行编辑 + ImHints 按位或
 *         （对标 QAbstractSpinBox::inputMethodQuery，
 *         qabstractspinbox.cpp:732-743）。
 *         可观察面：壳（旋钮）本体的查询应等于内嵌行编辑的同名查询
 *         （ImSurroundingText 取行编辑文本、ImCursorPosition 取光标位），
 *         ImHints 在壳自身 hints 非零时按位或上自身 hints。 */
XQ_TEST(XAbstractSpinBox, inputMethodQueryForwardsLineEdit)
{
#if XINPUTMETHOD_ON
    XAbstractSpinBox* spin = XAbstractSpinBox_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XLineEdit* edit;
    XVariant* boxValue;
    XVariant* editValue;
    XQ_REQUIRE(spin != NULL);
    edit = XAbstractSpinBox_lineEdit(spin);
    XQ_REQUIRE(edit != NULL);

    /* 行编辑里放一段文本并把光标放到末尾（ImSurroundingText /
     * ImCursorPosition 在两处都应可读）。 */
    XLineEdit_setText(edit, "123456");
    XLineEdit_setCursorPosition(edit, 4);

    /* ① ImSurroundingText：壳 == 行编辑（旧实现落到 XWidget 默认实现，
     *    该项返回 NULL ⇒ 断言会失败）。 */
    boxValue = XWidget_inputMethodQuery_base((const XWidget*)spin,
                                        XInputMethodQuery_ImSurroundingText);
    editValue = XWidget_inputMethodQuery_base((const XWidget*)edit,
                                         XInputMethodQuery_ImSurroundingText);
    XQ_CHECK_PTR(boxValue);
    XQ_CHECK_PTR(editValue);
    if (boxValue && editValue) {
        const XString* a = XVariant_toString_ref(boxValue);
        const XString* b = XVariant_toString_ref(editValue);
        XQ_CHECK(a != NULL && b != NULL);
        if (a && b)
            XQ_CHECK(XString_equals(a, b, XChar_CaseSensitive));
        if (a)
            XQ_CHECK_MSG(XString_equals_utf8(a, "123456",
                                             XChar_CaseSensitive),
                         "壳的 ImSurroundingText 应为行编辑文本");
    }
    if (boxValue) XClassDelete((XClass*)boxValue);
    if (editValue) XClassDelete((XClass*)editValue);

    /* ② ImCursorPosition：壳 == 行编辑 == 4。 */
    boxValue = XWidget_inputMethodQuery_base((const XWidget*)spin,
                                        XInputMethodQuery_ImCursorPosition);
    XQ_CHECK_PTR(boxValue);
    if (boxValue) {
        XQ_EQ_I64(XVariant_toInt(boxValue), 4);
        XClassDelete((XClass*)boxValue);
    }

    /* ③ ImHints：壳自身 hints 为零时原样透传行编辑的值；非零时按位或
     *    （qabstractspinbox.cpp:737-741）。 */
    XWidget_setInputMethodHints((XWidget*)spin, 0);
    XWidget_setInputMethodHints((XWidget*)edit,
                                XInputMethodHint_NoPredictiveText);
    boxValue = XWidget_inputMethodQuery_base((const XWidget*)spin,
                                        XInputMethodQuery_ImHints);
    XQ_CHECK_PTR(boxValue);
    if (boxValue) {
        XQ_EQ_I64(XVariant_toInt(boxValue),
                  (int)XInputMethodHint_NoPredictiveText);
        XClassDelete((XClass*)boxValue);
    }
    XWidget_setInputMethodHints((XWidget*)spin,
                                XInputMethodHint_DigitsOnly);
    boxValue = XWidget_inputMethodQuery_base((const XWidget*)spin,
                                        XInputMethodQuery_ImHints);
    XQ_CHECK_PTR(boxValue);
    if (boxValue) {
        XQ_EQ_I64(XVariant_toInt(boxValue),
                  (int)(XInputMethodHint_DigitsOnly |
                        XInputMethodHint_NoPredictiveText));
        XClassDelete((XClass*)boxValue);
    }

    /* ④ 无内嵌行编辑（setLineEdit(NULL)）⇒ 转发无源，返回无效变体。 */
    XAbstractSpinBox_setLineEdit(spin, NULL);
    boxValue = XWidget_inputMethodQuery_base((const XWidget*)spin,
                                        XInputMethodQuery_ImSurroundingText);
    XQ_CHECK(boxValue == NULL);
    if (boxValue) XClassDelete((XClass*)boxValue);

    XClassDelete((XClass*)spin);
#else
    XQ_CHECK(1); /* XINPUTMETHOD_ON=0：转发路径不参与编译。 */
#endif
}

/** @brief 构造默认值（逐项对齐 Qt 6.8 探针与源码构造口径）。 */
XQ_TEST(XAbstractSpinBox, constructorDefaults)
{
    XAbstractSpinBox* spin = XAbstractSpinBox_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XLineEdit* edit;
    XQ_REQUIRE(spin != NULL);

    /* qabstractspinbox.cpp 构造：buttonSymbols 默认 UpDownArrows(0)，
     * correctionMode 默认 CorrectToPreviousValue(0)，wrapping 关，
     * keyboardTracking 开，frame 开（Qt 探针 hasFrame=1），
     * accelerated/groupSeparator 关，readOnly 关。 */
    XQ_EQ_I64(XAbstractSpinBox_buttonSymbols(spin),
              XAbstractSpinBoxButtonSymbols_UpDownArrows);
    XQ_EQ_I64(XAbstractSpinBox_correctionMode(spin),
              XAbstractSpinBoxCorrectionMode_CorrectToPreviousValue);
    XQ_CHECK(!XAbstractSpinBox_wrapping(spin));
    XQ_CHECK(XAbstractSpinBox_keyboardTracking(spin));
    XQ_CHECK(XAbstractSpinBox_hasFrame(spin));
    XQ_CHECK(!XAbstractSpinBox_isAccelerated(spin));
    XQ_CHECK(!XAbstractSpinBox_isGroupSeparatorShown(spin));
    XQ_CHECK(!XAbstractSpinBox_isReadOnly(spin));
    XQ_EQ_STR(XAbstractSpinBox_specialValueText(spin), "");

    /* 内嵌编辑框：Qt 构造即建（QAbstractSpinBoxPrivate::init 的
     * d->edit = new QLineEdit），本库同一口径；编辑框父控件=微调框本体。 */
    edit = XAbstractSpinBox_lineEdit(spin);
    XQ_CHECK_PTR(edit);
    XQ_CHECK(XWidget_parentWidget((XWidget*)edit) == (XWidget*)spin);
    /* 基类（type=Unknown）无值域 ⇒ 构造期文本为空、无步进方向。 */
    XQ_EQ_STR(XAbstractSpinBox_text(spin), "");
    XQ_EQ_I64(XAbstractSpinBox_stepEnabled_base(spin),
              XAbstractSpinBoxStepEnabledFlag_StepNone);
    /* Qt 构造 setFocusPolicy(Qt::WheelFocus)（qabstractspinbox.cpp:1605：
     * Tab+点击+滚轮可聚焦）。 */
    XQ_EQ_I64(XWidget_focusPolicy((XWidget*)spin),
              XWidgetFocusPolicy_WheelFocus);
    /* Qt 构造 setSizePolicy(Minimum, Fixed)（qabstractspinbox.cpp:1606）：
     * 水平可增长、垂直锁在 sizeHint。 */
    {
        XWidgetSizePolicy sp = XWidget_sizePolicy((XWidget*)spin);
        XQ_EQ_I64(XWidgetSizePolicy_horizontalPolicy(&sp),
                  XWidgetSizePolicy_Minimum);
        XQ_EQ_I64(XWidgetSizePolicy_verticalPolicy(&sp),
                  XWidgetSizePolicy_Fixed);
    }

    XClassDelete((XClass*)spin);
}

/** @brief 公共 clear() 槽 + editingFinished 转发（Qt 6.8 实测口径）。 */
XQ_TEST(XAbstractSpinBox, clearAndEditingFinished)
{
    XAbstractSpinBox* spin = XAbstractSpinBox_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XLineEdit* edit;
    XConnection* conn;
    XQ_REQUIRE(spin != NULL);
    edit = XAbstractSpinBox_lineEdit(spin);
    XQ_REQUIRE(edit != NULL);

    /* 属性 setter/getter 往返（Qt 公共 API 一一对应）。 */
    XAbstractSpinBox_setWrapping(spin, true);
    XQ_CHECK(XAbstractSpinBox_wrapping(spin));
    XAbstractSpinBox_setKeyboardTracking(spin, false);
    XQ_CHECK(!XAbstractSpinBox_keyboardTracking(spin));
    XAbstractSpinBox_setSpecialValueText(spin, "none");
    XQ_EQ_STR(XAbstractSpinBox_specialValueText(spin), "none");
    XAbstractSpinBox_setButtonSymbols(spin,
                                      XAbstractSpinBoxButtonSymbols_PlusMinus);
    XQ_EQ_I64(XAbstractSpinBox_buttonSymbols(spin),
              XAbstractSpinBoxButtonSymbols_PlusMinus);
    XAbstractSpinBox_setReadOnly(spin, true);
    XQ_CHECK(XAbstractSpinBox_isReadOnly(spin));

    /* clear() 公共槽（qabstractspinbox.cpp:510-517 基类形态：清空文本）。
     * 基类无前后缀概念 ⇒ 清完就是空串。 */
    XLineEdit_setText(edit, "abc");
    XQ_EQ_STR(XAbstractSpinBox_text(spin), "abc");
    XAbstractSpinBox_clear(spin);
    XQ_EQ_STR(XAbstractSpinBox_text(spin), "");

    /* editingFinished 转发：内嵌编辑框的 editingFinished → 本控件同名
     * 信号（XAbstractSpinBox_editingFinished_signal）。真发一次编辑框
     * 信号，断言恰好转发 1 次（不多发）。 */
    xq_asb_editingFinished = 0;
    conn = XObject_connect(
        (XObject*)spin,
        (size_t)XAbstractSpinBox_editingFinished_signal(spin),
        (XObject*)spin, xq_asb_onEditingFinished, XConnectionType_Direct);
    XQ_CHECK_PTR(conn);
    {
        XVarList* args = XVarList_create(0);
        XQ_REQUIRE(args != NULL);
        XObject_emitSignal((XObject*)edit,
                           (size_t)XLineEdit_editingFinished_signal(edit),
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    }
    XQ_EQ_I64(xq_asb_editingFinished, 1);

    XClassDelete((XClass*)spin);
}

/** @brief Up/Down 键在步进禁用时仍被接受（qabstractspinbox.cpp:1006-1010
 *         的 `event->accept(); ... if (!(stepEnabled() & ...)) return;`）。 */
XQ_TEST(XAbstractSpinBox, stepKeyAcceptedWhenDisabled)
{
    XAbstractSpinBox* spin = XAbstractSpinBox_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XKeyEvent ke;
    XQ_REQUIRE(spin != NULL);

    /* 基类 stepEnabled 恒 StepNone ⇒ Up 不步进，但事件必须被接受
     * （Qt 先 accept 再判使能；不接受会让内嵌编辑框把 Up 当光标移动）。 */
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, XKey_Up,
                   XKeyboardModifier_NoModifier);
    XObject_event_base((XObject*)spin, (XEvent*)&ke);
    XQ_CHECK(XEvent_isAccepted((XEvent*)&ke));

    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, XKey_PageDown,
                   XKeyboardModifier_NoModifier);
    XObject_event_base((XObject*)spin, (XEvent*)&ke);
    XQ_CHECK(XEvent_isAccepted((XEvent*)&ke));

    XClassDelete((XClass*)spin);
}

/** @brief Return 同时发 editingFinished 与内嵌编辑框 returnPressed
 *         （qabstractspinbox.cpp:1048-1052；本机 Qt 探针实测各 1 次）。 */
XQ_TEST(XAbstractSpinBox, returnKeyForwardsReturnPressed)
{
    XAbstractSpinBox* spin = XAbstractSpinBox_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XLineEdit* edit;
    XKeyEvent ke;
    XConnection* cFinished;
    XConnection* cReturn;
    XQ_REQUIRE(spin != NULL);
    edit = XAbstractSpinBox_lineEdit(spin);
    XQ_REQUIRE(edit != NULL);
    cFinished = XObject_connect(
        (XObject*)spin,
        (size_t)XAbstractSpinBox_editingFinished_signal(spin),
        (XObject*)spin, xq_asb_onEditingFinished, XConnectionType_Direct);
    cReturn = XObject_connect(
        (XObject*)edit,
        (size_t)XLineEdit_returnPressed_signal(edit),
        (XObject*)edit, xq_asb_onEditReturnPressed,
        XConnectionType_Direct);
    XQ_CHECK_PTR(cFinished);
    XQ_CHECK_PTR(cReturn);

    xq_asb_editingFinished = 0;
    xq_asb_editReturnPressed = 0;
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, XKey_Return,
                   XKeyboardModifier_NoModifier);
    XObject_event_base((XObject*)spin, (XEvent*)&ke);
    /* 两者各一次：qabstractspinbox.cpp:1051-1052 `emit editingFinished();
     * emit d->edit->returnPressed();`。 */
    XQ_EQ_I64(xq_asb_editingFinished, 1);
    XQ_EQ_I64(xq_asb_editReturnPressed, 1);
    /* Return 被本控件消费（event->ignore()：不重新投递）——取值后
     * isAccepted 为 false 即 Qt 的 ignore 语义（不派发到父控件）。 */
    XQ_CHECK(!XEvent_isAccepted((XEvent*)&ke));

    XClassDelete((XClass*)spin);
}

/** @brief 基类步进按钮连发入口在无值域时不解锁（stepEnabled 恒 StepNone
 *         ——对标 Qt QAbstractSpinBoxPrivate::updateState 的使能闸）。 */
XQ_TEST(XAbstractSpinBox, spinButtonPressNoStepWithoutRange)
{
    XAbstractSpinBox* spin = XAbstractSpinBox_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(spin != NULL);
    XQ_EQ_I64(XAbstractSpinBox_buttonState(spin),
              XAbstractSpinBoxButtonState_None);
    XAbstractSpinBox_spinButtonPress(spin, true);
    /* 无步进方向 ⇒ 不起连发：状态位仍 None、无「按住」态。 */
    XQ_EQ_I64(XAbstractSpinBox_buttonState(spin),
              XAbstractSpinBoxButtonState_None);
    XQ_CHECK(!XAbstractSpinBox_isSpinButtonActive(spin));
    XAbstractSpinBox_spinButtonRelease(spin);
    XQ_CHECK(!XAbstractSpinBox_isSpinButtonActive(spin));
    /* 基类无前后缀：虚槽恒空串（clear 组合文本的依据）。 */
    XQ_EQ_STR(XAbstractSpinBox_prefixText_base(spin), "");
    XQ_EQ_STR(XAbstractSpinBox_suffixText_base(spin), "");
    XClassDelete((XClass*)spin);
}

/**
 * @brief      真实按键路径下回车**只结算一次**（编辑框→容器不双发）。
 * @details    Qt 的焦点代理方向是 `d->edit->setFocusProxy(this)`
 *             （qabstractspinbox.cpp:691）⇒ 焦点在**容器**上、回车直奔
 *             `QAbstractSpinBox::keyPressEvent`（:1045-1053）⇒ 行编辑看不到
 *             该键 ⇒ `editingFinished` / `edit->returnPressed` 各 **1** 次。
 *             本库焦点代理方向相反（焦点落**编辑框**）⇒ 编辑框先发一次
 *             （控制器 accepted → 壳 editingFinished → 转发槽），事件 ignore
 *             上抛后容器 Return 分支**再发一次** ⇒ 双发（矩阵曾记偏差）。
 *             **修法**：容器在编辑框上装事件过滤器
 *             （`VXAbstractSpinBox_eventFilter`），把「交给编辑框那一次」
 *             吃掉并 ignore ⇒ 只有容器的 Return 分支结算。
 * @note       本用例走**真实派发链**（`XCoreApplication_sendEvent` 到桥接
 *             窗口 → `XWidget_dispatchKeyEvent` → 焦点控件 → 父链上抛），
 *             与上一个用例（直发 `XObject_event_base` 到容器、不过过滤器）
 *             互补：**只有本用例能抓到双发回归**。
 */
XQ_TEST(XAbstractSpinBox, returnKeySingleEmitOnRealDispatch)
{
    XWidget* top = XWidget_create(NULL, 0);
    XAbstractSpinBox* spin;
    XLineEdit* edit;
    XKeyEvent ke;
    XQ_REQUIRE(top != NULL);
    XWidget_resize(top, 220, 120);
    XWidget_show(top);
    spin = XAbstractSpinBox_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                      (XWidget*)top, 0);
    XQ_REQUIRE(spin != NULL);
    edit = XAbstractSpinBox_lineEdit(spin);
    XQ_REQUIRE(edit != NULL);
    XQ_REQUIRE(XWidget_nativeWindow(top) != NULL);

    XObject_connect((XObject*)spin,
                    (size_t)XAbstractSpinBox_editingFinished_signal(spin),
                    (XObject*)spin, xq_asb_onEditingFinished,
                    XConnectionType_Direct);
    XObject_connect((XObject*)edit,
                    (size_t)XLineEdit_returnPressed_signal(edit),
                    (XObject*)edit, xq_asb_onEditReturnPressed,
                    XConnectionType_Direct);
    XObject_connect((XObject*)edit,
                    (size_t)XLineEdit_editingFinished_signal(edit),
                    (XObject*)edit, xq_asb_onEditEditingFinished,
                    XConnectionType_Direct);

    /* 焦点落到内嵌编辑框（本库焦点代理方向：容器代理到编辑框）。 */
    XWidget_setFocus((XWidget*)edit);
    xq_asb_editingFinished = 0;
    xq_asb_editReturnPressed = 0;
    xq_asb_editEditingFinished = 0;
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, XKey_Return,
                   XKeyboardModifier_NoModifier);
    XCoreApplication_sendEvent((XObject*)XWidget_nativeWindow(top),
                               (XEvent*)&ke);
    /* **决定性断言**：编辑框自身 editingFinished == 0 —— 回车被过滤器吃掉、
       根本没有落到编辑框（Qt 的「焦点在容器、编辑框看不到 Enter」同构）。
       若这条不为 0，说明键走的是编辑框路径，那 counters 的 1/1 就是
       「编辑框发一次」而不是「容器结算一次」，双发回归会漏检。 */
    XQ_EQ_I64(xq_asb_editEditingFinished, 0);
    /* 各恰 1 次（修复前这里是 2 / 2）。 */
    XQ_EQ_I64(xq_asb_editingFinished, 1);
    XQ_EQ_I64(xq_asb_editReturnPressed, 1);
    XClassDeinit((XClass*)&ke);

    XClassDelete((XClass*)top); /* spin 随父释放 */
}

/**
 * @brief      失焦口径：**未编辑过**的失焦也要发 editingFinished（Qt 口径）。
 * @details    对标 Qt：`QAbstractSpinBox::focusOutEvent`（qabstractspinbox.cpp:
 *             1188-1196）末尾**无条件** `emit editingFinished();`——不检查
 *             「用户是否编辑过」。而 `QLineEdit::focusOutEvent`
 *             （qlineedit.cpp:1955-1960）则有 `d->edited` 门禁。
 *             两者的区别正是本用例要锁的：**容器**口径无条件，
 *             **内嵌行编辑**口径有条件。
 *             本库的容器 `VXAbstractSpinBox_focusOutEvent` 也是无条件发，
 *             但焦点在本库落在**内嵌编辑框**（焦点代理方向与 Qt 相反，
 *             XAbstractSpinBox.c:482 已登记）⇒ 失焦事件先到编辑框；
 *             编辑框的转发槽受 `d->edited` 门禁（XLineEdit.c:1225-1240）
 *             ⇒ 未编辑时**整条链一发都不发**（容器收不到 FOCUS_OUT）。
 * @note       本用例先按 Qt 口径断言（未编辑失焦 ⇒ 恰 1 次）。若当前实现
 *             （容器收不到焦点事件 ⇒ 0 次）使它失败，即坐实矩阵该行
 *             「失焦口径不同」的残留偏差，需在容器侧改由编辑框转发槽
 *             之外的路径补发。
 */
XQ_TEST(XAbstractSpinBox, focusOutEmitsEvenWithoutEdit)
{
    XWidget* top = XWidget_create(NULL, 0);
    XAbstractSpinBox* spin;
    XLineEdit* edit;
    XWidget* other;
    XFocusEvent fe;
    XQ_REQUIRE(top != NULL);
    XWidget_resize(top, 240, 140);
    XWidget_show(top);
    spin = XAbstractSpinBox_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                      (XWidget*)top, 0);
    other = XWidget_create((XWidget*)top, 0);
    XQ_REQUIRE(spin != NULL && other != NULL);
    edit = XAbstractSpinBox_lineEdit(spin);
    XQ_REQUIRE(edit != NULL);

    XObject_connect((XObject*)spin,
                    (size_t)XAbstractSpinBox_editingFinished_signal(spin),
                    (XObject*)spin, xq_asb_onEditingFinished,
                    XConnectionType_Direct);

    /* 焦点在编辑框，且**从未编辑过**。 */
    XWidget_setFocus((XWidget*)edit);
    XQ_CHECK(XWidget_hasFocus((XWidget*)edit));
    xq_asb_editingFinished = 0;
    xq_asb_editEditingFinished = 0;

    /* 直接把 FOCUS_OUT 派给控件自身（真实焦点切换在无 WM 的测试环境里
     * 依赖平台窗口，此处按「事件到达容器」的契约断言）。 */
    XFocusEvent_init(&fe, XEVENT_TYPE_FOCUS_OUT, XFocusReason_Other);
    XObject_event_base((XObject*)spin, (XEvent*)&fe);
    /* Qt：容器无条件发 1 次（qabstractspinbox.cpp:1196）。 */
    XQ_EQ_I64(xq_asb_editingFinished, 1);
    XClassDeinit((XClass*)&fe);

    /* **真实路径**：焦点从内嵌编辑框移到别的控件（本库焦点落编辑框）
     * ⇒ 容器是否也收到 FOCUS_OUT？若收不到，则「未编辑失焦不发」的
     * 偏差在真实交互里成立（容器侧的无条件发射形同虚设）。 */
    XWidget_setFocus((XWidget*)edit);
    xq_asb_editingFinished = 0;
    xq_asb_editEditingFinished = 0;
    XWidget_setFocus((XWidget*)other);
    XQ_CHECK(!XWidget_hasFocus((XWidget*)edit));
    /* 编辑框自身：受「编辑过才提交」门禁 ⇒ 0 次（这是 QLineEdit 的正确口径）。
       容器：Qt 口径要求 1 次。 */
    XQ_EQ_I64(xq_asb_editEditingFinished, 0);
    XQ_EQ_I64(xq_asb_editingFinished, 1);

    XClassDelete((XClass*)top);
}

/* [2026-12-11 第五波 WIDGET] 基类 sizeHint/minimumSizeHint 虚槽：
 * Qt 两函数在 QAbstractSpinBox 基类实现（qabstractspinbox.cpp:866/904），
 * 未覆写的派生类经基类回落；旧 X 基类无槽 ⇒ 裸基类查询恒 (-1,-1)，
 * 特殊值文本变化对尺寸不可见。 */
XQ_TEST(XAbstractSpinBox, baseSizeHintsReflectSpecialValueText)
{
    XAbstractSpinBox* spin = XAbstractSpinBox_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XSize shLong;
    XSize shShort;
    XSize mhLong;
    XQ_REQUIRE(spin != NULL);

    XAbstractSpinBox_setSpecialValueText(
        spin, "MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMM");
    shLong = XWidget_sizeHint_base((XWidget*)spin);
    mhLong = XWidget_minimumSizeHint_base((XWidget*)spin);
    /* 旧行为：两枚提示都是构造期未设的 (-1,-1)。 */
    XQ_CHECK(shLong.width > 0 && shLong.height > 0);
    XQ_CHECK(mhLong.width > 0 && mhLong.height > 0);

    XAbstractSpinBox_setSpecialValueText(spin, "");
    shShort = XWidget_sizeHint_base((XWidget*)spin);
    /* setSpecialValueText 只失效 sizeHint 缓存（Qt :246），特殊值文本
       撤掉后首选宽必须变小；旧实现没有基类槽 ⇒ 两次数值恒 -1。 */
    XQ_CHECK(shLong.width > shShort.width);

    XClassDelete((XClass*)spin);
}

/* [2026-12-11 第五波 WIDGET] LayoutDirectionChange 重算行编辑几何：
 * Qt QAbstractSpinBox::event 的分支（qabstractspinbox.cpp:759-760）
 * 调 updateEditFieldGeometry；X 侧该事件路由到 changeEvent。可观测点
 * 取「方向位对齐」——把行编辑的方向单独拨错后，向容器派发方向变更
 * 事件，行编辑方向必须被纠正回容器方向（旧实现无此分支 ⇒ 保持错值）。 */
XQ_TEST(XAbstractSpinBox, layoutDirectionChangeSyncsLineEdit)
{
    XWidget* top = XWidget_create(NULL, 0);
    XAbstractSpinBox* spin;
    XLineEdit* edit;
    XEvent event;
    XQ_REQUIRE(top != NULL);
    XWidget_resize(top, 240, 140);
    XWidget_show(top);
    spin = XAbstractSpinBox_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                      (XWidget*)top, 0);
    XQ_REQUIRE(spin != NULL);
    edit = XAbstractSpinBox_lineEdit(spin);
    XQ_REQUIRE(edit != NULL);

    XWidget_setLayoutDirection((XWidget*)spin,
                               XWidgetLayoutDirection_RightToLeft);
    XQ_EQ_I64(XWidget_layoutDirection((XWidget*)spin),
              XWidgetLayoutDirection_RightToLeft);
    /* 单独把内嵌编辑框拨回 LTR（模拟方向位失配）。 */
    XWidget_setLayoutDirection((XWidget*)edit,
                               XWidgetLayoutDirection_LeftToRight);
    XQ_EQ_I64(XWidget_layoutDirection((XWidget*)edit),
              XWidgetLayoutDirection_LeftToRight);

    /* 向容器派发方向变更事件（XWidget 的 changeEvent 路由）。 */
    XEvent_init(&event, XEVENT_TYPE_LAYOUT_DIRECTION_CHANGE);
    XObject_event_base((XObject*)spin, &event);
    XQ_EQ_I64(XWidget_layoutDirection((XWidget*)edit),
              XWidgetLayoutDirection_RightToLeft);

    XClassDeinit(&event);
    XClassDelete((XClass*)top);
}

#endif /* XGUI_ON && XWIDGET_ON && XABSTRACTSPINBOX_ON && XLINEEDIT_ON */
