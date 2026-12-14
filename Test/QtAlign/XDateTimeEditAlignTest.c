/**
 * @file       XDateTimeEditAlignTest.c
 * @brief      XDateTimeEdit × Qt 6.8 QDateTimeEdit 对齐契约测试。
 * @details    对齐依据：/opt/Qt/6.8.3/gcc_64/include/QtWidgets/
 *             qdatetimeedit.h 与 Qt 6.8 源码
 *             src/widgets/widgets/qdatetimeedit.cpp；关键行为用本机
 *             Qt 6.8.0（系统 Qt，offscreen）探针实测：
 *             - 分段枚举数值：Year=0x400/Month=0x200/Day=0x100/
 *               Hour=0x10/Minute=0x8/Second=0x4（与 Qt 逐值一致）；
 *               sectionAt(0..) 按显示格式顺序映射，越界 NoSection；
 *             - sectionText 按记号位宽渲染（"yyyy-MM-dd HH:mm:ss" 实测
 *               Y=2024/M=03/d=05/H=14/m=25/s=36），未出现的分段为空串；
 *             - setCurrentSection 对「不在格式中的分段」不动作
 *               （qdatetimeedit.cpp:717-721；实测 MSec 不在默认格式时
 *               仍停在 Year）；
 *             - stepBy 按当前分段增减（实测月段 +1、年段 -1）；
 *             - setDisplayFormat 纯时间段收窄：日期范围收到值日期、时间
 *               范围复位整天（实测 displayedSections=0x18）；
 *               纯日期段：时间范围复位整天且值时间清零；
 *             - 范围钳位：setDate 越界钳到 minimum/maximum；
 *             - 信号：dateTimeChanged/dateChanged/timeChanged 按「实际
 *               变化」发射（EmitIfChanged，qdatetimeedit.cpp:2289-2312），
 *               同值 set 零信号；
 *             - stepEnabled（qdatetimeedit.cpp:1514-1575）：readOnly 全禁、
 *               specialValue 只开上步、min==max 全禁、wrapping 双向、
 *               否则按当前分段做 ±1 步 test-mode 试探（实测默认 3、
 *               at min=1、at max=2、readOnly=0、min==max=0、wrapping=3）。
 * @note        本文件全部断言按 Qt 6.8 口径（默认格式/初值/范围与
 *             stepBy 分段数字级语义均已对齐，见 XDateTimeEdit.c 注释）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"
#include "XMemory.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON

#include "XDateTimeEdit.h"
#include "XAbstractSpinBox.h"
#include "XLineEdit.h"
#include "XDateTime.h"
#include "XWidget.h"
#include "XWidget_Protected.h" /* [局部刷新 2026-11-22] 离屏重定向注入。 */
#include "XObject.h"
#include "XString.h"
#include "XImage.h"            /* 部分 PAINT 像素比对画布。 */
#if XWINDOWEVENT_ON
#include "XWindowEvent.h"      /* XPaintEvent 注入。 */
#endif

#include <stdio.h>

/** @brief 三信号计数（用例内清零）。 */
static int xq_dt_dateTimeChanged = 0;
static int xq_dt_dateChanged = 0;
static int xq_dt_timeChanged = 0;

static void xq_dt_onDateTimeChanged(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++xq_dt_dateTimeChanged;
}

static void xq_dt_onDateChanged(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++xq_dt_dateChanged;
}

static void xq_dt_onTimeChanged(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++xq_dt_timeChanged;
}

/** @brief 取分段文本到调用方缓冲（XString 空串 toUtf8 返回 NULL，归一 ""）。 */
static void xq_dt_sectionText(const XDateTimeEdit* e, int section,
                              char* out, size_t cap)
{
    XString* s = XDateTimeEdit_sectionText(e, section);
    const char* u = s ? XString_toUtf8(s) : NULL;
    if (out && cap > 0) {
        size_t n = u ? strlen(u) : 0;
        if (n >= cap) n = cap - 1;
        if (n) XMemcpy(out, u, n);
        out[n] = '\0';
    }
    if (s) XClassDelete(s);
}

/** @brief 构造默认值（对齐 Qt 6.8 QDateTimeEdit 构造口径）。 */
XQ_TEST(XDateTimeEdit, constructorDefaultsAndSections)
{
    XDateTimeEdit* e = XDateTimeEdit_create(NULL, 0);
    const XDateTime* value;
    XQ_REQUIRE(e != NULL);

    /* 默认格式 = 缺省区域短日期 + 短时间（本机 Qt 6.8 探针实测
     * 'yyyy/M/d HH:mm'，displayedSections=0x718、sectionCount=5）。 */
    XQ_EQ_STR(XDateTimeEdit_displayFormat(e), "yyyy/M/d HH:mm");
    /* 默认范围 [1752-09-14, 9999-12-31]（Qt 6.8 探针实测）。 */
    {
        XDate dmin = XDateTimeEdit_minimumDate(e);
        XDate dmax = XDateTimeEdit_maximumDate(e);
        XTime tmin = XDateTimeEdit_minimumTime(e);
        XTime tmax = XDateTimeEdit_maximumTime(e);
        XQ_EQ_I64(XDate_year(&dmin), 1752);
        XQ_EQ_I64(XDate_month(&dmin), 9);
        XQ_EQ_I64(XDate_day(&dmin), 14);
        XQ_EQ_I64(XTime_hour(&tmin), 0);
        XQ_EQ_I64(XTime_msec(&tmin), 0);
        XQ_EQ_I64(XDate_year(&dmax), 9999);
        XQ_EQ_I64(XDate_month(&dmax), 12);
        XQ_EQ_I64(XDate_day(&dmax), 31);
        XQ_EQ_I64(XTime_hour(&tmax), 23);
        XQ_EQ_I64(XTime_second(&tmax), 59);
        XQ_EQ_I64(XTime_msec(&tmax), 999);
    }
    /* 默认值 2000-01-01 00:00:00.000（QDATETIMEEDIT_DATE_INITIAL）。 */
    value = XDateTimeEdit_dateTime(e);
    XQ_CHECK_PTR(value);
    if (value) {
        XQ_EQ_I64(XDate_year(&value->m_date), 2000);
        XQ_EQ_I64(XDate_month(&value->m_date), 1);
        XQ_EQ_I64(XDate_day(&value->m_date), 1);
        XQ_EQ_I64(XTime_hour(&value->m_time), 0);
        XQ_EQ_I64(XTime_second(&value->m_time), 0);
        XQ_EQ_I64(XTime_msec(&value->m_time), 0);
    }

    /* 分段：默认格式 5 段（年/月/日/时/分，无秒），掩码 0x718。 */
    XQ_EQ_I64(XDateTimeEdit_displayedSections(e), 0x718);
    XQ_EQ_I64(XDateTimeEdit_sectionCount(e), 5);
    XQ_EQ_I64(XDateTimeEdit_sectionAt(e, 0),
              XDateTimeEditSection_YearSection);
    XQ_EQ_I64(XDateTimeEdit_sectionAt(e, 1),
              XDateTimeEditSection_MonthSection);
    XQ_EQ_I64(XDateTimeEdit_sectionAt(e, 2),
              XDateTimeEditSection_DaySection);
    XQ_EQ_I64(XDateTimeEdit_sectionAt(e, 3),
              XDateTimeEditSection_HourSection);
    XQ_EQ_I64(XDateTimeEdit_sectionAt(e, 4),
              XDateTimeEditSection_MinuteSection);
    XQ_EQ_I64(XDateTimeEdit_sectionAt(e, 5),
              XDateTimeEditSection_NoSection);
    /* 当前分段缺省=年段（Qt 探针 currentSection=1024、index=0）。 */
    XQ_EQ_I64(XDateTimeEdit_currentSection(e),
              XDateTimeEditSection_YearSection);
    XQ_EQ_I64(XDateTimeEdit_currentSectionIndex(e), 0);
    /* calendarPopup 默认 false（Qt 探针 0）。 */
    XQ_CHECK(!XDateTimeEdit_calendarPopup(e));

    XClassDelete((XClass*)e);
}

