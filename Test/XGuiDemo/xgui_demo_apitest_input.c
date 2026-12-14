/******************************************************************************
 * @file       xgui_demo_apitest_input.c
 * @brief      控件 API 测试族：input（输入族）。
 * @details    覆盖 XLineEdit / XAbstractSpinBox / XSpinBox / XDateTimeEdit /
 *             XComboBox / XFontComboBox 六个控件类的公开 API（对标
 *             Qt 6.8.3 同名控件）：
 *             - 属性 setter/getter 往返一致（text/placeholder/maxLength/
 *               readOnly/echoMode、min/max/step/wrapping/prefix/suffix、
 *               dateTime range/section/displayFormat、editable/currentIndex/
 *               条目管理、filters/writingSystem/family）；
 *             - Qt 6.8.3 对齐默认值（文档依据确定的直接断言；XGui 与 Qt
 *               存在裁剪差异处按头文件口径断言并在注释中标注差异；无依
 *               据的写注释不硬断言防误报）；
 *             - 信号发射与状态迁移（textChanged/textEdited/inputRejected/
 *               valueChanged/dateTimeChanged 三信号/user 变体信号（子类
 *               userDateChanged/userTimeChanged，全变更转发口径）/
 *               currentIndexChanged/popupShown 等经 XObject_event_base 直
 *               发合成键盘/滚轮事件或槽调用触发，与真实输入同路径）；
 *             - 边界（空串/NULL/0/极大值/重复 set/越界钳位/未 show 直接
 *               调 API）。
 *             全套件无头运行：所有控件栈上构造、从不 show（契约「控件不
 *             show 也可调绝大多数 API」口径）；键盘/滚轮注入坐标为控件
 *             本地坐标。
 * @note       文件所有权：仅本翻译单元，不改契约头、主文件与 Src/。
 * @author     XinYueC 团队
 ******************************************************************************/
#include <stdio.h>
#include "XObject_Protected.h"
#include <string.h>

#include "xgui_demo_apitest.h"

#include "XObject.h"
#include "XEvent.h"
#include "XVarList.h"
#include "XMemory.h"

#if XWIDGET_ON && XLINEEDIT_ON
#include "XLineEdit.h"
#include "XCompleter.h"
#include "XAbstractItemModel.h"
#include "XAlignment.h"
#include "XWindowEvent.h" /* XWheelEvent（滚轮步进注入）。 */
#include "XListWidget.h" /* XListWidget_count（防 C4013 隐式声明）。 */
#endif

#if XWIDGET_ON && XLINEEDIT_ON && XABSTRACTSPINBOX_ON
#include "XAbstractSpinBox.h"
#endif

#if XWIDGET_ON && XKEYBOARD_ON
#include "XVirtualKeyboard.h"
#endif

#if XWIDGET_ON && XINPUTMETHOD_ON
#include "XInputMethod.h" /* ImEnabled/ImHints 查询桥（自标注矩阵断言）。 */
#include "XVariant.h"     /* 查询结果 Bool/Int32 载荷读取与释放。 */
#endif

#if XWIDGET_ON && XSPINBOX_ON && XLINEEDIT_ON && XABSTRACTSPINBOX_ON
#include "XSpinBox.h"
#endif

#if XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON
#include "XDateTimeEdit.h"
#include "XDateTime.h"
#include "XCalendarWidget.h" /* 日历弹层承载 API（calendarWidget 族断言） */
#endif

#if XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON && XDATEEDIT_ON
#include "XDateEdit.h" /* userDateChanged 归属子类（对标 QDateEdit）。 */
#include "XImage.h"    /* 缺陷 D：XWidget_grab 离屏渲染像素扫描。 */
#if XPALETTE_ON
#include "XPalette.h"  /* 缺陷 D：Highlight 角色取色（段高亮像素断言）。 */
#endif
#endif

#if XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON && XTIMEEDIT_ON
#include "XTimeEdit.h" /* userTimeChanged 归属子类（对标 QTimeEdit）。 */
#endif

#if XWIDGET_ON && XWINDOWEVENT_ON
#include "XWindowEvent.h" /* XWheelEvent（滑块滚轮步进注入）。 */
#endif

#if XWIDGET_ON && XABSTRACTSLIDER_ON
#include "XAbstractSlider.h" /* 滑块基类（滚轮步进/bound 收敛）。 */
#endif

#if XWIDGET_ON && XABSTRACTSLIDER_ON && XSLIDER_ON
#include "XSlider.h"
#endif

#if XWIDGET_ON && XABSTRACTSLIDER_ON && XDIAL_ON
#include "XDial.h" /* 旋钮（notchSize 语义 / wrapping 回绕）。 */
#endif

#if XWIDGET_ON && XABSTRACTSLIDER_ON && XSCROLLBAR_ON
#include "XScrollBar.h" /* 滚动条（invertedControls 缺省 / 两端按钮）。 */
#endif

#if XWIDGET_ON && XPROGRESSBAR_ON
#include "XProgressBar.h" /* 进度条（reset 复位态 / setRange / %m）。 */
#endif

#if XWIDGET_ON && XCOMBOBOX_ON && XLINEEDIT_ON
#include "XComboBox.h"
/* [P3-57 2026-11-11] 条目委托已转发弹层视图，视图按 XItemDelegate* 虚表
 * 分派（XAbstractItemView.c xaiv_resolveDelegate）——委托探针必须用真
 * 委托对象，不得再传不透明假指针。 */
#include "XItemDelegate.h"
#include "XAbstractItemView.h"
#endif

#if XWIDGET_ON && XCOMBOBOX_ON && XFONTCOMBOBOX_ON
#include "XFontComboBox.h"
#include "XFont.h"
#endif

/* ==================== 共享：合成事件注入（与真实输入同路径） ==================== */

#if XWIDGET_ON && XLINEEDIT_ON
/** @brief 向目标控件直发一次合成键盘按下（XObject_event_base，对标
 *         QTEST_KEY_CLICK 的真事件路径；键码为 XKey/ASCII 码位）。 */
static void input_injectKey(XWidget* target, int key,
                            XKeyboardModifiers modifiers)
{
    XKeyEvent ke;
    if (!target) return;
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, key, modifiers);
    XObject_event_base((XObject*)target, (XEvent*)&ke);
}

/** @brief 向目标控件直发一次滚轮事件（垂直角度增量 dy，120=1 步）。 */
static void input_injectWheel(XWidget* target, int dy)
{
    XWheelEvent we;
    XPoint pos;
    XPoint gpos;
    XPoint delta;
    if (!target) return;
    XPoint_init(&pos, 5, 5);
    XPoint_init(&gpos, 50, 50);
    XPoint_init(&delta, 0, dy);
    XWheelEvent_init(&we, XEVENT_TYPE_WHEEL, &pos, &gpos, &delta,
                     XMouseButton_NoButton, 0);
    XObject_event_base((XObject*)target, (XEvent*)&we);
}

/** @brief 记录最近一次 const char* 信号载荷（截断拷贝，防悬垂）。 */
static void input_copyText(char* dst, size_t cap, const char* src)
{
    if (!dst || cap == 0) return;
    if (!src) src = "";
    snprintf(dst, cap, "%s", src);
}
#endif /* XWIDGET_ON && XLINEEDIT_ON */

/* ==================== 信号记录器（对标 QSignalSpy 的最小等价物） ==================== */

#if XWIDGET_ON && XLINEEDIT_ON
/** @brief XLineEdit 七信号计数与最近文本载荷。 */
typedef struct LeSigRec
{
    int textChanged;        /**< textChanged 次数。 */
    int textEdited;         /**< textEdited 次数（仅用户编辑路径）。 */
    int cursorMoved;        /**< cursorPositionChanged 次数。 */
    int returnPressed;      /**< returnPressed 次数。 */
    int editingFinished;    /**< editingFinished 次数。 */
    int selectionChanged;   /**< selectionChanged 次数。 */
    int inputRejected;      /**< inputRejected 次数（掩码/长度/校验拒绝）。 */
    char lastText[64];      /**< 最近一次 textChanged 载荷拷贝。 */
} LeSigRec;

static LeSigRec g_leSig;

static void input_leReset(void) { XMemset(&g_leSig, 0, sizeof(g_leSig)); }

static void input_leTextChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, const char*, t);
    ++g_leSig.textChanged;
    input_copyText(g_leSig.lastText, sizeof(g_leSig.lastText), t);
}

static void input_leTextEditedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_leSig.textEdited;
}

static void input_leCursorMovedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_2(args, int, oldPos, int, newPos);
    (void)oldPos; (void)newPos;
    ++g_leSig.cursorMoved;
}

static void input_leReturnPressedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_leSig.returnPressed;
}

static void input_leEditingFinishedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_leSig.editingFinished;
}

static void input_leSelectionChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_leSig.selectionChanged;
}

static void input_leInputRejectedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_leSig.inputRejected;
}

/** @brief XLineEdit 七信号统一装配（sender==receiver 自连定式）。 */
static void input_leConnect(XLineEdit* le)
{
    XObject* obj = (XObject*)le;
    XObject_connect(obj, (size_t)XLineEdit_textChanged_signal(NULL),
                      obj, input_leTextChangedSlot, XConnectionType_Direct);
    XObject_connect(obj, (size_t)XLineEdit_textEdited_signal(NULL),
                      obj, input_leTextEditedSlot, XConnectionType_Direct);
    XObject_connect(obj, (size_t)XLineEdit_cursorPositionChanged_signal(
                                NULL, 0, 0),
                      obj, input_leCursorMovedSlot, XConnectionType_Direct);
    XObject_connect(obj, (size_t)XLineEdit_returnPressed_signal(NULL),
                      obj, input_leReturnPressedSlot, XConnectionType_Direct);
    XObject_connect(obj, (size_t)XLineEdit_editingFinished_signal(NULL),
                      obj, input_leEditingFinishedSlot,
                      XConnectionType_Direct);
    XObject_connect(obj, (size_t)XLineEdit_selectionChanged_signal(NULL),
                      obj, input_leSelectionChangedSlot,
                      XConnectionType_Direct);
    XObject_connect(obj, (size_t)XLineEdit_inputRejected_signal(NULL),
                      obj, input_leInputRejectedSlot, XConnectionType_Direct);
}

/** @brief 校验器样例：首字符为 '9' 的文本判 Invalid（对标
 *         QValidator::validate 返回 Invalid 的拒绝语义）。 */
static XLineEditValidatorState input_rejectNineValidator(
    XLineEdit* self, const char* text, void* userData)
{
    (void)self; (void)userData;
    if (text && text[0] == '9') return XLineEditValidatorState_Invalid;
    return XLineEditValidatorState_Acceptable;
}
#endif /* XWIDGET_ON && XLINEEDIT_ON */

#if XWIDGET_ON && XSPINBOX_ON && XLINEEDIT_ON && XABSTRACTSPINBOX_ON
/** @brief XSpinBox valueChanged/textChanged 计数与最近载荷。 */
typedef struct SpinSigRec
{
    int  valueChanged;      /**< valueChanged(int) 次数。 */
    int  textChanged;       /**< textChanged(const char*) 次数。 */
    int  lastValue;         /**< 最近一次 valueChanged 载荷。 */
    char lastText[64];      /**< 最近一次 textChanged 载荷拷贝。 */
} SpinSigRec;

static SpinSigRec g_spinSig;

static void input_spinReset(void)
{
    XMemset(&g_spinSig, 0, sizeof(g_spinSig));
    g_spinSig.lastValue = -1;
}

static void input_spinValueChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, v);
    ++g_spinSig.valueChanged;
    g_spinSig.lastValue = v;
}

static void input_spinTextChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, const char*, t);
    ++g_spinSig.textChanged;
    input_copyText(g_spinSig.lastText, sizeof(g_spinSig.lastText), t);
}

static void input_spinConnect(XSpinBox* spin)
{
    XObject* obj = (XObject*)spin;
    XObject_connect(obj, (size_t)XSpinBox_valueChanged_signal(NULL),
                      obj, input_spinValueChangedSlot,
                      XConnectionType_Direct);
    XObject_connect(obj, (size_t)XSpinBox_textChanged_signal(NULL),
                      obj, input_spinTextChangedSlot, XConnectionType_Direct);
}
#endif /* XWIDGET_ON && XSPINBOX_ON && XLINEEDIT_ON && XABSTRACTSPINBOX_ON */

#if XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON
/** @brief XDateTimeEdit 五信号计数。 */
typedef struct DtSigRec
{
    int dateTimeChanged;    /**< dateTimeChanged 次数。 */
    int dateChanged;        /**< dateChanged 次数（日期部分实际变化）。 */
    int timeChanged;        /**< timeChanged 次数（时间部分实际变化）。 */
    int userDateChanged;    /**< userDateChanged 次数（XDateEdit 子类信号，
                                 构造连接 dateChanged 全变更转发）。 */
    int userTimeChanged;    /**< userTimeChanged 次数（XTimeEdit 子类信号，
                                 构造连接 timeChanged 全变更转发）。 */
} DtSigRec;

static DtSigRec g_dtSig;

static void input_dtReset(void) { XMemset(&g_dtSig, 0, sizeof(g_dtSig)); }

static void input_dtDateTimeChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XDateTime*, dt);
    (void)dt;
    ++g_dtSig.dateTimeChanged;
}

static void input_dtDateChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XDate*, d);
    (void)d;
    ++g_dtSig.dateChanged;
}

static void input_dtTimeChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XTime*, t);
    (void)t;
    ++g_dtSig.timeChanged;
}

static void input_dtUserDateChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XDate*, d);
    (void)d;
    ++g_dtSig.userDateChanged;
}

static void input_dtUserTimeChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XTime*, t);
    (void)t;
    ++g_dtSig.userTimeChanged;
}

static void input_dtConnect(XDateTimeEdit* dt)
{
    XObject* obj = (XObject*)dt;
    XObject_connect(obj, (size_t)XDateTimeEdit_dateTimeChanged_signal(
                                NULL, NULL),
                      obj, input_dtDateTimeChangedSlot,
                      XConnectionType_Direct);
    XObject_connect(obj, (size_t)XDateTimeEdit_dateChanged_signal(NULL,
                                                                    NULL),
                      obj, input_dtDateChangedSlot, XConnectionType_Direct);
    XObject_connect(obj, (size_t)XDateTimeEdit_timeChanged_signal(NULL,
                                                                    NULL),
                      obj, input_dtTimeChangedSlot, XConnectionType_Direct);
    /* user 变体信号按 Qt 6.8 归属子类（QDateTimeEdit 基类无此信号）：
     * 分别经 input_deConnect/input_teConnect 连接 XDateEdit/XTimeEdit。 */
}

#if XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON && XDATEEDIT_ON
/** @brief XDateEdit user 信号连接（userDateChanged 计数入 g_dtSig）。 */
static void input_deConnect(XDateEdit* de)
{
    XObject* obj = (XObject*)de;
    XObject_connect(obj, (size_t)XDateEdit_userDateChanged_signal(NULL,
                                                                    NULL),
                      obj, input_dtUserDateChangedSlot,
                      XConnectionType_Direct);
}
#endif /* XDATEEDIT_ON */

#if XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON && XTIMEEDIT_ON
/** @brief XTimeEdit user 信号连接（userTimeChanged 计数入 g_dtSig）。 */
static void input_teConnect(XTimeEdit* te)
{
    XObject* obj = (XObject*)te;
    XObject_connect(obj, (size_t)XTimeEdit_userTimeChanged_signal(NULL,
                                                                    NULL),
                      obj, input_dtUserTimeChangedSlot,
                      XConnectionType_Direct);
}
#endif /* XTIMEEDIT_ON */
#endif /* XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON */

#if XWIDGET_ON && XCOMBOBOX_ON && XLINEEDIT_ON
/** @brief XComboBox 信号计数与最近载荷。 */
typedef struct CbSigRec
{
    int  indexChanged;      /**< currentIndexChanged 次数。 */
    int  lastIndex;         /**< 最近一次 currentIndexChanged 载荷。 */
    int  textChangedCount;  /**< currentTextChanged 次数。 */
    char lastText[64];      /**< 最近一次 currentTextChanged 载荷拷贝。 */
    int  editChanged;       /**< editTextChanged 次数。 */
    char lastEdit[64];      /**< 最近一次 editTextChanged 载荷拷贝。 */
    int  popupShown;        /**< popupShown 次数。 */
    int  popupHidden;       /**< popupHidden 次数。 */
} CbSigRec;

static CbSigRec g_cbSig;

static void input_cbReset(void)
{
    XMemset(&g_cbSig, 0, sizeof(g_cbSig));
    g_cbSig.lastIndex = -1;
}

static void input_cbIndexChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, idx);
    ++g_cbSig.indexChanged;
    g_cbSig.lastIndex = idx;
}

static void input_cbTextChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, const char*, t);
    ++g_cbSig.textChangedCount;
    input_copyText(g_cbSig.lastText, sizeof(g_cbSig.lastText), t);
}

static void input_cbEditChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, const char*, t);
    ++g_cbSig.editChanged;
    input_copyText(g_cbSig.lastEdit, sizeof(g_cbSig.lastEdit), t);
}

static void input_cbPopupShownSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_cbSig.popupShown;
}

static void input_cbPopupHiddenSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_cbSig.popupHidden;
}

static void input_cbConnect(XComboBox* cb)
{
    XObject* obj = (XObject*)cb;
    XObject_connect(obj, (size_t)XComboBox_currentIndexChanged_signal(
                                NULL, 0),
                      obj, input_cbIndexChangedSlot, XConnectionType_Direct);
    XObject_connect(obj, (size_t)XComboBox_currentTextChanged_signal(
                                NULL, NULL),
                      obj, input_cbTextChangedSlot, XConnectionType_Direct);
    XObject_connect(obj, (size_t)XComboBox_editTextChanged_signal(
                                NULL, NULL),
                      obj, input_cbEditChangedSlot, XConnectionType_Direct);
    XObject_connect(obj, (size_t)XComboBox_popupShown_signal(NULL),
                      obj, input_cbPopupShownSlot, XConnectionType_Direct);
    XObject_connect(obj, (size_t)XComboBox_popupHidden_signal(NULL),
                      obj, input_cbPopupHiddenSlot, XConnectionType_Direct);
}
#endif /* XWIDGET_ON && XCOMBOBOX_ON && XLINEEDIT_ON */

#if XWIDGET_ON && XCOMBOBOX_ON && XFONTCOMBOBOX_ON
/** @brief XFontComboBox currentFontChanged 计数与最近族名。 */
static int  g_fcbFontChanged;
static char g_fcbLastFamily[64];

static void input_fcbReset(void)
{
    g_fcbFontChanged = 0;
    g_fcbLastFamily[0] = '\0';
}

static void input_fcbFontChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, const char*, family);
    ++g_fcbFontChanged;
    input_copyText(g_fcbLastFamily, sizeof(g_fcbLastFamily), family);
}
#endif /* XWIDGET_ON && XCOMBOBOX_ON && XFONTCOMBOBOX_ON */

#if XWIDGET_ON && (XABSTRACTSLIDER_ON || XPROGRESSBAR_ON)
static void input_sliderInjectWheelXY(XWidget* target, int dx, int dy,
                                       XKeyboardModifiers modifiers);

/** @brief 向目标控件直发一次滚轮事件（angleDelta=(dx,dy)，120=一格；
 *         modifiers 供 Ctrl/Shift 整页分支断言使用）。 */
static void input_sliderInjectWheel(XWidget* target, int dy,
                                    XKeyboardModifiers modifiers)
{
    input_sliderInjectWheelXY(target, 0, dy, modifiers);
}

/** @brief 同上，但可指定 angleDelta.x（水平滚轮断言用）。 */
static void input_sliderInjectWheelXY(XWidget* target, int dx, int dy,
                                       XKeyboardModifiers modifiers)
{
    XWheelEvent we;
    XPoint pos;
    XPoint gpos;
    XPoint delta;
    if (!target) return;
    XPoint_init(&pos, 5, 5);
    XPoint_init(&gpos, 50, 50);
    XPoint_init(&delta, dx, dy);
    XWheelEvent_init(&we, XEVENT_TYPE_WHEEL, &pos, &gpos, &delta,
                     XMouseButton_NoButton, modifiers);
    XObject_event_base((XObject*)target, (XEvent*)&we);
}
#endif /* XWIDGET_ON && (XABSTRACTSLIDER_ON || XPROGRESSBAR_ON) */

#if XWIDGET_ON && XPROGRESSBAR_ON
/** @brief XProgressBar valueChanged 计数（reset/setRange 语义断言用）。 */
typedef struct PbSigRec
{
    int valueChanged;      /**< valueChanged(int) 次数。 */
    int lastValue;         /**< 最近一次载荷。 */
} PbSigRec;

static PbSigRec g_pbSig;

static void input_pbReset(void)
{
    XMemset(&g_pbSig, 0, sizeof(g_pbSig));
    g_pbSig.lastValue = -12345;
}

static void input_pbValueChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, v);
    ++g_pbSig.valueChanged;
    g_pbSig.lastValue = v;
}

static void input_pbConnect(XProgressBar* pb)
{
    XObject* obj = (XObject*)pb;
    XObject_connect(obj, (size_t)XProgressBar_valueChanged_signal(NULL, 0),
                      obj, input_pbValueChangedSlot, XConnectionType_Direct);
}
#endif /* XWIDGET_ON && XPROGRESSBAR_ON */

/* ==================== 入口 ==================== */