/** @brief 分段步进、sectionText 渲染、setCurrentSection 有效性、
 *         setDisplayFormat 的纯时间段/纯日期段收窄。 */
XQ_TEST(XDateTimeEdit, sectionStepAndFormatNarrowing)
{
    XDateTimeEdit* e = XDateTimeEdit_create(NULL, 0);
    XDateTime value;
    XDate d;
    XTime t;
    char sec[16];
    XQ_REQUIRE(e != NULL);

    /* 本用例覆盖 6 段格式的渲染/分段查询：显式设 6 段格式（构造默认已是
     * Qt 的 5 段 'yyyy/M/d HH:mm'）。 */
    XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm:ss");
    value = XDateTime_create_datetime(XDate_create_date(2024, 3, 5),
                                      XTime_create_time(14, 25, 36, 789));
    XDateTimeEdit_setDateTime(e, &value);

    /* sectionText 按位宽渲染（Qt 实测 Y=2024/M=03/d=05/H=14/m=25/s=36）。 */
    xq_dt_sectionText(e, XDateTimeEditSection_YearSection, sec, sizeof(sec));
    XQ_EQ_STR(sec, "2024");
    xq_dt_sectionText(e, XDateTimeEditSection_MonthSection, sec, sizeof(sec));
    XQ_EQ_STR(sec, "03");
    xq_dt_sectionText(e, XDateTimeEditSection_DaySection, sec, sizeof(sec));
    XQ_EQ_STR(sec, "05");
    xq_dt_sectionText(e, XDateTimeEditSection_HourSection, sec, sizeof(sec));
    XQ_EQ_STR(sec, "14");
    xq_dt_sectionText(e, XDateTimeEditSection_MinuteSection, sec, sizeof(sec));
    XQ_EQ_STR(sec, "25");
    xq_dt_sectionText(e, XDateTimeEditSection_SecondSection, sec, sizeof(sec));
    XQ_EQ_STR(sec, "36");
    /* 格式中不存在的分段返回空串（Qt 实测 MSec/AmPm 为 ""）。 */
    xq_dt_sectionText(e, XDateTimeEditSection_MSecSection, sec, sizeof(sec));
    XQ_EQ_STR(sec, "");

    /* setCurrentSection 对不在格式中的分段不动作（Qt 实测仍 Year）。 */
    XDateTimeEdit_setCurrentSection(e, XDateTimeEditSection_MSecSection);
    XQ_EQ_I64(XDateTimeEdit_currentSection(e),
              XDateTimeEditSection_YearSection);
    XDateTimeEdit_setCurrentSection(e, XDateTimeEditSection_NoSection);
    XQ_EQ_I64(XDateTimeEdit_currentSection(e),
              XDateTimeEditSection_YearSection);

    /* stepBy 按当前分段：月 +1（Qt 实测 2024/4）、年 -1。 */
    XDateTimeEdit_setCurrentSection(e, XDateTimeEditSection_MonthSection);
    XQ_EQ_I64(XDateTimeEdit_currentSectionIndex(e), 1);
    XAbstractSpinBox_stepBy_base((XAbstractSpinBox*)e, 1);
    d = XDateTimeEdit_date(e);
    XQ_EQ_I64(XDate_year(&d), 2024);
    XQ_EQ_I64(XDate_month(&d), 4);
    XDateTimeEdit_setCurrentSection(e, XDateTimeEditSection_YearSection);
    XAbstractSpinBox_stepBy_base((XAbstractSpinBox*)e, -1);
    d = XDateTimeEdit_date(e);
    XQ_EQ_I64(XDate_year(&d), 2023);
    XQ_EQ_I64(XDate_month(&d), 4);

    /* 纯时间段格式：日期范围收到值日期、时间范围复位整天
     * （Qt 实测 displayedSections=0x18、minDate==maxDate）。 */
    XDateTimeEdit_setDateTime(e, &value);
    XDateTimeEdit_setDisplayFormat(e, "HH:mm");
    XQ_EQ_STR(XDateTimeEdit_displayFormat(e), "HH:mm");
    XQ_EQ_I64(XDateTimeEdit_displayedSections(e),
              (int)XDateTimeEditSection_HourSection |
              (int)XDateTimeEditSection_MinuteSection);
    XQ_EQ_I64(XDateTimeEdit_sectionCount(e), 2);
    {
        XDate dmin = XDateTimeEdit_minimumDate(e);
        XDate dmax = XDateTimeEdit_maximumDate(e);
        XQ_EQ_I64(XDate_year(&dmin), 2024);
        XQ_EQ_I64(XDate_month(&dmin), 3);
        XQ_EQ_I64(XDate_day(&dmin), 5);
        XQ_EQ_I64(XDate_compare(&dmin, &dmax), 0);
    }
    /* 当前分段随格式回正到首段（Qt setDisplayFormat 的
     * currentSectionIndex 回正；实测 HourSection）。 */
    XQ_EQ_I64(XDateTimeEdit_currentSection(e),
              XDateTimeEditSection_HourSection);

    /* 纯日期段格式：时间范围复位整天、值时间清零（Qt startOfDay 口径）。 */
    XDateTimeEdit_setDateTime(e, &value);
    XDateTimeEdit_setDisplayFormat(e, "dd.MM.yyyy");
    XQ_EQ_STR(XDateTimeEdit_displayFormat(e), "dd.MM.yyyy");
    XQ_EQ_I64(XDateTimeEdit_displayedSections(e),
              (int)XDateTimeEditSection_DaySection |
              (int)XDateTimeEditSection_MonthSection |
              (int)XDateTimeEditSection_YearSection);
    t = XDateTimeEdit_time(e);
    XQ_EQ_I64(XTime_hour(&t), 0);
    XQ_EQ_I64(XTime_minute(&t), 0);
    XQ_EQ_I64(XTime_msec(&t), 0);

    /* 单字母 'a' 是 AmPm 段 ⇒ "abc" 在 Qt 里是**合法**格式：Qt 6.8.0 实测
     * setDisplayFormat("abc") 被接受（displayFormat()=="abc"、
     * displayedSections()==AmPmSection(0x1)），不能当无效格式用。 */
    XDateTimeEdit_setDisplayFormat(e, "abc");
    XQ_EQ_STR(XDateTimeEdit_displayFormat(e), "abc");
    XQ_EQ_I64(XDateTimeEdit_displayedSections(e),
              (int)XDateTimeEditSection_AmPmSection);

    /* 无效格式（无任何可识别分段）不设置、原格式保持
     * （qdatetimeedit.cpp:929 parseFormat 守卫）。Qt 6.8.0 实测
     * setDisplayFormat("123")（以及 "$$$"/"-"/""）均被拒绝、格式保持
     * 上一次成功设置的 "abc"。 */
    XDateTimeEdit_setDisplayFormat(e, "123");
    XQ_EQ_STR(XDateTimeEdit_displayFormat(e), "abc");

    XClassDelete((XClass*)e);
}