int xapi_input_run(void)
{
    int failures = 0;

#if XWIDGET_ON && XLINEEDIT_ON

    /* ================================================================
     * 1. XLineEdit：单行编辑（对标 Qt 6.8 QLineEdit public API）。
     * ================================================================ */
    {
        XLineEdit le;
        XMargins mg;
        const char* t0;
        XSize sz;
        XSize msz;

        XLineEdit_init(&le, NULL, 0);
        input_leConnect(&le);
        input_leReset();

        /* ---- 默认值（Qt 6.8 QLineEdit 构造默认：qlineedit.cpp:347-375
         * 缺省 maxLength=32767；qlineedit_p.h:125 缺省 alignment
         * AlignLeading|AlignVCenter=0x81） ---- */
        XAPI_EXPECT(xapi_cstr(XLineEdit_text(&le))[0] == '\0',
                    "LineEdit 默认文本=空串（QLineEdit::text 默认空）");
        XAPI_EXPECT(XLineEdit_maxLength(&le) == 32767,
                    "LineEdit 默认 maxLength=32767（QLineEdit 缺省上限）");
        XAPI_EXPECT(!XLineEdit_isReadOnly(&le),
                    "LineEdit 默认可编辑（QLineEdit::isReadOnly 默认 false）");
        XAPI_EXPECT(XLineEdit_echoMode(&le) ==
                    (int)XLineEditEchoMode_Normal,
                    "LineEdit 默认回显 Normal（QLineEdit::EchoMode 默认 Normal）");
        XAPI_EXPECT(XLineEdit_hasFrame(&le),
                    "LineEdit 默认绘制边框（QLineEdit::frame 默认 true）");
        XAPI_EXPECT(!XLineEdit_isClearButtonEnabled(&le),
                    "LineEdit 默认无清除按钮（clearButtonEnabled 默认 false）");
        XAPI_EXPECT(xapi_cstr(XLineEdit_placeholderText(&le))[0] == '\0',
                    "LineEdit 默认占位文本=空串");
        XAPI_EXPECT(XLineEdit_cursorMoveStyle(&le) ==
                    (int)XLineEditCursorMoveStyle_LogicalMoveStyle,
                    "LineEdit 默认逻辑光标移动风格（Qt::LogicalMoveStyle 默认）");
        XAPI_EXPECT(!XLineEdit_isModified(&le),
                    "LineEdit 默认未被修改（isModified 默认 false）");
        XAPI_EXPECT(!XLineEdit_isUndoAvailable(&le) &&
                    !XLineEdit_isRedoAvailable(&le),
                    "LineEdit 默认撤销/重做栈空（undoAvailable 默认 false）");
        XAPI_EXPECT(XLineEdit_alignment(&le) ==
                    (int)(XAlignment_Left | XAlignment_VCenter),
                    "LineEdit 默认 AlignLeading|AlignVCenter=0x81（qlineedit_p.h:125）");
        XAPI_EXPECT(XLineEdit_selectionStart(&le) == -1 &&
                    XLineEdit_selectionEnd(&le) == -1 &&
                    XLineEdit_selectionLength(&le) == 0 &&
                    !XLineEdit_hasSelectedText(&le),
                    "LineEdit 默认无选区（selectionStart 默认 -1）");

        /* ---- text/setText 往返（QLineEdit::setText/text） ---- */
        XLineEdit_setText(&le, "hello");
        XAPI_EXPECT(strcmp(xapi_cstr(XLineEdit_text(&le)), "hello") == 0,
                    "LineEdit setText/text 往返=hello");
        t0 = XLineEdit_text(&le);
        XLineEdit_setText(&le, "hello");
        XAPI_EXPECT(XLineEdit_text(&le) == t0,
                    "LineEdit 相同文本 setText 为无操作（指针稳定）");
        XLineEdit_setText(&le, NULL);
        XAPI_EXPECT(strcmp(xapi_cstr(XLineEdit_text(&le)), "hello") == 0,
                    "LineEdit setText(NULL) 忽略保持原文（Qt 空串清空；XGui 头文件注明 NULL 忽略）");

        /* ---- displayText 回显状态机（QLineEdit::displayText） ---- */
        XLineEdit_setText(&le, "secret");
        XAPI_EXPECT(strcmp(xapi_cstr(XLineEdit_displayText(&le)), "secret") == 0,
                    "LineEdit Normal 回显=原文");
        XLineEdit_setEchoMode(&le, (int)XLineEditEchoMode_Password);
        /* Qt 6.8 缺省密码字符取 SH_LineEdit_PasswordCharacter
         * （qlineedit_p.cpp:226，本机探针 ●=U+25CF）；逐字符 3 字节 UTF-8。 */
        XAPI_EXPECT(XLineEdit_echoMode(&le) ==
                    (int)XLineEditEchoMode_Password &&
                    strcmp(xapi_cstr(XLineEdit_displayText(&le)),
                           "●●●●●●") == 0,
                    "LineEdit Password 回显逐字符 ●（U+25CF）且 text 不变");
        XLineEdit_setEchoMode(&le, 99);
        XAPI_EXPECT(XLineEdit_echoMode(&le) ==
                    (int)XLineEditEchoMode_Password,
                    "LineEdit 非法 echoMode(99) 忽略保持原模式");
        XLineEdit_setEchoMode(&le, (int)XLineEditEchoMode_NoEcho);
        XAPI_EXPECT(xapi_cstr(XLineEdit_displayText(&le))[0] == '\0' &&
                    strcmp(xapi_cstr(XLineEdit_text(&le)), "secret") == 0,
                    "LineEdit NoEcho 显示空但 text 保持（Qt NoEcho 语义）");
        XLineEdit_setEchoMode(&le, (int)XLineEditEchoMode_PasswordEchoOnEdit);
        XAPI_EXPECT(XLineEdit_echoMode(&le) ==
                    (int)XLineEditEchoMode_PasswordEchoOnEdit,
                    "LineEdit PasswordEchoOnEdit 往返（数值 3 对齐 Qt）");
        XLineEdit_setEchoMode(&le, (int)XLineEditEchoMode_Normal);

        /* ---- maxLength 钳位（QLineEdit::setMaxLength 截断现有文本） ---- */
        input_leReset();
        XLineEdit_setText(&le, "abcdef");
        XLineEdit_setMaxLength(&le, 3);
        XAPI_EXPECT(XLineEdit_maxLength(&le) == 3 &&
                    strcmp(xapi_cstr(XLineEdit_text(&le)), "abc") == 0,
                    "LineEdit setMaxLength(3) 截断现有文本并发射 textChanged");
        XAPI_EXPECT(g_leSig.textChanged == 2,
                    "LineEdit 截断路径 textChanged 恰发射 2 次（setText+截断）");
        /* Qt 6.8 qwidgetlinecontrol_p.h:259-265：负值**原样保存**（探针
         * setMaxLength(-3) 后 maxLength()==-3、文本不截断）。 */
        XLineEdit_setMaxLength(&le, -1);
        XAPI_EXPECT(XLineEdit_maxLength(&le) == -1,
                    "LineEdit 负 maxLength 原样保存（Qt 6.8，探针 -3）");
        /* Qt：0 = 禁止输入，并以 left(0) 把现有文本截成空串（探针
         * setMaxLength(0) 后 text()==""）。恢复不限长须写 32767。 */
        XLineEdit_setMaxLength(&le, 0);
        XAPI_EXPECT(XLineEdit_maxLength(&le) == 0 &&
                    xapi_cstr(XLineEdit_text(&le))[0] == '\0',
                    "LineEdit maxLength=0 禁止输入并清空文本");
        XLineEdit_setMaxLength(&le, 32767);

        /* ---- insert 用户编辑语义（QLineEdit::insert） ---- */
        input_leReset();
        XLineEdit_setText(&le, "abc");
        XLineEdit_setMaxLength(&le, 5);
        XLineEdit_insert(&le, "de");
        XAPI_EXPECT(strcmp(xapi_cstr(XLineEdit_text(&le)), "abcde") == 0,
                    "LineEdit insert 在光标处插入");
        /* 计数自 input_leReset() 起算，含上面 setup 的 setText。Qt 6.8：
         * 控制器 setText 走 internalSetText(txt, -1, false)
         * （qwidgetlinecontrol_p.h:214-221）⇒ finishChange 的 edited=false，
         * 只发 textChanged；insert 走 finishChange(priorState)
         * （qwidgetlinecontrol.cpp:227-233），该形参缺省 edited=true
         * （qwidgetlinecontrol_p.h:419）⇒ 先 textEdited 再 textChanged
         * （qwidgetlinecontrol.cpp:708-714 发射段）。本机 Qt 6.8.0 探针
         * 同口径：setText("abc") 后 ch=1，insert("de") 后 ed=1/ch=2。
         * 旧断言按"insert 单独计数"写 ch==1，与 Qt 的 setText 也发
         * textChanged 冲突。 */
        XAPI_EXPECT(g_leSig.textEdited == 1 && g_leSig.textChanged == 2,
                    "LineEdit insert 视为用户编辑：textEdited 1 次、textChanged 2 次（setText 1 + insert 1）");
        XAPI_EXPECT(XLineEdit_isModified(&le),
                    "LineEdit insert 置 modified（Qt isModified 语义）");
        XLineEdit_insert(&le, "f");
        XAPI_EXPECT(strcmp(xapi_cstr(XLineEdit_text(&le)), "abcde") == 0 &&
                    g_leSig.inputRejected == 1,
                    "LineEdit 超 maxLength 插入被整体拒绝并发射 inputRejected");
        XLineEdit_setModified(&le, false);
        XAPI_EXPECT(!XLineEdit_isModified(&le),
                    "LineEdit setModified(false) 复位（Qt setModified）");
        XLineEdit_setText(&le, "x");
        XAPI_EXPECT(!XLineEdit_isModified(&le),
                    "LineEdit 程序化 setText 不改变 modified（Qt 文档语义）");
        /* 恢复不限长（Qt 口径：32767 是缺省上限；0 已是「禁止输入」）：
         * insert 段 setMaxLength(5) 若不复位，Qt 语义下 setText 对超长
         * 文本按 maxLength 截断（QLineEdit::setMaxLength/setText 文档），
         * 后续光标/选区段的 6/11 字符断言全部失真。 */
        XLineEdit_setMaxLength(&le, 32767);

        /* ---- 撤销/重做（QLineEdit::undo/redo） ---- */
        XLineEdit_setText(&le, "abc");
        XAPI_EXPECT(!XLineEdit_isUndoAvailable(&le),
                    "LineEdit setText 清空撤销历史（Qt setText 语义）");
        XLineEdit_insert(&le, "d");
        XAPI_EXPECT(XLineEdit_isUndoAvailable(&le),
                    "LineEdit 用户编辑后 undoAvailable=true");
        XLineEdit_undo(&le);
        XAPI_EXPECT(strcmp(xapi_cstr(XLineEdit_text(&le)), "abc") == 0,
                    "LineEdit undo 恢复编辑前快照");
        XAPI_EXPECT(XLineEdit_isRedoAvailable(&le),
                    "LineEdit undo 后 redoAvailable=true");
        XLineEdit_redo(&le);
        XAPI_EXPECT(strcmp(xapi_cstr(XLineEdit_text(&le)), "abcd") == 0,
                    "LineEdit redo 恢复被撤销文本");

        /* ---- 光标（QLineEdit::setCursorPosition/cursorForward/home/end） ---- */
        XLineEdit_setText(&le, "abcdef");
        XAPI_EXPECT(XLineEdit_cursorPosition(&le) == 6,
                    "LineEdit setText 后光标在末尾（Qt setText 语义）");
        XLineEdit_setCursorPosition(&le, 6);
        input_leReset();
        XLineEdit_setCursorPosition(&le, 2);
        XAPI_EXPECT(XLineEdit_cursorPosition(&le) == 2 &&
                    g_leSig.cursorMoved == 1,
                    "LineEdit setCursorPosition 移动发射 cursorPositionChanged");
        XLineEdit_setCursorPosition(&le, 100);
        /* Qt 6.8 qwidgetlinecontrol_p.h::setCursorPosition 原文：
         * `if (pos <= m_text.size()) moveCursor(qMax(0, pos));` ⇒ 正数
         * 超出长度**整次忽略**（光标留在原位），不是钳到末尾。本机
         * Qt 6.8 探针：text="abcdef"、cursor=2 时 setCursorPosition(100)
         * 后 cursorPosition() 仍为 2。 */
        XAPI_EXPECT(XLineEdit_cursorPosition(&le) == 2,
                    "LineEdit 超界光标位置被忽略（Qt 6.8：pos>长度不移动，不钳到末尾）");
        XLineEdit_setCursorPosition(&le, -3);
        XAPI_EXPECT(XLineEdit_cursorPosition(&le) == 0,
                    "LineEdit 负光标按 0（Qt 钳位语义）");
        XLineEdit_cursorForward(&le, false, 2);
        XAPI_EXPECT(XLineEdit_cursorPosition(&le) == 2,
                    "LineEdit cursorForward(2) 右移且清选区");
        XLineEdit_cursorBackward(&le, false, 1);
        XAPI_EXPECT(XLineEdit_cursorPosition(&le) == 1,
                    "LineEdit cursorBackward(1) 左移");
        XLineEdit_end(&le, false);
        XAPI_EXPECT(XLineEdit_cursorPosition(&le) == 6,
                    "LineEdit end 到行尾");
        XLineEdit_home(&le, false);
        XAPI_EXPECT(XLineEdit_cursorPosition(&le) == 0,
                    "LineEdit home 到行首");
        XLineEdit_setText(&le, "hello world");
        XLineEdit_home(&le, false);
        XLineEdit_cursorWordForward(&le, false);
        XAPI_EXPECT(XLineEdit_cursorPosition(&le) == 6,
                    "LineEdit cursorWordForward 跳到下一词首（跳过分隔符）");
        XLineEdit_end(&le, false);
        XLineEdit_cursorWordBackward(&le, false);
        XAPI_EXPECT(XLineEdit_cursorPosition(&le) == 6,
                    "LineEdit cursorWordBackward 跳到当前词首");

        /* ---- 选区（QLineEdit::setSelection/selectionStart 族） ---- */
        XLineEdit_setText(&le, "abcdef");
        XLineEdit_setSelection(&le, 1, 3);
        XAPI_EXPECT(XLineEdit_hasSelectedText(&le),
                    "LineEdit setSelection 建立选区");
        XAPI_EXPECT(XLineEdit_selectionStart(&le) == 1,
                    "LineEdit selectionStart=1");
        XAPI_EXPECT(XLineEdit_selectionLength(&le) == 3,
                    "LineEdit selectionLength=3");
        XAPI_EXPECT(XLineEdit_selectionEnd(&le) == 4,
                    "LineEdit selectionEnd=start+len（Qt exclusive 端点；ASCII 下字符索引=字节偏移）");
        {
            char* sel = XLineEdit_selectedText(&le);
            XAPI_EXPECT(sel != NULL && strcmp(sel, "bcd") == 0,
                        "LineEdit selectedText 堆拷贝=「bcd」");
            XFree_System(sel);
        }
        XLineEdit_setSelection(&le, 3, -2);
        XAPI_EXPECT(XLineEdit_selectionStart(&le) == 1 &&
                    XLineEdit_selectionLength(&le) == 2,
                    "LineEdit 负 length 向 start 左侧扩展（Qt 语义）");
        input_leReset();
        XLineEdit_deselect(&le);
        XAPI_EXPECT(!XLineEdit_hasSelectedText(&le) &&
                    XLineEdit_selectionStart(&le) == -1,
                    "LineEdit deselect 清选区且 selectionStart=-1");
        XAPI_EXPECT(g_leSig.selectionChanged == 1,
                    "LineEdit 选区清除发射 selectionChanged");
        XLineEdit_selectAll(&le);
        XAPI_EXPECT(XLineEdit_selectionLength(&le) == 6,
                    "LineEdit selectAll 覆盖全文");

        /* ---- 校验器（QLineEdit::setValidator 的 C 适配 + inputRejected） ---- */
        XLineEdit_setText(&le, "");
        input_leReset();
        XLineEdit_setValidator(&le, input_rejectNineValidator, NULL);
        XAPI_EXPECT(XLineEdit_validator(&le) == input_rejectNineValidator,
                    "LineEdit setValidator/validator 往返");
        input_injectKey((XWidget*)&le, '9', 0);
        XAPI_EXPECT(xapi_cstr(XLineEdit_text(&le))[0] == '\0' &&
                    g_leSig.inputRejected == 1,
                    "LineEdit 键入被校验器判 Invalid：文本回滚并发射 inputRejected");
        input_injectKey((XWidget*)&le, '7', 0);
        XAPI_EXPECT(strcmp(xapi_cstr(XLineEdit_text(&le)), "7") == 0 &&
                    g_leSig.inputRejected == 1,
                    "LineEdit 合法键入通过校验器进入文本");
        XLineEdit_setValidator(&le, NULL, NULL);
        XAPI_EXPECT(XLineEdit_validator(&le) == NULL,
                    "LineEdit setValidator(NULL) 清除校验器");

        /* ---- 输入掩码（QLineEdit::setInputMask） ---- */
        XLineEdit_setInputMask(&le, "00.00");
        XAPI_EXPECT(strcmp(xapi_cstr(XLineEdit_inputMask(&le)), "00.00") == 0,
                    "LineEdit inputMask 设置往返");
        XLineEdit_setInputMask(&le, "");
        XAPI_EXPECT(xapi_cstr(XLineEdit_inputMask(&le))[0] == '\0',
                    "LineEdit 空串清除掩码（Qt setInputMask(\"\") 语义）");

        /* ---- hasAcceptableInput / clear（QLineEdit 同名 API） ---- */
        XLineEdit_setText(&le, "abc");
        XAPI_EXPECT(XLineEdit_hasAcceptableInput(&le),
                    "LineEdit 非空无掩码 hasAcceptableInput=true");
        input_leReset();
        XLineEdit_clear(&le);
        XAPI_EXPECT(xapi_cstr(XLineEdit_text(&le))[0] == '\0' &&
                    XLineEdit_hasAcceptableInput(&le),
                    "LineEdit clear 清空文本；无校验器/掩码时空文本即可接受（Qt hasAcceptableInput 语义，无约束时全输入可接受——实现口径见 XLineEdit.c 注释；首版断言空文本不可接受为编写期误判）");
        XAPI_EXPECT(g_leSig.textChanged == 1 &&
                    strcmp(g_leSig.lastText, "") == 0,
                    "LineEdit clear 发射 textChanged 且载荷为空串");

        /* ---- 键盘注入全路径（textEdited/modified/Return 族信号） ---- */
        input_leReset();
        input_injectKey((XWidget*)&le, 'a', 0);
        input_injectKey((XWidget*)&le, 'b', 0);
        XAPI_EXPECT(strcmp(xapi_cstr(XLineEdit_text(&le)), "ab") == 0,
                    "LineEdit 键入注入 a/b 进入文本（XObject_event_base 真事件路径）");
        XAPI_EXPECT(g_leSig.textEdited == 2 && g_leSig.textChanged == 2,
                    "LineEdit 键入同时发射 textEdited 与 textChanged");
        XAPI_EXPECT(XLineEdit_isModified(&le),
                    "LineEdit 键入置 modified");
        input_injectKey((XWidget*)&le, XKey_Backspace, 0);
        XAPI_EXPECT(strcmp(xapi_cstr(XLineEdit_text(&le)), "a") == 0,
                    "LineEdit Backspace 删除末字符（Qt backspace 语义）");
        input_injectKey((XWidget*)&le, XKey_Return, 0);
        XAPI_EXPECT(g_leSig.returnPressed == 1 &&
                    g_leSig.editingFinished == 1,
                    "LineEdit Return 发射 returnPressed + editingFinished（Qt Return 提交语义）");

        /* ---- readOnly（QLineEdit::setReadOnly） ---- */
        XLineEdit_setText(&le, "keep");
        input_leReset();
        XLineEdit_setReadOnly(&le, true);
        XAPI_EXPECT(XLineEdit_isReadOnly(&le),
                    "LineEdit setReadOnly(true) 往返");
        /* 断言口径=Qt 6.8.3：insert 直通控制器、不设 readOnly 门禁
         * （qlineedit.cpp:1279-1284 → qwidgetlinecontrol.cpp:227-233
         * 均无 m_readOnly 检查；只读只拦键盘 processKeyEvent/IME 路
         * 径，XLineEdit_insert 同口径注释），故只读下 insert 照常
         * 插入并按用户编辑发射 textChanged（旧行为对齐改动同步）。 */
        XLineEdit_insert(&le, "zz");
        XAPI_EXPECT(strcmp(xapi_cstr(XLineEdit_text(&le)), "keepzz") == 0 &&
                    g_leSig.textChanged == 1,
                    "LineEdit readOnly insert 直通插入 keepzz（Qt insert 无只读门禁）");
        XLineEdit_setReadOnly(&le, false);
        XAPI_EXPECT(!XLineEdit_isReadOnly(&le),
                    "LineEdit readOnly 恢复可编辑");

        /* ---- 补全器默认弹层（§8.0g19 追加）：setCompleter 安装后
         *      直发字符键事件 -> 前缀匹配 -> 内建弹层可见。 ---- */
        {
            XCompleter* comp = XCompleter_create((XObject*)&le);
            XAbstractItemModel* cmodel = XAbstractItemModel_create();
            XKeyEvent* kev;
            XWidget* popupView;
            XAPI_EXPECT(comp != NULL, "补全器堆构造成功");
            XAPI_EXPECT(cmodel != NULL, "补全词条模型创建成功");
            if (comp && cmodel) {
                XAbstractItemModel_setDimension(cmodel, 2, 1);
                XAbstractItemModel_setData_2(cmodel, 0, 0, "Open File");
                XAbstractItemModel_setData_2(cmodel, 1, 0, "Open Project");
                XCompleter_setModel(comp, cmodel);
                XLineEdit_setCompleter(&le, comp);
                XLineEdit_clear(&le);
                XAPI_EXPECT(XCompleter_widget(comp) == (XWidget*)&le,
                            "setCompleter 安装时回填 widget 借用");
                /* 大写按平台键值归一契约携带 Shift 修饰位（xgui_window_demo
                 * 键入段同款）：无 Shift 的字母键经 xlc_keyToText 落小写
                 * 'o'，与 Qt 实键语义一致——本段断言大写 'O' 前缀（补全
                 * 默认 CaseSensitive，对齐 QCompleter 默认）。 */
                kev = XKeyEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                          XEVENT_TYPE_KEY_PRESS,
                                          (int)XKey_O,
                                          (int)XKeyboardModifier_ShiftModifier);
                XAPI_EXPECT(kev != NULL, "补全键事件构造成功");
                if (kev) {
                    XObject_event_base((XObject*)&le, (XEvent*)kev);
                    XClassDelete((XEvent*)kev);
                }
                XAPI_EXPECT(strcmp(xapi_cstr(XLineEdit_text(&le)), "O") == 0,
                            "直发 O 键插入字符");
                XAPI_EXPECT(XCompleter_completionCount(comp) >= 1,
                            "键入后前缀匹配产生候选");
                popupView = XCompleter_popup(comp);
                /* apitest 环境顶层窗口未 show：有效可见性恒假，改断
                   言「弹层已创建且条目数=候选数」（创建+重建证明）。 */
                XAPI_EXPECT(popupView != NULL,
                            "键入后内建默认弹层自动创建");
                XAPI_EXPECT(XListWidget_count((XListWidget*)popupView) ==
                                XCompleter_completionCount(comp),
                            "默认弹层条目数=候选数");
                /* 键盘导航：le 顶层先 show（否则子弹层有效可见性恒
                   假），弹层随之可见，直发 Down 驱动候选移动+回填。 */
                XWidget_show((XWidget*)&le);
                XAPI_EXPECT(XWidget_isVisible(popupView),
                            "弹层 show 后有效可见");
                {
                    XKeyEvent* down = XKeyEvent_create_ex(
                        XCLASS_DEFAULT_MEMORY_TYPE, XEVENT_TYPE_KEY_PRESS,
                        (int)XKey_Down, 0);
                    if (down) {
                        XObject_event_base((XObject*)&le, (XEvent*)down);
                        XClassDelete((XEvent*)down);
                    }
                }
                XAPI_EXPECT(strcmp(xapi_cstr(XLineEdit_text(&le)),
                                   "Open Project") == 0,
                            "弹层可见时 Down 回填下一候选文本");
                XAPI_EXPECT(XCompleter_currentRow(comp) == 1,
                            "Down 后 currentRow=1");
                XCompleter_setCompletionPrefix_2(comp, "");
                XCompleter_hidePopup(comp);
                XLineEdit_setCompleter(&le, NULL);
            }
            if (cmodel) XClassDelete((XClass*)cmodel);
            if (comp) XClassDelete((XClass*)comp);
        }

        /* ---- placeholder/margins/alignment/frame 等属性往返 ---- */
        XLineEdit_setPlaceholderText(&le, "请输入");
        XAPI_EXPECT(strcmp(xapi_cstr(XLineEdit_placeholderText(&le)), "请输入") == 0,
                    "LineEdit placeholderText 往返");
        XLineEdit_setPlaceholderText(&le, NULL);
        XAPI_EXPECT(xapi_cstr(XLineEdit_placeholderText(&le))[0] == '\0',
                    "LineEdit placeholder(NULL) 等价空串");
        XLineEdit_setTextMargins(&le, 1, 2, 3, 4);
        mg = XLineEdit_textMargins(&le);
        XAPI_EXPECT(mg.left == 1 && mg.top == 2 && mg.right == 3 &&
                    mg.bottom == 4,
                    "LineEdit setTextMargins 四值往返（QMargins 承载）");
        XLineEdit_setTextMargins_2(&le, NULL);
        mg = XLineEdit_textMargins(&le);
        XAPI_EXPECT(mg.left == 0 && mg.top == 0 && mg.right == 0 &&
                    mg.bottom == 0,
                    "LineEdit setTextMargins_2(NULL) 等价零边距");
        XLineEdit_setAlignment(&le,
                               (int)(XAlignment_HCenter | XAlignment_VCenter));
        XAPI_EXPECT(XLineEdit_alignment(&le) ==
                    (int)(XAlignment_HCenter | XAlignment_VCenter),
                    "LineEdit alignment 往返（居中组合）");
        XLineEdit_setFrame(&le, false);
        XAPI_EXPECT(!XLineEdit_hasFrame(&le),
                    "LineEdit setFrame(false) 往返");
        XLineEdit_setFrame(&le, true);
        XLineEdit_setDragEnabled(&le, true);
        XAPI_EXPECT(XLineEdit_dragEnabled(&le),
                    "LineEdit dragEnabled 往返（拖出真消费：选区内按下布防 + 阈值/定时经 XPlatformDrag 发起）");
        XLineEdit_setDragEnabled(&le, false);
        XLineEdit_setCursorMoveStyle(
            &le, (int)XLineEditCursorMoveStyle_VisualMoveStyle);
        XAPI_EXPECT(XLineEdit_cursorMoveStyle(&le) ==
                    (int)XLineEditCursorMoveStyle_VisualMoveStyle,
                    "LineEdit cursorMoveStyle 往返（仅状态承载）");
        XLineEdit_setCursorMoveStyle(
            &le, (int)XLineEditCursorMoveStyle_LogicalMoveStyle);

        /* ---- 尺寸提示与光标矩形（几何事实断言，非渲染效果） ---- */
        sz = XWidget_sizeHint_base((const XWidget*)&le);
        msz = XWidget_minimumSizeHint_base((const XWidget*)&le);
        XAPI_EXPECT(sz.width > 0 && sz.height > 0,
                    "LineEdit sizeHint 非退化（对标 QLineEdit::sizeHint）");
        XAPI_EXPECT(msz.width > 0 && msz.height > 0,
                    "LineEdit minimumSizeHint 非退化");
        {
            XRect cr = XLineEdit_cursorRect(&le);
            XAPI_EXPECT(cr.width == 1 && cr.height > 0,
                        "LineEdit cursorRect 为 1px 宽竖线（本地坐标）");
        }

        /* ---- NULL 边界（头文件注明的缺省值语义） ---- */
        XAPI_EXPECT(xapi_cstr(XLineEdit_text(NULL))[0] == '\0' &&
                    XLineEdit_maxLength(NULL) == 0 &&
                    XLineEdit_echoMode(NULL) == (int)XLineEditEchoMode_Normal,
                    "LineEdit NULL 对象查询走缺省值（头文件 NULL 语义）");
        XLineEdit_setText(NULL, "noop");
        XClassDeinit(&le);
    }
#endif /* XWIDGET_ON && XLINEEDIT_ON */