/** @brief 范围钳位 + 三信号按实际变化发射（EmitIfChanged）+ 同值零信号。 */
XQ_TEST(XDateTimeEdit, rangeClampAndSignalEmission)
{
    XDateTimeEdit* e = XDateTimeEdit_create(NULL, 0);
    XDateTime value;
    XDate d;
    XTime t;
    XConnection* c1;
    XConnection* c2;
    XConnection* c3;
    XQ_REQUIRE(e != NULL);

    c1 = XObject_connect((XObject*)e,
                           (size_t)XDateTimeEdit_dateTimeChanged_signal(e, NULL),
                           (XObject*)e, xq_dt_onDateTimeChanged,
                           XConnectionType_Direct);
    c2 = XObject_connect((XObject*)e,
                           (size_t)XDateTimeEdit_dateChanged_signal(e, NULL),
                           (XObject*)e, xq_dt_onDateChanged,
                           XConnectionType_Direct);
    c3 = XObject_connect((XObject*)e,
                           (size_t)XDateTimeEdit_timeChanged_signal(e, NULL),
                           (XObject*)e, xq_dt_onTimeChanged,
                           XConnectionType_Direct);
    XQ_CHECK_PTR(c1);
    XQ_CHECK_PTR(c2);
    XQ_CHECK_PTR(c3);

    xq_dt_dateTimeChanged = 0;
    xq_dt_dateChanged = 0;
    xq_dt_timeChanged = 0;
    value = XDateTime_create_datetime(XDate_create_date(2024, 3, 5),
                                      XTime_create_time(14, 25, 36, 789));
    XDateTimeEdit_setDateTime(e, &value);
    XQ_EQ_I64(xq_dt_dateTimeChanged, 1);
    XQ_EQ_I64(xq_dt_dateChanged, 1);
    XQ_EQ_I64(xq_dt_timeChanged, 1);

    /* 同值 set 不再发射（Qt EmitIfChanged，实测零信号）。 */
    XDateTimeEdit_setDateTime(e, &value);
    XQ_EQ_I64(xq_dt_dateTimeChanged, 1);
    XQ_EQ_I64(xq_dt_dateChanged, 1);
    XQ_EQ_I64(xq_dt_timeChanged, 1);

    /* 只改时间：timeChanged +1，dateChanged 不动。 */
    t = XTime_create_time(15, 0, 0, 0);
    XDateTimeEdit_setTime(e, &t);
    XQ_EQ_I64(xq_dt_dateTimeChanged, 2);
    XQ_EQ_I64(xq_dt_dateChanged, 1);
    XQ_EQ_I64(xq_dt_timeChanged, 2);

    /* 范围钳位：上/下越界分别钳到 maximum/minimum（Qt 实测
     * setDate(2025) → 2024-12-31、setDate(2020) → 2024-01-01）。 */
    d = XDate_create_date(2024, 1, 1);
    XDateTimeEdit_setMinimumDate(e, &d);
    d = XDate_create_date(2024, 12, 31);
    XDateTimeEdit_setMaximumDate(e, &d);
    d = XDate_create_date(2025, 5, 5);
    XDateTimeEdit_setDate(e, &d);
    d = XDateTimeEdit_date(e);
    XQ_EQ_I64(XDate_year(&d), 2024);
    XQ_EQ_I64(XDate_month(&d), 12);
    XQ_EQ_I64(XDate_day(&d), 31);
    d = XDate_create_date(2020, 1, 1);
    XDateTimeEdit_setDate(e, &d);
    d = XDateTimeEdit_date(e);
    XQ_EQ_I64(XDate_year(&d), 2024);
    XQ_EQ_I64(XDate_month(&d), 1);
    XQ_EQ_I64(XDate_day(&d), 1);

    /* clear() 重载：只清当前分段（Qt 实测 clear 后年段变空格、其余
     * 段保留），值不变。 */
    XDateTimeEdit_setCurrentSection(e, XDateTimeEditSection_YearSection);
    XDateTimeEdit_clear(e);
    {
        const char* text = XAbstractSpinBox_text((XAbstractSpinBox*)e);
        XQ_CHECK(text != NULL);
        if (text) {
            /* 年段 4 位被空格替换 ⇒ 首字符是空格、不是数字。 */
            XQ_CHECK(text[0] == ' ');
        }
    }
    d = XDateTimeEdit_date(e);
    XQ_EQ_I64(XDate_year(&d), 2024);

    XClassDelete((XClass*)e);
}

/** @brief clear() 后光标保持调用前位置（qdatetimeedit.cpp:1978
 *         `int cursorPos = edit->cursorPosition();` / :1989
 *         `edit->setCursorPosition(cursorPos);`）。
 *         旧实现清完分段把光标拉回该段段首（XDateTimeEdit.c:3963）——
 *         本条把光标放在段首之外，旧实现读回段首即红。 */
XQ_TEST(XDateTimeEdit, clearKeepsCursorPosition)
{
    XDateTimeEdit* e = XDateTimeEdit_create(NULL, 0);
    XDateTime value;
    XLineEdit* line;
    XQ_REQUIRE(e != NULL);
    line = XAbstractSpinBox_lineEdit((XAbstractSpinBox*)e);
    XQ_REQUIRE(line != NULL);

    /* 缺省格式 "yyyy/M/d HH:mm"（zh_CN 短格式，14 字符）：年段首 0、
     * 月段首 5。 */
    value = XDateTime_create_datetime(XDate_create_date(2024, 3, 5),
                                      XTime_create_time(14, 25, 0, 0));
    XDateTimeEdit_setDateTime(e, &value);
    XDateTimeEdit_setCurrentSection(e, XDateTimeEditSection_YearSection);
    /* 光标放在月段内（6），与当前年段段首（0）不同。 */
    XLineEdit_setCursorPosition(line, 6);
    XQ_EQ_I64(XLineEdit_cursorPosition(line), 6);
    XDateTimeEdit_clear(e);
    {
        const char* text = XAbstractSpinBox_text((XAbstractSpinBox*)e);
        XQ_CHECK(text != NULL);
        if (text) XQ_CHECK(text[0] == ' '); /* 年段确已清空。 */
    }
    XQ_EQ_I64(XLineEdit_cursorPosition(line), 6);

    /* 当前分段=月（段首 5），光标放段尾外一位（7）：旧实现回 5。 */
    XDateTimeEdit_setCurrentSection(e, XDateTimeEditSection_MonthSection);
    XLineEdit_setCursorPosition(line, 7);
    XQ_EQ_I64(XLineEdit_cursorPosition(line), 7);
    XDateTimeEdit_clear(e);
    XQ_EQ_I64(XLineEdit_cursorPosition(line), 7);

    XClassDelete((XClass*)e);
}

/** @brief P0-68/P0-69/P0-20：范围写入口的 min≤max 不变量（Qt 口径）。
 *         - setMinimumDateTime 倒置：上界被抬到下界（qdatetimeedit.cpp
 *           :377 `setRange(m, (max > m ? max : m))`）；
 *         - setMaximumDateTime 倒置：下界被降到上界（:419
 *           `setRange((min < m ? min : m), m)`）；
 *         - setDateTimeRange 倒置：min 胜，终态 [min,min]（:447-454
 *           `maximum = (min > max ? minimum : max)`；旧实现终态 [max,max]
 *           上界胜，与 Qt 相反）；
 *         - setDateRange/setTimeRange 任一端无效 ⇒ 整调用不做
 *           （:637-644/:676-683 `if (min.isValid() && max.isValid())`），
 *           端点保留另一侧的时间/日期部分；
 *         - 钳位后当前值落在报告区间之内（倒置 bug 的可观察后果）。 */