#if XWIDGET_ON && XLINEEDIT_ON && XABSTRACTSPINBOX_ON

    /* ================================================================
     * 2. XAbstractSpinBox：微调框抽象基类公共合同（直接实例化；C 无
     *    抽象类概念，基类默认虚槽行为经本对象验证）。
     * ================================================================ */
    {
        XAbstractSpinBox ab;
        XLineEdit* custom;
        int pos = 0;

        XAbstractSpinBox_init(&ab, NULL, 0);

        /* ---- 枚举数值对标 Qt（QAbstractSpinBox/QValidator 同名枚举） ---- */
        XAPI_EXPECT((int)XAbstractSpinBoxButtonSymbols_UpDownArrows == 0 &&
                    (int)XAbstractSpinBoxButtonSymbols_PlusMinus == 1 &&
                    (int)XAbstractSpinBoxButtonSymbols_NoButtons == 2,
                    "AbstractSpinBox ButtonSymbols 数值对齐 Qt");
        XAPI_EXPECT((int)XAbstractSpinBoxStepEnabledFlag_StepNone == 0x00 &&
                    (int)XAbstractSpinBoxStepEnabledFlag_StepUpEnabled ==
                        0x01 &&
                    (int)XAbstractSpinBoxStepEnabledFlag_StepDownEnabled ==
                        0x02,
                    "AbstractSpinBox StepEnabledFlag 位值对齐 Qt");
        XAPI_EXPECT((int)XAbstractSpinBoxCorrectionMode_CorrectToPreviousValue
                        == 0 &&
                    (int)XAbstractSpinBoxCorrectionMode_CorrectToNearestValue
                        == 1,
                    "AbstractSpinBox CorrectionMode 数值对齐 Qt");
        XAPI_EXPECT((int)XAbstractSpinBoxStepType_DefaultStepType == 0 &&
                    (int)XAbstractSpinBoxStepType_AdaptiveDecimalStepType == 1,
                    "AbstractSpinBox StepType 数值对齐 Qt");
        XAPI_EXPECT((int)XValidatorState_Invalid == 0 &&
                    (int)XValidatorState_Intermediate == 1 &&
                    (int)XValidatorState_Acceptable == 2,
                    "AbstractSpinBox ValidatorState 数值对齐 Qt（QValidator::State）");

        /* ---- 默认值（QAbstractSpinBox 构造默认） ---- */
        XAPI_EXPECT(XAbstractSpinBox_lineEdit(&ab) != NULL,
                    "AbstractSpinBox 默认拥有内嵌编辑框");
        XAPI_EXPECT(XAbstractSpinBox_buttonSymbols(&ab) ==
                    (int)XAbstractSpinBoxButtonSymbols_UpDownArrows,
                    "AbstractSpinBox 默认按钮符号 UpDownArrows");
        XAPI_EXPECT(XAbstractSpinBox_correctionMode(&ab) ==
                    (int)XAbstractSpinBoxCorrectionMode_CorrectToPreviousValue,
                    "AbstractSpinBox 默认修正模式 CorrectToPreviousValue");
        XAPI_EXPECT(XAbstractSpinBox_keyboardTracking(&ab),
                    "AbstractSpinBox 默认键盘跟踪开启（Qt 默认 true）");
        XAPI_EXPECT(XAbstractSpinBox_hasFrame(&ab),
                    "AbstractSpinBox 默认绘制边框（Qt frame 默认 true）");
        XAPI_EXPECT(!XAbstractSpinBox_wrapping(&ab),
                    "AbstractSpinBox 默认不循环（Qt wrapping 默认 false）");
        XAPI_EXPECT(!XAbstractSpinBox_isAccelerated(&ab),
                    "AbstractSpinBox 默认不加速（Qt accelerated 默认 false）");
        XAPI_EXPECT(!XAbstractSpinBox_isGroupSeparatorShown(&ab),
                    "AbstractSpinBox 默认不显示千分位");
        XAPI_EXPECT(strcmp(xapi_cstr(XAbstractSpinBox_specialValueText(&ab)), "") == 0,
                    "AbstractSpinBox 默认特殊值文本=空串");
        XAPI_EXPECT(!XAbstractSpinBox_isReadOnly(&ab),
                    "AbstractSpinBox 默认可编辑");
        XAPI_EXPECT(XAbstractSpinBox_alignment(&ab) ==
                    (int)(XAlignment_Left | XAlignment_VCenter),
                    "AbstractSpinBox 默认对齐直转内嵌编辑框 0x81（Left|VCenter）");

        /* ---- 属性往返 ---- */
        XAbstractSpinBox_setButtonSymbols(
            &ab, (int)XAbstractSpinBoxButtonSymbols_PlusMinus);
        XAPI_EXPECT(XAbstractSpinBox_buttonSymbols(&ab) ==
                    (int)XAbstractSpinBoxButtonSymbols_PlusMinus,
                    "AbstractSpinBox setButtonSymbols(PlusMinus) 往返");
        XAbstractSpinBox_setButtonSymbols(
            &ab, (int)XAbstractSpinBoxButtonSymbols_NoButtons);
        XAPI_EXPECT(XAbstractSpinBox_buttonSymbols(&ab) ==
                    (int)XAbstractSpinBoxButtonSymbols_NoButtons,
                    "AbstractSpinBox setButtonSymbols(NoButtons) 往返");
        XAbstractSpinBox_setButtonSymbols(
            &ab, (int)XAbstractSpinBoxButtonSymbols_UpDownArrows);
        XAbstractSpinBox_setCorrectionMode(
            &ab, (int)XAbstractSpinBoxCorrectionMode_CorrectToNearestValue);
        XAPI_EXPECT(XAbstractSpinBox_correctionMode(&ab) ==
                    (int)XAbstractSpinBoxCorrectionMode_CorrectToNearestValue,
                    "AbstractSpinBox setCorrectionMode 往返");
        XAbstractSpinBox_setCorrectionMode(
            &ab, (int)XAbstractSpinBoxCorrectionMode_CorrectToPreviousValue);
        XAbstractSpinBox_setWrapping(&ab, true);
        XAPI_EXPECT(XAbstractSpinBox_wrapping(&ab),
                    "AbstractSpinBox setWrapping 往返");
        XAbstractSpinBox_setWrapping(&ab, false);
        XAbstractSpinBox_setKeyboardTracking(&ab, false);
        XAPI_EXPECT(!XAbstractSpinBox_keyboardTracking(&ab),
                    "AbstractSpinBox setKeyboardTracking(false) 往返");
        XAbstractSpinBox_setKeyboardTracking(&ab, true);
        XAbstractSpinBox_setFrame(&ab, false);
        XAPI_EXPECT(!XAbstractSpinBox_hasFrame(&ab),
                    "AbstractSpinBox setFrame(false) 往返");
        XAbstractSpinBox_setFrame(&ab, true);
        XAbstractSpinBox_setAccelerated(&ab, true);
        XAPI_EXPECT(XAbstractSpinBox_isAccelerated(&ab),
                    "AbstractSpinBox setAccelerated 往返（字段级承载）");
        XAbstractSpinBox_setAccelerated(&ab, false);
        XAbstractSpinBox_setGroupSeparatorShown(&ab, true);
        XAPI_EXPECT(XAbstractSpinBox_isGroupSeparatorShown(&ab),
                    "AbstractSpinBox setGroupSeparatorShown 往返");
        XAbstractSpinBox_setGroupSeparatorShown(&ab, false);
        XAbstractSpinBox_setSpecialValueText(&ab, "Auto");
        XAPI_EXPECT(strcmp(XAbstractSpinBox_specialValueText(&ab),
                           "Auto") == 0,
                    "AbstractSpinBox setSpecialValueText 往返");
        XAbstractSpinBox_setSpecialValueText(&ab, "");
        XAPI_EXPECT(strcmp(xapi_cstr(XAbstractSpinBox_specialValueText(&ab)), "") == 0,
                    "AbstractSpinBox 空串关闭特殊值文本");
        XAbstractSpinBox_setAlignment(&ab, (int)XAlignment_Right);
        XAPI_EXPECT(XAbstractSpinBox_alignment(&ab) == (int)XAlignment_Right,
                    "AbstractSpinBox setAlignment 转发内嵌编辑框");
        XAbstractSpinBox_setReadOnly(&ab, true);
        XAPI_EXPECT(XAbstractSpinBox_isReadOnly(&ab) &&
                    XLineEdit_isReadOnly(XAbstractSpinBox_lineEdit(&ab)),
                    "AbstractSpinBox setReadOnly 转发内嵌编辑框同步");
        XAbstractSpinBox_setReadOnly(&ab, false);

        /* ---- 基类默认虚槽（无范围语义的抽象行为） ---- */
        XAPI_EXPECT(XAbstractSpinBox_validate_base(&ab, "x", &pos) ==
                    XValidatorState_Acceptable,
                    "AbstractSpinBox 基类 validate 默认恒 Acceptable（头文件口径）");
        XAPI_EXPECT(XAbstractSpinBox_stepEnabled_base(&ab) ==
                    (int)XAbstractSpinBoxStepEnabledFlag_StepNone,
                    "AbstractSpinBox 基类 stepEnabled 默认 StepNone（抽象基类无范围）");
        XAbstractSpinBox_stepBy_base(&ab, 3);
        XAPI_EXPECT(strcmp(xapi_cstr(XAbstractSpinBox_text(&ab)), "") == 0,
                    "AbstractSpinBox 基类 stepBy 默认空操作（文本不变）");
        XAbstractSpinBox_stepUp(&ab);
        XAbstractSpinBox_stepDown(&ab);
        XAPI_EXPECT(strcmp(xapi_cstr(XAbstractSpinBox_text(&ab)), "") == 0,
                    "AbstractSpinBox stepUp/stepDown 在基类为无操作");
        XAbstractSpinBox_clear_base(&ab);
        XAPI_EXPECT(strcmp(XLineEdit_text(XAbstractSpinBox_lineEdit(&ab)),
                           "") == 0,
                    "AbstractSpinBox clear 默认清空编辑框并置待解释标志");

        /* ---- setLineEdit 替换（QAbstractSpinBox::setLineEdit） ---- */
        custom = XLineEdit_create(NULL, 0);
        XAbstractSpinBox_setLineEdit(&ab, custom);
        XAPI_EXPECT(XAbstractSpinBox_lineEdit(&ab) == custom,
                    "AbstractSpinBox setLineEdit 接管自定义编辑框（旧对象释放）");
        XAbstractSpinBox_setLineEdit(&ab, NULL);
        /* 依据（2026-11-12 改断言）：Qt 6.8 setLineEdit 拒绝 NULL——
         * qabstractspinbox.cpp：Q_ASSERT(lineEdit)+return，文档明写
         * "lineEdit cannot be nullptr"，不存在「内部重建」分支（那是
         * Qt4 老口径）；XGui P3-04 定版（XAbstractSpinBox.c 头注）：
         * C API 无错误通道，NULL＝清空内嵌编辑框进无内嵌行编辑态、
         * 不重建（重建会让无源转发分支不可达）。 */
        XAPI_EXPECT(XAbstractSpinBox_lineEdit(&ab) == NULL,
                    "AbstractSpinBox setLineEdit(NULL) 清空内嵌编辑框（Qt6.8 拒 NULL 仅断言返回；XGui P3-04 定版 NULL=清空不重建）");

        /* ---- Return 提交发射 editingFinished（基类 keyPressEvent） ---- */
        {
            static int abFinished;
            abFinished = 0;
            XObject_connect(
                (XObject*)&ab,
                (size_t)XAbstractSpinBox_editingFinished_signal(NULL),
                (XObject*)&ab, input_leEditingFinishedSlot,
                XConnectionType_Direct);
            g_leSig.editingFinished = 0;
            input_injectKey((XWidget*)&ab, XKey_Return, 0);
            abFinished = g_leSig.editingFinished;
            XObject_disconnect(
                (XObject*)&ab,
                (size_t)XAbstractSpinBox_editingFinished_signal(NULL),
                (XObject*)&ab, input_leEditingFinishedSlot);
            XAPI_EXPECT(abFinished == 1,
                        "AbstractSpinBox Return 提交发射 editingFinished");
        }

        XClassDeinit(&ab);
    }
#endif /* XWIDGET_ON && XLINEEDIT_ON && XABSTRACTSPINBOX_ON */

#if XWIDGET_ON && XSPINBOX_ON && XLINEEDIT_ON && XABSTRACTSPINBOX_ON

    /* ================================================================
     * 3. XSpinBox：整数微调框（对标 Qt 6.8 QSpinBox public API）。
     * ================================================================ */
    {
        XSpinBox spin;
        XAbstractSpinBox* base;
        XLineEdit* edit;
        char* clean;
        int pos = 0;

        XSpinBox_init(&spin, NULL, 0);
        base = (XAbstractSpinBox*)&spin;
        edit = XAbstractSpinBox_lineEdit(base);
        input_spinConnect(&spin);
        input_spinReset();

        /* ---- 默认值（QSpinBox 构造默认） ---- */
        XAPI_EXPECT(XSpinBox_minimum(&spin) == 0 &&
                    XSpinBox_maximum(&spin) == 99,
                    "SpinBox 默认范围 0..99（QSpinBox 默认）");
        XAPI_EXPECT(XSpinBox_value(&spin) == 0,
                    "SpinBox 默认值 0");
        XAPI_EXPECT(XSpinBox_singleStep(&spin) == 1,
                    "SpinBox 默认单步 1");
        XAPI_EXPECT(XSpinBox_displayIntegerBase(&spin) == 10,
                    "SpinBox 默认显示进制 10");
        XAPI_EXPECT(XSpinBox_stepType(&spin) ==
                    (int)XAbstractSpinBoxStepType_DefaultStepType,
                    "SpinBox 默认固定步进类型 DefaultStepType");
        XAPI_EXPECT(strcmp(xapi_cstr(XSpinBox_prefix(&spin)), "") == 0 &&
                    strcmp(xapi_cstr(XSpinBox_suffix(&spin)), "") == 0,
                    "SpinBox 默认前后缀=空串");
        XAPI_EXPECT(strcmp(xapi_cstr(XAbstractSpinBox_text(base)), "0") == 0,
                    "SpinBox 默认显示文本=0");
        clean = XSpinBox_cleanText(&spin);
        XAPI_EXPECT(clean != NULL && strcmp(clean, "0") == 0,
                    "SpinBox 默认纯净文本=0（cleanText 无前后缀）");
        XFree_System(clean);
        XAPI_EXPECT(XAbstractSpinBox_hasAcceptableInput(base),
                    "SpinBox 默认输入可接受");

        /* ---- setValue 钳位与文本同步（QSpinBox::setValue） ---- */
        XSpinBox_setValue(&spin, 50);
        XAPI_EXPECT(XSpinBox_value(&spin) == 50 &&
                    strcmp(xapi_cstr(XAbstractSpinBox_text(base)), "50") == 0,
                    "SpinBox setValue(50) 生效且编辑框同步");
        XSpinBox_setValue(&spin, 200);
        XAPI_EXPECT(XSpinBox_value(&spin) == 99,
                    "SpinBox 越界值钳位到 maximum");
        XSpinBox_setValue(&spin, -5);
        XAPI_EXPECT(XSpinBox_value(&spin) == 0,
                    "SpinBox 负值钳位到 minimum");

        /* ---- 范围 API（Qt 语义：不交换，端收敛，重钳位） ---- */
        XSpinBox_setRange(&spin, 10, 0);
        XAPI_EXPECT(XSpinBox_minimum(&spin) == 10 &&
                    XSpinBox_maximum(&spin) == 10,
                    "SpinBox setRange(min>max) 上限收敛为 min（Qt 语义）");
        XSpinBox_setRange(&spin, 0, 100);
        XSpinBox_setMinimum(&spin, 200);
        XAPI_EXPECT(XSpinBox_minimum(&spin) == 200 &&
                    XSpinBox_maximum(&spin) == 200,
                    "SpinBox setMinimum 超上限时上限收敛");
        XSpinBox_setMaximum(&spin, 150);
        XAPI_EXPECT(XSpinBox_minimum(&spin) == 150 &&
                    XSpinBox_maximum(&spin) == 150,
                    "SpinBox setMaximum 低于下限时下限收敛");
        XSpinBox_setRange(&spin, 0, 100);
        XAPI_EXPECT(XSpinBox_value(&spin) == 100,
                    "SpinBox 范围变更后当前值重钳位");

        /* ---- 步进（stepBy/stepUp/stepDown/singleStep） ---- */
        XSpinBox_setValue(&spin, 50);
        XAbstractSpinBox_stepBy_base(base, 1);
        XAPI_EXPECT(XSpinBox_value(&spin) == 51,
                    "SpinBox stepBy(+1) 步进");
        XAbstractSpinBox_stepBy_base(base, -1);
        XAPI_EXPECT(XSpinBox_value(&spin) == 50,
                    "SpinBox stepBy(-1) 反向步进");
        XSpinBox_setSingleStep(&spin, 5);
        XAPI_EXPECT(XSpinBox_singleStep(&spin) == 5,
                    "SpinBox setSingleStep 往返");
        XAbstractSpinBox_stepUp(base);
        XAPI_EXPECT(XSpinBox_value(&spin) == 55,
                    "SpinBox stepUp 按 singleStep=5 步进");
        XAbstractSpinBox_stepDown(base);
        XAPI_EXPECT(XSpinBox_value(&spin) == 50,
                    "SpinBox stepDown 按 singleStep 步进");
        XSpinBox_setSingleStep(&spin, 0);
        XAPI_EXPECT(XSpinBox_singleStep(&spin) == 0,
                    "SpinBox singleStep=0 合法（<0 才忽略）");
        XSpinBox_setSingleStep(&spin, -3);
        XAPI_EXPECT(XSpinBox_singleStep(&spin) == 0,
                    "SpinBox 负 singleStep 忽略（头文件口径）");
        XSpinBox_setSingleStep(&spin, 1);

        /* ---- 键盘步进（Up/Down/PageUp/PageDown/Home/End） ---- */
        XSpinBox_setRange(&spin, 0, 100);
        XSpinBox_setValue(&spin, 50);
        input_injectKey((XWidget*)base, XKey_Up, 0);
        XAPI_EXPECT(XSpinBox_value(&spin) == 51,
                    "SpinBox Up 键步进 +1（QAbstractSpinBox keyPress）");
        input_injectKey((XWidget*)base, XKey_Down, 0);
        XAPI_EXPECT(XSpinBox_value(&spin) == 50,
                    "SpinBox Down 键步进 -1");
        input_injectKey((XWidget*)base, XKey_PageUp, 0);
        XAPI_EXPECT(XSpinBox_value(&spin) == 60,
                    "SpinBox PageUp 步进 +10（Qt PageStep=10）");
        input_injectKey((XWidget*)base, XKey_PageDown, 0);
        XAPI_EXPECT(XSpinBox_value(&spin) == 50,
                    "SpinBox PageDown 步进 -10");
        /* Qt 6.8 qabstractspinbox.cpp:1074-1093：无 Shift 的 Home/End
         * **不跳量程**，原样交内嵌编辑框移动光标（本机探针：value 保持
         * 50；带前后缀时文本 "$50%" 的 End 落 cursor=4）。这里无前后缀，
         * 文本 "50" ⇒ Home 后 cursor=0、End 后 cursor=2。 */
        input_injectKey((XWidget*)base, XKey_Home, 0);
        XAPI_EXPECT(XSpinBox_value(&spin) == 50 &&
                    XLineEdit_cursorPosition(edit) == 0,
                    "SpinBox Home 只移光标到行首（值保持 50，Qt 语义）");
        input_injectKey((XWidget*)base, XKey_End, 0);
        XAPI_EXPECT(XSpinBox_value(&spin) == 50 &&
                    XLineEdit_cursorPosition(edit) == 2,
                    "SpinBox End 只移光标到行尾（值保持 50，Qt 语义）");
        /* 边界步进门禁（stepEnabled）：max 处 Up、min 处 Down 均不动作。 */
        XSpinBox_setValue(&spin, 100);
        input_injectKey((XWidget*)base, XKey_Up, 0);
        XAPI_EXPECT(XSpinBox_value(&spin) == 100,
                    "SpinBox max 处 Up 不动作（StepUpEnabled 门禁）");
        XSpinBox_setValue(&spin, 0);
        input_injectKey((XWidget*)base, XKey_Down, 0);
        XAPI_EXPECT(XSpinBox_value(&spin) == 0,
                    "SpinBox min 处 Down 不动作（StepDownEnabled 门禁）");

        /* ---- 滚轮步进（120 角度=1 步，角度累积） ---- */
        XSpinBox_setValue(&spin, 50);
        input_injectWheel((XWidget*)base, 120);
        XAPI_EXPECT(XSpinBox_value(&spin) == 51,
                    "SpinBox 滚轮 +120 角度步进 +1");
        input_injectWheel((XWidget*)base, -240);
        XAPI_EXPECT(XSpinBox_value(&spin) == 49,
                    "SpinBox 滚轮 -240 角度步进 -2");
        input_injectWheel((XWidget*)base, 60);
        input_injectWheel((XWidget*)base, 60);
        XAPI_EXPECT(XSpinBox_value(&spin) == 50,
                    "SpinBox 滚轮角度累积至 120 才步进");

        /* ---- 文本解析联动（编辑框 setText → 值解析/校验拒绝） ---- */
        XSpinBox_setValue(&spin, 10);
        XLineEdit_setText(edit, "42");
        XAPI_EXPECT(XSpinBox_value(&spin) == 42,
                    "SpinBox 文本 42 解析为值（键盘跟踪开启实时提交）");
        XLineEdit_setText(edit, "500");
        XAPI_EXPECT(XSpinBox_value(&spin) == 42,
                    "SpinBox 越界文本编辑中保持原值（Qt 语义）");
        XAbstractSpinBox_interpretText(base);
        XAPI_EXPECT(XSpinBox_value(&spin) == 42 &&
                    strcmp(xapi_cstr(XAbstractSpinBox_text(base)), "42") == 0,
                    "SpinBox interpretText 按 CorrectToPreviousValue 恢复显示");
        XLineEdit_setText(edit, "abc");
        XAPI_EXPECT(XSpinBox_value(&spin) == 42,
                    "SpinBox 非法文本保持原值");
        {
            XLineEdit* le = XSpinBox_lineEdit(&spin);
            XSpinBox_setValue(&spin, 7);
            input_injectKey((XWidget*)le, 'a', 0);
            XAPI_EXPECT(strcmp(xapi_cstr(XLineEdit_text(le)), "7") == 0,
                        "SpinBox 键入字母被数值校验拒绝（QSpinBox 校验语义）");
            input_injectKey((XWidget*)le, '5', 0);
            XAPI_EXPECT(strcmp(xapi_cstr(XLineEdit_text(le)), "75") == 0,
                        "SpinBox 键入数字正常进入");
        }

        /* ---- 前后缀（prefix/suffix/cleanText/valueFromText） ---- */
        XSpinBox_setPrefix(&spin, "$");
        XSpinBox_setSuffix(&spin, "%");
        XSpinBox_setValue(&spin, 60);
        XAPI_EXPECT(strcmp(xapi_cstr(XAbstractSpinBox_text(base)), "$60%") == 0,
                    "SpinBox 显示=前缀+数值+后缀（QSpinBox 组合语义）");
        clean = XSpinBox_cleanText(&spin);
        XAPI_EXPECT(clean != NULL && strcmp(clean, "60") == 0,
                    "SpinBox cleanText 剥离前后缀");
        XFree_System(clean);
        XLineEdit_setText(edit, "$70%");
        XAPI_EXPECT(XSpinBox_value(&spin) == 70,
                    "SpinBox 带前后缀文本可解析");
        XAPI_EXPECT(XSpinBox_valueFromText_base(&spin, "$80%") == 80,
                    "SpinBox valueFromText 剥离前后缀解析");
        {
            /* Qt 6.8 qspinbox.cpp:478-495：QSpinBox::textFromValue 只做
             * 裸数值格式化（不含前后缀；探针 textFromValue(3)=="3"）。
             * 完整显示文本才由 prefix+textFromValue+suffix 组合。 */
            char* t = XSpinBox_textFromValue_base(&spin, 90);
            XAPI_EXPECT(t != NULL && strcmp(t, "90") == 0,
                        "SpinBox textFromValue 只生成裸数值（不含前后缀）");
            XFree_System(t);
        }
        XSpinBox_setPrefix(&spin, "");
        XSpinBox_setSuffix(&spin, "");

        /* ---- 显示进制（displayIntegerBase，越界回退 10） ---- */
        XSpinBox_setDisplayIntegerBase(&spin, 16);
        XSpinBox_setValue(&spin, 26);
        XAPI_EXPECT(strcmp(xapi_cstr(XAbstractSpinBox_text(base)), "1a") == 0,
                    "SpinBox base 16 显示 1a（QSpinBox 进制显示）");
        XSpinBox_setDisplayIntegerBase(&spin, 1);
        XAPI_EXPECT(XSpinBox_displayIntegerBase(&spin) == 10,
                    "SpinBox base<2 越界回退 10");
        XSpinBox_setDisplayIntegerBase(&spin, 37);
        XAPI_EXPECT(XSpinBox_displayIntegerBase(&spin) == 10,
                    "SpinBox base>36 越界回退 10");
        XSpinBox_setDisplayIntegerBase(&spin, 10);

        /* ---- 特殊值文本（value==minimum 整段替换） ---- */
        XAbstractSpinBox_setSpecialValueText(base, "Auto");
        XSpinBox_setValue(&spin, 0);
        XAPI_EXPECT(strcmp(xapi_cstr(XAbstractSpinBox_text(base)), "Auto") == 0,
                    "SpinBox 最小值处整段显示特殊值文本");
        XLineEdit_setText(edit, "Auto");
        XAPI_EXPECT(XSpinBox_value(&spin) == 0,
                    "SpinBox 输入特殊值文本归 minimum（Qt 语义）");
        XAbstractSpinBox_setSpecialValueText(base, "");

        /* ---- wrapping 循环与 stepEnabled 位（QSpinBox 边界语义） ---- */
        XSpinBox_setRange(&spin, 0, 10);
        XSpinBox_setValue(&spin, 10);
        XAbstractSpinBox_setWrapping(base, true);
        XAbstractSpinBox_stepBy_base(base, 1);
        XAPI_EXPECT(XSpinBox_value(&spin) == 0,
                    "SpinBox wrapping 越过 max 绕回 min");
        XAbstractSpinBox_stepBy_base(base, -1);
        XAPI_EXPECT(XSpinBox_value(&spin) == 10,
                    "SpinBox wrapping 越过 min 绕回 max");
        XAbstractSpinBox_setWrapping(base, false);
        XSpinBox_setValue(&spin, 0);
        XAPI_EXPECT(XAbstractSpinBox_stepEnabled_base(base) ==
                    (int)XAbstractSpinBoxStepEnabledFlag_StepUpEnabled,
                    "SpinBox min 处仅可上步进（StepUpEnabled）");
        XSpinBox_setValue(&spin, 10);
        XAPI_EXPECT(XAbstractSpinBox_stepEnabled_base(base) ==
                    (int)XAbstractSpinBoxStepEnabledFlag_StepDownEnabled,
                    "SpinBox max 处仅可下步进（StepDownEnabled）");
        XSpinBox_setValue(&spin, 5);
        XAPI_EXPECT(XAbstractSpinBox_stepEnabled_base(base) ==
                    ((int)XAbstractSpinBoxStepEnabledFlag_StepUpEnabled |
                     (int)XAbstractSpinBoxStepEnabledFlag_StepDownEnabled),
                    "SpinBox 中间值双向步进使能");
        XAbstractSpinBox_setReadOnly(base, true);
        XAPI_EXPECT(XAbstractSpinBox_stepEnabled_base(base) ==
                    (int)XAbstractSpinBoxStepEnabledFlag_StepNone,
                    "SpinBox 只读时不可步进（StepNone）");
        XAbstractSpinBox_setReadOnly(base, false);

        /* ---- validate 状态（QValidator::State 三态） ---- */
        XSpinBox_setValue(&spin, 5);
        XAPI_EXPECT(XAbstractSpinBox_validate_base(base, "5", &pos) ==
                    XValidatorState_Acceptable,
                    "SpinBox 合法文本校验 Acceptable");
        XAPI_EXPECT(XAbstractSpinBox_validate_base(base, "500", &pos) ==
                    XValidatorState_Invalid,
                    "SpinBox 越界文本校验 Invalid");
        XAPI_EXPECT(XAbstractSpinBox_validate_base(base, "", &pos) ==
                    XValidatorState_Intermediate,
                    "SpinBox 空文本校验 Intermediate");

        /* ---- clear/selectAll（QSpinBox 继承语义） ---- */
        /* 注：当前范围 0..10（wrapping 段设置）；首版按 42 断言属编写期
         * 误判——Qt setValue 钳位语义下 42 收敛到 maximum=10，后续信号
         * 断言的基态随之漂移。改用范围内值 7，并在此后恢复 0..100。 */
        XSpinBox_setValue(&spin, 7);
        XAbstractSpinBox_clear_base(base);
        XAPI_EXPECT(strcmp(xapi_cstr(XAbstractSpinBox_text(base)), "") == 0 &&
                    XSpinBox_value(&spin) == 7,
                    "SpinBox clear 清文本但保持值（待解释状态；Qt clear 仅清前后缀间编辑区）");
        XAbstractSpinBox_interpretText(base);
        XAPI_EXPECT(XSpinBox_value(&spin) == 7,
                    "SpinBox clear 后提交不改变值");
        XSpinBox_setValue(&spin, 8); /* 恢复编辑框文本后再验证全选转发 */
        XAbstractSpinBox_selectAll(base);
        XAPI_EXPECT(XLineEdit_hasSelectedText(edit),
                    "SpinBox selectAll 转发内嵌编辑框全选");

        /* ---- 信号（valueChanged/textChanged + 同值不发射） ---- */
        XSpinBox_setRange(&spin, 0, 100); /* 恢复 0..100：Up 步进需上限余量 */
        input_spinReset();
        XSpinBox_setValue(&spin, 10);
        XAPI_EXPECT(g_spinSig.valueChanged == 1 &&
                    g_spinSig.lastValue == 10,
                    "SpinBox setValue 发射 valueChanged 且载荷为新值");
        XAPI_EXPECT(g_spinSig.textChanged == 1 &&
                    strcmp(g_spinSig.lastText, "10") == 0,
                    "SpinBox setValue 文本变化发射 textChanged");
        XSpinBox_setValue(&spin, 10);
        XAPI_EXPECT(g_spinSig.valueChanged == 1 && g_spinSig.textChanged == 1,
                    "SpinBox 同值 setValue 不发射信号（Qt 语义）");
        input_injectKey((XWidget*)base, XKey_Up, 0);
        XAPI_EXPECT(g_spinSig.valueChanged == 2,
                    "SpinBox 键盘步进发射 valueChanged");

        XClassDeinit(&spin);
    }