XQ_TEST(XDateTimeEdit, rangeInvariantMinMaxOrdered)
{
    XDateTimeEdit* e = XDateTimeEdit_create(NULL, 0);
    const XDateTime* lo;
    const XDateTime* hi;
    XDateTime m;
    XDateTime value;
    XQ_REQUIRE(e != NULL);

    /* P0-68：setMinimumDateTime 正序：上界保持缺省 9999-12-31。 */
    m = XDateTime_create_datetime(XDate_create_date(2021, 1, 1),
                                  XTime_create_time(0, 0, 0, 0));
    XDateTimeEdit_setMinimumDateTime(e, &m);
    lo = XDateTimeEdit_minimumDateTime(e);
    hi = XDateTimeEdit_maximumDateTime(e);
    XQ_EQ_I64(XDate_year(&lo->m_date), 2021);
    XQ_EQ_I64(XDate_year(&hi->m_date), 9999);
    m = XDateTime_create_datetime(XDate_create_date(2021, 6, 1),
                                  XTime_create_time(12, 0, 0, 0));
    XDateTimeEdit_setMaximumDateTime(e, &m);
    /* P0-69：setMaximumDateTime 低于旧下界(2021-01-01) ⇒ min 被降到
     * 上界 2020-01-01（下界只降不抬，Qt :419）。 */
    m = XDateTime_create_datetime(XDate_create_date(2020, 1, 1),
                                  XTime_create_time(0, 0, 0, 0));
    XDateTimeEdit_setMaximumDateTime(e, &m);
    lo = XDateTimeEdit_minimumDateTime(e);
    hi = XDateTimeEdit_maximumDateTime(e);
    XQ_EQ_I64(XDate_year(&lo->m_date), 2020);
    XQ_EQ_I64(XDate_year(&hi->m_date), 2020);
    /* 不变量：恢复正序区间后钳位的当前值落在报告区间之内。 */
    m = XDateTime_create_datetime(XDate_create_date(2020, 12, 31),
                                  XTime_create_time(23, 59, 59, 999));
    XDateTimeEdit_setMaximumDateTime(e, &m);
    value = XDateTime_create_datetime(XDate_create_date(2020, 6, 1),
                                      XTime_create_time(6, 0, 0, 0));
    XDateTimeEdit_setDateTime(e, &value);
    value = *XDateTimeEdit_dateTime(e);
    lo = XDateTimeEdit_minimumDateTime(e);
    hi = XDateTimeEdit_maximumDateTime(e);
    XQ_CHECK(XDateTime_compare(&value, lo) >= 0);
    XQ_CHECK(XDateTime_compare(&value, hi) <= 0);

    /* P0-20：setDateTimeRange 倒置 ⇒ min 胜，终态 [min,min]。 */
    {
        XDateTime rmin = XDateTime_create_datetime(
            XDate_create_date(2022, 3, 1), XTime_create_time(1, 0, 0, 0));
        XDateTime rmax = XDateTime_create_datetime(
            XDate_create_date(2022, 2, 1), XTime_create_time(2, 0, 0, 0));
        XDateTimeEdit_setDateTimeRange(e, &rmin, &rmax);
        lo = XDateTimeEdit_minimumDateTime(e);
        hi = XDateTimeEdit_maximumDateTime(e);
        XQ_EQ_I64(XDate_year(&lo->m_date), 2022);
        XQ_EQ_I64(XDate_month(&lo->m_date), 3);
        XQ_EQ_I64(XDate_year(&hi->m_date), 2022);
        XQ_EQ_I64(XDate_month(&hi->m_date), 3); /* min 胜 ⇒ 上界同日。 */
        XQ_CHECK(XDateTime_compare(lo, hi) <= 0);
    }
    /* setDateTimeRange 单端无效 ⇒ 整调用不做。 */
    {
        XDateTime good = XDateTime_create_datetime(
            XDate_create_date(2023, 5, 1), XTime_create_time(3, 0, 0, 0));
        XDateTime bad = XDateTime_create(); /* 无效（date/time 均无效）。 */
        XQ_CHECK(!XDateTime_isValid(&bad));
        XDateTimeEdit_setDateTimeRange(e, &good, &bad);
        lo = XDateTimeEdit_minimumDateTime(e);
        XQ_EQ_I64(XDate_year(&lo->m_date), 2022); /* 保持上一轮范围。 */
        XDateTimeEdit_setDateTimeRange(e, &bad, &good);
        lo = XDateTimeEdit_minimumDateTime(e);
        XQ_EQ_I64(XDate_year(&lo->m_date), 2022);
    }
    /* setDateRange 两端有效：端点保留各自下/上界的时间部分。 */
    {
        XDate dmin = XDate_create_date(2024, 1, 10);
        XDate dmax = XDate_create_date(2024, 3, 20);
        XDate bad;
        XDateTime lo2;
        XDateTime hi2;
        /* 先立正序异时区间：下界 03:00、上界 09:00。 */
        lo2 = XDateTime_create_datetime(XDate_create_date(2023, 5, 1),
                                        XTime_create_time(3, 0, 0, 0));
        hi2 = XDateTime_create_datetime(XDate_create_date(2023, 8, 1),
                                        XTime_create_time(9, 0, 0, 0));
        XDateTimeEdit_setDateTimeRange(e, &lo2, &hi2);
        XDateTimeEdit_setDateRange(e, &dmin, &dmax);
        lo = XDateTimeEdit_minimumDateTime(e);
        hi = XDateTimeEdit_maximumDateTime(e);
        XQ_EQ_I64(XDate_year(&lo->m_date), 2024);
        XQ_EQ_I64(XDate_month(&lo->m_date), 1);
        XQ_EQ_I64(XTime_hour(&lo->m_time), 3); /* 下界原时间部分保留。 */
        XQ_EQ_I64(XDate_year(&hi->m_date), 2024);
        XQ_EQ_I64(XTime_hour(&hi->m_time), 9); /* 上界原时间部分保留。 */
        /* 任一端无效 ⇒ 整调用不做。 */
        bad = XDate_create(); /* m_jd=-1 无效。 */
        XQ_CHECK(!XDate_isValid(&bad));
        XDateTimeEdit_setDateRange(e, &dmax, &bad);
        XDateTimeEdit_setDateRange(e, &bad, &dmin);
        lo = XDateTimeEdit_minimumDateTime(e);
        hi = XDateTimeEdit_maximumDateTime(e);
        XQ_EQ_I64(XDate_year(&lo->m_date), 2024);
        XQ_EQ_I64(XDate_year(&hi->m_date), 2024);
    }
    /* setTimeRange 两端有效：端点保留各自下/上界的日期部分；
     * 任一端无效 ⇒ 整调用不做。 */
    {
        XTime tmin = XTime_create_time(9, 0, 0, 0);
        XTime tmax = XTime_create_time(18, 0, 0, 0);
        XTime tinv = XTime_create(); /* 无效时间。 */
        XDateTimeEdit_setTimeRange(e, &tmin, &tmax);
        lo = XDateTimeEdit_minimumDateTime(e);
        hi = XDateTimeEdit_maximumDateTime(e);
        XQ_EQ_I64(XTime_hour(&lo->m_time), 9);
        XQ_EQ_I64(XTime_hour(&hi->m_time), 18);
        XQ_EQ_I64(XDate_year(&lo->m_date), 2024); /* 日期部分保留。 */
        XQ_CHECK(!XTime_isValid(&tinv));
        XDateTimeEdit_setTimeRange(e, &tinv, &tmax);
        XDateTimeEdit_setTimeRange(e, &tmin, &tinv);
        lo = XDateTimeEdit_minimumDateTime(e);
        hi = XDateTimeEdit_maximumDateTime(e);
        XQ_EQ_I64(XTime_hour(&lo->m_time), 9);
        XQ_EQ_I64(XTime_hour(&hi->m_time), 18);
    }

    XClassDelete((XClass*)e);
}

/** @brief stepEnabled 四态 + 分段边界（Qt 探针实测值）。 */
XQ_TEST(XDateTimeEdit, stepEnabledBounds)
{
    XDateTimeEdit* e = XDateTimeEdit_create(NULL, 0);
    XAbstractSpinBox* base;
    XDateTime vmin;
    XDateTime vmax;
    XDateTime same;
    XQ_REQUIRE(e != NULL);
    base = (XAbstractSpinBox*)e;

    /* 默认（年段、值 2000 在 1752..9999 中间）⇒ 双向。 */
    XQ_EQ_I64(XAbstractSpinBox_stepEnabled_base(base),
              XAbstractSpinBoxStepEnabledFlag_StepUpEnabled |
              XAbstractSpinBoxStepEnabledFlag_StepDownEnabled);

    /* 值==minimum ⇒ 只剩步上（Qt 实测 at min=1）。 */
    vmin = XDateTime_create_datetime(XDate_create_date(1752, 9, 14),
                                     XTime_create_time(0, 0, 0, 0));
    XDateTimeEdit_setDateTime(e, &vmin);
    XQ_EQ_I64(XAbstractSpinBox_stepEnabled_base(base),
              XAbstractSpinBoxStepEnabledFlag_StepUpEnabled);

    /* 值==maximum ⇒ 只剩步下（Qt 实测 at max=2）。 */
    vmax = XDateTime_create_datetime(XDate_create_date(9999, 12, 31),
                                     XTime_create_time(23, 59, 59, 999));
    XDateTimeEdit_setDateTime(e, &vmax);
    XQ_EQ_I64(XAbstractSpinBox_stepEnabled_base(base),
              XAbstractSpinBoxStepEnabledFlag_StepDownEnabled);

    /* readOnly ⇒ 全禁（Qt 实测 0）。 */
    XAbstractSpinBox_setReadOnly(base, true);
    XQ_EQ_I64(XAbstractSpinBox_stepEnabled_base(base),
              XAbstractSpinBoxStepEnabledFlag_StepNone);
    XAbstractSpinBox_setReadOnly(base, false);

    /* wrapping ⇒ 双向（Qt 实测 3）。 */
    XAbstractSpinBox_setWrapping(base, true);
    XQ_EQ_I64(XAbstractSpinBox_stepEnabled_base(base),
              XAbstractSpinBoxStepEnabledFlag_StepUpEnabled |
              XAbstractSpinBoxStepEnabledFlag_StepDownEnabled);
    XAbstractSpinBox_setWrapping(base, false);

    /* min==max ⇒ 全禁（Qt 实测 0）。 */
    same = XDateTime_create_datetime(XDate_create_date(2024, 1, 1),
                                     XTime_create_time(0, 0, 0, 0));
    XDateTimeEdit_setMinimumDateTime(e, &same);
    XDateTimeEdit_setMaximumDateTime(e, &same);
    XQ_EQ_I64(XAbstractSpinBox_stepEnabled_base(base),
              XAbstractSpinBoxStepEnabledFlag_StepNone);

    XClassDelete((XClass*)e);
}

/** @brief 分段数字级步进（对标 QDateTimeEditPrivate::stepBy，
 *         qdatetimeedit.cpp:2123-2284）：只改当前段数字并在该段绝对范围内
 *         钳/绕，**不跨段进位**。期望值全部来自本机 Qt 6.8 探针实测
 *         （干净状态下逐项 stepBy）：
 *         - 分钟 59 +1 → 59（不进位到下一小时）；
 *         - 小时 23 +1 → 23（非 wrapping 不跨日）；
 *         - 月 2024-12 +1 → 2024-12；2024-01-31 +1 → 2024-02-29；
 *         - 年 2024-02-29 +1 → 2025-02-28；日 2024-01-31 +1 → 2024-01-31；
 *         - wrapping：23 时 +1 → 00 时同日、59 分 +1 → 00 分同小时、
 *           2024-12 月 +1 → 2024-01 同年。
 *         此前本库走 epoch 毫秒加算，以上全部相左（gap 100）。 */