#endif /* XWIDGET_ON && XSPINBOX_ON && XLINEEDIT_ON && XABSTRACTSPINBOX_ON */

#if XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON

    /* ================================================================
     * 4. XDateTimeEdit：日期时间编辑（对标 Qt 6.8 QDateTimeEdit）。
     * ================================================================ */
    {
        XDateTimeEdit dt;
        const XDateTime* got;
        XDateTime dtv;
        XDate d;
        XTime t;
        XString* sec;

        XDateTimeEdit_init(&dt, NULL, 0);
        input_dtConnect(&dt);
        input_dtReset();

        /* ---- 默认值（Qt 6.8 构造：displayFormat = locale 短日期 +
         * 短时间，本机 C/zh_CN 探针 'yyyy/M/d HH:mm'；范围
         * [1752-09-14 00:00:00.000, 9999-12-31 23:59:59.999]） ---- */
        XAPI_EXPECT(strcmp(XDateTimeEdit_displayFormat(&dt),
                           "yyyy/M/d HH:mm") == 0,
                    "DateTimeEdit 默认格式=yyyy/M/d HH:mm（Qt 6.8 locale 短格式）");
        XAPI_EXPECT(XDateTimeEdit_currentSection(&dt) ==
                    (int)XDateTimeEditSection_YearSection,
                    "DateTimeEdit 默认当前分段=YearSection");
        XAPI_EXPECT(!XDateTimeEdit_calendarPopup(&dt),
                    "DateTimeEdit calendarPopup 默认 false（Qt 同）");
        XAPI_EXPECT(XDateTimeEdit_timeSpec(&dt) == 0,
                    "DateTimeEdit timeSpec 默认 LocalTime(0)（Qt 同）");
        d = XDateTimeEdit_minimumDate(&dt);
        XAPI_EXPECT(XDate_year(&d) == 1752 && XDate_month(&d) == 9 &&
                    XDate_day(&d) == 14,
                    "DateTimeEdit minimumDate 默认 1752-09-14（Qt DATE_MIN）");
        d = XDateTimeEdit_maximumDate(&dt);
        XAPI_EXPECT(XDate_year(&d) == 9999 && XDate_month(&d) == 12 &&
                    XDate_day(&d) == 31,
                    "DateTimeEdit maximumDate 默认 9999-12-31（Qt DATE_MAX）");
        t = XDateTimeEdit_minimumTime(&dt);
        XAPI_EXPECT(XTime_hour(&t) == 0 && XTime_minute(&t) == 0 &&
                    XTime_second(&t) == 0 && XTime_msec(&t) == 0,
                    "DateTimeEdit minimumTime 默认 00:00:00.000");
        t = XDateTimeEdit_maximumTime(&dt);
        XAPI_EXPECT(XTime_hour(&t) == 23 && XTime_minute(&t) == 59 &&
                    XTime_second(&t) == 59 && XTime_msec(&t) == 999,
                    "DateTimeEdit maximumTime 默认 23:59:59.999");

        /* ---- 分段布局（sections/sectionCount/sectionAt）：默认格式
         * "yyyy/M/d HH:mm" 年|月|日|时|分 ⇒ 0x718（Qt QDateTimeEdit
         * Section 数值：年 0x400/月 0x200/日 0x100/时 0x10/分 0x8），
         * 5 段；sectionAt(5) 起越界返回 NoSection。 ---- */
        XAPI_EXPECT(XDateTimeEdit_displayedSections(&dt) == 0x718,
                    "DateTimeEdit 默认分段掩码=0x718（年|月|日|时|分）");
        XAPI_EXPECT(XDateTimeEdit_sectionCount(&dt) == 5,
                    "DateTimeEdit sectionCount 默认格式 5 段（无秒段）");
        XAPI_EXPECT(XDateTimeEdit_sectionAt(&dt, 0) ==
                    (int)XDateTimeEditSection_YearSection &&
                    XDateTimeEdit_sectionAt(&dt, 1) ==
                        (int)XDateTimeEditSection_MonthSection &&
                    XDateTimeEdit_sectionAt(&dt, 2) ==
                        (int)XDateTimeEditSection_DaySection &&
                    XDateTimeEdit_sectionAt(&dt, 3) ==
                        (int)XDateTimeEditSection_HourSection &&
                    XDateTimeEdit_sectionAt(&dt, 4) ==
                        (int)XDateTimeEditSection_MinuteSection,
                    "DateTimeEdit sectionAt 按格式顺序映射（年/月/日/时/分）");
        XAPI_EXPECT(XDateTimeEdit_sectionAt(&dt, 5) ==
                    (int)XDateTimeEditSection_NoSection &&
                    XDateTimeEdit_sectionAt(&dt, 6) ==
                        (int)XDateTimeEditSection_NoSection,
                    "DateTimeEdit sectionAt 越界返回 NoSection");

        /* ---- setDateTime 往返 + 三信号（对标 QDateTimeEdit 三信号齐发） ---- */
        dtv = XDateTime_create_datetime(XDate_create_date(2024, 6, 15),
                                        XTime_create_time(12, 34, 56, 789));
        XDateTimeEdit_setDateTime(&dt, &dtv);
        got = XDateTimeEdit_dateTime(&dt);
        XAPI_EXPECT(XDate_year(&got->m_date) == 2024 &&
                    XTime_hour(&got->m_time) == 12,
                    "DateTimeEdit setDateTime/dateTime 往返");
        d = XDateTimeEdit_date(&dt);
        t = XDateTimeEdit_time(&dt);
        XAPI_EXPECT(XDate_month(&d) == 6 && XTime_minute(&t) == 34,
                    "DateTimeEdit date/time 部分查询");
        XAPI_EXPECT(g_dtSig.dateTimeChanged == 1 && g_dtSig.dateChanged == 1 &&
                    g_dtSig.timeChanged == 1,
                    "DateTimeEdit setDateTime 三信号齐发（dateTime 恒发，日期/时间部分按变化发射）");
        /* user 变体信号已按 Qt 6.8 归属子类：基类对象不声明也不发射
         * userDateChanged/userTimeChanged（QDateTimeEdit 亦无），其
         * 全变更转发语义在下方 XDateEdit/XTimeEdit 子类段验证。 */

        /* ---- 范围钳位（越界值收敛到边界） ---- */
        dtv = XDateTime_create_datetime(XDate_create_date(1700, 1, 1),
                                        XTime_create_time(0, 0, 0, 0));
        XDateTimeEdit_setDateTime(&dt, &dtv);
        got = XDateTimeEdit_dateTime(&dt);
        XAPI_EXPECT(XDate_year(&got->m_date) == 1752 &&
                    XDate_month(&got->m_date) == 9 &&
                    XDate_day(&got->m_date) == 14,
                    "DateTimeEdit 早于最小值钳位到 1752-09-14");
        /* 3000 已落在默认上限 9999 内 ⇒ 不再钳位。 */
        dtv = XDateTime_create_datetime(XDate_create_date(3000, 1, 1),
                                        XTime_create_time(0, 0, 0, 0));
        XDateTimeEdit_setDateTime(&dt, &dtv);
        got = XDateTimeEdit_dateTime(&dt);
        XAPI_EXPECT(XDate_year(&got->m_date) == 3000,
                    "DateTimeEdit 3000-01-01 在默认上限内不钳位");
        /* 10000-01-01 超默认上限 ⇒ 钳到 9999-12-31 23:59:59.999。
         * XDate_create_date 只接受 1..9999（XDate.c:27-31
         * XDate_isValidDate），用框架公开日期算术 XDate_addDays 从
         * 9999-12-31 加一天得到 10000-01-01 的儒略日（XDate_isValid 按
         * jd>=0 判有效，XDateTime_isValid 随之为真）。Qt 6.8 探针：
         * QDate(10000,1,1) 有效，QDateTimeEdit.setDateTime 该值钳到
         * 9999-12-31 23:59:59。 */
        {
            XDate lastDay;
            XDate beyond;
            XDate_setDate(&lastDay, 9999, 12, 31);
            beyond = XDate_addDays(&lastDay, 1);
            dtv = XDateTime_create_datetime(
                beyond, XTime_create_time(0, 0, 0, 0));
            XDateTimeEdit_setDateTime(&dt, &dtv);
            got = XDateTimeEdit_dateTime(&dt);
            XAPI_EXPECT(XDate_year(&got->m_date) == 9999 &&
                        XDate_month(&got->m_date) == 12 &&
                        XDate_day(&got->m_date) == 31,
                        "DateTimeEdit 晚于最大值钳位到 9999-12-31");
        }

        /* ---- setDate/setTime 部分设置 ---- */
        d = XDate_create_date(2020, 2, 29);
        XDateTimeEdit_setDate(&dt, &d);
        t = XTime_create_time(6, 7, 8, 0);
        XDateTimeEdit_setTime(&dt, &t);
        d = XDateTimeEdit_date(&dt);
        t = XDateTimeEdit_time(&dt);
        XAPI_EXPECT(XDate_year(&d) == 2020 && XDate_day(&d) == 29 &&
                    XTime_hour(&t) == 6 && XTime_second(&t) == 8,
                    "DateTimeEdit setDate/setTime 部分往返（闰日合法）");

        /* ---- 范围 API 族（set/minimum/maximum Date/Time/DateTime） ---- */
        d = XDate_create_date(2000, 1, 1);
        XDateTimeEdit_setMinimumDate(&dt, &d);
        d = XDateTimeEdit_minimumDate(&dt);
        XAPI_EXPECT(XDate_year(&d) == 2000,
                    "DateTimeEdit setMinimumDate/minimumDate 往返");
        t = XTime_create_time(8, 0, 0, 0);
        XDateTimeEdit_setMinimumTime(&dt, &t);
        t = XDateTimeEdit_minimumTime(&dt);
        XAPI_EXPECT(XTime_hour(&t) == 8,
                    "DateTimeEdit setMinimumTime/minimumTime 往返");
        d = XDate_create_date(2030, 12, 31);
        XDateTimeEdit_setMaximumDate(&dt, &d);
        d = XDateTimeEdit_maximumDate(&dt);
        XAPI_EXPECT(XDate_day(&d) == 31,
                    "DateTimeEdit setMaximumDate/maximumDate 往返");
        t = XTime_create_time(20, 0, 0, 0);
        XDateTimeEdit_setMaximumTime(&dt, &t);
        t = XDateTimeEdit_maximumTime(&dt);
        XAPI_EXPECT(XTime_hour(&t) == 20,
                    "DateTimeEdit setMaximumTime/maximumTime 往返");
        {
            XDate dmin = XDate_create_date(2001, 2, 3);
            XDate dmax = XDate_create_date(2003, 4, 5);
            XDateTimeEdit_setDateRange(&dt, &dmin, &dmax);
            d = XDateTimeEdit_minimumDate(&dt);
            XAPI_EXPECT(XDate_year(&d) == 2001,
                        "DateTimeEdit setDateRange 下界生效（对标 setDateRange）");
            d = XDateTimeEdit_maximumDate(&dt);
            XAPI_EXPECT(XDate_year(&d) == 2003,
                        "DateTimeEdit setDateRange 上界生效");
        }
        {
            XTime tmin = XTime_create_time(1, 0, 0, 0);
            XTime tmax = XTime_create_time(22, 0, 0, 0);
            XDateTimeEdit_setTimeRange(&dt, &tmin, &tmax);
            t = XDateTimeEdit_minimumTime(&dt);
            XAPI_EXPECT(XTime_hour(&t) == 1,
                        "DateTimeEdit setTimeRange 下界生效");
            t = XDateTimeEdit_maximumTime(&dt);
            XAPI_EXPECT(XTime_hour(&t) == 22,
                        "DateTimeEdit setTimeRange 上界生效");
        }
        {
            XDateTime dmin = XDateTime_create_datetime(
                XDate_create_date(2005, 5, 5), XTime_create_time(5, 0, 0, 0));
            XDateTime dmax = XDateTime_create_datetime(
                XDate_create_date(2006, 6, 6), XTime_create_time(18, 0, 0, 0));
            XDateTimeEdit_setDateTimeRange(&dt, &dmin, &dmax);
            got = XDateTimeEdit_minimumDateTime(&dt);
            XAPI_EXPECT(XDate_year(&got->m_date) == 2005,
                        "DateTimeEdit setDateTimeRange 下界生效");
            got = XDateTimeEdit_maximumDateTime(&dt);
            XAPI_EXPECT(XDate_year(&got->m_date) == 2006,
                        "DateTimeEdit setDateTimeRange 上界生效");
        }

        /* ---- clear 系列（复位 init 默认边界） ---- */
        XDateTimeEdit_clearMinimumDate(&dt);
        d = XDateTimeEdit_minimumDate(&dt);
        XAPI_EXPECT(XDate_year(&d) == 1752 && XDate_month(&d) == 9 &&
                    XDate_day(&d) == 14,
                    "DateTimeEdit clearMinimumDate 复位 1752-09-14（Qt DATE_MIN）");
        XDateTimeEdit_clearMaximumDate(&dt);
        d = XDateTimeEdit_maximumDate(&dt);
        XAPI_EXPECT(XDate_year(&d) == 9999 && XDate_month(&d) == 12 &&
                    XDate_day(&d) == 31,
                    "DateTimeEdit clearMaximumDate 复位 9999-12-31（Qt DATE_MAX）");
        XDateTimeEdit_clearMinimumTime(&dt);
        t = XDateTimeEdit_minimumTime(&dt);
        XAPI_EXPECT(XTime_hour(&t) == 0 && XTime_msec(&t) == 0,
                    "DateTimeEdit clearMinimumTime 复位 00:00:00.000");
        XDateTimeEdit_clearMaximumTime(&dt);
        t = XDateTimeEdit_maximumTime(&dt);
        XAPI_EXPECT(XTime_hour(&t) == 23 && XTime_msec(&t) == 999,
                    "DateTimeEdit clearMaximumTime 复位 23:59:59.999");

        /* ---- displayFormat 与分段查询（sectionText/sectionCount） ---- */
        dtv = XDateTime_create_datetime(XDate_create_date(2024, 6, 15),
                                        XTime_create_time(12, 34, 56, 789));
        XDateTimeEdit_setDateTime(&dt, &dtv);
        XDateTimeEdit_setDisplayFormat(&dt, "dd/MM/yyyy");
        XAPI_EXPECT(strcmp(XDateTimeEdit_displayFormat(&dt),
                           "dd/MM/yyyy") == 0,
                    "DateTimeEdit setDisplayFormat 往返");
        XAPI_EXPECT(XDateTimeEdit_sectionCount(&dt) == 3,
                    "DateTimeEdit 新格式 sectionCount=3");
        XAPI_EXPECT(XDateTimeEdit_displayedSections(&dt) ==
                    ((int)XDateTimeEditSection_DaySection |
                     (int)XDateTimeEditSection_MonthSection |
                     (int)XDateTimeEditSection_YearSection),
                    "DateTimeEdit 新格式分段掩码=日|月|年");
        sec = XDateTimeEdit_sectionText(&dt,
                                        (int)XDateTimeEditSection_YearSection);
        XAPI_EXPECT(sec != NULL && strcmp(xapi_u8(sec), "2024") == 0,
                    "DateTimeEdit sectionText(Year)=2024（按当前值渲染）");
        XClassDelete((XClass*)sec);
        sec = XDateTimeEdit_sectionText(
            &dt, (int)XDateTimeEditSection_MonthSection);
        XAPI_EXPECT(sec != NULL && strcmp(xapi_u8(sec), "06") == 0,
                    "DateTimeEdit sectionText(Month)=06 两位补零");
        XClassDelete((XClass*)sec);
        XDateTimeEdit_setDisplayFormat(&dt, "yyyy");
        sec = XDateTimeEdit_sectionText(
            &dt, (int)XDateTimeEditSection_MonthSection);
        XAPI_EXPECT(sec != NULL && xapi_u8(sec)[0] == '\0',
                    "DateTimeEdit 格式外的分段 sectionText=空文本");
        XClassDelete((XClass*)sec);
        XDateTimeEdit_setDisplayFormat(&dt, "yyyy-MM-dd HH:mm:ss");

        /* ---- 分段定位（setCurrentSection/Index/setSelectedSection） ---- */
        XDateTimeEdit_setCurrentSection(&dt,
                                        (int)XDateTimeEditSection_MonthSection);
        XAPI_EXPECT(XDateTimeEdit_currentSection(&dt) ==
                    (int)XDateTimeEditSection_MonthSection,
                    "DateTimeEdit setCurrentSection 往返");
        XDateTimeEdit_setCurrentSectionIndex(&dt, 0);
        XAPI_EXPECT(XDateTimeEdit_currentSectionIndex(&dt) == 0 &&
                    XDateTimeEdit_currentSection(&dt) ==
                        (int)XDateTimeEditSection_YearSection,
                    "DateTimeEdit setCurrentSectionIndex(0) 映射为 YearSection（序号→分段码）");
        XDateTimeEdit_setSelectedSection(
            &dt, (int)XDateTimeEditSection_DaySection);
        XAPI_EXPECT(XDateTimeEdit_currentSection(&dt) ==
                    (int)XDateTimeEditSection_DaySection,
                    "DateTimeEdit setSelectedSection 选中格式中存在的段");
        XDateTimeEdit_setSelectedSection(
            &dt, (int)XDateTimeEditSection_MSecSection);
        XAPI_EXPECT(XDateTimeEdit_currentSection(&dt) ==
                    (int)XDateTimeEditSection_DaySection,
                    "DateTimeEdit setSelectedSection 格式外的段保持不变（Qt 有效性检查）");

        /* ---- 键盘分段导航与步进（对标 QDateTimeEdit 方向键语义） ---- */
        input_dtReset();
        XDateTimeEdit_setCurrentSectionIndex(&dt, 0);
        input_injectKey((XWidget*)&dt, XKey_Right, 0);
        XAPI_EXPECT(XDateTimeEdit_currentSectionIndex(&dt) == 1 &&
                    XDateTimeEdit_currentSection(&dt) ==
                        (int)XDateTimeEditSection_MonthSection,
                    "DateTimeEdit Right 键跨到月段（段间导航不循环）");
        input_injectKey((XWidget*)&dt, XKey_Up, 0);
        got = XDateTimeEdit_dateTime(&dt);
        XAPI_EXPECT(XDate_month(&got->m_date) == 7,
                    "DateTimeEdit Up 键步进月段 +1（2024-06→07）");
        XAPI_EXPECT(g_dtSig.dateTimeChanged == 1 && g_dtSig.dateChanged == 1 &&
                    g_dtSig.timeChanged == 0,
                    "DateTimeEdit 步进按部分变化发射 dateChanged 不发 timeChanged");
        input_injectKey((XWidget*)&dt, XKey_Left, 0);
        input_injectKey((XWidget*)&dt, XKey_Up, 0);
        got = XDateTimeEdit_dateTime(&dt);
        XAPI_EXPECT(XDate_year(&got->m_date) == 2025,
                    "DateTimeEdit 回年段 Up 步进年 +1（2024→2025）");

        /* ---- calendarPopup/timeSpec/calendarWidget ---- */
        XDateTimeEdit_setCalendarPopup(&dt, true);
        XAPI_EXPECT(XDateTimeEdit_calendarPopup(&dt),
                    "DateTimeEdit setCalendarPopup(true) 往返");
        XDateTimeEdit_setCalendarPopup(&dt, false);
        XAPI_EXPECT(!XDateTimeEdit_calendarPopup(&dt),
                    "DateTimeEdit setCalendarPopup(false) 恢复");
        XDateTimeEdit_setTimeSpec(&dt, 1);
        XAPI_EXPECT(XDateTimeEdit_timeSpec(&dt) == 1,
                    "DateTimeEdit setTimeSpec(UTC=1) 往返");
        XDateTimeEdit_setTimeSpec(&dt, 0);
#if XCALENDARWIDGET_ON
        {
            /* 日历弹层承载 API 闭环（无头：弹层窗口仅弹路径创建，本段
             * 只测懒创建恒等/接管/释放语义，对标 calendarWidget 族）。 */
            XCalendarWidget* cal1 = XDateTimeEdit_calendarWidget(&dt);
            XAPI_EXPECT(cal1 != NULL,
                        "DateTimeEdit calendarWidget 懒创建非空（对标 calendarWidget）");
            XAPI_EXPECT(cal1 != NULL &&
                        XDateTimeEdit_calendarWidget(&dt) == cal1,
                        "DateTimeEdit calendarWidget 二次访问同指针（懒创建幂等）");
            {
                /* 联动单向性：setDate 不回写日历（回写仅经弹层开启同步
                 * 与日历选中→编辑框方向，防回环——联动槽注释口径）。 */
                XDate d2;
                XDate calSel;
                XDate_setDate(&d2, 2024, 6, 15);
                XDateTimeEdit_setDate(&dt, &d2);
                calSel = cal1 ? XCalendarWidget_selectedDate(cal1) : d2;
                XAPI_EXPECT(XDate_compare(&calSel, &d2) != 0,
                            "DateTimeEdit setDate 不回写日历（联动单向：日历→编辑框）");
            }
            {
                /* 外部日历接管/释放（对标 setCalendarWidget 语义）。 */
                XCalendarWidget* ext = XCalendarWidget_create(NULL, 0);
                XDate d3;
                XDate back;
                XDate_setDate(&d3, 2023, 1, 9);
                XCalendarWidget_setSelectedDate(ext, &d3);
                XDateTimeEdit_setCalendarWidget(&dt, ext);
                XAPI_EXPECT(XDateTimeEdit_calendarWidget(&dt) == ext,
                            "DateTimeEdit setCalendarWidget 接管外部日历");
                back = XDateTimeEdit_date(&dt);
                XAPI_EXPECT(XDate_compare(&back, &d3) == 0,
                            "DateTimeEdit setCalendarWidget 以日历选中回填编辑框");
                /* 先把编辑框日期改成与外部日历不同的值，用于判定新内置
                 * 日历确实按当前值重建（不能拿重建指针与已释放的 ext
                 * 比较：分配器可能复用同一地址，该断言会随机失败）。 */
                {
                    XDate d4;
                    XDate_setDate(&d4, 2024, 6, 15);
                    XDateTimeEdit_setDate(&dt, &d4);
                }
                XDateTimeEdit_setCalendarWidget(&dt, NULL);
                {
                    XCalendarWidget* rebuilt =
                        XDateTimeEdit_calendarWidget(&dt);
                    XDate want;
                    XDate sel;
                    XDate_setDate(&want, 2024, 6, 15);
                    sel = rebuilt ? XCalendarWidget_selectedDate(rebuilt)
                                  : want;
                    XAPI_EXPECT(rebuilt != NULL,
                                "DateTimeEdit setCalendarWidget(NULL) 释放后懒创建内置日历");
                    XAPI_EXPECT(rebuilt != NULL &&
                                XDate_compare(&sel, &want) == 0,
                                "重建内置日历按编辑框当前日期初始化选中态");
                }
            }
        }
#endif

        /* ---- NULL/越界边界 ---- */
        XAPI_EXPECT(XDateTimeEdit_sectionCount(NULL) == 0 &&
                    XDateTimeEdit_sectionAt(NULL, 0) ==
                        (int)XDateTimeEditSection_NoSection,
                    "DateTimeEdit NULL 对象分段查询走缺省值");
        XDateTimeEdit_setSelectedSection(NULL, 0);

        XClassDeinit(&dt);
    }
#endif /* XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON */

#if XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON && XDATEEDIT_ON

    /* ================================================================
     * 4a. XDateEdit：QDateEdit 便捷子类（构造口径 + userDateChanged
     *     全变更转发；对标 Qt 6.8 QDateEdit→QDateTimeEdit）。
     * ================================================================ */
    {
        XDateEdit de;
        XDate d;
        XTime t;

        XDateEdit_init(&de, NULL, 0);
        input_dtConnect(&de.m_base);
        input_deConnect(&de);
        input_dtReset();

        /* ---- 构造默认值（QDateEdit(QWidget*) 口径） ---- */
        XAPI_EXPECT(strcmp(XDateTimeEdit_displayFormat(&de.m_base),
                           "yyyy/M/d") == 0,
                    "DateEdit 默认格式=yyyy/M/d（zh_CN 短日期格式口径）");
        XAPI_EXPECT(XDateTimeEdit_displayedSections(&de.m_base) ==
                    ((int)XDateTimeEditSection_YearSection |
                     (int)XDateTimeEditSection_MonthSection |
                     (int)XDateTimeEditSection_DaySection),
                    "DateEdit 默认分段掩码=年|月|日（parserType=Date 滤段时间段）");
        XAPI_EXPECT(XDateTimeEdit_sectionCount(&de.m_base) == 3,
                    "DateEdit sectionCount=3");
        XAPI_EXPECT(XDateTimeEdit_currentSection(&de.m_base) ==
                    (int)XDateTimeEditSection_YearSection,
                    "DateEdit 默认当前分段=YearSection");
        d = XDateTimeEdit_date(&de.m_base);
        XAPI_EXPECT(XDate_year(&d) == 2000 && XDate_month(&d) == 1 &&
                    XDate_day(&d) == 1,
                    "DateEdit 初始值=2000-01-01（QDATETIMEEDIT_DATE_INITIAL 口径）");
        t = XDateTimeEdit_time(&de.m_base);
        XAPI_EXPECT(XTime_hour(&t) == 0 && XTime_minute(&t) == 0 &&
                    XTime_second(&t) == 0 && XTime_msec(&t) == 0,
                    "DateEdit 初始时间部分=00:00:00.000（startOfDay 口径）");
        d = XDateTimeEdit_minimumDate(&de.m_base);
        XAPI_EXPECT(XDate_year(&d) == 1752 && XDate_month(&d) == 9 &&
                    XDate_day(&d) == 14,
                    "DateEdit minimumDate=1752-09-14（COMPAT_DATE_MIN 口径）");
        d = XDateTimeEdit_maximumDate(&de.m_base);
        XAPI_EXPECT(XDate_year(&d) == 9999 && XDate_month(&d) == 12 &&
                    XDate_day(&d) == 31,
                    "DateEdit maximumDate=9999-12-31（DATE_MAX 口径）");

        /* ---- 程序性 setDate 触发 userDateChanged（Qt 全变更口径） ---- */
        d = XDate_create_date(2020, 3, 4);
        XDateTimeEdit_setDate(&de.m_base, &d);
        d = XDateTimeEdit_date(&de.m_base);
        XAPI_EXPECT(XDate_year(&d) == 2020,
                    "DateEdit setDate 往返");
        XAPI_EXPECT(g_dtSig.userDateChanged == 1 && g_dtSig.dateChanged == 1,
                    "DateEdit 程序性 setDate 触发 userDateChanged（dateChanged 全变更转发）");
        XAPI_EXPECT(g_dtSig.userTimeChanged == 0 && g_dtSig.timeChanged == 0,
                    "DateEdit 程序性 setDate 不触发 userTimeChanged/timeChanged");

        /* ---- 步进同样转发（方向键路径） ---- */
        input_dtReset();
        XDateTimeEdit_setCurrentSectionIndex(&de.m_base, 0);
        input_injectKey((XWidget*)&de, XKey_Up, 0);
        d = XDateTimeEdit_date(&de.m_base);
        XAPI_EXPECT(XDate_year(&d) == 2021,
                    "DateEdit 年段 Up 步进 +1（2020→2021）");
        XAPI_EXPECT(g_dtSig.userDateChanged == 1 && g_dtSig.dateChanged == 1,
                    "DateEdit 步进改日期部分转发 userDateChanged");

        /* ---- parserType 段集约束（setDisplayFormat 混段拒绝） ---- */
        XDateTimeEdit_setDisplayFormat(&de.m_base, "HH:mm:ss");
        XAPI_EXPECT(strcmp(XDateTimeEdit_displayFormat(&de.m_base),
                           "yyyy/M/d") == 0,
                    "DateEdit 纯时间格式被拒（parserType=Date，原格式保持）");
        XDateTimeEdit_setDisplayFormat(&de.m_base, "yyyy-MM-dd HH:mm");
        XAPI_EXPECT((XDateTimeEdit_displayedSections(&de.m_base) &
                     (int)XDateTimeEditSection_HourSection) == 0,
                    "DateEdit 混入时间记号被剥离（段集仅日期侧）");
        XDateTimeEdit_setDisplayFormat(&de.m_base, "yyyy/M/d");

        /* ---- 年段键入越界钳制（验收 e：走到 1752 下界被钳；真实
         *      keyPressEvent 键入路径经注入直发，与真实键盘同路） ---- */
        input_dtReset();
        XDateTimeEdit_setCurrentSectionIndex(&de.m_base, 0);
        input_injectKey((XWidget*)&de, XKey_1, 0);
        input_injectKey((XWidget*)&de, XKey_2, 0);
        input_injectKey((XWidget*)&de, XKey_3, 0);
        input_injectKey((XWidget*)&de, XKey_4, 0);
        d = XDateTimeEdit_date(&de.m_base);
        XAPI_EXPECT(XDate_year(&d) == 1752 && XDate_month(&d) == 9 &&
                    XDate_day(&d) == 14,
                    "DateEdit 年段键入 1234 被钳到 1752-09-14（COMPAT_DATE_MIN 下界）");
        XAPI_EXPECT(g_dtSig.userDateChanged == 1 && g_dtSig.dateChanged == 1,
                    "DateEdit 键入钳位提交同样转发 userDateChanged（钳到下界即值变化）");
        XAPI_EXPECT(strcmp(XDateTimeEdit_displayFormat(&de.m_base),
                           "yyyy/M/d") == 0,
                    "DateEdit 键入钳位后格式不变（yyyy/M/d）");

        /* ================================================================
         * 4a-x. 输入链路六缺陷回归（2026-10-01；A 于 2026-10-01 随缺陷⑥
         *  定版改为「壳恢复 WA14+DigitsOnly」，覆盖旧删除口径）：
         *  A=壳 WA14+DigitsOnly 定版（字段直点/守护均弹 Digits 数字盘）、
         *  D=段高亮/光标、E=readOnly 门禁、F=弹层随值同步（无头门禁路径）。
         * ================================================================ */

        /* ---- 缺陷 A 定版（缺陷⑥ 2026-10-01 复盘，覆盖本块旧「壳不置
         *      WA14/守护不弹」口径——该口径属过杀方案，使点字段也不弹
         *      键盘）：壳恢复 WA_InputMethodEnabled+ImhDigitsOnly
         *      （XDateTimeEdit_init 双行）；字段直点经 notifyPress 穿透
         *      归属上溯收敛到壳→xkb_supportedTarget 的 WA14 放行回退
         *      过判→Digits 数字盘。守护 tick 同判据（supportedTarget &&
         *      enabled && WA14 && 总开关），壳获焦即弹；注入同 7.x-5
         *      模式（合成 XTimerEvent 直派）。 ---- */
        XAPI_EXPECT(XWidget_testAttribute(
                        (XWidget*)&de.m_base,
                        XWidgetAttribute_InputMethodEnabled),
                    "缺陷A定版：DateEdit 壳置位 WA_InputMethodEnabled（14）");
        XAPI_EXPECT(XWidget_inputMethodHints((XWidget*)&de.m_base) ==
                        XInputMethodHint_DigitsOnly,
                    "缺陷A定版：DateEdit 壳 ImHints==DigitsOnly"
                    "（缺陷⑥定版 DigitsOnly→Digits 数字盘）");
#if XWIDGET_ON && XKEYBOARD_ON
        {
            XVirtualKeyboard* kbA = XVirtualKeyboard_create(NULL, 0);
            XTimerEvent teA;
            XVirtualKeyboard_setGeometry(kbA, 0, 0, 400, 160);
            XWidget_setFocus((XWidget*)&de.m_base);
            if (kbA->m_guardTimer != XTIMER_INVALID_ID) {
                XMemset(&teA, 0, sizeof(teA));
                XEvent_init(&teA.m_base, XEVENT_TYPE_TIMER);
                teA.timerId = kbA->m_guardTimer;
                XObject_event_base((XObject*)kbA, (XEvent*)&teA);
                /* WA14 放行使壳获焦的守护边沿走 accept→popup（键面随
                 * 壳 hints 切 Digits 12 键布局=字段直点定版布局）。断言
                 * 口径=弹层状态+目标绑定：非悬浮形态键盘挂宿主顶层下
                 * （popup 内 setParent），无头环境宿主（栈上 de）从未
                 * show，effectiveVisible 走父链恒假（XVirtualKeyboard
                 * guardTick @note :1792-1796 同口径承认该无头语义）；
                 * 真实已 show 宿主下 popupVisible 即真（Qt InputPanel
                 * 为独立顶层窗，XGui 内嵌形态以宿主链承载可见性）。 */
                XAPI_EXPECT(kbA->m_popped &&
                            XVirtualKeyboard_textArea(kbA) ==
                                (XWidget*)&de.m_base,
                            "缺陷A定版：壳获焦+守护 tick 弹屏幕键盘"
                            "（WA14 放行回退过判）");
                XAPI_EXPECT(XVirtualKeyboard_mode(kbA) ==
                                XKeyboardMode_Digits,
                            "缺陷A定版：字段壳目标键面布局=Digits（12 键）");
                XVirtualKeyboard_closePopup(kbA);
            }
            XVirtualKeyboard_setParent(kbA, NULL, 0);
            XClassDelete(kbA);
        }
#endif /* XKEYBOARD_ON */

        /* ---- 缺陷 E：readOnly 门禁——setReadOnly(true) 后 Up 步进/
         *      滚轮/数字键入/日历选日均不改值；解除后恢复。 ---- */
        input_dtReset();
        d = XDate_create_date(2020, 3, 4);
        XDateTimeEdit_setDate(&de.m_base, &d);
        XAbstractSpinBox_setReadOnly((XAbstractSpinBox*)&de, true);
        XAPI_EXPECT(XAbstractSpinBox_isReadOnly((XAbstractSpinBox*)&de),
                    "缺陷E：setReadOnly(true) 生效");
        XDateTimeEdit_setCurrentSectionIndex(&de.m_base, 0);
        input_injectKey((XWidget*)&de, XKey_Up, 0);
        d = XDateTimeEdit_date(&de.m_base);
        XAPI_EXPECT(XDate_year(&d) == 2020,
                    "缺陷E：readOnly 后 Up 步进不改值");
        input_injectWheel((XWidget*)&de, 120);
        d = XDateTimeEdit_date(&de.m_base);
        XAPI_EXPECT(XDate_year(&d) == 2020,
                    "缺陷E：readOnly 后滚轮不改值（同 stepBy 路径）");
        input_injectKey((XWidget*)&de, XKey_5, 0);
        d = XDateTimeEdit_date(&de.m_base);
        XAPI_EXPECT(XDate_year(&d) == 2020 && XDate_month(&d) == 3 &&
                    XDate_day(&d) == 4,
                    "缺陷E：readOnly 后数字键入不改值");
        {
            /* 日历选日回写门禁：readOnly 时弹层可开可浏览，选择不落值
             * （xdt_calendarSelectionSlot 直返；对标 Qt calendarPopup
             * readOnly 口径）。 */
            XCalendarWidget* calRo =
                XDateTimeEdit_calendarWidget(&de.m_base);
            XDate other;
            if (calRo) {
                other = XDate_create_date(2021, 6, 15);
                XCalendarWidget_setSelectedDate(calRo, &other);
            }
            d = XDateTimeEdit_date(&de.m_base);
            XAPI_EXPECT(XDate_year(&d) == 2020 && XDate_month(&d) == 3 &&
                        XDate_day(&d) == 4,
                        "缺陷E：readOnly 后日历选日不落值");
        }
        XAbstractSpinBox_setReadOnly((XAbstractSpinBox*)&de, false);
        XDateTimeEdit_setCurrentSectionIndex(&de.m_base, 0);
        input_injectKey((XWidget*)&de, XKey_Up, 0);
        d = XDateTimeEdit_date(&de.m_base);
        XAPI_EXPECT(XDate_year(&d) == 2021,
                    "缺陷E：解除只读后 Up 步进恢复改值（2020→2021）");

        /* ---- 缺陷 D：壳持焦时当前编辑段恒整段高亮（Selected 底色）
         *      +段内键入位可见光标。行编辑经反向焦点代理（LE→壳）判焦
         *      成立=光标绘制门禁；渲染图像当前段区域存在 Highlight 色
         *      像素（无头渲染自检，XWidget_grab 离屏路径）。 ---- */
        {
            XLineEdit* le = XAbstractSpinBox_lineEdit((XAbstractSpinBox*)&de);
            /* 点击定段路径等价注入：setFocus(壳) + setCurrentSectionIndex
             * （真实鼠标点击=XDateTimeEdit_mousePressEvent 的
             * xdt_focusSectionIndex+setFocus 序列；此前 setDate 会经
             * refreshText 清选区——程序性改值不重立段选区属既有口径）。 */
            XDateTimeEdit_setDate(&de.m_base, &d); /* 归位 2021-3-4 渲染。 */
            XWidget_setFocus((XWidget*)&de.m_base);
            XDateTimeEdit_setCurrentSectionIndex(&de.m_base, 0);
            XAPI_EXPECT(XWidget_hasFocus((XWidget*)le),
                        "缺陷D：壳持焦时行编辑经反向焦点代理 hasFocus 成立");
            XAPI_EXPECT(XLineEdit_hasSelectedText(le),
                        "缺陷D：当前编辑段整段反选（高亮底色数据源）");
            XAPI_EXPECT(XLineEdit_selectionStart(le) == 0 &&
                        XLineEdit_selectionLength(le) == 4,
                        "缺陷D：年段选区=[0,4)（yyyy/M/d 首段）");
#if XPALETTE_ON
            {
                XImage* shot = XWidget_grab((XWidget*)le);
                XPalette pal = XWidget_palette((XWidget*)le);
                XColor hc = XPalette_color(&pal,
                                           XPaletteColorGroup_Current,
                                           XPaletteColorRole_Highlight);
                uint32_t highlight = XColor_rgba(&hc);
                int found = 0;
                int x;
                int y;
                if (shot) {
                    for (y = 0; !found && y < XImage_height(shot); ++y) {
                        for (x = 0; x < XImage_width(shot); ++x) {
                            XColor pc = XImage_pixelColor(shot, x, y);
                            if (XColor_rgba(&pc) == highlight) {
                                found = 1;
                                break;
                            }
                        }
                    }
                    XClassDelete(shot);
                }
                XAPI_EXPECT(found,
                            "缺陷D：渲染图像当前段区域存在 Highlight 高亮像素");
            }
#endif /* XPALETTE_ON */
            /* 点击定段等价 API：高亮+光标立即随段切换（选区随动）。 */
            XDateTimeEdit_setCurrentSectionIndex(&de.m_base, 1);
            XAPI_EXPECT(XLineEdit_selectionStart(le) == 5 &&
                        XLineEdit_selectionLength(le) == 1,
                        "缺陷D：定段月段后选区随段切换=[5,6)（M 单宽）");
            XDateTimeEdit_setCurrentSectionIndex(&de.m_base, 2);
            XAPI_EXPECT(XLineEdit_selectionStart(le) == 7 &&
                        XLineEdit_selectionLength(le) == 1,
                        "缺陷D：定段日段后选区随段切换=[7,8)");
        }

        /* ---- 缺陷 F：弹层随值同步钩子的无头门禁路径——弹层可见态误
         *      残留且容器缺席时 setDate 不崩（m_popup 空守卫），日历
         *      缺席零副作用；真实随动由交互脚本 vk2_test.ps1 断言。 ---- */
        de.m_base.m_popupVisible = true;
        d = XDate_create_date(2022, 10, 9);
        XDateTimeEdit_setDate(&de.m_base, &d);
        d = XDateTimeEdit_date(&de.m_base);
        XAPI_EXPECT(XDate_year(&d) == 2022,
                    "缺陷F：弹层同步钩子空弹层守卫路径不崩且值正常落账");
        de.m_base.m_popupVisible = false;

        XClassDeinit(&de);
    }
#endif /* XDATEEDIT_ON */

#if XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON && XTIMEEDIT_ON

    /* ================================================================
     * 4b. XTimeEdit：QTimeEdit 便捷子类（构造口径 + userTimeChanged
     *     全变更转发；对标 Qt 6.8 QTimeEdit→QDateTimeEdit）。
     * ================================================================ */
    {
        XTimeEdit te;
        XDate d;
        XTime t;

        XTimeEdit_init(&te, NULL, 0);
        input_dtConnect(&te.m_base);
        input_teConnect(&te);
        input_dtReset();

        /* ---- 构造默认值（QTimeEdit(QWidget*) 口径）：Qt 6.8 取 locale
         * 短时间格式，本机 C/zh_CN 探针 'HH:mm'，displayedSections=0x18
         * （时|分，2 段）。 ---- */
        XAPI_EXPECT(strcmp(XDateTimeEdit_displayFormat(&te.m_base),
                           "HH:mm") == 0,
                    "TimeEdit 默认格式=HH:mm（Qt 6.8 locale 短时间）");
        XAPI_EXPECT(XDateTimeEdit_displayedSections(&te.m_base) == 0x18 &&
                    XDateTimeEdit_sectionCount(&te.m_base) == 2,
                    "TimeEdit 默认分段掩码=0x18 时|分（parserType=Time 滤掉日期段）");
        XAPI_EXPECT(XDateTimeEdit_currentSection(&te.m_base) ==
                    (int)XDateTimeEditSection_HourSection,
                    "TimeEdit 默认当前分段回正=HourSection（原 Year 段不在格式）");
        t = XDateTimeEdit_time(&te.m_base);
        XAPI_EXPECT(XTime_hour(&t) == 0 && XTime_minute(&t) == 0 &&
                    XTime_second(&t) == 0 && XTime_msec(&t) == 0,
                    "TimeEdit 初始时间=00:00:00.000（QDATETIMEEDIT_TIME_MIN 口径）");
        d = XDateTimeEdit_minimumDate(&te.m_base);
        XAPI_EXPECT(XDate_year(&d) == 2000 && XDate_month(&d) == 1 &&
                    XDate_day(&d) == 1,
                    "TimeEdit 纯时间段收窄：minimumDate=初始值日期 2000-01-01");
        d = XDateTimeEdit_maximumDate(&te.m_base);
        XAPI_EXPECT(XDate_year(&d) == 2000 && XDate_month(&d) == 1 &&
                    XDate_day(&d) == 1,
                    "TimeEdit 纯时间段收窄：maximumDate==minimumDate（同一天）");
        t = XDateTimeEdit_minimumTime(&te.m_base);
        XAPI_EXPECT(XTime_hour(&t) == 0 && XTime_msec(&t) == 0,
                    "TimeEdit minimumTime=00:00:00.000");
        t = XDateTimeEdit_maximumTime(&te.m_base);
        XAPI_EXPECT(XTime_hour(&t) == 23 && XTime_minute(&t) == 59 &&
                    XTime_second(&t) == 59 && XTime_msec(&t) == 999,
                    "TimeEdit maximumTime=23:59:59.999（同一天）");

        /* ---- 程序性 setTime 触发 userTimeChanged（Qt 全变更口径） ---- */
        t = XTime_create_time(8, 30, 15, 0);
        XDateTimeEdit_setTime(&te.m_base, &t);
        t = XDateTimeEdit_time(&te.m_base);
        XAPI_EXPECT(XTime_hour(&t) == 8 && XTime_minute(&t) == 30,
                    "TimeEdit setTime 往返");
        XAPI_EXPECT(g_dtSig.userTimeChanged == 1 && g_dtSig.timeChanged == 1,
                    "TimeEdit 程序性 setTime 触发 userTimeChanged（timeChanged 全变更转发）");
        XAPI_EXPECT(g_dtSig.userDateChanged == 0 && g_dtSig.dateChanged == 0,
                    "TimeEdit 程序性 setTime 不触发 userDateChanged/dateChanged");

        /* ---- 步进同样转发（方向键路径） ---- */
        input_dtReset();
        XDateTimeEdit_setCurrentSectionIndex(&te.m_base, 0);
        input_injectKey((XWidget*)&te, XKey_Up, 0);
        t = XDateTimeEdit_time(&te.m_base);
        XAPI_EXPECT(XTime_hour(&t) == 9,
                    "TimeEdit 时段 Up 步进 +1（08→09）");
        XAPI_EXPECT(g_dtSig.userTimeChanged == 1 && g_dtSig.timeChanged == 1,
                    "TimeEdit 步进改时间部分转发 userTimeChanged");

        /* ---- parserType 段集约束（setDisplayFormat 混段拒绝） ---- */
        XDateTimeEdit_setDisplayFormat(&te.m_base, "yyyy");
        XAPI_EXPECT(strcmp(XDateTimeEdit_displayFormat(&te.m_base),
                           "HH:mm") == 0,
                    "TimeEdit 纯日期格式被拒（parserType=Time，原格式保持 HH:mm）");
        XClassDeinit(&te);
    }
#endif /* XTIMEEDIT_ON */

#if XWIDGET_ON && XCOMBOBOX_ON && XLINEEDIT_ON

    /* ================================================================
     * 5. XComboBox：下拉组合框（对标 Qt 6.8 QComboBox public API）。
     * ================================================================ */
    {
        XComboBox cb;
        static int s_dummyCarrier; /* validator/delegate 不透明承载探针 */

        XComboBox_init(&cb, NULL, 0);
        input_cbConnect(&cb);
        input_cbReset();

        /* ---- 默认值（QComboBox 构造默认 + XGui 载体口径） ---- */
        XAPI_EXPECT(XComboBox_count(&cb) == 0,
                    "ComboBox 默认 0 项");
        XAPI_EXPECT(XComboBox_currentIndex(&cb) == -1,
                    "ComboBox 默认无当前项（currentIndex=-1，Qt 同）");
        XAPI_EXPECT(XComboBox_maxVisibleItems(&cb) == 10,
                    "ComboBox 默认弹层最多 10 项（Qt maxVisibleItems 默认 10）");
        XAPI_EXPECT(XComboBox_insertPolicy(&cb) ==
                    (int)XComboBoxInsertPolicy_InsertAtBottom,
                    "ComboBox 默认底部插入（Qt InsertPolicy 默认 InsertAtBottom）");
        /* 依据（2026-11-12 改断言）：Qt 6.8 缺省 AdjustToContentsOnFirstShow
         * ——qcombobox_p.h:396 缺省成员初始化、qcombobox.cpp:1607 文档
         * "The default value is AdjustToContentsOnFirstShow"；XGui 实现
         * 同口径（XComboBox.c 缺省赋值 AdjustToContentsOnFirstShow），
         * 需要内容驱动的组合框须显式 setSizeAdjustPolicy(AdjustToContents)。 */
        XAPI_EXPECT(XComboBox_sizeAdjustPolicy(&cb) ==
                    (int)XComboBoxSizeAdjustPolicy_AdjustToContentsOnFirstShow,
                    "ComboBox 默认尺寸策略 AdjustToContentsOnFirstShow（Qt 6.8 qcombobox_p.h:396 缺省，文档 qcombobox.cpp:1607 同）");
        XAPI_EXPECT(XComboBox_minimumContentsLength(&cb) == 0,
                    "ComboBox 默认 minimumContentsLength=0（Qt 同）");
        XAPI_EXPECT(XComboBox_hasFrame(&cb),
                    "ComboBox 默认绘制边框（Qt frame 默认 true）");
        XAPI_EXPECT(!XComboBox_duplicatesEnabled(&cb),
                    "ComboBox 默认不允许重复项（Qt duplicatesEnabled 默认 false）");
        XAPI_EXPECT(!XComboBox_isEditable(&cb) &&
                    XComboBox_lineEdit(&cb) == NULL,
                    "ComboBox 默认不可编辑且无内嵌编辑框");
        XAPI_EXPECT(XComboBox_iconSize(&cb) == 16,
                    "ComboBox 默认图标 16px（XGui 方边简化承载；Qt 取决于样式，不按 Qt 断言）");
        XAPI_EXPECT(XComboBox_modelColumn(&cb) == 0,
                    "ComboBox 默认模型列 0（Qt modelColumn 默认 0）");
        {
            int rr = -9;
            int rc = -9;
            XComboBox_rootModelIndex(&cb, &rr, &rc);
            XAPI_EXPECT(rr == 0 && rc == 0,
                        "ComboBox 默认根索引 (0,0)（平铺承载全量根）");
        }
        XAPI_EXPECT(XComboBox_completer(&cb) == NULL &&
                    !XComboBox_isCompleterMode(&cb),
                    "ComboBox 默认无补全器且补全模式关闭");
        XAPI_EXPECT(xapi_cstr(XComboBox_placeholderText_2(&cb))[0] == '\0',
                    "ComboBox 默认占位文本=空串");
        XAPI_EXPECT(XComboBox_maxCount(&cb) == 2147483647,
                    "ComboBox 默认 maxCount=2147483647（Qt INT_MAX 默认）");
        /* [2026-11-22] Qt 构造期装默认 QComboBoxDelegate（qcombobox.cpp:
         * 1764-1768），itemDelegate() 恒非 NULL；X 侧懒建同一缺省委托
         * （XAbstractItemView 内建 defaultDelegate）。 */
        XAPI_EXPECT(XComboBox_validator(&cb) == NULL &&
                    XComboBox_itemDelegate(&cb) != NULL,
                    "ComboBox 默认无校验器/委托非 NULL（Qt 默认委托口径）");

        /* ---- 条目管理：addItem 首项自动置当前（Qt 6.8 对齐 2026-11-03） ---- */
        /* Qt QComboBoxPrivate::rowsInserted（qcombobox.cpp:1146-1153）：
           空 combo 插入首项且无 placeholderText → setCurrentIndex(0)
           并发射对信号。此前 XGui 保持 -1 是记录在案的对齐差异，本批
           按框架层根修翻转为 Qt 口径（占位文本存在时仍不自动选中）。 */
        XComboBox_addItem_2(&cb, "Alpha");
        XComboBox_addItem_2(&cb, "Beta");
        XComboBox_addItem_2(&cb, "Gamma");
        XAPI_EXPECT(XComboBox_count(&cb) == 3,
                    "ComboBox addItem_2 三项 count=3");
        XAPI_EXPECT(XComboBox_currentIndex(&cb) == 0,
                    "ComboBox 空 combo 首插自动置当前项 0（Qt rowsInserted 口径）");
        XAPI_EXPECT(g_cbSig.indexChanged == 1 && g_cbSig.textChangedCount == 1,
                    "ComboBox 首插发射 currentIndex/Text 变化信号各一次（后续插入不再发）");

        /* ---- setCurrentIndex 与信号 ---- */
        /* （首插已置 current=0 并发过一对信号：indexChanged/textChanged
         * 各 1；此处再切 1 是第二次变化 → 计数到 2。） */
        XComboBox_setCurrentIndex(&cb, 1);
        XAPI_EXPECT(XComboBox_currentIndex(&cb) == 1 &&
                    g_cbSig.indexChanged == 2 && g_cbSig.lastIndex == 1,
                    "ComboBox setCurrentIndex(1) 生效并发射 currentIndexChanged(1)");
        XAPI_EXPECT(strcmp(xapi_cstr(XComboBox_currentText_2(&cb)), "Beta") == 0 &&
                    g_cbSig.textChangedCount == 2 &&
                    strcmp(g_cbSig.lastText, "Beta") == 0,
                    "ComboBox 当前文本随之=Beta 并发射 currentTextChanged");
        XComboBox_setCurrentIndex(&cb, 1);
        XAPI_EXPECT(g_cbSig.indexChanged == 2,
                    "ComboBox 同索引 setCurrentIndex 无操作不发射");
        XComboBox_setCurrentIndex(&cb, 99);
        /* Qt 6.8 setCurrentIndex：越界行号给无效模型索引 → currentIndex
         * 置 -1 并发射 currentIndexChanged(-1)/currentTextChanged("")
         * （qcombobox.cpp:2150-2152 + QComboBoxPrivate::setCurrentIndex，
         * 不钳位到末项——旧断言「钳位末项」与 Qt 不符，随本批对齐）。 */
        XAPI_EXPECT(XComboBox_currentIndex(&cb) == -1 &&
                    g_cbSig.lastIndex == -1,
                    "ComboBox 越界索引置无效 -1 并发射（Qt 语义）");

        /* ---- findText/itemText/setItemText ---- */
        XAPI_EXPECT(XComboBox_findText_2(&cb, "Alpha") == 0 &&
                    XComboBox_findText_2(&cb, "Delta") == -1,
                    "ComboBox findText 命中返回索引/未命中 -1（Qt findText）");
        XAPI_EXPECT(strcmp(xapi_cstr(XComboBox_itemText_2(&cb, 2)), "Gamma") == 0,
                    "ComboBox itemText_2 按索引读文本");
        {
            XString* it = XComboBox_itemText(&cb, 1);
            XAPI_EXPECT(it != NULL && strcmp(xapi_u8(it), "Beta") == 0,
                        "ComboBox itemText XString 版本堆拷贝");
            XClassDelete((XClass*)it);
        }
        XAPI_EXPECT(XComboBox_itemText(&cb, 99) == NULL &&
                    xapi_cstr(XComboBox_itemText_2(&cb, -1))[0] == '\0',
                    "ComboBox 越界 itemText 走 NULL/空串缺省");
        XComboBox_setItemText_2(&cb, 0, "Alpha2");
        XAPI_EXPECT(strcmp(xapi_cstr(XComboBox_itemText_2(&cb, 0)), "Alpha2") == 0,
                    "ComboBox setItemText_2 就地改文本");
        XComboBox_setItemText_2(&cb, 0, "Alpha2");
        XAPI_EXPECT(strcmp(xapi_cstr(XComboBox_itemText_2(&cb, 0)), "Alpha2") == 0,
                    "ComboBox 重复 setItemText 相同文本幂等（存储为重赋值，不保证指针稳定）");

        /* ---- 插入位置语义（insertItem 负数插最前/超出追加） ---- */
        XComboBox_insertItem_2(&cb, 0, "Zero");
        XAPI_EXPECT(strcmp(xapi_cstr(XComboBox_itemText_2(&cb, 0)), "Zero") == 0,
                    "ComboBox insertItem(0) 头插");
        XComboBox_insertItem_2(&cb, -5, "Neg");
        XAPI_EXPECT(strcmp(xapi_cstr(XComboBox_itemText_2(&cb, 0)), "Neg") == 0,
                    "ComboBox 负索引插最前（Qt insertItem 语义）");
        XComboBox_insertItem_2(&cb, 999, "Tail");
        XAPI_EXPECT(strcmp(XComboBox_itemText_2(&cb, XComboBox_count(&cb) - 1),
                           "Tail") == 0,
                    "ComboBox 超界索引追加到尾部");
        {
            static const char* const kBatch[] = { "B1", "B2", NULL };
            int before = XComboBox_count(&cb);
            XComboBox_insertItems_2(&cb, 2, kBatch);
            XAPI_EXPECT(XComboBox_count(&cb) == before + 2 &&
                        strcmp(xapi_cstr(XComboBox_itemText_2(&cb, 2)), "B1") == 0,
                        "ComboBox insertItems_2 从索引 2 批量插入");
        }
        {
            static const char* const kBatch[] = { "C1", "C2", NULL };
            int before = XComboBox_count(&cb);
            XComboBox_addItems_2(&cb, kBatch);
            XAPI_EXPECT(XComboBox_count(&cb) == before + 2,
                        "ComboBox addItems_2 批量追加");
        }
        {
            XString* s = XString_create_utf8("S1");
            XComboBox_insertItem(&cb, 2, s);
            XClassDelete((XClass*)s);
            XAPI_EXPECT(strcmp(xapi_cstr(XComboBox_itemText_2(&cb, 2)), "S1") == 0,
                        "ComboBox insertItem(XString) 深拷贝插入");
        }

        /* ---- insertSeparator/removeItem/clear ---- */
        {
            int before = XComboBox_count(&cb);
            XComboBox_insertSeparator(&cb, 1);
            XAPI_EXPECT(XComboBox_count(&cb) == before + 1,
                        "ComboBox insertSeparator 增加一个分隔条目（Qt 同名语义）");
        }
        {
            int before = XComboBox_count(&cb);
            XComboBox_removeItem(&cb, 999);
            XAPI_EXPECT(XComboBox_count(&cb) == before,
                        "ComboBox removeItem 越界无操作");
            XComboBox_removeItem(&cb, 0);
            XAPI_EXPECT(XComboBox_count(&cb) == before - 1,
                        "ComboBox removeItem(0) 移除并左移");
        }
        XComboBox_clear(&cb);
        XAPI_EXPECT(XComboBox_count(&cb) == 0 &&
                    XComboBox_currentIndex(&cb) == -1,
                    "ComboBox clear 清空条目并复位当前项（Qt clear 语义）");

        /* ---- maxCount 钳位（超限丢弃，Qt 语义） ---- */
        XComboBox_setMaxCount(&cb, 4);
        XAPI_EXPECT(XComboBox_maxCount(&cb) == 4,
                    "ComboBox setMaxCount 往返");
        {
            static const char* const kSix[] = { "1", "2", "3", "4", "5", "6",
                                                NULL };
            XComboBox_addItems_2(&cb, kSix);
            XAPI_EXPECT(XComboBox_count(&cb) == 4,
                        "ComboBox 超过 maxCount 的追加被丢弃（Qt maxCount 语义）");
        }
        XComboBox_setMaxCount(&cb, 2147483647);

        /* ---- 项数据/图标/findData/currentData ---- */
        XComboBox_clear(&cb);
        XComboBox_addItem_2(&cb, "A1");
        XComboBox_addItem_2(&cb, "B1");
        XComboBox_setItemData_2(&cb, 0, "d0");
        XAPI_EXPECT(strcmp(xapi_cstr(XComboBox_itemData_2(&cb, 0)), "d0") == 0,
                    "ComboBox setItemData/itemData 字符串往返");
        XComboBox_setCurrentIndex(&cb, 0);
        XAPI_EXPECT(XComboBox_currentData(&cb) != NULL &&
                    strcmp(xapi_u8(XComboBox_currentData(&cb)),
                           "d0") == 0,
                    "ComboBox currentData=currentItem 的数据（Qt currentData）");
        XAPI_EXPECT(XComboBox_findData_2(&cb, "d0") == 0 &&
                    XComboBox_findData_2(&cb, "nope") == -1,
                    "ComboBox findData 按数据查找命中/未命中");
        XComboBox_setItemIcon_2(&cb, 1, "i.png");
        XAPI_EXPECT(strcmp(xapi_cstr(XComboBox_itemIcon_2(&cb, 1)), "i.png") == 0,
                    "ComboBox setItemIcon/itemIcon 路径往返");
        XComboBox_setIconSize(&cb, 24);
        XAPI_EXPECT(XComboBox_iconSize(&cb) == 24,
                    "ComboBox setIconSize 往返");

        /* ---- 策略/开关属性往返 ---- */
        XComboBox_setInsertPolicy(
            &cb, (int)XComboBoxInsertPolicy_InsertAlphabetically);
        XAPI_EXPECT(XComboBox_insertPolicy(&cb) ==
                    (int)XComboBoxInsertPolicy_InsertAlphabetically,
                    "ComboBox setInsertPolicy 往返");
        XComboBox_setInsertPolicy(&cb,
                                  (int)XComboBoxInsertPolicy_InsertAtBottom);
        XComboBox_setSizeAdjustPolicy(
            &cb,
            (int)XComboBoxSizeAdjustPolicy_AdjustToMinimumContentsLengthWithIcon);
        XAPI_EXPECT(XComboBox_sizeAdjustPolicy(&cb) ==
                    (int)XComboBoxSizeAdjustPolicy_AdjustToMinimumContentsLengthWithIcon,
                    "ComboBox setSizeAdjustPolicy 往返");
        XComboBox_setSizeAdjustPolicy(
            &cb, (int)XComboBoxSizeAdjustPolicy_AdjustToContents);
        XComboBox_setMinimumContentsLength(&cb, 8);
        XAPI_EXPECT(XComboBox_minimumContentsLength(&cb) == 8,
                    "ComboBox setMinimumContentsLength 往返");
        XComboBox_setMinimumContentsLength(&cb, 0);
        XComboBox_setDuplicatesEnabled(&cb, true);
        XAPI_EXPECT(XComboBox_duplicatesEnabled(&cb),
                    "ComboBox setDuplicatesEnabled 往返");
        XComboBox_setDuplicatesEnabled(&cb, false);
        XComboBox_setFrame(&cb, false);
        XAPI_EXPECT(!XComboBox_hasFrame(&cb),
                    "ComboBox setFrame(false) 往返");
        XComboBox_setFrame(&cb, true);

        /* ---- 可编辑路径（editText 分叉/currentText/editTextChanged） ---- */
        XComboBox_setEditable(&cb, true);
        XAPI_EXPECT(XComboBox_isEditable(&cb) &&
                    XComboBox_lineEdit(&cb) != NULL,
                    "ComboBox setEditable(true) 创建内嵌编辑框");
        input_cbReset();
        XComboBox_setEditText_2(&cb, "half");
        XAPI_EXPECT(strcmp(xapi_cstr(XComboBox_currentText_2(&cb)), "half") == 0,
                    "ComboBox 可编辑分叉态 currentText=编辑框文本（Qt editable 语义）");
        XAPI_EXPECT(g_cbSig.editChanged == 1 &&
                    strcmp(g_cbSig.lastEdit, "half") == 0,
                    "ComboBox setEditText 发射 editTextChanged");
        XComboBox_clearEditText(&cb);
        XAPI_EXPECT(xapi_cstr(XComboBox_currentText_2(&cb))[0] == '\0',
                    "ComboBox clearEditText 清空分叉文本（分叉态 currentText=空）");
        /* 〔2026-12-11 第五波复核修复订正〕Qt setCurrentText 可编辑态**只**
         * setEditText、不移动当前项（qcombobox.cpp:2157-2166）；旧断言锁
         * 「命中即改 currentIndex」旧行为。 */
        {
            int idxBefore = XComboBox_currentIndex(&cb);
            XComboBox_setCurrentText_2(&cb, "B1");
            XAPI_EXPECT(XComboBox_currentIndex(&cb) == idxBefore &&
                        strcmp(xapi_cstr(XComboBox_currentText_2(&cb)),
                               "B1") == 0,
                        "ComboBox setCurrentText 可编辑态只改编辑文本、不动当前项"
                        "（Qt qcombobox.cpp:2157-2166）");
        }
        {
            XComboBox_setPlaceholderText_2(&cb, "请选择");
            XAPI_EXPECT(strcmp(XComboBox_placeholderText_2(&cb),
                               "请选择") == 0,
                        "ComboBox placeholderText UTF-8 往返");
            {
                XString* ph = XComboBox_placeholderText(&cb);
                XAPI_EXPECT(ph != NULL &&
                            strcmp(xapi_u8(ph), "请选择") == 0,
                            "ComboBox placeholderText XString 版本堆拷贝");
                XClassDelete((XClass*)ph);
            }
            XComboBox_setPlaceholderText_2(&cb, NULL);
            XAPI_EXPECT(xapi_cstr(XComboBox_placeholderText_2(&cb))[0] == '\0',
                        "ComboBox placeholder(NULL) 等价空串");
        }
        XComboBox_setEditable(&cb, false);
        XAPI_EXPECT(!XComboBox_isEditable(&cb) &&
                    XComboBox_lineEdit(&cb) == NULL,
                    "ComboBox setEditable(false) 收起内嵌编辑框（XGui 销毁承载；Qt 保留编辑框——按实现口径断言）");

        /* ---- view/model/validator/delegate 承载族 ---- */
        XAPI_EXPECT(XComboBox_view(&cb) != NULL,
                    "ComboBox view 懒创建非空（对标 QComboBox::view）");
        XAPI_EXPECT(XComboBox_model(&cb) != NULL,
                    "ComboBox model 懒创建非空并随条目同步");
        XComboBox_setValidator(&cb, &s_dummyCarrier);
        XAPI_EXPECT(XComboBox_validator(&cb) == &s_dummyCarrier,
                    "ComboBox validator 不透明指针承载往返（零解引用契约；类型化入口见 setValidator_2）");
        XComboBox_setValidator(&cb, NULL);
        /* [P3-57 2026-11-11] 委托已转发弹层视图（qcombobox.cpp:2014-2019）：
         * view 按 XItemDelegate* 虚表分派，必须用真委托对象（旧断言传
         * &s_dummyCarrier 不透明假指针）。
         * [2026-11-26 改断言] **两级语义不同**（Qt 6.8.3 原文）：
         * - QComboBox::setItemDelegate(NULL) = **拒绝并保留**：
         *   qcombobox.cpp:2006-2013 `if (!delegate) {
         *   qWarning("QComboBox::setItemDelegate: cannot set a 0
         *   delegate"); return; } view()->setItemDelegate(delegate);`
         *   ⇒ 早退，view 上仍是你装的自定义委托；
         * - QAbstractItemView::setItemDelegate(NULL) = **接受并回落默认**：
         *   qabstractitemview.cpp:856-874 无 NULL 早退
         *   （`d->itemDelegate = delegate;` 可为 NULL），getter 再回落
         *   默认委托。
         * 故组合框级 NULL 断言「仍是自定义委托」，视图级清除断言「回落
         * 默认委托（非 NULL、非旧委托）」。旧「combo 级 NULL 回落默认」
         * 口径作废。 */
        {
            XItemDelegate* delegate = XItemDelegate_create();
            XAPI_EXPECT(delegate != NULL,
                        "ComboBox 委托夹具（XItemDelegate_create）");
            if (delegate) {
                XComboBox_setItemDelegate(&cb, delegate);
                XAPI_EXPECT(XComboBox_itemDelegate(&cb) == (void*)delegate,
                            "ComboBox setItemDelegate 转发弹层视图并往返");
                XComboBox_setItemDelegate(&cb, NULL);
                XAPI_EXPECT(XComboBox_itemDelegate(&cb) == (void*)delegate,
                            "ComboBox setItemDelegate(NULL) 被拒、保留自定义委托（Qt qcombobox.cpp:2006-2013）");
                XAbstractItemView_setItemDelegate(
                    (XAbstractItemView*)XComboBox_view(&cb), NULL);
                XAPI_EXPECT(XComboBox_itemDelegate(&cb) != NULL &&
                            XComboBox_itemDelegate(&cb) != (void*)delegate,
                            "ComboBox 视图级清除后仍回落默认委托（非 NULL；Qt qabstractitemview.cpp:856-874）");
                XClassDelete((XClass*)delegate);
            }
        }
        XComboBox_setRootModelIndex(&cb, 0, 0);
        XComboBox_setModelColumn(&cb, 0);
        XAPI_EXPECT(XComboBox_modelColumn(&cb) == 0,
                    "ComboBox setModelColumn(0) 往返");
        {
            /* 非可编辑：公开单参 API 回当前项文本（与本轮 setCurrentText
             * 语义改正一致——当前项不一定是 "B1"，按实际 currentText 比对）。 */
            const char* cur = xapi_cstr(XComboBox_currentText_2(&cb));
            XString* im = XComboBox_inputMethodQuery(&cb, 0);
            XAPI_EXPECT(im != NULL &&
                        strcmp(xapi_u8(im), cur) == 0,
                        "ComboBox inputMethodQuery 非可编辑返回当前项文本");
            XClassDelete((XClass*)im);
        }

        /* ---- 补全模式开关 ---- */
        XComboBox_setCompleterMode(&cb, true);
        XAPI_EXPECT(XComboBox_isCompleterMode(&cb),
                    "ComboBox setCompleterMode(true) 往返（内建前缀补全过滤）");
        XComboBox_setCompleter(&cb, NULL);
        XAPI_EXPECT(XComboBox_completer(&cb) == NULL,
                    "ComboBox setCompleter(NULL) 仅解除指针");
        XComboBox_setCompleterMode(&cb, false);
        XAPI_EXPECT(!XComboBox_isCompleterMode(&cb),
                    "ComboBox setCompleterMode(false) 关闭");

        /* ---- 弹出状态与信号（showPopup/hidePopup） ---- */
        input_cbReset();
        XComboBox_showPopup_base(&cb);
        XAPI_EXPECT(XComboBox_popupVisible(&cb) && g_cbSig.popupShown == 1,
                    "ComboBox showPopup 置可见并发射 popupShown");
        XComboBox_hidePopup_base(&cb);
        XAPI_EXPECT(!XComboBox_popupVisible(&cb) && g_cbSig.popupHidden == 1,
                    "ComboBox hidePopup 收起并发射 popupHidden");

        XClassDeinit(&cb);
    }
#endif /* XWIDGET_ON && XCOMBOBOX_ON && XLINEEDIT_ON */

#if XWIDGET_ON && XCOMBOBOX_ON && XFONTCOMBOBOX_ON

    /* ================================================================
     * 6. XFontComboBox：字体族下拉（对标 Qt 6.8 QFontComboBox）。
     * ================================================================ */
    {
        XFontComboBox fcb;
        XFont font;
        XFont gotFont;
        XString* sample;

        XFontComboBox_init(&fcb, NULL, 0);
        input_fcbReset();

        /* ---- 默认值 ---- */
        XAPI_EXPECT(XFontComboBox_fontFilters(&fcb) ==
                    (int)XFontComboBoxFilter_AllFonts,
                    "FontComboBox 默认过滤器 AllFonts（Qt 同）");
        XAPI_EXPECT(XFontComboBox_writingSystem(&fcb) ==
                    (int)XFontComboBoxWritingSystem_Any,
                    "FontComboBox 默认书写系统 Any（Qt::Any 同值）");
        XAPI_EXPECT(XComboBox_count((XComboBox*)&fcb) >= 1,
                    "FontComboBox 构造后条目非空（字体数据库或回退族表）");
        XAPI_EXPECT(XComboBox_currentIndex((XComboBox*)&fcb) == 0,
                    "FontComboBox 构造后置首项为当前（populate 收尾）");
        XAPI_EXPECT(strcmp(xapi_cstr(XFontComboBox_currentFamily(&fcb)), "") != 0,
                    "FontComboBox currentFamily 非空（当前条目族名，对标 currentFont().family()）");

        /* ---- 过滤器/书写系统往返与非法值 ----
         * Qt 6.8 QFontComboBox::setFontFilters 会 updateModel 重建族列表
         * （当前索引回 0）；此后凡依赖条目数/索引的断言都在重建后的
         * 列表上重新取基准（下面显式 addItem 的 "XApiTestFamily" 不受
         * 过滤重建影响）。 ---- */
        XFontComboBox_setFontFilters(
            &fcb, (int)XFontComboBoxFilter_MonospacedFonts |
                  (int)XFontComboBoxFilter_ScalableFonts);
        XAPI_EXPECT(XFontComboBox_fontFilters(&fcb) ==
                    ((int)XFontComboBoxFilter_MonospacedFonts |
                     (int)XFontComboBoxFilter_ScalableFonts),
                    "FontComboBox setFontFilters 位组合往返");
        XFontComboBox_setFontFilters(&fcb, (int)XFontComboBoxFilter_AllFonts);
        XFontComboBox_setWritingSystem(
            &fcb, (int)XFontComboBoxWritingSystem_SimplifiedChinese);
        XAPI_EXPECT(XFontComboBox_writingSystem(&fcb) ==
                    (int)XFontComboBoxWritingSystem_SimplifiedChinese,
                    "FontComboBox setWritingSystem(25) 往返（Qt::WritingSystem 同值）");
        /* [2026-11-22] WritingSystem 枚举已扩到 Qt 6.8 全集（qfontdatabase.h:
         * 22-63）：7 原被当非法值，现为 Syriac；非法值改用越界 -1 与
         * WritingSystemsCount(34) 哨兵。 */
        XFontComboBox_setWritingSystem(&fcb, 7);
        XAPI_EXPECT(XFontComboBox_writingSystem(&fcb) == 7,
                    "FontComboBox setWritingSystem(7)=Syriac 合法往返（Qt 全枚举）");
        XFontComboBox_setWritingSystem(
            &fcb, (int)XFontComboBoxWritingSystem_SimplifiedChinese);
        XFontComboBox_setWritingSystem(&fcb, -1);
        XAPI_EXPECT(XFontComboBox_writingSystem(&fcb) ==
                    (int)XFontComboBoxWritingSystem_SimplifiedChinese,
                    "FontComboBox 非法书写系统(-1) 忽略保持原值（值域校验）");
        XFontComboBox_setWritingSystem(
            &fcb, (int)XFontComboBoxWritingSystem_WritingSystemsCount);
        XAPI_EXPECT(XFontComboBox_writingSystem(&fcb) ==
                    (int)XFontComboBoxWritingSystem_SimplifiedChinese,
                    "FontComboBox WritingSystemsCount 哨兵不可设置（保持原值）");
        XFontComboBox_setWritingSystem(&fcb,
                                       (int)XFontComboBoxWritingSystem_Any);

        /* ---- 族名选中与 currentFontChanged 信号 ---- */
        XObject_connect(
            (XObject*)&fcb,
            (size_t)XFontComboBox_currentFontChanged_signal(NULL, NULL),
            (XObject*)&fcb, input_fcbFontChangedSlot, XConnectionType_Direct);
        input_fcbReset();
        /* 〔2026-12-11 订正〕setCurrentFamily 现按 Qt updateModel 的
         * QFontInfo 解析族判据选条目（qfontcombobox.cpp:305-347）：
         * 手工 addItem 的假族名不被字体库解析 ⇒ 落到首项；旧断言锁的是
         * 「请求族原文参与比对」旧行为。改为从**已填充的真实族列表**取
         * 一个与当前不同的族。 */
        {
            int i;
            int pick = -1;
            const char* cur = XFontComboBox_currentFamily(&fcb);
            char target[256];
            target[0] = '\0';
            for (i = 0; i < XComboBox_count((XComboBox*)&fcb); ++i) {
                const char* fam =
                    xapi_cstr(XComboBox_itemText_2((XComboBox*)&fcb, i));
                if (fam && fam[0] && strcmp(fam, cur ? cur : "") != 0) {
                    pick = i;
                    snprintf(target, sizeof(target), "%s", fam);
                    break;
                }
            }
            XAPI_EXPECT(pick >= 0,
                        "FontComboBox 真实族列表至少两项（族切换前提）");
            if (pick >= 0) {
                XFontComboBox_setCurrentFamily(&fcb, target);
                XAPI_EXPECT(strcmp(XFontComboBox_currentFamily(&fcb),
                                   target) == 0,
                            "FontComboBox setCurrentFamily 命中条目置当前");
                XAPI_EXPECT(g_fcbFontChanged == 1 &&
                            strcmp(g_fcbLastFamily, target) == 0,
                            "FontComboBox 族名选中发射 currentFontChanged"
                            "且载荷为族名");
                XAPI_EXPECT(strcmp(XFontComboBox_currentFamily(&fcb),
                                   target) == 0,
                            "FontComboBox currentFamily=族名（对标 "
                            "currentFont().family()；P2-51 宏别名 deleted，"
                            "Qt 名 currentFont 已归还 XFont 值版）");
            }
        }
        /* Qt 6.8 的 QFontInfo 会把未知族名解析成缺省族（本机探针
         * QFontInfo(QFont("NoSuchFamily#")).family()=="思源黑体"）；本库
         * 无字体解析器，XFontComboBox_setCurrentFamily 以控件字体族近似
         * 回落（见 XFontComboBox.c ③）。⇒ 断言「currentFamily 必是列表
         * 内真实族名且不等于未知串」，不锁死具体回落族（随字体环境
         * 变化）；若回落族不在列表内则保持原族（同样是列表内真实族名）。 */
        XFontComboBox_setCurrentFamily(&fcb, "NoSuchFamily#");
        {
            const char* cur = XFontComboBox_currentFamily(&fcb);
            XAPI_EXPECT(cur && cur[0] &&
                        strcmp(cur, "NoSuchFamily#") != 0 &&
                        XComboBox_findText_2((XComboBox*)&fcb, cur) >= 0,
                        "FontComboBox 未命中族名解析为列表内真实族名");
        }
        {
            /* NULL 早退：当前族保持进入本调用前的值（未知族解析可能已
             * 把当前族换成列表内缺省族，不能写死 XApiTestFamily）。 */
            const char* before = XFontComboBox_currentFamily(&fcb);
            XFontComboBox_setCurrentFamily(&fcb, NULL);
            XAPI_EXPECT(strcmp(XFontComboBox_currentFamily(&fcb),
                               before) == 0,
                        "FontComboBox setCurrentFamily(NULL) 忽略（当前族不变）");
        }
        /* setCurrentFont 转发 setCurrentFamily：目标取当前真实族（同族
         * 幂等，族名保持）。 */
        {
            const char* cur = XFontComboBox_currentFamily(&fcb);
            char target[256];
            snprintf(target, sizeof(target), "%s", cur ? cur : "");
            if (target[0]) {
                XFontComboBox_setCurrentFont(&fcb, target);
                XAPI_EXPECT(strcmp(XFontComboBox_currentFamily(&fcb),
                                   target) == 0,
                            "FontComboBox setCurrentFont 转发 setCurrentFamily");
            } else {
                XAPI_EXPECT(false,
                            "FontComboBox setCurrentFont 转发前提（当前族非空）");
            }
        }
        XObject_disconnect(
            (XObject*)&fcb,
            (size_t)XFontComboBox_currentFontChanged_signal(NULL, NULL),
            (XObject*)&fcb, input_fcbFontChangedSlot);

        /* ---- 逐族显示字体（setDisplayFont/displayFont；P1-36/37 Qt 名
         * 主入口，P2-52/53 无族名单值版已删） ---- */
        XFont_init_ex(&font, "XApiSerif", 12, -1, false);
        XFontComboBox_setDisplayFont(&fcb, "XApiSerif", &font);
        XAPI_EXPECT(XFontComboBox_displayFont(&fcb, "XApiSerif", &gotFont),
                    "FontComboBox displayFont(逐族) 返回 true（已登记族）");
        XAPI_EXPECT(strcmp(xapi_cstr(XFont_family(&gotFont)), "XApiSerif") == 0,
                    "FontComboBox setDisplayFont/displayFont 深拷贝往返（逐族）");
        XClassDeinit((XClass*)&gotFont);
        XClassDeinit((XClass*)&font);

        /* ---- 样例文本（未设空串/自定义/移除） ----
         * [2026-11-22 改断言] Qt 的 sampleTextForFont/System 未设置时返回
         * QHash::value 的缺省值（空串，qfontcombobox.cpp:595-599/571-575），
         * 旧「回退族名」口径作废；UTF-8 借用入口对未设归一为 ""。 */
        sample = XFontComboBox_sampleTextForFont(&fcb, "XApiTestFamily");
        XAPI_EXPECT(sample != NULL && strcmp(xapi_u8(sample), "") == 0,
                    "FontComboBox 未采样时 sampleTextForFont 返回空串（Qt QHash 缺省）");
        XClassDelete((XClass*)sample);
        XAPI_EXPECT(strcmp(xapi_cstr(XFontComboBox_sampleTextForFont_2(
                                &fcb, "XApiTestFamily")), "") == 0,
                    "FontComboBox 未采样时 sampleTextForFont_2 返回空串");
        XFontComboBox_setSampleTextForFont(&fcb, "XApiTestFamily",
                                           "ABC xyz");
        sample = XFontComboBox_sampleTextForFont(&fcb, "XApiTestFamily");
        XAPI_EXPECT(sample != NULL &&
                    strcmp(xapi_u8(sample), "ABC xyz") == 0,
                    "FontComboBox 自定义族样例文本往返");
        XClassDelete((XClass*)sample);
        XFontComboBox_setSampleTextForFont(&fcb, "XApiTestFamily", NULL);
        XAPI_EXPECT(strcmp(xapi_cstr(XFontComboBox_sampleTextForFont_2(
                                &fcb, "XApiTestFamily")), "") == 0,
                    "FontComboBox sample=NULL 移除自定义回空串");
        XAPI_EXPECT(XFontComboBox_sampleTextForFont(&fcb, NULL) == NULL,
                    "FontComboBox sampleTextForFont(NULL 族名) 返回 NULL");
        XAPI_EXPECT(strcmp(xapi_cstr(XFontComboBox_sampleTextForSystem_2(
                                &fcb,
                                (int)XFontComboBoxWritingSystem_Latin)), "") == 0,
                    "FontComboBox 合法书写系统未采样返回空串（Qt QHash 缺省）");
        XAPI_EXPECT(XFontComboBox_sampleTextForSystem(&fcb, -1) == NULL,
                    "FontComboBox 非法书写系统样例查询返回 NULL");

        XClassDeinit(&fcb);
    }
#endif /* XWIDGET_ON && XCOMBOBOX_ON && XFONTCOMBOBOX_ON */

#if XWIDGET_ON && XKEYBOARD_ON
#if XKEYBOARD_IME_ON
#include "XPinyinEngine.h"
#include "XPinyinTable.h"
#endif
#if XKEYBOARD_IME_PHRASE_ON
#include "XPinyinPhrase.h"
#endif
#endif

#if XWIDGET_ON && XKEYBOARD_ON
    /* ================================================================
     * 7. XVirtualKeyboard：屏幕虚拟键盘（对标 LVGL 9.2.2 lv_keyboard public
     *    API）。无头语义：本段控件堆上构造、从不 show 常驻（popup 仅
     *    显式验证几何与可见位后立即 closePopup 复原）。
     *    差异注释：LVGL 大写为独立布局（无 shift 锁存）；autoPopup 为
     *    XGui 扩展（LVGL 无自身显隐逻辑），默认值按头文件 @note 口径
     *    断言；渲染/气泡绘制不做断言（视觉边界）。
     * ================================================================ */
    {
        XVirtualKeyboard* kb = XVirtualKeyboard_create(NULL, 0);

        /* ---- 默认值（LVGL 构造默认 + XGui 扩展口径） ---- */
        XAPI_EXPECT(kb != NULL && XVirtualKeyboard_mode(kb) ==
                        XKeyboardMode_TextLower,
                    "Keyboard 默认模式=TextLower（LVGL 构造默认小写）");
        XAPI_EXPECT(!XVirtualKeyboard_popovers(kb),
                    "Keyboard 默认关气泡（LVGL popovers 默认 0）");
        XAPI_EXPECT(XVirtualKeyboard_autoPopup(kb),
                    "Keyboard 默认开自动弹出（XGui 扩展，头文件口径）");
        /* [断言口径修正 2026-11-05] 构造默认款型=PinyinFull（搜狗全键，
         * XKeyboardLayoutKind 默认；款型主表接管 TextLower 模式布局），
         * 旧「LVGL 逐键 40 键」断言口径随款型层落地翻转；LVGL 表语义由
         * setMap/User 槽位断言承载（下方 setMap(User1) 段）。 */
        XAPI_EXPECT(XVirtualKeyboard_buttonCount(kb) == 35,
                    "Keyboard 小写布局 35 键（PinyinFull 款型 4 行主表）");
        XAPI_EXPECT(XVirtualKeyboard_textArea(kb) == NULL,
                    "Keyboard 默认未绑定目标（对标 get_textarea NULL）");
        XAPI_EXPECT(XVirtualKeyboard_selectedButton(kb) == XKEYBOARD_BUTTON_NONE,
                    "Keyboard 默认无选中按钮（对标 BUTTON_NONE）");
        XAPI_EXPECT(strcmp(xapi_cstr(XVirtualKeyboard_buttonText(kb, 0)),
                           "q") == 0,
                    "Keyboard 按钮 0 为 q（PinyinFull 行 1 首键）");
        XAPI_EXPECT(XVirtualKeyboard_buttonText(kb, XKEYBOARD_MAX_BUTTONS) == NULL,
                    "Keyboard 越界 buttonText 返回 NULL");

        /* ---- setMode 切换（LVGL set_mode 语义：布局随模式重建） ---- */
        XVirtualKeyboard_setMode(kb, XKeyboardMode_Number);
        XAPI_EXPECT(XVirtualKeyboard_mode(kb) == XKeyboardMode_Number &&
                        XVirtualKeyboard_buttonCount(kb) == 17,
                    "Keyboard 数字布局 17 键（4+4+4+5，对标 KB.c:166-177）");
        XVirtualKeyboard_setMode(kb, XKeyboardMode_TextUpper);
        XAPI_EXPECT(XVirtualKeyboard_buttonCount(kb) == 35 &&
                        strcmp(xapi_cstr(XVirtualKeyboard_buttonText(kb, 1)),
                               "W") == 0,
                    "Keyboard 大写布局键 1 为 W（PinyinFull 大写键帽表，"
                    "独立布局非锁存）");
        XVirtualKeyboard_setMode(kb, XKeyboardMode_TextLower);
        XAPI_EXPECT(XVirtualKeyboard_mode(kb) == XKeyboardMode_TextLower,
                    "Keyboard setMode 回小写生效");

        /* ---- setMap 槽位替换（借用指针；接入其它布局的唯一途径） ---- */
        {
            static const char* const mapApi[] = { "x", "\n", "y", NULL };
            static const XKeyboardButtonCtrl ctrlApi[] = { 1, 2 };
            XVirtualKeyboard_setMap(kb, XKeyboardMode_User1, mapApi, ctrlApi);
            XVirtualKeyboard_setMode(kb, XKeyboardMode_User1);
            XAPI_EXPECT(XVirtualKeyboard_buttonCount(kb) == 2 &&
                            XVirtualKeyboard_buttonText(kb, 0) == mapApi[0] &&
                            (int)XVirtualKeyboard_buttonCtrl(kb, 1) == 2,
                        "Keyboard setMap 槽位替换且借用指针/控制字往返");
            XVirtualKeyboard_setMode(kb, XKeyboardMode_TextLower);
        }

        /* ---- setPopovers：生效控制字剥离/恢复 ---- */
        {
            XKeyboardButtonCtrl ctrl1;
            XVirtualKeyboard_setPopovers(kb, true);
            XAPI_EXPECT(XVirtualKeyboard_popovers(kb),
                        "Keyboard setPopovers(true) 生效");
            XVirtualKeyboard_setPopovers(kb, false);
            ctrl1 = XVirtualKeyboard_buttonCtrl(kb, 1);
            XAPI_EXPECT(((int)ctrl1 & (int)XKEYBOARD_CTRL_POPOVER) == 0,
                        "Keyboard popovers=0 生效表剥 POPOVER 位");
        }

#if XKEYBOARD_IME_ON && XVIRTUALKEYBOARD_ON
        /* ---- 拼音 IME 公共 API 契约（XKEYBOARD_IME_ON 门控；栈上状
         *     态机 + 表契约 + 开关往返，无头运行口径。面板 IME API 已
         *     随框架化挂 XVIRTUALKEYBOARD_ON 门控——XVirtualKeyboard.h 现状，
         *     框架未开时本段整体编译出）。IME 段收尾即关闭，不影响
         *     后续小写布局断言。 ---- */
        {
            XPinyinEngine imeSmoke;
            const XPinyinTableEntry* niBegin = NULL;
            uint16_t niCount = 0;

            XAPI_EXPECT(XPinyinTable_syllableCount() == 412 &&
                            XPinyinTable_entryCount() == 2017,
                        "ImeTable 音节 408/条目 1989（表头 @details 口径）");
            XAPI_EXPECT(XPinyinTable_rankLimit() ==
                            (XKEYBOARD_IME_RANK_LIMIT > 0
                                 ? (uint16_t)XKEYBOARD_IME_RANK_LIMIT
                                 : 0),
                        "ImeTable rankLimit 回环（默认 0=全量）");
            XAPI_EXPECT(XPinyinTable_hasSyllablePrefix("") &&
                            XPinyinTable_hasSyllablePrefix("zhu") &&
                            !XPinyinTable_hasSyllablePrefix("zz") &&
                            !XPinyinTable_hasSyllablePrefix(NULL),
                        "ImeTable hasSyllablePrefix 契约");
            XAPI_EXPECT(XPinyinTable_find("ni", &niBegin, &niCount) &&
                            niCount == 5 &&
                            strcmp((const char*)niBegin[0].m_utf8,
                                   "\xE4\xBD\xA0") == 0,
                        "ImeTable find(ni) 5 条且首字你");

            XPinyinEngine_init(&imeSmoke);
            XAPI_EXPECT(XPinyinEngine_isChinese(&imeSmoke) &&
                            XPinyinEngine_pageSize(&imeSmoke) == 9,
                        "Ime 状态机 init 默认中文态/页容量 9");
            XAPI_EXPECT(XPinyinEngine_feedLetter(&imeSmoke, 'n') ==
                                XPinyinEngineFeed_Consumed &&
                            XPinyinEngine_feedLetter(&imeSmoke, 'i') ==
                                XPinyinEngineFeed_Consumed &&
                            XPinyinEngine_isComposing(&imeSmoke),
                        "Ime feed n/i 进组串");
            XAPI_EXPECT(XPinyinEngine_feedCommitFirst(&imeSmoke) ==
                                XPinyinEngineFeed_Committed &&
                            strcmp(XPinyinEngine_commitString(&imeSmoke),
                                   "\xE4\xBD\xA0") == 0 &&
                            !XPinyinEngine_isComposing(&imeSmoke),
                        "Ime feed→commit 冒烟（空格上屏首候选）");

#if XKEYBOARD_IME_PHRASE_ON
            /* ---- 词组 API 契约（XKEYBOARD_IME_PHRASE_ON 门控；资
             *     产断言全部 isReady() 守卫双分支——缺资产象限断言回
             *     退行为并跳过规模锁。口径：3143 是运行期文件资产
             *     （V3 默认=Library/VirtualKeyboard/phrases_zh.bin，由同
             *     名 txt 经 Tools/VirtualKeyboard/ime_phrases_compile.py 编译，随
             *     特性入库，测试前置；加载器按 magic 自动识别格式），
             *     与编译进二进制的 412/2017 静态表不同类，不作类比仅
             *     作资产锁。 ---- */
            XPinyinPhrase_load(); /* 幂等；负结果粘滞。 */
            if (XPinyinPhrase_isReady()) {
                uint16_t niId = 0;
                uint16_t haoId = 0;
                const XPinyinPhraseEntry* pb = NULL;
                uint16_t pn = 0;
                XAPI_EXPECT(XPinyinPhrase_count() == 3143,
                            "ImePhrase 资产规模锁 3143 条（文件资产口径）");
                XAPI_EXPECT(XPinyinTable_syllableIdOf("ni", &niId) &&
                                XPinyinTable_syllableIdOf("hao",
                                                               &haoId) &&
                                niId != haoId,
                            "ImeTable syllableIdOf 导出契约（ni/hao）");
                {
                    uint16_t key[2];
                    key[0] = niId;
                    key[1] = haoId;
                    XAPI_EXPECT(XPinyinPhrase_find(key, 2, &pb,
                                                        &pn) &&
                                    pn >= 1 &&
                                    strcmp(pb[0].m_utf8,
                                           "\xE4\xBD\xA0\xE5\xA5\xBD") ==
                                        0 &&
                                    pb[0].m_rank == 1,
                                "ImePhrase find(ni hao) 命中首条你好 "
                                "rank=1（零拷贝区间）");
                }
                XAPI_EXPECT(!XPinyinPhrase_find(&niId, 1, &pb, &pn),
                            "ImePhrase 单音节键恒 miss（词组键 2..4）");
                XPinyinEngine_init(&imeSmoke);
                XAPI_EXPECT(XPinyinEngine_feedLetter(&imeSmoke, 'n') ==
                                    XPinyinEngineFeed_Consumed &&
                                XPinyinEngine_feedLetter(&imeSmoke, 'i') ==
                                    XPinyinEngineFeed_Consumed &&
                                XPinyinEngine_feedLetter(&imeSmoke, 'h') ==
                                    XPinyinEngineFeed_Consumed &&
                                XPinyinEngine_feedLetter(&imeSmoke, 'a') ==
                                    XPinyinEngineFeed_Consumed &&
                                XPinyinEngine_feedLetter(&imeSmoke, 'o') ==
                                    XPinyinEngineFeed_Consumed &&
                                strcmp(XPinyinEngine_composingText(&imeSmoke),
                                       "nihao") == 0,
                            "Ime INV2 组串 nihao（跨音节，V1 同点 hao）");
                XAPI_EXPECT(XPinyinEngine_candidateCount(&imeSmoke) == 11 &&
                                strcmp(XPinyinEngine_candidateAt(&imeSmoke,
                                                                0),
                                       "\xE4\xBD\xA0\xE5\xA5\xBD") == 0,
                            "Ime nihao 混排 11 条且首候选=你好（词组前）");
            } else {
                /* 缺资产象限：断言回退行为（INV2 组串 + 词组 miss 纯
                 * 单字），规模锁跳过不红。 */
                const XPinyinTableEntry* bn = NULL;
                const XPinyinTableEntry* bh = NULL;
                uint16_t cn = 0;
                uint16_t ch = 0;
                XPinyinTable_find("ni", &bn, &cn);
                XPinyinTable_find("hao", &bh, &ch);
                XPinyinEngine_init(&imeSmoke);
                XPinyinEngine_feedLetter(&imeSmoke, 'n');
                XPinyinEngine_feedLetter(&imeSmoke, 'i');
                XPinyinEngine_feedLetter(&imeSmoke, 'h');
                XPinyinEngine_feedLetter(&imeSmoke, 'a');
                XPinyinEngine_feedLetter(&imeSmoke, 'o');
                XAPI_EXPECT(strcmp(XPinyinEngine_composingText(&imeSmoke),
                                   "nihao") == 0 &&
                                bn != NULL &&
                                XPinyinEngine_candidateCount(&imeSmoke) ==
                                    (int32_t)(cn + ch) &&
                                strcmp(XPinyinEngine_candidateAt(&imeSmoke,
                                                                0),
                                       (const char*)bn[0].m_utf8) == 0,
                            "ImePhrase 缺资产回退：nihao 纯单字回退序首字你");
            }
#endif /* XKEYBOARD_IME_PHRASE_ON */

            XAPI_EXPECT(XVirtualKeyboard_setImeEnabled(kb, true) &&
                            XVirtualKeyboard_imeEnabled(kb) &&
                            XVirtualKeyboard_imeChinese(kb) &&
                            XVirtualKeyboard_mode(kb) == XKeyboardMode_User1,
                        "Keyboard setImeEnabled(true) 往返（默认中文态/User1）");
            XAPI_EXPECT(XVirtualKeyboard_buttonCount(kb) == 44,
                        "Keyboard 拼音布局 44 键");
            XAPI_EXPECT(XVirtualKeyboard_setImeChinese(kb, false) &&
                            !XVirtualKeyboard_imeChinese(kb) &&
                            XVirtualKeyboard_setImeChinese(kb, true) &&
                            XVirtualKeyboard_imeChinese(kb),
                        "Keyboard setImeChinese 中英往返");
            XAPI_EXPECT(XVirtualKeyboard_setImeEnabled(kb, false) &&
                            !XVirtualKeyboard_imeEnabled(kb) &&
                            !XVirtualKeyboard_imeChinese(kb),
                        "Keyboard setImeEnabled(false) 关闭复位");
        }
#endif /* XKEYBOARD_IME_ON && XVIRTUALKEYBOARD_ON */

#if XLINEEDIT_ON
        /* ---- 绑定 XLineEdit：handleButton 合成按键写入 text/光标。
         *     键盘本体在本子段末尾随删除次序收尾（popup 曾把它挂为 le
         *     子控件，先删键盘再删编辑框）。 ---- */
        {
            XLineEdit* le = XLineEdit_create(NULL, 0);
            uint32_t bi;
            int qIdx = -1;
            int bsIdx = -1;
            int leftIdx = -1;
            XWidget_setGeometry((XWidget*)le, 0, 0, 240, 30);
            XVirtualKeyboard_setTextArea(kb, (XWidget*)le);
            XAPI_EXPECT(XVirtualKeyboard_textArea(kb) == (XWidget*)le,
                        "Keyboard setTextArea 绑定往返");
            for (bi = 0; bi < XVirtualKeyboard_buttonCount(kb); ++bi) {
                const char* t = XVirtualKeyboard_buttonText(kb, bi);
                if (!t) continue;
                if (qIdx < 0 && strcmp(t, "q") == 0) qIdx = (int)bi;
                if (bsIdx < 0 &&
                    strcmp(t, XKEYBOARD_LBL_BACKSPACE) == 0)
                    bsIdx = (int)bi;
                if (leftIdx < 0 && strcmp(t, XKEYBOARD_LBL_LEFT) == 0)
                    leftIdx = (int)bi;
            }
            /* 逐键 q w（handleButton 可复用入口 → 合成 XKeyEvent 写入）。 */
            XVirtualKeyboard_handleButton(kb, (uint32_t)qIdx);
            {
                int wIdx = -1;
                for (bi = 0; bi < XVirtualKeyboard_buttonCount(kb); ++bi) {
                    const char* t = XVirtualKeyboard_buttonText(kb, bi);
                    if (t && strcmp(t, "w") == 0) { wIdx = (int)bi; break; }
                }
                XVirtualKeyboard_handleButton(kb, (uint32_t)wIdx);
            }
            XAPI_EXPECT(strcmp(XLineEdit_text(le), "qw") == 0,
                        "Keyboard 点键 q w 写入编辑框 text");
            XAPI_EXPECT(XLineEdit_cursorPosition(le) == 2,
                        "Keyboard 写入后光标随动到 2");
            XVirtualKeyboard_handleButton(kb, (uint32_t)leftIdx);
            XAPI_EXPECT(XLineEdit_cursorPosition(le) == 1,
                        "Keyboard <- 键光标左移到 1");
            XVirtualKeyboard_handleButton(kb, (uint32_t)bsIdx);
            XAPI_EXPECT(strcmp(XLineEdit_text(le), "w") == 0,
                        "Keyboard 退格键删除光标前字符");
            XAPI_EXPECT(XLineEdit_cursorPosition(le) == 0,
                        "Keyboard 退格后光标位 0");

            /* ---- popup/closePopup 几何与 popupVisible（无头可调） ---- */
            XVirtualKeyboard_popup(kb, (XWidget*)le);
            XAPI_EXPECT(XVirtualKeyboard_popupVisible(kb),
                        "Keyboard popup 后 popupVisible");
            XAPI_EXPECT(XVirtualKeyboard_width(kb) ==
                            XWidget_width((XWidget*)le),
                        "Keyboard 弹层宽==宿主宽");
            XAPI_EXPECT(XVirtualKeyboard_y(kb) ==
                            XWidget_height((XWidget*)le) -
                                XVirtualKeyboard_height(kb),
                        "Keyboard 弹层贴宿主底部（y==hostH-kbH）");
            XVirtualKeyboard_closePopup(kb);
            XAPI_EXPECT(!XVirtualKeyboard_popupVisible(kb),
                        "Keyboard closePopup 后不可见");

            /* 先删键盘（popup 曾把它挂为 le 子控件）再删编辑框。 */
            XClassDelete(kb);
            XClassDelete(le);
        }
#else
        /* 无编辑控件适配：核心 API 段收尾即释放。 */
        XClassDelete(kb);
#endif /* XLINEEDIT_ON */
    }

#if XVIRTUALKEYBOARD_ON
    /* ================================================================
     * 7.x 输入族自标注回归锁（设计 behaviorMatrix【自标注三件】+
     *     testPlan apitest·E；XVIRTUALKEYBOARD_ON 门控——自标注随
     *     Src 侧同批落地：XLineEdit setEchoMode→hints/ImEnabled 查
     *     询修正、XSpinBox 内嵌框 DigitsOnly、XDateTimeEdit 壳
     *     DigitsOnly（缺陷⑥ 2026-10-01 定版，覆盖旧 PreferNumbers
     *     口径）、编辑控件 init 置 WA14；框架宏注册后激活，
     *     未注册时整段编译出，既有 §7 保持原样）。
     *     【门禁对齐点】WA14 守护断言依赖 dismissFix 后的守护判据
     *     （supportedTarget && testAttribute(14)）；守护 tick 经合
     *     成 XTimerEvent 直派（与真实定时器事件同 vtable 路径）。
     *     ================================================================ */
    {
        /* ---- 7.x-1 XSpinBox：内嵌 lineEdit 自标注 DigitsOnly
         *     （qspinbox.cpp:39-43 口径，设计 behaviorMatrix；相等
         *     锁——内嵌框为控件私有，用户无入口叠加自定义位）。 ---- */
#if XSPINBOX_ON && XABSTRACTSPINBOX_ON
        {
            XSpinBox spin;
            XSpinBox_init(&spin, NULL, 0);
            XAPI_EXPECT((XWidget_inputMethodHints(
                             (XWidget*)XSpinBox_lineEdit(&spin)) &
                         XInputMethodHint_DigitsOnly) ==
                            XInputMethodHint_DigitsOnly,
                        "SpinBox 内嵌 lineEdit 自标注 DigitsOnly"
                        "（qspinbox 口径，守护按数字盘弹出）");
            XClassDeinit(&spin);
        }
#endif /* XSPINBOX_ON && XABSTRACTSPINBOX_ON */

        /* ---- 7.x-2 XDateTimeEdit：壳自标注 DigitsOnly（缺陷⑥
         *     2026-10-01 定版 DigitsOnly→Digits，覆盖旧「PreferNumbers
         *     软提示」口径——Qt 原版 qdatetimeedit.cpp:2570
         *     setInputMethodHints(ImhPreferNumbers) 的 Number 布局在壳
         *     目标下「+/.」为死键/污键，改定 DigitsOnly→12 键 Digits
         *     布局全键有效；WA14 为 XGui 侧壳自标（opt-in 口径）。 ---- */
#if XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON
        {
            XDateTimeEdit dt;
            XDateTimeEdit_init(&dt, NULL, 0);
            XAPI_EXPECT((XWidget_inputMethodHints((XWidget*)&dt) &
                         XInputMethodHint_DigitsOnly) ==
                            XInputMethodHint_DigitsOnly,
                        "DateTimeEdit 壳自标注 DigitsOnly"
                        "（缺陷⑥定版，守护/直点均按 Digits 弹出）");
            XClassDeinit(&dt);
        }
#endif /* XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON */

        /* ---- 7.x-3 XLineEdit setEchoMode→hints 自标注
         *     （qlineedit.cpp:546-559 规则）：Password/NoEcho→
         *     ImhHiddenText、非 Normal→NoAutoUppercase|
         *     NoPredictiveText|SensitiveData，按位 setFlag 保留用
         *     户位；回 Normal 剥除自标位。 ---- */
        {
            XLineEdit* le = XLineEdit_create(NULL, 0);
            const XInputMethodHints kEchoBits =
                (XInputMethodHints)(XInputMethodHint_HiddenText |
                                    XInputMethodHint_SensitiveData |
                                    XInputMethodHint_NoAutoUppercase |
                                    XInputMethodHint_NoPredictiveText);
            /* 用户自定义位先行：回 Normal 后必须原样保留。 */
            XWidget_setInputMethodHints((XWidget*)le,
                                        XInputMethodHint_PreferUppercase);
            XAPI_EXPECT((XWidget_inputMethodHints((XWidget*)le) &
                         kEchoBits) == 0,
                        "Normal 回显无自标 hints 位（前置干净态）");
            XLineEdit_setEchoMode(le, XLineEditEchoMode_Password);
            XAPI_EXPECT((XWidget_inputMethodHints((XWidget*)le) &
                         kEchoBits) == kEchoBits,
                        "setEchoMode(Password)→HiddenText|SensitiveData|"
                        "NoAutoUppercase|NoPredictiveText 全置位");
            XAPI_EXPECT((XWidget_inputMethodHints((XWidget*)le) &
                         XInputMethodHint_PreferUppercase) !=
                            0,
                        "Password 自标注保留用户已设 hints 位"
                        "（按位 setFlag 不清用户位）");
            XLineEdit_setEchoMode(le, XLineEditEchoMode_Normal);
            XAPI_EXPECT((XWidget_inputMethodHints((XWidget*)le) &
                         kEchoBits) == 0,
                        "回 Normal 剥除全部自标位");
            XAPI_EXPECT((XWidget_inputMethodHints((XWidget*)le) &
                         XInputMethodHint_PreferUppercase) !=
                            0,
                        "回 Normal 用户位保留");
            XLineEdit_setEchoMode(le, XLineEditEchoMode_NoEcho);
            XAPI_EXPECT((XWidget_inputMethodHints((XWidget*)le) &
                             (XInputMethodHints)(XInputMethodHint_HiddenText |
                                                 XInputMethodHint_SensitiveData |
                                                 XInputMethodHint_NoAutoUppercase |
                                                 XInputMethodHint_NoPredictiveText)) ==
                                (XInputMethodHints)(XInputMethodHint_HiddenText |
                                                    XInputMethodHint_SensitiveData |
                                                    XInputMethodHint_NoAutoUppercase |
                                                    XInputMethodHint_NoPredictiveText),
                        "setEchoMode(NoEcho) 同规则自标（HiddenText 等"
                        "四位置位）");
            XLineEdit_setEchoMode(le, XLineEditEchoMode_Normal);
            XWidget_setInputMethodHints((XWidget*)le, (XInputMethodHints)0);

#if XINPUTMETHOD_ON
            /* ---- 7.x-4 ImEnabled 查询==isEnabled&&!readOnly 矩阵
             *     （修正原硬编码 true，XLineEdit.c:1374-1377 既有缺
             *     陷；经 XInputMethod_defaultQueryHandler 查询桥，
             *     与 XLineEdit.c:1370-1373 既有 ImHints 回填同链）。 */
            {
                XVariant* v = XInputMethod_defaultQueryHandler(
                    (XObject*)le, XInputMethodQuery_ImEnabled, NULL, NULL);
                XAPI_EXPECT(v != NULL && XVariant_toBool(v),
                            "ImEnabled 查询：enabled+可编辑==true");
                if (v) XClassDelete((XClass*)v);
                XLineEdit_setEnabled(le, false);
                v = XInputMethod_defaultQueryHandler(
                    (XObject*)le, XInputMethodQuery_ImEnabled, NULL, NULL);
                XAPI_EXPECT(v != NULL && !XVariant_toBool(v),
                            "ImEnabled 查询：disabled==false");
                if (v) XClassDelete((XClass*)v);
                XLineEdit_setEnabled(le, true);
                XLineEdit_setReadOnly(le, true);
                v = XInputMethod_defaultQueryHandler(
                    (XObject*)le, XInputMethodQuery_ImEnabled, NULL, NULL);
                XAPI_EXPECT(v != NULL && !XVariant_toBool(v),
                            "ImEnabled 查询：readOnly==false");
                if (v) XClassDelete((XClass*)v);
                XLineEdit_setReadOnly(le, false);
                v = XInputMethod_defaultQueryHandler(
                    (XObject*)le, XInputMethodQuery_ImEnabled, NULL, NULL);
                XAPI_EXPECT(v != NULL && XVariant_toBool(v),
                            "ImEnabled 查询：恢复可编辑==true");
                if (v) XClassDelete((XClass*)v);

                /* ImHints 查询桥往返（既有链保持）：控件位 → Int32
                 * 载荷原值。 */
                XWidget_setInputMethodHints((XWidget*)le,
                                            XInputMethodHint_DigitsOnly);
                v = XInputMethod_defaultQueryHandler(
                    (XObject*)le, XInputMethodQuery_ImHints, NULL, NULL);
                XAPI_EXPECT(v != NULL && (XInputMethodHints)
                                    XVariant_toInt32(v) ==
                                XInputMethodHint_DigitsOnly,
                            "ImHints 查询桥往返：控件位原值 Int32 承载");
                if (v) XClassDelete((XClass*)v);
                XWidget_setInputMethodHints((XWidget*)le,
                                            (XInputMethodHints)0);
            }
#endif /* XINPUTMETHOD_ON */
            XClassDelete(le);
        }

#if XINPUTMETHOD_ON
        /* ---- 7.x-5 WA_InputMethodEnabled opt-out：编辑控件 init 置
         *     位（E 契约）；置掉后守护 tick 不弹（接受判据=
         *     supportedTarget && testAttribute(14)，Qt qwidget.cpp
         *     :9057-9065 兜底口径；popup 直呼不受抑制故先收层再验
         *     守护臂）。 ---- */
        {
            XVirtualKeyboard* kbOpt = XVirtualKeyboard_create(NULL, 0);
            XLineEdit* leOpt = XLineEdit_create(NULL, 0);
            XTimerEvent te;
            XVirtualKeyboard_setGeometry(kbOpt, 0, 0, 400, 160);
            XAPI_EXPECT(XWidget_testAttribute(
                            (XWidget*)leOpt,
                            XWidgetAttribute_InputMethodEnabled),
                        "编辑控件 init 置位 WA_InputMethodEnabled（14）");
            XWidget_setFocus((XWidget*)leOpt);
            XVirtualKeyboard_popup(kbOpt, (XWidget*)leOpt);
            XAPI_EXPECT(XVirtualKeyboard_popupVisible(kbOpt),
                        "前置：popup 直呼弹出（不受 WA14 抑制）");
            XVirtualKeyboard_closePopup(kbOpt);
            XWidget_setAttribute((XWidget*)leOpt,
                                 XWidgetAttribute_InputMethodEnabled, false);
            XWidget_setFocus((XWidget*)leOpt);
            if (kbOpt->m_guardTimer != XTIMER_INVALID_ID) {
                XMemset(&te, 0, sizeof(te));
                XEvent_init(&te.m_base, XEVENT_TYPE_TIMER);
                te.timerId = kbOpt->m_guardTimer;
                XObject_event_base((XObject*)kbOpt, (XEvent*)&te);
            }
            XAPI_EXPECT(!XVirtualKeyboard_popupVisible(kbOpt) && !kbOpt->m_popped,
                        "setAttribute(InputMethodEnabled,false) 后守护"
                        "不弹（opt-out）");
            XVirtualKeyboard_closePopup(kbOpt);
            XVirtualKeyboard_setParent(kbOpt, NULL, 0);
            XClassDelete(leOpt);
            XClassDelete(kbOpt);
        }
#endif /* XINPUTMETHOD_ON */
    }