XQ_TEST(XDateTimeEdit, stepBySectionDigits)
{
    XDateTimeEdit* e = XDateTimeEdit_create(NULL, 0);
    XDateTime v;
    XDate d;
    XTime t;
    XQ_REQUIRE(e != NULL);
    XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm:ss");

    /* 分钟 59 +1 → 59（14:59:36 仍 14:59:36）。 */
    v = XDateTime_create_datetime(XDate_create_date(2024, 3, 5),
                                  XTime_create_time(14, 59, 36, 0));
    XDateTimeEdit_setDateTime(e, &v);
    XDateTimeEdit_setCurrentSection(e, XDateTimeEditSection_MinuteSection);
    XAbstractSpinBox_stepBy_base((XAbstractSpinBox*)e, 1);
    t = XDateTimeEdit_time(e);
    XQ_EQ_I64(XTime_hour(&t), 14);
    XQ_EQ_I64(XTime_minute(&t), 59);

    /* 小时 23 +1 → 23（23:30 仍 23:30，不跨日）。 */
    v = XDateTime_create_datetime(XDate_create_date(2024, 3, 5),
                                  XTime_create_time(23, 30, 0, 0));
    XDateTimeEdit_setDateTime(e, &v);
    XDateTimeEdit_setCurrentSection(e, XDateTimeEditSection_HourSection);
    XAbstractSpinBox_stepBy_base((XAbstractSpinBox*)e, 1);
    d = XDateTimeEdit_date(e);
    t = XDateTimeEdit_time(e);
    XQ_EQ_I64(XDate_day(&d), 5);
    XQ_EQ_I64(XTime_hour(&t), 23);
    XQ_EQ_I64(XTime_minute(&t), 30);

    /* 月 2024-12 +1 → 2024-12（非 wrapping 不换年）。 */
    v = XDateTime_create_datetime(XDate_create_date(2024, 12, 15),
                                  XTime_create_time(10, 0, 0, 0));
    XDateTimeEdit_setDateTime(e, &v);
    XDateTimeEdit_setCurrentSection(e, XDateTimeEditSection_MonthSection);
    XAbstractSpinBox_stepBy_base((XAbstractSpinBox*)e, 1);
    d = XDateTimeEdit_date(e);
    XQ_EQ_I64(XDate_year(&d), 2024);
    XQ_EQ_I64(XDate_month(&d), 12);

    /* 月 2024-01-31 +1 → 2024-02-29（日按目标月长下调）。 */
    v = XDateTime_create_datetime(XDate_create_date(2024, 1, 31),
                                  XTime_create_time(10, 0, 0, 0));
    XDateTimeEdit_setDateTime(e, &v);
    XDateTimeEdit_setCurrentSection(e, XDateTimeEditSection_MonthSection);
    XAbstractSpinBox_stepBy_base((XAbstractSpinBox*)e, 1);
    d = XDateTimeEdit_date(e);
    XQ_EQ_I64(XDate_year(&d), 2024);
    XQ_EQ_I64(XDate_month(&d), 2);
    XQ_EQ_I64(XDate_day(&d), 29);

    /* 年 2024-02-29 +1 → 2025-02-28（非闰年日下调）。 */
    v = XDateTime_create_datetime(XDate_create_date(2024, 2, 29),
                                  XTime_create_time(10, 0, 0, 0));
    XDateTimeEdit_setDateTime(e, &v);
    XDateTimeEdit_setCurrentSection(e, XDateTimeEditSection_YearSection);
    XAbstractSpinBox_stepBy_base((XAbstractSpinBox*)e, 1);
    d = XDateTimeEdit_date(e);
    XQ_EQ_I64(XDate_year(&d), 2025);
    XQ_EQ_I64(XDate_month(&d), 2);
    XQ_EQ_I64(XDate_day(&d), 28);

    /* 日 2024-01-31 +1 → 2024-01-31（段内不跨月）。 */
    v = XDateTime_create_datetime(XDate_create_date(2024, 1, 31),
                                  XTime_create_time(10, 0, 0, 0));
    XDateTimeEdit_setDateTime(e, &v);
    XDateTimeEdit_setCurrentSection(e, XDateTimeEditSection_DaySection);
    XAbstractSpinBox_stepBy_base((XAbstractSpinBox*)e, 1);
    d = XDateTimeEdit_date(e);
    XQ_EQ_I64(XDate_month(&d), 1);
    XQ_EQ_I64(XDate_day(&d), 31);

    /* wrapping：23 时 +1 → 00 时同日。 */
    XAbstractSpinBox_setWrapping((XAbstractSpinBox*)e, true);
    v = XDateTime_create_datetime(XDate_create_date(2024, 3, 5),
                                  XTime_create_time(23, 30, 0, 0));
    XDateTimeEdit_setDateTime(e, &v);
    XDateTimeEdit_setCurrentSection(e, XDateTimeEditSection_HourSection);
    XAbstractSpinBox_stepBy_base((XAbstractSpinBox*)e, 1);
    d = XDateTimeEdit_date(e);
    t = XDateTimeEdit_time(e);
    XQ_EQ_I64(XDate_day(&d), 5);
    XQ_EQ_I64(XTime_hour(&t), 0);
    XQ_EQ_I64(XTime_minute(&t), 30);

    /* wrapping：59 分 +1 → 00 分（同小时 10 点）。 */
    v = XDateTime_create_datetime(XDate_create_date(2024, 3, 5),
                                  XTime_create_time(10, 59, 0, 0));
    XDateTimeEdit_setDateTime(e, &v);
    XDateTimeEdit_setCurrentSection(e, XDateTimeEditSection_MinuteSection);
    XAbstractSpinBox_stepBy_base((XAbstractSpinBox*)e, 1);
    t = XDateTimeEdit_time(e);
    XQ_EQ_I64(XTime_hour(&t), 10);
    XQ_EQ_I64(XTime_minute(&t), 0);

    /* wrapping：2024-12 月 +1 → 2024-01（同年）。 */
    v = XDateTime_create_datetime(XDate_create_date(2024, 12, 15),
                                  XTime_create_time(10, 0, 0, 0));
    XDateTimeEdit_setDateTime(e, &v);
    XDateTimeEdit_setCurrentSection(e, XDateTimeEditSection_MonthSection);
    XAbstractSpinBox_stepBy_base((XAbstractSpinBox*)e, 1);
    d = XDateTimeEdit_date(e);
    XQ_EQ_I64(XDate_year(&d), 2024);
    XQ_EQ_I64(XDate_month(&d), 1);
    XQ_EQ_I64(XDate_day(&d), 15);
    XAbstractSpinBox_setWrapping((XAbstractSpinBox*)e, false);

    /* stepEnabled 的 test-mode 与 stepBy 同源（gap 112）：分钟 59 处
     * 非 wrapping 下 Up 已被段内钳位吃掉 ⇒ 只剩 Down；wrapping 下双向。 */
    v = XDateTime_create_datetime(XDate_create_date(2024, 3, 5),
                                  XTime_create_time(14, 59, 0, 0));
    XDateTimeEdit_setDateTime(e, &v);
    XDateTimeEdit_setCurrentSection(e, XDateTimeEditSection_MinuteSection);
    XQ_EQ_I64(XAbstractSpinBox_stepEnabled_base((XAbstractSpinBox*)e),
              XAbstractSpinBoxStepEnabledFlag_StepDownEnabled);
    XAbstractSpinBox_setWrapping((XAbstractSpinBox*)e, true);
    XQ_EQ_I64(XAbstractSpinBox_stepEnabled_base((XAbstractSpinBox*)e),
              XAbstractSpinBoxStepEnabledFlag_StepUpEnabled |
              XAbstractSpinBoxStepEnabledFlag_StepDownEnabled);
    XAbstractSpinBox_setWrapping((XAbstractSpinBox*)e, false);

    XClassDelete((XClass*)e);
}

/* ==================== 局部刷新：PAINT 矩形消费 ==================== */

#if XWINDOWEVENT_ON && XPAINTER_CLIP_ON

/** @brief 把日期时间编辑的一帧画到调用方画布（dirty=NULL 表示整控件）。
 *  @details 与 XTreeWidgetAlignTest.c / XScrollBarAlignTest.c 的
 *           `*_testPaintInto` 同式：把画布挂成控件的离屏重定向目标后
 *           直派 paintEvent。 */
static void xqdt_testPaintInto(XDateTimeEdit* edit, XImage* image,
                               const XRect* dirty)
{
    XWidget* w = (XWidget*)edit;
    XImage* savedTarget;
    XPoint savedOrigin;
    XRect full;
    XRegion region;
    XPaintEvent pe;
    if (!edit || !image) return;
    XRect_init(&full, 0, 0, XWidget_width(w), XWidget_height(w));
    XRegion_init(&region);
    XRegion_addRect(&region, dirty ? dirty : &full);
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
}

/** @brief 新建画布并整体填底色（ARGB32 预乘）。 */
static XImage* xqdt_testCanvas(int w, int h, uint32_t fill)
{
    XImage* img;
    if (w <= 0 || h <= 0) return NULL;
    img = XImage_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!img) return NULL;
    if (!XImage_reinit_ex(img, w, h, XImageFormat_ARGB32_Premultiplied)) {
        XClassDelete((XClass*)img);
        return NULL;
    }
    XImage_fillRect(img, NULL, fill);
    return img;
}

/** @brief 两画布同尺寸时，rect 内逐像素差异数（越界部分按裁剪计）。 */
static int xqdt_testDiffInRect(const XImage* a, const XImage* b,
                               const XRect* rect)
{
    int x;
    int y;
    int x0;
    int y0;
    int x1;
    int y1;
    int diff = 0;
    if (!a || !b || !rect) return -1;
    if (XImage_width(a) != XImage_width(b) ||
        XImage_height(a) != XImage_height(b))
        return -1;
    x0 = rect->x < 0 ? 0 : rect->x;
    y0 = rect->y < 0 ? 0 : rect->y;
    x1 = rect->x + rect->width;
    y1 = rect->y + rect->height;
    if (x1 > XImage_width(a)) x1 = XImage_width(a);
    if (y1 > XImage_height(a)) y1 = XImage_height(a);
    for (y = y0; y < y1; ++y) {
        for (x = x0; x < x1; ++x) {
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++diff;
        }
    }
    return diff;
}

/** @brief rect 外与底色 fill 不同的像素数（脏区外不落墨的判据）。 */
static int xqdt_testPixelsOutside(const XImage* img, const XRect* rect,
                                  uint32_t fill)
{
    int x;
    int y;
    int diff = 0;
    if (!img || !rect) return -1;
    for (y = 0; y < XImage_height(img); ++y) {
        for (x = 0; x < XImage_width(img); ++x) {
            if (rect->x <= x && x < rect->x + rect->width &&
                rect->y <= y && y < rect->y + rect->height)
                continue;
            if (XImage_pixel(img, x, y) != fill) ++diff;
        }
    }
    return diff;
}

/** @brief 部分 PAINT 矩形 == 整幅绘制（脏区内逐像素、脏区外不落墨）。
 *  @details 锁定弹层态（calendarPopup=true，本控件 paintEvent 自绘
 *           框/编辑区/箭头）的 PAINT 矩形契约：
 *           ① 箭头列（箭头线 + 右框线）整条脏；
 *           ② 上/下/左框线窄脏区；
 *           ③ 编辑区中心小块（样式路径 CC_ComboBox 填编辑区底）；
 *           ④ 整幅全脏。
 *           分段文本与分段选中高亮由内嵌 XLineEdit 子件自绘（各自
 *           收自己的 PAINT 区域），不在本控件 paintEvent 内；上下双箭头
 *           只在非弹层态（Base 绘制路径）。缺省样式下走样式整段分支，
 *           无样式回退分支按同一「参数/顺序不变 + 裁剪收口」契约实现。 */
XQ_TEST(XDateTimeEdit, partialPaintConsumesPaintRect)
{
    const uint32_t kSentinel = 0xFF123456u;
    const int W = 220;
    const int H = 28;
    XDateTimeEdit* edit = XDateTimeEdit_create(NULL, 0);
    XImage* full;
    XImage* part;
    XRect dirty;
    XRect sub;

    XQ_REQUIRE(edit != NULL);
    XWidget_resize((XWidget*)edit, W, H);
    XDateTimeEdit_setCalendarPopup(edit, true);
    XQ_CHECK(XDateTimeEdit_calendarPopup(edit));

    /* ① 基线：整幅绘制（dirty=NULL）。 */
    full = xqdt_testCanvas(W, H, kSentinel);
    XQ_REQUIRE(full != NULL);
    xqdt_testPaintInto(edit, full, NULL);

    /* ② 右侧箭头列整条（箭头线 + 右框线所在列）。 */
    XRect_init(&dirty, W - 16, 0, 16, H);
    part = xqdt_testCanvas(W, H, kSentinel);
    XQ_REQUIRE(part != NULL);
    xqdt_testPaintInto(edit, part, &dirty);
    XQ_EQ_I64(xqdt_testDiffInRect(full, part, &dirty), 0);
    XQ_EQ_I64(xqdt_testPixelsOutside(part, &dirty, kSentinel), 0);
    XClassDelete((XClass*)part);

    /* ③ 上框线整条。 */
    XRect_init(&sub, 0, 0, W, 1);
    part = xqdt_testCanvas(W, H, kSentinel);
    XQ_REQUIRE(part != NULL);
    xqdt_testPaintInto(edit, part, &sub);
    XQ_EQ_I64(xqdt_testDiffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xqdt_testPixelsOutside(part, &sub, kSentinel), 0);
    XClassDelete((XClass*)part);

    /* ④ 编辑区中心小块（样式 CC_ComboBox 的编辑区底；无样式回退为 Base
     *    底填充）。 */
    XRect_init(&sub, 50, 8, 60, 12);
    part = xqdt_testCanvas(W, H, kSentinel);
    XQ_REQUIRE(part != NULL);
    xqdt_testPaintInto(edit, part, &sub);
    XQ_EQ_I64(xqdt_testDiffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xqdt_testPixelsOutside(part, &sub, kSentinel), 0);
    XClassDelete((XClass*)part);

    /* ⑤ 左下角跨界小块（左框线 + 下框线）。 */
    XRect_init(&sub, 0, H - 4, 10, 4);
    part = xqdt_testCanvas(W, H, kSentinel);
    XQ_REQUIRE(part != NULL);
    xqdt_testPaintInto(edit, part, &sub);
    XQ_EQ_I64(xqdt_testDiffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xqdt_testPixelsOutside(part, &sub, kSentinel), 0);
    XClassDelete((XClass*)part);

    /* ⑥ 左框线整条（1px 宽窄脏区）。 */
    XRect_init(&sub, 0, 0, 1, H);
    part = xqdt_testCanvas(W, H, kSentinel);
    XQ_REQUIRE(part != NULL);
    xqdt_testPaintInto(edit, part, &sub);
    XQ_EQ_I64(xqdt_testDiffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xqdt_testPixelsOutside(part, &sub, kSentinel), 0);
    XClassDelete((XClass*)part);

    /* ⑦ 整幅全脏：与基线逐像素一致（裁剪到整控件不改变结果）。 */
    XRect_init(&dirty, 0, 0, W, H);
    part = xqdt_testCanvas(W, H, kSentinel);
    XQ_REQUIRE(part != NULL);
    xqdt_testPaintInto(edit, part, &dirty);
    XQ_EQ_I64(xqdt_testDiffInRect(full, part, &dirty), 0);
    XQ_EQ_I64(xqdt_testPixelsOutside(part, &dirty, kSentinel), 0);
    XClassDelete((XClass*)part);

    XClassDelete((XClass*)full);
    XClassDelete((XClass*)edit);
}

#endif /* XWINDOWEVENT_ON && XPAINTER_CLIP_ON */

/** @brief Jalali（波斯历 / Solar Hijri）驱动 setCalendar 的渲染/解析/步进
 *         （2026-11-27，对齐 QDateTimeEdit::setCalendar + QDateTimeParser
 *         的 calendar 口径，qdatetimeedit.cpp:326-338/:1452-1456，
 *         qdatetimeparser.cpp:60-69/127-210/227-263）。
 * @details 期望值全部取自本机 Qt 6.8.0 offscreen 探针（QDateTimeEdit，
 *          displayFormat "yyyy/M/d HH:mm"，值 = 公历 2024-01-15 12:00）：
 *          - setCalendar(Jalali) ⇒ "1402/10/25 12:00"
 *            （QCalendar Jalali：2024-01-15 = 1402-10-25）；
 *          - 月段 stepBy(+1) ⇒ "1402/11/25 12:00"；
 *          - 年段 stepBy(+1) ⇒ "1403/11/25 12:00"；
 *          - 日段 stepBy(+10) ⇒ 1403-11 只有 30 天 ⇒ "1403/11/30 12:00"；
 *          - 切回公历 ⇒ "2025/2/18 12:00"（1403-11-30 的绝对日）。
 *          这些数字只能由「按该历法取段值 + 按该历法折回」得到：仍按公历
 *          解释时上面每一条都会显示 2024/1/15 一类的原值。 */