#endif /* XVIRTUALKEYBOARD_ON */
#endif /* XWIDGET_ON && XKEYBOARD_ON */


    /* ================================================================
     * 滑块族（sliders 批次新增）：XAbstractSlider / XSlider / XDial /
     * XScrollBar / XProgressBar —— 对标 Qt 6.8.3 同名控件行为。
     * ================================================================ */
#if XWIDGET_ON && XABSTRACTSLIDER_ON
    {
        XAbstractSlider as;
        int steps;

        XAbstractSlider_init(&as, NULL, 0);

        /* ---- 缺省值（qabstractslider.cpp:235-238 构造默认） ---- */
        XAPI_EXPECT(XAbstractSlider_minimum(&as) == 0 &&
                    XAbstractSlider_maximum(&as) == 99 &&
                    XAbstractSlider_singleStep(&as) == 1 &&
                    XAbstractSlider_pageStep(&as) == 10 &&
                    XAbstractSlider_value(&as) == 0,
                    "AbstractSlider 缺省 0..99/single 1/page 10/value 0"
                    "（QAbstractSlider 构造默认）");
        XAPI_EXPECT(XAbstractSlider_orientation(&as) ==
                    (int)XGuiOrientation_Horizontal,
                    "AbstractSlider 缺省水平（Qt 默认 Horizontal）");

        /* ---- 滚轮步进：Qt 一格滚轮 = wheelScrollLines(缺省 3) 个单步
         *      （qabstractslider.cpp:686-697 scrollByDelta；此前框架
         *       120 角度=1 步） ---- */
        XAbstractSlider_setRange(&as, 0, 100);
        XAbstractSlider_setValue(&as, 50);
        input_sliderInjectWheel((XWidget*)&as, 120, 0);
        XAPI_EXPECT(XAbstractSlider_value(&as) == 53,
                    "AbstractSlider 一格滚轮(120)=3 个单步（wheelScrollLines"
                    " 缺省 3，Qt 同口径）");
        input_sliderInjectWheel((XWidget*)&as, -120, 0);
        XAPI_EXPECT(XAbstractSlider_value(&as) == 50,
                    "AbstractSlider 反向一格滚轮回到原值（方向反转清零累积）");

        /* 单次滚动不超过一页（qBound 到 ±pageStep）。 */
        input_sliderInjectWheel((XWidget*)&as, 1200, 0);
        XAPI_EXPECT(XAbstractSlider_value(&as) == 60,
                    "AbstractSlider 滚轮累计步数被 qBound 到一页(10)");

        /* Ctrl/Shift 整页滚动（scrollByDelta 的修饰键分支）。 */
        XAbstractSlider_setValue(&as, 50);
        input_sliderInjectWheel((XWidget*)&as, 120,
                                XKeyboardModifier_ControlModifier);
        XAPI_EXPECT(XAbstractSlider_value(&as) == 60,
                    "AbstractSlider Ctrl+滚轮按整页滚动(+pageStep=10)");

        /* invertedControls 翻转滚轮方向。 */
        XAbstractSlider_setInvertedControls(&as, true);
        input_sliderInjectWheel((XWidget*)&as, 120, 0);
        XAPI_EXPECT(XAbstractSlider_value(&as) == 57,
                    "AbstractSlider invertedControls=true 时滚轮方向翻转");

        /* ---- bound 收敛点（QAbstractSliderPrivate::bound）：基类钳位 -- */
        steps = XAbstractSlider_bound_base(&as, 999);
        XAPI_EXPECT(steps == XAbstractSlider_maximum(&as),
                    "AbstractSlider bound 基类缺省=钳位到 maximum（对标"
                    " QAbstractSliderPrivate::bound）");

        /* 水平滚轮方向：Qt scrollByDelta 对水平轴取负（实测水平滑块
         * x=+120 使 value 减小 3）。 */
        XAbstractSlider_setInvertedControls(&as, false);
        XAbstractSlider_setValue(&as, 50);
        input_sliderInjectWheelXY((XWidget*)&as, 120, 0, 0);
        XAPI_EXPECT(XAbstractSlider_value(&as) == 47,
                    "AbstractSlider 水平滚轮(x=+120)使值减小（Qt "
                    "scrollByDelta 水平轴取负，同为 3 步）");

        /* ---- setOrientation（qabstractslider.cpp:264-277） ---- */
        XAbstractSlider_setOrientation(&as,
                                       XGuiOrientation_Vertical);
        XAPI_EXPECT(XAbstractSlider_orientation(&as) ==
                    (int)XGuiOrientation_Vertical,
                    "AbstractSlider setOrientation(Vertical) 往返");
        /* [apitest input 泄漏根修] 栈块退出前必须 XClassDeinit：XWidget_init
         * 分配的 m_accessible/m_icon 与 XObject 信号表须经虚派发归还（C 无
         * 析构语义，同文件 asb 块 :3617 纪律）；漏配即 ASan Direct/Indirect
         * leak。m_was_deleted 由 VXObject_deinit 置位，删掉 deinit 即红。 */
        XClassDeinit(&as);
        XAPI_EXPECT(((XObject*)&as)->m_was_deleted,
                    "AbstractSlider 栈块退出前已 XClassDeinit（泄漏回归锁）");
    }
#endif /* XWIDGET_ON && XABSTRACTSLIDER_ON */

#if XWIDGET_ON && XABSTRACTSLIDER_ON && XDIAL_ON
    {
        XDial dial;
        int ns;

        XDial_init(&dial, NULL, 0);
        XWidget_setGeometry((XWidget*)&dial, 0, 0, 200, 200);
        XDial_setRange(&dial, 0, 100);

        /* ---- notchSize 量纲=范围单位且为 singleStep 的非零倍数
         *      （qdial.cpp:346-363）——Qt 换算：r=100 →
         *      l=round(100*5*pi/6)=262 → 按 pageStep 比例收缩
         *      round(262*10/100)=26 → 单步弧长 26*1/10=2 →
         *      l=round(3.7/2)=2 → 返回 singleStep*l=2 ---- */
        ns = XDial_notchSize(&dial);
        XAPI_EXPECT(ns == 2,
                    "Dial notchSize=刻度间隔值(200px 盘/0..100/page 10/"
                    "target 3.7 → 2)，非刻度数（Qt qdial.cpp:346-363）");
        XAPI_EXPECT(ns % XDial_singleStep(&dial) == 0 && ns > 0,
                    "Dial notchSize 恒为 singleStep 的非零倍数（Qt 约束）");

        /* singleStep=3 时 Qt 换算得 3（round(3.7/7)=1 → 3*1）。 */
        XDial_setSingleStep(&dial, 3);
        XAPI_EXPECT(XDial_notchSize(&dial) == 3,
                    "Dial notchSize 随 singleStep 变化（3→3，Qt 同口径）");
        XDial_setSingleStep(&dial, 1);

        /* 非 0 起点的量程下 notchSize 与最大值无关（Qt 语义）。 */
        XDial_setRange(&dial, 100, 300);
        XAPI_EXPECT(XDial_notchSize(&dial) != 200,
                    "Dial notchSize 不等于 maximum（此前按刻度数量语义，"
                    "非 0 起点量程下全错位）");

        /* ---- setNotchTarget 不校验取值（qdial.cpp:355-359） ---- */
        XDial_setNotchTarget(&dial, 0.0);
        XAPI_EXPECT(XDial_notchTarget(&dial) == 0.0,
                    "Dial setNotchTarget(0) 原样接受（Qt 无范围校验，"
                    "此前直接 return 读回旧值）");
        XDial_setNotchTarget(&dial, -1.0);
        XAPI_EXPECT(XDial_notchTarget(&dial) == -1.0,
                    "Dial setNotchTarget(负值) 原样接受（Qt 同）");
        XDial_setNotchTarget(&dial, 3.7);

        /* ---- wrapping 回绕走 bound 虚槽（QDialPrivate::bound
         *      qdial.cpp:47-63）：setValue / setSliderPosition /
         *      triggerAction 全链路自动环绕 ---- */
        XDial_setWrapping(&dial, true);
        XDial_setRange(&dial, 0, 10);
        XAbstractSlider_setSingleStep((XAbstractSlider*)&dial, 1);
        XAbstractSlider_setPageStep((XAbstractSlider*)&dial, 2);
        XAbstractSlider_setValue((XAbstractSlider*)&dial, 11);
        XAPI_EXPECT(XAbstractSlider_value((const XAbstractSlider*)&dial) == 1,
                    "Dial wrapping=true 时 setValue(11) 在 0..10 上回绕到 1"
                    "（bound 虚槽，Qt 同）");
        XAbstractSlider_setValue((XAbstractSlider*)&dial, 10);
        XAbstractSlider_triggerAction((XAbstractSlider*)&dial,
            XAbstractSliderSliderAction_SingleStepAdd);
        XAPI_EXPECT(XAbstractSlider_value((const XAbstractSlider*)&dial) == 1,
                    "Dial wrapping=true 时 triggerAction 单步越界回绕"
                    "（此前仅 stepBy 一条路径回绕）");
        XAbstractSlider_setSliderPosition((XAbstractSlider*)&dial, 12);
        XAPI_EXPECT(XAbstractSlider_value((const XAbstractSlider*)&dial) == 2,
                    "Dial wrapping=true 时 setSliderPosition 越界回绕"
                    "（Qt bound 覆写覆盖全链路）");
        XAbstractSlider_triggerAction((XAbstractSlider*)&dial,
            XAbstractSliderSliderAction_PageStepAdd);
        XAPI_EXPECT(XAbstractSlider_value((const XAbstractSlider*)&dial) == 4,
                    "Dial wrapping=true 时翻页动作越界回绕（2+2=4）");

        /* wrapping=false 回到纯钳位。 */
        XDial_setWrapping(&dial, false);
        XAbstractSlider_setValue((XAbstractSlider*)&dial, 999);
        XAPI_EXPECT(XAbstractSlider_value((const XAbstractSlider*)&dial) == 10,
                    "Dial wrapping=false 时越界值钳位到 maximum（基类 bound）");
        /* [apitest input 泄漏根修] 同 as 块：栈块退出前配对 deinit。 */
        XClassDeinit(&dial);
        XAPI_EXPECT(((XObject*)&dial)->m_was_deleted,
                    "Dial 栈块退出前已 XClassDeinit（泄漏回归锁）");
    }
#endif /* XWIDGET_ON && XABSTRACTSLIDER_ON && XDIAL_ON */

#if XWIDGET_ON && XABSTRACTSLIDER_ON && XSCROLLBAR_ON
    {
        XScrollBar sb;

        XScrollBar_init(&sb, NULL, 0);

        /* ---- invertedControls 缺省 true（qscrollbar.cpp:345
         *      "since the scrollbar is inverted by default"） ---- */
        XAPI_EXPECT(XAbstractSlider_invertedControls(
                        (const XAbstractSlider*)&sb),
                    "ScrollBar 缺省 invertedControls=true（Qt 同，"
                    "此前继承基类 false）");

        /* ---- 两端步进按钮：缺省随样式 SH_ScrollBar_Transient 反相
         *      （qscrollbar.cpp:353 `showButtons = !transient`；XCommonStyle/
         *      Fusion 该 hint 均为 0 ⇒ 缺省画 Sub/AddLine 按钮）。 -------- */
        XAPI_EXPECT(XScrollBar_showButtons(&sb),
                    "ScrollBar 缺省显示两端按钮（SH_ScrollBar_Transient=0）");
        XScrollBar_setShowButtons(&sb, true);
        XAPI_EXPECT(XScrollBar_showButtons(&sb),
                    "ScrollBar setShowButtons(true) 往返（公开 API，"
                    "此前未在头文件声明、外部不可触达）");

        /* ---- 滚轮方向：invertedControls=true 时一格滚轮使值减小
         *      3 个单步（QScrollBar + scrollByDelta 双重翻转） ---- */
        XAbstractSlider_setRange((XAbstractSlider*)&sb, 0, 100);
        XAbstractSlider_setValue((XAbstractSlider*)&sb, 50);
        input_sliderInjectWheel((XWidget*)&sb, 120, 0);
        XAPI_EXPECT(XAbstractSlider_value((const XAbstractSlider*)&sb) == 47,
                    "ScrollBar 一格滚轮(120)=3 单步且方向为减小"
                    "（invertedControls 缺省 true，Qt 同）");
        /* [apitest input 泄漏根修] 同 as 块：栈块退出前配对 deinit（归还
         * m_accessible/m_icon/m_sssStyleCache 与信号表）。 */
        XClassDeinit(&sb);
        XAPI_EXPECT(((XObject*)&sb)->m_was_deleted &&
                    ((XWidget*)&sb)->m_sssStyleCache == NULL,
                    "ScrollBar 栈块退出前已 XClassDeinit（泄漏回归锁）");
    }
#endif /* XWIDGET_ON && XABSTRACTSLIDER_ON && XSCROLLBAR_ON */

#if XWIDGET_ON && XPROGRESSBAR_ON
    {
        XProgressBar pb;
        char text[64];

        XProgressBar_init(&pb, NULL, 0);
        input_pbConnect(&pb);

        /* ---- 缺省值（Qt 6.8 QProgressBarPrivate 构造 value(-1) 哨兵） ---- */
        XAPI_EXPECT(XProgressBar_minimum(&pb) == 0 &&
                    XProgressBar_maximum(&pb) == 100 &&
                    XProgressBar_value(&pb) == -1,
                    "ProgressBar 缺省 0..100/value -1（Qt 构造默认）");

        /* ---- %m = 总步数 maximum-minimum（qprogressbar.cpp:436-440）
         *      ——非 0 起点量程下 Qt 显示 200、此前框架显示 100 ---- */
        XProgressBar_setRange(&pb, 0, 200);
        XProgressBar_setValue(&pb, 150);
        XProgressBar_setFormat(&pb, "%v of %m");
        XProgressBar_text(&pb, text, (int)sizeof(text));
        XAPI_EXPECT(strcmp(text, "150 of 200") == 0,
                    "ProgressBar %m=总步数(max-min=200)，此前填 maximum=100");
        XProgressBar_resetFormat(&pb);
        XProgressBar_setRange(&pb, 0, 100);
        XProgressBar_setValue(&pb, 50);
        XProgressBar_text(&pb, text, (int)sizeof(text));
        XAPI_EXPECT(strcmp(text, "50%") == 0,
                    "ProgressBar 默认格式 %p% 在 value=50/0..100 下为 50%");
        /* %p 截断取整（qprogressbar.cpp:443 的 double 除法 + 取整）。 */
        XProgressBar_setRange(&pb, 0, 3);
        XProgressBar_setValue(&pb, 2);
        XProgressBar_text(&pb, text, (int)sizeof(text));
        XAPI_EXPECT(strcmp(text, "66%") == 0,
                    "ProgressBar %p 截断取整（0..3 取 2 → 66%，Qt 同；"
                    "此前四舍五入给 67%）");
        /* max==min 单步量程 → 100%（qprogressbar.cpp:441-444）。 */
        XProgressBar_setRange(&pb, 5, 5);
        XProgressBar_setValue(&pb, 5);
        XProgressBar_text(&pb, text, (int)sizeof(text));
        XAPI_EXPECT(strcmp(text, "100%") == 0,
                    "ProgressBar 单步量程(max==min)文本为 100%（Qt 同，"
                    "避免除零）");

        /* ---- reset：置 minimum-1 且不发 valueChanged
         *      （qprogressbar.cpp:225-232；此前钳到 minimum）。
         *      [夹具修正 2026-11-05] 上段单步量程遗留 (5,5)，先恢复
         *      (0,100)——哨兵=min-1 断言以 min=0 为前提。 ---- */
        XProgressBar_setRange(&pb, 0, 100);
        input_pbReset();
        XProgressBar_reset(&pb);
        XProgressBar_text(&pb, text, (int)sizeof(text));
        XAPI_EXPECT(XProgressBar_value(&pb) == -1 &&
                    XProgressBar_value(&pb) < XProgressBar_minimum(&pb),
                    "ProgressBar reset 后 value=minimum-1=-1（Qt 复位哨兵，"
                    "此前为 minimum=0 无法区分初始态）");
        XAPI_EXPECT(text[0] == '\0',
                    "ProgressBar 复位态 text() 为空串（Qt "
                    "qprogressbar.cpp:429-434）");
        XAPI_EXPECT(g_pbSig.valueChanged == 0,
                    "ProgressBar reset 不发 valueChanged（Qt 同）");

        /* ---- setRange 越界处置：走 reset() 而非钳位+多发一次信号
         *      （qprogressbar.cpp:320-331） ---- */
        XProgressBar_setRange(&pb, 0, 100); /* [夹具修正 2026-11-05] 同上，
                                                收缩断言前提=值 50 在旧范围外 */
        XProgressBar_setValue(&pb, 50);
        input_pbReset();
        XProgressBar_setRange(&pb, 0, 20);   /* 当前 50 落到新范围外 */
        XProgressBar_text(&pb, text, (int)sizeof(text));
        XAPI_EXPECT(XProgressBar_value(&pb) == -1 && text[0] == '\0',
                    "ProgressBar setRange 收缩致值越界 → 进入复位态"
                    "（Qt reset()，此前钳到新下限显示 0%）");
        XAPI_EXPECT(g_pbSig.valueChanged == 0,
                    "ProgressBar setRange 收缩不发 valueChanged（Qt 同）");

        /* 范围内收缩只重绘、值不变。 */
        input_pbReset();
        XProgressBar_setValue(&pb, 10);
        input_pbReset();
        XProgressBar_setRange(&pb, 0, 50);
        XAPI_EXPECT(XProgressBar_value(&pb) == 10 &&
                    g_pbSig.valueChanged == 0,
                    "ProgressBar setRange 值仍在新范围内 → 仅重绘"
                    "（Qt update() 分支）");

        /* min>max 时 maximum 收敛为 min（qMax 语义）。 */
        XProgressBar_setRange(&pb, 50, 10);
        XAPI_EXPECT(XProgressBar_minimum(&pb) == 50 &&
                    XProgressBar_maximum(&pb) == 50,
                    "ProgressBar setRange min>max 时 maximum 收敛为 min"
                    "（Qt qMax）");

        /* ---- 不确定进度（busy）模式 setRange(0,0)
         *      （qprogressbar.cpp:283-288 / 429-431） ---- */
        XProgressBar_setRange(&pb, 0, 0);
        XProgressBar_text(&pb, text, (int)sizeof(text));
        XAPI_EXPECT(text[0] == '\0',
                    "ProgressBar busy 模式 setRange(0,0) 下 text() 为空串");
        XProgressBar_setValue(&pb, 42);
        XAPI_EXPECT(XProgressBar_value(&pb) == 42,
                    "ProgressBar busy 模式 setValue 不钳位、接受任意值"
                    "（Qt 同；此前锁死为 0）");
        /* [apitest input 泄漏根修] 同 as 块：栈块退出前配对 deinit——
         * VXProgressBar_deinit 先删 m_format（init 已分配、此处非空）再链
         * XWidget/XObject 归还 signalSlot/m_accessible/m_icon。 */
        XClassDeinit(&pb);
        XAPI_EXPECT(((XObject*)&pb)->m_was_deleted && pb.m_format == NULL,
                    "ProgressBar 栈块退出前已 XClassDeinit（泄漏回归锁）");
    }
#endif /* XWIDGET_ON && XPROGRESSBAR_ON */

#if XWIDGET_ON && XABSTRACTSPINBOX_ON
    {
        XAbstractSpinBox asb;

        XAbstractSpinBox_init(&asb, NULL, 0);
        /* [焦点代理登记 2026-10-14] init 内部经 spinbox_createDefaultLineEdit
         * 注册 focusProxy 条目（owner=本栈对象）——栈对象退出前必须
         * XClassDeinit 摘条目，否则注册表残留悬空栈地址，后续任意
         * setFocus 遍历注册表即 stack-use-after-return（ASan 实证）。 */

        /* ---- setFrame 在基类 setter 内即重绘（对标 Qt setFrame） ---- */
        XAbstractSpinBox_setFrame(&asb, false);
        XAPI_EXPECT(!XAbstractSpinBox_hasFrame(&asb),
                    "AbstractSpinBox setFrame(false) 经基类往返（重绘已移入"
                    "基类 setter，对标 QAbstractSpinBox::setFrame 的 repaint；"
                    "无头口径只断言状态，XSpinBox 转发层逗号宏随之简化）");

        /* ---- stepEnabled 基类缺省 StepNone：与 Qt 实测一致
         *      （Qt 6.8.3 实测裸 QAbstractSpinBox 子类 stepEnabled 恒 0，
         *       含 readOnly/wrapping；Qt 的位组合依赖私有 QVariant
         *       value/minimum/maximum/type，基类无此概念） ---- */
        XAPI_EXPECT(XAbstractSpinBox_stepEnabled_base(&asb) ==
                    (int)XAbstractSpinBoxStepEnabledFlag_StepNone,
                    "AbstractSpinBox stepEnabled 基类缺省 StepNone"
                    "（Qt 6.8.3 实测同值）");
        XClassDeinit(&asb);
    }
#endif /* XWIDGET_ON && XABSTRACTSPINBOX_ON */

#if !XWIDGET_ON
/* 输入族整体裁剪时的非空翻译单元哨兵。 */
typedef int xgui_demo_apitest_input_disabled_sentinel;
#endif /* !XWIDGET_ON */

    return failures;
}