XQ_TEST(XDateTimeEdit, calendarJalaliPipeline)
{
    XDateTimeEdit* e = XDateTimeEdit_create(NULL, 0);
    XDateTime v = XDateTime_create();
    XCalendar jal = XCalendar_create_system(XCalendarSystem_Jalali);
    XCalendar back;
    char buf[16];
    XQ_REQUIRE(e != NULL);
    XQ_REQUIRE(XCalendar_isValid(&jal));

    XQ_CHECK(XDateTime_setDate(&v, XDate_create_date(2024, 1, 15)));
    XQ_CHECK(XDateTime_setTime(&v, XTime_create_time(12, 0, 0, 0)));
    XDateTimeEdit_setDateTime(e, &v);
    XQ_EQ_STR(XAbstractSpinBox_text((XAbstractSpinBox*)e), "2024/1/15 12:00");

    /* setCalendar(Jalali)：落值 + calendar() 读回 + 按新历法重渲染。 */
    XDateTimeEdit_setCalendar(e, &jal);
    back = XDateTimeEdit_calendar(e);
    XQ_CHECK(XCalendar_isValid(&back));
    XQ_EQ_I64(XCalendar_system(&back), (int)XCalendarSystem_Jalali);
    XQ_EQ_STR(XAbstractSpinBox_text((XAbstractSpinBox*)e), "1402/10/25 12:00");

    /* 分段文本同源：年/月/日都取 Jalali 字段（getDigit 的 calendar 口径）。 */
    xq_dt_sectionText(e, (int)XDateTimeEditSection_YearSection, buf, sizeof(buf));
    XQ_EQ_STR(buf, "1402");
    xq_dt_sectionText(e, (int)XDateTimeEditSection_MonthSection, buf, sizeof(buf));
    XQ_EQ_STR(buf, "10");
    xq_dt_sectionText(e, (int)XDateTimeEditSection_DaySection, buf, sizeof(buf));
    XQ_EQ_STR(buf, "25");

    /* 月段步进：1402-10-25 +1 月 ⇒ 1402-11-25（Qt 探针）。 */
    XDateTimeEdit_setCurrentSection(e, (int)XDateTimeEditSection_MonthSection);
    XAbstractSpinBox_stepBy_base((XAbstractSpinBox*)e, 1);
    XQ_EQ_STR(XAbstractSpinBox_text((XAbstractSpinBox*)e), "1402/11/25 12:00");

    /* 年段步进：+1 年 ⇒ 1403-11-25（Qt 探针；1403 闰年不影响该日）。 */
    XDateTimeEdit_setCurrentSection(e, (int)XDateTimeEditSection_YearSection);
    XAbstractSpinBox_stepBy_base((XAbstractSpinBox*)e, 1);
    XQ_EQ_STR(XAbstractSpinBox_text((XAbstractSpinBox*)e), "1403/11/25 12:00");

    /* 日段绝对上限取**该历法当月天数**：1403-11 只有 30 天 ⇒ 25+10 钳到
     * 30（Qt 探针 "1403/11/30 12:00"；按公历 31 天会落 1403-11-31 无效）。 */
    XDateTimeEdit_setCurrentSection(e, (int)XDateTimeEditSection_DaySection);
    XAbstractSpinBox_stepBy_base((XAbstractSpinBox*)e, 10);
    XQ_EQ_STR(XAbstractSpinBox_text((XAbstractSpinBox*)e), "1403/11/30 12:00");

    /* 换历法不改儒略日承载：切回公历同一绝对日 = 2025-02-18（Qt 探针）。 */
    {
        XCalendar g = XCalendar_create();
        XDateTimeEdit_setCalendar(e, &g);
    }
    XQ_EQ_STR(XAbstractSpinBox_text((XAbstractSpinBox*)e), "2025/2/18 12:00");

    XClassDelete((XClass*)e);
}

/* [2026-12-11 第五波 WIDGET] setDisplayFormat 保持段索引、越界夹末段：
 * qdatetimeedit.cpp:950 `currentSectionIndex = qMin(index, nodes-1)`。
 * 旧 X 按段码找、找不到落首段：6 段格式的「日」(index 2) 切到 2 段
 * "HH:mm" 时 Qt 停在 minute(index 1)，旧实现回到 hour(index 0)。 */
XQ_TEST(XDateTimeEdit, displayFormatKeepsSectionIndexClamped)
{
    XDateTimeEdit* e = XDateTimeEdit_create(NULL, 0);
    XQ_REQUIRE(e != NULL);
    XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm:ss");
    XQ_EQ_I64(XDateTimeEdit_currentSectionIndex(e), 0);
    XDateTimeEdit_setCurrentSectionIndex(e, 2); /* 「日」段 */
    XQ_EQ_I64(XDateTimeEdit_currentSectionIndex(e), 2);
    XDateTimeEdit_setCurrentSectionIndex(e, 5); /* 「秒」段（末段） */
    XQ_EQ_I64(XDateTimeEdit_currentSectionIndex(e), 5);

    XDateTimeEdit_setDisplayFormat(e, "HH:mm"); /* 只剩 2 段 */
    XQ_EQ_I64(XDateTimeEdit_sectionCount(e), 2);
    XQ_EQ_I64(XDateTimeEdit_currentSectionIndex(e), 1); /* 5 夹到末段 1 */
    XQ_EQ_I64(XDateTimeEdit_currentSection(e),
              XDateTimeEditSection_MinuteSection);

    XClassDelete((XClass*)e);
}

/* [2026-12-11 第五波 WIDGET] dateChanged/timeChanged 受可见段掩码门控：
 * Qt emitSignals 只在 sections & DateSectionMask / TimeSectionMask 时
 * 发对应信号（qdatetimeedit.cpp:2294/2296/2308-2310）。旧 X 无门：纯
 * 时间格式改时间也发 dateChanged、纯日期格式改日期也发 timeChanged。 */
XQ_TEST(XDateTimeEdit, partSignalsGatedByVisibleSections)
{
    XDateTimeEdit* e = XDateTimeEdit_create(NULL, 0);
    XTime t;
    XDate d;
    XQ_REQUIRE(e != NULL);
    XObject_connect((XObject*)e,
                    (size_t)XDateTimeEdit_dateChanged_signal(e, NULL),
                    (XObject*)e, xq_dt_onDateChanged,
                    XConnectionType_Direct);
    XObject_connect((XObject*)e,
                    (size_t)XDateTimeEdit_timeChanged_signal(e, NULL),
                    (XObject*)e, xq_dt_onTimeChanged,
                    XConnectionType_Direct);

    /* 纯时间格式：改时间发 timeChanged，不发 dateChanged。 */
    XDateTimeEdit_setDisplayFormat(e, "HH:mm");
    t = XTime_create_time(9, 30, 0, 0);
    XDateTimeEdit_setTime(e, &t);
    xq_dt_dateChanged = 0;
    xq_dt_timeChanged = 0;
    t = XTime_create_time(10, 45, 0, 0);
    XDateTimeEdit_setTime(e, &t);
    XQ_EQ_I64(xq_dt_timeChanged, 1);
    XQ_EQ_I64(xq_dt_dateChanged, 0);

    /* 纯日期格式：改日期发 dateChanged，不发 timeChanged。
       纯时间格式那一步把日期范围收窄到值日期，这里先放宽范围，
       否则 setDate 全被钳到同一天、测不到变化。 */
    XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd");
    {
        XDate lo = XDate_create_date(2020, 1, 1);
        XDate hi = XDate_create_date(2030, 12, 31);
        XDateTimeEdit_setDateRange(e, &lo, &hi);
    }
    d = XDate_create_date(2025, 2, 18);
    XDateTimeEdit_setDate(e, &d);
    xq_dt_dateChanged = 0;
    xq_dt_timeChanged = 0;
    d = XDate_create_date(2025, 2, 19);
    XDateTimeEdit_setDate(e, &d);
    XQ_EQ_I64(xq_dt_dateChanged, 1);
    XQ_EQ_I64(xq_dt_timeChanged, 0);

    XClassDelete((XClass*)e);
}

/* [2026-12-11 第五波 WIDGET] QDateTimeEdit 的 minimumSizeHint 与
 * sizeHint 同源（qdatetimeedit.cpp:1105-1107 "essentially make
 * minimumSizeHint return the same as sizeHint"）。旧 X 最小宽只有
 * textW/2，压缩布局下裁掉半个日期字段。 */
XQ_TEST(XDateTimeEdit, minimumSizeHintEqualsSizeHint)
{
    XDateTimeEdit* e = XDateTimeEdit_create(NULL, 0);
    XSize sh;
    XSize mh;
    XQ_REQUIRE(e != NULL);
    sh = XWidget_sizeHint_base((XWidget*)e);
    mh = XWidget_minimumSizeHint_base((XWidget*)e);
    XQ_CHECK(sh.width > 0 && sh.height > 0);
    XQ_EQ_I64(mh.width, sh.width);
    XQ_EQ_I64(mh.height, sh.height);

    XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm:ss.zzz");
    sh = XWidget_sizeHint_base((XWidget*)e);
    mh = XWidget_minimumSizeHint_base((XWidget*)e);
    XQ_EQ_I64(mh.width, sh.width);
    XQ_EQ_I64(mh.height, sh.height);

    XClassDelete((XClass*)e);
}

#endif /* XGUI_ON && XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON */
